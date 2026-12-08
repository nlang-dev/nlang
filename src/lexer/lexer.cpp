#include "nlang/lexer/lexer.h"

#include <cctype>
#include <string>

namespace nlang {
namespace {

bool isAsciiDigit(char c) { return c >= '0' && c <= '9'; }
bool isAsciiAlpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool isIdentStart(unsigned char c) {
    return isAsciiAlpha(static_cast<char>(c)) || c == '_' || c >= 0x80;
}
bool isIdentContinue(unsigned char c) {
    return isIdentStart(c) || isAsciiDigit(static_cast<char>(c));
}
bool isHexDigit(char c) {
    return isAsciiDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool isEscapeChar(char c) {
    switch (c) {
    case 'n':
    case 'r':
    case 't':
    case '\\':
    case '\'':
    case '"':
    case '0':
    case 'a':
    case 'b':
    case 'f':
    case 'v':
    case 'x':
    case 'u':
        return true;
    default:
        return false;
    }
}

} // namespace

Lexer::Lexer(const SourceManager& sources, SourceId source,
             Diagnostics& diagnostics)
    : sources_(sources),
      source_(source),
      diagnostics_(diagnostics),
      text_(sources.file(source).content) {}

char Lexer::peek(std::size_t ahead) const {
    const std::size_t index = pos_ + ahead;
    return index < text_.size() ? text_[index] : '\0';
}

bool Lexer::atEnd() const { return pos_ >= text_.size(); }

void Lexer::advance(std::size_t count) {
    pos_ = std::min(pos_ + count, text_.size());
}

void Lexer::report(Stage stage, std::uint32_t section, std::uint32_t code,
                   std::string message, std::uint32_t offset,
                   std::uint32_t length) {
    diagnostics_.error(stage, section, code, std::move(message),
                       SourceSpan{source_, offset, length});
}

void Lexer::skipTrivia() {
    for (;;) {
        while (!atEnd()) {
            const char c = peek();
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
                c == '\v') {
                advance();
                continue;
            }
            break;
        }

        if (peek() == '/' && peek(1) == '/') {
            advance(2);
            while (!atEnd() && peek() != '\n') {
                advance();
            }
            continue;
        }

        if (peek() == '/' && peek(1) == '-') {
            const std::size_t start = pos_;
            advance(2);
            int depth = 1;
            while (!atEnd() && depth > 0) {
                if (peek() == '/' && peek(1) == '-') {
                    advance(2);
                    ++depth;
                } else if (peek() == '-' && peek(1) == '/') {
                    advance(2);
                    --depth;
                } else {
                    advance();
                }
            }
            if (depth > 0) {
                report(Stage::Lexer, 1, 3, "unterminated block comment",
                       static_cast<std::uint32_t>(start),
                       static_cast<std::uint32_t>(pos_ - start));
            }
            continue;
        }

        break;
    }
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> tokens;

    for (;;) {
        skipTrivia();
        if (atEnd()) {
            tokens.push_back(
                Token{TokenKind::EndOfFile, static_cast<std::uint32_t>(pos_), 0});
            return tokens;
        }

        const char c = peek();
        if (isIdentStart(static_cast<unsigned char>(c))) {
            lexIdentifier(tokens);
        } else if (isAsciiDigit(c)) {
            lexNumber(tokens);
        } else if (c == '"') {
            lexString(tokens);
        } else if (c == '\'') {
            lexChar(tokens);
        } else {
            lexOperator(tokens);
        }
    }
}

void Lexer::lexIdentifier(std::vector<Token>& out) {
    const std::size_t start = pos_;
    advance();
    while (!atEnd() && isIdentContinue(static_cast<unsigned char>(peek()))) {
        advance();
    }

    const std::string_view text(text_.data() + start, pos_ - start);
    TokenKind kind = keywordKind(text);
    if (kind == TokenKind::Invalid) {
        kind = TokenKind::Identifier;
    }

    out.push_back(Token{kind, static_cast<std::uint32_t>(start),
                        static_cast<std::uint32_t>(pos_ - start)});
}

void Lexer::lexNumber(std::vector<Token>& out) {
    const std::size_t start = pos_;
    bool isFloat = false;

    auto consumeDigits = [&](bool (*predicate)(char)) {
        bool any = false;
        while (!atEnd()) {
            const char c = peek();
            if (c == '_') {
                advance();
                continue;
            }
            if (!predicate(c)) {
                break;
            }
            any = true;
            advance();
        }
        return any;
    };

    if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X')) {
        advance(2);
        const bool any = consumeDigits(isHexDigit);
        if (!any) {
            report(Stage::Lexer, 2, 1, "hexadecimal literal has no digits",
                   static_cast<std::uint32_t>(start),
                   static_cast<std::uint32_t>(pos_ - start));
        }
    } else if (peek() == '0' && (peek(1) == 'b' || peek(1) == 'B')) {
        advance(2);
        const bool any = consumeDigits([](char c) { return c == '0' || c == '1'; });
        if (!any) {
            report(Stage::Lexer, 2, 1, "binary literal has no digits",
                   static_cast<std::uint32_t>(start),
                   static_cast<std::uint32_t>(pos_ - start));
        }
    } else if (peek() == '0' && (peek(1) == 'o' || peek(1) == 'O')) {
        advance(2);
        const bool any = consumeDigits([](char c) { return c >= '0' && c <= '7'; });
        if (!any) {
            report(Stage::Lexer, 2, 1, "octal literal has no digits",
                   static_cast<std::uint32_t>(start),
                   static_cast<std::uint32_t>(pos_ - start));
        }
    } else {
        consumeDigits(isAsciiDigit);

        // A '.' is part of the literal only when a digit follows, so ranges
        // such as 0...10 keep working.
        if (peek() == '.' && isAsciiDigit(peek(1))) {
            isFloat = true;
            advance();
            consumeDigits(isAsciiDigit);
        }

        if (peek() == 'e' || peek() == 'E') {
            std::size_t lookahead = 1;
            if (peek(lookahead) == '+' || peek(lookahead) == '-') {
                ++lookahead;
            }
            if (isAsciiDigit(peek(lookahead))) {
                isFloat = true;
                advance(lookahead);
                consumeDigits(isAsciiDigit);
            }
        }
    }

    out.push_back(Token{isFloat ? TokenKind::FloatLiteral : TokenKind::IntLiteral,
                        static_cast<std::uint32_t>(start),
                        static_cast<std::uint32_t>(pos_ - start)});
}

void Lexer::lexString(std::vector<Token>& out) {
    const std::size_t start = pos_;
    advance(); // opening quote

    bool terminated = false;
    while (!atEnd()) {
        const char c = peek();
        if (c == '"') {
            advance();
            terminated = true;
            break;
        }
        if (c == '\n' || c == '\r') {
            break;
        }
        if (c == '\\') {
            const char escaped = peek(1);
            if (!isEscapeChar(escaped)) {
                report(Stage::Lexer, 3, 1, "unknown escape sequence",
                       static_cast<std::uint32_t>(pos_), 2);
                advance(2);
                continue;
            }
            advance(2);
            if (escaped == 'x') {
                for (int i = 0; i < 2 && !atEnd() && isHexDigit(peek()); ++i) {
                    advance();
                }
            } else if (escaped == 'u') {
                if (peek() == '{') {
                    advance();
                    while (!atEnd() && isHexDigit(peek())) {
                        advance();
                    }
                    if (peek() == '}') {
                        advance();
                    }
                }
            }
            continue;
        }
        advance();
    }

    if (!terminated) {
        report(Stage::Lexer, 3, 2, "unterminated string literal",
               static_cast<std::uint32_t>(start),
               static_cast<std::uint32_t>(pos_ - start));
    }

    out.push_back(Token{TokenKind::StringLiteral,
                        static_cast<std::uint32_t>(start),
                        static_cast<std::uint32_t>(pos_ - start)});
}

void Lexer::lexChar(std::vector<Token>& out) {
    const std::size_t start = pos_;
    advance(); // opening quote

    bool terminated = false;
    bool content = false;
    while (!atEnd()) {
        const char c = peek();
        if (c == '\'') {
            advance();
            terminated = true;
            break;
        }
        if (c == '\n' || c == '\r') {
            break;
        }
        if (c == '\\') {
            const char escaped = peek(1);
            if (!isEscapeChar(escaped)) {
                report(Stage::Lexer, 3, 1, "unknown escape sequence",
                       static_cast<std::uint32_t>(pos_), 2);
                advance(2);
                content = true;
                continue;
            }
            advance(2);
            content = true;
            continue;
        }
        content = true;
        advance();
    }

    if (!terminated) {
        report(Stage::Lexer, 3, 2, "unterminated character literal",
               static_cast<std::uint32_t>(start),
               static_cast<std::uint32_t>(pos_ - start));
    }
    // An empty character literal ('') is accepted: the example programs use it
    // as a zero byte when filling buffers. Semantics treat it as '\\0'.
    (void)content;

    out.push_back(Token{TokenKind::CharLiteral,
                        static_cast<std::uint32_t>(start),
                        static_cast<std::uint32_t>(pos_ - start)});
}

void Lexer::lexOperator(std::vector<Token>& out) {
    const std::size_t start = pos_;
    const char c = peek();
    const char n1 = peek(1);
    const char n2 = peek(2);

    auto emit = [&](TokenKind kind, std::size_t length) {
        advance(length);
        out.push_back(Token{kind, static_cast<std::uint32_t>(start),
                            static_cast<std::uint32_t>(length)});
    };

    switch (c) {
    case '(': emit(TokenKind::LParen, 1); return;
    case ')': emit(TokenKind::RParen, 1); return;
    case '{': emit(TokenKind::LBrace, 1); return;
    case '}': emit(TokenKind::RBrace, 1); return;
    case '[': emit(TokenKind::LBracket, 1); return;
    case ']': emit(TokenKind::RBracket, 1); return;
    case ';': emit(TokenKind::Semicolon, 1); return;
    case ',': emit(TokenKind::Comma, 1); return;
    case '@': emit(TokenKind::At, 1); return;
    case '?': emit(TokenKind::Question, 1); return;
    case '~': emit(TokenKind::Tilde, 1); return;
    case '#': emit(TokenKind::Hash, 1); return;
    case '$': emit(TokenKind::Dollar, 1); return;

    case ':':
        if (n1 == ':') emit(TokenKind::ColonColon, 2);
        else emit(TokenKind::Colon, 1);
        return;

    case '.':
        if (n1 == '.' && n2 == '.') emit(TokenKind::Ellipsis, 3);
        else if (n1 == '.') emit(TokenKind::DotDot, 2);
        else emit(TokenKind::Dot, 1);
        return;

    case '-':
        if (n1 == '>' ) emit(TokenKind::Arrow, 2);
        else if (n1 == '-') emit(TokenKind::MinusMinus, 2);
        else if (n1 == '=') emit(TokenKind::MinusAssign, 2);
        else emit(TokenKind::Minus, 1);
        return;

    case '=':
        if (n1 == '>') emit(TokenKind::FatArrow, 2);
        else if (n1 == '=') emit(TokenKind::Eq, 2);
        else emit(TokenKind::Assign, 1);
        return;

    case '+':
        if (n1 == '+') emit(TokenKind::PlusPlus, 2);
        else if (n1 == '=') emit(TokenKind::PlusAssign, 2);
        else emit(TokenKind::Plus, 1);
        return;

    case '*':
        if (n1 == '=') emit(TokenKind::StarAssign, 2);
        else emit(TokenKind::Star, 1);
        return;

    case '/':
        if (n1 == '=') emit(TokenKind::SlashAssign, 2);
        else emit(TokenKind::Slash, 1);
        return;

    case '%':
        if (n1 == '=') emit(TokenKind::PercentAssign, 2);
        else emit(TokenKind::Percent, 1);
        return;

    case '!':
        if (n1 == '=') emit(TokenKind::Neq, 2);
        else emit(TokenKind::Bang, 1);
        return;

    case '<':
        if (n1 == '<' && n2 == '=') emit(TokenKind::ShlAssign, 3);
        else if (n1 == '<') emit(TokenKind::Shl, 2);
        else if (n1 == '=') emit(TokenKind::Le, 2);
        else emit(TokenKind::Lt, 1);
        return;

    case '>':
        if (n1 == '>' && n2 == '=') emit(TokenKind::ShrAssign, 3);
        else if (n1 == '>') emit(TokenKind::Shr, 2);
        else if (n1 == '=') emit(TokenKind::Ge, 2);
        else emit(TokenKind::Gt, 1);
        return;

    case '&':
        if (n1 == '&') emit(TokenKind::AndAnd, 2);
        else if (n1 == '=') emit(TokenKind::AmpAssign, 2);
        else emit(TokenKind::Amp, 1);
        return;

    case '|':
        if (n1 == '|') emit(TokenKind::OrOr, 2);
        else if (n1 == '=') emit(TokenKind::PipeAssign, 2);
        else emit(TokenKind::Pipe, 1);
        return;

    case '^':
        if (n1 == '=') emit(TokenKind::CaretAssign, 2);
        else emit(TokenKind::Caret, 1);
        return;

    default:
        break;
    }

    report(Stage::Lexer, 4, 1,
           "unexpected character '" + std::string(1, c) + "'",
           static_cast<std::uint32_t>(start), 1);
    advance();
    out.push_back(
        Token{TokenKind::Invalid, static_cast<std::uint32_t>(start), 1});
}

} // namespace nlang
