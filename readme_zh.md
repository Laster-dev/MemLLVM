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

**MemLLVM** 是一个基于 **LLVM New Pass Manager** 架构的编译器扩展插件与自举运行时（`ltl.lib`），专为 Windows `clang-cl` 工具链打造。它不在宿主中套壳或模拟操作系统，而是在 **LLVM IR 编译阶段** 彻底剥离对 PE 加载器（IAT、`.reloc`、OS TLS 槽位、节区对齐）的依赖，直接输出**单段连续、自重定位的纯扁平机器码镜像（`.bin`）**：

```cpp
typedef void (*ShellcodeEntry)();
((ShellcodeEntry)pMemory)(); // 瞬间自举重定位、初始化 C++20 运行时与全局构造，进入 main()
```

---

## 🏗️ 编译管线架构

```mermaid
flowchart TD
    Src["现代 C / C++20 源码"] --> Front["Clang-cl 前端与 LLVM IR 优化引擎"]
    Front --> Passes

    subgraph Passes["MemLLVM 8 阶段 IR Pass 插件"]
        direction TB
        P1["1. AutoMemoryPass — 合成无依赖堆分配器"] --> P2["2. StlStubPass — 消除 TLS 与异常崩溃陷阱"]
        P2 --> P3["3. GlobalLifecyclePass — 织入全局构造与析构链"]
        P3 --> P4["4. GlobalSectionPass — 合并代码与只读节区"]
        P4 --> P5["5. GlobalPointerPass — 动态虚表与全局指针重定位"]
        P5 --> P6["6. AutoLoadLibraryPass — 自动探测并注入子系统 DLL"]
        P6 --> P7["7. StackStringPass — 复合栈缓冲池 JIT 解密与物理抹零"]
        P7 --> P8["8. ApiResolvePass — 抹除 IAT 与会话多态 PEB 动态解析"]
    end

    Passes --> Link["COFF 目标文件 + LTL 独立运行时 (ltl.lib / /MT)"]
    Link --> Pack["原生扁平打包器 (memllvm_pack.exe) + 自重定位引导桩 + .rsrc 叶子加密"]
    Pack --> Out(["纯内存自重定位扁平二进制镜像 (.bin)"])
```

---

## 🚀 快速上手

<details open>
<summary><b>路线 A：命令行极速上手（推荐）</b></summary>

```bat
:: 1. 编译源码为 COFF 目标文件（挂载 MemLLVM IR Pass 插件；需传 /MT 以匹配 ltl.lib）
clang-cl /c /O2 /MT /GS- /GR- /clang:-fpass-plugin="%MEMLLVM_DIR%\bin\MemLLVM.dll" ^
  /clang:-fno-jump-tables /clang:-fno-builtin ^
  /I"%MEMLLVM_DIR%\include" /I"%MEMLLVM_DIR%\ltl\include" ^
  main.cpp /Fo:main.obj

:: 2. 平坦段链接（脱离所有默认 CRT 库，链接 /MT 构建的 ltl 独立运行时）
lld-link /NODEFAULTLIB /ENTRY:main /OPT:REF /OPT:ICF /ALIGN:512 /MERGE:.rdata=.text ^
  /LIBPATH:"%MEMLLVM_DIR%\lib" /LIBPATH:"%MEMLLVM_DIR%\ltl" ^
  main.obj ltl.lib kernel32.lib user32.lib /OUT:main.exe

:: 3. 提取自重定位纯内存扁平二进制镜像 (.bin) —— 原生工具，无需 Python
"%MEMLLVM_DIR%\Tools\memllvm_pack.exe" main.exe main.bin

:: 4. 使用自带加载器运行验证
"%MEMLLVM_DIR%\Tools\scloader_cli.exe" main.bin
```

</details>

<details>
<summary><b>路线 B：Visual Studio 一键项目模板与环境配置（推荐 IDE 方式）</b></summary>

1. 从 [GitHub Releases](https://github.com/Laster-dev/MemLLVM/releases) 下载并解压 `MemLLVM-SDK-windows-x64.zip`（如 `C:\MemLLVM`）。
2. 在 Visual Studio Installer 中勾选 **适用于 Windows 的 C++ Clang 编译器** 与 **LLVM 工具集 MSBuild 支持**。
3. 双击运行 `setup_env.bat`：自动配置 `MEMLLVM_DIR`、将 `LLVMInstallDir` 绑定至内置对齐的 `toolchain/`、挂载 `PATH`，并**自动安装 Visual Studio 项目模板**（也可单独运行 `vs\install_vs_templates.bat`）。
4. 打开 Visual Studio -> **创建新项目** -> 搜索 **MemLLVM**，即可直接创建：
   * **MemLLVM Flat Binary (Console C++20)**（控制台模板）
   * **MemLLVM Flat Binary (Win32 GUI)**（桌面窗口模板）
5. 新建后直接编译或按 **F5 / Ctrl+F5** 即可生成并运行 `.bin`！模板已通过 [`vs/MemLLVM.props`](vs/MemLLVM.props) 与 [`vs/MemLLVM.targets`](vs/MemLLVM.targets) 自动托管对齐工具链、`/MT`、`ltl.lib`、`MemLLVM.dll` 插件、`memllvm_pack.exe` 打包与调试启动器。

<details>
<summary>手动配置现有 `.vcxproj` 属性清单（备选）</summary>

* **常规 -> 平台工具集**：`LLVM (clang-cl)`
* **C/C++ -> 附加包含目录**：`$(MEMLLVM_DIR)\include;$(MEMLLVM_DIR)\ltl\include;%(AdditionalIncludeDirectories)`
* **C/C++ -> 代码生成**：运行库 **多线程 (`/MT`)**，C++ 异常 `是 (/EHsc)`，安全检查 `禁用 (/GS-)`
* **C/C++ -> 命令行 -> 其他选项**：`/clang:-fpass-plugin="$(MEMLLVM_DIR)\bin\MemLLVM.dll" /clang:-fno-jump-tables /clang:-fno-builtin`
* **链接器 -> 附加库目录**：`$(MEMLLVM_DIR)\lib;$(MEMLLVM_DIR)\ltl;%(AdditionalLibraryDirectories)`
* **链接器 -> 输入**：忽略所有默认库 `是 (/NODEFAULTLIB)`，附加依赖项 `ltl.lib;kernel32.lib;user32.lib;`
* **链接器 -> 高级 -> 入口点**：`main`
* **生成后事件**：`"$(MEMLLVM_DIR)\Tools\memllvm_pack.exe" "$(TargetPath)" "$(TargetDir)$(TargetName).bin"`

</details>

</details>

<details>
<summary><b>编译期高级环境变量参数（可选）</b></summary>

| 环境变量 | 可选值 | 默认值 | 说明 |
| :--- | :---: | :---: | :--- |
| `MEMLLVM_STRING_ENCRYPT` | `1` / `2` / `0` | `1` | `1`：复合栈缓冲池 JIT 解密并抹零（体积约 +5.2%）；`2`：强制加密含 `<= 2` 字节在内的全部常量；`0`：关闭 `StackStringPass`。 |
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
| **会话多态 API 动态哈希** | 按编译会话派生 4 参数动态哈希（`Seed`、`ROT`、`MUL`、`XOR`），`ltl.lib` 通过 `MemLLVM_GetApiAddressByName` 与工程种子解耦。 |
| **字符串复合栈池加密** | `StackStringPass` 将函数常量打包为 `@func.str_pool` 密文并抹除原明文全局变量；入口处 `__memllvm_jit_decrypt`，退出前 `__memllvm_jit_wipe` 物理抹零。 |
| **原生 `.rsrc` 资源与叶子加密** | 保留 3 级资源目录树同时对叶子独立随机 Key 加密；`crt_resources.cpp` 按需解密并创建 GDI/内核句柄后立即 `SecureZeroMemory`。 |
| **无名序数（`[NONAME]`）导出** | 内置 Windows 10/11 SDK 80 个系统 DLL 共 2,729 项序数二分索引，支持带环路检测的多级转导链（`DLL.#ord` / `DLL.func`）。 |
| **C++ 异常与栈展开** | 保留 `.pdata` 并通过 `RtlAddFunctionTable` 动态注册，完整支持 `try`/`catch`/`throw`/rethrow 与 RAII 逆序析构。 |
| **并发与并行算法** | `std::thread`、`std::jthread`、`std::mutex`、`std::condition_variable`、`std::shared_mutex`、`std::async`/`future`、`<semaphore>`、`<latch>`、`<barrier>`、`std::atomic::wait`、`std::execution::par`。 |
| **格式化、诊断与本地化** | `std::format` 按需自动链接 `ltl_format.lib`（Ryu 表）、C++23 `std::print`/`println`、`<stacktrace>`、`<source_location>`、`<chrono>` 时区、`std::random_device`、命名 `std::locale`。 |
| **双 CRT 管道与图形生态** | 穿透 PEB 抹除 `WindowFlags` `0x400`/`0x200` 并同时接管 `msvcrt.dll`/`ucrtbase.dll` fd 表；支持 Win32 GUI、GDI、DirectX 11 / DXGI、`winmm`、`std::fstream`、`std::filesystem`。 |

</details>

<details>
<summary><b>2. 无加载器环境下的 4 大架构边界与规范</b></summary>

1. **模块身份与路径割裂**：裸内存载荷没有独立 `HMODULE`，`GetModuleHandle(NULL)` / `GetModuleFileName(NULL)` 返回的是**宿主进程**路径，相对路径依赖宿主 CWD；资产路径应显式传参或内联打包。
2. **单入口纯 x64 模型**：产物为单入口 Windows x64 执行体（无 DLL 导出表 EAT，不支持 x86 / ARM64）。
3. **宿主生命周期耦合**：调用 `exit()` / `abort()` 会触发 `ExitProcess` 连带杀掉宿主进程；嵌入场景请通过 `main()` 正常 `return` 或调用 `ExitThread`。
4. **系统防护机制**：扁平镜像需要可执行内存页（且当前同块包含可写 `.data`/`.bss`）；若宿主开启严格 CFG（`0xC0000409`）需注册 `SetProcessValidCallTargets`，开启 ACG 则禁止动态分配可执行页。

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
| **[官方 SQLite3 CLI](examples/sqlite/)** | C / SQLite 3.45 | **219 KB** | 交互式 SQL REPL、内存建表查询、管道与控制台 I/O |
| **[经典 DOOM 引擎](examples/doom/)** | 纯 C（83 文件） | **644 KB** | 软件 3D 光栅化、键盘控制、多声道音频混音、`doom1.wad` 读取 |
| **[Dear ImGui](examples/imgui/)** | C++17 | **909 KB** | DirectX 11 / DXGI 硬件加速渲染、多窗口停靠 |
| **[Box2D 3.0](examples/box2d/)** | 纯 C（45 文件） | **569 KB** | 2D 刚体物理引擎与 Win32 GDI 矢量渲染 |
| **[CHIP-8 虚拟机](examples/chip8/)** | C++20 | **49 KB** | 35 条指令仿真器、定时器、蜂鸣音效 |
| **[Mimikatz 2.2.0](examples/mimikatz/)** | 复杂 C（114 TUs） | **1.20 MB** | 跨 TU Tentative Definitions 合并、序数导入、双 CRT 管道 |
| **[Mock CLI 诊断桩](examples/mock_cli/)** | 精炼 C | **5.6 KB** | 全双工管道与参数透传诊断 |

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
