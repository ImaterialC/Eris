#!/usr/bin/env bash
# ==============================================================================
# DaringTact Cross-Platform Unified Build Runner (Linux / macOS Host)
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${SCRIPT_DIR}"

show_help() {
    cat <<EOF
Usage: ./build.sh [TARGET] [OPTIONS]

Targets:
  all         Build both Windows (dxgi.dll) and Android (libdaringtact.so) (default)
  windows     Build Windows dxgi.dll using clang-cl & xwin (MSVC ABI)
  android     Build Android libdaringtact.so (arm64-v8a) using Android NDK
  clean       Remove built artifacts (dist/, libs/, obj/, build-*)
  help, -h    Show this help message

Examples:
  ./build.sh                  # Build everything
  ./build.sh windows          # Build Windows dxgi.dll
  ./build.sh android          # Build Android libdaringtact.so
  ./build.sh clean            # Clean artifacts
EOF
}

TARGET="${1:-all}"
shift || true

case "${TARGET}" in
    windows|win)
        exec ./build_windows.sh "$@"
        ;;
    android|droid)
        exec ./build_android.sh "$@"
        ;;
    all)
        echo "========================================================"
        echo " Building DaringTact for Windows & Android..."
        echo "========================================================"
        ./build_windows.sh "$@"
        echo ""
        ./build_android.sh "$@"
        echo ""
        echo "========================================================"
        echo " ALL BUILDS COMPLETED SUCCESSFULLY!"
        echo " Output artifacts:"
        echo "   - Windows: ${SCRIPT_DIR}/dist/dxgi.dll"
        echo "   - Android: ${SCRIPT_DIR}/libs/arm64-v8a/libdaringtact.so"
        echo "              ${SCRIPT_DIR}/dist/android/libdaringtact.so"
        echo "========================================================"
        ;;
    clean)
        echo "[DaringTact] Cleaning build artifacts..."
        rm -rf dist libs obj build build-win build-android
        rm -f *.obj *.exp *.lib version.res
        echo "[DaringTact] Clean complete."
        ;;
    help|-h|--help)
        show_help
        ;;
    *)
        echo "[ERROR] Unknown target: '${TARGET}'"
        show_help
        exit 1
        ;;
esac
