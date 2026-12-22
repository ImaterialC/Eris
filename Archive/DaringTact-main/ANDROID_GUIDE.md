# DaringTact (Android Edition)

A high-performance native translation framework, 60 FPS optimizer, and modding runtime for **Princess Connect! Re:Dive JP** on Android.

---

## Architecture & System Overview

1. **Target Architectures**:
   - `arm64-v8a` (Primary target: physical 64-bit Android devices)
   - `x86_64` (Secondary target: 64-bit Android emulators like LDPlayer, MuMu, Bluestacks)
2. **Hooking Engine**:
   - Uses **Dobby** instead of MinHook to support ARM64/AArch64 inline instruction rewriting, PC-relative relocation, and cache flushing.
3. **Module Resolution & Dynamic IL2CPP Loading**:
   - Resolves `libil2cpp.so` export APIs dynamically via `dlopen`/`dlsym`.
   - Implements thread-safe deferred initialization: DaringTact hooks are engaged smoothly during engine boot without racing early static constructors.
4. **Data & Translation Directories**:
   - Primary: `/sdcard/Android/media/jp.co.cygames.princessconnectredive/DaringTact/`
   - Fallback 1: `/sdcard/Android/data/jp.co.cygames.princessconnectredive/files/DaringTact/`
   - Fallback 2: `/data/data/jp.co.cygames.princessconnectredive/files/DaringTact/`
   - Place `config.json`, `master.json`, `const_text.json`, `text_settings.json`, and `Story/` JSON translation folders here.
5. **Dual Logging**:
   - **Android Logcat**: Emitted with tag `DaringTact`. View in real-time with:
     ```bash
     adb logcat -s DaringTact
     ```
   - **Disk Log**: Writes `daring_tact.log` directly to the `DaringTact/` files directory on device, allowing easy inspection without root or active ADB logcat.

---

## How to Build

### Option 1: One-Click Android NDK Script (`build_android.bat`)

The included `build_android.bat` script automatically discovers your Android NDK from standard SDK paths:

```cmd
build_android.bat
```

- Outputs:
  - `libs/arm64-v8a/libdaringtact.so`
  - `libs/x86_64/libdaringtact.so`

### Option 2: CMake

```bash
cmake -B build-android \
  -DCMAKE_TOOLCHAIN_FILE=%ANDROID_NDK_ROOT%/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-24
cmake --build build-android --config Release
```

---

## Technical Notes for Developers

When developing or modifying hooks for Android ARM64, adhere strictly to the following conventions:

### 1. AAPCS64 Struct Return Convention (HFAs)
- In the x86_64 Windows MSVC ABI, 12-byte structs like `Vector3` (`float x, y, z`) are returned via a hidden pointer passed in integer register `rcx`.
- In the **ARM64 AAPCS64 ABI**, `Vector3` is a **Homogeneous Floating-Point Aggregate (HFA)**. HFAs are returned and passed directly in floating-point registers `s0, s1, s2`.
- **Never** pass a hidden pointer in integer register `x0` when calling Unity engine methods like `Transform::get_localPosition`. Doing so causes `Transform` to treat the stack address as `this`, resulting in a fatal `SIGSEGV` crash in `libunity.so`.
- Use the platform guard in `ui_hook.cpp`:
  ```cpp
  #ifdef _WIN32
      typedef Vector3* (*GetLocalPositionFn)(Vector3* outVal, void* trans, const void* method);
  #else
      typedef Vector3 (*GetLocalPositionFn)(void* trans, const void* method);
  #endif
  ```

### 2. Method Pointer in IL2CPP Calling Convention
- In IL2CPP, all non-static instance methods pass `Transform* __this` in `x0`, followed by function arguments, and end with the IL2CPP `const MethodInfo* method` in the final register.
- Always include `const void* method` at the end of typedefs and hook signatures (e.g. `StoryCommandPrint`, `StoryChoiceController`) to ensure stack and register alignment.

### 3. Combat Frame Pacing & Game Logic
- **Do not** hook `UnityEngine.Application::set_targetFrameRate` or `Sqlite3Plugin.Query.GetInt` with Dobby inline hooks.
- On Android, inline-hooking `set_targetFrameRate` disrupts internal engine delta timing at 4x battle speed, triggering severe damage multiplier desyncs.
- `GraphicsHook` safely passes native battle framerate (30/60 FPS based on in-game settings) directly to the engine while maintaining a smooth 60 FPS across all menu and story scenes.
