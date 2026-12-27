# DaringTact Plugin SDK & Example

This directory contains an example plugin for **DaringTact**, showcasing how third-party developers can extend the mod's capabilities using the native C ABI interface inspired by Hachimi-Edge.

## Architecture

Plugins are native dynamic libraries (`.dll` on Windows x64, `.so` on Android ARM64) loaded at runtime by DaringTact's `PluginManager`.

### Key Features Available to Plugins:
- **Zero-Boilerplate Entry Point**: Export `daringtact_plugin_init` and receive `DaringTactApi` function table.
- **Il2Cpp Introspection**:
  - `get_class(assembly, namespace, class)`
  - `get_method_addr(class, method, argc)`
  - `find_method(class, method, argc, param_filter)`
  - String conversion between UTF-8 and Il2Cpp managed strings.
- **Detour Hooking**: Hook arbitrary game/engine functions with MinHook (Windows) / Dobby (Android) via `api->create_hook()`.
- **Lifecycle Callbacks**:
  - `on_update`: Invoked every frame on Unity's main thread (safe for all Il2Cpp calls).
  - `on_gui`: Invoked inside DaringTact's ImGui overlay on Windows.
  - `on_unload`: Cleanup hooks and allocated resources upon unload.
- **GUI Registration**: Register custom tabs and UI controls in DaringTact's menu.
- **Forward Compatibility**: Query future APIs dynamically via `api->get_api("api_name")`.

## Plugin Directory

- **Windows**: `<GameDirectory>/DaringTact/plugins/` (scans all `*.dll`)
- **Android**: `<ModDirectory>/plugins/` (scans all `*.so`) or native lib path (`libdaringtact_*.so`)

## Building

### On Windows (CMD / PowerShell):
```cmd
# Build Windows DLL with Visual Studio MSVC:
build.bat

# Build Android ARM64 shared library with Android NDK:
build_android.bat
```

### On Linux / macOS (Bash / LLVM):
```bash
# Build for both Windows and Android:
./build.sh all

# Or specifically:
./build.sh windows
./build.sh android
```
Outputs will be placed in `dist/`.
