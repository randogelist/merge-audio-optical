cmake_minimum_required(VERSION 3.20)

# Zig's C driver and archiver are subcommands of one executable. Keep this
# configuration outside either vendored engine; neither source tree is patched.
set(OA_ZIG_EXECUTABLE "" CACHE FILEPATH "Optional Zig 0.14.1 executable for Windows x64")
if(OA_ZIG_EXECUTABLE)
    if(NOT CMAKE_HOST_WIN32)
        message(FATAL_ERROR "OA_ZIG_EXECUTABLE currently supports a native Windows build only")
    endif()
    set(CMAKE_C_COMPILER "${OA_ZIG_EXECUTABLE}" CACHE FILEPATH "" FORCE)
    set(CMAKE_C_COMPILER_ARG1 "cc -target x86_64-windows-gnu" CACHE STRING "" FORCE)
endif()

project(OpticalAudio VERSION 0.2.1 LANGUAGES C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

if(OA_ZIG_EXECUTABLE)
    set(CMAKE_AR "${OA_ZIG_EXECUTABLE}" CACHE FILEPATH "" FORCE)
    set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> ar qc <TARGET> <LINK_FLAGS> <OBJECTS>")
    set(CMAKE_C_ARCHIVE_APPEND "<CMAKE_AR> ar q <TARGET> <LINK_FLAGS> <OBJECTS>")
    set(CMAKE_C_ARCHIVE_FINISH "<CMAKE_AR> ar s <TARGET>")
endif()

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -ffp-contract=off)
elseif(MSVC)
    add_compile_options(/W4 /fp:strict)
endif()

# An executable package should not depend on an unshipped audio DLL.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build the embedded audio library statically" FORCE)
add_subdirectory(vendor/audio)

# The interface adapter embeds the original native renderer under scoped
# symbol names. Keep the original target available as the differential oracle.
add_library(oa_audio STATIC
    src/audio_controls.c
    src/audio_renderer.c
    vendor/audio/gui/v6/src/chain.c
    vendor/audio/gui/v6/src/catalog.c
    vendor/audio/gui/v6/src/hadamard.c
    vendor/audio/gui/v6/src/sound.c
    vendor/audio/gui/v6/src/sound_fx.c
)
target_include_directories(oa_audio PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/audio/native"
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/audio/gui/v6/src"
)
if(UNIX)
    target_link_libraries(oa_audio PRIVATE m)
endif()

add_library(frame_map STATIC src/frame_map.c)
target_include_directories(frame_map PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

if(WIN32)
    if(MSVC)
        message(FATAL_ERROR "The unchanged optical C sources require GNU C complex support; use Zig 0.14.1 via build.cmd")
    endif()
    add_executable(optical_audio
        src/optical_host.c
        src/bridge.c
        src/audio_output.c
        src/merged_ui.c
        vendor/optical/src/window.c
        vendor/optical/src/fader.c
        vendor/optical/src/engine.c
        vendor/optical/src/qft.c
        vendor/optical/src/mf08.c
        vendor/optical/src/extra_views.c
        vendor/optical/src/loop.c
        vendor/optical/src/presenter.c
        vendor/optical/src/placement.c
        vendor/optical/src/adaptive.c
        vendor/optical/src/telemetry.c
        vendor/optical/src/scout.c
        vendor/optical/src/probe.c
        vendor/optical/src/paths.c
        vendor/optical/src/close_stats.c
    )
    # optical_host.c includes the original main.c, so do not compile it twice.
    target_include_directories(optical_audio PRIVATE src vendor/optical/src)
    target_link_libraries(optical_audio PRIVATE frame_map oa_audio
        winmm d3d12 dxgi d3dcompiler_47 dxguid gdi32 user32 comctl32)
    target_link_options(optical_audio PRIVATE -municode)
    set_target_properties(optical_audio PROPERTIES OUTPUT_NAME OpticalAudio)
endif()

include(CTest)
if(BUILD_TESTING)
    if(WIN32)
        # The external launcher check substitutes this device-free probe for
        # OpticalAudio.exe and exercises the unchanged native CSV file helper.
        add_executable(launcher_probe tests/launcher_probe.c
            vendor/optical/src/paths.c)
        target_include_directories(launcher_probe PRIVATE vendor/optical/src)
        target_link_options(launcher_probe PRIVATE -municode)
    endif()

    add_executable(frame_map_test tests/frame_map_test.c)
    target_link_libraries(frame_map_test PRIVATE frame_map AudioAnchor::audio_anchor)

    add_executable(presenter_bridge_test tests/presenter_bridge_test.c src/bridge.c)
    target_include_directories(presenter_bridge_test PRIVATE src vendor/optical/src
        vendor/audio/native vendor/audio/gui/v6/src)
    target_link_libraries(presenter_bridge_test PRIVATE frame_map)

    add_executable(audio_controls_test tests/audio_controls_test.c)
    target_link_libraries(audio_controls_test PRIVATE oa_audio AudioAnchor::audio_anchor)

    add_executable(audio_reference_test vendor/audio/tests/reference.c
        vendor/audio/gui/v6/src/chain.c vendor/audio/gui/v6/src/catalog.c)
    target_include_directories(audio_reference_test PRIVATE vendor/audio/gui/v6/src)
    target_link_libraries(audio_reference_test PRIVATE AudioAnchor::audio_anchor)

    add_executable(berry_oracle vendor/optical/tests/berry_oracle.c vendor/optical/src/qft.c)
    add_executable(halley_oracle vendor/optical/tests/halley_oracle.c vendor/optical/src/mf08.c)
    add_executable(observer_oracle vendor/optical/tests/observer_oracle.c vendor/optical/src/extra_views.c)
    foreach(target IN ITEMS berry_oracle halley_oracle observer_oracle)
        target_include_directories(${target} PRIVATE vendor/optical/src)
        if(UNIX)
            target_link_libraries(${target} PRIVATE m)
        endif()
    endforeach()

    foreach(target IN ITEMS frame_map_test presenter_bridge_test audio_controls_test audio_reference_test
                            berry_oracle halley_oracle observer_oracle)
        # Preserve assertions if an upstream test adds them in a later pinned revision.
        if(MSVC)
            target_compile_options(${target} PRIVATE /UNDEBUG)
        else()
            target_compile_options(${target} PRIVATE -UNDEBUG)
        endif()
        add_test(NAME ${target} COMMAND ${target})
        set_tests_properties(${target} PROPERTIES TIMEOUT 120)
    endforeach()

    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME upstream_integrity
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/verify_upstream.py")
    endif()
endif()
