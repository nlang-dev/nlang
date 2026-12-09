# --==:: N Language. ::==--
# Module: N -> Tests -> E2E -> check_driver

file(MAKE_DIRECTORY "${WORK}")
configure_file("${SOURCE}" "${WORK}/program.n" COPYONLY)
execute_process(COMMAND "${NLANG}" --run "${WORK}/program.n"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 42)
    message(FATAL_ERROR "--run must return 42, got ${result}\n${output}\n${error}")
endif()
if(WIN32)
    set(extension ".obj")
    set(executable "${WORK}/program.exe")
else()
    set(extension ".o")
    set(executable "${WORK}/program")
endif()
if(NOT EXISTS "${executable}")
    message(FATAL_ERROR "Default executable path is incorrect")
endif()
execute_process(COMMAND "${NLANG}" -c "${WORK}/program.n"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0 OR NOT EXISTS "${WORK}/program${extension}")
    message(FATAL_ERROR "Default object path is incorrect\n${output}\n${error}")
endif()
