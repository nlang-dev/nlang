// --==:: N Language. ::==--
// Module: N -> Compiler -> ForwardCheck

#include "nlang/sema/forward_check.h"
#include "nlang/sema/sema.h"

#include <cerrno>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nlang {
namespace {

using Integer = std::int64_t;

std::optional<Integer> integerLiteral(const Expr* expr, unsigned depth = 0) {
    if (expr == nullptr || depth >= 128) return {};
    if (expr->kind == ExprKind::BoolLiteral) return expr->text == "true" ? 1 : 0;
    if (expr->kind == ExprKind::Unary && expr->text == "-" && expr->lhs) {
        const auto operand = integerLiteral(expr->lhs.get(), depth + 1);
        if (operand && *operand != std::numeric_limits<Integer>::min()) return -*operand;
        return {};
    }
    if (expr->kind != ExprKind::IntLiteral) return {};
    errno = 0;
    char* end = nullptr;
    const auto result = std::strtoll(expr->text.c_str(), &end, 0);
    if (errno == ERANGE || end == expr->text.c_str() || *end != '\0') return {};
    return result;
}

std::optional<Integer> scalarSize(const std::string& name) {
    if (name == "char" || name == "bool" || name == "i8" || name == "u8") return 1;
    if (name == "i16" || name == "u16") return 2;
    if (name == "int" || name == "i32" || name == "u32" || name == "ecode") return 4;
    if (name == "i64" || name == "u64" || name == "isize" || name == "usize" ||
        name == "double" || name == "f64") return 8;
    return {};
}

std::optional<Integer> typeSize(const TypeNode* type, unsigned depth = 0) {
    if (!type || depth >= 128) return {};
    if (type->kind == AstTypeKind::Pointer) return 8;
    if (type->kind == AstTypeKind::Named && !type->name.empty()) return scalarSize(type->name.back());
    if (type->kind == AstTypeKind::Bracket) return typeSize(type->element.get(), depth + 1);
    if (type->kind == AstTypeKind::Array) {
        const auto count = integerLiteral(type->size.get());
        const auto element = typeSize(type->element.get(), depth + 1);
        if (count && element && *count >= 0 &&
            (*element == 0 || *count <= std::numeric_limits<Integer>::max() / *element))
            return *count * *element;
    }
    return {};
}

enum class Nullness { Unknown, Null, NonNull };
enum class Storage { Stack, Heap, Static };
enum class Lifetime { Live, Freed, Unknown };

struct Value {
    const void* object = nullptr;
    std::optional<Integer> offset = 0;
    std::optional<Integer> stride;
    std::optional<Integer> integer;
    Nullness nullness = Nullness::Unknown;
    const void* worker = nullptr;

    bool operator==(const Value& other) const {
        return object == other.object && offset == other.offset && stride == other.stride &&
               integer == other.integer && nullness == other.nullness && worker == other.worker;
    }
};

struct Object {
    Storage storage = Storage::Heap;
    Lifetime lifetime = Lifetime::Live;
    std::optional<Integer> bytes;
};

struct Flow {
    std::unordered_map<const Symbol*, Value> values;
    std::unordered_map<const void*, Object> objects;
    std::unordered_set<const Symbol*> escaped;
    std::unordered_map<const void*, std::vector<Value>> threads;
    bool reachable = true;
};

Flow merge(const Flow& first, const Flow& second) {
    if (!first.reachable) return second;
    if (!second.reachable) return first;
    Flow result = first;
    for (auto& entry : result.values) {
        const auto found = second.values.find(entry.first);
        if (found == second.values.end() || !(entry.second == found->second)) entry.second = {};
    }
    for (auto& entry : result.objects) {
        const auto found = second.objects.find(entry.first);
        if (found == second.objects.end() || entry.second.lifetime != found->second.lifetime)
            entry.second.lifetime = Lifetime::Unknown;
        if (found == second.objects.end() || entry.second.bytes != found->second.bytes)
            entry.second.bytes.reset();
    }
    result.escaped.insert(second.escaped.begin(), second.escaped.end());
    for (const auto& entry : second.threads) {
        auto& values = result.threads[entry.first];
        for (const auto& value : entry.second) {
            bool present = false;
            for (const auto& previous : values) present = present || previous == value;
            if (!present) values.push_back(value);
        }
    }
    return result;
}

class ForwardChecker {
public:
    ForwardChecker(const Module& module, const SemanticModel& model, Diagnostics& diagnostics)
        : module_(module), model_(model), diagnostics_(diagnostics) {}

    void run() {
        for (const auto& decl : module_.decls) collectGlobals(*decl);
        for (const auto& decl : module_.decls) checkDecl(*decl);
    }

private:
    const Symbol* reference(const Expr* expr) const {
        if (!expr) return nullptr;
        const auto found = model_.references.find(expr);
        return found == model_.references.end() ? nullptr : found->second;
    }

    void report(unsigned section, unsigned code, const std::string& message,
                SourceSpan span, bool warning = false) {
        for (const auto& diagnostic : diagnostics_.all()) {
            if (diagnostic.stage == Stage::ForwardCheck && diagnostic.section == section &&
                diagnostic.code == code && diagnostic.span.source == span.source &&
                diagnostic.span.offset == span.offset &&
                diagnostic.message == message) return;
        }
        if (warning) diagnostics_.warn(Stage::ForwardCheck, section, code, message, span);
        else diagnostics_.error(Stage::ForwardCheck, section, code, message, span);
    }

    void collectGlobals(const Decl& decl) {
        if (decl.kind == DeclKind::Function || decl.kind == DeclKind::Oper ||
            decl.kind == DeclKind::Class || decl.kind == DeclKind::Object || decl.kind == DeclKind::Form) return;
        for (const auto& item : decl.vars) {
            const auto found = model_.variables.find(&item);
            if (found != model_.variables.end()) globals_.insert(found->second.begin(), found->second.end());
        }
        for (const auto& member : decl.members) collectGlobals(*member);
    }

    void checkDecl(const Decl& decl) {
        for (const auto& variant : decl.variants) {
            std::uint64_t argumentCount = 0;
            for (const auto& param : variant.params)
                argumentCount += param.type && param.type->variadicLimit >= 0 ?
                    static_cast<std::uint64_t>(param.type->variadicLimit) : 1;
            if (argumentCount > 256)
                report(1, 1, "Amount of arguments bigger, than limit (" +
                    std::to_string(argumentCount) + " vs. 256). Here:", variant.span);
            if (!variant.hasBody) continue;
            flow_ = {};
            checkBlock(variant.body);
            if (!variant.defaultBody.empty()) {
                flow_ = {};
                checkBlock(variant.defaultBody);
            }
        }
        for (const auto& member : decl.members) checkDecl(*member);
    }

    Value typed(Value value, const TypeNode* type) const {
        if (type && type->kind == AstTypeKind::Pointer) {
            value.stride = typeSize(type->element.get());
            if (value.integer && *value.integer == 0) value.nullness = Nullness::Null;
            value.integer.reset();
        }
        return value;
    }

    Value address(const Symbol* symbol) {
        if (!symbol) return {};
        const auto storage = globals_.count(symbol) ? Storage::Static : Storage::Stack;
        flow_.objects.try_emplace(symbol, Object{storage, Lifetime::Live, typeSize(symbol->typeNode)});
        Value result;
        result.object = symbol;
        result.nullness = Nullness::NonNull;
        result.stride = typeSize(symbol->typeNode);
        return result;
    }

    void access(const Value& pointer, std::optional<Integer> bytes, const Expr& expr) {
        if (bytes && *bytes == 0) return;
        if (pointer.nullness == Nullness::Null) {
            report(2, 1, "null pointer memory access", expr.span);
            return;
        }
        const auto found = flow_.objects.find(pointer.object);
        if (found == flow_.objects.end()) return;
        if (found->second.lifetime == Lifetime::Freed) {
            report(2, 2, found->second.storage == Storage::Stack ?
                "use of pointer after its stack scope ended" : "use of pointer after free", expr.span);
        }
        if (found->second.lifetime == Lifetime::Unknown)
            report(2, 7, "memory may have been released on another control-flow path", expr.span, true);
        const auto extent = found->second.bytes;
        if (extent && pointer.offset && bytes && *bytes > 0 &&
            (*pointer.offset < 0 || *bytes > *extent || *pointer.offset > *extent - *bytes))
            report(2, 5, "memory access is outside the known allocation bounds", expr.span);
    }

    Value indexed(const Expr& expr, bool read) {
        Value pointer = evaluate(expr.lhs.get());
        const auto index = evaluate(expr.rhs.get()).integer;
        if (pointer.offset && pointer.stride && *pointer.stride > 0 && index) {
            const Integer stride = *pointer.stride;
            if (*index <= std::numeric_limits<Integer>::max() / stride &&
                *index >= std::numeric_limits<Integer>::min() / stride) {
                const Integer delta = *index * stride;
                if ((delta >= 0 && *pointer.offset <= std::numeric_limits<Integer>::max() - delta) ||
                    (delta < 0 && *pointer.offset >= std::numeric_limits<Integer>::min() - delta))
                    pointer.offset = *pointer.offset + delta;
                else pointer.offset.reset();
            } else pointer.offset.reset();
        } else pointer.offset.reset();
        if (read) access(pointer, pointer.stride, expr);
        return pointer;
    }

    void refine(const Expr* condition, bool truth) {
        if (!condition) return;
        if (condition->kind == ExprKind::Unary && condition->text == "!") {
            refine(condition->lhs.get(), !truth);
            return;
        }
        if (condition->kind != ExprKind::Binary ||
            (condition->text != "==" && condition->text != "!=")) return;
        const Expr* variable = condition->lhs.get();
        const Expr* constant = condition->rhs.get();
        const auto isNull = [](const Expr* expr) {
            return expr && ((expr->kind == ExprKind::Name && expr->text == "null") || integerLiteral(expr) == 0);
        };
        if (!isNull(constant)) {
            std::swap(variable, constant);
            if (!isNull(constant)) return;
        }
        const Symbol* symbol = reference(variable);
        if (!symbol || (symbol->type.kind != TypeKind::Pointer && symbol->type.kind != TypeKind::String)) return;
        auto& value = flow_.values[symbol];
        const auto expected = truth == (condition->text == "==") ? Nullness::Null : Nullness::NonNull;
        if (value.nullness != Nullness::Unknown && value.nullness != expected) flow_.reachable = false;
        value.nullness = expected;
    }

    void invalidateEscaped() {
        for (const auto* symbol : flow_.escaped) flow_.values.erase(symbol);
    }

    std::string externalName(const Expr& expr) const {
        const auto* symbol = reference(expr.lhs.get());
        if (!symbol || symbol->kind != Symbol::Kind::Function || !symbol->decl) return {};
        for (const auto& variant : symbol->decl->variants) if (variant.hasBody) return {};
        return symbol->name;
    }

    Value call(const Expr& expr) {
        std::vector<Value> arguments;
        for (const auto& argument : expr.args) arguments.push_back(evaluate(argument.get()));
        const std::string name = externalName(expr);
        if ((name == "malloc" || name == "calloc") && !arguments.empty()) {
            Object object;
            object.bytes = arguments[0].integer;
            if (name == "calloc" && arguments.size() == 2) {
                const auto count = arguments[0].integer;
                const auto size = arguments[1].integer;
                object.bytes.reset();
                if (count && size && *count >= 0 && *size >= 0 &&
                    (*size == 0 || *count <= std::numeric_limits<Integer>::max() / *size))
                    object.bytes = *count * *size;
            }
            if (object.bytes && *object.bytes < 0) object.bytes.reset();
            flow_.objects[&expr] = object;
            Value value;
            value.object = &expr;
            value.stride = 1;
            return value;
        }
        if (name == "realloc" && arguments.size() == 2) {
            const auto previous = flow_.objects.find(arguments[0].object);
            if (previous != flow_.objects.end()) {
                if (previous->second.storage != Storage::Heap ||
                    (arguments[0].offset && *arguments[0].offset != 0))
                    report(2, 3, "realloc requires the base address of a heap allocation", expr.span);
                if (previous->second.lifetime == Lifetime::Freed)
                    report(2, 2, "realloc of storage that has already been released", expr.span);
                previous->second.lifetime = Lifetime::Unknown;
            }
            Object object;
            object.bytes = arguments[1].integer;
            if (object.bytes && *object.bytes < 0) object.bytes.reset();
            flow_.objects[&expr] = object;
            Value result;
            result.object = &expr;
            result.stride = 1;
            return result;
        }
        if (name == "free" && arguments.size() == 1) {
            const Value& pointer = arguments[0];
            if (pointer.nullness == Nullness::Null || pointer.integer == 0) return {};
            const auto found = flow_.objects.find(pointer.object);
            if (found != flow_.objects.end()) {
                if (found->second.storage != Storage::Heap || (pointer.offset && *pointer.offset != 0))
                    report(2, 3, "free requires the base address of a heap allocation", expr.span);
                else if (found->second.lifetime == Lifetime::Freed)
                    report(2, 4, "double free through an allocation alias", expr.span,
                           pointer.nullness != Nullness::NonNull);
                else if (found->second.lifetime == Lifetime::Unknown)
                    report(2, 8, "allocation may already have been freed on another path", expr.span, true);
                for (const auto& thread : flow_.threads)
                    for (const auto& shared : thread.second)
                        if (shared.object == pointer.object)
                            report(3, 2, "allocation freed while a worker may still access it", expr.span, true);
                found->second.lifetime = Lifetime::Freed;
            }
            return {};
        }
        if ((name == "memcpy" || name == "memmove" || name == "memset" || name == "memcmp") && arguments.size() == 3) {
            const auto bytes = arguments[2].integer;
            if (bytes && *bytes > 0) {
                access(arguments[0], bytes, expr);
                if (name != "memset") access(arguments[1], bytes, expr);
            }
            return name == "memcmp" ? Value{} : arguments[0];
        }
        Value result;
        const bool cThread = name == "thrd_create";
        const unsigned callbackIndex = cThread ? 1 : 2;
        if ((name == "pthread_create" || name == "CreateThread" || cThread) &&
            arguments.size() > callbackIndex + 1) {
            const auto& callback = arguments[callbackIndex];
            if (callback.nullness == Nullness::Null || callback.integer == 0)
                report(3, 1, "thread entry point cannot be null", expr.span);
            const void* handle = name != "CreateThread" && expr.args[0]->kind == ExprKind::Unary &&
                expr.args[0]->text == "&" ? reference(expr.args[0]->lhs.get()) : nullptr;
            if (name == "CreateThread") {
                handle = &expr;
                result.worker = handle;
            }
            flow_.threads[handle].push_back(arguments[callbackIndex + 1]);
        }
        if ((name == "pthread_join" || name == "thrd_join") && !expr.args.empty()) {
            if (const auto* handle = reference(expr.args[0].get())) flow_.threads.erase(handle);
        }
        if (name == "WaitForSingleObject" && arguments.size() == 2 && arguments[0].worker &&
            (arguments[1].integer == -1 || arguments[1].integer == 4294967295LL))
            flow_.threads.erase(arguments[0].worker);
        if (name == "fork" && !flow_.threads.empty())
            report(3, 3, "fork with live workers requires async-signal-safe operations before exec", expr.span, true);
        for (const auto& argument : expr.args) {
            if (argument && argument->kind == ExprKind::Unary && argument->text == "&") {
                if (const Symbol* symbol = reference(argument->lhs.get())) flow_.escaped.insert(symbol);
            }
        }
        invalidateEscaped();
        return result;
    }

    Value evaluate(const Expr* expr) {
        if (expressionDepth_ >= 128) {
            flow_.values.clear();
            for (auto& entry : flow_.objects) entry.second.lifetime = Lifetime::Unknown;
            if (!budgetReported_ && expr) {
                report(4, 1, "ForwardCheck expression depth budget reached; remaining facts are unknown", expr->span, true);
                budgetReported_ = true;
            }
            return {};
        }
        ++expressionDepth_;
        const Value value = evaluateImpl(expr);
        --expressionDepth_;
        return value;
    }

    Value evaluateImpl(const Expr* expr) {
        if (!expr || !flow_.reachable) return {};
        Value value;
        if (const auto number = integerLiteral(expr)) {
            value.integer = number;
            return value;
        }
        switch (expr->kind) {
        case ExprKind::Name: {
            if (expr->text == "null") { value.nullness = Nullness::Null; return value; }
            const Symbol* symbol = reference(expr);
            const auto found = flow_.values.find(symbol);
            if (found != flow_.values.end()) return found->second;
            return {};
        }
        case ExprKind::StringLiteral:
            flow_.objects.try_emplace(expr, Object{Storage::Static, Lifetime::Live, {}});
            value.object = expr;
            value.stride = 1;
            value.nullness = Nullness::NonNull;
            return value;
        case ExprKind::Call: return call(*expr);
        case ExprKind::Index: indexed(*expr, true); return {};
        case ExprKind::Unary:
            if (expr->text == "&") {
                if (expr->lhs && expr->lhs->kind == ExprKind::Index) return indexed(*expr->lhs, false);
                return address(reference(expr->lhs.get()));
            }
            value = evaluate(expr->lhs.get());
            if (expr->text == "++" || expr->text == "--") {
                if (const Symbol* symbol = reference(expr->lhs.get())) flow_.values[symbol] = {};
            }
            if (expr->text == "*") access(value, value.stride, *expr);
            return {};
        case ExprKind::Assign: {
            value = evaluate(expr->rhs.get());
            if (const Symbol* symbol = reference(expr->lhs.get())) {
                flow_.values[symbol] = expr->text == "=" ? typed(value, symbol->typeNode) : Value{};
            } else if (expr->lhs && expr->lhs->kind == ExprKind::Index) {
                const Value target = indexed(*expr->lhs, true);
                if (target.offset == 0) {
                    for (auto& entry : flow_.values)
                        if (entry.first == target.object && entry.first->type.kind != TypeKind::Array)
                            entry.second = {};
                }
            } else evaluate(expr->lhs.get());
            return value;
        }
        case ExprKind::Postfix:
            if (const Symbol* symbol = reference(expr->lhs.get())) flow_.values[symbol] = {};
            else evaluate(expr->lhs.get());
            return {};
        case ExprKind::Binary:
            if (expr->text == "->" || expr->text == "?->") {
                value = evaluate(expr->lhs.get());
                const std::string name = expr->rhs ? expr->rhs->text : "";
                if (!name.empty() && name.back() == '*') {
                    value.stride = scalarSize(name.substr(0, name.size() - 1));
                    if (value.integer == 0) value.nullness = Nullness::Null;
                } else value = {};
                return value;
            }
            if (expr->text == "&&" || expr->text == "||") {
                const Value left = evaluate(expr->lhs.get());
                const bool onTrue = expr->text == "&&";
                if (left.integer && ((*left.integer != 0) != onTrue)) return left;
                const Flow skipped = flow_;
                refine(expr->lhs.get(), onTrue);
                evaluate(expr->rhs.get());
                flow_ = merge(skipped, flow_);
                return {};
            }
            evaluate(expr->lhs.get());
            evaluate(expr->rhs.get());
            return {};
        case ExprKind::Conditional: {
            evaluate(expr->lhs.get());
            const Flow before = flow_;
            refine(expr->lhs.get(), true);
            const Value first = evaluate(expr->rhs.get());
            const Flow firstFlow = flow_;
            flow_ = before;
            refine(expr->lhs.get(), false);
            const Value second = evaluate(expr->third.get());
            flow_ = merge(firstFlow, flow_);
            return first == second ? first : Value{};
        }
        case ExprKind::BlockExpr: checkBlock(expr->stmts); return {};
        default:
            evaluate(expr->lhs.get());
            evaluate(expr->rhs.get());
            for (const auto& argument : expr->args) evaluate(argument.get());
            return {};
        }
    }

    void declareVariables(const Decl& decl) {
        for (const auto& item : decl.vars) {
            const Value initial = evaluate(item.init.get());
            const auto found = model_.variables.find(&item);
            if (found == model_.variables.end()) continue;
            for (const auto* symbol : found->second) {
                Value value = typed(initial, item.type.get());
                if (item.type && item.type->kind == AstTypeKind::Array) {
                    value = address(symbol);
                    value.stride = typeSize(item.type->element.get());
                }
                flow_.values[symbol] = value;
            }
        }
    }

    void checkStatement(const Stmt& stmt) {
        switch (stmt.kind) {
        case StmtKind::Var: if (stmt.decl) declareVariables(*stmt.decl); break;
        case StmtKind::Return: {
            const Value value = evaluate(stmt.expr.get());
            const auto found = flow_.objects.find(value.object);
            if (found != flow_.objects.end() && found->second.storage == Storage::Stack)
                report(2, 6, "returning an address of stack storage", stmt.span);
            flow_.reachable = false;
            break;
        }
        case StmtKind::If: {
            const Value condition = evaluate(stmt.cond.get());
            const Flow before = flow_;
            if (condition.integer && *condition.integer == 0) flow_.reachable = false;
            refine(stmt.cond.get(), true);
            checkBlock(stmt.body);
            const Flow first = flow_;
            flow_ = before;
            if (condition.integer && *condition.integer != 0) flow_.reachable = false;
            refine(stmt.cond.get(), false);
            checkBlock(stmt.elseBody);
            flow_ = merge(first, flow_);
            break;
        }
        case StmtKind::While:
        case StmtKind::ForRange:
        case StmtKind::ForC: {
            if (stmt.init) checkStatement(*stmt.init);
            evaluate(stmt.rangeStart.get());
            evaluate(stmt.rangeEnd.get());
            const Value condition = evaluate(stmt.cond.get());
            if (condition.integer && *condition.integer == 0) break;
            const Flow before = flow_;
            refine(stmt.cond.get(), true);
            checkBlock(stmt.body);
            evaluate(stmt.step.get());
            flow_ = merge(before, flow_);
            for (auto& entry : flow_.values) entry.second.integer.reset();
            break;
        }
        case StmtKind::Block: checkBlock(stmt.body); break;
        case StmtKind::Break:
        case StmtKind::Continue: flow_.reachable = false; break;
        default: evaluate(stmt.expr.get()); break;
        }
    }

    void checkBlock(const std::vector<StmtPtr>& body) {
        std::vector<const Symbol*> locals;
        for (const auto& stmt : body) {
            if (!flow_.reachable) break;
            checkStatement(*stmt);
            if (stmt->kind == StmtKind::Var && stmt->decl) {
                for (const auto& item : stmt->decl->vars) {
                    const auto found = model_.variables.find(&item);
                    if (found != model_.variables.end()) locals.insert(locals.end(), found->second.begin(), found->second.end());
                }
            }
        }
        for (const auto* symbol : locals) {
            const auto found = flow_.objects.find(symbol);
            if (found == flow_.objects.end()) continue;
            for (const auto& thread : flow_.threads)
                for (const auto& shared : thread.second)
                    if (shared.object == symbol)
                        report(3, 4, "stack storage may outlive its scope in an unjoined worker", symbol->decl->span, true);
            found->second.lifetime = Lifetime::Freed;
        }
    }

    const Module& module_;
    const SemanticModel& model_;
    Diagnostics& diagnostics_;
    std::unordered_set<const Symbol*> globals_;
    Flow flow_;
    unsigned expressionDepth_ = 0;
    bool budgetReported_ = false;
};

}

void runForwardChecks(const Module& module, const SemanticModel& model, Diagnostics& diagnostics) {
    ForwardChecker(module, model, diagnostics).run();
}

}
