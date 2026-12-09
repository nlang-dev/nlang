// --==:: N Language. ::==--
// Module: N -> Compiler -> Driver -> LLVM -> SelfTest

#pragma once

namespace nlang {

// Compiles a tiny LLVM module to a native object file and checks LLVM-C.
//
// outDir may be null, in which case the system temporary directory is used.
// Returns 0 on success.
int runLlvmSelftest(const char* outDir);

} // namespace nlang
