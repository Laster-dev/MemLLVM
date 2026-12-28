# MemLLVM 架构评审与维护边界

[中文首页](../readme_zh.md) · [English overview](../readme.md) · [兼容性证据](../COMPATIBILITY.md) · [资产来源](../THIRD_PARTY_NOTICES.md)

## 结论

建议保留 Windows x64 上的编译器研究和独立式运行时研究，分别验收。当前最大的工程问题是把源码、预编译文件和运行结果混作同一份交付证据。根 CMake 工程只登记两个子目录，运行时有自己的构建入口，发布过程还会读取仓库里的预编译文件。因此，某个目标能配置、某次打包成功或某个文件提交得较晚，都无法证明整套 SDK 来自同一份源码。

优先保证三件事。读者能区分哪些行为已验证，维护者能判断改动影响了哪个模块，用户能够安全地预览或撤销对本机的修改。暂缓扩展平台和扩大语言兼容性承诺。

## 各模块应承担什么责任

| 模块 | 现状与维护边界 | 可以独立检查的内容 |
| --- | --- | --- |
| 根 CMake 工程与预设 | 根工程登记 `MemLLVM/` 和 `Tools/memllvm-ld/`。公共 Windows x64 预设集中声明架构、编译器和 IDE 配置，Debug 与 Release 各自选择构建类型。 | 预设可枚举且只有两项。预设选择本身不验证本机工具链或实际编译产物的架构。 |
| `MemLLVM/`、`Tools/` | 编译器分析和命令行工具分属不同目录。两者都不应把示例、测试夹具或 IDE 私有文件当作源码依赖。 | 只检查显式的跨目录头文件引用。宏、传递依赖、链接依赖和二进制组成仍需单独核验。 |
| `ltl/` | 独立式运行时拥有自己的头文件和实现。对象生命周期、异常、文件与流、并发等行为需要分别界定支持范围。 | 逐项记录输入、期望行为、实际结果和跳过原因。源码存在或能编译不足以确认标准库兼容性。 |
| `setup_env.ps1`、`vs/install_vs_templates.ps1` | 前者只管理目录登记，后者只管理有归属记录的模板。环境查询、决策、写入分别有独立入口。 | 使用内存注册表替身和临时文档目录，检查冲突、只读状态、内容改动、预览和卸载。 |
| `update.ps1` | `Get-SdkLayout` 定义根目录的必需项、可选项和类型。`Invoke-SdkUpdate` 先检查本地目录和预览，再决定是否进入联网操作。 | 以文本文件模拟覆盖与中断，确认包中缺失的本地文件得到保留。联网部分不在隔离测试范围内。 |
| `checks/`、`tests/safety/` | 离线检查使用 Git、Node.js 和 PowerShell。历史 C/C++ 计划与这些检查分别报告。 | 拉取请求保留仓库检查、隔离测试和提交时间比较。示例与旧回归任务仅在主分支推送时运行。发布工作流单独触发。 |

## 哪些做法值得改

### 按行为决定运行时的维护范围

本轮按 `ltl/src/*.cpp` 的物理行统计，共 21 个文件、11,815 行。仅 `format_tables.cpp` 就有 4,880 行，约占 41%。该文件带有独立的第三方声明。应单独记录其来源、许可和本地修改，避免用总行数估计自行实现标准库的成本。

真正需要优先审查的是行为复杂且缺少独立预期结果的模块。例如 `crt_stdio.cpp` 有 2,250 行，`crt_resources.cpp` 有 1,077 行。先为正常输入、空输入、失败返回和资源释放定义可复核的预期，再决定保留、收窄或淘汰哪些接口。仅凭函数同名或实现体积就合并不同模块，容易丢失错误语义和所有权约定。

### 让依赖声明和实际验证分开

根 CMake 工程查找 LLVM 配置，其他工程文件中还有显式的 LLVM 主版本路径。离线检查比较这些路径与中英文首页的主版本，能发现配置漂移。实际使用的编译器版本、标准库版本、预编译库来源与 ABI 兼容性仍然未知。历史工具链压缩包应保留来源待核验标记。

当前对二进制的时间比较只适合作为提醒。后续每个可分发文件都应有对应的源码提交、依赖版本、来源记录、构建记录与校验值。缺少关键记录的文件应单独标出。当前发布流程没有把这些证据作为统一的发布条件。

### 区分本地缓存、受依赖的文件与历史记录

| 项目 | 处理和理由 |
| --- | --- |
| `tests/std.pcm`、`tests/my_module.pcm` | 仓库脚本中未找到对这两个位置的直接引用。从源码树移出合计 36,925,440 字节的缓存，保留模块源文件。 |
| `ltl/modules/std.pcm` | 旧回归计划仍引用这个位置。虽然它与测试目录下的同名文件等长，但两个 Git 对象不同。暂时保留，不能互相替换。 |
| 根目录 `imgui.ini` | 窗口布局属于个人偏好，移出源码树并按根路径忽略。 |
| 两份 `doom1.wad` | 两个路径对应同一 Git 对象，当前工作流仍分别引用。调整前要先厘清用途和再分发许可。 |

在源码仓库运行 `node checks/artifacts.mjs`，可看到[历史清单](artifact-inventory.tsv)、Git 索引及本地仍存在的索引文件各自的路径数和字节数。未暂存删除会导致后两者不同。统计仅覆盖清单列出的六类扩展名，按路径累加，不计算整个磁盘、Git 历史或网络传输量。文件内容相符也无法证明来源可信。

## 下一阶段验收顺序

1. 将旧回归计划的每项预期结果与实际观测分开保存。缺少预期、未运行、仅构建、跳过、失败和通过必须能区分。没有实际记录的项目保留为未验证。
2. 为运行时建立按行为划分的支持表。先审查基础输入输出和资源生命周期，确认每个承诺都对应独立证据，再讨论扩大支持范围。
3. 按提交关联依赖、许可、文件清单和验证记录。优先处理来源不明的预编译文件与重复分发的数据，保留可追溯的历史基准。

## English summary

The root CMake project, the freestanding runtime and the packaged SDK have different dependency boundaries. Public presets target Windows x64. Offline checks cover explicit source includes, version references, Git objects, local copies and user-file ownership. The legacy jobs that use project binaries run on pushes to the main branches. No runtime conformance, provenance or redistribution rights follow from those checks. The next priority is to record expected and observed behavior separately for each supported feature.
