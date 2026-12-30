#include "unity/texture_manager.h"

#include "core/config.h"
#include "core/logger.h"
#include "core/text_utils.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "yyjson.h"

namespace eris::hooks::texture {
void ClearCache();
}

namespace eris::unity::textures {

namespace {

using namespace il2cpp;

using Texture2DCtorFn = void (*)(void* tex, int32_t w, int32_t h, const void* method);
using LoadImage2Fn = bool (*)(void* tex, void* bytes, const void* method);
using LoadImage3Fn = bool (*)(void* tex, void* bytes, bool markNonReadable, const void* method);
using SetObjectNameFn = void (*)(void* obj, Il2CppString* name, const void* method);
using SetHideFlagsFn = void (*)(void* obj, int32_t flags, const void* method);
using DontDestroyOnLoadFn = void (*)(void* obj, const void* method);
using UIAtlasGetSpriteListFn = void* (*)(void* atlas, const void* method);
using MarkChangedFn = void (*)(void* atlas, const void* method);

std::shared_mutex g_mutex;
std::unordered_map<std::string, void*> g_cachedTexturesByPath;
std::unordered_map<std::string, std::string> g_atlasPngs;
std::unordered_map<std::string, std::string> g_atlasJsons;
std::unordered_map<std::string, std::string> g_tex2dPngs;
std::unordered_map<std::string, std::string> g_legacyPngs;
std::unordered_map<std::string, std::string> g_legacyJsons;

std::mutex g_knownAtlasMutex;
std::unordered_set<std::string> g_knownAtlasNames;
std::unordered_set<void*> g_knownAtlasPtrs;

Texture2DCtorFn pTex2DCtor = nullptr;
LoadImage2Fn pLoadImage2 = nullptr;
LoadImage3Fn pLoadImage3 = nullptr;
SetObjectNameFn pSetObjectName = nullptr;
SetHideFlagsFn pSetHideFlags = nullptr;
DontDestroyOnLoadFn pDontDestroyOnLoad = nullptr;
UIAtlasGetSpriteListFn pAtlasGetSpriteList = nullptr;
MarkChangedFn pMarkSpriteListChanged = nullptr;
MarkChangedFn pAtlasMarkAsChanged = nullptr;

void ResolveMethods() {
    const auto& layout = metadata::Layout();
    if (!pTex2DCtor && layout.texture2DClass) {
        pTex2DCtor = reinterpret_cast<Texture2DCtorFn>(
            api::GetMethodAddr(layout.texture2DClass, ".ctor", 2));
    }
    if (!pLoadImage2 && !pLoadImage3) {
        Il2CppClass* imgConv = api::GetClass("UnityEngine.ImageConversionModule.dll", "UnityEngine", "ImageConversion");
        if (!imgConv) {
            imgConv = api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "ImageConversion");
        }
        if (imgConv) {
            pLoadImage2 = reinterpret_cast<LoadImage2Fn>(api::GetMethodAddr(imgConv, "LoadImage", 2));
            pLoadImage3 = reinterpret_cast<LoadImage3Fn>(api::GetMethodAddr(imgConv, "LoadImage", 3));
        }
    }
    if (!pSetObjectName) {
        pSetObjectName = reinterpret_cast<SetObjectNameFn>(
            api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "set_name", 1));
    }
    if (!pSetHideFlags) {
        pSetHideFlags = reinterpret_cast<SetHideFlagsFn>(
            api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "set_hideFlags", 1));
    }
    if (!pDontDestroyOnLoad) {
        pDontDestroyOnLoad = reinterpret_cast<DontDestroyOnLoadFn>(
            api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "DontDestroyOnLoad", 1));
    }
    if (!pAtlasGetSpriteList) {
        pAtlasGetSpriteList = reinterpret_cast<UIAtlasGetSpriteListFn>(
            api::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_spriteList", 0));
    }
    if (!pMarkSpriteListChanged) {
        pMarkSpriteListChanged = reinterpret_cast<MarkChangedFn>(
            api::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "MarkSpriteListAsChanged", 0));
    }
    if (!pAtlasMarkAsChanged) {
        pAtlasMarkAsChanged = reinterpret_cast<MarkChangedFn>(
            api::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "MarkAsChanged", 0));
    }
}

void ScanDir(const std::filesystem::path& dir,
             std::unordered_map<std::string, std::string>& pngMap,
             std::unordered_map<std::string, std::string>* jsonMap) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || ec) return;

    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec;
         it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc) || entryEc) continue;
        const fs::path p = it->path();
        const std::string ext = text::ToLowerAscii(p.extension().string());
        const std::string stem = p.stem().string();
        if (ext == ".png") {
            pngMap[stem] = p.string();
        } else if (ext == ".json" && jsonMap) {
            (*jsonMap)[stem] = p.string();
        }
    }
}

void* CreateTextureFromPng(const std::string& name, const std::string& filePath) {
    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        log::Warn("[Texture] Failed to open '%s'.", filePath.c_str());
        return nullptr;
    }
    const auto size = static_cast<size_t>(file.tellg());
    if (size == 0) return nullptr;

    std::vector<uint8_t> bytes(size);
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    file.close();

    ResolveMethods();
    const auto& layout = metadata::Layout();
    if (!layout.texture2DClass || !layout.byteClass || !api::il2cpp_object_new || !api::il2cpp_array_new) {
        return nullptr;
    }

    Il2CppObject* texObj = api::il2cpp_object_new(layout.texture2DClass);
    if (!texObj) return nullptr;
    if (pTex2DCtor) {
        pTex2DCtor(texObj, 2, 2, nullptr);
    }

    auto* byteArr = static_cast<Il2CppArray*>(api::il2cpp_array_new(layout.byteClass, bytes.size()));
    if (!byteArr) return nullptr;
    std::memcpy(metadata::ArrayData(byteArr), bytes.data(), bytes.size());

    bool ok = false;
    if (pLoadImage2) {
        ok = pLoadImage2(texObj, byteArr, nullptr);
    } else if (pLoadImage3) {
        ok = pLoadImage3(texObj, byteArr, false, nullptr);
    }
    if (!ok) {
        log::Warn("[Texture] ImageConversion.LoadImage failed for '%s' (%zu bytes).", name.c_str(), size);
        return nullptr;
    }

    if (pSetObjectName) {
        if (Il2CppString* sName = api::Utf8ToString(name)) {
            pSetObjectName(texObj, sName, nullptr);
        }
    }
    if (pSetHideFlags) pSetHideFlags(texObj, 61 /* HideAndDontSave */, nullptr);
    if (pDontDestroyOnLoad) pDontDestroyOnLoad(texObj, nullptr);
    if (api::il2cpp_gchandle_new) api::il2cpp_gchandle_new(texObj, true);

    log::Debug("[Texture] Loaded custom Texture2D '%s' (%zu bytes).", name.c_str(), size);
    return texObj;
}

struct SpriteOverride {
    bool hasX = false, hasY = false, hasW = false, hasH = false;
    int32_t x = 0, y = 0, w = 0, h = 0;
    bool hasBL = false, hasBR = false, hasBT = false, hasBB = false;
    int32_t bl = 0, br = 0, bt = 0, bb = 0;
};

void ReadIntOpt(yyjson_val* obj, const char* key, bool& has, int32_t& val) {
    yyjson_val* v = yyjson_obj_get(obj, key);
    if (v && yyjson_is_int(v)) {
        has = true;
        val = static_cast<int32_t>(yyjson_get_sint(v));
    }
}

std::unordered_map<std::string, SpriteOverride> ParseAtlasOverrides(const std::string& jsonPath) {
    std::unordered_map<std::string, SpriteOverride> map;
    std::ifstream file(jsonPath, std::ios::binary);
    if (!file.is_open()) return map;
    std::ostringstream ss;
    ss << file.rdbuf();
    std::string content = ss.str();

    yyjson_doc* doc = yyjson_read_opts(
        const_cast<char*>(content.data()), content.size(),
        YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS, nullptr, nullptr);
    if (!doc) return map;

    yyjson_val* root = yyjson_doc_get_root(doc);
    yyjson_val* sprites = root ? yyjson_obj_get(root, "sprites") : nullptr;
    if (sprites && yyjson_is_arr(sprites)) {
        size_t idx = 0;
        size_t max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(sprites, idx, max, item) {
            if (!yyjson_is_obj(item)) continue;
            yyjson_val* nameVal = yyjson_obj_get(item, "name");
            if (!nameVal || !yyjson_is_str(nameVal)) continue;

            SpriteOverride ov;
            ReadIntOpt(item, "x", ov.hasX, ov.x);
            ReadIntOpt(item, "y", ov.hasY, ov.y);
            ReadIntOpt(item, "width", ov.hasW, ov.w);
            ReadIntOpt(item, "height", ov.hasH, ov.h);
            ReadIntOpt(item, "borderLeft", ov.hasBL, ov.bl);
            ReadIntOpt(item, "borderRight", ov.hasBR, ov.br);
            ReadIntOpt(item, "borderTop", ov.hasBT, ov.bt);
            ReadIntOpt(item, "borderBottom", ov.hasBB, ov.bb);

            // Also support compact "border": [left, top, right, bottom] array form.
            if (yyjson_val* borderArr = yyjson_obj_get(item, "border");
                borderArr && yyjson_is_arr(borderArr) && yyjson_arr_size(borderArr) == 4) {
                yyjson_val* b0 = yyjson_arr_get(borderArr, 0);
                yyjson_val* b1 = yyjson_arr_get(borderArr, 1);
                yyjson_val* b2 = yyjson_arr_get(borderArr, 2);
                yyjson_val* b3 = yyjson_arr_get(borderArr, 3);
                if (b0 && b1 && b2 && b3 && yyjson_is_int(b0) && yyjson_is_int(b1) &&
                    yyjson_is_int(b2) && yyjson_is_int(b3)) {
                    ov.hasBL = ov.hasBT = ov.hasBR = ov.hasBB = true;
                    ov.bl = static_cast<int32_t>(yyjson_get_sint(b0));
                    ov.bt = static_cast<int32_t>(yyjson_get_sint(b1));
                    ov.br = static_cast<int32_t>(yyjson_get_sint(b2));
                    ov.bb = static_cast<int32_t>(yyjson_get_sint(b3));
                }
            }

            map.emplace(std::string(yyjson_get_str(nameVal), yyjson_get_len(nameVal)), ov);
        }
    }

    yyjson_doc_free(doc);
    return map;
}

}  // namespace

void Init() {
    Reload();
}

void Reload() {
    {
        std::unique_lock<std::shared_mutex> lock(g_mutex);
        g_atlasPngs.clear();
        g_atlasJsons.clear();
        g_tex2dPngs.clear();
        g_legacyPngs.clear();
        g_legacyJsons.clear();

        const std::filesystem::path texDir = std::filesystem::path(config::GetTranslationsDirectory()) / "textures";
        ScanDir(texDir / "Atlas", g_atlasPngs, &g_atlasJsons);
        ScanDir(texDir / "Texture2D", g_tex2dPngs, nullptr);
        ScanDir(texDir, g_legacyPngs, &g_legacyJsons);

        log::Info("[Texture] Indexed replacements: atlas_png=%zu, atlas_json=%zu, tex2d_png=%zu, legacy=%zu.",
                  g_atlasPngs.size(), g_atlasJsons.size(), g_tex2dPngs.size(),
                  g_legacyPngs.size() + g_legacyJsons.size());
    }
    hooks::texture::ClearCache();
}

void RegisterAtlas(const std::string& name, void* texturePtr) {
    std::lock_guard<std::mutex> lock(g_knownAtlasMutex);
    if (!name.empty()) g_knownAtlasNames.insert(text::ToLowerAscii(name));
    if (texturePtr) g_knownAtlasPtrs.insert(texturePtr);
}

bool IsAtlas(const std::string& name, void* texturePtr) {
    if (texturePtr) {
        std::lock_guard<std::mutex> lock(g_knownAtlasMutex);
        if (g_knownAtlasPtrs.find(texturePtr) != g_knownAtlasPtrs.end()) return true;
    }
    if (name.empty()) return false;
    const std::string lower = text::ToLowerAscii(name);
    {
        std::lock_guard<std::mutex> lock(g_knownAtlasMutex);
        if (g_knownAtlasNames.find(lower) != g_knownAtlasNames.end()) return true;
    }
    if (lower.rfind("atlas", 0) == 0) return true;
    std::shared_lock<std::shared_mutex> lock(g_mutex);
    return g_atlasPngs.find(name) != g_atlasPngs.end() || g_atlasJsons.find(name) != g_atlasJsons.end();
}

bool HasReplacement(const std::string& name, bool isAtlas) {
    if (name.empty()) return false;
    std::shared_lock<std::shared_mutex> lock(g_mutex);
    if (isAtlas) {
        return g_atlasPngs.find(name) != g_atlasPngs.end() ||
               g_atlasJsons.find(name) != g_atlasJsons.end() ||
               g_legacyPngs.find(name) != g_legacyPngs.end() ||
               g_legacyJsons.find(name) != g_legacyJsons.end();
    }
    return g_tex2dPngs.find(name) != g_tex2dPngs.end() ||
           g_legacyPngs.find(name) != g_legacyPngs.end();
}

void* GetReplacementTexture(const std::string& name, bool isAtlas) {
    if (name.empty()) return nullptr;
    std::string filePath;
    {
        std::shared_lock<std::shared_mutex> lock(g_mutex);
        auto findIn = [&](const auto& map) -> bool {
            auto it = map.find(name);
            if (it != map.end()) {
                filePath = it->second;
                return true;
            }
            return false;
        };
        if (isAtlas) {
            if (!findIn(g_atlasPngs)) findIn(g_legacyPngs);
        } else {
            if (!findIn(g_tex2dPngs)) findIn(g_legacyPngs);
        }
        if (filePath.empty()) return nullptr;

        auto cached = g_cachedTexturesByPath.find(filePath);
        if (cached != g_cachedTexturesByPath.end() && metadata::IsUnityObjectAlive(cached->second)) {
            return cached->second;
        }
    }

    void* created = CreateTextureFromPng(name, filePath);
    if (!created) return nullptr;

    std::unique_lock<std::shared_mutex> lock(g_mutex);
    g_cachedTexturesByPath[filePath] = created;
    return created;
}

void ApplyAtlasOverrides(void* atlasPtr, const std::string& atlasName) {
    if (!atlasPtr || atlasName.empty()) return;

    std::string jsonPath;
    {
        std::shared_lock<std::shared_mutex> lock(g_mutex);
        auto it = g_atlasJsons.find(atlasName);
        if (it != g_atlasJsons.end()) {
            jsonPath = it->second;
        } else {
            auto leg = g_legacyJsons.find(atlasName);
            if (leg != g_legacyJsons.end()) jsonPath = leg->second;
        }
    }
    if (jsonPath.empty()) return;

    const auto overrides = ParseAtlasOverrides(jsonPath);
    if (overrides.empty()) return;

    ResolveMethods();
    const auto& layout = metadata::Layout();
    if (!layout.spd_name || !layout.spd_x || !layout.spd_y || !layout.spd_width || !layout.spd_height) {
        log::Warn("[Texture] Skipping atlas UV overrides for '%s': UISpriteData fields unresolved.",
                  atlasName.c_str());
        return;
    }

    void* listObj = pAtlasGetSpriteList ? pAtlasGetSpriteList(atlasPtr, nullptr) : nullptr;
    if (!listObj && layout.uiAtlas_spriteList) {
        listObj = *layout.uiAtlas_spriteList.Ptr<void*>(atlasPtr);
    }

    void* itemsArr = nullptr;
    int32_t count = 0;
    if (!metadata::ReadListHeader(listObj, layout.spriteDataClass, &itemsArr, &count) ||
        count <= 0 || count > 10000) {
        return;
    }

    auto** elems = reinterpret_cast<void**>(metadata::ArrayData(itemsArr));
    bool modified = false;

    for (int32_t i = 0; i < count; ++i) {
        void* sp = elems[i];
        if (!sp) continue;

        Il2CppString* sName = *layout.spd_name.Ptr<Il2CppString*>(sp);
        const std::string spName = api::StringToUtf8(sName);
        auto it = overrides.find(spName);
        if (it == overrides.end()) continue;

        const SpriteOverride& ov = it->second;
        if (ov.hasX) { *layout.spd_x.Ptr<int32_t>(sp) = ov.x; modified = true; }
        if (ov.hasY) { *layout.spd_y.Ptr<int32_t>(sp) = ov.y; modified = true; }
        if (ov.hasW) { *layout.spd_width.Ptr<int32_t>(sp) = ov.w; modified = true; }
        if (ov.hasH) { *layout.spd_height.Ptr<int32_t>(sp) = ov.h; modified = true; }
        if (ov.hasBL && layout.spd_borderLeft)   { *layout.spd_borderLeft.Ptr<int32_t>(sp) = ov.bl; modified = true; }
        if (ov.hasBR && layout.spd_borderRight)  { *layout.spd_borderRight.Ptr<int32_t>(sp) = ov.br; modified = true; }
        if (ov.hasBT && layout.spd_borderTop)    { *layout.spd_borderTop.Ptr<int32_t>(sp) = ov.bt; modified = true; }
        if (ov.hasBB && layout.spd_borderBottom) { *layout.spd_borderBottom.Ptr<int32_t>(sp) = ov.bb; modified = true; }
    }

    if (modified) {
        if (pMarkSpriteListChanged) pMarkSpriteListChanged(atlasPtr, nullptr);
        if (pAtlasMarkAsChanged) pAtlasMarkAsChanged(atlasPtr, nullptr);
        log::Debug("[Texture] Applied UV overrides for atlas '%s'.", atlasName.c_str());
    }
}

}  // namespace eris::unity::textures
