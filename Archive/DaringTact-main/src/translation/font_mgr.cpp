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
    static std::vector<uintptr_t> g_fontGCHandles;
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
    static std::mutex s_fontSigMutex;
    static struct sigaction s_old_segv;
    static struct sigaction s_old_bus;
    static thread_local sigjmp_buf t_font_jmp;
    static thread_local volatile sig_atomic_t t_in_font_load = 0;

    static void ChainPreviousSignalHandler(int sig, siginfo_t* info, void* ucontext) {
        const struct sigaction& prev = (sig == SIGBUS) ? s_old_bus : s_old_segv;
        if ((prev.sa_flags & SA_SIGINFO) && prev.sa_sigaction) {
            prev.sa_sigaction(sig, info, ucontext);
            return;
        }
        if (prev.sa_handler != nullptr && prev.sa_handler != SIG_DFL && prev.sa_handler != SIG_IGN) {
            prev.sa_handler(sig);
            return;
        }
        if (prev.sa_handler == SIG_IGN) {
            return;
        }
        struct sigaction dfl;
        memset(&dfl, 0, sizeof(dfl));
        dfl.sa_handler = SIG_DFL;
        sigaction(sig, &dfl, nullptr);
        raise(sig);
    }

    static void FontSignalHandler(int sig, siginfo_t* info, void* ucontext) {
        if (t_in_font_load) {
            t_in_font_load = 0;
            siglongjmp(t_font_jmp, 1);
        }
        ChainPreviousSignalHandler(sig, info, ucontext);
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
        std::lock_guard<std::mutex> sigLock(s_fontSigMutex);
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = FontSignalHandler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGSEGV, &sa, &s_old_segv);
        sigaction(SIGBUS, &sa, &s_old_bus);

        void* result = nullptr;
        t_in_font_load = 1;
        if (sigsetjmp(t_font_jmp, 1) == 0) {
            result = fn(path, nullptr);
        } else {
            Logger::Log("[Font] Caught crash in AssetBundle.LoadFromFile (incompatible platform bundle or uninitialized subsystem).");
            result = nullptr;
        }
        t_in_font_load = 0;
        sigaction(SIGSEGV, &s_old_segv, nullptr);
        sigaction(SIGBUS, &s_old_bus, nullptr);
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
        std::lock_guard<std::mutex> sigLock(s_fontSigMutex);
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = FontSignalHandler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGSEGV, &sa, &s_old_segv);
        sigaction(SIGBUS, &sa, &s_old_bus);

        Il2CppArray* result = nullptr;
        t_in_font_load = 1;
        if (sigsetjmp(t_font_jmp, 1) == 0) {
            result = fn(bundle, nullptr);
        } else {
            Logger::Log("[Font] Caught crash in AssetBundle.LoadAllAssets.");
            result = nullptr;
        }
        t_in_font_load = 0;
        sigaction(SIGSEGV, &s_old_segv, nullptr);
        sigaction(SIGBUS, &s_old_bus, nullptr);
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
        if (!obj) return false;
        void* cachedPtr = nullptr;
        return SafeReadPtr((const void*)((uintptr_t)obj + 0x10), &cachedPtr) && cachedPtr != nullptr;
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

    static void FreeFontGCHandlesLocked() {
        if (Il2Cpp::il2cpp_gchandle_free) {
            for (uintptr_t h : g_fontGCHandles) {
                if (h != 0) {
                    Il2Cpp::il2cpp_gchandle_free(h);
                }
            }
        }
        g_fontGCHandles.clear();
    }

    void Reload() {
        std::lock_guard<std::mutex> lock(g_fontMutex);
        FreeFontGCHandlesLocked();
        g_loadedFonts.clear();
        g_defaultFont = nullptr;
        g_defaultFontName.clear();
        g_availableFontNames.clear();

        if (!Config::Current.enable_custom_font) {
            return;
        }

        std::string modDir = Config::GetModDirectory();
        std::string fontsDir = modDir + "/translations/fonts";
        if (GetFileAttributesA(fontsDir.c_str()) == INVALID_FILE_ATTRIBUTES) {
            fontsDir = modDir + "/fonts";
        }

        // Scan for AssetBundles (.unity3d, .bundle, .assetbundle)
        std::vector<std::string> bundleFiles;
        const char* u3dCandidates[] = { "/translations/font.unity3d", "/font.unity3d" };
        for (const char* cand : u3dCandidates) {
            std::string p = modDir + cand;
            if (GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
                bundleFiles.push_back(p);
                break;
            }
        }
        const char* bundleCandidates[] = { "/translations/font.bundle", "/font.bundle" };
        for (const char* cand : bundleCandidates) {
            std::string p = modDir + cand;
            if (GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
                bundleFiles.push_back(p);
                break;
            }
        }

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
                uintptr_t assetCount = 0;
                if (assets && SafeReadMemory(&assets->max_length, &assetCount) && assetCount > 0 && assetCount <= 65536) {
                    Il2CppObject** items = (Il2CppObject**)((uintptr_t)assets + sizeof(Il2CppArray));
                    for (uintptr_t i = 0; i < assetCount; ++i) {
                        Il2CppObject* asset = nullptr;
                        if (!SafeReadMemory(&items[i], &asset) || !asset) continue;
                        Il2CppClass* assetKlass = nullptr;
                        if (!SafeReadMemory(&asset->klass, &assetKlass) || !assetKlass) continue;
                        bool isFont = (assetKlass == s_fontClass);
                        if (!isFont && s_fontClass && Il2Cpp::il2cpp_class_get_parent) {
                            for (Il2CppClass* c = Il2Cpp::il2cpp_class_get_parent(assetKlass); c != nullptr;
                                 c = Il2Cpp::il2cpp_class_get_parent(c)) {
                                if (c == s_fontClass) {
                                    isFont = true;
                                    break;
                                }
                            }
                        }
                        if (isFont) {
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
                            if (Il2Cpp::il2cpp_gchandle_new) {
                                uintptr_t h = Il2Cpp::il2cpp_gchandle_new(asset, true);
                                if (h != 0) g_fontGCHandles.push_back(h);
                            }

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
