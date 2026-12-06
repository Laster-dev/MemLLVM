#include "MemLLVM.h"
#include "MemLLVMUtils.h"
#include "SdkImportResolver.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"

#include <functional>
#include <set>
#include <string>

using namespace llvm;

namespace memllvm {

static bool isExternalWinApiFunc(Constant *C) {
  if (!C) return false;
  if (auto *F = dyn_cast<Function>(C->stripPointerCasts())) {
    return F->isDeclaration() && !F->isIntrinsic() &&
           !F->getName().starts_with("llvm.") &&
           !F->getName().starts_with("MemLLVM_") &&
           !isStaticShimSymbol(F->getName()) &&
           isKnownWindowsApi(F->getName());
  }
  return false;
}

static Constant *replacePointerLeavesWithNull(Constant *C) {
  if (!C) return nullptr;

  if (C->getType()->isPointerTy()) {
    if (isExternalWinApiFunc(C)) {
      return ConstantPointerNull::get(cast<PointerType>(C->getType()));
    }
    return C;
  }

  if (auto *CA = dyn_cast<ConstantArray>(C)) {
    SmallVector<Constant *, 8> Elements;
    bool Changed = false;
    for (unsigned i = 0; i < CA->getNumOperands(); ++i) {
      Constant *op = CA->getOperand(i);
      Constant *newOp = replacePointerLeavesWithNull(op);
      if (newOp != op) Changed = true;
      Elements.push_back(newOp);
    }
    return Changed ? ConstantArray::get(CA->getType(), Elements) : CA;
  }

  if (auto *CS = dyn_cast<ConstantStruct>(C)) {
    SmallVector<Constant *, 8> Elements;
    bool Changed = false;
    for (unsigned i = 0; i < CS->getNumOperands(); ++i) {
      Constant *op = CS->getOperand(i);
      Constant *newOp = replacePointerLeavesWithNull(op);
      if (newOp != op) Changed = true;
      Elements.push_back(newOp);
    }
    return Changed ? ConstantStruct::get(CS->getType(), Elements) : CS;
  }

  return C;
}

PreservedAnalyses GlobalPointerPass::run(Module &M, ModuleAnalysisManager &MAM) {
  Function *EntryFn = findOrSynthesizeEntryPoint(M);
  const bool HasEntry = EntryFn && !EntryFn->empty();
  // NOTE: no early return here. A TU without an entry point (sqlite3.c and most
  // library TUs) still owns global pointer tables that must be filled at run
  // time; those stores go into a per-TU init function which the entry TU
  // dispatches through the .mli$M table.

  struct PointerRebaseEntry {
    GlobalVariable *GV;
    SmallVector<uint32_t, 4> Path;
    Constant *Target;
    // Non-zero when the slot points at an address-taken Win32 export. Such a
    // slot cannot be filled with a link-time address (the symbol does not exist
    // in a flat image), so it is instead populated at entry time through the
    // PEB + ROR13 resolver.
    uint32_t DynamicHash = 0;
    std::string DynamicName;
    uint32_t DynamicOrdinal = 0;
    uint32_t DynamicDllHash = 0;
  };

  std::function<void(GlobalVariable *, Constant *, SmallVector<uint32_t, 4> &, SmallVector<PointerRebaseEntry, 16> &)>
      collectRebases = [&](GlobalVariable *GV, Constant *C, SmallVector<uint32_t, 4> &CurPath,
                           SmallVector<PointerRebaseEntry, 16> &Out) {
    if (!C) return;

    if (C->getType()->isPointerTy()) {
      if (isa<GlobalValue>(C) || isa<ConstantExpr>(C)) {
        // MemLLVM 2.0 unified relocation model:
        // Internal pointers & C++ vtables are kept as native read-only constants
        // so lld-link /OPT:REF & /OPT:ICF work 100% natively and the bootstrap
        // stub rebases them via the ULEB128 delta-encoded DIR64 table.
        // Only address-taken external Win32 API exports (e.g. sqlite3 aSyscall
        // storing &CreateFileW as data) need dynamic PEB resolution at startup.
        if (auto *F = dyn_cast<Function>(C->stripPointerCasts())) {
          if (F->isDeclaration() && !F->isIntrinsic() &&
              !F->getName().starts_with("llvm.") &&
              !F->getName().starts_with("MemLLVM_") &&
              !isStaticShimSymbol(F->getName()) &&
              isKnownWindowsApi(F->getName())) {
            PointerRebaseEntry Entry;
            Entry.GV = GV;
            Entry.Path = CurPath;
            Entry.Target = C;
            std::string OwningDll;
            uint32_t Ordinal = 0;
            if (probeOrdinalForApi(F->getName(), OwningDll, Ordinal)) {
              Entry.DynamicOrdinal = Ordinal;
              Entry.DynamicDllHash = calculateDynamicDllHash(OwningDll);
              Entry.DynamicName = F->getName().str();
            } else {
              Entry.DynamicHash = calculateDynamicHash(F->getName());
              Entry.DynamicName = F->getName().str();
            }
            Out.push_back(Entry);
          }
        }
      }
      return;
    }

    if (auto *CA = dyn_cast<ConstantArray>(C)) {
      for (unsigned i = 0; i < CA->getNumOperands(); ++i) {
        CurPath.push_back(i);
        collectRebases(GV, CA->getOperand(i), CurPath, Out);
        CurPath.pop_back();
      }
      return;
    }

    if (auto *CS = dyn_cast<ConstantStruct>(C)) {
      for (unsigned i = 0; i < CS->getNumOperands(); ++i) {
        CurPath.push_back(i);
        collectRebases(GV, CS->getOperand(i), CurPath, Out);
        CurPath.pop_back();
      }
      return;
    }
  };

  SmallVector<PointerRebaseEntry, 16> Rebases;
  std::set<GlobalVariable *> ModifiedGVs;

  for (GlobalVariable &GV : M.globals()) {
    if (!GV.hasInitializer())
      continue;
    if (GV.getName().starts_with("llvm."))
      continue;
    if (GV.getName().starts_with("__memllvm_init_slot_"))
      continue;

    Constant *Init = GV.getInitializer();
    if (!Init)
      continue;

    SmallVector<uint32_t, 4> CurPath;
    size_t prevCount = Rebases.size();
    collectRebases(&GV, Init, CurPath, Rebases);
    if (Rebases.size() > prevCount) {
      ModifiedGVs.insert(&GV);
    }
  }

  if (Rebases.empty())
    return PreservedAnalyses::all();

  errs() << "[MemLLVM] Running GlobalPointerPass: auto-rebasing " 
         << Rebases.size() << " pointer slot(s) across " << ModifiedGVs.size() << " global(s)\n";

  LLVMContext &Ctx = M.getContext();
  Type *Int32Ty = Type::getInt32Ty(Ctx);
  Type *PtrTy = PointerType::get(Ctx, 0);
  FunctionType *VoidFnTy = FunctionType::get(Type::getVoidTy(Ctx), false);

  // Declared lazily: only modules with address-taken APIs need it, and
  // ApiResolvePass links the real body afterwards.
  FunctionCallee ResolverFn;
  FunctionCallee ResolverByOrdinalFn;
  bool HaveResolver = false;
  bool HaveOrdinalResolver = false;
  for (auto &Entry : Rebases) {
    if (Entry.DynamicOrdinal) { HaveOrdinalResolver = true; }
    else if (Entry.DynamicHash) { HaveResolver = true; }
  }
  if (HaveResolver) {
    ResolverFn = M.getOrInsertFunction(
        "MemLLVM_GetApiAddress",
        FunctionType::get(PtrTy, {Int32Ty}, false));
    unsigned NumDynamic = 0;
    for (auto &Entry : Rebases) if (Entry.DynamicHash) ++NumDynamic;
    errs() << "[MemLLVM] GlobalPointerPass: resolving " << NumDynamic
           << " address-taken API pointer(s) via PEB/ROR13 at entry\n";
  }
  if (HaveOrdinalResolver) {
    ResolverByOrdinalFn = M.getOrInsertFunction(
        "MemLLVM_GetApiAddressByOrdinal",
        FunctionType::get(PtrTy, {Int32Ty, Int32Ty}, false));
    unsigned NumDynamicOrd = 0;
    for (auto &Entry : Rebases) if (Entry.DynamicOrdinal) ++NumDynamicOrd;
    errs() << "[MemLLVM] GlobalPointerPass: resolving " << NumDynamicOrd
           << " address-taken ordinal API pointer(s) via PEB/Ordinal at entry\n";
  }

  auto emitRebaseStore = [&](IRBuilder<> &B, const PointerRebaseEntry &Entry) {
    Value *SlotPtr = nullptr;
    if (Entry.Path.empty()) {
      SlotPtr = Entry.GV;
    } else {
      SmallVector<Value *, 5> GepIndices;
      GepIndices.push_back(ConstantInt::get(Int32Ty, 0));
      for (uint32_t idx : Entry.Path) {
        GepIndices.push_back(ConstantInt::get(Int32Ty, idx));
      }
      SlotPtr = B.CreateInBoundsGEP(Entry.GV->getValueType(), Entry.GV, GepIndices);
    }

    if (Entry.DynamicOrdinal) {
      Value *FnPtr = B.CreateCall(
          ResolverByOrdinalFn,
          {ConstantInt::get(Int32Ty, Entry.DynamicDllHash),
           ConstantInt::get(Int32Ty, Entry.DynamicOrdinal)},
          Entry.DynamicName + ".ptr");
      B.CreateStore(FnPtr, SlotPtr);
    } else if (Entry.DynamicHash) {
      Value *FnPtr = B.CreateCall(
          ResolverFn, {ConstantInt::get(Int32Ty, Entry.DynamicHash)},
          Entry.DynamicName + ".ptr");
      B.CreateStore(FnPtr, SlotPtr);
    } else {
      B.CreateStore(Entry.Target, SlotPtr);
    }
  };

  // Group rebases by owning GlobalVariable so COMDAT globals (e.g. C++ vtables)
  // get an associative .rdata$mlim slot bound to GV->getComdat(). When lld-link
  // /OPT:REF discards an unused vtable COMDAT, its associative init slot and
  // rebase helper are automatically dead-stripped too!
  DenseMap<GlobalVariable *, SmallVector<const PointerRebaseEntry *, 8>> RebasesByGV;
  SmallVector<GlobalVariable *, 32> OrderedGVs;
  for (const auto &Entry : Rebases) {
    auto &Vec = RebasesByGV[Entry.GV];
    if (Vec.empty()) OrderedGVs.push_back(Entry.GV);
    Vec.push_back(&Entry);
  }

  SmallVector<const PointerRebaseEntry *, 16> EagerRebases;
  SmallVector<GlobalValue *, 32> AssociatedSlots;
  uint32_t ModHash = calculateRor13(M.getModuleIdentifier());
  unsigned ComdatRebaseCount = 0;

  for (GlobalVariable *GV : OrderedGVs) {
    auto &Entries = RebasesByGV[GV];
    // Promote non-COMDAT globals (including anonymous-namespace InternalLinkage
    // vtables and plain ExternalLinkage pointer tables without custom sections)
    // into their own COMDAT so their .rdata$mlim rebase slot can be associative
    // and 100% dead-stripped by lld-link /OPT:REF when unused.
    if (!GV->hasComdat() && !GV->hasSection()) {
      if (GV->hasLocalLinkage()) {
        std::string UniqueName =
            (GV->getName() + ".ml_" + std::to_string(ModHash) + "_" +
             std::to_string(ComdatRebaseCount))
                .str();
        GV->setName(UniqueName);
        GV->setLinkage(GlobalValue::LinkOnceODRLinkage);
        Comdat *C = M.getOrInsertComdat(GV->getName());
        C->setSelectionKind(Comdat::Any);
        GV->setComdat(C);
      } else if (GV->getLinkage() == GlobalValue::ExternalLinkage ||
                 GV->getLinkage() == GlobalValue::LinkOnceODRLinkage ||
                 GV->getLinkage() == GlobalValue::WeakODRLinkage) {
        Comdat *C = M.getOrInsertComdat(GV->getName());
        C->setSelectionKind(Comdat::Any);
        GV->setComdat(C);
      }
    }

    if (GV->hasComdat()) {
      std::string Tag = std::to_string(ModHash) + "_" + std::to_string(ComdatRebaseCount++);
      Function *RebaseFn = Function::Create(
          VoidFnTy, GlobalValue::InternalLinkage,
          "__memllvm_rebase_" + Tag, &M);
      RebaseFn->addFnAttr(Attribute::NoUnwind);
      BasicBlock *BB = BasicBlock::Create(Ctx, "entry", RebaseFn);
      IRBuilder<> RB(BB);
      for (const PointerRebaseEntry *E : Entries) {
        emitRebaseStore(RB, *E);
      }
      RB.CreateRetVoid();

      auto *SlotGV = new GlobalVariable(
          M, PtrTy, /*isConstant=*/true,
          GlobalValue::InternalLinkage, RebaseFn,
          "__memllvm_init_slot_c_" + Tag);
      SlotGV->setSection(".rdata$mlim");
      SlotGV->setAlignment(Align(8));
      SlotGV->setComdat(GV->getComdat());
      AssociatedSlots.push_back(SlotGV);
    } else {
      for (const PointerRebaseEntry *E : Entries) {
        EagerRebases.push_back(E);
      }
    }
  }

  if (!AssociatedSlots.empty()) {
    appendToCompilerUsed(M, AssociatedSlots);
    errs() << "[MemLLVM] GlobalPointerPass: emitted " << AssociatedSlots.size()
           << " associative COMDAT rebase slot(s) for /OPT:REF dead-stripping\n";
  }

  if (!EagerRebases.empty()) {
    Instruction *InsertBefore = nullptr;
    Function *TuInit = nullptr;
    if (HasEntry) {
      InsertBefore = &*EntryFn->getEntryBlock().getFirstInsertionPt();
      for (Instruction &I : EntryFn->getEntryBlock()) {
        if (auto *CI = dyn_cast<CallInst>(&I)) {
          if (getDirectCallee(*CI) && getDirectCallee(*CI)->getName() == "LoadLibraryA") {
            InsertBefore = I.getNextNode();
          }
        }
      }
    } else {
      TuInit = getOrCreateTuInit(M);
      InsertBefore = &*TuInit->getEntryBlock().getFirstInsertionPt();
    }

    IRBuilder<> Builder(InsertBefore);
    Function *TargetFn = InsertBefore->getFunction();
    if (InsertBefore->getDebugLoc()) {
      Builder.SetCurrentDebugLocation(InsertBefore->getDebugLoc());
    } else if (TargetFn && TargetFn->getSubprogram()) {
      Builder.SetCurrentDebugLocation(DILocation::get(Ctx, 0, 0, TargetFn->getSubprogram()));
    }

    for (const PointerRebaseEntry *E : EagerRebases) {
      emitRebaseStore(Builder, *E);
    }

    if (!HasEntry) {
      registerTuInit(M, TuInit);
      errs() << "[MemLLVM] GlobalPointerPass: initialisation deferred to @"
             << TuInit->getName() << " (dispatched from the entry TU)\n";
    }
  }

  for (GlobalVariable *GV : ModifiedGVs) {
    errs() << "[MemLLVM] Auto-rebasing global/vtable: @" << GV->getName() << "\n";
    // Replace only pointer leaves with null, preserving all non-pointer fields (integers, enums, floats)
    Constant *CleanInit = replacePointerLeavesWithNull(GV->getInitializer());
    GV->setInitializer(CleanInit);
    // Mark non-constant so LLVM optimizer does not constant-fold loads from dynamic rebased slots to null,
    // and prevent LLVM's ConstantMerge from collapsing distinct vtables sharing identical zero-initializers.
    GV->setConstant(false);
    GV->setUnnamedAddr(GlobalValue::UnnamedAddr::None);
    if (GV->hasSection() && GV->getSection().starts_with(".text")) {
      GV->setSection("");
    }
  }

  return PreservedAnalyses::none();
}

} // namespace memllvm
