// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> probe

#include "nlang/acec/acec.h"
#include "nlang/codegen/codegen.h"
#include "nlang/codegen/prepare.h"
#include "nlang/common/diagnostics.h"
#include "nlang/common/source.h"
#include "nlang/lexer/lexer.h"
#include "nlang/mir/mir.h"
#include "nlang/parser/parser.h"
#include "nlang/sema/forward_check.h"
#include "nlang/sema/sema.h"

#include <cstdio>
#include <string>

namespace {

std::string snapshot(LLVMModuleRef module) {
    char* text = LLVMPrintModuleToString(module);
    const std::string result = text ? text : "";
    LLVMDisposeMessage(text);
    return result;
}

const char* status(const nlang::Diagnostics& diagnostics) {
    if (diagnostics.hasErrors()) return "error";
    return diagnostics.warningCount() ? "warning" : "none";
}

std::string identifier(const nlang::Diagnostic& diagnostic) {
    return std::to_string(static_cast<unsigned>(diagnostic.stage)) + ":" +
        std::to_string(diagnostic.section) + ":" + std::to_string(diagnostic.code);
}

bool hasCode(const nlang::Diagnostics& diagnostics, const std::string& expected) {
    if (expected == "-") return true;
    for (const auto& diagnostic : diagnostics.all())
        if (identifier(diagnostic) == expected) return true;
    return false;
}

void printDiagnostics(const char* name, const nlang::Diagnostics& diagnostics) {
    std::printf("\"%s\":{\"status\":\"%s\",\"errors\":%zu,\"warnings\":%zu,\"ids\":[",
        name, status(diagnostics), diagnostics.errorCount(), diagnostics.warningCount());
    bool first = true;
    for (const auto& diagnostic : diagnostics.all()) {
        std::printf("%s\"%s\"", first ? "" : ",", identifier(diagnostic).c_str());
        first = false;
    }
    std::printf("]}");
}

}

int main(int argc, char** argv) {
    if (argc != 2 && argc != 6) {
        std::fprintf(stderr, "usage: safety_probe source.n [forward acec forward_code acec_code]\n");
        return 2;
    }
    nlang::SourceManager sources;
    nlang::Diagnostics frontend;
    std::string error;
    const auto source = sources.loadFile(argv[1], error);
    if (!source) { std::fprintf(stderr, "%s\n", error.c_str()); return 2; }
    nlang::Lexer lexer(sources, *source, frontend);
    nlang::Parser parser(sources, *source, lexer.tokenize(), frontend);
    auto module = parser.parseModule();
    nlang::Analyzer analyzer(module, sources, *source, frontend);
    if (frontend.hasErrors() || !analyzer.analyze() || frontend.hasErrors()) {
        frontend.printAll(stderr, sources);
        return 2;
    }
    nlang::Diagnostics forward;
    nlang::runForwardChecks(module, analyzer.model(), forward);
    nlang::optimizeModule(module);
    nlang::Codegen codegen(module, analyzer.model(), sources, *source, frontend);
    if (!codegen.generate() || frontend.hasErrors()) {
        frontend.printAll(stderr, sources);
        return 2;
    }
    nlang::Diagnostics rawAcec;
    const auto rawIR = snapshot(codegen.module());
    nlang::runAcec(codegen.module(), rawAcec, error);
    const bool rawUnchanged = rawIR == snapshot(codegen.module());
    if (!nlang::prepareCompilerIR(codegen.module(), codegen.targetMachine(), error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 2;
    }
    nlang::Diagnostics acec;
    const auto preparedIR = snapshot(codegen.module());
    nlang::runAcec(codegen.module(), acec, error);
    const bool preparedUnchanged = preparedIR == snapshot(codegen.module());
    std::printf("{");
    printDiagnostics("forward", forward);
    std::printf(",");
    printDiagnostics("acec_raw", rawAcec);
    std::printf(",");
    printDiagnostics("acec", acec);
    std::printf(",\"acec_read_only\":%s}\n", rawUnchanged && preparedUnchanged ? "true" : "false");
    forward.printAll(stderr, sources);
    acec.printAll(stderr, sources);
    if (!rawUnchanged || !preparedUnchanged) return 1;
    if (argc == 6 && (status(forward) != std::string(argv[2]) || status(acec) != std::string(argv[3]) ||
        !hasCode(forward, argv[4]) || !hasCode(acec, argv[5]))) {
        std::fprintf(stderr, "expected ForwardCheck=%s (%s), ACEC=%s (%s); got %s, %s\n",
            argv[2], argv[4], argv[3], argv[5], status(forward), status(acec));
        return 1;
    }
    return 0;
}
