# Third-Party Dependencies

## Vendored: `yyjson`

- **Source:** https://github.com/ibireme/yyjson
- **Version:** `0.13.0`
- **License:** MIT (`yyjson/LICENSE`)
- **Files & SHA-256:**
  - `yyjson/yyjson.h` — `ef803cda5c06b8962face6dfa39c3284b3bcf3e73f4d7317664690cc779679ca`
  - `yyjson/yyjson.c` — `d2d58ef0a3b2267862dc363832c4f3185fd375aea933d5d3419d1a940d6ece2e`
  - `yyjson/LICENSE` — `45e384d3d52c73cba3a64d6e6c25d47cd738cd8a55c30629e3201046eda62947`

## Fetched at Configure Time (Android NDK Build Only): `Dobby`

- **Source:** https://github.com/jmpews/Dobby
- **Pinned Commit:** `5dfc8546954ce3b3198132ab13fddb89ee92cdd7` (2024-03-14)
- **License:** Apache-2.0
- **Notes:**
  - `OSMemory::PageSize()` calls `sysconf(_SC_PAGESIZE)` dynamically (16 KB page-size safe).
  - Upstream `CMakeLists.txt` references `GenerateNearTrampolineBuffer()` unconditionally through non-const `g_enable_near_trampoline`, so `NearBranch` stays `ON` at compile time while `HookEngine::Init()` forces `dobby_set_near_trampoline(false)` at runtime on `arm64-v8a` for full 64-bit absolute jumps across the 309.8 MB `libil2cpp.so`.
  - Upstream `CMakeLists.txt` passes `"COMPILE_DEFINITIONS ..."` as a literal macro name to `dobby_static`; `runtime/CMakeLists.txt` explicitly sets `BUILD_WITH_TRAMPOLINE_ASM` and `DOBBY_LOGGING_DISABLE` on `dobby_static`.
