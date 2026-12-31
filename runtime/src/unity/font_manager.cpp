#include "unity/font_manager.h"

#include "core/config.h"
#include "core/logger.h"
#include "core/text_utils.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <unordered_set>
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

const MethodInfo *setFlags = nullptr, *getName = nullptr, *getMaterial = nullptr;
const MethodInfo *loadMethod = nullptr, *loadAssets = nullptr, *unload = nullptr;
std::atomic<unsigned> g_generation{0};
thread_local bool loading = false;

std::mutex g_mutex;
std::vector<uintptr_t> g_fontHandles;
std::unordered_map<std::string, void*> g_loadedFonts;
std::vector<std::string> g_availableNames;
std::unordered_set<void*> g_guardedFaces;
void* g_defaultFont = nullptr;
std::string g_defaultFontName;
std::atomic<bool> g_loaded{false};

void ResolveMethods() {
    const auto& layout = metadata::Layout();
    auto object = api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Object");
    setFlags = api::Resolve(object, "set_hideFlags", false, "System.Void", {"UnityEngine.HideFlags"});
    getName = api::Resolve(object, "get_name", false, "System.String", {});
    getMaterial = api::Resolve(layout.fontClass, "get_material", false, "UnityEngine.Material", {});
    auto bundle = layout.assetBundleClass;
    loadMethod = api::Resolve(bundle, "LoadFromFile", true, "UnityEngine.AssetBundle", {"System.String"});
    loadAssets = api::Resolve(bundle, "LoadAllAssets", false, "UnityEngine.Object[]", {});
    unload = api::Resolve(bundle, "Unload", false, "System.Void", {"System.Boolean"});
}

Il2CppObject* Invoke(const MethodInfo* method, void* target, void** args = nullptr) {
    Il2CppObject* error = nullptr;
    auto result = api::il2cpp_runtime_invoke(method, target, args, &error);
    if (error) log::Warn("[Font] Managed exception in %s", api::il2cpp_method_get_name(method));
    return error ? nullptr : result;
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

}  // namespace

void EnsureLoaded() {
    if (!metadata::VersionReady()) return;
    bool expected = false;
    if (g_loaded.compare_exchange_strong(expected, true)) {
        if (config::Snapshot().enable_custom_font) {
            Reload();
        }
    }
}

void Init() {
    // Do NOT load AssetBundles during il2cpp_init; wait for main-thread UI access.
    g_loaded.store(false, std::memory_order_release);
}

void Reload() {
    if (loading || !metadata::VersionReady()) return;
    loading = true;
    struct LoadingScope { ~LoadingScope() { loading = false; } } scope;
    ++g_generation;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto handle : g_fontHandles) api::il2cpp_gchandle_free(handle);
    g_fontHandles.clear();
    g_loadedFonts.clear();
    g_availableNames.clear();
    g_guardedFaces.clear();
    g_defaultFont = nullptr;

    const auto cfg = config::Snapshot();
    if (!cfg.enable_custom_font) {
        return;
    }

    ResolveMethods();
    const auto& layout = metadata::Layout();
    if (!loadMethod || !loadAssets || !unload || !getMaterial || !layout.fontClass ||
        !api::il2cpp_runtime_invoke || !api::il2cpp_object_unbox ||
        !api::il2cpp_gchandle_new || !api::il2cpp_gchandle_free) {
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
    // Only glyph-aware clients opt in to the compiler's guarded directory.
    for (const auto& dir : {fontsDir, fontsDir / "glyph-v1"}) {
        if (!fs::is_directory(dir, ec) || ec) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            if (entry.is_regular_file(ec) && IsFontExtension(entry.path())) {
                bundleFiles.push_back(entry.path());
            }
        }
    }

    const std::string runtimeUnityVer = layout.unityVersionCstr ? layout.unityVersionCstr : "";

    // UnityFS headers carry a version, not the serialized BuildTarget. Only
    // load bytes inspected by the Android compiler, even in legacy version mode.
    std::ifstream verified(fs::path(transDir) / "android_fonts.sha256");
    std::unordered_set<std::string> android;
    for (std::string digest; verified >> digest;) {
        if (digest.size() == 64) android.insert(digest);
    }
    std::sort(bundleFiles.begin(), bundleFiles.end());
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
            const auto digest = data::Sha256(bytes);
            if (!android.count(digest)) {
                log::Warn("[Font] Skipping '%s' without verified Android digest. Recompile the pack.", baseName.c_str());
                continue;
            }
            log::Info("[Font] %s bytes=%zu sha256=%s Unity=%s runtime=%s", pathStr.c_str(),
                      bytes.size(), digest.c_str(), hdr.unity_version.c_str(), runtimeUnityVer.c_str());
        }
        void* args[] = {sPath};
        auto bundle = Invoke(loadMethod, nullptr, args);
        if (!metadata::IsUnityObjectAlive(bundle)) {
            log::Warn("[Font] AssetBundle.LoadFromFile returned null for '%s'.", baseName.c_str());
            continue;
        }

        auto assets = reinterpret_cast<Il2CppArray*>(Invoke(loadAssets, bundle));
        if (assets && assets->max_length > 0) {
            auto** items = reinterpret_cast<Il2CppObject**>(metadata::ArrayData(assets));
            for (uintptr_t i = 0; i < assets->max_length; ++i) {
                Il2CppObject* asset = items[i];
                if (!asset || !asset->klass || !metadata::IsUnityObjectAlive(asset)) continue;
                if (!IsFontClassOrSubclass(asset->klass, layout.fontClass)) continue;

                std::string fontName;
                if (getName) {
                    if (auto sName = reinterpret_cast<Il2CppString*>(Invoke(getName, asset))) {
                        fontName = api::StringToUtf8(sName);
                    }
                }
                if (fontName.empty()) fontName = baseName;

                auto handle = api::il2cpp_gchandle_new(asset, false);
                if (!handle) continue;
                g_fontHandles.push_back(handle);
                if (setFlags) {
                    int32_t flags = 61; // HideAndDontSave
                    void* flagArgs[] = {&flags};
                    Invoke(setFlags, asset, flagArgs);
                }

                g_loadedFonts[text::ToLowerAscii(fontName)] = asset;
                g_loadedFonts[text::ToLowerAscii(baseName)] = asset;
                g_loadedFonts[text::ToLowerAscii(path.stem().string())] = asset;
                if (path.parent_path() == fontsDir / "glyph-v1") g_guardedFaces.insert(asset);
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

        bool destroyAssets = false;
        void* unloadArgs[] = {&destroyAssets};
        Invoke(unload, bundle, unloadArgs);
    }

    if (!g_defaultFontName.empty()) {
        auto it = g_loadedFonts.find(text::ToLowerAscii(g_defaultFontName));
        if (it != g_loadedFonts.end() && metadata::IsUnityObjectAlive(it->second)) {
            g_defaultFont = it->second;
        } else g_defaultFont = nullptr;
    }

    if (g_defaultFont) {
        log::Info("[Font] Default replacement font active: '%s' (%zu available).",
                  g_defaultFontName.c_str(), g_availableNames.size());
    } else {
        log::Info("[Font] No compatible custom font AssetBundles loaded.");
    }
}

bool HasCustomFont() {
    if (loading) return false;
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_defaultFont != nullptr || !g_loadedFonts.empty();
}

void* GetDefaultFont() {
    if (loading) return nullptr;
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_defaultFont && metadata::IsUnityObjectAlive(g_defaultFont)) {
        return g_defaultFont;
    }
    if (!g_defaultFontName.empty()) {
        auto it = g_loadedFonts.find(text::ToLowerAscii(g_defaultFontName));
        if (it != g_loadedFonts.end() && metadata::IsUnityObjectAlive(it->second)) {
            g_defaultFont = it->second;
            return g_defaultFont;
        }
        return nullptr;
    }
    for (const auto& name : g_availableNames) {
        auto it = g_loadedFonts.find(text::ToLowerAscii(name));
        if (it != g_loadedFonts.end() && metadata::IsUnityObjectAlive(it->second)) {
            g_defaultFont = it->second;
            g_defaultFontName = name;
            return g_defaultFont;
        }
    }
    return nullptr;
}

void* GetFont(const std::string& fontNameOrFile) {
    if (loading) return nullptr;
    EnsureLoaded();
    if (fontNameOrFile.empty()) return GetDefaultFont();
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_loadedFonts.find(text::ToLowerAscii(fontNameOrFile));
    if (it != g_loadedFonts.end() && metadata::IsUnityObjectAlive(it->second)) {
        return it->second;
    }
    return nullptr;
}

void SetDefaultFontName(const std::string& name) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_defaultFontName == name) return;
    g_defaultFontName = name;
    auto it = g_loadedFonts.find(text::ToLowerAscii(g_defaultFontName));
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

int Glyph(void* font, char16_t code) {
    auto klass = metadata::Layout().fontClass;
    if (!klass || !font || !IsFontClassOrSubclass(static_cast<Il2CppObject*>(font)->klass, klass)) return -1;
    static const auto hasCharacter = api::Resolve(klass, "HasCharacter", false, "System.Boolean", {"System.Char"});
    if (!metadata::IsUnityObjectAlive(font) || !hasCharacter || !api::il2cpp_runtime_invoke || !api::il2cpp_object_unbox) return -1;
    void* args[] = {&code};
    Il2CppObject* error = nullptr;
    auto box = api::il2cpp_runtime_invoke(hasCharacter, font, args, &error);
    if (error || !box) return -1;
    auto result = static_cast<const uint8_t*>(api::il2cpp_object_unbox(box));
    return result && *result <= 1 ? *result : -1;
}


bool CoversLabel(void* font, std::string_view value) {
    if (!metadata::IsUnityObjectAlive(font)) return false;
    // Cache successful ASCII probes for the currently selected, rooted face.
    // Missing or failed probes are retried when the label is recycled.
    struct Cache {
        void* font = nullptr;
        unsigned generation = 0;
        std::array<bool, 128> covered{};
    };
    thread_local Cache cache;
    const auto generation = g_generation.load();
    if (cache.font != font || cache.generation != generation) cache = {font, generation, {}};
    bool guarded;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        guarded = g_guardedFaces.count(font) != 0;
    }
    return CoversRenderedText(value, [&](char16_t c) {
        if (c < cache.covered.size() && cache.covered[c]) return 1;
        const auto result = Glyph(font, c);
        if (result == 1 && c < cache.covered.size()) cache.covered[c] = true;
        return result;
    }, guarded);
}

bool CurrentFontSupportsJapanese() {
    return Glyph(GetDefaultFont(), u'あ') == 1;
}

void* GetFontMaterial(void* font) {
    if (!font || !metadata::IsUnityObjectAlive(font)) return nullptr;
    return getMaterial ? Invoke(getMaterial, font) : nullptr;
}

}  // namespace eris::unity::fonts
