#include "MemLLVM.h"
#include "llvm/IR/PassManager.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Plugins/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/IPO/GlobalDCE.h"
#include "llvm/Transforms/InstCombine/InstCombine.h"
#include "llvm/Transforms/Scalar/ADCE.h"
#include "llvm/Transforms/Scalar/SimplifyCFG.h"

#include <cstdlib>
#include <cstring>

using namespace llvm;

namespace {

class EnforceNoJumpTablesPass : public PassInfoMixin<EnforceNoJumpTablesPass> {
public:
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &) {
    bool Changed = false;
    for (Function &F : M) {
      if (!F.isDeclaration() &&
          (!F.hasFnAttribute("no-jump-tables") ||
           F.getFnAttribute("no-jump-tables").getValueAsString() != "true")) {
        F.addFnAttr("no-jump-tables", "true");
        Changed = true;
      }
    }
    return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
  }
};

static memllvm::CleanupMode getEnvCleanupMode() {
  const char *Env = std::getenv("MEMLLVM_CLEANUP");
  if (!Env || !Env[0]) {
    return memllvm::CleanupMode::None;
  }
  StringRef Val(Env);
  if (Val.equals_insensitive("safe") || Val == "1") {
    return memllvm::CleanupMode::Safe;
  }
  return memllvm::CleanupMode::None;
}

static void addSafeCleanupPasses(ModulePassManager &MPM) {
  // Ensure newly synthesized MemLLVM helpers also forbid jump tables before
  // SimplifyCFG / codegen.
  MPM.addPass(EnforceNoJumpTablesPass());

  FunctionPassManager FPM;
  FPM.addPass(InstCombinePass());

  SimplifyCFGOptions CFGOpts;
  CFGOpts.convertSwitchToLookupTable(false);
  FPM.addPass(SimplifyCFGPass(CFGOpts));

  FPM.addPass(ADCEPass());

  MPM.addPass(createModuleToFunctionPassAdaptor(std::move(FPM)));
  MPM.addPass(GlobalDCEPass());
  MPM.addPass(VerifierPass());
}

} // namespace

namespace memllvm {

void addMemLLVMPipeline(ModulePassManager &MPM, CleanupMode Cleanup) {
  MPM.addPass(memllvm::AutoMemoryPass());
  MPM.addPass(memllvm::StlStubPass());
  MPM.addPass(memllvm::GlobalLifecyclePass());
  MPM.addPass(memllvm::GlobalSectionPass());
  MPM.addPass(memllvm::GlobalPointerPass());
  MPM.addPass(memllvm::AutoLoadLibraryPass());
  MPM.addPass(memllvm::StackStringPass());
  MPM.addPass(memllvm::ApiResolvePass());

  if (Cleanup == CleanupMode::Safe) {
    addSafeCleanupPasses(MPM);
  }
}

void runFullPipeline(Module &M, CleanupMode Cleanup) {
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
  addMemLLVMPipeline(MPM, Cleanup);
  MPM.run(M, MAM);
}

void runFullPipeline(Module &M) {
  runFullPipeline(M, CleanupMode::None);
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
            memllvm::addMemLLVMPipeline(MPM, getEnvCleanupMode());
            return true;
          }
          if (Name == "mem-llvm-cleanup-safe") {
            memllvm::addMemLLVMPipeline(MPM, memllvm::CleanupMode::Safe);
            return true;
          }
          return false;
        });

      PB.registerOptimizerLastEPCallback(
        [](ModulePassManager &MPM, OptimizationLevel Level, ThinOrFullLTOPhase Phase) {
          if (Phase == ThinOrFullLTOPhase::ThinLTOPreLink) {
            return; // Defer MemLLVM passes to ThinLTO PostLink
          }
          memllvm::addMemLLVMPipeline(MPM, getEnvCleanupMode());
        });
    }
  };
}
#endif
