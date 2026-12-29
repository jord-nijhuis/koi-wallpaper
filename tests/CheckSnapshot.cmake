if(NOT DEFINED KOI OR NOT DEFINED OUTPUT)
    message(FATAL_ERROR "KOI and OUTPUT are required")
endif()

execute_process(
    COMMAND "${KOI}" --seed 7 --size 180 --seconds 1 --snapshot "${OUTPUT}"
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "koi snapshot command failed with ${result}")
endif()

file(READ "${OUTPUT}" magic LIMIT 8 HEX)
if(NOT magic STREQUAL "89504e470d0a1a0a")
    message(FATAL_ERROR "snapshot is not a PNG (magic: ${magic})")
endif()
file(SIZE "${OUTPUT}" size)
if(size LESS 1000)
    message(FATAL_ERROR "snapshot is unexpectedly small (${size} bytes)")
endif()
message(STATUS "Snapshot verified: ${OUTPUT} (${size} bytes)")
