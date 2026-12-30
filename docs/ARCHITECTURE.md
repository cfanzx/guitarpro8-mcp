# Guitar Pro 8 MCP — 系统结构、执行逻辑与优化路线（`v0.24.3`）

> 本文件面向开发与协作者，统一沉淀当前系统的分层逻辑、实测性能与上下文瓶颈、未来功能扩展接口，以及经真实日志与音频复测校准后的 `P0–P3` 优化路线。

---

## 一、系统分层与端到端逻辑顺序

整体采用 **4 层单向管道架构**，零键鼠模拟，所有写入最终都在 Guitar Pro 8 的 Qt GUI 线程与原生 `CommandStack` 中执行：

```text
AI Agent / 本地批处理脚本
   │  JSON-RPC 2.0 over Streamable HTTP (http://127.0.0.1:53125/mcp)
   ▼
[1] MCP 服务端层 (mcp/，Python 纯标准库，39 Tools)
   ├── gp8_mcp_server.py       : HTTP 入口、协议初始化与总分发
   ├── gp8_tool_schemas.py     : 39 个工具声明、精简 SERVER_INSTRUCTIONS、参数白名单与 compact_tool_schema
   ├── gp8_handlers_score.py   : 读谱/写谱/生命周期/自发现能力工具路由（支持合并 IPC 与旧 DLL 自动降级）
   ├── gp8_handlers_mix_ui.py  : 混音/RSE 音色/样式热改/无头 WAV 导出/UI/走带路由
   ├── gp8_lifecycle.py        : 原稿保护（工作副本隔离）、单窗多标签 open/reopen/attach、自适应退避轮询
   └── gp8_transport.py        : Windows Named Pipe 客户端、协议帧、僵尸进程体检与响应标准化
   │  Windows Named Pipe (含单窗多标签、混音状态、样式热改及原生 compact/lite/lint 选项)
   ▼
[2] C++17 进程内原生处理器 (src/，单编译单元 Gp8HandM25.dll m25-0.19.3)
   ├── Gp8HandM25.cpp              : Pipe 服务、GUI 线程派发、apply_edits、Undo/Redo、F17 门禁
   ├── slices/gp8_rva_8_1_5_31.h   : Guitar Pro 8.1.5.31 (x64) 统一 RVA 偏移表
   ├── slices/gp8_snapshot_diff.inl: rev3 快照采集与写后 diff 校验（含局部增量快照）
   ├── slices/gp8_documents.inl    : 单窗多标签枚举、原生同步切页、无弹窗关闭与 QPointer 快检
   ├── slices/gp8_save_undo.inl    : 复合 doc_state (lite/mix/tabs/compact) 与 save(clear_undo/compact)
   ├── slices/gp8_mix_rse.inl      : 多音色槽效果器读写、mix_state/mixRevision、音色库切换与 WAV 导出
   ├── slices/gp8_stylesheet.inl   : 5 项乐谱样式原地热改、emitStyleSheetChanged 重绘标脏与 no-op 快返
   └── slices/gp8_ui_window.inl    : 视图、缩放、走带、窗口树诊断与样式只读回显
   │  直接函数调用 (RVA)
   ▼
[3] Guitar Pro 8 原生引擎 (GPCore.dll / GPRSE.dll / Qt 5.15)
```

### 每次改谱（`gp8_apply_edits`）的 6 步保护顺序
1. **门禁与幂等**：`version_gate` → `expected_revision` 乐观锁 → `request_id` 幂等去重 → `undo_remaining` 容量校验（GP8 原生上限 69 步）。
2. **参数与范围静态校验**：核对 `target_scope`、弦乐/非弦乐轨索引约定（弦乐用 1-based `stringNumber`，钢琴/人声/鼓用 0-based `string`）、滑音邻音规则、高危操作确认（如 `dead_slapped`）。
3. **写前快照与光标保护**：采集 `rev3` 快照并记录 `ScoreCursor` 插入模板。
4. **原生宏写入**：在 Qt GUI 线程按 `structure_ops → edits` 顺序写入 `CommandStack` 宏（1 批 = 1 步 `Ctrl+Z`），异常走 SEH 自愈回滚。
5. **写后回读校验**：重采快照做逐字段 diff、`barDurationChecks` 与 `out_of_scope_change` 拦截；不一致则整批回滚并返回结构化 `detail`。
6. **状态返回**：双写 `new_revision` / `newRevision`、`undo_remaining`、`undo_low_warning` 与变更摘要。

---

## 二、已实测的基线数据与核心瓶颈（2026-12-26 复测校准）

结合仓库静态测量与两轮 98 小节多轨实战日志/音频复测，关键数据如下：

### 1. 静态体积与上下文开销
- **MCP `tools/list` 总计**：全量 **66.4 KB**（39 工具），开启 `--compact-schema` 降至 **21.5 KB**，开启 `--compact-schema --toolset core` 降至 **13.2 KB**（-80.1%，39 工具仍全放行）；其中 `gp8_set_stylesheet` compact 压至 `558 B`、`gp8_set_track_sound` 压至 `454 B`。
- **公共说明 `SERVER_INSTRUCTIONS`**：已从 5,257 B 精简至 **1,345 B** 并同步版本号至 `m25-0.19.3`。
- **绝对禁止整读的 4 个大文件**：`src/Gp8HandM25.cpp`（11,768 行）、`catalog/amoverloud-effects-catalog.json`（12,050 行）、`catalog/capabilities.registry.json`（10,944 行）、`mcp/gp8_tool_schemas.py`（2,185 行）。开发期务必按 [CODE_MAP.md](CODE_MAP.md) 切片读取或用 Python 脚本查询。

### 2. 真实作业瓶颈分布（两轮 98 小节多轨实测）
- **端到端耗时分布**：总会话 ~96 分钟内，MCP 实际请求累计仅 **165.4 秒**（已有脚本循环，相邻成功写入间隔中位数 ~4 ms）；两轮审谱子代理从切片到产出计划各耗时 **12–14 分钟**，是真正的时间与输出 Token 大头。
- **执行侧返工**：记录中出现 **68 次失败写谱**（25 次缺 `expected_revision`、36 次 revision 不匹配、5 次非弦乐字段误用、1 次歌词字段误用、1 次写后校验失败），且临时脚本首错未停；编译期固定检查点与运行时低余量检查点发生过重复重启 GP8。
- **审谱与响应体积**：5 份真实补丁合计 **316.9 KB**（经无损字段继承压缩实测可压至 **52.5 KB**，缩减 **83.4%**）；71 次写谱响应合计 **2.36 MB**；7 次 `score_summary` 合计 **924 KB**。
- **离线音频对比提速验证**：43 组真实音频（1,947 小节对）按单次启停 Python 耗时 **145.4 秒**；同进程顺序 + 有界 CQT 缓存实测 **23.5 秒（6.18× 提速，4 位小数完全一致）**。
- **大批量从零建谱基线**：另一段全量建谱记录含 483 次写入、39 次 GP8 重启，仅重启就耗时 ~450 秒。

---

## 三、给未来功能留下的 5 层扩展接口

| 层级 | 位置 | 扩展方式 | 当前状态 |
| :--- | :--- | :--- | :--- |
| **1. RVA 偏移表** | `src/slices/gp8_rva_8_1_5_31.h` | 新增 GP8 `8.1.5.31` 函数 RVA 与签名 | 已备齐 `v0.25` 双谱表/建删轨/调弦/Capo 静态逆向回执 |
| **2. C++ 功能切片** | `src/slices/*.inl` | 按子系统新增 `.inl`（如 `gp8_track_staff.inl`），不在主文件继续堆积 | `gp8_snapshot_diff` / `gp8_documents` / `gp8_save_undo` / `gp8_mix_rse` / `gp8_stylesheet` / `gp8_ui_window` 6 切片已独立 |
| **3. Named Pipe 命令** | `src/Gp8HandM25.cpp` 底部路由 | 平铺 `cmd == "..."` 新增正式命令（保持 `test_*` 隔离） | 含单窗多标签、混音状态、样式热改及 `compact`/`lite`/`lint` 选项 |
| **4. MCP + SSOT 目录** | `mcp/gp8_tool_schemas.py`、`gp8_handlers_*.py`、`catalog/capabilities.registry.json` | 先登记目录，再接 Schema 与 handler，`catalog/check_catalog.py` 自动守门 | 39 Tools / 70 Implemented / 0 Planned |
| **5. 离线扒谱脚本链** | `skills/gp8-transcription/scripts/` | 纯 JSON/CLI 接口（`mir_probe.py`、`build_audit_slice.py`、`patch_compiler.py`），可独立插拔声学模型、批量 Runner 或 `.gp` 初稿生成器 | `mir_probe.py` 已补缺音/多音/截断检测与 `compare-batch` 缓存 |

### 已知两处紧耦合点（后续演进注意）
1. `src/Gp8HandM25.cpp` 中 `apply_edits` 的解析/执行/校验仍集中在单文件，且结构操作每个 wave 结束后会额外调用 `makeSnapshotEx(false)`；
2. `gp8_apply_edits` 顶层 `prop.edits` 内联了 61 个 op 规则，后续扩充至 80+ op 时应配合可选精简 Schema 模式。

---

## 四、已校准的优化与演进路线（`P0 → P3`）

> 原则：**先修验收正确性与执行可靠性，建立真实 Token/耗时基线，再系统降本提速；避免脱离实测盲目动 C++ 核心。**

| 优先级 | 任务 | 目标与最小验收标准 | 状态 |
| :--- | :--- | :--- | :--- |
| **P0-1** | 修复 `mir_probe.py compare` 漏音/多音/截断验收漏洞 + 补 `compare-batch` 有界 CQT 缓存 | 参考有声但 GP8 静音或截断必须判 `passed=false` 并入 `flagged_bars`；单进程缓存复现 6× 提速 | **已完成并单测通过** |
| **P0-2** | 正式版批处理执行器（`gp8_batch_runner.py`） | 取代临时脚本：整计划预检、持久化状态日志、首错即停、超时不盲重发、动态 Undo 检查点（取消重复重启）、原稿 SHA-256 守卫、可选导出+批量缓存 CQT 验收 | **已完成并单测通过** |
| **P1-1** | 建立主会话 + 子代理真实 Token/耗时账本 | 统计输入/缓存命中/输出 Token 与各阶段墙钟时间，作为降本基线 | 待推进 |
| **P1-2** | 紧凑补丁格式（审谱子代理无损压缩输出） | `gp8-compact-patches-1.0` 继承 `track/bar/voice` 与位置速记布局（100% 无损往返，体积缩减 60%–83%），`patch_compiler.py` 已原生支持编译与互转 | **已完成并单测通过** |
| **P1-3** | MCP 可选精简模式、目录精简与 C++ 局部增量快照 | 保留完整默认模式，新增 `--compact-schema` + `--toolset core`（66.4 KB → 13.2 KB，-80.1%，39 工具仍全放行）、目录工具 `compact=true`（-65%–90%）、C++ 原生 `response_mode="compact"` + 可扩展 `key=value` 管道选项 + `timing_ms` 剖析 + 安全局部增量快照（与全量快照 `rev3` 一致）、`gp8_get_score_summary(compact=true)`（-93%+）、`gp8_read_bars` `fields`/`omit_defaults`（-75%–93%）及 `mir_probe.py probe-batch` | **已完成并单测/真机验证通过** |
| **P1-4** | `v0.24.3` 单窗多标签、多音色槽、样式热改及二轮架构/Token/速度优化 | 拆出 `gp8_documents.inl` / `gp8_save_undo.inl` / `gp8_stylesheet.inl` 与 `scripts/common-launch.ps1`；复合 `doc_state`（3→1 IPC，`lite` 22.8→1.0 ms 提速 23×）；原生 `score_summary(compact, include_lint)`（100.8→6.9 KB，-93.1%）；`set_stylesheet` compact -35.8% 且 no-op 4.9× 加速；全套 193 离线单测 + 52 项真机回归（11+17+16+8）全绿 | **已完成并单测/真机验证通过** |
| **P2** | 新歌/大段空白：GP8 模板 + GPIF 直生成 `.gp` 初稿（16 小节原型） | 仅用于从零建谱，验证打开→保存→重开→导出 WAV 完整往返；已有复杂谱继续走 MCP 原生编辑 | 待推进 |
| **P2+** | `v0.25.0` 乐谱能力扩展 | 接入已逆向的轨道增删/复制/交换、调弦/Capo、双谱表（Grand Staff） | 按需排期 |
| **P3** | C++ 局部快照优化 & 主文件拆分 | 先补分项耗时剖析再决定局部快照方案；纯重构提交与功能开发隔离 | 暂缓 |
