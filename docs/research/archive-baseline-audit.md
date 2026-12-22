# Archive Baseline Audit — Project Eris

- **Baseline Commit:** `ImaterialC/Eris` @ `main` (`2c7b2500c81605effb7c713ab72f8ffd67b3ba56`)
- **Upstream Translation Source:** `ImaterialC/PriconneRe-TL` (PC/DMM BepInEx + XUnity.AutoTranslator)
- **Audit Date:** 2026-12-22
- **Verification Scope:** Static inspection of source, build configs, manifests, binary APK ZIP structure, and read-only workstation toolchain probes. **No native, Gradle, Rust, or Python builds or device runtime executions were run** (`UNVERIFIED` where noted).

---

## 1. Repository Snapshot Overview

The initial commit (`2c7b2500c81605effb7c713ab72f8ffd67b3ba56`) contains one APK file and three archived reference codebases forming an Android (and PC) localization ecosystem for **Princess Connect! Re:Dive JP** (`jp.co.cygames.princessconnectredive`):

| Directory | Component Role | License | Target Platform |
| :--- | :--- | :--- | :--- |
| `Archive/DaringTact-main/` | Native C++ IL2CPP hook & localization runtime (`libdaringtact.so`, `dxgi.dll`) | MIT | Android (`arm64-v8a`, `x86_64`), Windows x64 |
| `Archive/DaringTact-Tools-main/` | Python asset/DB dumper and offline `PriconneRe-TL` translation pack compiler | MIT | Desktop / CI (Python 3.10+) |
| `Archive/HachiDroid-main/` | Kotlin/Compose Android APK patcher & mod manager + Rust `senbei-jni` bridge | GPL-3.0 + AGPL-3.0-only (`senbei-jni`) | Android API 24–37 |
| `Apk/` | Stock game base APK (`12.9.7`, versionCode `327`, 42.19 MB) | Proprietary (Cygames) | Android (base split only) |

---

## 2. Native Runtime Core (`Archive/DaringTact-main`)

### 2.1 Implemented Capabilities (Verified in Source)
- **Android Build & Entry Points:** `jni/Android.mk` and `jni/Application.mk` build `libdaringtact.so` for `arm64-v8a` and `x86_64` (API 24, C++17, `c++_static`, `-Wl,-z,max-page-size=16384`). Entry points `JNI_OnLoad` and `__attribute__((constructor))` spawn a worker (`src/main.cpp`) that polls `dlopen("libil2cpp.so", RTLD_NOLOAD)` and hooks `il2cpp_init` via **Dobby** (`src/hook/dobby/lib/*/libdobby.a`).
- **Six Hook Subsystems (`src/hooks/`):**
  1. `db_hook.cpp`: De-obfuscates 1,000 `v1_<sha256>` SQLite tables (`src/il2cpp/master_tables.inl`) via `Sqlite3Plugin.Query` hooks and tracks `ObscuredString` instances for live hot-reload.
  2. `ui_hook.cpp`: Hooks `Elements.ConstText::Name/Format` (17,406 `eTextId` mappings in `src/il2cpp/etext_ids.inl`), NGUI `UILabel`/`CustomUILabel` (`ui_paths.json`), `UIFont::get_dynamicFont`, and `text_settings.json` layout overrides. Includes ARM64 AAPCS64 HFA `Vector3` ABI guards (`#ifdef _WIN32` vs `#else`).
  3. `story_hook.cpp`: Hooks `StoryManager`/`TutorialStoryManager::StartStory`, `StoryCommandPrint`, `StoryChoiceController::OpenChoiceButton`, and `StoryLogContainer::SetupLogData` (backlog). Supports in-memory script pre-translation, continuation `PRINT` merging, `{0}` player-name preservation, and BBCode/ruby/color tag inheritance.
  4. `texture_hook.cpp` & `texture_mgr.cpp`: Replaces NGUI `UIAtlas` (PNG + UV JSON) and standalone `Texture2D` via `UISprite`, `UITexture`, and `Material` hooks, with `HideFlags.HideAndDontSave` lifecycle protection and GPU-blit auto-dumping.
  5. `bundle_hook.cpp` & `bundle_mgr.cpp`: Redirects `Cute.AssetManager` cache lookups, bypasses Unity AssetBundle CRC32 (`crc = 0`), and redirects CRIWARE `.usm` movies and `.acb`/`.awb` audio.
  6. `graphics_hook.cpp`: Unlocks menu/story FPS up to 60 FPS while detecting `ViewManager::ChangeView -> VIEW_BATTLE (29)` to keep combat timing 100% native (deliberately avoids inline-hooking `Application::set_targetFrameRate` to prevent 4x battle speed desync on Android).
- **Android Storage Search Order (`src/config.cpp:33-74`):**
  1. `/sdcard/Android/media/jp.co.cygames.princessconnectredive/DaringTact` (also `/storage/emulated/0/...`)
  2. `/sdcard/Android/data/jp.co.cygames.princessconnectredive/files/DaringTact`
  3. `/data/data/jp.co.cygames.princessconnectredive/files/DaringTact` (also `/data/user/0/...`)

### 2.2 Verified Gaps, Defects & Risks
1. **CMake Build Defect:** `CMakeLists.txt:8-23` omits `src/hooks/graphics_hook.cpp`, whereas `jni/Android.mk:20-36` includes it and `src/hooks/hooks.h` calls `GraphicsHook::Install()`. CMake Android builds fail to link as-is.
2. **Missing Movie Subtitle JSON Playback:** `DaringTact-Tools-main/README.md:29-32` claims runtime overlay playback of `translations/movies/movie_<id>.json`, but **no JSON movie subtitle parser, cue scheduler, or subtitle renderer exists in `DaringTact-main`**. Only binary `.usm` path redirection is implemented (`bundle_hook.cpp`, `bundle_mgr.cpp`).
3. **Missing Native Plugin Discovery:** `HachiDroid-main` claims DaringTact discovers `libdaringtact_*.so` plugins next to `libdaringtact.so`, but **no C++ plugin loader exists in `DaringTact-main`** (`il2cpp_api.cpp:47-54` only loads `libil2cpp.so`).
4. **No Android In-Game GUI:** Dear ImGui overlay (`src/gui/`) is Windows/DX11-only and excluded from Android builds.
5. **Android Fault-Handling Risk:** `src/platform.h:38-43` maps Windows MSVC `__try`/`__except` to `if (true)` / `else if (false)` (no-op on Android). `src/translation/font_mgr.cpp:64-133` installs a process-wide `SIGSEGV` handler backed by a shared `sigjmp_buf`/flag, which is unsafe if signals occur across threads.
6. **Log Filename Mismatch:** Android writes `daringtact.log` (`src/logger.h:58-72`), Windows writes `daring_tact.log` (`src/logger.h:19-21`), and `ANDROID_GUIDE.md:27` erroneously documents `daring_tact.log`.
7. **Prebuilt Dobby Verification (`UNVERIFIED`):** `src/hook/dobby/lib/arm64-v8a/libdobby.a` (232,876 bytes) and `x86_64/libdobby.a` (256,588 bytes) were not inspected for internal object ABI or 16 KB ELF segment alignment due to missing local binary tools.

### 2.3 Hardcoded Offsets, Positional Indices & Obfuscated Symbols (Update Fragility)

These assumptions are not validated against runtime IL2CPP metadata and represent the primary breakage surface across game updates:

| File | Fragile Assumptions | Source Lines |
| :--- | :--- | :--- |
| `src/il2cpp/il2cpp_api.cpp` | 22 hardcoded `libunity` table RVAs, fixed ARM64 byte signature, fixed `.text` base/size fallback | `:157-181`, `:188-198` |
| `src/hooks/ui_hook.cpp` | Raw struct offsets: `0x10`, `0x58`, `0x60`, `0x80`, `0xAC`, `0xB0`, `0x190`, `0x198`, `0x1A0`, `0x1A8`, `0x1B0`, `0x1B8`, `0x1DC`, `0x1E0`, `0x20C`, `0x210`, `0x220`, `0x221`, `0x22C`, `0x250`, `0x25C`, `0x288`, `0x294`, `0x298`, `0x2C0` | `:124-180`, `:246-293`, `:364-413`, `:528-564`, `:582-809`, `:1287-1365` |
| `src/hooks/story_hook.cpp` | Raw struct offsets: `0x00`, `0x08`, `0x10`, `0x14`, `0x18`, `0x20` (stride `24`), `0x28`, `0x30`, `0x38`, `0x48`, `0x50`, `0x60`, `0x78`, `0x80`, `0x88`, `0x90`, `0x198`, `0x304`, `0x430`; obfuscated classes `BEEMCBAGCAE` / `JNMONIALJPG` and methods `BCLGOLJFIHD`, `GBBKCPKMALH`, `PAHKBAIHOBF`, `FGGNGJDACAC`, `HPLIALLHNAG`, `LNJJODDLLHJ` | `:57-73`, `:135-154`, `:194-196`, `:276-279`, `:398-442`, `:731-735`, `:812-853` |
| `src/hooks/db_hook.cpp` | Offset `0x18`; positional method enumeration indices `8, 9, 18, 29, 33, 55` gated on `methods.size() == 56`; obfuscated fallbacks `FOLKHKIMOIO`/`OBFLFPCEPIA`, `PJGDCBGAJNH`/`GBJKHKANIJO`, `NAMHGBJCOGC`/`DLEODIJLJNG`, `NAPBKDBEEDK`/`AOOFMDLCKCJ` | `:103-105`, `:499-518` |
| `src/hooks/texture_hook.cpp` | Fallback offsets `0x20` (`UIAtlas::material`), `0x1D0` (`UISprite::mAtlas`) | `:79`, `:91` |
| `src/translation/texture_mgr.cpp` | `UISpriteData` fallback offsets `0x10`–`0x44`, Unity/List offsets `0x10`, `0x18`, `0x28` | `:172-184`, `:310-338` |
| `src/translation/font_mgr.cpp` | Unity `m_CachedPtr` offset `0x10` | `:164-168` |

---

## 3. Translation Pipeline & Tools (`Archive/DaringTact-Tools-main`)

### 3.1 Input / Output Contract with `ImaterialC/PriconneRe-TL`
- **JP Dump Inputs:** `dumped_master.json`, `dumped_const_text.json`, `dumped_stories/**/storytimeline_<id>.json`, `dumped_ui_paths.json` (auto-invokes `MasterExtractor` if `dumped_master.json` is missing).
- **Re:TL Inputs Consumed (`translators/retl_matcher.py:1550-1633,3508-3558`):**
  - Accepts `src/BepInEx/Translation/en`, `BepInEx/Translation/en`, or a root containing `Text/`.
  - Reads `Text/**/*.txt` (excluding version/font/resizer files), `_01.resizer.txt` / `_02.resizer.txt`, `Other/atlases`, `Texture/**/*.{png,jpg,jpeg}`, and `RedirectedResources/storydata_*.unity3d`.
- **Native Pack Outputs (`retl_matcher.py:3008-3045,3748-3775`):**
  - `master.json`, `const_text.json`, `story.json`, `stories/<Group>/<Chapter>/storytimeline_<id>.json`, `movies/movie_<id>.json`, `ui_paths.json`, `text_settings.json`, `textures/Atlas/`, `textures/Texture2D/`, and `version.json` (`patch_version`, `retl_commit`, UTC `generated_at`, `counts`).
  - Note: Font `.unity3d` AssetBundles are **not** copied or emitted by the matcher; only typography rules are emitted into `text_settings.json`.

### 3.2 Critical Ownership & Decoupling Findings
1. **Credit / Watermark Stripping Against Owner:** Both `Archive/DaringTact-Tools-main/translators/retl_matcher.py:82-87,1669-1716` and `Archive/DaringTact-main/tools/convert_bepinex.py:128,314-316` explicitly strip translation entries containing `"Priconne TL Team"`, `"Cornelia"`, `"Shinkirou"`, `"Nonstopmop"`, `"Re:TL"`, flower emoji, or version-prefixed patterns. This silently mutates the upstream `PriconneRe-TL` corpus and must be removed under Eris.
2. **External URLs & Hardcoded Remotes:**
   - `https://github.com/ImaterialC/PriconneRe-TL.git` (`retl_matcher.py:20`) — owner's repo (keep).
   - `https://github.com/Expugn/priconne-database/raw/master/master_jp.db` (`extractors/master_extractor.py:10`) — third-party DB source.
   - `https://redive.estertion.win/last_version_jp.json` (`retl_matcher.py:2616`) — third-party version API.
   - `http://prd-priconne-redive.akamaized.net/dl/Resources/{truth_ver}/...` and `/dl/pool/AssetBundles/...` (`retl_matcher.py:2625,2653`) — Cygames HTTP CDN; movie generation asserts `>= 400` outputs, causing offline/partial CI failures.
   - `git@github.com:HachiFridge/DaringTact-tl.git` (`retl_matcher.py:3571,3732`) — external push target (`--push-tl-repo`).
   - `https://github.com/HachiFridge/DaringTact-Tools` (`retl_matcher.py:3663`) — emitted in generated README.
   - Hardcoded developer path `/home/kitfox/DaringTact/assets/translations` (`main.py:272-273`, `retl_matcher.py:3784-3785`) and fixed Windows install paths (`core/config.py:23-25`).

---

## 4. Android Patcher App (`Archive/HachiDroid-main`)

### 4.1 Architecture & Priconne (`Astraea`) Boundary
- **Multi-Game Split:** `Client.kt:35-59` supports `TRACEN` (Umamusume / Hachimi-Edge) and `ASTRAEA` (Priconne JP `jp.co.cygames.princessconnectredive` / DaringTact).
- **Why Priconne Requires Split-APK Patching:** Stock Priconne JP ships behind a native packer (`lib__<hash>__.so`) that owns `Application` and encrypts `libil2cpp.so` and `libnative.so`.
  - **Base split (`AstraeaApkPatcher.kt` + `ApplicationRedirect.kt`):** Replaces `android:name` with `dev.hachifridge.PriconneApplication` (compiled into `extensions.dex`), adds Android storage/media permissions to the manifest, removes `lib__*.so`. `PriconneApplication` reflects `EntryApplication.mContext` and loads `libdaringtact.so`.
  - **Config split (`arm64-v8a`):** Removes `lib__*.so`, writes restored `libil2cpp.so`, `libnative.so`, and `libdaringtact.so` stored uncompressed with 16 KB ZIP alignment, then re-signs (APK Signature Scheme v2/v3) and installs via Shizuku, PackageInstaller, or exports split APKs / XAPK.
- **No Translation Pack Manager:** Astraea **only** downloads/imports the `.so` runtime (`ModSource.kt`) and patches the APK. It has **zero** translation-pack download, update, version-check, or extraction UI. Users currently must deploy `translations/` manually to `/sdcard/Android/media/jp.co.cygames.princessconnectredive/...`.
- **DocumentsProvider Gated Out for Priconne:** `ClientPatcher.kt:744-746` restricts `InternalDataDocumentsProvider` injection strictly to `Client.TRACEN`. Android 13–17 storage access for Priconne beyond manifest permission declarations is `UNVERIFIED`.

### 4.2 Third-Party Branding, Endpoints & Signing Surface
- **App Identity:** `namespace` / `applicationId` = `dev.hachifridge.hachidroid` (`app/build.gradle.kts:13,17`), `REPO_PATH` = `HachiFridge/HachiDroid` (`:25`), `DARINGTACT_REPO` default = `HachiFridge/DaringTact` (`core/DataStore.kt:99`), `HACHIMI_REPO` default = `Tenshou170/Hachimi-Edge` (`:86`).
- **JNI Symbol Coupling:** `app/src/main/rust/senbei-jni/src/lib.rs:77,93,109` hardcodes `Java_dev_hachifridge_hachidroid_core_senbei_SenbeiNative_*`. Renaming the Kotlin package requires updating these exported Rust symbol names.
- **APK Signing Defaults:** `patcher/ApkSigner.kt:28-31,49` uses `CN=HachiDroid`, alias `hachidroid`, password `H@ch1m13697`.
- **Removable Tracen / UPE Code:** `client/tracen/TracenLibrarySafeguard.kt`, `patcher/tracen/{GlbApkPatcher,HachimiExtensionsPatcher,TracenUninstallPatcher}.kt`, `core/UpeMigration.kt`, Umamusume package `<queries>`, `hachidroid://` & `umapatcher-edge://` deep links, `GlbApplication.java`, and Tracen UI/strings/mascots.
- **External Links:** `https://discord.gg/YjBgmuqqYr`, `https://hachimi.noccu.art/docs/hachimi/installing-android`, `https://codeberg.org/api/v1/repos`, `https://shizuku.rikka.app/download`.

### 4.3 Licensing Boundary (Critical)
- `HachiDroid-main` is licensed **GPL-3.0** (`LICENSE`, `NOTICE:1-5`, incorporating Apache-2.0 code from `LeadRDRK/UmaPatcher` and `kairusds/UmaPatcher-Edge`, plus `ReVanced` DocumentsProvider).
- `app/src/main/rust/senbei-jni` is licensed **AGPL-3.0-only** (`Cargo.toml:8-11`) and pins `senbei-engine` and `senbei-io` from `https://github.com/Tenshou170/Senbei` @ `899badab75fd35a1d88602650bcf3c6ef4ba3460`.
- **Implication:**
  - Any derivative of `HachiDroid-main` remains **GPL-3.0** (must preserve copyright/notice attributions and provide full corresponding source code).
  - If `libsenbei_jni.so` is bundled for on-device unpacking, that component carries **AGPL-3.0-only** obligations (full corresponding source offer + prohibition on redistributing restored game binaries). Removing `senbei-jni` removes the AGPL dependency and on-device unpacking (requiring user-supplied unpacked libraries instead).

---

## 5. APK Artifact Inspection (`Apk/`)

- **File:** `Apk/jp.co.cygames.princessconnectredive-327-42191036-1795783569.apk` (42,191,036 bytes, 704 ZIP entries).
- **Manifest:** `package="jp.co.cygames.princessconnectredive"`, `versionName="12.9.7"`, `versionCode="327"`, no `split` attribute (this is the **base APK**), `requiredSplitTypes="base__abi"`.
- **Contents:** `classes.dex`–`classes4.dex`, `assets/bin/Data/data.unity3d`. **Contains NO `lib/` directory** (`lib__*.so`, `libil2cpp.so`, `libnative.so` are absent—those live in the separate `config.arm64_v8a` split) and **NO `assets/bin/Data/Managed/Metadata`**.
- **Repository Hygiene Risk:** Storing a copyrighted 42 MB game APK inside a public GitHub repository carries DMCA takedown risk and bloats git history.

---

## 6. Workstation Toolchain Readiness (Read-Only Probes)

| Tool / Requirement | Observed Local State | Required for Archive Builds |
| :--- | :--- | :--- |
| Java / JDK | `1.8.0_251` (Oracle 64-bit) | **JDK 21** (pinned in Gradle daemon) |
| Android SDK / NDK | `ANDROID_HOME`, `ANDROID_SDK_ROOT`, `ANDROID_NDK_ROOT` all unset; `AppData\Local\Android\Sdk` absent | SDK Platform `android-37`, Build-Tools `37.0.0`, NDK r27+ (r29+ recommended) |
| Native C/C++ Build Tools | `ndk-build.cmd`, `cmake`, `ninja`, `cl.exe` not found on PATH | Android NDK + CMake/ndk-build (and MSVC x64 if PC target kept) |
| Rust Toolchain | `rustc`, `cargo`, `rustup` not found on PATH | Rust 1.85+ with `aarch64-linux-android` target (only if building `senbei-jni`) |
| Python | `py -3` = Python 3.15.1; `Pillow 12.3.0` installed; `UnityPy` **not installed**; `python3` resolves to Windows Store alias | Python 3.10+, `UnityPy`, `Pillow`, `tqdm`, `colorama` |

**Conclusion:** Local native/Android compilation is currently blocked unless toolchains are installed locally or builds are executed via **GitHub Actions CI/CD** (recommended primary build path for Eris).
