// --==:: N Language. ::==--
// Module: N -> Compiler -> ACEC

#include "nlang/acec/acec.h"
#include "nlang/llvm/verify.h"
#include "leaks.h"

#include <llvm-c/Target.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nlang {
namespace {

LLVMValueRef pointerBase(LLVMValueRef value) {
    for (unsigned depth = 0; value != nullptr && depth < 64; ++depth) {
        if (LLVMIsAInstruction(value) == nullptr && LLVMIsAConstantExpr(value) == nullptr) return value;
        const auto opcode = LLVMIsAInstruction(value) ? LLVMGetInstructionOpcode(value) : LLVMGetConstOpcode(value);
        if (opcode != LLVMGetElementPtr && opcode != LLVMBitCast && opcode != LLVMAddrSpaceCast) return value;
        value = LLVMGetOperand(value, 0);
    }
    return value;
}

std::string calledName(LLVMValueRef instruction) {
    if (LLVMGetInstructionOpcode(instruction) != LLVMCall) return {};
    const auto function = pointerBase(LLVMGetCalledValue(instruction));
    return LLVMIsAFunction(function) ? LLVMGetValueName(function) : "";
}

std::unordered_set<LLVMBasicBlockRef> reachableBlocks(LLVMValueRef function) {
    std::unordered_set<LLVMBasicBlockRef> reachable;
    std::vector<LLVMBasicBlockRef> pending;
    if (const auto entry = LLVMGetFirstBasicBlock(function)) pending.push_back(entry);
    while (!pending.empty()) {
        const auto block = pending.back();
        pending.pop_back();
        if (!reachable.insert(block).second) continue;
        const auto terminator = LLVMGetBasicBlockTerminator(block);
        const unsigned count = LLVMGetNumSuccessors(terminator);
        if (LLVMGetInstructionOpcode(terminator) == LLVMBr && count == 2 &&
            LLVMIsAConstantInt(LLVMGetOperand(terminator, 0))) {
            const auto condition = LLVMConstIntGetZExtValue(LLVMGetOperand(terminator, 0));
            pending.push_back(LLVMGetSuccessor(terminator, condition ? 0 : 1));
        } else {
            for (unsigned index = 0; index < count; ++index)
                pending.push_back(LLVMGetSuccessor(terminator, index));
        }
    }
    return reachable;
}

using Locks = std::unordered_set<LLVMValueRef>;

std::unordered_map<LLVMBasicBlockRef, Locks> freedEntries(LLVMValueRef function, bool possible = false) {
    std::vector<LLVMBasicBlockRef> blocks;
    std::unordered_map<LLVMBasicBlockRef, std::vector<LLVMBasicBlockRef>> predecessors;
    for (auto block = LLVMGetFirstBasicBlock(function); block; block = LLVMGetNextBasicBlock(block)) {
        blocks.push_back(block);
        const auto terminator = LLVMGetBasicBlockTerminator(block);
        for (unsigned index = 0; index < LLVMGetNumSuccessors(terminator); ++index)
            predecessors[LLVMGetSuccessor(terminator, index)].push_back(block);
    }
    std::unordered_map<LLVMBasicBlockRef, Locks> entries;
    std::unordered_map<LLVMBasicBlockRef, Locks> exits;
    for (std::size_t iteration = 0; iteration <= blocks.size() * 2; ++iteration) {
        bool changed = false;
        for (const auto block : blocks) {
            Locks incoming;
            if (block != blocks.front() && !predecessors[block].empty()) {
                if (possible) {
                    for (const auto predecessor : predecessors[block])
                        incoming.insert(exits[predecessor].begin(), exits[predecessor].end());
                } else {
                    incoming = exits[predecessors[block].front()];
                    for (const auto predecessor : predecessors[block]) {
                        for (auto found = incoming.begin(); found != incoming.end();) {
                            if (!exits[predecessor].count(*found)) found = incoming.erase(found);
                            else ++found;
                        }
                    }
                }
            }
            entries[block] = incoming;
            for (auto instruction = LLVMGetFirstInstruction(block); instruction; instruction = LLVMGetNextInstruction(instruction)) {
                const auto name = calledName(instruction);
                if (name == "free" && LLVMGetNumArgOperands(instruction) == 1) {
                    const auto pointer = pointerBase(LLVMGetArgOperand(instruction, 0));
                    if (!LLVMIsNull(pointer)) incoming.insert(pointer);
                }
                if (name == "malloc" || name == "calloc" || name == "realloc") incoming.erase(instruction);
            }
            if (exits[block] != incoming) { exits[block] = std::move(incoming); changed = true; }
        }
        if (!changed) break;
    }
    return entries;
}

void updateLocks(LLVMValueRef instruction, Locks& locks) {
    const auto name = calledName(instruction);
    if (LLVMGetInstructionOpcode(instruction) != LLVMCall || LLVMGetNumArgOperands(instruction) == 0) return;
    const auto object = pointerBase(LLVMGetArgOperand(instruction, 0));
    if (name == "pthread_mutex_lock" || name == "mtx_lock" || name == "EnterCriticalSection") locks.insert(object);
    if (name == "pthread_mutex_unlock" || name == "mtx_unlock" || name == "LeaveCriticalSection") locks.erase(object);
}

std::unordered_map<LLVMBasicBlockRef, Locks> lockEntries(LLVMValueRef function) {
    std::vector<LLVMBasicBlockRef> blocks;
    std::unordered_map<LLVMBasicBlockRef, std::vector<LLVMBasicBlockRef>> predecessors;
    for (auto block = LLVMGetFirstBasicBlock(function); block; block = LLVMGetNextBasicBlock(block)) {
        blocks.push_back(block);
        const auto terminator = LLVMGetBasicBlockTerminator(block);
        for (unsigned index = 0; index < LLVMGetNumSuccessors(terminator); ++index)
            predecessors[LLVMGetSuccessor(terminator, index)].push_back(block);
    }
    std::unordered_map<LLVMBasicBlockRef, Locks> entries;
    std::unordered_map<LLVMBasicBlockRef, Locks> exits;
    for (std::size_t iteration = 0; iteration <= blocks.size() * 2; ++iteration) {
        bool changed = false;
        for (const auto block : blocks) {
            Locks incoming;
            if (block != blocks.front() && !predecessors[block].empty()) {
                incoming = exits[predecessors[block].front()];
                for (const auto predecessor : predecessors[block]) {
                    for (auto found = incoming.begin(); found != incoming.end();) {
                        if (!exits[predecessor].count(*found)) found = incoming.erase(found);
                        else ++found;
                    }
                }
            }
            entries[block] = incoming;
            for (auto instruction = LLVMGetFirstInstruction(block); instruction; instruction = LLVMGetNextInstruction(instruction))
                updateLocks(instruction, incoming);
            if (exits[block] != incoming) { exits[block] = std::move(incoming); changed = true; }
        }
        if (!changed) break;
    }
    return entries;
}

class AcecChecker {
public:
    AcecChecker(LLVMModuleRef module, Diagnostics& diagnostics)
        : module_(module), diagnostics_(diagnostics), layout_(LLVMCreateTargetData(LLVMGetDataLayoutStr(module))) {}

    ~AcecChecker() { LLVMDisposeTargetData(layout_); }

    void run() {
        std::vector<LLVMValueRef> pending;
        for (auto function = LLVMGetFirstFunction(module_); function; function = LLVMGetNextFunction(function)) {
            const auto reachable = reachableBlocks(function);
            for (auto block = LLVMGetFirstBasicBlock(function); block; block = LLVMGetNextBasicBlock(block)) {
                if (!reachable.count(block)) continue;
                for (auto instruction = LLVMGetFirstInstruction(block); instruction; instruction = LLVMGetNextInstruction(instruction)) {
                    const auto name = calledName(instruction);
                    const unsigned position = name == "thrd_create" ? 1 : 2;
                    if ((name == "pthread_create" || name == "CreateThread" || name == "thrd_create") &&
                        LLVMGetNumArgOperands(instruction) > position) {
                        const auto callback = pointerBase(LLVMGetArgOperand(instruction, position));
                        if (LLVMIsAFunction(callback) && !LLVMIsDeclaration(callback)) {
                            if (workers_.insert(callback).second) pending.push_back(callback);
                            for (auto parameter = LLVMGetFirstParam(callback); parameter; parameter = LLVMGetNextParam(parameter))
                                if (LLVMGetTypeKind(LLVMTypeOf(parameter)) == LLVMPointerTypeKind) sharedParameters_.insert(parameter);
                        }
                        else if (LLVMIsNull(callback)) report(function, 3, 1, "null thread entry point", false);
                    }
                }
            }
        }
        while (!pending.empty()) {
            const auto function = pending.back();
            pending.pop_back();
            const auto reachable = reachableBlocks(function);
            for (auto block = LLVMGetFirstBasicBlock(function); block; block = LLVMGetNextBasicBlock(block)) {
                if (!reachable.count(block)) continue;
                for (auto instruction = LLVMGetFirstInstruction(block); instruction; instruction = LLVMGetNextInstruction(instruction)) {
                    if (LLVMGetInstructionOpcode(instruction) != LLVMCall) continue;
                    const auto called = pointerBase(LLVMGetCalledValue(instruction));
                    if (LLVMIsAFunction(called) && !LLVMIsDeclaration(called)) {
                        bool changed = workers_.insert(called).second;
                        unsigned index = 0;
                        for (auto parameter = LLVMGetFirstParam(called); parameter;
                             parameter = LLVMGetNextParam(parameter), ++index) {
                            if (index >= LLVMGetNumArgOperands(instruction)) break;
                            const auto argument = pointerBase(LLVMGetArgOperand(instruction, index));
                            const bool shared = sharedParameters_.count(argument) ||
                                (LLVMIsAGlobalVariable(argument) && !LLVMIsGlobalConstant(argument) && !LLVMIsThreadLocal(argument));
                            if (shared && LLVMGetTypeKind(LLVMTypeOf(parameter)) == LLVMPointerTypeKind)
                                changed = sharedParameters_.insert(parameter).second || changed;
                        }
                        if (changed) pending.push_back(called);
                    }
                }
            }
        }
        for (auto function = LLVMGetFirstFunction(module_); function; function = LLVMGetNextFunction(function))
            checkFunction(function);
    }

private:
    void report(LLVMValueRef function, unsigned section, unsigned code,
                const std::string& message, bool warning) {
        const std::string text = "'" + std::string(LLVMGetValueName(function)) + "': " + message;
        for (const auto& previous : diagnostics_.all())
            if (previous.stage == Stage::ACEC && previous.section == section && previous.code == code && previous.message == text) return;
        if (warning) diagnostics_.warn(Stage::ACEC, section, code, text);
        else diagnostics_.error(Stage::ACEC, section, code, text);
    }

    std::optional<std::uint64_t> size(LLVMTypeRef type) const {
        if (!LLVMTypeIsSized(type)) return {};
        return LLVMABISizeOfType(layout_, type);
    }

    std::optional<std::int64_t> pointerOffset(LLVMValueRef value, unsigned depth = 0) const {
        if (depth >= 64) return {};
        if (!LLVMIsAInstruction(value) && !LLVMIsAConstantExpr(value)) return 0;
        const auto opcode = LLVMIsAInstruction(value) ? LLVMGetInstructionOpcode(value) : LLVMGetConstOpcode(value);
        if (opcode == LLVMBitCast || opcode == LLVMAddrSpaceCast) return pointerOffset(LLVMGetOperand(value, 0), depth + 1);
        if (opcode != LLVMGetElementPtr) return 0;
        auto offset = pointerOffset(LLVMGetOperand(value, 0), depth + 1);
        auto type = LLVMGetGEPSourceElementType(value);
        for (int index = 1; index < LLVMGetNumOperands(value); ++index) {
            const auto operand = LLVMGetOperand(value, index);
            if (!offset || !LLVMIsAConstantInt(operand) || LLVMGetIntTypeWidth(LLVMTypeOf(operand)) > 64) return {};
            const auto position = LLVMConstIntGetSExtValue(operand);
            if (index != 1 && LLVMGetTypeKind(type) == LLVMStructTypeKind) {
                if (position < 0 || static_cast<unsigned long long>(position) >= LLVMCountStructElementTypes(type)) return {};
                const auto delta = LLVMOffsetOfElement(layout_, type, static_cast<unsigned>(position));
                if (delta > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ||
                    *offset > std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(delta)) return {};
                *offset += static_cast<std::int64_t>(delta);
                type = LLVMStructGetTypeAtIndex(type, static_cast<unsigned>(position));
                continue;
            }
            if (index != 1) {
                const auto kind = LLVMGetTypeKind(type);
                if (kind != LLVMArrayTypeKind && kind != LLVMVectorTypeKind) return {};
                type = LLVMGetElementType(type);
            }
            const auto stride = size(type);
            if (!stride || *stride == 0 || *stride > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return {};
            const auto scale = static_cast<std::int64_t>(*stride);
            if (position > std::numeric_limits<std::int64_t>::max() / scale || position < std::numeric_limits<std::int64_t>::min() / scale) return {};
            const auto delta = position * scale;
            if ((delta > 0 && *offset > std::numeric_limits<std::int64_t>::max() - delta) ||
                (delta < 0 && *offset < std::numeric_limits<std::int64_t>::min() - delta)) return {};
            *offset += delta;
        }
        return offset;
    }

    std::optional<std::uint64_t> extent(LLVMValueRef pointer) const {
        if (LLVMIsAGlobalVariable(pointer)) return size(LLVMGlobalGetValueType(pointer));
        if (LLVMIsACallInst(pointer)) {
            const auto name = calledName(pointer);
            const auto constant = [](LLVMValueRef value) -> std::optional<std::uint64_t> {
                if (!LLVMIsAConstantInt(value) || LLVMGetIntTypeWidth(LLVMTypeOf(value)) > 64) return {};
                return LLVMConstIntGetZExtValue(value);
            };
            if (name == "malloc" && LLVMGetNumArgOperands(pointer) == 1)
                return constant(LLVMGetArgOperand(pointer, 0));
            if (name == "realloc" && LLVMGetNumArgOperands(pointer) == 2)
                return constant(LLVMGetArgOperand(pointer, 1));
            if (name == "calloc" && LLVMGetNumArgOperands(pointer) == 2) {
                const auto count = constant(LLVMGetArgOperand(pointer, 0));
                const auto bytes = constant(LLVMGetArgOperand(pointer, 1));
                if (count && bytes && (*bytes == 0 || *count <= std::numeric_limits<std::uint64_t>::max() / *bytes))
                    return *count * *bytes;
            }
        }
        if (LLVMIsAAllocaInst(pointer)) {
            const auto bytes = size(LLVMGetAllocatedType(pointer));
            const auto count = LLVMGetOperand(pointer, 0);
            if (!bytes || !LLVMIsAConstantInt(count) || LLVMGetIntTypeWidth(LLVMTypeOf(count)) > 64) return {};
            const auto amount = LLVMConstIntGetZExtValue(count);
            if (*bytes != 0 && amount <= std::numeric_limits<std::uint64_t>::max() / *bytes) return amount * *bytes;
        }
        return {};
    }

    void checkAccess(LLVMValueRef function, LLVMValueRef argument,
                     std::optional<std::uint64_t> bytes, const Locks& freed, const Locks& possiblyFreed) {
        if (bytes && *bytes == 0) return;
        const auto pointer = pointerBase(argument);
        if (LLVMIsNull(pointer)) report(function, 2, 4, "null pointer memory access", false);
        if (freed.count(pointer)) report(function, 2, 5, "memory access after free", false);
        else if (possiblyFreed.count(pointer))
            report(function, 2, 8, "memory may have been released on another control-flow path", true);
        const auto offset = pointerOffset(argument);
        const auto capacity = extent(pointer);
        if (bytes && offset && capacity &&
            (*offset < 0 || *bytes > *capacity || static_cast<std::uint64_t>(*offset) > *capacity - *bytes))
            report(function, 2, 6, "memory access exceeds known LLVM object bounds", false);
    }

    void checkFunction(LLVMValueRef function) {
        if (LLVMIsDeclaration(function)) return;
        const bool worker = workers_.count(function) != 0;
        const auto reachable = reachableBlocks(function);
        const auto entries = lockEntries(function);
        const auto releases = freedEntries(function);
        const auto possibleReleases = freedEntries(function, true);
        for (auto block = LLVMGetFirstBasicBlock(function); block; block = LLVMGetNextBasicBlock(block)) {
            if (!reachable.count(block)) continue;
            auto freed = releases.at(block);
            auto possiblyFreed = possibleReleases.at(block);
            Locks locks = entries.at(block);
            for (auto instruction = LLVMGetFirstInstruction(block); instruction; instruction = LLVMGetNextInstruction(instruction)) {
                const auto opcode = LLVMGetInstructionOpcode(instruction);
                const auto name = calledName(instruction);
                if (name == "free" && LLVMGetNumArgOperands(instruction) == 1) {
                    const auto argument = LLVMGetArgOperand(instruction, 0);
                    const auto pointer = pointerBase(argument);
                    if (!LLVMIsNull(pointer)) {
                        if (LLVMIsAAllocaInst(pointer) || LLVMIsAGlobalVariable(pointer))
                            report(function, 2, 1, "free of non-heap storage", false);
                        const auto offset = pointerOffset(argument);
                        if (offset && *offset != 0) report(function, 2, 7, "free of an interior allocation pointer", false);
                        if (possiblyFreed.count(pointer)) report(function, 2, 2, "possible double free through an allocation alias", true);
                        freed.insert(pointer);
                        possiblyFreed.insert(pointer);
                    }
                }
                if (name == "malloc" || name == "calloc" || name == "realloc") {
                    freed.erase(instruction);
                    possiblyFreed.erase(instruction);
                }
                if (opcode == LLVMRet && LLVMGetNumOperands(instruction) == 1 &&
                    LLVMIsAAllocaInst(pointerBase(LLVMGetOperand(instruction, 0))))
                    report(function, 2, 3, "returned pointer refers to stack storage", false);
                const bool memory = opcode == LLVMLoad || opcode == LLVMStore || opcode == LLVMAtomicRMW || opcode == LLVMAtomicCmpXchg;
                if (memory) {
                    const unsigned pointerIndex = opcode == LLVMStore ? 1 : 0;
                    const auto argument = LLVMGetOperand(instruction, pointerIndex);
                    const auto pointer = pointerBase(argument);
                    const bool atomic = opcode == LLVMAtomicRMW || opcode == LLVMAtomicCmpXchg ||
                        LLVMGetOrdering(instruction) != LLVMAtomicOrderingNotAtomic;
                    const auto type = opcode == LLVMLoad ? LLVMTypeOf(instruction) : LLVMTypeOf(LLVMGetOperand(instruction, opcode == LLVMStore ? 0 : 1));
                    const auto bytes = size(type);
                    checkAccess(function, argument, bytes, freed, possiblyFreed);
                    if (atomic) {
                        const auto alignment = LLVMGetAlignment(instruction);
                        if (bytes && alignment != 0 && alignment < *bytes)
                            report(function, 3, 2, "under-aligned atomic access requires target-specific lowering", true);
                        if (worker && LLVMIsAtomicSingleThread(instruction))
                            report(function, 3, 3, "singlethread atomics do not synchronize worker CPUs", true);
                    } else if (worker && locks.empty() && (sharedParameters_.count(pointer) ||
                        (LLVMIsAGlobalVariable(pointer) && !LLVMIsGlobalConstant(pointer) && !LLVMIsThreadLocal(pointer)))) {
                        const bool isVolatile = LLVMGetVolatile(instruction) != 0;
                        report(function, 3, 4, isVolatile ?
                            "volatile access to shared storage is not thread synchronization" :
                            "ordinary access to shared storage without a proven mutex; potential data race", true);
                    }
                }
                const bool copy = name.rfind("llvm.memcpy.", 0) == 0 || name.rfind("llvm.memmove.", 0) == 0;
                const bool set = name.rfind("llvm.memset.", 0) == 0;
                if ((copy || set) && LLVMGetNumArgOperands(instruction) >= 3) {
                    const auto count = LLVMGetArgOperand(instruction, 2);
                    std::optional<std::uint64_t> bytes;
                    if (LLVMIsAConstantInt(count) && LLVMGetIntTypeWidth(LLVMTypeOf(count)) <= 64)
                        bytes = LLVMConstIntGetZExtValue(count);
                    checkAccess(function, LLVMGetArgOperand(instruction, 0), bytes, freed, possiblyFreed);
                    if (copy) checkAccess(function, LLVMGetArgOperand(instruction, 1), bytes, freed, possiblyFreed);
                }
                if ((name == "fork" || name == "vfork") && (worker || !locks.empty()))
                    report(function, 3, 5, "process creation from a worker or while holding a mutex requires an async-signal-safe child path", true);
                if (worker && opcode == LLVMFence && LLVMIsAtomicSingleThread(instruction))
                    report(function, 3, 3, "singlethread fence does not synchronize worker CPUs", true);
                updateLocks(instruction, locks);
            }
        }
    }

    LLVMModuleRef module_;
    Diagnostics& diagnostics_;
    LLVMTargetDataRef layout_;
    std::unordered_set<LLVMValueRef> workers_;
    std::unordered_set<LLVMValueRef> sharedParameters_;
};

}

bool runAcec(LLVMModuleRef module, Diagnostics& diagnostics, std::string& error) {
    if (!verifyLlvmModule(module, error)) {
        diagnostics.error(Stage::ACEC, 1, 1, error);
        return false;
    }
    const auto errors = diagnostics.errorCount();
    AcecChecker(module, diagnostics).run();
    checkMemoryLeaks(module, diagnostics);
    if (diagnostics.errorCount() != errors) { error = "ACEC memory verification failed"; return false; }
    return true;
}

}
