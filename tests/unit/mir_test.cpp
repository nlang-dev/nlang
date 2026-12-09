// --==:: N Language. ::==--
// Module: N -> Tests -> Unit -> mir_test

#include "nlang/ast/ast.h"
#include "nlang/common/diagnostics.h"
#include "nlang/common/source.h"
#include "nlang/lexer/lexer.h"
#include "nlang/mir/mir.h"
#include "nlang/parser/parser.h"

#include <cstdio>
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

    explicit Fixture(std::string text) {
        id = sources.addFile("mir_test.n", std::move(text));
        nlang::Lexer lexer(sources, id, diagnostics);
        nlang::Parser parser(sources, id, lexer.tokenize(), diagnostics);
        module = parser.parseModule();
    }

    std::string optimized() {
        nlang::optimizeModule(module);
        return nlang::dumpModule(module, sources, id);
    }

    nlang::Module module;
};

void testConstantFolding() {
    Fixture f(R"(dot main() -> int {
    var x: int = 2 + 3 * 4;
    return x;
};
)");
    CHECK(!f.diagnostics.hasErrors());
    const std::string text = f.optimized();
    CHECK(text.find("IntLiteral Int(14)") != std::string::npos);
    CHECK(text.find("Binary") == std::string::npos);
}

void testConstantBranch() {
    Fixture f(R"(dot main() -> int {
    if (0) {
        return 1;
    };
    return 2;
};
)");
    CHECK(!f.diagnostics.hasErrors());
    const std::string text = f.optimized();
    CHECK(text.find("IntLiteral Int(1)") == std::string::npos);
    CHECK(text.find("IntLiteral Int(2)") != std::string::npos);
}

void testDeadStatements() {
    Fixture f(R"(dot main() -> int {
    return 1;
    var dead: int = 2;
};
)");
    CHECK(!f.diagnostics.hasErrors());
    const std::string text = f.optimized();
    CHECK(text.find("dead") == std::string::npos);
}

void testBoolFold() {
    Fixture f(R"(dot main() -> bool {
    return true && false;
};
)");
    CHECK(!f.diagnostics.hasErrors());
    const std::string text = f.optimized();
    CHECK(text.find("BoolLiteral Bool(false)") != std::string::npos);
}

} // namespace

int main() {
    testConstantFolding();
    testConstantBranch();
    testDeadStatements();
    testBoolFold();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::puts("All MIR tests passed");
    return 0;
}
