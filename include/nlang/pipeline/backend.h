// --==:: N Language. ::==--
// Module: N -> Compiler -> Pipeline -> Backend

#pragma once

#include "nlang/common/diagnostics.h"

#include <llvm-c/Core.h>
#include <llvm-c/TargetMachine.h>

#include <string>

namespace nlang {

struct BackendPipelineOptions {
    int optimizationLevel = 0;
    bool acec = false;
};

bool runBackendPipeline(LLVMModuleRef module, LLVMTargetMachineRef targetMachine,
                        const BackendPipelineOptions& options,
                        Diagnostics& diagnostics, std::string& error);

}
