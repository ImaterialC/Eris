#include "unity/thumbnail.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"
#include <cstring>

namespace eris::unity::textures {
namespace {
using namespace il2cpp;
using Method = const MethodInfo*;
Il2CppClass* Class(const char* name) {
    return api::GetClass("UnityEngine.CoreModule.dll","UnityEngine",name);
}

// Use managed invocation for overloaded APIs and Rect by value. A stripped
// overload or a managed exception must never select a different ABI.
struct Calls {
    Il2CppClass* rt = Class("RenderTexture");
    Il2CppClass* tex = metadata::Layout().texture2DClass;
    Method width = api::Resolve(Class("Texture"),"get_width",false,"System.Int32",{});
    Method height = api::Resolve(Class("Texture"),"get_height",false,"System.Int32",{});
    Method active = api::Resolve(rt,"get_active",true,"UnityEngine.RenderTexture",{});
    Method set = api::Resolve(rt,"set_active",true,"System.Void",{"UnityEngine.RenderTexture"});
    Method get = api::Resolve(rt,"GetTemporary",true,"UnityEngine.RenderTexture",
                              {"System.Int32","System.Int32","System.Int32","UnityEngine.RenderTextureFormat"});
    Method release = api::Resolve(rt,"ReleaseTemporary",true,"System.Void",{"UnityEngine.RenderTexture"});
    Method blit = api::Resolve(Class("Graphics"),"Blit",true,"System.Void",
                               {"UnityEngine.Texture","UnityEngine.RenderTexture"});
    Method ctor = api::Resolve(tex,".ctor",false,"System.Void",{"System.Int32","System.Int32"});
    Method read = api::Resolve(tex,"ReadPixels",false,"System.Void",
                               {"UnityEngine.Rect","System.Int32","System.Int32","System.Boolean"});
    Method pixels = api::Resolve(tex,"GetPixels32",false,"UnityEngine.Color32[]",{"System.Int32"});
    Method destroy = api::Resolve(Class("Object"),"Destroy",true,"System.Void",{"UnityEngine.Object"});
    bool Ready() const {
        return active && set && get && release && blit && ctor && read && pixels && destroy &&
               api::il2cpp_runtime_invoke && api::il2cpp_object_new && tex;
    }
};
const Calls& Methods() { static const Calls calls; return calls; }
Il2CppObject* Invoke(Method method, void* self, std::initializer_list<void*> params, bool& ok) {
    if (!ok || !method || !api::il2cpp_runtime_invoke) { ok=false; return nullptr; }
    Il2CppObject* error = nullptr;
    auto value = api::il2cpp_runtime_invoke(method,self,const_cast<void**>(params.begin()),&error);
    ok = !error;
    return ok ? value : nullptr;
}
struct Cleanup {
    const Calls& c;
    void* previous;
    void* temporary;
    void* scratch = nullptr;
    ~Cleanup() {
        bool ok = true;
        Invoke(c.set,nullptr,{metadata::IsUnityObjectAlive(previous) ? previous : nullptr},ok);
        ok = true;
        if (metadata::IsUnityObjectAlive(temporary)) Invoke(c.release,nullptr,{temporary},ok);
        ok = true;
        if (metadata::IsUnityObjectAlive(scratch)) Invoke(c.destroy,nullptr,{scratch},ok);
    }
};
}  // namespace

bool Dimensions(void* texture, int& width, int& height) {
    if (!metadata::IsUnityObjectAlive(texture) || !api::il2cpp_object_unbox ||
        static_cast<Il2CppObject*>(texture)->klass != metadata::Layout().texture2DClass) return false;
    auto read = [&](Method method) {
        bool ok = true;
        auto box = Invoke(method,texture,{},ok);
        auto p = box ? static_cast<int*>(api::il2cpp_object_unbox(box)) : nullptr;
        return p ? *p : 0;
    };
    width = read(Methods().width);
    height = read(Methods().height);
    return width > 0 && height > 0;
}

bool ReadThumbnail(void* texture, data::Sig8& pixels) {
    const auto& c = Methods();
    if (!metadata::IsUnityObjectAlive(texture) || !c.Ready()) return false;
    bool ok = true;
    auto previous = Invoke(c.active,nullptr,{},ok);
    if (!ok || (previous && !metadata::IsUnityObjectAlive(previous))) return false;
    int eight=8, zero=0, argb32=0;
    auto rt = Invoke(c.get,nullptr,{&eight,&eight,&zero,&argb32},ok);
    if (!metadata::IsUnityObjectAlive(rt)) return false;
    Cleanup cleanup{c,previous,rt};
    cleanup.scratch = api::il2cpp_object_new(c.tex);
    if (!cleanup.scratch) return false;
    Invoke(c.ctor,cleanup.scratch,{&eight,&eight},ok);
    if (!ok || !metadata::IsUnityObjectAlive(cleanup.scratch)) return false;
    Invoke(c.blit,nullptr,{texture,rt},ok);
    Invoke(c.set,nullptr,{rt},ok);
    float rect[] = {0,0,8,8};
    bool mipmaps = false;
    Invoke(c.read,cleanup.scratch,{rect,&zero,&zero,&mipmaps},ok);
    auto array = reinterpret_cast<Il2CppArray*>(Invoke(c.pixels,cleanup.scratch,{&zero},ok));
    if (!ok || !array || array->max_length!=64) return false;
    auto bytes = static_cast<uint8_t*>(metadata::ArrayData(array));
    if (!bytes) return false;
    for (int y=0; y<8; ++y) std::memcpy(&pixels[y*32],bytes+(7-y)*32,32);
    return true;
}
}  // namespace eris::unity::textures
