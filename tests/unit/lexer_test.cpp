// --==:: N Language. ::==--
// Module: N -> Tests -> Unit -> lexer_test

#include "nlang/common/diagnostics.h"
#include "nlang/common/source.h"
#include "nlang/lexer/lexer.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,         \
                         __LINE__, #condition);                                 \
            ++g_failures;                                                       \
        }                                                                       \
    } while (0)

#define CHECK_EQ(actual, expected)                                              \
    do {                                                                        \
        const auto actualValue = (actual);                                      \
        const auto expectedValue = (expected);                                  \
        if (!(actualValue == expectedValue)) {                                  \
            std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s != %s\n",          \
                         __FILE__, __LINE__, #actual, #expected);               \
            ++g_failures;                                                       \
        }                                                                       \
    } while (0)

struct Fixture {
    nlang::SourceManager sources;
    nlang::Diagnostics diagnostics;
    nlang::SourceId id;
    std::vector<nlang::Token> tokens;

    explicit Fixture(std::string text) {
        id = sources.addFile("test.n", std::move(text));
        nlang::Lexer lexer(sources, id, diagnostics);
        tokens = lexer.tokenize();
    }

    std::vector<nlang::TokenKind> kinds() const {
        std::vector<nlang::TokenKind> result;
        result.reserve(tokens.size());
        for (const auto& token : tokens) {
            result.push_back(token.kind);
        }
        return result;
    }

    std::string text(const nlang::Token& token) const {
        return std::string(nlang::tokenText(sources.file(id), token));
    }
};

void testKeywordsAndIdentifiers() {
    Fixture f("dot var class stable unstable inline const object form namespace "
              "local oper private public return if else while for as break "
              "continue true false static instance later auto this save "
              "hello _world \xc3\xa9\xc3\xa9");

    using K = nlang::TokenKind;
    const std::vector<K> expected = {
        K::KwDot,      K::KwVar,      K::KwClass,    K::KwStable,
        K::KwUnstable, K::KwInline,   K::KwConst,    K::KwObject,
        K::KwForm,     K::KwNamespace, K::KwLocal,   K::KwOper,
        K::KwPrivate,  K::KwPublic,   K::KwReturn,   K::KwIf,
        K::KwElse,     K::KwWhile,    K::KwFor,      K::KwAs,
        K::KwBreak,    K::KwContinue, K::KwTrue,     K::KwFalse,
        K::KwStatic,   K::KwInstance, K::KwLater,    K::KwAuto,
        K::KwThis,     K::KwSave,     K::Identifier, K::Identifier,
        K::Identifier, K::EndOfFile,
    };
    CHECK_EQ(f.kinds(), expected);
    CHECK_EQ(f.text(f.tokens[2]), std::string("class"));
    CHECK_EQ(f.text(f.tokens[29]), std::string("save"));
    CHECK_EQ(f.text(f.tokens[32]), std::string("\xc3\xa9\xc3\xa9"));
    CHECK(!f.diagnostics.hasErrors());
}

void testNumbersAndRanges() {
    Fixture f("0 42 1_000 0xFF 0b1010 0o755 3.14 1.0e-9 2e10 0...10 1..2");
    using K = nlang::TokenKind;
    const std::vector<K> expected = {
        K::IntLiteral, K::IntLiteral, K::IntLiteral, K::IntLiteral,
        K::IntLiteral, K::IntLiteral, K::FloatLiteral, K::FloatLiteral,
        K::FloatLiteral, K::IntLiteral, K::Ellipsis, K::IntLiteral,
        K::IntLiteral, K::DotDot, K::IntLiteral, K::EndOfFile,
    };
    CHECK_EQ(f.kinds(), expected);
    CHECK(!f.diagnostics.hasErrors());
}

void testPunctuation() {
    Fixture f("-> => :: ... .. . <<= << <= < >>= >> >= > && &= & || |= | "
              "+= ++ + -= -- - *= /= %= != ! == = @ ? ~ # \x01");
    using K = nlang::TokenKind;
    const std::vector<K> expected = {
        K::Arrow,      K::FatArrow,  K::ColonColon, K::Ellipsis,
        K::DotDot,     K::Dot,       K::ShlAssign,  K::Shl,
        K::Le,         K::Lt,        K::ShrAssign,  K::Shr,
        K::Ge,         K::Gt,        K::AndAnd,     K::AmpAssign,
        K::Amp,        K::OrOr,      K::PipeAssign, K::Pipe,
        K::PlusAssign, K::PlusPlus,  K::Plus,       K::MinusAssign,
        K::MinusMinus, K::Minus,     K::StarAssign, K::SlashAssign,
        K::PercentAssign, K::Neq,    K::Bang,       K::Eq,
        K::Assign,     K::At,        K::Question,   K::Tilde,
        K::Hash,       K::Invalid,   K::EndOfFile,
    };
    CHECK_EQ(f.kinds(), expected);
    CHECK_EQ(f.diagnostics.errorCount(), std::size_t(1));
}

void testStringsCharsAndEscapes() {
    Fixture f("\"hello\" 'a' \"\\n\\t\\x1b[0m\" '\\'' \"bad\\q\"");
    using K = nlang::TokenKind;
    CHECK_EQ(f.tokens[0].kind, K::StringLiteral);
    CHECK_EQ(f.tokens[1].kind, K::CharLiteral);
    CHECK_EQ(f.tokens[2].kind, K::StringLiteral);
    CHECK_EQ(f.tokens[3].kind, K::CharLiteral);
    CHECK_EQ(f.tokens[4].kind, K::StringLiteral);
    CHECK_EQ(f.diagnostics.errorCount(), std::size_t(1));
}

void testComments() {
    Fixture f("1 // line\n2 /- outer /- inner -/ still -/ 3");
    using K = nlang::TokenKind;
    CHECK_EQ(f.kinds(), (std::vector<K>{K::IntLiteral, K::IntLiteral,
                                        K::IntLiteral, K::EndOfFile}));
    CHECK(!f.diagnostics.hasErrors());
}

void testUnterminated() {
    Fixture f("\"abc\n/- open");
    CHECK_EQ(f.diagnostics.errorCount(), std::size_t(2));
    CHECK_EQ(f.diagnostics.all()[0].stage, nlang::Stage::Lexer);
}

void testLineCol() {
    nlang::SourceManager sources;
    const auto id = sources.addFile("x.n", "one\r\n\xc3\xa9\xc3\xa9\xc3\xa9\nthree");
    const auto first = sources.lineCol(id, 0);
    CHECK_EQ(first.line, 1u);
    CHECK_EQ(first.column, 1u);

    const auto second = sources.lineCol(id, 5);
    CHECK_EQ(second.line, 2u);
    CHECK_EQ(second.column, 1u);

    // After "\xc3\xa9\xc3\xa9\xc3\xa9" (two UTF-8 bytes each) the column counts characters, not bytes.
    const auto third = sources.lineCol(id, 5 + 6);
    CHECK_EQ(third.line, 2u);
    CHECK_EQ(third.column, 4u);

    const auto last = sources.lineCol(id, 12);
    CHECK_EQ(last.line, 3u);
    CHECK_EQ(last.column, 1u);

    CHECK_EQ(std::string(sources.lineText(id, 1)), std::string("one"));
    CHECK_EQ(std::string(sources.lineText(id, 2)), std::string("\xc3\xa9\xc3\xa9\xc3\xa9"));
}

void testBomAndTokenText() {
    nlang::SourceManager sources;
    const auto id = sources.addFile("bom.n", "\xEF\xBB\xBFvar x;");
    nlang::Diagnostics diagnostics;
    nlang::Lexer lexer(sources, id, diagnostics);
    const auto tokens = lexer.tokenize();
    CHECK_EQ(tokens.size(), std::size_t(4));
    CHECK_EQ(tokens[0].kind, nlang::TokenKind::KwVar);
    CHECK_EQ(std::string(nlang::tokenText(sources.file(id), tokens[1])),
             std::string("x"));
    CHECK(!diagnostics.hasErrors());
}

} // namespace

int main() {
    testKeywordsAndIdentifiers();
    testNumbersAndRanges();
    testPunctuation();
    testStringsCharsAndEscapes();
    testComments();
    testUnterminated();
    testLineCol();
    testBomAndTokenText();

    if (g_failures == 0) {
        std::printf("All lexer tests passed\n");
        return 0;
    }

    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
}
