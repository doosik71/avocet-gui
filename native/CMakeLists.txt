cmake_minimum_required(VERSION 3.24)
project(avogui LANGUAGES C CXX)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

include(FetchContent)
set(FETCHCONTENT_BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build/_deps" CACHE PATH "Shared source cache for native dependencies")

set(BLEND2D_TEST OFF CACHE BOOL "" FORCE)
set(BLEND2D_DEMOS OFF CACHE BOOL "" FORCE)
set(BLEND2D_STATIC ON CACHE BOOL "" FORCE)
FetchContent_Declare(blend2d
    URL https://blend2d.com/download/blend2d-0.21.2.tar.gz
    URL_HASH SHA256=234ba57a64153c96885a6271f15fdcf6c594ac8cb03adaad19abb8d3b2b533fa
)

set(LUNASVG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LUNASVG_DISABLE_EXTERNAL_RESOURCES ON CACHE BOOL "" FORCE)
FetchContent_Declare(lunasvg
    GIT_REPOSITORY https://github.com/sammycage/lunasvg.git
    GIT_TAG 83c58df8103dc7dca423dfd824992af94d49bed6
)

FetchContent_MakeAvailable(blend2d lunasvg)

add_library(avogui SHARED gui.c a11y.c render/renderer.cpp render/text.cpp)
target_include_directories(avogui PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(avogui PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    ARCHIVE_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/lib>"
    LIBRARY_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/lib>"
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/lib>"
)
if(WIN32)
    find_package(Freetype REQUIRED)
    find_package(harfbuzz CONFIG REQUIRED)
    target_sources(avogui PRIVATE win32/window.c win32/clipboard.c win32/dialog_win32.cpp win32/a11y_uia.cpp render/font_win32.cpp render/d3d11/d3d11_renderer.cpp)
    target_link_libraries(avogui PRIVATE user32 gdi32 advapi32 imm32 shell32 ole32 oleaut32 uiautomationcore dwrite d3d11 dxgi Freetype::Freetype harfbuzz::harfbuzz blend2d::blend2d lunasvg::lunasvg)
    set_target_properties(avogui PROPERTIES PREFIX "" WINDOWS_EXPORT_ALL_SYMBOLS ON)

    add_executable(avogui_event_run_test EXCLUDE_FROM_ALL tests/win32_event_run.c)
    target_link_libraries(avogui_event_run_test PRIVATE avogui user32)
    set_target_properties(avogui_event_run_test PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
        RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/lib>"
    )
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(DESKTOP REQUIRED IMPORTED_TARGET wayland-client wayland-cursor xkbcommon x11 xrandr)
    pkg_check_modules(TEXT REQUIRED IMPORTED_TARGET harfbuzz freetype2 fontconfig)
    pkg_check_modules(DBUS IMPORTED_TARGET dbus-1)
    pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols>=1.31)
    pkg_get_variable(protocols wayland-protocols pkgdatadir)
    find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

    function(wayland_protocol name file)
        set(xml "${protocols}/${file}")
        set(header "${CMAKE_CURRENT_BINARY_DIR}/${name}-client-protocol.h")
        set(code "${CMAKE_CURRENT_BINARY_DIR}/${name}-protocol.c")
        add_custom_command(OUTPUT "${header}" "${code}"
            COMMAND "${WAYLAND_SCANNER}" client-header "${xml}" "${header}"
            COMMAND "${WAYLAND_SCANNER}" private-code "${xml}" "${code}"
            DEPENDS "${xml}" VERBATIM)
        target_sources(avogui PRIVATE "${header}" "${code}")
    endfunction()

    wayland_protocol(xdg-shell stable/xdg-shell/xdg-shell.xml)
    wayland_protocol(xdg-decoration unstable/xdg-decoration/xdg-decoration-unstable-v1.xml)
    wayland_protocol(fractional-scale staging/fractional-scale/fractional-scale-v1.xml)
    wayland_protocol(viewporter stable/viewporter/viewporter.xml)
    wayland_protocol(text-input-v3 unstable/text-input/text-input-unstable-v3.xml)
    wayland_protocol(pointer-gestures unstable/pointer-gestures/pointer-gestures-unstable-v1.xml)
    wayland_protocol(xdg-output-unstable-v1 unstable/xdg-output/xdg-output-unstable-v1.xml)
    wayland_protocol(xdg-foreign-unstable-v2 unstable/xdg-foreign/xdg-foreign-unstable-v2.xml)
    if(EXISTS "${protocols}/staging/xdg-activation/xdg-activation-v1.xml")
        wayland_protocol(xdg-activation-v1 staging/xdg-activation/xdg-activation-v1.xml)
        target_compile_definitions(avogui PRIVATE AVOGUI_HAS_XDG_ACTIVATION=1)
    endif()
    if(EXISTS "${protocols}/staging/xdg-dialog/xdg-dialog-v1.xml")
        wayland_protocol(xdg-dialog-v1 staging/xdg-dialog/xdg-dialog-v1.xml)
        target_compile_definitions(avogui PRIVATE AVOGUI_HAS_XDG_DIALOG=1)
    endif()
    target_sources(avogui PRIVATE linux.c linux/dialog_linux.c linux/a11y_atspi.c wayland/window.c x11/window.c render/font_linux.cpp render/vulkan/vulkan_renderer.cpp)
    find_path(VULKAN_INCLUDE_DIR vulkan/vulkan.h)
    find_program(GLSLANG_VALIDATOR glslangValidator)
    if(VULKAN_INCLUDE_DIR AND GLSLANG_VALIDATOR)
        set(VK_VS_SPV "${CMAKE_CURRENT_BINARY_DIR}/quad_vs_spv.h")
        set(VK_PS_SPV "${CMAKE_CURRENT_BINARY_DIR}/quad_ps_spv.h")
        add_custom_command(OUTPUT "${VK_VS_SPV}"
            COMMAND "${GLSLANG_VALIDATOR}" -V --target-env vulkan1.1 --vn ag_vulkan_quad_vs_spv
                    "${CMAKE_CURRENT_SOURCE_DIR}/render/vulkan/quad.vert" -o "${VK_VS_SPV}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/render/vulkan/quad.vert" VERBATIM)
        add_custom_command(OUTPUT "${VK_PS_SPV}"
            COMMAND "${GLSLANG_VALIDATOR}" -V --target-env vulkan1.1 --vn ag_vulkan_quad_ps_spv
                    "${CMAKE_CURRENT_SOURCE_DIR}/render/vulkan/quad.frag" -o "${VK_PS_SPV}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/render/vulkan/quad.frag" VERBATIM)
        target_sources(avogui PRIVATE "${VK_VS_SPV}" "${VK_PS_SPV}")
        target_include_directories(avogui PRIVATE "${VULKAN_INCLUDE_DIR}")
        target_compile_definitions(avogui PRIVATE AVOGUI_HAS_VULKAN=1)
    else()
        target_compile_definitions(avogui PRIVATE AVOGUI_HAS_VULKAN=0)
    endif()
    target_include_directories(avogui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(avogui PRIVATE _POSIX_C_SOURCE=200809L)
    if(DBUS_FOUND)
        target_compile_definitions(avogui PRIVATE AVOGUI_HAS_DBUS=1)
        target_link_libraries(avogui PRIVATE PkgConfig::DBUS)
    endif()
    target_link_libraries(avogui PRIVATE PkgConfig::DESKTOP PkgConfig::TEXT blend2d::blend2d lunasvg::lunasvg m dl)
else()
    message(FATAL_ERROR "Avocet GUI supports desktop Windows and Linux")
endif()
