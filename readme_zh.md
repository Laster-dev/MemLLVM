# MemLLVM

[English](readme.md) · [架构评审与维护边界](docs/architecture.md) · [兼容性与测试证据](COMPATIBILITY.md) · [第三方组件与资产](THIRD_PARTY_NOTICES.md)

MemLLVM 是面向 Windows x64 的 LLVM 编译器工具链研究项目，研究跨翻译单元优化、位置无关扁平二进制和独立式 C/C++ 运行时。1.x 以单个翻译单元为范围使用插件，2.0 采用集成 ThinLTO 的编译驱动。两种设计的主要区别在于编译器能否利用其他翻译单元的信息。

> 仓库及其历史版本含有内存执行组件和高风险示例。请勿在日常开发环境中运行未经审查的程序或旧发布物。下面的离线检查使用文本夹具，不执行项目二进制。

## 项目结构与边界

| 目录 | 职责 |
| --- | --- |
| `MemLLVM/` | LLVM 编译变换和分析。 |
| `ltl/` | 独立式运行时，涉及对象生命周期、异常、并发和标准库依赖。 |
| `vs/` | Visual Studio 工程配置和模板。 |
| `examples/`、`tests/` | 示例工程、回归计划和隔离测试。示例覆盖图形、物理模拟、数据库等场景。 |
| `checks/`、`docs/` | 架构约束、配置检查、历史清单和当前二进制核验。 |

MemLLVM 工具链的目标平台为 Windows x64。公共 CMake 预设仅保留 `x64-debug` 和 `x64-release`。历史文档描述了 LLVM 22 环境，并列出了入口参数、模块路径和进程生命周期方面的限制。当前没有足够的逐项运行结果来确认完整的 C++ 标准兼容性。

## 生成 32 位 Windows 应用

用新版控制台或 GUI 模板创建项目后，在 Visual Studio 的“配置管理器”中将**项目平台**设为 `Win32`（解决方案平台通常显示为 `x86`），再选择 `Debug` 或 `Release`。也可在开发人员命令提示符中运行 `msbuild MyApp.vcxproj /p:Platform=Win32 /p:Configuration=Release`，将文件名换成你的项目文件名。

`Win32` 使用 Visual Studio 默认的 MSVC 工具集和 Windows SDK 生成标准 x86 `.exe`，需要安装 C++ 桌面开发组件。此配置不加载 MemLLVM 的构建规则，也不生成 `.bin`。更新模板不会修改已创建的项目或覆盖已安装的同名模板。

## 安装、卸载和更新的影响

| 入口 | 操作范围 |
| --- | --- |
| `setup_env.bat` | 仅在 `MEMLLVM_DIR` 未设置时登记用户级目录，归属记录保存在 `HKCU\Software\MemLLVM` 的 `DirectoryOwnerV1`。已有值即使指向同一目录也不会被接管。 |
| `uninstall.bat` | 仅撤销当前目录登记且值未变的设置。保留旧安装、手工修改、其他 SDK、缓存和模板。 |
| `vs/install_vs_templates.bat` | 模板由独立入口管理。保留同名文件，卸载只移除位置和内容都与归属记录匹配的模板。 |
| `update.bat` | 只接受独立解压的 SDK。拒绝 Git 工作树及其子目录。默认需明确确认，`-Force` 仅跳过确认。 |

上述操作均不改写用户的 `PATH` 或 `LLVMInstallDir`。所有入口支持 `-Help` 和 `-WhatIf`。模板预览会列出计划写入或移除的文件，更新预览仅检查本地目录，不联网。目录登记值或归属记录的类型若与原有字符串类型不符，脚本会停止并保留现状。

更新先校验 SHA-256，再检查解压路径和目录结构。替换前，原文件会移到 SDK 同级的 `MemLLVM-backup-<编号>` 目录，`plan.json` 记录相对路径及原先是否存在。包中未列出的文件原地保留。更新失败时脚本按相反顺序恢复，成功后也保留备份，便于找回本地修改。断电或回滚不完整时，请保留备份，按清单对照原路径恢复仍有备份的文件，逐项核对新增文件。校验值只能说明文件与清单相符。

## 验证范围

在源码仓库根目录使用 Git、Node.js 22 和 Windows PowerShell 5.1 或 PowerShell 7 运行以下检查。无需下载依赖。

```powershell
git diff --check
node checks/artifacts.mjs
node --test "checks/*.test.mjs"
./tests/safety/Run.ps1
```

默认使用当前 PowerShell 版本。已安装两个版本时，运行 `./tests/safety/Run.ps1 -Both` 可复现 CI 的双版本检查。每组测试在独立进程中运行。

`repository-checks` 验证架构约束、文档、索引和本地二进制、测试报告口径及隔离脚本行为。拉取请求还会比较提交时间。示例构建和旧回归任务仅在向 `main` 或 `master` 推送时运行。时间顺序不能证明二进制来源，发布成功也不能代替回归报告。

旧 C/C++ 脚本有 27 个编号，其中 26 个安排了运行检查，第 13 项只构建并跳过交互执行。第 18、19 项各有两次运行。详见[测试证据](COMPATIBILITY.md)。

## 致谢与许可

感谢 LLVM/Clang、VC-LTL、Dear ImGui、Box2D、DOOM、SQLite 和其他项目的贡献者。旧文档曾标注 MIT，基准快照缺少根目录许可文件。自有代码的许可范围和第三方资产的再分发条件仍需核实，详见[第三方声明](THIRD_PARTY_NOTICES.md)。
