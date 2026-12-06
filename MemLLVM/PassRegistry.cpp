#include "MemLLVM.h"
#include "llvm/IR/PassManager.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Plugins/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

static void runPipeline(ModulePassManager &MPM) {
  MPM.addPass(memllvm::AutoMemoryPass());
  MPM.addPass(memllvm::StlStubPass());
  MPM.addPass(memllvm::GlobalLifecyclePass());
  MPM.addPass(memllvm::GlobalSectionPass());
  MPM.addPass(memllvm::GlobalPointerPass());
  MPM.addPass(memllvm::AutoLoadLibraryPass());
  MPM.addPass(memllvm::StackStringPass());
  MPM.addPass(memllvm::ApiResolvePass());
}

namespace memllvm {
void runFullPipeline(Module &M) {
  LoopAnalysisManager LAM;
  FunctionAnalysisManager FAM;
  CGSCCAnalysisManager CGAM;
  ModuleAnalysisManager MAM;

  PassBuilder PB;
  PB.registerModuleAnalyses(MAM);
  PB.registerCGSCCAnalyses(CGAM);
  PB.registerFunctionAnalyses(FAM);
  PB.registerLoopAnalyses(LAM);
  PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

  ModulePassManager MPM;
  runPipeline(MPM);
  MPM.run(M, MAM);
}
} // namespace memllvm

#ifndef MEMLLVM_STATIC_LINK
extern "C" LLVM_ATTRIBUTE_WEAK PassPluginLibraryInfo llvmGetPassPluginInfo() {
  return {
    LLVM_PLUGIN_API_VERSION,
    "MemLLVM",
    LLVM_VERSION_STRING,
    [](PassBuilder &PB) {
      errs() << "[MemLLVM] Plugin registered successfully! (Modular Architecture)\n";

      PB.registerPipelineParsingCallback(
        [](StringRef Name, ModulePassManager &MPM, ArrayRef<PassBuilder::PipelineElement>) {
          if (Name == "mem-llvm") {
            runPipeline(MPM);
            return true;
          }
          return false;
        });

      PB.registerOptimizerLastEPCallback(
        [](ModulePassManager &MPM, OptimizationLevel Level, ThinOrFullLTOPhase Phase) {
          if (Phase == ThinOrFullLTOPhase::ThinLTOPreLink) {
            return; // Defer MemLLVM passes to ThinLTO PostLink
          }
          runPipeline(MPM);
        });
    }
  };
}
#endif
