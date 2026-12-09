// --==:: N Language. ::==--
// Module: N -> Compiler -> Pipeline -> Backend

#include "nlang/pipeline/backend.h"
#include "nlang/acec/acec.h"
#include "nlang/codegen/prepare.h"
#include "nlang/postprocess/postprocess.h"

namespace nlang {

bool runBackendPipeline(LLVMModuleRef module, LLVMTargetMachineRef targetMachine,
                        const BackendPipelineOptions& options,
                        Diagnostics& diagnostics, std::string& error) {
    if (diagnostics.hasErrors()) {
        error = "compilation already has errors";
        return false;
    }
    if (options.optimizationLevel < 0 || options.optimizationLevel > 4) {
        error = "optimization level must be between 0 and 4";
        return false;
    }
    if (!prepareCompilerIR(module, targetMachine, error)) return false;
    if (options.acec && !runAcec(module, diagnostics, error)) return false;
    if (!runPostProcessing(module, targetMachine, options.optimizationLevel, error)) return false;
    if (options.acec && !runAcec(module, diagnostics, error)) return false;
    return true;
}

}
