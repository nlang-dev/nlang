// --==:: N Language. ::==--
// Module: N -> Compiler -> Core -> Lexer -> Token

#pragma once

#include "nlang/common/source.h"

#include <cstdint>
#include <string_view>

namespace nlang {

enum class TokenKind : std::uint8_t {
    EndOfFile,
    Invalid,

    Identifier,
    IntLiteral,
    FloatLiteral,
    StringLiteral,
    CharLiteral,

    // Keywords
    KwDot,
    KwVar,
    KwClass,
    KwStable,
    KwUnstable,
    KwInline,
    KwConst,
    KwObject,
    KwForm,
    KwNamespace,
    KwLocal,
    KwOper,
    KwPrivate,
    KwPublic,
    KwReturn,
    KwIf,
    KwElse,
    KwWhile,
    KwFor,
    KwAs,
    KwBreak,
    KwContinue,
    KwTrue,
    KwFalse,
    KwStatic,
    KwInstance,
    KwLater,
    KwAuto,
    KwThis,
    KwSave,
    KwIn,

    // Punctuation and operators
    LParen,
    RParen,
    LBrace,
    RBrace,
    LBracket,
    RBracket,
    Semicolon,
    Comma,
    Colon,
    ColonColon,
    Dot,
    DotDot,
    Ellipsis,
    Arrow,
    FatArrow,
    At,
    Question,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Amp,
    Pipe,
    Caret,
    Tilde,
    Bang,
    Assign,
    Eq,
    Neq,
    Lt,
    Gt,
    Le,
    Ge,
    AndAnd,
    OrOr,
    PlusAssign,
    MinusAssign,
    StarAssign,
    SlashAssign,
    PercentAssign,
    AmpAssign,
    PipeAssign,
    CaretAssign,
    Shl,
    Shr,
    ShlAssign,
    ShrAssign,
    PlusPlus,
    MinusMinus,
    Hash,
    Dollar,

    Count,
};

struct Token {
    TokenKind kind = TokenKind::Invalid;
    std::uint32_t offset = 0;
    std::uint32_t length = 0;

    SourceSpan span(SourceId source) const {
        return SourceSpan{source, offset, length};
    }
};

const char* tokenKindName(TokenKind kind);

// Returns Invalid when the identifier is not a keyword.
TokenKind keywordKind(std::string_view text);

bool isKeyword(TokenKind kind);
bool isLiteral(TokenKind kind);

// Returns the exact source text behind a token.
std::string_view tokenText(const SourceFile& file, const Token& token);

} // namespace nlang
