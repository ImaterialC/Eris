cmake_minimum_required(VERSION 3.18.1)
project(daringtact LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Source files for Android build
set(SOURCES
    src/main.cpp
    src/config.cpp
    src/hook/detour.cpp
    src/il2cpp/il2cpp_api.cpp
    src/il2cpp/il2cpp_utils.cpp
    src/hooks/ui_hook.cpp
    src/hooks/story_hook.cpp
    src/hooks/db_hook.cpp
    src/hooks/texture_hook.cpp
    src/hooks/bundle_hook.cpp
    src/translation/translation_mgr.cpp
    src/translation/texture_mgr.cpp
    src/translation/font_mgr.cpp
    src/translation/text_setting_mgr.cpp
    src/translation/bundle_mgr.cpp
)

add_library(daringtact SHARED ${SOURCES})

# Include directories
target_include_directories(daringtact PRIVATE
    src
    src/hook
    src/hook/dobby/include
    src/il2cpp
    src/hooks
    src/translation
)

# Compiler definitions and flags
target_compile_definitions(daringtact PRIVATE
    __ANDROID__
    ANDROID
)

target_compile_options(daringtact PRIVATE
    -fvisibility=hidden
    -Wall
    -Wextra
    -Wno-unused-parameter
    -Wno-missing-field-initializers
)

# Link Dobby static hook library based on target architecture
if(ANDROID_ABI STREQUAL "arm64-v8a")
    target_link_libraries(daringtact PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/hook/dobby/lib/arm64-v8a/libdobby.a
    )
elseif(ANDROID_ABI STREQUAL "x86_64")
    target_link_libraries(daringtact PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/hook/dobby/lib/x86_64/libdobby.a
    )
endif()

# Standard Android system libraries
target_link_libraries(daringtact PRIVATE
    log
    dl
    z
)

# 16 KB page-size alignment for Android 15+ (target 35/36)
target_link_options(daringtact PRIVATE -Wl,-z,max-page-size=16384)
