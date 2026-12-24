# task-45 报告：GP8 能力目录 v1（SSOT registry + list/describe + verify_args）

日期：2026-12-17
工作目录：`hand\m25\catalog\`
状态：**完成**（模块/注册表/schema/测试/静态检查/集成 patch/文档）；task-49 已集成 patch，task-52 已同步读上下文 MCP 文档与 baseline；**task-58 已把 13 个剩余技巧类 planned 骨架（接口/函数/说明）加入 registry（catalog 1.2.0：36 implemented / 18 planned）**；**未启动 GP8**，未改原始 `.gp`/fixture。详见 `catalog-integration-report.md` 与 `scaffold-report.md`。

## 0. 产物

| 文件 | 大小 | SHA256（前16） | 说明 |
|---|---|---|---|
| `capabilities.registry.json` | 见 `results\file-hashes.txt` | 见 `results\file-hashes.txt` | **SSOT**：catalog 1.2.0；**36 implemented + 18 planned**（结构 5 + 技巧骨架 13）；baseline server 0.12.0 / DLL m25-0.10.0 |
| `capability.schema.json` | 见 `results\file-hashes.txt` | 见 `results\file-hashes.txt` | 注册表 JSON Schema（draft 2020-12；task-58 新增 planned 技巧 future_*/source_rva/blocker/references 约束） |
| `gp8_catalog.py` | 24,180 B | 53B73611585AA520 | list/describe/verify_args/整请求校验/CLI |
| `gp8_catalog_mcp.py` | 9,165 B | 006D4EEDF759D819 | MCP 工具定义 + 分发 + schema 同步 + 预校验 |
| `check_catalog.py` | 18,025 B | A5C45EA12FD814C4 | 静态 SSOT 检查（schema/测试绑定/server 同步） |
| `test_catalog.py` | 25,865 B | E0870B89B8AABBCE | 33 个单元测试（unittest） |
| `patch\apply_catalog_patch.py` | 8,191 B | 20D51F6780369DAD | 锚点匹配、幂等、默认 dry-run 的集成脚本 |
| `patch\verify_integration.py` | 7,173 B | CA1CA1FCDE48D2F2 | 临时副本打 patch→编译→import→调工具自检 |
| `patch\gp8_mcp_server.catalog-v1.patch` | 4,262 B | 29F00C7951E112E6 | 对 server 0.10.0（sha 69135988…）的参考 unified diff；实际用 `apply_catalog_patch.py` 锚点应用到 0.10.1 |
| `README.md` | 9,841 B | 7D896DA20D636C02 | 使用说明/集成步骤/扩展流程/限制（task-52 后已更新 baseline/集成状态） |
| `catalog-integration-report.md` | 11,856 B | A60DD33209B4E646 | task-49 集成报告 + task-52 读上下文文档同步/基线追加（server 0.10.2、工具数 17、live 证据、未验证项） |
| `results\` | — | — | `test_catalog.txt`、`check_catalog.txt`、`integration-patch-test.txt`、`independent-acceptance.txt`、`live-mcp-evidence.json`、`task52-live-mcp.json`、`file-hashes.txt` |

基线采集时间：2026-12-17 17:25 左右（task-52 文档同步后）。当前 live `gp8_mcp_server.py`：**0.10.2**，sha256 `1ACCDC596C5617493A3B0D267FE2CACBF995377AA9531D926060464891E2836E`（文件大小 98,103 B）；DLL **m25-0.8.0**（472,576 B，sha256 `50CC5AB9…D6C4`，ABI 0x00040800，由 m2-core task-50 构建，本任务未改 C++）。集成前备份 `gp8_mcp_server.py.bak-catalog-v1-20261217-171230`（91,659 B，sha256 `20EC4A12…`）。

## 1. 设计

### 1.1 单一真相源（SSOT）

- `capabilities.registry.json` 是唯一能力清单；`list_capabilities` / `describe_capability` / `verify_args` / MCP 工具 schema 的 op 枚举全部从它派生，无重复硬编码。
- 注册表分 `capabilities`（可执行，全部 `implemented=true`）与 `planned`（技巧占位，全部 `implemented=false`、`executable=false`、`binding=null`、`tests=[]`、`examples=[]`）。两组 id 全局唯一，`planned` 不进入默认列表与工具 schema。
- JSON Schema 强制 implemented 条目必须有 `binding`、至少 1 条 `tests`、至少 1 个 `examples`；planned 条目必须不可执行、无绑定/测试/示例。

### 1.2 每条能力的字段

`id, category, title, summary, implemented, status, executable, version, target_level(note|beat|bar), applicable_track_types, requires_existing_beat, params(type/unit/range/enum/default), param_constraints, tolerated_extra_fields, clear_mode{kind,how,op?}, mutual_exclusions, readback_fields, response_fields, known_quirks, binding{mcp_tool,array,op,pipe_token,dll_kind,dll_ref}, examples[{title,args,expect}], tests[{file,name,kind}], planned_note(仅 planned)`。

分类：`note`(5) / `beat`(2) / `drum`(1) / `pitch`(1) / `structure`(2) / `technique`(6 planned) / `bar`(2 planned) / `context`(3 planned)。

### 1.3 查询与校验接口（`gp8_catalog.py`）

- `list_capabilities(filters=None, include_planned=None, implemented_only=None)` → `{ok, catalog_version, filters, count, available_categories, capabilities[]}`；filters 支持 `category/target_level/track_type/query/include_planned`。默认 11 个 implemented；`include_planned=True` 或 `implemented_only=False` 返回 22 个（planned 仍 `executable=false`）；`implemented_only=True` 为默认显式别名。`track_type` 匹配具体轨型或 `any`。
- `describe_capability(id)` → 扁平完整说明书：顶层保留能力全部字段并加 `ok=true`、`catalog_version`、`capability_id`、`capability`（同内容嵌套副本）；未知 id 抛 `CatalogError(unknown_capability)`。
- `verify_args(capability_id, args)` → `{ok, capability_id, op, binding, errors[], warnings[], ignored_fields[], normalized}`。`op` 可省略（按能力补全），给出则必须等于绑定 op；planned 返回 `not_implemented`；未知 id 返回 `unknown_capability`；未知字段/类型/范围/枚举/二选一/禁止字段均有结构化错误码。
- `find_unregistered_ops(args, allow_test_ops=None)` / `validate_apply_edits_request(args)` / `validate_apply_edits_request_or_raise(args)`：整请求逐条校验 edits[]/structure_ops[]。`seh/seh_after_end/sleep` 故意不注册，默认 `unregistered_op`；测试 DLL 流程可设 `GP8_MCP_ALLOW_TEST_OPS=1` 放行。
- CLI：`python gp8_catalog.py list|describe|verify|info`。

### 1.4 校验与 server 的 parity

`verify_args` 镜像 `_build_apply_edits_args` 的传输层行为（MCP 0.9.0 与 0.10.0 的 op 映射/允许键/范围一致）：
- legacy note op（set_fret/set_note/add_note/delete_note/replace_note）必须 `stringNumber` XOR `string` + `fret`（0..48）；note 下标；stringNumber 1..64；string 0..32；`set_fret`/`delete_note` 的弦品匹配由 DLL 侧再校验（`string_mismatch`/`note_value_mismatch`）。
- `add_note` 的 note 只能省略或 -1；`add_drum` 只接受 midi + articulation(-1..10000，默认 -1)；`add_midi` 只接受 midi + accidental(-3..2，默认 -3)；`set_rhythm` 只接受 rhythm 枚举；`set_dots` 只接受 dots 0..3；`create_beat` 要 rhythm、dots 默认 0；`remove_beat` 不得带 rhythm/dots。
- legacy op 的 `rhythm/dots`、set_rhythm 的 note/string/stringNumber/fret/dots、set_dots 的 note/string/stringNumber/fret/rhythm 是 server 接受但 DLL 忽略的“容忍字段”：verify 通过但报 `ignored_field` 且不进入 normalized；`midi/articulation/accidental` 对非 add_* 一律拒绝。
- `test_catalog.py::ServerParityTests` 以 registry examples、容忍字段、全部负例逐条对比 server 的 `_build_apply_edits_args`（当前 0.10.0 通过；server 不可导入时 skip）。

### 1.5 MCP 集成层（`gp8_catalog_mcp.py`）

- 两个只读工具：
  - `gp8_list_capabilities`：参数 `category, target_level, track_type, query, include_planned`。
  - `gp8_describe_capability`：参数 `id`（必填）。
  - 均 `annotations.readOnlyHint=true, destructiveHint=false, idempotentHint=true, openWorldHint=false`。
- `sync_apply_edits_schema(tools)`：把 `gp8_apply_edits` 的 `edits[].op` 枚举替换为 registry 的 9 个已注册 edit op，`structure_ops[].op` 枚举替换为 `create_beat/remove_beat`（去掉 `seh/seh_after_end/sleep`）。
- `validate_apply_edits_request_or_raise(args)`：被 patch 插到 `_validate_arguments` 的 `gp8_apply_edits` 分支，在构造 pipe 命令前做 SSOT 预校验（未注册/测试 op/参数错误 → `RpcError(-32602)`，零写入）。
- 集成 patch（7 个 marker 块）：import 模块（支持 `GP8_CATALOG_DIR` 覆盖）、`TOOLS.extend`+schema 同步、`_READONLY_TOOLS` 更新、`_ALLOWED_ARGS` 更新、catalog 工具参数校验、apply_edits 目录预校验、`tool_call` 分发。脚本锚点匹配、幂等（7/7 块）、默认 dry-run、`--write` 自动备份，`--check` 校验。**未对 live server 执行。**

## 2. 覆盖表

### 2.1 implemented（11）

| id | 分类/层级 | 适用轨 | binding（array/op/pipe token/dll kind） | 关键读回字段 | 测试绑定 |
|---|---|---|---|---|---|
| `set_fret` | note/note | 有音高（guitar/bass/piano/vocal/other_pitched） | edits / set_fret / fret / kind 0 | notes[].fret/midi/string*、beats[].dynamicRaw | `test_set_fret_contract` |
| `set_note` | note/note | 有音高 | edits / set_note / setnote / kind 0或3 | notes[].midi/string*/fret/tie*、dynamicRaw | `test_set_note_contract` |
| `add_note` | note/note | 有音高 | edits / add_note / add / kind 2 | notes[].midi/string*/fret/velocity/… | `test_add_note_contract` |
| `delete_note` | note/note | 有音高 | edits / delete_note / del / kind 1 | notes.length、beats[].rest/dynamicRaw | `test_delete_note_contract` |
| `replace_note` | note/note | 有音高 | edits / replace_note / replace / kind 6 | notes[].*（新音符，tie 清空） | `test_replace_note_contract` |
| `set_rhythm` | beat/beat | any | edits / set_rhythm / setrhythm / kind 4 | beats[].rhythm/rhythmRaw/dots/tuplet/duration | `test_set_rhythm_contract` |
| `set_dots` | beat/beat | any | edits / set_dots / setdots / kind 5 | beats[].dots/duration/rhythm | `test_set_dots_contract` |
| `add_drum` | drum/note | drum | edits / add_drum / adddrum / kind 7 | notes[].instrumentArticulation/elementIndex/midi、resultingMidi | `test_add_drum_contract` |
| `add_midi` | pitch/note | 有音高 | edits / add_midi / addmidi / kind 8 | notes[].midi/stringIndex/stringNumber/fret/accidental | `test_add_midi_contract` |
| `create_beat` | structure/beat | any | structure_ops / create_beat / createbeat / — | 新拍 rhythm/dots/dynamicRaw=9/ottaviaRaw=0/soundIndex=0 | `test_create_beat_contract` |
| `remove_beat` | structure/beat | any | structure_ops / remove_beat / removebeat / — | beat 数 -1、前后拍、undo 可恢复 | `test_remove_beat_contract` |

每条能力都有至少 1 个示例（示例通过 `verify_args` 并被 server 接受）与 1 个负例集（`INVALID`，逐条与 server parity 对比）。测试绑定由 `check_catalog.py` 验证函数存在且函数体引用 capability id。

### 2.2 planned（11，不可执行）

`bend`、`slide`、`hammer_on_pull_off`、`palm_mute`、`dead_note`、`tie`、`add_bars`、`remove_bars`、`set_tempo`、`set_time_signature`、`set_key_signature`。

- `bend` 参数形状按 Gemini 第七轮：`mode`(bend/bend_release/pre_bend/pre_bend_release/hold) + `semitones`（0..12，浮点）+ `points[{pos_pct 0..100, semitones}]`；仅占位，GP8 API/枚举未核（task-46）。
- `add_bars/remove_bars` 注明 MCP 0.9.0 明确 Not supported；`set_tempo/time_signature/key_signature` 说明读侧未返回、写 API 未核（task-47）。
- 全部 `verify_args` 返回 `not_implemented`，不进入 list 默认结果与工具 schema。

### 2.3 known_quirks 关键来源（已按 M3a 更新）

- 基础来源：`step2-report.md` §2–§8、`mcp\gp8_mcp_server.py` 0.9.0/0.10.0 的 `_build_apply_edits_args`/schem、`src\Gp8HandM25.cpp`（EditPlan kind 0–8、placeholder 拒绝、structure 预检/后置检查、string/fret 匹配校验、line 5055/5078/5478、后备常量）。
- M3a 更新（当前 baseline 0.10.0/m25-0.7.0）：
  - 隐藏字段**已纳入 rev3 revision 哈希**（server 描述 `hidden_fields_in_revision:true`；DLL `gp8m1-rev3`/`rev3-*`），不再是“未入哈希”。
  - 写前备份默认 `full_file`（`IDocument::saveToFile` 内存 ZIP 快照），失败时降级 `disk_file_only` 并 warning；不再写“只到 disk_file_only”。
  - expected_revision 仍必须等于当前修订（现在 `rev3-*`）；protect 非空仍 fail-closed。
- tuplet 组保护：源码静态 grep 未见写前拦截；registry 的 create/remove/set_rhythm quirks 明确标注 Gemini 第七轮风险（M3a 待清），未声称已实现。
- 未启动 GP8 重跑任何写入；所有 quirk 均标注为源码/报告/服务端描述依据。

## 3. 验证证据

| 检查 | 命令 | 结果 |
|---|---|---|
| 单元测试 | `python catalog\test_catalog.py` | **33 tests OK**（含 Registry/Contract/ApplyRequest/MCP/ServerParity；server 0.10.2 parity 通过）→ `results\test_catalog.txt` |
| 静态 SSOT 检查 | `python catalog\check_catalog.py` | **0 error / 0 warning / 2 info**（server 0.10.2，uses_catalog=True）→ `results\check_catalog.txt` |
| 集成离线/实盘自检 | `python catalog\patch\verify_integration.py` | **PASS**（18 项）：live server 已含 7 块 marker、编译、import（0.10.2）、工具注册 17 个、catalog 工具 readOnly、edits enum 9/structure enum 2、list/describe/unknown 调用、valid apply 构造 pipe 命令、bend/seh/越界 fret 拒绝、catalog 未知参数拒绝 → `results\integration-patch-test.txt` |
| 独立验收（m2-tests `test_catalog_v1.py` 当前版，输出到临时 report） | `python tests\m3a\test_catalog_v1.py --root hand\m25 --report %TEMP%\catalog-accept-task52.json` | **31 PASS / 0 WARN / 0 FAIL / 2 INFO** → `results\independent-acceptance.txt` |
| live MCP（task-49，server 0.10.1，无 GP8） | `POST http://127.0.0.1:53125/mcp`：initialize → tools/list → tools/call | **17 工具**；catalog 工具 readOnly；edits enum 9 个、structure enum 2 个；list count=11、category note=5；describe add_midi ok、unknown error；bend/seh/seh_after_end/sleep 全部 **-32602** → `results\live-mcp-evidence.json` |
| live MCP（task-52，server 0.10.2，无 GP8） | 同上，另抓 description/instructions 关键字 | **17 工具**；serverInfo 0.10.2；instructions 含 m25-0.8.0/tempoAutomations/bar_duration_mismatch/cursorPosition；summary/read_bars/cursor_state/apply_edits/get_changes 描述含新字段；edits enum 9 个、structure enum 2 个；list count=11；describe add_midi ok；bend/seh **-32602** → `results\task52-live-mcp.json` |
| server 集成后状态 | `Get-FileHash mcp\gp8_mcp_server.py` | `1ACCDC59…`（task-52 baseline 一致）、`SERVER_VERSION 0.10.2`；备份 `gp8_mcp_server.py.bak-catalog-v1-20261217-171230`（20EC4A12…） |

说明：独立验收脚本在 17:03 首轮运行曾发现 `describe_capability` 返回包装结构（`{ok,capability:{...}}`）导致 CAT_describe FAIL、缺少 `implemented_only` 关键字导致 filter WARN；已改为扁平返回（顶层 id + `capability` 副本）并加 `implemented_only` 参数，当前版已通过。m2-tests 的验收脚本自身也已修正为不递归执行自身。**task-49 已完成 server 集成**：见 `catalog-integration-report.md`。

## 4. 集成步骤（task-49 已执行；保留供回滚/重装）

```powershell
cd <REPO_ROOT>
python catalog\patch\apply_catalog_patch.py            # dry-run，看 diff
python catalog\patch\apply_catalog_patch.py --write    # 写 server（自动备份 .bak-catalog-v1-<ts>）
python catalog\patch\apply_catalog_patch.py --check    # 7/7 blocks
python -m py_compile mcp\gp8_mcp_server.py
python catalog\patch\verify_integration.py             # 离线自检（不碰 live server）
```

task-49 已应用并验证：备份 `gp8_mcp_server.py.bak-catalog-v1-20261217-171230`；server 升 `0.10.1`；tools/list 17 工具；未启动 GP8。之后如需重启 gp8 MCP server 使用 `start-mcp-server.ps1`（tools/list 与 catalog 调用不需要 GP8；真正读写谱面才需要 GP8+注入 DLL）。

## 5. 未验证 / 限制

1. **未启动 GP8**：未跑真实写入/读回；现有行为描述来自 report/MCP 描述/源码静态核对；task-49 的 live MCP 证据只覆盖 initialize/tools/list/catalog 调用/参数拒绝（都在 pipe 之前）。
2. **需要 GP8 的路径未在 task-49 验证**：gp8_apply_edits 的合法请求（通过预校验后发往 pipe）本次没有 GP8 实例，未实际写入/读回；`bend`/`seh` 等拒绝在参数层发生（零写入），不依赖 GP8。
3. **baseline**：server 0.10.1 sha 581C9D0D…、DLL m25-0.7.0 ABI 0x00040700（17:14 观测）；m2-core 再改 server 时 hash/版本变化会让 `check_catalog.py` WARN，需重跑 parity 并同步 baseline。
4. **planned 参数未核实**：bend 的预设/points 形状来自 Gemini 第七轮裁决，不是从 GP8 API 实测；其余 planned 条目只有占位说明。
5. **known_quirks 中未动态验证项**：Step2 报告已列的 `sound_selection_dependent/out_of_scope_change/beat_shared/cursor_capture_failed` 等未动态触发项仍按报告标为源码审阅/未验证；本目录没有新增动态证据。
6. **基线**：task-52 后 server 0.10.2 sha 1ACCDC59…、DLL m25-0.8.0 sha 50CC5AB9…D6C4 ABI 0x00040800（17:25 观测）；m2-core 再改 server/DLL 时 `check_catalog.py` 会 WARN，需重跑 parity 并同步 baseline。
7. 无 git 操作；未修改原始 `.gp`、fixture、`src\Gp8HandM25.cpp`；task-49 应用 catalog patch，task-52 仅更新 `mcp\gp8_mcp_server.py` 的工具描述/SERVER_INSTRUCTIONS/版本号与 catalog baseline/报告。

## 6. task-58 追加：剩余技巧类 planned 骨架（接口/函数/说明）

- **catalog 1.2.0**：`capabilities` 仍 36（task-53/56 的 34 edits + 2 structure）；`planned` 从 5 增至 **18**：结构/上下文 5 项保持不动，新增 **13 个技巧类 skeleton**。
- 新增 13：`harmonic`、`tremolo_picking`、`dead_slapped`（G1/G2 blocked）；`trill`、`whammy`、`grace_notes`（G3 未做）；`pick_stroke_pattern`、`pick_stroke_default_pattern`、`arpeggio_pattern`、`brush_pattern`、`golpe_pattern`、`wah_pattern`、`bass_attack_pattern`（G4 pattern）。
- 每个新条目：`implemented=false`、`executable=false`、`binding=null`、`tests=[]`、`examples=[]`；`category=technique`；含 `target_level`、`applicable_track_types`、`params`、`clear_mode`、`mutual_exclusions`、`readback_fields`、`known_quirks`、`planned_note`，以及新增字段 `future_implementation`/`future_function`/`source_rva`/`blocker`/`references`。
- schema：允许以上 5 个 future 字段；对 `implemented=false + category=technique` 强制要求 5 字段 + `planned_note` + `source_rva`/`references` 非空 + `params` 非空。
- check_catalog：新增 technique-planned 骨架约束（future 字段非空、source_rva 格式 `0x…`、references 非空、params 非空、planned_note 非空、verify_args 返回 not_implemented），并检查 planned id 不在 server `_EDIT_OP_MAP`/structure op 中。
- test_catalog：计数更新为 36 implemented / 18 planned / include_planned 54 / technique include_planned 38；新增 `test_planned_technique_scaffold` 验证 13 个骨架字段、默认 list 不暴露、include_planned 可见且不可执行、verify_args=not_implemented；**41 tests OK**。
- 未加 G5（sustain_pedal/auto_brush/let_ring_throughout/palm_mute_intensity 等）；未改结构 5 项；未实现任何 GP8 写入、未改 C++、未启动 GP8。
- 未知参数：harmonic 的 `Harmonic::Fret` 数值；tremolo_picking 的 rational 音符值/GPIF 语义；trill 两个 uint 的 fret/speed；whammy 7-float 曲线/WhammyExtend；grace_notes 的 grace Beat 结构；G4 全部 vector<enum>/bool 语义；均在各条目 `blocker`/`known_quirks` 标出。
- 证据与升级说明：`scaffold-report.md`；Astra/开发者升级流程见 README「扩展流程（planned → implemented）」。
- 验证（无 GP8）：`check_catalog.py` 0 error / 0 warning（server 0.12.0，36 implemented / 18 planned）；`test_catalog.py` 41 tests OK；`py_compile` 全部通过；结果见 `results\`。
