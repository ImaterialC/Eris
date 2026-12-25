# Phase 1 Architecture Specification — Eris Native Android Runtime (`runtime/` → `liberis.so`)

- **Status:** Approved for Phase 1 Implementation (Rev 2 + AssetBundle Swap Parity)
- **Date:** 2026-12-25
- **Baseline:** `ImaterialC/Eris` (`main` @ `392ed7a45c58f2c44a6216e3f3c6f6c2ebc4e144`)
- **Governance:** [ADR-001](adr-001-core-decisions.md) · [Roadmap](adoption-roadmap.md) · [Archive Audit](../research/archive-baseline-audit.md) · [APK 327 Inventory](../research/apk-327-inventory.md)
- **Target Game:** *Princess Connect! Re:Dive JP* (`jp.co.cygames.princessconnectredive`, verified stock `12.9.7` / `327`, Unity `6000.0.75f1`)
- **Output Artifact:** `liberis.so` (`arm64-v8a` primary, `x86_64` secondary CI check), 16 KB ELF page-aligned, `c++_static`, serving **Path 1** (pre-patched APK/XAPK export) and **Path 2** (on-device non-root patcher `dev.imaterial.cornelia.eris`), while remaining cleanly decoupled for deferred **Path 3** (Zygisk).

---

## 1. Locked Design Decisions

| Area | Locked Choice |
| :--- | :--- |
| **Hooking Backend** | Pinned source-built **Dobby** via CMake `FetchContent` (`arm64-v8a` + `x86_64`), isolated behind a 1-file `HookEngine` facade (`NearBranch=OFF` for 309.8 MB `libil2cpp.so`, plugins disabled). Swappable to ShadowHook without touching hook subsystems. |
| **JSON Engine** | Vendored **`yyjson`** (MIT, 2 files: `yyjson.h` + `yyjson.c`) — full RFC 8259 + surrogate pairs, low peak RAM, zero exceptions. |
| **Runtime Dumpers** | Lightweight `dump_missing_strings` behind `config.json` toggle (default `false`). Heavy GPU `dump_textures` omitted from Phase 1. |
| **Movie Subtitles & Data AssetBundles** | **Native `.unity3d` AssetBundle Swap** (same approach as `PriconneRe-TL`'s `RedirectedResources`) via `BundleHook` (`Cute.AssetManager` redirection + `crc = 0` bypass on both **sync and async** loaders). Covers `storydata_*.unity3d`, `storydata_movie_*.unity3d` (`SubtitleRecord`), `lipsync_love_*.unity3d`, and `lipsyncothers_gacha_*.unity3d` (`LipSyncOthersRecord`), plus `.usm`/`.acb`/`.awb`. Custom JSON movie subtitle overlay rendering is explicitly deferred. |
| **Java ↔ Native Bridge** | Zero-race 3-phase bootstrap: `ErisApplication` populates `ErisBootstrap` static path fields *before* `System.loadLibrary("eris")`, read synchronously in `JNI_OnLoad`, plus exported `eris_configure_paths(...)` and automatic POSIX fallbacks. |
| **CI NDK & API Baseline** | `ANDROID_PLATFORM=android-24` + NDK r27 LTS (`27.2.12479018`) on `ubuntu-latest`, `ANDROID_STL=c++_static`, automated 16 KB ELF gate (`verify_elf_16kb.py`). |

---

## 2. Structural Improvements Over Archived Reference

- **Zero Windows/Desktop Baggage:** No DX11, Dear ImGui, MinHook, `dxgi`/`version` proxies, `platform.h` Win32 shims, or no-op `__try`/`__except` macros.
- **Metadata-First IL2CPP Resolution:** Resolve field offsets, `List<T>` layouts, and struct array strides dynamically via IL2CPP metadata at init. Drops ~50+ raw hardcoded offsets, 22 `libunity.so` RVAs, ARM64 `.text` byte signatures, `ObscuredString` 6-hook group (`methods.size()==56`, `FOLKHKIMOIO`), dead `etext_ids.inl`, and obfuscated title lookups (`BEEMCBAGCAE`/`JNMONIALJPG`).
- **Zero-Race Storage Bootstrap:**
  - `__attribute__((constructor))` spawns **only** `WaitThread` (logcat-only, zero disk I/O) to poll `libil2cpp.so` and hook `il2cpp_init`.
  - `JNI_OnLoad` reads pre-populated `ErisBootstrap` static path fields (`sPrimaryDir`, `sFallbackDir`) synchronously (or registers `nativeConfigurePaths` with a `250 ms` / `il2cpp_init` fallback) and runs `EnsureStorageBootstrapped()` via `std::call_once` to open `eris.log`, load `config.json`/`eris-pack.json`, and spawn `PackThread`.
  - Pure `dlopen` (future Zygisk) triggers `EnsureStorageBootstrapped()` after a `50 ms` grace window with POSIX fallbacks (`/sdcard/Android/media/jp.co.cygames.princessconnectredive/Eris` → `Android/data/...` → `/data/data/...`).
- **True Multi-Script (Including CJK) Provenance Styling:**
  - Replaces DaringTact's Latin-only heuristic (`hasLatin`) and avoids `!ContainsJapanese(text)` (which breaks Simplified/Traditional Chinese Hanzi packs overlapping `U+4E00–U+9FFF`).
  - Tracks translated outputs in a bounded 64-bit FNV-1a provenance set (`TranslationStore::RecordTranslatedOutput` / `WasTranslatedOutput`, max 131,072 entries) populated by `DBHook`, `UIHook` (`ConstText::Name` + `ConstText::Format` pre-check), and `StoryHook`, plus per-label `lastAppliedText`.
  - Untranslated Japanese UI labels remain 100% untouched.
- **UnityFS Safety Boundary (Font vs Data Bundles):**
  - Eliminates the unsafe process-wide `SIGSEGV` / shared `sigjmp_buf` handler from font loading.
  - `FontManager` pre-validates the 64-byte `UnityFS` header and skips incompatible legacy major versions (e.g., Unity 2018 format 6 `font_nunitobold.unity3d` on Unity 6000) unless `allow_legacy_font_bundles = true`.
  - **`BundleHook` must NOT reject `2018.4.36f1` / `0.0.0` data-only AssetBundles** (`storydata_*`, `storydata_movie_*`, `lipsync_love_*`, `lipsyncothers_gacha_*`): those contain serialized `MonoBehaviour` / `TextAsset` data (no GPU shaders/textures) and are intended to swap directly into `Cute.AssetManager` with `crc = 0`. *(Android Unity 6 deserialization of 2018-header data bundles remains `UNVERIFIED` until Phase 4 hardware testing.)*
- **Lazy Story Timelines & Extensible MasterDB:**
  - Index story timeline paths at startup and parse only the active `storyId` on `StartStory` (release on `ExitStory`) to prevent Android ANRs and high RAM usage.
  - Compile the 1,000 known `v1_<sha256>` table mappings as a built-in baseline and overlay optional `translations/master_tables.json` so future game updates can add table hashes via pack updates without rebuilding `liberis.so`.

---

## 3. Declarative `Il2CppApi` & Hook Subsystems

### 3.1 `Il2CppApi` (`runtime/src/il2cpp/il2cpp_api.{h,cpp}`)
- Declarative `{ symbolName, &fnPtr, isRequired }` table resolved via `dlsym(hIl2Cpp, ...)` with ELF `.dynsym`/`.symtab` fallback on `libil2cpp.so` via `dl_iterate_phdr`.
- Logs `resolved/total` and explicitly lists every missing symbol.
- Required core symbols (`il2cpp_domain_get`, `il2cpp_domain_assembly_open`, `il2cpp_assembly_get_image`, `il2cpp_class_from_name`, `il2cpp_class_get_method_from_name`, `il2cpp_string_new_utf16`): if any is missing, abort hook installation cleanly so the game runs unmodded without crashing.
- Optional/fallback symbols: `il2cpp_method_get_pointer` (`*(void**)method` fallback), `il2cpp_class_array_element_size` (`value_size` / `instance_size` fallback), field offset APIs (graceful per-feature degradation with `[WARN]`).

### 3.2 Six Hook Subsystems (`runtime/src/hooks/`)
1. **`DBHook`:** `Sqlite3Plugin.Query` / `PreparedQuery` / `Connection` hooks; never inline-hooks `GetInt`; skips `unit_data` col `2` kana sort key; records translated outputs in provenance set; zero `ObscuredString` hooks.
2. **`UIHook`:** `ConstText::Name/Format`, `UILabel`/`CustomUILabel`/`UnityEngine.UI.Text`, `UIFont::get_dynamicFont`, `UIPanel::LateUpdate`, `PartsEquipmentDetail` anti-flicker; ARM64 AAPCS64 HFA `Vector3` by-value register convention; pure provenance-driven styling; bounded per-label cache evicted on `OnDisable`.
3. **`StoryHook`:** `StoryManager`/`TutorialStoryManager`, `StoryCommandPrint`, `StoryChoiceController`, `StoryLogContainer::SetupLogData`; lazy per-story JSON load, in-memory `storyCommandList` pre-translation, GC handle cleanup on `ExitStory`, `AllTextLogDictionary` rebuild, non-obfuscated `StoryUtility::GetStoryChaptionTitle`.
4. **`TextureHook` + `TextureManager`:** `UISprite`, `UITexture`, `Material` hooks with recursion guard, `UIAtlas` PNG + `yyjson` UV overrides (via metadata-resolved `UISpriteData`), `HideFlags.HideAndDontSave` (`61`) + `DontDestroyOnLoad` + GC handle pinning.
5. **`BundleHook` + `BundleIndex`:** `Cute.AssetManager::BuildAssetLocalCachePath`, `AssetFileExists`, **`UnityEngine.AssetBundle::LoadFromFile_Internal` AND `LoadFromFileAsync_Internal`** (both bypassing CRC via `crc = 0` for custom/overridden bundles), `CriManaMovieMaterial::set_moviePath`, `CriMana.Player::SetFile`. Indexes `translations/bundles/`, `movies/`, `audio/` recursively with `a/`, `b/`, `m/`, `s/` prefixes.
6. **`GraphicsHook`:** Direct `Application::set_targetFrameRate`/`get_targetFrameRate` icalls (never inline-hooked), `ViewManager::ChangeView -> VIEW_BATTLE (29)` detection keeping 4x battle timing 100% native, monotonic-clock (`>= 500 ms`) rate-limited menu FPS maintenance.

---

## 4. Directory Layout, Lean Tests & CI Gates

```text
runtime/
├── CMakeLists.txt                       # eris_core (host+Android) + eris (liberis.so, 16 KB, version script)
├── cmake/liberis.map                    # Export whitelist: JNI_OnLoad, eris_configure_paths, eris_get_version, eris_get_status_json
├── third_party/yyjson/                  # Vendored MIT yyjson.h + yyjson.c + LICENSE
├── src/
│   ├── android/entry.cpp                # Zero-race 3-phase bootstrap & exported C/JNI API
│   ├── core/{logger,config,utf,text_utils}.{h,cpp}
│   ├── data/{pack_manifest,translation_store,text_settings,bundle_index}.{h,cpp}
│   ├── il2cpp/{il2cpp_api,metadata_resolver}.{h,cpp} + master_tables.inl
│   ├── hook/{hook_engine.h,hook_engine_dobby.cpp}
│   ├── unity/{font_manager,texture_manager}.{h,cpp}
│   └── hooks/{db,ui,story,texture,bundle,graphics}_hook.{h,cpp}
├── scripts/verify_elf_16kb.py           # ELF64 machine, PT_LOAD >= 16 KB, DT_NEEDED & symbol export whitelist gate
└── tests/
    ├── test_utf_and_text.cpp
    ├── test_config_and_manifest.cpp
    └── test_translation_store.cpp       # Includes CJK/Cyrillic/Latin provenance & bundle index tests
.github/workflows/runtime-ci.yml         # Host ASan/UBSan CTest + Android NDK r27 matrix (arm64-v8a, x86_64) + ELF gate
```
