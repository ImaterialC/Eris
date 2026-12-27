#include "plugin_mgr.h"
#include "logger.h"
#include "config.h"
#include "hook/detour.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/il2cpp_utils.h"

#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#include "gui/imgui/imgui.h"
#else
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace PluginManager {

    static std::vector<PluginEntry> s_plugins;
    static std::mutex s_pluginMutex;
    static std::string s_cachedModDir;
    static std::string s_cachedDumpsDir;
    static PluginEntry* s_currentLoadingPlugin = nullptr;

    // ------------------------------------------------------------------------
    // API Implementation Wrappers
    // ------------------------------------------------------------------------
    static void Api_LogMsg(const char* msg) {
        if (!msg) return;
        Log("[Plugin] %s\n", msg);
    }

    static void Api_LogLevel(int level, const char* tag, const char* msg) {
        if (!msg) return;
        const char* lvlStr = "INFO";
        if (level == 1) lvlStr = "ERROR";
        else if (level == 2) lvlStr = "WARN";
        else if (level >= 4) lvlStr = "DEBUG";

        if (tag && tag[0]) {
            Log("[Plugin][%s][%s] %s\n", tag, lvlStr, msg);
        } else {
            Log("[Plugin][%s] %s\n", lvlStr, msg);
        }
    }

    static const char* Api_GetModDirectory(void) {
        return s_cachedModDir.c_str();
    }

    static const char* Api_GetDumpsDirectory(void) {
        return s_cachedDumpsDir.c_str();
    }

    static void* Api_GetGameAssembly(void) {
        return (void*)Il2Cpp::GetGameAssembly();
    }

    static void* Api_ResolveSymbol(const char* symbol_name) {
        if (!symbol_name) return nullptr;
        ModuleHandle_t hMod = Il2Cpp::GetGameAssembly();
        if (!hMod) return nullptr;
#ifdef _WIN32
        return (void*)GetProcAddress(hMod, symbol_name);
#else
        return dlsym(hMod, symbol_name);
#endif
    }

    static void* Api_ResolveIcall(const char* icall_name) {
        if (!icall_name || !Il2Cpp::il2cpp_resolve_icall) return nullptr;
        return Il2Cpp::il2cpp_resolve_icall(icall_name);
    }

    static Il2CppClass* Api_GetClass(const char* assembly_name, const char* namespace_name, const char* class_name) {
        return (Il2CppClass*)Il2CppUtils::GetClass(assembly_name, namespace_name, class_name);
    }

    static void* Api_GetMethodAddr(Il2CppClass* klass, const char* method_name, int args_count) {
        return Il2CppUtils::GetMethodAddr((::Il2CppClass*)klass, method_name, args_count);
    }

    static void* Api_GetMethodAddrByName(const char* assembly_name, const char* namespace_name, const char* class_name, const char* method_name, int args_count) {
        return Il2CppUtils::GetMethodAddr(assembly_name, namespace_name, class_name, method_name, args_count);
    }

    static const MethodInfo* Api_FindMethod(Il2CppClass* klass, const char* method_name, int args_count, const char* first_param_name) {
        return (const MethodInfo*)Il2CppUtils::FindMethod((::Il2CppClass*)klass, method_name, args_count, first_param_name);
    }

    static void* Api_FindMethodAddr(Il2CppClass* klass, const char* method_name, int args_count, const char* first_param_name) {
        return Il2CppUtils::FindMethodAddr((::Il2CppClass*)klass, method_name, args_count, first_param_name);
    }

    static void* Api_FindMethodAddrByName(const char* assembly_name, const char* namespace_name, const char* class_name, const char* method_name, int args_count, const char* first_param_name) {
        return Il2CppUtils::FindMethodAddr(assembly_name, namespace_name, class_name, method_name, args_count, first_param_name);
    }

    static Il2CppDomain* Api_DomainGet(void) {
        return Il2Cpp::il2cpp_domain_get ? (Il2CppDomain*)Il2Cpp::il2cpp_domain_get() : nullptr;
    }

    static Il2CppThread* Api_ThreadAttach(Il2CppDomain* domain) {
        return Il2Cpp::il2cpp_thread_attach ? (Il2CppThread*)Il2Cpp::il2cpp_thread_attach((::Il2CppDomain*)domain) : nullptr;
    }

    static Il2CppString* Api_StringNew(const char* str) {
        return Il2Cpp::il2cpp_string_new ? (Il2CppString*)Il2Cpp::il2cpp_string_new(str) : nullptr;
    }

    static Il2CppString* Api_StringNewUtf16(const Il2CppChar* str, int32_t len) {
        return Il2Cpp::il2cpp_string_new_utf16 ? (Il2CppString*)Il2Cpp::il2cpp_string_new_utf16((const ::Il2CppChar*)str, len) : nullptr;
    }

    static const Il2CppChar* Api_StringChars(Il2CppString* str) {
        return str ? str->chars : nullptr;
    }

    static int32_t Api_StringLength(Il2CppString* str) {
        return str ? str->length : 0;
    }

    static Il2CppObject* Api_ObjectNew(Il2CppClass* klass) {
        return Il2Cpp::il2cpp_object_new ? (Il2CppObject*)Il2Cpp::il2cpp_object_new((::Il2CppClass*)klass) : nullptr;
    }

    static void* Api_ArrayNew(Il2CppClass* element_class, uintptr_t length) {
        return Il2Cpp::il2cpp_array_new ? Il2Cpp::il2cpp_array_new((::Il2CppClass*)element_class, length) : nullptr;
    }

    static FieldInfo* Api_ClassGetFieldFromName(Il2CppClass* klass, const char* name) {
        return Il2Cpp::il2cpp_class_get_field_from_name ? (FieldInfo*)Il2Cpp::il2cpp_class_get_field_from_name((::Il2CppClass*)klass, name) : nullptr;
    }

    static size_t Api_FieldGetOffset(FieldInfo* field) {
        return Il2Cpp::il2cpp_field_get_offset ? Il2Cpp::il2cpp_field_get_offset((::FieldInfo*)field) : 0;
    }

    static Il2CppObject* Api_RuntimeInvoke(const MethodInfo* method, void* obj, void** params, Il2CppObject** exc) {
        if (!method || !Il2Cpp::il2cpp_runtime_invoke) return nullptr;
        return (Il2CppObject*)Il2Cpp::il2cpp_runtime_invoke((const ::MethodInfo*)method, obj, params, (::Il2CppObject**)exc);
    }

    static void Api_FieldGetValue(Il2CppObject* obj, FieldInfo* field, void* value) {
        if (!field || !Il2Cpp::il2cpp_field_get_value) return;
        Il2Cpp::il2cpp_field_get_value((::Il2CppObject*)obj, (::FieldInfo*)field, value);
    }

    static void Api_FieldSetValue(Il2CppObject* obj, FieldInfo* field, void* value) {
        if (!field || !Il2Cpp::il2cpp_field_set_value) return;
        Il2Cpp::il2cpp_field_set_value((::Il2CppObject*)obj, (::FieldInfo*)field, value);
    }

    static void Api_FieldStaticGetValue(FieldInfo* field, void* value) {
        if (!field || !Il2Cpp::il2cpp_field_static_get_value) return;
        Il2Cpp::il2cpp_field_static_get_value((::FieldInfo*)field, value);
    }

    static void Api_FieldStaticSetValue(FieldInfo* field, void* value) {
        if (!field || !Il2Cpp::il2cpp_field_static_set_value) return;
        Il2Cpp::il2cpp_field_static_set_value((::FieldInfo*)field, value);
    }

    static void* Api_ObjectUnbox(Il2CppObject* obj) {
        if (!obj || !Il2Cpp::il2cpp_object_unbox) return nullptr;
        return Il2Cpp::il2cpp_object_unbox((::Il2CppObject*)obj);
    }

    static Il2CppString* Api_Utf8ToIl2CppString(const char* str) {
        if (!str) return nullptr;
        return (Il2CppString*)Il2CppUtils::Utf8ToIl2CppString(str);
    }

    static void Api_Il2CppStringToUtf8(Il2CppString* str, char* out_buf, size_t buf_size) {
        if (!out_buf || buf_size == 0) return;
        out_buf[0] = '\0';
        if (!str) return;

        std::string utf8 = Il2CppUtils::Il2CppStringToUtf8((::Il2CppString*)str);
        size_t len = utf8.length();
        if (len >= buf_size) len = buf_size - 1;
        std::memcpy(out_buf, utf8.data(), len);
        out_buf[len] = '\0';
    }

    static bool Api_CreateHook(void* target, void* detour, void** original) {
        return Hook::CreateHook(target, detour, original);
    }

    static bool Api_RemoveHook(void* target) {
        return Hook::RemoveHook(target);
    }

    static bool Api_RegisterGuiTab(const char* tab_name, void (*callback)(void* userdata), void* userdata) {
        return PluginManager::RegisterGuiTab(tab_name, callback, userdata);
    }

    static void* Api_GetApi(const char* name);

    static DaringTactApi g_api = {
        DARINGTACT_PLUGIN_API_VERSION,
        Api_GetApi,
        Api_LogMsg,
        Api_LogLevel,
        Api_GetModDirectory,
        Api_GetDumpsDirectory,
        Api_GetGameAssembly,
        Api_ResolveSymbol,
        Api_ResolveIcall,
        Api_GetClass,
        Api_GetMethodAddr,
        Api_GetMethodAddrByName,
        Api_FindMethod,
        Api_FindMethodAddr,
        Api_FindMethodAddrByName,
        Api_DomainGet,
        Api_ThreadAttach,
        Api_StringNew,
        Api_StringNewUtf16,
        Api_StringChars,
        Api_StringLength,
        Api_ObjectNew,
        Api_ArrayNew,
        Api_ClassGetFieldFromName,
        Api_FieldGetOffset,
        Api_RuntimeInvoke,
        Api_FieldGetValue,
        Api_FieldSetValue,
        Api_FieldStaticGetValue,
        Api_FieldStaticSetValue,
        Api_ObjectUnbox,
        Api_Utf8ToIl2CppString,
        Api_Il2CppStringToUtf8,
        Api_CreateHook,
        Api_RemoveHook,
        Api_RegisterGuiTab
    };

    static void* Api_GetApi(const char* name) {
        if (!name) return nullptr;
        if (strcmp(name, "log_msg") == 0) return (void*)Api_LogMsg;
        if (strcmp(name, "log_level") == 0) return (void*)Api_LogLevel;
        if (strcmp(name, "get_mod_directory") == 0) return (void*)Api_GetModDirectory;
        if (strcmp(name, "get_dumps_directory") == 0) return (void*)Api_GetDumpsDirectory;
        if (strcmp(name, "get_game_assembly") == 0) return (void*)Api_GetGameAssembly;
        if (strcmp(name, "resolve_symbol") == 0) return (void*)Api_ResolveSymbol;
        if (strcmp(name, "resolve_icall") == 0) return (void*)Api_ResolveIcall;
        if (strcmp(name, "get_class") == 0) return (void*)Api_GetClass;
        if (strcmp(name, "get_method_addr") == 0) return (void*)Api_GetMethodAddr;
        if (strcmp(name, "get_method_addr_by_name") == 0) return (void*)Api_GetMethodAddrByName;
        if (strcmp(name, "find_method") == 0) return (void*)Api_FindMethod;
        if (strcmp(name, "find_method_addr") == 0) return (void*)Api_FindMethodAddr;
        if (strcmp(name, "find_method_addr_by_name") == 0) return (void*)Api_FindMethodAddrByName;
        if (strcmp(name, "domain_get") == 0) return (void*)Api_DomainGet;
        if (strcmp(name, "thread_attach") == 0) return (void*)Api_ThreadAttach;
        if (strcmp(name, "string_new") == 0) return (void*)Api_StringNew;
        if (strcmp(name, "string_new_utf16") == 0) return (void*)Api_StringNewUtf16;
        if (strcmp(name, "string_chars") == 0) return (void*)Api_StringChars;
        if (strcmp(name, "string_length") == 0) return (void*)Api_StringLength;
        if (strcmp(name, "object_new") == 0) return (void*)Api_ObjectNew;
        if (strcmp(name, "array_new") == 0) return (void*)Api_ArrayNew;
        if (strcmp(name, "class_get_field_from_name") == 0) return (void*)Api_ClassGetFieldFromName;
        if (strcmp(name, "field_get_offset") == 0) return (void*)Api_FieldGetOffset;
        if (strcmp(name, "runtime_invoke") == 0) return (void*)Api_RuntimeInvoke;
        if (strcmp(name, "field_get_value") == 0) return (void*)Api_FieldGetValue;
        if (strcmp(name, "field_set_value") == 0) return (void*)Api_FieldSetValue;
        if (strcmp(name, "field_static_get_value") == 0) return (void*)Api_FieldStaticGetValue;
        if (strcmp(name, "field_static_set_value") == 0) return (void*)Api_FieldStaticSetValue;
        if (strcmp(name, "object_unbox") == 0) return (void*)Api_ObjectUnbox;
        if (strcmp(name, "utf8_to_il2cpp_string") == 0) return (void*)Api_Utf8ToIl2CppString;
        if (strcmp(name, "il2cpp_string_to_utf8") == 0) return (void*)Api_Il2CppStringToUtf8;
        if (strcmp(name, "create_hook") == 0) return (void*)Api_CreateHook;
        if (strcmp(name, "remove_hook") == 0) return (void*)Api_RemoveHook;
        if (strcmp(name, "register_gui_tab") == 0) return (void*)Api_RegisterGuiTab;
        return nullptr;
    }

    bool RegisterGuiTab(const char* tab_name, void (*callback)(void* userdata), void* userdata) {
        if (!tab_name || !callback) return false;
        std::lock_guard<std::mutex> lock(s_pluginMutex);
        if (s_currentLoadingPlugin) {
            s_currentLoadingPlugin->guiTabs.push_back({ tab_name, callback, userdata });
            return true;
        }
        return false;
    }

    // ------------------------------------------------------------------------
    // Plugin Loading & Discovery
    // ------------------------------------------------------------------------
    static bool TryLoadPlugin(const std::string& path, const std::string& fileName) {
        Log("[PluginManager] Attempting to load: %s\n", path.c_str());

        void* handle = nullptr;
#ifdef _WIN32
        handle = (void*)LoadLibraryA(path.c_str());
        if (!handle) {
            DWORD err = GetLastError();
            Log("[PluginManager] Failed to LoadLibraryA (%u): %s\n", err, path.c_str());
            return false;
        }
        auto initFn = (DaringTactPluginInitFn)GetProcAddress((HMODULE)handle, "daringtact_plugin_init");
#else
        dlerror();
        handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!handle) {
            handle = dlopen(fileName.c_str(), RTLD_NOW | RTLD_LOCAL);
        }
        if (!handle) {
            const char* err = dlerror();
            Log("[PluginManager] Failed to dlopen (%s): %s\n", err ? err : "unknown", path.c_str());
            return false;
        }
        auto initFn = (DaringTactPluginInitFn)dlsym(handle, "daringtact_plugin_init");
#endif

        if (!initFn) {
            Log("[PluginManager] Missing export 'daringtact_plugin_init' in %s\n", fileName.c_str());
#ifdef _WIN32
            FreeLibrary((HMODULE)handle);
#else
            dlclose(handle);
#endif
            return false;
        }

        PluginEntry entry;
        entry.filePath = path;
        entry.fileName = fileName;
        entry.handle = handle;
        entry.enabled = true;
        entry.info.struct_size = sizeof(DaringTactPluginInfo);

        s_currentLoadingPlugin = &entry;
        bool initSuccess = false;
        try {
            initSuccess = initFn(&g_api, &entry.info);
        } catch (...) {
            Log("[PluginManager] Exception thrown in daringtact_plugin_init for %s\n", fileName.c_str());
            initSuccess = false;
        }
        s_currentLoadingPlugin = nullptr;

        if (!initSuccess) {
            Log("[PluginManager] Plugin returned false from daringtact_plugin_init: %s\n", fileName.c_str());
#ifdef _WIN32
            FreeLibrary((HMODULE)handle);
#else
            dlclose(handle);
#endif
            return false;
        }

        const char* name = entry.info.name ? entry.info.name : fileName.c_str();
        const char* ver = entry.info.version ? entry.info.version : "1.0.0";
        const char* author = entry.info.author ? entry.info.author : "Unknown";

        Log("[PluginManager] Successfully loaded plugin: '%s' v%s by %s\n", name, ver, author);
        s_plugins.push_back(std::move(entry));
        return true;
    }

#ifndef _WIN32
    static std::string ParentDirectory(const std::string& path) {
        size_t slash = path.rfind('/');
        if (slash == std::string::npos || slash == 0) return "";
        return path.substr(0, slash);
    }

    /**
     * The directory the native libraries were loaded from. It holds libdaringtact.so itself and,
     * on Android, the bundled plugins (libdaringtact_*.so).
     *
     * dladdr reports where this code was loaded from, so it does not depend on the mod's file
     * name. The /proc/self/maps fallback accepts libdaringtact.so as well as libmain.so, because
     * earlier builds only looked for the latter and never found their own directory.
     */
    static std::string FindNativeLibDir() {
        Dl_info info{};
        if (dladdr(reinterpret_cast<void*>(&Init), &info) != 0 && info.dli_fname && info.dli_fname[0]) {
            std::string dir = ParentDirectory(info.dli_fname);
            if (!dir.empty()) return dir;
        }

        std::ifstream maps("/proc/self/maps");
        std::string line;
        while (std::getline(maps, line)) {
            size_t pos = line.rfind(' ');
            if (pos == std::string::npos) continue;
            std::string path = line.substr(pos + 1);
            bool isCoreLib =
                (path.length() >= 18 && path.compare(path.length() - 18, 18, "/libdaringtact.so") == 0) ||
                (path.length() >= 14 && path.compare(path.length() - 14, 14, "/libil2cpp.so") == 0) ||
                (path.length() >= 14 && path.compare(path.length() - 14, 14, "/libnative.so") == 0) ||
                (path.length() >= 12 && path.compare(path.length() - 12, 12, "/libmain.so") == 0);
            if (isCoreLib) return ParentDirectory(path);
        }
        return "";
    }
#endif

    void Init() {
        std::lock_guard<std::mutex> lock(s_pluginMutex);
        s_cachedModDir = Config::GetModDirectory();
        s_cachedDumpsDir = Config::GetDumpsDirectory();

        std::string pluginsDir = s_cachedModDir;
#ifdef _WIN32
        pluginsDir += "\\plugins";
#else
        pluginsDir += "/plugins";
#endif

        std::error_code ec;
        if (!std::filesystem::exists(pluginsDir, ec)) {
            std::filesystem::create_directories(pluginsDir, ec);
            if (ec) {
                Log("[PluginManager] Could not create '%s' (%s); only bundled libdaringtact_*.so plugins can load.\n",
                    pluginsDir.c_str(), ec.message().c_str());
            }
        }

        Log("[PluginManager] Scanning for plugins in: %s\n", pluginsDir.c_str());

        // 1. Scan <ModDir>/plugins/
        if (std::filesystem::exists(pluginsDir, ec) && std::filesystem::is_directory(pluginsDir, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(pluginsDir, ec)) {
                if (!entry.is_regular_file(ec) && !entry.is_symlink(ec)) continue;
                std::string filename = entry.path().filename().string();
                std::string ext = entry.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

#ifdef _WIN32
                if (ext == ".dll") {
                    TryLoadPlugin(entry.path().string(), filename);
                }
#else
                if (ext == ".so") {
                    TryLoadPlugin(entry.path().string(), filename);
                }
#endif
            }
        }

#ifndef _WIN32
        // 2. Scan native lib directory for libdaringtact_*.so
        std::string nativeLibDir = FindNativeLibDir();
        if (nativeLibDir.empty()) {
            Log("[PluginManager] Native lib dir not found; bundled libdaringtact_*.so plugins cannot be discovered.\n");
        } else {
            Log("[PluginManager] Scanning native lib dir for plugins: %s\n", nativeLibDir.c_str());
        }
        if (!nativeLibDir.empty() && std::filesystem::exists(nativeLibDir, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(nativeLibDir, ec)) {
                if (!entry.is_regular_file(ec) && !entry.is_symlink(ec)) continue;
                std::string filename = entry.path().filename().string();
                if (filename.rfind("libdaringtact_", 0) == 0 && filename.length() >= 3 && filename.compare(filename.length() - 3, 3, ".so") == 0) {
                    bool alreadyLoaded = false;
                    for (const auto& loaded : s_plugins) {
                        if (loaded.fileName == filename) {
                            alreadyLoaded = true;
                            break;
                        }
                    }
                    if (!alreadyLoaded) {
                        TryLoadPlugin(entry.path().string(), filename);
                    }
                }
            }
        }
#endif

        Log("[PluginManager] Initialization complete. %zu plugin(s) active.\n", s_plugins.size());
    }

    void Update() {
        std::lock_guard<std::mutex> lock(s_pluginMutex);
        for (auto& plugin : s_plugins) {
            if (!plugin.enabled) continue;
            if (plugin.info.on_update) {
                try {
                    plugin.info.on_update();
                } catch (...) {
                    Log("[PluginManager] Error in on_update for plugin: %s\n", plugin.fileName.c_str());
                }
            }
        }
    }

    void Shutdown() {
        std::lock_guard<std::mutex> lock(s_pluginMutex);
        Log("[PluginManager] Unloading all plugins...\n");
        for (auto& plugin : s_plugins) {
            if (plugin.info.on_unload) {
                try {
                    plugin.info.on_unload();
                } catch (...) {}
            }
            if (plugin.handle) {
#ifdef _WIN32
                FreeLibrary((HMODULE)plugin.handle);
#else
                dlclose(plugin.handle);
#endif
                plugin.handle = nullptr;
            }
        }
        s_plugins.clear();
    }

    void Reload() {
        Shutdown();
        Init();
    }

    size_t GetPluginCount() {
        std::lock_guard<std::mutex> lock(s_pluginMutex);
        return s_plugins.size();
    }

    std::vector<std::string> GetPluginNames() {
        std::lock_guard<std::mutex> lock(s_pluginMutex);
        std::vector<std::string> names;
        for (const auto& plugin : s_plugins) {
            names.push_back(plugin.info.name ? plugin.info.name : plugin.fileName);
        }
        return names;
    }

    const std::vector<PluginEntry>& GetPlugins() {
        return s_plugins;
    }

    // ------------------------------------------------------------------------
    // Windows ImGui UI
    // ------------------------------------------------------------------------
    void RenderImGui() {
#ifdef _WIN32
        std::lock_guard<std::mutex> lock(s_pluginMutex);

        ImGui::TextColored(ImVec4(0.3f, 0.8f, 1.0f, 1.0f), "DaringTact Native Plugin Subsystem");
        ImGui::SameLine();
        ImGui::TextDisabled("(v%d API)", DARINGTACT_PLUGIN_API_VERSION);

        if (ImGui::Button("Scan & Reload Plugins")) {
            Reload();
        }
        ImGui::SameLine();
        std::string pluginsDir = s_cachedModDir + "\\plugins";
        ImGui::TextDisabled("Dir: %s", pluginsDir.c_str());

        ImGui::Separator();

        if (s_plugins.empty()) {
            ImGui::Spacing();
            ImGui::TextDisabled("No active plugins found in '%s'.", pluginsDir.c_str());
            ImGui::TextWrapped("Drop third-party DaringTact plugins (.dll) into the folder above to extend features!");
            return;
        }

        ImGui::Text("Active Plugins (%zu):", s_plugins.size());
        ImGui::Spacing();

        for (size_t i = 0; i < s_plugins.size(); ++i) {
            auto& plugin = s_plugins[i];
            ImGui::PushID((int)i);

            bool enabled = plugin.enabled;
            if (ImGui::Checkbox("##enabled", &enabled)) {
                plugin.enabled = enabled;
            }
            ImGui::SameLine();

            const char* title = plugin.info.name ? plugin.info.name : plugin.fileName.c_str();
            const char* version = plugin.info.version ? plugin.info.version : "1.0.0";
            const char* author = plugin.info.author ? plugin.info.author : "Unknown";

            if (ImGui::TreeNode(title, "%s (v%s by %s)", title, version, author)) {
                if (plugin.info.description && plugin.info.description[0]) {
                    ImGui::TextWrapped("%s", plugin.info.description);
                }
                ImGui::TextDisabled("Path: %s", plugin.filePath.c_str());

                // Plugin-specific custom GUI or tabs
                if (plugin.enabled) {
                    if (plugin.info.on_gui) {
                        ImGui::Separator();
                        ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "Plugin Settings & Controls:");
                        try {
                            plugin.info.on_gui();
                        } catch (...) {
                            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "[Error executing plugin on_gui]");
                        }
                    }

                    for (auto& tab : plugin.guiTabs) {
                        if (ImGui::CollapsingHeader(tab.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                            if (tab.callback) {
                                try {
                                    tab.callback(tab.userdata);
                                } catch (...) {
                                    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "[Error executing tab callback]");
                                }
                            }
                        }
                    }
                }

                ImGui::TreePop();
            }

            ImGui::PopID();
        }
#endif
    }

}
