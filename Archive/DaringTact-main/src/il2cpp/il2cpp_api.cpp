#include "il2cpp_api.h"
#include <stdio.h>
#include <string.h>
#include <mutex>

#ifndef _WIN32
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <unistd.h>
#include <vector>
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
    Il2CppString* (*il2cpp_string_new_utf16)(const Il2CppChar* str, int32_t len) = nullptr;
    FieldInfo* (*il2cpp_class_get_field_from_name)(Il2CppClass* klass, const char* name) = nullptr;
    size_t (*il2cpp_field_get_offset)(FieldInfo* field) = nullptr;
    Il2CppThread* (*il2cpp_thread_attach)(Il2CppDomain* domain) = nullptr;
    void* (*il2cpp_method_get_pointer)(const MethodInfo* method) = nullptr;
    const char* (*il2cpp_method_get_name)(const MethodInfo* method) = nullptr;
    uint32_t (*il2cpp_method_get_param_count)(const MethodInfo* method) = nullptr;
    const char* (*il2cpp_method_get_param_name)(const MethodInfo* method, uint32_t index) = nullptr;
    const Il2CppType* (*il2cpp_method_get_param)(const MethodInfo* method, uint32_t index) = nullptr;
    const char* (*il2cpp_type_get_name)(const Il2CppType* type) = nullptr;
    bool (*il2cpp_method_is_instance)(const MethodInfo* method) = nullptr;
    uintptr_t (*il2cpp_gchandle_new)(Il2CppObject* obj, bool pinned) = nullptr;
    void (*il2cpp_gchandle_free)(uintptr_t gchandle) = nullptr;
    void* (*il2cpp_array_new)(Il2CppClass* elementTypeInfo, uintptr_t length) = nullptr;
    Il2CppObject* (*il2cpp_object_new)(Il2CppClass* klass) = nullptr;
    Il2CppObject* (*il2cpp_runtime_invoke)(const MethodInfo* method, void* obj, void** params, Il2CppObject** exc) = nullptr;
    void (*il2cpp_field_get_value)(Il2CppObject* obj, FieldInfo* field, void* value) = nullptr;
    void (*il2cpp_field_set_value)(Il2CppObject* obj, FieldInfo* field, void* value) = nullptr;
    void (*il2cpp_field_static_get_value)(FieldInfo* field, void* value) = nullptr;
    void (*il2cpp_field_static_set_value)(FieldInfo* field, void* value) = nullptr;
    void* (*il2cpp_object_unbox)(Il2CppObject* obj) = nullptr;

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
    struct ExecSegment {
        uintptr_t start;
        uintptr_t end;
        bool readable;
    };

    // Callback to find module base address and executable PT_LOAD segments via dl_iterate_phdr
    struct ModuleSearchInfo {
        const char* name;
        uintptr_t baseAddress;
        std::vector<ExecSegment> execSegments;
    };

    static int PhdrCallback(struct dl_phdr_info* info, size_t size, void* data) {
        (void)size;
        auto* search = (ModuleSearchInfo*)data;
        if (info->dlpi_name && strstr(info->dlpi_name, search->name)) {
            search->baseAddress = info->dlpi_addr;
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                const auto& phdr = info->dlpi_phdr[i];
                if (phdr.p_type == PT_LOAD && (phdr.p_flags & PF_X) && phdr.p_memsz > 0) {
                    ExecSegment seg;
                    seg.start = info->dlpi_addr + phdr.p_vaddr;
                    seg.end = seg.start + phdr.p_memsz;
                    seg.readable = (phdr.p_flags & PF_R) != 0;
                    search->execSegments.push_back(seg);
                }
            }
            return 1;
        }
        return 0;
    }

    static ModuleSearchInfo QueryModuleInfo(const char* moduleName) {
        ModuleSearchInfo search = { moduleName, 0, {} };
        dl_iterate_phdr(PhdrCallback, &search);
        return search;
    }

    static bool IsAddressInExecSegments(const std::vector<ExecSegment>& segs, uintptr_t addr) {
        if (addr == 0) return false;
        if (segs.empty()) return true; // Fallback if phdr had no entries
        for (const auto& seg : segs) {
            if (addr >= seg.start && addr < seg.end) return true;
        }
        return false;
    }

    typedef void* (*UnityIl2CppLookupFn)(void* handle, const char* name, int flags);
#endif

    bool Init() {
        static std::mutex s_initMutex;
        static bool s_initialized = false;
        std::lock_guard<std::mutex> lock(s_initMutex);
        if (s_initialized) {
            return true;
        }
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
        LOAD_FUNC(il2cpp_method_get_param);
        LOAD_FUNC(il2cpp_type_get_name);
        LOAD_FUNC(il2cpp_method_is_instance);
        LOAD_FUNC(il2cpp_gchandle_new);
        LOAD_FUNC(il2cpp_gchandle_free);
        LOAD_FUNC(il2cpp_array_new);
        LOAD_FUNC(il2cpp_object_new);
        LOAD_FUNC(il2cpp_runtime_invoke);
        LOAD_FUNC(il2cpp_field_get_value);
        LOAD_FUNC(il2cpp_field_set_value);
        LOAD_FUNC(il2cpp_field_static_get_value);
        LOAD_FUNC(il2cpp_field_static_set_value);
        LOAD_FUNC(il2cpp_object_unbox);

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
        RESOLVE_DLSYM(il2cpp_method_get_pointer);
        RESOLVE_DLSYM(il2cpp_method_get_name);
        RESOLVE_DLSYM(il2cpp_method_get_param_count);
        RESOLVE_DLSYM(il2cpp_method_get_param_name);
        RESOLVE_DLSYM(il2cpp_method_get_param);
        RESOLVE_DLSYM(il2cpp_type_get_name);
        RESOLVE_DLSYM(il2cpp_method_is_instance);
        RESOLVE_DLSYM(il2cpp_gchandle_new);
        RESOLVE_DLSYM(il2cpp_gchandle_free);
        RESOLVE_DLSYM(il2cpp_array_new);
        RESOLVE_DLSYM(il2cpp_object_new);
        RESOLVE_DLSYM(il2cpp_runtime_invoke);
        RESOLVE_DLSYM(il2cpp_field_get_value);
        RESOLVE_DLSYM(il2cpp_field_set_value);
        RESOLVE_DLSYM(il2cpp_field_static_get_value);
        RESOLVE_DLSYM(il2cpp_field_static_set_value);
        RESOLVE_DLSYM(il2cpp_object_unbox);

        // Hybrid resolver fallback for Android (when symbols are stripped):
        // 1. Direct RVA resolution from libunity's function pointer table (guarded against shifted binaries)
        ModuleSearchInfo unityInfo = QueryModuleInfo("libunity.so");
        ModuleSearchInfo il2cppInfo = QueryModuleInfo("libil2cpp.so");
        uintptr_t unityBase = unityInfo.baseAddress;

        if (!il2cpp_domain_get && unityBase) {
            #define LOOKUP_UNITY_TABLE(name, rva) \
                if (!name) { \
                    void* fnPtr = nullptr; \
                    if (SafeReadPtr((const void*)(unityBase + (rva)), &fnPtr) && \
                        IsAddressInExecSegments(il2cppInfo.execSegments, (uintptr_t)fnPtr)) { \
                        name = (decltype(name))fnPtr; \
                    } \
                }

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

        // 2. Fallback: Pattern scanning for Unity's internal il2cpp resolver function.
        // Also runs when primary table succeeded for core APIs but lacks newer symbols
        // (il2cpp_method_get_param, il2cpp_type_get_name, il2cpp_method_is_instance).
        bool needsPatternScan = (!il2cpp_domain_get || !il2cpp_method_get_param ||
                                 !il2cpp_type_get_name || !il2cpp_method_is_instance);
        if (needsPatternScan && unityBase) {
            printf("[DaringTact] Resolving missing Il2Cpp symbols via AOB pattern scan...\n");
            // Unique signature of Unity's internal Il2Cpp symbol lookup function
            // AArch64: fd7bbda9f65701a9f44f02a9ff430bd100e4006f55d03bd5f303022aa81640f9
            const uint8_t sig[] = {
                0xfd, 0x7b, 0xbd, 0xa9, 0xf6, 0x57, 0x01, 0xa9,
                0xf4, 0x4f, 0x02, 0xa9, 0xff, 0x43, 0x0b, 0xd1,
                0x00, 0xe4, 0x00, 0x6f, 0x55, 0xd0, 0x3b, 0xd5,
                0xf3, 0x03, 0x02, 0x2a, 0xa8, 0x16, 0x40, 0xf9
            };

            std::vector<ExecSegment> scanSegs = unityInfo.execSegments;
            if (scanSegs.empty()) {
                scanSegs.push_back({ unityBase + 0x68fc20, unityBase + 0x68fc20 + 0x12ebb50, false });
            }

            UnityIl2CppLookupFn lookupFn = nullptr;
            for (const auto& seg : scanSegs) {
                if (seg.end <= seg.start + sizeof(sig)) continue;
                uintptr_t alignedStart = (seg.start + 3) & ~(uintptr_t)3;
                uintptr_t limit = seg.end - sizeof(sig);
                uintptr_t lastValidatedPage = ~(uintptr_t)0;
                bool pageOk = false;

                for (uintptr_t addr = alignedStart; addr <= limit; addr += 4) {
                    uintptr_t endPage = (addr + sizeof(sig) - 1) & ~(uintptr_t)4095;
                    if (!seg.readable || endPage != lastValidatedPage) {
                        uint32_t probe = 0;
                        uintptr_t startPage = addr & ~(uintptr_t)4095;
                        pageOk = SafeReadMemory((const void*)startPage, &probe) &&
                                 (endPage == startPage || SafeReadMemory((const void*)endPage, &probe));
                        lastValidatedPage = endPage;
                    }
                    if (!pageOk) {
                        // Skip to next 4KB page
                        addr = ((addr & ~(uintptr_t)4095) + 4096) - 4;
                        continue;
                    }
                    if (memcmp((const void*)addr, sig, sizeof(sig)) == 0) {
                        lookupFn = (UnityIl2CppLookupFn)addr;
                        break;
                    }
                }
                if (lookupFn) break;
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
                SCAN_FUNC(il2cpp_method_get_pointer);
                SCAN_FUNC(il2cpp_method_get_name);
                SCAN_FUNC(il2cpp_method_get_param_count);
                SCAN_FUNC(il2cpp_method_get_param_name);
                SCAN_FUNC(il2cpp_method_get_param);
                SCAN_FUNC(il2cpp_type_get_name);
                SCAN_FUNC(il2cpp_method_is_instance);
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
                void* ptr = nullptr;
                return SafeReadPtr(method, &ptr) ? ptr : nullptr;
            };
        }

        s_initialized = (il2cpp_domain_get != nullptr);
        return s_initialized;
    }
}
