#include "MemLLVMUtils.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/Twine.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#pragma comment(lib, "bcrypt.lib")
#endif

using namespace llvm;

namespace memllvm {

uint32_t HashConfig::hash(StringRef str) const {
  uint32_t h = Seed;
  for (unsigned char c : str) {
    h = (h >> Rot) | (h << (32 - Rot));
    h += ((uint32_t)c * Mul) ^ Xor;
  }
  return h;
}

uint32_t HashConfig::hashWideLower(StringRef str) const {
  uint32_t h = Seed;
  for (char c : str) {
    uint32_t lower_c = (unsigned char)c;
    if (lower_c >= 'A' && lower_c <= 'Z') lower_c += ('a' - 'A');
    h = (h >> Rot) | (h << (32 - Rot));
    h += (lower_c * Mul) ^ Xor;
  }
  return h;
}

const HashConfig &getGlobalHashConfig() {
  static HashConfig Config = []() {
    HashConfig Cfg;

    // 1. Check MEMLLVM_HASH_SEED environment variable
    if (const char *EnvSeed = getenv("MEMLLVM_HASH_SEED")) {
      StringRef S(EnvSeed);
      uint32_t Val = 0;
      if (!S.getAsInteger(0, Val)) {
        Cfg.Seed = Val;
        Cfg.Rot = 7 + ((Val >> 16) % 19); // Rot in [7, 25]
        static const uint32_t Muls[] = {1, 3, 5, 7, 9, 13, 17, 31, 33, 37, 65, 127};
        Cfg.Mul = Muls[(Val >> 8) % (sizeof(Muls) / sizeof(Muls[0]))];
        Cfg.Xor = (Val >> 4) & 0xFF;
        if (getenv("MEMLLVM_VERBOSE")) {
          errs() << "[MemLLVM] API Hash config from MEMLLVM_HASH_SEED: Seed=0x"
                 << Twine::utohexstr(Cfg.Seed) << " Rot=" << Cfg.Rot
                 << " Mul=" << Cfg.Mul << " Xor=0x" << Twine::utohexstr(Cfg.Xor) << "\n";
        }
        return Cfg;
      }
    }

    // 2. Check session seed file in %TEMP% based on current directory
    std::string Cwd;
    std::error_code EC;
    auto CurrPath = std::filesystem::current_path(EC);
    if (!EC) {
      Cwd = CurrPath.string();
    } else {
      Cwd = "memllvm_default_dir";
    }

    uint32_t CwdHash = 0x811c9dc5;
    for (char c : Cwd) {
      char lower_c = (c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c;
      if (lower_c == '/') lower_c = '\\';
      CwdHash = (CwdHash ^ (unsigned char)lower_c) * 0x01000193;
    }

    std::filesystem::path SeedDir;
#ifdef _WIN32
    if (const char *LocalAppData = getenv("LOCALAPPDATA"); LocalAppData && LocalAppData[0]) {
      SeedDir = std::filesystem::path(LocalAppData) / "MemLLVM";
    } else {
      SeedDir = std::filesystem::temp_directory_path(EC);
      if (EC) SeedDir = "C:\\Windows\\Temp";
      SeedDir /= "MemLLVM";
    }
    {
      SECURITY_ATTRIBUTES SA{};
      SA.nLength = sizeof(SA);
      PSECURITY_DESCRIPTOR pSD = nullptr;
      if (ConvertStringSecurityDescriptorToSecurityDescriptorA(
              "D:P(A;;GA;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)",
              SDDL_REVISION_1, &pSD, nullptr)) {
        SA.lpSecurityDescriptor = pSD;
        CreateDirectoryW(SeedDir.wstring().c_str(), &SA);
        LocalFree(pSD);
      } else {
        std::filesystem::create_directories(SeedDir, EC);
      }
    }
#else
    SeedDir = std::filesystem::temp_directory_path(EC);
#endif
    std::string SeedFileName = "memllvm_session_" + Twine::utohexstr(CwdHash).str() + ".seed";
    std::filesystem::path SeedPath = SeedDir / SeedFileName;

#ifdef _WIN32
    // Serialize seed file read/write across parallel clang-cl processes (/m /MP)
    std::string MutexName = "Local\\MemLLVM_SeedLock_" + Twine::utohexstr(CwdHash).str();
    HANDLE hSeedMutex = CreateMutexA(nullptr, FALSE, MutexName.c_str());
    if (hSeedMutex) {
      WaitForSingleObject(hSeedMutex, 10000);
    }
#endif

    // Keep the per-directory polymorphic seed stable across incremental builds
    // so multi-TU projects (e.g. VS incremental rebuild of main.cpp without
    // rebuilding kernetile.cpp) never mix incompatible API hash seeds.
    bool ValidFile = false;
    if (!std::filesystem::is_symlink(SeedPath, EC) &&
        std::filesystem::is_regular_file(SeedPath, EC)) {
      auto FileSize = std::filesystem::file_size(SeedPath, EC);
      if (!EC && FileSize > 0 && FileSize < 128) {
        std::ifstream In(SeedPath.string());
        uint32_t Seed = 0, Rot = 0, Mul = 0, Xor = 0;
        std::string Trailing;
        if ((In >> Seed >> Rot >> Mul >> Xor) && !(In >> Trailing)) {
          if (Seed != 0 && Rot >= 1 && Rot <= 31 && Mul > 0 && (Mul & 1u) == 1u && Xor <= 0xFFu) {
            Cfg.Seed = Seed;
            Cfg.Rot  = Rot;
            Cfg.Mul  = Mul;
            Cfg.Xor  = Xor;
            ValidFile = true;
          }
        }
      }
    }

    if (!ValidFile) {
      static const uint32_t Muls[] = {1, 3, 5, 7, 9, 13, 17, 31, 33, 37, 65, 127};
      uint32_t RandVals[4] = {};
      bool GotCSPRNG = false;
#ifdef _WIN32
      if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(RandVals),
                          sizeof(RandVals), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0) {
        GotCSPRNG = true;
      }
#endif
      if (!GotCSPRNG) {
        std::random_device RD;
        std::mt19937 Gen(RD() ^ (uint32_t)std::chrono::steady_clock::now().time_since_epoch().count());
        for (uint32_t &V : RandVals) V = Gen();
      }

      Cfg.Seed = 0x10000000u + (RandVals[0] % (0xEFFFFFFFu - 0x10000000u + 1u));
      Cfg.Rot  = 7u + (RandVals[1] % (25u - 7u + 1u));
      Cfg.Mul  = Muls[RandVals[2] % (sizeof(Muls) / sizeof(Muls[0]))];
      Cfg.Xor  = RandVals[3] & 0xFFu;

      std::ofstream Out(SeedPath.string(), std::ios::trunc);
      if (Out) {
        Out << Cfg.Seed << " " << Cfg.Rot << " " << Cfg.Mul << " " << Cfg.Xor << "\n";
        Out.flush();
      }
    }

#ifdef _WIN32
    if (hSeedMutex) {
      ReleaseMutex(hSeedMutex);
      CloseHandle(hSeedMutex);
    }
#endif

    if (getenv("MEMLLVM_VERBOSE")) {
      errs() << "[MemLLVM] API Hash active config: Seed=0x"
             << Twine::utohexstr(Cfg.Seed) << " Rot=" << Cfg.Rot
             << " Mul=" << Cfg.Mul << " Xor=0x" << Twine::utohexstr(Cfg.Xor) << "\n";
    }

    return Cfg;
  }();

  return Config;
}

uint32_t calculateDynamicHash(StringRef str) {
  return getGlobalHashConfig().hash(str);
}

uint32_t calculateDynamicDllHash(StringRef dllStr) {
  return getGlobalHashConfig().hashWideLower(dllStr);
}

uint32_t calculateRor13(StringRef str) {
  uint32_t hash = 0;
  for (unsigned char c : str) {
    hash = (hash >> 13) | (hash << (32 - 13));
    hash += c;
  }
  return hash;
}

namespace {

// Slot section name using `$m` subgroup. LLD and MSVC link.exe sort COFF `$` subgroups
// Alphabetical merging within .rdata (.rdata$mlia < .rdata$mlim < .rdata$mliz).
// Sentinels in ltl.lib bracket all TU initializer slots in .rdata$mlim across translation units.
constexpr const char *kInitSection = ".rdata$mlim";
constexpr const char *kTuInitName = "__memllvm_tu_init";

} // namespace

Function *getDirectCallee(const CallBase &CB) {
  if (CB.isInlineAsm())
    return nullptr;
  // stripPointerCasts() also folds a bitcast/addrspacecast hop, which is what
  // pre-opaque-pointer IR used to carry; keeping it makes the helper work for
  // both shapes.
  return dyn_cast<Function>(CB.getCalledOperand()->stripPointerCasts());
}

bool isStaticShimSymbol(StringRef Name) {
  // LLVM prefixes a global's name with \x01 when the symbol must be emitted
  // verbatim (no target mangling). The byte is invisible in diagnostics, so a
  // "\x01_fileno" declaration would slip past every exact-match test below and
  // get resolved dynamically even though ltl defines it. Strip it first.
  if (!Name.empty() && Name.front() == '\x01')
    Name = Name.drop_front();

  // 1. Any MSVC C++ mangled symbol (?...) belongs to C++ modules / LTL / templates, NOT external Win32 DLL exports
  if (Name.starts_with("?"))
    return true;

  // 2. Runtime shims, threading, memory, intrinsics, and CRT builtins provided statically by LTL
  //
  // _fileno / _setmode must stay with ltl: __acrt_iob_func hands out ltl's own
  // 16-byte dummy FILE blobs, so the host UCRT _fileno would dereference one
  // and read a garbage fd; _setmode then range-checks that fd, fails, and
  // routes through _invalid_parameter -- the process dies before the banner.
  if (Name.starts_with("_Mtx_") || Name.starts_with("_Cnd_") ||
      Name.starts_with("_Thrd_") || Name.starts_with("__emutls_") ||
      Name.starts_with("__std_") || Name.starts_with("__CxxFrameHandler") ||
      Name.starts_with("_Sto") ||
      Name == "__C_specific_handler" || Name == "_CxxThrowException" ||
      Name.starts_with("__chkstk") ||
      Name.contains("@std@@") || Name.contains("@stdext@@") ||
      Name.contains("@Concurrency@@") ||
      Name.starts_with("_Smtx_") || Name == "_beginthreadex" ||
      Name.starts_with("MemLLVM_") || Name.starts_with("_MemLLVM_") ||
      Name == "_Getctype" || Name == "_Tolower" || Name == "_Toupper" ||
      Name == "_Getcoll" || Name == "_Getcvt" || Name == "_Getdateorder" ||
      Name == "_Strcoll" || Name == "_Strxfrm" || Name == "_Wcscoll" ||
      Name == "_Mbrtowc" || Name == "_Wcrtomb" ||
      Name.contains("__ExceptionPtr") ||
      Name == "memcpy" || Name == "memmove" || Name == "memset" ||
      Name == "strlen" || Name == "wcslen" || Name == "strcpy" || Name == "strncpy" ||
      Name == "GetCurrentThreadId" || Name == "GetCurrentProcessId" ||
      Name == "GetProcessHeap" || Name == "GetStdHandle" ||
      Name == "FindResourceA" || Name == "FindResourceW" ||
      Name == "FindResourceExA" || Name == "FindResourceExW" ||
      Name == "LoadResource" || Name == "LockResource" || Name == "SizeofResource" ||
      Name == "LoadStringA" || Name == "LoadStringW" ||
      Name == "EnumResourceTypesA" || Name == "EnumResourceTypesW" ||
      Name == "EnumResourceNamesA" || Name == "EnumResourceNamesW" ||
      Name == "EnumResourceLanguagesA" || Name == "EnumResourceLanguagesW" ||
      Name == "DialogBoxParamA" || Name == "DialogBoxParamW" ||
      Name == "CreateDialogParamA" || Name == "CreateDialogParamW" ||
      Name == "LoadMenuA" || Name == "LoadMenuW" ||
      Name == "LoadAcceleratorsA" || Name == "LoadAcceleratorsW" ||
      Name == "LoadIconA" || Name == "LoadIconW" ||
      Name == "LoadCursorA" || Name == "LoadCursorW" ||
      Name == "LoadBitmapA" || Name == "LoadBitmapW" ||
      Name == "LoadImageA" || Name == "LoadImageW" ||
      Name == "_wassert" || Name == "_assert" ||
      Name == "floor" || Name == "ceil" || Name == "round" || Name == "trunc" ||
      Name == "floorf" || Name == "ceilf" || Name == "roundf" || Name == "truncf" ||
      Name == "fabs" || Name == "fabsf" || Name == "sqrt" || Name == "sqrtf" ||
      Name == "strcmp" || Name == "strncmp" || Name == "_strnicmp" ||
      Name == "_stricmp" || Name == "_wcsicmp" || Name == "wcsncmp" || Name == "_wcsnicmp" ||
      Name == "wcscmp" || Name == "_memicmp" ||
      Name == "memcmp" || Name == "wcsstr" || Name == "wcschr" ||
      Name == "qsort" || Name == "bsearch" ||
      Name == "atexit" || Name == "__cxa_atexit" || Name == "exit" || Name == "_exit" ||
      Name == "_doexit" || Name == "_initterm" || Name == "_initterm_e" ||
      Name == "__memllvm_dispatch_tu_inits" ||
      Name == "GetActiveProcessorCount" ||
      Name == "printf" || Name == "puts" ||
      Name == "__C_specific_handler" ||
      Name == "_fltused") {
    return true;
  }
  return false;
}

Function *getOrCreateTuInit(Module &M) {
  if (Function *Existing = M.getFunction(kTuInitName))
    return Existing;

  LLVMContext &Ctx = M.getContext();
  FunctionType *FTy = FunctionType::get(Type::getVoidTy(Ctx), false);
  Function *F = Function::Create(FTy, GlobalValue::InternalLinkage, kTuInitName, M);
  // Keep it out of the inliner's reach so a later pass can still append stores.
  F->addFnAttr(Attribute::NoInline);

  BasicBlock *BB = BasicBlock::Create(Ctx, "entry", F);
  IRBuilder<> B(BB);
  B.CreateRetVoid();

  errs() << "[MemLLVM] Created per-TU init function @" << kTuInitName
         << " (module has no entry point; the packer will dispatch it)\n";
  return F;
}

void registerTuInit(Module &M, Function *InitFn) {
  LLVMContext &Ctx = M.getContext();
  Type *PtrTy = PointerType::get(Ctx, 0);

  // One slot per TU, so the name only has to be unique across TUs. Deriving it
  // from the module identifier keeps it stable and collision-resistant; the
  // symbol is externally visible on purpose, otherwise /OPT:REF would drop the
  // slot and the packer would never see this TU's initialiser.
  std::string SlotName =
      std::string("__memllvm_init_slot_") +
      std::to_string(calculateRor13(M.getModuleIdentifier()));
  if (M.getGlobalVariable(SlotName))
    return;

  auto *GV = new GlobalVariable(M, PtrTy, /*isConstant=*/true,
                                GlobalValue::ExternalLinkage, InitFn, SlotName);
  GV->setSection(kInitSection);
  GV->setAlignment(Align(8));

  errs() << "[MemLLVM] Registered @" << SlotName << " into " << kInitSection << "\n";
}

Function *findOrSynthesizeEntryPoint(Module &M) {
  // 1. Check for standard main (parameterless or with argc/argv)
  Function *EntryFn = M.getFunction("main");
  if (EntryFn && !EntryFn->isDeclaration() && !EntryFn->empty()) {
    if (EntryFn != &*M.begin()) {
      M.getFunctionList().splice(M.begin(), M.getFunctionList(), EntryFn->getIterator());
      errs() << "[MemLLVM] Auto-promoted entry function @main to binary offset 0x00!\n";
    }
    return EntryFn;
  }

  // 2. Check for wmain: directly promote as @main (no synthetic argv wrappers)
  Function *WMainFn = M.getFunction("wmain");
  if (WMainFn && !WMainFn->isDeclaration() && !WMainFn->empty()) {
    WMainFn->setName("main");
    if (WMainFn != &*M.begin()) {
      M.getFunctionList().splice(M.begin(), M.getFunctionList(), WMainFn->getIterator());
      errs() << "[MemLLVM] Auto-promoted @wmain (as @main) to binary offset 0x00!\n";
    }
    return WMainFn;
  }

  // 3. Check for WinMain / wWinMain
  //    Signature: (HINSTANCE, HINSTANCE, LPSTR/LPWSTR, int)
  //    NOTE: wmain is deliberately NOT included here. Its signature is
  //    (int argc, wchar_t **argv); feeding it an HINSTANCE as argc and NULL as
  //    argv makes the callee dereference NULL+8 on its first argv loop.
  Function *WinMainFn = M.getFunction("WinMain");
  if (!WinMainFn || WinMainFn->isDeclaration() || WinMainFn->empty()) {
    WinMainFn = M.getFunction("wWinMain");
  }

  if (WinMainFn && !WinMainFn->isDeclaration() && !WinMainFn->empty()) {
    LLVMContext &Ctx = M.getContext();
    Type *Int32Ty = Type::getInt32Ty(Ctx);
    Type *PtrTy = PointerType::get(Ctx, 0);

    FunctionType *MainTy = FunctionType::get(Int32Ty, false);
    Function *MainFn = Function::Create(MainTy, GlobalValue::ExternalLinkage, "main", M);
    BasicBlock *BB = BasicBlock::Create(Ctx, "entry", MainFn);
    IRBuilder<> B(BB);

    Type *Int8Ty = Type::getInt8Ty(Ctx);
    Value *NullPtr = ConstantPointerNull::get(cast<PointerType>(PtrTy));

    bool NeedsHInst = (WinMainFn->arg_size() >= 1 && !WinMainFn->getArg(0)->use_empty());
    bool NeedsCmdLine = (WinMainFn->arg_size() >= 3 && !WinMainFn->getArg(2)->use_empty());

    Value *HInst = NullPtr;
    if (NeedsHInst) {
      // Resolve companion resource DLL strictly relative to the host executable
      // directory using safe search flags (no bare-name CWD/PATH fallback).
      StringRef SrcFile = M.getSourceFileName();
      size_t DotPos = SrcFile.rfind('.');
      size_t SlashPos = SrcFile.find_last_of("/\\");
      size_t StartPos = (SlashPos == StringRef::npos) ? 0 : SlashPos + 1;
      std::string BaseName = (DotPos != StringRef::npos && DotPos > StartPos)
                                 ? SrcFile.substr(StartPos, DotPos - StartPos).str()
                                 : "resources";
      std::string DllName = BaseName + ".dll";
      size_t DllNameLen = DllName.size() + 1;

      FunctionCallee GetModFileName = M.getOrInsertFunction(
          "GetModuleFileNameA", FunctionType::get(Int32Ty, {PtrTy, PtrTy, Int32Ty}, false));
      FunctionCallee LoadLibEx = M.getOrInsertFunction(
          "LoadLibraryExA", FunctionType::get(PtrTy, {PtrTy, PtrTy, Int32Ty}, false));
      FunctionCallee GetMod = M.getOrInsertFunction(
          "GetModuleHandleA", FunctionType::get(PtrTy, {PtrTy}, false));

      Constant *DllStr = ConstantDataArray::getString(Ctx, DllName, true);
      GlobalVariable *DllGV = new GlobalVariable(
          M, DllStr->getType(), true, GlobalValue::PrivateLinkage, DllStr, ".str.res_dll");

      ArrayType *PathBufTy = ArrayType::get(Int8Ty, 512);
      AllocaInst *PathBuf = B.CreateAlloca(PathBufTy, nullptr, "res_dll_path");
      Value *PathPtr = B.CreateConstInBoundsGEP2_32(PathBufTy, PathBuf, 0, 0);

      Value *ModLen = B.CreateCall(GetModFileName,
                                   {NullPtr, PathPtr, ConstantInt::get(Int32Ty, 260)});
      Value *LenNonZero = B.CreateICmpUGT(ModLen, ConstantInt::get(Int32Ty, 0));
      Value *LenInRange = B.CreateICmpULT(ModLen, ConstantInt::get(Int32Ty, 260));
      Value *LenOk = B.CreateAnd(LenNonZero, LenInRange);

      BasicBlock *ScanInitBB = BasicBlock::Create(Ctx, "res_scan_init", MainFn);
      BasicBlock *ScanLoopBB = BasicBlock::Create(Ctx, "res_scan_loop", MainFn);
      BasicBlock *ScanCheckBB = BasicBlock::Create(Ctx, "res_scan_check", MainFn);
      BasicBlock *LoadDllBB = BasicBlock::Create(Ctx, "res_load_dll", MainFn);
      BasicBlock *DoLoadBB = BasicBlock::Create(Ctx, "res_do_load", MainFn);
      BasicBlock *DoneProbeBB = BasicBlock::Create(Ctx, "res_done_probe", MainFn);

      B.CreateCondBr(LenOk, ScanInitBB, DoneProbeBB);

      B.SetInsertPoint(ScanInitBB);
      B.CreateBr(ScanLoopBB);

      B.SetInsertPoint(ScanLoopBB);
      PHINode *IdxPhi = B.CreatePHI(Int32Ty, 2, "slash_idx");
      IdxPhi->addIncoming(ModLen, ScanInitBB);
      Value *AtStart = B.CreateICmpEQ(IdxPhi, ConstantInt::get(Int32Ty, 0));
      B.CreateCondBr(AtStart, DoneProbeBB, ScanCheckBB);

      B.SetInsertPoint(ScanCheckBB);
      Value *PrevIdx = B.CreateSub(IdxPhi, ConstantInt::get(Int32Ty, 1));
      Value *ChPtr = B.CreateInBoundsGEP(Int8Ty, PathPtr, PrevIdx);
      Value *Ch = B.CreateLoad(Int8Ty, ChPtr);
      Value *IsBackslash = B.CreateICmpEQ(Ch, ConstantInt::get(Int8Ty, '\\'));
      Value *IsSlash = B.CreateICmpEQ(Ch, ConstantInt::get(Int8Ty, '/'));
      Value *IsSep = B.CreateOr(IsBackslash, IsSlash);
      IdxPhi->addIncoming(PrevIdx, ScanCheckBB);
      B.CreateCondBr(IsSep, LoadDllBB, ScanLoopBB);

      B.SetInsertPoint(LoadDllBB);
      uint32_t MaxDirLen = (DllNameLen < 512) ? static_cast<uint32_t>(512 - DllNameLen) : 0u;
      Value *CanFit = B.CreateICmpULE(IdxPhi, ConstantInt::get(Int32Ty, MaxDirLen));
      B.CreateCondBr(CanFit, DoLoadBB, DoneProbeBB);

      B.SetInsertPoint(DoLoadBB);
      Value *DstPtr = B.CreateInBoundsGEP(Int8Ty, PathPtr, IdxPhi);
      B.CreateMemCpy(DstPtr, Align(1), DllGV, Align(1), ConstantInt::get(Int32Ty, DllNameLen));
      // LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR (0x100) | LOAD_LIBRARY_SEARCH_SYSTEM32 (0x800)
      Value *LoadedMod = B.CreateCall(
          LoadLibEx, {PathPtr, NullPtr, ConstantInt::get(Int32Ty, 0x00000900)});
      B.CreateBr(DoneProbeBB);

      B.SetInsertPoint(DoneProbeBB);
      PHINode *ResModPhi = B.CreatePHI(PtrTy, 4, "res_mod");
      ResModPhi->addIncoming(NullPtr, BB);
      ResModPhi->addIncoming(NullPtr, ScanLoopBB);
      ResModPhi->addIncoming(NullPtr, LoadDllBB);
      ResModPhi->addIncoming(LoadedMod, DoLoadBB);

      Value *HostMod = B.CreateCall(GetMod, {NullPtr});
      Value *HasResDll = B.CreateIsNotNull(ResModPhi);
      HInst = B.CreateSelect(HasResDll, ResModPhi, HostMod);
    }

    Value *CmdLine = NullPtr;
    if (NeedsCmdLine) {
      Constant *EmptyStr = ConstantDataArray::getString(Ctx, "", true);
      GlobalVariable *EmptyGV = new GlobalVariable(M, EmptyStr->getType(), true, GlobalValue::PrivateLinkage, EmptyStr, ".str.empty_cmd");
      CmdLine = B.CreatePointerCast(EmptyGV, PtrTy);
    }
    Value *ShowCmd = ConstantInt::get(Int32Ty, 5); // SW_SHOW = 5

    SmallVector<Value *, 4> Args;
    if (WinMainFn->arg_size() >= 1) Args.push_back(HInst);
    if (WinMainFn->arg_size() >= 2) Args.push_back(NullPtr);
    if (WinMainFn->arg_size() >= 3) Args.push_back(CmdLine);
    if (WinMainFn->arg_size() >= 4) Args.push_back(ShowCmd);

    Value *RetVal = B.CreateCall(WinMainFn, Args);
    if (RetVal->getType()->isIntegerTy()) {
      B.CreateRet(RetVal);
    } else {
      B.CreateRet(ConstantInt::get(Int32Ty, 0));
    }

    errs() << "[MemLLVM] Synthesized canonical @main wrapper forwarding to @" 
           << WinMainFn->getName() << "\n";
    M.getFunctionList().splice(M.begin(), M.getFunctionList(), MainFn->getIterator());
    errs() << "[MemLLVM] Auto-promoted entry function @main to binary offset 0x00!\n";
    return MainFn;
  }

  // 4. Library module: no main/WinMain/wmain found
  return nullptr;
}

} // namespace memllvm
