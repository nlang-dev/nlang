# --==:: N Language. ::==--
# Module: N -> Tests -> E2E -> check_exit

# Runs the compiler on a source file and checks the produced program's exit code.
#
# Required variables:
#   NLANG     - path to the nlang executable
#   SOURCE    - source file to compile
#   EXE       - output executable path
#   EXPECTED  - expected process exit code

if(NOT DEFINED NLANG OR NOT DEFINED SOURCE OR NOT DEFINED EXE OR NOT DEFINED EXPECTED)
    message(FATAL_ERROR "NLANG, SOURCE, EXE and EXPECTED must be defined")
endif()

execute_process(
    COMMAND "${NLANG}" -o "${EXE}" "${SOURCE}"
    RESULT_VARIABLE compile_result
    OUTPUT_VARIABLE compile_out
    ERROR_VARIABLE compile_err)

if(NOT compile_result EQUAL 0)
    message(FATAL_ERROR
        "compilation failed (${compile_result})\n${compile_out}\n${compile_err}")
endif()

execute_process(
    COMMAND "${EXE}"
    RESULT_VARIABLE run_result)

if(NOT run_result EQUAL EXPECTED)
    message(FATAL_ERROR
        "expected exit code ${EXPECTED}, got ${run_result}")
endif()
