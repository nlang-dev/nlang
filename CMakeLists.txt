# --==:: N Language. ::==--
# Module: N -> Build -> CMake

cmake_minimum_required(VERSION 3.25)

project(nlang VERSION 0.0.4.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# LLVM-C backend
#
# Preferred: a system LLVM development package, or LLVM-C.dll + LLVM-C.lib on
# Windows using the headers from third_party/llvm-c.
# Fallback: fetch and build LLVM from source with CMake (slow, one-time).
# ---------------------------------------------------------------------------
if(WIN32)
    set(NLANG_LLVM_DEFAULT_ROOT "C:/Program Files/LLVM")
else()
    set(NLANG_LLVM_DEFAULT_ROOT "")
endif()
set(NLANG_LLVM_ROOT "${NLANG_LLVM_DEFAULT_ROOT}" CACHE PATH "Root of the LLVM installation")
option(NLANG_FETCH_LLVM "Fetch and build LLVM when no local LLVM-C is found" ON)
set(NLANG_LLVM_GIT_TAG "llvmorg-18.1.8" CACHE STRING "LLVM release tag used by the fetch fallback")

find_path(NLANG_LLVM_C_INCLUDE_DIR
    NAMES llvm-c/Core.h
    PATHS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/llvm-c/include"
    NO_DEFAULT_PATH)

if(WIN32)
    find_library(NLANG_LLVM_C_IMPLIB
        NAMES LLVM-C
        PATHS "${NLANG_LLVM_ROOT}/lib"
        NO_DEFAULT_PATH)

    find_file(NLANG_LLVM_C_DLL
        NAMES LLVM-C.dll
        PATHS "${NLANG_LLVM_ROOT}/bin"
        NO_DEFAULT_PATH)
endif()

if(NOT (NLANG_LLVM_C_IMPLIB AND NLANG_LLVM_C_DLL))
    find_program(NLANG_LLVM_CONFIG_EXECUTABLE
        NAMES llvm-config llvm-config-23 llvm-config-22 llvm-config-21
              llvm-config-20 llvm-config-19 llvm-config-18
        HINTS "${NLANG_LLVM_ROOT}/bin")
    if(NLANG_LLVM_CONFIG_EXECUTABLE)
        execute_process(COMMAND "${NLANG_LLVM_CONFIG_EXECUTABLE}" --cmakedir
            OUTPUT_VARIABLE NLANG_LLVM_CMAKE_DIR
            OUTPUT_STRIP_TRAILING_WHITESPACE)
    endif()
    find_package(LLVM CONFIG QUIET HINTS
        "${NLANG_LLVM_ROOT}/lib/cmake/llvm" "${NLANG_LLVM_CMAKE_DIR}")
endif()

set(NLANG_LLVM_EXTRA_INCLUDE_DIRS "")
if(NLANG_LLVM_C_IMPLIB AND NLANG_LLVM_C_DLL AND NLANG_LLVM_C_INCLUDE_DIR)
    message(STATUS "Using LLVM-C from ${NLANG_LLVM_ROOT}")
    add_library(LLVM::LLVMC SHARED IMPORTED GLOBAL)
    set_target_properties(LLVM::LLVMC PROPERTIES
        IMPORTED_LOCATION "${NLANG_LLVM_C_DLL}"
        IMPORTED_IMPLIB "${NLANG_LLVM_C_IMPLIB}"
        INTERFACE_INCLUDE_DIRECTORIES "${NLANG_LLVM_C_INCLUDE_DIR}")
elseif(LLVM_FOUND)
    if(LLVM_PACKAGE_VERSION VERSION_LESS 18)
        message(FATAL_ERROR "LLVM 18 or newer is required (found ${LLVM_PACKAGE_VERSION})")
    endif()
    foreach(backend X86 AArch64)
        if(NOT backend IN_LIST LLVM_TARGETS_TO_BUILD)
            message(FATAL_ERROR "The installed LLVM must include the ${backend} backend")
        endif()
    endforeach()
    message(STATUS "Using LLVM ${LLVM_PACKAGE_VERSION} from ${LLVM_DIR}")
    add_library(LLVM::LLVMC INTERFACE IMPORTED GLOBAL)
    if(TARGET LLVM)
        set(NLANG_LLVM_COMPONENTS LLVM)
    else()
        llvm_map_components_to_libnames(NLANG_LLVM_COMPONENTS
            core support target passes
            x86codegen x86desc x86info
            aarch64codegen aarch64desc aarch64info)
    endif()
    set_target_properties(LLVM::LLVMC PROPERTIES
        INTERFACE_LINK_LIBRARIES "${NLANG_LLVM_COMPONENTS}"
        INTERFACE_INCLUDE_DIRECTORIES "${LLVM_INCLUDE_DIRS}")
elseif(NLANG_FETCH_LLVM)
    message(STATUS "No local LLVM-C found; fetching LLVM ${NLANG_LLVM_GIT_TAG} (this may take a while)")
    include(FetchContent)

    set(LLVM_ENABLE_PROJECTS "" CACHE STRING "" FORCE)
    set(LLVM_ENABLE_RUNTIMES "" CACHE STRING "" FORCE)
    set(LLVM_TARGETS_TO_BUILD "X86;AArch64" CACHE STRING "" FORCE)
    set(LLVM_INCLUDE_TESTS OFF CACHE BOOL "" FORCE)
    set(LLVM_INCLUDE_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(LLVM_INCLUDE_BENCHMARKS OFF CACHE BOOL "" FORCE)
    set(LLVM_INCLUDE_DOCS OFF CACHE BOOL "" FORCE)
    set(LLVM_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    set(LLVM_BUILD_UTILS OFF CACHE BOOL "" FORCE)
    set(LLVM_ENABLE_TERMINFO OFF CACHE BOOL "" FORCE)
    set(LLVM_ENABLE_ZLIB OFF CACHE BOOL "" FORCE)
    set(LLVM_ENABLE_ZSTD OFF CACHE BOOL "" FORCE)
    set(LLVM_ENABLE_LIBXML2 OFF CACHE BOOL "" FORCE)
    set(LLVM_ENABLE_BINDINGS OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(llvm_project
        GIT_REPOSITORY https://github.com/llvm/llvm-project.git
        GIT_TAG "${NLANG_LLVM_GIT_TAG}"
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR llvm)
    FetchContent_MakeAvailable(llvm_project)

    llvm_map_components_to_libnames(NLANG_LLVM_COMPONENTS
        core support target passes
        x86codegen x86desc x86info
        aarch64codegen aarch64desc aarch64info)
    add_library(LLVM::LLVMC INTERFACE IMPORTED GLOBAL)
    set_target_properties(LLVM::LLVMC PROPERTIES
        INTERFACE_LINK_LIBRARIES "${NLANG_LLVM_COMPONENTS}"
        INTERFACE_INCLUDE_DIRECTORIES
            "${llvm_project_SOURCE_DIR}/llvm/include;${llvm_project_BINARY_DIR}/include")
    set(NLANG_LLVM_EXTRA_INCLUDE_DIRS
        "${llvm_project_SOURCE_DIR}/llvm/include"
        "${llvm_project_BINARY_DIR}/include")
else()
    message(FATAL_ERROR
        "LLVM not found. Install LLVM development files or set NLANG_LLVM_ROOT/LLVM_DIR, or enable NLANG_FETCH_LLVM")
endif()

find_program(NLANG_CLANG_EXECUTABLE
    NAMES clang++ clang
    HINTS "${NLANG_LLVM_ROOT}/bin")

# ---------------------------------------------------------------------------
# Compiler core (no LLVM dependency)
# ---------------------------------------------------------------------------
add_library(nlang_core STATIC
    src/common/source.cpp
    src/common/diagnostics.cpp
    src/lexer/token.cpp
    src/lexer/lexer.cpp
    src/ast/ast.cpp
    src/parser/parser.cpp
    src/sema/sema.cpp
    src/loader/loader.cpp
    src/mir/mir.cpp)

target_include_directories(nlang_core PUBLIC include)

if(MSVC)
    target_compile_options(nlang_core PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(nlang_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# LLVM backend
# ---------------------------------------------------------------------------
add_library(nlang_forwardcheck STATIC src/sema/forward_check.cpp)
target_link_libraries(nlang_forwardcheck PUBLIC nlang_core)

add_library(nlang_llvm STATIC
    src/llvm/target.cpp
    src/llvm/verify.cpp
    src/llvm/passes.cpp)
target_include_directories(nlang_llvm PUBLIC include ${NLANG_LLVM_EXTRA_INCLUDE_DIRS})
target_link_libraries(nlang_llvm PUBLIC LLVM::LLVMC)

add_library(nlang_acec STATIC
    src/acec/acec.cpp
    src/acec/leaks.cpp)
target_link_libraries(nlang_acec PUBLIC nlang_core nlang_llvm)

add_library(nlang_postprocess STATIC src/postprocess/postprocess.cpp)
target_link_libraries(nlang_postprocess PUBLIC nlang_llvm)

add_library(nlang_backend STATIC
    src/codegen/codegen.cpp
    src/codegen/prepare.cpp)
target_link_libraries(nlang_backend PUBLIC nlang_core nlang_llvm)

add_library(nlang_pipeline STATIC src/pipeline/backend.cpp)
target_link_libraries(nlang_pipeline PUBLIC
    nlang_backend nlang_acec nlang_postprocess)

if(MSVC)
    target_compile_options(nlang_backend PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(nlang_backend PRIVATE -Wall -Wextra -Wpedantic)
endif()

foreach(component nlang_forwardcheck nlang_llvm nlang_acec nlang_postprocess nlang_pipeline)
    if(MSVC)
        target_compile_options(${component} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${component} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

# ---------------------------------------------------------------------------
# Compiler executable
# ---------------------------------------------------------------------------
add_executable(nlang
    src/main.cpp
    src/llvm/selftest.cpp)

target_link_libraries(nlang PRIVATE nlang_pipeline nlang_forwardcheck)
target_compile_definitions(nlang PRIVATE
    NLANG_VERSION_STRING="${PROJECT_VERSION}"
    NLANG_DEFAULT_CLANG="${NLANG_CLANG_EXECUTABLE}"
    NLANG_STDLIB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/stdlib")

if(MSVC)
    target_compile_options(nlang PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(nlang PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(NLANG_LLVM_C_DLL)
    # The backend loads LLVM-C.dll at run time, so keep it next to nlang.exe.
    add_custom_command(TARGET nlang POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${NLANG_LLVM_C_DLL}"
                "$<TARGET_FILE_DIR:nlang>/LLVM-C.dll"
        COMMENT "Copying LLVM-C.dll next to nlang")
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()

add_executable(nlang_lexer_tests tests/unit/lexer_test.cpp)
target_link_libraries(nlang_lexer_tests PRIVATE nlang_core)
if(MSVC)
    target_compile_options(nlang_lexer_tests PRIVATE /W4 /utf-8)
endif()

add_executable(nlang_parser_tests tests/unit/parser_test.cpp)
target_link_libraries(nlang_parser_tests PRIVATE nlang_core)
if(MSVC)
    target_compile_options(nlang_parser_tests PRIVATE /W4 /utf-8)
endif()

add_executable(nlang_sema_tests tests/unit/sema_test.cpp)
target_link_libraries(nlang_sema_tests PRIVATE nlang_core nlang_forwardcheck)
if(MSVC)
    target_compile_options(nlang_sema_tests PRIVATE /W4 /utf-8)
endif()

add_executable(nlang_codegen_tests tests/unit/codegen_test.cpp)
target_link_libraries(nlang_codegen_tests PRIVATE nlang_pipeline nlang_forwardcheck)
if(MSVC)
    target_compile_options(nlang_codegen_tests PRIVATE /W4 /utf-8)
endif()

add_executable(nlang_mir_tests tests/unit/mir_test.cpp)
target_link_libraries(nlang_mir_tests PRIVATE nlang_core)
if(MSVC)
    target_compile_options(nlang_mir_tests PRIVATE /W4 /utf-8)
endif()

add_test(NAME llvm_selftest COMMAND nlang --llvm-selftest)
add_test(NAME lexer COMMAND nlang_lexer_tests)
add_test(NAME parser COMMAND nlang_parser_tests)
add_test(NAME sema COMMAND nlang_sema_tests)
add_test(NAME codegen COMMAND nlang_codegen_tests)
add_test(NAME mir COMMAND nlang_mir_tests)

add_executable(nlang_acec_tests tests/unit/acec_test.cpp)
target_link_libraries(nlang_acec_tests PRIVATE nlang_acec)
add_test(NAME acec COMMAND nlang_acec_tests)

add_executable(nlang_pipeline_tests tests/unit/pipeline_test.cpp)
target_link_libraries(nlang_pipeline_tests PRIVATE nlang_pipeline)
add_test(NAME pipeline_boundaries COMMAND nlang_pipeline_tests)

add_executable(nlang_safety_probe tests/safety/probe.cpp)
target_link_libraries(nlang_safety_probe PRIVATE nlang_backend nlang_acec nlang_forwardcheck)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/safety/cases.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tests/safety/cases.json" NLANG_SAFETY_CASES)
string(JSON NLANG_SAFETY_CASE_COUNT LENGTH "${NLANG_SAFETY_CASES}")
math(EXPR NLANG_SAFETY_LAST_CASE "${NLANG_SAFETY_CASE_COUNT} - 1")
foreach(case_index RANGE ${NLANG_SAFETY_LAST_CASE})
    foreach(field id forward acec forward_code acec_code)
        string(JSON case_${field} GET "${NLANG_SAFETY_CASES}" ${case_index} ${field})
    endforeach()
    add_test(NAME safety_${case_id}
        COMMAND nlang_safety_probe
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/safety/${case_id}/case.n"
            "${case_forward}" "${case_acec}" "${case_forward_code}" "${case_acec_code}")
    set_tests_properties(safety_${case_id} PROPERTIES LABELS "safety" TIMEOUT 60)
endforeach()


add_test(NAME safety_cli_matrix
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DCASES=${CMAKE_CURRENT_SOURCE_DIR}/tests/safety/cases.json
        -DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/tests/safety
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/safety_cli
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_safety_matrix.cmake)
set_tests_properties(safety_cli_matrix PROPERTIES LABELS "safety" TIMEOUT 180)

add_test(NAME check_hello
    COMMAND nlang --check "${CMAKE_CURRENT_SOURCE_DIR}/examples/hello.n")
add_test(NAME check_save_arg
    COMMAND nlang --check "${CMAKE_CURRENT_SOURCE_DIR}/examples/save_arg.n")
add_test(NAME check_err_margs
    COMMAND nlang --check "${CMAKE_CURRENT_SOURCE_DIR}/examples/err_margs.n")
set_tests_properties(check_err_margs PROPERTIES WILL_FAIL TRUE)

add_test(NAME check_stray_visibility
    COMMAND nlang --check "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/invalid_stray_visibility.n")
set_tests_properties(check_stray_visibility PROPERTIES WILL_FAIL TRUE)

add_test(NAME e2e_return42
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/return42.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_return42.exe
        -DEXPECTED=42
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_hello
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/hello.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_hello.exe
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_hello.cmake)

add_test(NAME e2e_array
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/array.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_array.exe
        -DEXPECTED=16
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

if(WIN32)
    set(NLANG_EXTERN_TEST_SOURCE tests/e2e/extern_library.n)
else()
    set(NLANG_EXTERN_TEST_SOURCE tests/e2e/extern_library_posix.n)
endif()
add_test(NAME e2e_extern_library
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${NLANG_EXTERN_TEST_SOURCE}
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_extern_library.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_def
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/def.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_def.exe
        -DEXPECTED=42
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_def_replace_all
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/def_replace_all.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_def_replace_all.exe
        -DEXPECTED=42
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_preset
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/preset.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_preset.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_del
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/del.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_del.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_use
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/use.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_use.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_examples_hello
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/hello.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/examples_hello.exe
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_hello.cmake)

add_test(NAME e2e_del_replace_all
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/del_replace_all.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_del_replace_all.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_add_replace_all
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/add_replace_all.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_add_replace_all.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_del_inserted_file
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/del_inserted_file.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_del_inserted_file.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_core
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/core.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_core.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_stdlib_math
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/stdlib_math.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_stdlib_math.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_stdlib_bits
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/stdlib_bits.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_stdlib_bits.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_stdlib_hmath
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/stdlib_hmath.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_stdlib_hmath.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_stdlib_str
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/stdlib_str.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_stdlib_str.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_namespace_basic
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/namespace_basic.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_namespace_basic.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_nested_ns_add_mixed_dot
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/nested_ns_add_main.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_nested_ns_add_mixed_dot.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_nested_namespace_calls
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/nested_namespace_calls.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_nested_namespace_calls.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_member_method_on_field
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/member_method_on_field.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_member_method_on_field.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_nested_member_access
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/nested_member_access.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_nested_member_access.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_local_const_cross_fn_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/local_const_cross_fn_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_local_const_cross_fn_wip.exe
        -DEXPECTED=1
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_overload_basic
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/overload_basic.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_overload_basic.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_member_basic
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/member_basic.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_member_basic.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_object_field
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/object_field.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_object_field.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_method_basic
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/method_basic.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_method_basic.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_method_void
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/method_void.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_method_void.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_default_args
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/default_args.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_default_args.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_default_method
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/default_method.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_default_method.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_default_args3
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/default_args3.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_default_args3.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_default_simple_expr
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/default_simple_expr.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_default_simple_expr.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_ctor_init
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/ctor_init.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_ctor_init.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_auto_init
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/auto_init.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_auto_init.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_instance_type
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/instance_type.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_instance_type.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_for_range_as
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/for_range_as.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_for_range_as.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_for_range_desc
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/for_range_desc.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_for_range_desc.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_for_c
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/for_c.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_for_c.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_array_len_loop
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/array_len_loop.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_array_len_loop.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_implicit_this_field
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/implicit_this_field.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_implicit_this_field.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_field_assign_compound
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/field_assign_compound.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_field_assign_compound.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_usize_basic
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/usize_basic.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_usize_basic.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_isize_basic
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/isize_basic.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_isize_basic.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_ecode_basic
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/ecode_basic.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_ecode_basic.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_void_return
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/void_return.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_void_return.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_len_array
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/len_array.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_len_array.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_kill_noop
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/kill_noop.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_kill_noop.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_return_void_implicit
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/return_void_implicit.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_return_void_implicit.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_empty_brackets_null
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/empty_brackets_null.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_empty_brackets_null.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_null_ptr
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/null_ptr.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_null_ptr.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_pointer_cmp_null
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/pointer_cmp_null.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_pointer_cmp_null.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_len_string_strlen
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/len_string_strlen.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_len_string_strlen.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_sizeof_basic
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/sizeof_basic.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_sizeof_basic.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_cast_arrow
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cast_arrow.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_cast_arrow.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_kill_free_ptr
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/kill_free_ptr.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_kill_free_ptr.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_named_return
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/named_return.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_named_return.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_named_return_fallthrough
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/named_return_fallthrough.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_named_return_fallthrough.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_named_return_implicit
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/named_return_implicit.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_named_return_implicit.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_named_return_uobj_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/named_return_uobj_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_named_return_uobj_wip.exe
        -DEXPECTED=5
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_uobj_method_call_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/uobj_method_call_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_uobj_method_call_wip.exe
        -DEXPECTED=1
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_ctor_args_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/ctor_args_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_ctor_args_wip.exe
        -DEXPECTED=7
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_uobj_error_propagation_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/uobj_error_propagation_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_uobj_error_propagation_wip.exe
        -DEXPECTED=2
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_range_for_exclusive_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/range_for_exclusive_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_range_for_exclusive_wip.exe
        -DEXPECTED=10
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_range_for_desc_inclusive_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/range_for_desc_inclusive_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_range_for_desc_inclusive_wip.exe
        -DEXPECTED=6
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_char_literal_empty_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/char_literal_empty_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_char_literal_empty_wip.exe
        -DEXPECTED=32
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_string_concat_int_cast_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/string_concat_int_cast_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_string_concat_int_cast_wip.exe
        -DEXPECTED=15
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_char_repeat_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/char_repeat_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_char_repeat_wip.exe
        -DEXPECTED=5
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_struct_array_initlist_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/struct_array_initlist_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_struct_array_initlist_wip.exe
        -DEXPECTED=79
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_later_body_index_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/later_body_index_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_later_body_index_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_address_of_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/address_of_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_address_of_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_pointer_tilde_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/pointer_tilde_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_pointer_tilde_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_dynamic_array_index_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/dynamic_array_index_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_dynamic_array_index_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_void_empty_body
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/void_empty_body.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_void_empty_body.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_contract_default
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/contract_default.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_contract_default.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)


add_test(NAME e2e_decl_decorator_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/decl_decorator_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_decl_decorator_wip.exe
        -DEXPECTED=42
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_contract_static
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/contract_static.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_contract_static.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_nlib_del
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/nlib_del.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_nlib_del.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)


add_test(NAME e2e_command_decorator_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/command_decorator_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_command_decorator_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_scoped_def_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/scoped_def_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_scoped_def_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_later_body_struct_copy_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/later_body_struct_copy_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_later_body_struct_copy_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_namespace_struct_type
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/namespace_struct_type.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_namespace_struct_type.exe
        -DEXPECTED=42
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_nlib_preload
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/nlib_preload.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_nlib_preload.exe
        -DEXPECTED=32
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

if(WIN32 AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$"
   AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "ARM64")
add_test(NAME e2e_postprocess_minimal_link
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/empty_program.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_postprocess_minimal_link.exe
        -DEXPECTED=0
        -DMAXSIZE=1024
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_size.cmake)
endif()

add_test(NAME e2e_safe_cast_fallback_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/safe_cast_fallback_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_safe_cast_fallback_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_safe_cast_custom_fallback_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/safe_cast_custom_fallback_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_safe_cast_custom_fallback_wip.exe
        -DEXPECTED=42
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_console_size_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/console_size_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_console_size_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_class_buffer_put_get_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/class_buffer_put_get_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_class_buffer_put_get_wip.exe
        -DEXPECTED=35
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_named_return_style
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/named_return_style.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_named_return_style.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_pointer_arith
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/pointer_arith.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_pointer_arith.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_pointer_add_expr
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/pointer_add_expr.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_pointer_add_expr.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_bracket_scalar_type
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/bracket_scalar_type.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_bracket_scalar_type.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_mem_allocated_alias
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/mem_allocated_alias.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_mem_allocated_alias.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_int_literal_to_usize
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/int_literal_to_usize.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_int_literal_to_usize.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_pointer_index_generic
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/pointer_index_generic.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_pointer_index_generic.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_err_builtin_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/err_builtin_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_err_builtin_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_oper_init_autocall
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/oper_init_autocall.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_oper_init_autocall.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_instance_type_init
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/instance_type_init.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_instance_type_init.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_save_param_syntax_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/save_param_syntax_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_save_param_syntax_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_save_param_persist_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/save_param_persist_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_save_param_persist_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_oper_binary_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/oper_binary_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_oper_binary_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_oper_index_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/oper_index_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_oper_index_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_range_for_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/range_for_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_range_for_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_field_postfix_inc_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/field_postfix_inc_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_field_postfix_inc_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_member_postfix_inc_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/member_postfix_inc_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_member_postfix_inc_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_fat_arrow_member_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/fat_arrow_member_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_fat_arrow_member_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_preset_replace_all
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/preset_replace_all.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_preset_replace_all.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_use_replace_all
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/use_replace_all.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_use_replace_all.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME lex_hello
    COMMAND nlang --dump-tokens "${CMAKE_CURRENT_SOURCE_DIR}/examples/hello.n")
set_tests_properties(lex_hello PROPERTIES
    PASS_REGULAR_EXPRESSION "\tdot[ \t]+dot")

add_test(NAME ast_hello
    COMMAND nlang --dump-ast "${CMAKE_CURRENT_SOURCE_DIR}/examples/hello.n")
set_tests_properties(ast_hello PROPERTIES
    PASS_REGULAR_EXPRESSION "Decl Function main")

foreach(example save_arg err_margs us_class custom_operator snake)
    add_test(NAME "ast_${example}"
        COMMAND nlang --dump-ast "${CMAKE_CURRENT_SOURCE_DIR}/examples/${example}.n")
endforeach()

add_test(NAME version COMMAND nlang --version)
set_tests_properties(version PROPERTIES
    PASS_REGULAR_EXPRESSION "nlang ${PROJECT_VERSION}")

add_test(NAME e2e_target_platforms
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/hello.n
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/target_platforms
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_targets.cmake)

add_test(NAME e2e_driver
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/return42.n
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/driver
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_driver.cmake)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME e2e_linux_runtime
        COMMAND ${CMAKE_COMMAND}
            -DNLANG=$<TARGET_FILE:nlang>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/linux_runtime.n
            -DEXE=${CMAKE_CURRENT_BINARY_DIR}/linux_runtime
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_linux.cmake)
endif()

add_test(NAME e2e_optimizer_safety
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/optimizer_safety.n
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/optimizer_safety
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_optimizer.cmake)

add_test(NAME e2e_concurrent_compilation
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/return42.n
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/concurrent_compilation
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_concurrent.cmake)

add_test(NAME e2e_safety_warnings
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/safety_warnings.n
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/safety_warnings
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_warnings.cmake)

add_test(NAME e2e_acec_leaks
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/acec_leaks
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_leaks.cmake)
set_tests_properties(e2e_acec_leaks PROPERTIES LABELS "safety" TIMEOUT 180)
