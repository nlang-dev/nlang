// --==:: N Language. ::==--
// Module: N -> Tests -> Unit -> pipeline_test

#include "nlang/acec/acec.h"
#include "nlang/codegen/prepare.h"
#include "nlang/llvm/target.h"
#include "nlang/llvm/verify.h"
#include "nlang/pipeline/backend.h"
#include "nlang/postprocess/postprocess.h"

#include <llvm-c/IRReader.h>
#include <llvm-c/Target.h>

#include <cstdio>
#include <string>

namespace {

int failures = 0;

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #condition); \
    ++failures; } } while (0)

struct Fixture {
    LLVMContextRef context = LLVMContextCreate();
    LLVMModuleRef module = nullptr;
    LLVMTargetMachineRef machine = nullptr;
    std::string error;

    explicit Fixture(const std::string& source) {
        machine = nlang::createTargetMachine(nlang::defaultTargetTriple(), 4, error);
        CHECK(machine != nullptr);
        auto buffer = LLVMCreateMemoryBufferWithMemoryRangeCopy(source.data(), source.size(), "pipeline_test");
        char* message = nullptr;
        CHECK(LLVMParseIRInContext(context, buffer, &module, &message) == 0);
        if (message) std::fprintf(stderr, "%s\n", message);
        LLVMDisposeMessage(message);
        if (module && machine) {
            LLVMSetTarget(module, nlang::defaultTargetTriple().c_str());
            const auto layout = LLVMCreateTargetDataLayout(machine);
            LLVMSetModuleDataLayout(module, layout);
            LLVMDisposeTargetData(layout);
        }
    }

    ~Fixture() {
        if (module) LLVMDisposeModule(module);
        if (machine) LLVMDisposeTargetMachine(machine);
        LLVMContextDispose(context);
    }

    std::string ir() const {
        char* text = LLVMPrintModuleToString(module);
        const std::string result = text ? text : "";
        LLVMDisposeMessage(text);
        return result;
    }
};

void testAcecDoesNotTransform() {
    const std::string sources[] = {
        "define i32 @read() { ret i32 7 }",
        "declare void @free(ptr) define void @twice(ptr %data) { call void @free(ptr %data) call void @free(ptr %data) ret void }",
        "define i32 @read() { %value = load i32, ptr null ret i32 %value }",
        "declare ptr @malloc(i64) define void @leaked() { %data = call ptr @malloc(i64 16) ret void }",
        "declare ptr @malloc(i64) declare void @free(ptr) define void @possible(i1 %flag) { %data = call ptr @malloc(i64 16) br i1 %flag, label %release, label %end release: call void @free(ptr %data) br label %end end: ret void }"
    };
    for (const auto& source : sources) {
        Fixture fixture(source);
        const auto before = fixture.ir();
        nlang::Diagnostics diagnostics;
        nlang::runAcec(fixture.module, diagnostics, fixture.error);
        CHECK(before == fixture.ir());
        const auto count = diagnostics.all().size();
        nlang::runAcec(fixture.module, diagnostics, fixture.error);
        CHECK(before == fixture.ir());
        CHECK(diagnostics.all().size() == count);
    }
}

const char* hiddenNull = R"(define i32 @read() {
    %slot = alloca ptr
    store ptr null, ptr %slot
    %address = load ptr, ptr %slot
    %value = load i32, ptr %address
    ret i32 %value
})";

void testCompilerPreparationOwnsNormalization() {
    Fixture fixture(hiddenNull);
    const auto before = fixture.ir();
    nlang::Diagnostics raw;
    CHECK(nlang::runAcec(fixture.module, raw, fixture.error));
    CHECK(before == fixture.ir());
    CHECK(nlang::prepareCompilerIR(fixture.module, fixture.machine, fixture.error));
    CHECK(before != fixture.ir());
    CHECK(fixture.ir().find("load i32, ptr null") != std::string::npos);
    const auto prepared = fixture.ir();
    nlang::Diagnostics checked;
    CHECK(!nlang::runAcec(fixture.module, checked, fixture.error));
    CHECK(prepared == fixture.ir());
    CHECK(checked.hasErrors());
}

void testPrecheckStopsPostProcessing() {
    Fixture fixture(hiddenNull);
    nlang::Diagnostics diagnostics;
    CHECK(!nlang::runBackendPipeline(fixture.module, fixture.machine, {4, true}, diagnostics, fixture.error));
    CHECK(diagnostics.hasErrors());
    CHECK(fixture.ir().find("load i32, ptr null") != std::string::npos);
    CHECK(nlang::verifyLlvmModule(fixture.module, fixture.error));
}


void testLeaksStopBeforeOptimization() {
    const std::string source = "declare ptr @malloc(i64) define void @leaked() { %data = call ptr @malloc(i64 16) ret void }";
    for (int level = 0; level <= 4; ++level) {
        Fixture enabled(source);
        nlang::Diagnostics diagnostics;
        CHECK(!nlang::runBackendPipeline(enabled.module, enabled.machine, {level, true}, diagnostics, enabled.error));
        CHECK(diagnostics.hasErrors());
        bool leak = false;
        for (const auto& diagnostic : diagnostics.all())
            leak = leak || (diagnostic.stage == nlang::Stage::ACEC && diagnostic.section == 2 && diagnostic.code == 9);
        CHECK(leak);
        CHECK(enabled.ir().find("call ptr @malloc") != std::string::npos);
        Fixture disabled(source);
        nlang::Diagnostics unchecked;
        CHECK(nlang::runBackendPipeline(disabled.module, disabled.machine, {level, false}, unchecked, disabled.error));
        CHECK(unchecked.all().empty());
    }
}

void testTerminatingPathsDoNotBecomeLeaks() {
    const std::string source = R"(
        declare ptr @malloc(i64)
        declare void @free(ptr)
        declare void @exit(i32)
        define void @stop_on_failure(i1 %failed) {
            br i1 %failed, label %failure, label %success
        failure: call void @exit(i32 4) unreachable
        success: ret void
        }
        define void @safe(i1 %failed) {
            %data = call ptr @malloc(i64 4)
            %missing = icmp eq ptr %data, null
            br i1 %missing, label %done, label %body
        body:
            store volatile i32 42, ptr %data
            call void @stop_on_failure(i1 %failed)
            call void @free(ptr %data)
            br label %done
        done: ret void
        }
    )";
    for (int level = 0; level <= 4; ++level) {
        Fixture enabled(source);
        Fixture disabled(source);
        nlang::Diagnostics checked;
        nlang::Diagnostics unchecked;
        CHECK(nlang::runBackendPipeline(enabled.module, enabled.machine, {level, true}, checked, enabled.error));
        CHECK(checked.all().empty());
        CHECK(nlang::runBackendPipeline(disabled.module, disabled.machine, {level, false}, unchecked, disabled.error));
        CHECK(enabled.ir() == disabled.ir());
    }
}

void testPostProcessingIsIndependent() {
    for (int level = 0; level <= 4; ++level) {
        Fixture fixture("define i32 @calculate(i32 %value) { %sum = add i32 %value, 0 ret i32 %sum }");
        const auto before = fixture.ir();
        CHECK(nlang::runPostProcessing(fixture.module, fixture.machine, level, fixture.error));
        CHECK(nlang::verifyLlvmModule(fixture.module, fixture.error));
        if (level == 0) CHECK(before == fixture.ir());
        else CHECK(fixture.ir().find("add i32") == std::string::npos);
    }
}

void testAcecDoesNotChangeOptimizationResult() {
    const std::string source = "define i32 @calculate(i32 %value) { %sum = add i32 %value, 0 ret i32 %sum }";
    Fixture enabled(source);
    Fixture disabled(source);
    nlang::Diagnostics enabledDiagnostics;
    nlang::Diagnostics disabledDiagnostics;
    CHECK(nlang::runBackendPipeline(enabled.module, enabled.machine, {4, true}, enabledDiagnostics, enabled.error));
    CHECK(nlang::runBackendPipeline(disabled.module, disabled.machine, {4, false}, disabledDiagnostics, disabled.error));
    CHECK(enabled.ir() == disabled.ir());
}

void testFailuresAreClosed() {
    Fixture fixture(hiddenNull);
    const auto before = fixture.ir();
    CHECK(!nlang::runPostProcessing(fixture.module, fixture.machine, 5, fixture.error));
    CHECK(before == fixture.ir());
    CHECK(!nlang::runPostProcessing(fixture.module, nullptr, 4, fixture.error));
    CHECK(before == fixture.ir());
    nlang::Diagnostics diagnostics;
    CHECK(!nlang::runBackendPipeline(fixture.module, fixture.machine, {-1, true}, diagnostics, fixture.error));
    CHECK(before == fixture.ir());
    diagnostics.error(nlang::Stage::ForwardCheck, 2, 2, "existing error");
    CHECK(!nlang::runBackendPipeline(fixture.module, fixture.machine, {4, true}, diagnostics, fixture.error));
    CHECK(before == fixture.ir());
    CHECK(!nlang::verifyLlvmModule(nullptr, fixture.error));
    nlang::Diagnostics empty;
    CHECK(!nlang::runAcec(nullptr, empty, fixture.error));
    CHECK(empty.hasErrors());
}

void testInvalidIrIsNotTransformed() {
    Fixture fixture("define i32 @read() { ret i32 7 }");
    auto function = LLVMGetNamedFunction(fixture.module, "read");
    auto instruction = LLVMGetFirstInstruction(LLVMGetFirstBasicBlock(function));
    LLVMSetOperand(instruction, 0, LLVMConstInt(LLVMInt64TypeInContext(fixture.context), 7, false));
    const auto before = fixture.ir();
    CHECK(!nlang::runPostProcessing(fixture.module, fixture.machine, 4, fixture.error));
    CHECK(before == fixture.ir());
    nlang::Diagnostics diagnostics;
    CHECK(!nlang::runAcec(fixture.module, diagnostics, fixture.error));
    CHECK(before == fixture.ir());
}

}

int main() {
    testAcecDoesNotTransform();
    testCompilerPreparationOwnsNormalization();
    testPrecheckStopsPostProcessing();
    testLeaksStopBeforeOptimization();
    testTerminatingPathsDoNotBecomeLeaks();
    testPostProcessingIsIndependent();
    testAcecDoesNotChangeOptimizationResult();
    testFailuresAreClosed();
    testInvalidIrIsNotTransformed();
    if (failures) { std::fprintf(stderr, "%d check(s) failed\n", failures); return 1; }
    std::puts("All pipeline boundary tests passed");
    return 0;
}
