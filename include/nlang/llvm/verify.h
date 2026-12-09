// --==:: N Language. ::==--
// Module: N -> Compiler -> LLVM -> Verification

#pragma once

#include <llvm-c/Core.h>

#include <string>

namespace nlang {

bool verifyLlvmModule(LLVMModuleRef module, std::string& error);

}
