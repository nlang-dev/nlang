// --==:: N Language. ::==--
// Module: N -> Compiler -> Backend -> Preparation

#pragma once

#include <llvm-c/Core.h>
#include <llvm-c/TargetMachine.h>

#include <string>

namespace nlang {

bool prepareCompilerIR(LLVMModuleRef module, LLVMTargetMachineRef targetMachine,
                       std::string& error);

}
