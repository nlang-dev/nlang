// --==:: N Language. ::==--
// Module: N -> Tests -> Unit -> codegen_test

#include "nlang/ast/ast.h"
#include "nlang/codegen/codegen.h"
#include "nlang/llvm/verify.h"
#include "nlang/pipeline/backend.h"
#include "nlang/sema/forward_check.h"
#include "nlang/common/diagnostics.h"
#include "nlang/common/source.h"
#include "nlang/lexer/lexer.h"
#include "nlang/loader/loader.h"
#include "nlang/llvm/target.h"
#include "nlang/parser/parser.h"
#include "nlang/sema/sema.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>

namespace {

int g_failures = 0;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,         \
                         __LINE__, #condition);                                 \
            ++g_failures;                                                       \
        }                                                                       \
    } while (0)

struct Fixture {
    nlang::SourceManager sources;
    nlang::Diagnostics diagnostics;
    nlang::SourceId id;
    nlang::Module module;
    std::unique_ptr<nlang::Analyzer> analyzer;
    std::unique_ptr<nlang::Codegen> codegen;
    bool analyzed = false;
    bool generated = false;

    explicit Fixture(std::string text, const std::string& target = {}, int optLevel = 0) {
        id = sources.addFile("test.n", std::move(text));
        nlang::Lexer lexer(sources, id, diagnostics);
        nlang::Parser parser(sources, id, lexer.tokenize(), diagnostics);
        module = parser.parseModule();
        if (!nlang::loadIncludes(module, std::filesystem::current_path(), sources,
                                 diagnostics, {})) return;
        analyzer = std::make_unique<nlang::Analyzer>(module, sources, id,
                                                     diagnostics);
        analyzed = analyzer->analyze();
        if (analyzed) nlang::runForwardChecks(module, analyzer->model(), diagnostics);
        analyzed = analyzed && !diagnostics.hasErrors();
        if (analyzed && !diagnostics.hasErrors()) {
            codegen = std::make_unique<nlang::Codegen>(
                module, analyzer->model(), sources, id, diagnostics);
            if (!target.empty()) codegen->setTargetTriple(target);
            codegen->setOptimizationLevel(optLevel);
            generated = codegen->generate();
        }
    }

    std::string ir() const {
        if (!codegen) {
            return {};
        }
        char* text = LLVMPrintModuleToString(codegen->module());
        std::string result = text != nullptr ? text : "";
        if (text != nullptr) {
            LLVMDisposeMessage(text);
        }
        return result;
    }

    bool hasDiagnostic(nlang::Stage stage) const {
        for (const auto& diag : diagnostics.all()) {
            if (diag.stage == stage) {
                return true;
            }
        }
        return false;
    }
};

void testReturn42() {
    Fixture f(R"(dot main() -> sout {
    var x: int = 40;
    var y: int = 2;
    return x + y;
};
)");
    CHECK(f.analyzed);
    CHECK(f.generated);
    CHECK(!f.diagnostics.hasErrors());
    const std::string text = f.ir();
    CHECK(text.find("define i32 @main()") != std::string::npos);
    CHECK(text.find("add i32") != std::string::npos);
}

void testControlFlow() {
    Fixture f(R"(dot main() -> sout {
    var i: int = 0;
    var total: int = 0;
    while (i < 4) {
        if (i == 2) {
            i++;
            continue;
        };
        total += i;
        i++;
    };
    return total;
};
)");
    CHECK(f.generated);
    CHECK(!f.diagnostics.hasErrors());
    const std::string text = f.ir();
    CHECK(text.find("while.cond") != std::string::npos);
    CHECK(text.find("if.then") != std::string::npos);
}

void testFunctionCall() {
    Fixture f(R"(dot add(a: int, b: int) -> int {
    return a + b;
};

dot main() -> sout {
    return add(20, 22);
};
)");
    CHECK(f.generated);
    CHECK(!f.diagnostics.hasErrors());
    const std::string text = f.ir();
    CHECK(text.find("i32 @add(i32") != std::string::npos);
    CHECK(text.find("call i32 @add(") != std::string::npos);
}

void testUnknownCall() {
    Fixture f(R"(dot main() -> sout {
    return missing(1);
};
)");
    CHECK(f.analyzed);
    // WIP: unknown calls are lenient warning+zero fallback to unblock original examples.
    CHECK(f.generated);
    CHECK(f.hasDiagnostic(nlang::Stage::Backend));
}

void testNestedNamespaceCalls() {
    Fixture fixture(R"(dot Poll() -> int { return 99; };
namespace SDL2 {
    dot Init(flags: int) -> bool { return flags == 32; };
    namespace Init {
        dot Video() -> int { return 32; };
    };
    namespace Event {
        dot Poll() -> int { return 42; };
        namespace Key {
            namespace Code {
                dot Escape() -> int { return 27; };
            };
        };
    };
};
namespace SDL3 {
    namespace Event {
        dot Poll() -> int { return 7; };
    };
};
dot main() -> int {
    if (!SDL2::Init(SDL2::Init::Video())) { return 1; };
    return SDL2::Event::Poll() + SDL3::Event::Poll() + SDL2::Event::Key::Code::Escape();
};)");
    CHECK(fixture.analyzed);
    CHECK(fixture.generated);
    CHECK(!fixture.hasDiagnostic(nlang::Stage::Backend));
    const auto text = fixture.ir();
    CHECK(text.find("call i32 @\"SDL2::Init::Video\"()") != std::string::npos);
    CHECK(text.find("call i32 @\"SDL2::Event::Poll\"()") != std::string::npos);
    CHECK(text.find("call i32 @\"SDL3::Event::Poll\"()") != std::string::npos);
    CHECK(text.find("call i32 @\"SDL2::Event::Key::Code::Escape\"()") != std::string::npos);
    CHECK(text.find("call i32 @Poll()") == std::string::npos);
}

void testNestedNamespaceExternAndConstants() {
    Fixture fixture(R"(namespace SDL2 {
    namespace Raw {
        @extern { dot native_ready() -> bool; };
    };
    namespace Event {
        namespace Type {
            const var Quit: int = 256;
        };
        dot Ready() -> bool { return SDL2::Raw::native_ready(); };
    };
};
dot main() -> int {
    if (!SDL2::Event::Ready()) { return 1; };
    return SDL2::Event::Type::Quit;
};)");
    CHECK(fixture.analyzed);
    CHECK(fixture.generated);
    CHECK(!fixture.hasDiagnostic(nlang::Stage::Backend));
    CHECK(!fixture.hasDiagnostic(nlang::Stage::Sema));
    CHECK(fixture.ir().find("call i1 @native_ready()") != std::string::npos);
    if (!fixture.generated) return;
    std::string error;
    CHECK(nlang::verifyLlvmModule(fixture.codegen->module(), error));
}

void testExternDeclaration() {
    Fixture f(R"(@extern {
    dot _exit(code: int) -> void;
};

dot main() -> sout {
    _exit(0);
    return 0;
};
)");
    CHECK(f.generated);
    CHECK(!f.diagnostics.hasErrors());
    const std::string text = f.ir();
    CHECK(text.find("declare void @_exit(i32)") != std::string::npos);
}

void testCallArgumentCoercion() {
    Fixture fixture(R"(@extern {
        dot consume(size: i64, data: int*) -> void;
        dot narrow(value: int) -> int;
    };
    dot main() -> int {
        var count: int = 16;
        var wide: i64 = 42;
        consume(count, 0);
        return narrow(wide);
    };)");
    CHECK(fixture.generated);
    if (!fixture.generated) return;
    std::string error;
    CHECK(nlang::verifyLlvmModule(fixture.codegen->module(), error));
    const auto text = fixture.ir();
    CHECK(text.find("call void @consume(i64") != std::string::npos);
    CHECK(text.find("ptr null)") != std::string::npos);
    CHECK(text.find("trunc i64") != std::string::npos);
}

void testIndexSignedness() {
    Fixture signedIndex("dot read(data: int*, index: int) -> int { return data[index]; };");
    CHECK(signedIndex.generated);
    CHECK(signedIndex.ir().find("sext i32") != std::string::npos);
    Fixture unsignedIndex("dot read(data: int*, index: u32) -> int { return data[index]; };");
    CHECK(unsignedIndex.generated);
    CHECK(unsignedIndex.ir().find("zext i32") != std::string::npos);
    CHECK(unsignedIndex.ir().find("sext i32") == std::string::npos);
}

void testContractStatic() {
    Fixture f(R"(dot g(x: int) -> int #? (0) {
    return x * 33 + 7;
} # {
    return 0 - 2;
};
dot main() -> int {
    return g(1);
};
)");
    CHECK(f.generated);
    const std::string text = f.ir();
    // Contract is statically false: the guarded body is not compiled.
    CHECK(text.find("mul") == std::string::npos);
}

void testContractFullDecorator() {
    Fixture f(R"($full() dot g(x: int) -> int #? (0) {
    return x * 33 + 7;
} # {
    return 0 - 2;
};
dot main() -> int {
    return g(1);
};
)");
    CHECK(f.generated);
    const std::string text = f.ir();
    // $full() keeps both contract paths in the image.
    CHECK(text.find("mul") != std::string::npos);
}

void testContractSpecialization() {
    Fixture f(R"(dot div(a: int, b: int) -> int #? (b != 0) {
    return a / b;
} # {
    return 0 - 1;
};
dot main() -> int {
    return div(10, 2);
};
)");
    CHECK(f.generated);
    CHECK(f.ir().find("contract.fail") == std::string::npos);

    Fixture g(R"(dot div(a: int, b: int) -> int #? (b != 0) {
    return a / b;
} # {
    return 0 - 1;
};
dot main() -> int {
    return div(10, 0);
};
)");
    CHECK(g.generated);
    CHECK(g.ir().find("contract.fail") != std::string::npos);
}

void testTargets() {
    struct TargetCase {
        const char* triple;
        unsigned machine;
        bool windows;
    };
    const TargetCase targets[] = {
        {"x86_64-pc-windows-msvc", 0x8664, true},
        {"aarch64-pc-windows-msvc", 0xaa64, true},
        {"x86_64-unknown-linux-gnu", 62, false},
        {"aarch64-unknown-linux-gnu", 183, false}
    };
    const auto directory = std::filesystem::temp_directory_path() / "nlang_codegen_targets";
    std::filesystem::create_directories(directory);
    for (const auto& target : targets) {
        for (int optLevel : {0, 3, 4}) {
            Fixture fixture("dot main() -> int { return 42; };", target.triple, optLevel);
            CHECK(fixture.generated);
            if (!fixture.generated) continue;
            CHECK(std::string(LLVMGetTarget(fixture.codegen->module())) == target.triple);
            CHECK(std::string(LLVMGetDataLayoutStr(fixture.codegen->module())).size() > 0);
            const auto object = directory / (std::string(target.triple) +
                std::to_string(optLevel) + (target.windows ? ".obj" : ".o"));
            std::string error;
            const nlang::BackendPipelineOptions options{optLevel, true};
            CHECK(nlang::runBackendPipeline(fixture.codegen->module(),
                fixture.codegen->targetMachine(), options, fixture.diagnostics, error));
            const bool emitted = fixture.codegen->emitObject(object.string(), error);
            if (!emitted) std::fprintf(stderr, "%s\n", error.c_str());
            CHECK(emitted);
            if (!emitted) continue;
            unsigned char header[20] = {};
            std::ifstream input(object, std::ios::binary);
            input.read(reinterpret_cast<char*>(header), sizeof(header));
            CHECK(input.gcount() == sizeof(header));
            if (target.windows) {
                CHECK((header[0] | (header[1] << 8)) == target.machine);
            } else {
                CHECK(header[0] == 0x7f && header[1] == 'E' &&
                      header[2] == 'L' && header[3] == 'F');
                CHECK(header[4] == 2 && header[5] == 1);
                CHECK((header[18] | (header[19] << 8)) == target.machine);
            }
            input.close();
            std::filesystem::remove(object);
        }
    }
    std::filesystem::remove(directory);
}

void testDefaultAndInvalidTargets() {
    Fixture native("dot main() -> int { return 0; };");
    CHECK(native.generated);
    CHECK(std::string(LLVMGetTarget(native.codegen->module())) == nlang::defaultTargetTriple());
    Fixture invalid("dot main() -> int { return 0; };", "riscv64-unknown-linux-gnu");
    CHECK(!invalid.generated);
    CHECK(invalid.hasDiagnostic(nlang::Stage::Backend));
}

} // namespace

int main() {
    testReturn42();
    testControlFlow();
    testFunctionCall();
    testNestedNamespaceCalls();
    testNestedNamespaceExternAndConstants();
    testUnknownCall();
    testExternDeclaration();
    testCallArgumentCoercion();
    testIndexSignedness();
    testContractStatic();
    testContractFullDecorator();
    testContractSpecialization();
    testTargets();
    testDefaultAndInvalidTargets();

    if (g_failures == 0) {
        std::printf("All codegen tests passed\n");
        return 0;
    }

    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
}
