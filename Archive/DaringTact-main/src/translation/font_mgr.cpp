#include "font_mgr.h"
#include "config.h"
#include "logger.h"
#include "il2cpp/il2cpp_utils.h"
#include "platform.h"
#include <vector>
#include <unordered_map>
#include <mutex>
#include <string>
#include <algorithm>
#include <atomic>
#ifndef _WIN32
#include <setjmp.h>
#include <signal.h>
#endif

namespace FontManager {
    static std::mutex g_fontMutex;
    static std::unordered_map<std::string, void*> g_loadedFonts;
    static void* g_defaultFont = nullptr;
    static std::string g_defaultFontName;
    static std::vector<std::string> g_availableFontNames;

    // Unity function pointers
    typedef void (*SetHideFlagsFn)(void* obj, int32_t flags, const void* method);
    typedef void (*DontDestroyOnLoadFn)(void* target, const void* method);
    typedef Il2CppString* (*GetObjectNameFn)(void* obj, const void* method);
    typedef void* (*FontGetMaterialFn)(void* font, const void* method);
    typedef bool (*FontHasCharacterFn)(void* font, uint16_t c, const void* method);

    typedef void* (*AssetBundleLoadFromFileFn)(Il2CppString* path, const void* method);
    typedef Il2CppArray* (*AssetBundleLoadAllAssetsFn)(void* bundle, const void* method);
    typedef void (*AssetBundleUnloadFn)(void* bundle, bool unloadAll, const void* method);

    static SetHideFlagsFn pSetHideFlags = nullptr;
    static DontDestroyOnLoadFn pDontDestroyOnLoad = nullptr;
    static GetObjectNameFn pGetObjectName = nullptr;
    static FontGetMaterialFn pFontGetMaterial = nullptr;
    static FontHasCharacterFn pFontHasCharacter = nullptr;
    static AssetBundleLoadFromFileFn pAssetBundleLoadFromFile = nullptr;
    static AssetBundleLoadAllAssetsFn pAssetBundleLoadAllAssets = nullptr;
    static AssetBundleUnloadFn pAssetBundleUnload = nullptr;
    static Il2CppClass* s_fontClass = nullptr;

    // Pure C SEH helper functions
    static bool SafeCallFontHasCharacter(FontHasCharacterFn fn, void* font, uint16_t c) {
        __try {
            if (fn && font) return fn(font, c, nullptr);
            return false;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static void* SafeCallFontGetMaterial(FontGetMaterialFn fn, void* font) {
        __try {
            if (fn && font) return fn(font, nullptr);
            return nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

#ifndef _WIN32
    static sigjmp_buf s_font_jmp;
    static volatile sig_atomic_t s_in_font_load = 0;

    static void FontSignalHandler(int sig, siginfo_t* info, void* ucontext) {
        if (s_in_font_load) {
            s_in_font_load = 0;
            siglongjmp(s_font_jmp, 1);
        }
    }
#endif

    static void* SafeCallAssetBundleLoadFromFile(AssetBundleLoadFromFileFn fn, Il2CppString* path) {
#ifdef _WIN32
        __try {
            if (fn && path) return fn(path, nullptr);
            return nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
#else
        if (!fn || !path) return nullptr;
        struct sigaction sa, old_sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = FontSignalHandler;
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGSEGV, &sa, &old_sa);

        void* result = nullptr;
        s_in_font_load = 1;
        if (sigsetjmp(s_font_jmp, 1) == 0) {
            result = fn(path, nullptr);
        } else {
            Logger::Log("[Font] Caught crash in AssetBundle.LoadFromFile (incompatible platform bundle or uninitialized subsystem).");
            result = nullptr;
        }
        s_in_font_load = 0;
        sigaction(SIGSEGV, &old_sa, nullptr);
        return result;
#endif
    }

    static Il2CppArray* SafeCallAssetBundleLoadAllAssets(AssetBundleLoadAllAssetsFn fn, void* bundle) {
#ifdef _WIN32
        __try {
            if (fn && bundle) return fn(bundle, nullptr);
            return nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
#else
        if (!fn || !bundle) return nullptr;
        struct sigaction sa, old_sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = FontSignalHandler;
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGSEGV, &sa, &old_sa);

        Il2CppArray* result = nullptr;
        s_in_font_load = 1;
        if (sigsetjmp(s_font_jmp, 1) == 0) {
            result = fn(bundle, nullptr);
        } else {
            Logger::Log("[Font] Caught crash in AssetBundle.LoadAllAssets.");
            result = nullptr;
        }
        s_in_font_load = 0;
        sigaction(SIGSEGV, &old_sa, nullptr);
        return result;
#endif
    }

    static void SafeCallAssetBundleUnload(AssetBundleUnloadFn fn, void* bundle, bool unloadAll) {
        __try {
            if (fn && bundle) fn(bundle, unloadAll, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallSetHideFlags(SetHideFlagsFn fn, void* obj, int32_t flags) {
        __try {
            if (fn && obj) fn(obj, flags, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallDontDestroyOnLoad(DontDestroyOnLoadFn fn, void* obj) {
        __try {
            if (fn && obj) fn(obj, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static Il2CppString* SafeCallGetObjectName(GetObjectNameFn fn, void* obj) {
        __try {
            if (fn && obj) return fn(obj, nullptr);
            return nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static bool SafeIsUnityObjectAlive(void* obj) {
        __try {
            if (!obj) return false;
            void* cachedPtr = *(void**)((uintptr_t)obj + 0x10);
            return cachedPtr != nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static void ResolveUnityMethods() {
        if (!s_fontClass) {
            s_fontClass = Il2CppUtils::GetClass("UnityEngine.TextRenderingModule.dll", "UnityEngine", "Font");
            if (!s_fontClass) {
                s_fontClass = Il2CppUtils::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Font");
            }
        }
        if (!pSetHideFlags) {
            pSetHideFlags = (SetHideFlagsFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "set_hideFlags", 1);
        }
        if (!pDontDestroyOnLoad) {
            pDontDestroyOnLoad = (DontDestroyOnLoadFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "DontDestroyOnLoad", 1);
        }
        if (!pGetObjectName) {
            pGetObjectName = (GetObjectNameFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "get_name", 0);
        }
        if (!pFontGetMaterial && s_fontClass) {
            pFontGetMaterial = (FontGetMaterialFn)Il2CppUtils::GetMethodAddr(s_fontClass, "get_material", 0);
        }
        if (!pFontHasCharacter && s_fontClass) {
            pFontHasCharacter = (FontHasCharacterFn)Il2CppUtils::GetMethodAddr(s_fontClass, "HasCharacter", 1);
        }

        Il2CppClass* abClass = Il2CppUtils::GetClass("UnityEngine.AssetBundleModule.dll", "UnityEngine", "AssetBundle");
        if (!abClass) abClass = Il2CppUtils::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "AssetBundle");
        if (abClass) {
            if (!pAssetBundleLoadFromFile) pAssetBundleLoadFromFile = (AssetBundleLoadFromFileFn)Il2CppUtils::GetMethodAddr(abClass, "LoadFromFile", 1);
            if (!pAssetBundleLoadAllAssets) pAssetBundleLoadAllAssets = (AssetBundleLoadAllAssetsFn)Il2CppUtils::GetMethodAddr(abClass, "LoadAllAssets", 0);
            if (!pAssetBundleUnload) pAssetBundleUnload = (AssetBundleUnloadFn)Il2CppUtils::GetMethodAddr(abClass, "Unload", 1);
        }
    }

    static std::atomic<bool> g_fontLoaded{false};

    void Reload();

    static void EnsureLoaded() {
        bool expected = false;
        if (g_fontLoaded.compare_exchange_strong(expected, true)) {
            if (Config::Current.enable_custom_font) {
                Reload();
            }
        }
    }

    bool Init() {
        // Do NOT load AssetBundles here during il2cpp_init!
        // Unity's native AssetBundleManager is not ready yet during il2cpp_init.
        // Bundles are loaded lazily on first access during gameplay.
        g_fontLoaded = false;
        return true;
    }

    void Reload() {
        std::lock_guard<std::mutex> lock(g_fontMutex);
        if (!Config::Current.enable_custom_font) {
            g_loadedFonts.clear();
            g_defaultFont = nullptr;
            g_defaultFontName.clear();
            g_availableFontNames.clear();
            return;
        }
        g_loadedFonts.clear();
        g_defaultFont = nullptr;
        g_defaultFontName.clear();
        g_availableFontNames.clear();

        std::string fontsDir = Config::GetModDirectory() + "/translations/fonts";

        // Scan for AssetBundles (.unity3d, .bundle, .assetbundle) in translations/fonts/ and translations/
        std::vector<std::string> bundleFiles;
        std::string rootU3d = Config::GetModDirectory() + "/translations/font.unity3d";
        if (GetFileAttributesA(rootU3d.c_str()) != INVALID_FILE_ATTRIBUTES) bundleFiles.push_back(rootU3d);
        std::string rootBundle = Config::GetModDirectory() + "/translations/font.bundle";
        if (GetFileAttributesA(rootBundle.c_str()) != INVALID_FILE_ATTRIBUTES) bundleFiles.push_back(rootBundle);

        std::string bSearch = fontsDir + "/*";
        WIN32_FIND_DATAA bfd;
        HANDLE hBFind = FindFirstFileA(bSearch.c_str(), &bfd);
        if (hBFind != INVALID_HANDLE_VALUE) {
            do {
                if (bfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::string fname = bfd.cFileName;
                size_t dot = fname.rfind('.');
                if (dot != std::string::npos) {
                    std::string ext = fname.substr(dot);
                    for (char& c : ext) c = (char)tolower((unsigned char)c);
                    if (ext == ".unity3d" || ext == ".bundle" || ext == ".assetbundle") {
                        bundleFiles.push_back(fontsDir + "/" + fname);
                    }
                }
            } while (FindNextFileA(hBFind, &bfd));
            FindClose(hBFind);
        }

        for (const auto& bpath : bundleFiles) {
            ResolveUnityMethods();
            if (!pAssetBundleLoadFromFile) break;
            Il2CppString* sPath = Il2CppUtils::Utf8ToIl2CppString(bpath);
            if (!sPath) continue;

            void* bundle = SafeCallAssetBundleLoadFromFile(pAssetBundleLoadFromFile, sPath);
            if (!bundle) continue;

            if (pAssetBundleLoadAllAssets) {
                Il2CppArray* assets = SafeCallAssetBundleLoadAllAssets(pAssetBundleLoadAllAssets, bundle);
                if (assets && assets->max_length > 0) {
                    Il2CppObject** items = (Il2CppObject**)((uintptr_t)assets + sizeof(Il2CppArray));
                    for (uintptr_t i = 0; i < assets->max_length; ++i) {
                        Il2CppObject* asset = items[i];
                        if (!asset || !asset->klass) continue;
                        if (asset->klass == s_fontClass || Il2Cpp::il2cpp_class_get_parent(asset->klass) == s_fontClass) {
                            std::string fontName;
                            if (pGetObjectName) {
                                Il2CppString* sName = SafeCallGetObjectName(pGetObjectName, asset);
                                if (sName) fontName = Il2CppUtils::Il2CppStringToUtf8(sName);
                            }
                            if (fontName.empty()) {
                                size_t slash = bpath.find_last_of("\\/");
                                fontName = (slash != std::string::npos) ? bpath.substr(slash + 1) : bpath;
                            }

                            if (pSetHideFlags) SafeCallSetHideFlags(pSetHideFlags, asset, 61);
                            if (pDontDestroyOnLoad) SafeCallDontDestroyOnLoad(pDontDestroyOnLoad, asset);
                            Il2Cpp::il2cpp_gchandle_new(asset, true);

                            g_loadedFonts[fontName] = asset;
                            g_availableFontNames.push_back(fontName);

                            size_t slash = bpath.find_last_of("\\/");
                            std::string base = (slash != std::string::npos) ? bpath.substr(slash + 1) : bpath;
                            g_loadedFonts[base] = asset;

                            if (!g_defaultFont) {
                                g_defaultFont = asset;
                                g_defaultFontName = fontName;
                            }

                            char bLog[512];
                            snprintf(bLog, sizeof(bLog), "[Font] Loaded authentic Unity Font '%s' from AssetBundle '%s'.",
                                     fontName.c_str(), base.c_str());
                            Logger::Log(bLog);
                        }
                    }
                }
            }
            if (pAssetBundleUnload) {
                SafeCallAssetBundleUnload(pAssetBundleUnload, bundle, false);
            }
        }

        if (!g_defaultFontName.empty() && !g_defaultFont) {
            auto it = g_loadedFonts.find(g_defaultFontName);
            if (it != g_loadedFonts.end()) {
                g_defaultFont = it->second;
            }
        }

        if (g_defaultFont) {
            char okBuf[256];
            snprintf(okBuf, sizeof(okBuf), "[Font] Default replacement font active: '%s'.", g_defaultFontName.c_str());
            Logger::Log(okBuf);
        } else {
            Logger::Log("[Font] No AssetBundle fonts loaded. Place .unity3d font bundles into 'translations/fonts/'.");
        }
    }

    bool HasCustomFont() {
        EnsureLoaded();
        std::lock_guard<std::mutex> lock(g_fontMutex);
        return g_defaultFont != nullptr || !g_loadedFonts.empty();
    }

    void* GetDefaultFont() {
        EnsureLoaded();
        std::lock_guard<std::mutex> lock(g_fontMutex);
        if (g_defaultFont && SafeIsUnityObjectAlive(g_defaultFont)) {
            return g_defaultFont;
        }
        if (!g_defaultFontName.empty()) {
            auto it = g_loadedFonts.find(g_defaultFontName);
            if (it != g_loadedFonts.end() && SafeIsUnityObjectAlive(it->second)) {
                g_defaultFont = it->second;
                return g_defaultFont;
            }
        }
        if (!g_availableFontNames.empty()) {
            auto it = g_loadedFonts.find(g_availableFontNames[0]);
            if (it != g_loadedFonts.end() && SafeIsUnityObjectAlive(it->second)) {
                g_defaultFont = it->second;
                g_defaultFontName = g_availableFontNames[0];
                return g_defaultFont;
            }
        }
        return nullptr;
    }

    void* GetFont(const std::string& fontNameOrFile) {
        EnsureLoaded();
        if (fontNameOrFile.empty()) return GetDefaultFont();

        std::lock_guard<std::mutex> lock(g_fontMutex);
        auto it = g_loadedFonts.find(fontNameOrFile);
        if (it != g_loadedFonts.end()) {
            if (SafeIsUnityObjectAlive(it->second)) {
                return it->second;
            }
        }
        return g_defaultFont;
    }

    std::string GetDefaultFontName() {
        std::lock_guard<std::mutex> lock(g_fontMutex);
        if (!g_defaultFontName.empty()) return g_defaultFontName;
        if (!g_availableFontNames.empty()) return g_availableFontNames[0];
        return "";
    }

    void SetDefaultFontName(const std::string& name) {
        std::lock_guard<std::mutex> lock(g_fontMutex);
        if (g_defaultFontName != name) {
            g_defaultFontName = name;
            g_defaultFont = nullptr;
            char buf[256];
            snprintf(buf, sizeof(buf), "[Font] Default font name set to '%s'.", name.c_str());
            Logger::Log(buf);
        }
        if (!g_defaultFontName.empty() && !g_defaultFont) {
            auto it = g_loadedFonts.find(g_defaultFontName);
            if (it != g_loadedFonts.end() && SafeIsUnityObjectAlive(it->second)) {
                g_defaultFont = it->second;
            }
        }
    }

    std::vector<std::string> GetAvailableFontNames() {
        EnsureLoaded();
        std::lock_guard<std::mutex> lock(g_fontMutex);
        return g_availableFontNames;
    }

    bool CurrentFontSupportsJapanese() {
        EnsureLoaded();
        std::lock_guard<std::mutex> lock(g_fontMutex);
        void* font = g_defaultFont;
        if (!font) return false;
        ResolveUnityMethods();
        if (!pFontHasCharacter) return false;
        return SafeCallFontHasCharacter(pFontHasCharacter, font, 0x3042); // Japanese hiragana 'あ'
    }

    void* GetFontMaterial(void* font) {
        if (!font) return nullptr;
        ResolveUnityMethods();
        return SafeCallFontGetMaterial(pFontGetMaterial, font);
    }
}
