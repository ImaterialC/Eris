# ADR-001: Project Eris Core Architecture & Ownership Decisions

- **Status:** Accepted (2 Pending Sub-Decisions Noted in Section 4)
- **Date:** 2026-12-22
- **Owner:** `ImaterialC` (Lead of `ImaterialC/PriconneRe-TL`)
- **Repository Visibility:** `ImaterialC/Eris` is currently **private**; `ImaterialC/PriconneRe-TL` is **public** (`MIT`).

---

## 1. Context

`Archive/` contains clean reference clones of three external/colleague repositories (`DaringTact-main`, `DaringTact-Tools-main`, `HachiDroid-main`) that prove end-to-end Android localization for **Princess Connect! Re:Dive JP** (`jp.co.cygames.princessconnectredive`) works. However, those archives carry substantial cross-game baggage (Umamusume/Tracen/Hachimi/UPE migration), Windows DX11/ImGui coupling, brittle hardcoded IL2CPP offsets, credit-stripping filters against `PriconneRe-TL`, and missing Android UX (no translation pack manager).

---

## 2. Locked Owner Decisions

1. **Clean-Sheet Implementation (Reference-Only `Archive/`):**
   - Eris will be engineered **from scratch** for a lighter, cleaner, more stable, and 100% owner-controlled architecture.
   - `Archive/` remains frozen as technical reference documentation (hook targets, AAPCS64 ABI notes, battle FPS rules, table/ID maps) rather than code to blindly fork/copy.
2. **Android-First Scope:**
   - Eris targets **Android only** (`arm64-v8a` primary, `x86_64` for Android emulators) until a stable Android release ships. Windows/Linux desktop support is deferred to post-release evaluation.
3. **Android Application Identity:**
   - Package name / `applicationId`: **`dev.imaterial.cornelia.eris`**
   - Native runtime library: **`liberis.so`**
   - Runtime data directory: `/sdcard/Android/media/jp.co.cygames.princessconnectredive/Eris/` (with app-storage fallbacks).
4. **Language-Agnostic Translation Pack Ecosystem (Custom GitHub Repo URL):**
   - Eris Patcher / Manager will expose a configurable **Translation Repository URL** (defaulting to the official `ImaterialC` English pack) so other fan-translation communities (other languages) can adopt Eris with their own GitHub translation repositories using one standardized pack manifest (`eris-pack.json`).
   - Because `ImaterialC/PriconneRe-TL` (~2.5 GB PC BepInEx/XUnity regex + Unity bundle corpus) is too heavy to parse directly on-device, an automated offline **Eris Compiler** converts `PriconneRe-TL` into a compact, zero-regex native pack published via GitHub Releases. Translators keep working strictly inside `PriconneRe-TL`.
5. **Retain `Apk/` Official Reference Binary:**
   - `Apk/jp.co.cygames.princessconnectredive-327-42191036-1795783569.apk` (base APK split `12.9.7`, versionCode `327`) is **retained** inside this private repository as an official game reference. (Note: native `lib/arm64-v8a/` binaries reside in the separate `config.arm64_v8a` split, not in this base APK.)

---

## 3. Technical Analysis of the Three Android Delivery Paths

| Path | Technical Feasibility on Priconne JP | Legal / Sustainability Verdict | Eris Role |
| :--- | :--- | :--- | :--- |
| **1. Download pre-modified game APK** | Technically works, but breaks on every game update and requires hosting hundreds of MBs of game binaries. | **Rejected.** Redistributing Cygames' game APK / decrypted `libil2cpp.so` carries severe DMCA/legal risk and violates Senbei's redistribution prohibition. | Not supported. |
| **2. Self-patch APK on-device (Non-Root / Shizuku / System Installer)** | **Proven.** Unpacks `libil2cpp.so` + `libnative.so` on-device, strips `lib__<hash>__.so` packer stubs, injects `ErisApplication` + `liberis.so`, re-signs locally, and installs via Shizuku or PackageInstaller (or exports XAPK). | **Primary official path.** Zero copyrighted game binaries ever hosted; works on stock unrooted Android phones. | **Core Eris Android App (`patcher/`)** |
| **3. Root Injection (Magisk / KernelSU / APatch via Zygisk)** | **Feasible via Zygisk** (note: plain `/data/app` `libmain.so` replacement does *not* work because Priconne is packer-protected). Zygisk injects `liberis.so` into the untouched Play Store app after the stock packer runs, so Play Store updates keep working without re-patching. | **Strong secondary path.** Zero APK modification, zero Senbei/unpacking dependency on rooted devices, shares the exact same `liberis.so` binary and translation pack. | **Optional Zygisk Module (`zygisk/`)** |

---

## 4. Remaining Owner Confirmations Before Phase 1 Coding

1. **Non-Root Unpacker (`Senbei` — AGPL-3.0-only) Strategy:**
   - Confirm whether Eris Non-Root Patcher will integrate `Tenshou170/Senbei` (via a clean JNI bridge, enabling 1-tap on-device unpacking; requires open-source AGPL-3.0/GPL-3.0 compliance when publicly released) or require external unpacked libraries.
2. **Root (Zygisk) Module Priority & CI/CD Build Path:**
   - Confirm whether to include a lightweight **Zygisk module** package (`liberis.so` + `module.prop`) alongside the Non-Root Patcher, and confirm **GitHub Actions CI/CD** as the primary build pipeline (given local NDK/JDK 21/Rust are not installed).
