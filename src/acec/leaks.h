// --==:: N Language. ::==--
// Module: N -> Compiler -> ACEC -> Leaks

#pragma once

#include "nlang/common/diagnostics.h"

#include <llvm-c/Core.h>

namespace nlang {

void checkMemoryLeaks(LLVMModuleRef module, Diagnostics& diagnostics);

}
