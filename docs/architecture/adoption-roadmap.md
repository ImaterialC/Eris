# Project Eris — Clean-Sheet Implementation Roadmap

- **Status:** Active Plan (Aligned with [ADR-001](adr-001-core-decisions.md))
- **Baseline Reference:** [Archive Baseline Audit](../research/archive-baseline-audit.md)
- **Target Platform:** Android (`arm64-v8a` primary, `x86_64` Android emulator secondary)
- **Android Application ID:** `dev.imaterial.cornelia.eris`

---

## 1. Clean-Sheet Monorepo Structure

`Archive/` and `Apk/` remain untouched as frozen reference directories while Eris is engineered cleanly from scratch:

```text
Eris/
├── docs/                  # Canonical English docs, ADRs, specs, user/translator guides
├── runtime/               # Clean-sheet Android C++17 IL2CPP engine -> liberis.so (CMake + NDK)
├── compiler/              # Clean-sheet Python PriconneRe-TL -> Eris Pack compiler (zero credit-stripping)
├── patcher/               # Clean-sheet Priconne-only Android app (dev.imaterial.cornelia.eris)
│                          # + shared APK/XAPK patching & private-export pipeline (Paths 1 & 2)
├── .github/workflows/     # Automated CI/CD (Android NDK liberis.so, Eris Pack, Patcher APK, private export)
├── Archive/               # Frozen read-only reference snapshots
└── Apk/                   # Official stock game APK/split/XAPK reference (private repo)
```

> **Root / Zygisk (Path 3):** Explicitly deferred until after Paths 1 & 2 are verified on real non-rooted hardware. `runtime/` keeps `liberis.so` self-contained so a future Zygisk loader can attach to it without runtime refactoring.

---

## 2. Clean-Sheet Engineering Pillars

### Phase 1 — Native Android Runtime (`runtime/` -> `liberis.so`) + NDK CI
- **Pure Android C++17 + CMake:** Zero Windows DX11/ImGui/MinHook/Win32-shim clutter (`platform.h` Win32 emulation dropped; native POSIX/`std::filesystem` used directly).
- **Resilient IL2CPP Resolution:** Prefer runtime metadata resolution (`il2cpp_class_get_field_from_name` / `il2cpp_field_get_offset`) over raw hardcoded struct offsets, keeping numeric offsets only as logged fallbacks.
- **Fault Safety on Android ARM64:** Remove no-op `__try`/`__except` illusions and unsafe process-wide `SIGSEGV` / shared `sigjmp_buf` handling; enforce explicit null/bounds/object-liveness checks.
- **Preserved Critical Invariants:**
  - Inline hooking on `arm64-v8a` & `x86_64` with verified **16 KB ELF page alignment** (`-Wl,-z,max-page-size=16384`).
  - ARM64 AAPCS64 HFA `Vector3` register-return calling convention.
  - Native combat timing preservation (never inline-hook `Application::set_targetFrameRate`; detect `ViewManager::ChangeView -> VIEW_BATTLE`).
  - Core localization layers: `master`, `const_text`, `stories` (+ backlog), `ui_paths`, `textures` (`Atlas` + `Texture2D`), `bundles/movies/audio`, custom Unity AssetBundle fonts, and `text_settings.json`.
  - Clean storage layout under `/sdcard/Android/media/jp.co.cygames.princessconnectredive/Eris/` (with app-storage fallbacks) and unified `eris.log` + logcat tag `Eris`.
- **GitHub Actions CI:** Compiles `liberis.so` (`arm64-v8a`, `x86_64`) via Android NDK and verifies 16 KB ELF `PT_LOAD` alignment automatically.

### Phase 2 — Open Translation Pack Spec & Compiler (`compiler/`) + Pack CI
- **Standardized Multi-Language Pack Format (`docs/specs/translation-pack-format.md`):**
  - Defines `eris-pack.json` manifest (language code, display name, author/team, upstream commit, SHA-256, file counts, minimum `liberis` version) so any fan-translation branch in any language can host packs in its own GitHub repository.
- **Clean-Sheet `PriconneRe-TL` Compiler:**
  - Zero credit-stripping filters (preserves all `PriconneRe-TL` / owner attributions).
  - Bundles `PriconneRe-TL` custom font AssetBundles (`src/BepInEx/Translation/en/Font/*.unity3d`) alongside compiled JSONs and textures.
  - Zero hardcoded user paths or third-party push targets; offline/CI-safe (optional CDN fetches).

### Phase 3 — Path 1 (Private Patched APK/XAPK Builder) & Path 2 (On-Device Android App `dev.imaterial.cornelia.eris`)
- **Shared Core Patching Pipeline (Powers Both Paths 1 & 2):**
  - Unpacks encrypted `libil2cpp.so` & `libnative.so` from stock `config.arm64_v8a` split, strips `lib__<hash>__.so` packer stubs, injects minimal `ErisApplication` (`System.loadLibrary("eris")`) + `liberis.so`, 16 KB aligns stored `.so` entries, and signs with APK Signature Scheme v2/v3.
  - **Path 1 (Private Distribution Output):** Repeatable export/build flow producing ready-to-install patched APK/XAPK artifacts for private distribution outside `ImaterialC/Eris` (using owner's private signing key).
  - **Path 2 (On-Device Android App `dev.imaterial.cornelia.eris`):** Clean Material 3 Compose app (zero Umamusume/Tracen/Hachimi/UPE code) supporting:
    1. On-device APK/XAPK patching (Shizuku, System PackageInstaller, or Export APK/XAPK).
    2. **Multi-Repo Translation Pack Manager:** Editable GitHub repository URL field (defaulting to official `ImaterialC` English pack), version check, SHA-256 verified download, and extraction into Priconne's Eris directory.
    3. Android 13–17 storage access reliability (SAF / optional `DocumentsProvider` export for Priconne).

### Phase 4 — Real Non-Root Device Verification
- End-to-end validation on physical non-rooted Android `arm64-v8a` hardware: install patched APK/XAPK (Paths 1 & 2), verify pack download via custom GitHub URL, menus/MasterDB/stories/textures/fonts rendering, and 4x battle speed stability.
