// --==:: N Language. ::==--
// Module: N -> Compiler -> Core -> AST

#include "nlang/ast/ast.h"

#include <sstream>
#include <string>

namespace nlang {
namespace {

const char* literalTag(ExprKind kind) {
    switch (kind) {
    case ExprKind::IntLiteral: return "Int";
    case ExprKind::FloatLiteral: return "Float";
    case ExprKind::StringLiteral: return "String";
    case ExprKind::CharLiteral: return "Char";
    case ExprKind::BoolLiteral: return "Bool";
    default: return nullptr;
    }
}

std::string join(const std::vector<std::string>& parts) {
    std::string result;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i != 0) {
            result += "::";
        }
        result += parts[i];
    }
    return result;
}

struct Writer {
    std::ostringstream out;

    void line(int indent, const std::string& text) {
        out << std::string(static_cast<std::size_t>(indent), ' ') << text << '\n';
    }
};

std::string typeText(const TypeNode* type) {
    if (!type) {
        return "<none>";
    }

    std::string result;
    switch (type->kind) {
    case AstTypeKind::Named:
        result = join(type->name);
        break;
    case AstTypeKind::Pointer:
        result = typeText(type->element.get()) + "*";
        break;
    case AstTypeKind::Reference:
        result = typeText(type->element.get()) + "&";
        break;
    case AstTypeKind::Array:
        result = typeText(type->element.get()) + "[";
        result += type->size ? "N" : "*";
        result += "]";
        break;
    case AstTypeKind::Slice:
        result = typeText(type->element.get()) + "[]";
        break;
    case AstTypeKind::Bracket:
        result = "[" + typeText(type->element.get()) + "]";
        break;
    case AstTypeKind::Union:
        result = "{";
        for (std::size_t i = 0; i < type->fields.size(); ++i) {
            if (i != 0) {
                result += " | ";
            }
            result += type->fields[i].first + ": " +
                      typeText(type->fields[i].second.get());
        }
        result += "}";
        break;
    }

    if (type->strong) {
        result += "~";
    }
    if (type->variadicLimit >= 0) {
        result += ".." + std::to_string(type->variadicLimit);
    }
    return result;
}

void dumpExpr(Writer& writer, const Expr* expr, int indent);

void dumpExprChildren(Writer& writer, const Expr* expr, int indent) {
    if (expr->lhs) {
        dumpExpr(writer, expr->lhs.get(), indent);
    }
    if (expr->rhs) {
        dumpExpr(writer, expr->rhs.get(), indent);
    }
    if (expr->third) {
        dumpExpr(writer, expr->third.get(), indent);
    }
    for (const auto& arg : expr->args) {
        dumpExpr(writer, arg.get(), indent);
    }
    for (const auto& stmt : expr->stmts) {
        writer.line(indent, std::string("Stmt ") + stmtKindName(stmt->kind));
        // Bodies of block expressions are printed through their statements.
        if (stmt->expr) {
            dumpExpr(writer, stmt->expr.get(), indent + 2);
        }
        for (const auto& inner : stmt->body) {
            writer.line(indent + 2,
                        std::string("Stmt ") + stmtKindName(inner->kind));
        }
    }
}

void dumpExpr(Writer& writer, const Expr* expr, int indent) {
    if (!expr) {
        writer.line(indent, "Expr <null>");
        return;
    }

    std::ostringstream head;
    head << "Expr " << exprKindName(expr->kind);

    if (const char* tag = literalTag(expr->kind)) {
        head << " " << tag << "(" << expr->text << ")";
    } else if (expr->kind == ExprKind::Name) {
        head << " " << join(expr->path);
    } else if (!expr->text.empty()) {
        head << " '" << expr->text << "'";
    }
    writer.line(indent, head.str());

    dumpExprChildren(writer, expr, indent + 2);
}

void dumpStmt(Writer& writer, const Stmt* stmt, int indent) {
    if (!stmt) {
        return;
    }

    writer.line(indent, std::string("Stmt ") + stmtKindName(stmt->kind));

    if (stmt->decl) {
        writer.line(indent + 2, "Decl Var");
        for (const auto& item : stmt->decl->vars) {
            std::ostringstream line;
            line << "Var";
            for (const auto& name : item.names) {
                line << " " << name;
            }
            if (item.type) {
                line << ": " << typeText(item.type.get());
            }
            writer.line(indent + 4, line.str());
            if (item.init) {
                dumpExpr(writer, item.init.get(), indent + 4);
            }
        }
    }

    if (stmt->expr) {
        dumpExpr(writer, stmt->expr.get(), indent + 2);
    }
    if (stmt->cond) {
        writer.line(indent + 2, "Cond");
        dumpExpr(writer, stmt->cond.get(), indent + 4);
    }
    if (stmt->rangeStart) {
        writer.line(indent + 2, "Range");
        dumpExpr(writer, stmt->rangeStart.get(), indent + 4);
        dumpExpr(writer, stmt->rangeEnd.get(), indent + 4);
        writer.line(indent + 4,
                    "As " + stmt->rangeVar + " '" + stmt->rangeOp + "'");
    }
    if (stmt->init) {
        dumpStmt(writer, stmt->init.get(), indent + 2);
    }
    if (stmt->step) {
        writer.line(indent + 2, "Step");
        dumpExpr(writer, stmt->step.get(), indent + 4);
    }

    if (!stmt->body.empty()) {
        writer.line(indent + 2, "Body");
        for (const auto& inner : stmt->body) {
            dumpStmt(writer, inner.get(), indent + 4);
        }
    }
    if (!stmt->elseBody.empty()) {
        writer.line(indent + 2, "Else");
        for (const auto& inner : stmt->elseBody) {
            dumpStmt(writer, inner.get(), indent + 4);
        }
    }
}

void dumpDecl(Writer& writer, const Decl* decl, int indent) {
    if (!decl) {
        return;
    }

    std::ostringstream head;
    head << "Decl " << declKindName(decl->kind);
    if (!decl->name.empty()) {
        head << " " << decl->name;
    }
    if (!decl->attributes.empty()) {
        head << " attrs=";
        for (std::size_t i = 0; i < decl->attributes.size(); ++i) {
            head << (i == 0 ? "" : ",") << decl->attributes[i];
        }
    }
    if (!decl->visibility.empty()) {
        head << " vis=" << decl->visibility;
    }
    if (!decl->baseName.empty()) {
        head << " base=" << decl->baseName;
    }
    writer.line(indent, head.str());

    if (!decl->vars.empty()) {
        for (const auto& item : decl->vars) {
            std::ostringstream line;
            line << "Var";
            for (const auto& name : item.names) {
                line << " " << name;
            }
            if (item.type) {
                line << ": " << typeText(item.type.get());
            }
            writer.line(indent + 2, line.str());
            if (item.init) {
                dumpExpr(writer, item.init.get(), indent + 4);
            }
        }
    }

    if (decl->type) {
        writer.line(indent + 2, "Type " + typeText(decl->type.get()));
    }
    if (decl->typeExpression) {
        writer.line(indent + 2, "TypeExpr");
        dumpExpr(writer, decl->typeExpression.get(), indent + 4);
    }
    if (decl->init) {
        dumpExpr(writer, decl->init.get(), indent + 2);
    }

    for (const auto& variant : decl->variants) {
        writer.line(indent + 2, "Variant");
        if (variant.ret) {
            std::ostringstream line;
            line << "Return";
            if (!variant.ret->name.empty()) {
                line << " name=" << variant.ret->name;
            }
            for (const auto& type : variant.ret->types) {
                line << " " << typeText(type.get());
            }
            writer.line(indent + 4, line.str());
        }
        for (const auto& param : variant.params) {
            std::ostringstream line;
            line << "Param";
            if (!param.name.empty()) {
                line << " " << param.name;
            }
            if (param.type) {
                line << ": " << typeText(param.type.get());
            }
            if (param.isThis) {
                line << " this";
            }
            if (param.save) {
                line << " save";
            }
            writer.line(indent + 4, line.str());
            if (param.defaultValue) {
                dumpExpr(writer, param.defaultValue.get(), indent + 6);
            }
        }
        if (!variant.body.empty()) {
            writer.line(indent + 4, "Body");
            for (const auto& stmt : variant.body) {
                dumpStmt(writer, stmt.get(), indent + 6);
            }
        }
    }

    for (const auto& member : decl->members) {
        dumpDecl(writer, member.get(), indent + 2);
    }
    for (const auto& stmt : decl->stmts) {
        dumpStmt(writer, stmt.get(), indent + 2);
    }
    for (const auto& arg : decl->args) {
        dumpExpr(writer, arg.get(), indent + 2);
    }
    if (decl->value) {
        dumpExpr(writer, decl->value.get(), indent + 2);
    }
    if (!decl->signature.empty()) {
        writer.line(indent + 2, "Signature " + decl->signature);
    }
}

} // namespace

const char* exprKindName(ExprKind kind) {
    switch (kind) {
    case ExprKind::IntLiteral: return "IntLiteral";
    case ExprKind::FloatLiteral: return "FloatLiteral";
    case ExprKind::StringLiteral: return "StringLiteral";
    case ExprKind::CharLiteral: return "CharLiteral";
    case ExprKind::BoolLiteral: return "BoolLiteral";
    case ExprKind::Name: return "Name";
    case ExprKind::Unary: return "Unary";
    case ExprKind::Binary: return "Binary";
    case ExprKind::Assign: return "Assign";
    case ExprKind::Conditional: return "Conditional";
    case ExprKind::Call: return "Call";
    case ExprKind::Member: return "Member";
    case ExprKind::Index: return "Index";
    case ExprKind::Postfix: return "Postfix";
    case ExprKind::InitList: return "InitList";
    case ExprKind::Instance: return "Instance";
    case ExprKind::BlockExpr: return "BlockExpr";
    case ExprKind::CompilerCall: return "CompilerCall";
    case ExprKind::NamedArg: return "NamedArg";
    }
    return "Unknown";
}

const char* typeKindName(AstTypeKind kind) {
    switch (kind) {
    case AstTypeKind::Named: return "Named";
    case AstTypeKind::Pointer: return "Pointer";
    case AstTypeKind::Reference: return "Reference";
    case AstTypeKind::Array: return "Array";
    case AstTypeKind::Slice: return "Slice";
    case AstTypeKind::Bracket: return "Bracket";
    case AstTypeKind::Union: return "Union";
    }
    return "Unknown";
}

const char* stmtKindName(StmtKind kind) {
    switch (kind) {
    case StmtKind::Expr: return "Expr";
    case StmtKind::Var: return "Var";
    case StmtKind::Return: return "Return";
    case StmtKind::If: return "If";
    case StmtKind::While: return "While";
    case StmtKind::ForRange: return "ForRange";
    case StmtKind::ForC: return "ForC";
    case StmtKind::Break: return "Break";
    case StmtKind::Continue: return "Continue";
    case StmtKind::Block: return "Block";
    case StmtKind::Empty: return "Empty";
    }
    return "Unknown";
}

const char* declKindName(DeclKind kind) {
    switch (kind) {
    case DeclKind::Var: return "Var";
    case DeclKind::VarBlock: return "VarBlock";
    case DeclKind::Function: return "Function";
    case DeclKind::Oper: return "Oper";
    case DeclKind::Class: return "Class";
    case DeclKind::Object: return "Object";
    case DeclKind::Form: return "Form";
    case DeclKind::Namespace: return "Namespace";
    case DeclKind::CompilerCall: return "CompilerCall";
    case DeclKind::Extern: return "Extern";
    }
    return "Unknown";
}

std::string dumpModule(const Module& module, const SourceManager& sources,
                       SourceId source) {
    (void)sources;
    (void)source;

    Writer writer;
    writer.line(0, "Module");
    for (const auto& decl : module.decls) {
        dumpDecl(writer, decl.get(), 2);
    }
    return writer.out.str();
}

} // namespace nlang
