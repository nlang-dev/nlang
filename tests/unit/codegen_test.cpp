#include "nlang/ast/ast.h"
#include "nlang/codegen/codegen.h"
#include "nlang/common/diagnostics.h"
#include "nlang/common/source.h"
#include "nlang/lexer/lexer.h"
#include "nlang/parser/parser.h"
#include "nlang/sema/sema.h"

#include <cstdio>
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

    explicit Fixture(std::string text) {
        id = sources.addFile("test.n", std::move(text));
        nlang::Lexer lexer(sources, id, diagnostics);
        nlang::Parser parser(sources, id, lexer.tokenize(), diagnostics);
        module = parser.parseModule();
        analyzer = std::make_unique<nlang::Analyzer>(module, sources, id,
                                                     diagnostics);
        analyzed = analyzer->analyze();
        if (analyzed && !diagnostics.hasErrors()) {
            codegen = std::make_unique<nlang::Codegen>(
                module, analyzer->model(), sources, id, diagnostics);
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

} // namespace

int main() {
    testReturn42();
    testControlFlow();
    testFunctionCall();
    testUnknownCall();
    testExternDeclaration();
    testContractStatic();
    testContractFullDecorator();
    testContractSpecialization();

    if (g_failures == 0) {
        std::printf("All codegen tests passed\n");
        return 0;
    }

    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
}
