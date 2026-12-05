# MemLLVM

<div align="center">

### Next-Generation LLVM Pass Plugin & Freestanding C/C++ Runtime for Position-Independent Flat Machine Code Generation
**Compile Modern C and C++20 Projects Directly into Standalone, In-Memory Runnable Flat Machine Code (`.bin`)**

[![Continuous Integration](https://github.com/Laster-dev/MemLLVM/actions/workflows/ci.yml/badge.svg)](https://github.com/Laster-dev/MemLLVM/actions/workflows/ci.yml)
[![Build & Release](https://github.com/Laster-dev/MemLLVM/actions/workflows/release.yml/badge.svg)](https://github.com/Laster-dev/MemLLVM/actions/workflows/release.yml)
[![Platform](https://img.shields.io/badge/Platform-Windows%20x64-0078D6.svg?logo=windows)](https://microsoft.com)
[![Toolchain](https://img.shields.io/badge/Toolchain-LLVM%20%2F%20Clang--cl%2022-269539.svg?logo=llvm)](https://llvm.org)
[![Standard](https://img.shields.io/badge/Language-C17%20%2F%20C%2B%2B20%20%2F%20C%2B%2B23-f34b7d.svg?logo=c%2B%2B)](https://isocpp.org)
[![Tests](https://img.shields.io/badge/Tests-27%2F27%20Passed%20(100%25)-brightgreen.svg)](#-tests--showcase-projects)
[![License](https://img.shields.io/badge/License-MIT-blueviolet.svg)](LICENSE)

[**English**](readme.md) | [**简体中文**](readme_zh.md) | [**Quick Start**](#-quick-start) | [**QQ Group (1139087953)**](https://qm.qq.com/q/ZD8D1hh9G8)

</div>

---

## 🌟 Overview

**MemLLVM** is an out-of-tree **LLVM New Pass Manager plugin** paired with a freestanding C/C++ runtime (`ltl.lib`), tailored for Windows `clang-cl`. Instead of wrapping executables in a reflective PE loader or OS emulator, MemLLVM transforms LLVM IR at compile time to strip native PE loader assumptions (IAT, `.reloc` directories, OS TLS slots, section alignment), producing a **single contiguous, self-relocating flat binary (`.bin`)**:

```cpp
typedef void (*ShellcodeEntry)();
((ShellcodeEntry)pMemory)(); // Self-rebases, boots C++20 runtime & static ctors, enters main()
```

---

## 🏗️ Architecture Pipeline

```mermaid
flowchart TD
    Src["Modern C / C++20 Source Code"] --> Front["Clang-cl AST & LLVM IR Optimizer"]
    Front --> Passes

    subgraph Passes["MemLLVM 8-Stage IR Pass Plugin"]
        direction TB
        P1["1. AutoMemoryPass — Freestanding Heap Synthesis"] --> P2["2. StlStubPass — TLS / Exception Stubbing"]
        P2 --> P3["3. GlobalLifecyclePass — IR Ctor / Dtor Dispatch"]
        P3 --> P4["4. GlobalSectionPass — Flat Section Merging"]
        P4 --> P5["5. GlobalPointerPass — VTable & Pointer Rebasing"]
        P5 --> P6["6. AutoLoadLibraryPass — On-Demand Subsystem DLLs"]
        P6 --> P7["7. StackStringPass — Compound Stack Pool JIT Decrypt & Wipe"]
        P7 --> P8["8. ApiResolvePass — IAT Stripping & Session-Polymorphic PEB Hash"]
    end

    Passes --> Link["COFF Objects + Freestanding Runtime (ltl.lib / /MT)"]
    Link --> Pack["Native Flat Packer (memllvm_pack.exe) + Self-Rebase Stub + .rsrc Leaf Encryption"]
    Pack --> Out(["Standalone Self-Relocating Flat Binary (.bin)"])
```

---

## 🚀 Quick Start

<details open>
<summary><b>Path A: CLI Fast Track (Recommended)</b></summary>

```bat
:: 1. Compile source into COFF object with MemLLVM Pass (/MT required to match ltl.lib)
clang-cl /c /O2 /MT /GS- /GR- /clang:-fpass-plugin="%MEMLLVM_DIR%\bin\MemLLVM.dll" ^
  /clang:-fno-jump-tables /clang:-fno-builtin ^
  /I"%MEMLLVM_DIR%\include" /I"%MEMLLVM_DIR%\ltl\include" ^
  main.cpp /Fo:main.obj

:: 2. Link with freestanding LTL runtime (ltl.lib is built with /MT; no default CRT)
lld-link /NODEFAULTLIB /ENTRY:main /OPT:REF /OPT:ICF /ALIGN:512 /MERGE:.rdata=.text ^
  /LIBPATH:"%MEMLLVM_DIR%\lib" /LIBPATH:"%MEMLLVM_DIR%\ltl" ^
  main.obj ltl.lib kernel32.lib user32.lib /OUT:main.exe

:: 3. Extract self-relocating flat binary (.bin) — zero Python required
"%MEMLLVM_DIR%\Tools\memllvm_pack.exe" main.exe main.bin

:: 4. Execute with bundled loader
"%MEMLLVM_DIR%\Tools\scloader_cli.exe" main.bin
```

</details>

<details>
<summary><b>Path B: Visual Studio Project Templates & One-Click Setup (Recommended IDE Flow)</b></summary>

1. Download `MemLLVM-SDK-windows-x64.zip` from [GitHub Releases](https://github.com/Laster-dev/MemLLVM/releases) and extract it (e.g. `C:\MemLLVM`).
2. In Visual Studio Installer, ensure **C++ Clang Compiler for Windows** and **MSBuild support for LLVM toolset** are installed.
3. Run `setup_env.bat` — configures `MEMLLVM_DIR`, binds `LLVMInstallDir` to the bundled ABI-aligned `toolchain/`, updates `PATH`, and **automatically installs the Visual Studio Project Templates** (or run `vs\install_vs_templates.bat` standalone).
4. Open Visual Studio -> **Create a new project** -> search **MemLLVM**:
   * **MemLLVM Flat Binary (Console C++20)**
   * **MemLLVM Flat Binary (Win32 GUI)**
5. Build or press **F5 / Ctrl+F5** directly! The template imports [`vs/MemLLVM.props`](vs/MemLLVM.props) and [`vs/MemLLVM.targets`](vs/MemLLVM.targets), automatically binding the pinned toolchain, `/MT` + `ltl.lib`, `MemLLVM.dll` pass plugin, `memllvm_pack.exe` `.bin` generation, and F5 loader execution.

<details>
<summary>Manual `.vcxproj` property checklist (if migrating an existing project)</summary>

* **General -> Platform Toolset**: `LLVM (clang-cl)`
* **C/C++ -> Additional Include Directories**: `$(MEMLLVM_DIR)\include;$(MEMLLVM_DIR)\ltl\include;%(AdditionalIncludeDirectories)`
* **C/C++ -> Code Generation**: Runtime Library `Multi-threaded (/MT)`, Exceptions `Yes (/EHsc)`, Security Check `Disable (/GS-)`
* **C/C++ -> Command Line -> Additional Options**: `/clang:-fpass-plugin="$(MEMLLVM_DIR)\bin\MemLLVM.dll" /clang:-fno-jump-tables /clang:-fno-builtin`
* **Linker -> Additional Library Directories**: `$(MEMLLVM_DIR)\lib;$(MEMLLVM_DIR)\ltl;%(AdditionalLibraryDirectories)`
* **Linker -> Input**: Ignore All Default Libraries `Yes (/NODEFAULTLIB)`, Additional Dependencies `ltl.lib;kernel32.lib;user32.lib;`
* **Linker -> Advanced -> Entry Point**: `main`
* **Post-Build Event**: `"$(MEMLLVM_DIR)\Tools\memllvm_pack.exe" "$(TargetPath)" "$(TargetDir)$(TargetName).bin"`

</details>

</details>

<details>
<summary><b>Optional Compile-Time Environment Variables</b></summary>

| Variable | Values | Default | Effect |
| :--- | :---: | :---: | :--- |
| `MEMLLVM_STRING_ENCRYPT` | `1` / `2` / `0` | `1` | `1`: Compound stack pool JIT decrypt + wipe (~+5.2% size); `2`: Encrypt all strings including `<= 2` bytes; `0`: Disable `StackStringPass`. |
| `MEMLLVM_HASH_SEED` | `0x<hex>` / `<int>` | Auto | Fixed 32-bit seed for API hash parameters (`Seed`, `ROT`, `MUL`, `XOR`). Auto-derives and caches per directory in `%LOCALAPPDATA%\MemLLVM\` when unset. |
| `MEMLLVM_VERBOSE` | `1` / `0` | `0` | Prints detailed compile-time IR transformation diagnostics. |
| `MEMLLVM_DISABLE_AUTO_LOADLIBRARY` | `1` / `0` | `0` | Disables automatic subsystem `LoadLibraryA` injection at entry / TU init. |

</details>

---

## 🎯 Capabilities, Boundaries & Deep Dives

<details>
<summary><b>1. Supported C/C++20/C++23 & Win32 Capabilities (Click to expand)</b></summary>

| Domain | Supported Capabilities |
| :--- | :--- |
| **C++20/23 Language Core** | Templates, concepts, lambdas, `constexpr`, virtual inheritance & vtables, Meyers thread-safe local statics (rewritten to atomic CAS, no OS TLS), C++20 coroutines (`co_await` / `co_return`). |
| **Session-Polymorphic API Hash** | Per-session randomized 4-parameter PEB hashing (`Seed`, `ROT`, `MUL`, `XOR`) injected into `Resolver.bc` and `ApiResolvePass`; `ltl.lib` decouples via `MemLLVM_GetApiAddressByName`. |
| **Stack String JIT Decrypt & Wipe** | `StackStringPass` merges function constants into encrypted `@func.str_pool`, decrypts on entry (`__memllvm_jit_decrypt`), and physically zeroes via `__memllvm_jit_wipe` on return. |
| **PE `.rsrc` & Leaf Encryption** | Preserves `.rsrc` 3-level tree while encrypting each leaf payload with per-leaf random keys; `crt_resources.cpp` decrypts on demand, creates GDI/kernel handles, and `SecureZeroMemory`-wipes buffers. |
| **Ordinal-Only (`[NONAME]`) Exports** | Pre-indexed 2,729 ordinal exports across 80 Windows 10/11 SDK DLLs with recursive multi-hop forwarder resolution (`DLL.#ord` / `DLL.func`). |
| **C++ Exceptions & Unwinding** | Full `try`/`catch`/`throw`/rethrow via `.pdata` preservation and runtime `RtlAddFunctionTable` registration (`MEMLLVME`). |
| **Concurrency & Parallelism** | `std::thread`, `std::jthread`, `std::mutex`, `std::condition_variable`, `std::shared_mutex`, `std::async`/`future`, `<semaphore>`, `<latch>`, `<barrier>`, `std::atomic::wait`, `std::execution::par`. |
| **Formatting, Diagnostics & Locale** | On-demand `std::format` Ryu tables (`ltl_format.lib`), C++23 `std::print`/`println`, `<stacktrace>`, `<source_location>`, `<chrono>` tzdb, `std::random_device`, named `std::locale`. |
| **Dual-CRT Stdio & Graphics** | Clears PEB `WindowFlags` `0x400`/`0x200` and intercepts both `msvcrt.dll` & `ucrtbase.dll` fd tables; supports Win32 GUI, GDI, DirectX 11 / DXGI, `winmm`, `std::fstream`, `std::filesystem`. |

</details>

<details>
<summary><b>2. Architectural Boundaries & Best Practices (4 Real-World Constraints)</b></summary>

1. **Module Identity & Paths**: In loaderless execution, `GetModuleHandle(NULL)` / `GetModuleFileName(NULL)` returns the **host process** path and relative paths resolve against the host's CWD. Pass asset paths explicitly or embed assets inline.
2. **Single-Entry x64 Only**: Generates a single-entry position-independent Windows x64 executable payload (no DLL Export Address Table, no x86/ARM64).
3. **Host Lifecycle Coupling**: Calling `exit()` / `abort()` calls `ExitProcess` and terminates the host process. Return cleanly from `main()` or call `ExitThread` in embedded hosts.
4. **OS Mitigations**: Flat images require executable pages (and writable `.data`/`.bss` inside the flat layout). Strict host CFG (`0xC0000409`) requires `SetProcessValidCallTargets`; ACG blocks dynamic executable allocation.

</details>

<details>
<summary><b>3. Engineering Pitfalls & Breakthroughs (7 Technical Notes)</b></summary>

1. **PEB `WindowFlags` `0x400`/`0x200` Trap**: Explorer/`ShellExecuteEx` sets bit `0x400` causing `kernelbase!GetStdHandle` to return `NULL` even after `SetStdHandle`. Loader/bootstrap clears `0x200|0x400` and sets `STARTF_USESTDHANDLES`.
2. **Dual CRT FD Tables (`msvcrt.dll` vs `ucrtbase.dll`)**: Both CRTs maintain isolated fd tables; loader duplicates and binds pipe handles across both runtimes.
3. **LLVM Pass C++ ABI Mismatch (`0xC0000374`)**: Shipped pinned `clang-plugin-toolchain.zip` binary-aligned with `MemLLVM.dll`.
4. **Meyers Singleton TLS Crash**: `StlStubPass` rewrites `_Init_thread_epoch` / `__tls_index` checks into non-TLS atomic CAS.
5. **x64 SEH `.pdata` Unwind Abort**: `crt_exceptions.cpp` compiles with `/EHsc` and `extract_flat_bin.py` preserves `.pdata` for `RtlAddFunctionTable`.
6. **Ordinal-Only Exports & Forwarders**: Compile-time binary search index + runtime `O(1)` ordinal lookup with cycle-checked multi-hop forwarder resolution.
7. **Headless `.rsrc` Subsystem**: In-memory 3-level parser + 26 static Win32 resource API shims in `crt_resources.cpp` with transparent OS fallback for system modules.

</details>

---

## 🧪 Tests & Showcase Projects

<details>
<summary><b>Showcase Projects (examples/ — 8 Real-World Targets)</b></summary>

Run `examples\build_all.bat` (or `powershell -File examples\build_all.ps1`) to build 7 core targets in ~14 seconds (`mimikatz` builds via MSBuild):

| Project | Scale / Language | Flat Binary Size | Highlights |
| :--- | :--- | :---: | :--- |
| **[WinMine](examples/winmine/)** | Pure C / Win32 | **1.02 MB** | Full encrypted `.rsrc` tree (`DialogBoxParamW`, `LoadMenuW`, bitmaps, icons, accelerators, `LoadStringW`) |
| **[SQLite3 CLI](examples/sqlite/)** | C / SQLite 3.45 | **219 KB** | Interactive SQL REPL, pipe & console stdio |
| **[DOOM](examples/doom/)** | Pure C (83 files) | **644 KB** | Software 3D rasterizer, keyboard input, audio mixer, `doom1.wad` streaming |
| **[Dear ImGui](examples/imgui/)** | C++17 | **909 KB** | Hardware-accelerated DirectX 11 / DXGI, multi-window docking |
| **[Box2D 3.0](examples/box2d/)** | Pure C (45 files) | **569 KB** | 2D rigid body physics + Win32 GDI rendering |
| **[CHIP-8 VM](examples/chip8/)** | C++20 | **49 KB** | 35-opcode CPU emulator, timers, sound, *Pong*/*Tetris* |
| **[Mimikatz 2.2.0](examples/mimikatz/)** | Complex C (114 TUs) | **1.20 MB** | Cross-TU tentative defs, ordinal imports, dual-CRT pipe I/O |
| **[Mock CLI](examples/mock_cli/)** | Minimal C | **5.6 KB** | Full-duplex stdio pipe & argument diagnostics |

</details>

<details>
<summary><b>Modern C++ Regression Suite (tests/run_cpp_tests.bat — 27/27 Passed)</b></summary>

Run `tests\run_cpp_tests.bat` to compile, link, extract, and execute all 27 tests in memory:

| ID | Feature | File | ID | Feature | File |
| :---: | :--- | :--- | :---: | :--- | :--- |
| **01** | `std::vector` | `test_cpp_stl_basic.cpp` | **15** | `std::async` / `future` | `test_cpp_async.cpp` |
| **02** | Global ctors | `test_cpp_global_obj.cpp` | **16** | C++20 `import std;` | `test_cpp_module_std.cpp` |
| **03** | Virtual / VTables | `test_cpp_polymorphism.cpp` | **17** | Fast `kprintf` | `test_stdio_kprintf.cpp` |
| **04** | Thread-safe statics | `test_cpp_thread_safe_static.cpp` | **18** | Multi-TU linking | `test_multi_tu_main.cpp` |
| **05** | Structs & `constexpr` | `test_cpp_struct_ptr_const.cpp` | **19** | `argc` / `argv` | `test_argv_ansi.cpp` |
| **06** | `.data` / `.bss` | `test_cpp_globals_data_bss.cpp` | **20** | C++ exceptions & RAII | `test_cpp_exceptions.cpp` |
| **07** | `std::mutex` | `test_cpp_mutex.cpp` | **21** | `std::random_device` | `test_random.cpp` |
| **08** | `std::thread` | `test_cpp_thread.cpp` | **22** | `std::chrono` tzdb | `test_tz.cpp` |
| **09** | `thread_local` | `test_cpp_thread_local.cpp` | **23** | `std::execution::par` | `test_execution.cpp` |
| **10** | `std::filesystem` | `test_cpp_filesystem.cpp` | **24** | `std::format` | `test_format.cpp` |
| **11** | `std::cout` | `test_cpp_iostream.cpp` | **25** | Semaphore / Latch / Barrier | `test_sync.cpp` |
| **12** | `std::fstream` | `test_cpp_fstream.cpp` | **26** | `std::stacktrace` | `test_stacktrace.cpp` |
| **13** | `std::cin` | `test_cpp_cin.cpp` | **27** | Named `std::locale` | `test_locale_named.cpp` |
| **14** | `std::regex` | `test_cpp_regex.cpp` | | | |

</details>

<details>
<summary><b>SCLoader / CSLoader Open-Source Status</b></summary>

* [`CSLoader/`](CSLoader/) publishes the core execution harness (`CallShellcode.asm`, SEH harness, de-elevation launcher, dual-CRT pipe redirection).
* The GUI presentation layer relies on the proprietary **CUI** Direct2D/DirectWrite framework and is not open-sourced; prebuilt `Tools/SCLoader.exe` and open-source `Tools/scloader_cli.exe` are included in every release.

</details>

---

## 💬 Community & QQ Group

Welcome to join the QQ group for technical discussion, bug reports, and feedback:

* **Group Name**: MemLLVM 扯皮交流
* **Group ID**: `1139087953`
* **One-Click Join (Auto-launches QQ)**: [**Click to Join QQ Group `1139087953`**](https://qm.qq.com/q/ZD8D1hh9G8)

<div align="left">
  <a href="https://qm.qq.com/q/ZD8D1hh9G8">
    <img src="qrcode_1796473607137.jpg" width="240" alt="MemLLVM QQ Group 1139087953 QR Code" />
  </a>
</div>

---

## 💖 Acknowledgements & License

Thanks to **[VC-LTL](https://github.com/Chuyu-Team/VC-LTL5)**, **[LLVM / Clang](https://llvm.org)**, **[Dear ImGui](https://github.com/ocornut/imgui)**, **[Box2D](https://github.com/erincatto/box2d)**, **id Software (DOOM)**, and **SQLite**.  
Licensed under the [MIT License](LICENSE).

<details>
<summary><b>Star History</b></summary>

[![Star History Chart](https://api.star-history.com/svg?repos=Laster-dev/MemLLVM&type=Date)](https://star-history.com/#Laster-dev/MemLLVM&Date)

</details>
