// --==:: N Language. ::==--
// Module: N -> Compiler -> PostProcessing

#include "nlang/postprocess/postprocess.h"
#include "nlang/llvm/passes.h"

#include <algorithm>

namespace nlang {

bool runPostProcessing(LLVMModuleRef module, LLVMTargetMachineRef targetMachine,
                       int optimizationLevel, std::string& error) {
    if (optimizationLevel < 0 || optimizationLevel > 4) {
        error = "optimization level must be between 0 and 4";
        return false;
    }
    std::string pipeline;
    if (optimizationLevel > 0) {
        pipeline = "default<O" + std::to_string(std::min(optimizationLevel, 3)) + ">";
        if (optimizationLevel == 4) pipeline += ",function(loop-unroll-full)";
    }
    return runVerifiedPasses(module, targetMachine, pipeline, error);
}

}
