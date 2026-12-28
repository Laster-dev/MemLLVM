# 兼容性与测试证据

[中文首页](readme_zh.md) · [English overview](readme.md) · [架构评审](docs/architecture.md) · [第三方声明](THIRD_PARTY_NOTICES.md)

本页依据提交 `3d5c9fd` 的中英文 README 整理。表中行号均指该提交中的旧文档。本次检查没有编译或运行 C/C++ 项目，也没有独立复核历史发布物。仓库及历史记录包含可能造成危害的内容，请勿执行。

## 历史说法与证据范围

| 主题 | 旧文档位置 | 可确认的内容 | 证据限制 |
| --- | --- | --- | --- |
| 版本沿革 | 第 24、33、51 行 | 文档介绍 2.0 编译驱动，并提及 1.x 插件。 | 两种设计曾被记载，无法据此确认它们现在仍可用或行为一致。 |
| 平台与工具链 | 第 10–12、147 行 | 文档标注 Windows x64 和 LLVM 22，并排除 x86 与 ARM64。 | 这些是当时描述的目标范围，未经本次运行验证。 |
| 语言与运行时 | 第 12、126–152 行 | 文档列出 C17、C++20、C++23 及部分语言和库特性，也写明入口参数等限制。 | 特性清单不能证明完整的语言标准兼容性。 |
| 回归测试 | 第 13、192–211 行 | 旧徽章固定显示 27/27 和 100%，表格列出 27 项。 | 测试段落没有把数字关联到可核对的提交、时间和逐项结果报告。不能把它当作当前通过率或覆盖率。 |
| 示例与耗时 | 第 174–187 行 | 旧文档列出 8 个示例，其中 7 个被计入约 14 秒的耗时描述。 | 缺少完整的机器配置、缓存状态和重复测量记录，不宜作为性能基准。 |
| 可审阅范围 | 第 216–219、241–244 行 | 旧文档提及闭源界面依赖，同时标注 MIT。 | 可见源码不足以核实历史二进制文件的完整组成或全部材料的许可范围。 |

## 当前测试计划与实际证据

| 检查对象 | 静态可确认的范围 | 当前结论 |
| --- | --- | --- |
| `tests/run_cpp_tests.bat` | 27 个编号，26 个安排运行，其中第 18、19 项各运行两次。第 18 项包括一次独立进程调用。按脚本完整走完计算，共 28 次计划运行。 | 仅核对调用与报告行，未执行 C/C++ 用例。 |
| 交互输入（第 13 项） | 脚本安排构建并明确跳过交互运行。 | 未验证交互行为。 |
| `checks/*.test.mjs` | 核对公共预设、LLVM 主版本引用、显式头文件依赖、测试计划与退出码报告、文档、索引和本地资产、已移除内容及工作流声明。 | 不执行预处理器，也不验证实际编译器版本或库间兼容性。 |
| `tests/safety/` | 以模拟设置和临时文本文件检查登记值类型、撤销、模板归属与预览、更新目录结构、更新中断及备份恢复。 | 不覆盖真实注册表写入、网络下载、IDE 或发布物。 |
| CI 与发布 | 拉取请求运行离线检查和时间比较。向 `main` 或 `master` 推送时另有示例与旧回归任务。发布任务检查文件是否存在并记录 SDK 校验值。 | 需另查相同提交的具体运行记录。不能从发布状态推导测试结果。 |

测试计划中的次数不等于执行次数。旧脚本中的状态是进程退出码，每项需要单独的预期结果才能判断是否通过。发布兼容性结论时，应一并提供提交号、操作系统、工具链版本、输入、预期结果、实测结果和跳过原因。

## English summary

Historical references above use commit `3d5c9fd`. The legacy script schedules 28 executions across 26 of 27 numbered cases. Case 13 skips interactive execution. Cases 18 and 19 each have two runs. The script reports process exit codes. Establishing pass or fail requires comparing each observed result with its expectation. The isolated tests cover repository policy and Windows script behavior on synthetic data. No C/C++ runtime, IDE, download or published SDK was validated in this review.
