// --==:: N Language. ::==--
// Module: N -> Compiler -> LLVM -> Target

#include "nlang/llvm/target.h"

#include <llvm-c/Core.h>
#include <llvm-c/Target.h>

namespace nlang {
namespace {

std::string architecture(const std::string& triple) {
    return triple.substr(0, triple.find('-'));
}

void initializeTargets() {
    static const bool initialized = [] {
        LLVMInitializeX86TargetInfo();
        LLVMInitializeX86Target();
        LLVMInitializeX86TargetMC();
        LLVMInitializeX86AsmPrinter();
        LLVMInitializeAArch64TargetInfo();
        LLVMInitializeAArch64Target();
        LLVMInitializeAArch64TargetMC();
        LLVMInitializeAArch64AsmPrinter();
        return true;
    }();
    (void)initialized;
}

} // namespace

std::string normalizeTargetTriple(const std::string& triple) {
    char* normalized = LLVMNormalizeTargetTriple(triple.c_str());
    std::string result = normalized != nullptr ? normalized : triple;
    LLVMDisposeMessage(normalized);
    return result;
}

std::string defaultTargetTriple() {
    char* triple = LLVMGetDefaultTargetTriple();
    std::string result = normalizeTargetTriple(triple != nullptr ? triple : "");
    LLVMDisposeMessage(triple);
    return result;
}

bool isWindowsTarget(const std::string& triple) {
    return triple.find("-windows") != std::string::npos;
}

bool isLinuxTarget(const std::string& triple) {
    return triple.find("-linux") != std::string::npos;
}

bool isHostTarget(const std::string& triple) {
    const std::string host = defaultTargetTriple();
    return architecture(triple) == architecture(host) &&
           ((isWindowsTarget(triple) && isWindowsTarget(host)) ||
            (isLinuxTarget(triple) && isLinuxTarget(host)));
}

LLVMTargetMachineRef createTargetMachine(const std::string& triple, int optLevel,
                                         std::string& error) {
    const std::string arch = architecture(triple);
    if ((arch != "x86_64" && arch != "aarch64") ||
        (!isWindowsTarget(triple) && !isLinuxTarget(triple))) {
        error = "unsupported target '" + triple +
                "': expected x86_64 or aarch64 on Windows or Linux";
        return nullptr;
    }

    initializeTargets();
    LLVMTargetRef target = nullptr;
    char* message = nullptr;
    if (LLVMGetTargetFromTriple(triple.c_str(), &target, &message) != 0) {
        error = message != nullptr ? message : "target is unavailable: " + triple;
        LLVMDisposeMessage(message);
        return nullptr;
    }

    std::string cpu = arch == "x86_64" ? "x86-64" : "generic";
    std::string features;
    if (optLevel >= 3 && isHostTarget(triple)) {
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

    LLVMCodeGenOptLevel level = LLVMCodeGenLevelDefault;
    if (optLevel <= 0) level = LLVMCodeGenLevelNone;
    else if (optLevel == 1) level = LLVMCodeGenLevelLess;
    else if (optLevel >= 3) level = LLVMCodeGenLevelAggressive;

    LLVMTargetMachineRef machine = LLVMCreateTargetMachine(
        target, triple.c_str(), cpu.c_str(), features.c_str(), level,
        isLinuxTarget(triple) ? LLVMRelocPIC : LLVMRelocDefault,
        LLVMCodeModelDefault);
    if (machine == nullptr) {
        error = "cannot create target machine for " + triple;
    }
    return machine;
}

} // namespace nlang
