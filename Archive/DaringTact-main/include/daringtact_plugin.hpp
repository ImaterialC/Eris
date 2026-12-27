#pragma once

/**
 * DaringTact C++ Plugin Wrapper Header
 *
 * Provides a lightweight, ergonomic, and type-safe modern C++ wrapper around
 * DaringTact's pure C-ABI plugin API (daringtact_plugin.h).
 */

#include "daringtact_plugin.h"
#include <string>
#include <vector>
#include <cstdio>
#include <cstdarg>

namespace DaringTact {

    inline const DaringTactApi*& GlobalApi() {
        static const DaringTactApi* s_api = nullptr;
        return s_api;
    }

    inline void Init(const DaringTactApi* api) {
        GlobalApi() = api;
    }

    inline const DaringTactApi* Api() {
        return GlobalApi();
    }

    // ------------------------------------------------------------------------
    // Logging Helpers
    // ------------------------------------------------------------------------
    inline void Log(const char* fmt, ...) {
        const auto* api = Api();
        if (!api || !api->log_msg) return;

        char buffer[1024];
        va_list args;
        va_start(args, fmt);
        vsnprintf(buffer, sizeof(buffer), fmt, args);
        va_end(args);

        api->log_msg(buffer);
    }

    inline void Log(int level, const char* tag, const char* fmt, ...) {
        const auto* api = Api();
        if (!api || !api->log_level) return;

        char buffer[1024];
        va_list args;
        va_start(args, fmt);
        vsnprintf(buffer, sizeof(buffer), fmt, args);
        va_end(args);

        api->log_level(level, tag, buffer);
    }

    // ------------------------------------------------------------------------
    // Paths
    // ------------------------------------------------------------------------
    inline std::string GetModDirectory() {
        const auto* api = Api();
        if (!api || !api->get_mod_directory) return "";
        const char* dir = api->get_mod_directory();
        return dir ? std::string(dir) : "";
    }

    inline std::string GetDumpsDirectory() {
        const auto* api = Api();
        if (!api || !api->get_dumps_directory) return "";
        const char* dir = api->get_dumps_directory();
        return dir ? std::string(dir) : "";
    }

    // ------------------------------------------------------------------------
    // Hooking Helpers
    // ------------------------------------------------------------------------
    template <typename T>
    inline bool HookFunction(void* target, T detour, T* original) {
        const auto* api = Api();
        if (!api || !api->create_hook) return false;
        return api->create_hook(target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original));
    }

    inline bool RemoveHook(void* target) {
        const auto* api = Api();
        if (!api || !api->remove_hook) return false;
        return api->remove_hook(target);
    }

    // ------------------------------------------------------------------------
    // Il2Cpp Type & Symbol Helpers
    // ------------------------------------------------------------------------
    inline Il2CppClass* GetClass(const char* assembly, const char* ns, const char* name) {
        const auto* api = Api();
        if (!api || !api->get_class) return nullptr;
        return api->get_class(assembly, ns, name);
    }

    inline void* GetMethodAddr(Il2CppClass* klass, const char* name, int argc) {
        const auto* api = Api();
        if (!api || !api->get_method_addr) return nullptr;
        return api->get_method_addr(klass, name, argc);
    }

    inline void* GetMethodAddr(const char* assembly, const char* ns, const char* klass, const char* name, int argc) {
        const auto* api = Api();
        if (!api || !api->get_method_addr_by_name) return nullptr;
        return api->get_method_addr_by_name(assembly, ns, klass, name, argc);
    }

    inline const MethodInfo* FindMethod(Il2CppClass* klass, const char* name, int argc, const char* firstParam = nullptr) {
        const auto* api = Api();
        if (!api || !api->find_method) return nullptr;
        return api->find_method(klass, name, argc, firstParam);
    }

    inline void* FindMethodAddr(Il2CppClass* klass, const char* name, int argc, const char* firstParam = nullptr) {
        const auto* api = Api();
        if (!api || !api->find_method_addr) return nullptr;
        return api->find_method_addr(klass, name, argc, firstParam);
    }

    inline Il2CppObject* RuntimeInvoke(const MethodInfo* method, void* obj, void** params = nullptr, Il2CppObject** exc = nullptr) {
        const auto* api = Api();
        if (!api || !api->runtime_invoke) return nullptr;
        return api->runtime_invoke(method, obj, params, exc);
    }

    template <typename T>
    inline T Unbox(Il2CppObject* obj) {
        const auto* api = Api();
        if (!api || !api->object_unbox || !obj) return T{};
        return *reinterpret_cast<T*>(api->object_unbox(obj));
    }

    // ------------------------------------------------------------------------
    // String Conversion Helpers
    // ------------------------------------------------------------------------
    inline Il2CppString* ToIl2CppString(const std::string& str) {
        const auto* api = Api();
        if (!api || !api->utf8_to_il2cpp_string) return nullptr;
        return api->utf8_to_il2cpp_string(str.c_str());
    }

    inline std::string ToUtf8(Il2CppString* str) {
        const auto* api = Api();
        if (!api || !api->il2cpp_string_to_utf8 || !str) return "";

        char buffer[2048];
        api->il2cpp_string_to_utf8(str, buffer, sizeof(buffer));
        return std::string(buffer);
    }

    // ------------------------------------------------------------------------
    // GUI Registration
    // ------------------------------------------------------------------------
    inline bool RegisterGuiTab(const char* title, void (*callback)(void* userdata), void* userdata = nullptr) {
        const auto* api = Api();
        if (!api || !api->register_gui_tab) return false;
        return api->register_gui_tab(title, callback, userdata);
    }

} // namespace DaringTact
