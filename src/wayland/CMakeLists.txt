find_package(PkgConfig REQUIRED)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
find_package(OpenGL REQUIRED)

pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(WAYLAND_EGL REQUIRED IMPORTED_TARGET wayland-egl)
pkg_check_modules(EGL REQUIRED IMPORTED_TARGET egl)
pkg_check_modules(PNG REQUIRED IMPORTED_TARGET libpng)
pkg_check_modules(DBUS IMPORTED_TARGET dbus-1)
pkg_check_modules(X11 IMPORTED_TARGET x11)

pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
if(NOT WAYLAND_PROTOCOLS_DIR)
    message(FATAL_ERROR "wayland-protocols pkgdatadir not found")
endif()

set(GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GEN_DIR}")

add_custom_command(
    OUTPUT "${GEN_DIR}/layer.c" "${GEN_DIR}/layer.h"
    COMMAND ${WAYLAND_SCANNER} client-header
        "${PROJECT_SOURCE_DIR}/protocol/layer.xml" "${GEN_DIR}/layer.h"
    COMMAND ${WAYLAND_SCANNER} private-code
        "${PROJECT_SOURCE_DIR}/protocol/layer.xml" "${GEN_DIR}/layer.c"
    DEPENDS "${PROJECT_SOURCE_DIR}/protocol/layer.xml"
    VERBATIM)

add_custom_command(
    OUTPUT "${GEN_DIR}/viewporter.c" "${GEN_DIR}/viewporter.h"
    COMMAND ${WAYLAND_SCANNER} client-header
        "${WAYLAND_PROTOCOLS_DIR}/stable/viewporter/viewporter.xml" "${GEN_DIR}/viewporter.h"
    COMMAND ${WAYLAND_SCANNER} private-code
        "${WAYLAND_PROTOCOLS_DIR}/stable/viewporter/viewporter.xml" "${GEN_DIR}/viewporter.c"
    DEPENDS "${WAYLAND_PROTOCOLS_DIR}/stable/viewporter/viewporter.xml"
    VERBATIM)

add_custom_command(
    OUTPUT "${GEN_DIR}/fractional-scale.c" "${GEN_DIR}/fractional-scale.h"
    COMMAND ${WAYLAND_SCANNER} client-header
        "${WAYLAND_PROTOCOLS_DIR}/staging/fractional-scale/fractional-scale-v1.xml"
        "${GEN_DIR}/fractional-scale.h"
    COMMAND ${WAYLAND_SCANNER} private-code
        "${WAYLAND_PROTOCOLS_DIR}/staging/fractional-scale/fractional-scale-v1.xml"
        "${GEN_DIR}/fractional-scale.c"
    DEPENDS "${WAYLAND_PROTOCOLS_DIR}/staging/fractional-scale/fractional-scale-v1.xml"
    VERBATIM)

add_custom_command(
    OUTPUT "${GEN_DIR}/xdg.c"
    COMMAND ${WAYLAND_SCANNER} private-code
        "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml" "${GEN_DIR}/xdg.c"
    DEPENDS "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml"
    VERBATIM)

add_custom_command(
    OUTPUT "${GEN_DIR}/xdg-output.c" "${GEN_DIR}/xdg-output.h"
    COMMAND ${WAYLAND_SCANNER} client-header
        "${WAYLAND_PROTOCOLS_DIR}/unstable/xdg-output/xdg-output-unstable-v1.xml"
        "${GEN_DIR}/xdg-output.h"
    COMMAND ${WAYLAND_SCANNER} private-code
        "${WAYLAND_PROTOCOLS_DIR}/unstable/xdg-output/xdg-output-unstable-v1.xml"
        "${GEN_DIR}/xdg-output.c"
    DEPENDS "${WAYLAND_PROTOCOLS_DIR}/unstable/xdg-output/xdg-output-unstable-v1.xml"
    VERBATIM)

set(PROTOCOL_SOURCES
    "${GEN_DIR}/layer.c"
    "${GEN_DIR}/viewporter.c"
    "${GEN_DIR}/fractional-scale.c"
    "${GEN_DIR}/xdg-output.c"
    "${GEN_DIR}/xdg.c")

add_executable(koi main.c options.c common.c lighting.c cursor.c renderer.c desktop.c ${PROTOCOL_SOURCES})
add_dependencies(koi koi-shaders)
target_include_directories(koi PRIVATE "${GEN_DIR}")
target_compile_definitions(koi PRIVATE
    $<$<BOOL:${DBUS_FOUND}>:HAVE_DBUS=1>
    $<$<BOOL:${X11_FOUND}>:HAVE_X11=1>)
target_link_libraries(koi PRIVATE
    Koi::Core
    PkgConfig::WAYLAND_CLIENT
    PkgConfig::WAYLAND_EGL
    PkgConfig::EGL
    OpenGL::GL
    ${CMAKE_DL_LIBS}
    PkgConfig::PNG)
if(DBUS_FOUND)
    target_link_libraries(koi PRIVATE PkgConfig::DBUS)
endif()
if(X11_FOUND)
    target_link_libraries(koi PRIVATE PkgConfig::X11)
endif()

set_target_properties(koi PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
install(TARGETS koi RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
