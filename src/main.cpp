// --==:: N Language. ::==--
// Module: N -> Compiler -> Driver

#include "nlang/ast/ast.h"
#include "nlang/codegen/codegen.h"
#include "nlang/common/diagnostics.h"
#include "nlang/common/source.h"
#include "nlang/lexer/lexer.h"
#include "nlang/llvm/selftest.h"
#include "nlang/llvm/target.h"
#include "nlang/loader/loader.h"
#include "nlang/mir/mir.h"
#include "nlang/parser/parser.h"
#include "nlang/pipeline/backend.h"
#include "nlang/sema/forward_check.h"
#include "nlang/sema/sema.h"
#include "nlang/version.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <exception>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/wait.h>
#endif

namespace {

class TemporaryDirectory {
public:
    TemporaryDirectory() = default;
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

    ~TemporaryDirectory() {
        if (!path_.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(path_, ignored);
        }
    }

    bool create(std::string& error) {
        std::error_code status;
        const auto root = std::filesystem::temp_directory_path(status);
        if (status) { error = status.message(); return false; }
        try {
            std::random_device random;
            for (unsigned attempt = 0; attempt < 128; ++attempt) {
                const auto candidate = root / ("nlang_" + std::to_string(random()) + "_" +
                    std::to_string(random()) + "_" + std::to_string(random()));
                if (std::filesystem::create_directory(candidate, status)) {
                    path_ = candidate;
                    std::filesystem::permissions(path_, std::filesystem::perms::owner_all,
                        std::filesystem::perm_options::replace, status);
                    if (status) { error = status.message(); return false; }
                    return true;
                }
                if (status && status != std::errc::file_exists) { error = status.message(); return false; }
                status.clear();
            }
        } catch (const std::exception& exception) {
            error = exception.what();
            return false;
        }
        error = "unable to create an exclusive temporary directory";
        return false;
    }

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

struct CliOptions {
    bool dumpTokens = false;
    bool dumpAst = false;
    bool check = false;
    bool run = false;
    bool emitLLVM = false;
    bool emitObj = false;
    bool verbose = false;
    bool debugInfo = false;
    bool postprocess = true;
    bool acec = false;
    int optLevel = 0;
    std::string input;
    std::string output;
    std::string cc;
    std::string target = nlang::defaultTargetTriple();
    std::string stdlibDir;
    std::vector<std::string> includeDirs;
    std::vector<std::string> linkDirs;
    std::vector<std::string> linkLibs;
    std::vector<std::string> linkArgs;
    std::vector<std::string> defines;
};

void printBanner() {
    std::printf("N Language Compiler - %s. (Windows/Linux, x86-64/AArch64)\n",
                nlang::kPrototypeTag);
    std::printf("--++==::+-\n");
}

void printHelp() {
    printBanner();
    std::printf("\n");
    std::printf("Usage: nlang [options] [file.n]\n");
    std::printf("\n");
    std::printf("Options:\n");
    std::printf("  -o <file>          Output executable/object/IR path.\n");
    std::printf("  -O<0..4>           Optimization level (accepted; WIP).\n");
    std::printf("  -c, --emit-obj     Emit object file and skip linking.\n");
    std::printf("  --emit-llvm        Emit LLVM IR instead of an executable.\n");
    std::printf("  -I <dir>           Add @add/include search directory.\n");
    std::printf("  --include-dir <d>  Same as -I.\n");
    std::printf("  --stdlib-dir <d>   Override stdlib directory.\n");
    std::printf("  -L <dir>           Add linker library search directory.\n");
    std::printf("  --link-dir <d>     Same as -L.\n");
    std::printf("  -l <name>          Link library (passes -l<name>).\n");
    std::printf("  --link-lib <name>  Same as -l.\n");
    std::printf("  -Wl,<arg>          Pass raw argument to linker/clang.\n");
    std::printf("  --link-arg <arg>   Pass raw argument to linker/clang.\n");
    std::printf("  --cc <path>        C/C++ linker driver (default: clang++).\n");
    std::printf("  --target <triple>  LLVM target triple (default: %s).\n",
                nlang::defaultTargetTriple().c_str());
    std::printf("  -DNAME[=VALUE]     Define compiler macro (@def-style, WIP).\n");
    std::printf("  -g                 Pass debug info flag to linker/clang.\n");
    std::printf("  -v, --verbose      Print tool commands.\n");
    std::printf("  --dump-tokens      Print the token stream and exit.\n");
    std::printf("  --dump-ast         Print the parsed AST and exit.\n");
    std::printf("  --check            Parse and type-check without codegen.\n");
    std::printf("  --acec             Check LLVM memory and thread-synchronization patterns.\n");
    std::printf("  --run              Run the produced executable.\n");
    std::printf("  --postprocess      Trim the link to what the program uses (default).\n");
    std::printf("  --no-postprocess   Disable the minimal-link post-processing.\n");
    std::printf("  --llvm-selftest    Check the bundled LLVM-C backend.\n");
    std::printf("  --version          Print the compiler version.\n");
    std::printf("  --help             Show this help.\n");
    std::printf("\n");
    std::printf("The front end is under construction; see docs/ROADMAP.md.\n");
}

bool isOption(const char* arg, const char* name) {
    return std::strcmp(arg, name) == 0;
}

bool startsWith(const char* arg, const char* prefix) {
    return std::strncmp(arg, prefix, std::strlen(prefix)) == 0;
}

std::string quote(const std::string& text) {
#ifdef _WIN32
    return "\"" + text + "\"";
#else
    std::string result = "'";
    for (char character : text) {
        result += character == '\'' ? "'\\''" : std::string(1, character);
    }
    return result + "'";
#endif
}

int executeCommand(const std::string& command) {
    const int result = std::system(command.c_str());
#ifdef _WIN32
    return result;
#else
    if (result == -1) return -1;
    if (WIFEXITED(result)) return WEXITSTATUS(result);
    if (WIFSIGNALED(result)) return 128 + WTERMSIG(result);
    return 1;
#endif
}

std::string defaultStdlibDir() {
    std::error_code status;
    std::filesystem::path executable;
#ifdef _WIN32
    std::wstring filename(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, filename.data(),
                                           static_cast<DWORD>(filename.size()));
    if (length > 0 && length < filename.size()) {
        filename.resize(length);
        executable = filename;
    }
#else
    executable = std::filesystem::read_symlink("/proc/self/exe", status);
#endif
    if (!executable.empty()) {
        const auto bundled = executable.parent_path() / "stdlib";
        if (std::filesystem::is_directory(bundled, status)) {
            const auto encoded = bundled.u8string();
            return std::string(encoded.begin(), encoded.end());
        }
    }
    std::string dir = NLANG_STDLIB_DIR;
    if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') {
        dir = dir.substr(1, dir.size() - 2);
    }
    return dir;
}

nlang::LoaderOptions makeLoaderOptions(const CliOptions& cli) {
    nlang::LoaderOptions options;
    for (const std::string& dir : cli.includeDirs) {
        options.searchDirs.emplace_back(nlang::utf8Path(dir));
    }
    const std::filesystem::path stdlib =
        nlang::utf8Path(cli.stdlibDir.empty() ? defaultStdlibDir() : cli.stdlibDir);
    options.searchDirs.emplace_back(stdlib);
    options.targetPlatform = nlang::isLinuxTarget(cli.target) ? "linux" : "windows";
    // nlib (stdlib/n) is always compiled in before the user module.
    options.preloadDirs.emplace_back(stdlib / "n");
    return options;
}

std::filesystem::path sourceDirectory(const std::string& input) {
    std::filesystem::path dir = std::filesystem::path(input).parent_path();
    if (dir.empty()) {
        dir = std::filesystem::current_path();
    }
    return dir;
}

int compileFile(const std::string& input, const CliOptions& cli) {
    if (cli.run && !nlang::isHostTarget(cli.target)) {
        std::fprintf(stderr, "Error: --run requires a native target (requested %s)\n",
                     cli.target.c_str());
        return 2;
    }
    const bool windowsTarget = nlang::isWindowsTarget(cli.target);
    const std::string objectExtension = windowsTarget ? ".obj" : ".o";
    nlang::SourceManager sources;
    nlang::Diagnostics diagnostics;

    std::string error;
    const auto id = sources.loadFile(input, error);
    if (!id) {
        std::fprintf(stderr, "Error [6:01:01]: %s\n", error.c_str());
        return 2;
    }

    nlang::Lexer lexer(sources, *id, diagnostics);
    nlang::Parser parser(sources, *id, lexer.tokenize(), diagnostics);
    nlang::Module module = parser.parseModule();
    if (diagnostics.hasErrors()) {
        diagnostics.printAll(stderr, sources);
        return 1;
    }

    nlang::LoaderOptions loaderOptions = makeLoaderOptions(cli);
    std::filesystem::path sourceDir = sourceDirectory(input);
    nlang::loadIncludes(module, sourceDir, sources, diagnostics, loaderOptions);
    if (diagnostics.hasErrors()) {
        diagnostics.printAll(stderr, sources);
        return 1;
    }

    nlang::Analyzer analyzer(module, sources, *id, diagnostics);
    if (!analyzer.analyze() || diagnostics.hasErrors()) {
        diagnostics.printAll(stderr, sources);
        return 1;
    }

    nlang::runForwardChecks(module, analyzer.model(), diagnostics);
    if (diagnostics.hasErrors()) {
        diagnostics.printAll(stderr, sources);
        return 1;
    }

    nlang::optimizeModule(module);

    nlang::Codegen codegen(module, analyzer.model(), sources, *id, diagnostics);
    codegen.setOptimizationLevel(cli.optLevel);
    codegen.setTargetTriple(cli.target);
    if (!codegen.generate() || diagnostics.hasErrors()) {
        diagnostics.printAll(stderr, sources);
        return 1;
    }

    const nlang::BackendPipelineOptions pipelineOptions{cli.optLevel, cli.acec};
    if (!nlang::runBackendPipeline(codegen.module(), codegen.targetMachine(),
                                   pipelineOptions, diagnostics, error)) {
        diagnostics.printAll(stderr, sources);
        std::fprintf(stderr, "Error [6:02:01]: %s\n", error.c_str());
        return 1;
    }

    bool hasMain = false;
    for (const auto& d : module.decls) {
        if (d && d->name == "main") { hasMain = true; break; }
    }
    bool emitObjFinal = cli.emitObj;
    if (!cli.emitObj && !cli.emitLLVM && !hasMain) {
        emitObjFinal = true;
        std::fprintf(stderr, "Warning [6:02:04]: no 'main' found, emitting object file instead of executable\n");
    }

    std::filesystem::path output;
    if (!cli.output.empty()) {
        output = cli.output;
    } else {
        output = std::filesystem::path(input);
        output.replace_extension(cli.emitLLVM ? ".ll" :
            (emitObjFinal ? objectExtension : (windowsTarget ? ".exe" : "")));
    }

    if (cli.emitLLVM) {
        if (!codegen.emitIR(output.string(), error)) {
            diagnostics.printAll(stderr, sources);
            std::fprintf(stderr, "Error [6:02:01]: %s\n", error.c_str());
            return 1;
        }
        diagnostics.printAll(stderr, sources);
        std::printf("Wrote LLVM IR: %s\n", output.string().c_str());
        return 0;
    }

    if (emitObjFinal) {
        if (!codegen.emitObject(output.string(), error)) {
            diagnostics.printAll(stderr, sources);
            std::fprintf(stderr, "Error [6:02:02]: %s\n", error.c_str());
            return 1;
        }
        diagnostics.printAll(stderr, sources);
        std::printf("Wrote object: %s\n", output.string().c_str());
        return 0;
    }

    std::error_code ec;
    TemporaryDirectory temporary;
    if (!temporary.create(error)) {
        diagnostics.printAll(stderr, sources);
        std::fprintf(stderr, "Error [6:02:05]: %s\n", error.c_str());
        return 1;
    }
    const auto& tempDir = temporary.path();
    const auto objPath = tempDir / ("module" + objectExtension);

    if (!codegen.emitObject(objPath.string(), error)) {
        diagnostics.printAll(stderr, sources);
        std::fprintf(stderr, "Error [6:02:02]: %s\n", error.c_str());
        return 1;
    }

    diagnostics.printAll(stderr, sources);

    std::string clang = cli.cc.empty() ? std::string(NLANG_DEFAULT_CLANG) : cli.cc;
    if (clang.size() >= 2 && clang.front() == '"' && clang.back() == '"') {
        clang = clang.substr(1, clang.size() - 2);
    }
    if (clang.empty() || clang.find("NOTFOUND") != std::string::npos) {
        clang = "clang++";
    }

    std::string common;
#ifdef _WIN32
    common = "call ";
#endif
    common += quote(clang) + " --target=" + quote(cli.target) + " " +
                         quote(objPath.string()) + " -o " + quote(output.string());
    if (cli.debugInfo) common += " -g";
    for (const std::string& dir : cli.linkDirs) {
        common += " -L" + quote(dir);
    }
    for (const std::string& lib : codegen.externLibraries()) {
        common += " -l" + quote(lib);
    }
    for (const std::string& lib : cli.linkLibs) {
        common += " -l" + quote(lib);
    }
    if (nlang::isLinuxTarget(cli.target)) common += " -lm";
    for (const std::string& arg : cli.linkArgs) {
        common += " " + arg;
    }

    int linkResult = -1;
    // When the program only needs the Win32 API, skip the CRT
    // startup and link just kernel32 with a packed PE layout (hundreds of
    // bytes instead of ~100 KB). If any CRT symbol is referenced the probe
    // link fails and we fall back below.
    // Third-party DLLs may rely on the CRT being initialized by the executable
    // startup, so only programs that stay on Win32 libs are probe-linked.
    bool thirdPartyLib = !cli.linkLibs.empty();
    for (const std::string& lib : codegen.externLibraries()) {
        if (lib != "kernel32" && lib != "user32") {
            thirdPartyLib = true;
        }
    }
    if (cli.postprocess && !thirdPartyLib && windowsTarget &&
        cli.target.starts_with("x86_64-") &&
        cli.target.find("-msvc") != std::string::npos) {
        const std::filesystem::path stubPath = tempDir / "nlang_dos_stub.bin";
        if (!std::filesystem::exists(stubPath, ec)) {
            unsigned char bytes[64] = {};
            bytes[0] = 'M';
            bytes[1] = 'Z';
            bytes[0x3C] = 0x40; // e_lfanew: PE header right after the stub
            std::ofstream stub(stubPath, std::ios::binary);
            stub.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
        }
        std::string probe = common +
            " -Wl,/ENTRY:main -Wl,/NODEFAULTLIB"
            " -Wl,/OPT:REF -Wl,/OPT:ICF"
            " -Wl,/MERGE:.rdata=.text -Wl,/MERGE:.pdata=.text"
            " " + quote("-Wl,/STUB:" + stubPath.string());
        // Sub-page alignment only for a bare `main`: it is what gets an empty
        // program below 1 KB, but it is not safe once data relocations exist.
        if (codegen.isTrivialImage()) {
            probe += " -Wl,/ALIGN:4 -Wl,/FILEALIGN:4 -Wl,/FIXED";
        }
        probe += " -lkernel32";
#ifdef _WIN32
        probe += " >nul 2>&1";
#else
        probe += " >/dev/null 2>&1";
#endif
        if (cli.verbose) {
            std::fprintf(stderr, "[nlang] link probe: %s\n", probe.c_str());
        }
        linkResult = executeCommand(probe);
    }
    if (linkResult != 0) {
        const std::string command = common;
        if (cli.verbose) {
            std::fprintf(stderr, "[nlang] link: %s\n", command.c_str());
        }
        linkResult = executeCommand(command);
    }

    if (linkResult != 0) {
        std::fprintf(stderr,
                     "Error [6:02:03]: linking failed (exit code %d)\n",
                     linkResult);
        return 1;
    }

    std::printf("Built: %s\n", output.string().c_str());

    if (cli.run) {
        const std::string runCommand = quote(std::filesystem::absolute(output).string());
        if (cli.verbose) std::fprintf(stderr, "[nlang] run: %s\n", runCommand.c_str());
        const int runResult = executeCommand(runCommand);
        if (runResult == -1) {
            std::fprintf(stderr, "Error [6:02:04]: cannot run the executable\n");
            return 1;
        }
        return runResult;
    }

    return 0;
}

int checkFile(const std::string& input, const CliOptions& cli) {
    nlang::SourceManager sources;
    nlang::Diagnostics diagnostics;

    std::string error;
    const auto id = sources.loadFile(input, error);
    if (!id) {
        std::fprintf(stderr, "Error [6:01:01]: %s\n", error.c_str());
        return 2;
    }

    nlang::Lexer lexer(sources, *id, diagnostics);
    nlang::Parser parser(sources, *id, lexer.tokenize(), diagnostics);
    nlang::Module module = parser.parseModule();

    if (diagnostics.hasErrors()) {
        diagnostics.printAll(stderr, sources);
        return 1;
    }

    nlang::LoaderOptions loaderOptions = makeLoaderOptions(cli);
    std::filesystem::path sourceDir = sourceDirectory(input);
    nlang::loadIncludes(module, sourceDir, sources, diagnostics, loaderOptions);
    if (diagnostics.hasErrors()) {
        diagnostics.printAll(stderr, sources);
        return 1;
    }

    nlang::Analyzer analyzer(module, sources, *id, diagnostics);
    const bool ok = analyzer.analyze();
    if (ok && !diagnostics.hasErrors())
        nlang::runForwardChecks(module, analyzer.model(), diagnostics);
    if (!ok || diagnostics.hasErrors()) {
        diagnostics.printAll(stderr, sources);
        return 1;
    }

    diagnostics.printAll(stderr, sources);
    std::printf("Check passed: %s\n", input.c_str());
    return 0;
}

int dumpAst(const std::string& input) {
    nlang::SourceManager sources;
    nlang::Diagnostics diagnostics;

    std::string error;
    const auto id = sources.loadFile(input, error);
    if (!id) {
        std::fprintf(stderr, "Error [6:01:01]: %s\n", error.c_str());
        return 2;
    }

    nlang::Lexer lexer(sources, *id, diagnostics);
    auto tokens = lexer.tokenize();
    nlang::Parser parser(sources, *id, std::move(tokens), diagnostics);
    const nlang::Module module = parser.parseModule();

    if (diagnostics.hasErrors()) {
        diagnostics.printAll(stderr, sources);
        return 1;
    }

    std::fputs(nlang::dumpModule(module, sources, *id).c_str(), stdout);
    return 0;
}

int dumpTokens(const std::string& input) {
    nlang::SourceManager sources;
    nlang::Diagnostics diagnostics;

    std::string error;
    const auto id = sources.loadFile(input, error);
    if (!id) {
        std::fprintf(stderr, "Error [6:01:01]: %s\n", error.c_str());
        return 2;
    }

    nlang::Lexer lexer(sources, *id, diagnostics);
    const auto tokens = lexer.tokenize();

    for (const nlang::Token& token : tokens) {
        const auto lc = sources.lineCol(*id, token.offset);
        const std::string text(nlang::tokenText(sources.file(*id), token));
        std::printf("%u:%u\t%-12s\t", lc.line, lc.column,
                    nlang::tokenKindName(token.kind));
        for (char c : text) {
            if (c == '\n') {
                std::printf("\\n");
            } else if (c == '\r') {
                std::printf("\\r");
            } else if (c == '\t') {
                std::printf("\\t");
            } else {
                std::fputc(c, stdout);
            }
        }
        std::fputc('\n', stdout);
    }

    if (diagnostics.hasErrors()) {
        diagnostics.printAll(stderr, sources);
        return 1;
    }
    return 0;
}

bool takeValue(int& i, int argc, char** argv, const char* name, std::string& out) {
    if (i + 1 >= argc) {
        std::fprintf(stderr, "Error: %s requires a value\n", name);
        return false;
    }
    out = argv[++i];
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc <= 1) {
        printHelp();
        return 0;
    }

    CliOptions cli;

    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];

        if (isOption(arg, "--version")) {
            std::printf("nlang %s\n", nlang::kVersion);
            return 0;
        }
        if (isOption(arg, "--help") || isOption(arg, "-h")) {
            printHelp();
            return 0;
        }
        if (isOption(arg, "--llvm-selftest")) {
            const char* dir = (i + 1 < argc && argv[i + 1][0] != '-') ? argv[++i] : nullptr;
            return nlang::runLlvmSelftest(dir);
        }

        if (arg[0] == '-') {
            if (isOption(arg, "-o")) {
                if (!takeValue(i, argc, argv, "-o", cli.output)) return 2;
                continue;
            }
            if (isOption(arg, "-L") || isOption(arg, "--link-dir")) {
                std::string v; if (!takeValue(i, argc, argv, arg, v)) return 2;
                cli.linkDirs.push_back(v); continue;
            }
            if (startsWith(arg, "-L") && arg[2] != '\0') {
                cli.linkDirs.push_back(std::string(arg + 2)); continue;
            }
            if (isOption(arg, "-l") || isOption(arg, "--link-lib")) {
                std::string v; if (!takeValue(i, argc, argv, arg, v)) return 2;
                cli.linkLibs.push_back(v); continue;
            }
            if (startsWith(arg, "-l") && arg[2] != '\0') {
                cli.linkLibs.push_back(std::string(arg + 2)); continue;
            }
            if (isOption(arg, "-I") || isOption(arg, "--include-dir")) {
                std::string v; if (!takeValue(i, argc, argv, arg, v)) return 2;
                cli.includeDirs.push_back(v); continue;
            }
            if (startsWith(arg, "-I") && arg[2] != '\0') {
                cli.includeDirs.push_back(std::string(arg + 2)); continue;
            }
            if (isOption(arg, "--stdlib-dir")) {
                if (!takeValue(i, argc, argv, "--stdlib-dir", cli.stdlibDir)) return 2;
                continue;
            }
            if (isOption(arg, "--cc")) {
                if (!takeValue(i, argc, argv, "--cc", cli.cc)) return 2;
                continue;
            }
            if (isOption(arg, "--target")) {
                if (!takeValue(i, argc, argv, "--target", cli.target)) return 2;
                cli.target = nlang::normalizeTargetTriple(cli.target);
                continue;
            }
            if (isOption(arg, "--link-arg")) {
                std::string v; if (!takeValue(i, argc, argv, "--link-arg", v)) return 2;
                cli.linkArgs.push_back(v); continue;
            }
            if (startsWith(arg, "-Wl,")) {
                // Pass through as a single arg to clang.
                cli.linkArgs.push_back(std::string(arg)); continue;
            }
            if (startsWith(arg, "-D") && arg[2] != '\0') {
                cli.defines.push_back(std::string(arg + 2)); continue;
            }
            if (isOption(arg, "-D")) {
                std::string v; if (!takeValue(i, argc, argv, "-D", v)) return 2;
                cli.defines.push_back(v); continue;
            }
            if (std::strncmp(arg, "-O", 2) == 0) {
                cli.optLevel = arg[2] != '\0' ? std::atoi(arg + 2) : 2;
                continue;
            }
            if (isOption(arg, "-g")) {
                cli.debugInfo = true; continue;
            }
            if (isOption(arg, "-v") || isOption(arg, "--verbose")) {
                cli.verbose = true; continue;
            }
            if (isOption(arg, "--dump-tokens")) { cli.dumpTokens = true; continue; }
            if (isOption(arg, "--dump-ast")) { cli.dumpAst = true; continue; }
            if (isOption(arg, "--check")) { cli.check = true; continue; }
            if (isOption(arg, "--run")) { cli.run = true; continue; }
            if (isOption(arg, "--emit-llvm")) { cli.emitLLVM = true; continue; }
            if (isOption(arg, "--emit-obj") || isOption(arg, "-c")) { cli.emitObj = true; continue; }
            if (isOption(arg, "--postprocess")) { cli.postprocess = true; continue; }
            if (isOption(arg, "--no-postprocess")) { cli.postprocess = false; continue; }
            if (isOption(arg, "--acec")) { cli.acec = true; continue; }
            std::fprintf(stderr, "Error: unknown option '%s'\n", arg);
            return 2;
        }

        if (!cli.input.empty()) {
            std::fprintf(stderr, "Error: more than one input file\n");
            return 2;
        }
        cli.input = arg;
    }

    if (cli.input.empty()) {
        std::fprintf(stderr, "Error: no input file\n");
        return 2;
    }

    if (cli.dumpTokens) {
        return dumpTokens(cli.input);
    }
    if (cli.dumpAst) {
        return dumpAst(cli.input);
    }
    if (cli.check) {
        return checkFile(cli.input, cli);
    }

    printBanner();
    std::printf("\nInput File: %s\n", cli.input.c_str());
    std::printf("Output File: %s\n\n",
                cli.output.empty() ? "(default)" : cli.output.c_str());

    return compileFile(cli.input, cli);
}
