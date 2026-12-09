// --==:: N Language. ::==--
// Module: N -> Compiler -> LLVM -> Verification

#include "nlang/llvm/verify.h"

#include <llvm-c/Analysis.h>

namespace nlang {

bool verifyLlvmModule(LLVMModuleRef module, std::string& error) {
    error.clear();
    if (module == nullptr) {
        error = "LLVM module is not initialized";
        return false;
    }
    char* message = nullptr;
    const bool valid = LLVMVerifyModule(module, LLVMReturnStatusAction, &message) == 0;
    if (!valid) error = message ? message : "LLVM module verification failed";
    LLVMDisposeMessage(message);
    return valid;
}

}
