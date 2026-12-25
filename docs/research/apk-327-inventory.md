# Stock Game APK & Asset Inventory — Version 12.9.7 (Code 327)

- **Target Package:** `jp.co.cygames.princessconnectredive`
- **Version:** `12.9.7` (`versionCode = 327`)
- **Unity Engine Version (Verified from `assets/bin/Data/data.unity3d`):** Unity `6000.0.75f1` (`UnityFS` format `8`)
- **Inspection Baseline:** `ImaterialC/Eris` (`main` @ `e45b33780f5140e349a31d0d6fa6628d7fa075e9`)
- **Date:** 2026-12-22 / 2026-12-25
- **Scope:** Binary ZIP/APK/ELF/UnityFS header inspection of the official stock game files stored in `Apk/` and companion font bundles in `ImaterialC/PriconneRe-TL`.

---

## 1. Base Split APK

- **File:** `Apk/jp.co.cygames.princessconnectredive-327-42191036-1795783569.apk`
- **Size:** `42,191,036` bytes (`704` ZIP entries)
- **SHA-256:** `77f90ee489d9b098a049ef45bd419e38e17ded9820b720a813f617479d5591e3`
- **Manifest Highlights:**
  - `package="jp.co.cygames.princessconnectredive"`
  - `versionName="12.9.7"`, `versionCode="327"`
  - No `split` attribute (base APK), `requiredSplitTypes="base__abi"`
- **Key Contents:**
  - DEX payloads: `classes.dex`, `classes2.dex`, `classes3.dex`, `classes4.dex`
  - Unity assets: `assets/bin/Data/data.unity3d` (Unity `6000.0.75f1`, `UnityFS` format `8`)
  - No `lib/` directory and no `assets/bin/Data/Managed/Metadata`

---

## 2. ARM64 Config Split APK (`config.arm64_v8a`)

- **File:** `Apk/jp.co.cygames.princessconnectredive-327-config.arm64_v8a-121603163-1795783569.apk` (tracked in Git as multi-part `.zip/.z01/.z02`)
- **Size:** `121,603,163` bytes
- **SHA-256:** `0a1a5ff1b9b030865f1c6af4f4c1fd9180b977025c8100784887083e2fff6c25`
- **Manifest Highlights:**
  - `split="config.arm64_v8a"`
  - `<application android:extractNativeLibs="true">`
- **Native Libraries (`lib/arm64-v8a/`):** All 10 entries are ZIP `DEFLATED`, ELF64, little-endian, machine `183` (AArch64). **No `x86_64` or `armeabi-v7a` splits exist.**

| Entry | Uncompressed Bytes | ZIP Method | ELF Format | Notes |
| :--- | ---: | :--- | :--- | :--- |
| `lib/arm64-v8a/libil2cpp.so` | 309,840,448 | DEFLATED | ELF64 AArch64 | Packer-protected; must be restored before patching |
| `lib/arm64-v8a/libunity.so` | 27,282,472 | DEFLATED | ELF64 AArch64 | Unity `6000.0.75f1` runtime |
| `lib/arm64-v8a/libnative.so` | 4,700,448 | DEFLATED | ELF64 AArch64 | Packer-protected; must be restored before patching |
| `lib/arm64-v8a/libFirebaseCppApp-12_10_1.so` | 4,270,944 | DEFLATED | ELF64 AArch64 | Stock Firebase library |
| `lib/arm64-v8a/libcri_ware_unity.so` | 2,784,392 | DEFLATED | ELF64 AArch64 | CRIWARE Sofdec2 / ADX2 runtime |
| `lib/arm64-v8a/lib__1b40__.so` | 1,668,047 | DEFLATED | ELF64 AArch64 | **Packer stub** (`lib__<hash>__.so`; must be removed during patching) |
| `lib/arm64-v8a/libsigner.so` | 1,304,840 | DEFLATED | ELF64 AArch64 | Stock signature helper |
| `lib/arm64-v8a/libFirebaseCppAuth.so` | 149,680 | DEFLATED | ELF64 AArch64 | Stock Firebase library |
| `lib/arm64-v8a/libFirebaseCppMessaging.so` | 67,760 | DEFLATED | ELF64 AArch64 | Stock Firebase library |
| `lib/arm64-v8a/libmain.so` | 6,696 | DEFLATED | ELF64 AArch64 | Stock Unity loader |

---

## 3. Unsplit XAPK Container

- **File:** `Apk/jp.co.cygames.princessconnectredive-327.xapk` (tracked in Git as multi-part `.zip/.z01/.z02`)
- **Size:** `163,807,033` bytes
- **SHA-256:** `f3069e8c3c680cf7ba10b0c0e941182612677c343c7bb11ebabbc3d2e19b63cc`
- **Top-Level Entries:**

| Entry | Uncompressed Bytes | Compressed Bytes | ZIP Method | SHA-256 Match |
| :--- | ---: | ---: | :--- | :--- |
| `jp.co.cygames.princessconnectredive.apk` | 42,191,036 | 42,194,261 | DEFLATED | Exact match to standalone base APK |
| `config.arm64_v8a.apk` | 121,603,163 | 121,612,448 | DEFLATED | Exact match to standalone config APK |

- **Patcher Implication (Phase 3):** This XAPK contains **no `manifest.json`**. Eris Patcher must detect XAPK containers purely by scanning for nested `.apk` entries rather than requiring an XAPK `manifest.json`.
- **16 KB Alignment Implication:** Stock splits store all `.so` files `DEFLATED` with `extractNativeLibs="true"`. Rebuilt patched splits must store newly written `.so` libraries (`libil2cpp.so`, `libnative.so`, `liberis.so`) uncompressed (`STORED`) with 16 KB ZIP alignment so Android 15+/16+ devices can map them cleanly regardless of extraction mode.

---

## 4. Font AssetBundle UnityFS Compatibility (`ImaterialC/PriconneRe-TL`)

Inspection of `src/BepInEx/Translation/en/Font/*.unity3d` against stock `data.unity3d` (`6000.0.75f1`, format `8`):

| AssetBundle | Unity Version | UnityFS Format | Compatibility with Stock `12.9.7` |
| :--- | :--- | :--- | :--- |
| `font_base.unity3d` | `6000.0.62f1` | `8` | Compatible (Unity 6.0 LTS stream) |
| `font_nunitoextrabold.unity3d` | `6000.0.62f1` | `8` | Compatible (Unity 6.0 LTS stream) |
| `font_nunitobold.unity3d` | `2018.4.30f1` | `6` | **Incompatible / high crash risk** (6 major versions behind Unity 6000) |

- **Runtime Implication (Phase 1):** `liberis.so` must validate the 64-byte `UnityFS` header in pure C++ before calling `AssetBundle.LoadFromFile` and warn/skip legacy major-version bundles (e.g., format 6 / Unity 2018 inside Unity 6000) rather than installing an unsafe process-wide `SIGSEGV` handler.
- **Compiler Implication (Phase 2):** `compiler/` should audit font bundle headers and only bundle Unity 6-compatible font AssetBundles (or flag legacy ones) when building Eris translation packs.
