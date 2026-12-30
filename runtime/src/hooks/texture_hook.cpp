#include "hooks/texture_hook.h"

#include "core/config.h"
#include "core/logger.h"
#include "hook/hook_engine.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"
#include "unity/texture_manager.h"

#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace eris::hooks::texture {

namespace {

using namespace il2cpp;

using UISpriteGetMaterialFn = void* (*)(void* self, const void* method);
using UISpriteSetAtlasFn = void (*)(void* self, void* atlas, const void* method);
using UISpriteGetAtlasFn = void* (*)(void* self, const void* method);
using UIAtlasGetTextureFn = void* (*)(void* atlas, const void* method);
using UIAtlasGetMaterialFn = void* (*)(void* atlas, const void* method);
using UITextureSetTextureFn = void (*)(void* self, void* tex, const void* method);
using UITextureGetTextureFn = void* (*)(void* self, const void* method);
using MaterialSetTextureFn = void (*)(void* self, void* tex, const void* method);
using MaterialGetTextureFn = void* (*)(void* self, const void* method);
using GetObjectNameFn = Il2CppString* (*)(void* obj, const void* method);

UISpriteGetMaterialFn o_UISprite_get_material = nullptr;
UISpriteSetAtlasFn o_UISprite_set_atlas = nullptr;
UISpriteGetAtlasFn p_UISprite_get_atlas = nullptr;
UIAtlasGetTextureFn p_Atlas_get_texture = nullptr;
UIAtlasGetMaterialFn p_Atlas_get_material = nullptr;
UITextureSetTextureFn o_UITexture_set_mainTexture = nullptr;
UITextureGetTextureFn o_UITexture_get_mainTexture = nullptr;
const MethodInfo* widgetMarkChanged = nullptr;
MaterialSetTextureFn o_Material_set_mainTexture = nullptr;
MaterialSetTextureFn p_Material_set_mainTexture = nullptr;
MaterialGetTextureFn p_Material_get_mainTexture = nullptr;
GetObjectNameFn p_Object_get_name = nullptr;

using SetName = void (*)(void*,Il2CppString*,void*,const void*);
using SetId = void (*)(void*,int,void*,const void*);
using GetId = void* (*)(void*,int,const void*);
using PropertyId = int (*)(Il2CppString*,const void*);
SetName setName = nullptr;
SetId setId = nullptr;
GetId getId = nullptr;
PropertyId propertyId = nullptr;

thread_local bool mainThread = false, busy = false;
struct Guard {
    bool active = mainThread && !busy && config::Snapshot().enable_texture_replacement;
    Guard() { if (active) busy=true; }
    ~Guard() { if (active) busy=false; }
};

enum class Slot { Widget, Main, Atlas, Property };
struct Binding {
    uintptr_t owner, texture;
    Slot slot;
    int id;
    std::string sha;
};
std::vector<Binding> bindings;
std::mutex readyMutex;
std::unordered_set<std::string> ready;
bool reset = false;

bool Alive(void* obj) { return obj && metadata::IsUnityObjectAlive(obj); }
void* Target(uintptr_t handle) { return api::il2cpp_gchandle_get_target(handle); }
void Release(Binding& b) {
    if (b.owner) api::il2cpp_gchandle_free(b.owner);
    if (b.texture) api::il2cpp_gchandle_free(b.texture);
}
void Track(void* owner, void* texture, Slot slot, int id, const std::string& sha) {
    if (!api::il2cpp_gchandle_get_target || !api::il2cpp_gchandle_new_weakref ||
        !api::il2cpp_gchandle_free || sha.empty()) return;
    for (auto it=bindings.begin(); it!=bindings.end();) {
        auto prior=Target(it->owner);
        if (!Alive(prior) || !Alive(Target(it->texture)) ||
            (prior==owner && it->slot==slot && it->id==id)) {
            if (prior==owner && it->slot==slot && it->id==id &&
                it->sha==sha && Target(it->texture)==texture) return;
            Release(*it);
            it=bindings.erase(it);
        } else ++it;
    }
    if (bindings.size()>=1024) return;
    auto weak=[](void* p){return api::il2cpp_gchandle_new_weakref(static_cast<Il2CppObject*>(p),false);};
    Binding b{weak(owner),weak(texture),slot,id,sha};
    if (b.owner && b.texture) {
        bindings.push_back(b);
        log::Info("[Texture] pending sha=%.12s slot=%d",sha.c_str(),static_cast<int>(slot));
    }
    else Release(b);
}

std::string Name(void* obj) {
    if (!Alive(obj) || !p_Object_get_name) return {};
    auto s=api::StringToUtf8(p_Object_get_name(obj,nullptr));
    auto pos=s.rfind("(Clone)");
    if (pos!=s.npos) s.erase(pos);
    return s;
}
void* AtlasMaterial(void* atlas) {
    if (!Alive(atlas)) return nullptr;
    if (p_Atlas_get_material) return p_Atlas_get_material(atlas,nullptr);
    const auto& field=metadata::Layout().uiAtlas_material;
    return field ? *field.Ptr<void*>(atlas) : nullptr;
}
void ProcessAtlas(void* atlas, void* expected=nullptr) {
    auto mat=AtlasMaterial(atlas);
    auto set=o_Material_set_mainTexture ? o_Material_set_mainTexture : p_Material_set_mainTexture;
    if (!Alive(mat) || !set) return;
    auto tex=p_Material_get_mainTexture ? p_Material_get_mainTexture(mat,nullptr) :
             p_Atlas_get_texture ? p_Atlas_get_texture(atlas,nullptr) : nullptr;
    if (!Alive(tex) || (expected && tex!=expected)) return;
    auto name=Name(tex), alias=Name(atlas);
    if (!unity::textures::HasReplacement(name,true)) name=alias;
    std::string sha;
    auto rep=unity::textures::GetReplacementTexture(name,true,tex,false,sha);
    if (Alive(rep) && rep!=tex && Alive(mat) && Alive(atlas)) {
        set(mat,rep,nullptr);
        unity::textures::ApplyAtlasOverrides(atlas,name);
        if (alias!=name) unity::textures::ApplyAtlasOverrides(atlas,alias);
    } else if (!sha.empty()) Track(atlas,tex,Slot::Atlas,0,sha);
}
int PropertySlot(int id) {
    if (!propertyId) return -1;
    static auto main = [] {
        auto key = api::Utf8ToString("_MainTex");
        return key ? propertyId(key,nullptr) : -1;
    }();
    static auto alpha = [] {
        auto key = api::Utf8ToString("_AlphaTex");
        return key ? propertyId(key,nullptr) : -1;
    }();
    if (main == alpha || id == -1) return -1;
    return id == main ? 0 : id == alpha ? 1 : -1;
}
void* Swap(void* owner, void* tex, Slot slot, int id=0) {
    if (!Alive(owner) || !Alive(tex)) return tex;
    auto name=Name(tex);
    const int property = slot==Slot::Property ? PropertySlot(id) : 0;
    if (property < 0) return tex;
    const bool secondary = property == 1;
    bool atlas=!secondary && unity::textures::IsAtlas(name,tex);
    // UV metadata and its bitmap must be applied together by ProcessAtlas.
    if (atlas && slot!=Slot::Widget && unity::textures::NeedsAtlasOwner(name)) return tex;
    std::string sha;
    auto rep=unity::textures::GetReplacementTexture(name,atlas,
                                                    tex,secondary,sha);
    if (Alive(rep)) return rep;
    if (!sha.empty()) Track(owner,tex,slot,id,sha);
    return tex;
}

void Hook_UISprite_set_atlas(void* self, void* atlas, const void* method) {
    Guard guard;
    if (guard.active && Alive(self)) ProcessAtlas(atlas);
    if (o_UISprite_set_atlas) o_UISprite_set_atlas(self,atlas,method);
}
void* Hook_UISprite_get_material(void* self, const void* method) {
    Guard guard;
    auto mat=o_UISprite_get_material ? o_UISprite_get_material(self,method) : nullptr;
    if (guard.active && Alive(self) && Alive(mat)) {
        const auto& field=metadata::Layout().uiSprite_atlas;
        auto atlas=p_UISprite_get_atlas ? p_UISprite_get_atlas(self,nullptr) :
                   field ? *field.Ptr<void*>(self) : nullptr;
        ProcessAtlas(atlas);
    }
    return mat;
}
void Hook_UITexture_set_mainTexture(void* self, void* tex, const void* method) {
    Guard guard;
    if (guard.active) tex=Swap(self,tex,Slot::Widget);
    if (o_UITexture_set_mainTexture) o_UITexture_set_mainTexture(self,tex,method);
}
void* Hook_UITexture_get_mainTexture(void* self, const void* method) {
    Guard guard;
    auto tex=o_UITexture_get_mainTexture ? o_UITexture_get_mainTexture(self,method) : nullptr;
    return guard.active ? Swap(self,tex,Slot::Widget) : tex;
}
void Hook_Material_set_mainTexture(void* self, void* tex, const void* method) {
    Guard guard;
    if (guard.active) tex=Swap(self,tex,Slot::Main);
    if (o_Material_set_mainTexture) o_Material_set_mainTexture(self,tex,method);
}
void HookName(void* self,Il2CppString* key,void* tex,const void* method) {
    Guard guard;
    if (guard.active && key && propertyId && Alive(self) && Alive(tex)) tex=Swap(self,tex,Slot::Property,propertyId(key,nullptr));
    if (setName) setName(self,key,tex,method);
}
void HookId(void* self,int key,void* tex,const void* method) {
    Guard guard;
    if (guard.active) tex=Swap(self,tex,Slot::Property,key);
    if (setId) setId(self,key,tex,method);
}
void Refresh(const Binding& b) {
    auto owner=Target(b.owner), tex=Target(b.texture);
    auto report=[&](const char* result) {
        log::Info("[Texture] refresh sha=%.12s slot=%d result=%s",b.sha.c_str(),static_cast<int>(b.slot),result);
    };
    if (!Alive(owner) || !Alive(tex)) return report("expired");
    if (b.slot==Slot::Atlas) return ProcessAtlas(owner,tex);
    if (b.slot==Slot::Property) {
        if (!getId || !setId || getId(owner,b.id,nullptr)!=tex) return report("unbound");
        auto rep=Swap(owner,tex,b.slot,b.id);
        if (rep==tex || !Alive(owner)) return report("unavailable");
        setId(owner,b.id,rep,nullptr);
        return report(Alive(owner) && getId(owner,b.id,nullptr)==rep ? "applied" : "readback_failed");
    }
    auto get=b.slot==Slot::Widget ? o_UITexture_get_mainTexture : p_Material_get_mainTexture;
    auto set=b.slot==Slot::Widget ? o_UITexture_set_mainTexture : o_Material_set_mainTexture;
    if (!get || !set || get(owner,nullptr)!=tex) return report("unbound");
    auto rep=Swap(owner,tex,b.slot);
    if (rep==tex || !Alive(owner)) return report("unavailable");
    set(owner,rep,nullptr);
    if (!Alive(owner) || get(owner,nullptr)!=rep) return report("readback_failed");
    // The panel may already have batched the stock texture while the PNG was in flight.
    if (b.slot==Slot::Widget && widgetMarkChanged && api::il2cpp_runtime_invoke) {
        Il2CppObject* error=nullptr;
        api::il2cpp_runtime_invoke(widgetMarkChanged,static_cast<Il2CppObject*>(owner),nullptr,&error);
        if (error) return report("dirty_failed");
    }
    report("applied");
}
}  // namespace

void ClearCache() {
    std::lock_guard lock(readyMutex);
    reset=mainThread && !bindings.empty();
}
void Ready(std::string sha) {
    std::lock_guard lock(readyMutex);
    ready.insert(std::move(sha));
}
void MarkMainThread() { mainThread=true; }
void Tick() {
    MarkMainThread();
    if (busy) return;
    std::unordered_set<std::string> done;
    bool clear;
    {
        std::lock_guard lock(readyMutex);
        if (!reset && ready.empty()) return;
        clear=reset;
        reset=false;
        done.swap(ready);
    }
    Guard guard;
    std::vector<Binding> work;
    for (auto it=bindings.begin(); it!=bindings.end();) {
        if (clear || done.count(it->sha)) {
            work.push_back(std::move(*it));
            it=bindings.erase(it);
        } else ++it;
    }
    for (auto& b:work) {
        if (guard.active && (!clear || done.count(b.sha))) Refresh(b);
        Release(b);
    }
}

bool Install() {
    unity::textures::Init();
    auto material=api::GetClass("UnityEngine.CoreModule.dll","UnityEngine","Material");
    auto shader=api::GetClass("UnityEngine.CoreModule.dll","UnityEngine","Shader");
    auto addr=[](const MethodInfo* m){ return m ? api::GetMethodPointer(m) : nullptr; };
    if (shader) propertyId=reinterpret_cast<PropertyId>(addr(api::Resolve(
        shader,"PropertyToID",true,"System.Int32",{"System.String"})));
    if (material) {
        getId=reinterpret_cast<GetId>(addr(api::Resolve(material,"GetTexture",false,
                                                     "UnityEngine.Texture",{"System.Int32"})));
        auto id=addr(api::Resolve(material,"SetTexture",false,"System.Void",{"System.Int32","UnityEngine.Texture"}));
        auto name=addr(api::Resolve(material,"SetTexture",false,"System.Void",{"System.String","UnityEngine.Texture"}));
        if (id && id!=name) hook::Install(id,reinterpret_cast<void*>(&HookId),
            reinterpret_cast<void**>(&setId),"Material.SetTexture(int)");
        if (name && name!=id && propertyId) hook::Install(name,reinterpret_cast<void*>(&HookName),
            reinterpret_cast<void**>(&setName),"Material.SetTexture(string)");
    }

    p_Material_get_mainTexture = reinterpret_cast<MaterialGetTextureFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Material", "get_mainTexture", 0));
    p_Material_set_mainTexture = reinterpret_cast<MaterialSetTextureFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Material", "set_mainTexture", 1));
    p_Object_get_name = reinterpret_cast<GetObjectNameFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "get_name", 0));
    p_Atlas_get_texture = reinterpret_cast<UIAtlasGetTextureFn>(
        api::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_texture", 0));
    p_UISprite_get_atlas = reinterpret_cast<UISpriteGetAtlasFn>(
        api::GetMethodAddr("Assembly-CSharp.dll", "", "UISprite", "get_atlas", 0));
    p_Atlas_get_material = reinterpret_cast<UIAtlasGetMaterialFn>(
        api::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_spriteMaterial", 0));
    if (!p_Atlas_get_material) {
        p_Atlas_get_material = reinterpret_cast<UIAtlasGetMaterialFn>(
            api::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_material", 0));
    }

    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "", "UISprite", "set_atlas", 1),
                  reinterpret_cast<void*>(&Hook_UISprite_set_atlas),
                  reinterpret_cast<void**>(&o_UISprite_set_atlas), "UISprite.set_atlas");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "", "UISprite", "get_material", 0),
                  reinterpret_cast<void*>(&Hook_UISprite_get_material),
                  reinterpret_cast<void**>(&o_UISprite_get_material), "UISprite.get_material");
    if (auto widget=api::GetClass("Assembly-CSharp.dll","","UITexture"))
        widgetMarkChanged=api::Resolve(widget,"MarkAsChanged",false,"System.Void",{});
    // If only one accessor was hooked, Refresh still needs its unhooked counterpart.
    auto setter=api::GetMethodAddr("Assembly-CSharp.dll", "", "UITexture", "set_mainTexture", 1);
    auto getter=api::GetMethodAddr("Assembly-CSharp.dll", "", "UITexture", "get_mainTexture", 0);
    if (!hook::Install(setter,reinterpret_cast<void*>(&Hook_UITexture_set_mainTexture),
                       reinterpret_cast<void**>(&o_UITexture_set_mainTexture), "UITexture.set_mainTexture"))
        o_UITexture_set_mainTexture=reinterpret_cast<UITextureSetTextureFn>(setter);
    if (!hook::Install(getter,reinterpret_cast<void*>(&Hook_UITexture_get_mainTexture),
                       reinterpret_cast<void**>(&o_UITexture_get_mainTexture), "UITexture.get_mainTexture"))
        o_UITexture_get_mainTexture=reinterpret_cast<UITextureGetTextureFn>(getter);
    hook::Install(api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Material", "set_mainTexture", 1),
                  reinterpret_cast<void*>(&Hook_Material_set_mainTexture),
                  reinterpret_cast<void**>(&o_Material_set_mainTexture), "Material.set_mainTexture");
    return true;
}

}  // namespace eris::hooks::texture
