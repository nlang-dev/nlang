# --==:: N Language. ::==--
# Module: N -> Tests -> E2E -> check_warnings

file(MAKE_DIRECTORY "${WORK}")
foreach(mode check ir object)
    if(mode STREQUAL "check")
        set(arguments --check)
    elseif(mode STREQUAL "ir")
        set(arguments --acec --emit-llvm -o "${WORK}/warnings.ll")
    else()
        set(arguments --acec -c -o "${WORK}/warnings.o")
    endif()
    execute_process(COMMAND "${NLANG}" ${arguments} "${SOURCE}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0 OR NOT error MATCHES "memory may have been released")
        message(FATAL_ERROR "${mode} lost a warning or rejected valid compilation\n${output}\n${error}")
    endif()
endforeach()
