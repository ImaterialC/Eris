#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <initializer_list>
#include <string_view>

namespace eris::il2cpp {

using Il2CppDomain = void;
using Il2CppAssembly = void;
using Il2CppImage = void;
using Il2CppClass = void;
using MethodInfo = void;
using FieldInfo = void;
using Il2CppThread = void;

struct Il2CppObject {
    Il2CppClass* klass;
    void* monitor;
};

struct Il2CppString {
    Il2CppClass* klass;
    void* monitor;
    int32_t length;
    char16_t chars[1];
};

struct Il2CppArray {
    Il2CppClass* klass;
    void* monitor;
    void* bounds;
    uintptr_t max_length;
};

namespace api {

// Core required symbols (if any fails to resolve, hook installation aborts cleanly).
extern Il2CppDomain* (*il2cpp_domain_get)();
extern const Il2CppAssembly* (*il2cpp_domain_assembly_open)(Il2CppDomain* domain, const char* name);
extern const Il2CppImage* (*il2cpp_assembly_get_image)(const Il2CppAssembly* assembly);
extern Il2CppClass* (*il2cpp_class_from_name)(const Il2CppImage* image, const char* namespaze, const char* name);
extern const MethodInfo* (*il2cpp_class_get_method_from_name)(Il2CppClass* klass, const char* name, int argsCount);
extern Il2CppString* (*il2cpp_string_new_utf16)(const uint16_t* str, int32_t len);

// Optional / fallback-capable symbols.
extern const MethodInfo* (*il2cpp_class_get_methods)(Il2CppClass* klass, void** iter);
extern FieldInfo* (*il2cpp_class_get_fields)(Il2CppClass* klass, void** iter);
extern FieldInfo* (*il2cpp_class_get_field_from_name)(Il2CppClass* klass, const char* name);
extern const char* (*il2cpp_field_get_name)(FieldInfo* field);
extern size_t (*il2cpp_field_get_offset)(FieldInfo* field);
extern Il2CppClass* (*il2cpp_class_get_parent)(Il2CppClass* klass);
extern Il2CppClass* (*il2cpp_class_get_element_class)(Il2CppClass* klass);
extern Il2CppClass* (*il2cpp_object_get_class)(Il2CppObject* obj);
extern int32_t (*il2cpp_array_element_size)(const Il2CppClass* arrayClass);
extern int32_t (*il2cpp_class_array_element_size)(const Il2CppClass* klass);
extern int32_t (*il2cpp_class_value_size)(Il2CppClass* klass, uint32_t* align);
extern uint32_t (*il2cpp_class_instance_size)(Il2CppClass* klass);
extern void* (*il2cpp_resolve_icall)(const char* name);
extern Il2CppString* (*il2cpp_string_new)(const char* str);
extern const Il2CppImage* (*il2cpp_get_corlib)();
extern Il2CppThread* (*il2cpp_thread_current)();
extern Il2CppThread* (*il2cpp_thread_attach)(Il2CppDomain* domain);
extern void (*il2cpp_thread_detach)(Il2CppThread* thread);
extern void* (*il2cpp_method_get_pointer)(const MethodInfo* method);
extern const char* (*il2cpp_method_get_name)(const MethodInfo* method);
extern uint32_t (*il2cpp_method_get_param_count)(const MethodInfo* method);
extern const char* (*il2cpp_method_get_param_name)(const MethodInfo* method, uint32_t index);
extern uint32_t (*il2cpp_method_get_flags)(const MethodInfo*, uint32_t*);
extern bool (*il2cpp_method_is_generic)(const MethodInfo*);
extern const void* (*il2cpp_method_get_param)(const MethodInfo*, uint32_t);
extern const void* (*il2cpp_method_get_return_type)(const MethodInfo*);
extern char* (*il2cpp_type_get_name)(const void*);
extern int (*il2cpp_type_get_type)(const void*);
extern void (*il2cpp_free)(void*);
extern bool (*il2cpp_type_is_byref)(const void*);
extern bool (*il2cpp_class_is_valuetype)(Il2CppClass*);
extern bool (*il2cpp_class_is_enum)(Il2CppClass*);
extern const char* (*il2cpp_class_get_name)(Il2CppClass*);
extern int (*il2cpp_field_get_flags)(FieldInfo*);
extern void (*il2cpp_field_static_get_value)(FieldInfo*, void*);
extern const void* (*il2cpp_field_get_type)(FieldInfo*);
extern Il2CppClass* (*il2cpp_class_from_type)(const void*);
extern const void* (*il2cpp_class_get_type)(Il2CppClass*);
extern Il2CppObject* (*il2cpp_type_get_object)(const void*);
extern void (*il2cpp_gc_wbarrier_set_field)(Il2CppObject*, void**, void*);
extern Il2CppObject* (*il2cpp_gchandle_get_target)(uintptr_t);
extern uintptr_t (*il2cpp_gchandle_new_weakref)(Il2CppObject*, bool);
extern Il2CppObject* (*il2cpp_runtime_invoke)(const MethodInfo*, void*, void**, Il2CppObject**);
extern void* (*il2cpp_object_unbox)(Il2CppObject*);

std::string TypeName(const void* type);
const MethodInfo* Resolve(Il2CppClass* owner, const char* name, bool isStatic,
                          const char* result, std::initializer_list<const char*> args);
// A name may be omitted only for an opaque, metadata-verified class reference.
class Parameter {
public:
    constexpr Parameter(const char* name) : name_(name) {}
    static constexpr Parameter ReferenceClass(const char* name = nullptr, const char* alias = nullptr) {
        Parameter p(name);
        p.alias_ = alias;
        p.requireClass_ = true;
        return p;
    }
    bool Matches(const void* type, std::string_view actual) const;

private:
    const char* name_;
    const char* alias_ = nullptr;
    bool requireClass_ = false;
};
// Unique, non-generic instance method on this owner, without parent fallback.
const MethodInfo* ResolveDeclaredInstance(Il2CppClass* owner, const char* name,
                                          const char* result, std::initializer_list<Parameter> args);
// Returns the number of matching names, or -1 for an incomplete inventory.
int Inventory(Il2CppClass* owner, const char* prefix);
void Observed(const char* route, void* owner);
extern uintptr_t (*il2cpp_gchandle_new)(Il2CppObject* obj, bool pinned);
extern void (*il2cpp_gchandle_free)(uintptr_t gchandle);
extern void* (*il2cpp_array_new)(Il2CppClass* elementTypeInfo, uintptr_t length);
extern Il2CppObject* (*il2cpp_object_new)(Il2CppClass* klass);

struct InitSummary {
    size_t resolved = 0;
    size_t total = 0;
    size_t required_missing = 0;
};

// Resolve required and optional exports via platform services.
bool Init(void* libil2cppHandle);
InitSummary GetInitSummary();
Il2CppThread* AttachCurrentThread();
void DetachCurrentThread(Il2CppThread* thread);

// Convenience helpers
Il2CppClass* GetClass(const char* assemblyName, const char* namespaceName, const char* className);
void* GetMethodAddr(Il2CppClass* klass, const char* methodName, int argsCount);
void* GetMethodAddr(const char* assemblyName, const char* namespaceName, const char* className,
                    const char* methodName, int argsCount);
void* FindMethodAddr(Il2CppClass* klass, const char* methodName, int argsCount,
                     const char* firstParamName = nullptr);
void* GetMethodPointer(const MethodInfo* method);

std::string StringToUtf8(const Il2CppString* str);
Il2CppString* Utf8ToString(std::string_view utf8);
bool StringsEqual(const Il2CppString* a, const Il2CppString* b);

}  // namespace api

}  // namespace eris::il2cpp
