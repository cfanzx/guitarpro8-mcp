# task-49 报告：能力目录 v1 集成进 live MCP server

日期：2026-12-17
工作目录：`hand\m25\catalog\` + `hand\m25\mcp\`
状态：**完成**；未启动/杀 GP8，未改原始 `.gp`/fixture；server 备份保留。

## 0. 变更结果

| 项 | 集成前 | 集成后 |
|---|---|---|
| `mcp\gp8_mcp_server.py` | 0.10.0，91,659 B，sha256 `20EC4A120B8ABA88B50E116CA425C0AB75F3F60A6ECCEA54B6EC534577A07DC0` | **0.10.1**，93,415 B，sha256 `581C9D0D92A1B1C4F6E168FACBA9BE881916FFD43A05FDCDC7A871FC04E0BA5B` |
| 备份 | — | `mcp\gp8_mcp_server.py.bak-catalog-v1-20261217-171230`（91,659 B，sha256 `20EC4A12…`） |
| MCP 工具数 | 15 | **17**（+ `gp8_list_capabilities`、`gp8_describe_capability`，均 readOnlyHint=true） |
| `gp8_apply_edits` edits op enum | 含 `seh`/`seh_after_end` 共 11 | 9 个已注册 op（set_fret/set_note/add_note/delete_note/replace_note/set_rhythm/set_dots/add_drum/add_midi） |
| `gp8_apply_edits` structure_ops enum | 含 `seh`/`sleep` 共 4 | 2 个（create_beat/remove_beat） |
| registry baseline | server 0.10.0 / 69135988… | server 0.10.1 / 581C9D0D…（`capabilities.registry.json` 已同步） |

集成命令与结果：

```
python catalog\patch\apply_catalog_patch.py --write
  steps: import 块, TOOLS.extend + schema sync, _READONLY_TOOLS update,
         _ALLOWED_ARGS update, _validate_arguments catalog 工具校验,
         gp8_apply_edits 目录预校验, tool_call catalog 分发
  applied to ...mcp\gp8_mcp_server.py
  backup: ...mcp\gp8_mcp_server.py.bak-catalog-v1-20261217-171230
python catalog\patch\apply_catalog_patch.py --check   -> True (7/7 blocks)
python -m py_compile mcp\gp8_mcp_server.py             -> exit 0
```

随后把 `SERVER_VERSION` 从 `"0.10.0"` 改为 `"0.10.1"`（仅版本号），并同步 registry baseline 的版本/sha。集成脚本的 7 个 marker 块见 `patch\apply_catalog_patch.py`。

## 1. 校验结果

| 检查 | 结果 | 证据 |
|---|---|---|
| `check_catalog.py` | **0 error / 0 warning / 2 info**；server 0.10.1，ops edit=9 struct=2，uses_catalog=True | `results\check_catalog.txt` |
| `test_catalog.py` | **33 tests OK**（含 server 0.10.1 parity） | `results\test_catalog.txt` |
| `patch\verify_integration.py` | **PASS（18 项）**；live server 已含 7 块、编译、import 0.10.1、17 工具、enum 9/2、catalog 调用、bend/seh/越界 fret 拒绝、未知参数拒绝 | `results\integration-patch-test.txt` |
| 独立验收 `tests\m3a\test_catalog_v1.py`（输出到临时 report） | **31 PASS / 0 WARN / 0 FAIL / 2 INFO** | `results\independent-acceptance.txt` |
| live MCP HTTP（server 0.10.1，无 GP8） | **17 工具**；见 §2 | `results\live-mcp-evidence.json` |

## 2. live MCP 证据（http://127.0.0.1:53125/mcp，无 GP8 实例）

流程：`initialize` → `notifications/initialized` → `tools/list` → `tools/call`。server 启动日志：`gp8-m25-mcp 0.10.1 listening on http://127.0.0.1:53125/mcp (pid=28420)`；`serverInfo {name: gp8-m25-mcp, version: 0.10.1}`。

`tools/list`（17）：

```
gp8_get_score_summary, gp8_read_bars, gp8_get_changes, gp8_ping, gp8_list_windows,
gp8_dump_tree, gp8_status, gp8_stack_state, gp8_get_cursor_state, gp8_version_gate,
gp8_get_document_state, gp8_apply_edits, gp8_undo, gp8_redo, gp8_backup,
gp8_list_capabilities, gp8_describe_capability
```

关键调用结果（原始见 `results\live-mcp-evidence.json`）：

- `gp8_list_capabilities {}` → `ok=true, count=11`；ids: set_fret, set_note, add_note, delete_note, replace_note, set_rhythm, set_dots, add_drum, add_midi, create_beat, remove_beat。
- `gp8_list_capabilities {"category":"note"}` → `count=5`。
- `gp8_describe_capability {"id":"add_midi"}` → `ok=true, id=add_midi, implemented=true, binding.op=add_midi, binding.pipe_token=addmidi, binding.dll_kind=8`；payload 顶层含 id/params/known_quirks/readback_fields/...（扁平）。
- `gp8_describe_capability {"id":"no_such_capability_xyz"}` → `isError=true, ok=false, error=unknown_capability`。
- `gp8_describe_capability {"id":"bend"}` → `ok=true, implemented=false, executable=false, binding=null`（planned 不可执行）。
- `gp8_apply_edits` 发送 `{"op":"bend"}` → RPC error `-32602`，message `Invalid params: edits[0]: op 'bend' is not registered in the capability catalog (...)`。
- `gp8_apply_edits` 发送 `{"op":"seh"}` → `-32602` unregistered_op；`seh_after_end` 同。
- structure_ops 发送 `{"op":"sleep"}` → `-32602`，message `Invalid params: structure_ops[0]: op 'sleep' is not registered in the capability catalog (registered structure_ops ops: create_beat, remove_beat)`。
- `gp8_list_capabilities {"bogus":1}` → `-32602 unknown argument(s) for gp8_list_capabilities: bogus`。
- catalog 工具 annotations 均为 `{readOnlyHint:true, destructiveHint:false, idempotentHint:true, openWorldHint:false}`。
- `gp8_apply_edits` schema enum：edits 9 项（不含 seh/seh_after_end/bend）；structure_ops 2 项（create_beat/remove_beat，不含 seh/sleep）。

## 3. 运行状态 / 收尾

- 本次为验证启动的 MCP server（手动后台 job，pid 28420）已停止；`mcp\mcp-server.json` 已由 `stop-mcp-server.ps1` 标记 `listening:false`（pid 文件为旧 pid 45756，下一次 `start-mcp-server.ps1` 会自动清理死 pid 并写新状态）。
- 未启动 GP8（`Get-Process GuitarPro` 空）；未杀任何已有进程；未触发任何写谱操作。
- 未覆盖 m2/m25 历史报告；只更新/追加了本目录产物、`mcp\gp8_mcp_server.py`（备份见上）、`mcp` 自己的运行日志/状态（`mcp-server-log.jsonl` 追加、`mcp-server.out.log`/`err.log` 由启动脚本按既有行为轮换）。

## 4. 未验证项

1. **需要 GP8 的路径未验证**：合法 `gp8_apply_edits` 请求本次只验证到参数层（构造 pipe command 用离线/无 GP8 调用）；没有 GP8 实例，未实际写入/读回，也未验证 server 启动时 GP8 未运行的 write 流程。`bend`/`seh` 等拒绝发生在参数层，不依赖 GP8。
2. **旧测试流程的 seh/sleep**：集成后测试 DLL 流程若要走 `seh`/`seh_after_end`/`sleep`，需在启动 MCP 前设 `GP8_MCP_ALLOW_TEST_OPS=1`；默认被目录预校验拒绝（这是集成预期：测试触发器不对外暴露）。生产 DLL 本来就拒绝它们。
3. **server 后续变更**：若 m2-core 继续改 `gp8_mcp_server.py`，需重跑 `check_catalog.py`（baseline hash/版本）与 `test_catalog.py` parity；若 server 版本/哈希再变，更新 `capabilities.registry.json` baseline 并重跑 `verify_integration.py`。
4. **`tools/list` 依赖 server 运行**：本次临时 server 已停；后续验收需由 lead 用 `start-mcp-server.ps1` 启动（不需要 GP8 即可 tools/list + catalog 调用）。

## 5. task-52 追加：读上下文 MCP 文档同步与 baseline

日期：2026-12-17 17:25
状态：**完成**；只改 server 文档/版本号与 catalog baseline，不改 C++ 行为/原稿，未启动 GP8。

### 5.1 变更

| 项 | task-49 后 | task-52 后 |
|---|---|---|
| `mcp\gp8_mcp_server.py` | 0.10.1，93,415 B，sha 581C9D0D… | **0.10.2**，98,103 B，sha **1ACCDC596C5617493A3B0D267FE2CACBF995377AA9531D926060464891E2836E** |
| `Gp8HandM25.dll` | m25-0.7.0（本目录未改） | **m25-0.8.0**（m2-core task-50 构建；472,576 B，sha **50CC5AB9433F440ADA1FD8542051C050F74C28EB29741BA6AED1FB5F665ED6C4**，ABI 0x00040800） |
| registry baseline | server 0.10.1 / DLL 0.7.0 | **server 0.10.2 / DLL m25-0.8.0（含 dll_sha256）** |
| MCP 工具数 | 17 | 17（未变） |
| op enum | edits 9 / structure 2 | edits 9 / structure 2（未变） |

### 5.2 文档更新（按 `read-context-report.md` §4）

- `SERVER_INSTRUCTIONS`：DLL 版本 m25-0.8.0；rev3 扩展（per-bar timeSignature/keySignature/section/flags + tempoOk/tempoAutomations；旧 M3a rev3 值过时）；读上下文（tempoAutomations/每 bar tempo/tempoChangesInBar/timeSignature/keySignature/section/hasAnacrusis/hasFreeTime/barDurationMismatch）；get_changes 的 `bar_field_changed`（timeSignature/keySignature/section/hasAnacrusis/hasFreeTime）与 documentScope `tempoAutomations`；`bar_duration_mismatch` warning；cursorPosition/selection；unsupportedFields 变化（tempo/timeSignature/keySignature/sections/selection 已移出，新增 tempoPositionUnits/lastUserSelection）；备份 full_file/降级 disk_file_only。
- `gp8_get_score_summary`：补 rev3、tempoAutomations/tempoOk/tempoDetail、sections、barDurationMismatch{count,issues[]}、masterBars[] 每 bar 上下文字段；注明 tempo 来自只读 automation 探针（不调用 tempoValue/tempoManager）。
- `gp8_read_bars`：补顶层 tempoAutomations/sections/tempoOk/tempoDetail 与每 bar tempo/tempoChangesInBar/timeSignature/keySignature/section/hasAnacrusis/hasFreeTime/flagsOk/barDurationMismatch{mismatch,exempt,voices[]}；selection 改由 gp8_get_cursor_state 读取（含 cursorPosition/selection）。
- `gp8_get_cursor_state`：补 `cursorPosition{...}` 与 `selection{valid,base,extent,lower,upper,selectionModes,isMultiSelection,isMultiVoice,isMultiTrack,isMultiBar,isSingleBeat,isPlaceholder,hasAnyBeat,isFullRange,isSorted,note(null)}`；保留 selectionRestored=false。
- `gp8_apply_edits`：补 `bar_duration_mismatch` warning（只告警不拒写；freeTime 豁免；anacrusis 可短不可长；baseline triplet 小节可能告警）；备份描述改为 full_file 默认/降级 disk_file_only；rev3/hidden_fields_in_revision:true 保留并明确。
- `gp8_get_changes`：补 bar_field_changed 的 timeSignature/keySignature/section/hasAnacrusis/hasFreeTime 与 documentScope tempoAutomations。
- SERVER_VERSION：0.10.1 → **0.10.2**。

### 5.3 验证

| 检查 | 结果 | 证据 |
|---|---|---|
| `py_compile` | exit 0 | — |
| `check_catalog.py` | **0 error / 0 warning / 2 info**（server 0.10.2，uses_catalog=True） | `results\check_catalog.txt` |
| `test_catalog.py` | **33 tests OK**（server 0.10.2 parity） | `results\test_catalog.txt` |
| `verify_integration.py` | **PASS（18 项）** | `results\integration-patch-test.txt` |
| 独立验收 `tests\m3a\test_catalog_v1.py` | **31 PASS / 0 WARN / 0 FAIL / 2 INFO** | `results\independent-acceptance.txt` |
| live MCP（无 GP8，临时 server 后已停） | **17 工具**；serverInfo 0.10.2；instructions/描述关键字齐全；edits enum 9/structure enum 2；catalog count=11；describe add_midi ok；bend/seh -32602 | `results\task52-live-mcp.json` |

live 关键字检查：`initialize.instructions` 含 `m25-0.8.0`/`tempoAutomations`/`bar_duration_mismatch`/`cursorPosition`；`gp8_get_score_summary` 描述含 tempoAutomations/timeSignature/keySignature/section/barDurationMismatch/rev3；`gp8_read_bars` 含 tempoAutomations/timeSignature/keySignature/barDurationMismatch/cursorPosition/selection；`gp8_get_cursor_state` 含 cursorPosition/selection/selectionRestored=false；`gp8_apply_edits` 含 bar_duration_mismatch/hidden_fields_in_revision:true/full_file/rev3；`gp8_get_changes` 含 timeSignature/keySignature/hasAnacrusis/tempoAutomations。

### 5.4 未验证 / 限制（task-52 追加）

1. 需要 GP8 的读上下文/写入路径未在 task-52 验证（未启动 GP8）；本任务只做文档/版本/基线同步与无 GP8 的 MCP tools/list/参数层检查。读上下文字段数据本身由 m2-core/read-context-report 动态实测，不在本次重测。
2. server 若再被 m2-core 修改，hash/版本会漂移；需重跑 `check_catalog.py`、`test_catalog.py` 并同步 registry baseline。
3. 本次仅更新描述字符串与版本号，未改 op 校验/C++ 行为；op enum 仍 9/2、工具数仍 17。
4. 验证用临时 MCP server 已停止，端口 53125 无监听；`mcp-server.json` 的 pid 仍为旧启动 pid（listening:false），下次 `start-mcp-server.ps1` 会清理死 pid。
