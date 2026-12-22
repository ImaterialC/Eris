# Project Eris — Clean-Sheet Implementation Roadmap

- **Status:** Active Architectural Plan (Aligned with [ADR-001](adr-001-core-decisions.md))
- **Baseline Reference:** [Archive Baseline Audit](../research/archive-baseline-audit.md)
- **Target Platform:** Android (`arm64-v8a` primary, `x86_64` emulator support)
- **Android Application ID:** `dev.imaterial.cornelia.eris`

---

## 1. Clean-Sheet Monorepo Structure

`Archive/` and `Apk/` remain untouched as frozen reference directories while Eris is built cleanly from scratch:

```text
Eris/
├── docs/                  # Canonical English docs, ADRs, pack spec, user/translator guides
├── runtime/               # Clean-sheet Android C++17 IL2CPP runtime -> liberis.so (CMake + NDK)
├── compiler/              # Clean-sheet Python PriconneRe-TL -> Eris Pack compiler (zero credit-stripping)
├── patcher/               # Clean-sheet Priconne-only Android Kotlin/Compose app (dev.imaterial.cornelia.eris)
├── zygisk/                # Optional lightweight Magisk/KernelSU/APatch Zygisk wrapper sharing liberis.so
├── .github/workflows/     # CI/CD: NDK liberis.so, Eris Pack build, Android Patcher APK build
├── Archive/               # Frozen read-only reference snapshots
└── Apk/                   # Official stock game APK reference (private repo)
```

---

## 2. Clean-Sheet Architectural Improvements Over `Archive/`

### A. `runtime/` — Lightweight, Resilient Android Native Engine (`liberis.so`)
- **Pure Android C++17 + CMake:** Zero Windows DX11/ImGui/MinHook/Win32-shim clutter (`platform.h` Win32 emulation removed; native POSIX/`std::filesystem` used directly).
- **Dynamic IL2CPP Metadata Resolution First:** Resolve class fields (`UILabel`, `CustomUILabel`, `StoryManager`, `UIAtlas`, `UISpriteData`) via `il2cpp_class_get_field_from_name` / `il2cpp_field_get_offset` at startup, keeping numeric offsets strictly as logged fallbacks to survive game updates gracefully.
- **Thread-Safe Fault Hygiene:** Eliminate `platform.h` no-op `__try`/`__except` illusions and remove the unsafe process-wide `SIGSEGV` / shared `sigjmp_buf` pattern from font loading; enforce strict pointer/object validity checks instead.
- **Verified Engine Invariants Preserved from Reference:**
  - Dobby inline hooking on `arm64-v8a` / `x86_64` with verified **16 KB ELF page alignment** (`-Wl,-z,max-page-size=16384`).
  - ARM64 AAPCS64 HFA `Vector3` register-return calling convention.
  - Native battle framerate preservation (never inline-hook `Application::set_targetFrameRate` on Android; detect `ViewManager::ChangeView -> VIEW_BATTLE`).
  - Support all 6 localization layers (`master`, `const_text`, `stories`, `ui_paths`, `textures` [Atlas + Texture2D], `bundles/movies/audio`) + custom Unity AssetBundle fonts + `text_settings.json`.
- **No Unimplemented Ghost Features:** Ship only verified capabilities (do not promise movie subtitle JSON overlay or `.so` plugin discovery unless intentionally implemented and tested).

### B. `compiler/` — Open, Owner-Controlled Translation Pack Compiler
- **Zero Credit Stripping:** Preserves all `ImaterialC/PriconneRe-TL` attributions and translation entries intact.
- **Standardized Open Pack Format (`eris-pack.json`):**
  - Produces a single compact versioned archive (e.g., `eris-pack-en.zip`) + `eris-pack.json` manifest (language code, pack name, author/team, `retl_commit`, SHA-256 checksum, asset counts, minimum `liberis` version) so **any fan-translation team in any language** can publish Eris-compatible packs from their own GitHub repository.
- **CI-Safe & Offline-Resilient:** No hardcoded local paths, no unauthorized SSH push targets, optional movie CDN fetching (`--with-movies`), and clean support for bundling `PriconneRe-TL`'s custom font AssetBundles (`src/BepInEx/Translation/en/Font/*.unity3d`).

### C. `patcher/` — Clean-Sheet Priconne-Only Android App (`dev.imaterial.cornelia.eris`)
- **Zero Umamusume/Tracen/UPE Deadweight:** Clean Material 3 Jetpack Compose UI built solely for *Princess Connect! Re:Dive JP*.
- **Two Integrated Workflows in One App:**
  1. **Game Patching (Non-Root):** Select stock APK/XAPK splits -> unpack encrypted `libil2cpp.so` & `libnative.so` on-device (via Senbei JNI bridge if approved) -> inject minimal `ErisApplication` (`System.loadLibrary("eris")`) + `liberis.so` -> 16 KB align & v2/v3 sign -> install via Shizuku or System Installer (or export XAPK).
  2. **Translation Pack Manager (Multi-Language Ready):** Configure any GitHub repository URL (`owner/repo`, default: official `ImaterialC` English pack) -> check `eris-pack.json` updates -> download, verify SHA-256, and extract directly into `/sdcard/Android/media/jp.co.cygames.princessconnectredive/Eris/translations/` (plus optional SAF/DocumentsProvider support for Android 13–17).

### D. `zygisk/` (Optional Phase 1B) — Root Zero-Patch Track
- Lightweight Magisk/KernelSU/APatch Zygisk module bundling the exact same `liberis.so` binary.
- Injects directly into untouched Play Store `jp.co.cygames.princessconnectredive` at startup — no APK re-signing, no Senbei unpacking needed on rooted devices, and seamless Play Store updates.

---

## 3. Execution Phases

1. **Phase 1 — Foundation, Runtime (`runtime/`) & NDK CI:**
   - Scaffold clean-sheet Android C++17 `runtime/` (`liberis.so`), port verified hook logic cleanly with dynamic field-offset resolution, add GitHub Actions NDK build + 16 KB ELF verification.
   - *(Optional parallel)* Package `zygisk/` module artifact from the same CI build for immediate rooted-device real-program smoke testing.
2. **Phase 2 — Open Pack Spec & Compiler (`compiler/`) + Pack CI:**
   - Define `docs/specs/translation-pack-format.md` (`eris-pack.json`).
   - Build clean-sheet Python compiler targeting `ImaterialC/PriconneRe-TL` (including font `.unity3d` packaging) and verify real output against `PriconneRe-TL`.
3. **Phase 3 — Clean-Sheet Android App (`patcher/`) + Release CI:**
   - Build `dev.imaterial.cornelia.eris` (Patcher + Multi-Repo Translation Pack Manager + Self-Updater) and automated GitHub Actions release pipeline.
4. **Phase 4 — Real-Device Verification & Public Release Prep:**
   - Smoke test on real Android `arm64-v8a` device (menus, MasterDB, stories, textures, fonts, 4x battle speed safety, Android 13–17 storage) before deciding when to publish Eris publicly.
