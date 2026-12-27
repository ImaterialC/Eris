#!/usr/bin/env bash
# ==============================================================================
# DaringTact Android Build Script (Linux / macOS Host)
# Produces: libs/arm64-v8a/libdaringtact.so
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${SCRIPT_DIR}"

echo "========================================================"
echo " [DaringTact] Android Build (arm64-v8a)"
echo "========================================================"

# 1. Search for Android NDK
NDK_PATH=""
if [[ -n "${ANDROID_NDK_ROOT:-}" && -x "${ANDROID_NDK_ROOT}/ndk-build" ]]; then
    NDK_PATH="${ANDROID_NDK_ROOT}"
elif [[ -n "${ANDROID_NDK_HOME:-}" && -x "${ANDROID_NDK_HOME}/ndk-build" ]]; then
    NDK_PATH="${ANDROID_NDK_HOME}"
elif [[ -n "${NDK_ROOT:-}" && -x "${NDK_ROOT}/ndk-build" ]]; then
    NDK_PATH="${NDK_ROOT}"
fi

if [[ -z "${NDK_PATH}" ]]; then
    # Search common SDK/NDK installation locations
    POSSIBLE_DIRS=(
        "${ANDROID_HOME:-}/ndk"
        "${HOME}/Android/Sdk/ndk"
        "${HOME}/Library/Android/sdk/ndk"
        "/opt/android-sdk/ndk"
        "/opt/android-ndk"
    )

    for base_dir in "${POSSIBLE_DIRS[@]}"; do
        if [[ -d "${base_dir}" ]]; then
            # Find the latest NDK directory
            latest_ndk="$(find "${base_dir}" -mindepth 1 -maxdepth 1 -type d | sort -V | tail -n 1 || true)"
            if [[ -n "${latest_ndk}" && -x "${latest_ndk}/ndk-build" ]]; then
                NDK_PATH="${latest_ndk}"
                break
            fi
        fi
    done
fi

if [[ -z "${NDK_PATH}" ]] && command -v ndk-build >/dev/null 2>&1; then
    NDK_PATH="$(dirname "$(command -v ndk-build)")"
fi

if [[ -z "${NDK_PATH}" || ! -x "${NDK_PATH}/ndk-build" ]]; then
    echo "[ERROR] Android NDK was not found."
    echo "Please set ANDROID_NDK_ROOT or install NDK via Android Studio / commandline-tools."
    echo "Example: export ANDROID_NDK_ROOT=~/Android/Sdk/ndk/<version>"
    exit 1
fi

echo "[DaringTact] Found Android NDK at: ${NDK_PATH}"
echo "[DaringTact] Building libdaringtact.so (arm64-v8a)..."

"${NDK_PATH}/ndk-build" -B \
    NDK_PROJECT_PATH=. \
    APP_BUILD_SCRIPT=jni/Android.mk \
    NDK_APPLICATION_MK=jni/Application.mk \
    "$@"

if [[ ! -f "libs/arm64-v8a/libdaringtact.so" ]]; then
    echo "[ERROR] Expected build output 'libs/arm64-v8a/libdaringtact.so' not found!"
    exit 1
fi

# Also mirror into dist/android/ for centralized distribution
mkdir -p dist/android
cp -f libs/arm64-v8a/libdaringtact.so dist/android/libdaringtact.so

echo ""
echo "========================================================"
echo " BUILD SUCCESSFUL!"
echo " Compiled libraries:"
echo "   - ${SCRIPT_DIR}/libs/arm64-v8a/libdaringtact.so"
echo "   - ${SCRIPT_DIR}/dist/android/libdaringtact.so"
echo "========================================================"
