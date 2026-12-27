# DaringTact Native Plugin Development Guide

> **Architecture:** Pure C-ABI Plugin Interface (inspired by [Hachimi-Edge](https://github.com/HachiFridge/Hachimi-Edge))  
> **Supported Platforms:** Windows x64 (`.dll`) & Android `arm64-v8a` (`.so`)  
> **Headers:** [`include/daringtact_plugin.h`](../include/daringtact_plugin.h) (C ABI) & [`include/daringtact_plugin.hpp`](../include/daringtact_plugin.hpp) (C++ Wrapper)  
> **Reference Example:** [`examples/example_plugin/`](../examples/example_plugin/)

---

## 1. Overview & Architecture

DaringTact features a high-performance native plugin subsystem that allows developers to extend *Princess Connect! Re:Dive* on **both Windows and Android** without requiring heavy managed runtimes like BepInEx, HarmonyX, or CoreCLR.

### Key Highlights
- **Zero Runtime Overhead:** Plugins are native dynamic libraries (`.dll` on Windows, `.so` on Android) compiled directly to machine code.
- **Pure C ABI:** Immune to C++ standard library/compiler ABI incompatibilities. Plugins can be written in C, C++, Rust, Zig, or any language capable of exporting C symbols.
- **Deep Il2Cpp Introspection:** Direct access to game classes, methods, fields, objects, and strings with runtime invocation and unboxing support.
- **Detour Hooking:** Hook arbitrary Unity and game engine functions using MinHook (Windows) / Dobby (Android) via `api->create_hook()`.
- **Integrated In-Game UI:** Add custom controls and dashboards directly into DaringTact's Dear ImGui overlay (Windows) or settings panel (Android).
- **Forward Compatibility:** Query future APIs dynamically via `api->get_api("symbol_name")`.

---

## 2. Plugin Lifecycle & Directory Layout

### Plugin Directories
- **Windows PC (DMM):**  
  `<GameDir>/DaringTact/plugins/*.dll`
- **Android:**  
  `<ModDir>/plugins/*.so` (e.g. `/sdcard/Android/media/jp.co.cygames.princessconnectredive/DaringTact/plugins/`)  
  *or* bundled inside the APK native library path matching `libdaringtact_*.so`.

  **HachiDroid** uses the bundled route: enabled plugins are copied into the patched
  `config.arm64_v8a` split as `libdaringtact_<plugin>.so`, next to `libdaringtact.so`, so they load
  without any external storage permission. DaringTact finds them by asking the loader for its own
  module directory, so the feature works regardless of whether the game ships `libmain.so`.

  `libdaringtact_*.so` files in the same native lib directory are discovered automatically; keep
  the prefix, or the plugin is ignored.

Directories are created automatically by DaringTact at startup if they do not exist.

### Lifecycle Sequence
```mermaid
sequenceDiagram
    participant Game as PrincessConnectReDive
    participant DaringTact as DaringTact Core
    participant Plugin as Plugin (.dll / .so)

    Game->>DaringTact: InitMod() (Il2Cpp & Hooks Ready)
    DaringTact->>DaringTact: PluginManager::Init()
    DaringTact->>Plugin: LoadLibrary / dlopen
    DaringTact->>Plugin: daringtact_plugin_init(&api, &info)
    Plugin-->>DaringTact: returns true (Info populated)
    loop Every Frame (Unity Main Thread)
        Game->>DaringTact: Hook_UIPanel_LateUpdate()
        DaringTact->>Plugin: info.on_update()
    end
    opt Windows ImGui Render Loop
        DaringTact->>Plugin: info.on_gui() & custom tab callbacks
    end
    Game->>DaringTact: DllMain / Shutdown
    DaringTact->>Plugin: info.on_unload()
    DaringTact->>Plugin: FreeLibrary / dlclose
```

---

## 3. API Reference

### 3.1 Plugin Export: `daringtact_plugin_init`

Every plugin must export a single C entry point:
```c
DTP_API bool daringtact_plugin_init(const DaringTactApi* api, DaringTactPluginInfo* out_info);
```

#### `DaringTactPluginInfo` Struct
```c
typedef struct DaringTactPluginInfo {
    uint32_t struct_size;          // Must be sizeof(DaringTactPluginInfo)
    const char* name;              // Human-readable plugin name
    const char* version;           // Version string, e.g. "1.0.0"
    const char* author;            // Author name or handle
    const char* description;       // Brief summary of plugin capabilities

    // Lifecycle Callbacks (set to NULL if unused)
    void (*on_update)(void);       // Runs every frame on Unity's main thread
    void (*on_gui)(void);          // Runs inside ImGui overlay on Windows
    void (*on_unload)(void);       // Runs prior to plugin unload or game exit
} DaringTactPluginInfo;
```

---

### 3.2 `DaringTactApi` Function Table

#### Dynamic Symbol Discovery
```c
void* (*get_api)(const char* name);
```
Enables querying API functions by name for forward compatibility.

#### Diagnostic Logging
```c
void (*log_msg)(const char* msg);
void (*log_level)(int level, const char* tag, const char* msg);
```
Logs directly to DaringTact's session log (`DaringTact/daringtact.log`) and platform loggers (`OutputDebugStringA` on Windows, Android Logcat `__android_log_print`).

#### Mod & Dump Paths
```c
const char* (*get_mod_directory)(void);
const char* (*get_dumps_directory)(void);
```

#### Il2Cpp Resolution & Introspection
```c
void* (*get_game_assembly)(void);
void* (*resolve_symbol)(const char* symbol_name);
void* (*resolve_icall)(const char* icall_name);

Il2CppClass* (*get_class)(const char* assembly, const char* namespaze, const char* klass);
void* (*get_method_addr)(Il2CppClass* klass, const char* method, int argc);
void* (*get_method_addr_by_name)(const char* assembly, const char* namespaze, const char* klass, const char* method, int argc);
const MethodInfo* (*find_method)(Il2CppClass* klass, const char* method, int argc, const char* first_param);
void* (*find_method_addr)(Il2CppClass* klass, const char* method, int argc, const char* first_param);
void* (*find_method_addr_by_name)(const char* assembly, const char* namespaze, const char* klass, const char* method, int argc, const char* first_param);
```

#### Il2Cpp Invocation & Memory Access
```c
Il2CppObject* (*runtime_invoke)(const MethodInfo* method, void* obj, void** params, Il2CppObject** exc);
void (*field_get_value)(Il2CppObject* obj, FieldInfo* field, void* value);
void (*field_set_value)(Il2CppObject* obj, FieldInfo* field, void* value);
void (*field_static_get_value)(FieldInfo* field, void* value);
void (*field_static_set_value)(FieldInfo* field, void* value);
void* (*object_unbox)(Il2CppObject* obj);
Il2CppObject* (*object_new)(Il2CppClass* klass);
void* (*array_new)(Il2CppClass* element_class, uintptr_t length);
FieldInfo* (*class_get_field_from_name)(Il2CppClass* klass, const char* name);
size_t (*field_get_offset)(FieldInfo* field);
```

#### Managed String Conversions
```c
Il2CppString* (*utf8_to_il2cpp_string)(const char* str);
void (*il2cpp_string_to_utf8)(Il2CppString* str, char* out_buf, size_t buf_size);
```

#### Function Hooking
```c
bool (*create_hook)(void* target, void* detour, void** original);
bool (*remove_hook)(void* target);
```

#### In-Game GUI Custom Tabs
```c
bool (*register_gui_tab)(const char* tab_name, void (*callback)(void* userdata), void* userdata);
```

---

## 4. Modern C++ Helper SDK (`daringtact_plugin.hpp`)

For C++ developers, [`include/daringtact_plugin.hpp`](../include/daringtact_plugin.hpp) provides a header-only wrapper namespace:

```cpp
#define DARINGTACT_PLUGIN_EXPORT
#include "daringtact_plugin.hpp"

// Type-safe function hooking
typedef void (*StartStoryFn)(void* this_ptr, void* method);
static StartStoryFn o_StartStory = nullptr;

static void Hook_StartStory(void* this_ptr, void* method) {
    DaringTact::Log("[Plugin] StartStory called!");
    if (o_StartStory) o_StartStory(this_ptr, method);
}

extern "C" DTP_API bool daringtact_plugin_init(const DaringTactApi* api, DaringTactPluginInfo* out_info) {
    DaringTact::Init(api);

    out_info->struct_size = sizeof(DaringTactPluginInfo);
    out_info->name = "My C++ Plugin";
    out_info->version = "1.0.0";
    out_info->author = "Developer";
    out_info->description = "Demonstrates C++ hooking and UI";

    // Hook StoryManager::StartStory
    void* pStartStory = DaringTact::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryManager", "StartStory", 0);
    if (pStartStory) {
        DaringTact::HookFunction(pStartStory, Hook_StartStory, &o_StartStory);
    }

    return true;
}
```

---

## 5. Building & Compilation

Plugins can be built directly using standard toolchains.

### Windows Native Build (Visual Studio MSVC / cl.exe)
In a Developer Command Prompt or using `examples/example_plugin/build.bat`:
```cmd
cl.exe /O2 /std:c++17 /EHsc /MD /W3 /I../../include /DDARINGTACT_PLUGIN_EXPORT ^
    my_plugin.cpp ^
    /link /DLL /OUT:my_plugin.dll
```

### Windows Cross-Compilation (Linux/macOS Host via Clang-CL & xwin)
```bash
clang-cl --target=x86_64-pc-windows-msvc \
    /O2 /std:c++17 /MD -Wno-unused-command-line-argument \
    /imsvc "$HOME/.cache/cargo-xwin/xwin/crt/include" \
    /imsvc "$HOME/.cache/cargo-xwin/xwin/sdk/include/ucrt" \
    /imsvc "$HOME/.cache/cargo-xwin/xwin/sdk/include/um" \
    /imsvc "$HOME/.cache/cargo-xwin/xwin/sdk/include/shared" \
    -I../../include \
    my_plugin.cpp \
    -fuse-ld=lld-link \
    /link /DLL /OUT:my_plugin.dll \
    /LIBPATH:"$HOME/.cache/cargo-xwin/xwin/crt/lib/x86_64" \
    /LIBPATH:"$HOME/.cache/cargo-xwin/xwin/sdk/lib/um/x86_64" \
    /LIBPATH:"$HOME/.cache/cargo-xwin/xwin/sdk/lib/ucrt/x86_64"
```

### Android Build (`arm64-v8a`)
```bash
$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang++ \
    -O2 -std=c++17 -fPIC -shared -fvisibility=hidden \
    -I../../include \
    my_plugin.cpp \
    -o libmy_plugin.so
```

---

## 6. Migrating from BepInEx / HarmonyX

| BepInEx / Harmony (C#) | DaringTact Native Plugin (C/C++) | Notes |
| :--- | :--- | :--- |
| `[HarmonyPatch(typeof(Klass), "Method")]` | `api->create_hook(addr, detour, &orig)` | Directly hooks memory via MinHook/Dobby |
| `BasePlugin.Update()` | `out_info->on_update = MyUpdate` | Called on Unity main thread every frame |
| `Klass.Instance` / `Singleton.Instance` | `api->get_class()` + read static pointer | Singletons read via static instance field |
| `obj.Property = value` | `api->runtime_invoke(setterMethod, obj, args, &exc)` | Invokes property setter directly |
| `obj.m_privateField` | `api->field_get_value(obj, field, &out)` | Fast field read by name or offset |
| `Config.Bind(...)` | `config.json` / In-game ImGui controls | Persisted in mod directory or drawn in ImGui |
| `Logger.LogInfo(...)` | `DaringTact::Log(...)` | Thread-safe, written to `daringtact.log` |
