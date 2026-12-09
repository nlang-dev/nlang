// --==:: N Language. ::==--
// Module: N -> Compiler -> Core -> Lexer

#pragma once

#include "nlang/common/diagnostics.h"
#include "nlang/common/source.h"
#include "nlang/lexer/token.h"

#include <string_view>
#include <vector>

namespace nlang {

class Lexer {
public:
    Lexer(const SourceManager& sources, SourceId source, Diagnostics& diagnostics);

    // Tokenizes the whole file. Always ends with an EndOfFile token.
    std::vector<Token> tokenize();

private:
    char peek(std::size_t ahead = 0) const;
    bool atEnd() const;
    void advance(std::size_t count = 1);

    void skipTrivia();
    void lexIdentifier(std::vector<Token>& out);
    void lexNumber(std::vector<Token>& out);
    void lexString(std::vector<Token>& out);
    void lexChar(std::vector<Token>& out);
    void lexOperator(std::vector<Token>& out);
    void report(Stage stage, std::uint32_t section, std::uint32_t code,
                std::string message, std::uint32_t offset, std::uint32_t length);

    const SourceManager& sources_;
    SourceId source_;
    Diagnostics& diagnostics_;
    const std::string& text_;
    std::size_t pos_ = 0;
};

} // namespace nlang
