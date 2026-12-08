#include "nlang/sema/sema.h"

#include <algorithm>
#include <string>
#include <utility>

namespace nlang {
namespace {

bool hasAttribute(const Decl& decl, const char* attribute) {
    return std::find(decl.attributes.begin(), decl.attributes.end(),
                     std::string(attribute)) != decl.attributes.end();
}

bool isBuiltinTypeName(const std::string& name, Type& out) {
    if (name == "void" || name == "sout") {
        out.kind = TypeKind::Void;
        out.name = name;
        return true;
    }
    if (name == "int" || name == "ecode" || name == "usize" || name == "isize" ||
        name == "size_t" || name == "ssize_t" || name == "i8" || name == "i16" ||
        name == "i32" || name == "i64" || name == "u8" || name == "u16" ||
        name == "u32" || name == "u64" || name == "nint") {
        out.kind = TypeKind::Int;
        out.name = name;
        return true;
    }
    if (name == "float" || name == "double" || name == "f32" || name == "f64" ||
        name == "number") {
        out.kind = TypeKind::Float;
        out.name = name;
        return true;
    }
    if (name == "bool") {
        out.kind = TypeKind::Bool;
        out.name = name;
        return true;
    }
    if (name == "char") {
        out.kind = TypeKind::Char;
        out.name = name;
        return true;
    }
    if (name == "string" || name == "str" || name == "cstr") {
        out.kind = TypeKind::String;
        out.name = name;
        return true;
    }
    if (name == "auto" || name == "later") {
        out.kind = TypeKind::Auto;
        out.name = name;
        return true;
    }
    if (name == "uobj" || name == "aobj" || name == "dot" || name == "form") {
        out.kind = TypeKind::Named;
        out.name = name;
        return true;
    }
    return false;
}

} // namespace

std::string typeName(const Type& type) {
    switch (type.kind) {
    case TypeKind::Unknown: return "?";
    case TypeKind::Error: return "<error>";
    case TypeKind::Void: return "void";
    case TypeKind::Int: return type.name.empty() ? "int" : type.name;
    case TypeKind::Float: return type.name.empty() ? "float" : type.name;
    case TypeKind::Bool: return "bool";
    case TypeKind::Char: return "char";
    case TypeKind::String: return "string";
    case TypeKind::Pointer: return "pointer";
    case TypeKind::Array: return "array";
    case TypeKind::Named: return type.name;
    case TypeKind::Auto: return "auto";
    }
    return "?";
}

static std::string canonicalIntName(const std::string& name) {
    // N default integer is 32-bit: `int` and `i32` name the same type.
    if (name == "int" || name == "i32") return "i32";
    if (name == "uint" || name == "u32" || name == "unsigned int") return "u32";
    return name;
}

bool sameType(const Type& a, const Type& b) {
    if (a.kind != b.kind) {
        return false;
    }
    // Named types compare by declaration/name. Builtin scalar types
    // (int/i32/i64/float/...) also compare by name: i32 and i64 are
    // distinct types and must not be coerced to one generic int.
    if (a.kind == TypeKind::Named || a.kind == TypeKind::Int ||
        a.kind == TypeKind::Float || a.kind == TypeKind::Char ||
        a.kind == TypeKind::Bool || a.kind == TypeKind::Void ||
        a.kind == TypeKind::String) {
        // If either side has no name (inferred unknown-like placeholder),
        // fall back to kind equality only for empty-empty.
        if (a.name.empty() && b.name.empty()) {
            return true;
        }
        if (a.kind == TypeKind::Int) {
            return canonicalIntName(a.name) == canonicalIntName(b.name);
        }
        return a.name == b.name;
    }
    return true;
}

Analyzer::Analyzer(const Module& module, const SourceManager& sources,
                   SourceId source, Diagnostics& diagnostics)
    : module_(module),
      sources_(sources),
      source_(source),
      diagnostics_(diagnostics),
      errorsAtStart_(diagnostics.errorCount()) {}

Analyzer::Scope* Analyzer::pushScope(Scope* parent) {
    auto scope = std::make_unique<Scope>();
    scope->parent = parent;
    Scope* raw = scope.get();
    scopes_.push_back(std::move(scope));
    return raw;
}

Symbol* Analyzer::declare(Scope* scope, std::unique_ptr<Symbol> symbol,
                          const SourceSpan& span) {
    const std::string name = symbol->name;
    auto it = scope->symbols.find(name);
    if (it != scope->symbols.end()) {
        diagnostics_.error(Stage::Sema, 1, 1,
                           "redefinition of '" + name + "'", span);
        return it->second.get();
    }

    Symbol* raw = symbol.get();
    scope->symbols.emplace(name, std::move(symbol));
    return raw;
}

Symbol* Analyzer::lookup(Scope* scope, const std::string& name) const {
    for (Scope* current = scope; current != nullptr; current = current->parent) {
        auto it = current->symbols.find(name);
        if (it != current->symbols.end()) {
            return it->second.get();
        }
    }
    // Namespaces are flattened to `ns::name`, but code inside the namespace
    // still refers to members by their short name.
    const std::string suffix = "::" + name;
    for (Scope* current = scope; current != nullptr; current = current->parent) {
        Symbol* found = nullptr;
        for (const auto& entry : current->symbols) {
            if (entry.first.size() <= suffix.size() ||
                entry.first.compare(entry.first.size() - suffix.size(),
                                    suffix.size(), suffix) != 0) {
                continue;
            }
            if (found != nullptr) {
                return nullptr; // ambiguous
            }
            found = entry.second.get();
        }
        if (found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

Symbol* Analyzer::lookupAny(const std::string& name, Scope* start) const {
    return lookup(start, name);
}

void Analyzer::declareBuiltins() {
    global_ = pushScope(nullptr);

    const char* types[] = {"void", "sout", "int",  "ecode", "usize", "isize",
                           "size_t", "ssize_t", "i8", "i16", "i32", "i64",
                           "u8",   "u16",   "u32", "u64",   "nint",  "float",
                           "double", "f32", "f64", "number", "bool", "char",
                           "string", "str", "cstr", "auto", "later", "uobj",
                           "aobj", "dot"};
    for (const char* name : types) {
        auto symbol = std::make_unique<Symbol>();
        symbol->name = name;
        symbol->kind = Symbol::Kind::Type;
        isBuiltinTypeName(name, symbol->type);
        global_->symbols.emplace(name, std::move(symbol));
    }
}

bool Analyzer::analyze() {
    declareBuiltins();

    for (const auto& decl : module_.decls) {
        registerDecl(global_, *decl);
    }
    for (const auto& decl : module_.decls) {
        checkDecl(global_, *decl);
    }

    return diagnostics_.errorCount() == errorsAtStart_;
}

void Analyzer::registerDecl(Scope* scope, const Decl& decl) {
    switch (decl.kind) {
    case DeclKind::Function:
    case DeclKind::Oper: {
        if (decl.name.empty()) {
            break;
        }
        auto it = scope->symbols.find(decl.name);
        if (it != scope->symbols.end() &&
            it->second->kind != Symbol::Kind::Function) {
            diagnostics_.error(Stage::Sema, 1, 1,
                               "redefinition of '" + decl.name + "'", decl.span);
            break;
        }
        if (it == scope->symbols.end()) {
            auto symbol = std::make_unique<Symbol>();
            symbol->name = decl.name;
            symbol->kind = Symbol::Kind::Function;
            symbol->decl = &decl;
            if (!decl.variants.empty() && decl.variants[0].ret &&
                !decl.variants[0].ret->types.empty()) {
                symbol->type = convertType(scope, decl.variants[0].ret->types[0].get());
            } else {
                symbol->type = Type{TypeKind::Void, "void", nullptr};
            }
            scope->symbols.emplace(decl.name, std::move(symbol));
        }
        model_.functions[decl.name].push_back(&decl);
        break;
    }

    case DeclKind::Class:
    case DeclKind::Object:
    case DeclKind::Form: {
        auto symbol = std::make_unique<Symbol>();
        symbol->name = decl.name;
        symbol->kind = Symbol::Kind::Class;
        symbol->type = Type{TypeKind::Named, decl.name, &decl};
        symbol->decl = &decl;
        declare(scope, std::move(symbol), decl.span);
        break;
    }

    case DeclKind::Namespace: {
        auto symbol = std::make_unique<Symbol>();
        symbol->name = decl.name;
        symbol->kind = Symbol::Kind::Namespace;
        symbol->decl = &decl;
        declare(scope, std::move(symbol), decl.span);
        break;
    }

    case DeclKind::Var:
    case DeclKind::VarBlock:
        for (const auto& item : decl.vars) {
            for (const auto& name : item.names) {
                auto symbol = std::make_unique<Symbol>();
                symbol->name = name;
                symbol->kind = Symbol::Kind::Variable;
                symbol->decl = &decl;
                symbol->isConst = hasAttribute(decl, "const");
                if (item.type) {
                    symbol->type = convertType(scope, item.type.get());
                }
                declare(scope, std::move(symbol), decl.span);
            }
        }
        break;

    case DeclKind::Extern:
        for (const auto& member : decl.members) {
            registerDecl(scope, *member);
        }
        break;

    case DeclKind::CompilerCall:
        break;
    }
}

void Analyzer::checkDecl(Scope* scope, const Decl& decl) {
    switch (decl.kind) {
    case DeclKind::Function:
    case DeclKind::Oper:
        checkFunction(scope, decl);
        break;
    case DeclKind::Class:
    case DeclKind::Object:
    case DeclKind::Form:
        checkClass(scope, decl);
        break;
    case DeclKind::Namespace: {
        Scope* nested = pushScope(scope);
        for (const auto& member : decl.members) {
            registerDecl(nested, *member);
        }
        for (const auto& member : decl.members) {
            checkDecl(nested, *member);
        }
        break;
    }
    case DeclKind::Var:
    case DeclKind::VarBlock:
        checkVarDecl(scope, decl);
        break;
    case DeclKind::Extern:
        checkExtern(scope, decl);
        break;
    case DeclKind::CompilerCall:
        break;
    }
}

void Analyzer::checkFunction(Scope* scope, const Decl& decl) {
    Type firstReturn{TypeKind::Void, "void", nullptr};

    // Custom operators (oper (this)/(int n)) have a free-form signature. Their
    // parameters are described by pattern syntax rather than a normal parameter
    // list, so the body is checked conservatively only after M8 lowers them.
    if (decl.kind == DeclKind::Oper && !decl.signature.empty()) {
        model_.declTypes[&decl] = firstReturn;
        return;
    }

    for (const auto& variant : decl.variants) {
        int argumentCount = 0;
        for (const auto& param : variant.params) {
            argumentCount += param.type && param.type->variadicLimit >= 0
                                 ? param.type->variadicLimit
                                 : 1;
        }
        if (argumentCount > 256) {
            diagnostics_.error(
                Stage::ForwardCheck, 1, 1,
                "Amount of arguments bigger, than limit (" +
                    std::to_string(argumentCount) + " vs. 256). Here:",
                variant.span);
        }

        Scope* functionScope = pushScope(scope);

        for (const auto& param : variant.params) {
            if (param.name.empty()) {
                continue;
            }
            auto symbol = std::make_unique<Symbol>();
            symbol->name = param.name;
            symbol->kind = Symbol::Kind::Parameter;
            symbol->decl = &decl;
            if (param.type) {
                symbol->type = convertType(functionScope, param.type.get());
            }
            declare(functionScope, std::move(symbol), param.span);
        }

        Type returnType{TypeKind::Void, "void", nullptr};
        if (variant.ret && !variant.ret->types.empty()) {
            returnType = convertType(functionScope, variant.ret->types[0].get());
            firstReturn = returnType;

            if (!variant.ret->name.empty() &&
                lookup(functionScope, variant.ret->name) == nullptr) {
                auto symbol = std::make_unique<Symbol>();
                symbol->name = variant.ret->name;
                symbol->kind = Symbol::Kind::ReturnField;
                symbol->type = returnType;
                declare(functionScope, std::move(symbol), variant.span);
            }

            if (variant.ret->types[0]->kind == AstTypeKind::Union) {
                for (const auto& field : variant.ret->types[0]->fields) {
                    auto symbol = std::make_unique<Symbol>();
                    symbol->name = field.first;
                    symbol->kind = Symbol::Kind::ReturnField;
                    symbol->type = convertType(functionScope, field.second.get());
                    declare(functionScope, std::move(symbol), variant.span);
                }
            }
        }

        const Type previousReturn = currentReturnType_;
        currentReturnType_ = returnType;
        checkBlock(functionScope, variant.body);
        currentReturnType_ = previousReturn;
    }

    model_.declTypes[&decl] = firstReturn;
}

void Analyzer::checkClass(Scope* scope, const Decl& decl) {
    model_.declTypes[&decl] = Type{TypeKind::Named, decl.name, &decl};

    Scope* classScope = pushScope(scope);

    auto thisSymbol = std::make_unique<Symbol>();
    thisSymbol->name = "this";
    thisSymbol->kind = Symbol::Kind::Parameter;
    thisSymbol->decl = &decl;
    thisSymbol->type = Type{TypeKind::Named, decl.name, &decl};
    classScope->symbols.emplace("this", std::move(thisSymbol));

    for (const auto& member : decl.members) {
        registerDecl(classScope, *member);
    }
    for (const auto& member : decl.members) {
        checkDecl(classScope, *member);
    }
}

void Analyzer::checkVarDecl(Scope* scope, const Decl& decl) {
    for (const auto& item : decl.vars) {
        if (item.init) {
            checkExpr(scope, *item.init);
        }

        if (item.type && item.init) {
            const Type declared = convertType(scope, item.type.get());
            const Type actual = model_.exprTypes[item.init.get()];
            if (!declared.isUnknownLike() && !actual.isUnknownLike() &&
                !sameType(declared, actual) &&
                !(declared.isNumeric() && actual.isNumeric()) &&
                !(declared.kind == TypeKind::Array && actual.kind == TypeKind::Array)) {
                diagnostics_.error(
                    Stage::Sema, 3, 1,
                    "cannot initialize '" + std::string(typeName(declared)) +
                        "' with '" + typeName(actual) + "'",
                    item.init->span);
            }
        }
    }
}

void Analyzer::checkExtern(Scope* scope, const Decl& decl) {
    (void)scope;
    (void)decl;
}

void Analyzer::checkBlock(Scope* scope, const std::vector<StmtPtr>& body) {
    Scope* inner = pushScope(scope);
    for (const auto& stmt : body) {
        checkStmt(inner, *stmt);
    }
}

void Analyzer::checkStmt(Scope* scope, const Stmt& stmt) {
    switch (stmt.kind) {
    case StmtKind::Empty:
    case StmtKind::Break:
    case StmtKind::Continue:
        break;

    case StmtKind::Expr:
        if (stmt.expr) {
            checkExpr(scope, *stmt.expr);
        }
        break;

    case StmtKind::Var:
        if (stmt.decl) {
            checkVarStatement(scope, stmt);
        }
        break;

    case StmtKind::Return: {
        const Type& wanted = currentReturnType_;
        const bool wantedKnown = !wanted.isUnknownLike();
        if (stmt.expr) {
            const Type actual = checkExpr(scope, *stmt.expr);
            if (wantedKnown) {
                if (wanted.kind == TypeKind::Void && wanted.name != "sout") {
                    diagnostics_.error(Stage::Sema, 3, 1,
                                       "cannot return a value from void function",
                                       stmt.span);
                } else if (wanted.kind != TypeKind::Void &&
                           !actual.isUnknownLike() && !sameType(wanted, actual) &&
                           !(wanted.isNumeric() && actual.isNumeric())) {
                    diagnostics_.error(Stage::Sema, 3, 1,
                                       "cannot return '" + typeName(actual) +
                                           "' from function returning '" +
                                           typeName(wanted) + "'",
                                       stmt.span);
                }
            }
        } else if (wantedKnown && wanted.kind != TypeKind::Void) {
            diagnostics_.error(Stage::Sema, 3, 1,
                               "missing return value in function returning '" +
                                   typeName(wanted) + "'",
                               stmt.span);
        }
        break;
    }

    case StmtKind::If:
        if (stmt.cond) {
            checkExpr(scope, *stmt.cond);
        }
        checkBlock(scope, stmt.body);
        if (!stmt.elseBody.empty()) {
            checkBlock(scope, stmt.elseBody);
        }
        break;

    case StmtKind::While:
        if (stmt.cond) {
            checkExpr(scope, *stmt.cond);
        }
        ++loopDepth_;
        checkBlock(scope, stmt.body);
        --loopDepth_;
        break;

    case StmtKind::ForRange: {
        Scope* loopScope = pushScope(scope);
        if (stmt.rangeStart) {
            checkExpr(loopScope, *stmt.rangeStart);
        }
        if (stmt.rangeEnd) {
            checkExpr(loopScope, *stmt.rangeEnd);
        }
        auto symbol = std::make_unique<Symbol>();
        symbol->name = stmt.rangeVar;
        symbol->kind = Symbol::Kind::Variable;
        symbol->type = Type{TypeKind::Int, "int", nullptr};
        declare(loopScope, std::move(symbol), stmt.span);

        ++loopDepth_;
        checkBlock(loopScope, stmt.body);
        --loopDepth_;
        break;
    }

    case StmtKind::ForC: {
        Scope* loopScope = pushScope(scope);
        if (stmt.init) {
            checkStmt(loopScope, *stmt.init);
        }
        if (stmt.cond) {
            checkExpr(loopScope, *stmt.cond);
        }
        if (stmt.step) {
            checkExpr(loopScope, *stmt.step);
        }
        ++loopDepth_;
        checkBlock(loopScope, stmt.body);
        --loopDepth_;
        break;
    }

    case StmtKind::Block:
        checkBlock(scope, stmt.body);
        break;
    }
}

void Analyzer::checkVarStatement(Scope* scope, const Stmt& stmt) {
    const Decl& decl = *stmt.decl;
    for (const auto& item : decl.vars) {
        if (item.init) {
            checkExpr(scope, *item.init);
        }
    }
    for (const auto& item : decl.vars) {
        for (const auto& name : item.names) {
            auto symbol = std::make_unique<Symbol>();
            symbol->name = name;
            symbol->kind = Symbol::Kind::Variable;
            symbol->decl = &decl;
            symbol->isConst = hasAttribute(decl, "const");
            if (item.type) {
                symbol->type = convertType(scope, item.type.get());
            } else if (item.init) {
                symbol->type = model_.exprTypes[item.init.get()];
            }
            declare(scope, std::move(symbol), item.span);
        }
    }
}

Type Analyzer::checkExpr(Scope* scope, const Expr& expr, bool asCallee) {
    Type result{TypeKind::Unknown, "?", nullptr};

    switch (expr.kind) {
    case ExprKind::IntLiteral:
        result = Type{TypeKind::Int, "int", nullptr};
        break;
    case ExprKind::FloatLiteral:
        result = Type{TypeKind::Float, "float", nullptr};
        break;
    case ExprKind::BoolLiteral:
        result = Type{TypeKind::Bool, "bool", nullptr};
        break;
    case ExprKind::CharLiteral:
        result = Type{TypeKind::Char, "char", nullptr};
        break;
    case ExprKind::StringLiteral:
        result = Type{TypeKind::String, "string", nullptr};
        break;

    case ExprKind::Name: {
        if (expr.path.empty()) {
            break;
        }
        const std::string& name = expr.path.front();
        Symbol* symbol = lookup(scope, name);
        if (symbol) {
            model_.references[&expr] = symbol;
            result = symbol->type;
        } else if (name == "auto" || name == "later" || name == "this" || name == "null") {
            result = Type{name == "null" ? TypeKind::Pointer : TypeKind::Auto, name, nullptr};
        } else if (name == "err" || name == "now" || name == "len" ||
                   name == "length" || name == "kill" || name == "sizeof") {
            result = Type{TypeKind::Auto, name, nullptr};
        } else if (asCallee) {
            // Unknown callees are builtins resolved later by the backend
            // (err, now, len, kill, ...).
            result = Type{TypeKind::Auto, name, nullptr};
        } else {
            // WIP lenient fallback: unknown names become implicit auto/int to allow
            // forward refs / incomplete stdlib in original examples; warn.
            diagnostics_.warn(Stage::Sema, 2, 1,
                               "unknown name '" + name + "' (WIP implicit auto)", expr.span);
            result = Type{TypeKind::Auto, name, nullptr};
        }
        break;
    }

    case ExprKind::Unary: {
        const Type operand = expr.lhs ? checkExpr(scope, *expr.lhs) : Type{};
        result = expr.text == "!" ? Type{TypeKind::Bool, "bool", nullptr} : operand;
        break;
    }

    case ExprKind::Binary: {
        if (expr.text == "->" || expr.text == "?->") {
            (void)(expr.lhs ? checkExpr(scope, *expr.lhs) : Type{});
            std::string tn = expr.rhs ? expr.rhs->text : "auto";
            if (!tn.empty() && tn.back() == '*') result = Type{TypeKind::Pointer, tn, nullptr};
            else if (tn == "bool") result = Type{TypeKind::Bool, "bool", nullptr};
            else if (tn == "char") result = Type{TypeKind::Char, "char", nullptr};
            else if (tn == "string") result = Type{TypeKind::String, "string", nullptr};
            else if (tn == "float" || tn == "double" || tn == "f32" || tn == "f64")
                result = Type{TypeKind::Float, tn, nullptr};
            else if (tn == "void") result = Type{TypeKind::Void, "void", nullptr};
            else if (tn == "auto" || tn == "later") result = Type{TypeKind::Auto, tn, nullptr};
            else result = Type{TypeKind::Int, tn, nullptr}; // numeric/user scalar WIP
            break;
        }
        const Type left = expr.lhs ? checkExpr(scope, *expr.lhs) : Type{};
        const Type right = expr.rhs ? checkExpr(scope, *expr.rhs) : Type{};

        if (expr.text == "==" || expr.text == "!=" || expr.text == "<" ||
            expr.text == "<=" || expr.text == ">" || expr.text == ">=" ||
            expr.text == "&&" || expr.text == "||") {
            result = Type{TypeKind::Bool, "bool", nullptr};
        } else if ((expr.text == "+" || expr.text == "-") &&
                   ((left.kind == TypeKind::Pointer || left.kind == TypeKind::String) && right.isNumeric())) {
            result = left;
        } else if (expr.text == "+" &&
                   left.isNumeric() && (right.kind == TypeKind::Pointer || right.kind == TypeKind::String)) {
            result = right;
        } else if (expr.text == "+" &&
                   (left.kind == TypeKind::String ||
                    right.kind == TypeKind::String)) {
            result = Type{TypeKind::String, "string", nullptr};
        } else if (left.isNumeric() || right.isNumeric()) {
            result = commonNumeric(left, right);
        } else {
            result = Type{TypeKind::Int, "int", nullptr};
        }
        break;
    }

    case ExprKind::Assign: {
        if (expr.lhs) {
            const Type left = checkExpr(scope, *expr.lhs);
            auto it = model_.references.find(expr.lhs.get());
            if (expr.lhs->kind == ExprKind::Name && it != model_.references.end() &&
                it->second != nullptr && it->second->isConst) {
                diagnostics_.error(
                    Stage::Sema, 2, 2,
                    "cannot assign to constant '" + it->second->name + "'",
                    expr.lhs->span);
            }
            if (expr.rhs) {
                const Type right = checkExpr(scope, *expr.rhs);
                const bool ptrArith =
                    (expr.text == "+=" || expr.text == "-=") &&
                    (left.kind == TypeKind::Pointer || left.kind == TypeKind::String) &&
                    right.isNumeric();
                const bool intLiteralToInt =
                    left.kind == TypeKind::Int && right.kind == TypeKind::Int &&
                    expr.rhs->kind == ExprKind::IntLiteral;
                if (!ptrArith && !intLiteralToInt && !left.isUnknownLike() && !right.isUnknownLike() &&
                    !sameType(left, right)) {
                    diagnostics_.error(Stage::Sema, 2, 3,
                                       "cannot assign '" + typeName(right) +
                                           "' to '" + typeName(left) + "'",
                                       expr.span);
                }
            }
            result = left;
        }
        break;
    }

    case ExprKind::Conditional: {
        if (expr.lhs) {
            checkExpr(scope, *expr.lhs);
        }
        const Type thenType = expr.rhs ? checkExpr(scope, *expr.rhs) : Type{};
        const Type elseType = expr.third ? checkExpr(scope, *expr.third) : Type{};
        result = thenType.kind != TypeKind::Unknown ? thenType : elseType;
        break;
    }

    case ExprKind::Call: {
        const std::string calleeName =
            (expr.lhs && expr.lhs->kind == ExprKind::Name && !expr.lhs->path.empty())
                ? expr.lhs->path.front()
                : std::string{};
        const Type callee = expr.lhs ? checkExpr(scope, *expr.lhs, true) : Type{};
        if (calleeName == "sizeof" && expr.args.size() == 1 && expr.args[0] &&
            expr.args[0]->kind == ExprKind::Name) {
    // sizeof(type) is the byte size of the type, resolved at compile time.
        } else {
            for (const auto& arg : expr.args) {
                checkExpr(scope, *arg);
            }
        }
        result = callee.isUnknownLike() ? Type{TypeKind::Auto, "auto", nullptr}
                                        : callee;
        break;
    }

    case ExprKind::Member: {
        const Type base = expr.lhs ? checkExpr(scope, *expr.lhs) : Type{};
        result = Type{TypeKind::Auto, "auto", nullptr};
        const std::string field = expr.rhs ? expr.rhs->text : std::string{};
        if (base.kind == TypeKind::Named && base.decl != nullptr && !field.empty()) {
            bool found = false;
            for (const auto& member : base.decl->members) {
                if (member->kind != DeclKind::Var && member->kind != DeclKind::VarBlock) continue;
                for (const auto& item : member->vars) {
                    bool match = false;
                    for (const auto& n : item.names) {
                        if (n == field) { match = true; break; }
                    }
                    if (!match) continue;
                    if (item.type) {
                        result = convertType(scope, item.type.get());
                    } else if (item.init) {
                        auto it2 = model_.exprTypes.find(item.init.get());
                        if (it2 != model_.exprTypes.end()) result = it2->second;
                    }
                    found = true;
                    break;
                }
                if (found) break;
            }
            if (!found) {
                for (const auto& member : base.decl->members) {
                    if ((member->kind == DeclKind::Function || member->kind == DeclKind::Oper) &&
                        member->name == field && !member->variants.empty()) {
                        const auto& v = member->variants[0];
                        if (v.ret && !v.ret->types.empty()) {
                            result = convertType(scope, v.ret->types[0].get());
                        } else {
                            result = Type{TypeKind::Void, "void", nullptr};
                        }
                        break;
                    }
                }
            }
        }
        break;
    }

    case ExprKind::Index:
        if (expr.lhs) {
            checkExpr(scope, *expr.lhs);
        }
        if (expr.rhs) {
            checkExpr(scope, *expr.rhs);
        }
        result = Type{TypeKind::Auto, "auto", nullptr};
        break;

    case ExprKind::Postfix:
        if (expr.lhs) {
            result = checkExpr(scope, *expr.lhs);
        }
        break;

    case ExprKind::InitList:
        for (const auto& arg : expr.args) {
            checkExpr(scope, *arg);
        }
        result = Type{TypeKind::Array, "array", nullptr};
        break;

    case ExprKind::Instance:
        if (expr.rhs) {
            result = checkExpr(scope, *expr.rhs);
        }
        break;

    case ExprKind::BlockExpr:
        checkBlock(scope, expr.stmts);
        result = Type{TypeKind::Auto, "auto", nullptr};
        break;

    case ExprKind::CompilerCall:
        for (const auto& arg : expr.args) {
            checkExpr(scope, *arg);
        }
        result = Type{TypeKind::Auto, "auto", nullptr};
        break;

    case ExprKind::NamedArg:
        if (expr.rhs) {
            result = checkExpr(scope, *expr.rhs);
        }
        break;
    }

    model_.exprTypes[&expr] = result;
    return result;
}

Type Analyzer::convertType(Scope* scope, const TypeNode* type) const {
    if (type == nullptr) {
        return Type{TypeKind::Auto, "auto", nullptr};
    }

    switch (type->kind) {
    case AstTypeKind::Named: {
        const std::string name =
            type->name.empty() ? std::string("auto") : type->name.back();
        Type builtin;
        if (isBuiltinTypeName(name, builtin)) {
            return builtin;
        }
        Symbol* symbol = lookup(scope, name);
        if (symbol && symbol->kind == Symbol::Kind::Class) {
            return Type{TypeKind::Named, name, symbol->decl};
        }
        if (symbol && symbol->kind == Symbol::Kind::Type) {
            return symbol->type;
        }
        return Type{TypeKind::Named, name, nullptr};
    }
    case AstTypeKind::Pointer: {
        const Type element = convertType(scope, type->element.get());
        if (element.kind == TypeKind::Char) {
            return Type{TypeKind::String, "string", nullptr};
        }
        // Keep the element name so indexing can scale by sizeof(T).
        return Type{TypeKind::Pointer, element.name + "*", nullptr};
    }
    case AstTypeKind::Reference:
        return convertType(scope, type->element.get());
    case AstTypeKind::Array:
        return Type{TypeKind::Array, "array", nullptr};
    case AstTypeKind::Bracket: {
        // `[T]` is a fixed-type marker in N (e.g. `x: [int] = 1;` fixes int).
        // WIP: unwrap to underlying builtin scalar type; full fixed-semantics/warnings TBD.
        if (!type->explicitStd) {
            diagnostics_.warn(Stage::Sema, 3, 0,
                              "syntax '[T]' is a fixed-type marker and may be removed in future; prefer explicit fixed type",
                              type->span);
        }
        if (type->element && type->element->kind == AstTypeKind::Named && !type->element->name.empty()) {
            const std::string name = type->element->name.back();
            Type builtin;
            if (isBuiltinTypeName(name, builtin)) return builtin;
        }
        if (type->element) {
            return convertType(scope, type->element.get());
        }
        return Type{TypeKind::Unknown, "unknown", nullptr};
    }
    case AstTypeKind::Slice:
        return Type{TypeKind::Array, "array", nullptr};
    case AstTypeKind::Union:
        return Type{TypeKind::Unknown, "union", nullptr};
    }
    return Type{};
}

bool Analyzer::isNumeric(const Type& type) const { return type.isNumeric(); }

Type Analyzer::commonNumeric(const Type& a, const Type& b) const {
    // No implicit integer/float width coercion. i32 and i64 are distinct.
    if (a.kind == TypeKind::Float && b.kind == TypeKind::Float) {
        if (a.name == b.name) return a;
        return Type{TypeKind::Unknown, "?", nullptr};
    }
    if (a.kind == TypeKind::Int && b.kind == TypeKind::Int) {
        if (canonicalIntName(a.name) == canonicalIntName(b.name)) return a;
        return Type{TypeKind::Unknown, "?", nullptr};
    }
    return Type{TypeKind::Unknown, "?", nullptr};
}

} // namespace nlang
