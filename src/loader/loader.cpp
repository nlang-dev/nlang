// --==:: N Language. ::==--
// Module: N -> Compiler -> Core -> Loader

#include "nlang/loader/loader.h"

#include "nlang/lexer/lexer.h"
#include "nlang/parser/parser.h"

#include <algorithm>
#include <optional>
#include <fstream>
#include <iterator>
#include <system_error>
#include <unordered_set>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace nlang {

std::filesystem::path utf8Path(const std::string& text) {
#ifdef _WIN32
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()),
                                           nullptr, 0);
    if (length <= 0) {
        return std::filesystem::path(text);
    }
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(),
                        static_cast<int>(text.size()), wide.data(), length);
    return std::filesystem::path(wide);
#else
    return std::filesystem::path(text);
#endif
}
namespace {

std::string literalText(const Expr& expr) {
    std::string text = expr.text;
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
        text = text.substr(1, text.size() - 2);
    }
    return text;
}

void renameExpr(ExprPtr& expr, const std::string& from, const std::string& to) {
    if (!expr) return;
    for (auto& part : expr->path) {
        if (part == from) part = to;
    }
    for (auto& arg : expr->args) renameExpr(arg, from, to);
    renameExpr(expr->lhs, from, to);
    renameExpr(expr->rhs, from, to);
    renameExpr(expr->third, from, to);
    for (auto& stmt : expr->stmts) {
        if (!stmt) continue;
        renameExpr(stmt->expr, from, to);
        for (auto& inner : stmt->body) {
            if (!inner) continue;
            renameExpr(inner->expr, from, to);
        }
    }
}

void renameDecl(Decl& decl, const std::string& from, const std::string& to);

void renameStmt(Stmt& stmt, const std::string& from, const std::string& to) {
    renameExpr(stmt.expr, from, to);
    renameExpr(stmt.cond, from, to);
    renameExpr(stmt.step, from, to);
    renameExpr(stmt.rangeStart, from, to);
    renameExpr(stmt.rangeEnd, from, to);
    if (stmt.init) renameStmt(*stmt.init, from, to);
    if (stmt.decl) renameDecl(*stmt.decl, from, to);
    for (auto& inner : stmt.body) if (inner) renameStmt(*inner, from, to);
    for (auto& inner : stmt.elseBody) if (inner) renameStmt(*inner, from, to);
}

void renameDecl(Decl& decl, const std::string& from, const std::string& to) {
    renameExpr(decl.value, from, to);
    for (auto& item : decl.vars) renameExpr(item.init, from, to);
    for (auto& variant : decl.variants) {
        for (auto& stmt : variant.body) if (stmt) renameStmt(*stmt, from, to);
    }
    for (auto& member : decl.members) if (member) renameDecl(*member, from, to);
}

class IncludeLoader {
public:
    IncludeLoader(SourceManager& sources, Diagnostics& diagnostics,
                  const LoaderOptions& options)
        : sources_(sources), diagnostics_(diagnostics), options_(options) {}

    bool run(Module& module, const std::filesystem::path& sourceDir) {
        Module result;
        // nlib is always compiled in first; explicit @add of the same file is
        // deduplicated by canonical path.
        for (const auto& dir : options_.preloadDirs) {
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec)) {
                continue;
            }
            std::vector<std::filesystem::path> files;
            for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                if (entry.is_regular_file(ec) && entry.path().extension() == ".n") {
                    files.push_back(entry.path());
                }
            }
            std::sort(files.begin(), files.end());
            for (const auto& file : files) {
                preloadFile(file, result);
            }
        }
        for (auto& decl : module.decls) {
            processDecl(std::move(decl), "", sourceDir, result);
        }
        module.decls = std::move(result.decls);
        return diagnostics_.errorCount() == 0;
    }

private:
    void processDecl(DeclPtr decl, const std::string& prefix,
                     const std::filesystem::path& baseDir, Module& out) {
        if (!decl) {
            return;
        }

        for (const auto& decorator : decl->decorators) {
            if (decorator.name != "target") continue;
            bool selected = false;
            if (decorator.args.empty()) {
                diagnostics_.error(Stage::Driver, 3, 4,
                                   "$target requires a platform name", decorator.span);
                return;
            }
            for (const auto& argument : decorator.args) {
                const std::string platform = literalText(*argument);
                if (argument->kind != ExprKind::StringLiteral ||
                    (platform != "windows" && platform != "linux")) {
                    diagnostics_.error(Stage::Driver, 3, 4,
                                       "$target expects \"windows\" or \"linux\"",
                                       decorator.span);
                    return;
                }
                selected = selected || platform == options_.targetPlatform;
            }
            if (!selected) return;
        }

        if (decl->kind == DeclKind::CompilerCall && decl->name == "add") {
            loadInclude(decl.get(), prefix, baseDir, out);
            return;
        }

        // @def key: type = value; behaves like a file-scope definition,
        // similar to a smart C #define.
        if (decl->kind == DeclKind::CompilerCall && decl->name == "def" &&
            !decl->args.empty()) {
            std::string key;
            if (decl->args.front()->kind == ExprKind::Name ||
                !decl->args.front()->path.empty()) {
                key = !decl->args.front()->path.empty()
                          ? decl->args.front()->path.front()
                          : decl->args.front()->text;
            } else if (decl->args.front()->kind == ExprKind::StringLiteral) {
                key = literalText(*decl->args.front());
            } else {
                key = decl->args.front()->text;
            }

            auto var = std::make_unique<Decl>();
            var->kind = DeclKind::Var;
            var->span = decl->span;
            // Keep the source file so @del("file") can drop this definition.
            var->origin = decl->origin;
            var->attributes.push_back("const");
            VarItem item;
            item.span = decl->span;
            item.names.push_back(key);
            item.type = std::move(decl->type);
            item.init = std::move(decl->value);
            var->name = key;
            var->vars.push_back(std::move(item));

            // @!def replaces all earlier definitions with the same key and
            // inserts this one at the current point (README Replace-All).
            if (decl->critical) {
                out.decls.erase(
                    std::remove_if(
                        out.decls.begin(), out.decls.end(),
                        [&](const DeclPtr& earlier) {
                            if (!earlier || earlier->kind != DeclKind::Var) {
                                return false;
                            }
                            for (const auto& v : earlier->vars) {
                                for (const auto& n : v.names) {
                                    if (n == key) return true;
                                }
                            }
                            return false;
                        }),
                    out.decls.end());
            }

            // `@def x: T = v in { ... };` is scoped to the block: the
            // definition and every reference inside get a hidden unique name,
            // so `x` stops existing after the block.
            if (!decl->members.empty()) {
                const std::string scopedName =
                    key + "$scope" + std::to_string(scopedDefCounter_++);
                var->name = scopedName;
                for (auto& item : var->vars) {
                    for (auto& itemName : item.names) itemName = scopedName;
                }
                out.decls.push_back(std::move(var));
                for (auto& member : decl->members) {
                    renameDecl(*member, key, scopedName);
                    processDecl(std::move(member), prefix, baseDir, out);
                }
                return;
            }
            out.decls.push_back(std::move(var));
            return;
        }

        // @preset("path") / @!preset(...) declares preset intent and emits no code;
        // @!preset is accepted as a no-op since Replace-All has no meaning here.
        if (decl->kind == DeclKind::CompilerCall && decl->name == "preset") {
            return;
        }

        // @del removes a previously inserted definition. `@del("path")` /
        // `@!del` also remove declarations inserted from an entire file.
        if (decl->kind == DeclKind::CompilerCall && decl->name == "del" &&
            !decl->args.empty()) {
            std::string key;
            const Expr& arg = *decl->args.front();
            if (!arg.path.empty()) {
                key = arg.path.front();
            } else if (arg.kind == ExprKind::StringLiteral) {
                key = literalText(arg);
            } else {
                key = arg.text;
            }

            // Full inserted-file removal (@del("path") / @!del).
            std::string originKey;
            std::filesystem::path resolved;
            if (resolve(key, baseDir, resolved)) {
                std::error_code ec;
                const std::filesystem::path canonical =
                    std::filesystem::weakly_canonical(resolved, ec);
                originKey = (ec ? resolved : canonical).string();
            }

            out.decls.erase(
                std::remove_if(out.decls.begin(), out.decls.end(),
                               [&](const DeclPtr& earlier) {
                                   if (!earlier) return false;
                                   if (!originKey.empty() &&
                                       earlier->origin == originKey) {
                                       return true;
                                   }
                                   if (decl->critical && earlier->origin == key) {
                                       return true;
                                   }
                                   if (earlier->kind != DeclKind::Var) {
                                       return false;
                                   }
                                   for (const auto& v : earlier->vars) {
                                       for (const auto& n : v.names) {
                                           if (n == key) return true;
                                       }
                                   }
                                   return false;
                               }),
                out.decls.end());
            return;
        }

        // @use(namespace_or_object) / @!use(...) selects a context.
        // Context switching/UOOP is not lowered yet; accepted without error.
        // Replace-All has no meaning for use, so @!use is a harmless no-op.
        if (decl->kind == DeclKind::CompilerCall && decl->name == "use") {
            return;
        }

        // Top-level `var { io = @add("..."), ... }` / `const local var { ... }`
        // forms: keep the declaration but also load referenced files.
        if (decl->kind == DeclKind::Var) {
            for (const auto& item : decl->vars) {
                if (item.init && item.init->kind == ExprKind::CompilerCall &&
                    item.init->text == "add") {
                    loadExpression(item.init.get(), prefix, baseDir, out);
                }
            }
            // Also scan nested init lists (e.g. var { a=@add(...), b=@add(...) }).
            for (const auto& item : decl->vars) {
                if (!item.init || item.init->kind != ExprKind::InitList) continue;
                for (const auto& el : item.init->args) {
                    if (el && el->kind == ExprKind::CompilerCall && el->text == "add") {
                        loadExpression(el.get(), prefix, baseDir, out);
                    }
                }
            }
        }

        if (decl->kind == DeclKind::Namespace) {
            const std::string nested = prefix + decl->name + "::";
            for (auto& member : decl->members) {
                processDecl(std::move(member), nested, baseDir, out);
            }
            return;
        }

        // A `var { name = @add("...") }` block keeps the variable but also
        // pulls in the library declarations.
        if (decl->kind == DeclKind::VarBlock) {
            for (const auto& item : decl->vars) {
                if (item.init && item.init->kind == ExprKind::CompilerCall &&
                    item.init->text == "add") {
                    loadExpression(item.init.get(), prefix, baseDir, out);
                }
            }
            out.decls.push_back(std::move(decl));
            return;
        }

        if (decl->kind == DeclKind::Function || decl->kind == DeclKind::Oper ||
            decl->kind == DeclKind::Class || decl->kind == DeclKind::Object ||
            decl->kind == DeclKind::Form) {
            if (!prefix.empty()) {
                decl->name = prefix + decl->name;
            }
        }
        if ((decl->kind == DeclKind::Var || decl->kind == DeclKind::VarBlock) && !prefix.empty()) {
            for (auto& item : decl->vars) {
                for (auto& n : item.names) {
                    if (!n.empty()) n = prefix + n;
                }
            }
            if (!decl->name.empty()) decl->name = prefix + decl->name;
        }

        out.decls.push_back(std::move(decl));
    }

    void loadExpression(const Expr* expr, const std::string& prefix,
                        const std::filesystem::path& baseDir, Module& out) {
        if (expr == nullptr) {
            return;
        }
        if (expr->args.empty() || expr->args.front()->kind != ExprKind::StringLiteral) {
            diagnostics_.error(Stage::Driver, 3, 1,
                               "@add expects a string literal path", expr->span);
            return;
        }

        const std::string raw = literalText(*expr->args.front());
        std::filesystem::path resolved;
        if (!resolve(raw, baseDir, resolved)) {
            std::string extra;
            for (const auto& dir : options_.searchDirs) {
                extra += " [" + dir.string() + "]";
            }
            diagnostics_.error(Stage::Driver, 3, 2,
                               "cannot find @add file '" + raw + "' in " +
                                   baseDir.string() + extra,
                               expr->span);
            return;
        }

        std::error_code ec;
        const std::filesystem::path canonical =
            std::filesystem::weakly_canonical(resolved, ec);
        const std::string key = (ec ? resolved : canonical).string();
        if (!loaded_.insert(key).second) {
            return;
        }

        std::string error;
        const auto id = readFile(resolved, error);
        if (!id) {
            diagnostics_.error(Stage::Driver, 3, 3,
                               "cannot read '" + raw + "': " + error, expr->span);
            return;
        }

        Lexer lexer(sources_, *id, diagnostics_);
        Parser parser(sources_, *id, lexer.tokenize(), diagnostics_);
        Module included = parser.parseModule();
        if (diagnostics_.hasErrors()) {
            return;
        }

        const std::filesystem::path includeDir = resolved.parent_path();
        // @!add inside a `var { name = @!add(...) }` block also performs
        // Replace-All re-insertion for declarations from the same file.
        if (expr->flag) {
            out.decls.erase(
                std::remove_if(out.decls.begin(), out.decls.end(),
                               [&](const DeclPtr& earlier) {
                                   return earlier && earlier->origin == key;
                               }),
                out.decls.end());
        }
        for (auto& decl : included.decls) {
            decl->origin = key;
            processDecl(std::move(decl), prefix, includeDir, out);
        }
    }

    void preloadFile(const std::filesystem::path& file, Module& out) {
        std::error_code ec;
        const std::filesystem::path canonical =
            std::filesystem::weakly_canonical(file, ec);
        const std::string key = (ec ? file : canonical).string();
        if (!loaded_.insert(key).second) {
            return;
        }

        std::string error;
        const auto id = readFile(file, error);
        if (!id) {
            diagnostics_.error(Stage::Driver, 3, 3,
                               "cannot read nlib file '" + file.string() + "': " + error,
                               SourceSpan{});
            return;
        }

        Lexer lexer(sources_, *id, diagnostics_);
        Parser parser(sources_, *id, lexer.tokenize(), diagnostics_);
        Module included = parser.parseModule();
        if (diagnostics_.hasErrors()) {
            return;
        }

        const std::filesystem::path includeDir = file.parent_path();
        for (auto& member : included.decls) {
            member->origin = key;
            processDecl(std::move(member), "", includeDir, out);
        }
    }

    void loadInclude(const Decl* decl, const std::string& prefix,
                     const std::filesystem::path& baseDir, Module& out) {
        if (!decl->args.empty() && decl->args.front()->kind == ExprKind::StringLiteral) {
            const std::string raw = literalText(*decl->args.front());
            std::filesystem::path resolved;
            if (!resolve(raw, baseDir, resolved)) {
                diagnostics_.error(Stage::Driver, 3, 2,
                                   "cannot find @add file '" + raw + "'",
                                   decl->span);
                return;
            }

            std::error_code ec;
            const std::filesystem::path canonical =
                std::filesystem::weakly_canonical(resolved, ec);
            const std::string key = (ec ? resolved : canonical).string();
            if (!loaded_.insert(key).second) {
                return;
            }

            std::string error;
            const auto id = readFile(resolved, error);
            if (!id) {
                diagnostics_.error(Stage::Driver, 3, 3,
                                   "cannot read '" + raw + "': " + error,
                                   decl->span);
                return;
            }

            Lexer lexer(sources_, *id, diagnostics_);
            Parser parser(sources_, *id, lexer.tokenize(), diagnostics_);
            Module included = parser.parseModule();
            if (diagnostics_.hasErrors()) {
                return;
            }

            const std::filesystem::path includeDir = resolved.parent_path();

            // @!add Replace-All: drop declarations previously inserted from
            // the same file before re-inserting.
            if (decl->critical) {
                out.decls.erase(
                    std::remove_if(out.decls.begin(), out.decls.end(),
                                   [&](const DeclPtr& earlier) {
                                       return earlier && earlier->origin == key;
                                   }),
                    out.decls.end());
            }

            for (auto& member : included.decls) {
                member->origin = key;
                processDecl(std::move(member), prefix, includeDir, out);
            }
        }
    }

    std::optional<SourceId> readFile(const std::filesystem::path& file,
                                     std::string& error) {
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            error = "file could not be opened";
            return std::nullopt;
        }
        std::string content((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
        return sources_.addFile(file.string(), std::move(content));
    }

    bool resolve(const std::string& raw, const std::filesystem::path& baseDir,
                 std::filesystem::path& out) const {
        const std::filesystem::path requested = utf8Path(raw);

        std::vector<std::filesystem::path> candidates;
        auto addCandidate = [&](const std::filesystem::path& path) {
            candidates.push_back(path);
            if (!path.has_extension()) {
                candidates.push_back(path.string() + ".n");
            }
        };

        if (requested.is_absolute()) {
            addCandidate(requested);
        } else {
            addCandidate(baseDir / requested);
            addCandidate(std::filesystem::current_path() / requested);
            for (const auto& dir : options_.searchDirs) {
                addCandidate(dir / requested);
            }
        }

        std::error_code ec;
        for (const auto& candidate : candidates) {
            if (std::filesystem::is_regular_file(candidate, ec)) {
                out = candidate;
                return true;
            }
        }
        return false;
    }

    SourceManager& sources_;
    Diagnostics& diagnostics_;
    const LoaderOptions& options_;
    std::unordered_set<std::string> loaded_;
    unsigned scopedDefCounter_ = 0;
};

} // namespace

bool loadIncludes(Module& module, const std::filesystem::path& sourceDir,
                  SourceManager& sources, Diagnostics& diagnostics,
                  const LoaderOptions& options) {
    IncludeLoader loader(sources, diagnostics, options);
    return loader.run(module, sourceDir);
}

} // namespace nlang
