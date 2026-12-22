#include "il2cpp_api.h"
#include <stdio.h>
#include <string.h>

#ifndef _WIN32
#include <dlfcn.h>
#include <link.h>
#include <unistd.h>
#endif

namespace Il2Cpp {
    static ModuleHandle_t g_hGameAssembly = nullptr;

    Il2CppDomain* (*il2cpp_domain_get)() = nullptr;
    const Il2CppAssembly* (*il2cpp_domain_assembly_open)(Il2CppDomain* domain, const char* name) = nullptr;
    const Il2CppAssembly** (*il2cpp_domain_get_assemblies)(const Il2CppDomain* domain, size_t* size) = nullptr;
    const Il2CppImage* (*il2cpp_assembly_get_image)(const Il2CppAssembly* assembly) = nullptr;
    size_t (*il2cpp_image_get_class_count)(const Il2CppImage* image) = nullptr;
    Il2CppClass* (*il2cpp_image_get_class)(const Il2CppImage* image, size_t index) = nullptr;
    Il2CppClass* (*il2cpp_class_from_name)(const Il2CppImage* image, const char* namespaze, const char* name) = nullptr;
    const MethodInfo* (*il2cpp_class_get_method_from_name)(Il2CppClass* klass, const char* name, int argsCount) = nullptr;
    const MethodInfo* (*il2cpp_class_get_methods)(Il2CppClass* klass, void** iter) = nullptr;
    bool (*il2cpp_class_is_valuetype)(Il2CppClass* klass) = nullptr;
    Il2CppClass* (*il2cpp_class_get_parent)(Il2CppClass* klass) = nullptr;
    Il2CppClass* (*il2cpp_object_get_class)(Il2CppObject* obj) = nullptr;
    void* (*il2cpp_resolve_icall)(const char* name) = nullptr;
    Il2CppString* (*il2cpp_string_new)(const char* str) = nullptr;
#ifdef _WIN32
    Il2CppString* (*il2cpp_string_new_utf16)(const wchar_t* str, int32_t len) = nullptr;
#else
    Il2CppString* (*il2cpp_string_new_utf16)(const uint16_t* str, int32_t len) = nullptr;
#endif
    FieldInfo* (*il2cpp_class_get_field_from_name)(Il2CppClass* klass, const char* name) = nullptr;
    size_t (*il2cpp_field_get_offset)(FieldInfo* field) = nullptr;
    Il2CppThread* (*il2cpp_thread_attach)(Il2CppDomain* domain) = nullptr;
    void* (*il2cpp_method_get_pointer)(const MethodInfo* method) = nullptr;
    const char* (*il2cpp_method_get_name)(const MethodInfo* method) = nullptr;
    uint32_t (*il2cpp_method_get_param_count)(const MethodInfo* method) = nullptr;
    const char* (*il2cpp_method_get_param_name)(const MethodInfo* method, uint32_t index) = nullptr;
    uintptr_t (*il2cpp_gchandle_new)(Il2CppObject* obj, bool pinned) = nullptr;
    void (*il2cpp_gchandle_free)(uintptr_t gchandle) = nullptr;
    void* (*il2cpp_array_new)(Il2CppClass* elementTypeInfo, uintptr_t length) = nullptr;
    Il2CppObject* (*il2cpp_object_new)(Il2CppClass* klass) = nullptr;

    ModuleHandle_t GetGameAssembly() {
        if (!g_hGameAssembly) {
#ifdef _WIN32
            g_hGameAssembly = GetModuleHandleW(L"GameAssembly.dll");
#else
            g_hGameAssembly = dlopen("libil2cpp.so", RTLD_NOLOAD);
            if (!g_hGameAssembly) {
                g_hGameAssembly = dlopen("libil2cpp.so", RTLD_NOW);
            }
#endif
        }
        return g_hGameAssembly;
    }

#ifndef _WIN32
    // Callback to find module base address via dl_iterate_phdr
    struct ModuleSearchInfo {
        const char* name;
        uintptr_t baseAddress;
    };

    static int PhdrCallback(struct dl_phdr_info* info, size_t size, void* data) {
        auto* search = (ModuleSearchInfo*)data;
        if (info->dlpi_name && strstr(info->dlpi_name, search->name)) {
            search->baseAddress = info->dlpi_addr;
            return 1;
        }
        return 0;
    }

    static uintptr_t GetModuleBase(const char* moduleName) {
        ModuleSearchInfo search = { moduleName, 0 };
        dl_iterate_phdr(PhdrCallback, &search);
        return search.baseAddress;
    }

    typedef void* (*UnityIl2CppLookupFn)(void* handle, const char* name, int flags);
#endif

    bool Init() {
        ModuleHandle_t hModule = GetGameAssembly();
        if (!hModule) {
            return false;
        }

#ifdef _WIN32
        #define RESOLVE_SYM(name) (decltype(name))GetProcAddress(hModule, #name)
        #define LOAD_FUNC(name) name = RESOLVE_SYM(name); if (!name) { printf("[DaringTact] Failed to resolve Il2Cpp API: %s\n", #name); }

        LOAD_FUNC(il2cpp_domain_get);
        LOAD_FUNC(il2cpp_domain_assembly_open);
        LOAD_FUNC(il2cpp_domain_get_assemblies);
        LOAD_FUNC(il2cpp_assembly_get_image);
        LOAD_FUNC(il2cpp_image_get_class_count);
        LOAD_FUNC(il2cpp_image_get_class);
        LOAD_FUNC(il2cpp_class_from_name);
        LOAD_FUNC(il2cpp_class_get_method_from_name);
        LOAD_FUNC(il2cpp_class_get_methods);
        LOAD_FUNC(il2cpp_class_is_valuetype);
        LOAD_FUNC(il2cpp_class_get_parent);
        LOAD_FUNC(il2cpp_object_get_class);
        LOAD_FUNC(il2cpp_resolve_icall);
        LOAD_FUNC(il2cpp_string_new);
        LOAD_FUNC(il2cpp_string_new_utf16);
        LOAD_FUNC(il2cpp_class_get_field_from_name);
        LOAD_FUNC(il2cpp_field_get_offset);
        LOAD_FUNC(il2cpp_thread_attach);
        LOAD_FUNC(il2cpp_method_get_name);
        LOAD_FUNC(il2cpp_method_get_param_count);
        LOAD_FUNC(il2cpp_method_get_param_name);
        LOAD_FUNC(il2cpp_gchandle_new);
        LOAD_FUNC(il2cpp_gchandle_free);
        LOAD_FUNC(il2cpp_array_new);
        LOAD_FUNC(il2cpp_object_new);

        il2cpp_method_get_pointer = (void* (*)(const MethodInfo*))RESOLVE_SYM(il2cpp_method_get_pointer);
#else
        // 0. Direct dlsym resolution from unpacked libil2cpp.so (works when symbols are exported)
        #define RESOLVE_DLSYM(name) if (!name) { name = (decltype(name))dlsym(hModule, #name); }
        RESOLVE_DLSYM(il2cpp_domain_get);
        RESOLVE_DLSYM(il2cpp_domain_assembly_open);
        RESOLVE_DLSYM(il2cpp_domain_get_assemblies);
        RESOLVE_DLSYM(il2cpp_assembly_get_image);
        RESOLVE_DLSYM(il2cpp_image_get_class_count);
        RESOLVE_DLSYM(il2cpp_image_get_class);
        RESOLVE_DLSYM(il2cpp_class_from_name);
        RESOLVE_DLSYM(il2cpp_class_get_method_from_name);
        RESOLVE_DLSYM(il2cpp_class_get_methods);
        RESOLVE_DLSYM(il2cpp_class_is_valuetype);
        RESOLVE_DLSYM(il2cpp_class_get_parent);
        RESOLVE_DLSYM(il2cpp_object_get_class);
        RESOLVE_DLSYM(il2cpp_resolve_icall);
        RESOLVE_DLSYM(il2cpp_string_new);
        RESOLVE_DLSYM(il2cpp_string_new_utf16);
        RESOLVE_DLSYM(il2cpp_class_get_field_from_name);
        RESOLVE_DLSYM(il2cpp_field_get_offset);
        RESOLVE_DLSYM(il2cpp_thread_attach);
        RESOLVE_DLSYM(il2cpp_method_get_name);
        RESOLVE_DLSYM(il2cpp_method_get_param_count);
        RESOLVE_DLSYM(il2cpp_method_get_param_name);
        RESOLVE_DLSYM(il2cpp_gchandle_new);
        RESOLVE_DLSYM(il2cpp_gchandle_free);
        RESOLVE_DLSYM(il2cpp_array_new);
        RESOLVE_DLSYM(il2cpp_object_new);

        // Hybrid resolver fallback for Android (when symbols are stripped):
        // 1. Direct RVA resolution from libunity's function pointer table (0ms instant lookup)
        uintptr_t unityBase = GetModuleBase("libunity.so");
        if (!il2cpp_domain_get && unityBase) {
            #define LOOKUP_UNITY_TABLE(name, rva) \
                if (!name) name = *(decltype(name)*)(unityBase + (rva));

            LOOKUP_UNITY_TABLE(il2cpp_domain_get, 0x1a86cc8);
            LOOKUP_UNITY_TABLE(il2cpp_domain_assembly_open, 0x1a86cd0);
            LOOKUP_UNITY_TABLE(il2cpp_domain_get_assemblies, 0x1a86cd8);
            LOOKUP_UNITY_TABLE(il2cpp_assembly_get_image, 0x1a86b40);
            LOOKUP_UNITY_TABLE(il2cpp_image_get_class_count, 0x1a87108);
            LOOKUP_UNITY_TABLE(il2cpp_image_get_class, 0x1a87110);
            LOOKUP_UNITY_TABLE(il2cpp_class_from_name, 0x1a86b90);
            LOOKUP_UNITY_TABLE(il2cpp_class_get_method_from_name, 0x1a86be8);
            LOOKUP_UNITY_TABLE(il2cpp_class_get_methods, 0x1a86be0);
            LOOKUP_UNITY_TABLE(il2cpp_class_is_valuetype, 0x1a86c28);
            LOOKUP_UNITY_TABLE(il2cpp_class_get_parent, 0x1a86c08);
            LOOKUP_UNITY_TABLE(il2cpp_object_get_class, 0x1a86f50);
            LOOKUP_UNITY_TABLE(il2cpp_resolve_icall, 0x1a86ae8);
            LOOKUP_UNITY_TABLE(il2cpp_string_new, 0x1a86ff8);
            LOOKUP_UNITY_TABLE(il2cpp_string_new_utf16, 0x1a87008);
            LOOKUP_UNITY_TABLE(il2cpp_class_get_field_from_name, 0x1a86bd8);
            LOOKUP_UNITY_TABLE(il2cpp_field_get_offset, 0x1a86d40);
            LOOKUP_UNITY_TABLE(il2cpp_thread_attach, 0x1a87030);
            LOOKUP_UNITY_TABLE(il2cpp_method_get_name, 0x1a86ec0);
            LOOKUP_UNITY_TABLE(il2cpp_method_get_param_count, 0x1a86ef0);
            LOOKUP_UNITY_TABLE(il2cpp_method_get_param_name, 0x1a86f20);
            LOOKUP_UNITY_TABLE(il2cpp_gchandle_new, 0x1a86e38);
            LOOKUP_UNITY_TABLE(il2cpp_gchandle_free, 0x1a86e50);
            LOOKUP_UNITY_TABLE(il2cpp_array_new, 0x1a86b18);
            LOOKUP_UNITY_TABLE(il2cpp_object_new, 0x1a86f68);
        }

        // 2. Fallback: Pattern scanning for Unity's internal il2cpp resolver function
        if (!il2cpp_domain_get && unityBase) {
            printf("[DaringTact] Primary table lookup missed, falling back to AOB pattern scan...\n");
            // Unique signature of Unity's internal Il2Cpp symbol lookup function
            // AArch64: fd7bbda9f65701a9f44f02a9ff430bd100e4006f55d03bd5f303022aa81640f9
            const uint8_t sig[] = {
                0xfd, 0x7b, 0xbd, 0xa9, 0xf6, 0x57, 0x01, 0xa9,
                0xf4, 0x4f, 0x02, 0xa9, 0xff, 0x43, 0x0b, 0xd1,
                0x00, 0xe4, 0x00, 0x6f, 0x55, 0xd0, 0x3b, 0xd5,
                0xf3, 0x03, 0x02, 0x2a, 0xa8, 0x16, 0x40, 0xf9
            };

            // Scan .text section of libunity (0x68fc20 to 0x197b770)
            uint8_t* textStart = (uint8_t*)(unityBase + 0x68fc20);
            size_t textSize = 0x12ebb50;
            UnityIl2CppLookupFn lookupFn = nullptr;

            for (size_t i = 0; i < textSize - sizeof(sig); i += 4) {
                if (memcmp(textStart + i, sig, sizeof(sig)) == 0) {
                    lookupFn = (UnityIl2CppLookupFn)(textStart + i);
                    break;
                }
            }

            if (lookupFn) {
                printf("[DaringTact] Found Unity Il2Cpp lookup function via pattern scan at %p\n", (void*)lookupFn);
                #define SCAN_FUNC(name) if (!name) { name = (decltype(name))lookupFn(hModule, #name, 0); }
                SCAN_FUNC(il2cpp_domain_get);
                SCAN_FUNC(il2cpp_domain_assembly_open);
                SCAN_FUNC(il2cpp_domain_get_assemblies);
                SCAN_FUNC(il2cpp_assembly_get_image);
                SCAN_FUNC(il2cpp_image_get_class_count);
                SCAN_FUNC(il2cpp_image_get_class);
                SCAN_FUNC(il2cpp_class_from_name);
                SCAN_FUNC(il2cpp_class_get_method_from_name);
                SCAN_FUNC(il2cpp_class_get_methods);
                SCAN_FUNC(il2cpp_class_is_valuetype);
                SCAN_FUNC(il2cpp_class_get_parent);
                SCAN_FUNC(il2cpp_object_get_class);
                SCAN_FUNC(il2cpp_resolve_icall);
                SCAN_FUNC(il2cpp_string_new);
                SCAN_FUNC(il2cpp_string_new_utf16);
                SCAN_FUNC(il2cpp_class_get_field_from_name);
                SCAN_FUNC(il2cpp_field_get_offset);
                SCAN_FUNC(il2cpp_thread_attach);
                SCAN_FUNC(il2cpp_method_get_name);
                SCAN_FUNC(il2cpp_method_get_param_count);
                SCAN_FUNC(il2cpp_method_get_param_name);
                SCAN_FUNC(il2cpp_gchandle_new);
                SCAN_FUNC(il2cpp_gchandle_free);
                SCAN_FUNC(il2cpp_array_new);
                SCAN_FUNC(il2cpp_object_new);
            }
        }
#endif

        if (!il2cpp_method_get_pointer) {
            il2cpp_method_get_pointer = [](const MethodInfo* method) -> void* {
                if (!method) return nullptr;
                return *(void**)method;
            };
        }

        return (il2cpp_domain_get != nullptr);
    }
}
