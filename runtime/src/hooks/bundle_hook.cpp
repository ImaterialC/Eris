#include "hooks/bundle_hook.h"

#include "core/config.h"
#include "core/logger.h"
#include "data/translation_store.h"
#include "hook/hook_engine.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"

#include <cstdint>
#include <string>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "core/text_utils.h"
#include "data/story_assets.h"

namespace eris::hooks::bundle {

namespace {

using namespace il2cpp;

using Str = Il2CppString*;
using Method = const MethodInfo*;
using SetMoviePathFn = void (*)(void*, Str, Method);
using PlayerSetFileFn = bool (*)(void*, void*, Str, int32_t, Method);
SetMoviePathFn o_SetMoviePath = nullptr;
PlayerSetFileFn o_PlayerSetFile = nullptr;

namespace fs = std::filesystem;
std::mutex mutex;
data::StoryAssets assets;
std::unordered_map<std::string, std::string> cache, crypt;
std::unordered_set<std::string> quarantine;
std::unordered_map<int, std::string> swapped;
std::unordered_set<void*> installed;
std::atomic<bool> safe{false};
bool parserReady = false;
std::atomic<bool> internalSync{false};
thread_local unsigned veto = 0;
thread_local bool loading = false;
struct Veto {
    bool active;
    explicit Veto(bool value) : active(value) { if (active) ++veto; }
    ~Veto() { if (active) --veto; }
};

template<class F>
bool Bind(Method method, F detour, F& original, const char* name) {
    auto address = api::GetMethodPointer(method);
    if (!address || !installed.insert(address).second) return false;
    return hook::Install(address, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&original), name);
}

std::string Key(Str value) {
    auto key = text::NormalizeSlashes(api::StringToUtf8(value));
    if (key.find('\0') != std::string::npos || key.find("..") != std::string::npos ||
        key.find("/./") != std::string::npos || key.find("//") != std::string::npos) return {};
    return key;
}

std::string Logical(const std::string& key) {
    if (key.empty()) return {};
    auto found = crypt.find(key);
    if (found != crypt.end()) return found->second;
    auto name = text::ToLowerAscii(key);
    if (name.find("a/") == 0 || name.find("b/") == 0) return name.substr(2);
    return name.find('/') == std::string::npos ? name : std::string{};
}

void Associate(std::unordered_map<std::string, std::string>& index,
               const std::string& path, const std::string& name) {
    if (path.empty()) return;
    auto [it, fresh] = index.emplace(path, name);
    if (!fresh && it->second != name) it->second.clear();
}

void Invalidate(Str value) {
    auto path = Key(value);
    if (path.empty()) return;
    std::lock_guard lock(mutex);
    cache.erase(path);
}

void ObservePath(Str dir, Str file, Str result) {
    auto path = Key(result);
    auto name = Key(file);
    if (path.empty() || name.empty() || veto) return;
    auto folder = Key(dir);
    if (dir && dir->length && folder.empty()) return;
    if (!folder.empty() && folder.back() != '/') folder += '/';
    std::lock_guard lock(mutex);
    auto key = Logical(folder + name);
    if (key.empty() && !crypt.count(folder + name) && crypt.count(name)) key = Logical(name);
    if (data::StoryAssetId(key))
        log::Info("[330] cache %s -> %s",key.c_str(),path.c_str());
    Associate(cache, path, key);
}

Str (*build4)(Str,bool,bool,bool,Method);
Str (*build5)(Str,Str,bool,bool,bool,Method);
Str (*prein1)(void*,Str,Method);
Str (*prein2)(void*,Str,Str,Method);
Str (*hashName)(Str,Method);
bool (*exists)(void*,Str,Method);
void (*removeFile)(Str,Method);
void (*removeByName[2])(void*,void*,Method);

Str Build4(Str name, bool pre, bool only, bool save, Method m) {
    api::Observed("BuildAssetLocalCachePath/4", nullptr);
    Veto guard(pre || only || save);
    auto result = build4(name,pre,only,save,m);
    if (save || pre) Invalidate(result);
    else ObservePath(nullptr,name,result);
    return result;
}

Str Build5(Str dir, Str file, bool pre, bool only, bool save, Method m) {
    api::Observed("BuildAssetLocalCachePath/5", nullptr);
    Veto guard(pre || only || save);
    auto result = build5(dir,file,pre,only,save,m);
    if (save || pre) Invalidate(result);
    else ObservePath(dir,file,result);
    return result;
}

// Flagless helpers can select preinstalled content. Only a nested flagged
// cache read can establish an association, never the mere existence query.
Str Prein1(void* self, Str name, Method m) {
    api::Observed("BuildAssetLocalCachePathPreinSupported/1",self);
    return prein1(self,name,m);
}
Str Prein2(void* self, Str dir, Str name, Method m) {
    api::Observed("BuildAssetLocalCachePathPreinSupported/2",self);
    return prein2(self,dir,name,m);
}
bool Exists(void* self, Str name, Method m) {
    api::Observed("AssetFileExists",self);
    Veto guard(true);
    return exists(self,name,m);
}
Str Crypt(Str name, Method m) {
    api::Observed("AssetNameToCryptAtRelease",nullptr);
    auto result = hashName(name,m);
    auto alias = Key(result), key = Key(name);
    if (!veto && !alias.empty() && !key.empty()) {
        std::lock_guard lock(mutex);
        auto name = Logical(key);
        if (data::StoryAssetId(name))
            log::Info("[330] crypt %s -> %s",name.c_str(),alias.c_str());
        Associate(crypt,alias,name);
    }
    return result;
}

bool Protected(Str name) {
    return name && data::TranslationStore::Instance().IsCustomBundlePath(api::StringToUtf8(name));
}
void Delete(Str path, Method m) {
    api::Observed("DeleteFile",nullptr);
    Veto guard(true);
    if (Protected(path)) {
        log::Warn("[330] Protected pack file from DeleteFile");
        return;
    }
    Invalidate(path);
    removeFile(path,m);
}
template<int I>
void DeleteNames(void* self, void* arg, Method m) {
    api::Observed(I ? "DeleteFileByAssetNameByList" : "DeleteFileByAssetName",self);
    Veto guard(true);
    if constexpr (I == 0) {
        if (Protected(static_cast<Str>(arg))) return;
    } else if (arg) {
        void* items = nullptr;
        int32_t count = 0;
        auto strings = api::GetClass("mscorlib.dll","System","String");
        if (metadata::ReadListHeader(arg,strings,&items,&count)) {
            auto names = static_cast<Str*>(metadata::ArrayData(items));
            for (int32_t i = 0; i < count; ++i) {
                if (Protected(names[i])) {
                    log::Warn("[330] Protected pack path in bulk delete");
                    return;
                }
            }
        }
    }
    removeByName[I](self,arg,m);
}

// Weak identities permit preloads without retaining abandoned lists or requests.
struct Identity { uintptr_t handle; std::string value; };
std::vector<Identity> parsed, requests, bundles, assetRequests, textures;
bool WeakAvailable() {
    return api::il2cpp_gchandle_new_weakref && api::il2cpp_gchandle_get_target && api::il2cpp_gchandle_free;
}
std::string Forget(std::vector<Identity>& table, void* obj) {
    std::string value;
    for (auto i = table.begin(); i != table.end();) {
        auto target = api::il2cpp_gchandle_get_target(i->handle);
        if (target && target != obj) { ++i; continue; }
        if (target) value = i->value;
        api::il2cpp_gchandle_free(i->handle);
        i = table.erase(i);
    }
    return value;
}
void Remember(std::vector<Identity>& table, void* obj, const std::string& value) {
    if (!obj || !WeakAvailable()) return;
    Forget(table,obj);
    if (table.size() >= (&table == &textures ? 4096u : 512u)) {
        api::il2cpp_gchandle_free(table.front().handle);
        table.erase(table.begin());
    }
    auto handle = api::il2cpp_gchandle_new_weakref(static_cast<Il2CppObject*>(obj),false);
    if (handle) table.push_back({handle,value});
}

thread_local StoryLoad* activeLoad = nullptr;

const std::string* ScriptFor(void* list) {
    if (list)
        for (const auto& item : parsed)
            if (api::il2cpp_gchandle_get_target(item.handle) == list) return &item.value;
    return nullptr;
}

void* (*parse)(void*,Il2CppArray*,Method);
void* Parse(void* self, Il2CppArray* bytes, Method m) {
    api::Observed("ConvertBinaryToCommandList",self);
    std::string digest;
    if (bytes && !bytes->bounds && bytes->max_length && bytes->max_length <= 32*1024*1024)
        digest = data::Sha256({static_cast<const char*>(metadata::ArrayData(bytes)),bytes->max_length});
    auto list = parse(self,bytes,m);
    if (activeLoad) activeLoad->Parsed(list ? digest : std::string{});
    log::Info("[330] parsed list=%p script=%s",list,digest.c_str());
    std::lock_guard lock(mutex);
    Remember(parsed,list,digest);
    return list;
}

std::string Lookup(const std::vector<Identity>& table, void* obj) {
    if (obj && WeakAvailable())
        for (auto it=table.rbegin(); it!=table.rend(); ++it)
            if (api::il2cpp_gchandle_get_target(it->handle)==obj) return it->value;
    return {};
}

void Tag(void* value, bool array, const std::string& scope) {
    if (!value || scope.empty() || !WeakAvailable()) return;
    auto tag = [&](void* obj) {
        if (obj && static_cast<Il2CppObject*>(obj)->klass == metadata::Layout().texture2DClass &&
            metadata::IsUnityObjectAlive(obj)) Remember(textures,obj,scope);
    };
    if (!array) return tag(value);
    auto a = static_cast<Il2CppArray*>(value);
    if (a->max_length > 65536) return;
    auto items = static_cast<void**>(metadata::ArrayData(a));
    for (size_t i=0; i<a->max_length; ++i) tag(items[i]);
}

template<int Route, bool Async, bool Array>
struct AssetLoad {
    inline static void* (*original)(void*,Str,void*,Method);
    static void* Loaded(void* self, Str name, void* type, Method method) {
        auto result = original(self,name,type,method);
        if (result && metadata::IsUnityObjectAlive(self)) {
            std::lock_guard lock(mutex);
            auto scope = Lookup(bundles,self);
            if constexpr (Async) {
                if (!scope.empty()) Remember(assetRequests,result,scope);
            } else Tag(result,Array,scope);
        }
        return result;
    }
    static void Install(Il2CppClass* ab, const char* name) {
        auto ret = Async ? "UnityEngine.AssetBundleRequest" :
                   Array ? "UnityEngine.Object[]" : "UnityEngine.Object";
        Bind(api::Resolve(ab,name,false,ret,{"System.String","System.Type"}),Loaded,original,name);
    }
};
template<bool Array>
struct RequestResult {
    inline static void* (*original)(void*,Method);
    static void* Read(void* self, Method method) {
        auto result = original(self,method);
        std::lock_guard lock(mutex);
        Tag(result,Array,Lookup(assetRequests,self));
        return result;
    }
};
void* (*loadAllAsync)(void*,void*,Method);
void* LoadedAllAsync(void* self, void* type, Method m) {
    auto request = loadAllAsync(self,type,m);
    if (request && metadata::IsUnityObjectAlive(self)) {
        std::lock_guard lock(mutex);
        auto scope = Lookup(bundles,self);
        if (!scope.empty()) Remember(assetRequests,request,scope);
    }
    return request;
}

void* (*loadAll)(void*,void*,Method);
void* LoadedAll(void* self, void* type, Method m) {
    auto result = loadAll(self,type,m);
    std::lock_guard lock(mutex);
    Tag(result,true,Lookup(bundles,self));
    return result;
}

void* (*getBundle)(void*,Method);
void* Complete(void* self, Method m) {
    auto bundle = getBundle(self,m);
    api::Observed("AssetBundleCreateRequest.get_assetBundle",self);
    std::lock_guard lock(mutex);
    auto key = Forget(requests,self);
    auto found = cache.find(key);
    if (found!=cache.end() && !found->second.empty() && metadata::IsUnityObjectAlive(bundle))
        Remember(bundles,bundle,found->second);
    if (!key.empty()) log::Info("[330] completed request=%p bundle=%p path=%s",self,bundle,key.c_str());
    return bundle;
}

struct Loading {
    Loading() { loading = true; }
    ~Loading() { loading = false; }
};

template<bool Async, class Call>
void* Load(Str path, uint32_t crc, uint64_t offset, Call invoke) {
    if (loading) return invoke(path,crc);
    Loading scope;
    if (!path || veto || offset) return invoke(path,crc);
    auto key = Key(path);
    if (key.empty() || Protected(path)) return invoke(path,crc);
    std::string name;
    bool blocked = false;
    {
        std::lock_guard lock(mutex);
        auto found = cache.find(key);
        if (found != cache.end()) name = found->second;
        blocked = quarantine.count(name);
    }
    const bool numeric = data::StoryAssetId(name) != 0;
    if (numeric)
        log::Info("[330] %s read %s -> %s",Async ? "async" : "sync",name.c_str(),key.c_str());
    // A returned request belongs to Unity. Observe its actual completion until
    // a game-level retry owner has been verified for late null results.
    if constexpr (Async) {
        auto request = invoke(path,crc);
        if (numeric) log::Info("[330] original %s request=%p",name.c_str(),request);
        if (request && getBundle && !name.empty()) {
            std::lock_guard lock(mutex);
            Remember(requests,request,key);
        }
        return request;
    }

    auto observe = [&](void* bundle) {
        if (!name.empty() && metadata::IsUnityObjectAlive(bundle)) {
            std::lock_guard lock(mutex);
            Remember(bundles,bundle,name);
        }
        return bundle;
    };
    auto original = [&] { return observe(invoke(path,crc)); };
    const auto cfg = config::Snapshot();
    if (!safe || blocked || !cfg.enable_bundle_redirection) return original();
    auto asset = assets.find(name);
    std::string replacement;
    if (numeric) {
        if (!cfg.enable_story_translation || !cfg.enable_story_bundle_swap || !parserReady ||
            asset == assets.end() || !asset->second.Verify()) return original();
        replacement = asset->second.path;
    } else {
        auto& store = data::TranslationStore::Instance();
        if (name.empty() || !store.HasBundleOverride(name,replacement)) return original();
    }
    std::error_code ec;
    if (!fs::is_regular_file(key,ec) || ec || !fs::is_regular_file(replacement,ec) || ec)
        return original();
    auto selected = api::Utf8ToString(replacement);
    if (!selected) return original();
    auto result = invoke(selected,0);
    {
        std::lock_guard lock(mutex);
        if (!result) {
            quarantine.insert(name);
            if (numeric) {
                auto file = fs::path(replacement).filename();
                quarantine.insert(file.string());
                quarantine.insert(file.stem().string());
            }
        }
        else if (numeric) swapped[asset->second.id] = asset->second.script;
    }
    log::Info("[330] sync %s bundle=%p %s",name.c_str(),result,result ? "selected" : "retry original");
    return result ? observe(result) : original();
}

// Prefer the verified internal sync boundary. The async observation scope
// covers the entire public call so even a nested sync load stays native.
template<bool Async, int Arity>
struct Loader {
    inline static void* (*one)(Str,Method);
    inline static void* (*two)(Str,uint32_t,Method);
    inline static void* (*three)(Str,uint32_t,uint64_t,Method);
    inline static const char* label;
    static void* One(Str path, Method m) {
        api::Observed(label,nullptr);
        if (!Async && Arity != 0 && internalSync) return one(path,m);
        return Load<Async>(path,0,0,[&](Str p,uint32_t){ return one(p,m); });
    }
    static void* Two(Str path, uint32_t crc, Method m) {
        api::Observed(label,nullptr);
        if (!Async && Arity != 0 && internalSync) return two(path,crc,m);
        return Load<Async>(path,crc,0,[&](Str p,uint32_t c){ return two(p,c,m); });
    }
    static void* Three(Str path, uint32_t crc, uint64_t offset, Method m) {
        api::Observed(label,nullptr);
        if (!Async && Arity != 0 && internalSync) return three(path,crc,offset,m);
        return Load<Async>(path,crc,offset,[&](Str p,uint32_t c){ return three(p,c,offset,m); });
    }
    static void Install(Il2CppClass* owner, const char* name, const char* route) {
        label = route;
        auto ret = Async ? "UnityEngine.AssetBundleCreateRequest" : "UnityEngine.AssetBundle";
        if constexpr (Arity == 1)
            Bind(api::Resolve(owner,name,true,ret,{"System.String"}),One,one,label);
        else if constexpr (Arity == 2)
            Bind(api::Resolve(owner,name,true,ret,{"System.String","System.UInt32"}),Two,two,label);
        else {
            bool bound = Bind(api::Resolve(owner,name,true,ret,{"System.String","System.UInt32","System.UInt64"}),
                              Three,three,label);
            if constexpr (!Async && Arity == 0) internalSync = bound;
        }
    }
};

void Hook_SetMoviePath(void* self, Il2CppString* value, const void* method) {
    if (config::Snapshot().enable_bundle_redirection && value && value->length > 0) {
        const std::string pathUtf8 = api::StringToUtf8(value);
        std::string overridePath;
        if (data::TranslationStore::Instance().HasBundleOverride(pathUtf8, overridePath)) {
            log::Debug("[Bundle] CriManaMovieMaterial redirect '%s' -> '%s'.",
                       pathUtf8.c_str(), overridePath.c_str());
            if (Il2CppString* replaced = api::Utf8ToString(overridePath)) {
                value = replaced;
            }
        }
    }
    if (o_SetMoviePath) o_SetMoviePath(self, value, method);
}

bool Hook_PlayerSetFile(void* self, void* binder, Il2CppString* moviePath,
                        int32_t setMode, const void* method) {
    if (config::Snapshot().enable_bundle_redirection && moviePath && moviePath->length > 0) {
        const std::string pathUtf8 = api::StringToUtf8(moviePath);
        std::string overridePath;
        if (data::TranslationStore::Instance().HasBundleOverride(pathUtf8, overridePath)) {
            log::Debug("[Bundle] CriMana.Player.SetFile redirect '%s' -> '%s'.",
                       pathUtf8.c_str(), overridePath.c_str());
            if (Il2CppString* replaced = api::Utf8ToString(overridePath)) {
                moviePath = replaced;
            }
        }
    }
    return o_PlayerSetFile ? o_PlayerSetFile(self, binder, moviePath, setMode, method) : false;
}

}  // namespace

StoryLoad::StoryLoad(void* manager, int32_t story, bool inner)
    : parent(activeLoad), owner(manager), id(story), immediate(inner) {
    activeLoad = this;
    if (parent) ++parent->children;
}

StoryLoad::~StoryLoad() { activeLoad = parent; }

void StoryLoad::Finish(void* list) {
    if (!list || !owner || id <= 0) return;
    std::lock_guard lock(mutex);
    auto known = ScriptFor(list);
    if (immediate) {
        // Tutorial loads can return a copy at BOTH manager boundaries.
        if (children || parses != 1 || digest.empty() || (known && *known != digest)) return;
        if (!known) {
            Remember(parsed,list,digest);
            if (!ScriptFor(list)) return;
            log::Info("[330] inherited immediate script id=%d manager=%p list=%p",id,owner,list);
        }
        if (parent && !parent->immediate && parent->owner == owner && parent->id == id)
            parent->digest = digest;
        return;
    }
    // Never replace direct parser evidence or infer a source from the ID alone.
    if (known || children != 1 || parses || digest.empty()) return;
    Remember(parsed,list,digest);
    if (ScriptFor(list))
        log::Info("[330] inherited script id=%d manager=%p list=%p",id,owner,list);
}

Source Classify(int32_t id, void* list) {
    std::lock_guard lock(mutex);
    auto hit = swapped.find(id);
    if (auto known = ScriptFor(list); known && !known->empty()) {
        const auto& script = *known;
        if (hit != swapped.end() && hit->second == script) return Source::Replacement;
        for (const auto& entry : swapped)
            if (entry.second == script) return Source::Unknown;
        return Source::Original;
    }
    return hit == swapped.end() ? Source::Original : Source::Unknown;
}

std::string TextureScope(void* texture) {
    std::lock_guard lock(mutex);
    return Lookup(textures,texture);
}

bool Install() {
    auto manager = api::GetClass("Assembly-CSharp.dll","Cute","AssetManager");
    auto ab = metadata::Layout().assetBundleClass;
    constexpr auto str = "System.String";
    constexpr auto flag = "System.Boolean";
    constexpr auto none = "System.Void";
    assets = data::IndexStoryAssets(config::GetTranslationsDirectory());
    // Builders never expose an override to the cache manager. Inventory all
    // deletion names, but only count reachable file sinks for this gate.
    api::Inventory(manager,"Delete");
    int count = api::Inventory(manager,"DeleteFile");
    int guards = 0;
    if (Bind(api::Resolve(manager,"DeleteFile",true,none,{str}),Delete,removeFile,"DeleteFile")) ++guards;
    if (Bind(api::Resolve(manager,"DeleteFileByAssetName",false,none,{str}),DeleteNames<0>,
             removeByName[0],"DeleteFileByAssetName")) ++guards;
    if (Bind(api::Resolve(manager,"DeleteFileByAssetNameByList",false,none,{"System.Collections.Generic.List<System.String>"}),
             DeleteNames<1>,removeByName[1],"DeleteFileByAssetNameByList")) ++guards;

    Bind(api::Resolve(manager,"BuildAssetLocalCachePath",true,str,{str,flag,flag,flag}),Build4,build4,"BuildCache/4");
    Bind(api::Resolve(manager,"BuildAssetLocalCachePath",true,str,{str,str,flag,flag,flag}),Build5,build5,"BuildCache/5");
    Bind(api::Resolve(manager,"BuildAssetLocalCachePathPreinSupported",false,str,{str}),Prein1,prein1,"Prein/1");
    Bind(api::Resolve(manager,"BuildAssetLocalCachePathPreinSupported",false,str,{str,str}),Prein2,prein2,"Prein/2");
    Bind(api::Resolve(manager,"AssetNameToCryptAtRelease",true,str,{str}),Crypt,hashName,"AssetNameToCryptAtRelease");
    Bind(api::Resolve(manager,"AssetFileExists",false,flag,{str}),Exists,exists,"AssetFileExists");
    // Do not hook PreinAssetFileExists: it is an 8-byte stub immediately
    // preceding AssetNameToCryptAtRelease, and Build4/Build5 already veto pre=true.

    auto parser = api::GetClass("Assembly-CSharp.dll","Elements","Parser");
    auto convert = api::Resolve(parser,"ConvertBinaryToCommandList",false,
        "System.Collections.Generic.List<Elements.CommandStruct>",{"System.Byte[]"});
    parserReady = WeakAvailable() && Bind(convert,Parse,parse,"Parser.ConvertBinaryToCommandList");
    auto request = api::GetClass("UnityEngine.AssetBundleModule.dll","UnityEngine","AssetBundleCreateRequest");
    api::Inventory(request,"get_assetBundle_Injected");
    Bind(api::Resolve(request,"get_assetBundle",false,"UnityEngine.AssetBundle",{}),Complete,getBundle,"Request.get_assetBundle");
    if (WeakAvailable()) {
        AssetLoad<0,false,false>::Install(ab,"LoadAsset");
        AssetLoad<1,false,false>::Install(ab,"LoadAsset_Internal");
        AssetLoad<2,false,true>::Install(ab,"LoadAssetWithSubAssets_Internal");
        AssetLoad<6,false,true>::Install(ab,"LoadAssetWithSubAssets");
        Bind(api::Resolve(ab,"LoadAllAssetsAsync",false,"UnityEngine.AssetBundleRequest",{"System.Type"}),
             LoadedAllAsync,loadAllAsync,"LoadAllAssetsAsync");
        AssetLoad<3,true,false>::Install(ab,"LoadAssetAsync");
        AssetLoad<4,true,false>::Install(ab,"LoadAssetAsync_Internal");
        AssetLoad<5,true,true>::Install(ab,"LoadAssetWithSubAssetsAsync_Internal");
        Bind(api::Resolve(ab,"LoadAllAssets",false,"UnityEngine.Object[]",{"System.Type"}),
             LoadedAll,loadAll,"LoadAllAssets");
        auto ar = api::GetClass("UnityEngine.AssetBundleModule.dll","UnityEngine","AssetBundleRequest");
        Bind(api::Resolve(ar,"get_asset",false,"UnityEngine.Object",{}),
             RequestResult<false>::Read,RequestResult<false>::original,"Request.asset");
        Bind(api::Resolve(ar,"get_allAssets",false,"UnityEngine.Object[]",{}),
             RequestResult<true>::Read,RequestResult<true>::original,"Request.allAssets");
    }
    api::Inventory(ab,"LoadFromFile_Internal_Injected");
    api::Inventory(ab,"LoadFromFileAsync_Internal_Injected");
    Loader<false,0>::Install(ab,"LoadFromFile_Internal","LoadFromFile_Internal");
    Loader<true,0>::Install(ab,"LoadFromFileAsync_Internal","LoadFromFileAsync_Internal");
    if (!internalSync) {
        Loader<false,1>::Install(ab,"LoadFromFile","LoadFromFile/1");
        Loader<false,2>::Install(ab,"LoadFromFile","LoadFromFile/2");
        Loader<false,3>::Install(ab,"LoadFromFile","LoadFromFile/3");
    }
    Loader<true,1>::Install(ab,"LoadFromFileAsync","LoadFromFileAsync/1");
    Loader<true,2>::Install(ab,"LoadFromFileAsync","LoadFromFileAsync/2");
    Loader<true,3>::Install(ab,"LoadFromFileAsync","LoadFromFileAsync/3");
    safe = count == guards;
    log::Info("[330] guarded delete routes %d/%d parser=%d sync opt-in=%d async observe only",
              guards,count,int(parserReady),int(config::Snapshot().enable_story_bundle_swap));

    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "CriWare", "CriManaMovieMaterial", "set_moviePath", 1),
                  reinterpret_cast<void*>(&Hook_SetMoviePath),
                  reinterpret_cast<void**>(&o_SetMoviePath),
                  "CriWare.CriManaMovieMaterial.set_moviePath");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "CriMana", "Player", "SetFile", 3),
                  reinterpret_cast<void*>(&Hook_PlayerSetFile),
                  reinterpret_cast<void**>(&o_PlayerSetFile),
                  "CriMana.Player.SetFile");

    return true;
}

}  // namespace eris::hooks::bundle
