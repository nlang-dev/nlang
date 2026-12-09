// --==:: N Language. ::==--
// Module: N -> Tests -> Unit -> acec_test

#include "nlang/acec/acec.h"

#include <llvm-c/IRReader.h>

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
    nlang::Diagnostics diagnostics;

    explicit Fixture(const std::string& text) {
        const std::string source = "target datalayout = \"e-m:e-i64:64-i128:128-n32:64-S128\"\n" + text;
        auto buffer = LLVMCreateMemoryBufferWithMemoryRangeCopy(source.data(), source.size(), "acec_test");
        char* message = nullptr;
        const bool parsed = LLVMParseIRInContext(context, buffer, &module, &message) == 0;
        if (!parsed) std::fprintf(stderr, "%s\n", message ? message : "IR parse failed");
        LLVMDisposeMessage(message);
        CHECK(parsed);
    }

    ~Fixture() {
        if (module) LLVMDisposeModule(module);
        LLVMContextDispose(context);
    }

    bool check() {
        if (!module) return false;
        char* original = LLVMPrintModuleToString(module);
        const std::string before = original ? original : "";
        LLVMDisposeMessage(original);
        std::string error;
        const bool result = nlang::runAcec(module, diagnostics, error);
        char* checked = LLVMPrintModuleToString(module);
        CHECK(before == (checked ? checked : ""));
        LLVMDisposeMessage(checked);
        return result;
    }

    bool has(unsigned section, unsigned code) const {
        for (const auto& diagnostic : diagnostics.all())
            if (diagnostic.stage == nlang::Stage::ACEC && diagnostic.section == section && diagnostic.code == code) return true;
        return false;
    }
};

void testMemory() {
    Fixture unreachable(R"(define i32 @read() { br i1 false, label %dead, label %live
        dead: %value = load i32, ptr null ret i32 %value
        live: ret i32 0 })");
    CHECK(unreachable.check());
    CHECK(unreachable.diagnostics.warningCount() == 0);

    Fixture nullAccess("define i32 @read() { %value = load i32, ptr null ret i32 %value }");
    CHECK(!nullAccess.check());
    CHECK(nullAccess.has(2, 4));

    Fixture stack(R"(declare void @free(ptr)
        define void @release() { %local = alloca i32 call void @free(ptr %local) ret void })");
    CHECK(!stack.check());
    CHECK(stack.has(2, 1));

    Fixture returned("define ptr @escape() { %local = alloca i32 ret ptr %local }");
    CHECK(!returned.check());
    CHECK(returned.has(2, 3));

    Fixture freed(R"(declare void @free(ptr)
        define i32 @read(ptr %data) {
        call void @free(ptr %data) %value = load i32, ptr %data ret i32 %value })");
    CHECK(!freed.check());
    CHECK(freed.has(2, 5));

    Fixture twice(R"(declare void @free(ptr)
        define void @release(ptr %data) {
        call void @free(ptr %data) %alias = getelementptr i8, ptr %data, i64 0
        call void @free(ptr %alias) ret void })");
    CHECK(twice.check());
    CHECK(twice.has(2, 2));

    Fixture separatePaths(R"(declare void @free(ptr)
        define void @release(ptr %data, i1 %flag) {
        br i1 %flag, label %first, label %second
        first: call void @free(ptr %data) ret void
        second: call void @free(ptr %data) ret void })");
    CHECK(separatePaths.check());
    CHECK(separatePaths.diagnostics.warningCount() == 0);

    Fixture freeNull("declare void @free(ptr) define void @run() { call void @free(ptr null) call void @free(ptr null) ret void }");
    CHECK(freeNull.check());

    Fixture bounds(R"(define i32 @read() { %array = alloca [4 x i32]
        %pointer = getelementptr [4 x i32], ptr %array, i64 0, i64 4
        %value = load i32, ptr %pointer ret i32 %value })");
    CHECK(!bounds.check());
    CHECK(bounds.has(2, 6));

    Fixture validBounds(R"(define i32 @read() { %array = alloca [4 x i32]
        %pointer = getelementptr [4 x i32], ptr %array, i64 0, i64 3
        store i32 42, ptr %pointer %value = load i32, ptr %pointer ret i32 %value })");
    CHECK(validBounds.check());

    Fixture maybeFreed(R"(declare void @free(ptr)
        define i32 @read(ptr %data, i1 %condition) {
        br i1 %condition, label %release, label %read
        release: call void @free(ptr %data) br label %read
        read: %value = load i32, ptr %data ret i32 %value })");
    CHECK(maybeFreed.check());
    CHECK(maybeFreed.has(2, 8));

    Fixture acrossBlocks(R"(declare void @free(ptr)
        define i32 @read(ptr %data) { call void @free(ptr %data) br label %next
        next: %value = load i32, ptr %data ret i32 %value })");
    CHECK(!acrossBlocks.check());
    CHECK(acrossBlocks.has(2, 5));
}

void testHeapAndIntrinsics() {
    Fixture heap(R"(declare ptr @malloc(i64)
        define i32 @read() { %data = call ptr @malloc(i64 4)
        %end = getelementptr i32, ptr %data, i64 1
        %value = load i32, ptr %end ret i32 %value })");
    CHECK(!heap.check());
    CHECK(heap.has(2, 6));

    Fixture copy(R"(declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1)
        define void @copy() { %destination = alloca [4 x i8] %source = alloca [8 x i8]
        call void @llvm.memcpy.p0.p0.i64(ptr %destination, ptr %source, i64 8, i1 false) ret void })");
    CHECK(!copy.check());
    CHECK(copy.has(2, 6));

    Fixture emptyCopy(R"(declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)
        define void @empty() { call void @llvm.memset.p0.i64(ptr null, i8 0, i64 0, i1 false) ret void })");
    CHECK(emptyCopy.check());
}

std::string workerModule(const std::string& body, const std::string& declarations = "") {
    return R"(@shared = global i32 0
        @mutex = global i64 0
        declare i32 @pthread_create(ptr, ptr, ptr, ptr)
        declare i32 @pthread_mutex_lock(ptr)
        declare i32 @pthread_mutex_unlock(ptr)
    )" + declarations + "\ndefine ptr @worker(ptr %data) {\n" + body + R"(
        }
        define i32 @main() {
        %thread = alloca i64
        %result = call i32 @pthread_create(ptr %thread, ptr null, ptr @worker, ptr @shared)
        ret i32 0 })";
}

void testWorkers() {
    Fixture ordinary(workerModule("store i32 1, ptr @shared ret ptr null"));
    CHECK(ordinary.check());
    CHECK(ordinary.has(3, 4));

    Fixture parameter(workerModule("store i32 1, ptr %data ret ptr null"));
    CHECK(parameter.check());
    CHECK(parameter.has(3, 4));

    Fixture propagated(workerModule("call void @write(ptr %data) ret ptr null",
        "define void @write(ptr %pointer) { store i32 1, ptr %pointer ret void }"));
    CHECK(propagated.check());
    CHECK(propagated.has(3, 4));

    Fixture process(workerModule(R"(%lock = call i32 @pthread_mutex_lock(ptr @mutex)
        %child = call i32 @fork() ret ptr null)", "declare i32 @fork()"));
    CHECK(process.check());
    CHECK(process.has(3, 5));

    Fixture volatileAccess(workerModule("store volatile i32 1, ptr @shared ret ptr null"));
    CHECK(volatileAccess.check());
    CHECK(volatileAccess.has(3, 4));

    Fixture atomic(workerModule("store atomic i32 1, ptr @shared release, align 4 ret ptr null"));
    CHECK(atomic.check());
    CHECK(atomic.diagnostics.warningCount() == 0);

    Fixture singleThread(workerModule("store atomic i32 1, ptr @shared syncscope(\"singlethread\") release, align 4 ret ptr null"));
    CHECK(singleThread.check());
    CHECK(singleThread.has(3, 3));

    Fixture fence(workerModule("fence syncscope(\"singlethread\") seq_cst ret ptr null"));
    CHECK(fence.check());
    CHECK(fence.has(3, 3));

    Fixture locked(workerModule(R"(%lock = call i32 @pthread_mutex_lock(ptr @mutex)
        store i32 1, ptr @shared
        %unlock = call i32 @pthread_mutex_unlock(ptr @mutex)
        ret ptr null)"));
    CHECK(locked.check());
    CHECK(locked.diagnostics.warningCount() == 0);

    Fixture conditionalLock(workerModule(R"(%condition = icmp eq ptr %data, null
        br i1 %condition, label %first, label %merge
        first: %lock = call i32 @pthread_mutex_lock(ptr @mutex) br label %merge
        merge: store i32 1, ptr @shared ret ptr null)"));
    CHECK(conditionalLock.check());
    CHECK(conditionalLock.has(3, 4));

    Fixture inheritedLock(workerModule(R"(%lock = call i32 @pthread_mutex_lock(ptr @mutex)
        br label %body
        body: store i32 1, ptr @shared
        %unlock = call i32 @pthread_mutex_unlock(ptr @mutex) ret ptr null)"));
    CHECK(inheritedLock.check());
    CHECK(inheritedLock.diagnostics.warningCount() == 0);

    Fixture callback(R"(declare i32 @pthread_create(ptr, ptr, ptr, ptr)
        define i32 @main() { %thread = alloca i64
        %result = call i32 @pthread_create(ptr %thread, ptr null, ptr null, ptr null) ret i32 0 })");
    CHECK(!callback.check());
    CHECK(callback.has(3, 1));
}


const char* heapDeclarations = R"(
    declare ptr @malloc(i64)
    declare ptr @calloc(i64, i64)
    declare ptr @realloc(ptr, i64)
    declare void @free(ptr)
)";

void testLeaks() {
    Fixture leaked(std::string(heapDeclarations) + R"(
        define void @leaked() { %data = call ptr @malloc(i64 16) ret void })");
    CHECK(!leaked.check());
    CHECK(leaked.has(2, 9));
    CHECK(leaked.diagnostics.errorCount() == 1);
    const auto count = leaked.diagnostics.all().size();
    leaked.check();
    CHECK(leaked.diagnostics.all().size() == count);

    Fixture checked(std::string(heapDeclarations) + R"(
        define i32 @checked() { %data = call ptr @malloc(i64 4)
        %failed = icmp eq ptr %data, null
        br i1 %failed, label %failure, label %success
        failure: ret i32 1
        success: store i32 42, ptr %data ret i32 0 })");
    CHECK(!checked.check());
    CHECK(checked.has(2, 9));

    Fixture callocLeak(std::string(heapDeclarations) + R"(
        define void @leaked() { %data = call ptr @calloc(i64 4, i64 8) ret void })");
    CHECK(!callocLeak.check());
    CHECK(callocLeak.has(2, 9));

    Fixture alias(std::string(heapDeclarations) + R"(
        define void @safe() { %data = call ptr @malloc(i64 16)
        %alias = getelementptr i8, ptr %data, i64 0
        call void @free(ptr %alias) ret void })");
    CHECK(alias.check());
    CHECK(alias.diagnostics.all().empty());

    Fixture overwrite(std::string(heapDeclarations) + R"(
        define void @leaked() { %slot = alloca ptr
        %data = call ptr @malloc(i64 16)
        store ptr %data, ptr %slot
        store ptr null, ptr %slot ret void })");
    CHECK(!overwrite.check());
    CHECK(overwrite.has(2, 9));

    Fixture slot(std::string(heapDeclarations) + R"(
        define void @safe() { %slot = alloca ptr
        %data = call ptr @malloc(i64 16) store ptr %data, ptr %slot
        %loaded = load ptr, ptr %slot call void @free(ptr %loaded) ret void })");
    CHECK(slot.check());
    CHECK(slot.diagnostics.all().empty());

    Fixture unreachable(std::string(heapDeclarations) + R"(
        define void @safe() { br i1 false, label %dead, label %live
        dead: %data = call ptr @malloc(i64 16) ret void
        live: ret void })");
    CHECK(unreachable.check());
    CHECK(unreachable.diagnostics.all().empty());

    Fixture allPaths(std::string(heapDeclarations) + R"(
        define void @safe(i1 %flag) { %data = call ptr @malloc(i64 16)
        br i1 %flag, label %first, label %second
        first: call void @free(ptr %data) ret void
        second: %alias = getelementptr i8, ptr %data, i64 0
        call void @free(ptr %alias) ret void })");
    CHECK(allPaths.check());
    CHECK(allPaths.diagnostics.all().empty());

    Fixture onePath(std::string(heapDeclarations) + R"(
        define void @possible(i1 %flag) { %data = call ptr @malloc(i64 16)
        br i1 %flag, label %release, label %finish
        release: call void @free(ptr %data) br label %finish
        finish: ret void })");
    CHECK(onePath.check());
    CHECK(onePath.has(2, 10));
    CHECK(!onePath.has(2, 9));

    Fixture phi(std::string(heapDeclarations) + R"(
        define void @safe(i1 %flag) { br i1 %flag, label %first, label %second
        first: %left = call ptr @malloc(i64 16) br label %join
        second: %right = call ptr @malloc(i64 32) br label %join
        join: %data = phi ptr [ %left, %first ], [ %right, %second ]
        call void @free(ptr %data) ret void })");
    CHECK(phi.check());
    CHECK(phi.diagnostics.all().empty());

    Fixture select(std::string(heapDeclarations) + R"(
        define void @possible(i1 %flag) { %data = call ptr @malloc(i64 16)
        %chosen = select i1 %flag, ptr %data, ptr null
        call void @free(ptr %chosen) ret void })");
    CHECK(select.check());
    CHECK(select.has(2, 10));

    Fixture interior(std::string(heapDeclarations) + R"(
        define void @invalid() { %data = call ptr @malloc(i64 16)
        %middle = getelementptr i8, ptr %data, i64 1
        call void @free(ptr %middle) ret void })");
    CHECK(!interior.check());
    CHECK(interior.has(2, 7));
    CHECK(interior.has(2, 9));

    Fixture dynamicAlias(std::string(heapDeclarations) + R"(
        define void @unknown(i64 %index) { %data = call ptr @malloc(i64 16)
        %alias = getelementptr i8, ptr %data, i64 %index
        call void @free(ptr %alias) ret void })");
    CHECK(dynamicAlias.check());
    CHECK(dynamicAlias.has(2, 10));
    CHECK(!dynamicAlias.has(2, 9));

    Fixture independent(std::string(heapDeclarations) + R"(
        define void @two() { %first = call ptr @malloc(i64 16)
        %second = call ptr @malloc(i64 32)
        call void @free(ptr %first) ret void })");
    CHECK(!independent.check());
    CHECK(independent.diagnostics.errorCount() == 1);
    CHECK(independent.has(2, 9));

    Fixture borrowed(std::string(heapDeclarations) + R"(
        declare i64 @strlen(ptr)
        define i64 @leaked() { %data = call ptr @malloc(i64 16)
        %length = call i64 @strlen(ptr %data) ret i64 %length })");
    CHECK(!borrowed.check());
    CHECK(borrowed.has(2, 9));
}

void testOwnershipTransfers() {
    Fixture returned(std::string(heapDeclarations) + R"(
        define ptr @factory() { %data = call ptr @malloc(i64 16) ret ptr %data })");
    CHECK(returned.check());
    CHECK(returned.diagnostics.all().empty());

    Fixture global(std::string(heapDeclarations) + R"(
        @saved = global ptr null
        define void @publish() { %data = call ptr @malloc(i64 16)
        store ptr %data, ptr @saved ret void })");
    CHECK(global.check());
    CHECK(global.diagnostics.all().empty());

    Fixture aggregate(std::string(heapDeclarations) + R"(
        define { ptr, i64 } @factory() { %data = call ptr @malloc(i64 16)
        %result = insertvalue { ptr, i64 } poison, ptr %data, 0
        ret { ptr, i64 } %result })");
    CHECK(aggregate.check());
    CHECK(aggregate.diagnostics.all().empty());

    Fixture unknown(std::string(heapDeclarations) + R"(
        declare void @take(ptr)
        define void @transfer() { %data = call ptr @malloc(i64 16)
        call void @take(ptr %data) ret void })");
    CHECK(unknown.check());
    CHECK(unknown.diagnostics.all().empty());

    Fixture outParameter(std::string(heapDeclarations) + R"(
        define void @factory(ptr %output) { %data = call ptr @malloc(i64 16)
        store ptr %data, ptr %output ret void })");
    CHECK(outParameter.check());
    CHECK(outParameter.diagnostics.all().empty());

    Fixture nested(std::string(heapDeclarations) + R"(
        define ptr @factory() { %box = alloca ptr
        %data = call ptr @malloc(i64 16) store ptr %data, ptr %box
        %loaded = load ptr, ptr %box ret ptr %loaded })");
    CHECK(nested.check());
    CHECK(nested.diagnostics.all().empty());

    Fixture heapNested(std::string(heapDeclarations) + R"(
        define ptr @factory() { %box = call ptr @malloc(i64 8)
        %data = call ptr @malloc(i64 16) store ptr %data, ptr %box ret ptr %box })");
    CHECK(heapNested.check());
    CHECK(heapNested.diagnostics.all().empty());

    Fixture orphaned(std::string(heapDeclarations) + R"(
        define void @leaked() { %box = call ptr @malloc(i64 8)
        %data = call ptr @malloc(i64 16) store ptr %data, ptr %box
        call void @free(ptr %box) ret void })");
    CHECK(!orphaned.check());
    CHECK(orphaned.has(2, 9));

    Fixture copied(std::string(heapDeclarations) + R"(
        declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1)
        define void @safe() { %source = alloca ptr %destination = alloca ptr
        %data = call ptr @malloc(i64 16) store ptr %data, ptr %source
        call void @llvm.memcpy.p0.p0.i64(ptr %destination, ptr %source, i64 8, i1 false)
        %loaded = load ptr, ptr %destination call void @free(ptr %loaded) ret void })");
    CHECK(copied.check());
    CHECK(copied.diagnostics.all().empty());

    Fixture copiedGlobal(std::string(heapDeclarations) + R"(
        @saved = global ptr null
        declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1)
        define void @safe() { %source = alloca ptr
        %data = call ptr @malloc(i64 16) store ptr %data, ptr %source
        call void @llvm.memcpy.p0.p0.i64(ptr @saved, ptr %source, i64 8, i1 false) ret void })");
    CHECK(copiedGlobal.check());
    CHECK(copiedGlobal.diagnostics.all().empty());

    Fixture unknownMutation(std::string(heapDeclarations) + R"(
        declare void @change(ptr)
        define void @safe() { %slot = alloca ptr
        %data = call ptr @malloc(i64 16) store ptr %data, ptr %slot
        call void @change(ptr %slot) %updated = load ptr, ptr %slot
        call void @free(ptr %updated) ret void })");
    CHECK(unknownMutation.check());
    CHECK(!unknownMutation.has(2, 9));

    Fixture pointerInteger(std::string(heapDeclarations) + R"(
        define i64 @escape() { %data = call ptr @malloc(i64 16)
        %address = ptrtoint ptr %data to i64 ret i64 %address })");
    CHECK(pointerInteger.check());
    CHECK(pointerInteger.diagnostics.all().empty());
}

void testReallocationLeaks() {
    Fixture correct(std::string(heapDeclarations) + R"(
        define void @safe() { %data = call ptr @malloc(i64 16)
        %replacement = call ptr @realloc(ptr %data, i64 32)
        %failed = icmp eq ptr %replacement, null
        br i1 %failed, label %failure, label %success
        failure: call void @free(ptr %data) ret void
        success: call void @free(ptr %replacement) ret void })");
    CHECK(correct.check());
    CHECK(!correct.has(2, 9));
    CHECK(!correct.has(2, 10));
    CHECK(!correct.has(2, 11));

    Fixture loop(std::string(heapDeclarations) + R"(
        define void @safe(i1 %repeat) { %initial = call ptr @malloc(i64 16) br label %loop
        loop: %data = phi ptr [ %initial, %0 ], [ %replacement, %resize ]
        %replacement = call ptr @realloc(ptr %data, i64 32)
        %failed = icmp eq ptr %replacement, null
        br i1 %failed, label %failure, label %resize
        failure: call void @free(ptr %data) ret void
        resize: br i1 %repeat, label %loop, label %finish
        finish: call void @free(ptr %replacement) ret void })");
    CHECK(loop.check());
    CHECK(!loop.has(2, 9));
    CHECK(!loop.has(2, 10));
    CHECK(!loop.has(2, 11));

    Fixture lostOriginal(std::string(heapDeclarations) + R"(
        define void @possible() { %data = call ptr @malloc(i64 16)
        %replacement = call ptr @realloc(ptr %data, i64 32)
        call void @free(ptr %replacement) ret void })");
    CHECK(lostOriginal.check());
    CHECK(lostOriginal.has(2, 10));
    CHECK(!lostOriginal.has(2, 9));

    Fixture lostNew(std::string(heapDeclarations) + R"(
        define void @leaked() { %data = call ptr @malloc(i64 16)
        %replacement = call ptr @realloc(ptr %data, i64 32)
        %failed = icmp eq ptr %replacement, null
        br i1 %failed, label %failure, label %success
        failure: call void @free(ptr %data) ret void
        success: ret void })");
    CHECK(!lostNew.check());
    CHECK(lostNew.has(2, 9));

    Fixture fromNull(std::string(heapDeclarations) + R"(
        define void @safe() { %data = call ptr @realloc(ptr null, i64 32)
        call void @free(ptr %data) ret void })");
    CHECK(fromNull.check());
    CHECK(fromNull.diagnostics.all().empty());

    Fixture zero(std::string(heapDeclarations) + R"(
        define void @unknown() { %data = call ptr @malloc(i64 16)
        %replacement = call ptr @realloc(ptr %data, i64 0) ret void })");
    CHECK(zero.check());
    CHECK(zero.has(2, 11));
    CHECK(!zero.has(2, 9));
}

void testLeakControlFlow() {
    Fixture safeLoop(std::string(heapDeclarations) + R"(
        define void @safe(i1 %repeat) { br label %loop
        loop: %data = call ptr @malloc(i64 16) call void @free(ptr %data)
        br i1 %repeat, label %loop, label %end
        end: ret void })");
    CHECK(safeLoop.check());
    CHECK(!safeLoop.has(2, 9));
    CHECK(!safeLoop.has(2, 10));
    CHECK(!safeLoop.has(2, 11));

    Fixture leakLoop(std::string(heapDeclarations) + R"(
        define void @possible(i1 %repeat) { br label %loop
        loop: %data = call ptr @malloc(i64 16)
        br i1 %repeat, label %loop, label %end
        end: ret void })");
    CHECK(leakLoop.check());
    CHECK(leakLoop.has(2, 10));

    Fixture switchSafe(std::string(heapDeclarations) + R"(
        define void @safe() { %data = call ptr @malloc(i64 16)
        switch i32 2, label %dead [ i32 2, label %release ]
        dead: ret void
        release: call void @free(ptr %data) ret void })");
    CHECK(switchSafe.check());
    CHECK(switchSafe.diagnostics.all().empty());

    Fixture repeatedCondition(std::string(heapDeclarations) + R"(
        define void @safe(i1 %flag) { %data = call ptr @malloc(i64 16)
        br i1 %flag, label %first, label %second
        first: br i1 %flag, label %release, label %impossible
        second: call void @free(ptr %data) ret void
        release: call void @free(ptr %data) ret void
        impossible: ret void })");
    CHECK(repeatedCondition.check());
    CHECK(!repeatedCondition.has(2, 9));
    CHECK(!repeatedCondition.has(2, 10));

    for (const std::string name : {"exit", "_Exit", "_exit", "quick_exit", "abort", "llvm.trap"}) {
        const bool noArgument = name == "abort" || name == "llvm.trap";
        Fixture terminated(std::string(heapDeclarations) + "declare void @" + name +
            (noArgument ? "()" : "(i32)") + R"(
            define void @terminated() { %data = call ptr @malloc(i64 16)
            call void @)" + name + (noArgument ? "()" : "(i32 1)") + " unreachable }");
        CHECK(terminated.check());
        CHECK(terminated.diagnostics.all().empty());
    }

    Fixture returningExit(std::string(heapDeclarations) + R"(
        define void @exit(i32 %code) { ret void }
        define void @leaked() { %data = call ptr @malloc(i64 16)
        call void @exit(i32 0) ret void })");
    CHECK(!returningExit.check());
    CHECK(returningExit.has(2, 9));

    std::string limited = std::string(heapDeclarations) + "define void @limited() { %data = call ptr @malloc(i64 16)\n";
    for (unsigned index = 0; index < 4200; ++index)
        limited += "%value" + std::to_string(index) + " = add i64 1, 1\n";
    limited += "call void @free(ptr %data) ret void }";
    Fixture budget(limited);
    CHECK(budget.check());
    CHECK(budget.has(2, 11));
    CHECK(!budget.has(2, 9));

    std::string manyEdges = std::string(heapDeclarations) + "define void @limited(i32 %flag) { %data = call ptr @malloc(i64 16)\n";
    manyEdges += "switch i32 %flag, label %end [\n";
    for (unsigned index = 0; index < 1200; ++index)
        manyEdges += "i32 " + std::to_string(index) + ", label %end\n";
    manyEdges += "]\nend: call void @free(ptr %data) ret void }";
    Fixture edges(manyEdges);
    CHECK(edges.check());
    CHECK(edges.has(2, 11));
    CHECK(!edges.has(2, 9));
}

void testInvalidOrdering() {
    Fixture invalid(R"(@shared = global i32 0
        define i32 @load() { %value = load atomic i32, ptr @shared seq_cst, align 4 ret i32 %value })");
    if (invalid.module) {
        auto function = LLVMGetNamedFunction(invalid.module, "load");
        LLVMSetOrdering(LLVMGetFirstInstruction(LLVMGetFirstBasicBlock(function)), LLVMAtomicOrderingRelease);
        CHECK(!invalid.check());
        CHECK(invalid.has(1, 1));
    }
}

}

int main() {
    testMemory();
    testHeapAndIntrinsics();
    testWorkers();
    testLeaks();
    testOwnershipTransfers();
    testReallocationLeaks();
    testLeakControlFlow();
    testInvalidOrdering();
    if (failures) { std::fprintf(stderr, "%d check(s) failed\n", failures); return 1; }
    std::puts("All ACEC tests passed");
    return 0;
}
