// --==:: N Language. ::==--
// Module: N -> Tests -> Unit -> sema_test

#include "nlang/ast/ast.h"
#include "nlang/common/diagnostics.h"
#include "nlang/common/source.h"
#include "nlang/lexer/lexer.h"
#include "nlang/parser/parser.h"
#include "nlang/sema/sema.h"
#include "nlang/sema/forward_check.h"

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
    std::unique_ptr<nlang::Analyzer> analyzer;
    bool ok = false;

    explicit Fixture(std::string text) {
        id = sources.addFile("test.n", std::move(text));
        nlang::Lexer lexer(sources, id, diagnostics);
        nlang::Parser parser(sources, id, lexer.tokenize(), diagnostics);
        module = parser.parseModule();
        analyzer = std::make_unique<nlang::Analyzer>(module, sources, id, diagnostics);
        ok = analyzer->analyze();
        if (ok) nlang::runForwardChecks(module, analyzer->model(), diagnostics);
        ok = ok && !diagnostics.hasErrors();
    }

    const nlang::SemanticModel& model() const { return analyzer->model(); }

    bool hasDiagnostic(nlang::Stage stage, std::uint32_t section,
                       std::uint32_t code) const {
        for (const auto& diag : diagnostics.all()) {
            if (diag.stage == stage && diag.section == section &&
                diag.code == code) {
                return true;
            }
        }
        return false;
    }

    bool hasMessage(const std::string& fragment) const {
        for (const auto& diag : diagnostics.all()) {
            if (diag.message.find(fragment) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
};

void testHelloChecks() {
    Fixture f(R"(const local var {
    io = @add("bsc/io")
};

dot main() -> sout {
    io::out("Hello, World!");
};
)");
    CHECK(f.ok);
    CHECK(!f.diagnostics.hasErrors());
}

void testUndefinedName() {
    Fixture f("dot main() -> sout {\n    missing + 1;\n};\n");
    // WIP: unknown names are lenient warnings (to unblock original examples); analysis continues.
    CHECK(f.ok);
    CHECK(f.hasDiagnostic(nlang::Stage::Sema, 2, 1));
    CHECK(f.hasMessage("missing"));
}

void testDuplicateVariable() {
    Fixture f("dot main() -> sout {\n    var x: int = 1;\n    var x: int = 2;\n};\n");
    CHECK(!f.ok);
    CHECK(f.hasDiagnostic(nlang::Stage::Sema, 1, 1));
}

void testConstAssignment() {
    Fixture f("const var x: int = 1;\n\ndot main() -> sout {\n    x = 2;\n};\n");
    CHECK(!f.ok);
    CHECK(f.hasDiagnostic(nlang::Stage::Sema, 2, 2));
}

void testClassThis() {
    Fixture f(R"(class Point {
    private {
        var x: int;
        var y: int;
    };

    public {
        dot move(dx: int, dy: int) -> sout {
            this=>x = this=>x + dx;
            this=>y += dy;
        };
    };
};
)");
    CHECK(f.ok);
    CHECK(!f.diagnostics.hasErrors());
}

void testForwardCheckArgumentLimit() {
    std::string source = "dot big(";
    for (int i = 0; i < 257; ++i) {
        if (i != 0) {
            source += ", ";
        }
        source += "a" + std::to_string(i) + ": int";
    }
    source += ") -> int {\n    return 0;\n};\n";

    Fixture f(std::move(source));
    CHECK(!f.ok);
    CHECK(f.hasDiagnostic(nlang::Stage::ForwardCheck, 1, 1));
    CHECK(f.hasMessage("257 vs. 256"));
}

void testExternRegistration() {
    Fixture f(R"(@extern {
    dot _write(fd: int, buf: char*, len: usize) -> int;
};

dot main() -> sout {
    _write(1, "x", 1);
};
)");
    CHECK(f.ok);
}

void testExpressionTypes() {
    Fixture f("dot main() -> sout {\n    var x: int = 2 + 3 * 4;\n};\n");
    CHECK(f.ok);
    CHECK_EQ(f.model().exprTypes.size() > 0, true);
}

void testCustomOperatorBodyDeferred() {
    Fixture f(R"(class Vector {
    private {
        var arr: auto*;
    };

    public {
        oper (this)/(int n) -> auto* {
            var value: int = n + 1;
            return value;
        };
    };
};
)");
    CHECK(f.ok);
}

void testDistinctIntegerWidths() {
    // i32 and i64 are distinct types: no implicit coercion.
    Fixture bad(R"(
        dot f() -> i64 { var x: i64; return x; };
        dot main() -> sout {
            var a: i32;
            var b: i64 = f();
            a = b;
            return 0;
        };
    )");
    CHECK(!bad.ok);
    CHECK(bad.hasMessage("cannot assign"));

    Fixture ok(R"(
        dot f() -> i64 { var x: i64; return x; };
        dot g() -> i32 { var y: i32; return y; };
        dot main() -> sout {
            var a: i32 = g();
            var b: i64 = f();
            return 0;
        };
    )");
    CHECK(ok.ok);

    // int is 32-bit by default (alias of i32), but still distinct from i64.
    Fixture intIs32(R"(
        dot main() -> sout {
            var a: i32 = 0;
            var b: int = a;
            b = a;
            return 0;
        };
    )");
    CHECK(intIs32.ok);

    Fixture intNot64(R"(
        dot main() -> sout {
            var a: i64;
            var b: int = 0;
            a = b;
            return 0;
        };
    )");
    CHECK(!intNot64.ok);
}

void testForwardMemoryChecks() {
    Fixture nullAccess("dot main() -> int { var ptr: int* = null; return ptr[0]; };");
    CHECK(!nullAccess.ok);
    CHECK(nullAccess.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 1));

    Fixture bound("dot main() -> int { var values: int[4]; return values[4]; };");
    CHECK(!bound.ok);
    CHECK(bound.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 5));

    Fixture writtenBound("dot main() -> int { var values: int[4]; values[0] = 1; return values[4]; };");
    CHECK(!writtenBound.ok);
    CHECK(writtenBound.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 5));

    Fixture writtenAlias("dot main() -> int { var values: int[4]; var alias: int* = values; values[0] = 1; return alias[4]; };");
    CHECK(!writtenAlias.ok);
    CHECK(writtenAlias.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 5));

    Fixture negative("dot main() -> int { var values: int[4]; return values[-1]; };");
    CHECK(!negative.ok);
    CHECK(negative.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 5));

    Fixture prefix(R"(dot main() -> int { var values: int[2]; var index: int = 2;
        --index; return values[index]; };)");
    CHECK(prefix.ok);

    Fixture zeroArray("dot main() -> int { var values: int[0][4]; return 0; };");
    CHECK(zeroArray.ok);

    Fixture valid("dot main() -> int { var values: int[4]; values[3] = 1; return values[3]; };");
    CHECK(valid.ok);
    CHECK(valid.diagnostics.warningCount() == 0);

    Fixture stackFree(R"(@extern { dot free(ptr: int*) -> void; };
        dot main() -> int { var value: int = 3; free(&value); return 0; };)");
    CHECK(!stackFree.ok);
    CHECK(stackFree.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 3));

    Fixture escape("dot escape() -> int* { var value: int = 3; return &value; };");
    CHECK(!escape.ok);
    CHECK(escape.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 6));

    Fixture scoped(R"(dot main() -> int {
        var ptr: int*; { var value: int = 3; ptr = &value; }; return ptr[0]; };)");
    CHECK(!scoped.ok);
    CHECK(scoped.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 2));
}

void testForwardReallocAndReachability() {
    Fixture unreachable(R"(dot main() -> int { var data: int* = null;
        if (data != null) { return data[100]; }; return 0; };)");
    CHECK(unreachable.ok);
    CHECK(!unreachable.diagnostics.hasErrors());

    const std::string declarations = R"(@extern {
        dot malloc(size: usize) -> int*;
        dot realloc(data: int*, size: usize) -> int*;
        dot free(data: int*) -> void;
    };)";
    Fixture oldAlias(declarations + R"(dot main() -> int {
        var data: int* = malloc(16); var alias: int* = data;
        var replacement: int* = realloc(data, 32); return alias[0]; };)");
    CHECK(oldAlias.ok);
    CHECK(oldAlias.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 7));

    Fixture stack(declarations + R"(dot main() -> int {
        var value: int = 1; var replacement: int* = realloc(&value, 32); return 0; };)");
    CHECK(!stack.ok);
    CHECK(stack.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 3));
}

void testForwardAllocationAliases() {
    const std::string declarations = R"(@extern {
        dot malloc(size: usize) -> int*;
        dot free(ptr: int*) -> void;
        dot mutate(ptr: int**) -> void;
    };)";
    Fixture freed(declarations + R"(dot main() -> int {
        var ptr: int* = malloc(16); var alias: int* = ptr;
        free(ptr); return alias[0]; };)");
    CHECK(!freed.ok);
    CHECK(freed.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 2));

    Fixture twice(declarations + R"(dot main() -> int {
        var ptr: int* = malloc(16); if (ptr == null) { return 0; };
        var alias: int* = ptr; free(ptr); free(alias); return 0; };)");
    CHECK(!twice.ok);
    CHECK(twice.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 4));

    Fixture interior(declarations + R"(dot main() -> int {
        var ptr: int* = malloc(16); free(&ptr[1]); return 0; };)");
    CHECK(!interior.ok);
    CHECK(interior.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 3));

    Fixture heapBounds(declarations + R"(dot main() -> int {
        var ptr: int* = malloc(16); return ptr[4]; };)");
    CHECK(!heapBounds.ok);
    CHECK(heapBounds.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 5));

    Fixture nullFree(declarations + R"(dot main() -> int {
        var ptr: int* = null; free(ptr); free(ptr); return 0; };)");
    CHECK(nullFree.ok);
    CHECK(nullFree.diagnostics.warningCount() == 0);

    Fixture guarded(declarations + R"(dot main() -> int {
        var ptr: int* = malloc(16); if (ptr == null) { return 0; };
        ptr[3] = 7; free(ptr); return 0; };)");
    CHECK(guarded.ok);
    CHECK(guarded.diagnostics.warningCount() == 0);

    Fixture refreshed(declarations + R"(dot main() -> int {
        var ptr: int* = null; mutate(&ptr); return ptr[0]; };)");
    CHECK(refreshed.ok);
    CHECK(!refreshed.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 1));

    Fixture shadow(declarations + R"(dot main() -> int {
        var ptr: int* = malloc(16);
        { var ptr: int* = null; free(ptr); };
        ptr[0] = 7; free(ptr); return 0; };)");
    CHECK(shadow.ok);
    CHECK(shadow.diagnostics.warningCount() == 0);
}

void testForwardControlFlow() {
    Fixture branch(R"(dot run(flag: int) -> int {
        var ptr: int* = null;
        if (flag) { var value: int = 3; ptr = &value; };
        return 0;
    };)");
    CHECK(branch.ok);

    Fixture guard(R"(dot run(ptr: int*) -> int {
        if (ptr == null) { return 0; }; return ptr[0]; };)");
    CHECK(guard.ok);
    CHECK(guard.diagnostics.warningCount() == 0);

    Fixture nullBranch(R"(dot run(ptr: int*) -> int {
        if (ptr == null) { return ptr[0]; }; return 0; };)");
    CHECK(!nullBranch.ok);
    CHECK(nullBranch.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 1));

    Fixture shortCircuit(R"(dot main() -> int {
        var ptr: int* = null; if (ptr != null && ptr[0] == 3) { return 1; }; return 0; };)");
    CHECK(shortCircuit.ok);
    CHECK(shortCircuit.diagnostics.warningCount() == 0);

    Fixture unreachable(R"(dot main() -> int {
        var ptr: int* = null; if (false) { return ptr[0]; }; return 0; };)");
    CHECK(unreachable.ok);

    Fixture conditionalFree(R"(@extern { dot malloc(size: usize) -> int*; dot free(ptr: int*) -> void; };
        dot run(flag: int) -> int { var ptr: int* = malloc(16);
        if (flag) { free(ptr); }; return ptr[0]; };)");
    CHECK(conditionalFree.ok);
    CHECK(conditionalFree.hasDiagnostic(nlang::Stage::ForwardCheck, 2, 7));
}

void testForwardPortableWorkers() {
    const std::string declarations = R"(@extern {
        dot thrd_create(thread: usize*, entry: char*, data: int*) -> int;
        dot thrd_join(thread: usize, result: char*) -> int;
        dot CreateThread(attr: char*, stack: usize, entry: char*, data: int*, flags: int, id: int*) -> char*;
        dot WaitForSingleObject(handle: char*, timeout: int) -> int;
        dot worker(data: int*) -> char*;
    };)";
    Fixture invalid(declarations + R"(dot main() -> int {
        var thread: usize; thrd_create(&thread, null, null); return 0; };)");
    CHECK(!invalid.ok);
    CHECK(invalid.hasDiagnostic(nlang::Stage::ForwardCheck, 3, 1));

    Fixture cJoined(declarations + R"(dot main() -> int {
        var thread: usize; var value: int = 0;
        thrd_create(&thread, worker, &value); thrd_join(thread, null); return 0; };)");
    CHECK(cJoined.ok);
    CHECK(cJoined.diagnostics.warningCount() == 0);

    Fixture windowsJoined(declarations + R"(dot main() -> int {
        var value: int = 0; var thread: char* = CreateThread(null, 0, worker, &value, 0, null);
        WaitForSingleObject(thread, -1); return 0; };)");
    CHECK(windowsJoined.ok);
    CHECK(windowsJoined.diagnostics.warningCount() == 0);

    Fixture windowsPolled(declarations + R"(dot main() -> int {
        var value: int = 0; var thread: char* = CreateThread(null, 0, worker, &value, 0, null);
        WaitForSingleObject(thread, 0); return 0; };)");
    CHECK(windowsPolled.ok);
    CHECK(windowsPolled.hasDiagnostic(nlang::Stage::ForwardCheck, 3, 4));
}

void testForwardWorkers() {
    const std::string declarations = R"(@extern {
        dot pthread_create(thread: usize*, attr: char*, entry: char*, data: int*) -> int;
        dot pthread_join(thread: usize, result: char*) -> int;
        dot worker(data: int*) -> char*;
        dot malloc(size: usize) -> int*;
        dot free(ptr: int*) -> void;
        dot fork() -> int;
    };)";
    Fixture entry(declarations + R"(dot main() -> int {
        var thread: usize; pthread_create(&thread, null, null, null); return 0; };)");
    CHECK(!entry.ok);
    CHECK(entry.hasDiagnostic(nlang::Stage::ForwardCheck, 3, 1));

    Fixture escaped(declarations + R"(dot main() -> int {
        var thread: usize; var value: int = 0;
        pthread_create(&thread, null, worker, &value); return 0; };)");
    CHECK(escaped.ok);
    CHECK(escaped.hasDiagnostic(nlang::Stage::ForwardCheck, 3, 4));

    Fixture joined(declarations + R"(dot main() -> int {
        var thread: usize; var value: int = 0;
        pthread_create(&thread, null, worker, &value);
        pthread_join(thread, null); return 0; };)");
    CHECK(joined.ok);
    CHECK(joined.diagnostics.warningCount() == 0);

    Fixture freed(declarations + R"(dot main() -> int {
        var thread: usize; var ptr: int* = malloc(16);
        pthread_create(&thread, null, worker, ptr); free(ptr); return 0; };)");
    CHECK(freed.ok);
    CHECK(freed.hasDiagnostic(nlang::Stage::ForwardCheck, 3, 2));

    Fixture forked(declarations + R"(dot main() -> int {
        var thread: usize; var ptr: int* = malloc(16);
        pthread_create(&thread, null, worker, ptr); return fork(); };)");
    CHECK(forked.ok);
    CHECK(forked.hasDiagnostic(nlang::Stage::ForwardCheck, 3, 3));
}

} // namespace

int main() {
    testHelloChecks();
    testUndefinedName();
    testDuplicateVariable();
    testConstAssignment();
    testClassThis();
    testForwardCheckArgumentLimit();
    testExternRegistration();
    testExpressionTypes();
    testCustomOperatorBodyDeferred();
    testDistinctIntegerWidths();
    testForwardMemoryChecks();
    testForwardReallocAndReachability();
    testForwardAllocationAliases();
    testForwardControlFlow();
    testForwardWorkers();
    testForwardPortableWorkers();

    if (g_failures == 0) {
        std::printf("All sema tests passed\n");
        return 0;
    }

    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
}
