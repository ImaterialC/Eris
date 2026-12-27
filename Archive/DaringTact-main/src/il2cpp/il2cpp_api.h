#pragma once
#include "platform.h"
#include <stdint.h>

#ifndef _DARINGTACT_IL2CPP_TYPES_DEFINED
#define _DARINGTACT_IL2CPP_TYPES_DEFINED

typedef void* Il2CppDomain;
typedef void* Il2CppAssembly;
typedef void* Il2CppImage;
typedef void* Il2CppClass;
typedef void* MethodInfo;
typedef void* FieldInfo;
typedef void* Il2CppType;
typedef void* Il2CppThread;

struct Il2CppObject {
    Il2CppClass* klass;
    void* monitor;
};

#ifdef _WIN32
typedef wchar_t Il2CppChar;
#else
typedef uint16_t Il2CppChar;
#endif

struct Il2CppString {
    Il2CppClass* klass;
    void* monitor;
    int32_t length;
    Il2CppChar chars[1];
};

struct Il2CppArray {
    Il2CppClass* klass;
    void* monitor;
    void* bounds;
    uintptr_t max_length;
};

#endif // _DARINGTACT_IL2CPP_TYPES_DEFINED

namespace Il2Cpp {
    bool Init();
    ModuleHandle_t GetGameAssembly();

    extern Il2CppDomain* (*il2cpp_domain_get)();
    extern const Il2CppAssembly* (*il2cpp_domain_assembly_open)(Il2CppDomain* domain, const char* name);
    extern const Il2CppAssembly** (*il2cpp_domain_get_assemblies)(const Il2CppDomain* domain, size_t* size);
    extern const Il2CppImage* (*il2cpp_assembly_get_image)(const Il2CppAssembly* assembly);
    extern size_t (*il2cpp_image_get_class_count)(const Il2CppImage* image);
    extern Il2CppClass* (*il2cpp_image_get_class)(const Il2CppImage* image, size_t index);
    extern Il2CppClass* (*il2cpp_class_from_name)(const Il2CppImage* image, const char* namespaze, const char* name);
    extern const MethodInfo* (*il2cpp_class_get_method_from_name)(Il2CppClass* klass, const char* name, int argsCount);
    extern const MethodInfo* (*il2cpp_class_get_methods)(Il2CppClass* klass, void** iter);
    extern bool (*il2cpp_class_is_valuetype)(Il2CppClass* klass);
    extern Il2CppClass* (*il2cpp_class_get_parent)(Il2CppClass* klass);
    extern Il2CppClass* (*il2cpp_object_get_class)(Il2CppObject* obj);
    extern void* (*il2cpp_resolve_icall)(const char* name);
    extern Il2CppString* (*il2cpp_string_new)(const char* str);
    extern Il2CppString* (*il2cpp_string_new_utf16)(const Il2CppChar* str, int32_t len);
    extern FieldInfo* (*il2cpp_class_get_field_from_name)(Il2CppClass* klass, const char* name);
    extern size_t (*il2cpp_field_get_offset)(FieldInfo* field);
    extern Il2CppThread* (*il2cpp_thread_attach)(Il2CppDomain* domain);
    extern void* (*il2cpp_method_get_pointer)(const MethodInfo* method);
    extern const char* (*il2cpp_method_get_name)(const MethodInfo* method);
    extern uint32_t (*il2cpp_method_get_param_count)(const MethodInfo* method);
    extern const char* (*il2cpp_method_get_param_name)(const MethodInfo* method, uint32_t index);
    extern const Il2CppType* (*il2cpp_method_get_param)(const MethodInfo* method, uint32_t index);
    extern const char* (*il2cpp_type_get_name)(const Il2CppType* type);
    extern bool (*il2cpp_method_is_instance)(const MethodInfo* method);
    extern uintptr_t (*il2cpp_gchandle_new)(Il2CppObject* obj, bool pinned);
    extern void (*il2cpp_gchandle_free)(uintptr_t gchandle);
    extern void* (*il2cpp_array_new)(Il2CppClass* elementTypeInfo, uintptr_t length);
    extern Il2CppObject* (*il2cpp_object_new)(Il2CppClass* klass);
    extern Il2CppObject* (*il2cpp_runtime_invoke)(const MethodInfo* method, void* obj, void** params, Il2CppObject** exc);
    extern void (*il2cpp_field_get_value)(Il2CppObject* obj, FieldInfo* field, void* value);
    extern void (*il2cpp_field_set_value)(Il2CppObject* obj, FieldInfo* field, void* value);
    extern void (*il2cpp_field_static_get_value)(FieldInfo* field, void* value);
    extern void (*il2cpp_field_static_set_value)(FieldInfo* field, void* value);
    extern void* (*il2cpp_object_unbox)(Il2CppObject* obj);
}
