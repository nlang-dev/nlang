// --==:: N Language. ::==--
// Module: N -> Compiler -> ACEC -> Leaks

#include "leaks.h"

#include <llvm-c/Target.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace nlang {
namespace {

struct Value {
    LLVMValueRef base = nullptr;
    std::int64_t offset = 0;
    bool exact = true;
    bool nonnull = false;
    bool null = false;
    std::optional<std::uint64_t> integer;
    std::vector<LLVMValueRef> members;

    bool operator==(const Value&) const = default;
};

Value integerValue(std::uint64_t integer) {
    Value value;
    value.integer = integer;
    return value;
}

Value nullValue() {
    Value value;
    value.null = true;
    return value;
}

Value pointerValue(LLVMValueRef base, bool nonnull = false) {
    Value value;
    value.base = base;
    value.nonnull = nonnull;
    return value;
}

enum class Ownership { Live, Released, Escaped };
using Address = std::pair<LLVMValueRef, std::int64_t>;

struct Slot {
    Value value;
    std::uint64_t bytes = 0;

    bool operator==(const Slot&) const = default;
};

struct State {
    std::map<LLVMValueRef, Value> values;
    std::map<Address, Slot> memory;
    std::map<LLVMValueRef, Ownership> ownership;
    std::set<LLVMValueRef> escapedStorage;
    bool speculative = false;

    bool operator==(const State&) const = default;
};

struct Work {
    LLVMBasicBlockRef block;
    LLVMBasicBlockRef predecessor;
    LLVMValueRef next;
    State state;
};

struct Allocation {
    LLVMValueRef instruction;
    std::string name;
    bool leaked = false;
    bool definitePath = false;
    bool handled = false;
    bool repeated = false;
};

LLVMValueRef directCallee(LLVMValueRef instruction) {
    if (LLVMGetInstructionOpcode(instruction) != LLVMCall) return nullptr;
    auto callee = LLVMGetCalledValue(instruction);
    for (unsigned depth = 0; depth < 64; ++depth) {
        if (LLVMIsAFunction(callee)) return callee;
        if (!LLVMIsAConstantExpr(callee)) return nullptr;
        const auto opcode = LLVMGetConstOpcode(callee);
        if (opcode != LLVMBitCast && opcode != LLVMAddrSpaceCast) return nullptr;
        callee = LLVMGetOperand(callee, 0);
    }
    return nullptr;
}

std::string callName(LLVMValueRef instruction) {
    const auto callee = directCallee(instruction);
    return callee ? LLVMGetValueName(callee) : "";
}

bool allocator(LLVMValueRef instruction) {
    const auto callee = directCallee(instruction);
    if (!callee || !LLVMIsDeclaration(callee) || LLVMGetTypeKind(LLVMTypeOf(instruction)) != LLVMPointerTypeKind)
        return false;
    const auto name = callName(instruction);
    const unsigned count = LLVMGetNumArgOperands(instruction);
    return (name == "malloc" && count == 1) || (name == "calloc" && count == 2) ||
        (name == "realloc" && count == 2);
}

class LeakChecker {
public:
    LeakChecker(LLVMModuleRef module, Diagnostics& diagnostics)
        : module_(module), diagnostics_(diagnostics), layout_(LLVMCreateTargetData(LLVMGetDataLayoutStr(module))) {}

    ~LeakChecker() { LLVMDisposeTargetData(layout_); }

    void run() {
        for (auto function = LLVMGetFirstFunction(module_); function; function = LLVMGetNextFunction(function))
            if (!LLVMIsDeclaration(function)) checkFunction(function);
    }

private:
    static constexpr std::size_t maxStates = 1024;
    static constexpr std::size_t maxSteps = 100000;
    static constexpr std::size_t maxFacts = 4096;
    static constexpr std::size_t maxRetainedFacts = 65536;
    static constexpr std::size_t maxMembers = 64;

    void report(LLVMValueRef function, unsigned code, const std::string& message, bool warning) {
        const std::string text = "'" + std::string(LLVMGetValueName(function)) + "': " + message;
        for (const auto& previous : diagnostics_.all())
            if (previous.stage == Stage::ACEC && previous.section == 2 && previous.code == code && previous.message == text)
                return;
        if (warning) diagnostics_.warn(Stage::ACEC, 2, code, text);
        else diagnostics_.error(Stage::ACEC, 2, code, text);
    }

    std::optional<std::uint64_t> typeSize(LLVMTypeRef type) const {
        if (!LLVMTypeIsSized(type)) return {};
        return LLVMABISizeOfType(layout_, type);
    }

    std::optional<std::int64_t> gepOffset(LLVMValueRef instruction) const {
        auto type = LLVMGetGEPSourceElementType(instruction);
        std::int64_t offset = 0;
        for (int index = 1; index < LLVMGetNumOperands(instruction); ++index) {
            const auto operand = LLVMGetOperand(instruction, index);
            if (!LLVMIsAConstantInt(operand) || LLVMGetIntTypeWidth(LLVMTypeOf(operand)) > 64) return {};
            const auto position = LLVMConstIntGetSExtValue(operand);
            if (index != 1 && LLVMGetTypeKind(type) == LLVMStructTypeKind) {
                if (position < 0 || static_cast<std::uint64_t>(position) >= LLVMCountStructElementTypes(type)) return {};
                const auto delta = LLVMOffsetOfElement(layout_, type, static_cast<unsigned>(position));
                if (delta > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return {};
                const auto signedDelta = static_cast<std::int64_t>(delta);
                if (offset > std::numeric_limits<std::int64_t>::max() - signedDelta) return {};
                offset += signedDelta;
                type = LLVMStructGetTypeAtIndex(type, static_cast<unsigned>(position));
                continue;
            }
            if (index != 1) {
                const auto kind = LLVMGetTypeKind(type);
                if (kind != LLVMArrayTypeKind && kind != LLVMVectorTypeKind) return {};
                type = LLVMGetElementType(type);
            }
            const auto bytes = typeSize(type);
            if (!bytes || *bytes == 0 || *bytes > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return {};
            const auto stride = static_cast<std::int64_t>(*bytes);
            if (position > std::numeric_limits<std::int64_t>::max() / stride || position < std::numeric_limits<std::int64_t>::min() / stride)
                return {};
            const auto delta = position * stride;
            if ((delta > 0 && offset > std::numeric_limits<std::int64_t>::max() - delta) ||
                (delta < 0 && offset < std::numeric_limits<std::int64_t>::min() - delta)) return {};
            offset += delta;
        }
        return offset;
    }

    Value valueOf(LLVMValueRef operand, const State& state, unsigned depth = 0) const {
        if (depth >= 64) return {};
        const auto found = state.values.find(operand);
        if (found != state.values.end()) return found->second;
        if (LLVMIsAConstantPointerNull(operand)) return nullValue();
        if (LLVMIsAConstantInt(operand) && LLVMGetIntTypeWidth(LLVMTypeOf(operand)) <= 64)
            return integerValue(LLVMConstIntGetZExtValue(operand));
        if (LLVMIsAGlobalVariable(operand) || LLVMIsAAllocaInst(operand)) return pointerValue(operand, true);
        if (LLVMIsAArgument(operand) && LLVMGetTypeKind(LLVMTypeOf(operand)) == LLVMPointerTypeKind)
            return pointerValue(operand);
        if (LLVMIsAConstantExpr(operand)) {
            const auto opcode = LLVMGetConstOpcode(operand);
            if (opcode == LLVMBitCast || opcode == LLVMAddrSpaceCast)
                return valueOf(LLVMGetOperand(operand, 0), state, depth + 1);
            if (opcode == LLVMGetElementPtr) return gepValue(operand, state, depth + 1);
        }
        return {};
    }

    Value gepValue(LLVMValueRef instruction, const State& state, unsigned depth = 0) const {
        auto value = valueOf(LLVMGetOperand(instruction, 0), state, depth + 1);
        const auto delta = gepOffset(instruction);
        if (!value.exact || !delta ||
            (*delta > 0 && value.offset > std::numeric_limits<std::int64_t>::max() - *delta) ||
            (*delta < 0 && value.offset < std::numeric_limits<std::int64_t>::min() - *delta)) {
            value.exact = false;
        } else value.offset += *delta;
        if (value.offset != 0 || !value.exact) value.null = false;
        return value;
    }

    void escape(const Value& value, State& state) const {
        std::vector<LLVMValueRef> pending = value.members;
        if (value.base) pending.push_back(value.base);
        std::set<LLVMValueRef> visited;
        while (!pending.empty()) {
            const auto base = pending.back();
            pending.pop_back();
            if (!visited.insert(base).second) continue;
            const auto found = state.ownership.find(base);
            if (found != state.ownership.end() && found->second == Ownership::Live) found->second = Ownership::Escaped;
            state.escapedStorage.insert(base);
            for (const auto& [address, slot] : state.memory) {
                if (address.first != base) continue;
                if (slot.value.base) pending.push_back(slot.value.base);
                pending.insert(pending.end(), slot.value.members.begin(), slot.value.members.end());
            }
        }
    }

    bool local(const Value& pointer, const State& state) const {
        if (!pointer.base || state.escapedStorage.count(pointer.base)) return false;
        if (LLVMIsAAllocaInst(pointer.base)) return true;
        const auto found = state.ownership.find(pointer.base);
        return found != state.ownership.end() && found->second == Ownership::Live;
    }

    void store(const Value& pointer, const Value& value, std::uint64_t bytes, State& state) const {
        if (!local(pointer, state)) escape(value, state);
        if (!pointer.base || !pointer.exact) {
            escape(value, state);
            if (pointer.base) {
                for (auto found = state.memory.begin(); found != state.memory.end();) {
                    if (found->first.first == pointer.base) {
                        escape(found->second.value, state);
                        found = state.memory.erase(found);
                    } else ++found;
                }
            }
            return;
        }
        for (auto found = state.memory.begin(); found != state.memory.end();) {
            const auto start = found->first.second;
            const auto distance = start >= pointer.offset ?
                static_cast<std::uint64_t>(start) - static_cast<std::uint64_t>(pointer.offset) :
                static_cast<std::uint64_t>(pointer.offset) - static_cast<std::uint64_t>(start);
            if (found->first.first == pointer.base && (start >= pointer.offset ? distance < bytes : distance < found->second.bytes))
                found = state.memory.erase(found);
            else ++found;
        }
        state.memory[{pointer.base, pointer.offset}] = {value, bytes};
    }

    void release(const Value& pointer, State& state) const {
        if (!pointer.base) return;
        const auto found = state.ownership.find(pointer.base);
        if (found == state.ownership.end() || found->second != Ownership::Live) return;
        if (!pointer.exact) state.speculative = true;
        else if (pointer.offset == 0) found->second = Ownership::Released;
    }

    Value comparison(LLVMValueRef instruction, const State& state) const {
        const auto first = valueOf(LLVMGetOperand(instruction, 0), state);
        const auto second = valueOf(LLVMGetOperand(instruction, 1), state);
        const auto predicate = LLVMGetICmpPredicate(instruction);
        std::optional<bool> equal;
        if (first.integer && second.integer) equal = *first.integer == *second.integer;
        else if (first.null && second.null) equal = true;
        else if ((first.null && second.nonnull) || (second.null && first.nonnull)) equal = false;
        else if (first.base && first.base == second.base && first.exact && second.exact)
            equal = first.offset == second.offset;
        if (equal && (predicate == LLVMIntEQ || predicate == LLVMIntNE))
            return integerValue(predicate == LLVMIntEQ ? *equal : !*equal);
        return {};
    }

    void assume(LLVMValueRef condition, bool truth, State& state) const {
        state.values[condition] = integerValue(truth);
        if (!LLVMIsAICmpInst(condition)) return;
        const auto predicate = LLVMGetICmpPredicate(condition);
        if (predicate != LLVMIntEQ && predicate != LLVMIntNE) return;
        auto pointer = LLVMGetOperand(condition, 0);
        auto other = LLVMGetOperand(condition, 1);
        if (valueOf(pointer, state).null) std::swap(pointer, other);
        if (!valueOf(other, state).null) return;
        if (truth == (predicate == LLVMIntEQ)) state.values[pointer] = nullValue();
        else {
            auto value = valueOf(pointer, state);
            value.nonnull = true;
            state.values[pointer] = std::move(value);
        }
    }

    bool borrowOnly(const std::string& name) const {
        static const std::set<std::string> names = {
            "memcmp", "memcpy", "memmove", "memset", "strlen", "strcmp", "strncmp", "strcpy", "strncpy",
            "puts", "putchar", "printf", "fprintf", "sprintf", "snprintf", "fwrite", "fread", "write", "read"
        };
        return names.count(name) || name.rfind("llvm.dbg.", 0) == 0 || name.rfind("llvm.lifetime.", 0) == 0 ||
            name.rfind("llvm.assume", 0) == 0 || name.rfind("llvm.memset.", 0) == 0;
    }

    void copyMemory(LLVMValueRef instruction, State& state) const {
        const auto destination = valueOf(LLVMGetArgOperand(instruction, 0), state);
        const auto source = valueOf(LLVMGetArgOperand(instruction, 1), state);
        const auto length = valueOf(LLVMGetArgOperand(instruction, 2), state).integer;
        if (length && *length == 0) return;
        std::vector<std::pair<Address, Slot>> copies;
        for (const auto& [address, slot] : state.memory) {
            if (address.first != source.base) continue;
            if (!source.exact || !destination.exact || !length) {
                escape(slot.value, state);
                continue;
            }
            if (address.second < source.offset) continue;
            const auto relative = static_cast<std::uint64_t>(address.second) - static_cast<std::uint64_t>(source.offset);
            if (relative >= *length || slot.bytes > *length - relative) continue;
            if (relative > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ||
                destination.offset > std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(relative)) {
                escape(slot.value, state);
                continue;
            }
            copies.push_back({{destination.base, destination.offset + static_cast<std::int64_t>(relative)}, slot});
        }
        store(destination, {}, length.value_or(std::numeric_limits<std::uint64_t>::max()), state);
        for (const auto& [address, slot] : copies) {
            auto pointer = destination;
            pointer.offset = address.second;
            store(pointer, slot.value, slot.bytes, state);
        }
    }

    void call(LLVMValueRef instruction, const std::string& name, State& state) const {
        const auto count = LLVMGetNumArgOperands(instruction);
        const auto callee = directCallee(instruction);
        const bool external = callee && LLVMIsDeclaration(callee);
        if (external && name == "free" && count == 1) {
            release(valueOf(LLVMGetArgOperand(instruction, 0), state), state);
            return;
        }
        const bool copy = name == "memcpy" || name == "memmove" || name.rfind("llvm.memcpy.", 0) == 0 || name.rfind("llvm.memmove.", 0) == 0;
        if (external && copy && count >= 3) {
            copyMemory(instruction, state);
            state.values[instruction] = valueOf(LLVMGetArgOperand(instruction, 0), state);
            return;
        }
        if (external && (name == "memset" || name.rfind("llvm.memset.", 0) == 0) && count >= 3) {
            const auto pointer = valueOf(LLVMGetArgOperand(instruction, 0), state);
            const auto length = valueOf(LLVMGetArgOperand(instruction, 2), state).integer;
            if (!length || *length != 0)
                store(pointer, {}, length.value_or(std::numeric_limits<std::uint64_t>::max()), state);
            state.values[instruction] = pointer;
            return;
        }
        if (external && borrowOnly(name)) return;
        for (unsigned index = 0; index < count; ++index) escape(valueOf(LLVMGetArgOperand(instruction, index), state), state);
        for (auto found = state.memory.begin(); found != state.memory.end();) {
            if (state.escapedStorage.count(found->first.first)) found = state.memory.erase(found);
            else ++found;
        }
        state.values[instruction] = {};
    }

    void observe(const State& state, std::vector<Allocation>& allocations) const {
        for (auto& allocation : allocations) {
            const auto found = state.ownership.find(allocation.instruction);
            if (found == state.ownership.end()) continue;
            if (found->second == Ownership::Live) {
                allocation.leaked = true;
                allocation.definitePath = allocation.definitePath || !state.speculative;
            } else allocation.handled = true;
        }
    }

    std::string description(const Allocation& allocation, unsigned index) const {
        std::string result = "allocation #" + std::to_string(index + 1) + " from " + allocation.name;
        const auto instruction = allocation.instruction;
        const auto name = std::string(LLVMGetValueName(instruction));
        if (!name.empty()) result += " (%" + name + ")";
        if (allocation.name == "malloc" || allocation.name == "realloc") {
            const auto bytes = valueOf(LLVMGetArgOperand(instruction, allocation.name == "malloc" ? 0 : 1), {}).integer;
            if (bytes) result += ", " + std::to_string(*bytes) + " bytes";
        }
        return result;
    }

    void checkFunction(LLVMValueRef function) {
        std::vector<Allocation> allocations;
        std::map<LLVMValueRef, unsigned> allocationIndices;
        for (auto block = LLVMGetFirstBasicBlock(function); block; block = LLVMGetNextBasicBlock(block)) {
            for (auto instruction = LLVMGetFirstInstruction(block); instruction; instruction = LLVMGetNextInstruction(instruction)) {
                if (!allocator(instruction)) continue;
                allocationIndices[instruction] = static_cast<unsigned>(allocations.size());
                allocations.push_back({instruction, callName(instruction)});
            }
        }
        if (allocations.empty()) return;
        std::vector<Work> pending{{LLVMGetFirstBasicBlock(function), nullptr, nullptr, {}}};
        std::map<std::pair<LLVMBasicBlockRef, LLVMBasicBlockRef>, std::vector<State>> visited;
        std::size_t states = 0;
        std::size_t steps = 0;
        std::size_t retainedFacts = 0;
        bool incomplete = false;
        bool zeroRealloc = false;
        const auto stateCost = [](const State& state) {
            std::size_t cost = 1 + state.values.size() + state.memory.size() + state.ownership.size() + state.escapedStorage.size();
            for (const auto& [operand, value] : state.values) cost += value.members.size();
            for (const auto& [address, slot] : state.memory) cost += slot.value.members.size();
            return cost;
        };
        const auto retain = [&](const State& state) {
            const auto cost = stateCost(state);
            if (cost > maxRetainedFacts - retainedFacts) {
                incomplete = true;
                return false;
            }
            retainedFacts += cost;
            return true;
        };
        const auto enqueue = [&](Work work) {
            if (pending.size() >= maxStates || !retain(work.state)) {
                incomplete = true;
                return false;
            }
            pending.push_back(std::move(work));
            return true;
        };
        while (!pending.empty()) {
            auto work = std::move(pending.back());
            pending.pop_back();
            auto& state = work.state;
            if (++states > maxStates || state.values.size() + state.memory.size() > maxFacts) {
                incomplete = true;
                break;
            }
            auto instruction = work.next;
            if (!instruction) {
                auto& previous = visited[{work.block, work.predecessor}];
                if (std::find(previous.begin(), previous.end(), state) != previous.end()) continue;
                if (!retain(state)) break;
                previous.push_back(state);
                instruction = LLVMGetFirstInstruction(work.block);
                std::vector<std::pair<LLVMValueRef, Value>> phis;
                for (; instruction && LLVMGetInstructionOpcode(instruction) == LLVMPHI; instruction = LLVMGetNextInstruction(instruction)) {
                    for (unsigned index = 0; index < LLVMCountIncoming(instruction); ++index) {
                        if (LLVMGetIncomingBlock(instruction, index) == work.predecessor) {
                            phis.push_back({instruction, valueOf(LLVMGetIncomingValue(instruction, index), state)});
                            break;
                        }
                    }
                }
                for (auto& [phi, value] : phis) state.values[phi] = std::move(value);
            }
            for (; instruction; instruction = LLVMGetNextInstruction(instruction)) {
                if (++steps > maxSteps || pending.size() > maxStates || state.values.size() + state.memory.size() > maxFacts) {
                    incomplete = true;
                    pending.clear();
                    break;
                }
                const auto opcode = LLVMGetInstructionOpcode(instruction);
                const auto name = opcode == LLVMCall ? callName(instruction) : "";
                const auto allocation = allocationIndices.find(instruction);
                if (allocation != allocationIndices.end()) {
                    const auto original = name == "realloc" ? valueOf(LLVMGetArgOperand(instruction, 0), state) : Value{};
                    const bool resizingPrevious = original.base == instruction && original.exact && original.offset == 0;
                    const auto previous = state.ownership.find(instruction);
                    if (previous != state.ownership.end()) {
                        if (previous->second == Ownership::Live && !resizingPrevious) allocations[allocation->second].repeated = true;
                        else if (previous->second != Ownership::Live) allocations[allocation->second].handled = true;
                    }
                    auto failure = state;
                    failure.values[instruction] = nullValue();
                    if (!resizingPrevious) {
                        failure.ownership.erase(instruction);
                        for (auto found = failure.memory.begin(); found != failure.memory.end();) {
                            if (found->first.first == instruction) found = failure.memory.erase(found);
                            else ++found;
                        }
                    }
                    if (name == "realloc") {
                        const auto bytes = valueOf(LLVMGetArgOperand(instruction, 1), state).integer;
                        if (!bytes || *bytes == 0) {
                            zeroRealloc = true;
                            escape(original, failure);
                        }
                        release(original, state);
                        std::vector<std::pair<Address, Slot>> moved;
                        for (auto found = state.memory.begin(); found != state.memory.end();) {
                            if (found->first.first == original.base) {
                                if (!bytes || (found->first.second >= 0 && static_cast<std::uint64_t>(found->first.second) < *bytes &&
                                    found->second.bytes <= *bytes - static_cast<std::uint64_t>(found->first.second)))
                                    moved.push_back({{instruction, found->first.second}, found->second});
                                found = state.memory.erase(found);
                            } else ++found;
                        }
                        for (const auto& [address, slot] : moved) state.memory[address] = slot;
                    }
                    if (name != "realloc") {
                        for (auto found = state.memory.begin(); found != state.memory.end();) {
                            if (found->first.first == instruction) found = state.memory.erase(found);
                            else ++found;
                        }
                    }
                    if (!enqueue({work.block, work.predecessor, LLVMGetNextInstruction(instruction), std::move(failure)})) break;
                    state.ownership[instruction] = Ownership::Live;
                    state.escapedStorage.erase(instruction);
                    state.values[instruction] = pointerValue(instruction, true);
                    continue;
                }
                if (opcode == LLVMRet) {
                    if (LLVMGetNumOperands(instruction)) escape(valueOf(LLVMGetOperand(instruction, 0), state), state);
                    observe(state, allocations);
                    break;
                }
                if (opcode == LLVMBr || opcode == LLVMSwitch) {
                    const auto count = LLVMGetNumSuccessors(instruction);
                    if (count == 1) enqueue({LLVMGetSuccessor(instruction, 0), work.block, nullptr, state});
                    else {
                        const auto condition = LLVMGetOperand(instruction, 0);
                        const auto known = valueOf(condition, state).integer;
                        if (opcode == LLVMBr) {
                            if (known) enqueue({LLVMGetSuccessor(instruction, *known ? 0 : 1), work.block, nullptr, state});
                            else for (unsigned index = 0; index < count; ++index) {
                                auto branch = state;
                                branch.speculative = true;
                                assume(condition, index == 0, branch);
                                if (!enqueue({LLVMGetSuccessor(instruction, index), work.block, nullptr, std::move(branch)})) break;
                            }
                        } else if (known) {
                            unsigned chosen = 0;
                            for (unsigned index = 1; index < count; ++index)
                                if (valueOf(LLVMGetOperand(instruction, index * 2), state).integer == known) chosen = index;
                            enqueue({LLVMGetSuccessor(instruction, chosen), work.block, nullptr, state});
                        } else for (unsigned index = 0; index < count; ++index) {
                            auto branch = state;
                            branch.speculative = true;
                            if (!enqueue({LLVMGetSuccessor(instruction, index), work.block, nullptr, std::move(branch)})) break;
                        }
                    }
                    break;
                }
                if (opcode == LLVMUnreachable) break;
                if (opcode == LLVMCall) {
                    const auto callee = directCallee(instruction);
                    if (callee && LLVMIsDeclaration(callee) &&
                        (name == "exit" || name == "_Exit" || name == "_exit" || name == "abort" || name == "quick_exit" || name == "llvm.trap")) {
                        break;
                    }
                    call(instruction, name, state);
                } else if (opcode == LLVMGetElementPtr) state.values[instruction] = gepValue(instruction, state);
                else if (opcode == LLVMBitCast || opcode == LLVMAddrSpaceCast || opcode == LLVMFreeze)
                    state.values[instruction] = valueOf(LLVMGetOperand(instruction, 0), state);
                else if (opcode == LLVMICmp) state.values[instruction] = comparison(instruction, state);
                else if (opcode == LLVMSelect) {
                    const auto condition = LLVMGetOperand(instruction, 0);
                    const auto known = valueOf(condition, state).integer;
                    const auto first = valueOf(LLVMGetOperand(instruction, 1), state);
                    const auto second = valueOf(LLVMGetOperand(instruction, 2), state);
                    if (known) state.values[instruction] = *known ? first : second;
                    else if (first == second) state.values[instruction] = first;
                    else {
                        auto alternative = state;
                        alternative.speculative = true;
                        assume(condition, false, alternative);
                        alternative.values[instruction] = valueOf(LLVMGetOperand(instruction, 2), alternative);
                        if (!enqueue({work.block, work.predecessor, LLVMGetNextInstruction(instruction), std::move(alternative)})) break;
                        state.speculative = true;
                        assume(condition, true, state);
                        state.values[instruction] = valueOf(LLVMGetOperand(instruction, 1), state);
                    }
                } else if (opcode == LLVMAlloca) state.values[instruction] = pointerValue(instruction, true);
                else if (opcode == LLVMStore) {
                    const auto value = LLVMGetOperand(instruction, 0);
                    const auto pointer = valueOf(LLVMGetOperand(instruction, 1), state);
                    if (pointer.null) break;
                    const auto bytes = typeSize(LLVMTypeOf(value));
                    store(pointer, valueOf(value, state), bytes.value_or(0), state);
                } else if (opcode == LLVMLoad) {
                    const auto pointer = valueOf(LLVMGetOperand(instruction, 0), state);
                    if (pointer.null) break;
                    const auto found = state.memory.find({pointer.base, pointer.offset});
                    if (pointer.exact && found != state.memory.end() && typeSize(LLVMTypeOf(instruction)) == found->second.bytes)
                        state.values[instruction] = found->second.value;
                    else {
                        state.values[instruction] = {};
                        if (LLVMGetTypeKind(LLVMTypeOf(instruction)) == LLVMPointerTypeKind)
                            for (const auto& [address, slot] : state.memory)
                                if (address.first == pointer.base) escape(slot.value, state);
                    }
                } else if (opcode == LLVMInsertValue) {
                    auto aggregate = valueOf(LLVMGetOperand(instruction, 0), state);
                    const auto added = valueOf(LLVMGetOperand(instruction, 1), state);
                    if (added.base) aggregate.members.push_back(added.base);
                    aggregate.members.insert(aggregate.members.end(), added.members.begin(), added.members.end());
                    std::sort(aggregate.members.begin(), aggregate.members.end(), std::less<LLVMValueRef>{});
                    aggregate.members.erase(std::unique(aggregate.members.begin(), aggregate.members.end()), aggregate.members.end());
                    if (aggregate.members.size() > maxMembers) {
                        incomplete = true;
                        break;
                    }
                    state.values[instruction] = std::move(aggregate);
                } else if (opcode == LLVMExtractValue) {
                    const auto aggregate = valueOf(LLVMGetOperand(instruction, 0), state);
                    if (aggregate.members.size() == 1) state.values[instruction] = pointerValue(aggregate.members.front());
                    else escape(aggregate, state);
                } else if (opcode == LLVMPtrToInt || opcode == LLVMIntToPtr || opcode == LLVMAtomicRMW || opcode == LLVMAtomicCmpXchg) {
                    for (int index = 0; index < LLVMGetNumOperands(instruction); ++index)
                        escape(valueOf(LLVMGetOperand(instruction, index), state), state);
                    state.values[instruction] = {};
                    if (opcode == LLVMAtomicRMW || opcode == LLVMAtomicCmpXchg) {
                        const auto pointer = valueOf(LLVMGetOperand(instruction, 0), state);
                        for (auto found = state.memory.begin(); found != state.memory.end();) {
                            if (found->first.first == pointer.base) found = state.memory.erase(found);
                            else ++found;
                        }
                    }
                } else if (LLVMIsATerminatorInst(instruction)) {
                    incomplete = true;
                    break;
                } else if (LLVMGetTypeKind(LLVMTypeOf(instruction)) != LLVMVoidTypeKind) state.values[instruction] = {};
            }
        }
        for (unsigned index = 0; index < allocations.size(); ++index) {
            const auto& allocation = allocations[index];
            if (!allocation.leaked && !allocation.repeated) continue;
            const bool definite = allocation.leaked && allocation.definitePath && !allocation.handled &&
                !allocation.repeated && !incomplete && !zeroRealloc;
            report(function, definite ? 9 : 10,
                (definite ? "memory leak: " : "possible memory leak: ") + description(allocation, index) +
                (allocation.repeated ? " is still live when its allocation site is reached again" :
                    " is not released or transferred before function exit"), !definite);
        }
        if (incomplete || zeroRealloc) report(function, 11,
            incomplete ? "memory leak analysis is incomplete: control-flow or resource limit reached" :
                "memory leak analysis is incomplete: realloc size may be zero; ownership is target-dependent", true);
    }

    LLVMModuleRef module_;
    Diagnostics& diagnostics_;
    LLVMTargetDataRef layout_;
};

}

void checkMemoryLeaks(LLVMModuleRef module, Diagnostics& diagnostics) {
    LeakChecker(module, diagnostics).run();
}

}
