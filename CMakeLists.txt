cmake_minimum_required(VERSION 3.25)

project(nlang VERSION 0.0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# LLVM-C backend
#
# Preferred: a binary LLVM installation (LLVM-C.dll + LLVM-C.lib); the llvm-c
# headers come from third_party/llvm-c, so a development install is not needed.
# Fallback: fetch and build LLVM from source with CMake (slow, one-time).
# ---------------------------------------------------------------------------
set(NLANG_LLVM_ROOT "C:/Program Files/LLVM" CACHE PATH "Root of the LLVM installation")
option(NLANG_FETCH_LLVM "Fetch and build LLVM when no local LLVM-C is found" ON)
set(NLANG_LLVM_GIT_TAG "llvmorg-18.1.8" CACHE STRING "LLVM release tag used by the fetch fallback")

find_path(NLANG_LLVM_C_INCLUDE_DIR
    NAMES llvm-c/Core.h
    PATHS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/llvm-c/include"
    NO_DEFAULT_PATH)

find_library(NLANG_LLVM_C_IMPLIB
    NAMES LLVM-C
    PATHS "${NLANG_LLVM_ROOT}/lib"
    NO_DEFAULT_PATH)

find_file(NLANG_LLVM_C_DLL
    NAMES LLVM-C.dll
    PATHS "${NLANG_LLVM_ROOT}/bin"
    NO_DEFAULT_PATH)

set(NLANG_LLVM_EXTRA_INCLUDE_DIRS "")
if(NLANG_LLVM_C_IMPLIB AND NLANG_LLVM_C_DLL AND NLANG_LLVM_C_INCLUDE_DIR)
    message(STATUS "Using LLVM-C from ${NLANG_LLVM_ROOT}")
    add_library(LLVM::LLVMC SHARED IMPORTED GLOBAL)
    set_target_properties(LLVM::LLVMC PROPERTIES
        IMPORTED_LOCATION "${NLANG_LLVM_C_DLL}"
        IMPORTED_IMPLIB "${NLANG_LLVM_C_IMPLIB}"
        INTERFACE_INCLUDE_DIRECTORIES "${NLANG_LLVM_C_INCLUDE_DIR}")
elseif(NLANG_FETCH_LLVM)
    message(STATUS "No local LLVM-C found; fetching LLVM ${NLANG_LLVM_GIT_TAG} (this may take a while)")
    include(FetchContent)

    set(LLVM_ENABLE_PROJECTS "" CACHE STRING "" FORCE)
    set(LLVM_ENABLE_RUNTIMES "" CACHE STRING "" FORCE)
    set(LLVM_TARGETS_TO_BUILD "X86" CACHE STRING "" FORCE)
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
        core support target x86codegen x86desc x86info x86asmparser)
    add_library(LLVM::LLVMC INTERFACE IMPORTED GLOBAL)
    set_target_properties(LLVM::LLVMC PROPERTIES
        INTERFACE_LINK_LIBRARIES "${NLANG_LLVM_COMPONENTS}")
    set(NLANG_LLVM_EXTRA_INCLUDE_DIRS
        "${llvm_project_SOURCE_DIR}/llvm/include"
        "${llvm_project_BINARY_DIR}/llvm/include")
else()
    message(FATAL_ERROR
        "LLVM-C not found under NLANG_LLVM_ROOT (${NLANG_LLVM_ROOT}) and NLANG_FETCH_LLVM is OFF")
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
add_library(nlang_backend STATIC
    src/codegen/codegen.cpp)

target_link_libraries(nlang_backend PUBLIC nlang_core PRIVATE LLVM::LLVMC)
target_include_directories(nlang_backend PRIVATE ${NLANG_LLVM_EXTRA_INCLUDE_DIRS})

if(MSVC)
    target_compile_options(nlang_backend PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(nlang_backend PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Compiler executable
# ---------------------------------------------------------------------------
add_executable(nlang
    src/main.cpp
    src/llvm/selftest.cpp)

target_link_libraries(nlang PRIVATE nlang_backend nlang_core LLVM::LLVMC)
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
target_link_libraries(nlang_sema_tests PRIVATE nlang_core)
if(MSVC)
    target_compile_options(nlang_sema_tests PRIVATE /W4 /utf-8)
endif()

add_executable(nlang_codegen_tests tests/unit/codegen_test.cpp)
target_link_libraries(nlang_codegen_tests PRIVATE nlang_backend nlang_core LLVM::LLVMC)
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

add_test(NAME e2e_extern_library
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/extern_library.n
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

add_test(NAME e2e_cast_decorator_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cast_decorator_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_cast_decorator_wip.exe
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

add_test(NAME e2e_std_decorator_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/std_decorator_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_std_decorator_wip.exe
        -DEXPECTED=0
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_exit.cmake)

add_test(NAME e2e_command_decorator_wip
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/command_decorator_wip.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_command_decorator_wip.exe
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

add_test(NAME e2e_postprocess_minimal_link
    COMMAND ${CMAKE_COMMAND}
        -DNLANG=$<TARGET_FILE:nlang>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/empty_program.n
        -DEXE=${CMAKE_CURRENT_BINARY_DIR}/e2e_postprocess_minimal_link.exe
        -DEXPECTED=0
        -DMAXSIZE=1024
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/check_size.cmake)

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
