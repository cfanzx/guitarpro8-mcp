# Guitar Pro 8 MCP — 全仓已开发文件总索引

> **统计基线**：`v0.24.3` / `m25-0.19.3`（39 MCP Tools · 70 Capabilities）  
> **配套阅读**：[CODE_MAP.md](CODE_MAP.md)（大文件行号索引） | [DEVELOPMENT_GUIDE.md](DEVELOPMENT_GUIDE.md)（开发、提交、脱敏规范与路线图）

---

## 1. 根目录构建、注入与项目入口（9 个文件）

| 文件 | 规模 | 职责与说明 |
| :--- | ---: | :--- |
| `README.md` | 185 L | 项目总览、架构图、38 个 MCP 工具与快速上手说明 |
| `LICENSE` | 21 L | MIT 开源协议 |
| `.gitignore` | 39 L | 忽略运行日志、构建二进制、临时 `.gp` 与逆向工程库 |
| `build.bat` | 31 L | **唯一正式构建入口**：编译 `Gp8HandM25.dll`（`/MD /O2 /std:c++17`）；`build.bat test` 编测试版 |
| `build-p0b.bat` | 5 L | 旧入口兼容转发脚本（转发至 `build.bat`） |
| `start-m25.ps1` | 145 L | 启动 Guitar Pro 8 并注入 `Gp8HandM25.dll` 建立命名管道会话 |
| `stop-m25.ps1` | 179 L | 优雅关闭由 M25 托管的 GP8 实例并清理进程 |
| `inject.ps1` | 164 L | 底层 Windows DLL 注入脚本（供 `start-m25.ps1` 调用） |
| `query.ps1` | 40 L | 轻量命令行 Named Pipe 探针（直接向 DLL 发送单条 JSON 请求） |

---

## 2. Native C++ DLL 核心（`src/`，8 个文件，~19.1k 行）

| 文件 | 规模 | 职责与说明 |
| :--- | ---: | :--- |
| `src/Gp8HandM25.cpp` | 11,768 L | DLL 主控：命令解析、`apply_edits` 规划/执行/校验、Undo/Redo、备份、原生 `score_summary` compact/lint、管道服务（行号见 [CODE_MAP.md](CODE_MAP.md)） |
| `src/slices/gp8_rva_8_1_5_31.h` | 563 L | Guitar Pro `8.1.5.31` x64 统一 RVA 地址表、`kDllVersion` 与 `%TEMP%` 动态路径 |
| `src/slices/gp8_snapshot_diff.inl` | 3,773 L | `rev3` 乐谱快照模型（含局部增量快照）、`computeRevision` 与写后逐字段 diff 校验 |
| `src/slices/gp8_mix_rse.inl` | 1,137 L | 多音色槽混音器/效果器、`mix_state`/`mixRevision`、RSE 音色库列举/切换与无头 WAV 导出 |
| `src/slices/gp8_ui_window.inl` | 1,055 L | 窗口/Action 诊断、对话框拦截、UI 状态隔离与样式只读回显 |
| `src/slices/gp8_documents.inl` | 359 L | 单窗多标签枚举、原生同步切页、无弹窗单标签关闭与 `QPointer` 快检 |
| `src/slices/gp8_save_undo.inl` | 291 L | 复合 `doc_state`（`lite`/`mix`/`tabs`/`compact`）与 `save`（`clear_undo`/`compact`） |
| `src/slices/gp8_stylesheet.inl` | 196 L | 5 项乐谱样式原地热改、`emitStyleSheetChanged` 重绘标脏与 no-op 快返 |

---

## 3. Python MCP Server 层与公共脚本（`mcp/` + `scripts/`，9 个文件，~6.5k 行）

| 文件 | 规模 | 职责与说明 |
| :--- | ---: | :--- |
| `mcp/gp8_mcp_server.py` | 112 L | MCP HTTP JSON-RPC 服务入口（`v0.24.3`） |
| `mcp/gp8_tool_schemas.py` | 2,185 L | 全部 **39 个 MCP 工具**的 JSON Schema 定义与 `compact_tool_schema` 瘦身 |
| `mcp/gp8_handlers_score.py` | 2,097 L | 读谱、写谱、合批编辑、结构变更、Undo/Redo、复合 IPC 与旧 DLL 自动降级 |
| `mcp/gp8_handlers_mix_ui.py` | 379 L | 混音器、效果器、样式热改、RSE 音色库、`gp8_export_wav` 与 UI 处理器 |
| `mcp/gp8_transport.py` | 888 L | Named Pipe 传输客户端、`SERVER_VERSION` 常量、Win32 僵尸进程体检与错误封装 |
| `mcp/gp8_lifecycle.py` | 730 L | GP8 工作副本隔离、单窗多标签 `open`/`reopen`/`attach` 与自适应退避轮询 |
| `mcp/start-mcp-server.ps1` | 102 L | 后台启动 MCP Server（CIM 脱离 Job 启动、支持 `GP8_PYTHON` 与早退诊断） |
| `mcp/stop-mcp-server.ps1` | 45 L | 停止后台 MCP Server 并清理 `.pid` |
| `scripts/common-launch.ps1` | 38 L | `start-m25.ps1` 与 `start-mcp-server.ps1` 共用的 CIM 脱离 Job 启动辅助脚本 |

---

## 4. 能力目录与校验层（`catalog/`，31 个文件）

### 4.1 核心注册表与代码（9 个文件）
| 文件 | 规模 | 职责与说明 |
| :--- | ---: | :--- |
| `catalog/capabilities.registry.json` | 10,944 L | **SSOT 能力真源**（70 implemented / 0 planned + DLL/MCP SHA256 基线） |
| `catalog/amoverloud-effects-catalog.json` | 12,050 L | Overloud 效果器与参数目录 |
| `catalog/capability.schema.json` | 260 L | 能力注册表 JSON Schema 约束 |
| `catalog/gp8_catalog.py` | 598 L | 能力目录加载、查询（list/describe）与参数校验库 |
| `catalog/gp8_catalog_mcp.py` | 208 L | 能力目录向 MCP Server 暴露工具的适配层 |
| `catalog/gp8_effects_catalog.py` | 258 L | 效果器目录加载与参数校验库 |
| `catalog/check_catalog.py` | 449 L | 目录完整性静态校验工具（0 error / 0 warning 门禁） |
| `catalog/test_catalog.py` | 874 L | 能力目录离线单元测试 |
| `catalog/test_effects_catalog.py` | 210 L | 效果器目录与 39 工具数断言离线单测 |

### 4.2 集成补丁、历史设计报告与验收存证（22 个文件）
- **报告文档（4 个）**：`catalog/README.md`、`catalog/catalog-report.md`（task-45）、`catalog/catalog-integration-report.md`（task-49）、`catalog/scaffold-report.md`（task-58 技巧骨架）
- **集成补丁工具（3 个）**：`catalog/patch/apply_catalog_patch.py`、`catalog/patch/verify_integration.py`、`catalog/patch/gp8_mcp_server.catalog-v1.patch`
- **历史阶段存证（15 个）**：`catalog/test_catalog.py.result` 及 `catalog/results/` 下的 `check_catalog.txt`、`test_catalog.txt`、`file-hashes.txt`、`independent-acceptance.txt`、`integration-patch-test.txt`、`live-mcp-evidence.json`、`task52-live-mcp.json`、`task53/56/59/60-*.txt`

---

## 5. 测试套件（`tests/`，14 个文件）

| 文件 | 类型 | 覆盖范围 |
| :--- | :--- | :--- |
| `tests/unit/test_step1_fixes.py` | 离线单测 | Step 1 修复与边界校验 |
| `tests/unit/test_step2_split.py` | 离线单测 | MCP 模块拆分与 39 工具完整性校验 |
| `tests/unit/test_token_slimming.py` | 离线单测 | Token 瘦身、Schema 字节上限与批处理降级 |
| `tests/unit/test_lifecycle_zombie_and_tabs.py` | 离线单测 | 单窗多标签、僵尸进程体检与无弹窗重开/关闭 |
| `tests/unit/test_mix_state_and_lint.py` | 离线单测 | 多音色槽混音状态、`save(clear_undo)` 与 5 规则谱面体检 |
| `tests/unit/test_stylesheet_and_ui.py` | 离线单测 | `gp8_set_stylesheet` 参数校验与回显 |
| `tests/unit/test_opt_v0243.py` | 离线单测 | 合并 IPC、`lite` 前检、原生 `compact`/`lint`、自适应退避与旧 DLL 降级 |
| `tests/unit/test_batch_runner.py` / `test_compact_patches.py` / `test_mir_probe_compare.py` | 离线单测 | 配套扒谱执行器、紧凑补丁编译与声学对比回归 |
| `tests/unit/test_sanitize_guard.py` | 离线单测 | 脱敏守卫（拦截个人路径、密钥与未忽略交接单） |
| `tests/unit/test_cpp_diff.cpp` | 离线 C++ 单测 | `get_changes` diff 覆盖测试（无需 GP8） |
| `tests/regression-track-a/test_track_a_live.py` | 真机回归 | Track A 合批/滑音/鼓轨/Undo 预警（17/17 PASS） |
| `tests/regression-track-b/test_track_b_live.py` | 真机回归 | Track B 12 项演奏技巧与 Pattern（16/16 PASS） |
| `tests/regression-track-c/test_track_c_live.py` | 真机回归 | Track C 音色库列举/切换 + 单轨/整曲无头 WAV 导出（8/8 PASS） |

---

## 6. 文档与视觉资产（`docs/`，5 个文件）

| 文件 | 规模 | 职责与说明 |
| :--- | ---: | :--- |
| `docs/CODE_MAP.md` | ~90 L | 大文件行号索引、模块行数、静音测试命令与省 Token 速查 |
| `docs/DEVELOPMENT_GUIDE.md` | ~170 L | 开发规范、提交与发版规范、脱敏规范、P0–P3 后续路线图 |
| `docs/FILE_INDEX.md` | 本文件 | 全仓已开发文件总索引 |
| `docs/assets/banner.jpg` | 470 KB | README 顶部视觉 Banner |
| `docs/assets/architecture.jpg` | 370 KB | README 三层架构示意图 |

---

## 7. 运行期 / 本地未跟踪资产（不入 Git）

- **正式构建产物**：根目录 `Gp8HandM25.dll`（发版时上传至 GitHub Release Asset）
- **本地依赖与中间物**：`work/`（`Qt5*.lib`、`*.obj`、测试 `.gp` 副本）、`logs/`、`mcp/mcp-server-log.jsonl`
- **本地会话交接单**：`HANDOFF-*.md`、`RELEASE-HANDOFF-*.md`（仅留本地，勿提交）
