cmake_minimum_required(VERSION 3.16)
project(AudioAnchor VERSION 0.1.0 LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# Follow the parent project's library type when embedded with add_subdirectory.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    option(BUILD_SHARED_LIBS "Build AudioAnchor as a shared library" OFF)
endif()

add_library(audio_anchor
    native/audio_anchor.c
    gui/v6/src/hadamard.c
    gui/v6/src/sound.c
    gui/v6/src/sound_fx.c
)
add_library(AudioAnchor::audio_anchor ALIAS audio_anchor)
target_compile_features(audio_anchor PRIVATE c_std_11)
target_include_directories(audio_anchor
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/native>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    PRIVATE gui/v6/src
)
set_target_properties(audio_anchor PROPERTIES
    C_EXTENSIONS OFF
    C_VISIBILITY_PRESET hidden
    POSITION_INDEPENDENT_CODE ON
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)
if(WIN32 AND BUILD_SHARED_LIBS)
    target_compile_definitions(audio_anchor PRIVATE AA_BUILD_DLL)
    set_target_properties(audio_anchor PROPERTIES PREFIX "")
endif()
if(UNIX)
    target_link_libraries(audio_anchor PRIVATE m)
endif()

install(TARGETS audio_anchor EXPORT AudioAnchorTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(FILES native/audio_anchor.h DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(FILES protocol/VXY1.md DESTINATION "${CMAKE_INSTALL_DATADIR}/audio-anchor/protocol")

set(audio_anchor_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/AudioAnchor")
configure_package_config_file(cmake/AudioAnchorConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/AudioAnchorConfig.cmake"
    INSTALL_DESTINATION "${audio_anchor_cmake_dir}"
)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/AudioAnchorConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion
)
install(EXPORT AudioAnchorTargets NAMESPACE AudioAnchor:: DESTINATION "${audio_anchor_cmake_dir}")
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/AudioAnchorConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/AudioAnchorConfigVersion.cmake"
    DESTINATION "${audio_anchor_cmake_dir}"
)
