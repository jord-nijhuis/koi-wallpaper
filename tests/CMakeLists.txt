add_executable(test_swim test_swim.c)
target_include_directories(test_swim PRIVATE "${PROJECT_SOURCE_DIR}/src/core")
target_link_libraries(test_swim PRIVATE m)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_swim PRIVATE -UNDEBUG)
endif()
add_test(NAME simulation COMMAND test_swim)

add_executable(test_core test_core.c)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_core PRIVATE -UNDEBUG)
endif()
target_link_libraries(test_core PRIVATE Koi::Core)
add_test(NAME core COMMAND test_core)

if(TARGET koi)
    add_test(NAME snapshot
        COMMAND ${CMAKE_COMMAND}
            -DKOI=$<TARGET_FILE:koi>
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/snapshot.png
            -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckSnapshot.cmake)
    add_test(NAME cli_help COMMAND koi --help)
    set_tests_properties(cli_help PROPERTIES PASS_REGULAR_EXPRESSION "Live Wayland wallpaper")

    add_custom_target(snapshots
        COMMAND $<TARGET_FILE:koi> --seed 72 --size 360 --snapshot ${CMAKE_BINARY_DIR}/small.png
        COMMAND $<TARGET_FILE:koi> --seed 72 --size 1080 --seconds 15 --snapshot ${CMAKE_BINARY_DIR}/large.png
        COMMAND $<TARGET_FILE:koi> --seed 3 --size 360 --desktop 1024x720 --seconds 13 --snapshot ${CMAKE_BINARY_DIR}/outside.png
        COMMAND $<TARGET_FILE:koi> --seed 3 --size 720 --desktop 2560x1440 --seconds 17 --snapshot ${CMAKE_BINARY_DIR}/return.png
        DEPENDS koi
        VERBATIM)
endif()
