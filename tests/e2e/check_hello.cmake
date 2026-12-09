# --==:: N Language. ::==--
# Module: N -> Tests -> E2E -> check_hello

# Compiles examples/hello.n and checks that it prints Hello, World!.
if(NOT DEFINED NLANG OR NOT DEFINED SOURCE OR NOT DEFINED EXE)
    message(FATAL_ERROR "NLANG, SOURCE and EXE must be defined")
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
    RESULT_VARIABLE run_result
    OUTPUT_VARIABLE run_out)

if(NOT run_result EQUAL 0)
    message(FATAL_ERROR "program exited with ${run_result}")
endif()

if(NOT run_out MATCHES "Hello, World!")
    message(FATAL_ERROR "expected 'Hello, World!' output, got: ${run_out}")
endif()
