# xwin-toolchain.cmake
# Cross-compilation toolchain for targeting x86_64 Windows (MSVC ABI)
# using clang-cl, lld-link, and an xwin-extracted MSVC CRT/Windows SDK sysroot.

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

# Locate xwin sysroot directory
if(NOT DEFINED XWIN_ROOT)
    if(DEFINED ENV{XWIN_ROOT})
        set(XWIN_ROOT "$ENV{XWIN_ROOT}")
    elseif(DEFINED ENV{XWIN_CACHE_DIR})
        set(XWIN_ROOT "$ENV{XWIN_CACHE_DIR}")
    elseif(EXISTS "$ENV{HOME}/.cache/cargo-xwin/xwin")
        set(XWIN_ROOT "$ENV{HOME}/.cache/cargo-xwin/xwin")
    elseif(EXISTS "$ENV{HOME}/.xwin-cache/xwin")
        set(XWIN_ROOT "$ENV{HOME}/.xwin-cache/xwin")
    else()
        message(FATAL_ERROR "Could not find xwin sysroot. Set XWIN_ROOT or install cargo-xwin/xwin.")
    endif()
endif()

message(STATUS "[xwin-toolchain] Using xwin sysroot: ${XWIN_ROOT}")

# Toolchain executables
set(CMAKE_C_COMPILER clang-cl CACHE FILEPATH "C Compiler")
set(CMAKE_CXX_COMPILER clang-cl CACHE FILEPATH "CXX Compiler")
set(CMAKE_AR llvm-lib CACHE FILEPATH "Archiver")
set(CMAKE_LINKER lld-link CACHE FILEPATH "Linker")
set(CMAKE_RC_COMPILER llvm-rc CACHE FILEPATH "Resource Compiler")
set(CMAKE_MSVC_RUNTIME_LIBRARY CACHE STRING "MultiThreadedDLL")

set(XWIN_CRT_INC "${XWIN_ROOT}/crt/include")
set(XWIN_SDK_UCRT "${XWIN_ROOT}/sdk/include/ucrt")
set(XWIN_SDK_UM "${XWIN_ROOT}/sdk/include/um")
set(XWIN_SDK_SHARED "${XWIN_ROOT}/sdk/include/shared")
set(XWIN_SDK_WINRT "${XWIN_ROOT}/sdk/include/winrt")

set(XWIN_CRT_LIB "${XWIN_ROOT}/crt/lib/x86_64")
set(XWIN_SDK_UM_LIB "${XWIN_ROOT}/sdk/lib/um/x86_64")
set(XWIN_SDK_UCRT_LIB "${XWIN_ROOT}/sdk/lib/ucrt/x86_64")

set(COMPILE_FLAGS
    --target=x86_64-pc-windows-msvc
    -Wno-unused-command-line-argument
    -fuse-ld=lld-link
    /imsvc "${XWIN_CRT_INC}"
    /imsvc "${XWIN_SDK_UCRT}"
    /imsvc "${XWIN_SDK_UM}"
    /imsvc "${XWIN_SDK_SHARED}"
    /imsvc "${XWIN_SDK_WINRT}"
)

set(LINK_FLAGS
    /manifest:no
    -libpath:"${XWIN_CRT_LIB}"
    -libpath:"${XWIN_SDK_UM_LIB}"
    -libpath:"${XWIN_SDK_UCRT_LIB}"
)

string(REPLACE ";" " " COMPILE_FLAGS_STR "${COMPILE_FLAGS}")
string(REPLACE ";" " " LINK_FLAGS_STR "${LINK_FLAGS}")

set(CMAKE_C_FLAGS_INIT "${COMPILE_FLAGS_STR}")
set(CMAKE_CXX_FLAGS_INIT "${COMPILE_FLAGS_STR} /EHa")

set(CMAKE_EXE_LINKER_FLAGS_INIT "${LINK_FLAGS_STR}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${LINK_FLAGS_STR}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${LINK_FLAGS_STR}")

# Prevent CMake from injecting unneeded default system libraries that may require case hacks
set(CMAKE_C_STANDARD_LIBRARIES "" CACHE STRING "" FORCE)
set(CMAKE_CXX_STANDARD_LIBRARIES "" CACHE STRING "" FORCE)
