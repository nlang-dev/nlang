#!/usr/bin/env bash
# --==:: N Language. ::==--
# Module: N -> Build -> Linux

set -euo pipefail

config=debug
run_tests=false
for argument in "$@"; do
    case "$argument" in
        debug|release) config="$argument" ;;
        --test) run_tests=true ;;
        *) printf 'Usage: bash build.sh [debug|release] [--test]\n' >&2; exit 2 ;;
    esac
done

cd "$(dirname "${BASH_SOURCE[0]}")"
preset="linux-$config"
cmake_args=(--preset "$preset")
if [[ -n "${NLANG_LLVM_ROOT:-}" ]]; then
    cmake_args+=("-DNLANG_LLVM_ROOT=$NLANG_LLVM_ROOT")
fi
cmake "${cmake_args[@]}"
cmake --build --preset "$preset" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
if "$run_tests"; then
    ctest --preset "$preset"
fi
