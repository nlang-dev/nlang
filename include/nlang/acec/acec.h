// --==:: N Language. ::==--
// Module: N -> Compiler -> ACEC

#pragma once

#include "nlang/common/diagnostics.h"

#include <llvm-c/Core.h>

#include <string>

namespace nlang {

bool runAcec(LLVMModuleRef module, Diagnostics& diagnostics, std::string& error);

}
