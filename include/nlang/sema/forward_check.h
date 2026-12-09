// --==:: N Language. ::==--
// Module: N -> Compiler -> ForwardCheck

#pragma once

#include "nlang/ast/ast.h"
#include "nlang/common/diagnostics.h"

namespace nlang {

struct SemanticModel;

void runForwardChecks(const Module& module, const SemanticModel& model,
                      Diagnostics& diagnostics);

}
