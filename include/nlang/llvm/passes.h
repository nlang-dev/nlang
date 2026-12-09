// --==:: N Language. ::==--
// Module: N -> Compiler -> LLVM -> Passes

#pragma once

#include <llvm-c/Core.h>
#include <llvm-c/TargetMachine.h>

#include <string>

namespace nlang {

bool runVerifiedPasses(LLVMModuleRef module, LLVMTargetMachineRef targetMachine,
                       const std::string& pipeline, std::string& error);

}
