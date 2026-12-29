find_package(Qt6 6.5 QUIET COMPONENTS Quick Gui OpenGL Qml QmlIntegration DBus)
if(NOT Qt6_FOUND)
    message(STATUS "Skipping Plasma wallpaper plugin: Qt6 Quick/OpenGL/DBus development files not found")
    return()
endif()

add_library(koibackend SHARED
    plugin.cpp
    koi_wallpaper_item.cpp
    koi_wallpaper_item.h)
add_dependencies(koibackend koi-shaders)
target_compile_features(koibackend PRIVATE cxx_std_17)
target_include_directories(koibackend PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(koibackend PRIVATE
    Koi::Core
    Qt6::Quick
    Qt6::Gui
    Qt6::OpenGL
    Qt6::Qml
    Qt6::QmlIntegration
    Qt6::DBus)
set_target_properties(koibackend PROPERTIES
    AUTOMOC ON
    OUTPUT_NAME koibackend)

set(KOI_WALLPAPER_DESTINATION "${CMAKE_INSTALL_DATADIR}/plasma/wallpapers/org.kde.koi")
install(FILES package/org.kde.koi/metadata.json DESTINATION "${KOI_WALLPAPER_DESTINATION}")
install(DIRECTORY package/org.kde.koi/contents/
    DESTINATION "${KOI_WALLPAPER_DESTINATION}/contents")
install(FILES $<TARGET_FILE:koibackend>
    DESTINATION "${KOI_WALLPAPER_DESTINATION}/contents/ui/KoiBackend"
    RENAME libkoibackend.so)
