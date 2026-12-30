#include "unity/thumbnail.h"
#include "core/logger.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"
#include <cstring>

namespace eris::unity::textures {
namespace {
using namespace il2cpp;
Il2CppClass* Class(const char* name) {
    return api::GetClass("UnityEngine.CoreModule.dll","UnityEngine",name);
}

// Each overload consumes a prefix of the same argument vector. Resolve exact
// types, including enum vs int, before invoking any managed method.
struct Call {
    const MethodInfo* method = nullptr;
    std::string label;
    Call(Il2CppClass* owner, const char* type, const char* name, bool stat, const char* result,
         std::initializer_list<std::initializer_list<const char*>> signatures)
        : label(std::string(type) + "." + name) {
        std::string tried;
        for (auto args : signatures) {
            method = api::Resolve(owner,name,stat,result,args);
            if (method) {
                label += "/" + std::to_string(args.size());
                return;
            }
            tried += "/" + std::to_string(args.size());
        }
        label += tried;
    }
    Il2CppObject* operator()(void* self, std::initializer_list<void*> args, std::string& error) const {
        if (!error.empty()) return nullptr;
        if (!method || !api::il2cpp_runtime_invoke) {
            error = "missing_method=" + (method ? std::string("il2cpp_runtime_invoke") : label);
            return nullptr;
        }
        Il2CppObject* exception = nullptr;
        auto value = api::il2cpp_runtime_invoke(method,self,const_cast<void**>(args.begin()),&exception);
        if (exception) error = "invoke_failed=" + label;
        return exception ? nullptr : value;
    }
};

constexpr auto I = "System.Int32";
constexpr auto B = "System.Boolean";
constexpr auto RT = "UnityEngine.RenderTexture";
constexpr auto Rect = "UnityEngine.Rect";
constexpr auto Format = "UnityEngine.TextureFormat";

// JP v330 (Unity 6000.0.75f1, arm64) registers this even without the managed
// wrapper. x0 = native Texture2D*, w1 = mip level, x0 returns Color32[].
constexpr auto PixelsIcall = "UnityEngine.Texture2D::GetPixels32_Injected";
using GetPixels32Injected = Il2CppArray* (*)(void*, int32_t);

const Call& Constructor() {
    static const Call ctor(metadata::Layout().texture2DClass,"Texture2D",".ctor",false,"System.Void",
                           {{I,I},{I,I,Format,B},{I,I,Format,B,B}});
    return ctor;
}
struct Calls {
    Il2CppClass* rt = Class("RenderTexture");
    Il2CppClass* tex = metadata::Layout().texture2DClass;
    Call width{tex,"Texture2D","get_width",false,I,{{}}};
    Call height{tex,"Texture2D","get_height",false,I,{{}}};
    Call active{rt,"RenderTexture","get_active",true,RT,{{}}};
    Call set{rt,"RenderTexture","set_active",true,"System.Void",{{RT}}};
    Call get{rt,"RenderTexture","GetTemporary",true,RT,
             {{I,I,I,"UnityEngine.RenderTextureFormat"},{I,I,I},{I,I}}};
    Call release{rt,"RenderTexture","ReleaseTemporary",true,"System.Void",{{RT}}};
    Call blit{Class("Graphics"),"Graphics","Blit",true,"System.Void",{{"UnityEngine.Texture",RT}}};
    Call read{tex,"Texture2D","ReadPixels",false,"System.Void",{{Rect,I,I,B},{Rect,I,I}}};
    Call destroy{Class("Object"),"Object","Destroy",true,"System.Void",{{"UnityEngine.Object"}}};
};
const Calls& Methods() { static const Calls calls; return calls; }

struct Cleanup {
    const Calls& c;
    void* previous;
    void* temporary;
    void* scratch = nullptr;
    ~Cleanup() {
        auto clean = [](const Call& call, void* obj) {
            std::string error;
            call(nullptr,{obj},error);
            if (!error.empty()) log::Warn("[Texture] cleanup %s",error.c_str());
        };
        clean(c.set,metadata::IsUnityObjectAlive(previous) ? previous : nullptr);
        if (metadata::IsUnityObjectAlive(temporary)) clean(c.release,temporary);
        if (metadata::IsUnityObjectAlive(scratch)) clean(c.destroy,scratch);
    }
};
}  // namespace

bool InitializeTexture(void* texture, int w, int h, std::string& error) {
    int rgba32 = 4;
    bool mipmaps = false, linear = false;
    Constructor()(texture,{&w,&h,&rgba32,&mipmaps,&linear},error);
    if (error.empty() && !metadata::IsUnityObjectAlive(texture))
        error = "invoke_failed=" + Constructor().label;
    return error.empty();
}

bool Dimensions(void* texture, int& width, int& height, std::string& error) {
    if (!metadata::IsUnityObjectAlive(texture) ||
        static_cast<Il2CppObject*>(texture)->klass != metadata::Layout().texture2DClass) {
        error = "invalid_texture";
        return false;
    }
    if (!api::il2cpp_object_unbox) {
        error = "missing_method=il2cpp_object_unbox";
        return false;
    }
    auto read = [&](const Call& call) {
        auto box = call(texture,{},error);
        auto p = box ? static_cast<int*>(api::il2cpp_object_unbox(box)) : nullptr;
        if (error.empty() && (!p || *p <= 0)) error = "invoke_failed=" + call.label;
        return p ? *p : 0;
    };
    width = read(Methods().width);
    height = read(Methods().height);
    return error.empty();
}

bool ReadThumbnail(void* texture, data::Sig8& pixels, std::string& error) {
    const auto& c = Methods();
    if (!metadata::IsUnityObjectAlive(texture)) error = "invalid_texture";
    else if (!api::il2cpp_object_new) error = "missing_method=il2cpp_object_new";
    else if (!api::il2cpp_resolve_icall) error = "missing_method=il2cpp_resolve_icall";
    else if (!api::il2cpp_class_get_element_class) error = "missing_method=il2cpp_class_get_element_class";
    else if (!api::il2cpp_array_element_size) error = "missing_method=il2cpp_array_element_size";
    if (!error.empty()) return false;
    static const auto getPixels = reinterpret_cast<GetPixels32Injected>(api::il2cpp_resolve_icall(PixelsIcall));
    static auto* const color32 = Class("Color32");
    if (!getPixels) {
        error = std::string("missing_icall=") + PixelsIcall;
        return false;
    }
    if (!color32) {
        error = "missing_class=UnityEngine.Color32";
        return false;
    }
    for (const auto* call : {&c.set,&c.release,&c.destroy,&c.blit,&Constructor(),&c.read}) {
        if (!call->method) {
            error = "missing_method=" + call->label;
            return false;
        }
    }
    auto previous = c.active(nullptr,{},error);
    if (!error.empty()) return false;
    if (previous && !metadata::IsUnityObjectAlive(previous)) {
        error = "invalid_active_target";
        return false;
    }
    int eight = 8, zero = 0, argb32 = 0;
    auto rt = c.get(nullptr,{&eight,&eight,&zero,&argb32},error);
    if (!metadata::IsUnityObjectAlive(rt)) {
        if (error.empty()) error = "invoke_failed=" + c.get.label;
        return false;
    }
    Cleanup cleanup{c,previous,rt};
    cleanup.scratch = api::il2cpp_object_new(c.tex);
    if (!cleanup.scratch) {
        error = "invoke_failed=il2cpp_object_new";
        return false;
    }
    if (!InitializeTexture(cleanup.scratch,8,8,error)) return false;
    c.blit(nullptr,{texture,rt},error);
    c.set(nullptr,{rt},error);
    float rect[] = {0,0,8,8};
    bool mipmaps = false;
    c.read(cleanup.scratch,{rect,&zero,&zero,&mipmaps},error);
    if (!error.empty()) return false;
    auto* native = metadata::GetUnityCachedPtr(cleanup.scratch);
    if (!native) {
        error = "invalid_scratch_texture";
        return false;
    }
    Il2CppArray* array;
    try {
        array = getPixels(native,0);
    } catch (...) {
        // Direct icalls bypass il2cpp_runtime_invoke's exception output.
        error = std::string("icall_failed=") + PixelsIcall;
        return false;
    }
    static_assert(data::Sig8{}.size() == 64 * 4);
    if (!array || !array->klass || array->bounds ||
        api::il2cpp_class_get_element_class(array->klass) != color32) {
        error = std::string("invalid_array=") + PixelsIcall + " expected=Color32[]";
        return false;
    }
    const auto stride = api::il2cpp_array_element_size(array->klass);
    if (array->max_length != 64 || stride != 4) {
        error = "invalid_color32_layout length=" + std::to_string(array->max_length) +
                " stride=" + std::to_string(stride);
        return false;
    }
    // Match evaluates both row orders independently for each candidate.
    std::memcpy(pixels.data(),metadata::ArrayData(array),pixels.size());
    return true;
}
}  // namespace eris::unity::textures
