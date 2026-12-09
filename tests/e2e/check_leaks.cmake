# --==:: N Language. ::==--
# Module: N -> Tests -> E2E -> check_leaks

file(MAKE_DIRECTORY "${WORK}")
set(declarations "@extern { dot malloc(size: usize) -> int*; dot realloc(data: int*, size: usize) -> int*; dot free(data: int*) -> void; };\n")
file(WRITE "${WORK}/definite.n" "${declarations}
    dot main() -> int {
        var data: int* = malloc(4);
        if (data == null) { return 1; };
        data[0] = 42;
        return 0;
    };")
file(WRITE "${WORK}/possible.n" "${declarations}
    dot maybe_leak(release: bool) -> int {
        var data: int* = malloc(4);
        if (data == null) { return 1; };
        if (release) { free(data); };
        return 0;
    };")
file(WRITE "${WORK}/safe.n" "${declarations}
    dot main() -> int {
        var data: int* = malloc(4);
        if (data == null) { return 1; };
        data[0] = 42;
        var alias: int* = data;
        free(alias);
        return 0;
    };")
file(WRITE "${WORK}/factory.n" "${declarations}
    dot factory() -> int* { return malloc(4); };")
file(WRITE "${WORK}/realloc_safe.n" "${declarations}
    dot main() -> int {
        var data: int* = malloc(4);
        if (data == null) { return 1; };
        var replacement: int* = realloc(data, 8);
        if (replacement == null) { free(data); return 2; };
        free(replacement);
        return 0;
    };")
file(WRITE "${WORK}/realloc_lost.n" "${declarations}
    dot main() -> int {
        var data: int* = malloc(4);
        if (data == null) { return 1; };
        data = realloc(data, 8);
        free(data);
        return 0;
    };")

file(WRITE "${WORK}/terminated.n" "${declarations}
    @extern { dot exit(code: int) -> void; };
    dot stop_on_failure(failed: bool) -> void {
        if (failed) { exit(4); };
    };
    dot safe(failed: bool) -> int {
        var data: int* = malloc(4);
        if (data == null) { return 1; };
        data[0] = 42;
        stop_on_failure(failed);
        free(data);
        return 0;
    };")

foreach(level RANGE 0 4)
    foreach(case definite possible safe factory realloc_safe realloc_lost terminated)
        set(output "${WORK}/${case}_O${level}.ll")
        file(REMOVE "${output}")
        execute_process(COMMAND "${NLANG}" "-O${level}" --acec --emit-llvm "${WORK}/${case}.n" -o "${output}"
            RESULT_VARIABLE result OUTPUT_VARIABLE stdout ERROR_VARIABLE diagnostics TIMEOUT 30)
        if(case STREQUAL "definite")
            if(NOT result STREQUAL "1" OR NOT diagnostics MATCHES "Error \\[7:02:09\\]" OR EXISTS "${output}")
                message(FATAL_ERROR "${case}/O${level}: expected ACEC leak rejection without output\n${diagnostics}")
            endif()
        else()
            if(NOT result STREQUAL "0" OR NOT EXISTS "${output}")
                message(FATAL_ERROR "${case}/O${level}: unexpected rejection\n${diagnostics}")
            endif()
            if(case STREQUAL "possible" OR case STREQUAL "realloc_lost")
                if(NOT diagnostics MATCHES "Warning \\[7:02:10\\]")
                    message(FATAL_ERROR "${case}/O${level}: missing possible leak warning\n${diagnostics}")
                endif()
            elseif(diagnostics MATCHES "\\[7:02:(09|10|11)\\]")
                message(FATAL_ERROR "${case}/O${level}: false leak diagnostic\n${diagnostics}")
            endif()
        endif()
    endforeach()
endforeach()

foreach(target x86_64-pc-windows-msvc aarch64-pc-windows-msvc
               x86_64-unknown-linux-gnu aarch64-unknown-linux-gnu)
    foreach(case definite safe)
        set(output "${WORK}/${case}_${target}.ll")
        file(REMOVE "${output}")
        execute_process(COMMAND "${NLANG}" --target "${target}" -O4 --acec --emit-llvm "${WORK}/${case}.n" -o "${output}"
            RESULT_VARIABLE result OUTPUT_VARIABLE stdout ERROR_VARIABLE diagnostics TIMEOUT 30)
        if(case STREQUAL "definite")
            if(NOT result STREQUAL "1" OR NOT diagnostics MATCHES "Error \\[7:02:09\\]" OR EXISTS "${output}")
                message(FATAL_ERROR "${target}: missed memory leak\n${diagnostics}")
            endif()
        elseif(NOT result STREQUAL "0" OR NOT EXISTS "${output}")
            message(FATAL_ERROR "${target}: safe program was rejected\n${diagnostics}")
        endif()
    endforeach()
endforeach()

execute_process(COMMAND "${NLANG}" -O4 --emit-llvm "${WORK}/definite.n" -o "${WORK}/disabled.ll"
    RESULT_VARIABLE result OUTPUT_VARIABLE stdout ERROR_VARIABLE diagnostics TIMEOUT 30)
if(NOT result STREQUAL "0" OR NOT EXISTS "${WORK}/disabled.ll" OR diagnostics MATCHES "\\[7:")
    message(FATAL_ERROR "ACEC-disabled compilation failed\n${diagnostics}")
endif()
execute_process(COMMAND "${NLANG}" --check "${WORK}/definite.n"
    RESULT_VARIABLE result OUTPUT_VARIABLE stdout ERROR_VARIABLE diagnostics TIMEOUT 30)
if(NOT result STREQUAL "0" OR diagnostics MATCHES "\\[7:")
    message(FATAL_ERROR "frontend unexpectedly ran ACEC\n${diagnostics}")
endif()
set(output "${WORK}/rejected.o")
file(REMOVE "${output}")
execute_process(COMMAND "${NLANG}" -O4 --acec -c "${WORK}/definite.n" -o "${output}"
    RESULT_VARIABLE result OUTPUT_VARIABLE stdout ERROR_VARIABLE diagnostics TIMEOUT 30)
if(NOT result STREQUAL "1" OR NOT diagnostics MATCHES "Error \\[7:02:09\\]" OR EXISTS "${output}")
    message(FATAL_ERROR "object emission did not stop at ACEC\n${diagnostics}")
endif()
