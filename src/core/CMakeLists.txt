add_library(koi-core STATIC koi_core.c koi_render.c)
add_library(Koi::Core ALIAS koi-core)

target_compile_features(koi-core PUBLIC c_std_11)
target_include_directories(koi-core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>)
target_link_libraries(koi-core PUBLIC m)
set_target_properties(koi-core PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(KOI_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${KOI_GENERATED_DIR}")

set(KOI_EMBED_SCRIPT "${PROJECT_SOURCE_DIR}/cmake/EmbedShader.cmake")
set(KOI_POND_SHADER "${PROJECT_SOURCE_DIR}/shaders/pond.frag")
set(KOI_DOTS_SHADER "${PROJECT_SOURCE_DIR}/shaders/dots.frag")

add_custom_command(
    OUTPUT "${KOI_GENERATED_DIR}/pond.inc"
    COMMAND ${CMAKE_COMMAND}
        -DINPUT=${KOI_POND_SHADER}
        -DOUTPUT=${KOI_GENERATED_DIR}/pond.inc
        -P ${KOI_EMBED_SCRIPT}
    DEPENDS ${KOI_POND_SHADER} ${KOI_EMBED_SCRIPT}
    VERBATIM)

add_custom_command(
    OUTPUT "${KOI_GENERATED_DIR}/dots.inc"
    COMMAND ${CMAKE_COMMAND}
        -DINPUT=${KOI_DOTS_SHADER}
        -DOUTPUT=${KOI_GENERATED_DIR}/dots.inc
        -P ${KOI_EMBED_SCRIPT}
    DEPENDS ${KOI_DOTS_SHADER} ${KOI_EMBED_SCRIPT}
    VERBATIM)

add_custom_target(koi-shaders DEPENDS
    "${KOI_GENERATED_DIR}/pond.inc"
    "${KOI_GENERATED_DIR}/dots.inc")
add_dependencies(koi-core koi-shaders)
