<p align="center">
  <img src="docs/assets/banner.jpg" alt="Guitar Pro 8 MCP Banner" width="100%" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/MCP_Server-v0.24.3-38BDF8?style=flat-square" alt="MCP Server v0.24.3" />
  <img src="https://img.shields.io/badge/Handler_DLL-m25--0.19.3-F59E0B?style=flat-square" alt="DLL m25-0.19.3" />
  <img src="https://img.shields.io/badge/Guitar_Pro-8.1.5.31_(x64)-10B981?style=flat-square" alt="Guitar Pro 8.1.5.31 x64" />
  <img src="https://img.shields.io/badge/Protocol-MCP_Streamable_HTTP-6366F1?style=flat-square" alt="MCP Streamable HTTP" />
  <img src="https://img.shields.io/badge/Tools-39-0EA5E9?style=flat-square" alt="39 MCP Tools" />
  <img src="https://img.shields.io/badge/Capabilities-70_Implemented_/_0_Planned-22C55E?style=flat-square" alt="70 Capabilities" />
</p>

# Guitar Pro 8 MCP

**让任意支持 MCP（Model Context Protocol）的 AI Agent 直接读写 Guitar Pro 8 乐谱、施加全套演奏技巧、调整 RSE 音色与效果器，并无弹窗导出 WAV 音频。**

> **English Quick Links**: Native Guitar Pro 8 MCP server (`v0.24.3` / `m25-0.19.3`) — direct in-process `GPCore`/`GPRSE` control, 39 MCP tools, 70 score/style/RSE operations, single-window multi-tab workflow, headless WAV export, ~3.3k-token tool menu & millisecond response — [English Companion Skill](skills/gp8-transcription/SKILL.en.md) · [English Workflow Showcase](docs/WORKFLOW_SHOWCASE.en.md) · [Architecture & Roadmap](docs/ARCHITECTURE.md)

本项目通过进程内 C++17 原生处理器（`Gp8HandM25.dll`）直接接入 Guitar Pro 8 的 `GPCore` 与 `GPRSE` 内部引擎，经由 Windows Named Pipe 桥接到标准 **MCP Streamable HTTP** 服务端。无需界面点击、不抢占键鼠焦点，所有写谱操作均写入 GP8 原生 Undo 栈，并默认在独立工作副本中隔离执行，零风险保护原稿。

> **通用客户端兼容**：遵循标准 MCP JSON-RPC 2.0 over Streamable HTTP（支持协议版本 `2025-06-18` / `2025-03-26` / `2024-11-05`），不绑定特定客户端，**Claude Code、Cursor、Windsurf、Codex、Antigravity** 或任意自研 MCP 客户端均可直接连接。

---

## 系统架构

<p align="center">
  <img src="docs/assets/architecture.jpg" alt="Guitar Pro 8 MCP Architecture" width="100%" />
</p>

核心功能与优势：
- **进程内原生驱动，毫秒级响应**：直接调用 `GPCore.dll` / `GPRSE.dll` 原生对象模型并在 Qt GUI 线程安全执行，不依赖窗口坐标、不抢占键鼠焦点，核心读、写与校验均在毫秒级完成。
- **单窗多标签与完整事务闭环**：支持 `gp8_open(new_tab=true)` 同窗打开多份工作副本、原生同步切页与 `gp8_reopen(same_window=true, close_only=...)` 无弹窗关闭/重开；单次批写合入 1 步原生 `Ctrl+Z` 宏，`gp8_save(clear_undo=true)` 可在保存后清空 69 步撤销栈，长任务无需反复重启 GP8。
- **全链路乐谱 + 混音 + 样式 + 无头音频导出**：覆盖 70 项谱面与样式能力（推弦/滑音/泛音/摇把/鼓轨/7 种多拍 Pattern、5 项样式 `gp8_set_stylesheet` 原地热改、自动谱面体检 `include_lint`）、多音色槽 RSE 效果器读写，以及 1–3 秒单轨/区间无弹窗 WAV 渲染。
- **原稿零风险与多重门禁（Fail-Closed）**：默认在 `%TEMP%` 复制工作副本隔离编辑，绝不覆写原稿；内置 GP8 `8.1.5.31` 版本门禁、`gp8_status` 僵尸进程体检、乐观锁 `revision` 校验与写后逐字段回读自愈回滚。
- **极低上下文开销，适合长曲目多轮作业**：工具菜单仅约 **3.3k tokens**，读取百小节多轨总览约 **1.7k tokens**，单次批量写谱回执仅约 **250 tokens**，长会话也能稳定运行。

### 实测响应速度与 Token 开销

> 以下数据实测于 **111 小节、9 轨多音色槽真实工程**（Guitar Pro `8.1.5.31` x64，Windows 11，开启推荐紧凑参数；Token 按 JSON 约 `4 bytes ≈ 1 token` 估算）。

| 典型操作 | 实测响应耗时 | 单次载荷大小 | 约合 Token 消耗 | 调用方式与能力说明 |
|---|---:|---:|---:|---|
| **加载工具菜单 (`tools/list`)** | `< 2 ms` | `13.2 KB` | **~3.3k tokens** | 启动传 `--compact-schema --toolset core`，全部 39 个工具均可直接调用 |
| **整曲总览 + 谱面体检** | **`29 ms`** | `6.9 KB` | **~1.7k tokens** | `gp8_get_score_summary(compact=true, include_lint=true)`，直出变化点与 5 类体检 |
| **按需读取多小节乐谱细节** | `< 15 ms` | `2.7 KB` | **~700 tokens** | `gp8_read_bars(..., fields=[...], omit_defaults=true)`，按模块读取并跳过空声部 |
| **批量写谱提交 + 回读校验** | **`2.5 ms`**（快照） | `0.8–1.3 KB` | **~250 tokens** | `gp8_apply_edits(..., response_mode="compact")`，仅重扫改动区间，报错时自动返全量明细 |
| **状态 / 9 轨混音 / 标签一次读取** | **`30 ms`** | `4.9 KB` | **~1.2k tokens** | `gp8_get_document_state(include_mix=true, include_tabs=true, compact=true)`（单次请求） |
| **轻量状态前检 (`doc_state lite`)** | **`1.0 ms`** | `572 B` | **~145 tokens** | 写入前脏状态、绑定路径与混音守卫快速核查 |
| **乐谱样式原地热改** | **`50–220 ms`** | `304 B` | **~75 tokens** | `gp8_set_stylesheet(..., compact=true)`，原地改 5 项样式（无变更 `50 ms` / 重绘 `~220 ms`） |
| **单轨 / 区间无弹窗 WAV 导出** | **`1–3 s`** | `< 1 KB` | **~200 tokens** | `gp8_export_wav`，直出 44.1 kHz 立体声 WAV，不修改原谱 Solo/Mute 状态 |

---

## 能力全景（39 Tools · 70 Capabilities）

### 1. 39 个 MCP 工具一览

| 分类 | 数量 | 工具 |
|---|---:|---|
| **读谱与差异追踪** | 5 | `gp8_get_score_summary`（含 `include_lint`）, `gp8_read_bars`, `gp8_get_changes`, `gp8_get_cursor_state`, `gp8_get_document_state`（含 `include_mix`/`include_tabs`） |
| **写谱与事务控制** | 4 | `gp8_apply_edits`, `gp8_undo`, `gp8_redo`, `gp8_backup` |
| **文档生命周期与保存** | 4 | `gp8_open`（含 `new_tab`）, `gp8_attach`（含原生切页）, `gp8_reopen`（含 `same_window`/`close_only`）, `gp8_save`（含 `clear_undo`） |
| **轨道、RSE 音色与无头导出** | 5 | `gp8_add_track`, `gp8_set_track_meta`, `gp8_list_soundbanks`, `gp8_set_track_sound`, `gp8_export_wav` |
| **混音与效果器（RSE）** | 4 | `gp8_channelstrip_parameter`, `gp8_effect_parameter`（支持多音色槽 `sound`）, `gp8_effect_bypass`, `gp8_master_volume_pan` |
| **视图、样式与走带控制** | 6 | `gp8_get_ui_state`, `gp8_set_stylesheet`, `gp8_set_track_visibility`, `gp8_set_track_playback_state`, `gp8_set_view_zoom`, `gp8_transport_control` |
| **能力与效果器目录（自发现）** | 4 | `gp8_list_capabilities`, `gp8_describe_capability`, `gp8_list_effects`, `gp8_describe_effect` |
| **诊断与版本门禁** | 7 | `gp8_ping`, `gp8_status`（含僵尸体检）, `gp8_stack_state`, `gp8_version_gate`, `gp8_list_windows`, `gp8_dump_actions`, `gp8_dump_tree` |

### 2. 70 项已实现能力（`gp8_apply_edits`：61 edit ops + 8 structure ops + 1 独立样式工具 `gp8_set_stylesheet`）

| 领域 | 数量 | 代表能力 |
|---|---:|---|
| **演奏技巧（Technique）** | 40 | 推弦 `bend`、各类滑音 `slide`、击勾弦 `hammer_on_pull_off`、闷音 `palm_mute`、死音/拍击制音 `dead_note` / `dead_slapped`、连音线 `tie`、6 种泛音 `harmonic`、震音拨弦 `tremolo_picking`、颤音 `trill`、摇把 `whammy`、左右手点弦、颤音/宽颤音、倚音、扫弦/琶音/轮指/敲板、Slap/Pop、哇音、淡入淡出、力度、自由文本及 **7 种多拍 Pattern** |
| **乐谱上下文（Context）** | 7 | `set_tempo`, `set_tempo_automation`, `set_time_signature`, `set_key_signature`, `set_lyrics`, `set_chord`, `unset_chord` |
| **音符编辑（Note）** | 6 | `set_fret`, `set_note`, `add_note`（支持 `dead`）, `delete_note`, `replace_note`, `set_accent` |
| **小节记号（Bar）** | 6 | `add_bars`, `remove_bars`, `set_repeat`, `set_alternate_endings`, `set_direction`, `set_triplet_feel` |
| **拍级节奏（Beat）** | 4 | `set_rhythm`, `set_dots`, `set_tuplet_group`（3:2 / 5:4）, `clear_beat` |
| **结构编辑（Structure）** | 4 | `create_beat`, `remove_beat`, `set_section`, `set_anacrusis`（弱起小节） |
| **鼓轨编辑（Drum）** | 2 | `add_drum`, `delete_drum` |
| **MIDI 音高 & 样式（Pitch / Style）** | 2 | `add_midi`（自动指法 + 同拍多音虚拟弦合批）, `gp8_set_stylesheet`（5 项样式热改） |

---

## 快速开始

### 前置要求
- **操作系统**：Windows 10 / 11（x64）
- **Guitar Pro**：正版 Guitar Pro **`8.1.5.31`**（x64）。本仓库不包含 `GuitarPro.exe` 或其他宿主文件；首次启动前请先保存并关闭手动打开的 Guitar Pro 8（`gp8_open` 默认不会强行接管未托管窗口；已由 MCP 启动的窗口可直接用 `gp8_open(new_tab=true)` 同窗打开新标签）。
- **Python**：Python 3.10+（仅需标准库，无第三方依赖）
- **原生处理器 DLL**：从本仓库的 **`v0.24.3` GitHub Release** 下载预编译的 `Gp8HandM25.dll`（`m25-0.19.3`），放到仓库根目录；或按下文自行编译。该 DLL 动态链接 Qt 5.15（`Qt5Core` / `Qt5Gui` / `Qt5Widgets`），本仓库**不含** Guitar Pro 宿主、Qt 源码或 Qt 二进制。
- **编译环境（可选，仅自行编译 DLL 时需要）**：Visual Studio 2022（MSVC x64 工具链）及 Qt 5.15.3 的 QtCore / QtGui / QtWidgets 头文件与导入库（LGPLv3/GPLv3）。`build.bat` 优先通过 `GP8_VCVARS`（未设置时尝试 `vswhere.exe` 自动定位 `vcvars64.bat`）与 `GP8_QTBASE`（指向 Qt 5.15.3 `qtbase` 源码目录）定位构建依赖，并要求仓库根目录的 `work\` 下存在 `Qt5Core.lib`、`Qt5Gui.lib`、`Qt5Widgets.lib`（`work/` 不在仓库内）。
- **GuitarPro.exe 定位**：默认在固定盘符的标准安装目录 `Program Files\Arobas Music\Guitar Pro 8\GuitarPro.exe`（或 `Program Files\Guitar Pro 8\GuitarPro.exe`）查找；非标准安装目录请设置环境变量 `GP8_EXE` 为 `GuitarPro.exe` 的完整绝对路径。

### 1. 放置原生处理器 DLL（或自行编译）

- **使用 Release 中的 DLL**：把 `v0.24.3` Release 的 `Gp8HandM25.dll` 放到仓库根目录（默认加载路径为 `<仓库根目录>\Gp8HandM25.dll`），无需编译，直接跳到第 2 步。
- **自行编译**：先准备上节所列的 VS2022、Qt 5.15.3 头文件及 `work\Qt5Core.lib` / `work\Qt5Gui.lib` / `work\Qt5Widgets.lib`，确认 `build.bat` 的 `VCVARS`、`QTBASE` 与真机一致，然后在仓库根目录运行：

```powershell
# 使用 /std:c++17 /O2 /MD 构建正式版 Gp8HandM25.dll
cmd /c build.bat
```

### 2. 启动 MCP 服务端

```powershell
# 方式一（推荐）：低上下文模式（工具菜单 13.2 KB / ~3.3k tokens，全部 39 工具均可调用）
python mcp\gp8_mcp_server.py --port 53125 --compact-schema --toolset core

# 方式二：使用 PowerShell 后台常驻启动（可通过 GP8_PYTHON 指定解释器）
powershell -ExecutionPolicy Bypass -File mcp\start-mcp-server.ps1 -Port 53125 -CompactSchema -Toolset core

# 方式三：完整 Schema 模式（在 tools/list 中展开全部 39 个工具的详尽字段说明）
python mcp\gp8_mcp_server.py --port 53125
```

> **推荐的紧凑参数用法（适合长曲目 AI 会话，控制上下文体积）**：
> - **启动参数**：`--compact-schema`（`GP8_MCP_COMPACT_SCHEMA=1`）折叠冗长字段说明并保留全部 61+8 写谱操作枚举；`--toolset core`（`GP8_MCP_TOOLSET=core`）在工具菜单中呈现 20 个高频核心工具，其余 19 个工具按名称仍可直接调用。
> - **高频接口紧凑选项**：
>   - `gp8_get_score_summary(compact=true, include_lint=true)`：按小节变化点输出曲式总览、精简轨信息与 5 类谱面体检（百小节多轨约 `6.9 KB` / `~1.7k tokens`）；
>   - `gp8_get_document_state(include_mix=true, include_tabs=true, compact=true)`：单次请求同时返回文档状态、精简混音（含 `paramCount`）与标签页列表（约 `4.9 KB` / `~1.2k tokens`）；
>   - `gp8_read_bars(..., fields=["rhythm","notes","techniques"], omit_defaults=true)`：按所需模块读取并跳过空声部与默认值（约 `2.7 KB` / `~700 tokens`）；
>   - `gp8_apply_edits(..., response_mode="compact")`：返回修订号、Undo 余量、备份校验与警告摘要（约 `~1 KB` / `~250 tokens`），**失败时自动返回完整诊断明细**；
>   - `gp8_save(..., clear_undo=true, compact=true)`、`gp8_set_stylesheet(..., compact=true)` 与目录查询工具（`gp8_list_capabilities` / `gp8_describe_capability` / `gp8_list_effects` / `gp8_describe_effect` 的 `compact=true`）：均支持直接输出紧凑结果。

### 3. 在你的 MCP 客户端中配置

任意支持 Streamable HTTP 的 MCP 客户端均可直接连接 `http://127.0.0.1:53125/mcp`：

```json
{
  "mcpServers": {
    "guitarpro8": {
      "url": "http://127.0.0.1:53125/mcp"
    }
  }
}
```

> 若使用仅支持 `stdio` 的旧客户端，可通过 `mcp-remote` 或 `supergateway` 桥接到 `http://127.0.0.1:53125/mcp`。

### 4. 典型 AI 工作流示例

> 所有工具的参数以 MCP `tools/list` 返回的完整 `inputSchema` 为准；本页示例列出最小必填参数，尖括号 `<...>` 的值来自前一步响应。`gp8_apply_edits` 支持的 op 与字段请用 `gp8_list_capabilities` / `gp8_describe_capability` 查询，音色用 `gp8_list_soundbanks` 查询，效果器用 `gp8_list_effects` / `gp8_describe_effect` 查询。

1. 打开乐谱：调用 `gp8_open(path="C:\\Music\\song.gp")`（首次启动前请先关闭手动打开的 GP8；若已有 MCP 托管窗口运行中，传 `new_tab=true` 即可在同窗开新标签，无需重启）。`gp8_open` 会把源文件复制为工作副本（位于 `%TEMP%\gp8-m25-...`）再打开并加载处理器；响应里的 `documentId` 即后续调用所需的 `document_id`，同时返回 `sourcePath`（原稿）以及 `workingCopyPath` / `savePath`（工作副本与保存目标）。多标签间可用 `gp8_attach(document_id=...)` 原生切页，或用 `gp8_reopen(document_id=..., same_window=true)` 同窗无弹窗重开/关闭。
2. 读取：`gp8_get_score_summary(document_id="<documentId>")`；按小节读取需给出 1-based 闭区间 `bar_from`、`bar_to`，例如 `gp8_read_bars(document_id="<documentId>", bar_from=1, bar_to=4)`（`track_ids` 可省略表示全部轨道）。
3. 写入：`gp8_apply_edits` 的必填参数为 `document_id`、`expected_revision`（取读取响应中的当前 `revision`）、`target_scope`（至少包含 1-based `bar_from`、`bar_to`）和 `request_id`（非空、无空白、≤128 字符），并须提供 `edits` 或 `structure_ops` 之一；具体 `op`、字段与约束以 `tools/list`、`gp8_list_capabilities`、`gp8_describe_capability` 为准。`gp8_undo(document_id="<documentId>")` 可撤销最近一步；如需整请求回滚，传 `gp8_undo(document_id="<documentId>", request_id="<request_id>")`。
4. 音色与效果器：先用 `gp8_list_soundbanks()` 查可用音色及 `patch_id`，再用 `gp8_set_track_sound(document_id="<documentId>", track=0, patch_id="<patch_id>")` 切换；效果器参数用 `gp8_list_effects` / `gp8_describe_effect` 查询后传给 `gp8_effect_parameter`。
5. 无弹窗导出 WAV：`gp8_export_wav(document_id="<documentId>", output_path="C:\\Music\\out.wav")`（支持可选 `bar_from`/`bar_to` 区间与 `track` 单轨隔离导出）——`output_path` 须以 `.wav` 结尾，默认 `ensure_parent=true` 自动创建缺失父目录；目标已存在时默认拒绝覆盖，需传 `overwrite=true`。
6. 确认无误后调用 `gp8_save(document_id="<documentId>")`：它只保存当前工作副本（`workingCopyPath` / `savePath`，位于 `%TEMP%\gp8-m25-...`），不会覆盖原稿 `sourcePath`；如需更新原稿，请手动把 `savePath` 复制回原位置。文档无未保存改动时默认返回 `save_not_dirty`，可显式传 `force=true`。

### 5. 官方配套扒谱 / 审谱 Skill 与实战分享（低 Token 闭环工作流）

仓库内置开箱即用的配套 Skill（[中文 SKILL.md](skills/gp8-transcription/SKILL.md) | [English SKILL.en.md](skills/gp8-transcription/SKILL.en.md)），并附有 9 轨 98 小节真实曲目的个人工作流分享与开源项目致谢（[中文实战案例](docs/WORKFLOW_SHOWCASE.md) | [English Showcase](docs/WORKFLOW_SHOWCASE.en.md)）：
- **纯标准库脚本**：[build_audit_slice.py](skills/gp8-transcription/scripts/build_audit_slice.py)（XML 紧凑切片，支持双谱表 `--staff`）、[patch_compiler.py](skills/gp8-transcription/scripts/patch_compiler.py)（原生支持 `gp8-compact-patches-1.0` 无损紧凑补丁格式）、[gp8_batch_runner.py](skills/gp8-transcription/scripts/gp8_batch_runner.py)（整计划预检、持久化日志、首错即停、动态 Undo 检查点与原稿 SHA256 守卫）；
- **可选声学探针**：[mir_probe.py](skills/gp8-transcription/scripts/mir_probe.py)（`compare-batch` 有界 CQT 缓存批量声学比对、`probe-batch` 单进程 GPU 模型复用，紧凑 JSON 输出并自动检出漏音/多音/截断，依赖见 [requirements-mir.txt](skills/gp8-transcription/requirements-mir.txt)）。

---

## 验证与测试

仓库内包含完整的离线 SSOT 校验与单元测试（无需启动 Guitar Pro 8）：

```powershell
python catalog\check_catalog.py
python -m unittest discover -s catalog -p "test_*.py" -q
python -m unittest discover -s tests\unit -p "test_*.py" -q
```

真机回归测试（需先确保无运行中的 `GuitarPro.exe`，并通过 `GP8_SAMPLE_PATH` 指定只读测试 `.gp` 样例）：

```powershell
$env:GP8_SAMPLE_PATH = "<path-to-sample.gp>"
python tests\regression-track-a\test_track_a_live.py --url http://127.0.0.1:53125/mcp
python tests\regression-track-b\test_track_b_live.py --url http://127.0.0.1:53125/mcp
python tests\regression-track-c\test_track_c_live.py --url http://127.0.0.1:53125/mcp
```

---

## 目录结构

```text
├── src/                      # C++17 进程内处理器（Gp8HandM25.cpp + 7 个 slices/*.{h,inl}）
├── mcp/                      # Python MCP Streamable HTTP 服务端（transport / lifecycle / schemas / handlers + 启停脚本）
├── scripts/                  # 公共 PowerShell 启动辅助脚本（common-launch.ps1）
├── skills/gp8-transcription/ # 官方配套中英文扒谱/审谱 Skill 与脚本链（切片、紧凑补丁编译、批处理执行器、声学探针）
├── catalog/                  # SSOT 能力注册表（70 capabilities）与 AMOverloud 效果器只读目录（71 effects）
├── tests/
│   ├── unit/                 # 离线单元测试（含 Token 瘦身、批处理执行器、脱敏守卫、C++ diff 等）
│   ├── regression-track-a/   # Track A 真机回归套件
│   ├── regression-track-b/   # Track B 真机回归套件
│   └── regression-track-c/   # Track C 真机回归套件
├── docs/assets/              # 项目展示头图与系统架构图
├── build.bat / build-p0b.bat # 正式 DLL 构建脚本
├── start-m25.ps1 / stop-m25.ps1 / inject.ps1 / query.ps1  # 隔离工作副本启停、注入与查询脚本
├── LICENSE                   # MIT License
└── README.md
```

> 数据说明：`catalog/amoverloud-effects-catalog.json` 是对 AMOverloud 效果名称与参数的只读整理。

---

## 已知边界与注意事项

- **强版本绑定**：当前 DLL RVA 偏移表锁定 **Guitar Pro `8.1.5.31`（x64）**，内置 `gp8_version_gate` 在版本/哈希不匹配时会拒绝非诊断写操作以防止崩溃。
- **单实例限制**：Guitar Pro 8 使用 `QtSingleApplication` 单实例转发机制，同一桌面会话下仅支持串行操作单个 GP8 实例；请勿在已有未保存用户窗口运行时强行抢占。
- **仅 HTTP 传输**：内置 Streamable HTTP（`POST /mcp`），不内置 `stdio` 传输。
- **能力演进（`0.x`）**：当前已覆盖日常 AI 编曲/奏法/混音/WAV 导出的核心主干；删轨、修改调弦/变调夹、任意 `n:m` 连音、效果链增删槽位、PDF/MIDI/MusicXML 导出等进阶能力将在后续版本中逐步补齐。

---

## License

The original source code and documentation in this repository are licensed under the MIT License — see [LICENSE](LICENSE).
This license does not cover Guitar Pro, its components, or any third-party files; no Guitar Pro binaries are included in this repository.

## Disclaimer / Trademarks

This is an unofficial, community project. It is not affiliated with, endorsed by, or sponsored by Arobas Music.
"Guitar Pro" is a trademark of Arobas Music. You must own a licensed copy of Guitar Pro 8 to use this software.
This software is provided "as is", without warranty of any kind.

构建与运行依赖 Qt 5.15（LGPLv3/GPLv3）；本仓库不包含 Qt 源码或二进制。`catalog/amoverloud-effects-catalog.json` 是对 AMOverloud 效果名称与参数的只读整理。
