# DaringTact (Princess Connect! Re:Dive JP Translation & Enhancement Mod)

A high-performance native C++ translation framework, 60 FPS optimizer, and enhancement mod for **Princess Connect! Re:Dive JP**, supporting both **Windows (DMM PC, x64)** and **Android (arm64-v8a)** running on **Unity 6000.0.75f1 (IL2CPP)**.

> 📖 **Translators & Asset Modders:** For complete step-by-step tutorials, file hierarchies, JSON format specifications, AssetBundle font packaging, and layout override reference, see the dedicated [**Translation & Modding Guide (TRANSLATION_GUIDE.md)**](TRANSLATION_GUIDE.md).
>
> 🔧 **Asset Dumper & Translation Pipeline:** To dump game databases, unpack textures/atlases, or generate native translation files from PriconneRe-TL dictionaries, see the companion repository [**DaringTact-Tools**](https://github.com/HachiFridge/DaringTact-Tools).
>
> 📱 **Android Users & Developers:** For Android architecture details, ARM64 ABI considerations, NDK build instructions, and deployment via **HachiDroid** or **Zygisk**, see the dedicated [**Android Guide (ANDROID_GUIDE.md)**](ANDROID_GUIDE.md).
>
> 🔌 **Plugin Developers:** To author native C/C++ plugins, hook arbitrary game logic, or embed custom ImGui tabs, see the dedicated [**Plugin Development Guide (docs/PLUGIN_DEVELOPMENT.md)**](docs/PLUGIN_DEVELOPMENT.md).

---

## 🌟 Mod Capabilities & Architecture

### 1. Zero-Patch Proxy Loader (`dxgi.dll`)
* Drops directly into the game directory as `dxgi.dll`—no external injectors or game executable modifications required.
* Proxies all standard DXGI API exports (`CreateDXGIFactory`, `CreateDXGIFactory1`, `CreateDXGIFactory2`, etc.) to the system `dxgi.dll` (`C:\Windows\System32\dxgi.dll`).
* Hooks `IDXGISwapChain::Present` and `IDXGISwapChain::ResizeBuffers` via a dummy swapchain vtable lookup to drive graphics controls, handle window resizing, and render the in-game Dear ImGui overlay.

### 2. Encryption-Aware Il2Cpp Interception
* **Priconne Memory Encryption Compatibility**: The game executable encrypts code pages in `GameAssembly.dll` and decrypts them on demand via a Vectored Exception Handler (VEH). Modifying unexecuted pages directly at startup triggers `STATUS_ILLEGAL_INSTRUCTION` (`0xC000001D`).
* DaringTact waits for Il2Cpp initialization, safely warms up target code pages under SEH protection before installing MinHook detours, and hooks unencrypted native plugins (`LibNative.Runtime.dll`) alongside Il2Cpp methods.

---

### 3. Structured Localization Framework

DaringTact intercepts game content across distinct engine layers. See the [**Translation Guide**](TRANSLATION_GUIDE.md) for full tutorials, JSON schemas, and examples.

* **Story & Dialogue Timelines (`translations/stories/storytimeline_<id>.json`)**:
  * In-memory script pre-translation and instant full-story dumping upon entering any story or tutorial.
  * **Tutorial Story Engine & Memory Isolation**: Strictly isolates `TutorialStoryManager` from `StoryManager`-specific struct offsets (`+0x198`) and methods (`CreateAllTextLogDictionary`), preventing `SIGSEGV` crashes. Dynamically parses tutorial story IDs from voice cue commands (`vo_adv_`) in `storyCommandList` and pre-translates multi-`PRINT` dialogue pages, titles, and choices in-memory.
  * Continuation dialogue block merging, native `{0}` player-name placeholder preservation, episode title resolution, secondary `orig_name`/`orig_text` fallbacks, and full in-game Backlog (`StoryLogContainer`) support.
* **`eTextId` Constant UI & Format Strings (`translations/const_text.json`)**:
  * Pre-format string interception before numbers or dates are formatted into C# `string.Format` templates.
  * Prefab `CustomUILabel` inspection, format placeholder auto-sanitization (guaranteeing placeholder parity like `{0:F2}%`), whitespace-only translation rejection, and Japanese kana sorting protection.
* **ID-Based `master.mdb` Database (`translations/master.json` & `translations/master/`)**:
  * Hybrid master DB system: loads unified `master.json` first, and overlays any modular table files (`translations/master/<table_name>.json`) on top.
  * De-obfuscation of all 1,000 hashed SQLite tables (`v1_<sha256>`) into human-readable records (`unit_data`, `skill_data`, `unit_profile`, etc.).
  * Automatic cross-table character name propagation and live in-memory updates via `ObscuredString` interception.
  * Unified auto-purging dumper writes to `DaringTact/Dumps/dumped_master.json`.
* **Component Hierarchy Path UI (`translations/ui_paths.json`)**:
  * GameObject transform path resolution (`UI Root/.../Label`) for static scene prefabs with homonym disambiguation and wildcard fallbacks.
  * Smart filtering to exclude dynamic database/story text from UI dumps.
* **UIAtlas & Texture2D Graphics (`translations/textures/Atlas/` & `Texture2D/`)**:
  * Replaces event banners, gacha splashes, stamps, 4-koma comics, and NGUI `UIAtlas` sprite sheets with custom `.png` files organized into clean `Atlas/` and `Texture2D/` subdirectories.
  * Dynamic atlas sprite UV & border remapping via `<AtlasName>.json`, unified bundle stem resolution (matching `*_Additive` atlases to base `atlasngui_*` bundles so sprite JSONs and atlas PNGs land in the same folder), `.bundle_meta.json` CRC/manifest guard, engine asset lifecycle protection (`HideFlags.HideAndDontSave`), and lossless GPU blit dumping.
* **AssetBundle, Movie (.usm) & Audio Redirection (`translations/bundles/`, `movies/`, `audio/`)**:
  * Unified cache redirection via `Cute.AssetManager` for AssetBundles, CRIWARE Sofdec2 movies (`.usm`), and audio (`.acb`/`.awb`).
  * Unity AssetBundle CRC32 checksum verification bypass (`crc = 0`) to load custom-built or modified bundles without errors.
* **In-Game Cutscene Movie Subtitles (`translations/movies/movie_<id>.json`)**:
  * Real-time subtitle overlay for CRIWARE cutscene movies (`CriWare.CriManaMovieMaterial`) without requiring video re-encoding.
  * Millisecond-accurate cue scheduling (`startTime`, `endTime`, `text`, `speaker`) parsed from 125 movie files (1,831 cues).
  * Fast inline BBCode-to-Unity rich-text markup converter supporting `[b]`, `[i]`, `[color=X]`, and `[size=X]` -> `<b>`, `<i>`, `<color=X>`, `<size=X>`.
  * Thread-safe asynchronous loading and cache lifecycle management using non-recursive synchronization in `Translation::Reload()` to guarantee zero ANRs or deadlocks.
* **Strict JSON Validator & `.corrupt` Quarantine (`src/json_utils.h`)**:
  * Validates every loaded JSON file (`config.json`, translation dictionaries, `text_settings.json`, atlas manifests, `.bundle_meta.json`, `version.json`, and remote patch responses) before parsing.
  * Malformed or truncated JSON files are rejected, logged with line/column diagnostics under `[JsonLinter]` in `daringtact.log`, and automatically renamed to `*.corrupt` (while a malformed `config.json` is quarantined and regenerated with safe defaults).
* **Asynchronous Background Auto-Dumper**:
  * Dedicated background worker threads flush dirty text dumps and PNG texture dumps off the Unity main thread, ensuring zero frame drops or UI freezes (disabled by default via `dump_missing_strings: false` and `dump_textures: false`).

---

### 4. Custom Font Engine & Granular Text Layout Override System

* **Authentic Unity AssetBundle Font Loading (`translations/fonts/*.unity3d`)**:
  * Bypasses standalone Unity FreeType limitations by loading pre-compiled `UnityEngine.Font` assets bundled with full glyph tables and materials.
  * Dual-pipeline NGUI font synchronization (`UILabel.mTrueTypeFont` + `UIFont.mDynamicFont`) guarantees smooth, flicker-free typewriter effects in story dialogues.
  * **Safe Dynamic Font Switching & Atlas-Repack Guard**: Preserves the label's original Unity `Font` for Japanese text, mixed JP/Latin strings, and active font-atlas rebuilds so shared dynamic-font glyph UVs are never invalidated mid-frame or across font changes.
* **Universal Latin Text Detection & Uniform Global Scaling**:
  * Automatically detects labels displaying English text (even direct database strings) and applies uniform global scaling via `global_font_scale_pct` (`60%–150%`, default `100%`).
* **Granular Text Layout Engine (`translations/text_settings.json`)**:
  * Precise per-path and global control over font sizing, overflow behaviors (`ShrinkContent`, `ClampContent`, `ResizeFreely`, `ResizeHeight`), max lines, text alignment, horizontal/vertical offsets, widget width/height scaling, and character/line spacing.
  * **Native NGUI Overflow Preservation**: Leaves `ResizeFreely` and `ResizeHeight` modes intact by default when global overflow is empty (`""`), preventing auto-shrinking labels from collapsing into 1px unreadable text, while optional `auto_shrink_single_line` shrinks overflowing single-line translated labels inside constrained containers.
  * **Multiline Button Label Relaxation**: Automatically relaxes `mMaxLineCount` from 1 to 0 for labels whose translated strings contain `\n` when container height supports it, rendering clean two-line English button captions (e.g. `"Data\nLink"` or `"Back to\nTitle"`).
  * **Whitespace Defense**: Rejects empty or whitespace-only translation strings across all UI text hooks, guaranteeing that blank values never overwrite valid Japanese text.
  * Zero-drift state restoration and live main-thread hot-reloading via the in-game menu.

---

### 5. Native In-Game ImGui Overlay (`F1` / Rebindable Hotkey) & Window Management
Press **`F1`** (or your custom bound key, 4-finger 4x tap on touchscreens, or optional top-left 5x corner tap) at any time to toggle the embedded DirectX 11 Dear ImGui settings panel:
* **Display & Graphics Tab**:
  * **Context-Aware Frame Rate Control**: Unlock up to **120 FPS** in menus and stories (or select **30** / **60 FPS**). Automatically detects active combat via `BattleManager` and enforces safe frame pacing during battles to prevent simulation desyncs.
  * **Vertical Sync (VSync)**: Toggle VSync on the fly.
  * **Window Resizing & System Menu Unlock**: Hooks Win32 `EnableMenuItem`, `GetSystemMenu`, `SetWindowLongA`, and `SetWindowLongW` to keep `WS_THICKFRAME` and `WS_MAXIMIZEBOX` active and prevent the game from disabling the title bar Maximize button.
  * **16:9 Aspect Ratio Lock & Presets**: Optional 16:9 aspect-ratio enforcement during border drag-resizing (`WM_SIZING`), one-click resolution presets (`1280x720`, `1600x900`, `1920x1080`, `2560x1440`, `3840x2160`), and a Maximize/Restore button.
* **Translations Tab**:
  * Toggle **Enable All Translations** (UI, Master DB, Story, and Texture replacement together), **Asset & Bundle Redirection**, and the **Top-Left Corner 5x Tap Menu Gesture**.
  * **Reload Translations from Disk** button to hot-reload all JSON dictionaries, master database tables, UI paths, textures, fonts, layout rules, and story timelines immediately without restarting the game.
* **Patch Updates Tab**:
  * Built-in OTA updater (`OtaUpdater`) that checks remote manifest metadata against local `DaringTact/translations/version.json` and lets you inspect or sync updated translation packs in-game.
* **Status & Info Tab**:
  * Interactive **Menu Hotkey Rebind** (`Click to Rebind`, press any key or `Esc` to cancel, plus **Reset (F1)**) saved to `menu_hotkey`.
  * **Enable translation debug settings** toggle, which unlocks three hidden developer tabs below:
* **Hidden Developer Tabs (gated by `enable_translation_debug`)**:
  * **Translation Debug**: Granular localization toggles (`const_text & ui_paths`, Master DB, Story, Textures, Custom Font, `text_settings.json`, **Auto-Shrink Single-Line Labels**), **Global UI Font Scale (%)** slider (`70%–130%`), **Asset Auto-Dumper** toggles (`Dump Untranslated Strings` & `Dump Textures & Atlases`), **Translation Cache Metrics**, and **Active Story Timeline** status.
  * **Label Inspector**: Scan and inspect live active `UILabel` paths in the current scene.
  * **Text Debugger**: Capture, filter, and inspect recent UI/Story translation lookups, matched dictionaries (`UIPath`, `ConstText`, `MasterDB`, `StoryTimeline`, `StoryDict`, `MovieSubtitle`), and untranslated strings.

---

### 6. Native C-ABI Plugin Subsystem (Windows & Android)
Inspired by the architecture of [Hachimi-Edge](https://github.com/HachiFridge/Hachimi-Edge), DaringTact includes a modular native C-ABI plugin system:
* **Zero Managed Runtimes**: Plugins run directly as native dynamic libraries (`.dll` on Windows x64, `.so` on Android ARM64) without requiring BepInEx, HarmonyX, or CoreCLR.
* **Auto-Discovery**: Scans `<ModDir>/plugins/` automatically at startup and supports dynamic hot-reloading from the in-game menu.
* **Deep Il2Cpp API**: Full access to Il2Cpp classes, method addresses, dynamic `runtime_invoke`, field offsets, object instantiations, unboxing, and managed string conversions.
* **Detour Hooking**: Direct function detour hooking powered by MinHook (Windows) and Dobby (Android).
* **In-Game UI Embedding**: Plugins can embed custom settings, toggles, and status monitors directly into DaringTact's Dear ImGui menu.
* For tutorials and the complete C-ABI specification, see [**Plugin Development Guide (docs/PLUGIN_DEVELOPMENT.md)**](docs/PLUGIN_DEVELOPMENT.md) and [`examples/example_plugin/`](examples/example_plugin/).

---

## 📁 Source Repository Layout (`DaringTact/`)
```text
DaringTact/
├── build.sh                                # Unified build script (windows | android | all | clean)
├── build_windows.sh                        # Linux/macOS cross-compilation script (Clang-CL + xwin)
├── build_android.sh                        # Linux/macOS Android NDK build script (arm64-v8a)
├── CMakeLists.txt                          # Cross-platform CMake configuration
├── include/                                # Public Plugin SDK headers
│   ├── daringtact_plugin.h                 # Pure C-ABI interface definition
│   └── daringtact_plugin.hpp               # Modern C++ helper wrapper namespace
├── examples/                               # Reference plugins
│   └── example_plugin/                     # Compilable Windows (.dll) & Android (.so) plugin
├── docs/                                   # Documentation
│   └── PLUGIN_DEVELOPMENT.md               # Complete plugin development & migration guide
├── jni/                                    # Android NDK build scripts (Android.mk, Application.mk)
├── README.md                               # Mod documentation & capabilities
├── ANDROID_GUIDE.md                        # Android architecture, build & deployment guide
├── TRANSLATION_GUIDE.md                    # Localization schema, asset overrides & font guide
├── src/
│   ├── main.cpp                            # Entry points (Windows DllMain / Android JNI & constructor)
│   ├── platform.h                          # Cross-platform SEH & safe memory access shims
│   ├── logger.h                            # Thread-safe dual session logging (daringtact.log & Android logcat)
│   ├── config.h / .cpp                     # JSON config loader & saver
│   ├── json_utils.h                        # Strict JSON validator, BOM handling & .corrupt quarantine helper
│   ├── version.rc                          # Windows DLL version resource metadata
│   ├── proxy/
│   │   ├── dxgi_proxy.h / .cpp             # DXGI export proxy & SwapChain Present/ResizeBuffers hooks
│   │   ├── dxgi.def                        # DXGI PE export definition file
│   │   ├── version_proxy.h / .cpp          # Alternative version.dll export proxy
│   │   └── version.def                     # version.dll PE export definition file
│   ├── hook/
│   │   ├── detour.h / .cpp                 # Hook abstraction layer (MinHook on Windows, Dobby on Android)
│   │   ├── minhook/                        # Embedded MinHook core & HDE64 disassembler (Windows x64)
│   │   └── dobby/                          # Embedded Dobby inline hook library (Android arm64-v8a)
│   ├── il2cpp/
│   │   ├── il2cpp_api.h / .cpp             # Il2Cpp runtime API resolver
│   │   ├── il2cpp_utils.h / .cpp           # UTF-8 <-> UTF-16 string helpers
│   │   ├── etext_ids.inl                   # 17,406 eTextId enum-to-name mappings
│   │   └── master_tables.inl               # 1,000 master.mdb v1_<sha256> table & column hash mappings
│   ├── hooks/
│   │   ├── hooks.h                         # Subsystem hook coordinator
│   │   ├── db_hook.cpp                     # Sqlite3Plugin & ObscuredString master.mdb database hooks
│   │   ├── ui_hook.cpp                     # TextManager (const_text) & NGUI UILabel (ui_paths) hooks
│   │   ├── story_hook.cpp                  # StoryManager, StoryCommandPrint & StoryLogContainer story hooks
│   │   ├── texture_hook.cpp                # UIAtlas, UITexture & Material texture hooks
│   │   ├── bundle_hook.cpp                 # Cute.AssetManager & CriMana bundle/movie hooks
│   │   └── graphics_hook.cpp               # Context-aware FPS unlocker, VSync & battle detector
│   ├── translation/
│   │   ├── translation_mgr.h / .cpp        # Story, const_text, master DB & UI path translation manager
│   │   ├── texture_mgr.h / .cpp            # PNG loader, ImageConversion, atlas UV overrides & background dumper
│   │   ├── font_mgr.h / .cpp               # Unity AssetBundle font loader & NGUI synchronization
│   │   ├── text_setting_mgr.h / .cpp       # Granular text layout, sizing & position override engine
│   │   └── bundle_mgr.h / .cpp             # AssetBundle, movie & audio override manager
│   ├── gui/
│   │   ├── gui.h / .cpp                    # DirectX 11 Dear ImGui overlay & Win32 window resizer
│   │   ├── android_gui.h / .cpp            # Android native Canvas/View overlay, DT badge & card menu
│   │   └── imgui/                          # Dear ImGui library & Win32/DX11 backends
│   └── updater/
│       └── ota_updater.h / .cpp            # OTA translation patch checker & downloader (`version.json`)
└── dist/                                   # Output release package ready to copy to game folder
```

---

## ⚙️ Configuration (`DaringTact/config.json`)

The mod reads and saves `config.json` inside the `DaringTact/` directory. If `config.json` is malformed, `StrictJsonValidator` quarantines it to `config.json.corrupt` and regenerates default settings:

```json
{
  "fps_unlock": true,
  "target_fps": 60,
  "vsync": false,
  "enable_ui_translation": true,
  "enable_master_translation": true,
  "enable_story_translation": true,
  "enable_texture_replacement": true,
  "enable_custom_font": true,
  "enable_text_settings": true,
  "auto_shrink_single_line": true,
  "global_font_scale_pct": 100,
  "enable_bundle_redirection": true,
  "dump_missing_strings": false,
  "dump_textures": false,
  "enable_translation_debug": false,
  "allow_window_resize": true,
  "lock_aspect_ratio": true,
  "enable_corner_gesture": false,
  "show_floating_badge": true,
  "menu_hotkey": 112
}
```

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `fps_unlock` | `bool` | `true` | Unlocks frame rate up to `target_fps` in menus and stories (enforces safe combat frame pacing in battle). |
| `target_fps` | `int` | `60` | Target frame rate cap when `fps_unlock` is enabled (`30`–`120` in config, presets `30` / `60` / `120`). |
| `vsync` | `bool` | `false` | Enables or disables vertical synchronization. |
| `enable_ui_translation` | `bool` | `true` | Enables UI and menu translations (`const_text.json` and `ui_paths.json`). |
| `enable_master_translation` | `bool` | `true` | Enables master database translations (`translations/master.json` and `translations/master/`). |
| `enable_story_translation` | `bool` | `true` | Enables story timeline translations (`translations/stories/storytimeline_<id>.json`). |
| `enable_texture_replacement` | `bool` | `true` | Enables texture and atlas replacements (`translations/textures/[Atlas\|Texture2D]/`). |
| `enable_custom_font` | `bool` | `true` | Enables custom font loading from AssetBundles in `translations/fonts/*.unity3d`. |
| `enable_text_settings` | `bool` | `true` | Enables granular layout, overflow, and position overrides from `translations/text_settings.json`. |
| `auto_shrink_single_line` | `bool` | `true` | Automatically shrinks overflowing single-line translated labels to prevent vertical overlap. |
| `global_font_scale_pct` | `int` | `100` | Global UI font scaling percentage (`60`–`150` clamped in config; `70`–`130` slider in UI). |
| `enable_bundle_redirection` | `bool` | `true` | Enables custom asset and media overrides (`translations/bundles/`, `movies/`, `audio/`). |
| `dump_missing_strings` | `bool` | `false` | Automatically dumps untranslated `const_text`, `ui_paths`, `master.mdb` tables, and story timelines to `DaringTact/Dumps/`. |
| `dump_textures` | `bool` | `false` | Automatically dumps encountered `Texture2D` and `UIAtlas` graphics, UV manifests, and `.bundle_meta.json` to `DaringTact/Dumps/dumped_textures/[Atlas\|Texture2D]/`. |
| `enable_translation_debug` | `bool` | `false` | Unlocks the hidden translation developer tabs (**Translation Debug** / **TL Debug**, **Label Inspector**, and **Text Debugger**) in the in-game menu. |
| `allow_window_resize` | `bool` | `true` | Unlocks window borders (`WS_THICKFRAME`) and the title bar Maximize button (`WS_MAXIMIZEBOX`) on Windows. |
| `lock_aspect_ratio` | `bool` | `true` | Locks window border drag-resizing to a 16:9 aspect ratio on Windows. |
| `enable_corner_gesture` | `bool` | `false` | Enables the 5-tap top-left corner gesture to toggle the in-game overlay. |
| `show_floating_badge` | `bool` | `true` | Shows or hides the draggable floating `DT` menu button on Android. |
| `menu_hotkey` | `int` | `112` | Win32 Virtual-Key code for toggling the ImGui overlay on Windows (`112` = `0x70` / `VK_F1`). |

---

## 🚀 Installation & Usage

1. Open your Princess Connect! Re:Dive JP installation folder (where `PrincessConnectReDive.exe` and `GameAssembly.dll` are located).
2. Copy the contents of `dist/` (`dxgi.dll` and the `DaringTact/` folder) into the game folder.
3. Launch the game via DMM Game Player.
4. Press **`F1`** in-game to open the DaringTact configuration overlay.

---

## 🛠️ Building from Source

### Prerequisites

* **Windows Host**:
  * Windows 10/11 x64
  * Visual Studio 2022 / 2019 with **Desktop development with C++** (MSVC x64 toolchain)
  * Android NDK r25+ (for Android target)
* **Linux / macOS Host**:
  * LLVM toolchain: `clang-cl`, `lld-link`, `llvm-rc` (e.g. `sudo pacman -S clang lld llvm` or `brew install llvm`)
  * [xwin](https://github.com/Jake-Shadle/xwin) or [cargo-xwin](https://github.com/rust-cross/cargo-xwin) for MSVC CRT & Windows SDK sysroot headers (avoids MinGW runtime quirks and produces pure Windows MSVC ABI binaries):
    ```bash
    cargo install cargo-xwin
    cargo-xwin env --target x86_64-pc-windows-msvc
    ```
  * Android NDK r25+ (exported as `ANDROID_NDK_ROOT`)

---

### Building on Linux / macOS (Unified Script)

Use the unified `./build.sh` script to cross-compile for Windows, Android, or both:

```bash
# Build both Windows (dxgi.dll) and Android (libdaringtact.so)
./build.sh

# Build specific target
./build.sh windows   # Outputs dist/dxgi.dll
./build.sh android   # Outputs libs/arm64-v8a/libdaringtact.so

# Clean build artifacts
./build.sh clean
```

Or build with CMake:

```bash
# Windows (x86_64 MSVC ABI via xwin)
cmake -B build-win -GNinja -DCMAKE_TOOLCHAIN_FILE=cmake/xwin-toolchain.cmake
cmake --build build-win

# Android (arm64-v8a)
cmake -B build-android -GNinja \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-24
cmake --build build-android
```

---

### Building on Windows (Batch Scripts)

**Windows (`dxgi.dll`):**
Run `build.bat` from the `DaringTact` directory:
```cmd
build.bat
```
The script automatically locates `vcvarsall.bat`, compiles all C/C++ sources with `/O2 /std:c++17 /EHsc`, links `dist/dxgi.dll`, and cleans up intermediate `.obj` files.

**Android (`libdaringtact.so` arm64-v8a):**
Run `build_android.bat`:
```cmd
build_android.bat
```
Outputs `libs/arm64-v8a/libdaringtact.so`. See [**ANDROID_GUIDE.md**](ANDROID_GUIDE.md) for detailed deployment instructions.

---

## 👥 Credits & Acknowledgments

* **Antigravity** (Google DeepMind) — Mod architecture, Il2Cpp reverse engineering, VEH code-page compatibility, multi-tier localization framework, texture/atlas replacement engine, and ImGui integration.
* **[MinHook](https://github.com/TsudaKageyu/minhook)** — Minimalistic x64 API Hooking Library for Windows.
* **[Dobby](https://github.com/jmpews/Dobby)** — Lightweight, multi-platform, multi-architecture hook framework for Android ARM64 inline hooking.
* **[Dear ImGui](https://github.com/ocornut/imgui)** — Bloat-free Immediate Mode Graphical User Interface for C++.
* **[Hachimi-Edge](https://github.com/kairusds/Hachimi-Edge)** — Format inspiration for structured story timeline JSON files.

---

## 📜 License & Legal Disclaimer

This project is licensed under the [**MIT License**](LICENSE).

> **Disclaimer:** Princess Connect! Re:Dive and all related assets, characters, and trademarks are the registered property of Cygames, Inc. DaringTact is an unofficial, non-profit fan project created solely for accessibility and community localization. It is not affiliated with, endorsed by, or sponsored by Cygames, Inc. or DMM Games. Use at your own risk.
