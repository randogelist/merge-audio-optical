cmake_minimum_required(VERSION 3.15)
project(AudioAnchorExample LANGUAGES C)

find_package(AudioAnchor CONFIG REQUIRED)
add_executable(audio_anchor_demo main.c)
target_compile_features(audio_anchor_demo PRIVATE c_std_11)
target_link_libraries(audio_anchor_demo PRIVATE AudioAnchor::audio_anchor)
