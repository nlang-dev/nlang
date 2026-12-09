// --==:: N Language. ::==--
// Module: N -> Compiler -> Backend -> Preparation

#include "nlang/codegen/prepare.h"
#include "nlang/llvm/passes.h"

namespace nlang {

bool prepareCompilerIR(LLVMModuleRef module, LLVMTargetMachineRef targetMachine,
                       std::string& error) {
    return runVerifiedPasses(module, targetMachine, "function(mem2reg)", error);
}

}
