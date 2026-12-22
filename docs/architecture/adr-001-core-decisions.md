# ADR-001: Project Eris Core Architecture & Ownership Decisions

- **Status:** Accepted
- **Date:** 2026-12-22
- **Owner:** `ImaterialC` (Lead of `ImaterialC/PriconneRe-TL`)
- **Repository Visibility:** `ImaterialC/Eris` is **private**; `ImaterialC/PriconneRe-TL` is **public** (`MIT`).

---

## 1. Context

`Archive/` contains clean reference clones of three repositories (`DaringTact-main`, `DaringTact-Tools-main`, `HachiDroid-main`) proving end-to-end Android localization for **Princess Connect! Re:Dive JP** (`jp.co.cygames.princessconnectredive`). Rather than inheriting cross-game Umamusume/Tracen/Hachimi/UPE bloat, Windows DX11/ImGui coupling, brittle raw IL2CPP offsets, credit-stripping filters, or missing translation-pack UX, Eris will be engineered cleanly from scratch using `Archive/` strictly as technical reference documentation.

---

## 2. Locked Owner Decisions

1. **Clean-Sheet Architecture (`Archive/` as Reference Only):**
   - Eris is built **from scratch** for a lighter, cleaner, more stable, 100% owner-controlled design.
   - `Archive/` remains frozen as technical reference documentation (hook targets, AAPCS64 ABI notes, battle FPS rules, table/ID maps).
2. **Android-First Scope:**
   - Eris targets **Android only** (`arm64-v8a` primary, `x86_64` Android emulator secondary) until a stable Android release ships. Windows/Linux desktop targets are deferred until post-release.
3. **Android Identity:**
   - Package name / `applicationId`: **`dev.imaterial.cornelia.eris`**
   - Native runtime library: **`liberis.so`**
   - Runtime data directory: `/sdcard/Android/media/jp.co.cygames.princessconnectredive/Eris/` (with app-storage fallbacks).
4. **Language-Agnostic Multi-Repo Translation Packs:**
   - Eris exposes a configurable **GitHub Translation Repository URL** (defaulting to the official `ImaterialC` English pack) so other language fan-translation branches can adopt Eris using one standardized manifest (`eris-pack.json`).
   - An automated offline **Eris Compiler** converts `ImaterialC/PriconneRe-TL` (PC BepInEx/XUnity corpus) into a compact, zero-regex native pack so translators continue working solely in `PriconneRe-TL`.
5. **Reference Game Assets Retained in `Apk/`:**
   - Official stock game reference artifacts for `jp.co.cygames.princessconnectredive` (`12.9.7`, versionCode `327`) are retained in `Apk/` inside this private repository:
     - Base split APK: `Apk/jp.co.cygames.princessconnectredive-327-42191036-1795783569.apk`
     - ARM64 config split (multi-part ZIP): `Apk/jp.co.cygames.princessconnectredive-327-config.arm64_v8a-121603163-1795783569.{zip,z01,z02}`
     - Full XAPK (multi-part ZIP): `Apk/jp.co.cygames.princessconnectredive-327.{zip,z01,z02}`
     - Unpacked >100 MB `.apk`/`.xapk` files are `.gitignore`d locally.

---

## 3. Android Delivery Paths (Owner-Approved Priority)

| Path | Description | Status in Eris |
| :--- | :--- | :--- |
| **Path 1 — Pre-Patched APK / XAPK Export (Private Distribution)** | Reproducible build/export pipeline that takes stock game splits/XAPK + `liberis.so` (+ unpacked `libil2cpp.so` & `libnative.so`), removes packer stubs, injects `ErisApplication` + `liberis.so`, 16 KB aligns, and signs a ready-to-install APK/XAPK for **private distribution outside this repository**. | **Priority 1 (Required).** Directly testable on owner's non-rooted Android devices. |
| **Path 2 — On-Device Non-Root Self-Patcher & Translation Manager App** | Clean-sheet Android app (`dev.imaterial.cornelia.eris`) that patches user-supplied APK/XAPK on-device (Shizuku / System PackageInstaller / Export) and manages downloading/updating translation packs from any configured GitHub repository URL. | **Priority 1 (Required).** Shares the exact same patching core, `ErisApplication`, `liberis.so`, and pack format as Path 1. |
| **Path 3 — Root Injection (Magisk / KernelSU / APatch via Zygisk)** | Injects `liberis.so` into untouched Play Store game process on rooted devices. | **Deferred (Post-MVP).** No rooted test device is available; Eris will not ship untested theoretical root code. `liberis.so` remains cleanly decoupled so a Zygisk loader can be added later when verifiable on hardware. |

---

## 4. Open Engineering Note (Before Phase 3 / Patcher Unpacker Integration)

- **Packer Unpacking for Paths 1 & 2:** Stock Priconne JP (`config.arm64_v8a`) ships encrypted `libil2cpp.so` & `libnative.so` behind `lib__<hash>__.so`. Phase 1 (`runtime/` `liberis.so`) has **zero** unpacker dependency and can be designed/built immediately. For Path 1 (build-time CLI/CI) and Path 2 (on-device app), we will confirm the unpacker integration strategy (e.g., `Tenshou170/Senbei` CLI/JNI vs custom/external unpacker) prior to Phase 3 implementation.
