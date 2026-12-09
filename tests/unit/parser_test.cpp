// --==:: N Language. ::==--
// Module: N -> Tests -> Unit -> parser_test

#include "nlang/ast/ast.h"
#include "nlang/common/diagnostics.h"
#include "nlang/common/source.h"
#include "nlang/lexer/lexer.h"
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

#define CHECK_EQ(actual, expected)                                              \
    do {                                                                        \
        const auto actualValue = (actual);                                      \
        const auto expectedValue = (expected);                                  \
        if (!(actualValue == expectedValue)) {                                  \
            std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s != %s\n",          \
                         __FILE__, __LINE__, #actual, #expected);               \
            ++g_failures;                                                       \
        }                                                                       \
    } while (0)

struct Fixture {
    nlang::SourceManager sources;
    nlang::Diagnostics diagnostics;
    nlang::SourceId id;
    nlang::Module module;

    explicit Fixture(std::string text) {
        id = sources.addFile("test.n", std::move(text));
        nlang::Lexer lexer(sources, id, diagnostics);
        nlang::Parser parser(sources, id, lexer.tokenize(), diagnostics);
        module = parser.parseModule();
    }
};

const nlang::Decl* declAt(const Fixture& f, std::size_t index) {
    if (index >= f.module.decls.size()) {
        return nullptr;
    }
    return f.module.decls[index].get();
}

void testHelloStructure() {
    Fixture f(R"(const local var {
    io = @add("bsc/io")
};

dot main() -> sout {
    io::out("Hello, World!");
};
)");

    CHECK(!f.diagnostics.hasErrors());
    CHECK_EQ(f.module.decls.size(), std::size_t(2));

    const nlang::Decl* block = declAt(f, 0);
    CHECK(block != nullptr);
    if (block) {
        CHECK_EQ(block->kind, nlang::DeclKind::VarBlock);
        CHECK_EQ(block->attributes.size(), std::size_t(2));
        CHECK_EQ(block->vars.size(), std::size_t(1));
        if (!block->vars.empty()) {
            CHECK_EQ(block->vars[0].names[0], std::string("io"));
            CHECK(block->vars[0].init != nullptr);
            if (block->vars[0].init) {
                CHECK_EQ(block->vars[0].init->kind, nlang::ExprKind::CompilerCall);
                CHECK_EQ(block->vars[0].init->text, std::string("add"));
                CHECK_EQ(block->vars[0].init->args.size(), std::size_t(1));
            }
        }
    }

    const nlang::Decl* mainFn = declAt(f, 1);
    CHECK(mainFn != nullptr);
    if (mainFn) {
        CHECK_EQ(mainFn->kind, nlang::DeclKind::Function);
        CHECK_EQ(mainFn->name, std::string("main"));
        CHECK_EQ(mainFn->variants.size(), std::size_t(1));
        if (!mainFn->variants.empty()) {
            const auto& variant = mainFn->variants[0];
            CHECK(variant.ret.has_value());
            if (variant.ret) {
                CHECK_EQ(variant.ret->types.size(), std::size_t(1));
                CHECK_EQ(variant.ret->types[0]->name[0], std::string("sout"));
            }
            CHECK_EQ(variant.body.size(), std::size_t(1));
            if (!variant.body.empty()) {
                CHECK_EQ(variant.body[0]->kind, nlang::StmtKind::Expr);
                CHECK(variant.body[0]->expr != nullptr);
                if (variant.body[0]->expr) {
                    const nlang::Expr* call = variant.body[0]->expr.get();
                    CHECK_EQ(call->kind, nlang::ExprKind::Call);
                    CHECK(call->lhs != nullptr);
                    if (call->lhs) {
                        CHECK_EQ(call->lhs->path.size(), std::size_t(2));
                        CHECK_EQ(call->lhs->path[0], std::string("io"));
                        CHECK_EQ(call->lhs->path[1], std::string("out"));
                    }
                    CHECK_EQ(call->args.size(), std::size_t(1));
                }
            }
        }
    }
}

void testFunctionVariants() {
    Fixture f(R"(dot foo(bar: int) -> float {
} (bar: float) -> float {
} (bar: int) -> int {
} (bar: float) -> int {
};
)");

    CHECK(!f.diagnostics.hasErrors());
    const nlang::Decl* fn = declAt(f, 0);
    CHECK(fn != nullptr);
    if (fn) {
        CHECK_EQ(fn->variants.size(), std::size_t(4));
        if (fn->variants.size() == 4) {
            CHECK_EQ(fn->variants[1].params.size(), std::size_t(1));
            CHECK_EQ(fn->variants[1].params[0].name, std::string("bar"));
            CHECK(fn->variants[1].params[0].type != nullptr);
            CHECK_EQ(fn->variants[1].ret->types[0]->name[0], std::string("float"));
        }
    }
}

void testClassMembers() {
    Fixture f(R"(stable class Terminal {
    private {
        var buffer: later;
        var [width, height]: int;
        dot getPos(int x, int y) -> int {
            return x;
        };
    };

    public {
        oper init() -> ecode {
            return 0;
        };
    };
};
)");

    CHECK(!f.diagnostics.hasErrors());
    const nlang::Decl* cls = declAt(f, 0);
    CHECK(cls != nullptr);
    if (cls) {
        CHECK_EQ(cls->kind, nlang::DeclKind::Class);
        CHECK_EQ(cls->attributes.size(), std::size_t(1));
        CHECK_EQ(cls->members.size(), std::size_t(4));

        if (cls->members.size() == 4) {
            CHECK_EQ(cls->members[0]->visibility, std::string("private"));
            CHECK_EQ(cls->members[0]->vars[0].names[0], std::string("buffer"));

            CHECK_EQ(cls->members[1]->vars[0].names.size(), std::size_t(2));

            CHECK_EQ(cls->members[2]->kind, nlang::DeclKind::Function);
            CHECK_EQ(cls->members[2]->variants[0].params.size(), std::size_t(2));

            CHECK_EQ(cls->members[3]->visibility, std::string("public"));
            CHECK_EQ(cls->members[3]->kind, nlang::DeclKind::Oper);
        }
    }
}

void testControlFlow() {
    Fixture f(R"(dot main() -> sout {
    var i: int = 0;
    while (i < 3) {
        i++;
    };
    for (0...<=10 as x) {
        io::out(x);
    };
    for (int j = 0; j < 2; j++) {
        break;
    };
    if (i == 0) {
        return;
    } else {
        continue;
    };
};
)");

    CHECK(!f.diagnostics.hasErrors());
    const nlang::Decl* fn = declAt(f, 0);
    CHECK(fn != nullptr);
    if (fn) {
        const auto& body = fn->variants[0].body;
        CHECK_EQ(body.size(), std::size_t(5));
        if (body.size() == 5) {
            CHECK_EQ(body[0]->kind, nlang::StmtKind::Var);
            CHECK_EQ(body[1]->kind, nlang::StmtKind::While);
            CHECK_EQ(body[2]->kind, nlang::StmtKind::ForRange);
            CHECK_EQ(body[2]->rangeOp, std::string("<="));
            CHECK_EQ(body[2]->rangeVar, std::string("x"));
            CHECK_EQ(body[3]->kind, nlang::StmtKind::ForC);
            CHECK_EQ(body[4]->kind, nlang::StmtKind::If);
            CHECK_EQ(body[4]->elseBody.size(), std::size_t(1));
        }
    }
}

void testExternAndCompilerCalls() {
    Fixture f(R"(@extern {
    dot _write(fd: int, buf: char*, len: usize) -> int;
};

@use(some::thing) {
    io::out("x");
};

@def LIMIT: int = 16;
)");

    CHECK(!f.diagnostics.hasErrors());
    CHECK_EQ(f.module.decls.size(), std::size_t(3));
    const nlang::Decl* ext = declAt(f, 0);
    CHECK(ext != nullptr);
    if (ext) {
        CHECK_EQ(ext->kind, nlang::DeclKind::Extern);
        CHECK_EQ(ext->members.size(), std::size_t(1));
        CHECK_EQ(ext->members[0]->name, std::string("_write"));
        CHECK_EQ(ext->members[0]->variants[0].params.size(), std::size_t(3));
    }
    const nlang::Decl* def = declAt(f, 2);
    CHECK(def != nullptr);
    if (def) {
        CHECK_EQ(def->kind, nlang::DeclKind::CompilerCall);
        CHECK_EQ(def->name, std::string("def"));
        CHECK(def->value != nullptr);
        CHECK(def->type != nullptr);
    }
}

void testUnionReturnAndDefaultArgs() {
    Fixture f(R"(stable class T {
    static dot getPos(int x) -> {pos: int | error: ecode}: uobj {
        return;
    };
    public {
        dot init(initial_capacity: usize = 0) -> ecode {
            return 0;
        };
    };
};
)");

    CHECK(!f.diagnostics.hasErrors());
    const nlang::Decl* cls = declAt(f, 0);
    CHECK(cls != nullptr);
    if (cls && cls->members.size() == 2) {
        const auto& ret = cls->members[0]->variants[0].ret;
        CHECK(ret.has_value());
        if (ret) {
            CHECK_EQ(ret->types.size(), std::size_t(2));
            CHECK_EQ(ret->types[0]->kind, nlang::AstTypeKind::Union);
            CHECK_EQ(ret->types[0]->fields.size(), std::size_t(2));
            CHECK_EQ(ret->types[1]->name[0], std::string("uobj"));
        }
        CHECK(cls->members[1]->variants[0].params[0].defaultValue != nullptr);
    }
}

void testDiagnostics() {
    Fixture f("dot f( {\n");
    CHECK(f.diagnostics.hasErrors());
    const auto& diags = f.diagnostics.all();
    CHECK(!diags.empty());
    if (!diags.empty()) {
        CHECK_EQ(diags[0].stage, nlang::Stage::Parser);
    }
}

void testAstDump() {
    Fixture f(R"(dot main() -> sout {
    io::out("hi");
};
)");
    const std::string dump = nlang::dumpModule(f.module, f.sources, f.id);
    CHECK(dump.find("Decl Function main") != std::string::npos);
    CHECK(dump.find("Return sout") != std::string::npos);
    CHECK(dump.find("Expr Name io::out") != std::string::npos);
}

} // namespace

int main() {
    testHelloStructure();
    testFunctionVariants();
    testClassMembers();
    testControlFlow();
    testExternAndCompilerCalls();
    testUnionReturnAndDefaultArgs();
    testDiagnostics();
    testAstDump();

    if (g_failures == 0) {
        std::printf("All parser tests passed\n");
        return 0;
    }

    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
}
