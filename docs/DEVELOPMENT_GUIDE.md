# Guitar Pro 8 MCP — 开发、提交、脱敏规范与路线图

> **当前基线**：`v0.24.3` / Native DLL `m25-0.19.3` / Capability Catalog `1.14.0`（Tag `v0.24.3`）  
> **配套导航**：[docs/CODE_MAP.md](CODE_MAP.md)（大文件行号索引与静音测试命令） | [docs/FILE_INDEX.md](FILE_INDEX.md)（全仓已开发文件总索引） | [docs/ARCHITECTURE.md](ARCHITECTURE.md)（架构与性能路线）

---

## 一、当前代码开发情况与架构梳理

### 1.1 现状总览（截至 `v0.24.3`）
- **版本与能力规模**：
  - **70 项已实现能力 / 0 planned**（`61` edit ops + `8` structure ops + `1` 独立样式热改工具 `gp8_set_stylesheet`）；
  - **39 个 MCP 工具**（含单窗多标签 `new_tab`/`same_window`/`close_only`、多音色槽效果器读写、`save(clear_undo=true)`、`score_summary(include_lint=true)`、Track A/B/C 与无弹窗单轨/区间 WAV 导出）；
  - **全量回归**：`check_catalog.py` 0 error / 0 warning，`catalog` **83/83**，`tests/unit` **110/110**（含脱敏守卫与 `v0.24.3` 专项单测），真机回归 **52/52 PASS**（新能力 11 + Track A 17 + Track B 16 + Track C 8），0 残留 `GuitarPro` 进程。

### 1.2 三层架构与文件分布

```text
[AI Agent / Client]
        │  HTTP JSON-RPC (/mcp)
        ▼
[MCP Server 层: mcp/ + scripts/ (~6.5k LOC)]
  gp8_mcp_server.py (入口) -> gp8_tool_schemas.py (39 tools, compact_core 13.2 KB)
  -> gp8_handlers_score.py / gp8_handlers_mix_ui.py / gp8_lifecycle.py
  -> gp8_transport.py (Named Pipe 通信 + Win32 僵尸体检)
        │  Windows Named Pipe (支持合并 doc_state / 原生 compact / lite / lint)
        ▼
[Native DLL 层: src/ (8 files, ~19.1k LOC)]
  Gp8HandM25.cpp (主控/规划/执行/校验/原生 score_summary/管道)
  + slices/gp8_rva_8_1_5_31.h    (GP 8.1.5.31 统一 RVA 与动态路径)
  + slices/gp8_snapshot_diff.inl (rev3 快照、局部增量快照与 diff 校验)
  + slices/gp8_documents.inl     (单窗多标签枚举、原生切页与无弹窗关闭)
  + slices/gp8_save_undo.inl     (复合 doc_state 与 save clear_undo)
  + slices/gp8_mix_rse.inl       (多音色槽混音/RSE 音色/无头 WAV 导出)
  + slices/gp8_stylesheet.inl    (5 项样式原地热改与 no-op 快返)
  + slices/gp8_ui_window.inl     (窗口与 UI 隔离、样式回显)
        │  进程内 Qt5 + GPCore/GPRSE 调用
        ▼
[Guitar Pro 8.1.5.31 x64]

[能力注册与校验层: catalog/]
  capabilities.registry.json (70 能力真源 + DLL/MCP SHA256 基线)
  amoverloud-effects-catalog.json (效果器目录)
  check_catalog.py / test_catalog.py / test_effects_catalog.py
```

### 1.3 当前技术债与演进状态
1. **已解决（`v0.24.1`–`v0.24.3`）**：`build.bat` 已参数化 `GP8_VCVARS`/`GP8_QTBASE`；`.gitignore` 与 `test_sanitize_guard.py` 已拦截交接单与本地路径；已拆出 `gp8_documents.inl`、`gp8_save_undo.inl`、`gp8_stylesheet.inl` 三个切片并收敛 `gp8_mix_rse.inl` 全部 RVA。
2. **主文件体量仍偏大**：`src/Gp8HandM25.cpp` 中 `apply_edits` 的规划/执行/校验仍在单文件内（11,768 行），开发期请严格按 [CODE_MAP.md](CODE_MAP.md) 行号局部读取。
3. **版本号绑定单一 GP8 小版本**：RVA 固定针对 `Guitar Pro 8.1.5.31 x64`（F17 版本门禁保护，避免误注入崩溃，升级宿主版本后需重扫 RVA）。

---

## 二、代码开发规范

### 2.1 三层联动修改原则
新增或修改任何写谱/读谱能力，必须同步闭环以下 4 处，缺一不可：
1. **Native C++ (`src/`)**：实现底层封装、Undo 宏集成、写后快照/diff 校验；
2. **MCP Server (`mcp/`)**：更新 `gp8_tool_schemas.py` 与对应 handler（`gp8_handlers_score.py` 或 `gp8_handlers_mix_ui.py`）；
3. **Capability Catalog (`catalog/`)**：更新 `capabilities.registry.json` 与 `check_catalog.py` / 单测；
4. **Tests (`tests/`)**：补充离线单测 + 真机回归用例（必须验证写后读回 + `gp8_undo` 恢复 + 原稿 SHA256 未变）。

### 2.2 C++ / DLL 硬性工程约束
- **CRT ABI 必须使用 `/MD`**：`Qt5Core.dll` / `GPCore.dll` 使用动态 CRT，必须保持 `/MD` 以确保跨模块 `std::string` / `std::unordered_map` / `new`/`delete` ABI 一致。
- **SEH 与 C++ 对象解耦**：涉及 `__try/__except` 保护的逆向调用函数内，禁止构造需析构的 C++ 对象（避免 MSVC `C2712`），拆为独立 `noexcept` helper。
- **正式包禁止带测试宏**：`build.bat` 默认产出正式 `Gp8HandM25.dll`（绝不含 `GP8M25_TEST_ONLY`）；测试专用构建必须用 `build.bat test` 输出 `Gp8HandM25-test.dll`。
- **Undo 栈安全**：GP8 原生 Undo 上限为 **69 步**；所有复合写入优先设计为 `single_macro` 或 `two_phase_waves`，并维持 `undo_remaining` / `undo_low_warning` 输出。

### 2.3 环境与测试红线
- **零路径硬编码**：所有脚本与 C++ 运行时路径必须通过环境变量（`GP8_PYTHON`、`GP8_EXE`、`GP8_SAMPLE_PATH`、`GP8M25_LOG`、`GP8M25_BACKUP_DIR`）或 `GetTempPathW` 自动探测。
- **隔离副本原则**：真机测试严禁直接编辑输入样例 `.gp`，必须先复制到临时工作副本并在测试结束断言原稿 SHA256 不变。
- **零进程残留**：跑真机测试前检查无残留 `GuitarPro` 进程；测试脚本必须带 `finally` 清理 MCP Server 与 GP8 进程。

### 2.4 AI 辅助开发的省 Token 规程
- **单会话固定单一模型**（关闭 Orchestrator），上下文控制在 **15万~20万 tokens** 以内，按 Milestone 写简短交接单切新会话。
- **先索引再局部读**：修改 `Gp8HandM25.cpp` 先查 [CODE_MAP.md](CODE_MAP.md) 行号，仅读目标函数前后 60–120 行；查 `capabilities.registry.json`、`amoverloud-effects-catalog.json` 和日志文件一律用 Python 脚本过滤，禁止翻页 `read_file`。
- **静音跑测**：先跑 5 套离线单测，再按需跑单个真机回归脚本，失败时定向查日志。

---

## 三、代码提交与发版规范

### 3.1 提交粒度与消息格式
采用 Conventional Commits，**功能改动、重构拆分、发版同步、文档更新分开提交**：
- `feat(cpp|mcp|catalog): ...` — 新能力或新工具
- `fix(cpp|mcp|tests): ...` — Bug 修复与校验修正
- `refactor(src): ...` — 切片拆分、函数提取（不改变行为）
- `docs: ...` — 文档与地图更新
- `chore(release): ...` — 版本号同步、SHA256 刷新、发版准备

### 3.2 严禁入库清单与提交流程
- **严禁使用 `git add -A` 或 `git add .`**！一律显式 `git add <files>` 并在提交前检查 `git diff --cached --stat`。
- **严禁入库**：`*.dll` / `*.obj` / `*.lib` / `*.pdb`、`work/`、`logs/`、`backups/`、`*.log`、`*.jsonl`、`mcp/*.pid`、`HANDOFF-*.md`、`RELEASE-HANDOFF-*.md`、临时 `.gp` 副本与逆向工程库（`*.rep/`、`*.gpr`）。
- **二进制产物策略**：正式 `Gp8HandM25.dll` 不提交进 Git 仓库，仅作为 **GitHub Release Asset** 上传，并在 `catalog/capabilities.registry.json` 与 Release Notes 中公示 SHA256。

### 3.3 正式发版检查清单（Release Checklist）
1. 同步版本号：
   - `src/slices/gp8_rva_8_1_5_31.h`（`kDllVersion`）
   - `mcp/gp8_transport.py`（`SERVER_VERSION`）
   - `catalog/capabilities.registry.json`（`baseline.mcp_server_version` / `dll_version`）
2. 执行 `cmd /c build.bat` 重编正式 `Gp8HandM25.dll`，回读确认含新版本号且**不含** `GP8M25_TEST_ONLY`。
3. 刷新 `catalog/capabilities.registry.json` 中的 `dll_sha256` 与 `mcp_server_sha256`。
4. 全量跑绿：5 套离线单测 + Track A/B/C 真机回归（确认 0 残留 `GuitarPro` 进程）。
5. **执行脱敏双扫**（见第四节），确认工作树与历史 blob 全 0 命中。
6. 打 Annotated Tag（`git tag -a vX.Y.Z -m "..."`），推送分支与 Tag，上传 `Gp8HandM25.dll` 至 Release。

---

## 四、项目脱敏规范（公私仓通用红线）

### 4.1 严禁出现在仓库任何位置的信息
- 本机用户名、个人绝对路径（`<DRIVE>:\Users\<user>`、`/Users/<user>/`）；
- 个人归档/临时目录名、本地主机名（如 Windows 默认主机名）；
- 私有测试曲目/版权样例文件名或个人路径；
- 任何 API Key、Token、凭据或内部代理配置。

### 4.2 4 类高频漏网死角（昨晚复扫总结）
1. **测试结果 JSON 中的嵌套转义路径**：如 `\\\\` 四反斜杠转义路径、目录名里的连字符路径片段（`d-xxx-xxx`）；
2. **第三方参考 GPIF / XML  fixture**：导出样例内可能残留原作者本机路径；
3. **C++ 默认常量与构建/启动脚本**：默认日志/备份路径必须走 `GetTempPathW`，构建/启动脚本必须用环境变量覆盖；
4. **本地交接单与草稿文档**：`HANDOFF-*.md` / `RELEASE-HANDOFF-*.md` 必须留在 `.gitignore` 内，永不入库。

### 4.3 推送前强制脱敏门禁
每次向远端推送（尤其是公开仓库或发版）前，必须执行两级扫描并全部归零：
1. **工作树扫描（Tree Scan）**：扫描所有已跟踪文本文件与拟提交改动，确认用户名、绝对路径前缀、主机名、密钥模式均为 `0` 命中；
2. **历史全量扫描（History Scan）**：扫描 Git 历史所有 commit blob；若历史已污染且尚未对外分发，先本地 `git bundle` 备份，再通过 `git checkout --orphan` 重建干净历史并 `git reflog expire` + `git gc --prune=now` 后再推送。

---

## 五、后续开发目标（Roadmap）

### P0 — 工程卫生与防回退（建议下一次小版本 `v0.24.1` 优先完成）
- **加固 `.gitignore`**：补齐 `HANDOFF-*.md`、`RELEASE-HANDOFF-*.md`，彻底杜绝误提交本机交接单。
- **`build.bat` 环境变量化**：将 `VCVARS` / `QTBASE` 改为优先读取 `GP8_VCVARS` / `GP8_QTBASE`（并支持 `vswhere` 自动定位），提升跨机可编译性。
- **内置轻量脱敏自检脚本**（如 `tests/unit/test_sanitize_guard.py`）：把用户名/绝对路径/隐私模式检查直接纳入离线单测，每次改代码自动防回退。

### P1 — 代码架构瘦身（`v0.25.0`）
- **拆分 `src/Gp8HandM25.cpp`（11,431 行 → 多个 `.inl` 切片）**：
  - `src/slices/gp8_write_wrappers.inl`（M2 底层写封装与技巧/Pattern 封装）
  - `src/slices/gp8_apply_edits_parse.inl`（请求解析与参数校验）
  - `src/slices/gp8_apply_edits_exec.inl`（规划、执行与写后校验）
  - `src/slices/gp8_pipe_server.inl`（命名管道与工作线程）
  - 目标：把 `Gp8HandM25.cpp` 压回 2,500 行以内，大幅降低编译维护与 AI 开发 Token 消耗。

### P2 — 扒谱闭环与批量能力增强（结合实战反馈持续迭代）
- **WAV 导出增强**：支持指定导出小节区间（局部渲染 `bar_from..bar_to`）与单轨/分轨静音导出（solo/mute），让扒谱声学验收从“全曲导出”进化为“秒级局部对比”。
- **补丁批处理与 Undo 体验**：根据多轨长曲目实战反馈，优化跨小节大批量写入的吞吐与错误诊断粒度（精准返回失败 op 索引与原因）。
- **宽和弦双谱表辅助**：评估钢琴/电钢左手低音谱表（`Staff 1`）拆分写入的易用性。

### P3 — 跨版本适配与开源就绪（`v1.0.0`）
- **RVA 版本表抽象**：将 `gp8_rva_8_1_5_31.h` 抽离为按 GP8 版本号可插拔的 RVA 配置表，降低后续升级 GP8 小版本的适配成本。
- **完整开发者文档**：补充从零编译 DLL（Qt 5.15.3 头文件与 import lib 准备）、MCP 客户端接入配置与故障排查文档。
