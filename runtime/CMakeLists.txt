cmake_minimum_required(VERSION 3.18)
project(eris VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(ANDROID)
    option(ERIS_BUILD_TESTS "Build host C++ unit tests" OFF)
else()
    option(ERIS_BUILD_TESTS "Build host C++ unit tests" ON)
endif()

# ---------------------------------------------------------------------------
# Third-party: vendored yyjson (MIT)
# ---------------------------------------------------------------------------
add_library(yyjson STATIC
    third_party/yyjson/yyjson.c
)
target_include_directories(yyjson PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/yyjson
)
set_target_properties(yyjson PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
)

# ---------------------------------------------------------------------------
# eris_core: pure C++17 runtime core (builds on both host and Android NDK)
# ---------------------------------------------------------------------------
add_library(eris_core STATIC
    src/hook/eh_frame.cpp
    src/il2cpp/il2cpp_api.cpp
    src/il2cpp/metadata_resolver.cpp
    src/unity/font_manager.cpp
    src/unity/texture_manager.cpp
    src/unity/thumbnail.cpp
    src/data/texture_index.cpp
    src/modules/mod_ui_regex.cpp
    src/modules/mod_unit_search_alias.cpp
    src/hooks/db_hook.cpp
    src/hooks/monster_probe.cpp
    src/hooks/skill_detail_hook.cpp
    src/modules/mod_skill_detail.cpp
    src/hooks/ui_hook.cpp
    src/hooks/story_hook.cpp
    src/hooks/texture_hook.cpp
    src/hooks/bundle_hook.cpp
    src/hooks/graphics_hook.cpp
    src/modules/registry.cpp
    src/modules/mod_monster_detail.cpp
    src/modules/mod_story_instant_auto.cpp
    src/core/logger.cpp
    src/core/config.cpp
    src/core/utf.cpp
    src/core/text_utils.cpp
    src/data/pack_manifest.cpp
    src/data/translation_store.cpp
    src/data/text_settings.cpp
    src/data/bundle_index.cpp
    src/data/story_assets.cpp
)
target_include_directories(eris_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(eris_core PUBLIC yyjson)
target_compile_definitions(eris_core PUBLIC
    ERIS_RUNTIME_VERSION="${PROJECT_VERSION}"
)
set_target_properties(eris_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
if(NOT MSVC)
    target_compile_options(eris_core PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
        -Wno-missing-field-initializers
    )
endif()

# ---------------------------------------------------------------------------
# eris: Android shared library -> liberis.so
# ---------------------------------------------------------------------------
if(ANDROID)
    if(NOT (ANDROID_ABI STREQUAL "arm64-v8a" OR ANDROID_ABI STREQUAL "x86_64"))
        message(FATAL_ERROR "Eris supports only arm64-v8a and x86_64 (got: ${ANDROID_ABI})")
    endif()

    include(FetchContent)

    # Pinned upstream Dobby revision with Android ARM64 assembly relocations.
    # Verified: OSMemory::PageSize() uses sysconf(_SC_PAGESIZE) for 16 KB safety.
    # Note: InterceptRouting.h unconditionally references GenerateNearTrampolineBuffer()
    # via mutable g_enable_near_trampoline, so NearBranch stays ON at compile time to
    # link near_trampoline_arm64.cc cleanly, and HookEngine::Init() immediately calls
    # dobby_set_near_trampoline(false) on arm64-v8a for 309.8 MB libil2cpp.so range safety.
    set(DOBBY_DEBUG OFF CACHE BOOL "" FORCE)
    set(NearBranch ON CACHE BOOL "" FORCE)
    set(FullFloatingPointRegisterPack OFF CACHE BOOL "" FORCE)
    set(Plugin.SymbolResolver OFF CACHE BOOL "" FORCE)
    set(Plugin.ImportTableReplace OFF CACHE BOOL "" FORCE)
    set(Plugin.Android.BionicLinkerUtil OFF CACHE BOOL "" FORCE)
    set(DOBBY_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
    set(DOBBY_BUILD_TEST OFF CACHE BOOL "" FORCE)

    set(_eris_saved_policy_min "${CMAKE_POLICY_VERSION_MINIMUM}")
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

    # Note: FetchContent_MakeAvailable executes Dobby's CMakeLists.txt in a subdirectory
    # scope, so Dobby's compiler_and_linker.cmake flags (-fno-exceptions, -fno-rtti,
    # -fomit-frame-pointer, -O3) apply only to Dobby targets — not to eris/eris_core.
    FetchContent_Declare(
        dobby
        GIT_REPOSITORY https://github.com/jmpews/Dobby.git
        # ELF uses :lo12 relocations; this revision avoids the Mach-O @PAGE/@PAGEOFF
        # syntax that is rejected by Android NDK r27 clang.
        GIT_TAG 0c29f641c7e932af9ff99f4abf9ef98040a5bbba
        GIT_SHALLOW FALSE
    )
    FetchContent_MakeAvailable(dobby)

    if(DEFINED _eris_saved_policy_min AND NOT _eris_saved_policy_min STREQUAL "")
        set(CMAKE_POLICY_VERSION_MINIMUM "${_eris_saved_policy_min}")
    else()
        unset(CMAKE_POLICY_VERSION_MINIMUM)
    endif()

    # Fix upstream Dobby 0c29f64 cyclic include on Android:
    # platform.h -> dobby/common.h -> os_arch_features.h (uses OSMemory under ANDROID) -> platform.h.
    # Including dobby/common.h before PlatformUnifiedInterface/platform.h breaks the cycle cleanly.
    foreach(_dobby_file
        "${dobby_SOURCE_DIR}/source/MemoryAllocator/MemoryAllocator.h"
        "${dobby_SOURCE_DIR}/source/PlatformUtil/ProcessRuntime.h"
        "${dobby_SOURCE_DIR}/source/Backend/UserMode/UnifiedInterface/platform-posix.cc"
    )
        if(EXISTS "${_dobby_file}")
            file(READ "${_dobby_file}" _dobby_src)
            string(FIND "${_dobby_src}" "#include \"dobby/common.h\"" _dobby_has_common)
            if(_dobby_has_common EQUAL -1)
                string(REPLACE
                    "#include \"PlatformUnifiedInterface/platform.h\""
                    "#include \"dobby/common.h\"\n#include \"PlatformUnifiedInterface/platform.h\""
                    _dobby_src "${_dobby_src}"
                )
                file(WRITE "${_dobby_file}" "${_dobby_src}")
            endif()
        endif()
    endforeach()

    # Exclude Dobby's unused shared library target (libdobby.so) from default builds;
    # liberis.so statically embeds dobby_static. Building libdobby.so fails under NDK r27
    # because the upstream shared target lacks the dobby_static patches below and has
    # non-PIC ARM64 relocation errors on common_closure_bridge_handler.
    if(TARGET dobby)
        set_target_properties(dobby PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()

    # Upstream Dobby CMakeLists.txt passes "COMPILE_DEFINITIONS ..." as a literal string
    # to dobby_static and omits -DBUILD_WITH_TRAMPOLINE_ASM / -DDOBBY_LOGGING_DISABLE.
    if(TARGET dobby_static)
        target_compile_definitions(dobby_static PRIVATE
            BUILD_WITH_TRAMPOLINE_ASM
            DOBBY_LOGGING_DISABLE
        )
        # Ensure NDK clang accepts Dobby's bundled code without failing on warnings.
        target_compile_options(dobby_static PRIVATE -Wno-everything)
        if(ANDROID_ABI STREQUAL "x86_64")
            # Upstream Dobby cmake/compiler_and_linker.cmake sets -x assembler-with-cpp only
            # for ARM/AArch64, leaving x86_64 .asm files un-preprocessed so #if guards in
            # arm64 .asm files fail on x86_64.
            target_compile_options(dobby_static PRIVATE
                $<$<COMPILE_LANGUAGE:ASM>:SHELL:-x assembler-with-cpp>
            )
        endif()
    else()
        message(FATAL_ERROR "Expected dobby_static target from fetched Dobby repository")
    endif()

    add_library(eris SHARED
        src/platform/android/entry.cpp
        src/platform/android/hook_engine_dobby.cpp
        src/platform/android/services.cpp
        src/platform/android/symbols.cpp
    )

    target_include_directories(eris PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${dobby_SOURCE_DIR}/include
    )

    target_compile_definitions(eris PRIVATE
        __ANDROID__
        ANDROID
        ERIS_RUNTIME_VERSION="${PROJECT_VERSION}"
    )

    target_compile_options(eris PRIVATE
        -fvisibility=hidden
        -fvisibility-inlines-hidden
        -fno-omit-frame-pointer
        -ffunction-sections
        -fdata-sections
        -Wall
        -Wextra
        -Wno-unused-parameter
        -Wno-missing-field-initializers
    )

    target_link_libraries(eris PRIVATE
        eris_core
        dobby_static
        log
        dl
        z
    )

    set(_eris_version_script "${CMAKE_CURRENT_SOURCE_DIR}/cmake/liberis.map")
    set_target_properties(eris PROPERTIES
        OUTPUT_NAME "eris"
        LINK_DEPENDS "${_eris_version_script}"
    )

    # 16 KB ELF page alignment (Android 15+/16+), dead-code GC, hide static lib symbols,
    # and enforce strict exported ABI whitelist.
    target_link_options(eris PRIVATE
        -Wl,-z,max-page-size=16384
        -Wl,-z,common-page-size=16384
        -Wl,--gc-sections
        -Wl,--exclude-libs,ALL
        -Wl,--version-script=${_eris_version_script}
    )

    # Link libc++ statically on Android NDK builds to avoid libc++_shared.so dependency.
    if(NOT ANDROID_STL STREQUAL "c++_static")
        message(WARNING "ANDROID_STL is '${ANDROID_STL}', recommended 'c++_static' for standalone liberis.so")
    endif()
endif()

# ---------------------------------------------------------------------------
# Lean host unit tests (CTest)
# ---------------------------------------------------------------------------
if(ERIS_BUILD_TESTS)
    enable_testing()
    if(NOT ANDROID)
        target_sources(eris_core PRIVATE tests/host_services.cpp)
    endif()
    find_package(Threads REQUIRED)

    function(eris_add_test test_name test_src)
        add_executable(${test_name} ${test_src})
        target_link_libraries(${test_name} PRIVATE eris_core Threads::Threads)
        if(NOT MSVC)
            target_compile_options(${test_name} PRIVATE -Wall -Wextra -Wno-unused-parameter)
        endif()
        add_test(NAME ${test_name} COMMAND ${test_name})
    endfunction()

    eris_add_test(test_eh_frame tests/test_eh_frame.cpp)
    eris_add_test(test_phase4c tests/test_phase4c.cpp)
    eris_add_test(test_skill_detail tests/test_skill_detail.cpp)
    eris_add_test(test_monster_detail tests/test_monster_detail.cpp)
    eris_add_test(test_story_modules tests/test_story_modules.cpp)
    eris_add_test(test_utf_and_text tests/test_utf_and_text.cpp)
    eris_add_test(test_config_and_manifest tests/test_config_and_manifest.cpp)
    eris_add_test(test_translation_store tests/test_translation_store.cpp)
endif()
