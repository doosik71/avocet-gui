cmake_minimum_required(VERSION 3.24)
project(avocet_gui_feature_probe LANGUAGES C)

add_library(avocet_gui_feature_link STATIC feature_probe.c)
add_library(avocet_gui_feature_ffi SHARED feature_probe.c)
set_target_properties(avocet_gui_feature_link avocet_gui_feature_ffi PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    ARCHIVE_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/lib>"
    LIBRARY_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/lib>"
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/lib>"
)
set_target_properties(avocet_gui_feature_ffi PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
