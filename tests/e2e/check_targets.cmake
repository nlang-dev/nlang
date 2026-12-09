# --==:: N Language. ::==--
# Module: N -> Tests -> E2E -> check_targets

file(MAKE_DIRECTORY "${WORK}")
foreach(target x86_64-pc-windows-msvc aarch64-pc-windows-msvc
               x86_64-unknown-linux-gnu aarch64-unknown-linux-gnu)
    set(ir "${WORK}/${target}.ll")
    execute_process(COMMAND "${NLANG}" --target "${target}" --emit-llvm -o "${ir}" "${SOURCE}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${target}: ${output}\n${error}")
    endif()
    file(READ "${ir}" text)
    if(NOT text MATCHES "target triple = \"${target}\"" OR
       NOT text MATCHES "target datalayout = \"[^\"]+\"")
        message(FATAL_ERROR "Missing target or data layout for ${target}")
    endif()
    if(target MATCHES "linux")
        if(text MATCHES "GetStdHandle|WriteFile|__acrt_iob_func|_itoa_s")
            message(FATAL_ERROR "Windows symbols leaked into ${target}")
        endif()
    elseif(NOT text MATCHES "WriteFile")
        message(FATAL_ERROR "Windows implementation not selected for ${target}")
    endif()
    execute_process(COMMAND "${NLANG}" --target "${target}" -O3 -c
        -o "${WORK}/${target}.o" "${SOURCE}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${target} object: ${output}\n${error}")
    endif()
endforeach()
