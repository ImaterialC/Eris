# Project Eris — Adoption Architecture & Implementation Roadmap

- **Status:** Draft Proposal (Pending Owner Decisions)
- **Baseline:** [Archive Baseline Audit](../research/archive-baseline-audit.md) (`ImaterialC/Eris` @ `2c7b2500c81605effb7c713ab72f8ffd67b3ba56`)
- **Owner:** `ImaterialC` (Lead of `ImaterialC/PriconneRe-TL`)

---

## 1. Strategic Objective

Adopt, rebrand, harden, and own the full **Princess Connect! Re:Dive JP -> English** Android localization stack under **Project Eris** (`ImaterialC/Eris`), fed directly by `ImaterialC/PriconneRe-TL`, with **zero dependency on third-party forks, repos, or branding** (`HachiFridge`, `DaringTact`, `HachiDroid`, `Hachimi`, `UmaPatcher`).

---

## 2. Proposed Clean Monorepo Layout (`ImaterialC/Eris`)

Keep `Archive/` intact until Phase 3 parity is verified, then retire or archive it cleanly:

```text
Eris/
├── docs/                  # Canonical English project documentation, research, ADRs, guides
├── runtime/               # C++ native IL2CPP localization engine (liberis.so; optional PC proxy)
├── patcher/               # Priconne-only Android Kotlin/Compose patcher + translation pack manager
├── compiler/              # Python offline PriconneRe-TL -> Eris native translation pack compiler
├── .github/workflows/     # Automated CI/CD: NDK lib build, Patcher APK build, Translation Pack build
└── Archive/               # Frozen read-only reference snapshots (remove after migration sign-off)
```

> **Note on `Apk/`:** Recommend removing `Apk/jp.co.cygames.princessconnectredive-*.apk` from Git tracking (and `.gitignore`-ing `*.apk` / `*.xapk` / `*.so` game dumps) to eliminate copyright/DMCA risk and repo bloat.

---

## 3. Target Subsystems & Decoupling Plan

### Phase 1 — Eris Native Runtime (`runtime/`, MIT)
- **Full Rebrand:** `DaringTact` -> `Eris`, `libdaringtact.so` -> `liberis.so`, logcat tag `Eris`, log file `eris.log` (unified across platforms), Android storage directory `/sdcard/Android/media/jp.co.cygames.princessconnectredive/Eris/` (with existing fallbacks).
- **Immediate Bug & Safety Fixes:**
  1. Fix `CMakeLists.txt` to include `src/hooks/graphics_hook.cpp` and unify build scripts.
  2. Replace unsafe process-wide `SIGSEGV` / `sigjmp_buf` handling in `font_mgr.cpp` and audit `__try`/`__except` no-op sites on Android (`platform.h`) so invalid pointers fail safely via bounds/null validation instead of crashing.
  3. Add **GitHub Actions Android NDK workflow** (`arm64-v8a` + `x86_64`) that builds `liberis.so` and verifies 16 KB ELF `PT_LOAD` alignment via `llvm-readelf`.
- **Hardening (Post-MVP):**
  - Replace fragile raw struct offsets with runtime `il2cpp_class_get_field_from_name` / `il2cpp_field_get_offset` lookups where metadata exposes field names, keeping offsets only as documented fallbacks.
  - Decide whether to implement native movie subtitle JSON overlay or remove the unimplemented claim from docs.

### Phase 2 — Eris Translation Compiler (`compiler/`, MIT)
- **Full Ownership & Decoupling:**
  - Remove all credit-stripping filters (`"Priconne TL Team"`, `"Cornelia"`, `"Shinkirou"`, `"Nonstopmop"`, `"Re:TL"`).
  - Remove hardcoded `/home/kitfox/...` paths, `HachiFridge/DaringTact-tl` SSH push targets, and `HachiFridge/DaringTact-Tools` links.
  - Consume `ImaterialC/PriconneRe-TL` directly as the authoritative source.
  - Make movie CDN fetching optional (`--with-movies`) so offline / CI builds never fail on external CDN assertions (`>= 400`).
  - Document and decouple `master_jp.db` sourcing (allow explicit `--db-path` / cached artifact rather than silently relying on `Expugn/priconne-database`).
- **CI/CD Pack Publishing:** GitHub Actions workflow triggered manually or on `PriconneRe-TL` updates to compile and publish versioned `eris-tl-pack.zip` + `version.json` + `SHA256SUMS.txt` directly as **GitHub Releases** under `ImaterialC` (eliminating any separate third-party `DaringTact-tl` repo).

### Phase 3 — Eris Android Patcher & Manager (`patcher/`, GPL-3.0 [+ optional AGPL-3.0 Senbei])
- **Priconne-Only Strip & Rebrand:**
  - Strip all Tracen/Umamusume, Hachimi, and UmaPatcher-Edge migration code (`client/tracen/`, `patcher/tracen/`, `UpeMigration.kt`, `GlbApplication.java`, Umamusume package queries, old deep links).
  - Rebrand package/namespace/applicationId to `ImaterialC`-owned identity (e.g., `io.github.imaterialc.eris` or `dev.imaterialc.eris`), app name **Eris**, theme/icons, `ErisApplication.java` (loads `liberis.so`), and APK signing identity (`CN=Eris`).
  - Point self-updater and runtime downloads strictly to `ImaterialC/Eris` GitHub Releases.
  - Update JNI exported symbols in `senbei-jni` (if retained) to match the new package name.
- **Critical UX & Android 13–17 Upgrades:**
  - **Built-in Translation Pack Manager (New):** Add one-tap download, SHA-256 verification, version check, and extraction of `eris-tl-pack.zip` directly into `/sdcard/Android/media/jp.co.cygames.princessconnectredive/Eris/translations/` (or app-accessible storage), solving the biggest missing UX piece in HachiDroid's Astraea mode.
  - **Storage / `DocumentsProvider` Support:** Evaluate enabling `InternalDataDocumentsProvider` (rebranded) or SAF media-directory management for Priconne on Android 13–17 so users never struggle with scoped storage.
- **GitHub Actions Release Workflow:** Automated Gradle + JDK 21 + Android SDK 37 + optional Rust/NDK build producing signed Eris Patcher APKs + `SHA256SUMS.txt` with zero local toolchain requirement.

---

## 4. Open Owner Decisions Required Before Coding

Before any implementation begins, the Project Owner must confirm five architectural decisions:

1. **On-Device Unpacker (`Senbei` / AGPL-3.0) Strategy:**
   - *Option A (Recommended for UX):* Keep `senbei-jni` (referencing or vendoring/forking `Senbei` under `ImaterialC` if needed to avoid upstream disappearance) so users can unpack Priconne's encrypted `libil2cpp.so` & `libnative.so` on-device with one tap. Requires keeping Eris Patcher open-source under **GPL-3.0 + AGPL-3.0 compliance notices**.
   - *Option B (Zero AGPL / Zero Senbei):* Drop `senbei-jni` completely; users must supply already-unpacked `libil2cpp.so` and `libnative.so` externally (worse UX, avoids AGPL-3.0).
2. **Target Scope (Android-Only vs. Android + PC):**
   - Should `runtime/` in Eris be **Android-only** (keeping `PriconneRe-TL` BepInEx/XUAT for PC as-is), or should `runtime/` retain dual **Android + Windows PC** support as a future replacement for BepInEx?
3. **Android Application ID & Branding:**
   - Confirm exact Android `applicationId` / Kotlin package name (e.g., `dev.imaterialc.eris` or `io.github.imaterialc.eris`) and whether Eris Patcher should include **built-in translation pack download/sync** from `ImaterialC/Eris` Releases.
4. **Translation Pack Hosting:**
   - Publish compiled Eris Android translation packs as **GitHub Releases in `ImaterialC/Eris`** (single repo, cleanest) or a dedicated repo under `ImaterialC`?
5. **Handling of `Apk/` & Build Environment:**
   - Approve removing the 42 MB copyrighted stock base APK from Git tracking (`.gitignore` all game APKs), and confirm whether we should prioritize **GitHub Actions CI/CD** as the primary compiler (since local JDK 21 / Android SDK / NDK / Rust are not currently installed).
