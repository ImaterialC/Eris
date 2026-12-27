#!/usr/bin/env bash
# ==============================================================================
# Example Plugin Build Script
# Compiles:
#   - Windows: dist/example_plugin.dll
#   - Android: dist/libexample_plugin.so
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"
cd "${SCRIPT_DIR}"

mkdir -p dist

TARGET="${1:-all}"

build_windows() {
    echo "[Example Plugin] Building Windows DLL..."
    XWIN_DIR=""
    if [[ -d "${HOME}/.cache/cargo-xwin/xwin/crt" ]]; then
        XWIN_DIR="${HOME}/.cache/cargo-xwin/xwin"
    elif [[ -d "${HOME}/.xwin-cache/xwin/crt" ]]; then
        XWIN_DIR="${HOME}/.xwin-cache/xwin"
    fi

    if [[ -z "${XWIN_DIR}" ]]; then
        echo "Error: xwin sysroot not found."
        exit 1
    fi

    clang-cl --target=x86_64-pc-windows-msvc \
        /O2 /std:c++17 /MD -Wno-unused-command-line-argument \
        /imsvc "${XWIN_DIR}/crt/include" \
        /imsvc "${XWIN_DIR}/sdk/include/ucrt" \
        /imsvc "${XWIN_DIR}/sdk/include/um" \
        /imsvc "${XWIN_DIR}/sdk/include/shared" \
        -I"${ROOT_DIR}/include" \
        example_plugin.cpp \
        -fuse-ld=lld-link \
        /link /DLL /OUT:dist/example_plugin.dll \
        /LIBPATH:"${XWIN_DIR}/crt/lib/x86_64" \
        /LIBPATH:"${XWIN_DIR}/sdk/lib/um/x86_64" \
        /LIBPATH:"${XWIN_DIR}/sdk/lib/ucrt/x86_64"

    rm -f *.obj dist/*.exp dist/*.lib
    echo "[Example Plugin] Created dist/example_plugin.dll"
}

build_android() {
    echo "[Example Plugin] Building Android Shared Library (arm64-v8a)..."
    NDK_PATH="${ANDROID_NDK_ROOT:-${HOME}/Android/Sdk/ndk/30.0.16248370}"
    if [[ ! -d "${NDK_PATH}" ]]; then
        echo "Warning: Android NDK not found at ${NDK_PATH}, skipping Android build."
        return 0
    fi

    TOOLCHAIN="${NDK_PATH}/toolchains/llvm/prebuilt/linux-x86_64"
    CC="${TOOLCHAIN}/bin/aarch64-linux-android24-clang++"

    "${CC}" -O2 -std=c++17 -fPIC -shared \
        -fvisibility=hidden \
        -I"${ROOT_DIR}/include" \
        example_plugin.cpp \
        -o dist/libexample_plugin.so

    echo "[Example Plugin] Created dist/libexample_plugin.so"
}

case "${TARGET}" in
    windows)
        build_windows
        ;;
    android)
        build_android
        ;;
    all)
        build_windows
        build_android
        ;;
    *)
        echo "Usage: ./build.sh [windows|android|all]"
        exit 1
        ;;
esac
