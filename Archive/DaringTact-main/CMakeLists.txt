cmake_minimum_required(VERSION 3.18.1)
project(daringtact LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIN32)
    # =========================================================================
    # Windows Target: dxgi.dll Proxy Loader
    # =========================================================================
    set(SOURCES_WIN32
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

    add_library(daringtact_dxgi SHARED ${SOURCES_WIN32} src/proxy/dxgi.def)

    set_target_properties(daringtact_dxgi PROPERTIES
        OUTPUT_NAME "dxgi"
        PREFIX ""
    )

    target_include_directories(daringtact_dxgi PRIVATE
        include
        src
        src/plugin
        src/hook
        src/hook/minhook
        src/gui
        src/gui/imgui
        src/gui/imgui/backends
        src/il2cpp
        src/hooks
        src/translation
        src/updater
    )

    target_compile_definitions(daringtact_dxgi PRIVATE
        _WINDOWS
        WIN32_LEAN_AND_MEAN
        NOMINMAX
    )

    target_compile_options(daringtact_dxgi PRIVATE
        $<$<CXX_COMPILER_ID:MSVC,Clang>:/W3>
    )

    # Windows Version Resource handling
    if(CMAKE_RC_COMPILER MATCHES "llvm-rc")
        add_custom_command(
            OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/version.res
            COMMAND ${CMAKE_RC_COMPILER}
                -fo "${CMAKE_CURRENT_BINARY_DIR}/version.res"
                "${CMAKE_CURRENT_SOURCE_DIR}/src/version.rc"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/version.rc"
        )
        add_custom_target(daringtact_version_res DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/version.res)
        add_dependencies(daringtact_dxgi daringtact_version_res)
        target_link_libraries(daringtact_dxgi PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/version.res")
    elseif(MSVC)
        target_sources(daringtact_dxgi PRIVATE src/version.rc)
    endif()

    target_link_libraries(daringtact_dxgi PRIVATE
        user32
        gdi32
        comctl32
        d3d11
        dxgi
        winhttp
    )

elseif(ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "Android")
    # =========================================================================
    # Android Target: libdaringtact.so
    # =========================================================================
    set(SOURCES_ANDROID
        src/main.cpp
        src/config.cpp
        src/hook/detour.cpp
        src/il2cpp/il2cpp_api.cpp
        src/il2cpp/il2cpp_utils.cpp
        src/hooks/ui_hook.cpp
        src/hooks/graphics_hook.cpp
        src/hooks/story_hook.cpp
        src/hooks/db_hook.cpp
        src/hooks/texture_hook.cpp
        src/hooks/bundle_hook.cpp
        src/translation/translation_mgr.cpp
        src/translation/texture_mgr.cpp
        src/translation/font_mgr.cpp
        src/translation/text_setting_mgr.cpp
        src/translation/bundle_mgr.cpp
        src/gui/android_gui.cpp
        src/plugin/plugin_mgr.cpp
        src/updater/ota_updater.cpp
    )

    # Android target strictly supports arm64-v8a (Priconne JP has no 32-bit or x86 support)
    if(NOT ANDROID_ABI STREQUAL "arm64-v8a")
        message(FATAL_ERROR "Princess Connect! Re:Dive JP only supports arm64-v8a on Android. Architecture '${ANDROID_ABI}' is not supported.")
    endif()

    add_library(daringtact SHARED ${SOURCES_ANDROID})

    target_include_directories(daringtact PRIVATE
        include
        src
        src/plugin
        src/hook
        src/hook/dobby/include
        src/il2cpp
        src/hooks
        src/translation
        src/gui
        src/updater
    )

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
        $<$<COMPILE_LANGUAGE:CXX>:-fexceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-frtti>
    )

    # Link Dobby static hook library (arm64-v8a)
    target_link_libraries(daringtact PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/hook/dobby/lib/arm64-v8a/libdobby.a
    )

    # Standard Android system libraries
    target_link_libraries(daringtact PRIVATE
        log
        dl
        z
        android
    )

    # 16 KB page-size alignment for Android 15+ (target 35/36)
    target_link_options(daringtact PRIVATE -Wl,-z,max-page-size=16384)
endif()
