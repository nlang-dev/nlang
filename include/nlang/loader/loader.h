// --==:: N Language. ::==--
// Module: N -> Compiler -> Core -> Loader

#pragma once

#include "nlang/ast/ast.h"
#include "nlang/common/diagnostics.h"
#include "nlang/common/source.h"

#include <filesystem>
#include <string>
#include <vector>

namespace nlang {

struct LoaderOptions {
    // Directories searched for @add("...") in addition to the directory of
    // the including file.
    std::vector<std::filesystem::path> searchDirs;

    // Every *.n file directly inside these directories is loaded up front,
    // before the user module (nlib always comes first).
    std::vector<std::filesystem::path> preloadDirs;
#ifdef _WIN32
    std::string targetPlatform = "windows";
#else
    std::string targetPlatform = "linux";
#endif
};

// Converts a UTF-8 string (as stored in N sources and CMake definitions) to a
// filesystem path. On Windows the narrow path constructor uses the ANSI code
// page, which fails for non-ASCII project directories.
std::filesystem::path utf8Path(const std::string& text);

// Resolves @add compiler calls by parsing the referenced N files and merging
// their declarations into `module`.
//
// Namespaces are flattened: functions declared inside `namespace io { ... }`
// are renamed to `io::name`, which is the form the parser produces for
// `io::name(...)` call paths. External declarations are kept under their
// original symbol name so they link against the C runtime.
bool loadIncludes(Module& module, const std::filesystem::path& sourceDir,
                  SourceManager& sources, Diagnostics& diagnostics,
                  const LoaderOptions& options);

} // namespace nlang
