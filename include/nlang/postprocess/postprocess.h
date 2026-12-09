// --==:: N Language. ::==--
// Module: N -> Compiler -> PostProcessing

#pragma once

#include <llvm-c/Core.h>
#include <llvm-c/TargetMachine.h>

#include <string>

namespace nlang {

bool runPostProcessing(LLVMModuleRef module, LLVMTargetMachineRef targetMachine,
                       int optimizationLevel, std::string& error);

}
