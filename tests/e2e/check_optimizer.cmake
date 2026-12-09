# --==:: N Language. ::==--
# Module: N -> Tests -> E2E -> check_optimizer

file(MAKE_DIRECTORY "${WORK}")
foreach(level RANGE 0 4)
    set(executable "${WORK}/optimizer_${level}")
    if(WIN32)
        string(APPEND executable ".exe")
    endif()
    execute_process(COMMAND "${NLANG}" "-O${level}" --acec "${SOURCE}" -o "${executable}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "O${level} compilation failed\n${output}\n${error}")
    endif()
    execute_process(COMMAND "${executable}" RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "O${level} optimizer changed the program result: ${result}")
    endif()
endforeach()
