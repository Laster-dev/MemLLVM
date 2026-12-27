# MemLLVM

<div align="center">

### 基于 LLVM 编译管线与轻量级自举运行时的绝对位置无关纯内存扁平二进制生成框架
**将现代 C / C++20 工程直接编译为绝对位置无关、即开即用、可纯内存运行的机器码镜像（`.bin`）**

[![Continuous Integration](https://github.com/Laster-dev/MemLLVM/actions/workflows/ci.yml/badge.svg)](https://github.com/Laster-dev/MemLLVM/actions/workflows/ci.yml)
[![Build & Release](https://github.com/Laster-dev/MemLLVM/actions/workflows/release.yml/badge.svg)](https://github.com/Laster-dev/MemLLVM/actions/workflows/release.yml)
[![Platform](https://img.shields.io/badge/Platform-Windows%20x64-0078D6.svg?logo=windows)](https://microsoft.com)
[![Toolchain](https://img.shields.io/badge/Toolchain-LLVM%20%2F%20Clang--cl%2022-269539.svg?logo=llvm)](https://llvm.org)
[![Standard](https://img.shields.io/badge/Language-C17%20%2F%20C%2B%2B20%20%2F%20C%2B%2B23-f34b7d.svg?logo=c%2B%2B)](https://isocpp.org)
[![Tests](https://img.shields.io/badge/Tests-27%2F27%20%E5%85%A8%E9%87%8F%E9%80%9A%E8%BF%87%20(100%25)-brightgreen.svg)](#-实战样例与回归测试)
[![License](https://img.shields.io/badge/License-MIT-blueviolet.svg)](LICENSE)

[**English**](readme.md) | [**简体中文**](readme_zh.md) | [**快速上手**](#-快速上手) | [**QQ 交流群 (1139087953)**](https://qm.qq.com/q/ZD8D1hh9G8)

</div>

---

## 🌟 项目简介

**MemLLVM 2.0** 是一个基于 **LLVM ThinLTO + 嵌入式 `lld-link` 统一驱动（`memllvm-ld.exe`）** 与自举运行时（`ltl.lib`）的编译器工具链，专为 Windows `clang-cl` 打造。它不在宿主中套壳或模拟操作系统，而是在 **LLVM IR 链接期** 彻底剥离对 PE 加载器（IAT、`.reloc`、OS TLS 槽位、节区对齐）的依赖，直接输出**单段连续、自重定位的纯扁平机器码镜像（`.bin`）**；打包链路不落盘中间 PE，图形化工程与 `/memllvm-keep-pe` 会额外用标准对齐单独链接一份可直接运行的 `.exe`：

```cpp
typedef void (*ShellcodeEntry)();
((ShellcodeEntry)pMemory)(); // 瞬间自举重定位、初始化 C++20 运行时与全局构造，进入 main()
```

---

## 🏗️ 编译管线架构（MemLLVM 2.0）

```mermaid
flowchart TD
    Src["现代 C / C++20 源码"] --> Front["标准 clang-cl -flto=thin（零前端插件，并行输出 Bitcode）"]
    Front --> LD

    subgraph LD["memllvm-ld.exe 统一链接与打包驱动（单进程内存闭环，直接产出 .bin，可选可运行 exe）"]
        direction TB
        L1["1. 全程序 ThinLTO 索引、死函数裁剪与跨 TU 内联"] --> L2["2. 内容哈希增量缓存（FNV-1a，仅重编改动模块）"]
        L2 --> L3["3. 内嵌 MemLLVM 8 阶段 IR Pass（动态 API 懒加载缓存、栈池加密、TLS/异常改写）"]
        L3 --> L4["4. 内嵌 lld-link COFF 链接（内存缓冲输出，保留 /OPT:REF & /OPT:ICF）"]
        L4 --> L5["5. 内嵌打包器（ULEB128 差分重定位表 + 引导桩 + .rsrc 叶子加密）"]
    end

    LD --> Out(["纯内存自重定位扁平二进制镜像 (.bin)"])
```

> **向后兼容**：仍完整保留 v1.x 单 TU 插件模式（`clang-cl -fpass-plugin=MemLLVM.dll` + `lld-link` + `memllvm_pack.exe`），可在 Visual Studio 属性页一键切换。

---

## 🚀 快速上手

<details open>
<summary><b>路线 A：命令行极速上手（MemLLVM 2.0 推荐）</b></summary>

```bat
:: 1. 使用标准 clang-cl 输出 ThinLTO Bitcode（无需挂载前端插件，无 ABI 冲突风险）
clang-cl /c /O2 /MT /GS- /GR- /clang:-flto=thin ^
  /clang:-fno-jump-tables /clang:-fno-builtin ^
  /I"%MEMLLVM_DIR%\include" /I"%MEMLLVM_DIR%\ltl\include" ^
  main.cpp /Fo:main.obj

:: 2. 由 memllvm-ld.exe 一步完成 ThinLTO 增量编译、IR Pass、COFF 链接与直出 .bin
::    对齐参数自动选择（打包 16/16，可运行 exe 4096/512），无需手动传 /ALIGN
"%MEMLLVM_DIR%\Tools\memllvm-ld.exe" /NODEFAULTLIB /ENTRY:main /OPT:REF /OPT:ICF ^
  /MERGE:.rdata=.text ^
  /LIBPATH:"%MEMLLVM_DIR%\lib" /LIBPATH:"%MEMLLVM_DIR%\ltl" ^
  /memllvm-out:main.bin /memllvm-lto-cache:.lto_cache ^
  main.obj ltl.lib

:: 3. 使用自带加载器运行验证
"%MEMLLVM_DIR%\Tools\scloader_cli.exe" main.bin
```

> 追加 `/memllvm-keep-pe` 可额外生成一份标准 4096/512 对齐、可直接双击运行的同名 `.exe`（打包用 PE 仍保持 16 字节对齐以保证 `.bin` 最小）；VS 工程默认自动开启，可在属性页关闭。如需关闭字符串加密以追求极致体积（如极简 Win32 弹窗低至 **572 字节**），追加 `/memllvm-string-encrypt:0`。

</details>

<details>
<summary><b>路线 B：Visual Studio 一键项目模板与可视化属性页（推荐 IDE 方式）</b></summary>

1. 从 [GitHub Releases](https://github.com/Laster-dev/MemLLVM/releases) 下载并解压 `MemLLVM-SDK-windows-x64.zip`（如 `C:\MemLLVM`）。
2. 在 Visual Studio Installer 中勾选 **适用于 Windows 的 C++ Clang 编译器** 与 **LLVM 工具集 MSBuild 支持**。
3. 双击运行 `setup_env.bat`：自动配置 `MEMLLVM_DIR`、将 `LLVMInstallDir` 绑定至内置对齐的 `toolchain/`、挂载 `PATH`，并**自动安装 Visual Studio 项目模板**（也可单独运行 `vs\install_vs_templates.bat`）。
4. 打开 Visual Studio -> **创建新项目** -> 搜索 **MemLLVM**，即可直接创建：
   * **MemLLVM Flat Binary (Console C++20)**（控制台模板）
   * **MemLLVM Flat Binary (Win32 GUI)**（桌面窗口模板）
5. 新建后直接编译或按 **F5 / Ctrl+F5** 即可生成并运行 `.bin`！右键项目 -> **属性 -> 配置属性 -> MemLLVM** 即可通过可视化属性页（[`vs/MemLLVM.xml`](vs/MemLLVM.xml)）自由配置所有 MemLLVM 2.0 选项：
   * **启用 MemLLVM 2.0 ThinLTO 管线 (`MemLLVMUseLTO`)**：默认开启，使用 `memllvm-ld.exe` 无插件编译直出 `.bin`；关闭则回退 v1.x 插件模式（同样由 `memllvm-ld.exe` 链接、打包并生成可运行 exe）
   * **字符串加密级别 (`MemLLVMStringEncrypt`)**：关闭 / 智能加密 / 全量强制加密
   * **API 多态哈希种子 (`MemLLVMHashSeed`)** 与 **详细编译日志 (`MemLLVMVerbose`)**
   * **生成可运行 `.exe` (`MemLLVMKeepPE`)**（默认开启；关闭则仅输出 `.bin`）与 **禁用 `.bin` 自动打包 (`MemLLVMNoPack`)**
   * **ThinLTO 增量缓存目录 (`MemLLVMLtoCacheDir`)**、**扁平镜像输出路径 (`MemLLVMFlatBinPath`)** 与自定义工具链路径（`MemLLVMLdExe` 等）

<details>
<summary>手动配置现有 `.vcxproj` 属性清单（备选）</summary>

* 在 `.vcxproj` 中直接导入 `$(MEMLLVM_DIR)\vs\MemLLVM.props`（`Microsoft.Cpp.props` 之前）与 `$(MEMLLVM_DIR)\vs\MemLLVM.targets`（`Microsoft.Cpp.targets` 之后），即可自动获得全部 MemLLVM 2.0 管线与可视化属性页支持。
* 或手动配置 v1.x 模式：平台工具集 `LLVM (clang-cl)`、运行库 `/MT`、附加选项 `/clang:-fpass-plugin="$(MEMLLVM_DIR)\bin\MemLLVM.dll" /clang:-fno-jump-tables /clang:-fno-builtin`、链接器 `/NODEFAULTLIB` + `ltl.lib`、生成后事件调用 `memllvm_pack.exe`。

</details>

</details>

<details>
<summary><b>编译期高级环境变量参数（可选）</b></summary>

| 环境变量 | 可选值 | 默认值 | 说明 |
| :--- | :---: | :---: | :--- |
| `MEMLLVM_STRING_ENCRYPT` | `1` / `2` / `0` | `0` | `1`：复合栈缓冲池 JIT 解密并抹零（体积约 +5.2%）；`2`：强制加密含 `<= 2` 字节在内的全部常量；`0`：关闭 `StackStringPass`。 |
| `MEMLLVM_HASH_SEED` | `0x<hex>` / `<int>` | 自动随机 | 显式锁定 API 多态哈希参数（`Seed`、`ROT`、`MUL`、`XOR`）；未设置时按目录生成并缓存于 `%LOCALAPPDATA%\MemLLVM\`。 |
| `MEMLLVM_VERBOSE` | `1` / `0` | `0` | 打印字符串加密、API 解析与 DLL 注入详细编译日志。 |
| `MEMLLVM_DISABLE_AUTO_LOADLIBRARY` | `1` / `0` | `0` | 禁用在入口点 / TU 初始化阶段自动注入 `LoadLibraryA`。 |

</details>

---

## 🎯 技术能力、架构边界与硬核填坑

<details>
<summary><b>1. 核心支持能力总览（点击展开）</b></summary>

| 维度 | 支持能力与原理 |
| :--- | :--- |
| **现代 C++20/23 核心** | 模板、概念、Lambda、`constexpr`、多层虚继承与虚表、Meyers 线程安全局部静态变量（改写为无 TLS 原子 CAS）、C++20 协程（`co_await` / `co_return`）。 |
| **会话多态 API 动态哈希与懒缓存** | 按编译会话派生 4 参数动态哈希（`Seed`、`ROT`、`MUL`、`XOR`），`ApiResolvePass` 为高频 API 自动生成 8 字节 `.bss` 懒加载缓存桩（热路径仅 3 条指令，无需重复遍历 PEB），极简入口单次调用则保持零膨胀直调。 |
| **ULEB128 差分重定位表** | 内部指针与 C++ 虚表保持只读常量（完整享受 `/OPT:REF` 与 `/OPT:ICF` 裁剪），由引导桩通过紧凑 ULEB128 差分编码在入口一次性重定位，彻底省去海量逐项重定位代码。 |
| **字符串复合栈池加密** | `StackStringPass` 将函数常量打包为 `@func.str_pool` 密文并抹除原明文全局变量；入口处 `__memllvm_jit_decrypt`，退出前 `__memllvm_jit_wipe` 物理抹零。 |
| **原生 `.rsrc` 资源与叶子加密** | 保留 3 级资源目录树同时对叶子独立随机 Key 加密；`crt_resources.cpp` 按需解密并创建 GDI/内核句柄后立即 `SecureZeroMemory`。 |
| **无名序数（`[NONAME]`）导出** | 内置 Windows 10/11 SDK 80 个系统 DLL 共 2,729 项序数二分索引，支持带环路检测的多级转导链（`DLL.#ord` / `DLL.func`）。 |
| **C++ 异常与栈展开** | 保留 `.pdata` 并通过 `RtlAddFunctionTable` 动态注册，完整支持 `try`/`catch`/`throw`/rethrow 与 RAII 逆序析构。 |
| **并发与并行算法** | `std::thread`、`std::jthread`、`std::mutex`、`std::condition_variable`、`std::shared_mutex`、`std::async`/`future`、`<semaphore>`、`<latch>`、`<barrier>`、`std::atomic::wait`、`std::execution::par`。 |
| **格式化、诊断与本地化** | `std::format` 按需自动链接 `ltl_format.lib`（Ryu 表）、C++23 `std::print`/`println`、`<stacktrace>`、`<source_location>`、`<chrono>` 时区、`std::random_device`、命名 `std::locale`。 |
| **双 CRT 管道、数学与图形生态** | 穿透 PEB 抹除 `WindowFlags` `0x400`/`0x200` 并同时接管 `msvcrt.dll`/`ucrtbase.dll` fd 表；内置 SSE 标量数学（`fabs`/`sqrt`/`roundf`/`truncf`）、QPC 高精度计时与 MSVC STL 向量化算法桩；支持 Win32 GUI、GDI、DirectX 11 / DXGI、KTUI / WinUI 3 渲染、`winmm`、`std::fstream`、`std::filesystem`。 |

</details>

<details>
<summary><b>2. 无加载器环境下的架构边界与规范</b></summary>

1. **模块身份与路径割裂**：裸内存载荷没有独立 `HMODULE`，`GetModuleHandle(NULL)` / `GetModuleFileName(NULL)` 返回的是**宿主进程**路径，相对路径依赖宿主 CWD；资产路径应显式传参或内联打包。
2. **单入口纯 x64 模型**：产物为单入口 Windows x64 执行体（无 DLL 导出表 EAT，不支持 x86 / ARM64）。
3. **宿主生命周期耦合**：调用 `exit()` / `abort()` 会触发 `ExitProcess` 连带杀掉宿主进程；嵌入场景请通过 `main()` 正常 `return` 或调用 `ExitThread`。
4. **系统防护机制**：扁平镜像需要可执行内存页（且当前同块包含可写 `.data`/`.bss`）；若宿主开启严格 CFG（`0xC0000409`）需注册 `SetProcessValidCallTargets`，开启 ACG 则禁止动态分配可执行页。
5. **入口参数与工具运行库**：入口直接提升为 `main`/`wWinMain`，`main(int argc, char** argv)` 拿不到有效的 `argc/argv`，需要命令行时请调用 `GetCommandLineA/W`。另外 `Tools/memllvm-ld.exe` 依赖 `MSVCP140.dll` / `VCRUNTIME140*.dll`（VC++ 2015-2022 运行库），纯净机器请先安装 Redistributable。
6. **栈字符串池生命周期**：开启 `MEMLLVM_STRING_ENCRYPT` 后，字符串常量会解密到函数栈池并在返回前抹零。不要把这类指针交给会长期保存的 API（如窗口类注册、全局回调表），需要时请先复制。
7. **LockResource 缓冲缓存**：加密 `.rsrc` payload 解密到每进程 16 槽缓存；同时持有超过 16 个不同的 `LockResource` 指针可能导致更早的缓冲失效。

</details>

<details>
<summary><b>3. 底层实战填坑实录（7 项核心机制）</b></summary>

1. **PEB `WindowFlags` `0x400`/`0x200` 拦截**：Explorer / `ShellExecuteEx` 启动会置位 `0x400`，导致 `GetStdHandle` 强行返回 `NULL`；加载器通过清零 `0x200|0x400` 并开启 `STARTF_USESTDHANDLES` 彻底解封。
2. **双 CRT 文件描述符隔离（`msvcrt.dll` vs `ucrtbase.dll`）**：两套 CRT 拥有独立 fd 表，加载器通过 `DuplicateHandle` 同步接管两套运行时管道。
3. **LLVM 插件 C++ ABI 堆破坏（`0xC0000374`）**：随仓与 Release 绑定二进制对齐的 `clang-plugin-toolchain.zip`。
4. **Meyers 单例 TLS 空指针崩溃**：`StlStubPass` 将 `_Init_thread_epoch` 与 `__tls_index` 检查改写为无 TLS 原子 CAS。
5. **x64 SEH `.pdata` 缺失终止**：`crt_exceptions.cpp` 单独开启 `/EHsc` 编译，并在提取阶段保留 `.pdata` 供内核 `RtlVirtualUnwind` 回溯。
6. **序数导出与跨 DLL 转导链**：编译期序数索引表 + 运行时 `O(1)` 序数解析与递归转导器。
7. **无头扁平二进制 `.rsrc` 重构**：纯内存三级目录解析引擎 + `crt_resources.cpp` 内置 26 个 Win32 资源 API 垫片（外部系统模块自动回退原生 API）。

</details>

---

## 🧪 实战样例与回归测试

<details>
<summary><b>旗舰实战样例（examples/ — 8 个真实工程）</b></summary>

在根目录运行 `examples\build_all.bat`（或 `powershell -File examples\build_all.ps1`）可在约 14 秒内零 Python 构建以下 7 个核心样例（`mimikatz` 通过 MSBuild 构建）：

| 样例工程 | 规模与语言 | 扁平镜像体积 | 验证重点 |
| :--- | :--- | :---: | :--- |
| **[经典 Win32 扫雷](examples/winmine/)** | 纯 C / Win32 | **1.02 MB** | 叶子加密 `.rsrc` 树、`DialogBoxParamW`、`LoadMenuW`、位图/图标/快捷键/字串表 |
| **[官方 SQLite3 CLI](examples/sqlite/)** | C / SQLite 3.45 | **202 KB** | 交互式 SQL REPL、内存建表查询、管道与控制台 I/O |
| **[经典 DOOM 引擎](examples/doom/)** | 纯 C（83 文件） | **614 KB** | 软件 3D 光栅化、键盘控制、多声道音频混音、`doom1.wad` 读取 |
| **[Dear ImGui](examples/imgui/)** | C++17 | **829 KB** | DirectX 11 / DXGI 硬件加速渲染、多窗口停靠 |
| **[Box2D 3.0](examples/box2d/)** | 纯 C（45 文件） | **562 KB** | 2D 刚体物理引擎与 Win32 GDI 矢量渲染 |
| **[CHIP-8 虚拟机](examples/chip8/)** | C++20 | **47 KB** | 35 条指令仿真器、定时器、蜂鸣音效 |
| **[Mimikatz 2.2.0](examples/mimikatz/)** | 复杂 C（114 TUs） | **1.20 MB** | 跨 TU Tentative Definitions 合并、序数导入、双 CRT 管道 |
| **[Mock CLI 诊断桩](examples/mock_cli/)** | 精炼 C | **4.1 KB** | 全双工管道与参数透传诊断 |

</details>

<details>
<summary><b>现代 C++ 全量回归测试（tests/run_cpp_tests.bat — 27/27 全部通过）</b></summary>

执行 `tests\run_cpp_tests.bat` 自动完成全部 27 项现代 C++ 编译、链接、提取与纯内存执行验证：

| 编号 | 测试特性 | 源码文件 | 编号 | 测试特性 | 源码文件 |
| :---: | :--- | :--- | :---: | :--- | :--- |
| **01** | `std::vector` 容器 | `test_cpp_stl_basic.cpp` | **15** | `std::async` / `future` | `test_cpp_async.cpp` |
| **02** | 全局构造与析构 | `test_cpp_global_obj.cpp` | **16** | C++20 `import std;` | `test_cpp_module_std.cpp` |
| **03** | 多态与虚表重定位 | `test_cpp_polymorphism.cpp` | **17** | 内核直出 `kprintf` | `test_stdio_kprintf.cpp` |
| **04** | Meyers 线程安全静态 | `test_cpp_thread_safe_static.cpp` | **18** | 多翻译单元跨模块链接 | `test_multi_tu_main.cpp` |
| **05** | 复杂结构体与 `constexpr` | `test_cpp_struct_ptr_const.cpp` | **19** | 命令行参数 `argc/argv` | `test_argv_ansi.cpp` |
| **06** | `.data` 与 `.bss` 初始化 | `test_cpp_globals_data_bss.cpp` | **20** | C++ 异常与 RAII 展开 | `test_cpp_exceptions.cpp` |
| **07** | `std::mutex` 互斥锁 | `test_cpp_mutex.cpp` | **21** | `std::random_device` | `test_random.cpp` |
| **08** | `std::thread` 线程 | `test_cpp_thread.cpp` | **22** | `std::chrono` 时区数据库 | `test_tz.cpp` |
| **09** | `thread_local` 模拟 | `test_cpp_thread_local.cpp` | **23** | `std::execution::par` | `test_execution.cpp` |
| **10** | `std::filesystem` | `test_cpp_filesystem.cpp` | **24** | `std::format` 按需链接 | `test_format.cpp` |
| **11** | `std::cout` 流输出 | `test_cpp_iostream.cpp` | **25** | Semaphore / Latch / Barrier | `test_sync.cpp` |
| **12** | `std::fstream` 文件流 | `test_cpp_fstream.cpp` | **26** | `std::stacktrace` | `test_stacktrace.cpp` |
| **13** | `std::cin` 标准输入 | `test_cpp_cin.cpp` | **27** | 命名 `std::locale` | `test_locale_named.cpp` |
| **14** | `std::regex` 正则 | `test_cpp_regex.cpp` | | | |

</details>

<details>
<summary><b>关于 SCLoader / CSLoader 开源状态说明</b></summary>

* [`CSLoader/`](CSLoader/) 目录公开了全部底层核心代码（`CallShellcode.asm`、SEH 异常捕获、降权自重启与双 CRT 管道接管）。
* 前端界面基于私有商业组件 **CUI**（Direct2D / DirectWrite）构建，暂不开源；每个 Release 均提供开箱即用的 `Tools/SCLoader.exe` 与完全开源的 `Tools/scloader_cli.exe`。

</details>

---

## 💬 QQ 交流群

欢迎加入交流群讨论编译原理、Bug 反馈与实战用例：

* **群名称**：MemLLVM 扯皮交流
* **群号**：`1139087953`
* **一键加群（点击自动拉起 QQ）**：[**点击加入 QQ 群 `1139087953`**](https://qm.qq.com/q/ZD8D1hh9G8)

<div align="left">
  <a href="https://qm.qq.com/q/ZD8D1hh9G8">
    <img src="qrcode_1796473607137.jpg" width="240" alt="MemLLVM QQ交流群 1139087953 二维码" />
  </a>
</div>

---

## 💖 鸣谢与许可证

致谢 **[VC-LTL](https://github.com/Chuyu-Team/VC-LTL5)**、**[LLVM / Clang](https://llvm.org)**、**[Dear ImGui](https://github.com/ocornut/imgui)**、**[Box2D](https://github.com/erincatto/box2d)**、**id Software (DOOM)** 与 **SQLite**。  
本项目基于 [MIT License](LICENSE) 开源。

<details>
<summary><b>Star 历史趋势</b></summary>

[![Star History Chart](https://api.star-history.com/svg?repos=Laster-dev/MemLLVM&type=Date)](https://star-history.com/#Laster-dev/MemLLVM&Date)

</details>
