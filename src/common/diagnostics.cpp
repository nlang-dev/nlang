// --==:: N Language. ::==--
// Module: N -> Compiler -> Core -> Common -> Diagnostics

#include "nlang/common/diagnostics.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace nlang {

const char* stageName(Stage stage) {
    switch (stage) {
    case Stage::Lexer: return "lexer";
    case Stage::Parser: return "parser";
    case Stage::Sema: return "sema";
    case Stage::ForwardCheck: return "forward check";
    case Stage::Backend: return "backend";
    case Stage::Driver: return "driver";
    case Stage::ACEC: return "ACEC";
    }
    return "unknown";
}

std::string formatErrorId(const Diagnostic& diag) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%s [%u:%02u:%02u]",
                  diag.warning ? "Warning" : "Error",
                  static_cast<unsigned>(diag.stage), diag.section, diag.code);
    return std::string(buffer);
}

void Diagnostics::error(Stage stage, std::uint32_t section, std::uint32_t code,
                        std::string message, SourceSpan span) {
    ++errorCount_;
    diagnostics_.push_back(
        Diagnostic{stage, section, code, std::move(message), span, false});
}

void Diagnostics::warn(Stage stage, std::uint32_t section, std::uint32_t code,
                       std::string message, SourceSpan span) {
    ++warningCount_;
    diagnostics_.push_back(
        Diagnostic{stage, section, code, std::move(message), span, true});
}

void Diagnostics::printAll(std::FILE* out, const SourceManager& sources) const {
    for (const Diagnostic& diag : diagnostics_) {
        const std::string id = formatErrorId(diag);
        std::fprintf(out, "%s: %s\n", id.c_str(), diag.message.c_str());

        if (!diag.span.valid() || !sources.has(diag.span.source)) {
            continue;
        }

        const LineCol lc = sources.lineCol(diag.span.source, diag.span.offset);
        const std::string_view line = sources.lineText(diag.span.source, lc.line);
        if (line.empty() && lc.column > 1) {
            continue;
        }

        const std::string lineNumber = std::to_string(lc.line);
        const std::string gutter(lineNumber.size(), ' ');

        std::fprintf(out, "  %s |\n", gutter.c_str());
        std::fprintf(out, "  %s | %.*s\n", lineNumber.c_str(),
                     static_cast<int>(line.size()), line.data());

        // The lexer reports length in bytes; clamp the underline to the line.
        std::size_t underline = diag.span.length == 0 ? 1 : diag.span.length;
        const std::size_t available =
            lc.column - 1 < line.size() ? line.size() - (lc.column - 1) : 1;
        underline = std::max<std::size_t>(1, std::min(underline, available));

        std::string caret(lineNumber.size(), ' ');
        std::fprintf(out, "  %s | %s^", gutter.c_str(),
                     std::string(lc.column > 1 ? lc.column - 1 : 0, ' ').c_str());
        for (std::size_t i = 1; i < underline; ++i) {
            std::fputc('~', out);
        }
        std::fputc('\n', out);
    }
}

} // namespace nlang
