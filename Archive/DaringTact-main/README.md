# DaringTact (Princess Connect! Re:Dive JP Translation & Enhancement Mod)

A high-performance native C++ proxy mod for the Japanese DMM PC release of **Princess Connect! Re:Dive** running on **Unity 6000.0.75f1 (Il2Cpp x64)**.

> 📖 **Translators & Asset Modders:** For complete step-by-step tutorials, file hierarchies, JSON format specifications, AssetBundle font packaging, and layout override reference, see the dedicated [**Translation & Modding Guide (TRANSLATION_GUIDE.md)**](TRANSLATION_GUIDE.md).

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
  * Continuation dialogue block merging, native `{0}` player-name placeholder preservation, episode title resolution, and full in-game Backlog (`StoryLogContainer`) support.
* **`eTextId` Constant UI & Format Strings (`translations/const_text.json`)**:
  * Pre-format string interception before numbers or dates are formatted into C# `string.Format` templates.
  * Prefab `CustomUILabel` inspection, format placeholder auto-sanitization, and Japanese kana sorting protection.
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
  * Dynamic atlas sprite UV & border remapping via `<AtlasName>.json`, engine asset lifecycle protection (`HideFlags.HideAndDontSave`), and lossless GPU blit dumping.
* **AssetBundle, Movie (.usm) & Audio Redirection (`translations/bundles/`, `movies/`, `audio/`)**:
  * Unified cache redirection via `Cute.AssetManager` for AssetBundles, CRIWARE Sofdec2 movies (`.usm`), and audio (`.acb`/`.awb`).
  * Unity AssetBundle CRC32 checksum verification bypass (`crc = 0`) to load custom-built or modified bundles without errors.
* **Asynchronous Background Auto-Dumper**:
  * Dedicated background worker threads flush dirty text dumps and PNG texture dumps off the Unity main thread, ensuring zero frame drops or UI freezes.

---

### 4. Custom Font Engine & Granular Text Layout Override System

* **Authentic Unity AssetBundle Font Loading (`translations/fonts/*.unity3d`)**:
  * Bypasses standalone Unity FreeType limitations by loading pre-compiled `UnityEngine.Font` assets bundled with full glyph tables and materials.
  * Dual-pipeline NGUI font synchronization (`UILabel.mTrueTypeFont` + `UIFont.mDynamicFont`) guarantees smooth, flicker-free typewriter effects in story dialogues.
* **Universal Latin Text Detection & Uniform Global Scaling**:
  * Automatically detects labels displaying English text (even direct database strings) and applies uniform font scaling (e.g. `font_size_scale: 0.85`) across character menus, gacha screens, and UI dialogs alike.
* **Granular Text Layout Engine (`translations/text_settings.json`)**:
  * Precise per-path and global control over font sizing, overflow behaviors (`ShrinkContent`, `ClampContent`, `ResizeFreely`), max lines, text alignment, horizontal/vertical offsets, widget width/height scaling, and character/line spacing.
  * Zero-drift state restoration and live main-thread hot-reloading via the `F1` menu.

---

### 5. Native In-Game ImGui Overlay (`F1`) & Window Management
Press **`F1`** at any time to toggle the embedded DirectX 11 Dear ImGui settings panel:
* **Graphics & Resolution Tab**:
  * **Context-Aware Frame Rate Control**: Unlock up to **60 FPS** in menus and stories (or select **30 FPS**). Automatically detects active combat via `BattleManager` and enforces safe frame pacing during battles to prevent simulation desyncs.
  * **Vertical Sync (VSync)**: Toggle VSync on the fly.
  * **Window Resizing & System Menu Unlock**: Hooks Win32 `EnableMenuItem`, `GetSystemMenu`, `SetWindowLongA`, and `SetWindowLongW` to keep `WS_THICKFRAME` and `WS_MAXIMIZEBOX` active and prevent the game from disabling the title bar Maximize button.
  * **16:9 Aspect Ratio Lock & Presets**: Optional 16:9 aspect-ratio enforcement during border drag-resizing (`WM_SIZING`), one-click resolution presets (`1280x720`, `1600x900`, `1920x1080`, `2560x1440`, `3840x2160`), and a Maximize/Restore button.
* **Translations Tab**:
  * Independently toggle **Translate UI & Menus (`const_text` & `ui_paths`)**, **Translate Master DB (`master.json` & `master/`)**, **Translate Story Dialogue & Choices (`stories/*.json`)**, **Translate Textures & Atlases (`textures/`)**, **Enable Asset & Movie Redirection**, **Dump Untranslated Strings**, and **Dump Textures & Atlases (`dumped_textures/`)**.
  * **Reload Translations from Disk** button to hot-reload all JSON dictionaries, master database tables, UI paths, textures, fonts, and story timelines immediately without restarting the game.
* **Status & Info Tab**:
  * Live counters for cached `ConstText` IDs, `UI Path` entries and nodes, `MasterDB` entries and tables, `Story` lines and timelines, `Custom Textures` loaded, `AssetBundles`/`Movies`/`Audio` indexed, and the currently active Story ID.

---

## 📁 Source Repository Layout (`DaringTact/`)
```text
DaringTact/
├── build.bat                               # Portable MSVC x64 build script
├── README.md                               # Mod documentation & capabilities
├── src/
│   ├── main.cpp                            # DLL entry point & initialization lifecycle
│   ├── logger.h                            # Thread-safe session file logging (daring_tact.log)
│   ├── config.h / .cpp                     # JSON config loader & saver
│   ├── proxy/
│   │   ├── dxgi_proxy.h / .cpp             # DXGI export proxy & SwapChain Present/ResizeBuffers hooks
│   │   └── dxgi.def                        # PE export definition file
│   ├── hook/
│   │   ├── detour.h / .cpp                 # MinHook wrapper with VEH page warm-up
│   │   └── minhook/                        # Embedded MinHook core & HDE64 disassembler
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
│   └── gui/
│       ├── gui.h / .cpp                    # DirectX 11 Dear ImGui overlay & Win32 window resizer
│       └── imgui/                          # Dear ImGui library & Win32/DX11 backends
└── dist/                                   # Output release package ready to copy to game folder
```

---

## ⚙️ Configuration (`DaringTact/config.json`)

The mod reads and saves `config.json` inside the `DaringTact/` directory:

```json
{
  "fps_unlock": true,
  "target_fps": 60,
  "vsync": false,
  "enable_ui_translation": true,
  "enable_master_translation": true,
  "enable_story_translation": true,
  "enable_texture_replacement": true,
  "enable_bundle_redirection": true,
  "enable_custom_font": true,
  "enable_text_settings": true,
  "dump_missing_strings": true,
  "dump_textures": false,
  "allow_window_resize": true,
  "lock_aspect_ratio": true,
  "menu_hotkey": 112
}
```

| Key | Type | Description |
| :--- | :--- | :--- |
| `fps_unlock` | `bool` | Unlocks frame rate up to `target_fps` in menus and stories (automatically enforces safe frame rate in battles). |
| `target_fps` | `int` | Target frame rate cap when `fps_unlock` is enabled (`30` or `60`). |
| `vsync` | `bool` | Enables or disables vertical synchronization. |
| `enable_ui_translation` | `bool` | Enables UI and menu translations (`const_text.json` and `ui_paths.json`). |
| `enable_master_translation` | `bool` | Enables master database translations (`translations/master.json` and `translations/master/`). |
| `enable_story_translation` | `bool` | Enables story timeline translations (`translations/stories/storytimeline_<id>.json`). |
| `enable_texture_replacement` | `bool` | Enables texture and atlas replacements (`translations/textures/[Atlas|Texture2D]/`). |
| `enable_bundle_redirection` | `bool` | Enables custom asset and media overrides (`translations/bundles/`, `movies/`, `audio/`). |
| `enable_custom_font` | `bool` | Enables custom font loading from AssetBundles in `translations/fonts/*.unity3d`. |
| `enable_text_settings` | `bool` | Enables granular layout, overflow, and position overrides from `translations/text_settings.json`. |
| `dump_missing_strings` | `bool` | Automatically dumps untranslated `const_text`, `ui_paths`, `master.mdb` tables, and story timelines to `DaringTact/Dumps/`. |
| `dump_textures` | `bool` | Automatically dumps encountered `Texture2D` and `UIAtlas` graphics and UV JSON manifests to `DaringTact/Dumps/dumped_textures/[Atlas|Texture2D]/`. |
| `allow_window_resize` | `bool` | Unlocks window borders (`WS_THICKFRAME`) and the title bar Maximize button (`WS_MAXIMIZEBOX`). |
| `lock_aspect_ratio` | `bool` | Locks window border drag-resizing to a 16:9 aspect ratio. |
| `menu_hotkey` | `int` | Virtual-Key code for toggling the ImGui overlay (`112` = `VK_F1`). |

---

## 🚀 Installation & Usage

1. Open your Princess Connect! Re:Dive JP installation folder (where `PrincessConnectReDive.exe` and `GameAssembly.dll` are located).
2. Copy the contents of `dist/` (`dxgi.dll` and the `DaringTact/` folder) into the game folder.
3. Launch the game via DMM Game Player.
4. Press **`F1`** in-game to open the DaringTact configuration overlay.

---

## 🛠️ Building from Source

### Prerequisites
* Windows 10/11 x64
* Visual Studio 2022 / 2019 with **Desktop development with C++** (MSVC x64 toolchain)

### Build Steps
Run `build.bat` from the `DaringTact` directory:
```cmd
cd DaringTact
build.bat
```
The script automatically locates `vcvarsall.bat`, compiles all C/C++ sources with `/O2 /std:c++17 /EHsc`, links `dist/dxgi.dll`, and cleans up intermediate `.obj` files.

---

## 👥 Credits & Acknowledgments

* **Antigravity** (Google DeepMind) — Mod architecture, Il2Cpp reverse engineering, VEH code-page compatibility, multi-tier localization framework, texture/atlas replacement engine, and ImGui integration.
* **[MinHook](https://github.com/TsudaKageyu/minhook)** — Minimalistic x64 API Hooking Library for Windows.
* **[Dear ImGui](https://github.com/ocornut/imgui)** — Bloat-free Immediate Mode Graphical User Interface for C++.
* **[Hachimi-Edge](https://github.com/kairusds/Hachimi-Edge)** — Format inspiration for structured story timeline JSON files.

---

## 📜 License & Legal Disclaimer

This project is licensed under the [**MIT License**](LICENSE).

> **Disclaimer:** Princess Connect! Re:Dive and all related assets, characters, and trademarks are the registered property of Cygames, Inc. DaringTact is an unofficial, non-profit fan project created solely for accessibility and community localization. It is not affiliated with, endorsed by, or sponsored by Cygames, Inc. or DMM Games. Use at your own risk.
