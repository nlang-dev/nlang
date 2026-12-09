// --==:: N Language. ::==--
// Module: N -> Compiler -> Core -> Lexer -> Token

#include "nlang/lexer/token.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace nlang {
namespace {

struct Entry {
    std::string_view name;
    TokenKind kind;
};

constexpr Entry kNames[] = {
    {"<eof>", TokenKind::EndOfFile},
    {"<invalid>", TokenKind::Invalid},
    {"identifier", TokenKind::Identifier},
    {"integer literal", TokenKind::IntLiteral},
    {"float literal", TokenKind::FloatLiteral},
    {"string literal", TokenKind::StringLiteral},
    {"char literal", TokenKind::CharLiteral},
    {"dot", TokenKind::KwDot},
    {"var", TokenKind::KwVar},
    {"class", TokenKind::KwClass},
    {"stable", TokenKind::KwStable},
    {"unstable", TokenKind::KwUnstable},
    {"inline", TokenKind::KwInline},
    {"const", TokenKind::KwConst},
    {"object", TokenKind::KwObject},
    {"form", TokenKind::KwForm},
    {"namespace", TokenKind::KwNamespace},
    {"local", TokenKind::KwLocal},
    {"oper", TokenKind::KwOper},
    {"private", TokenKind::KwPrivate},
    {"public", TokenKind::KwPublic},
    {"return", TokenKind::KwReturn},
    {"if", TokenKind::KwIf},
    {"else", TokenKind::KwElse},
    {"while", TokenKind::KwWhile},
    {"for", TokenKind::KwFor},
    {"as", TokenKind::KwAs},
    {"break", TokenKind::KwBreak},
    {"continue", TokenKind::KwContinue},
    {"true", TokenKind::KwTrue},
    {"false", TokenKind::KwFalse},
    {"static", TokenKind::KwStatic},
    {"instance", TokenKind::KwInstance},
    {"later", TokenKind::KwLater},
    {"auto", TokenKind::KwAuto},
    {"this", TokenKind::KwThis},
    {"save", TokenKind::KwSave},
    {"in", TokenKind::KwIn},
    {"(", TokenKind::LParen},
    {")", TokenKind::RParen},
    {"{", TokenKind::LBrace},
    {"}", TokenKind::RBrace},
    {"[", TokenKind::LBracket},
    {"]", TokenKind::RBracket},
    {";", TokenKind::Semicolon},
    {",", TokenKind::Comma},
    {":", TokenKind::Colon},
    {"::", TokenKind::ColonColon},
    {".", TokenKind::Dot},
    {"..", TokenKind::DotDot},
    {"...", TokenKind::Ellipsis},
    {"->", TokenKind::Arrow},
    {"=>", TokenKind::FatArrow},
    {"@", TokenKind::At},
    {"?", TokenKind::Question},
    {"+", TokenKind::Plus},
    {"-", TokenKind::Minus},
    {"*", TokenKind::Star},
    {"/", TokenKind::Slash},
    {"%", TokenKind::Percent},
    {"&", TokenKind::Amp},
    {"|", TokenKind::Pipe},
    {"^", TokenKind::Caret},
    {"~", TokenKind::Tilde},
    {"!", TokenKind::Bang},
    {"=", TokenKind::Assign},
    {"==", TokenKind::Eq},
    {"!=", TokenKind::Neq},
    {"<", TokenKind::Lt},
    {">", TokenKind::Gt},
    {"<=", TokenKind::Le},
    {">=", TokenKind::Ge},
    {"&&", TokenKind::AndAnd},
    {"||", TokenKind::OrOr},
    {"+=", TokenKind::PlusAssign},
    {"-=", TokenKind::MinusAssign},
    {"*=", TokenKind::StarAssign},
    {"/=", TokenKind::SlashAssign},
    {"%=", TokenKind::PercentAssign},
    {"&=", TokenKind::AmpAssign},
    {"|=", TokenKind::PipeAssign},
    {"^=", TokenKind::CaretAssign},
    {"<<", TokenKind::Shl},
    {">>", TokenKind::Shr},
    {"<<=", TokenKind::ShlAssign},
    {">>=", TokenKind::ShrAssign},
    {"++", TokenKind::PlusPlus},
    {"--", TokenKind::MinusMinus},
    {"#", TokenKind::Hash},
    {"$", TokenKind::Dollar},
};

static_assert(std::size(kNames) == static_cast<std::size_t>(TokenKind::Count),
              "token name table must match TokenKind");

constexpr Entry kKeywords[] = {
    {"dot", TokenKind::KwDot},
    {"var", TokenKind::KwVar},
    {"class", TokenKind::KwClass},
    {"stable", TokenKind::KwStable},
    {"unstable", TokenKind::KwUnstable},
    {"inline", TokenKind::KwInline},
    {"const", TokenKind::KwConst},
    {"object", TokenKind::KwObject},
    {"form", TokenKind::KwForm},
    {"namespace", TokenKind::KwNamespace},
    {"local", TokenKind::KwLocal},
    {"oper", TokenKind::KwOper},
    {"private", TokenKind::KwPrivate},
    {"public", TokenKind::KwPublic},
    {"return", TokenKind::KwReturn},
    {"if", TokenKind::KwIf},
    {"else", TokenKind::KwElse},
    {"while", TokenKind::KwWhile},
    {"for", TokenKind::KwFor},
    {"as", TokenKind::KwAs},
    {"break", TokenKind::KwBreak},
    {"continue", TokenKind::KwContinue},
    {"true", TokenKind::KwTrue},
    {"false", TokenKind::KwFalse},
    {"static", TokenKind::KwStatic},
    {"instance", TokenKind::KwInstance},
    {"later", TokenKind::KwLater},
    {"auto", TokenKind::KwAuto},
    {"this", TokenKind::KwThis},
    {"save", TokenKind::KwSave},
    {"in", TokenKind::KwIn},
};

} // namespace

const char* tokenKindName(TokenKind kind) {
    const auto index = static_cast<std::size_t>(kind);
    if (index < std::size(kNames)) {
        return kNames[index].name.data();
    }
    return "<unknown>";
}

TokenKind keywordKind(std::string_view text) {
    for (const Entry& entry : kKeywords) {
        if (entry.name == text) {
            return entry.kind;
        }
    }
    return TokenKind::Invalid;
}

bool isKeyword(TokenKind kind) {
    return kind >= TokenKind::KwDot && kind <= TokenKind::KwSave;
}

bool isLiteral(TokenKind kind) {
    return kind >= TokenKind::IntLiteral && kind <= TokenKind::CharLiteral;
}

std::string_view tokenText(const SourceFile& file, const Token& token) {
    const std::size_t begin = token.offset;
    const std::size_t end = begin + token.length;
    if (begin > file.content.size()) {
        return {};
    }
    return std::string_view(file.content.data() + begin,
                            std::min(end, file.content.size()) - begin);
}

} // namespace nlang
