// --==:: N Language. ::==--
// Module: N -> Compiler -> Core -> MIR

#pragma once

#include "nlang/ast/ast.h"

namespace nlang {

// Counters for the mid-level optimization stage.
struct MirStats {
    unsigned folded = 0;
    unsigned deadStatements = 0;
    unsigned simplifiedBranches = 0;
};

// Mid-level optimization stage between sema and codegen (WIP, AST-based):
// constant folding, constant branch elimination and dead statement removal.
// Never changes observable behavior.
MirStats optimizeModule(Module& module);

} // namespace nlang
