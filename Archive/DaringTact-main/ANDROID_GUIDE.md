# DaringTact (Android Edition)

A high-performance native translation framework, 60 FPS optimizer, and modding runtime for **Princess Connect! Re:Dive JP** on Android.

---

## Architecture & System Overview

1. **Target Architecture**:
   - `arm64-v8a` (Target: 64-bit Android devices & modern emulators)
2. **Hooking Engine**:
   - Uses **Dobby** instead of MinHook to support ARM64/AArch64 inline instruction rewriting, PC-relative relocation, and cache flushing.
3. **Module Resolution & Dynamic IL2CPP Loading**:
   - Resolves `libil2cpp.so` export APIs dynamically via `dlopen`/`dlsym`.
   - Implements thread-safe deferred initialization: DaringTact hooks are engaged smoothly during engine boot without racing early static constructors.
4. **Data & Translation Directories** (`Config::GetModDirectory()`), first match wins:
   - `/sdcard/Android/media/jp.co.cygames.princessconnectredive/DaringTact/` — preferred; created on first run
   - `/storage/emulated/0/Android/media/jp.co.cygames.princessconnectredive/DaringTact/`
   - `/sdcard/Android/data/jp.co.cygames.princessconnectredive/files/DaringTact/`
   - `/storage/emulated/0/Android/data/jp.co.cygames.princessconnectredive/files/DaringTact/`
   - `/data/data/jp.co.cygames.princessconnectredive/files/DaringTact/` — last resort, internal storage

   All of these are directories the game itself owns, so no storage permission is needed.
   Place `config.json` and the `translations/` folder (`master.json`, `const_text.json`, `ui_paths.json`, `text_settings.json`, `version.json`, `stories/`, `textures/`, `fonts/`, `bundles/`) here.
   If `config.json` or any translation/manifest JSON is malformed on disk, DaringTact's `StrictJsonValidator` logs a `[JsonLinter]` warning to `daringtact.log`, renames the broken file with a `.corrupt` suffix, and skips or regenerates safe defaults (`dump_missing_strings` and `dump_textures` default to `false`).
5. **Dual Logging**:
   - **Android Logcat**: Emitted with tag `DaringTact`. View in real-time with:
     ```bash
     adb logcat -s DaringTact
     ```
   - **Disk Log**: Writes `daringtact.log` directly to the active `DaringTact/` directory on device (falling back to internal `files/daringtact.log` if that directory cannot be written), allowing easy inspection without root or active ADB logcat.

---

## How to Build

### Option 1: One-Click Android NDK Script

**On Windows:**
```cmd
build_android.bat
```

**On Linux / macOS:**
```bash
./build_android.sh
# Or using the unified builder:
./build.sh android
```

The scripts automatically discover your Android NDK from standard SDK paths or environment variables (`ANDROID_NDK_ROOT`, `ANDROID_NDK_HOME`, `NDK_ROOT`).

- Output:
  - `libs/arm64-v8a/libdaringtact.so`
  - `dist/android/libdaringtact.so`

### Option 2: CMake

```bash
# Windows
cmake -B build-android \
  -DCMAKE_TOOLCHAIN_FILE=%ANDROID_NDK_ROOT%/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-24
cmake --build build-android --config Release

# Linux / macOS
cmake -B build-android -GNinja \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-24
cmake --build build-android
```

---

## Deployment & Loading Methods

### Method 1: HachiDroid (Recommended)
[**HachiDroid**](https://github.com/HachiFridge/HachiDroid) natively manages DaringTact (the Astraea family) on Android:
* Automatically unpacks CrackProof-protected libraries (`libil2cpp.so` and `libnative.so`) on-device via embedded Senbei.
* Strips CrackProof stubs, injects `libdaringtact.so` into `lib/arm64-v8a/`, and launches the mod safely via `PriconneApplication`.
* Can install via Root Mount, Shizuku (elevated non-root), or patched APK export.

### Method 2: Zygisk / Magisk / KernelSU
For rooted devices with Zygisk enabled:
* Inject `libdaringtact.so` directly into the game process (`jp.co.cygames.princessconnectredive`) at zygote fork time.
* The native constructor in `libdaringtact.so` will initialize the background worker and hook into `il2cpp_init`.

---

## In-Game Native Menu & Debugging

DaringTact includes an embedded Android View/Canvas modal overlay (`src/gui/android_gui.cpp`) with zero external UI dependencies:

* **Opening the Menu**:
  * **Floating `DT` Badge** (`show_floating_badge: true` by default): Draggable button overlay that opens the settings card on tap.
  * **Touch Gestures**: 4-finger 4x tap anywhere on screen, or optional top-left corner 5x tap gesture (`enable_corner_gesture`).
* **Tabs**:
  * **Translations**: Toggle **Enable All Translations** (UI, Master DB, Story, and Textures together — without altering `dump_textures`), **Asset & Bundle Redirection**, **Hot-Reload Translations**, and check/apply **OTA Patch Updates** (`OtaUpdater`).
  * **Display**: Toggle FPS Unlock, pick **30 / 60 / 120 FPS** presets or drag the `30–120 FPS` slider (combat-safe frame pacing enforced in battle), and configure `Show Floating DT Badge` and `Top-Left Corner 5x Tap`.
  * **Diagnostics**: View live translation cache counts and `OtaUpdater` manifest status, plus toggle **Enable translation debug settings** (`enable_translation_debug`) to reveal the hidden `TL Debug` tab.
  * **TL Debug** *(hidden until enabled in Diagnostics)*: Toggle individual translation layers, adjust **Font Scale** (`0.80x / 0.90x / 1.00x` presets or `70%–130%` slider), control **Dump Untranslated Strings** (`dump_missing_strings`, default `false`) and **Dump Textures & Atlases** (`dump_textures`, default `false`), run **Scan Active UI Paths**, and use the interactive **Text Debugger** (capture, refresh, clear).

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

### 3. 16 KB Memory Pages (Android 15+)

Devices running Android 15 or later may use 16 KB memory pages, and the game targets a
recent API level, so arm64 binaries must have their loadable segments aligned to 16384.
`jni/Android.mk` and `CMakeLists.txt` pass `-Wl,-z,max-page-size=16384` for arm64-v8a.
NDK r28 and later already align this way by default; the flag pins the behaviour for
older toolchains (r27 needs it, r26 cannot produce 16 KB compatible output at all).
Verify a build with `llvm-readelf -l libs/arm64-v8a/libdaringtact.so` and check that every
`LOAD` line ends in `0x4000`.

### 4. Combat Frame Pacing & Game Logic
- **Do not** hook `UnityEngine.Application::set_targetFrameRate` or `Sqlite3Plugin.Query.GetInt` with Dobby inline hooks.
- On Android, inline-hooking `set_targetFrameRate` disrupts internal engine delta timing at 4x battle speed, triggering severe damage multiplier desyncs.
- `GraphicsHook` safely passes native battle framerate (30/60 FPS based on in-game settings) directly to the engine while supporting unlocked **30–120 FPS** (`target_fps` presets: `30 / 60 / 120`) across menu and story scenes.

### 5. TutorialStoryManager vs StoryManager Memory Isolation
- Both `Elements.StoryManager` and `Elements.TutorialStoryManager` inherit from `Elements.BaseStoryManager` (`storyCommandList` at offset `+0xb0`).
- However, their derived class layouts diverge above offset `+0x178`. `StoryManager` stores `StoryScene` at `+0x198` (with `PlayStoryId` at `+0x304`), while `TutorialStoryManager` stores `commandTimeScaleButton` (`UIButton*`) at `+0x198`.
- Calling `UpdateStoryIdFromManager` on a `TutorialStoryManager*` dereferences `commandTimeScaleButton + 0x304` as invalid pointer memory, reading bogus story IDs (e.g. `110` instead of `11`).
- Furthermore, calling `StoryManager::CreateAllTextLogDictionary` on a `TutorialStoryManager*` instance corrupts internal state and triggers a fatal `SIGSEGV` (`SEGV_ACCERR`) in `libil2cpp.so`.
- DaringTact strictly isolates `TutorialStoryManager` instances, resolving tutorial story IDs dynamically from audio cue commands (`cmd.number == 12` `vo_adv_<storyId>_`) in `storyCommandList` (falling back to `113` for unvoiced Kokkoro tutorials) and executing safe in-memory pre-translation of multi-`PRINT` dialogue pages before script execution begins.
