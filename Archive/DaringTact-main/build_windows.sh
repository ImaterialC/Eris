#!/usr/bin/env bash
# ==============================================================================
# DaringTact Windows Build Script (Linux / macOS Host via xwin & LLVM)
# Produces: dist/dxgi.dll (x86_64 MSVC ABI)
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${SCRIPT_DIR}"

echo "========================================================"
echo " [DaringTact] Windows Build (MSVC ABI via LLVM & xwin)"
echo "========================================================"

# 1. Locate LLVM toolchain (clang-cl, lld-link, llvm-rc)
# On macOS, brew installs LLVM to /opt/homebrew/opt/llvm or /usr/local/opt/llvm
if ! command -v clang-cl >/dev/null 2>&1; then
    if [[ -x "/opt/homebrew/opt/llvm/bin/clang-cl" ]]; then
        export PATH="/opt/homebrew/opt/llvm/bin:${PATH}"
    elif [[ -x "/usr/local/opt/llvm/bin/clang-cl" ]]; then
        export PATH="/usr/local/opt/llvm/bin:${PATH}"
    fi
fi

MISSING_TOOLS=()
for tool in clang-cl lld-link llvm-rc; do
    if ! command -v "${tool}" >/dev/null 2>&1; then
        MISSING_TOOLS+=("${tool}")
    fi
done

if [[ ${#MISSING_TOOLS[@]} -gt 0 ]]; then
    echo "[ERROR] Missing required LLVM tools: ${MISSING_TOOLS[*]}"
    echo "Please install LLVM on your host system:"
    echo "  - Arch Linux: sudo pacman -S clang lld llvm"
    echo "  - Ubuntu/Debian: sudo apt install clang lld llvm"
    echo "  - macOS: brew install llvm"
    exit 1
fi

echo "[DaringTact] Found LLVM tools: $(command -v clang-cl), $(command -v lld-link), $(command -v llvm-rc)"

# 2. Locate xwin MSVC CRT and Windows SDK sysroot
XWIN_DIR=""
if [[ -n "${XWIN_ROOT:-}" && -d "${XWIN_ROOT}/crt" && -d "${XWIN_ROOT}/sdk" ]]; then
    XWIN_DIR="${XWIN_ROOT}"
elif [[ -n "${XWIN_CACHE_DIR:-}" && -d "${XWIN_CACHE_DIR}/crt" && -d "${XWIN_CACHE_DIR}/sdk" ]]; then
    XWIN_DIR="${XWIN_CACHE_DIR}"
elif [[ -d "${HOME}/.cache/cargo-xwin/xwin/crt" && -d "${HOME}/.cache/cargo-xwin/xwin/sdk" ]]; then
    XWIN_DIR="${HOME}/.cache/cargo-xwin/xwin"
elif [[ -d "${HOME}/.xwin-cache/xwin/crt" && -d "${HOME}/.xwin-cache/xwin/sdk" ]]; then
    XWIN_DIR="${HOME}/.xwin-cache/xwin"
fi

# If xwin sysroot is not found, try to initialize it via cargo-xwin or xwin
if [[ -z "${XWIN_DIR}" ]]; then
    echo "[DaringTact] xwin sysroot not found in cache. Attempting to populate..."
    if command -v cargo-xwin >/dev/null 2>&1; then
        echo "[DaringTact] Running 'cargo-xwin env' to download CRT & SDK..."
        cargo-xwin env --target x86_64-pc-windows-msvc >/dev/null 2>&1 || true
        if [[ -d "${HOME}/.cache/cargo-xwin/xwin/crt" ]]; then
            XWIN_DIR="${HOME}/.cache/cargo-xwin/xwin"
        fi
    elif command -v xwin >/dev/null 2>&1; then
        echo "[DaringTact] Running 'xwin splat'..."
        mkdir -p "${HOME}/.xwin-cache/xwin"
        xwin --accept-license splat --output "${HOME}/.xwin-cache/xwin"
        XWIN_DIR="${HOME}/.xwin-cache/xwin"
    fi
fi

if [[ -z "${XWIN_DIR}" || ! -d "${XWIN_DIR}/crt" || ! -d "${XWIN_DIR}/sdk" ]]; then
    echo "[ERROR] Could not find or initialize xwin MSVC sysroot."
    echo "To set up the Windows SDK headers and CRT without Visual Studio or MinGW:"
    echo "  1) cargo install cargo-xwin"
    echo "  2) cargo-xwin env --target x86_64-pc-windows-msvc"
    echo "Or install the standalone xwin tool: cargo install xwin && xwin --accept-license splat"
    echo "Or export XWIN_ROOT=/path/to/xwin"
    exit 1
fi

echo "[DaringTact] Using xwin sysroot: ${XWIN_DIR}"

# 3. Resolve Git Commit Hash for DLL Version Properties
GIT_HASH="unknown"
if command -v git >/dev/null 2>&1 && [[ -d ".git" ]]; then
    GIT_HASH="$(git rev-parse HEAD 2>/dev/null || echo "unknown")"
fi

echo "[DaringTact] Git commit hash: ${GIT_HASH}"

# 4. Generate & Compile version.rc
mkdir -p dist
cat <<EOF > src/version.rc
#ifndef VS_VERSION_INFO
#define VS_VERSION_INFO         1
#endif
#ifndef VS_FFI_FILEFLAGSMASK
#define VS_FFI_FILEFLAGSMASK    0x0000003FL
#endif
#ifndef VOS_NT_WINDOWS32
#define VOS_NT_WINDOWS32        0x00040004L
#endif
#ifndef VFT_DLL
#define VFT_DLL                 0x00000002L
#endif
#ifndef VFT2_UNKNOWN
#define VFT2_UNKNOWN            0x00000000L
#endif

VS_VERSION_INFO VERSIONINFO
FILEVERSION     1,0,0,0
PRODUCTVERSION  0,0,0,0
FILEFLAGSMASK   VS_FFI_FILEFLAGSMASK
FILEFLAGS       0
FILEOS          VOS_NT_WINDOWS32
FILETYPE        VFT_DLL
FILESUBTYPE     VFT2_UNKNOWN
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904b0"
        BEGIN
            VALUE "FileDescription",  "DaringTact - Priconne Translation Framework"
            VALUE "FileVersion",      "${GIT_HASH}"
            VALUE "InternalName",     "dxgi.dll"
            VALUE "LegalCopyright",   "Copyright (c) 2026 DaringTact Contributors"
            VALUE "OriginalFilename", "dxgi.dll"
            VALUE "ProductName",      "DaringTact"
            VALUE "ProductVersion",   ""
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x0409, 1200
    END
END
EOF

echo "[DaringTact] Compiling version resource (version.rc)..."
llvm-rc -fo version.res src/version.rc

# 5. Compile dxgi.dll using clang-cl and lld-link
echo "[DaringTact] Compiling dxgi.dll with MinHook (x86_64 MSVC ABI)..."

SOURCES=(
    src/main.cpp
    src/config.cpp
    src/proxy/dxgi_proxy.cpp
    src/il2cpp/il2cpp_api.cpp
    src/il2cpp/il2cpp_utils.cpp
    src/hook/detour.cpp
    src/hook/minhook/buffer.c
    src/hook/minhook/hook.c
    src/hook/minhook/trampoline.c
    src/hook/minhook/hde/hde64.c
    src/hooks/db_hook.cpp
    src/hooks/ui_hook.cpp
    src/hooks/story_hook.cpp
    src/hooks/graphics_hook.cpp
    src/hooks/texture_hook.cpp
    src/hooks/bundle_hook.cpp
    src/translation/translation_mgr.cpp
    src/translation/texture_mgr.cpp
    src/translation/font_mgr.cpp
    src/translation/text_setting_mgr.cpp
    src/translation/bundle_mgr.cpp
    src/updater/ota_updater.cpp
    src/plugin/plugin_mgr.cpp
    src/gui/gui.cpp
    src/gui/imgui/imgui.cpp
    src/gui/imgui/imgui_draw.cpp
    src/gui/imgui/imgui_tables.cpp
    src/gui/imgui/imgui_widgets.cpp
    src/gui/imgui/backends/imgui_impl_win32.cpp
    src/gui/imgui/backends/imgui_impl_dx11.cpp
)

clang-cl --target=x86_64-pc-windows-msvc \
    /O2 /std:c++17 /EHa /MD /W3 -Wno-unused-command-line-argument \
    /imsvc "${XWIN_DIR}/crt/include" \
    /imsvc "${XWIN_DIR}/sdk/include/ucrt" \
    /imsvc "${XWIN_DIR}/sdk/include/um" \
    /imsvc "${XWIN_DIR}/sdk/include/shared" \
    /imsvc "${XWIN_DIR}/sdk/include/winrt" \
    -Iinclude \
    -Isrc \
    -Isrc/plugin \
    -Isrc/hook/minhook \
    -Isrc/gui/imgui \
    -Isrc/gui/imgui/backends \
    "${SOURCES[@]}" \
    version.res \
    -fuse-ld=lld-link \
    /link /DLL /DEF:src/proxy/dxgi.def /OUT:dist/dxgi.dll \
    /LIBPATH:"${XWIN_DIR}/crt/lib/x86_64" \
    /LIBPATH:"${XWIN_DIR}/sdk/lib/um/x86_64" \
    /LIBPATH:"${XWIN_DIR}/sdk/lib/ucrt/x86_64" \
    user32.lib gdi32.lib comctl32.lib d3d11.lib dxgi.lib winhttp.lib

# 6. Cleanup intermediate files
rm -f *.obj *.exp *.lib version.res dist/*.exp dist/*.lib

echo ""
echo "========================================================"
echo " BUILD SUCCESSFUL!"
echo " Mod output file: ${SCRIPT_DIR}/dist/dxgi.dll"
echo "========================================================"
