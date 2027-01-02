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
#include "yyjson.h"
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
std::unordered_map<void*, std::shared_ptr<const CoverageTable>> g_compositeCoverage;
void* g_defaultFont = nullptr;
std::string g_defaultFontName;
std::atomic<bool> g_loaded{false}, g_enabled{false}, g_settings{false};
std::unordered_map<void*, uintptr_t> knownFaces; // weak across generations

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

bool Loading() { return loading; }

unsigned Generation() {
    return !loading && g_loaded.load() ? g_generation.load() : 0;
}

void EnsureLoaded() {
    if (loading || !metadata::VersionReady()) return;
    const auto cfg = config::Snapshot();
    if (!g_loaded.load() || g_enabled.load() != cfg.enable_custom_font) Reload();
    if (g_settings.exchange(cfg.enable_text_settings) != cfg.enable_text_settings) ++g_generation;
}

bool IsCustom(void* face) {
    if (!face || loading) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = knownFaces.find(face);
    return it != knownFaces.end() && api::il2cpp_gchandle_get_target(it->second) == face;
}

bool IsComposite(void* face) {
    if (!face || !Generation()) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_compositeCoverage.count(face) != 0;
}

Candidates Select(const std::string& name, bool translated) {
    Candidates result;
    result.generation = Generation();
    if (!result.generation || !config::Snapshot().enable_custom_font) return result;
    auto base = GetDefaultFont();
    const bool composite = IsComposite(base);
    if (!composite && !translated) return result;
    auto named = name.empty() ? nullptr : GetFont(name);
    if (composite && !IsComposite(named)) named = nullptr;
    result.base = base;
    result.named = named != base ? named : nullptr;
    return result;
}

void Init() {
    // Do NOT load AssetBundles during il2cpp_init; wait for main-thread UI access.
    g_loaded.store(false, std::memory_order_release);
}

bool ParseCoverageJson(std::string_view jsonText,
                       std::unordered_map<std::string, ParsedCoverageEntry>& out) {
    out.clear();
    yyjson_doc* doc = yyjson_read(jsonText.data(), jsonText.size(), 0);
    if (!doc) return false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        return false;
    }
    yyjson_val* ver = yyjson_obj_get(root, "schema_version");
    yyjson_val* fonts = yyjson_obj_get(root, "fonts");
    if (!ver || !yyjson_is_int(ver) || yyjson_get_sint(ver) != 1 || !fonts || !yyjson_is_obj(fonts)) {
        yyjson_doc_free(doc);
        return false;
    }
    yyjson_obj_iter it = yyjson_obj_iter_with(fonts);
    yyjson_val* key = nullptr;
    while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
        yyjson_val* val = yyjson_obj_iter_get_val(key);
        if (!val || !yyjson_is_obj(val)) continue;
        yyjson_val* sha = yyjson_obj_get(val, "sha256");
        yyjson_val* ranges = yyjson_obj_get(val, "ranges");
        if (!sha || !yyjson_is_str(sha) || yyjson_get_len(sha) != 64 || !ranges || !yyjson_is_arr(ranges)) continue;
        auto table = std::make_shared<CoverageTable>();
        table->ranges.reserve(yyjson_arr_size(ranges));
        bool valid = true;
        int prevHi = -1;
        size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(ranges, idx, max, item) {
            if (!yyjson_is_arr(item) || yyjson_arr_size(item) != 2) { valid = false; break; }
            yyjson_val* vlo = yyjson_arr_get(item, 0);
            yyjson_val* vhi = yyjson_arr_get(item, 1);
            if (!yyjson_is_int(vlo) || !yyjson_is_int(vhi)) { valid = false; break; }
            const int64_t lo = yyjson_get_sint(vlo);
            const int64_t hi = yyjson_get_sint(vhi);
            if (lo < 0x20 || hi < lo || hi > 0xffff || lo <= prevHi) { valid = false; break; }
            prevHi = static_cast<int>(hi);
            table->ranges.push_back({static_cast<char16_t>(lo), static_cast<char16_t>(hi)});
        }
        if (!valid || table->Empty()) continue;
        std::string fname(yyjson_get_str(key), yyjson_get_len(key));
        out.emplace(text::ToLowerAscii(fname),
                    ParsedCoverageEntry{std::string(yyjson_get_str(sha), yyjson_get_len(sha)), std::move(table)});
    }
    yyjson_doc_free(doc);
    return !out.empty();
}

namespace {
struct FontLoad {
    decltype(g_fontHandles) handles;
    decltype(g_loadedFonts) fonts;
    decltype(g_availableNames) names;
    decltype(g_guardedFaces) guarded;
    decltype(g_compositeCoverage) coverage;
};

void Load(FontLoad& next) {
    const auto cfg = config::Snapshot();
    ResolveMethods();
    const auto& layout = metadata::Layout();
    if (!loadMethod || !loadAssets || !unload || !layout.fontClass ||
        !api::il2cpp_runtime_invoke || !api::il2cpp_object_unbox ||
        !api::il2cpp_gchandle_new || !api::il2cpp_gchandle_free ||
        !api::il2cpp_gchandle_new_weakref || !api::il2cpp_gchandle_get_target) {
        log::Warn("[Font] AssetBundle or Font APIs unresolved; custom font loading disabled.");
        return;
    }

    namespace fs = std::filesystem;
    const std::string transDir = config::GetTranslationsDirectory();
    const fs::path fontsDir = fs::path(transDir) / "fonts";
    const fs::path compositeDir = fontsDir / "composite-v1";
    const fs::path glyphDir = fontsDir / "glyph-v1";
    std::error_code ec;

    // Parse data-driven coverage metadata for composite-v1 bundles.
    std::unordered_map<std::string, ParsedCoverageEntry> compositeCov;
    {
        const fs::path covPath = compositeDir / "coverage.json";
        if (fs::is_regular_file(covPath, ec) && !ec) {
            std::ifstream f(covPath, std::ios::binary);
            std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            if (!ParseCoverageJson(raw, compositeCov)) {
                log::Warn("[Font] Invalid composite coverage.json; composite-v1 bundles skipped.");
            }
        }
    }

    // Priority order: composite-v1 first, then glyph-v1, then fonts/, then root fallback.
    std::vector<fs::path> bundleFiles;
    auto collectDir = [&](const fs::path& dir) {
        std::vector<fs::path> found;
        if (!fs::is_directory(dir, ec) || ec) return;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            if (entry.is_regular_file(ec) && IsFontExtension(entry.path())) {
                found.push_back(entry.path());
            }
        }
        std::sort(found.begin(), found.end());
        bundleFiles.insert(bundleFiles.end(), found.begin(), found.end());
    };
    collectDir(compositeDir);
    collectDir(glyphDir);
    collectDir(fontsDir);
    for (const char* rootName : {"font.unity3d", "font.bundle"}) {
        fs::path rootPath = fs::path(transDir) / rootName;
        if (fs::is_regular_file(rootPath, ec) && !ec) {
            bundleFiles.push_back(std::move(rootPath));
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

    std::unordered_set<std::string> loadedStems;
    for (const auto& path : bundleFiles) {
        const std::string pathStr = path.string();
        const std::string baseName = path.filename().string();
        const std::string lowerBase = text::ToLowerAscii(baseName);
        const std::string lowerStem = text::ToLowerAscii(path.stem().string());
        if (loadedStems.count(lowerStem)) continue;

        const bool isComposite = path.parent_path() == compositeDir;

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

        std::shared_ptr<const CoverageTable> covTable;
        {
            std::ifstream file(path, std::ios::binary);
            std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            const auto digest = data::Sha256(bytes);
            if (!android.count(digest)) {
                log::Warn("[Font] Skipping '%s' without verified Android digest. Recompile the pack.", baseName.c_str());
                continue;
            }
            if (isComposite) {
                auto covIt = compositeCov.find(lowerBase);
                if (covIt == compositeCov.end() || covIt->second.sha256 != digest || !covIt->second.table) {
                    log::Warn("[Font] Skipping composite '%s': missing or mismatched coverage.json entry.", baseName.c_str());
                    continue;
                }
                covTable = covIt->second.table;
            }
            log::Info("[Font] %s bytes=%zu sha256=%s Unity=%s runtime=%s composite=%d ranges=%zu",
                      pathStr.c_str(), bytes.size(), digest.c_str(), hdr.unity_version.c_str(),
                      runtimeUnityVer.c_str(), isComposite ? 1 : 0, covTable ? covTable->ranges.size() : 0);
        }
        void* args[] = {sPath};
        auto bundle = Invoke(loadMethod, nullptr, args);
        if (!metadata::IsUnityObjectAlive(bundle)) {
            log::Warn("[Font] AssetBundle.LoadFromFile returned null for '%s'.", baseName.c_str());
            continue;
        }

        bool loadedAny = false;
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
                next.handles.push_back(handle);
                if (setFlags) {
                    int32_t flags = 61; // HideAndDontSave
                    void* flagArgs[] = {&flags};
                    Invoke(setFlags, asset, flagArgs);
                }

                next.fonts[text::ToLowerAscii(fontName)] = asset;
                next.fonts[lowerBase] = asset;
                next.fonts[lowerStem] = asset;
                if (covTable) {
                    next.coverage[asset] = covTable;
                } else if (path.parent_path() == glyphDir) {
                    next.guarded.insert(asset);
                }
                next.names.push_back(fontName);
                loadedAny = true;
                log::Info("[Font] Loaded Unity Font '%s' from '%s' (Unity %s).",
                          fontName.c_str(), baseName.c_str(), hdr.unity_version.c_str());
            }
        }
        if (loadedAny) loadedStems.insert(lowerStem);

        bool destroyAssets = false;
        void* unloadArgs[] = {&destroyAssets};
        Invoke(unload, bundle, unloadArgs);
    }

}
} // namespace

void Reload() {
    if (loading || !metadata::VersionReady()) return;
    loading = true;
    struct LoadingScope { ~LoadingScope() { loading = false; } } scope;
    g_loaded.store(false);
    const bool enabled = config::Snapshot().enable_custom_font;
    FontLoad next;
    if (enabled) Load(next);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (auto it = knownFaces.begin(); it != knownFaces.end();) {
            if (api::il2cpp_gchandle_get_target(it->second) == it->first) { ++it; continue; }
            api::il2cpp_gchandle_free(it->second);
            it = knownFaces.erase(it);
        }
        bool valid = true;
        for (auto handle : next.handles) {
            auto face = api::il2cpp_gchandle_get_target(handle);
            if (!face) { valid = false; break; }
            if (knownFaces.count(face)) continue;
            auto weak = api::il2cpp_gchandle_new_weakref(face, false);
            if (!weak) { valid = false; break; }
            knownFaces.emplace(face, weak);
        }
        if (!valid) {
            for (auto handle : next.handles) api::il2cpp_gchandle_free(handle);
            next = {};
        }
        g_fontHandles.swap(next.handles);
        g_loadedFonts.swap(next.fonts);
        g_availableNames.swap(next.names);
        g_guardedFaces.swap(next.guarded);
        g_compositeCoverage.swap(next.coverage);
        if (g_defaultFontName.empty() && !g_availableNames.empty()) g_defaultFontName = g_availableNames.front();
        auto it = g_loadedFonts.find(text::ToLowerAscii(g_defaultFontName));
        g_defaultFont = it != g_loadedFonts.end() ? it->second : nullptr;
        g_enabled.store(enabled);
        ++g_generation;
        g_loaded.store(true);
        log::Info("[Font] generation=%u default=%s available=%zu composite=%zu", g_generation.load(),
                  g_defaultFont ? g_defaultFontName.c_str() : "-", g_availableNames.size(), g_compositeCoverage.size());
    }
    // Active labels root their own face until they restore or rebind.
    for (auto handle : next.handles) api::il2cpp_gchandle_free(handle);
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
    ++g_generation;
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
    if (loading) return false;
    if (!metadata::IsUnityObjectAlive(font)) return false;
    // Cache successful BMP probes for the currently selected, rooted face.
    // Missing or failed probes are retried when the label is recycled.
    struct Cache {
        void* font = nullptr;
        unsigned generation = 0;
        std::array<bool, 128> ascii{};
        std::unordered_set<char16_t> bmp;
    };
    thread_local Cache cache;
    const auto generation = g_generation.load();
    if (cache.font != font || cache.generation != generation) {
        cache.font = font;
        cache.generation = generation;
        cache.ascii.fill(false);
        cache.bmp.clear();
    }
    bool guarded = false;
    std::shared_ptr<const CoverageTable> coverage;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_compositeCoverage.find(font);
        if (it != g_compositeCoverage.end()) {
            coverage = it->second;
        } else {
            guarded = g_guardedFaces.count(font) != 0;
        }
    }
    return CoversRenderedText(value, [&](char16_t c) {
        if (c < cache.ascii.size() && cache.ascii[c]) return 1;
        if (c >= cache.ascii.size() && cache.bmp.count(c)) return 1;
        const auto result = Glyph(font, c);
        if (result == 1) {
            if (c < cache.ascii.size()) cache.ascii[c] = true;
            else if (cache.bmp.size() < 4096) cache.bmp.insert(c);
        }
        return result;
    }, guarded, coverage.get());
}

bool CurrentFontSupportsJapanese() {
    auto* font = GetDefaultFont();
    return font && CoversLabel(font, u8"あ");
}

void* GetFontMaterial(void* font) {
    if (!font || !metadata::IsUnityObjectAlive(font)) return nullptr;
    return getMaterial ? Invoke(getMaterial, font) : nullptr;
}

}  // namespace eris::unity::fonts
