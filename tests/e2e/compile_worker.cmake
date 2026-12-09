# --==:: N Language. ::==--
# Module: N -> Tests -> E2E -> compile_worker

execute_process(COMMAND "${NLANG}" -v --acec "${SOURCE}" -o "${WORK}/${NAME}.exe"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
file(WRITE "${WORK}/${NAME}.log" "${output}\n${error}")
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Compiler worker ${NAME} failed: ${result}\n${output}\n${error}")
endif()
