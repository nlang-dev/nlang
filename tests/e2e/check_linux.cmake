# --==:: N Language. ::==--
# Module: N -> Tests -> E2E -> check_linux

execute_process(COMMAND "${NLANG}" -o "${EXE}" "${SOURCE}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Linux runtime compilation failed\n${output}\n${error}")
endif()
execute_process(COMMAND "${EXE}" RESULT_VARIABLE result
    OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0 OR NOT output STREQUAL "Linux runtime OK" OR
   NOT error STREQUAL "error output OK\n-2147483648\n")
    message(FATAL_ERROR "Linux runtime failed (${result})\n${output}\n${error}")
endif()
