#include "MemLLVM.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace memllvm {

PreservedAnalyses StlStubPass::run(Module &M, ModuleAnalysisManager &MAM) {
  LLVMContext &Ctx = M.getContext();
  Type *Int32Ty = Type::getInt32Ty(Ctx);
  bool Changed = false;

  auto getOrInsertExitProcess = [&]() -> FunctionCallee {
    return M.getOrInsertFunction("ExitProcess", FunctionType::get(Type::getVoidTy(Ctx), {Int32Ty}, false));
  };

  auto synthesizeAbort = [&](Function *F, uint32_t code) {
    if (!F || !F->isDeclaration()) return;
    Comdat *C = M.getOrInsertComdat(F->getName());
    C->setSelectionKind(Comdat::Any);
    F->setComdat(C);
    F->setLinkage(GlobalValue::LinkOnceODRLinkage);

    BasicBlock *BB = BasicBlock::Create(Ctx, "entry", F);
    IRBuilder<> B(BB);
    B.CreateCall(getOrInsertExitProcess(), {ConstantInt::get(Int32Ty, code)});
    B.CreateUnreachable();
    Changed = true;
    if (getenv("MEMLLVM_VERBOSE")) {
      errs() << "[MemLLVM] StlStubPass: Synthesized fatal stub " << F->getName() 
             << " (ExitProcess 0x" << Twine::utohexstr(code) << ")\n";
    }
  };

  auto synthesizeNoop = [&](Function *F) {
    if (!F || !F->isDeclaration()) return;
    Comdat *C = M.getOrInsertComdat(F->getName());
    C->setSelectionKind(Comdat::Any);
    F->setComdat(C);
    F->setLinkage(GlobalValue::LinkOnceODRLinkage);

    BasicBlock *BB = BasicBlock::Create(Ctx, "entry", F);
    IRBuilder<> B(BB);
    if (F->getReturnType()->isVoidTy()) {
      B.CreateRetVoid();
    } else {
      B.CreateRet(Constant::getNullValue(F->getReturnType()));
    }
    Changed = true;
    if (getenv("MEMLLVM_VERBOSE")) {
      errs() << "[MemLLVM] StlStubPass: Synthesized no-op stub " << F->getName() << "\n";
    }
  };

  struct FatalStubEntry {
    const char *name;
    uint32_t code;
  };

  FatalStubEntry stubs[] = {
    {"?_Xbad_alloc@std@@YAXXZ",               0xC0000017},
    {"?_Throw_bad_alloc@std@@YAXXZ",           0xC0000017},
    {"?_Throw_bad_array_new_length@std@@YAXXZ",0xC0000017},
    {"?_Xlength_error@std@@YAXPEBD@Z",         0xC0000005},
    {"?_Xout_of_range@std@@YAXPEBD@Z",         0xC000008C},
    {"?_Xinvalid_argument@std@@YAXPEBD@Z",     0xC000000D},
    {"?_Xoverflow_error@std@@YAXPEBD@Z",       0xC0000095},
    {"?_Xruntime_error@std@@YAXPEBD@Z",        0xC0000001},
    {"_invalid_parameter_noinfo_noreturn",     0xC000000D},
    {"_purecall",                              0xC0000025},
    {"?_Xregex_error@std@@YAXW4error_type@regex_constants@1@@Z", 0xC0000002},
    {"?_Xbad_function_call@std@@YAXXZ",        0xC0000003},
    {"?_XGetLastError@std@@YAXXZ",             0xC0000001}
  };

  for (const auto &s : stubs) {
    if (Function *F = M.getFunction(s.name)) {
      synthesizeAbort(F, s.code);
    }
  }

  const char *noopFns[] = {
    "__std_exception_copy",
    "__std_exception_destroy",
    "?_Set_raise_handler@std@@YAP6AXAEBVexception@stdext@@@ZP6AX0@Z@Z",
    "?uncaught_exception@std@@YA_NXZ",
    "?uncaught_exceptions@std@@YAHXZ",
    "_Init_thread_lock",
    "_Init_thread_unlock"
  };
  for (const char *name : noopFns) {
    if (Function *F = M.getFunction(name)) {
      synthesizeNoop(F);
    }
  }

  // Synthesize std::_Raise_handler global function pointer if declared
  if (GlobalVariable *GV = M.getGlobalVariable("?_Raise_handler@std@@3P6AXAEBVexception@stdext@@@ZEA")) {
    if (GV->isDeclaration()) {
      GV->setInitializer(ConstantPointerNull::get(cast<PointerType>(GV->getValueType())));
      GV->setConstant(false);
      GV->setLinkage(GlobalValue::InternalLinkage);
      Changed = true;
      errs() << "[MemLLVM] StlStubPass: Synthesized std::_Raise_handler = nullptr\n";
    }
  }

  // Synthesize const type_info::`vftable' dummy pointer if declared
  if (GlobalVariable *GV = M.getGlobalVariable("??_7type_info@@6B@")) {
    if (GV->isDeclaration()) {
      Comdat *C = M.getOrInsertComdat(GV->getName());
      C->setSelectionKind(Comdat::Any);
      GV->setComdat(C);
      GV->setLinkage(GlobalValue::LinkOnceODRLinkage);
      GV->setInitializer(Constant::getNullValue(GV->getValueType()));
      Changed = true;
      errs() << "[MemLLVM] StlStubPass: Synthesized type_info::`vftable`\n";
    }
  }

  // =========================================================================
  // 1. Thread-Safe Statics Support: Localize _Init_thread_epoch and synthesize helpers
  // =========================================================================
  if (GlobalVariable *EpochGV = M.getGlobalVariable("_Init_thread_epoch")) {
    EpochGV->setThreadLocal(false);
    EpochGV->setInitializer(ConstantInt::get(Int32Ty, 0x80000000));
    EpochGV->setLinkage(GlobalValue::InternalLinkage);
    Changed = true;
    errs() << "[MemLLVM] StlStubPass: Localized _Init_thread_epoch to non-TLS global\n";
  }

  if (Function *F = M.getFunction("_Init_thread_header")) {
    if (F->isDeclaration()) {
      Comdat *C = M.getOrInsertComdat(F->getName());
      C->setSelectionKind(Comdat::Any);
      F->setComdat(C);
      F->setLinkage(GlobalValue::LinkOnceODRLinkage);

      BasicBlock *EntryBB = BasicBlock::Create(Ctx, "entry", F);
      BasicBlock *LoopBB = BasicBlock::Create(Ctx, "loop", F);
      BasicBlock *TryWinBB = BasicBlock::Create(Ctx, "try_win", F);
      BasicBlock *WaitBB = BasicBlock::Create(Ctx, "wait", F);
      BasicBlock *DoneBB = BasicBlock::Create(Ctx, "done", F);

      IRBuilder<> B(EntryBB);
      Value *pOnce = F->getArg(0);
      B.CreateBr(LoopBB);

      B.SetInsertPoint(LoopBB);
      LoadInst *Guard = B.CreateLoad(Int32Ty, pOnce, "guard");
      Guard->setAtomic(AtomicOrdering::Acquire);
      Value *IsZero = B.CreateICmpEQ(Guard, ConstantInt::get(Int32Ty, 0));
      Value *IsOne = B.CreateICmpEQ(Guard, ConstantInt::get(Int32Ty, 1));
      B.CreateCondBr(IsZero, TryWinBB, WaitBB);

      B.SetInsertPoint(TryWinBB);
      AtomicCmpXchgInst *Cmp = B.CreateAtomicCmpXchg(
          pOnce, ConstantInt::get(Int32Ty, 0), ConstantInt::get(Int32Ty, -1),
          Align(4), AtomicOrdering::AcquireRelease, AtomicOrdering::Monotonic);
      Value *Won = B.CreateExtractValue(Cmp, 1);
      B.CreateCondBr(Won, DoneBB, LoopBB);

      B.SetInsertPoint(WaitBB);
      B.CreateCondBr(IsOne, DoneBB, LoopBB);

      B.SetInsertPoint(DoneBB);
      B.CreateRetVoid();
      Changed = true;
      errs() << "[MemLLVM] StlStubPass: Synthesized _Init_thread_header\n";
    }
  }

  if (Function *F = M.getFunction("_Init_thread_footer")) {
    if (F->isDeclaration()) {
      Comdat *C = M.getOrInsertComdat(F->getName());
      C->setSelectionKind(Comdat::Any);
      F->setComdat(C);
      F->setLinkage(GlobalValue::LinkOnceODRLinkage);

      BasicBlock *BB = BasicBlock::Create(Ctx, "entry", F);
      IRBuilder<> B(BB);
      Value *pOnce = F->getArg(0);
      StoreInst *Store = B.CreateStore(ConstantInt::get(Int32Ty, 1), pOnce);
      Store->setAtomic(AtomicOrdering::Release);
      if (GlobalVariable *EpochGV = M.getGlobalVariable("_Init_thread_epoch")) {
        StoreInst *EpochStore = B.CreateStore(ConstantInt::get(Int32Ty, 1), EpochGV);
        EpochStore->setAtomic(AtomicOrdering::Release);
      }
      B.CreateRetVoid();
      Changed = true;
      errs() << "[MemLLVM] StlStubPass: Synthesized _Init_thread_footer\n";
    }
  }

  if (Function *F = M.getFunction("_Init_thread_abort")) {
    if (F->isDeclaration()) {
      Comdat *C = M.getOrInsertComdat(F->getName());
      C->setSelectionKind(Comdat::Any);
      F->setComdat(C);
      F->setLinkage(GlobalValue::LinkOnceODRLinkage);

      BasicBlock *BB = BasicBlock::Create(Ctx, "entry", F);
      IRBuilder<> B(BB);
      Value *pOnce = F->getArg(0);
      StoreInst *Store = B.CreateStore(ConstantInt::get(Int32Ty, 0), pOnce);
      Store->setAtomic(AtomicOrdering::Release);
      B.CreateRetVoid();
      Changed = true;
      errs() << "[MemLLVM] StlStubPass: Synthesized _Init_thread_abort\n";
    }
  }

  // =========================================================================
  // 2. Real atexit / __cxa_atexit are provided by LTL runtime (crt_mem.cpp)
  // =========================================================================

  // =========================================================================
  // 3. Native Emulated TLS: Lower ALL thread_local accesses (both
  //    llvm.threadlocal.address intrinsics AND direct/ConstantExpr uses such
  //    as dynamic thread_local constructors and $TSS guards) to
  //    MemLLVM_GetThreadLocalAddress.
  // =========================================================================
  SmallVector<GlobalVariable *, 16> ThreadLocalGVs;
  for (GlobalVariable &GV : M.globals()) {
    if (GV.isThreadLocal()) {
      ThreadLocalGVs.push_back(&GV);
    }
  }

  SmallVector<Function *, 4> TlsIntrinsicFns;
  for (Function &F : M) {
    if (F.getName().starts_with("llvm.threadlocal.address")) {
      TlsIntrinsicFns.push_back(&F);
    }
  }

  if (!TlsIntrinsicFns.empty() || !ThreadLocalGVs.empty()) {
    Type *PtrTy = PointerType::getUnqual(Ctx);
    Type *Int64Ty = Type::getInt64Ty(Ctx);
    FunctionCallee GetTlsCallee = M.getOrInsertFunction(
        "MemLLVM_GetThreadLocalAddress",
        FunctionType::get(PtrTy, {PtrTy, Int64Ty, PtrTy}, false));

    struct TlsDesc {
      GlobalVariable *IndexGV;
      uint64_t AllocSize;
      GlobalVariable *TemplGV;
    };

    auto getOrCreateTlsDesc = [&](GlobalVariable *GV) -> TlsDesc {
      Type *ValTy = GV->getValueType();
      uint64_t AllocSize = M.getDataLayout().getTypeAllocSize(ValTy);
      if (AllocSize == 0) AllocSize = 1;

      std::string IndexName = (GV->getName() + ".tl_index").str();
      GlobalVariable *IndexGV = M.getGlobalVariable(IndexName, /*AllowInternal=*/true);
      if (!IndexGV) {
        IndexGV = new GlobalVariable(
            M, Int32Ty, false, GlobalValue::InternalLinkage,
            ConstantInt::get(Int32Ty, 0), IndexName);
      }

      std::string TemplName = (GV->getName() + ".tl_templ").str();
      GlobalVariable *TemplGV = M.getGlobalVariable(TemplName, /*AllowInternal=*/true);
      if (!TemplGV) {
        Constant *Init = GV->hasInitializer() ? GV->getInitializer() : Constant::getNullValue(ValTy);
        TemplGV = new GlobalVariable(
            M, ValTy, true, GlobalValue::InternalLinkage,
            Init, TemplName);
      }

      return {IndexGV, AllocSize, TemplGV};
    };

    auto emitGetTlsCall = [&](Instruction *InsertBefore, GlobalVariable *GV) -> Value * {
      TlsDesc Desc = getOrCreateTlsDesc(GV);
      IRBuilder<> B(InsertBefore);
      if (InsertBefore->getDebugLoc()) {
        B.SetCurrentDebugLocation(InsertBefore->getDebugLoc());
      } else if (InsertBefore->getFunction() && InsertBefore->getFunction()->getSubprogram()) {
        B.SetCurrentDebugLocation(DILocation::get(Ctx, 0, 0, InsertBefore->getFunction()->getSubprogram()));
      }
      return B.CreateCall(GetTlsCallee, {Desc.IndexGV, ConstantInt::get(Int64Ty, Desc.AllocSize), Desc.TemplGV});
    };

    // 3a. Lower llvm.threadlocal.address(@GV) intrinsic calls
    for (Function *TlsFn : TlsIntrinsicFns) {
      SmallVector<CallInst *, 16> TlsCalls;
      for (User *U : TlsFn->users()) {
        if (auto *CI = dyn_cast<CallInst>(U)) {
          TlsCalls.push_back(CI);
        }
      }

      for (CallInst *CI : TlsCalls) {
        Value *Arg = CI->getArgOperand(0);
        auto *GV = dyn_cast<GlobalVariable>(Arg->stripPointerCasts());
        if (!GV) continue;

        Value *Res = emitGetTlsCall(CI, GV);
        CI->replaceAllUsesWith(Res);
        CI->eraseFromParent();
        Changed = true;
        errs() << "[MemLLVM] StlStubPass: Lowered thread_local access for @" << GV->getName() << "\n";
      }
    }

    // 3b. Lower any remaining direct Instruction / ConstantExpr uses of thread_local GVs
    //     (e.g. dynamic thread_local constructors, $TSS guards, GEP ConstantExprs into TLS structs)
    for (GlobalVariable *GV : ThreadLocalGVs) {
      // First expand any ConstantExpr (including nested ones) using GV into Instructions at their use sites
      bool ExpandedAny = true;
      while (ExpandedAny) {
        ExpandedAny = false;
        SmallVector<ConstantExpr *, 16> Stack;
        SmallVector<ConstantExpr *, 16> Discovered;
        for (User *U : GV->users()) {
          if (auto *CE = dyn_cast<ConstantExpr>(U)) {
            Stack.push_back(CE);
          }
        }
        while (!Stack.empty()) {
          ConstantExpr *CE = Stack.pop_back_val();
          Discovered.push_back(CE);
          for (User *U : CE->users()) {
            if (auto *NestedCE = dyn_cast<ConstantExpr>(U)) {
              Stack.push_back(NestedCE);
            }
          }
        }
        for (auto It = Discovered.rbegin(); It != Discovered.rend(); ++It) {
          ConstantExpr *CE = *It;
          SmallVector<User *, 8> CEUsers(CE->user_begin(), CE->user_end());
          for (User *U : CEUsers) {
            if (auto *I = dyn_cast<Instruction>(U)) {
              if (auto *PN = dyn_cast<PHINode>(I)) {
                for (unsigned idx = 0; idx < PN->getNumIncomingValues(); ++idx) {
                  if (PN->getIncomingValue(idx) == CE) {
                    Instruction *Expanded = CE->getAsInstruction();
                    Expanded->insertBefore(PN->getIncomingBlock(idx)->getTerminator()->getIterator());
                    if (I->getDebugLoc()) Expanded->setDebugLoc(I->getDebugLoc());
                    PN->setIncomingValue(idx, Expanded);
                    ExpandedAny = true;
                  }
                }
              } else {
                Instruction *Expanded = CE->getAsInstruction();
                Expanded->insertBefore(I->getIterator());
                if (I->getDebugLoc()) Expanded->setDebugLoc(I->getDebugLoc());
                I->replaceUsesOfWith(CE, Expanded);
                ExpandedAny = true;
              }
            }
          }
        }
      }

      // Now replace every Instruction use of GV directly with MemLLVM_GetThreadLocalAddress
      SmallVector<Instruction *, 16> InstUsers;
      for (User *U : GV->users()) {
        if (auto *I = dyn_cast<Instruction>(U)) {
          InstUsers.push_back(I);
        }
      }
      for (Instruction *I : InstUsers) {
        if (auto *PN = dyn_cast<PHINode>(I)) {
          for (unsigned idx = 0; idx < PN->getNumIncomingValues(); ++idx) {
            if (PN->getIncomingValue(idx) == GV) {
              Value *Res = emitGetTlsCall(PN->getIncomingBlock(idx)->getTerminator(), GV);
              PN->setIncomingValue(idx, Res);
            }
          }
        } else {
          Value *Res = emitGetTlsCall(I, GV);
          I->replaceUsesOfWith(GV, Res);
        }
        Changed = true;
      }

      if (!InstUsers.empty()) {
        errs() << "[MemLLVM] StlStubPass: Lowered " << InstUsers.size()
               << " direct thread_local use(s) for @" << GV->getName() << "\n";
      }

      GV->setThreadLocal(false);
    }
  }

  // =========================================================================
  // 4. std::format & Floating-Point Ryu Tables Auto-Link Detection
  // Only when format / ryu symbols are actually referenced in this module,
  // notify the user and inject auto-linking for ltl_format.lib.
  // When not referenced, do not touch or link format tables.
  // =========================================================================
  bool UsesFormatTables = false;
  for (const GlobalVariable &GV : M.globals()) {
    if (GV.isDeclaration()) {
      StringRef Name = GV.getName();
      if (Name.contains("__POW10_SPLIT") || 
          Name.contains("__DOUBLE_POW5_") || 
          Name.contains("_General_precision_tables_2")) {
        UsesFormatTables = true;
        break;
      }
    }
  }

  if (UsesFormatTables) {
    errs() << "[MemLLVM] Detected std::format / floating-point charconv usage: automatically auto-linking Ryu conversion tables (ltl_format.lib)\n";
    NamedMDNode *DepLibs = M.getOrInsertNamedMetadata("llvm.dependent-libraries");
    Metadata *LibMD = MDString::get(Ctx, "ltl_format.lib");
    MDNode *LibNode = MDNode::get(Ctx, LibMD);
    DepLibs->addOperand(LibNode);
    Changed = true;
  }

  return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

} // namespace memllvm
