#include "unity/font_manager.h"

#include "core/config.h"
#include "core/logger.h"
#include "core/text_utils.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include "data/story_assets.h"
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace eris::unity::fonts {

namespace {

using namespace il2cpp;

using SetHideFlagsFn = void (*)(void* obj, int32_t flags, const void* method);
using DontDestroyOnLoadFn = void (*)(void* target, const void* method);
using GetObjectNameFn = Il2CppString* (*)(void* obj, const void* method);
using FontGetMaterialFn = void* (*)(void* font, const void* method);
using FontHasCharacterFn = bool (*)(void* font, uint16_t ch, const void* method);
using AssetBundleLoadFromFileFn = void* (*)(Il2CppString* path, const void* method);
using AssetBundleLoadAllAssetsFn = Il2CppArray* (*)(void* bundle, const void* method);
using AssetBundleUnloadFn = void (*)(void* bundle, bool unloadAll, const void* method);

std::mutex g_mutex;
std::unordered_map<std::string, void*> g_loadedFonts;
std::vector<std::string> g_availableNames;
void* g_defaultFont = nullptr;
std::string g_defaultFontName;
std::atomic<bool> g_loaded{false};

SetHideFlagsFn pSetHideFlags = nullptr;
DontDestroyOnLoadFn pDontDestroyOnLoad = nullptr;
GetObjectNameFn pGetObjectName = nullptr;
FontGetMaterialFn pFontGetMaterial = nullptr;
FontHasCharacterFn pFontHasCharacter = nullptr;
const MethodInfo* loadMethod = nullptr;
AssetBundleLoadFromFileFn pLoadFromFile = nullptr;
AssetBundleLoadAllAssetsFn pLoadAllAssets = nullptr;
AssetBundleUnloadFn pUnload = nullptr;

void ResolveMethods() {
    const auto& layout = metadata::Layout();
    if (!pSetHideFlags) {
        pSetHideFlags = reinterpret_cast<SetHideFlagsFn>(
            api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "set_hideFlags", 1));
    }
    if (!pDontDestroyOnLoad) {
        pDontDestroyOnLoad = reinterpret_cast<DontDestroyOnLoadFn>(
            api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "DontDestroyOnLoad", 1));
    }
    if (!pGetObjectName) {
        pGetObjectName = reinterpret_cast<GetObjectNameFn>(
            api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "get_name", 0));
    }
    if (!pFontGetMaterial && layout.fontClass) {
        pFontGetMaterial = reinterpret_cast<FontGetMaterialFn>(
            api::GetMethodAddr(layout.fontClass, "get_material", 0));
    }
    if (!pFontHasCharacter && layout.fontClass) {
        pFontHasCharacter = reinterpret_cast<FontHasCharacterFn>(
            api::GetMethodAddr(layout.fontClass, "HasCharacter", 1));
    }
    if (layout.assetBundleClass) {
        if (!pLoadFromFile) {
            loadMethod = api::Resolve(layout.assetBundleClass, "LoadFromFile", true,
                                      "UnityEngine.AssetBundle", {"System.String"});
            pLoadFromFile = reinterpret_cast<AssetBundleLoadFromFileFn>(api::GetMethodPointer(loadMethod));
        }
        if (!pLoadAllAssets) {
            pLoadAllAssets = reinterpret_cast<AssetBundleLoadAllAssetsFn>(
                api::GetMethodAddr(layout.assetBundleClass, "LoadAllAssets", 0));
        }
        if (!pUnload) {
            pUnload = reinterpret_cast<AssetBundleUnloadFn>(
                api::GetMethodAddr(layout.assetBundleClass, "Unload", 1));
        }
    }
}

bool IsFontExtension(const std::filesystem::path& p) {
    const std::string ext = text::ToLowerAscii(p.extension().string());
    return ext == ".unity3d" || ext == ".bundle" || ext == ".assetbundle";
}

bool IsFontClassOrSubclass(Il2CppClass* klass, Il2CppClass* fontClass) {
    if (!klass || !fontClass) return false;
    for (Il2CppClass* c = klass; c != nullptr;
         c = api::il2cpp_class_get_parent ? api::il2cpp_class_get_parent(c) : nullptr) {
        if (c == fontClass) return true;
    }
    return false;
}

void EnsureLoaded() {
    if (!metadata::VersionReady()) return;
    bool expected = false;
    if (g_loaded.compare_exchange_strong(expected, true)) {
        if (config::Snapshot().enable_custom_font) {
            Reload();
        }
    }
}

}  // namespace

void Init() {
    // Do NOT load AssetBundles during il2cpp_init; wait for main-thread UI access.
    g_loaded.store(false, std::memory_order_release);
}

void Reload() {
    if (!metadata::VersionReady()) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_loadedFonts.clear();
    g_availableNames.clear();
    g_defaultFont = nullptr;

    const auto cfg = config::Snapshot();
    if (!cfg.enable_custom_font) {
        return;
    }

    ResolveMethods();
    const auto& layout = metadata::Layout();
    if (!pLoadFromFile || !pLoadAllAssets || !layout.fontClass) {
        log::Warn("[Font] AssetBundle or Font APIs unresolved; custom font loading disabled.");
        return;
    }

    namespace fs = std::filesystem;
    std::vector<fs::path> bundleFiles;
    const std::string transDir = config::GetTranslationsDirectory();
    for (const char* rootName : {"font.unity3d", "font.bundle"}) {
        std::error_code ec;
        fs::path rootPath = fs::path(transDir) / rootName;
        if (fs::is_regular_file(rootPath, ec) && !ec) {
            bundleFiles.push_back(std::move(rootPath));
        }
    }

    const fs::path fontsDir = fs::path(transDir) / "fonts";
    std::error_code ec;
    if (fs::is_directory(fontsDir, ec) && !ec) {
        for (const auto& entry : fs::directory_iterator(fontsDir, ec)) {
            if (ec) break;
            if (entry.is_regular_file(ec) && IsFontExtension(entry.path())) {
                bundleFiles.push_back(entry.path());
            }
        }
    }

    const std::string runtimeUnityVer = layout.unityVersionCstr ? layout.unityVersionCstr : "";

    for (const auto& path : bundleFiles) {
        const std::string pathStr = path.string();
        const std::string baseName = path.filename().string();

        // Pre-validate UnityFS header in pure C++ (replaces unsafe SIGSEGV/siglongjmp hack).
        const text::UnityFsHeaderInfo hdr = text::InspectUnityFsFile(pathStr);
        if (!hdr.valid) {
            log::Warn("[Font] Skipping '%s': invalid or unreadable UnityFS header.", baseName.c_str());
            continue;
        }
        if (!text::IsFontBundleCompatible(hdr, runtimeUnityVer)) {
            if (!cfg.allow_legacy_font_bundles) {
                log::Warn("[Font] Skipping incompatible font bundle '%s' (Unity %s, format %u vs runtime %s). "
                          "Set allow_legacy_font_bundles=true only at your own risk.",
                          baseName.c_str(), hdr.unity_version.c_str(), hdr.format_version,
                          runtimeUnityVer.empty() ? "unknown" : runtimeUnityVer.c_str());
                continue;
            }
            log::Warn("[Font] Loading legacy font bundle '%s' (Unity %s vs runtime %s) by explicit config override.",
                      baseName.c_str(), hdr.unity_version.c_str(), runtimeUnityVer.c_str());
        }

        Il2CppString* sPath = api::Utf8ToString(pathStr);
        if (!sPath) continue;

        {
            std::ifstream file(path, std::ios::binary);
            std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            log::Info("[Font] %s bytes=%zu sha256=%s Unity=%s runtime=%s", pathStr.c_str(),
                      bytes.size(), data::Sha256(bytes).c_str(), hdr.unity_version.c_str(), runtimeUnityVer.c_str());
        }
        void* bundle = pLoadFromFile(sPath, loadMethod);
        if (!bundle) {
            log::Warn("[Font] AssetBundle.LoadFromFile returned null for '%s'.", baseName.c_str());
            continue;
        }

        Il2CppArray* assets = pLoadAllAssets(bundle, nullptr);
        if (assets && assets->max_length > 0) {
            auto** items = reinterpret_cast<Il2CppObject**>(metadata::ArrayData(assets));
            for (uintptr_t i = 0; i < assets->max_length; ++i) {
                Il2CppObject* asset = items[i];
                if (!asset || !asset->klass) continue;
                if (!IsFontClassOrSubclass(asset->klass, layout.fontClass)) continue;

                std::string fontName;
                if (pGetObjectName) {
                    if (Il2CppString* sName = pGetObjectName(asset, nullptr)) {
                        fontName = api::StringToUtf8(sName);
                    }
                }
                if (fontName.empty()) fontName = baseName;

                if (pSetHideFlags) pSetHideFlags(asset, 61 /* HideAndDontSave */, nullptr);
                if (pDontDestroyOnLoad) pDontDestroyOnLoad(asset, nullptr);
                if (api::il2cpp_gchandle_new) api::il2cpp_gchandle_new(asset, true);

                g_loadedFonts[fontName] = asset;
                g_loadedFonts[baseName] = asset;
                g_availableNames.push_back(fontName);
                if (!g_defaultFont) {
                    g_defaultFont = asset;
                    if (g_defaultFontName.empty()) {
                        g_defaultFontName = fontName;
                    }
                }
                log::Info("[Font] Loaded Unity Font '%s' from '%s' (Unity %s).",
                          fontName.c_str(), baseName.c_str(), hdr.unity_version.c_str());
            }
        }

        if (pUnload) {
            pUnload(bundle, false, nullptr);
        }
    }

    if (!g_defaultFontName.empty()) {
        auto it = g_loadedFonts.find(g_defaultFontName);
        if (it != g_loadedFonts.end() && metadata::IsUnityObjectAlive(it->second)) {
            g_defaultFont = it->second;
        }
    }

    if (g_defaultFont) {
        log::Info("[Font] Default replacement font active: '%s' (%zu available).",
                  g_defaultFontName.c_str(), g_availableNames.size());
    } else {
        log::Info("[Font] No compatible custom font AssetBundles loaded.");
    }
}

bool HasCustomFont() {
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_defaultFont != nullptr || !g_loadedFonts.empty();
}

void* GetDefaultFont() {
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_defaultFont && metadata::IsUnityObjectAlive(g_defaultFont)) {
        return g_defaultFont;
    }
    if (!g_defaultFontName.empty()) {
        auto it = g_loadedFonts.find(g_defaultFontName);
        if (it != g_loadedFonts.end() && metadata::IsUnityObjectAlive(it->second)) {
            g_defaultFont = it->second;
            return g_defaultFont;
        }
    }
    for (const auto& name : g_availableNames) {
        auto it = g_loadedFonts.find(name);
        if (it != g_loadedFonts.end() && metadata::IsUnityObjectAlive(it->second)) {
            g_defaultFont = it->second;
            g_defaultFontName = name;
            return g_defaultFont;
        }
    }
    return nullptr;
}

void* GetFont(const std::string& fontNameOrFile) {
    EnsureLoaded();
    if (fontNameOrFile.empty()) return GetDefaultFont();
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_loadedFonts.find(fontNameOrFile);
    if (it != g_loadedFonts.end() && metadata::IsUnityObjectAlive(it->second)) {
        return it->second;
    }
    return g_defaultFont;
}

void SetDefaultFontName(const std::string& name) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_defaultFontName == name) return;
    g_defaultFontName = name;
    auto it = g_loadedFonts.find(g_defaultFontName);
    g_defaultFont = (it != g_loadedFonts.end() && metadata::IsUnityObjectAlive(it->second)) ? it->second : nullptr;
    log::Info("[Font] Default font set to '%s'.", name.c_str());
}

std::string GetDefaultFontName() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_defaultFontName.empty()) return g_defaultFontName;
    return g_availableNames.empty() ? "" : g_availableNames.front();
}

std::vector<std::string> GetAvailableFontNames() {
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_availableNames;
}

bool CurrentFontSupportsJapanese() {
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_defaultFont || !metadata::IsUnityObjectAlive(g_defaultFont)) return false;
    ResolveMethods();
    if (!pFontHasCharacter) return false;
    return pFontHasCharacter(g_defaultFont, 0x3042 /* 'あ' */, nullptr);
}

void* GetFontMaterial(void* font) {
    if (!font || !metadata::IsUnityObjectAlive(font)) return nullptr;
    ResolveMethods();
    return pFontGetMaterial ? pFontGetMaterial(font, nullptr) : nullptr;
}

}  // namespace eris::unity::fonts
