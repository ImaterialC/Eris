#include "unity/texture_manager.h"

#include "core/config.h"
#include "data/story_assets.h"
#include "data/pack_manifest.h"
#include "hooks/bundle_hook.h"
#include "unity/thumbnail.h"
#include <atomic>
#include <algorithm>
#include <memory>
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

using LoadImage2Fn = bool (*)(void* tex, void* bytes, const void* method);
using LoadImage3Fn = bool (*)(void* tex, void* bytes, bool markNonReadable, const void* method);
using SetObjectNameFn = void (*)(void* obj, Il2CppString* name, const void* method);
using SetHideFlagsFn = void (*)(void* obj, int32_t flags, const void* method);
using DontDestroyOnLoadFn = void (*)(void* obj, const void* method);
using UIAtlasGetSpriteListFn = void* (*)(void* atlas, const void* method);
using MarkChangedFn = void (*)(void* atlas, const void* method);

std::shared_mutex g_mutex;
std::unordered_map<std::string, void*> g_cachedTexturesByPath;
std::unordered_set<void*> g_created;
std::unordered_map<std::string, std::string> g_atlasPngs;
std::unordered_map<std::string, std::string> g_atlasJsons;
std::unordered_map<std::string, std::string> g_tex2dPngs;
std::unordered_map<std::string, std::string> g_legacyPngs;
std::unordered_map<std::string, std::string> g_legacyJsons;

std::shared_ptr<const data::TextureIndex> g_index;
std::atomic<Fetch> g_fetch{nullptr};

LoadImage2Fn pLoadImage2 = nullptr;
LoadImage3Fn pLoadImage3 = nullptr;
SetObjectNameFn pSetObjectName = nullptr;
SetHideFlagsFn pSetHideFlags = nullptr;
DontDestroyOnLoadFn pDontDestroyOnLoad = nullptr;
UIAtlasGetSpriteListFn pAtlasGetSpriteList = nullptr;
MarkChangedFn pMarkSpriteListChanged = nullptr;
MarkChangedFn pAtlasMarkAsChanged = nullptr;

void ResolveMethods() {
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
        if (p.parent_path().filename()=="Cache") continue;
        const std::string ext = text::ToLowerAscii(p.extension().string());
        const std::string stem = p.stem().string();
        if (ext == ".png") {
            pngMap[stem] = p.string();
        } else if (ext == ".json" && jsonMap) {
            (*jsonMap)[stem] = p.string();
        }
    }
}

void* CreateTextureFromPng(const std::string& name, const std::string& filePath, const std::string& digest) {
    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        log::Warn("[Texture] Failed to open '%s'.", filePath.c_str());
        return nullptr;
    }
    const auto size = static_cast<size_t>(file.tellg());
    if (size == 0 || size > (64u<<20)) return nullptr;

    std::vector<uint8_t> bytes(size);
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    if (!file || (!digest.empty() && data::Sha256({reinterpret_cast<char*>(bytes.data()),size}) != digest))
        return nullptr;
    file.close();

    ResolveMethods();
    const auto& layout = metadata::Layout();
    if (!layout.texture2DClass || !layout.byteClass || !api::il2cpp_object_new || !api::il2cpp_array_new) {
        return nullptr;
    }

    Il2CppObject* texObj = api::il2cpp_object_new(layout.texture2DClass);
    if (!texObj) return nullptr;
    if (!api::il2cpp_gchandle_new) return nullptr;
    std::string error;
    if (!InitializeTexture(texObj,2,2,error)) {
        log::Warn("[Texture] replacement %s",error.c_str());
        return nullptr;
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
    if (!api::il2cpp_gchandle_new(texObj, true)) return nullptr;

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
        auto index = std::make_shared<data::TextureIndex>();
        auto pack = data::LoadPackManifestFromDir(config::GetModDirectory());
        const auto filename = pack.scopedTextures ? "textures-index.scoped.json" : "textures-index.json";
        auto file = texDir.parent_path() / filename;
        std::error_code ec;
        auto length = std::filesystem::file_size(file,ec);
        g_index.reset();
        if (!ec && length && length <= (32u << 20)) {
            std::ifstream stream(file,std::ios::binary);
            std::string bytes(length, char{});
            if (stream.read(bytes.data(),length) && stream.peek()==EOF &&
                    (!pack.scopedTextures || (data::Sha256(bytes)==pack.scopedSha &&
                     data::VerifyCoreEntry(texDir.parent_path().string(),filename,pack.scopedSha)))
                    && index->Parse(bytes) && pack.scopedTextures == !index->revision.empty()
                    && pack.loaded && pack.compatible && pack.upstream_repo==index->repo &&
                    pack.upstream_commit==index->commit) {
                auto overrides = config::Snapshot().textureOverrides;
                if (overrides) index->ApplyOverrides(overrides->add,overrides->remove);
                g_index = index;
            }
        }
        if (!g_index && pack.scopedTextures) {
            log::Warn("[Texture] Invalid or missing scoped index. Suppressing unverified replacements.");
            g_atlasPngs.clear();
            g_atlasJsons.clear();
            g_tex2dPngs.clear();
        } else ScanDir(texDir, g_legacyPngs, &g_legacyJsons);

        log::Info("[Texture] Indexed replacements: atlas_png=%zu, atlas_json=%zu, tex2d_png=%zu, legacy=%zu.",
                  g_atlasPngs.size(), g_atlasJsons.size(), g_tex2dPngs.size(),
                  g_legacyPngs.size() + g_legacyJsons.size());
    }
    hooks::texture::ClearCache();
}

void SetFetcher(Fetch fetch) { g_fetch.store(fetch); }

bool NeedsAtlasOwner(const std::string& name) {
    std::shared_lock lock(g_mutex);
    return g_atlasJsons.count(name) || g_legacyJsons.count(name);
}

bool IsAtlas(const std::string& name, void*) {
    std::shared_lock lock(g_mutex);
    return (g_index && g_index->atlases.count(name)) || g_atlasPngs.count(name) || g_atlasJsons.count(name);
}

bool HasReplacement(const std::string& name, bool atlas) {
    std::shared_lock lock(g_mutex);
    return (g_index && (atlas ? g_index->atlases.count(name) : g_index->textures.count(name))) ||
           (atlas ? g_atlasPngs : g_tex2dPngs).count(name) || g_legacyPngs.count(name);
}

namespace {
struct Sample {
    uintptr_t weak = 0;
    std::string name, scope, sha, revision;
    bool secondary = false;
    int w = 0, h = 0;
    data::Sig8 pixels{};
    bool read = false, retryRead = false;
};
// Accessed only from guarded Unity main-thread hooks. A recycled native
// address must still match the weak managed identity.
const data::ImageAsset* Duplicate(const std::string& name, void* src, const data::Variants& rows,
                                  const std::string& scope, const std::string& revision, bool secondary) {
    auto key = metadata::GetUnityCachedPtr(src);
    if (!key || rows.empty() || !api::il2cpp_gchandle_new_weakref ||
        !api::il2cpp_gchandle_get_target || !api::il2cpp_gchandle_free) return nullptr;
    static std::unordered_map<void*,Sample> samples;
    auto it = samples.find(key);
    bool fresh = it==samples.end() || it->second.name!=name || it->second.revision!=revision ||
                 it->second.secondary!=secondary || it->second.scope!=scope ||
                 api::il2cpp_gchandle_get_target(it->second.weak)!=src;
    if (fresh) {
        if (it!=samples.end()) {
            api::il2cpp_gchandle_free(it->second.weak);
            samples.erase(it);
        }
        if (samples.size()>=512) {
            for (auto p=samples.begin(); p!=samples.end();) {
                if (metadata::IsUnityObjectAlive(api::il2cpp_gchandle_get_target(p->second.weak))) { ++p; continue; }
                api::il2cpp_gchandle_free(p->second.weak);
                p=samples.erase(p);
            }
            if (samples.size()>=512) {
                auto victim = samples.begin();
                api::il2cpp_gchandle_free(victim->second.weak);
                samples.erase(victim);
            }
        }
        auto weak = api::il2cpp_gchandle_new_weakref(static_cast<Il2CppObject*>(src),false);
        if (!weak) {
            log::Warn("[Texture] dup name=%s -> stock reason=invoke_failed=gchandle_new_weakref best=- second=-",
                      name.c_str());
            return nullptr;
        }
        auto& s = samples[key];
        s.weak = weak;
        s.name = name;
        s.revision = revision;
        s.secondary = secondary;
    }
    auto& sample = samples.at(key);
    const bool retry = !fresh && scope==sample.scope && sample.retryRead;
    if (!fresh && scope==sample.scope && !retry) {
        for (auto& row : rows) if (row.sha==sample.sha) return &row;
        return nullptr;
    }
    sample.scope = scope;
    data::Decision hit;
    std::string error;
    if (Dimensions(src,sample.w,sample.h,error)) {
        data::Variants eligible;
        if (rows.front().seasonal) {
            for (auto& row : rows)
                if (row.width==sample.w && row.height==sample.h && (!secondary || row.alphaSlot))
                    eligible.push_back(row);
            if (eligible.empty()) return nullptr;
        }
        if (!sample.read) sample.read = ReadThumbnail(src,sample.pixels,error);
        if (sample.read && !rows.front().seasonal) {
            hit = data::MatchDuplicate(rows,name,scope,sample.w,sample.h,sample.pixels);
        } else if (sample.read) {
            hit = data::Match(eligible,sample.w,sample.h,sample.pixels);
            if (hit.image) {
                auto offset = hit.image - eligible.data();
                hit.image = nullptr;
                for (auto& row : rows) if (row.sha==eligible[offset].sha) { hit.image=&row; break; }
                hit.reason = "scope_sig8";
            }
        }
    }
    // A newly bound texture may not be readable yet. Allow one more observation,
    // never repeatedly sample a threshold/margin rejection on the getter path.
    sample.retryRead = !retry && !sample.read && !hit.image;
    sample.sha = hit.image ? hit.image->sha : "";
    log::Info("[Texture] dup name=%s scope=%s %dx%d -> %s reason=%s best=%.3f second=%.3f margin=%.3f",
              name.c_str(),scope.empty() ? "-" : scope.c_str(),sample.w,sample.h,
              hit.image ? hit.image->path.c_str() : "stock",error.empty() ? hit.reason : error.c_str(),
              hit.distance,hit.second,hit.margin);
    return hit.image;
}
}  // namespace

void* GetReplacementTexture(const std::string& name, bool atlas, void* original,
                            bool secondary, std::string& pending) {
    if (name.empty() || !metadata::IsUnityObjectAlive(original) ||
        static_cast<Il2CppObject*>(original)->klass != metadata::Layout().texture2DClass) return nullptr;
    std::string path, digest;
    std::shared_ptr<const data::TextureIndex> index;
    {
        std::shared_lock lock(g_mutex);
        if (g_created.count(original)) return nullptr;
        index = g_index;
        const auto& local = atlas ? g_atlasPngs : g_tex2dPngs;
        if (auto it=local.find(name); it!=local.end()) path=it->second;
        else if (auto old=g_legacyPngs.find(name); old!=g_legacyPngs.end()) path=old->second;
    }
    const data::ImageAsset* row = nullptr;
    bool alpha = false;
    if (index) {
        if (!atlas && index->blocked.count(name)) {
            static std::atomic<unsigned> blockedLogs{0};
            if (blockedLogs.load(std::memory_order_relaxed)<16 && blockedLogs.fetch_add(1)<16)
                log::Info("[Texture] name=%s reason=scope_blocked",name.c_str());
            return nullptr;
        }
        auto bound = index->bindings.find(name);
        if (!atlas && bound!=index->bindings.end()) {
            const auto scope = data::BundleScope(hooks::bundle::TextureScope(original));
            auto it = bound->second.find(scope);
            if (scope.empty() || it==bound->second.end()) {
                static std::atomic<unsigned> reported{0};
                if (reported.load(std::memory_order_relaxed)<32 && reported.fetch_add(1)<32)
                    log::Info("[Texture] name=%s scope=%s reason=%s",name.c_str(),scope.c_str(),
                              scope.empty() ? "scope_missing" : "scope_miss");
                return nullptr;
            }
            const auto& rows = it->second;
            if (secondary && std::none_of(rows.begin(),rows.end(),[](const auto& r){ return r.alphaSlot; })) {
                static std::atomic<unsigned> slotLogs{0};
                if (slotLogs.load(std::memory_order_relaxed)<16 && slotLogs.fetch_add(1)<16)
                    log::Info("[Texture] name=%s reason=slot_mismatch",name.c_str());
                return nullptr;
            }
            row = rows.front().seasonal ? Duplicate(name,original,rows,scope,index->revision,secondary)
                                        : &rows.front();
            if (!row || (secondary && !row->alphaSlot)) return nullptr;
            if (!row->seasonal) {
                static std::atomic<unsigned> reported{0};
                if (reported.load(std::memory_order_relaxed)<32 && reported.fetch_add(1)<32)
                    log::Info("[Texture] name=%s scope=%s reason=bundle_scope",name.c_str(),scope.c_str());
            }
            alpha = secondary;
        } else if (!atlas && (row=index->Alpha(name,secondary))) alpha=true;
        else if (auto d=index->duplicates.find(name); !atlas && d!=index->duplicates.end()) {
            if (secondary || !index->revision.empty()) return nullptr;
            row=Duplicate(name,original,d->second,data::BundleScope(hooks::bundle::TextureScope(original)),
                          index->commit,secondary);
            if (!row) return nullptr;
        } else {
            const auto& map = atlas ? index->atlases : index->textures;
            if (auto it=map.find(name); it!=map.end()) row=&it->second;
            if (secondary && (!row || !row->alphaSlot)) return nullptr;
            alpha = secondary;
        }
        if (row) {
            digest=row->sha;
            path=config::GetTranslationsDirectory()+"/textures/Cache/"+digest+".png";
        }
    }
    if (path.empty() || (secondary && !alpha)) return nullptr;
    {
        std::shared_lock lock(g_mutex);
        auto it=g_cachedTexturesByPath.find(path);
        if (it!=g_cachedTexturesByPath.end() && metadata::IsUnityObjectAlive(it->second)) return it->second;
    }
    std::error_code ec;
    if (!row || std::filesystem::file_size(path,ec)==static_cast<uintmax_t>(row->size)) {
        if (auto created=CreateTextureFromPng(name,path,digest)) {
            std::unique_lock lock(g_mutex);
            g_cachedTexturesByPath[path]=created;
            g_created.insert(created);
            if (alpha) log::Info("[Texture] AlphaSwap name=%s secondary=%d",name.c_str(),secondary);
            return created;
        }
    }
    if (row && !index->prefix.empty() && config::Snapshot().enable_remote_textures) {
        auto fetch=g_fetch.load();
        if (fetch && fetch(index->prefix,*row)) pending=digest;
    }
    return nullptr;
}

void ApplyAtlasOverrides(void* atlasPtr, const std::string& atlasName) {
    if (!metadata::IsUnityObjectAlive(atlasPtr) || atlasName.empty()) return;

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
