# --==:: N Language. ::==--
# Module: N -> Tests -> E2E -> check_concurrent

file(REMOVE_RECURSE "${WORK}/temporary")
file(MAKE_DIRECTORY "${WORK}/temporary")
set(environment "${CMAKE_COMMAND}" -E env "TMPDIR=${WORK}/temporary" "TMP=${WORK}/temporary" "TEMP=${WORK}/temporary")
execute_process(
    COMMAND ${environment} "${CMAKE_COMMAND}" "-DNLANG=${NLANG}" "-DSOURCE=${SOURCE}" "-DWORK=${WORK}" -DNAME=first -P "${CMAKE_CURRENT_LIST_DIR}/compile_worker.cmake"
    COMMAND ${environment} "${CMAKE_COMMAND}" "-DNLANG=${NLANG}" "-DSOURCE=${SOURCE}" "-DWORK=${WORK}" -DNAME=second -P "${CMAKE_CURRENT_LIST_DIR}/compile_worker.cmake"
    COMMAND ${environment} "${CMAKE_COMMAND}" "-DNLANG=${NLANG}" "-DSOURCE=${SOURCE}" "-DWORK=${WORK}" -DNAME=third -P "${CMAKE_CURRENT_LIST_DIR}/compile_worker.cmake"
    COMMAND ${environment} "${CMAKE_COMMAND}" "-DNLANG=${NLANG}" "-DSOURCE=${SOURCE}" "-DWORK=${WORK}" -DNAME=fourth -P "${CMAKE_CURRENT_LIST_DIR}/compile_worker.cmake"
    RESULTS_VARIABLE results OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 90)
foreach(result IN LISTS results)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "Concurrent compilation failed: ${results}\n${output}\n${error}")
    endif()
endforeach()
foreach(name first second third fourth)
    file(READ "${WORK}/${name}.log" log)
    string(APPEND error "${log}")
endforeach()
string(REGEX MATCHALL "nlang_[0-9]+_[0-9]+_[0-9]+" directories "${error}")
list(REMOVE_DUPLICATES directories)
list(LENGTH directories directory_count)
if(NOT directory_count EQUAL 4)
    message(FATAL_ERROR "Compilers must use four exclusive temporary directories\n${error}")
endif()
foreach(name first second third fourth)
    execute_process(COMMAND "${WORK}/${name}.exe" RESULT_VARIABLE result)
    if(NOT result EQUAL 42)
        message(FATAL_ERROR "Concurrent compilation produced an invalid executable: ${name}, ${result}")
    endif()
endforeach()
file(GLOB leftovers "${WORK}/temporary/*")
if(leftovers)
    message(FATAL_ERROR "Temporary files leaked: ${leftovers}")
endif()
execute_process(COMMAND ${environment} "${NLANG}" --cc "${WORK}/missing-linker" "${SOURCE}" -o "${WORK}/failed.exe"
    RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
if(result EQUAL 0)
    message(FATAL_ERROR "Missing linker must fail compilation")
endif()
file(GLOB leftovers "${WORK}/temporary/*")
if(leftovers)
    message(FATAL_ERROR "Temporary files leaked after link failure: ${leftovers}")
endif()
