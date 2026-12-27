// ============================================================================
// memllvm-ld -- Unified MemLLVM 2.0 Flat Binary Linker Driver
// Embeds lldCOFF + In-Process ThinLTO Backend (with MemLLVM Passes & Cache)
// + MemLLVM FlatEmitter (memllvm_pack) in a single process:
//   - Supports BOTH v2.0 ThinLTO Bitcode (.obj/.bc) AND v1.x native COFF .obj
//   - ThinLTO Summary whole-program dead-stripping + content-addressed cache
//   - Single in-process session hash seed (no cross-process .seed races)
//   - Packs directly into position-independent flat .bin with zero .exe on disk
// ============================================================================

#include "lld/Common/Driver.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Analysis/CGSCCPassManager.h"
#include "llvm/Analysis/LoopAnalysisManager.h"
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/Bitcode/BitcodeReader.h"
#include "llvm/Config/llvm-config.h"
#include "llvm/IR/Attributes.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/ModuleSummaryIndex.h"
#include "llvm/IR/PassManager.h"
#include "llvm/IR/Verifier.h"
#include "llvm/LTO/Config.h"
#include "llvm/LTO/LTOBackend.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Object/IRObjectFile.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/StandardInstrumentations.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/TargetParser/SubtargetFeature.h"

#include "MemLLVM.h"
#include "../memllvm_pack_lib.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

LLD_HAS_DRIVER(coff)

static bool startsWithCI(llvm::StringRef s, llvm::StringRef prefix) {
  return s.starts_with_insensitive(prefix);
}

static bool endsWithCI(llvm::StringRef s, llvm::StringRef suffix) {
  return s.ends_with_insensitive(suffix);
}

static std::string replaceExtWithFormat(llvm::StringRef path, MemllvmPackFormat fmt) {
  llvm::StringRef ext = (fmt == MEMLLVM_PACK_FORMAT_SPARSE_V1) ? ".mbin" : ".bin";
  if (endsWithCI(path, ".exe") || endsWithCI(path, ".dll")) {
    return (path.drop_back(4) + ext).str();
  }
  if (endsWithCI(path, ext)) {
    return path.str();
  }
  return (path + ext).str();
}

static std::string replaceExtWithExe(llvm::StringRef path) {
  if (endsWithCI(path, ".bin")) {
    return (path.drop_back(4) + ".exe").str();
  }
  if (endsWithCI(path, ".mbin")) {
    return (path.drop_back(5) + ".exe").str();
  }
  if (endsWithCI(path, ".exe") || endsWithCI(path, ".dll")) {
    return path.str();
  }
  return (path + ".exe").str();
}

static bool isCompactAlignFlag(llvm::StringRef A) {
  return startsWithCI(A, "/ALIGN:") || startsWithCI(A, "-ALIGN:") ||
         startsWithCI(A, "/FILEALIGN:") || startsWithCI(A, "-FILEALIGN:");
}

static bool isSystemImportLib(llvm::StringRef Arg) {
  if (!endsWithCI(Arg, ".lib")) return false;
  size_t Slash = Arg.find_last_of("/\\");
  llvm::StringRef Base = (Slash == llvm::StringRef::npos) ? Arg : Arg.substr(Slash + 1);
  Base = Base.drop_back(4);
  static const char *const kSystemLibs[] = {
      "kernel32", "user32", "gdi32", "winspool", "comdlg32", "advapi32",
      "shell32", "ole32", "oleaut32", "uuid", "odbc32", "odbccp32",
      "ws2_32", "wsock32", "wininet", "winmm", "comctl32", "shlwapi",
      "version", "psapi", "dbghelp", "dxgi", "d3d11", "d3d12",
      "d3dcompiler", "opengl32", "gdiplus", "uxtheme", "msimg32", "imm32",
      "oleacc", "rpcrt4", "secur32", "crypt32", "bcrypt", "userenv",
      "iphlpapi", "winhttp", "setupapi", "cfgmgr32", "mswsock", "netapi32",
      "wtsapi32", "ucrt", "msvcrt", "libcmt", "libcmtd", "vcruntime",
      "legacy_stdio_definitions", "oldnames",
  };
  for (const char *Lib : kSystemLibs) {
    if (Base.equals_insensitive(Lib)) return true;
  }
  return false;
}

static std::string normalizePathKey(llvm::StringRef p) {
  llvm::SmallString<260> abs(p);
  llvm::sys::fs::make_absolute(abs);
  llvm::sys::path::remove_dots(abs, true);
  std::string s(abs.str());
  for (char &c : s) {
    if (c == '/') c = '\\';
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
  }
  return s;
}

static bool isBitcodeFile(const std::string &path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  unsigned char hdr[4] = {};
  f.read(reinterpret_cast<char *>(hdr), 4);
  if (f.gcount() < 4) return false;
  // Raw LLVM bitcode ('B','C',0xC0,0xDE) or Bitcode wrapper (0x0B,0x17,0xC0,0xDE)
  return (hdr[0] == 0x42 && hdr[1] == 0x43 && hdr[2] == 0xC0 && hdr[3] == 0xDE) ||
         (hdr[0] == 0x0B && hdr[1] == 0x17 && hdr[2] == 0xC0 && hdr[3] == 0xDE);
}

static uint64_t fnv1aUpdate(uint64_t h, const void *data, size_t len) {
  const auto *p = static_cast<const uint8_t *>(data);
  for (size_t i = 0; i < len; ++i) {
    h ^= p[i];
    h *= 0x100000001B3ULL;
  }
  return h;
}

static uint64_t fnv1aStr(uint64_t h, const std::string &s) {
  return fnv1aUpdate(h, s.data(), s.size());
}

static std::string hexU64(uint64_t v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
  return buf;
}

static std::string detectBitcodeEntrySymbol(const std::vector<std::string> &bcPaths) {
  bool hasMain = false, hasWMain = false, hasWWinMain = false, hasWinMain = false;
  llvm::LLVMContext Ctx;
  for (const auto &p : bcPaths) {
    auto BufOrErr = llvm::MemoryBuffer::getFile(p);
    if (!BufOrErr) continue;
    auto ObjOrErr = llvm::object::IRObjectFile::create((*BufOrErr)->getMemBufferRef(), Ctx);
    if (!ObjOrErr) {
      llvm::consumeError(ObjOrErr.takeError());
      continue;
    }
    for (const auto &Sym : (*ObjOrErr)->symbols()) {
      auto FlagsOrErr = Sym.getFlags();
      if (!FlagsOrErr) {
        llvm::consumeError(FlagsOrErr.takeError());
        continue;
      }
      if (*FlagsOrErr & llvm::object::BasicSymbolRef::SF_Undefined) continue;
      std::string Name;
      llvm::raw_string_ostream OS(Name);
      if (llvm::Error E = Sym.printName(OS)) {
        llvm::consumeError(std::move(E));
        continue;
      }
      if (Name == "main") hasMain = true;
      else if (Name == "wmain") hasWMain = true;
      else if (Name == "wWinMain") hasWWinMain = true;
      else if (Name == "WinMain") hasWinMain = true;
    }
  }
  if (hasMain) return "main";
  if (hasWMain) return "wmain";
  if (hasWWinMain) return "wWinMain";
  if (hasWinMain) return "WinMain";
  return "main";
}

static std::string ensureSessionSeed(const std::string &cacheDir, const std::string &explicitSeed) {
  if (!explicitSeed.empty()) {
    _putenv_s("MEMLLVM_HASH_SEED", explicitSeed.c_str());
    return explicitSeed;
  }
  if (const char *envSeed = std::getenv("MEMLLVM_HASH_SEED"); envSeed && envSeed[0]) {
    return envSeed;
  }

  std::string seedFile = cacheDir + "\\session.seed";
  auto readSeedFile = [&](std::string &existing) -> bool {
    std::ifstream in(seedFile);
    return in && (in >> existing) && !existing.empty();
  };

  uint64_t dirHash = 0xCBF29CE484222325ULL;
  dirHash = fnv1aUpdate(dirHash, cacheDir.data(), cacheDir.size());
  std::string mutexName = "Local\\MemLLVM_LD_Seed_" + hexU64(dirHash);
  HANDLE hMutex = CreateMutexA(nullptr, FALSE, mutexName.c_str());
  bool haveLock = false;
  if (hMutex) {
    DWORD wait = WaitForSingleObject(hMutex, 30000);
    haveLock = (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED);
  }
  auto releaseLock = [&]() {
    if (haveLock) {
      ReleaseMutex(hMutex);
      haveLock = false;
    }
    if (hMutex) {
      CloseHandle(hMutex);
      hMutex = nullptr;
    }
  };

  std::string existing;
  if (readSeedFile(existing)) {
    _putenv_s("MEMLLVM_HASH_SEED", existing.c_str());
    releaseLock();
    return existing;
  }

  std::random_device rd;
  uint32_t seedVal = 0x10000000u + (rd() % 0xDFFFFFFFu);
  char buf[32];
  std::snprintf(buf, sizeof(buf), "0x%08X", seedVal);
  std::string seedStr(buf);
  std::string seedLine = seedStr + "\n";

  std::string tmpSeed = seedFile + ".tmp." + std::to_string(GetCurrentProcessId()) + "." +
                        std::to_string(GetCurrentThreadId());
  bool wrote = false;
  if (FILE *f = std::fopen(tmpSeed.c_str(), "wb")) {
    wrote = std::fwrite(seedLine.data(), 1, seedLine.size(), f) == seedLine.size();
    std::fflush(f);
    std::fclose(f);
  }
  if (wrote) {
    if (MoveFileExA(tmpSeed.c_str(), seedFile.c_str(), MOVEFILE_REPLACE_EXISTING)) {
      // published
    } else if (readSeedFile(existing)) {
      seedStr = existing;
    }
    std::remove(tmpSeed.c_str());
  } else {
    std::remove(tmpSeed.c_str());
    if (readSeedFile(existing)) {
      seedStr = existing;
    }
  }

  _putenv_s("MEMLLVM_HASH_SEED", seedStr.c_str());
  releaseLock();
  return seedStr;
}

enum class ThinLTOOptMode {
  O2 = 0,
  Os = 1,
  Oz = 2,
};

struct ThinLTOPolicy {
  ThinLTOOptMode OptMode = ThinLTOOptMode::O2;
  memllvm::CleanupMode Cleanup = memllvm::CleanupMode::None;
};

static const char *optModeName(ThinLTOOptMode M) {
  switch (M) {
  case ThinLTOOptMode::O2: return "O2";
  case ThinLTOOptMode::Os: return "Os";
  case ThinLTOOptMode::Oz: return "Oz";
  }
  return "O2";
}

static const char *cleanupModeName(memllvm::CleanupMode C) {
  switch (C) {
  case memllvm::CleanupMode::None: return "none";
  case memllvm::CleanupMode::Safe: return "safe";
  }
  return "none";
}

static bool parseOptMode(llvm::StringRef Val, ThinLTOOptMode &Out) {
  if (Val.equals_insensitive("O2")) {
    Out = ThinLTOOptMode::O2;
    return true;
  }
  if (Val.equals_insensitive("Os")) {
    Out = ThinLTOOptMode::Os;
    return true;
  }
  if (Val.equals_insensitive("Oz")) {
    Out = ThinLTOOptMode::Oz;
    return true;
  }
  return false;
}

static bool parseCleanupMode(llvm::StringRef Val, memllvm::CleanupMode &Out) {
  if (Val.equals_insensitive("none")) {
    Out = memllvm::CleanupMode::None;
    return true;
  }
  if (Val.equals_insensitive("safe")) {
    Out = memllvm::CleanupMode::Safe;
    return true;
  }
  return false;
}

static void applyNoJumpTablesAttr(llvm::Module &Mod) {
  for (llvm::Function &F : Mod) {
    if (!F.isDeclaration()) {
      F.addFnAttr("no-jump-tables", "true");
    }
  }
}

static void applyPostPipelineSizeAttrs(llvm::Module &Mod, ThinLTOOptMode Mode) {
  if (Mode == ThinLTOOptMode::O2) return;
  for (llvm::Function &F : Mod) {
    if (F.isDeclaration() || F.hasFnAttribute(llvm::Attribute::OptimizeNone)) {
      continue;
    }
    if (Mode == ThinLTOOptMode::Os) {
      if (!F.hasFnAttribute(llvm::Attribute::MinSize)) {
        F.addFnAttr(llvm::Attribute::OptimizeForSize);
      }
    } else if (Mode == ThinLTOOptMode::Oz) {
      F.addFnAttr(llvm::Attribute::OptimizeForSize);
      F.addFnAttr(llvm::Attribute::MinSize);
    }
  }
}

static bool runThinLTOSizeOptPipeline(
    llvm::Module &Mod,
    const llvm::lto::Config &Conf,
    ThinLTOOptMode OptMode,
    const llvm::ModuleSummaryIndex *ImportSummary) {
  const llvm::Triple &TheTriple = Mod.getTargetTriple();
  std::string ErrMsg;
  const llvm::Target *TheTarget = llvm::TargetRegistry::lookupTarget(TheTriple, ErrMsg);
  if (!TheTarget) {
    llvm::errs() << "[-] memllvm-ld: failed to lookup target for ThinLTO size opt: "
                 << ErrMsg << "\n";
    return false;
  }

  llvm::SubtargetFeatures Features;
  Features.getDefaultSubtargetFeatures(TheTriple);
  for (const std::string &Attr : Conf.MAttrs) {
    Features.AddFeature(Attr);
  }

  llvm::TargetOptions TargetOpts = Conf.Options;
  if (TargetOpts.MCOptions.ABIName.empty()) {
    TargetOpts.MCOptions.ABIName = Mod.getTargetABIFromMD();
  }

  std::unique_ptr<llvm::TargetMachine> TM(TheTarget->createTargetMachine(
      TheTriple, Conf.CPU, Features.getString(), TargetOpts,
      Conf.RelocModel, Mod.getCodeModel(), Conf.CGOptLevel));
  if (!TM) {
    llvm::errs() << "[-] memllvm-ld: failed to create TargetMachine for ThinLTO size opt\n";
    return false;
  }
  if (std::optional<uint64_t> LargeDataThreshold = Mod.getLargeDataThreshold()) {
    TM->setLargeDataThreshold(*LargeDataThreshold);
  }

  llvm::LoopAnalysisManager LAM;
  llvm::FunctionAnalysisManager FAM;
  llvm::CGSCCAnalysisManager CGAM;
  llvm::ModuleAnalysisManager MAM;

  llvm::PassInstrumentationCallbacks PIC;
  llvm::StandardInstrumentations SI(Mod.getContext(), Conf.DebugPassManager,
                                    Conf.VerifyEach);
  SI.registerCallbacks(PIC, &MAM);
  llvm::PassBuilder PB(TM.get(), Conf.PTO, std::nullopt, &PIC);

  llvm::TargetLibraryInfoImpl TLII(TM->getTargetTriple(), TM->Options.VecLib);
  if (Conf.Freestanding) {
    TLII.disableAllFunctions();
  }
  FAM.registerPass([&] { return llvm::TargetLibraryAnalysis(TLII); });

  PB.registerModuleAnalyses(MAM);
  PB.registerCGSCCAnalyses(CGAM);
  PB.registerFunctionAnalyses(FAM);
  PB.registerLoopAnalyses(LAM);
  PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

  llvm::OptimizationLevel OL = (OptMode == ThinLTOOptMode::Oz)
                                   ? llvm::OptimizationLevel::Oz
                                   : llvm::OptimizationLevel::Os;

  llvm::ModulePassManager MPM;
  if (!Conf.DisableVerify) {
    MPM.addPass(llvm::VerifierPass());
  }
  MPM.addPass(PB.buildThinLTODefaultPipeline(OL, ImportSummary));
  if (!Conf.DisableVerify) {
    MPM.addPass(llvm::VerifierPass());
  }
  MPM.run(Mod, MAM);
  return true;
}

static bool runInProcessThinLTOBackend(
    const std::string &bcPath,
    const std::string &indexPath,
    const std::string &outObjPath,
    unsigned taskId,
    const ThinLTOPolicy &Policy) {
  llvm::LLVMContext Ctx;

  auto BufOrErr = llvm::MemoryBuffer::getFile(bcPath);
  if (!BufOrErr) {
    llvm::errs() << "[-] memllvm-ld: failed to open bitcode: " << bcPath << "\n";
    return false;
  }

  auto BMOrErr = llvm::lto::findThinLTOModule((*BufOrErr)->getMemBufferRef());
  if (!BMOrErr) {
    llvm::errs() << "[-] memllvm-ld: not a ThinLTO module: " << bcPath << ": "
                 << llvm::toString(BMOrErr.takeError()) << "\n";
    return false;
  }

  auto ModOrErr = BMOrErr->parseModule(Ctx);
  if (!ModOrErr) {
    llvm::errs() << "[-] memllvm-ld: failed to parse bitcode: " << bcPath << ": "
                 << llvm::toString(ModOrErr.takeError()) << "\n";
    return false;
  }
  std::unique_ptr<llvm::Module> M = std::move(*ModOrErr);

  auto IndexOrErr = llvm::getModuleSummaryIndexForFile(indexPath);
  if (!IndexOrErr) {
    llvm::errs() << "[-] memllvm-ld: failed to load ThinLTO index: " << indexPath << ": "
                 << llvm::toString(IndexOrErr.takeError()) << "\n";
    return false;
  }
  std::unique_ptr<llvm::ModuleSummaryIndex> CombinedIndex = std::move(*IndexOrErr);

  llvm::FunctionImporter::ImportIDTable ImportIDs;
  llvm::FunctionImporter::ImportMapTy ImportList(ImportIDs);
  llvm::lto::initImportList(*M, *CombinedIndex, ImportList);

  llvm::StringMap<llvm::GVSummaryMapTy> ModuleToDefinedGVSummaries;
  CombinedIndex->collectDefinedGVSummariesPerModule(ModuleToDefinedGVSummaries);
  llvm::GVSummaryMapTy EmptyGlobals;
  const llvm::GVSummaryMapTy *DefinedGlobalsPtr = &EmptyGlobals;
  std::string MatchedModPath;
  std::string NormBc = normalizePathKey(bcPath);
  for (const auto &Entry : ModuleToDefinedGVSummaries) {
    if (normalizePathKey(Entry.first()) == NormBc) {
      DefinedGlobalsPtr = &Entry.second;
      MatchedModPath = Entry.first().str();
      break;
    }
  }
  if (DefinedGlobalsPtr == &EmptyGlobals && !ModuleToDefinedGVSummaries.empty()) {
    llvm::StringRef BaseName = llvm::sys::path::filename(bcPath);
    for (const auto &Entry : ModuleToDefinedGVSummaries) {
      if (llvm::sys::path::filename(Entry.first()).equals_insensitive(BaseName)) {
        DefinedGlobalsPtr = &Entry.second;
        MatchedModPath = Entry.first().str();
        break;
      }
    }
  }
  if (!MatchedModPath.empty()) {
    M->setModuleIdentifier(MatchedModPath);
  }

  // In MSVC C++ ABI, vector deleting destructors (??_E...) are often emitted as
  // GlobalAliases pointing to scalar deleting destructors (??_G...) in the same
  // module. Distributed ThinLTO indexes may omit alias prevailing entries, causing
  // thinBackend to convert the alias into an undefined declaration while the vtable
  // still references it. Resolve such local aliases to their aliasee directly.
  {
    llvm::SmallVector<llvm::GlobalAlias *, 8> AliasesToResolve;
    for (llvm::GlobalAlias &GA : M->aliases()) {
      if (GA.hasLocalLinkage() || GA.isDiscardableIfUnused() || GA.isWeakForLinker()) {
        if (auto *AliaseeGV = llvm::dyn_cast<llvm::GlobalValue>(GA.getAliasee()->stripPointerCasts())) {
          if (!AliaseeGV->isDeclaration()) {
            AliasesToResolve.push_back(&GA);
          }
        }
      }
    }
    for (llvm::GlobalAlias *GA : AliasesToResolve) {
      GA->replaceAllUsesWith(GA->getAliasee());
      GA->eraseFromParent();
    }
  }

  llvm::lto::Config Conf;
  Conf.OptLevel = 2;
  Conf.CGOptLevel = llvm::CodeGenOptLevel::Default;
  Conf.RelocModel = llvm::Reloc::PIC_;
  Conf.Options.FunctionSections = true;
  Conf.Options.DataSections = true;

  std::string TmpOut = outObjPath + ".tmp." + std::to_string(GetCurrentProcessId()) + "." +
                       std::to_string(GetCurrentThreadId()) + "." + std::to_string(taskId);
  auto AddStream = [&](size_t, const llvm::Twine &)
      -> llvm::Expected<std::unique_ptr<llvm::CachedFileStream>> {
    std::error_code EC;
    auto OS = std::make_unique<llvm::raw_fd_ostream>(TmpOut, EC, llvm::sys::fs::OF_None);
    if (EC) {
      return llvm::createStringError(EC, "cannot open " + TmpOut);
    }
    return std::make_unique<llvm::CachedFileStream>(std::move(OS), TmpOut);
  };

  if (Policy.OptMode == ThinLTOOptMode::O2) {
    Conf.PostImportModuleHook = [](unsigned, const llvm::Module &ConstMod) -> bool {
      auto &Mod = const_cast<llvm::Module &>(ConstMod);
      applyNoJumpTablesAttr(Mod);
      return true;
    };
    Conf.PostOptModuleHook = [Policy](unsigned, const llvm::Module &ConstMod) -> bool {
      auto &Mod = const_cast<llvm::Module &>(ConstMod);
      applyNoJumpTablesAttr(Mod);
      memllvm::runFullPipeline(Mod, Policy.Cleanup);
      applyNoJumpTablesAttr(Mod);
      return true;
    };

    if (llvm::Error E = llvm::lto::thinBackend(
            Conf, taskId, AddStream, *M, *CombinedIndex, ImportList, *DefinedGlobalsPtr,
            nullptr, /*CodeGenOnly=*/false)) {
      llvm::errs() << "[-] memllvm-ld: thinBackend failed for " << bcPath << ": "
                   << llvm::toString(std::move(E)) << "\n";
      llvm::sys::fs::remove(TmpOut);
      return false;
    }
  } else {
    // Phase 1: Run native ThinLTO promotion, dead-symbol dropping,
    // internalization, and cross-module importing, stopping right before opt().
    bool StoppedPostImport = false;
    Conf.PostImportModuleHook = [&](unsigned, const llvm::Module &) -> bool {
      StoppedPostImport = true;
      return false;
    };

    if (llvm::Error E = llvm::lto::thinBackend(
            Conf, taskId, AddStream, *M, *CombinedIndex, ImportList, *DefinedGlobalsPtr,
            nullptr, /*CodeGenOnly=*/false)) {
      llvm::errs() << "[-] memllvm-ld: thinBackend import phase failed for " << bcPath << ": "
                   << llvm::toString(std::move(E)) << "\n";
      llvm::sys::fs::remove(TmpOut);
      return false;
    }
    if (!StoppedPostImport) {
      llvm::errs() << "[-] memllvm-ld: unexpected thinBackend early exit before import hook for "
                   << bcPath << "\n";
      llvm::sys::fs::remove(TmpOut);
      return false;
    }

    // Phase 2: Run genuine ThinLTO Os/Oz middle-end pipeline with real
    // ImportSummary, followed by MemLLVM passes (+ optional safe cleanup).
    applyNoJumpTablesAttr(*M);
    if (!runThinLTOSizeOptPipeline(*M, Conf, Policy.OptMode, CombinedIndex.get())) {
      llvm::sys::fs::remove(TmpOut);
      return false;
    }
    applyNoJumpTablesAttr(*M);
    memllvm::runFullPipeline(*M, Policy.Cleanup);
    applyNoJumpTablesAttr(*M);
    applyPostPipelineSizeAttrs(*M, Policy.OptMode);

    // Phase 3: Run native ThinLTO codegen only on the transformed module.
    Conf.PostImportModuleHook = nullptr;
    Conf.PostOptModuleHook = nullptr;
    if (llvm::Error E = llvm::lto::thinBackend(
            Conf, taskId, AddStream, *M, *CombinedIndex, ImportList, *DefinedGlobalsPtr,
            nullptr, /*CodeGenOnly=*/true)) {
      llvm::errs() << "[-] memllvm-ld: thinBackend codegen failed for " << bcPath << ": "
                   << llvm::toString(std::move(E)) << "\n";
      llvm::sys::fs::remove(TmpOut);
      return false;
    }
  }

  if (!MoveFileExA(TmpOut.c_str(), outObjPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    bool HavePublished = llvm::sys::fs::exists(outObjPath);
    llvm::sys::fs::remove(TmpOut);
    if (!HavePublished) {
      llvm::errs() << "[-] memllvm-ld: failed to commit cached object " << outObjPath << "\n";
      return false;
    }
  }
  return true;
}

int main(int argc, char **argv) {
  llvm::InitLLVM X(argc, argv);

  llvm::InitializeAllTargetInfos();
  llvm::InitializeAllTargets();
  llvm::InitializeAllTargetMCs();
  llvm::InitializeAllAsmPrinters();
  llvm::InitializeAllAsmParsers();

  llvm::BumpPtrAllocator Alloc;
  llvm::StringSaver Saver(Alloc);
  llvm::SmallVector<const char *, 64> ExpandedArgs(argv, argv + argc);
  llvm::cl::ExpandResponseFiles(Saver, llvm::cl::TokenizeWindowsCommandLine, ExpandedArgs);

  std::string ExplicitBinOut;
  std::string LinkOutPath;
  std::string CacheDir;
  std::string ExplicitSeed;
  std::string StringEncryptVal;
  ThinLTOPolicy Policy;
  MemllvmPackOptions PackOpts{};
  PackOpts.format = MEMLLVM_PACK_FORMAT_RAW;
  bool ExplicitOptOrCleanup = false;
  bool KeepPe = false;
  bool NoPack = false;
  std::vector<std::string> OwnedArgs;
  OwnedArgs.reserve(ExpandedArgs.size() + 8);
  OwnedArgs.push_back("lld-link");

  for (size_t i = 1; i < ExpandedArgs.size(); ++i) {
    llvm::StringRef Arg(ExpandedArgs[i]);

    if (startsWithCI(Arg, "/memllvm-out:") || startsWithCI(Arg, "-memllvm-out:")) {
      ExplicitBinOut = Arg.substr(13).str();
      continue;
    }
    if (startsWithCI(Arg, "/memllvm-lto-cache:") || startsWithCI(Arg, "-memllvm-lto-cache:")) {
      CacheDir = Arg.substr(19).str();
      continue;
    }
    if (startsWithCI(Arg, "/memllvm-hash-seed:") || startsWithCI(Arg, "-memllvm-hash-seed:")) {
      ExplicitSeed = Arg.substr(19).str();
      continue;
    }
    if (startsWithCI(Arg, "/memllvm-string-encrypt:") || startsWithCI(Arg, "-memllvm-string-encrypt:")) {
      StringEncryptVal = Arg.substr(24).str();
      continue;
    }
    if (startsWithCI(Arg, "/memllvm-opt:") || startsWithCI(Arg, "-memllvm-opt:")) {
      llvm::StringRef Val = Arg.substr(13);
      if (!parseOptMode(Val, Policy.OptMode)) {
        llvm::errs() << "[-] memllvm-ld: invalid /memllvm-opt value '" << Val
                     << "' (expected O2, Os, or Oz)\n";
        return 1;
      }
      ExplicitOptOrCleanup = true;
      continue;
    }
    if (startsWithCI(Arg, "/memllvm-cleanup:") || startsWithCI(Arg, "-memllvm-cleanup:")) {
      llvm::StringRef Val = Arg.substr(17);
      if (!parseCleanupMode(Val, Policy.Cleanup)) {
        llvm::errs() << "[-] memllvm-ld: invalid /memllvm-cleanup value '" << Val
                     << "' (expected none or safe)\n";
        return 1;
      }
      ExplicitOptOrCleanup = true;
      continue;
    }
    if (startsWithCI(Arg, "/memllvm-format:") || startsWithCI(Arg, "-memllvm-format:")) {
      llvm::StringRef Val = Arg.substr(16);
      if (Val.equals_insensitive("raw")) {
        PackOpts.format = MEMLLVM_PACK_FORMAT_RAW;
      } else if (Val.equals_insensitive("sparse-v1")) {
        PackOpts.format = MEMLLVM_PACK_FORMAT_SPARSE_V1;
      } else {
        llvm::errs() << "[-] memllvm-ld: invalid /memllvm-format value '" << Val
                     << "' (expected raw or sparse-v1)\n";
        return 1;
      }
      continue;
    }
    if (Arg.equals_insensitive("/memllvm-keep-pe") || Arg.equals_insensitive("-memllvm-keep-pe")) {
      KeepPe = true;
      continue;
    }
    if (Arg.equals_insensitive("/memllvm-no-pack") || Arg.equals_insensitive("-memllvm-no-pack")) {
      NoPack = true;
      continue;
    }
    if (startsWithCI(Arg, "/OUT:") || startsWithCI(Arg, "-OUT:")) {
      LinkOutPath = Arg.substr(5).str();
      continue;
    }

    OwnedArgs.push_back(Arg.str());
  }

  if (!StringEncryptVal.empty()) {
    _putenv_s("MEMLLVM_STRING_ENCRYPT", StringEncryptVal.c_str());
  }

  // Flat binaries have no PE IAT: system imports are resolved dynamically by
  // MemLLVM passes. Passing OS import libraries anyway makes lld pull import
  // members that collide with ltl's strong runtime shims (e.g. GetStdHandle).
  OwnedArgs.erase(
      std::remove_if(OwnedArgs.begin(), OwnedArgs.end(),
                     [](const std::string &A) {
                       if (isSystemImportLib(A)) return true;
                       if (startsWithCI(A, "/DEFAULTLIB:") || startsWithCI(A, "-DEFAULTLIB:")) {
                         return isSystemImportLib(llvm::StringRef(A).drop_front(12));
                       }
                       return false;
                     }),
      OwnedArgs.end());

  std::string FinalBinPath;
  if (!ExplicitBinOut.empty()) {
    FinalBinPath = ExplicitBinOut;
  } else if (!LinkOutPath.empty()) {
    FinalBinPath = replaceExtWithFormat(LinkOutPath, PackOpts.format);
  } else {
    FinalBinPath = (PackOpts.format == MEMLLVM_PACK_FORMAT_SPARSE_V1) ? "a.mbin" : "a.bin";
  }

  // Detect any ThinLTO Bitcode input files
  std::vector<std::string> BitcodeInputs;
  for (size_t i = 1; i < OwnedArgs.size(); ++i) {
    const std::string &Arg = OwnedArgs[i];
    if (Arg.empty() || Arg[0] == '/' || Arg[0] == '-') continue;
    if ((endsWithCI(Arg, ".obj") || endsWithCI(Arg, ".bc")) && isBitcodeFile(Arg)) {
      BitcodeInputs.push_back(Arg);
    }
  }

  // ==========================================================================
  // MemLLVM 2.0 In-Process ThinLTO Pipeline (triggered automatically on .bc)
  // ==========================================================================
  if (!BitcodeInputs.empty()) {
    if (CacheDir.empty()) {
      llvm::SmallString<260> Dir(FinalBinPath);
      llvm::sys::path::remove_filename(Dir);
      if (Dir.empty()) Dir = ".";
      llvm::sys::path::append(Dir, "memllvm_lto_cache");
      CacheDir = std::string(Dir.str());
    }
    llvm::sys::fs::create_directories(CacheDir);

    std::string SessionSeed = ensureSessionSeed(CacheDir, ExplicitSeed);
    std::string StrEncEnv = std::getenv("MEMLLVM_STRING_ENCRYPT") ? std::getenv("MEMLLVM_STRING_ENCRYPT") : "0";

    // 1. Run ThinLTO index-only link via lldCOFF (~5ms)
    std::string ActualEntry = detectBitcodeEntrySymbol(BitcodeInputs);
    llvm::SmallString<260> LiveListPath;
    if (std::error_code EC = llvm::sys::fs::createTemporaryFile("memllvm_live", "txt", LiveListPath)) {
      llvm::errs() << "[-] memllvm-ld: failed to create live list temp file\n";
      return 1;
    }
    std::string LiveListStr(LiveListPath.str());

    std::vector<std::string> IndexArgs;
    IndexArgs.reserve(OwnedArgs.size() + 6);
    for (const auto &A : OwnedArgs) {
      if (startsWithCI(A, "/ENTRY:") || startsWithCI(A, "-ENTRY:")) continue;
      if (startsWithCI(A, "/ALIGN:") || startsWithCI(A, "-ALIGN:")) continue;
      if (startsWithCI(A, "/FILEALIGN:") || startsWithCI(A, "-FILEALIGN:")) continue;
      IndexArgs.push_back(A);
    }
    IndexArgs.push_back("/ENTRY:" + ActualEntry);
    IndexArgs.push_back("/FORCE:UNRESOLVED");
    IndexArgs.push_back("/FORCE:MULTIPLE");
    IndexArgs.push_back("/thinlto-index-only:" + LiveListStr);
    IndexArgs.push_back("/OUT:" + CacheDir + "\\thinlto_dummy.exe");

    std::vector<const char *> IndexPtrs;
    IndexPtrs.reserve(IndexArgs.size());
    for (const auto &S : IndexArgs) IndexPtrs.push_back(S.c_str());

    // Suppress expected /FORCE:UNRESOLVED warnings for dynamic Win32 APIs during indexing
    std::string IndexErrBuf;
    llvm::raw_string_ostream IndexErrOS(IndexErrBuf);
    lld::Result IdxRes = lld::lldMain(IndexPtrs, llvm::outs(), IndexErrOS,
                                      {{lld::WinLink, &lld::coff::link}});
    if (IdxRes.retCode != 0) {
      llvm::errs() << IndexErrBuf;
      llvm::sys::fs::remove(LiveListStr);
      return IdxRes.retCode;
    }

    // 2. Parse live bitcode list
    std::vector<std::string> LiveBCs;
    {
      std::ifstream in(LiveListStr);
      std::string line;
      while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (!line.empty()) LiveBCs.push_back(line);
      }
    }
    llvm::sys::fs::remove(LiveListStr);

    // 3. Parallel cached in-process ThinLTO backend with MemLLVM passes
    std::unordered_map<std::string, std::string> LiveToNative;
    std::mutex MapMu;
    std::atomic<bool> AnyFailed{false};
    unsigned CacheHits = 0;
    unsigned CacheMisses = 0;

    auto processOne = [&](size_t idx) {
      const std::string &bcPath = LiveBCs[idx];
      std::string indexPath = bcPath + ".thinlto.bc";

      auto BcBuf = llvm::MemoryBuffer::getFile(bcPath);
      auto IdxBuf = llvm::MemoryBuffer::getFile(indexPath);
      if (!BcBuf || !IdxBuf) {
        llvm::errs() << "[-] memllvm-ld: missing bitcode/index for " << bcPath << "\n";
        AnyFailed.store(true);
        return;
      }

      uint64_t h = 0xCBF29CE484222325ULL;
      h = fnv1aUpdate(h, (*BcBuf)->getBufferStart(), (*BcBuf)->getBufferSize());
      h = fnv1aUpdate(h, (*IdxBuf)->getBufferStart(), (*IdxBuf)->getBufferSize());
      h = fnv1aStr(h, SessionSeed);
      h = fnv1aStr(h, StrEncEnv);
      h = fnv1aStr(h, std::string("opt=") + optModeName(Policy.OptMode));
      h = fnv1aStr(h, std::string("cleanup=") + cleanupModeName(Policy.Cleanup));
      h = fnv1aStr(h, std::string("cg=default"));
      h = fnv1aStr(h, std::string("llvm=") + LLVM_VERSION_STRING);
      h = fnv1aStr(h, "memllvm_v4_thinlto");
      h = fnv1aStr(h, std::string("driver=") + __DATE__ + " " + __TIME__);

      std::string nativeObj = CacheDir + "\\" + hexU64(h) + ".obj";
      bool hit = llvm::sys::fs::exists(nativeObj);
      if (!hit) {
        if (!runInProcessThinLTOBackend(bcPath, indexPath, nativeObj,
                                        static_cast<unsigned>(idx), Policy)) {
          AnyFailed.store(true);
          return;
        }
      }

      llvm::sys::fs::remove(indexPath);
      std::lock_guard<std::mutex> lk(MapMu);
      LiveToNative[normalizePathKey(bcPath)] = nativeObj;
      if (hit) ++CacheHits;
      else ++CacheMisses;
    };

    if (LiveBCs.size() <= 1) {
      for (size_t i = 0; i < LiveBCs.size(); ++i) processOne(i);
    } else {
      unsigned numWorkers = std::min<unsigned>(
          static_cast<unsigned>(LiveBCs.size()),
          std::max(1u, std::thread::hardware_concurrency()));
      std::atomic<size_t> nextIdx{0};
      std::vector<std::thread> workers;
      workers.reserve(numWorkers);
      for (unsigned w = 0; w < numWorkers; ++w) {
        workers.emplace_back([&]() {
          while (true) {
            size_t i = nextIdx.fetch_add(1);
            if (i >= LiveBCs.size() || AnyFailed.load()) break;
            processOne(i);
          }
        });
      }
      for (auto &t : workers) t.join();
    }

    if (AnyFailed.load()) return 1;

    llvm::outs() << "[memllvm-ld] ThinLTO (opt=" << optModeName(Policy.OptMode)
                 << ", cg=default, cleanup=" << cleanupModeName(Policy.Cleanup)
                 << "): " << LiveBCs.size() << "/" << BitcodeInputs.size()
                 << " live module(s), cache " << CacheHits << " hit / " << CacheMisses << " miss\n";

    // 4. Rewrite OwnedArgs: swap live bitcode inputs for native cached .obj, drop dead bitcode inputs
    std::vector<std::string> FinalArgs;
    FinalArgs.reserve(OwnedArgs.size());
    for (size_t i = 0; i < OwnedArgs.size(); ++i) {
      const std::string &Arg = OwnedArgs[i];
      if (i > 0 && !Arg.empty() && Arg[0] != '/' && Arg[0] != '-' &&
          (endsWithCI(Arg, ".obj") || endsWithCI(Arg, ".bc")) && isBitcodeFile(Arg)) {
        auto It = LiveToNative.find(normalizePathKey(Arg));
        if (It != LiveToNative.end()) {
          FinalArgs.push_back(It->second);
        }
        // Dead bitcode module: omitted completely!
      } else {
        FinalArgs.push_back(Arg);
      }
    }
    OwnedArgs = std::move(FinalArgs);
  } else if (ExplicitOptOrCleanup) {
    llvm::outs() << "[memllvm-ld] Notice: no ThinLTO bitcode inputs detected; "
                 << "/memllvm-opt:" << optModeName(Policy.OptMode)
                 << " and /memllvm-cleanup:" << cleanupModeName(Policy.Cleanup)
                 << " do not re-optimize native COFF objects.\n";
  }

  // If /memllvm-no-pack is set, act as a direct lld-link passthrough.
  // Compact alignment flags are dropped so the emitted PE stays loadable by Windows.
  if (NoPack) {
    std::vector<std::string> PassArgs;
    PassArgs.reserve(OwnedArgs.size() + 1);
    for (const auto &A : OwnedArgs) {
      if (!isCompactAlignFlag(A)) PassArgs.push_back(A);
    }
    if (!LinkOutPath.empty()) {
      PassArgs.push_back("/OUT:" + LinkOutPath);
    }
    std::vector<const char *> PtrArgs;
    PtrArgs.reserve(PassArgs.size());
    for (const auto &S : PassArgs) PtrArgs.push_back(S.c_str());
    lld::Result Res = lld::lldMain(PtrArgs, llvm::outs(), llvm::errs(),
                                   {{lld::WinLink, &lld::coff::link}});
    return Res.retCode;
  }

  // The packed image is always linked to a temp PE using the caller's compact
  // alignment. Any PE kept for direct execution (/memllvm-keep-pe) is linked
  // separately with default 4K/512 alignment, which the Windows loader requires.
  llvm::SmallString<260> TmpPath;
  if (std::error_code EC = llvm::sys::fs::createTemporaryFile("memllvm_ld", "exe", TmpPath)) {
    llvm::errs() << "[-] memllvm-ld: failed to create temporary PE path: " << EC.message() << "\n";
    return 1;
  }
  std::string TempPePath = std::string(TmpPath.str());

  auto RunLink = [&](const std::vector<std::string> &ArgList) -> bool {
    std::vector<const char *> PtrArgs;
    PtrArgs.reserve(ArgList.size());
    for (const auto &S : ArgList) PtrArgs.push_back(S.c_str());
    lld::Result Res = lld::lldMain(PtrArgs, llvm::outs(), llvm::errs(),
                                   {{lld::WinLink, &lld::coff::link}});
    return Res.retCode == 0;
  };

  std::vector<std::string> PackArgs;
  PackArgs.reserve(OwnedArgs.size() + 3);
  for (const auto &A : OwnedArgs) {
    if (!isCompactAlignFlag(A)) PackArgs.push_back(A);
  }
  PackArgs.push_back("/ALIGN:16");
  PackArgs.push_back("/FILEALIGN:16");
  PackArgs.push_back("/OUT:" + TempPePath);
  if (!RunLink(PackArgs)) {
    llvm::sys::fs::remove(TempPePath);
    return 1;
  }

  auto BufOrErr = llvm::MemoryBuffer::getFile(TempPePath);
  if (!BufOrErr) {
    llvm::errs() << "[-] memllvm-ld: failed to read linked image: " << TempPePath << "\n";
    llvm::sys::fs::remove(TempPePath);
    return 1;
  }

  const auto &Buf = *BufOrErr.get();

  if (KeepPe) {
    std::string PeOutPath = (!LinkOutPath.empty() && !endsWithCI(LinkOutPath, ".bin"))
                                ? LinkOutPath
                                : replaceExtWithExe(FinalBinPath);
    std::vector<std::string> PeArgs;
    PeArgs.reserve(OwnedArgs.size() + 1);
    for (const auto &A : OwnedArgs) {
      if (!isCompactAlignFlag(A)) PeArgs.push_back(A);
    }
    PeArgs.push_back("/OUT:" + PeOutPath);
    if (!RunLink(PeArgs)) {
      BufOrErr->reset();
      llvm::sys::fs::remove(TempPePath);
      return 1;
    }
    llvm::outs() << "[memllvm-ld] Runnable PE: " << PeOutPath << "\n";
  }

  int PackRc = memllvm_pack_pe_buffer_ex(
      reinterpret_cast<const uint8_t *>(Buf.getBufferStart()),
      Buf.getBufferSize(),
      FinalBinPath.c_str(),
      FinalBinPath.c_str(),
      &PackOpts);

  BufOrErr->reset();
  llvm::sys::fs::remove(TempPePath);
  return PackRc;
}
