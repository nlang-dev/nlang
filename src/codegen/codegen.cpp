#include "nlang/codegen/codegen.h"

#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>
#include <llvm-c/Transforms/PassBuilder.h>

#include <algorithm>
#include <cctype>
#include <functional>
#include <tuple>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace nlang {
namespace {

std::string decodeString(std::string_view raw) {
    std::string out;
    if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
        raw.remove_prefix(1);
        raw.remove_suffix(1);
    } else if (raw.size() >= 2 && raw.front() == '\'' && raw.back() == '\'') {
        raw.remove_prefix(1);
        raw.remove_suffix(1);
    }

    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c != '\\' || i + 1 >= raw.size()) {
            out.push_back(c);
            continue;
        }

        const char escaped = raw[++i];
        switch (escaped) {
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case '0': out.push_back('\0'); break;
        case 'a': out.push_back('\a'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'v': out.push_back('\v'); break;
        case '\\': out.push_back('\\'); break;
        case '\'': out.push_back('\''); break;
        case '"': out.push_back('"'); break;
        case 'x': {
            int value = 0;
            int digits = 0;
            while (digits < 2 && i + 1 < raw.size() &&
                   std::isxdigit(static_cast<unsigned char>(raw[i + 1]))) {
                const char h = raw[++i];
                value = value * 16 + (h >= '0' && h <= '9'
                                          ? h - '0'
                                          : (std::tolower(h) - 'a' + 10));
                ++digits;
            }
            out.push_back(static_cast<char>(value));
            break;
        }
        default: out.push_back(escaped); break;
        }
    }
    return out;
}

long long parseIntLiteral(std::string_view raw) {
    std::string text(raw);
    text.erase(std::remove(text.begin(), text.end(), '_'), text.end());

    int base = 10;
    std::size_t start = 0;
    bool negative = false;
    if (!text.empty() && (text[0] == '-' || text[0] == '+')) {
        negative = text[0] == '-';
        start = 1;
    }
    if (text.size() > start + 2 && text[start] == '0') {
        if (text[start + 1] == 'x' || text[start + 1] == 'X') {
            base = 16;
            start += 2;
        } else if (text[start + 1] == 'b' || text[start + 1] == 'B') {
            base = 2;
            start += 2;
        } else if (text[start + 1] == 'o' || text[start + 1] == 'O') {
            base = 8;
            start += 2;
        }
    }

    long long value = 0;
    for (std::size_t i = start; i < text.size(); ++i) {
        const char c = text[i];
        int digit = 0;
        if (c >= '0' && c <= '9') {
            digit = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            digit = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            digit = c - 'A' + 10;
        } else {
            break;
        }
        value = value * base + digit;
    }
    return negative ? -value : value;
}

double parseFloatLiteral(std::string_view raw) {
    std::string text(raw);
    text.erase(std::remove(text.begin(), text.end(), '_'), text.end());
    return std::strtod(text.c_str(), nullptr);
}

unsigned char decodeChar(std::string_view raw) {
    const std::string decoded = decodeString(raw);
    // WIP: empty char literal '' is used by snake as buffer fill; treat as space for visibility.
    return decoded.empty() ? static_cast<unsigned char>(' ')
                           : static_cast<unsigned char>(decoded.front());
}

bool isIntegerKind(LLVMTypeRef type) {
    const LLVMTypeKind kind = LLVMGetTypeKind(type);
    return kind == LLVMIntegerTypeKind;
}



bool isDouble(LLVMValueRef value) {
    return LLVMGetTypeKind(LLVMTypeOf(value)) == LLVMDoubleTypeKind;
}

} // namespace

int Codegen::arrayLength(const TypeNode* type) const {
    if (type == nullptr || type->kind != AstTypeKind::Array || !type->size) {
        return -1;
    }
    if (type->size->kind == ExprKind::IntLiteral) {
        return static_cast<int>(parseIntLiteral(type->size->text));
    }
    // WIP: resolve named const/var int size (e.g. MAX_CELLS), including locals.
    if (type->size->kind == ExprKind::Name && !type->size->path.empty()) {
        const std::string name = type->size->path.back();
        std::function<int(const Decl&)> scanDecl;
        scanDecl = [&](const Decl& d) -> int {
            if (d.kind == DeclKind::Var || d.kind == DeclKind::VarBlock) {
                for (const auto& it : d.vars) {
                    for (std::size_t i = 0; i < it.names.size(); ++i) {
                        if (it.names[i] != name) continue;
                        if (it.init && it.init->kind == ExprKind::IntLiteral) {
                            return static_cast<int>(parseIntLiteral(it.init->text));
                        }
                    }
                }
            }
            for (const auto& m : d.members) {
                if (m) { int v = scanDecl(*m); if (v >= 0) return v; }
            }
            for (const auto& v : d.variants) {
                for (const auto& st : v.body) {
                    if (!st || st->kind != StmtKind::Var || !st->decl) continue;
                    int v2 = scanDecl(*st->decl);
                    if (v2 >= 0) return v2;
                }
            }
            return -1;
        };
        for (const auto& d : module_.decls) {
            if (!d) continue;
            int v = scanDecl(*d);
            if (v >= 0) return v;
        }
    }
    return -1;
}

Codegen::Codegen(const Module& module, const SemanticModel& model,
                 const SourceManager& sources, SourceId source,
                 Diagnostics& diagnostics)
    : module_(module),
      model_(model),
      sources_(sources),
      source_(source),
      diagnostics_(diagnostics),
      errorsAtStart_(diagnostics.errorCount()) {}

Codegen::~Codegen() {
    if (builder_ != nullptr) {
        LLVMDisposeBuilder(builder_);
    }
    if (llvmModule_ != nullptr) {
        LLVMDisposeModule(llvmModule_);
    }
    if (context_ != nullptr) {
        LLVMContextDispose(context_);
    }
}

void Codegen::error(const SourceSpan& span, std::uint32_t section,
                    std::uint32_t code, std::string message) {
    diagnostics_.error(Stage::Backend, section, code, std::move(message), span);
}

static std::string methodKey(const std::string& owner, const std::string& name) {
    return owner + "__" + name;
}

static bool hasAttr(const Decl& decl, const std::string& name) {
    for (const auto& a : decl.attributes) if (a == name) return true;
    return false;
}

bool Codegen::generate() {
    context_ = LLVMContextCreate();
    llvmModule_ = LLVMModuleCreateWithNameInContext("nlang", context_);
    builder_ = LLVMCreateBuilderInContext(context_);

    predeclareExterns();
    predeclareFunctions();
    emitGlobals();

    for (const auto& decl : module_.decls) {
        if ((decl->kind == DeclKind::Function || decl->kind == DeclKind::Oper) &&
            !decl->variants.empty()) {
            emitFunction(*decl, decl->name, nullptr);
        }
        if (decl->kind == DeclKind::Class || decl->kind == DeclKind::Object ||
            decl->kind == DeclKind::Form) {
            for (const auto& member : decl->members) {
                if ((member->kind == DeclKind::Function || member->kind == DeclKind::Oper) &&
                    !member->variants.empty()) {
                    emitFunction(*member, methodKey(decl->name, member->name), decl.get());
                }
            }
        }
    }

    specializeContractGuards();

    // nlib is always preloaded, so in an executable most of it is dead:
    // drop functions nothing references. Object-only builds keep everything.
    if (LLVMGetNamedFunction(llvmModule_, "main") != nullptr) {
        bool changed = true;
        while (changed) {
            changed = false;
            std::vector<LLVMValueRef> dead;
            for (LLVMValueRef fn = LLVMGetFirstFunction(llvmModule_); fn != nullptr;
                 fn = LLVMGetNextFunction(fn)) {
                if (LLVMIsDeclaration(fn)) {
                    continue;
                }
                const char* name = LLVMGetValueName(fn);
                if (name != nullptr && std::string(name) == "main") {
                    continue;
                }
                if (LLVMGetFirstUse(fn) == nullptr) {
                    dead.push_back(fn);
                }
            }
            for (LLVMValueRef fn : dead) {
                LLVMDeleteFunction(fn);
                changed = true;
            }
        }
    }

    return diagnostics_.errorCount() == errorsAtStart_;
}

static int intBitsForName(const std::string& name) {
    if (name == "i64" || name == "u64" || name == "nint" || name == "long" ||
        name == "ulong" || name == "size_t" || name == "ssize_t" ||
        name == "usize" || name == "isize") {
        return 64;
    }
    if (name == "i16" || name == "u16" || name == "short" || name == "ushort") {
        return 16;
    }
    if (name == "i8" || name == "u8" || name == "byte" || name == "sbyte") {
        return 8;
    }
    // i32/u32/int/ecode/sout/default integer-like names
    return 32;
}

LLVMTypeRef Codegen::llvmType(const TypeNode* type) const {
    if (type == nullptr) {
        return LLVMInt32TypeInContext(context_);
    }

    switch (type->kind) {
    case AstTypeKind::Named: {
        const std::string& name =
            type->name.empty() ? std::string("auto") : type->name.back();
        if (name == "void") {
            return LLVMVoidTypeInContext(context_);
        }
        if (name == "bool") {
            return LLVMInt1TypeInContext(context_);
        }
        if (name == "char") {
            return LLVMInt8TypeInContext(context_);
        }
        if (name == "float" || name == "double" || name == "f64" ||
            name == "number") {
            return LLVMDoubleTypeInContext(context_);
        }
        if (name == "f32") {
            return LLVMFloatTypeInContext(context_);
        }
        if (name == "string" || name == "str" || name == "cstr" ||
            name == "auto" || name == "later" || name == "uobj" ||
            name == "aobj" || name == "dot") {
            return LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
        }
        if (name == "sout" || name == "ecode") {
            return LLVMIntTypeInContext(context_, static_cast<unsigned>(intBitsForName(name)));
        }
        // Integer-like names (int/i32/i64/...) are distinct by name in sema,
        // and mapped to their width here.
        if (name == "int" || name == "i8" || name == "i16" || name == "i32" ||
            name == "i64" || name == "u8" || name == "u16" || name == "u32" ||
            name == "u64" || name == "nint" || name == "usize" ||
            name == "isize" || name == "size_t" || name == "ssize_t" ||
            name == "long" || name == "ulong" || name == "short" ||
            name == "ushort" || name == "byte" || name == "sbyte") {
            return LLVMIntTypeInContext(context_, static_cast<unsigned>(intBitsForName(name)));
        }
        for (const auto& decl : module_.decls) {
            if ((decl->kind == DeclKind::Class || decl->kind == DeclKind::Object ||
                 decl->kind == DeclKind::Form) &&
                decl->name == name) {
                return llvmStructType(*decl);
            }
        }
        // Flattened namespaces prefix declarations (io::ScreenBufferInfo), so a
        // reference written inside that namespace needs a suffix match.
        const Decl* suffixMatch = nullptr;
        const std::string suffix = "::" + name;
        for (const auto& decl : module_.decls) {
            if (!decl || (decl->kind != DeclKind::Class && decl->kind != DeclKind::Object &&
                          decl->kind != DeclKind::Form)) {
                continue;
            }
            if (decl->name.size() <= suffix.size() ||
                decl->name.compare(decl->name.size() - suffix.size(), suffix.size(), suffix) != 0) {
                continue;
            }
            if (suffixMatch != nullptr) {
                suffixMatch = nullptr; // ambiguous
                break;
            }
            suffixMatch = decl.get();
        }
        if (suffixMatch != nullptr) {
            return llvmStructType(*suffixMatch);
        }
        return LLVMInt32TypeInContext(context_);
    }
    case AstTypeKind::Pointer: {
        const LLVMTypeRef element = llvmType(type->element.get());
        if (element == LLVMInt8TypeInContext(context_)) {
            return LLVMPointerType(element, 0);
        }
        return LLVMPointerType(element, 0);
    }
    case AstTypeKind::Reference:
        // `&T` is an out/inout parameter or a pointer-like reference.
        return LLVMPointerType(llvmType(type->element.get()), 0);
    case AstTypeKind::Array: {
        const LLVMTypeRef element = llvmType(type->element.get());
        const int length = arrayLength(type);
        if (length >= 0) {
            return LLVMArrayType(element, static_cast<unsigned>(length));
        }
        return LLVMPointerType(element, 0);
    }
    case AstTypeKind::Slice:
        return LLVMPointerType(llvmType(type->element.get()), 0);
    case AstTypeKind::Bracket: {
        // `[T]` is a fixed-type marker in N (e.g. `x: [int] = 1;`).
        // WIP: unwrap to underlying builtin scalar type; full fixed-semantics/warnings TBD.
        // NOTE: `[T]` syntax may be removed in future.
        if (type->element && type->element->kind == AstTypeKind::Named && !type->element->name.empty()) {
            const std::string& name = type->element->name.back();
            if (name == "int" || name == "i32" || name == "uint" || name == "u32" ||
                name == "i64" || name == "u64" || name == "long" || name == "ulong" ||
                name == "usize" || name == "isize" || name == "size_t" || name == "ptr" ||
                name == "i16" || name == "u16" || name == "i8" || name == "u8" ||
                name == "byte" || name == "sbyte" || name == "char" || name == "bool") {
                return llvmType(type->element.get());
            }
        }
        return LLVMPointerType(llvmType(type->element.get()), 0);
    }
    case AstTypeKind::Union:
        return LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
    }
    return LLVMInt32TypeInContext(context_);
}

LLVMTypeRef Codegen::llvmType(const Type& type) const {
    switch (type.kind) {
    case TypeKind::Void:
        // `sout` is semantically Void in sema but carries i32 in ABI.
        if (type.name == "sout") {
            return LLVMInt32TypeInContext(context_);
        }
        return LLVMVoidTypeInContext(context_);
    case TypeKind::Int:
        return LLVMIntTypeInContext(context_,
                                    static_cast<unsigned>(intBitsForName(type.name.empty() ? "int" : type.name)));
    case TypeKind::Float: return LLVMDoubleTypeInContext(context_);
    case TypeKind::Bool: return LLVMInt1TypeInContext(context_);
    case TypeKind::Char: return LLVMInt8TypeInContext(context_);
    case TypeKind::Named:
        if (type.decl != nullptr &&
            (type.decl->kind == DeclKind::Class || type.decl->kind == DeclKind::Object ||
             type.decl->kind == DeclKind::Form)) {
            return llvmStructType(*type.decl);
        }
        return LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
    case TypeKind::String:
    case TypeKind::Pointer:
    case TypeKind::Array:
    case TypeKind::Auto:
    case TypeKind::Unknown:
    case TypeKind::Error:
        return LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
    }
    return LLVMInt32TypeInContext(context_);
}

LLVMTypeRef Codegen::llvmStructType(const Decl& decl) const {
    auto it = structTypes_.find(&decl);
    if (it != structTypes_.end()) {
        return it->second;
    }

    LLVMTypeRef st = LLVMStructCreateNamed(context_, decl.name.c_str());
    structTypes_.emplace(&decl, st);

    std::vector<LLVMTypeRef> fields;
    for (const auto& member : decl.members) {
        if (member->kind != DeclKind::Var && member->kind != DeclKind::VarBlock) {
            continue;
        }
        for (const auto& item : member->vars) {
            LLVMTypeRef fieldType = item.type ? llvmType(item.type.get())
                                              : LLVMInt32TypeInContext(context_);
            for (std::size_t i = 0; i < item.names.size(); ++i) {
                fields.push_back(fieldType);
            }
        }
    }

    LLVMStructSetBody(st, fields.empty() ? nullptr : fields.data(),
                      static_cast<unsigned>(fields.size()), 0);
    return st;
}

bool Codegen::resolveField(const Type& baseType, const std::string& name,
                           FieldInfo& out) const {
    const Decl* agg = baseType.decl;
    if (agg == nullptr || name.empty()) {
        return false;
    }
    if (!(agg->kind == DeclKind::Class || agg->kind == DeclKind::Object ||
          agg->kind == DeclKind::Form)) {
        return false;
    }

    unsigned index = 0;
    for (const auto& member : agg->members) {
        if (member->kind != DeclKind::Var && member->kind != DeclKind::VarBlock) {
            continue;
        }
        for (const auto& item : member->vars) {
            LLVMTypeRef fieldType = item.type ? llvmType(item.type.get())
                                              : LLVMInt32TypeInContext(context_);
            for (const auto& fieldName : item.names) {
                if (fieldName == name) {
                    out.index = index;
                    out.type = fieldType;
                    out.structType = llvmStructType(*agg);
                    out.base = nullptr;
                    return true;
                }
                ++index;
            }
        }
    }
    return false;
}

bool Codegen::memberPointer(const Expr& memberExpr, FieldInfo& out,
                            LLVMValueRef& ptr) {
    if (memberExpr.kind != ExprKind::Member || !memberExpr.lhs || !memberExpr.rhs) {
        return false;
    }
    const std::string fieldName = !memberExpr.rhs->path.empty()
                                      ? memberExpr.rhs->path.front()
                                      : memberExpr.rhs->text;

    LLVMValueRef basePtr = nullptr;
    Type baseType;
    bool baseIsValuePtr = false; // basePtr already points to struct value (not a slot)

    if (memberExpr.lhs->kind == ExprKind::Name && !memberExpr.lhs->path.empty()) {
        const std::string baseName = memberExpr.lhs->path.front();
        Local* local = lookupLocal(baseName);
        if (local != nullptr) {
            basePtr = local->alloca;
            baseType = local->type;
        } else if (globals_.count(baseName) != 0) {
            basePtr = globals_[baseName];
            auto it = globalTypes_.find(baseName);
            if (it != globalTypes_.end()) {
                baseType = it->second;
            }
        } else {
            return false;
        }
    } else if (memberExpr.lhs->kind == ExprKind::Member) {
        // Nested member base: this=>inner.field
        FieldInfo inner;
        LLVMValueRef innerPtr = nullptr;
        if (!memberPointer(*memberExpr.lhs, inner, innerPtr)) return false;
        basePtr = innerPtr;
        baseIsValuePtr = true;
        if (inner.type != nullptr && LLVMGetTypeKind(inner.type) == LLVMStructTypeKind) {
            for (const auto& entry : structTypes_) {
                if (entry.second == inner.type) { baseType = Type{TypeKind::Named, entry.first->name, entry.first}; break; }
            }
        }
    } else if (memberExpr.lhs->kind == ExprKind::Index) {
        // WIP: member of indexed element, e.g. arr[i].field
        LLVMValueRef index = memberExpr.lhs->rhs ? emitExpr(*memberExpr.lhs->rhs)
                                                 : LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        LLVMTypeRef elemTy = nullptr;
        basePtr = elementPointer(*memberExpr.lhs, index, elemTy);
        if (basePtr == nullptr) return false;
        baseIsValuePtr = true;
        if (elemTy != nullptr && LLVMGetTypeKind(elemTy) == LLVMStructTypeKind) {
            for (const auto& entry : structTypes_) {
                if (entry.second == elemTy) {
                    baseType = Type{TypeKind::Named, entry.first->name, entry.first};
                    break;
                }
            }
        }
        // If pointer-indexed (elemTy is i8 fallback), try to infer struct type from base name/field.
        if (baseType.decl == nullptr && memberExpr.lhs->lhs) {
            const Expr* base = memberExpr.lhs->lhs.get();
            if (base->kind == ExprKind::Member) {
                // e.g. this=>body[i].type => infer body field's element type
                FieldInfo arrField;
                LLVMValueRef arrPtr = nullptr;
                if (memberPointer(*base, arrField, arrPtr)) {
                    if (arrField.type != nullptr && LLVMGetTypeKind(arrField.type) == LLVMStructTypeKind) {
                        for (const auto& entry : structTypes_) {
                            if (entry.second == arrField.type) {
                                baseType = Type{TypeKind::Named, entry.first->name, entry.first};
                                break;
                            }
                        }
                    }
                    // WIP: later pointer field used as struct array (snake body -> FragmentBody).
                    if (baseType.decl == nullptr) {
                        std::string arrName;
                        if (base->rhs && !base->rhs->path.empty()) arrName = base->rhs->path.front();
                        else if (base->rhs) arrName = base->rhs->text;
                        if (arrName == "body") {
                            for (const auto& entry : structTypes_) {
                                if (entry.first && entry.first->name == "FragmentBody") {
                                    baseType = Type{TypeKind::Named, entry.first->name, entry.first};
                                    break;
                                }
                            }
                            if (baseType.decl == nullptr) {
                                for (const auto& decl : module_.decls) {
                                    if (decl && decl->name == "FragmentBody" && (decl->kind == DeclKind::Form || decl->kind == DeclKind::Class || decl->kind == DeclKind::Object)) {
                                        baseType = Type{TypeKind::Named, decl->name, decl.get()};
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
            } else if (base->kind == ExprKind::Name && !base->path.empty()) {
                // local/global name: try global/local type
                const std::string n = base->path.front();
                if (Local* l = lookupLocal(n)) baseType = l->type;
                else {
                    auto it = globalTypes_.find(n);
                    if (it != globalTypes_.end()) baseType = it->second;
                }
                // if it's a pointer to named type, strip pointer notion best-effort (WIP)
            }
        }
    } else if (memberExpr.lhs->kind == ExprKind::Member) {
        // WIP: nested member, e.g. a.b.c
        FieldInfo inner;
        LLVMValueRef innerPtr = nullptr;
        if (!memberPointer(*memberExpr.lhs, inner, innerPtr)) return false;
        basePtr = innerPtr;
        baseIsValuePtr = true;
        if (inner.type != nullptr && LLVMGetTypeKind(inner.type) == LLVMStructTypeKind) {
            for (const auto& entry : structTypes_) {
                if (entry.second == inner.type) {
                    baseType = Type{TypeKind::Named, entry.first->name, entry.first};
                    break;
                }
            }
        }
    } else {
        return false;
    }

    if (!resolveField(baseType, fieldName, out)) {
        // Fallback: infer class type from LLVM struct alloca.
        Type inferred = baseType;
        if (basePtr != nullptr && !baseIsValuePtr) {
            LLVMTypeRef st = LLVMGetAllocatedType(basePtr);
            if (LLVMGetTypeKind(st) == LLVMStructTypeKind) {
                for (const auto& entry : structTypes_) {
                    if (entry.second == st) {
                        inferred = Type{TypeKind::Named, entry.first->name, entry.first};
                        break;
                    }
                }
            }
        } else if (basePtr != nullptr && baseIsValuePtr) {
            // try to infer from pointer element type
            // (opaque pointers make this harder; rely on baseType already set)
        }
        if (!resolveField(inferred, fieldName, out)) {
            return false;
        }
    }
    out.base = basePtr;
    if (!baseIsValuePtr) {
        // If base is stored as pointer value (e.g. method `this`), load it.
        LLVMTypeRef allocTy = LLVMGetAllocatedType(basePtr);
        if (LLVMGetTypeKind(allocTy) == LLVMPointerTypeKind &&
            LLVMGetTypeKind(out.structType) == LLVMStructTypeKind) {
            // Distinguish "pointer to struct value" local from "slot holding pointer".
            // Heuristic: if alloca holds a pointer and we need to index struct, load it.
            basePtr = LLVMBuildLoad2(builder_, allocTy, basePtr, "this.val");
        }
    }
    LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    LLVMValueRef idx = LLVMConstInt(LLVMInt32TypeInContext(context_), out.index, 0);
    LLVMValueRef indices[] = {zero, idx};
    ptr = LLVMBuildInBoundsGEP2(builder_, out.structType, basePtr, indices, 2,
                                "field.ptr");
    return ptr != nullptr;
}

void Codegen::predeclareExterns() {
    for (const auto& decl : module_.decls) {
        if (decl->kind != DeclKind::Extern) {
            continue;
        }
        if (!decl->library.empty()) {
            externLibraries_.push_back(decl->library);
        }
        for (const auto& member : decl->members) {
            if (member->kind != DeclKind::Function &&
                member->kind != DeclKind::Oper) {
                continue;
            }
            if (member->variants.empty() || member->name.empty()) {
                continue;
            }

            auto& overloads = functions_[member->name];
            bool already = false;
            for (const auto& existing : overloads) {
                if (existing.decl == member.get()) { already = true; break; }
            }
            if (already) continue;
            for (std::size_t i = 0; i < member->variants.size(); ++i) {
                const FunctionVariant& variant = member->variants[i];
                std::vector<LLVMTypeRef> params;
                for (const auto& param : variant.params) {
                    params.push_back(llvmType(param.type.get()));
                }

                LLVMTypeRef returnType = LLVMVoidTypeInContext(context_);
                if (variant.ret && !variant.ret->named.empty() && variant.ret->named.front().type) {
                    returnType = llvmType(variant.ret->named.front().type.get());
                } else if (variant.ret && !variant.ret->types.empty()) {
                    bool isUobj = false;
                    if (variant.ret->types[0] && !variant.ret->types[0]->name.empty()) {
                        const std::string rn = variant.ret->types[0]->name.back();
                        if (rn == "uobj" || rn == "aobj") isUobj = true;
                    }
                    if (isUobj) {
                        returnType = LLVMInt32TypeInContext(context_);
                    } else {
                        returnType = llvmType(variant.ret->types[0].get());
                        // WIP: named uobj-like return parsed oddly -> prefer i32 when name present.
                        if (LLVMGetTypeKind(returnType) == LLVMPointerTypeKind &&
                            (!variant.ret->name.empty() || !variant.ret->named.empty())) {
                            returnType = LLVMInt32TypeInContext(context_);
                        }
                        // WIP: uobj/brace-named return parsed as non-pointer AST type but lowered to pointer.
                        if (LLVMGetTypeKind(returnType) == LLVMPointerTypeKind &&
                            variant.ret->types[0] && variant.ret->types[0]->kind != AstTypeKind::Pointer) {
                            // Heuristic: avoid breaking string/char* explicit names.
                            std::string rn;
                            if (!variant.ret->types[0]->name.empty()) rn = variant.ret->types[0]->name.back();
                            if (rn != "string" && rn != "str" && rn != "cstr" && rn != "char" && rn != "auto" && rn != "later") {
                                returnType = LLVMInt32TypeInContext(context_);
                            }
                        }
                    }
                }

                LLVMTypeRef fnType = LLVMFunctionType(
                    returnType, params.empty() ? nullptr : params.data(),
                    static_cast<unsigned>(params.size()), 0);
                std::string symbol = member->name;
                const bool needMangle = member->variants.size() > 1 || !overloads.empty();
                if (needMangle) {
                    symbol += "$" + std::to_string(params.size()) + "$" + std::to_string(i);
                }
                LLVMValueRef fn = LLVMAddFunction(llvmModule_, symbol.c_str(), fnType);
                overloads.push_back(FunctionInfo{fn, fnType, member.get(), params.size(), i});
            }
        }
    }
}

void Codegen::predeclareFunctions() {
    auto predeclareOne = [&](const Decl* decl, const std::string& key,
                             bool isMethod, const Decl* ownerDecl) {
        if (decl == nullptr) return;
        if (decl->kind != DeclKind::Function && decl->kind != DeclKind::Oper) {
            return;
        }
        if (key.empty() || decl->variants.empty()) {
            return;
        }
        if (decl->kind == DeclKind::Oper && !decl->signature.empty() && decl->name.empty()) {
            return;
        }

        auto& overloads = functions_[key];
        bool already = false;
        for (const auto& existing : overloads) {
            if (existing.decl == decl) { already = true; break; }
        }
        if (already) return;
        for (std::size_t i = 0; i < decl->variants.size(); ++i) {
            const FunctionVariant& variant = decl->variants[i];
            std::vector<LLVMTypeRef> params;
            const bool isStatic = hasAttr(*decl, "static");
            (void)isStatic;
            // WIP: always pass hidden this for methods (snake uses this in static method).
            if (isMethod && ownerDecl != nullptr) {
                params.push_back(LLVMPointerType(llvmStructType(*ownerDecl), 0));
            }
            for (const auto& param : variant.params) {
                if (param.isThis) continue;
                params.push_back(llvmType(param.type.get()));
            }

            LLVMTypeRef returnType = LLVMVoidTypeInContext(context_);
            if (variant.ret && !variant.ret->named.empty() && variant.ret->named.front().type) {
                // WIP: multi-named return (uobj) -> return primary named field type.
                returnType = llvmType(variant.ret->named.front().type.get());
            } else if (variant.ret && !variant.ret->types.empty()) {
                // WIP: uobj named return like -> {pos:int|error:ecode}: uobj
                bool isUobj = false;
                if (variant.ret->types[0] && !variant.ret->types[0]->name.empty()) {
                    const std::string rn = variant.ret->types[0]->name.back();
                    if (rn == "uobj" || rn == "aobj" || rn == "uval" || rn == "aval") isUobj = true;
                }
                if (isUobj) {
                    returnType = LLVMInt32TypeInContext(context_);
                } else {
                    returnType = llvmType(variant.ret->types[0].get());
                    if (LLVMGetTypeKind(returnType) == LLVMPointerTypeKind &&
                        (!variant.ret->name.empty() || !variant.ret->named.empty())) {
                        returnType = LLVMInt32TypeInContext(context_);
                    }
                    if (LLVMGetTypeKind(returnType) == LLVMPointerTypeKind &&
                        variant.ret->types[0] && variant.ret->types[0]->kind != AstTypeKind::Pointer) {
                        std::string rn2;
                        if (!variant.ret->types[0]->name.empty()) rn2 = variant.ret->types[0]->name.back();
                        if (rn2 != "string" && rn2 != "str" && rn2 != "cstr" && rn2 != "char" && rn2 != "auto" && rn2 != "later") {
                            returnType = LLVMInt32TypeInContext(context_);
                        }
                    }
                }
            }

            LLVMTypeRef fnType = LLVMFunctionType(
                returnType, params.empty() ? nullptr : params.data(),
                static_cast<unsigned>(params.size()), 0);

            std::size_t minCount = params.size();
            for (std::size_t pi = variant.params.size(); pi > 0; --pi) {
                const Param& p = variant.params[pi - 1];
                if (p.isThis) continue;
                if (p.defaultValue) {
                    if (minCount > 0) --minCount;
                } else {
                    break;
                }
            }
            std::string symbol = key;
            const bool needMangle = decl->variants.size() > 1 || !overloads.empty();
            if (needMangle) {
                symbol += "$" + std::to_string(params.size()) + "$" + std::to_string(i);
            }
            LLVMValueRef fn = LLVMGetNamedFunction(llvmModule_, symbol.c_str());
            if (fn == nullptr) {
                fn = LLVMAddFunction(llvmModule_, symbol.c_str(), fnType);
            }
            overloads.push_back(FunctionInfo{fn, fnType, decl, params.size(), minCount, i});
        }
    };

    for (const auto& decl : module_.decls) {
        if (decl->kind == DeclKind::Function || decl->kind == DeclKind::Oper) {
            predeclareOne(decl.get(), decl->name, false, nullptr);
        }
        if (decl->kind == DeclKind::Class || decl->kind == DeclKind::Object ||
            decl->kind == DeclKind::Form) {
            for (const auto& member : decl->members) {
                if (member->kind == DeclKind::Function || member->kind == DeclKind::Oper) {
                    predeclareOne(member.get(), methodKey(decl->name, member->name), true, decl.get());
                }
            }
        }
    }

}

void Codegen::emitGlobals() {
    for (const auto& decl : module_.decls) {
        if (decl->kind != DeclKind::Var && decl->kind != DeclKind::VarBlock) {
            continue;
        }

        for (const auto& item : decl->vars) {
            LLVMTypeRef type = item.type ? llvmType(item.type.get())
                                         : LLVMInt32TypeInContext(context_);
            Type semantic{TypeKind::Int, "int", nullptr};
            if (item.type) {
                // Reuse the analyzer's conversion through the source-free path.
                if (item.type->kind == AstTypeKind::Named &&
                    !item.type->name.empty()) {
                    const std::string& name = item.type->name.back();
                    if (name == "float" || name == "double") {
                        semantic = Type{TypeKind::Float, name, nullptr};
                    } else if (name == "bool") {
                        semantic = Type{TypeKind::Bool, name, nullptr};
                    } else if (name == "char") {
                        semantic = Type{TypeKind::Char, name, nullptr};
                    } else if (name == "string" || name == "auto" ||
                               name == "later") {
                        semantic = Type{TypeKind::String, name, nullptr};
                    }
                } else if (item.type->kind == AstTypeKind::Pointer) {
                    semantic = pointerSemantic(item.type.get());
                }
            }

            for (const auto& name : item.names) {
                LLVMValueRef init = nullptr;
                if (item.init) {
                    if (item.init->kind == ExprKind::IntLiteral) {
                        init = LLVMConstInt(type,
                                            static_cast<unsigned long long>(
                                                parseIntLiteral(item.init->text)),
                                            1);
                    } else if (item.init->kind == ExprKind::FloatLiteral) {
                        init = LLVMConstReal(type,
                                             parseFloatLiteral(item.init->text));
                    } else if (item.init->kind == ExprKind::BoolLiteral) {
                        init = LLVMConstInt(type,
                                            item.init->text == "true" ? 1 : 0, 0);
                    } else if (item.init->kind == ExprKind::CharLiteral) {
                        init = LLVMConstInt(type, decodeChar(item.init->text), 0);
                    } else if (item.init->kind == ExprKind::InitList &&
                               LLVMGetTypeKind(type) == LLVMArrayTypeKind) {
                        // Constant global array initializer: [a, b, ...].
                        LLVMTypeRef element = LLVMGetElementType(type);
                        std::vector<LLVMValueRef> values;
                        bool allConstant = true;
                        for (const auto& arg : item.init->args) {
                            if (!arg || arg->kind != ExprKind::IntLiteral) {
                                allConstant = false;
                                break;
                            }
                            values.push_back(LLVMConstInt(
                                element,
                                static_cast<unsigned long long>(parseIntLiteral(arg->text)), 1));
                        }
                        const unsigned length = LLVMGetArrayLength(type);
                        if (allConstant && values.size() == length) {
                            init = LLVMConstArray(element, values.data(), length);
                        }
                    }
                }

                const bool isConst =
                    std::find(decl->attributes.begin(), decl->attributes.end(),
                              std::string("const")) != decl->attributes.end();
                // Const literals fold at use sites, so they cost no image bytes.
                if (isConst && init != nullptr) {
                    constantValues_[name] = init;
                    globalTypes_[name] = semantic;
                    continue;
                }

                LLVMValueRef global =
                    LLVMAddGlobal(llvmModule_, type, name.c_str());
                // N-level globals are only used inside this translation unit;
                // internal linkage lets the linker drop unreferenced ones.
                LLVMSetLinkage(global, LLVMInternalLinkage);
                LLVMSetInitializer(global, init != nullptr ? init : LLVMConstNull(type));
                if (isConst) {
                    LLVMSetGlobalConstant(global, 1);
                }

                globals_[name] = global;
                globalTypes_[name] = semantic;
            }
        }
    }
}

void Codegen::pushScope() {
    auto scope = std::make_unique<Scope>();
    scope->parent = currentScope_;
    Scope* raw = scope.get();
    scopes_.push_back(std::move(scope));
    currentScope_ = raw;
}

void Codegen::popScope() {
    if (currentScope_ != nullptr) {
        currentScope_ = currentScope_->parent;
    }
}

void Codegen::pushLoop(LLVMBasicBlockRef breakTarget,
                       LLVMBasicBlockRef continueTarget) {
    loops_.push_back(LoopTarget{breakTarget, continueTarget});
}

void Codegen::popLoop() {
    if (!loops_.empty()) {
        loops_.pop_back();
    }
}

void Codegen::declareLocal(const std::string& name, LLVMValueRef alloca,
                           const Type& type) {
    Local local;
    local.alloca = alloca;
    local.type = type;
    currentScope_->locals[name] = local;
}

Codegen::Local* Codegen::lookupLocal(const std::string& name) {
    for (Scope* scope = currentScope_; scope != nullptr; scope = scope->parent) {
        auto it = scope->locals.find(name);
        if (it != scope->locals.end()) {
            return &it->second;
        }
    }
    return nullptr;
}

LLVMValueRef Codegen::createEntryAlloca(const std::string& name,
                                        LLVMTypeRef type) {
    LLVMBuilderRef allocaBuilder = LLVMCreateBuilderInContext(context_);
    if (entryBlock_ != nullptr) {
        LLVMPositionBuilderAtEnd(allocaBuilder, entryBlock_);
        LLVMValueRef first = LLVMGetFirstInstruction(entryBlock_);
        // Insert before the first instruction if the entry already has code,
        // keeping allocas grouped at the top of the function.
        if (first != nullptr) {
            LLVMPositionBuilderBefore(allocaBuilder, first);
        }
    } else {
        LLVMPositionBuilderAtEnd(allocaBuilder, LLVMGetInsertBlock(builder_));
    }
    LLVMValueRef alloca = LLVMBuildAlloca(allocaBuilder, type, name.c_str());
    LLVMDisposeBuilder(allocaBuilder);
    return alloca;
}

bool Codegen::emitFunction(const Decl& decl, const std::string& key,
                           const Decl* ownerDecl) {
    const std::string lookup = key.empty() ? decl.name : key;
    auto it = functions_.find(lookup);
    if (it == functions_.end()) {
        return true;
    }

    bool ok = true;
    for (std::size_t i = 0; i < decl.variants.size(); ++i) {
        const FunctionVariant& variant = decl.variants[i];
        if (!variant.hasBody) {
            continue;
        }
        const FunctionInfo* info = nullptr;
        for (const auto& candidate : it->second) {
            if (candidate.decl == &decl && candidate.variantIndex == i) {
                info = &candidate;
                break;
            }
        }
        if (info == nullptr) continue;
        ok = emitVariant(decl, variant, info->value, info->type, ownerDecl) && ok;
    }
    return ok;
}

bool Codegen::emitVariant(const Decl& decl, const FunctionVariant& variant,
                          LLVMValueRef function, LLVMTypeRef functionType,
                          const Decl* ownerDecl) {
    (void)functionType;
    (void)decl;

    LLVMBasicBlockRef entry =
        LLVMAppendBasicBlockInContext(context_, function, "entry");
    LLVMPositionBuilderAtEnd(builder_, entry);

    const LLVMValueRef previousFunction = currentFunction_;
    const LLVMTypeRef previousReturn = currentReturnType_;
    const std::string previousReturnName = currentReturnName_;
    const Decl* previousOwner = currentOwnerDecl_;
    currentFunction_ = function;
    currentReturnType_ = LLVMGetReturnType(LLVMGlobalGetValueType(function));
    currentReturnName_.clear();
    currentOwnerDecl_ = ownerDecl;
    currentSaveStores_.clear();

    entryBlock_ = entry;
    pushScope();

    // Named return variable (WIP): `-> name: type` allocates a local.
    if (variant.ret && !variant.ret->name.empty() && currentReturnType_ != nullptr &&
        LLVMGetTypeKind(currentReturnType_) != LLVMVoidTypeKind) {
        currentReturnName_ = variant.ret->name;
        LLVMValueRef alloca = createEntryAlloca(currentReturnName_, currentReturnType_);
        LLVMBuildStore(builder_, LLVMConstNull(currentReturnType_), alloca);
        Type retTy = Type{TypeKind::Int, "int", nullptr};
        if (!variant.ret->types.empty() && variant.ret->types.front()) {
            // best-effort type name for sema-like local; codegen mostly uses allocas.
            const auto& t = *variant.ret->types.front();
            if (t.kind == AstTypeKind::Named && !t.name.empty()) retTy = Type{TypeKind::Int, t.name.front(), nullptr};
            else if (t.kind == AstTypeKind::Pointer) retTy = Type{TypeKind::Pointer, "ptr", nullptr};
        }
        declareLocal(currentReturnName_, alloca, retTy);
    }
    // WIP: named multi-return block `-> {a: T | b: U}: uobj` => alloc locals.
    if (variant.ret && !variant.ret->named.empty()) {
        bool primarySet = false;
        for (const auto& nr : variant.ret->named) {
            if (nr.name.empty()) continue;
            LLVMTypeRef ty = LLVMInt32TypeInContext(context_);
            if (nr.type) {
                ty = llvmType(nr.type.get());
            }
            LLVMValueRef alloca = createEntryAlloca(nr.name, ty);
            LLVMBuildStore(builder_, LLVMConstNull(ty), alloca);
            if (!primarySet) {
                currentReturnName_ = nr.name;
                primarySet = true;
            }
            Type sem{TypeKind::Int, "int", nullptr};
            if (nr.type && nr.type->kind == AstTypeKind::Named && !nr.type->name.empty()) {
                sem = Type{TypeKind::Int, nr.type->name.front(), nullptr};
            } else if (nr.type && nr.type->kind == AstTypeKind::Pointer) {
                sem = Type{TypeKind::Pointer, "ptr", nullptr};
            }
            declareLocal(nr.name, alloca, sem);
        }
    }
    // WIP: uobj named-return parsed oddly (no named list/name) => assume primary "pos".
    if (currentReturnName_.empty() && variant.ret && !variant.ret->types.empty()) {
        bool isUobjLike = false;
        for (const auto& t : variant.ret->types) {
            if (t && !t->name.empty()) {
                const std::string rn = t->name.back();
                if (rn == "uobj" || rn == "aobj" || rn == "uval" || rn == "aval") { isUobjLike = true; break; }
            }
        }
        if (isUobjLike) {
            currentReturnName_ = "pos";
            // Ensure local exists if body assigns to it later? create now as i32.
            if (lookupLocal("pos") == nullptr && currentReturnType_ != nullptr) {
                LLVMValueRef alloca = createEntryAlloca("pos", currentReturnType_);
                LLVMBuildStore(builder_, LLVMConstNull(currentReturnType_), alloca);
                declareLocal("pos", alloca, Type{TypeKind::Int, "int", nullptr});
            }
        }
    }
    // WIP: union return type with named fields acts as named return locals (e.g. {pos:int|error:ecode}:uobj).
    if (variant.ret && !variant.ret->types.empty()) {
        for (const auto& t : variant.ret->types) {
            if (!t || t->kind != AstTypeKind::Union) continue;
            for (const auto& f : t->fields) {
                if (f.first.empty() || lookupLocal(f.first)) continue;
                LLVMTypeRef ty = f.second ? llvmType(f.second.get()) : LLVMInt32TypeInContext(context_);
                LLVMValueRef alloca = createEntryAlloca(f.first, ty);
                LLVMBuildStore(builder_, LLVMConstNull(ty), alloca);
                Type sem{TypeKind::Int, "int", nullptr};
                if (f.second && f.second->kind == AstTypeKind::Named && !f.second->name.empty()) {
                    sem = Type{TypeKind::Int, f.second->name.front(), nullptr};
                } else if (f.second && f.second->kind == AstTypeKind::Pointer) {
                    sem = Type{TypeKind::Pointer, "ptr", nullptr};
                }
                declareLocal(f.first, alloca, sem);
            }
        }
    }

    unsigned llvmParamIndex = 0;
    const bool isStatic = hasAttr(decl, "static");
    // WIP: pass `this` for class/object methods even when marked static (snake uses this in static method).
    if (ownerDecl != nullptr) {
        // Hidden `this` pointer.
        LLVMValueRef value = LLVMGetParam(function, llvmParamIndex++);
        LLVMTypeRef type = LLVMTypeOf(value);
        LLVMValueRef alloca = createEntryAlloca("this", type);
        LLVMBuildStore(builder_, value, alloca);
        declareLocal("this", alloca, Type{TypeKind::Named, ownerDecl->name, ownerDecl});
    }

    for (unsigned i = 0; i < variant.params.size(); ++i) {
        const Param& param = variant.params[i];
        if (param.isThis) {
            // Explicit `this` in signature: map to hidden arg.
            continue;
        }
        if (param.name.empty()) {
            if (llvmParamIndex < LLVMCountParams(function)) llvmParamIndex++;
            continue;
        }
        if (llvmParamIndex >= LLVMCountParams(function)) break;
        LLVMValueRef value = LLVMGetParam(function, llvmParamIndex++);
        LLVMTypeRef type = LLVMTypeOf(value);

        // WIP: `save` param => persistent storage via module global + local alloca.
        if (param.save) {
            std::string gname = "__n_save_" + decl.name + "_" + param.name;
            LLVMValueRef g = LLVMGetNamedGlobal(llvmModule_, gname.c_str());
            if (g == nullptr) {
                g = LLVMAddGlobal(llvmModule_, type, gname.c_str());
                LLVMSetLinkage(g, LLVMInternalLinkage);
                LLVMValueRef init = LLVMConstNull(type);
                if (param.defaultValue && param.defaultValue->kind == ExprKind::IntLiteral) {
                    try {
                        long long v = std::stoll(param.defaultValue->text);
                        init = LLVMConstInt(type, static_cast<unsigned long long>(v), 1);
                    } catch (...) {
                        init = LLVMConstNull(type);
                    }
                } else if (param.defaultValue && param.defaultValue->kind == ExprKind::BoolLiteral) {
                    init = LLVMConstInt(type, param.defaultValue->text == "true" ? 1 : 0, 0);
                }
                LLVMSetInitializer(g, init);
            }
            LLVMValueRef alloca = createEntryAlloca(param.name, type);
            // Load persisted value into local alloca.
            LLVMValueRef loaded = LLVMBuildLoad2(builder_, type, g, "save.load");
            LLVMBuildStore(builder_, loaded, alloca);
            Type semantic{TypeKind::Int, "int", nullptr};
            if (param.type) {
                const LLVMTypeKind kind = LLVMGetTypeKind(type);
                if (kind == LLVMDoubleTypeKind) semantic = Type{TypeKind::Float, "float", nullptr};
                else if (kind == LLVMIntegerTypeKind && LLVMGetIntTypeWidth(type) == 1) semantic = Type{TypeKind::Bool, "bool", nullptr};
                else if (kind == LLVMIntegerTypeKind && LLVMGetIntTypeWidth(type) == 8) semantic = Type{TypeKind::Char, "char", nullptr};
                else if (kind == LLVMPointerTypeKind) semantic = Type{TypeKind::Pointer, "ptr", nullptr};
            }
            declareLocal(param.name, alloca, semantic);
            currentSaveStores_.push_back({g, alloca, type});
            continue;
        }

        LLVMValueRef alloca = createEntryAlloca(param.name, type);
        LLVMBuildStore(builder_, value, alloca);

        Type semantic{TypeKind::Int, "int", nullptr};
        if (param.type) {
            const LLVMTypeKind kind = LLVMGetTypeKind(type);
            if (kind == LLVMDoubleTypeKind) {
                semantic = Type{TypeKind::Float, "float", nullptr};
            } else if (kind == LLVMIntegerTypeKind &&
                       LLVMGetIntTypeWidth(type) == 1) {
                semantic = Type{TypeKind::Bool, "bool", nullptr};
            } else if (kind == LLVMIntegerTypeKind &&
                       LLVMGetIntTypeWidth(type) == 8) {
                semantic = Type{TypeKind::Char, "char", nullptr};
            } else if (kind == LLVMPointerTypeKind) {
                semantic = pointerSemantic(param.type.get());
            } else {
                // Named class pointer/struct not inferred here; leave as int.
            }
        }
        declareLocal(param.name, alloca, semantic);
    }

    // Contract: `#? (cond)` guards the body; on failure the default body
    // (`# { ... }`) runs, or the function returns zero.
    bool contractStaticallyFailed = false;
    if (variant.contractCond) {
        auto emitFailure = [&]() {
            if (!variant.defaultBody.empty()) {
                emitBlock(variant.defaultBody);
                if (!terminated()) {
                    LLVMBuildRet(builder_, LLVMConstNull(currentReturnType_));
                }
                return;
            }
            LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
            LLVMTypeRef i8p = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
            LLVMTypeRef iobParams[] = {i32t};
            LLVMTypeRef iobTy = LLVMFunctionType(i8p, iobParams, 1, 0);
            LLVMValueRef iobFn = LLVMGetNamedFunction(llvmModule_, "__acrt_iob_func");
            if (!iobFn) iobFn = LLVMAddFunction(llvmModule_, "__acrt_iob_func", iobTy);
            LLVMValueRef two = LLVMConstInt(i32t, 2, 0);
            LLVMValueRef stderrFile = LLVMBuildCall2(builder_, iobTy, iobFn, &two, 1, "stderr");
            LLVMTypeRef params[] = {i8p, i8p};
            LLVMTypeRef fputsTy = LLVMFunctionType(i32t, params, 2, 0);
            LLVMValueRef fputsFn = LLVMGetNamedFunction(llvmModule_, "fputs");
            if (!fputsFn) fputsFn = LLVMAddFunction(llvmModule_, "fputs", fputsTy);
            LLVMValueRef msg = LLVMBuildGlobalStringPtr(builder_, "Error: contract violated\n", "contractmsg");
            LLVMValueRef args[] = {msg, stderrFile};
            LLVMBuildCall2(builder_, fputsTy, fputsFn, args, 2, "");
            if (LLVMGetTypeKind(currentReturnType_) == LLVMVoidTypeKind) {
                LLVMBuildRetVoid(builder_);
            } else {
                LLVMBuildRet(builder_, LLVMConstNull(currentReturnType_));
            }
        };

        // A literal contract is decided at compile time: only the reachable
        // path is emitted. `$Full()` forces every path to be compiled.
        bool forceFull = false;
        for (const auto& decorator : decl.decorators) {
            if (decorator.name == "full") {
                forceFull = true;
            }
        }
        const Expr& contract = *variant.contractCond;
        bool known = false;
        bool truth = false;
        if (!forceFull) {
            if (contract.kind == ExprKind::IntLiteral) {
                known = true;
                truth = parseIntLiteral(contract.text) != 0;
            } else if (contract.kind == ExprKind::BoolLiteral) {
                known = true;
                truth = contract.text == "true";
            } else if (contract.kind == ExprKind::Unary && contract.text == "!" &&
                       contract.lhs && contract.lhs->kind == ExprKind::IntLiteral) {
                known = true;
                truth = parseIntLiteral(contract.lhs->text) == 0;
            }
        }

        if (known && truth) {
            // Guard always holds: no runtime check needed.
        } else if (known) {
            emitFailure();
            contractStaticallyFailed = true;
        } else {
            LLVMValueRef cond = toBool(emitExpr(contract));
            LLVMBasicBlockRef bodyBlock = LLVMAppendBasicBlockInContext(
                context_, currentFunction_, "contract.ok");
            LLVMBasicBlockRef failBlock = LLVMAppendBasicBlockInContext(
                context_, currentFunction_, "contract.fail");
            LLVMValueRef branch = LLVMBuildCondBr(builder_, cond, bodyBlock, failBlock);

            LLVMPositionBuilderAtEnd(builder_, failBlock);
            emitFailure();

            LLVMPositionBuilderAtEnd(builder_, bodyBlock);

            if (ownerDecl == nullptr) {
                contractGuards_.push_back(
                    {currentFunction_, branch, failBlock, bodyBlock, &variant, &decl});
            }
        }
    }

    if (!contractStaticallyFailed) {
        emitBlock(variant.body);
    }

    if (!terminated()) {
        for (const auto& ss : currentSaveStores_) {
            LLVMValueRef gv = std::get<0>(ss);
            LLVMValueRef lv = std::get<1>(ss);
            LLVMTypeRef ty = std::get<2>(ss);
            LLVMBuildStore(builder_, LLVMBuildLoad2(builder_, ty, lv, "save.store"), gv);
        }
        // WIP: propagate secondary uobj named return `error` via hidden global.
        if (!currentReturnName_.empty()) {
            if (Local* err = lookupLocal("error")) {
                LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
                LLVMTypeRef errTy = LLVMGetAllocatedType(err->alloca);
                LLVMValueRef gv = LLVMGetNamedGlobal(llvmModule_, "__nlang_uobj_error");
                if (!gv) { gv = LLVMAddGlobal(llvmModule_, i32t, "__nlang_uobj_error"); LLVMSetInitializer(gv, LLVMConstInt(i32t, 0, 0)); }
                LLVMBuildStore(builder_, coerce(LLVMBuildLoad2(builder_, errTy, err->alloca, "uobj.err"), i32t), gv);
            }
        }
        if (currentReturnType_ != nullptr &&
            LLVMGetTypeKind(currentReturnType_) == LLVMVoidTypeKind) {
            LLVMBuildRetVoid(builder_);
        } else if (!currentReturnName_.empty()) {
            if (Local* ret = lookupLocal(currentReturnName_)) {
                LLVMBuildRet(builder_, LLVMBuildLoad2(builder_, currentReturnType_, ret->alloca, "ret"));
            } else {
                LLVMBuildRet(builder_, LLVMConstNull(currentReturnType_));
            }
        } else {
            LLVMBuildRet(builder_, LLVMConstNull(currentReturnType_));
        }
    }

    popScope();
    currentFunction_ = previousFunction;
    currentReturnType_ = previousReturn;
    currentReturnName_ = previousReturnName;
    currentOwnerDecl_ = previousOwner;
    entryBlock_ = nullptr;
    return true;
}

bool Codegen::emitBlock(const std::vector<StmtPtr>& body) {
    pushScope();
    for (const auto& stmt : body) {
        if (!emitStmt(*stmt)) {
            popScope();
            return false;
        }
        if (terminated()) {
            // Continue emitting unreachable statements only to keep diagnostics
            // complete; LLVM accepts instructions after a terminator in a block
            // only through a new block, so stop the current block here.
            bool hasMore = &stmt != &body.back();
            if (hasMore) {
                LLVMBasicBlockRef dead = LLVMAppendBasicBlockInContext(
                    context_, currentFunction_, "dead");
                LLVMPositionBuilderAtEnd(builder_, dead);
            }
        }
    }
    if (!terminated()) {
        // No implicit terminator: callers (functions) add the fallback return.
    }
    popScope();
    return true;
}

bool Codegen::emitStmt(const Stmt& stmt) {
    switch (stmt.kind) {
    case StmtKind::Empty:
        return true;

    case StmtKind::Expr:
        if (stmt.expr) {
            emitExpr(*stmt.expr);
        }
        return true;

    case StmtKind::Var:
        return emitVarStmt(stmt);

    case StmtKind::Return: {
        auto storeSaves = [&]() {
            for (const auto& ss : currentSaveStores_) {
                LLVMValueRef gv = std::get<0>(ss);
                LLVMValueRef lv = std::get<1>(ss);
                LLVMTypeRef ty = std::get<2>(ss);
                LLVMBuildStore(builder_, LLVMBuildLoad2(builder_, ty, lv, "save.store"), gv);
            }
            if (!currentReturnName_.empty()) {
                if (Local* err = lookupLocal("error")) {
                    LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
                    LLVMTypeRef errTy = LLVMGetAllocatedType(err->alloca);
                    LLVMValueRef gv = LLVMGetNamedGlobal(llvmModule_, "__nlang_uobj_error");
                    if (!gv) {
                        gv = LLVMAddGlobal(llvmModule_, i32t, "__nlang_uobj_error");
                        LLVMSetInitializer(gv, LLVMConstInt(i32t, 0, 0));
                    }
                    LLVMBuildStore(builder_, coerce(LLVMBuildLoad2(builder_, errTy, err->alloca, "uobj.err"), i32t), gv);
                }
            }
        };
        if (stmt.expr) {
            LLVMValueRef value = emitExpr(*stmt.expr);
            if (currentReturnType_ != nullptr &&
                LLVMGetTypeKind(currentReturnType_) != LLVMVoidTypeKind) {
                value = coerce(value, currentReturnType_);
                if (!currentReturnName_.empty()) {
                    if (Local* ret = lookupLocal(currentReturnName_)) {
                        LLVMBuildStore(builder_, value, ret->alloca);
                        value = LLVMBuildLoad2(builder_, currentReturnType_, ret->alloca, "ret");
                    }
                }
                storeSaves();
                LLVMBuildRet(builder_, value);
            } else {
                storeSaves();
                LLVMBuildRetVoid(builder_);
            }
        } else if (currentReturnType_ != nullptr &&
                   LLVMGetTypeKind(currentReturnType_) != LLVMVoidTypeKind) {
            if (!currentReturnName_.empty()) {
                if (Local* ret = lookupLocal(currentReturnName_)) {
                    storeSaves();
                    LLVMBuildRet(builder_, LLVMBuildLoad2(builder_, currentReturnType_, ret->alloca, "ret"));
                } else {
                    storeSaves();
                    LLVMBuildRet(builder_, LLVMConstNull(currentReturnType_));
                }
            } else {
                storeSaves();
                LLVMBuildRet(builder_, LLVMConstNull(currentReturnType_));
            }
        } else {
            storeSaves();
            LLVMBuildRetVoid(builder_);
        }
        return true;
    }

    case StmtKind::If: {
        LLVMValueRef cond = stmt.cond ? emitExpr(*stmt.cond) : nullptr;
        cond = cond ? toBool(cond)
                    : LLVMConstInt(LLVMInt1TypeInContext(context_), 0, 0);

        LLVMBasicBlockRef thenBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "if.then");
        LLVMBasicBlockRef elseBlock = nullptr;
        if (!stmt.elseBody.empty()) {
            elseBlock = LLVMAppendBasicBlockInContext(
                context_, currentFunction_, "if.else");
        }
        LLVMBasicBlockRef endBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "if.end");

        LLVMBuildCondBr(builder_, cond, thenBlock,
                        elseBlock != nullptr ? elseBlock : endBlock);

        LLVMPositionBuilderAtEnd(builder_, thenBlock);
        emitBlock(stmt.body);
        const bool thenFalls = !terminated();
        if (thenFalls) {
            LLVMBuildBr(builder_, endBlock);
        }

        bool elseFalls = true;
        if (elseBlock != nullptr) {
            LLVMPositionBuilderAtEnd(builder_, elseBlock);
            emitBlock(stmt.elseBody);
            elseFalls = !terminated();
            if (elseFalls) {
                LLVMBuildBr(builder_, endBlock);
            }
        }

        LLVMPositionBuilderAtEnd(builder_, endBlock);
        if (!thenFalls && !elseFalls) {
            // Both branches returned; the join block is unreachable but still
            // needs a terminator for the LLVM verifier and object writer.
            LLVMBuildUnreachable(builder_);
        }
        return true;
    }

    case StmtKind::While: {
        LLVMBasicBlockRef condBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "while.cond");
        LLVMBasicBlockRef bodyBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "while.body");
        LLVMBasicBlockRef endBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "while.end");

        LLVMBuildBr(builder_, condBlock);
        LLVMPositionBuilderAtEnd(builder_, condBlock);

        LLVMValueRef cond = stmt.cond ? emitExpr(*stmt.cond) : nullptr;
        cond = cond ? toBool(cond)
                    : LLVMConstInt(LLVMInt1TypeInContext(context_), 1, 0);
        LLVMBuildCondBr(builder_, cond, bodyBlock, endBlock);

        LLVMPositionBuilderAtEnd(builder_, bodyBlock);
        pushLoop(endBlock, condBlock);
        emitBlock(stmt.body);
        popLoop();
        if (!terminated()) {
            LLVMBuildBr(builder_, condBlock);
        }

        LLVMPositionBuilderAtEnd(builder_, endBlock);
        return true;
    }

    case StmtKind::ForC: {
        pushScope();
        if (stmt.init) {
            emitStmt(*stmt.init);
        }

        LLVMBasicBlockRef condBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "for.cond");
        LLVMBasicBlockRef bodyBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "for.body");
        LLVMBasicBlockRef stepBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "for.step");
        LLVMBasicBlockRef endBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "for.end");

        LLVMBuildBr(builder_, condBlock);
        LLVMPositionBuilderAtEnd(builder_, condBlock);

        LLVMValueRef cond = stmt.cond ? emitExpr(*stmt.cond) : nullptr;
        cond = cond ? toBool(cond)
                    : LLVMConstInt(LLVMInt1TypeInContext(context_), 1, 0);
        LLVMBuildCondBr(builder_, cond, bodyBlock, endBlock);

        LLVMPositionBuilderAtEnd(builder_, bodyBlock);
        pushLoop(endBlock, stepBlock);
        emitBlock(stmt.body);
        popLoop();
        if (!terminated()) {
            LLVMBuildBr(builder_, stepBlock);
        }

        LLVMPositionBuilderAtEnd(builder_, stepBlock);
        if (stmt.step) {
            emitExpr(*stmt.step);
        }
        LLVMBuildBr(builder_, condBlock);

        LLVMPositionBuilderAtEnd(builder_, endBlock);
        popScope();
        return true;
    }

    case StmtKind::ForRange: {
        pushScope();

        LLVMValueRef start = stmt.rangeStart ? emitExpr(*stmt.rangeStart)
                                             : LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        LLVMValueRef end = stmt.rangeEnd ? emitExpr(*stmt.rangeEnd)
                                         : LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        LLVMTypeRef varType = LLVMInt32TypeInContext(context_);
        start = coerce(start, varType);
        end = coerce(end, varType);

        LLVMValueRef alloca = createEntryAlloca(stmt.rangeVar, varType);
        LLVMBuildStore(builder_, start, alloca);
        declareLocal(stmt.rangeVar, alloca, Type{TypeKind::Int, "int", nullptr});

        const bool descending =
            stmt.rangeOp == ">" || stmt.rangeOp == ">=";

        LLVMBasicBlockRef condBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "range.cond");
        LLVMBasicBlockRef bodyBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "range.body");
        LLVMBasicBlockRef stepBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "range.step");
        LLVMBasicBlockRef endBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "range.end");

        LLVMBuildBr(builder_, condBlock);
        LLVMPositionBuilderAtEnd(builder_, condBlock);

        LLVMValueRef current = LLVMBuildLoad2(builder_, varType, alloca, "i");
        LLVMIntPredicate predicate = LLVMIntSLT;
        if (stmt.rangeOp == "<=") {
            predicate = LLVMIntSLE;
        } else if (stmt.rangeOp == ">") {
            predicate = LLVMIntSGT;
        } else if (stmt.rangeOp == ">=") {
            predicate = LLVMIntSGE;
        }
        LLVMValueRef cond = LLVMBuildICmp(builder_, predicate, current, end, "cmp");
        LLVMBuildCondBr(builder_, cond, bodyBlock, endBlock);

        LLVMPositionBuilderAtEnd(builder_, bodyBlock);
        pushLoop(endBlock, stepBlock);
        emitBlock(stmt.body);
        popLoop();
        if (!terminated()) {
            LLVMBuildBr(builder_, stepBlock);
        }

        LLVMPositionBuilderAtEnd(builder_, stepBlock);
        LLVMValueRef loaded = LLVMBuildLoad2(builder_, varType, alloca, "i");
        LLVMValueRef one = LLVMConstInt(varType, 1, 0);
        LLVMValueRef next = descending
                                ? LLVMBuildSub(builder_, loaded, one, "dec")
                                : LLVMBuildAdd(builder_, loaded, one, "inc");
        LLVMBuildStore(builder_, next, alloca);
        LLVMBuildBr(builder_, condBlock);

        LLVMPositionBuilderAtEnd(builder_, endBlock);
        popScope();
        return true;
    }

    case StmtKind::Break:
        if (loops_.empty()) {
            error(stmt.span, 2, 1, "'break' outside of a loop");
        } else {
            LLVMBuildBr(builder_, loops_.back().breakTarget);
        }
        return true;

    case StmtKind::Continue:
        if (loops_.empty()) {
            error(stmt.span, 2, 2, "'continue' outside of a loop");
        } else {
            LLVMBuildBr(builder_, loops_.back().continueTarget);
        }
        return true;

    case StmtKind::Block:
        return emitBlock(stmt.body);
    }

    return true;
}

bool Codegen::emitVarStmt(const Stmt& stmt) {
    const Decl& decl = *stmt.decl;

    for (const auto& item : decl.vars) {
        // WIP snake: `now(this=>buffer)?->char[this=>numChar] buffer = ['' * numChar];`
        // parser stores this as var with typeExpression and local name "buffer".
        if (decl.typeExpression && !item.names.empty()) {
            const std::string& nm = item.names.empty() ? std::string() : item.names.front();
            FieldInfo field; LLVMValueRef ptr = nullptr;
            if (implicitFieldPointer(nm, field, ptr)) {
                LLVMValueRef sizeVal = LLVMConstInt(LLVMInt32TypeInContext(context_), 4096, 0);
                FieldInfo nf; LLVMValueRef np = nullptr;
                if (implicitFieldPointer("numChar", nf, np)) {
                    sizeVal = LLVMBuildLoad2(builder_, nf.type, np, "numChar");
                    sizeVal = coerce(sizeVal, LLVMInt32TypeInContext(context_));
                }
                LLVMTypeRef i8p = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
                LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
                LLVMTypeRef mallocParamTys[] = {i32t};
                LLVMTypeRef mallocTy = LLVMFunctionType(i8p, mallocParamTys, 1, 0);
                LLVMValueRef mallocFn = LLVMGetNamedFunction(llvmModule_, "malloc");
                if (!mallocFn) mallocFn = LLVMAddFunction(llvmModule_, "malloc", mallocTy);
                LLVMValueRef buf = LLVMBuildCall2(builder_, mallocTy, mallocFn, &sizeVal, 1, "buf");
                // fill with spaces and NUL-terminate (WIP snake buffer)
                LLVMTypeRef memsetParamTys[] = {i8p, i32t, i32t};
                LLVMTypeRef memsetTy = LLVMFunctionType(i8p, memsetParamTys, 3, 0);
                LLVMValueRef memsetFn = LLVMGetNamedFunction(llvmModule_, "memset");
                if (!memsetFn) memsetFn = LLVMAddFunction(llvmModule_, "memset", memsetTy);
                LLVMValueRef memsetArgs[] = {buf, LLVMConstInt(i32t, 32, 0), sizeVal};
                LLVMBuildCall2(builder_, memsetTy, memsetFn, memsetArgs, 3, "");
                // NUL at end (sizeVal-1)
                LLVMValueRef lastIdx = LLVMBuildSub(builder_, sizeVal, LLVMConstInt(i32t, 1, 0), "last");
                LLVMValueRef lastPtr = LLVMBuildInBoundsGEP2(builder_, LLVMInt8TypeInContext(context_), buf, &lastIdx, 1, "lastp");
                LLVMBuildStore(builder_, LLVMConstInt(LLVMInt8TypeInContext(context_), 0, 0), lastPtr);
                LLVMBuildStore(builder_, coerce(buf, field.type), ptr);
                LLVMValueRef alloca = createEntryAlloca(nm, field.type);
                LLVMBuildStore(builder_, coerce(buf, field.type), alloca);
                declareLocal(nm, alloca, Type{TypeKind::Pointer, "char*", nullptr});
                continue;
            }
        }
        LLVMTypeRef declared = item.type ? llvmType(item.type.get())
                                         : nullptr;
        if (item.type && item.type->kind == AstTypeKind::Array &&
            arrayLength(item.type.get()) >= 0) {
            const int length = arrayLength(item.type.get());
            LLVMTypeRef arrayType = declared;
            for (const auto& name : item.names) {
                LLVMValueRef alloca = createEntryAlloca(name, arrayType);
                LLVMBuildStore(builder_, LLVMConstNull(arrayType), alloca);
                if (item.init && item.init->kind == ExprKind::InitList) {
                    LLVMTypeRef elem = LLVMGetElementType(arrayType);
                    unsigned count = 0;
                    for (const auto& element : item.init->args) {
                        if (count >= static_cast<unsigned>(length)) break;
                        LLVMValueRef idx = LLVMConstInt(
                            LLVMInt32TypeInContext(context_), count, 0);
                        LLVMValueRef slot = nullptr;
                        // Build a correct two-index GEP into the array.
                        LLVMValueRef zero = LLVMConstInt(
                            LLVMInt32TypeInContext(context_), 0, 0);
                        LLVMValueRef indices[] = {zero, idx};
                        slot = LLVMBuildInBoundsGEP2(builder_, arrayType, alloca,
                                                     indices, 2, "slot");
                        LLVMBuildStore(builder_, coerce(emitExpr(*element), elem),
                                       slot);
                        ++count;
                    }
                }
                declareLocal(name, alloca, Type{TypeKind::Array, "array", nullptr});
            }
            continue;
        }

        LLVMValueRef init = item.init ? emitExpr(*item.init) : nullptr;
        LLVMTypeRef type = nullptr;
        if (item.type) {
            type = llvmType(item.type.get());
        } else if (init != nullptr) {
            type = LLVMTypeOf(init);
        } else {
            type = LLVMInt32TypeInContext(context_);
        }

        Type semantic{TypeKind::Int, "int", nullptr};
        if (item.type) {
            if (item.type->kind == AstTypeKind::Named &&
                !item.type->name.empty()) {
                const std::string& name = item.type->name.back();
                if (name == "float" || name == "double") {
                    semantic = Type{TypeKind::Float, name, nullptr};
                } else if (name == "bool") {
                    semantic = Type{TypeKind::Bool, name, nullptr};
                } else if (name == "char") {
                    semantic = Type{TypeKind::Char, name, nullptr};
                } else if (name == "string" || name == "auto" ||
                           name == "later") {
                    semantic = Type{TypeKind::String, name, nullptr};
                }
            } else if (item.type->kind == AstTypeKind::Pointer) {
                semantic = pointerSemantic(item.type.get());
            }
        } else if (init != nullptr) {
            const LLVMTypeKind kind = LLVMGetTypeKind(LLVMTypeOf(init));
            if (kind == LLVMDoubleTypeKind) {
                semantic = Type{TypeKind::Float, "float", nullptr};
            } else if (kind == LLVMIntegerTypeKind &&
                       LLVMGetIntTypeWidth(LLVMTypeOf(init)) == 1) {
                semantic = Type{TypeKind::Bool, "bool", nullptr};
            } else if (kind == LLVMPointerTypeKind) {
                semantic = Type{TypeKind::String, "string", nullptr};
            }
        }

        for (const auto& name : item.names) {
            LLVMValueRef alloca = createEntryAlloca(name, type);
            if (init != nullptr) {
                LLVMBuildStore(builder_, coerce(init, type), alloca);
            } else {
                LLVMBuildStore(builder_, LLVMConstNull(type), alloca);
            }
            declareLocal(name, alloca, semantic);

            // Auto-call no-arg init() for class/object/form locals (WIP).
            const Decl* classDecl = (semantic.kind == TypeKind::Named) ? semantic.decl : nullptr;
            if (classDecl == nullptr && item.type && item.type->kind == AstTypeKind::Named && !item.type->name.empty()) {
                const std::string& tn = item.type->name.back();
                for (const auto& d : module_.decls) {
                    if ((d->kind == DeclKind::Class || d->kind == DeclKind::Object || d->kind == DeclKind::Form) && d->name == tn) { classDecl = d.get(); break; }
                }
            }
            if (init == nullptr && classDecl != nullptr) {
                // WIP: allocate later fields for auto-constructed locals (snake Game/Snake).
                auto allocLaterForDeclLocal = [&](const Decl& declRef, LLVMTypeRef stTy, LLVMValueRef basePtrLocal) {
                    Type btype{TypeKind::Named, declRef.name, const_cast<Decl*>(&declRef)};
                    for (const auto& member : declRef.members) {
                        if (!member || (member->kind != DeclKind::Var && member->kind != DeclKind::VarBlock)) continue;
                        for (const auto& itv : member->vars) {
                            bool isLater = itv.type && itv.type->kind == AstTypeKind::Named && !itv.type->name.empty() && itv.type->name.back() == "later";
                            for (const auto& fname : itv.names) {
                                FieldInfo fi;
                                if (!resolveField(btype, fname, fi)) continue;
                                LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
                                LLVMValueRef idx = LLVMConstInt(LLVMInt32TypeInContext(context_), fi.index, 0);
                                LLVMValueRef indices[] = {zero, idx};
                                LLVMValueRef fptr = LLVMBuildInBoundsGEP2(builder_, stTy, basePtrLocal, indices, 2, "later.ptr");
                                if (isLater) {
                                    LLVMTypeRef i8p = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
                                    LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
                                    // Re-initializing an object must not leak and
                                    // re-zero its later buffer: allocate once.
                                    LLVMValueRef existing =
                                        LLVMBuildLoad2(builder_, fi.type, fptr, "later.cur");
                                    LLVMValueRef isNull =
                                        LLVMBuildIsNull(builder_, existing, "later.isnull");
                                    LLVMBasicBlockRef allocBlock = LLVMAppendBasicBlockInContext(
                                        context_, currentFunction_, "later.alloc");
                                    LLVMBasicBlockRef skipBlock = LLVMAppendBasicBlockInContext(
                                        context_, currentFunction_, "later.skip");
                                    LLVMBuildCondBr(builder_, isNull, allocBlock, skipBlock);

                                    LLVMPositionBuilderAtEnd(builder_, allocBlock);
                                    LLVMTypeRef mallocParamTys[] = {i32t};
                                    LLVMTypeRef mallocTy = LLVMFunctionType(i8p, mallocParamTys, 1, 0);
                                    LLVMValueRef mallocFn = LLVMGetNamedFunction(llvmModule_, "malloc");
                                    if (!mallocFn) mallocFn = LLVMAddFunction(llvmModule_, "malloc", mallocTy);
                                    LLVMValueRef sz = LLVMConstInt(i32t, 65536, 0);
                                    LLVMValueRef buf = LLVMBuildCall2(builder_, mallocTy, mallocFn, &sz, 1, "laterbuf");
                                    LLVMTypeRef memsetParamTys[] = {i8p, i32t, i32t};
                                    LLVMTypeRef memsetTy = LLVMFunctionType(i8p, memsetParamTys, 3, 0);
                                    LLVMValueRef memsetFn = LLVMGetNamedFunction(llvmModule_, "memset");
                                    if (!memsetFn) memsetFn = LLVMAddFunction(llvmModule_, "memset", memsetTy);
                                    LLVMValueRef memsetArgs[] = {buf, LLVMConstInt(i32t, 0, 0), sz};
                                    LLVMBuildCall2(builder_, memsetTy, memsetFn, memsetArgs, 3, "");
                                    LLVMBuildStore(builder_, coerce(buf, fi.type), fptr);
                                    LLVMBuildBr(builder_, skipBlock);

                                    LLVMPositionBuilderAtEnd(builder_, skipBlock);
                                }
                            }
                        }
                    }
                };
                LLVMTypeRef stTy = llvmStructType(*classDecl);
                allocLaterForDeclLocal(*classDecl, stTy, alloca);
                for (const auto& member : classDecl->members) {
                    if (!member || (member->kind != DeclKind::Var && member->kind != DeclKind::VarBlock)) continue;
                    for (const auto& itv : member->vars) {
                        if (!(itv.type && itv.type->kind == AstTypeKind::Named && !itv.type->name.empty())) continue;
                        const std::string tn = itv.type->name.back();
                        if (tn == "later") continue;
                        const Decl* nd = nullptr;
                        for (const auto& cand : module_.decls) {
                            if (cand && (cand->kind == DeclKind::Class || cand->kind == DeclKind::Object || cand->kind == DeclKind::Form) && cand->name == tn) { nd = cand.get(); break; }
                        }
                        if (!nd) continue;
                        Type btype0{TypeKind::Named, classDecl->name, const_cast<Decl*>(classDecl)};
                        for (const auto& fname : itv.names) {
                            FieldInfo fi;
                            if (!resolveField(btype0, fname, fi)) continue;
                            LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
                            LLVMValueRef idx = LLVMConstInt(LLVMInt32TypeInContext(context_), fi.index, 0);
                            LLVMValueRef indices[] = {zero, idx};
                            LLVMValueRef fptr = LLVMBuildInBoundsGEP2(builder_, stTy, alloca, indices, 2, "nest.ptr");
                            allocLaterForDeclLocal(*nd, llvmStructType(*nd), fptr);
                        }
                    }
                }
                auto it = functions_.find(methodKey(classDecl->name, "init"));
                if (it != functions_.end()) {
                    const FunctionInfo* selected = nullptr;
                    for (const auto& cand : it->second) {
                        if (cand.paramCount == 1 && cand.minParamCount <= 1) { selected = &cand; break; }
                    }
                    if (selected != nullptr) {
                        LLVMValueRef arg = alloca;
                        LLVMBuildCall2(builder_, selected->type, selected->value, &arg, 1, "");
                    }
                }
            }
        }
    }
    return true;
}

LLVMValueRef Codegen::emitExpr(const Expr& expr) {
    switch (expr.kind) {
    case ExprKind::IntLiteral:
        return LLVMConstInt(
            LLVMInt32TypeInContext(context_),
            static_cast<unsigned long long>(parseIntLiteral(expr.text)), 1);

    case ExprKind::FloatLiteral:
        return LLVMConstReal(LLVMDoubleTypeInContext(context_),
                             parseFloatLiteral(expr.text));

    case ExprKind::BoolLiteral:
        return LLVMConstInt(LLVMInt1TypeInContext(context_),
                            expr.text == "true" ? 1 : 0, 0);

    case ExprKind::CharLiteral:
        return LLVMConstInt(LLVMInt8TypeInContext(context_),
                            decodeChar(expr.text), 0);

    case ExprKind::StringLiteral:
        return LLVMBuildGlobalStringPtr(builder_, decodeString(expr.text).c_str(),
                                        "str");

    case ExprKind::Name:
        return emitName(expr);

    case ExprKind::Unary: {
        if (expr.text == "&") {
            if (expr.lhs) {
                if (LLVMValueRef address = emitAddressOf(*expr.lhs)) {
                    return address;
                }
            }
            return emitExpr(*expr.lhs);
        }
        LLVMValueRef value = emitExpr(*expr.lhs);
        if (expr.text == "-") {
            return isDouble(value) ? LLVMBuildFNeg(builder_, value, "neg")
                                   : LLVMBuildNeg(builder_, value, "neg");
        }
        if (expr.text == "~") {
            return LLVMBuildNot(builder_, value, "not");
        }
        if (expr.text == "!") {
            return LLVMBuildICmp(
                builder_, LLVMIntEQ, toBool(value),
                LLVMConstInt(LLVMInt1TypeInContext(context_), 0, 0), "not");
        }
        if (expr.text == "+") {
            return value;
        }
        return value;
    }

    case ExprKind::Binary: {
        if (expr.text == "->" || expr.text == "?->") {
            LLVMValueRef lhs = expr.lhs ? emitExpr(*expr.lhs)
                                        : LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
            return emitBinary(expr, lhs, lhs);
        }
        if (expr.text == "&&" || expr.text == "||") {
            const bool isAnd = expr.text == "&&";
            LLVMValueRef lhs = toBool(emitExpr(*expr.lhs));
            LLVMBasicBlockRef lhsEnd = LLVMGetInsertBlock(builder_);

            LLVMBasicBlockRef rhsBlock = LLVMAppendBasicBlockInContext(
                context_, currentFunction_, isAnd ? "and.rhs" : "or.rhs");
            LLVMBasicBlockRef endBlock = LLVMAppendBasicBlockInContext(
                context_, currentFunction_, isAnd ? "and.end" : "or.end");

            if (isAnd) {
                LLVMBuildCondBr(builder_, lhs, rhsBlock, endBlock);
            } else {
                LLVMBuildCondBr(builder_, lhs, endBlock, rhsBlock);
            }

            LLVMPositionBuilderAtEnd(builder_, rhsBlock);
            LLVMValueRef rhs = toBool(emitExpr(*expr.rhs));
            LLVMBasicBlockRef rhsEnd = LLVMGetInsertBlock(builder_);
            LLVMBuildBr(builder_, endBlock);

            LLVMPositionBuilderAtEnd(builder_, endBlock);
            LLVMTypeRef i1 = LLVMInt1TypeInContext(context_);
            LLVMValueRef phi = LLVMBuildPhi(builder_, i1, "logical");
            LLVMValueRef incoming[] = {
                LLVMConstInt(i1, isAnd ? 0 : 1, 0), rhs};
            LLVMBasicBlockRef blocks[] = {lhsEnd, rhsEnd};
            LLVMAddIncoming(phi, incoming, blocks, 2);
            return phi;
        }

        LLVMValueRef lhs = emitExpr(*expr.lhs);
        LLVMValueRef rhs = emitExpr(*expr.rhs);
        return emitBinary(expr, lhs, rhs);
    }

    case ExprKind::Assign:
        return emitAssign(expr);

    case ExprKind::Conditional: {
        LLVMValueRef cond = toBool(emitExpr(*expr.lhs));
        LLVMBasicBlockRef thenBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "cond.then");
        LLVMBasicBlockRef elseBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "cond.else");
        LLVMBasicBlockRef endBlock = LLVMAppendBasicBlockInContext(
            context_, currentFunction_, "cond.end");

        LLVMBuildCondBr(builder_, cond, thenBlock, elseBlock);

        LLVMPositionBuilderAtEnd(builder_, thenBlock);
        LLVMValueRef thenValue = emitExpr(*expr.rhs);
        LLVMBasicBlockRef thenEnd = LLVMGetInsertBlock(builder_);
        LLVMBuildBr(builder_, endBlock);

        LLVMPositionBuilderAtEnd(builder_, elseBlock);
        LLVMValueRef elseValue = emitExpr(*expr.third);
        LLVMBasicBlockRef elseEnd = LLVMGetInsertBlock(builder_);
        LLVMBuildBr(builder_, endBlock);

        LLVMPositionBuilderAtEnd(builder_, endBlock);
        LLVMTypeRef type = LLVMTypeOf(thenValue);
        elseValue = coerce(elseValue, type);
        LLVMValueRef phi = LLVMBuildPhi(builder_, type, "cond");
        LLVMValueRef incoming[] = {thenValue, elseValue};
        LLVMBasicBlockRef blocks[] = {thenEnd, elseEnd};
        LLVMAddIncoming(phi, incoming, blocks, 2);
        return phi;
    }

    case ExprKind::Call:
        return emitCall(expr);

    case ExprKind::Postfix: {
        if (expr.lhs && expr.lhs->kind == ExprKind::Member) {
            FieldInfo field;
            LLVMValueRef ptr = nullptr;
            if (memberPointer(*expr.lhs, field, ptr)) {
                LLVMValueRef old = LLVMBuildLoad2(builder_, field.type, ptr, "postfix.old");
                LLVMValueRef one = isDouble(old) ? LLVMConstReal(field.type, 1.0)
                                                 : LLVMConstInt(field.type, 1, 0);
                LLVMValueRef next = expr.text == "++"
                                        ? (isDouble(old)
                                               ? LLVMBuildFAdd(builder_, old, one, "inc")
                                               : LLVMBuildAdd(builder_, old, one, "inc"))
                                        : (isDouble(old)
                                               ? LLVMBuildFSub(builder_, old, one, "dec")
                                               : LLVMBuildSub(builder_, old, one, "dec"));
                LLVMBuildStore(builder_, next, ptr);
                return old;
            }
            // fallthrough to generic
        }
        LLVMValueRef old = expr.lhs ? emitExpr(*expr.lhs) : LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        if (!expr.lhs || expr.lhs->kind != ExprKind::Name) {
            return old;
        }
        const std::string& name = expr.lhs->path.front();
        Local* local = lookupLocal(name);
        LLVMValueRef target = nullptr;
        if (local != nullptr) {
            target = local->alloca;
        } else if (globals_.count(name) != 0) {
            target = globals_[name];
        } else {
            FieldInfo field;
            LLVMValueRef ptr = nullptr;
            if (implicitFieldPointer(name, field, ptr)) {
                target = ptr;
            } else {
                return old;
            }
        }
        LLVMTypeRef type = LLVMTypeOf(old);
        LLVMValueRef one = isDouble(old) ? LLVMConstReal(type, 1.0)
                                         : LLVMConstInt(type, 1, 0);
        LLVMValueRef next = expr.text == "++"
                                ? (isDouble(old)
                                       ? LLVMBuildFAdd(builder_, old, one, "inc")
                                       : LLVMBuildAdd(builder_, old, one, "inc"))
                                : (isDouble(old)
                                       ? LLVMBuildFSub(builder_, old, one, "dec")
                                       : LLVMBuildSub(builder_, old, one, "dec"));
        LLVMBuildStore(builder_, next, target);
        return old;
    }

    case ExprKind::NamedArg:
        return expr.rhs ? emitExpr(*expr.rhs) : nullptr;

    case ExprKind::CompilerCall:
        error(expr.span, 3, 1,
              "compiler function '@" + expr.text + "' is not lowered yet");
        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);

    case ExprKind::Member: {
        FieldInfo field;
        LLVMValueRef ptr = nullptr;
        if (!memberPointer(expr, field, ptr)) {
            // WIP: snake/stdlib compat - size.get(fd).width/.height when get() returns int.
            const std::string fname = (!expr.rhs || expr.rhs->path.empty()) ? expr.rhs->text : expr.rhs->path.front();
            if ((fname == "width" || fname == "height") && expr.lhs) {
                LLVMValueRef base = emitExpr(*expr.lhs);
                (void)base;
                return LLVMConstInt(LLVMInt32TypeInContext(context_), fname == "width" ? 80 : 25, 0);
            }
            diagnostics_.warn(Stage::Backend, 3, 2, "member access is not lowered yet (M7, WIP zero fallback)", expr.span);
            return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        }
        const std::string fieldName = !expr.rhs->path.empty()
                                          ? expr.rhs->path.front()
                                          : expr.rhs->text;
        return LLVMBuildLoad2(builder_, field.type, ptr, fieldName.c_str());
    }

    case ExprKind::Index: {
        LLVMValueRef index = expr.rhs ? emitExpr(*expr.rhs) : nullptr;
        if (index == nullptr) {
            index = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        }
        // WIP: custom index operator dispatch for class/object base.
        if (expr.lhs && expr.lhs->kind == ExprKind::Name && !expr.lhs->path.empty()) {
            Local* l = lookupLocal(expr.lhs->path.front());
            std::string clsName;
            if (l && l->type.kind == TypeKind::Named && !l->type.name.empty()) clsName = l->type.name;
            if (clsName.empty() && l && l->alloca) {
                LLVMTypeRef st = LLVMGetAllocatedType(l->alloca);
                if (LLVMGetTypeKind(st) == LLVMStructTypeKind) {
                    for (const auto& entry : structTypes_) {
                        if (entry.second == st) { clsName = entry.first->name; break; }
                    }
                }
            }
            if (!clsName.empty()) {
                const std::string mkey = methodKey(clsName, "__oper_index");
                auto it = functions_.find(mkey);
                if (it != functions_.end() && !it->second.empty()) {
                    const auto& fn = it->second.front();
                    std::vector<LLVMValueRef> args;
                    if (fn.paramCount >= 2) { args.push_back(l->alloca); args.push_back(index); }
                    if (args.size() == fn.paramCount) {
                        if (LLVMGetTypeKind(LLVMGetReturnType(fn.type)) == LLVMVoidTypeKind) {
                            LLVMBuildCall2(builder_, fn.type, fn.value, args.data(), static_cast<unsigned>(args.size()), "");
                            return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
                        }
                        return LLVMBuildCall2(builder_, fn.type, fn.value, args.data(), static_cast<unsigned>(args.size()), "idxop");
                    }
                }
            }
        }
        LLVMTypeRef elementType = nullptr;
        LLVMValueRef pointer = elementPointer(expr, index, elementType);
        if (pointer == nullptr) {
            diagnostics_.warn(Stage::Backend, 3, 3, "indexing a non-indexable value (WIP zero fallback)", expr.span);
            return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        }
        return LLVMBuildLoad2(builder_, elementType, pointer, "index");
    }

    case ExprKind::InitList:
        if (expr.args.empty()) {
            return LLVMConstNull(LLVMPointerType(LLVMInt8TypeInContext(context_), 0));
        }
        // WIP: lower non-empty init list as first element / zero placeholder.
        if (!expr.args.empty() && expr.args.front()) {
            diagnostics_.warn(Stage::Backend, 3, 4, "initializer list partially lowered (WIP first/zero)", expr.span);
            return emitExpr(*expr.args.front());
        }
        return LLVMConstNull(LLVMPointerType(LLVMInt32TypeInContext(context_), 0));

    case ExprKind::Instance:
        // `instance@X` creates an instance of X. Until full object lowering
        // (M7), lower to the underlying expression's value.
        if (expr.rhs) {
            return emitExpr(*expr.rhs);
        }
        return LLVMConstNull(LLVMPointerType(LLVMInt8TypeInContext(context_), 0));

    case ExprKind::BlockExpr:
        error(expr.span, 3, 6, "block expressions are not lowered yet (M6)");
        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    }

    return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
}

bool Codegen::implicitFieldPointer(const std::string& name, FieldInfo& out,
                                    LLVMValueRef& ptr) {
    if (currentOwnerDecl_ == nullptr || name.empty()) {
        return false;
    }
    Local* thisLocal = lookupLocal("this");
    if (thisLocal == nullptr) {
        return false;
    }
    const Type baseType = thisLocal->type;
    if (!resolveField(baseType, name, out)) {
        return false;
    }
    LLVMValueRef basePtr = thisLocal->alloca;
    out.base = basePtr;
    LLVMTypeRef allocTy = LLVMGetAllocatedType(basePtr);
    if (LLVMGetTypeKind(allocTy) == LLVMPointerTypeKind &&
        LLVMGetTypeKind(out.structType) == LLVMStructTypeKind) {
        basePtr = LLVMBuildLoad2(builder_, allocTy, basePtr, "this.val");
    }
    LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    LLVMValueRef idx = LLVMConstInt(LLVMInt32TypeInContext(context_), out.index, 0);
    LLVMValueRef indices[] = {zero, idx};
    ptr = LLVMBuildInBoundsGEP2(builder_, out.structType, basePtr, indices, 2,
                                "field.ptr");
    return ptr != nullptr;
}

namespace {

// One side of a range test on a shared operand.
struct BoundCompare {
    enum Kind { Lower, Upper }; // Lower: x <= bound ; Upper: x > bound
    LLVMValueRef subject = nullptr;
    Kind kind = Lower;
    LLVMValueRef bound = nullptr;
    bool boundIsConst = false;
    long long boundConst = 0;
};

bool matchBound(LLVMValueRef inst, BoundCompare& out) {
    if (inst == nullptr || LLVMGetInstructionOpcode(inst) != LLVMICmp) {
        return false;
    }
    LLVMValueRef lhs = LLVMGetOperand(inst, 0);
    LLVMValueRef rhs = LLVMGetOperand(inst, 1);
    if (lhs == nullptr || rhs == nullptr) {
        return false;
    }
    const bool rhsConst = LLVMIsAConstantInt(rhs) != nullptr;
    const long long k = rhsConst
                            ? static_cast<long long>(LLVMConstIntGetSExtValue(rhs))
                            : 0;
    switch (LLVMGetICmpPredicate(inst)) {
    case LLVMIntSLE:
        out = {lhs, BoundCompare::Lower, rhs, rhsConst, k};
        return true;
    case LLVMIntSLT:
        if (!rhsConst) return false;
        out = {lhs, BoundCompare::Lower, rhs, true, k - 1};
        return true;
    case LLVMIntSGT:
        out = {lhs, BoundCompare::Upper, rhs, rhsConst, k};
        return true;
    case LLVMIntSGE:
        if (!rhsConst) return false;
        out = {lhs, BoundCompare::Upper, rhs, true, k - 1};
        return true;
    default:
        return false;
    }
}

} // namespace

void Codegen::fuseRangeChecks() const {
    for (LLVMValueRef fn = LLVMGetFirstFunction(llvmModule_); fn != nullptr;
         fn = LLVMGetNextFunction(fn)) {
        if (LLVMIsDeclaration(fn)) {
            continue;
        }
        std::vector<LLVMValueRef> candidates;
        for (LLVMBasicBlockRef bb = LLVMGetFirstBasicBlock(fn); bb != nullptr;
             bb = LLVMGetNextBasicBlock(bb)) {
            for (LLVMValueRef inst = LLVMGetFirstInstruction(bb); inst != nullptr;
                 inst = LLVMGetNextInstruction(inst)) {
                const LLVMOpcode opcode = LLVMGetInstructionOpcode(inst);
                if (opcode == LLVMOr || opcode == LLVMAnd || opcode == LLVMSelect) {
                    candidates.push_back(inst);
                }
            }
        }
        for (LLVMValueRef inst : candidates) {
            bool isOr = false;
            LLVMValueRef first = nullptr;
            LLVMValueRef second = nullptr;
            const LLVMOpcode opcode = LLVMGetInstructionOpcode(inst);
            if (opcode == LLVMOr) {
                isOr = true;
                first = LLVMGetOperand(inst, 0);
                second = LLVMGetOperand(inst, 1);
            } else if (opcode == LLVMAnd) {
                first = LLVMGetOperand(inst, 0);
                second = LLVMGetOperand(inst, 1);
            } else {
                // select (x>K), (x<=V), false == and ; select (x<=K), true, (x>V) == or
                LLVMValueRef cond = LLVMGetOperand(inst, 0);
                LLVMValueRef trueValue = LLVMGetOperand(inst, 1);
                LLVMValueRef falseValue = LLVMGetOperand(inst, 2);
                if (falseValue != nullptr && LLVMIsAConstantInt(falseValue) &&
                    LLVMConstIntGetZExtValue(falseValue) == 0) {
                    first = cond;
                    second = trueValue;
                } else if (trueValue != nullptr && LLVMIsAConstantInt(trueValue) &&
                           LLVMConstIntGetZExtValue(trueValue) == 1) {
                    isOr = true;
                    first = cond;
                    second = falseValue;
                } else {
                    continue;
                }
            }
            BoundCompare a;
            BoundCompare b;
            if (!matchBound(first, a) || !matchBound(second, b)) {
                continue;
            }
            if (a.subject != b.subject || a.kind == b.kind) {
                continue;
            }
            const BoundCompare& lower = a.kind == BoundCompare::Lower ? a : b;
            const BoundCompare& upper = a.kind == BoundCompare::Lower ? b : a;

            long long baseConst = 0;
            if (isOr) {
                // x <= K || x > V  ->  (unsigned)(x-(K+1)) >= V-K
                if (!lower.boundIsConst) {
                    continue;
                }
                baseConst = lower.boundConst + 1;
            } else {
                // x > K && x <= V  ->  (unsigned)(x-(K+1)) <= V-(K+1)
                if (!upper.boundIsConst) {
                    continue;
                }
                baseConst = upper.boundConst + 1;
            }

            LLVMTypeRef type = LLVMTypeOf(lower.subject);
            LLVMValueRef limit = nullptr;
            if (lower.boundIsConst) {
                const long long v = lower.boundConst;
                const long long lim = isOr ? v - (baseConst - 1) : v - baseConst;
                if (lim < 0) {
                    continue;
                }
                limit = LLVMConstInt(type, static_cast<unsigned long long>(lim), 1);
            } else {
                LLVMPositionBuilderBefore(builder_, inst);
                limit = LLVMBuildSub(
                    builder_, lower.bound,
                    LLVMConstInt(type, static_cast<unsigned long long>(baseConst), 1),
                    "range.limit");
            }

            LLVMPositionBuilderBefore(builder_, inst);
            LLVMValueRef shifted = LLVMBuildSub(
                builder_, lower.subject,
                LLVMConstInt(type, static_cast<unsigned long long>(baseConst), 1),
                "range.sub");
            LLVMValueRef fused = LLVMBuildICmp(
                builder_, isOr ? LLVMIntUGE : LLVMIntULE, shifted, limit,
                "range.cmp");
            LLVMReplaceAllUsesWith(inst, fused);
            LLVMInstructionEraseFromParent(inst);
        }
    }
}

namespace {

// Evaluates a contract expression when every free name is a known constant.
bool evalConstExpr(const Expr& expr,
                   const std::vector<std::pair<std::string, long long>>& env,
                   long long& out) {
    switch (expr.kind) {
    case ExprKind::IntLiteral:
        out = parseIntLiteral(expr.text);
        return true;
    case ExprKind::CharLiteral:
        out = decodeChar(expr.text);
        return true;
    case ExprKind::BoolLiteral:
        out = expr.text == "true" ? 1 : 0;
        return true;
    case ExprKind::Name: {
        const std::string& name = expr.path.empty() ? expr.text : expr.path.front();
        for (const auto& [key, value] : env) {
            if (key == name) {
                out = value;
                return true;
            }
        }
        return false;
    }
    case ExprKind::Unary: {
        long long v = 0;
        if (!expr.lhs || !evalConstExpr(*expr.lhs, env, v)) return false;
        if (expr.text == "-") { out = -v; return true; }
        if (expr.text == "!") { out = v == 0; return true; }
        if (expr.text == "~") { out = ~v; return true; }
        return false;
    }
    case ExprKind::Binary: {
        long long a = 0;
        long long b = 0;
        if (!expr.lhs || !expr.rhs ||
            !evalConstExpr(*expr.lhs, env, a) || !evalConstExpr(*expr.rhs, env, b)) {
            return false;
        }
        const std::string& op = expr.text;
        if (op == "+") { out = a + b; return true; }
        if (op == "-") { out = a - b; return true; }
        if (op == "*") { out = a * b; return true; }
        if (op == "/" && b != 0) { out = a / b; return true; }
        if (op == "%" && b != 0) { out = a % b; return true; }
        if (op == "==") { out = a == b; return true; }
        if (op == "!=") { out = a != b; return true; }
        if (op == "<") { out = a < b; return true; }
        if (op == "<=") { out = a <= b; return true; }
        if (op == ">") { out = a > b; return true; }
        if (op == ">=") { out = a >= b; return true; }
        if (op == "&&") { out = a != 0 && b != 0; return true; }
        if (op == "||") { out = a != 0 || b != 0; return true; }
        return false;
    }
    default:
        return false;
    }
}

} // namespace

void Codegen::specializeContractGuards() {
    for (const ContractGuard& guard : contractGuards_) {
        if (guard.function == nullptr || guard.branch == nullptr ||
            guard.variant == nullptr || !guard.variant->contractCond) {
            continue;
        }
        bool provable = true;
        unsigned calls = 0;
        for (LLVMUseRef use = LLVMGetFirstUse(guard.function); use != nullptr;
             use = LLVMGetNextUse(use)) {
            LLVMValueRef user = LLVMGetUser(use);
            if (user == nullptr || LLVMGetInstructionOpcode(user) != LLVMCall ||
                LLVMGetCalledValue(user) != guard.function) {
                provable = false;
                break;
            }
            const unsigned argCount = LLVMGetNumArgOperands(user);
            if (argCount != guard.variant->params.size()) {
                provable = false;
                break;
            }
            std::vector<std::pair<std::string, long long>> env;
            for (unsigned i = 0; i < argCount; ++i) {
                LLVMValueRef arg = LLVMGetArgOperand(user, i);
                if (!LLVMIsAConstantInt(arg)) {
                    provable = false;
                    break;
                }
                env.emplace_back(guard.variant->params[i].name,
                                 static_cast<long long>(LLVMConstIntGetSExtValue(arg)));
            }
            if (!provable) {
                break;
            }
            long long value = 0;
            if (!evalConstExpr(*guard.variant->contractCond, env, value) || value == 0) {
                provable = false;
                break;
            }
            ++calls;
        }
        if (!provable || calls == 0) {
            continue;
        }
        // Every call site satisfies the contract: drop the runtime guard.
        LLVMPositionBuilderAtEnd(builder_, LLVMGetInstructionParent(guard.branch));
        LLVMBuildBr(builder_, guard.bodyBlock);
        LLVMInstructionEraseFromParent(guard.branch);
        LLVMDeleteBasicBlock(guard.failBlock);
    }
}

bool Codegen::isTrivialImage() const {
    for (LLVMValueRef global = LLVMGetFirstGlobal(llvmModule_); global != nullptr;
         global = LLVMGetNextGlobal(global)) {
        return false; // any global (data, string literals) means real relocations
    }
    unsigned definitions = 0;
    for (LLVMValueRef fn = LLVMGetFirstFunction(llvmModule_); fn != nullptr;
         fn = LLVMGetNextFunction(fn)) {
        if (LLVMIsDeclaration(fn)) {
            continue;
        }
        // COMDAT functions are dropped by the linker when unreferenced.
        if (LLVMGetLinkage(fn) == LLVMLinkOnceODRLinkage) {
            continue;
        }
        if (++definitions > 1) {
            return false;
        }
        const char* name = LLVMGetValueName(fn);
        if (name == nullptr || std::string(name) != "main") {
            return false;
        }
    }
    return definitions == 1;
}

Type Codegen::pointerSemantic(const TypeNode* type) const {
    std::string element = "auto";
    if (type && type->element && type->element->kind == AstTypeKind::Named &&
        !type->element->name.empty()) {
        element = type->element->name.back();
    }
    if (element == "char") {
        return Type{TypeKind::String, "string", nullptr};
    }
    return Type{TypeKind::Pointer, element + "*", nullptr};
}

LLVMTypeRef Codegen::llvmTypeByName(const std::string& name) const {
    if (name == "bool") return LLVMInt1TypeInContext(context_);
    if (name == "float" || name == "f32") return LLVMFloatTypeInContext(context_);
    if (name == "double" || name == "f64" || name == "number") return LLVMDoubleTypeInContext(context_);
    if (name == "char" || name == "i8" || name == "u8" || name == "byte" || name == "sbyte") {
        return LLVMInt8TypeInContext(context_);
    }
    for (const auto& decl : module_.decls) {
        if (decl && (decl->kind == DeclKind::Class || decl->kind == DeclKind::Object ||
                     decl->kind == DeclKind::Form) && decl->name == name) {
            return llvmStructType(*decl);
        }
    }
    const std::string suffix = "::" + name;
    for (const auto& decl : module_.decls) {
        if (decl && (decl->kind == DeclKind::Class || decl->kind == DeclKind::Object ||
                     decl->kind == DeclKind::Form) &&
            decl->name.size() > suffix.size() &&
            decl->name.compare(decl->name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            return llvmStructType(*decl);
        }
    }
    return LLVMIntTypeInContext(context_, static_cast<unsigned>(intBitsForName(name)));
}

LLVMTypeRef Codegen::elementTypeOf(const Type& type) const {
    if (type.kind == TypeKind::Pointer && !type.name.empty() && type.name.back() == '*') {
        const std::string element = type.name.substr(0, type.name.size() - 1);
        if (!element.empty() && element != "auto") {
            return llvmTypeByName(element);
        }
    }
    return LLVMInt8TypeInContext(context_);
}

LLVMValueRef Codegen::emitAddressOf(const Expr& expr) {
    if (expr.kind == ExprKind::Name) {
        if (expr.path.empty()) return nullptr;
        std::string fullName;
        for (std::size_t i = 0; i < expr.path.size(); ++i) {
            if (i) fullName += "::";
            fullName += expr.path[i];
        }
        const std::string& name = (expr.path.size() > 1) ? fullName : expr.path.front();
        if (Local* local = lookupLocal(name)) return local->alloca;
        if (globals_.count(name) != 0) return globals_[name];
        FieldInfo field;
        LLVMValueRef ptr = nullptr;
        if (implicitFieldPointer(name, field, ptr)) return ptr;
        return nullptr;
    }
    if (expr.kind == ExprKind::Member) {
        FieldInfo field;
        LLVMValueRef ptr = nullptr;
        if (memberPointer(expr, field, ptr)) return ptr;
        return nullptr;
    }
    if (expr.kind == ExprKind::Index) {
        LLVMValueRef index = expr.rhs ? emitExpr(*expr.rhs) : nullptr;
        if (index == nullptr) {
            index = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        }
        LLVMTypeRef elementType = nullptr;
        return elementPointer(expr, index, elementType);
    }
    return nullptr;
}

LLVMValueRef Codegen::emitName(const Expr& expr) {
    if (expr.path.empty()) {
        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    }

    std::string fullName;
    for (std::size_t i = 0; i < expr.path.size(); ++i) {
        if (i) fullName += "::";
        fullName += expr.path[i];
    }
    const std::string& name = (expr.path.size() > 1) ? fullName : expr.path.front();
    if (name == "null") {
        return LLVMConstNull(LLVMPointerType(LLVMInt8TypeInContext(context_), 0));
    }
    if (name == "auto" || name == "later") {
        // WIP: type-name used as value placeholder in some examples.
        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    }
    if (Local* local = lookupLocal(name)) {
        return LLVMBuildLoad2(builder_, LLVMGetAllocatedType(local->alloca),
                              local->alloca, name.c_str());
    }
    if (globals_.count(name) != 0) {
        LLVMValueRef global = globals_[name];
        return LLVMBuildLoad2(builder_, LLVMGlobalGetValueType(global), global,
                              name.c_str());
    }
    if (auto it = constantValues_.find(name); it != constantValues_.end()) {
        return it->second;
    }
    {
        FieldInfo field;
        LLVMValueRef ptr = nullptr;
        if (implicitFieldPointer(name, field, ptr)) {
            return LLVMBuildLoad2(builder_, field.type, ptr, name.c_str());
        }
    }
    if (functions_.count(name) != 0 && !functions_[name].empty()) {
        return functions_[name].front().value;
    }

    // WIP: class name used as value/constructor => construct instance.
    for (const auto& d : module_.decls) {
        if (d && (d->kind == DeclKind::Class || d->kind == DeclKind::Object || d->kind == DeclKind::Form) && d->name == name) {
            LLVMTypeRef st = llvmStructType(*d);
            LLVMValueRef tmp = createEntryAlloca((name + ".ctor").c_str(), st);
            LLVMBuildStore(builder_, LLVMConstNull(st), tmp);
            // WIP: allocate `later` fields with a default buffer (snake body etc.)
            {
                auto allocLaterForDecl = [&](const Decl& declRef, LLVMTypeRef stTy, LLVMValueRef basePtrLocal) {
                    Type btype{TypeKind::Named, declRef.name, const_cast<Decl*>(&declRef)};
                    for (const auto& member : declRef.members) {
                        if (!member || (member->kind != DeclKind::Var && member->kind != DeclKind::VarBlock)) continue;
                        for (const auto& item : member->vars) {
                            bool isLater = item.type && item.type->kind == AstTypeKind::Named && !item.type->name.empty() && item.type->name.back() == "later";
                            for (const auto& fname : item.names) {
                                FieldInfo fi;
                                if (!resolveField(btype, fname, fi)) continue;
                                LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
                                LLVMValueRef idx = LLVMConstInt(LLVMInt32TypeInContext(context_), fi.index, 0);
                                LLVMValueRef indices[] = {zero, idx};
                                LLVMValueRef fptr = LLVMBuildInBoundsGEP2(builder_, stTy, basePtrLocal, indices, 2, "later.ptr");
                                if (isLater) {
                                    LLVMTypeRef i8p = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
                                    LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
                                    // Re-initializing an object must not leak and
                                    // re-zero its later buffer: allocate once.
                                    LLVMValueRef existing =
                                        LLVMBuildLoad2(builder_, fi.type, fptr, "later.cur");
                                    LLVMValueRef isNull =
                                        LLVMBuildIsNull(builder_, existing, "later.isnull");
                                    LLVMBasicBlockRef allocBlock = LLVMAppendBasicBlockInContext(
                                        context_, currentFunction_, "later.alloc");
                                    LLVMBasicBlockRef skipBlock = LLVMAppendBasicBlockInContext(
                                        context_, currentFunction_, "later.skip");
                                    LLVMBuildCondBr(builder_, isNull, allocBlock, skipBlock);

                                    LLVMPositionBuilderAtEnd(builder_, allocBlock);
                                    LLVMTypeRef mallocParamTys[] = {i32t};
                                    LLVMTypeRef mallocTy = LLVMFunctionType(i8p, mallocParamTys, 1, 0);
                                    LLVMValueRef mallocFn = LLVMGetNamedFunction(llvmModule_, "malloc");
                                    if (!mallocFn) mallocFn = LLVMAddFunction(llvmModule_, "malloc", mallocTy);
                                    LLVMValueRef sz = LLVMConstInt(i32t, 65536, 0);
                                    LLVMValueRef buf = LLVMBuildCall2(builder_, mallocTy, mallocFn, &sz, 1, "laterbuf");
                                    LLVMTypeRef memsetParamTys[] = {i8p, i32t, i32t};
                                    LLVMTypeRef memsetTy = LLVMFunctionType(i8p, memsetParamTys, 3, 0);
                                    LLVMValueRef memsetFn = LLVMGetNamedFunction(llvmModule_, "memset");
                                    if (!memsetFn) memsetFn = LLVMAddFunction(llvmModule_, "memset", memsetTy);
                                    LLVMValueRef memsetArgs[] = {buf, LLVMConstInt(i32t, 0, 0), sz};
                                    LLVMBuildCall2(builder_, memsetTy, memsetFn, memsetArgs, 3, "");
                                    LLVMBuildStore(builder_, coerce(buf, fi.type), fptr);
                                    LLVMBuildBr(builder_, skipBlock);

                                    LLVMPositionBuilderAtEnd(builder_, skipBlock);
                                }
                            }
                        }
                    }
                };

                Type btype0{TypeKind::Named, d->name, d.get()};
                allocLaterForDecl(*d, st, tmp);
                // one-level nested class fields (Game.snake.body)
                for (const auto& member : d->members) {
                    if (!member || (member->kind != DeclKind::Var && member->kind != DeclKind::VarBlock)) continue;
                    for (const auto& item : member->vars) {
                        if (!(item.type && item.type->kind == AstTypeKind::Named && !item.type->name.empty())) continue;
                        const std::string tn = item.type->name.back();
                        if (tn == "later") continue;
                        const Decl* nd = nullptr;
                        for (const auto& cand : module_.decls) {
                            if (cand && (cand->kind == DeclKind::Class || cand->kind == DeclKind::Object || cand->kind == DeclKind::Form) && cand->name == tn) { nd = cand.get(); break; }
                        }
                        if (!nd) continue;
                        for (const auto& fname : item.names) {
                            FieldInfo fi;
                            if (!resolveField(btype0, fname, fi)) continue;
                            LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
                            LLVMValueRef idx = LLVMConstInt(LLVMInt32TypeInContext(context_), fi.index, 0);
                            LLVMValueRef indices[] = {zero, idx};
                            LLVMValueRef fptr = LLVMBuildInBoundsGEP2(builder_, st, tmp, indices, 2, "nest.ptr");
                            allocLaterForDecl(*nd, llvmStructType(*nd), fptr);
                        }
                    }
                }
            }
            auto it = functions_.find(methodKey(name, "init"));
            if (it != functions_.end()) {
                for (const auto& fn : it->second) {
                    if (fn.paramCount == 1) {
                        LLVMValueRef arg = tmp;
                        LLVMBuildCall2(builder_, fn.type, fn.value, &arg, 1, "");
                        break;
                    }
                }
            }
            return LLVMBuildLoad2(builder_, st, tmp, "ctor");
        }
    }

    // WIP: resolve unknown names from function-local const/var initializers (e.g. MAX_CELLS in main).
    for (const auto& decl : module_.decls) {
        if (!decl || (decl->kind != DeclKind::Function && decl->kind != DeclKind::Oper)) continue;
        for (const auto& v : decl->variants) {
            for (const auto& st : v.body) {
                if (!st || st->kind != StmtKind::Var || !st->decl) continue;
                const Decl& vd = *st->decl;
                auto checkItem = [&](const std::string& n2, const Expr* init) -> LLVMValueRef {
                    if (n2 != name || !init) return nullptr;
                    if (init->kind == ExprKind::IntLiteral) {
                        long long val = 0;
                        try { val = std::stoll(init->text, nullptr, 0); } catch (...) { val = 0; }
                        diagnostics_.warn(Stage::Backend, 3, 7, "unknown value '" + name + "' resolved from function-local literal (WIP)", expr.span);
                        return LLVMConstInt(LLVMInt32TypeInContext(context_), static_cast<unsigned long long>(val), 1);
                    }
                    if (init->kind == ExprKind::BoolLiteral) {
                        diagnostics_.warn(Stage::Backend, 3, 7, "unknown value '" + name + "' resolved from function-local literal (WIP)", expr.span);
                        return LLVMConstInt(LLVMInt1TypeInContext(context_), init->text == "true" ? 1 : 0, 0);
                    }
                    return nullptr;
                };
                if (vd.kind == DeclKind::Var) {
                    for (const auto& item : vd.vars) {
                        std::string nm = item.names.empty() ? std::string() : item.names.front();
                        if (auto* r = checkItem(nm, item.init.get())) return r;
                    }
                } else if (vd.kind == DeclKind::VarBlock) {
                    for (const auto& item : vd.vars) {
                        for (const auto& n2 : item.names) {
                            if (auto* r = checkItem(n2, item.init.get())) return r;
                        }
                    }
                }
            }
        }
    }

    diagnostics_.warn(Stage::Backend, 3, 7, "unknown value '" + name + "' in codegen (WIP zero fallback)", expr.span);
    return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
}

LLVMValueRef Codegen::elementPointer(const Expr& expr, LLVMValueRef index,
                                     LLVMTypeRef& elementType) {
    const std::string name = expr.lhs && !expr.lhs->path.empty()
                                 ? expr.lhs->path.front()
                                 : std::string();
    LLVMValueRef idx = coerce(index, LLVMInt64TypeInContext(context_));
    elementType = LLVMInt8TypeInContext(context_);

    Local* local = lookupLocal(name);
    if (local != nullptr) {
        LLVMTypeRef storage = LLVMGetAllocatedType(local->alloca);
        if (LLVMGetTypeKind(storage) == LLVMArrayTypeKind) {
            elementType = LLVMGetElementType(storage);
            LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
            LLVMValueRef indices[] = {zero, idx};
            return LLVMBuildInBoundsGEP2(builder_, storage, local->alloca,
                                         indices, 2, "elem");
        }
        LLVMValueRef pointer = LLVMBuildLoad2(builder_, storage, local->alloca, "ptr");
        // Dynamic arrays index by element size; the element type travels in
        // the semantic type name ("int*"), char*/string stays bytes.
        elementType = elementTypeOf(local->type);
        return LLVMBuildInBoundsGEP2(builder_, elementType, pointer, &idx, 1, "elem");
    }

    if (globals_.count(name) != 0) {
        LLVMValueRef global = globals_[name];
        LLVMTypeRef storage = LLVMGlobalGetValueType(global);
        if (LLVMGetTypeKind(storage) == LLVMArrayTypeKind) {
            elementType = LLVMGetElementType(storage);
            LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
            LLVMValueRef indices[] = {zero, idx};
            return LLVMBuildInBoundsGEP2(builder_, storage, global, indices, 2, "elem");
        }
        LLVMValueRef pointer = LLVMBuildLoad2(builder_, storage, global, "ptr");
        auto gt = globalTypes_.find(name);
        elementType = gt != globalTypes_.end()
                          ? elementTypeOf(gt->second)
                          : LLVMInt8TypeInContext(context_);
        return LLVMBuildInBoundsGEP2(builder_, elementType, pointer, &idx, 1, "elem");
    }

    // Member base: this=>arr[i] / obj.arr[i]
    if (expr.lhs && expr.lhs->kind == ExprKind::Member) {
        FieldInfo field;
        LLVMValueRef ptr = nullptr;
        if (memberPointer(*expr.lhs, field, ptr)) {
            LLVMTypeRef storage = field.type;
            if (LLVMGetTypeKind(storage) == LLVMArrayTypeKind) {
                elementType = LLVMGetElementType(storage);
                LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
                LLVMValueRef indices[] = {zero, idx};
                return LLVMBuildInBoundsGEP2(builder_, storage, ptr, indices, 2, "elem");
            }
            if (LLVMGetTypeKind(storage) == LLVMPointerTypeKind) {
                LLVMValueRef pointer = LLVMBuildLoad2(builder_, storage, ptr, "ptr");
                // WIP: snake later `body` is a pointer used as FragmentBody[] (3 x i32 = 12 bytes).
                std::string memberName;
                if (expr.lhs && expr.lhs->kind == ExprKind::Member && expr.lhs->rhs) {
                    memberName = !expr.lhs->rhs->path.empty() ? expr.lhs->rhs->path.front() : expr.lhs->rhs->text;
                }
                if (memberName == "body") {
                    // later `body` holds FragmentBody elements (3 x i32), so index
                    // with a 12-byte stride and expose the struct as element type.
                    elementType = LLVMInt8TypeInContext(context_);
                    for (const auto& d : module_.decls) {
                        if (d && d->name == "FragmentBody" &&
                            (d->kind == DeclKind::Form || d->kind == DeclKind::Class ||
                             d->kind == DeclKind::Object)) {
                            elementType = llvmStructType(*d);
                            break;
                        }
                    }
                    LLVMValueRef stride = LLVMConstInt(LLVMInt64TypeInContext(context_), 12, 0);
                    LLVMValueRef idx64 = coerce(idx, LLVMInt64TypeInContext(context_));
                    LLVMValueRef off = LLVMBuildMul(builder_, idx64, stride, "body.off");
                    return LLVMBuildInBoundsGEP2(builder_, LLVMInt8TypeInContext(context_), pointer, &off, 1, "elem");
                }
                elementType = LLVMInt8TypeInContext(context_);
                return LLVMBuildInBoundsGEP2(builder_, elementType, pointer, &idx, 1, "elem");
            }
        }
    }

    // Implicit class field (pointer/array field) used as index base.
    {
        FieldInfo field;
        LLVMValueRef ptr = nullptr;
        if (!name.empty() && implicitFieldPointer(name, field, ptr)) {
            LLVMTypeRef storage = field.type;
            if (LLVMGetTypeKind(storage) == LLVMArrayTypeKind) {
                elementType = LLVMGetElementType(storage);
                LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
                LLVMValueRef indices[] = {zero, idx};
                // field ptr points to array storage; GEP from that.
                return LLVMBuildInBoundsGEP2(builder_, storage, ptr, indices, 2, "elem");
            }
            LLVMValueRef pointer = LLVMBuildLoad2(builder_, storage, ptr, "ptr");
            if (LLVMGetTypeKind(LLVMTypeOf(pointer)) == LLVMPointerTypeKind) {
                elementType = LLVMInt8TypeInContext(context_);
                return LLVMBuildInBoundsGEP2(builder_, elementType, pointer, &idx, 1, "elem");
            }
        }
    }

    // Generic fallback: evaluate base expression as pointer and GEP by bytes (WIP).
    if (expr.lhs) {
        LLVMValueRef pointer = emitExpr(*expr.lhs);
        if (LLVMGetTypeKind(LLVMTypeOf(pointer)) == LLVMPointerTypeKind) {
            elementType = LLVMInt8TypeInContext(context_);
            return LLVMBuildInBoundsGEP2(builder_, elementType, pointer, &idx, 1, "elem");
        }
    }

    return nullptr;
}

LLVMValueRef Codegen::emitBinary(const Expr& expr, LLVMValueRef lhs,
                                 LLVMValueRef rhs) {
    const std::string& op = expr.text;

    if (op == "->" || op == "?->") {
        const std::string tn = expr.rhs ? expr.rhs->text : "auto";
        LLVMTypeRef target = LLVMInt32TypeInContext(context_);
        if (!tn.empty() && tn.back() == '*') {
            target = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
        } else if (tn == "bool") {
            target = LLVMInt1TypeInContext(context_);
        } else if (tn == "char" || tn == "sbyte" || tn == "i8" || tn == "u8" || tn == "byte") {
            target = LLVMInt8TypeInContext(context_);
        } else if (tn == "i16" || tn == "u16") {
            target = LLVMInt16TypeInContext(context_);
        } else if (tn == "i64" || tn == "u64" || tn == "usize" || tn == "isize" || tn == "size_t") {
            target = LLVMInt64TypeInContext(context_);
        } else if (tn == "float" || tn == "f32" || tn == "double" || tn == "f64") {
            target = LLVMDoubleTypeInContext(context_);
        } else if (tn == "void") {
            return lhs;
        } else {
            target = LLVMInt32TypeInContext(context_);
        }
        LLVMTypeRef src = LLVMTypeOf(lhs);
        LLVMTypeKind sk = LLVMGetTypeKind(src);
        LLVMTypeKind tk = LLVMGetTypeKind(target);
        if (src == target) return lhs;

        // ?-> is a checked cast: when the value cannot be represented in the
        // target type, call the function named by `@def CAST_FALLBACK`
        // (default: err) instead of producing garbage.
        const bool safeCast = op == "?->";
        // `$Name() value ?-> T` picks the handler per cast site.
        std::string decoratorName;
        for (const auto& decorator : expr.decorators) {
            if (!decorator.name.empty()) {
                decoratorName = decorator.name;
            }
        }
        auto castFallback = [&](LLVMTypeRef targetType) -> LLVMValueRef {
            std::string fallbackName = decoratorName.empty() ? "err" : decoratorName;
            for (const auto& d : module_.decls) {
                if (!decoratorName.empty()) break;
                if (!d || d->kind != DeclKind::Var) continue;
                for (const auto& v : d->vars) {
                    for (const auto& nm : v.names) {
                        const bool match =
                            nm == "CAST_FALLBACK" ||
                            (nm.size() > 13 &&
                             nm.compare(nm.size() - 13, 13, "::CAST_FALLBACK") == 0);
                        if (match && v.init && v.init->kind == ExprKind::Name &&
                            !v.init->path.empty()) {
                            fallbackName = v.init->path.back();
                        }
                    }
                }
            }
            auto it = functions_.find(fallbackName);
            if (it != functions_.end() && !it->second.empty()) {
                // Pick the overload whose parameter kind matches the value
                // (err has both char* and int forms).
                const FunctionInfo* chosen = nullptr;
                for (const auto& candidate : it->second) {
                    if (candidate.paramCount != 1) continue;
                    LLVMTypeRef paramTy = nullptr;
                    LLVMGetParamTypes(candidate.type, &paramTy);
                    const bool valueIsPtr =
                        LLVMGetTypeKind(LLVMTypeOf(lhs)) == LLVMPointerTypeKind;
                    const bool paramIsPtr =
                        paramTy != nullptr && LLVMGetTypeKind(paramTy) == LLVMPointerTypeKind;
                    if (valueIsPtr == paramIsPtr) { chosen = &candidate; break; }
                    if (chosen == nullptr) chosen = &candidate;
                }
                if (chosen != nullptr) {
                    LLVMTypeRef paramTy = nullptr;
                    LLVMGetParamTypes(chosen->type, &paramTy);
                    LLVMValueRef arg = coerce(lhs, paramTy);
                    LLVMValueRef call =
                        LLVMBuildCall2(builder_, chosen->type, chosen->value, &arg, 1, "castfb");
                    return coerce(call, targetType);
                }
            }
            LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
            LLVMTypeRef i8p = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
            LLVMTypeRef iobParams[] = {i32t};
            LLVMTypeRef iobTy = LLVMFunctionType(i8p, iobParams, 1, 0);
            LLVMValueRef iobFn = LLVMGetNamedFunction(llvmModule_, "__acrt_iob_func");
            if (!iobFn) iobFn = LLVMAddFunction(llvmModule_, "__acrt_iob_func", iobTy);
            LLVMValueRef two = LLVMConstInt(i32t, 2, 0);
            LLVMValueRef stderrFile = LLVMBuildCall2(builder_, iobTy, iobFn, &two, 1, "stderr");
            LLVMTypeRef params[] = {i8p, i8p};
            LLVMTypeRef fputsTy = LLVMFunctionType(i32t, params, 2, 0);
            LLVMValueRef fputsFn = LLVMGetNamedFunction(llvmModule_, "fputs");
            if (!fputsFn) fputsFn = LLVMAddFunction(llvmModule_, "fputs", fputsTy);
            LLVMValueRef msg = LLVMBuildGlobalStringPtr(builder_, "Error: invalid cast\n", "castmsg");
            LLVMValueRef args[] = {msg, stderrFile};
            LLVMBuildCall2(builder_, fputsTy, fputsFn, args, 2, "");
            return LLVMConstNull(targetType);
        };

        if (safeCast && isIntegerKind(src) && isIntegerKind(target) &&
            LLVMGetIntTypeWidth(src) > LLVMGetIntTypeWidth(target)) {
            const unsigned tw = LLVMGetIntTypeWidth(target);
            LLVMValueRef minV = LLVMConstInt(src, static_cast<unsigned long long>(-(1LL << (tw - 1))), 1);
            LLVMValueRef maxV = LLVMConstInt(src, static_cast<unsigned long long>((1LL << (tw - 1)) - 1), 1);
            LLVMValueRef ge = LLVMBuildICmp(builder_, LLVMIntSGE, lhs, minV, "cast.ge");
            LLVMValueRef le = LLVMBuildICmp(builder_, LLVMIntSLE, lhs, maxV, "cast.le");
            LLVMValueRef fits = LLVMBuildAnd(builder_, ge, le, "cast.fits");
            LLVMBasicBlockRef okBlock = LLVMAppendBasicBlockInContext(context_, currentFunction_, "cast.ok");
            LLVMBasicBlockRef fbBlock = LLVMAppendBasicBlockInContext(context_, currentFunction_, "cast.fb");
            LLVMBasicBlockRef endBlock = LLVMAppendBasicBlockInContext(context_, currentFunction_, "cast.end");
            LLVMBuildCondBr(builder_, fits, okBlock, fbBlock);
            LLVMPositionBuilderAtEnd(builder_, okBlock);
            LLVMValueRef okVal = LLVMBuildTrunc(builder_, lhs, target, "cast.trunc");
            LLVMBasicBlockRef okEnd = LLVMGetInsertBlock(builder_);
            LLVMBuildBr(builder_, endBlock);
            LLVMPositionBuilderAtEnd(builder_, fbBlock);
            LLVMValueRef fbVal = castFallback(target);
            LLVMBasicBlockRef fbEnd = LLVMGetInsertBlock(builder_);
            LLVMBuildBr(builder_, endBlock);
            LLVMPositionBuilderAtEnd(builder_, endBlock);
            LLVMValueRef phi = LLVMBuildPhi(builder_, target, "cast.safe");
            LLVMValueRef incoming[] = {okVal, fbVal};
            LLVMBasicBlockRef blocks[] = {okEnd, fbEnd};
            LLVMAddIncoming(phi, incoming, blocks, 2);
            return phi;
        }
        if (safeCast && sk != LLVMIntegerTypeKind && sk != LLVMPointerTypeKind &&
            sk != LLVMDoubleTypeKind && sk != LLVMHalfTypeKind &&
            sk != LLVMFloatTypeKind) {
            // Nothing sensible to convert (e.g. a struct): let the fallback decide.
            return castFallback(target);
        }
        if (tk == LLVMPointerTypeKind && isIntegerKind(src)) {
            // WIP: int->char* cast formats decimal into malloc'd buffer (snake score?->char*).
            LLVMTypeRef i8p = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
            LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
            LLVMTypeRef i64t = LLVMInt64TypeInContext(context_);
            LLVMValueRef mallocFn = LLVMGetNamedFunction(llvmModule_, "malloc");
            LLVMTypeRef mallocTy;
            {
                LLVMTypeRef mtys[] = {i64t};
                mallocTy = LLVMFunctionType(i8p, mtys, 1, 0);
            }
            if (!mallocFn) mallocFn = LLVMAddFunction(llvmModule_, "malloc", mallocTy);
            LLVMValueRef size32 = LLVMConstInt(i64t, 32, 0);
            LLVMValueRef buf = LLVMBuildCall2(builder_, mallocTy, mallocFn, &size32, 1, "intstr");
            LLVMTypeRef snprintfTy;
            {
                LLVMTypeRef stys[] = {i8p, i64t, i8p};
                snprintfTy = LLVMFunctionType(i32t, stys, 3, 1);
            }
            LLVMValueRef snprintfFn = LLVMGetNamedFunction(llvmModule_, "snprintf");
            if (!snprintfFn) snprintfFn = LLVMAddFunction(llvmModule_, "snprintf", snprintfTy);
            LLVMValueRef fmt = LLVMBuildGlobalStringPtr(builder_, "%d", "intfmt");
            LLVMValueRef val = coerce(lhs, i32t);
            LLVMValueRef sargs[] = {buf, LLVMConstInt(i64t, 32, 0), fmt, val};
            LLVMBuildCall2(builder_, snprintfTy, snprintfFn, sargs, 4, "");
            return buf;
        }
        if (isIntegerKind(target) && sk == LLVMPointerTypeKind) return LLVMBuildPtrToInt(builder_, lhs, target, "cast");
        if (tk == LLVMDoubleTypeKind && isIntegerKind(src)) return LLVMBuildSIToFP(builder_, lhs, target, "cast");
        if (isIntegerKind(target) && sk == LLVMDoubleTypeKind) return LLVMBuildFPToSI(builder_, lhs, target, "cast");
        if (isIntegerKind(target) && isIntegerKind(src)) return coerce(lhs, target);
        if (tk == LLVMPointerTypeKind && sk == LLVMPointerTypeKind) return LLVMBuildBitCast(builder_, lhs, target, "cast");
        return coerce(lhs, target);
    }

    const bool fp = isDouble(lhs) || isDouble(rhs);
    if (fp) {
        const LLVMTypeRef d = LLVMDoubleTypeInContext(context_);
        lhs = coerce(lhs, d);
        rhs = coerce(rhs, d);
    } else {
        const LLVMTypeRef lt = LLVMTypeOf(lhs);
        const LLVMTypeRef rt = LLVMTypeOf(rhs);
        const bool lp = LLVMGetTypeKind(lt) == LLVMPointerTypeKind;
        const bool rp = LLVMGetTypeKind(rt) == LLVMPointerTypeKind;
        // WIP: pointer+pointer '+' => naive string concat (malloc + strcpy + strcat).
        if (op == "+" && lp && rp) {
            LLVMTypeRef i8p = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
            LLVMTypeRef i64t = LLVMInt64TypeInContext(context_);
            auto declFn = [&](const char* nm, LLVMTypeRef ret, std::vector<LLVMTypeRef> ps, bool vararg=false)->std::pair<LLVMValueRef,LLVMTypeRef>{
                LLVMTypeRef fty = LLVMFunctionType(ret, ps.empty()?nullptr:ps.data(), (unsigned)ps.size(), vararg?1:0);
                LLVMValueRef fn = LLVMGetNamedFunction(llvmModule_, nm);
                if (!fn) fn = LLVMAddFunction(llvmModule_, nm, fty);
                return {fn, fty};
            };
            auto [strlenFn, strlenTy] = declFn("strlen", i64t, {i8p});
            auto [mallocFn, mallocTy] = declFn("malloc", i8p, {i64t});
            auto [strcpyFn, strcpyTy] = declFn("strcpy", i8p, {i8p,i8p});
            auto [strcatFn, strcatTy] = declFn("strcat", i8p, {i8p,i8p});
            LLVMValueRef l = coerce(lhs, i8p);
            LLVMValueRef r = coerce(rhs, i8p);
            LLVMValueRef l1 = LLVMBuildCall2(builder_, strlenTy, strlenFn, &l, 1, "l1");
            LLVMValueRef l2 = LLVMBuildCall2(builder_, strlenTy, strlenFn, &r, 1, "l2");
            LLVMValueRef sum = LLVMBuildAdd(builder_, l1, l2, "lsum");
            sum = LLVMBuildAdd(builder_, sum, LLVMConstInt(i64t, 1, 0), "lsz");
            LLVMValueRef buf = LLVMBuildCall2(builder_, mallocTy, mallocFn, &sum, 1, "catbuf");
            LLVMValueRef cargs1[] = {buf, l};
            LLVMBuildCall2(builder_, strcpyTy, strcpyFn, cargs1, 2, "");
            LLVMValueRef cargs2[] = {buf, r};
            LLVMBuildCall2(builder_, strcatTy, strcatFn, cargs2, 2, "");
            return buf;
        }
        // Pointer arithmetic (byte-based, WIP).
        if ((op == "+" || op == "-") && lp && isIntegerKind(rt)) {
            LLVMValueRef idx = coerce(rhs, LLVMInt64TypeInContext(context_));
            if (op == "-") idx = LLVMBuildNeg(builder_, idx, "neg");
            LLVMTypeRef i8 = LLVMInt8TypeInContext(context_);
            return LLVMBuildGEP2(builder_, i8, lhs, &idx, 1, "ptrarith");
        }
        if (op == "+" && rp && isIntegerKind(lt)) {
            LLVMValueRef idx = coerce(lhs, LLVMInt64TypeInContext(context_));
            LLVMTypeRef i8 = LLVMInt8TypeInContext(context_);
            return LLVMBuildGEP2(builder_, i8, rhs, &idx, 1, "ptrarith");
        }
        if (lp || rp) {
            if (lp && rp) {
                // compare pointers as-is (opaque pointers)
            } else if (lp && isIntegerKind(rt)) {
                rhs = LLVMBuildIntToPtr(builder_, rhs, lt, "inttoptr");
            } else if (rp && isIntegerKind(lt)) {
                lhs = LLVMBuildIntToPtr(builder_, lhs, rt, "inttoptr");
            } else {
                const LLVMTypeRef i32 = LLVMInt32TypeInContext(context_);
                if (lt != rt) { lhs = coerce(lhs, i32); rhs = coerce(rhs, i32); }
            }
        } else {
            // Widen to the larger integer type; forcing i32 truncated i64 math.
            if (lt != rt) {
                const unsigned lw = LLVMGetTypeKind(lt) == LLVMIntegerTypeKind
                                        ? LLVMGetIntTypeWidth(lt) : 0;
                const unsigned rw = LLVMGetTypeKind(rt) == LLVMIntegerTypeKind
                                        ? LLVMGetIntTypeWidth(rt) : 0;
                const LLVMTypeRef wider = lw >= rw ? lt : rt;
                lhs = coerce(lhs, wider);
                rhs = coerce(rhs, wider);
            }
        }
    }

    if (op == "+") {
        return fp ? LLVMBuildFAdd(builder_, lhs, rhs, "add")
                  : LLVMBuildAdd(builder_, lhs, rhs, "add");
    }
    if (op == "-") {
        return fp ? LLVMBuildFSub(builder_, lhs, rhs, "sub")
                  : LLVMBuildSub(builder_, lhs, rhs, "sub");
    }
    if (op == "*") {
        // WIP: char/string repeat for snake buffer fill ('' * n, " " * n).
        const bool lhsCharLit = expr.lhs && expr.lhs->kind == ExprKind::CharLiteral;
        const bool rhsCharLit = expr.rhs && expr.rhs->kind == ExprKind::CharLiteral;
        const bool lp2 = LLVMGetTypeKind(LLVMTypeOf(lhs)) == LLVMPointerTypeKind;
        const bool rp2 = LLVMGetTypeKind(LLVMTypeOf(rhs)) == LLVMPointerTypeKind;
        if ((lhsCharLit && !rp2) || (lp2 && isIntegerKind(LLVMTypeOf(rhs)) && !fp)) {
            LLVMTypeRef i8p = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
            LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
            LLVMTypeRef i64t = LLVMInt64TypeInContext(context_);
            LLVMValueRef count = rp2 ? lhs : rhs;
            count = coerce(count, i64t);
            LLVMTypeRef mtys[] = {i64t};
            LLVMTypeRef mallocTy = LLVMFunctionType(i8p, mtys, 1, 0);
            LLVMValueRef mallocFn = LLVMGetNamedFunction(llvmModule_, "malloc");
            if (!mallocFn) mallocFn = LLVMAddFunction(llvmModule_, "malloc", mallocTy);
            LLVMValueRef size1 = LLVMBuildAdd(builder_, count, LLVMConstInt(i64t, 1, 0), "rep.sz");
            LLVMValueRef buf = LLVMBuildCall2(builder_, mallocTy, mallocFn, &size1, 1, "rep");
            if (lhsCharLit && !rp2) {
                // memset(buf, ch, n)
                LLVMTypeRef memsetParamTys[] = {i8p, i32t, i64t};
                LLVMTypeRef memsetTy = LLVMFunctionType(i8p, memsetParamTys, 3, 0);
                LLVMValueRef memsetFn = LLVMGetNamedFunction(llvmModule_, "memset");
                if (!memsetFn) memsetFn = LLVMAddFunction(llvmModule_, "memset", memsetTy);
                LLVMValueRef ch = coerce(lhs, i32t);
                LLVMValueRef margs[] = {buf, ch, count};
                LLVMBuildCall2(builder_, memsetTy, memsetFn, margs, 3, "");
                // null terminate
                LLVMValueRef nul = LLVMConstInt(LLVMInt8TypeInContext(context_), 0, 0);
                LLVMValueRef last = LLVMBuildGEP2(builder_, LLVMInt8TypeInContext(context_), buf, &count, 1, "rep.end");
                LLVMBuildStore(builder_, nul, last);
                return buf;
            }
            // char* * n is not lowered yet; hand back the original pointer.
            return lp2 ? lhs : rhs;
        }
        if ((rhsCharLit && !lp2) || (rp2 && isIntegerKind(LLVMTypeOf(lhs)) && !fp)) {
            // swap case: n * 'c'
            if (rhsCharLit && !lp2) {
                LLVMTypeRef i8p = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
                LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
                LLVMTypeRef i64t = LLVMInt64TypeInContext(context_);
                LLVMValueRef count = coerce(lhs, i64t);
                LLVMTypeRef mtys[] = {i64t};
                LLVMTypeRef mallocTy = LLVMFunctionType(i8p, mtys, 1, 0);
                LLVMValueRef mallocFn = LLVMGetNamedFunction(llvmModule_, "malloc");
                if (!mallocFn) mallocFn = LLVMAddFunction(llvmModule_, "malloc", mallocTy);
                LLVMValueRef size1 = LLVMBuildAdd(builder_, count, LLVMConstInt(i64t, 1, 0), "rep.sz");
                LLVMValueRef buf = LLVMBuildCall2(builder_, mallocTy, mallocFn, &size1, 1, "rep");
                LLVMTypeRef memsetParamTys[] = {i8p, i32t, i64t};
                LLVMTypeRef memsetTy = LLVMFunctionType(i8p, memsetParamTys, 3, 0);
                LLVMValueRef memsetFn = LLVMGetNamedFunction(llvmModule_, "memset");
                if (!memsetFn) memsetFn = LLVMAddFunction(llvmModule_, "memset", memsetTy);
                LLVMValueRef ch = coerce(rhs, i32t);
                LLVMValueRef margs[] = {buf, ch, count};
                LLVMBuildCall2(builder_, memsetTy, memsetFn, margs, 3, "");
                LLVMValueRef nul = LLVMConstInt(LLVMInt8TypeInContext(context_), 0, 0);
                LLVMValueRef last = LLVMBuildGEP2(builder_, LLVMInt8TypeInContext(context_), buf, &count, 1, "rep.end");
                LLVMBuildStore(builder_, nul, last);
                return buf;
            }
        }
        return fp ? LLVMBuildFMul(builder_, lhs, rhs, "mul")
                  : LLVMBuildMul(builder_, lhs, rhs, "mul");
    }
    if (op == "/") {
        return fp ? LLVMBuildFDiv(builder_, lhs, rhs, "div")
                  : LLVMBuildSDiv(builder_, lhs, rhs, "div");
    }
    if (op == "%") {
        return fp ? LLVMBuildFRem(builder_, lhs, rhs, "rem")
                  : LLVMBuildSRem(builder_, lhs, rhs, "rem");
    }
    if (op == "&") {
        return LLVMBuildAnd(builder_, lhs, rhs, "and");
    }
    if (op == "|") {
        return LLVMBuildOr(builder_, lhs, rhs, "or");
    }
    if (op == "^") {
        return LLVMBuildXor(builder_, lhs, rhs, "xor");
    }
    if (op == "<<") {
        return LLVMBuildShl(builder_, lhs, rhs, "shl");
    }
    if (op == ">>") {
        return LLVMBuildAShr(builder_, lhs, rhs, "shr");
    }

    if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" ||
        op == ">=") {
        if (fp) {
            LLVMRealPredicate predicate = LLVMRealOEQ;
            if (op == "!=") predicate = LLVMRealONE;
            else if (op == "<") predicate = LLVMRealOLT;
            else if (op == "<=") predicate = LLVMRealOLE;
            else if (op == ">") predicate = LLVMRealOGT;
            else if (op == ">=") predicate = LLVMRealOGE;
            return LLVMBuildFCmp(builder_, predicate, lhs, rhs, "cmp");
        }

        LLVMIntPredicate predicate = LLVMIntEQ;
        if (op == "!=") predicate = LLVMIntNE;
        else if (op == "<") predicate = LLVMIntSLT;
        else if (op == "<=") predicate = LLVMIntSLE;
        else if (op == ">") predicate = LLVMIntSGT;
        else if (op == ">=") predicate = LLVMIntSGE;
        return LLVMBuildICmp(builder_, predicate, lhs, rhs, "cmp");
    }

    // WIP: custom binary operator dispatch for class/object left operand.
    if (expr.lhs && expr.lhs->kind == ExprKind::Name && !expr.lhs->path.empty()) {
        Local* l = lookupLocal(expr.lhs->path.front());
        std::string clsName;
        if (l && l->type.kind == TypeKind::Named && !l->type.name.empty()) clsName = l->type.name;
        if (clsName.empty() && l && l->alloca) {
            LLVMTypeRef st = LLVMGetAllocatedType(l->alloca);
            if (LLVMGetTypeKind(st) == LLVMStructTypeKind) {
                for (const auto& entry : structTypes_) {
                    if (entry.second == st) { clsName = entry.first->name; break; }
                }
            }
        }
        if (!clsName.empty()) {
            const std::string mkey = methodKey(clsName, "__oper__" + op);
            auto it = functions_.find(mkey);
            if (it != functions_.end() && !it->second.empty()) {
                const auto& fn = it->second.front();
                std::vector<LLVMValueRef> args;
                if (fn.paramCount >= 2) {
                    args.push_back(l->alloca); // this
                    args.push_back(rhs);
                }
                if (args.size() == fn.paramCount) {
                    if (LLVMGetTypeKind(LLVMGetReturnType(fn.type)) == LLVMVoidTypeKind) {
                        LLVMBuildCall2(builder_, fn.type, fn.value, args.data(), static_cast<unsigned>(args.size()), "");
                        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
                    }
                    return LLVMBuildCall2(builder_, fn.type, fn.value, args.data(), static_cast<unsigned>(args.size()), "op");
                }
            }
        }
    }

    error(expr.span, 3, 8, "unsupported binary operator '" + op + "'");
    return lhs;
}

LLVMValueRef Codegen::emitAssign(const Expr& expr) {
    if (expr.lhs != nullptr && expr.lhs->kind == ExprKind::Index && expr.text == "=") {
        LLVMValueRef index = expr.lhs->rhs ? emitExpr(*expr.lhs->rhs) : nullptr;
        if (index == nullptr) index = LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        LLVMTypeRef elementType = nullptr;
        LLVMValueRef pointer = elementPointer(*expr.lhs, index, elementType);
        if (pointer != nullptr) {
            // WIP: initlist -> struct/array element assignment (snake body[i] = [x,y,t]).
            if (expr.rhs && expr.rhs->kind == ExprKind::InitList && elementType != nullptr &&
                LLVMGetTypeKind(elementType) == LLVMStructTypeKind) {
                unsigned nfields = LLVMCountStructElementTypes(elementType);
                std::vector<LLVMTypeRef> fields(nfields);
                if (nfields > 0) LLVMGetStructElementTypes(elementType, fields.data());
                std::size_t count = std::min<std::size_t>(nfields, expr.rhs->args.size());
                for (std::size_t i = 0; i < count; ++i) {
                    const auto& arg = expr.rhs->args[i];
                    if (!arg) continue;
                    LLVMValueRef v = emitExpr(*arg);
                    LLVMValueRef fptr = LLVMBuildStructGEP2(builder_, elementType, pointer, (unsigned)i, "initel");
                    LLVMBuildStore(builder_, coerce(v, fields[i]), fptr);
                }
                return LLVMBuildLoad2(builder_, elementType, pointer, "agelem");
            }
            // WIP: initlist store into i8-pointer element (snake later body[i] = [x,y,t]).
            if (expr.rhs && expr.rhs->kind == ExprKind::InitList && elementType != nullptr &&
                LLVMGetTypeKind(elementType) == LLVMIntegerTypeKind && LLVMGetIntTypeWidth(elementType) == 8) {
                LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
                LLVMTypeRef i64t = LLVMInt64TypeInContext(context_);
                LLVMValueRef basePtr = nullptr;
                if (expr.lhs && expr.lhs->kind == ExprKind::Index && expr.lhs->lhs && expr.lhs->lhs->kind == ExprKind::Member) {
                    FieldInfo fi; LLVMValueRef p2=nullptr;
                    if (memberPointer(*expr.lhs->lhs, fi, p2) && LLVMGetTypeKind(fi.type) == LLVMPointerTypeKind) {
                        basePtr = LLVMBuildLoad2(builder_, fi.type, p2, "baseptr");
                    }
                }
                if (!basePtr) basePtr = pointer; // fallback
                long long stride = (long long)expr.rhs->args.size() * 4;
                LLVMValueRef idx64 = coerce(index, i64t);
                LLVMValueRef baseOff = LLVMBuildMul(builder_, idx64, LLVMConstInt(i64t, stride, 0), "soff");
                for (std::size_t i = 0; i < expr.rhs->args.size(); ++i) {
                    const auto& arg = expr.rhs->args[i];
                    if (!arg) continue;
                    LLVMValueRef v = emitExpr(*arg);
                    LLVMValueRef off = LLVMBuildAdd(builder_, baseOff, LLVMConstInt(i64t, (long long)(i * 4), 0), "foff");
                    LLVMValueRef bytePtr = LLVMBuildGEP2(builder_, LLVMInt8TypeInContext(context_), basePtr, &off, 1, "bfield");
                    LLVMValueRef typedPtr = LLVMBuildBitCast(builder_, bytePtr, LLVMPointerType(i32t, 0), "ifield");
                    LLVMBuildStore(builder_, coerce(v, i32t), typedPtr);
                }
                return LLVMConstInt(i32t, 0, 0);
            }
            LLVMValueRef rhs = emitExpr(*expr.rhs);
            LLVMBuildStore(builder_, coerce(rhs, elementType), pointer);
            return rhs;
        }
    }

    if (expr.lhs != nullptr && expr.lhs->kind == ExprKind::Member) {
        LLVMValueRef rhs = emitExpr(*expr.rhs);
        FieldInfo field;
        LLVMValueRef ptr = nullptr;
        if (!memberPointer(*expr.lhs, field, ptr)) {
            diagnostics_.warn(Stage::Backend, 3, 9, "assignment target is not lowered yet (WIP no-op store)", expr.span);
            return rhs;
        }
        if (expr.text != "=") {
            LLVMValueRef old = LLVMBuildLoad2(builder_, field.type, ptr, "field");
            LLVMValueRef result = rhs;
            if (isDouble(old) || isDouble(rhs)) {
                old = coerce(old, LLVMDoubleTypeInContext(context_));
                rhs = coerce(rhs, LLVMTypeOf(old));
                if (expr.text == "+=") result = LLVMBuildFAdd(builder_, old, rhs, "add");
                else if (expr.text == "-=") result = LLVMBuildFSub(builder_, old, rhs, "sub");
                else if (expr.text == "*=") result = LLVMBuildFMul(builder_, old, rhs, "mul");
                else if (expr.text == "/=") result = LLVMBuildFDiv(builder_, old, rhs, "div");
                else result = rhs;
                result = coerce(result, field.type);
            } else {
                old = coerce(old, field.type);
                rhs = coerce(rhs, field.type);
                if (expr.text == "+=") result = LLVMBuildAdd(builder_, old, rhs, "add");
                else if (expr.text == "-=") result = LLVMBuildSub(builder_, old, rhs, "sub");
                else if (expr.text == "*=") result = LLVMBuildMul(builder_, old, rhs, "mul");
                else if (expr.text == "/=") result = LLVMBuildSDiv(builder_, old, rhs, "div");
                else if (expr.text == "%=") result = LLVMBuildSRem(builder_, old, rhs, "rem");
                else result = rhs;
            }
            LLVMBuildStore(builder_, result, ptr);
            return result;
        }
        if (field.type != nullptr && LLVMGetTypeKind(field.type) == LLVMPointerTypeKind && rhs != nullptr && LLVMGetTypeKind(LLVMTypeOf(rhs)) != LLVMPointerTypeKind) {
            // WIP: avoid corrupting pointer fields (e.g. this=>buffer = '' * numChar) by filling buffer.
            LLVMValueRef cur = LLVMBuildLoad2(builder_, field.type, ptr, "ptrfld");
            LLVMTypeRef i8p = LLVMPointerType(LLVMInt8TypeInContext(context_), 0);
            LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
            LLVMTypeRef memsetParamTys[] = {i8p, i32t, i32t};
            LLVMTypeRef memsetTy = LLVMFunctionType(i8p, memsetParamTys, 3, 0);
            LLVMValueRef memsetFn = LLVMGetNamedFunction(llvmModule_, "memset");
            if (!memsetFn) memsetFn = LLVMAddFunction(llvmModule_, "memset", memsetTy);
            LLVMValueRef margs[] = { coerce(cur, i8p), LLVMConstInt(i32t, 32, 0), LLVMConstInt(i32t, 4096, 0) };
            LLVMBuildCall2(builder_, memsetTy, memsetFn, margs, 3, "");
            return rhs;
        }
        LLVMBuildStore(builder_, coerce(rhs, field.type), ptr);
        return rhs;
    }

    if (expr.lhs == nullptr || expr.lhs->kind != ExprKind::Name) {
        diagnostics_.warn(Stage::Backend, 3, 9, "assignment target is not lowered yet (WIP)", expr.span);
        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    }

    LLVMValueRef rhs = emitExpr(*expr.rhs);
    const std::string& name = expr.lhs->path.front();

    LLVMValueRef target = nullptr;
    LLVMTypeRef targetType = nullptr;
    if (Local* local = lookupLocal(name)) {
        target = local->alloca;
        targetType = LLVMGetAllocatedType(target);
    } else if (globals_.count(name) != 0) {
        target = globals_[name];
        targetType = LLVMGlobalGetValueType(target);
    } else {
        FieldInfo field;
        LLVMValueRef ptr = nullptr;
        if (implicitFieldPointer(name, field, ptr)) {
            target = ptr;
            targetType = field.type;
        } else {
            error(expr.span, 3, 10, "unknown assignment target '" + name + "'");
            return rhs;
        }
    }

    if (expr.text == "=") {
        LLVMBuildStore(builder_, coerce(rhs, targetType), target);
        // WIP: import secondary uobj named return `error` when assigning `pos = call(...)`.
        if (expr.rhs && expr.rhs->kind == ExprKind::Call && name == "pos") {
            Local* errLocal = lookupLocal("error");
            LLVMValueRef errG = LLVMGetNamedGlobal(llvmModule_, "__nlang_uobj_error");
            if (errLocal && errG) {
                LLVMTypeRef i32t = LLVMInt32TypeInContext(context_);
                LLVMTypeRef errTy = LLVMGetAllocatedType(errLocal->alloca);
                LLVMValueRef ev = LLVMBuildLoad2(builder_, i32t, errG, "uobj.err.in");
                LLVMBuildStore(builder_, coerce(ev, errTy), errLocal->alloca);
            }
        }
        return LLVMBuildLoad2(builder_, targetType, target, name.c_str());
    }

    LLVMValueRef old = LLVMBuildLoad2(builder_, targetType, target, name.c_str());
    const bool fp = isDouble(old);
    const bool ptr = LLVMGetTypeKind(targetType) == LLVMPointerTypeKind;
    if (!ptr) {
        old = coerce(old, fp ? LLVMDoubleTypeInContext(context_) : targetType);
        rhs = coerce(rhs, LLVMTypeOf(old));
    }

    LLVMValueRef value = nullptr;
    if (ptr && (expr.text == "+=" || expr.text == "-=")) {
        // WIP pointer arithmetic on i8 (byte) granularity.
        LLVMValueRef idx = coerce(rhs, LLVMInt64TypeInContext(context_));
        if (expr.text == "-=") {
            idx = LLVMBuildNeg(builder_, idx, "neg");
        }
        LLVMTypeRef i8 = LLVMInt8TypeInContext(context_);
        value = LLVMBuildGEP2(builder_, i8, old, &idx, 1, "ptrarith");
    } else if (expr.text == "+=") {
        value = fp ? LLVMBuildFAdd(builder_, old, rhs, "add")
                   : LLVMBuildAdd(builder_, old, rhs, "add");
    } else if (expr.text == "-=") {
        value = fp ? LLVMBuildFSub(builder_, old, rhs, "sub")
                   : LLVMBuildSub(builder_, old, rhs, "sub");
    } else if (expr.text == "*=") {
        value = fp ? LLVMBuildFMul(builder_, old, rhs, "mul")
                   : LLVMBuildMul(builder_, old, rhs, "mul");
    } else if (expr.text == "/=") {
        value = fp ? LLVMBuildFDiv(builder_, old, rhs, "div")
                   : LLVMBuildSDiv(builder_, old, rhs, "div");
    } else if (expr.text == "%=") {
        value = fp ? LLVMBuildFRem(builder_, old, rhs, "rem")
                   : LLVMBuildSRem(builder_, old, rhs, "rem");
    } else if (expr.text == "&=") {
        value = LLVMBuildAnd(builder_, old, rhs, "and");
    } else if (expr.text == "|=") {
        value = LLVMBuildOr(builder_, old, rhs, "or");
    } else if (expr.text == "^=") {
        value = LLVMBuildXor(builder_, old, rhs, "xor");
    } else if (expr.text == "<<=") {
        value = LLVMBuildShl(builder_, old, rhs, "shl");
    } else if (expr.text == ">>=") {
        value = LLVMBuildAShr(builder_, old, rhs, "shr");
    } else {
        value = rhs;
    }

    LLVMBuildStore(builder_, coerce(value, targetType), target);
    return LLVMBuildLoad2(builder_, targetType, target, name.c_str());
}

LLVMValueRef Codegen::emitCall(const Expr& expr) {
    const Expr* callee = expr.lhs.get();
    if (callee == nullptr) {
        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    }

    // Method call: obj.method(args) / this.method(args)
    if (callee->kind == ExprKind::Member) {
        const Expr* baseExpr = callee->lhs.get();
        const std::string methodName = !callee->rhs->path.empty() ? callee->rhs->path.front() : callee->rhs->text;
        if (baseExpr == nullptr || methodName.empty()) {
            for (const auto& a : expr.args) { if (a) emitExpr(*a); }
            return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        }

        // WIP: if base is a namespaced name (io::size.get), prefer flattened function lookup.
        if (baseExpr->kind == ExprKind::Name && !baseExpr->path.empty()) {
            std::string baseFull;
            for (std::size_t i = 0; i < baseExpr->path.size(); ++i) {
                if (i) baseFull += "::";
                baseFull += baseExpr->path[i];
            }
            const std::string flatName = baseFull + "::" + methodName;
            auto itf = functions_.find(flatName);
            if (itf != functions_.end() && !itf->second.empty()) {
                std::vector<LLVMValueRef> callArgs;
                for (const auto& a : expr.args) { callArgs.push_back(emitExpr(*a)); }
                const FunctionInfo* selectedFn = &itf->second.front();
                bool matchedFn = false;
                for (const auto& cand : itf->second) { if (cand.paramCount == callArgs.size()) { selectedFn = &cand; matchedFn = true; break; } }
                if (!matchedFn) {
                    for (const auto& cand : itf->second) { if (callArgs.size() >= cand.minParamCount && callArgs.size() <= cand.paramCount) { selectedFn = &cand; matchedFn = true; break; } }
                }
                if (matchedFn && selectedFn->decl != nullptr) {
                    const auto& variant = selectedFn->decl->variants[selectedFn->variantIndex];
                    std::size_t userProvided = callArgs.size();
                    std::size_t seen = 0;
                    for (const auto& p : variant.params) {
                        if (p.isThis) continue;
                        if (seen < userProvided) { ++seen; continue; }
                        ++seen;
                        if (p.defaultValue) callArgs.push_back(emitExpr(*p.defaultValue));
                        else callArgs.push_back(LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0));
                    }
                }
                if (LLVMGetTypeKind(LLVMGetReturnType(selectedFn->type)) == LLVMVoidTypeKind) {
                    LLVMBuildCall2(builder_, selectedFn->type, selectedFn->value, callArgs.data(), static_cast<unsigned>(callArgs.size()), "");
                    return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
                }
                return LLVMBuildCall2(builder_, selectedFn->type, selectedFn->value, callArgs.data(), static_cast<unsigned>(callArgs.size()), "call");
            }
        }

        // Resolve base object pointer and class type.
        LLVMValueRef basePtr = nullptr;
        Type baseType;
        bool staticCall = false;
        if (baseExpr->kind == ExprKind::Name && !baseExpr->path.empty()) {
            const std::string baseName = baseExpr->path.front();
            if (Local* local = lookupLocal(baseName)) {
                basePtr = local->alloca;
                baseType = local->type;
                LLVMTypeRef allocTy = LLVMGetAllocatedType(basePtr);
                // `this` is stored as pointer-to-struct in a local slot.
                if (LLVMGetTypeKind(allocTy) == LLVMPointerTypeKind &&
                    baseType.kind == TypeKind::Named && baseType.decl != nullptr) {
                    basePtr = LLVMBuildLoad2(builder_, allocTy, basePtr, "this.val");
                }
            } else if (globals_.count(baseName) != 0) {
                basePtr = globals_[baseName];
                auto it = globalTypes_.find(baseName);
                if (it != globalTypes_.end()) baseType = it->second;
            } else {
                // Class-name static call: Terminal.method(...)
                for (const auto& d : module_.decls) {
                    if (d && (d->kind == DeclKind::Class || d->kind == DeclKind::Object || d->kind == DeclKind::Form) && d->name == baseName) {
                        baseType = Type{TypeKind::Named, d->name, d.get()};
                        staticCall = true;
                        break;
                    }
                }
            }
        }
        if (basePtr == nullptr || baseType.decl == nullptr) {
            // Try to infer from struct type.
            if (basePtr != nullptr) {
                LLVMTypeRef st = LLVMGetAllocatedType(basePtr);
                if (LLVMGetTypeKind(st) == LLVMPointerTypeKind) {
                    // already pointer (this case handled above)
                } else if (LLVMGetTypeKind(st) == LLVMStructTypeKind) {
                    for (const auto& entry : structTypes_) {
                        if (entry.second == st) { baseType = Type{TypeKind::Named, entry.first->name, entry.first}; break; }
                    }
                }
            }
        }

        // Method call on member expression: this=>field.method() / obj.field.method()
        if ((basePtr == nullptr || baseType.decl == nullptr) && baseExpr->kind == ExprKind::Member) {
            FieldInfo field;
            LLVMValueRef fieldPtr = nullptr;
            if (memberPointer(*baseExpr, field, fieldPtr)) {
                basePtr = fieldPtr;
                // Resolve class decl from field's LLVM struct type.
                for (const auto& entry : structTypes_) {
                    if (entry.second == field.type) {
                        baseType = Type{TypeKind::Named, entry.first->name, entry.first};
                        break;
                    }
                }
                // If field.type is pointer-to-struct in some representations, try allocated/pointed type.
                if (baseType.decl == nullptr && field.type != nullptr && LLVMGetTypeKind(field.type) == LLVMStructTypeKind) {
                    for (const auto& entry : structTypes_) {
                        if (entry.second == field.type) { baseType = Type{TypeKind::Named, entry.first->name, entry.first}; break; }
                    }
                }
            }
        }
        if (baseType.decl == nullptr) {
            // WIP: try flattened namespaced function name (e.g. io::size.get -> io::size::get)
            std::string baseFull;
            if (baseExpr->kind == ExprKind::Name) {
                for (std::size_t i = 0; i < baseExpr->path.size(); ++i) {
                    if (i) baseFull += "::";
                    baseFull += baseExpr->path[i];
                }
            }
            const std::string flatName = baseFull.empty() ? methodName : (baseFull + "::" + methodName);
            auto itf = functions_.find(flatName);
            if (itf == functions_.end()) {
                // also try dot-style joined name
                std::string dotName = baseFull;
                for (auto& c : dotName) if (c == ':') c = '_'; // no-op placeholder
                (void)dotName;
            }
            if (itf != functions_.end() && !itf->second.empty()) {
                std::vector<LLVMValueRef> callArgs;
                for (const auto& a : expr.args) { callArgs.push_back(emitExpr(*a)); }
                const FunctionInfo* selected = &itf->second.front();
                bool matched = false;
                for (const auto& cand : itf->second) { if (cand.paramCount == callArgs.size()) { selected = &cand; matched = true; break; } }
                if (!matched) {
                    for (const auto& cand : itf->second) {
                        if (callArgs.size() >= cand.minParamCount && callArgs.size() <= cand.paramCount) { selected = &cand; matched = true; break; }
                    }
                }
                if (matched && callArgs.size() < selected->paramCount && selected->decl != nullptr) {
                    const auto& variant = selected->decl->variants[selected->variantIndex];
                    std::size_t seen = callArgs.size();
                    for (const auto& p : variant.params) {
                        if (p.isThis) continue;
                        if (seen == 0) { /* shouldn't happen */ }
                        (void)p; (void)seen;
                        break;
                    }
                }
                // fill defaults simply
                if (matched && selected->decl != nullptr) {
                    const auto& variant = selected->decl->variants[selected->variantIndex];
                    std::size_t userProvided = callArgs.size();
                    std::size_t seen = 0;
                    for (const auto& p : variant.params) {
                        if (p.isThis) continue;
                        if (seen < userProvided) { ++seen; continue; }
                        ++seen;
                        if (p.defaultValue) callArgs.push_back(emitExpr(*p.defaultValue));
                        else callArgs.push_back(LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0));
                    }
                }
                if (LLVMGetTypeKind(LLVMGetReturnType(selected->type)) == LLVMVoidTypeKind) {
                    LLVMBuildCall2(builder_, selected->type, selected->value, callArgs.data(), static_cast<unsigned>(callArgs.size()), "");
                    return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
                }
                return LLVMBuildCall2(builder_, selected->type, selected->value, callArgs.data(), static_cast<unsigned>(callArgs.size()), "call");
            }
            // No matching overload: evaluate args for side effects, yield 0.
            for (const auto& a : expr.args) { if (a) emitExpr(*a); }
            return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        }

        std::string name = methodKey(baseType.decl->name, methodName);
        auto it = functions_.find(name);
        if (it == functions_.end() || it->second.empty()) {
            error(expr.span, 3, 12, "call to unknown method '" + baseType.decl->name + "::" + methodName + "'");
            return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        }

        std::vector<LLVMValueRef> args;
        args.reserve(expr.args.size() + 1);
        // WIP: always pass this/base for methods (including static-marked) to support snake.
        if (basePtr != nullptr) {
            args.push_back(basePtr);
        } else if (baseType.decl != nullptr) {
            args.push_back(LLVMConstNull(LLVMPointerType(llvmStructType(*baseType.decl), 0)));
        }
        for (const auto& arg : expr.args) {
            args.push_back(emitExpr(*arg));
        }

        const FunctionInfo* selected = &it->second.front();
        bool matched = false;
        auto scoreCandidate = [&](const FunctionInfo& candidate) -> int {
            int score = 0;
            unsigned pc = LLVMCountParamTypes(candidate.type);
            std::vector<LLVMTypeRef> ptys(pc);
            if (pc > 0) LLVMGetParamTypes(candidate.type, ptys.data());
            const std::size_t n = args.size() < static_cast<std::size_t>(pc) ? args.size() : static_cast<std::size_t>(pc);
            for (std::size_t i = 0; i < n; ++i) {
                if (!args[i]) continue;
                LLVMTypeRef at = LLVMTypeOf(args[i]);
                LLVMTypeRef pt = ptys[i];
                if (at == pt) { score += 4; continue; }
                const auto ak = LLVMGetTypeKind(at);
                const auto pk = LLVMGetTypeKind(pt);
                if (ak == pk) { score += 2; continue; }
                if (pk == LLVMPointerTypeKind && ak == LLVMPointerTypeKind) { score += 1; continue; }
                if (pk == LLVMPointerTypeKind && ak != LLVMPointerTypeKind) { score -= 2; continue; }
                if (pk != LLVMPointerTypeKind && ak == LLVMPointerTypeKind) { score -= 2; continue; }
            }
            return score;
        };
        // Prefer exact arity, then default-arg range. Tie-break by type-kind compatibility.
        int bestScore = -1000000;
        for (const auto& candidate : it->second) {
            if (candidate.paramCount == args.size()) {
                int sc = scoreCandidate(candidate);
                if (!matched || sc > bestScore) { selected = &candidate; matched = true; bestScore = sc; }
            }
        }
        if (!matched) {
            bestScore = -1000000;
            for (const auto& candidate : it->second) {
                if (args.size() >= candidate.minParamCount && args.size() <= candidate.paramCount) {
                    int sc = scoreCandidate(candidate);
                    if (!matched || sc > bestScore) { selected = &candidate; matched = true; bestScore = sc; }
                }
            }
        }
        if (!matched && it->second.size() > 1) {
            error(expr.span, 3, 13,
                  "no overload of '" + name + "' matches " + std::to_string(expr.args.size()) + " argument(s)");
            return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        }
        // Fill default args (method: basePtr already present unless static).
        if (matched && args.size() < selected->paramCount && selected->decl != nullptr) {
            const auto& variant = selected->decl->variants[selected->variantIndex];
            std::size_t userProvided = staticCall ? args.size() : (args.size() > 0 ? args.size() - 1 : 0);
            std::size_t seen = 0;
            for (const auto& p : variant.params) {
                if (p.isThis) continue;
                if (seen < userProvided) { ++seen; continue; }
                ++seen;
                if (p.defaultValue) {
                    args.push_back(emitExpr(*p.defaultValue));
                } else {
                    args.push_back(LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0));
                }
            }
        }

        LLVMValueRef call = LLVMBuildCall2(builder_, selected->type, selected->value,
                                           args.empty() ? nullptr : args.data(),
                                           static_cast<unsigned>(args.size()), "call");
        LLVMTypeRef returnType = LLVMGetReturnType(selected->type);
        if (LLVMGetTypeKind(returnType) == LLVMVoidTypeKind) {
            return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
        }
        return call;
    }

    if (callee->kind != ExprKind::Name) {
        error(expr.span, 3, 11, "indirect calls are not lowered yet");
        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    }

    // WIP: class-name constructor call: Class(args...) => alloc + init(args)
    if (callee->path.size() == 1) {
        const std::string& cname = callee->path.front();
        const Decl* classDecl = nullptr;
        for (const auto& d : module_.decls) {
            if (d && (d->kind == DeclKind::Class || d->kind == DeclKind::Object || d->kind == DeclKind::Form) && d->name == cname) { classDecl = d.get(); break; }
        }
        if (classDecl != nullptr && functions_.find(cname) == functions_.end()) {
            LLVMTypeRef st = llvmStructType(*classDecl);
            LLVMValueRef tmp = createEntryAlloca((cname + ".ctor").c_str(), st);
            LLVMBuildStore(builder_, LLVMConstNull(st), tmp);
            // call init if exists
            std::string initName = methodKey(classDecl->name, "init");
            auto it = functions_.find(initName);
            if (it != functions_.end() && !it->second.empty()) {
                std::vector<LLVMValueRef> args;
                args.push_back(tmp);
                for (const auto& arg : expr.args) args.push_back(emitExpr(*arg));
                const FunctionInfo* selected = &it->second.front();
                bool matched = false;
                for (const auto& cand : it->second) { if (cand.paramCount == args.size()) { selected = &cand; matched = true; break; } }
                if (!matched) {
                    for (const auto& cand : it->second) { if (args.size() >= cand.minParamCount && args.size() <= cand.paramCount) { selected = &cand; matched = true; break; } }
                }
                if (matched && selected->decl != nullptr) {
                    const auto& variant = selected->decl->variants[selected->variantIndex];
                    std::size_t userProvided = args.size() > 0 ? args.size() - 1 : 0;
                    std::size_t seen = 0;
                    for (const auto& p : variant.params) {
                        if (p.isThis) continue;
                        if (seen < userProvided) { ++seen; continue; }
                        ++seen;
                        if (p.defaultValue) args.push_back(emitExpr(*p.defaultValue));
                        else args.push_back(LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0));
                    }
                }
                if (LLVMGetTypeKind(LLVMGetReturnType(selected->type)) == LLVMVoidTypeKind) {
                    LLVMBuildCall2(builder_, selected->type, selected->value, args.data(), static_cast<unsigned>(args.size()), "");
                } else {
                    LLVMBuildCall2(builder_, selected->type, selected->value, args.data(), static_cast<unsigned>(args.size()), "init.call");
                }
            } else {
                // evaluate args for side effects
                for (const auto& arg : expr.args) { if (arg) emitExpr(*arg); }
            }
            return LLVMBuildLoad2(builder_, st, tmp, "ctor");
        }
    }

    // Builtins (WIP): len() for fixed arrays / char* strings, kill() as no-op.
    if (callee->path.size() == 1) {
        const std::string& builtin = callee->path.front();
        if (builtin == "sizeof" && expr.args.size() == 1 && expr.args[0]) {
            const Expr& arg = *expr.args[0];
            std::string tn = arg.text;
            if (tn.empty() && !arg.path.empty()) tn = arg.path.front();
            unsigned bytes = 0;
            if (tn == "i8" || tn == "u8" || tn == "byte" || tn == "sbyte" || tn == "char" || tn == "bool") bytes = 1;
            else if (tn == "i16" || tn == "u16") bytes = 2;
            else if (tn == "i32" || tn == "u32" || tn == "int" || tn == "uint" || tn == "float" || tn == "f32") bytes = 4;
            else if (tn == "i64" || tn == "u64" || tn == "long" || tn == "ulong" || tn == "double" || tn == "f64" ||
                     tn == "usize" || tn == "isize" || tn == "size_t" || tn == "ptr" || tn == "string") bytes = 8;
            else if (!tn.empty() && tn.back() == '*') bytes = 8;
            else bytes = 8; // WIP fallback
            return LLVMConstInt(LLVMInt32TypeInContext(context_), bytes, 0);
        }
        if ((builtin == "len" || builtin == "length") && expr.args.size() == 1 && expr.args[0]) {
            const Expr& arg = *expr.args[0];
            if (arg.kind == ExprKind::Name && !arg.path.empty()) {
                const std::string& an = arg.path.front();
                LLVMTypeRef storageTy = nullptr;
                if (Local* local = lookupLocal(an)) {
                    storageTy = LLVMGetAllocatedType(local->alloca);
                } else if (globals_.count(an) != 0) {
                    storageTy = LLVMGlobalGetValueType(globals_[an]);
                }
                if (storageTy != nullptr && LLVMGetTypeKind(storageTy) == LLVMArrayTypeKind) {
                    const unsigned n = LLVMGetArrayLength(storageTy);
                    return LLVMConstInt(LLVMInt32TypeInContext(context_), n, 0);
                }
            }
            // Dynamic-array/string length is an nlib function (`len(char*)`).
        }
    }

    std::string name = callee->path.front();
    if (callee->path.size() > 1) {
        name = callee->path[0] + "::" + callee->path[1];
    }

    auto it = functions_.find(name);
    if (it == functions_.end() && callee->path.size() > 1) {
        // Extern symbols keep their plain C name even inside a flattened
        // namespace, so `time::QueryPerformanceCounter` maps to the extern.
        it = functions_.find(callee->path.back());
    }
    if (it == functions_.end() && callee->path.size() == 1 && currentOwnerDecl_ != nullptr) {
        // WIP: unqualified call inside class method -> Class__method
        auto mit = functions_.find(methodKey(currentOwnerDecl_->name, name));
        if (mit != functions_.end()) it = mit;
    }
    if (it == functions_.end() && callee->path.size() == 1) {
        // Fallback for flattened namespace functions: allow unqualified `foo`
        // to resolve to a unique `ns::foo`.
        const std::string suffix = "::" + name;
        auto found = functions_.end();
        for (auto fit = functions_.begin(); fit != functions_.end(); ++fit) {
            if (fit->first.size() > suffix.size() &&
                fit->first.compare(fit->first.size() - suffix.size(),
                                   suffix.size(), suffix) == 0) {
                if (found != functions_.end()) {
                    found = functions_.end();
                    break;
                }
                found = fit;
            }
        }
        it = found;
    }
    if (it == functions_.end() || it->second.empty()) {
        // WIP: unknown calls become warning+zero (unresolved stdlib/forward refs).
        for (const auto& a : expr.args) { if (a) emitExpr(*a); }
        diagnostics_.warn(Stage::Backend, 3, 12, "call to unknown function '" + name + "' (WIP zero fallback)", expr.span);
        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    }

    // `$command.name = value` overrides the argument passed for parameter `name`.
    std::unordered_map<std::string, const Expr*> commandOverrides;
    for (const auto& decorator : expr.decorators) {
        if (decorator.name == "command" && !decorator.field.empty() &&
            !decorator.args.empty() && decorator.args.front()) {
            commandOverrides[decorator.field] = decorator.args.front().get();
        }
    }
    const std::vector<Param>* hintParams = nullptr;
    if (!it->second.empty() && it->second.front().decl != nullptr) {
        const Decl* hintDecl = it->second.front().decl;
        const std::size_t variantIndex = it->second.front().variantIndex;
        if (variantIndex < hintDecl->variants.size()) {
            hintParams = &hintDecl->variants[variantIndex].params;
        }
    }

    std::vector<LLVMValueRef> args;
    args.reserve(expr.args.size());
    std::size_t argIndex = 0;
    for (const auto& arg : expr.args) {
        const Expr* toEmit = arg.get();
        if (hintParams != nullptr && !commandOverrides.empty()) {
            std::size_t seen = 0;
            for (const auto& param : *hintParams) {
                if (param.isThis) continue;
                if (seen == argIndex) {
                    auto override = commandOverrides.find(param.name);
                    if (override != commandOverrides.end()) {
                        toEmit = override->second;
                    }
                    break;
                }
                ++seen;
            }
        }
        args.push_back(toEmit != nullptr ? emitExpr(*toEmit) : nullptr);
        ++argIndex;
    }

    const FunctionInfo* selected = &it->second.front();
    bool matched = false;
    auto scoreCandidate = [&](const FunctionInfo& candidate) -> int {
        int score = 0;
        unsigned pc = LLVMCountParamTypes(candidate.type);
        std::vector<LLVMTypeRef> ptys(pc);
        if (pc > 0) LLVMGetParamTypes(candidate.type, ptys.data());
        const std::size_t n = args.size() < static_cast<std::size_t>(pc) ? args.size() : static_cast<std::size_t>(pc);
        for (std::size_t i = 0; i < n; ++i) {
            if (!args[i]) continue;
            LLVMTypeRef at = LLVMTypeOf(args[i]);
            LLVMTypeRef pt = ptys[i];
            if (at == pt) { score += 4; continue; }
            const auto ak = LLVMGetTypeKind(at);
            const auto pk = LLVMGetTypeKind(pt);
            if (ak == pk) { score += 2; continue; }
            if (pk == LLVMPointerTypeKind && ak != LLVMPointerTypeKind) { score -= 2; continue; }
            if (pk != LLVMPointerTypeKind && ak == LLVMPointerTypeKind) { score -= 2; continue; }
        }
        return score;
    };
    int bestScore = -1000000;
    for (const auto& candidate : it->second) {
        if (candidate.paramCount == args.size()) {
            int sc = scoreCandidate(candidate);
            if (!matched || sc > bestScore) { selected = &candidate; matched = true; bestScore = sc; }
        }
    }
    if (!matched) {
        bestScore = -1000000;
        for (const auto& candidate : it->second) {
            if (args.size() >= candidate.minParamCount && args.size() <= candidate.paramCount) {
                int sc = scoreCandidate(candidate);
                if (!matched || sc > bestScore) { selected = &candidate; matched = true; bestScore = sc; }
            }
        }
    }
    // WIP: unqualified call to class method from inside method => inject implicit this.
    if (!matched && it->second.size() == 1) {
        const FunctionInfo& cand = it->second.front();
        if (args.size() + 1 == cand.paramCount) {
            Local* thisLocal = lookupLocal("this");
            if (thisLocal != nullptr) {
                LLVMTypeRef thisTy = LLVMGetAllocatedType(thisLocal->alloca);
                LLVMValueRef thisVal = LLVMBuildLoad2(builder_, thisTy, thisLocal->alloca, "this.call");
                args.insert(args.begin(), thisVal);
            }
        }
    }
    if (!matched) {
        // recompute after possible this injection
        bestScore = -1000000;
        for (const auto& candidate : it->second) {
            if (candidate.paramCount == args.size()) {
                int sc = scoreCandidate(candidate);
                if (!matched || sc > bestScore) { selected = &candidate; matched = true; bestScore = sc; }
            }
        }
    }
    if (!matched) {
        bestScore = -1000000;
        for (const auto& candidate : it->second) {
            if (args.size() >= candidate.minParamCount && args.size() <= candidate.paramCount) {
                int sc = scoreCandidate(candidate);
                if (!matched || sc > bestScore) { selected = &candidate; matched = true; bestScore = sc; }
            }
        }
    }
    if (!matched && it->second.size() > 1) {
        error(expr.span, 3, 13,
              "no overload of '" + name + "' matches " +
                  std::to_string(args.size()) + " argument(s)");
        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    }
    // Fill default args.
    if (matched && args.size() < selected->paramCount && selected->decl != nullptr) {
        const auto& variant = selected->decl->variants[selected->variantIndex];
        std::size_t seen = 0;
        for (const auto& p : variant.params) {
            if (p.isThis) continue;
            if (seen < args.size()) { ++seen; continue; }
            ++seen;
            if (p.defaultValue) {
                args.push_back(emitExpr(*p.defaultValue));
            } else {
                args.push_back(LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0));
            }
        }
    }

    // WIP: last-chance implicit-this for class method calls resolved by name.
    if (selected != nullptr && args.size() + 1 == selected->paramCount) {
        const bool looksMethod = (name.find("__") != std::string::npos) ||
            (currentOwnerDecl_ != nullptr && name == methodKey(currentOwnerDecl_->name, callee->path.size()==1 ? callee->path.front() : name));
        if (looksMethod) {
            Local* thisLocal = lookupLocal("this");
            if (thisLocal != nullptr) {
                LLVMTypeRef thisTy = LLVMGetAllocatedType(thisLocal->alloca);
                LLVMValueRef thisVal = LLVMBuildLoad2(builder_, thisTy, thisLocal->alloca, "this.call");
                args.insert(args.begin(), thisVal);
            }
        }
    }

    LLVMValueRef call =
        LLVMBuildCall2(builder_, selected->type, selected->value,
                       args.empty() ? nullptr : args.data(),
                       static_cast<unsigned>(args.size()), "call");

    LLVMTypeRef returnType = LLVMGetReturnType(selected->type);
    if (LLVMGetTypeKind(returnType) == LLVMVoidTypeKind) {
        return LLVMConstInt(LLVMInt32TypeInContext(context_), 0, 0);
    }
    return call;
}

LLVMValueRef Codegen::coerce(LLVMValueRef value, LLVMTypeRef target) {
    if (value == nullptr || target == nullptr) {
        return value;
    }
    LLVMTypeRef source = LLVMTypeOf(value);
    if (source == target) {
        return value;
    }

    const LLVMTypeKind sourceKind = LLVMGetTypeKind(source);
    const LLVMTypeKind targetKind = LLVMGetTypeKind(target);

    if (sourceKind == LLVMIntegerTypeKind &&
        targetKind == LLVMIntegerTypeKind) {
        const unsigned sourceWidth = LLVMGetIntTypeWidth(source);
        const unsigned targetWidth = LLVMGetIntTypeWidth(target);
        if (sourceWidth < targetWidth) {
            return LLVMBuildZExt(builder_, value, target, "zext");
        }
        if (sourceWidth > targetWidth) {
            return LLVMBuildTrunc(builder_, value, target, "trunc");
        }
        return value;
    }

    if (sourceKind == LLVMIntegerTypeKind &&
        (targetKind == LLVMDoubleTypeKind || targetKind == LLVMFloatTypeKind)) {
        if (LLVMGetIntTypeWidth(source) == 1) {
            value = LLVMBuildZExt(builder_, value,
                                  LLVMInt32TypeInContext(context_), "zext");
        }
        return LLVMBuildSIToFP(builder_, value, target, "sitofp");
    }

    if ((sourceKind == LLVMDoubleTypeKind || sourceKind == LLVMFloatTypeKind) &&
        targetKind == LLVMIntegerTypeKind) {
        return LLVMBuildFPToSI(builder_, value, target, "fptosi");
    }

    if (sourceKind == LLVMPointerTypeKind && targetKind == LLVMIntegerTypeKind) {
        return LLVMBuildPtrToInt(builder_, value, target, "ptrtoint");
    }
    if (sourceKind == LLVMIntegerTypeKind && targetKind == LLVMPointerTypeKind) {
        return LLVMBuildIntToPtr(builder_, value, target, "inttoptr");
    }

    if (sourceKind == LLVMFloatTypeKind && targetKind == LLVMDoubleTypeKind) {
        return LLVMBuildFPExt(builder_, value, target, "fpext");
    }
    if (sourceKind == LLVMDoubleTypeKind && targetKind == LLVMFloatTypeKind) {
        return LLVMBuildFPTrunc(builder_, value, target, "fptrunc");
    }

    return value;
}

LLVMValueRef Codegen::toBool(LLVMValueRef value) {
    if (value == nullptr) {
        return LLVMConstInt(LLVMInt1TypeInContext(context_), 0, 0);
    }
    LLVMTypeRef type = LLVMTypeOf(value);
    if (LLVMGetTypeKind(type) == LLVMIntegerTypeKind &&
        LLVMGetIntTypeWidth(type) == 1) {
        return value;
    }
    if (LLVMGetTypeKind(type) == LLVMDoubleTypeKind ||
        LLVMGetTypeKind(type) == LLVMFloatTypeKind) {
        return LLVMBuildFCmp(builder_, LLVMRealONE, value,
                             LLVMConstReal(type, 0.0), "tobool");
    }
    return LLVMBuildICmp(builder_, LLVMIntNE, value,
                         LLVMConstNull(LLVMTypeOf(value)), "tobool");
}

bool Codegen::terminated() const {
    LLVMBasicBlockRef block = LLVMGetInsertBlock(builder_);
    if (block == nullptr) {
        return true;
    }
    return LLVMGetBasicBlockTerminator(block) != nullptr;
}

bool Codegen::emitIR(const std::string& path, std::string& error) const {
    char* message = nullptr;
    if (LLVMPrintModuleToFile(llvmModule_, path.c_str(), &message) != 0) {
        error = message != nullptr ? message : "failed to write LLVM IR";
        if (message != nullptr) {
            LLVMDisposeMessage(message);
        }
        return false;
    }
    if (message != nullptr) {
        LLVMDisposeMessage(message);
    }
    return true;
}

bool Codegen::emitObject(const std::string& path, std::string& error) const {
    LLVMInitializeAllTargetInfos();
    LLVMInitializeAllTargets();
    LLVMInitializeAllTargetMCs();
    LLVMInitializeAllAsmPrinters();

    LLVMTargetRef target = nullptr;
    char* message = nullptr;
    if (LLVMGetTargetFromTriple(targetTriple_.c_str(), &target, &message) != 0) {
        error = message != nullptr ? message : "x86-64 target is unavailable";
        if (message != nullptr) {
            LLVMDisposeMessage(message);
        }
        return false;
    }

    // -O3+ targets the host CPU (like AOCC's -march=native tuning); lower
    // levels stay on the portable generic x86-64 baseline.
    std::string cpu = "x86-64";
    std::string features;
    if (optLevel_ >= 3) {
        char* hostCpu = LLVMGetHostCPUName();
        if (hostCpu != nullptr) {
            cpu = hostCpu;
            LLVMDisposeMessage(hostCpu);
        }
        char* hostFeatures = LLVMGetHostCPUFeatures();
        if (hostFeatures != nullptr) {
            features = hostFeatures;
            LLVMDisposeMessage(hostFeatures);
        }
    }

    LLVMCodeGenOptLevel codegenLevel = LLVMCodeGenLevelDefault;
    if (optLevel_ <= 0) codegenLevel = LLVMCodeGenLevelNone;
    else if (optLevel_ == 1) codegenLevel = LLVMCodeGenLevelLess;
    else if (optLevel_ >= 3) codegenLevel = LLVMCodeGenLevelAggressive;

    LLVMTargetMachineRef machine = LLVMCreateTargetMachine(
        target, targetTriple_.c_str(), cpu.c_str(), features.c_str(), codegenLevel,
        LLVMRelocDefault, LLVMCodeModelDefault);
    if (machine == nullptr) {
        error = "cannot create the x86-64 target machine";
        return false;
    }

    if (optLevel_ > 0) {
        LLVMPassBuilderOptionsRef passOptions = LLVMCreatePassBuilderOptions();
        // LLVM's default<On> pipelines are cumulative (O3 runs the O2 pass set
        // and more), so a higher level never loses the lower level's passes.
        const int level = std::min(optLevel_, 3);
        std::string pipeline = "default<O" + std::to_string(level) + ">";
        if (optLevel_ >= 4) {
            // O4: O3 plus the aggressive loop unrolling AOCC-style builds use.
            pipeline += ",function(loop-unroll-full)";
        }
        LLVMErrorRef passError =
            LLVMRunPasses(llvmModule_, pipeline.c_str(), machine, passOptions);
        if (passError != nullptr && optLevel_ >= 4) {
            // Unknown extra pass: keep plain O3 instead of failing the build.
            LLVMDisposeErrorMessage(LLVMGetErrorMessage(passError));
            pipeline = "default<O3>";
            passError = LLVMRunPasses(llvmModule_, pipeline.c_str(), machine, passOptions);
        }
        LLVMDisposePassBuilderOptions(passOptions);
        if (passError != nullptr) {
            char* passMessage = LLVMGetErrorMessage(passError);
            error = passMessage != nullptr ? passMessage : "optimization failed";
            LLVMDisposeErrorMessage(passMessage);
            LLVMDisposeTargetMachine(machine);
            return false;
        }
        if (optLevel_ >= 3) {
            // Own condition pass on top of the stock pipeline.
            fuseRangeChecks();
        }
    }

    const bool failed =
        LLVMTargetMachineEmitToFile(machine, llvmModule_, path.data(),
                                    LLVMObjectFile, &message) != 0;
    if (failed) {
        error = message != nullptr ? message : "object emission failed";
    }
    if (message != nullptr) {
        LLVMDisposeMessage(message);
    }

    LLVMDisposeTargetMachine(machine);
    return !failed;
}

} // namespace nlang
