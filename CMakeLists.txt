cmake_minimum_required(VERSION 3.20)
project(koi C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(WAYLAND_EGL REQUIRED IMPORTED_TARGET wayland-egl)
pkg_check_modules(EGL REQUIRED IMPORTED_TARGET egl)
pkg_check_modules(GLESV2 REQUIRED IMPORTED_TARGET glesv2)
pkg_check_modules(PNG REQUIRED IMPORTED_TARGET libpng)
pkg_check_modules(DBUS IMPORTED_TARGET dbus-1)
pkg_check_modules(X11 IMPORTED_TARGET x11)

find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
if(NOT WAYLAND_PROTOCOLS_DIR)
    message(FATAL_ERROR "wayland-protocols pkgdatadir not found")
endif()

set(GEN_DIR ${CMAKE_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GEN_DIR})

add_custom_command(
    OUTPUT ${GEN_DIR}/layer.c ${GEN_DIR}/layer.h
    COMMAND ${WAYLAND_SCANNER} client-header ${CMAKE_SOURCE_DIR}/protocol/layer.xml ${GEN_DIR}/layer.h
    COMMAND ${WAYLAND_SCANNER} private-code ${CMAKE_SOURCE_DIR}/protocol/layer.xml ${GEN_DIR}/layer.c
    DEPENDS ${CMAKE_SOURCE_DIR}/protocol/layer.xml
    VERBATIM)
add_custom_command(
    OUTPUT ${GEN_DIR}/viewporter.c ${GEN_DIR}/viewporter.h
    COMMAND ${WAYLAND_SCANNER} client-header ${WAYLAND_PROTOCOLS_DIR}/stable/viewporter/viewporter.xml ${GEN_DIR}/viewporter.h
    COMMAND ${WAYLAND_SCANNER} private-code ${WAYLAND_PROTOCOLS_DIR}/stable/viewporter/viewporter.xml ${GEN_DIR}/viewporter.c
    DEPENDS ${WAYLAND_PROTOCOLS_DIR}/stable/viewporter/viewporter.xml
    VERBATIM)
add_custom_command(
    OUTPUT ${GEN_DIR}/fractional-scale.c ${GEN_DIR}/fractional-scale.h
    COMMAND ${WAYLAND_SCANNER} client-header ${WAYLAND_PROTOCOLS_DIR}/staging/fractional-scale/fractional-scale-v1.xml ${GEN_DIR}/fractional-scale.h
    COMMAND ${WAYLAND_SCANNER} private-code ${WAYLAND_PROTOCOLS_DIR}/staging/fractional-scale/fractional-scale-v1.xml ${GEN_DIR}/fractional-scale.c
    DEPENDS ${WAYLAND_PROTOCOLS_DIR}/staging/fractional-scale/fractional-scale-v1.xml
    VERBATIM)
add_custom_command(
    OUTPUT ${GEN_DIR}/xdg.c
    COMMAND ${WAYLAND_SCANNER} private-code ${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml ${GEN_DIR}/xdg.c
    DEPENDS ${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml
    VERBATIM)
add_custom_command(
    OUTPUT ${GEN_DIR}/xdg-output.c ${GEN_DIR}/xdg-output.h
    COMMAND ${WAYLAND_SCANNER} client-header ${WAYLAND_PROTOCOLS_DIR}/unstable/xdg-output/xdg-output-unstable-v1.xml ${GEN_DIR}/xdg-output.h
    COMMAND ${WAYLAND_SCANNER} private-code ${WAYLAND_PROTOCOLS_DIR}/unstable/xdg-output/xdg-output-unstable-v1.xml ${GEN_DIR}/xdg-output.c
    DEPENDS ${WAYLAND_PROTOCOLS_DIR}/unstable/xdg-output/xdg-output-unstable-v1.xml
    VERBATIM)

add_custom_command(
    OUTPUT ${GEN_DIR}/pond.inc
    COMMAND ${CMAKE_COMMAND} -DINPUT=${CMAKE_SOURCE_DIR}/shaders/pond.frag -DOUTPUT=${GEN_DIR}/pond.inc -P ${CMAKE_SOURCE_DIR}/cmake/EmbedShader.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/pond.frag ${CMAKE_SOURCE_DIR}/cmake/EmbedShader.cmake
    VERBATIM)
add_custom_command(
    OUTPUT ${GEN_DIR}/dots.inc
    COMMAND ${CMAKE_COMMAND} -DINPUT=${CMAKE_SOURCE_DIR}/shaders/dots.frag -DOUTPUT=${GEN_DIR}/dots.inc -P ${CMAKE_SOURCE_DIR}/cmake/EmbedShader.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/dots.frag ${CMAKE_SOURCE_DIR}/cmake/EmbedShader.cmake
    VERBATIM)

add_library(koi-core STATIC src/core/koi_core.c)
target_include_directories(koi-core PUBLIC src/core)
set_target_properties(koi-core PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(PROTOCOL_SOURCES
    ${GEN_DIR}/layer.c ${GEN_DIR}/viewporter.c ${GEN_DIR}/fractional-scale.c
    ${GEN_DIR}/xdg-output.c ${GEN_DIR}/xdg.c)

add_executable(koi src/koi.c ${PROTOCOL_SOURCES} ${GEN_DIR}/pond.inc ${GEN_DIR}/dots.inc)
target_include_directories(koi PRIVATE ${GEN_DIR} src)
target_compile_definitions(koi PRIVATE
    $<$<BOOL:${DBUS_FOUND}>:HAVE_DBUS=1>
    $<$<BOOL:${X11_FOUND}>:HAVE_X11=1>)
target_link_libraries(koi PRIVATE koi-core
    PkgConfig::WAYLAND_CLIENT PkgConfig::WAYLAND_EGL PkgConfig::EGL PkgConfig::GLESV2
    PkgConfig::PNG m)
if(DBUS_FOUND)
    target_link_libraries(koi PRIVATE PkgConfig::DBUS)
endif()
if(X11_FOUND)
    target_link_libraries(koi PRIVATE PkgConfig::X11)
endif()
set_target_properties(koi PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(test_swim tests/test_swim.c)
target_include_directories(test_swim PRIVATE src/core)
target_compile_options(test_swim PRIVATE -UNDEBUG)
target_link_libraries(test_swim PRIVATE m)
enable_testing()
add_test(NAME swim COMMAND test_swim)

add_custom_target(snapshots
    COMMAND $<TARGET_FILE:koi> --seed 72 --size 360 --snapshot ${CMAKE_BINARY_DIR}/small.png
    COMMAND $<TARGET_FILE:koi> --seed 72 --size 1080 --seconds 15 --snapshot ${CMAKE_BINARY_DIR}/large.png
    COMMAND $<TARGET_FILE:koi> --seed 3 --size 360 --desktop 1024x720 --seconds 13 --snapshot ${CMAKE_BINARY_DIR}/outside.png
    COMMAND $<TARGET_FILE:koi> --seed 3 --size 720 --desktop 2560x1440 --seconds 17 --snapshot ${CMAKE_BINARY_DIR}/return.png
    DEPENDS koi
    VERBATIM)

option(KOI_BUILD_PLASMA "Build the Plasma wallpaper plugin if Qt6 is available" ON)
find_package(Qt6 QUIET COMPONENTS Quick Gui OpenGL Qml QmlIntegration DBus)
if(KOI_BUILD_PLASMA AND TARGET Qt6::Quick AND TARGET Qt6::DBus)
    set(CMAKE_AUTOMOC ON)
    add_library(koibackend SHARED
        src/plasma/plugin.cpp
        src/plasma/koi_wallpaper_item.cpp
        src/plasma/koi_wallpaper_item.h
        ${GEN_DIR}/pond.inc ${GEN_DIR}/dots.inc)
    set_target_properties(koibackend PROPERTIES OUTPUT_NAME koibackend)
    target_include_directories(koibackend PRIVATE src/core src/plasma ${GEN_DIR})
    target_link_libraries(koibackend PRIVATE koi-core Qt6::Quick Qt6::Gui Qt6::OpenGL Qt6::Qml Qt6::QmlIntegration Qt6::DBus)
    add_custom_target(plasma-package ALL DEPENDS koibackend)

    install(FILES src/plasma/package/org.kde.koi/metadata.json
        DESTINATION share/plasma/wallpapers/org.kde.koi)
    install(DIRECTORY src/plasma/package/org.kde.koi/contents/
        DESTINATION share/plasma/wallpapers/org.kde.koi/contents)
    install(FILES $<TARGET_FILE:koibackend>
        DESTINATION share/plasma/wallpapers/org.kde.koi/contents/ui/KoiBackend
        RENAME libkoibackend.so)
else()
    message(STATUS "Plasma wallpaper plugin disabled (Qt6 Quick not found)")
endif()

install(TARGETS koi RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
