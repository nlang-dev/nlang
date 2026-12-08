#pragma once

#include "nlang/common/source.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace nlang {

struct Expr;
struct TypeNode;
struct Stmt;
struct Decl;

using ExprPtr = std::unique_ptr<Expr>;
using TypePtr = std::unique_ptr<TypeNode>;
using StmtPtr = std::unique_ptr<Stmt>;
using DeclPtr = std::unique_ptr<Decl>;

// `$Name(args)` attached to the following expression or declaration.
struct Decorator {
    SourceSpan span;
    std::string name;
    // `$command.name = value`: the overridden variable.
    std::string field;
    std::vector<ExprPtr> args;
};

enum class ExprKind {
    IntLiteral,
    FloatLiteral,
    StringLiteral,
    CharLiteral,
    BoolLiteral,
    Name,
    Unary,
    Binary,
    Assign,
    Conditional,
    Call,
    Member,
    Index,
    Postfix,
    InitList,
    Instance,
    BlockExpr,
    CompilerCall,
    NamedArg,
};

struct Expr {
    ExprKind kind = ExprKind::Name;
    SourceSpan span;

    // Literal text, identifier spelling or operator spelling.
    std::string text;
    // Qualified name parts (io::out -> {"io", "out"}).
    std::vector<std::string> path;

    std::vector<ExprPtr> args;
    ExprPtr lhs;
    ExprPtr rhs;
    ExprPtr third;
    std::vector<StmtPtr> stmts; // BlockExpr

    // true for postfix ++/-- and for the critical @! compiler call.
    bool flag = false;

    // `$Name(...)` decorators written before this expression.
    std::vector<Decorator> decorators;
};

enum class AstTypeKind {
    Named,
    Pointer,
    Reference,
    Array,
    Slice,
    Bracket,
    Union,
};

struct TypeNode {
    AstTypeKind kind = AstTypeKind::Named;
    SourceSpan span;

    std::vector<std::string> name;
    TypePtr element;
    ExprPtr size;

    // Union members: {name: type | name: type}.
    std::vector<std::pair<std::string, TypePtr>> fields;

    // Trailing ~ ("auto~").
    bool strong = false;

    // The standard version for this type was chosen explicitly ($Std(n)).
    bool explicitStd = false;

    // Variadic parameter limit (..256), -1 when absent.
    int variadicLimit = -1;
};

struct VarItem {
    SourceSpan span;
    std::vector<std::string> names; // var [a, b]: int
    TypePtr type;
    ExprPtr init;
};

struct Param {
    SourceSpan span;
    std::string name;
    TypePtr type;
    ExprPtr defaultValue;
    ExprPtr count; // el[n] in a parameter list
    bool save = false;
    bool isThis = false;
};

struct NamedReturn {
    std::string name;
    TypePtr type;
};

struct ReturnClause {
    SourceSpan span;
    std::string name;
    std::vector<TypePtr> types;
    std::vector<NamedReturn> named; // WIP: {a: T | b: U} : uobj
};

struct FunctionVariant {
    SourceSpan span;
    std::vector<Param> params;
    std::optional<ReturnClause> ret;
    std::vector<StmtPtr> body;
    // True when `{ ... }` was written, even if it is empty (`{}`).
    bool hasBody = false;

    // Contracts: `#? (cond)` guards the body, `# { ... }` is the default body
    // used when the guard fails.
    ExprPtr contractCond;
    std::vector<StmtPtr> defaultBody;

    // `$Name(...)` decorators on this variant.
    std::vector<Decorator> decorators;
};

enum class StmtKind {
    Expr,
    Var,
    Return,
    If,
    While,
    ForRange,
    ForC,
    Break,
    Continue,
    Block,
    Empty,
};

struct Stmt {
    StmtKind kind = StmtKind::Empty;
    SourceSpan span;

    ExprPtr expr;
    ExprPtr cond;
    ExprPtr step;
    ExprPtr rangeStart;
    ExprPtr rangeEnd;

    DeclPtr decl;
    std::vector<StmtPtr> body;
    std::vector<StmtPtr> elseBody;

    std::string rangeOp; // "<", "<=", ">", ">="
    std::string rangeVar;

    // Initializer of a C-style for loop (var declaration or expression).
    StmtPtr init;
};

enum class DeclKind {
    Var,
    VarBlock,
    Function,
    Oper,
    Class,
    Object,
    Form,
    Namespace,
    CompilerCall,
    Extern,
};

struct Decl {
    DeclKind kind = DeclKind::Var;
    SourceSpan span;

    std::string name;
    std::string baseName;
    std::vector<Decorator> decorators; // `$Name(...)` before the declaration
    std::string visibility; // "private", "public" or empty
    std::vector<std::string> attributes; // stable, unstable, inline, const, local, static

    TypePtr type;
    ExprPtr typeExpression; // declaration whose type is an expression
    ExprPtr init;
    std::vector<VarItem> vars;

    std::vector<FunctionVariant> variants;
    std::vector<DeclPtr> members;
    std::vector<StmtPtr> stmts; // @use { ... } bodies

    // Compiler functions.
    std::vector<ExprPtr> args;
    ExprPtr value;
    std::string signature;
    std::string operSymbol; // WIP: parsed custom operator symbol
    std::string library; // @extern("library") linker name
    std::string origin;  // source file an included declaration came from
    bool critical = false;
};

struct Module {
    std::vector<DeclPtr> decls;
};

const char* exprKindName(ExprKind kind);
const char* typeKindName(AstTypeKind kind);
const char* stmtKindName(StmtKind kind);
const char* declKindName(DeclKind kind);

// Prints a stable, indented AST dump. Used by tests and --dump-ast.
std::string dumpModule(const Module& module, const SourceManager& sources,
                       SourceId source);

} // namespace nlang
