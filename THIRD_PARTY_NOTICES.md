# 第三方组件与资产清单

**历史基准**为 Git 提交 `3d5c9fd2150cbfda4f9ec583989f5b0b883da453`（`3d5c9fd`）。下表的路径、行号、数量与 [TSV 清单](docs/artifact-inventory.tsv) 均对应这个快照。

**当前工作树**已移除 `examples/mimikatz/` 下的 367 个文件和 `release_artifacts/mimikatz_mllvm.bin`，并从 CI 和发布工作流移除相关任务。历史清单仍保留其中 11 个库文件和 1 个成品的记录，供追溯来源。此次移除不改写 Git 历史，也不涉及已经发布的旧版本。

**许可与再分发权仍需核验。** 下表记录仓库中能直接找到的声明，适用范围以相应文件为限。没有逐一核对上游版本、修改记录、权利人授权或二进制组成。清单不授予权利，也不能替代原始许可正文和归属声明。

## 需优先确认的事项

1. `readme.md` 和 `readme_zh.md` 第 14、244 行标注 MIT，并指向根目录 `LICENSE`。该快照缺少这个文件。维护者需确认自有代码的权属和许可，再同步两份说明。不能据此将 MIT 套用于整棵源码树。
2. 对来源或授权未核实的工具包、游戏数据、ROM 和媒体文件，建议先排除在再分发范围外，逐项确认后再决定是否保留。
3. 对保留的资产，登记来源、版本或上游提交、本地修改、适用许可、需随附的声明及核验依据。当前只有文件内标识的条目，仍需检查交付时是否带齐相应材料。

## 组件和内容的本地证据

| 组件或路径 | 快照内的证据 | 仍需核验 |
| --- | --- | --- |
| `examples/box2d/` | 82 个文件含 MIT 的 SPDX 标识，例如 `include/box2d/box2d.h` 第 2 行。另有 `src/verstable.h` 第 1、412 行标明 v2.2.1 和 MIT。 | Box2D 上游版本、修改范围、未标识文件及随附声明。 |
| `examples/imgui/` | `imgui.h` 第 1 行标注 v1.93.1 WIP，`LICENSE.txt` 列出 MIT 条款。 | 核实来源提交和本地修改。目录内的依赖和字体另列如下。 |
| `examples/imgui/imstb_*.h` | `imstb_rectpack.h` 第 589 行、`imstb_textedit.h` 第 1489 行、`imstb_truetype.h` 第 5047 行起分别列出 MIT 与 Public Domain（Unlicense）两种选项。 | 核实所选条款和修改记录，保留原文件声明。 |
| `examples/imgui/examples/libs/` | GLFW 的条款见 `glfw/COPYING.txt`。uSynergy 的条款见 `usynergy/uSynergy.c` 和 `usynergy/uSynergy.h` 文件头，均涉及来源、修改标识和声明保留。 | 分别核对版本和改动。目录内 `emscripten/` 的样例文件许可待核实。 |
| `examples/doom/src/` | `doomdef.h` 第 2–13 行声明 GPL-2.0-or-later。 | 逐项核实移植代码、其余源文件与分发材料。仅凭该声明无法确认下列游戏数据的授权。 |
| `examples/doom/doom1.wad` 与 `release_artifacts/doom1.wad` | 两个路径指向相同的 Git blob `1a58f66277d6bc869dfeb701591bd39f25eaacd0`，每个路径的文件大小为 4,196,020 字节。 | 数据版本、来源及独立分发许可。 |
| `examples/winmine/` | `main.c` 第 4–17 行、`rsrc.rc` 第 4–18 行声明 LGPL-2.1-or-later。 | 单独核实 `rc/` 内 5 个 WAV、3 个 BMP 和 1 个 ICO 的来源与权利。 |
| `examples/chip8/` | 存在核心代码和 `chip8_roms.h`。 | 分别确认核心代码来源、各 ROM 的作者授权与可分发范围。 |
| SQLite 的两份副本 | `examples/sqlite/sqlite3.c` 第 3、32 行标注 3.45.2 和版权放弃声明。另一份 `examples/mimikatz/modules/sqlite3.c` 第 3、35 行标注 3.53.0 和版权放弃声明。 | 分别确认两份源码的来源、补丁和附带文件。 |
| `examples/mimikatz/` | `README.md` 第 126–127 行写明 CC BY 4.0。该目录另有 11 个已跟踪的 `.lib` 文件。 | 此说明不足以确认各依赖、库文件和成品的许可及来源。 |
| `examples/mock_cli/` | 此目录含样例源码与脚本，未辨明独立许可。 | 确认是自有代码还是外部引入，并记录许可依据。 |
| `ltl/src/format_tables.cpp` | 第 12 行的 SPDX 表达式为 `Apache-2.0 WITH LLVM-exception AND BSL-1.0`，第 18 行起含 Boost Software License 1.0 正文。 | 核实具体来源、修改和相关声明是否完整。不推定适用于整个 `ltl/`。 |

### 随附字体

下表依据 `examples/imgui/docs/FONTS.md` 第 576–613 行，文件均位于 `examples/imgui/misc/fonts/`。仍需核对各字体的实际版本、许可文件和归属说明。

| 字体文件 | 项目内文档标注 |
| --- | --- |
| `ProggyClean.ttf`、`ProggyTiny.ttf` | MIT |
| `Roboto-Medium.ttf`、`DroidSans.ttf` | Apache-2.0 |
| `Cousine-Regular.ttf`、`Karla-Regular.ttf` | SIL Open Font License 1.1 |

## 基准快照中的工具和预编译文件

[逐文件清单](docs/artifact-inventory.tsv) 仅收录以下六类扩展名。统计单位是快照内的文件路径，合计为未压缩内容的字节数，不能用来推算克隆体积。文件归属、许可和再分发权均需与来源记录逐项比对。盘点未执行文件，也未解包归档。

| 扩展名 | 路径数 | 字节数 | 核验范围 |
| --- | ---: | ---: | --- |
| `.exe` | 4 | 43,405,312 | `Tools/` 中各程序的来源版本与随附依赖。 |
| `.dll` | 1 | 9,270,784 | `release_artifacts/MemLLVM.dll` 的来源和第三方组成。 |
| `.lib` | 13 | 583,846 | `ltl/` 下 2 个库和 `examples/mimikatz/` 下 11 个库的来源与许可。 |
| `.bin` | 8 | 5,275,787 | `release_artifacts/` 中各样例成品所含的代码与内容。 |
| `.pcm` | 3 | 73,815,252 | `ltl/modules/` 和 `tests/` 的预编译模块。两份 `std.pcm` 大小相同，Git blob ID 不同。 |
| `.zip` | 1 | 85,442,125 | `release_artifacts/clang-plugin-toolchain.zip` 内部组成、版本和许可均未核实。 |
| 合计 | 30 | 217,793,106 | 六类文件共占该快照按路径累计字节数的 81.91%。 |

### 复核方法

在仓库根目录运行 `node checks/artifacts.mjs`，可分别查看历史清单、当前 Git 索引及工作树中仍存在的索引文件。工具核对索引中的对象与大小，并读取本地文件的原始字节计算 Git 对象 ID。内容有变化时会列出相应路径并以非零状态退出。尚未暂存的删除只减少工作树统计，已移除的条目保留在历史清单中。未跟踪和已忽略的本地副本不计入统计。

两份位于 `tests/` 的预编译模块缓存已移出源码树，仍被引用的 `ltl/modules/std.pcm` 暂时保留，详见[架构评审](docs/architecture.md)。另可用 `node --test checks/repository.test.mjs` 检查工作树的示例和产物目录、文档链接以及工作流和本地发布脚本的名称引用。这些检查不会解包或执行项目二进制文件。

运行只读命令 `git ls-tree -r --long 3d5c9fd2150cbfda4f9ec583989f5b0b883da453`，按上表的扩展名筛选 blob 条目。按输出顺序核对 TSV 中的三列。

| 列名 | 含义 |
| --- | --- |
| `path` | 相对仓库根目录的路径，使用正斜杠。 |
| `size_bytes` | Git 记录的 blob 内容字节数。 |
| `git_blob_sha1` | Git 的 40 位十六进制 blob 对象 ID，包含 Git 对象头的影响。它不同于直接对文件内容计算的 SHA-1，也不能证明作者身份或授权。 |

字体、游戏数据、图像、音频、数据索引和嵌入源码的内容不在 TSV 统计范围内。更新基准时，请同时记录新提交、复查上面的证据和待核验项，并重新统计各类文件。
