// --==:: N Language. ::==--
// Module: N -> Compiler -> LLVM -> Target

#pragma once

#include <llvm-c/TargetMachine.h>

#include <string>

namespace nlang {

std::string defaultTargetTriple();
std::string normalizeTargetTriple(const std::string& triple);
bool isWindowsTarget(const std::string& triple);
bool isLinuxTarget(const std::string& triple);
bool isHostTarget(const std::string& triple);
LLVMTargetMachineRef createTargetMachine(const std::string& triple, int optLevel,
                                         std::string& error);

} // namespace nlang
