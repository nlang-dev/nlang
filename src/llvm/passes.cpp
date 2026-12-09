// --==:: N Language. ::==--
// Module: N -> Compiler -> LLVM -> Passes

#include "nlang/llvm/passes.h"
#include "nlang/llvm/verify.h"

#include <llvm-c/Transforms/PassBuilder.h>

namespace nlang {

bool runVerifiedPasses(LLVMModuleRef module, LLVMTargetMachineRef targetMachine,
                       const std::string& pipeline, std::string& error) {
    if (!verifyLlvmModule(module, error)) return false;
    if (targetMachine == nullptr) {
        error = "target machine is not initialized";
        return false;
    }
    if (!pipeline.empty()) {
        const auto options = LLVMCreatePassBuilderOptions();
        LLVMPassBuilderOptionsSetVerifyEach(options, 1);
        const auto result = LLVMRunPasses(module, pipeline.c_str(), targetMachine, options);
        LLVMDisposePassBuilderOptions(options);
        if (result != nullptr) {
            char* message = LLVMGetErrorMessage(result);
            error = message ? message : "LLVM pass pipeline failed";
            LLVMDisposeErrorMessage(message);
            return false;
        }
    }
    return verifyLlvmModule(module, error);
}

}
