#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DARINGTACT_PLUGIN_API_VERSION 1

#if defined(_WIN32) || defined(__CYGWIN__)
    #if defined(DARINGTACT_PLUGIN_EXPORT)
        #define DTP_API __declspec(dllexport)
    #else
        #define DTP_API
    #endif
#else
    #if defined(__GNUC__) && __GNUC__ >= 4
        #define DTP_API __attribute__((visibility("default")))
    #else
        #define DTP_API
    #endif
#endif

// ----------------------------------------------------------------------------
// Il2Cpp Types (Aligned with DaringTact il2cpp_api.h)
// ----------------------------------------------------------------------------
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

#ifdef _WIN32
typedef wchar_t Il2CppChar;
#else
typedef uint16_t Il2CppChar;
#endif

struct Il2CppObject {
    Il2CppClass* klass;
    void* monitor;
};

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

// ----------------------------------------------------------------------------
// Plugin Metadata & Lifecycle Callbacks
// ----------------------------------------------------------------------------
typedef struct DaringTactPluginInfo {
    uint32_t struct_size;          // Must be initialized to sizeof(DaringTactPluginInfo)
    const char* name;              // Human-readable plugin name
    const char* version;           // Version string, e.g. "1.0.0"
    const char* author;            // Author name or handle
    const char* description;       // Brief summary of what the plugin does

    // Optional lifecycle callbacks (set to NULL if unused)
    void (*on_update)(void);       // Invoked every frame on Unity's main thread
    void (*on_gui)(void);          // Invoked during Windows ImGui render loop inside Plugins tab
    void (*on_unload)(void);       // Invoked prior to plugin unload or game shutdown
} DaringTactPluginInfo;

// ----------------------------------------------------------------------------
// DaringTact Plugin API Table
// ----------------------------------------------------------------------------
typedef struct DaringTactApi {
    uint32_t api_version;          // DARINGTACT_PLUGIN_API_VERSION

    // Dynamic symbol lookup (for forward compatibility, like Hachimi-Edge)
    void* (*get_api)(const char* name);

    // Logging
    void (*log_msg)(const char* msg);
    void (*log_level)(int level, const char* tag, const char* msg);

    // Paths & Configuration
    const char* (*get_mod_directory)(void);
    const char* (*get_dumps_directory)(void);

    // Il2Cpp Module & Symbol Resolution
    void* (*get_game_assembly)(void);
    void* (*resolve_symbol)(const char* symbol_name);
    void* (*resolve_icall)(const char* icall_name);

    // Il2Cpp High-Level Helpers
    Il2CppClass* (*get_class)(const char* assembly_name, const char* namespace_name, const char* class_name);
    void* (*get_method_addr)(Il2CppClass* klass, const char* method_name, int args_count);
    void* (*get_method_addr_by_name)(const char* assembly_name, const char* namespace_name, const char* class_name, const char* method_name, int args_count);
    const MethodInfo* (*find_method)(Il2CppClass* klass, const char* method_name, int args_count, const char* first_param_name);
    void* (*find_method_addr)(Il2CppClass* klass, const char* method_name, int args_count, const char* first_param_name);
    void* (*find_method_addr_by_name)(const char* assembly_name, const char* namespace_name, const char* class_name, const char* method_name, int args_count, const char* first_param_name);

    // Il2Cpp Core Primitives
    Il2CppDomain* (*domain_get)(void);
    Il2CppThread* (*thread_attach)(Il2CppDomain* domain);
    Il2CppString* (*string_new)(const char* str);
    Il2CppString* (*string_new_utf16)(const Il2CppChar* str, int32_t len);
    const Il2CppChar* (*string_chars)(Il2CppString* str);
    int32_t (*string_length)(Il2CppString* str);
    Il2CppObject* (*object_new)(Il2CppClass* klass);
    void* (*array_new)(Il2CppClass* element_class, uintptr_t length);
    FieldInfo* (*class_get_field_from_name)(Il2CppClass* klass, const char* name);
    size_t (*field_get_offset)(FieldInfo* field);
    Il2CppObject* (*runtime_invoke)(const MethodInfo* method, void* obj, void** params, Il2CppObject** exc);
    void (*field_get_value)(Il2CppObject* obj, FieldInfo* field, void* value);
    void (*field_set_value)(Il2CppObject* obj, FieldInfo* field, void* value);
    void (*field_static_get_value)(FieldInfo* field, void* value);
    void (*field_static_set_value)(FieldInfo* field, void* value);
    void* (*object_unbox)(Il2CppObject* obj);

    // String Conversion Utilities
    Il2CppString* (*utf8_to_il2cpp_string)(const char* str);
    void (*il2cpp_string_to_utf8)(Il2CppString* str, char* out_buf, size_t buf_size);

    // Detour Function Hooking
    bool (*create_hook)(void* target, void* detour, void** original);
    bool (*remove_hook)(void* target);

    // GUI Integration (Windows ImGui)
    bool (*register_gui_tab)(const char* tab_name, void (*callback)(void* userdata), void* userdata);

} DaringTactApi;

// ----------------------------------------------------------------------------
// Plugin Entry Point Export Signature
// ----------------------------------------------------------------------------
// Every plugin must export `daringtact_plugin_init`:
DTP_API bool daringtact_plugin_init(const DaringTactApi* api, DaringTactPluginInfo* out_info);
typedef bool (*DaringTactPluginInitFn)(const DaringTactApi* api, DaringTactPluginInfo* out_info);

#ifdef __cplusplus
}
#endif
