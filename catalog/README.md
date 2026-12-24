# GP8 能力目录 v1（hand\m25\catalog）

单一真相源（SSOT）：`capabilities.registry.json`。同一份注册表驱动
`gp8_list_capabilities` / `gp8_describe_capability` 的描述、`verify_args` 的参数校验、
以及 `gp8_apply_edits` 的 op 枚举（集成 patch 应用后生效）。

不依赖 GP8、不启动任何进程；本目录不改 `mcp\gp8_mcp_server.py`（只交付可集成 patch）。

## 文件

| 文件 | 作用 |
|---|---|
| `capabilities.registry.json` | **SSOT**：36 个 implemented 能力 + 18 个 planned（5 结构/上下文 + 13 技巧骨架）；含版本、约定、baseline。 |
| `capability.schema.json` | 注册表 JSON Schema（draft 2020-12；`check_catalog.py` 内置子集校验器）。 |
| `gp8_catalog.py` | 读取/查询/校验：`load_registry`、`list_capabilities`、`describe_capability`、`verify_args`、`validate_apply_edits_request`、`find_unregistered_ops`；也可当 CLI 用。 |
| `gp8_catalog_mcp.py` | MCP 集成层：`CATALOG_TOOLS`（两个只读工具）、参数校验、工具分发、`sync_apply_edits_schema`、apply_edits 预校验。不 import server，无循环依赖。 |
| `check_catalog.py` | 静态 SSOT 检查（schema、测试绑定、server op/参数同步；未应用集成时只报 WARN）。 |
| `test_catalog.py` | 单元测试（unittest，41 个；含 server 参数校验 parity 测试，可选跳过）。 |
| `patch/apply_catalog_patch.py` | **推荐的集成方式**：锚点匹配、幂等、默认 dry-run；`--write` 才改 server 并备份。 |
| `patch/verify_integration.py` | 在临时副本上打 patch→编译→import→调工具/预校验，不碰 live server、不碰 GP8。 |
| `patch/gp8_mcp_server.catalog-v1.patch` | 对 server 0.10.0 的参考 unified diff（m2-core 并行改动时易过期，优先用脚本）。 |
| `results/` | 测试/检查原始输出。 |
| `catalog-report.md` | task-45 交付报告（覆盖表、证据、未验证项）。 |

## 注册表字段

每条能力固定字段（schema 强制）：

- `id`（与 op 同名）、`category`、`title`、`summary`、`version`
- `implemented`、`status`（implemented/planned）、`executable`
- `target_level`（`note` / `beat` / `bar`）、`applicable_track_types`（`guitar,bass,piano,vocal,drum,other_pitched,unpitched,any`）
- `requires_existing_beat`
- `params`：每项 `{name,type,required,minimum,maximum,enum,default,unit,description}`（planned 可用 array/object）
- `param_constraints`：`one_of_required`（stringNumber/string 二选一）、`forbidden_if_present`（remove_beat 禁 rhythm/dots）
- `tolerated_extra_fields`：server 接受但 DLL 忽略的字段（set_rhythm/set_dots/legacy 的少量字段）
- `clear_mode`：`{kind, how, op?}`（overwrite/delete/replace/set_zero/remove/self/unknown）
- `mutual_exclusions`：字段二选一、鼓轨 op 互斥、同拍同 element/同弦/同 MIDI 冲突
- `readback_fields`：`notes[]/beats[]/bars[]/summary.` 路径，用于写后读回
- `response_fields`：apply 响应里可核对的字段
- `known_quirks`：实测/源码行为（中文）
- `binding`：`{mcp_tool, array(edits|structure_ops), op, pipe_token, dll_kind, dll_ref}`；planned 为 `null`
- `examples`：`[{title, args, expect}]`（implemented 至少 1 条；planned 必须为空）
- `tests`：`[{file, name, kind}]`（implemented 至少 1 条；静态检查会确认函数存在且引用该 id）
- `planned_note`（planned 专用）
- planned **技巧**骨架（schema 对 `category=technique` 的 planned 强制要求）：
  - `future_implementation`：未来接入方式/需补齐的实现步骤（字符串）
  - `future_function`：未来负责的 GP8 函数/命令/vtable（模块 + RVA/签名，字符串）
  - `source_rva`：GPCore RVA 列表（`0x` 十六进制字符串数组）
  - `blocker`：当前阻塞原因/待校准参数（字符串）
  - `references`：依据的盘点/报告/章节（字符串数组）
  - 这些字段仅表示“接口/对应函数/说明”，不表示已实现；`binding` 仍必须为 `null`、`executable=false`。

## 覆盖

implemented（36，全部绑定到 `gp8_apply_edits` 已注册 op：34 个 edits op + 2 个 structure ops）：
- 基础/结构（11）：`set_fret`、`set_note`、`add_note`、`delete_note`、`replace_note`、`set_rhythm`、`set_dots`、`add_drum`、`add_midi`、`create_beat`、`remove_beat`。
- 技巧（25，task-53/56 增量）：`bend`、`slide`、`hammer_on_pull_off`、`palm_mute`、`dead_note`、`tie`、`let_ring`、`tapping_right`、`tapping_left`、`ornament`、`vibrato`、`pick_stroke`、`golpe`、`fadding`、`wah`、`slashed`、`timer`、`slap`、`pop`、`wide_vibrato`、`beat_legato`、`pick_scrape`、`arpeggio`、`brush`、`rasgueado`。

planned（18，全部 `implemented=false`/`executable=false`/`binding=null`，`verify_args` 返回 `not_implemented`，不进入工具 schema）：
- 结构/上下文 5（保持现状，不在 task-58 范围）：`add_bars`、`remove_bars`、`set_tempo`、`set_time_signature`、`set_key_signature`。
- 技巧骨架 13（task-58；只留接口/函数/说明）：
  - G1/G2 blocked：`harmonic`、`tremolo_picking`、`dead_slapped`
  - G3 未做：`trill`、`whammy`、`grace_notes`
  - G4 pattern：`pick_stroke_pattern`、`pick_stroke_default_pattern`、`arpeggio_pattern`、`brush_pattern`、`golpe_pattern`、`wah_pattern`、`bass_attack_pattern`
  - 每个技巧骨架都带 `future_implementation`/`future_function`/`source_rva`/`blocker`/`references`/`planned_note`、`params`、`clear_mode`、`mutual_exclusions`、`readback_fields`、`known_quirks`；参数/枚举未确认处已在描述里标“待校准”。
- **不含 G5**（`sustain_pedal`/`auto_brush`/`let_ring_throughout`/`palm_mute_intensity` 等未加入），也不改结构 5 项。

测试专用 op `seh` / `seh_after_end` / `sleep` **故意不注册**：不暴露、默认拒绝。
测试 DLL 流程如需放行，在启动 MCP 前设 `GP8_MCP_ALLOW_TEST_OPS=1`。

## Python 用法

```python
import sys
sys.path.insert(0, r"<REPO_ROOT>\catalog")
import gp8_catalog as cat

cat.list_capabilities()                                  # 默认仅 implemented（36）
cat.list_capabilities({"category": "note"})              # 5
cat.list_capabilities({"track_type": "drum"})            # 含 add_drum 等鼓/any 轨能力
cat.list_capabilities(include_planned=True)              # 54（18 planned 仍 executable=false）
cat.list_capabilities({"category": "technique", "include_planned": True})  # 38（25 implemented + 13 技巧骨架）
cat.describe_capability("add_midi")                      # 扁平完整说明书（顶层 id/params/... + ok）
cat.describe_capability("harmonic")                      # planned 技巧：含 future_implementation/future_function/source_rva/blocker/references
cat.verify_args("add_midi", {"op": "add_midi", "track": 0, "staff": 1, "bar": 19,
                             "voice": 1, "beat": 4, "midi": 64, "accidental": -3})
cat.verify_args("harmonic", {"op": "harmonic"})          # ok=false, not_implemented
cat.validate_apply_edits_request({"edits": [...]})
cat.find_unregistered_ops({"edits": [{"op": "harmonic"}]})  # [{code:"unregistered_op", ...}]
```

`verify_args(capability_id, args)` 返回：

```json
{"ok": true, "capability_id": "add_midi", "op": "add_midi",
 "binding": {...}, "errors": [], "warnings": [],
 "ignored_fields": [], "normalized": {"op": "add_midi", "...": "默认值补齐"}}
```

- `op` 可省略（按 capability 隐式补全）；给出时必须等于 `binding.op`。
- 校验镜像 MCP 0.9.0/0.10.0 的 `_build_apply_edits_args` 行为（含 `delete_note` 必须匹配
  string/fret、`add_note` note 只能省略/-1、legacy op 容忍但忽略 rhythm/dots 等），
  由 `test_catalog.py::ServerParityTests` 对 examples 与负例逐条比对。
- 未知 id → `unknown_capability`；planned id → `not_implemented`；未知字段 → `unknown_field`。

## 集成到 MCP server（由 lead/m2-core 决定何时应用）

**task-49 已把本目录 patch 应用到 `mcp\gp8_mcp_server.py`，task-52 同步读上下文文档，当前 server 0.12.0（m2-core task-56 后仍保留 7 个 catalog marker 块；task-49 备份 `gp8_mcp_server.py.bak-catalog-v1-20261217-171230` 为当时快照）。** 若需回滚、重装或重新集成，按以下步骤：

1. 确认 server 改动已稳定，没有正在进行的编辑。
2. dry-run 看 diff：`python hand\m25\catalog\patch\apply_catalog_patch.py`
3. 应用（自动生成 `gp8_mcp_server.py.bak-catalog-v1-<ts>`）：
   `python hand\m25\catalog\patch\apply_catalog_patch.py --write`
4. 检查：`python ...\patch\apply_catalog_patch.py --check`（应显示 7/7 blocks）；
   `python -m py_compile hand\m25\mcp\gp8_mcp_server.py`
5. 离线验证：`python ...\patch\verify_integration.py`（先在临时副本上跑，不动 live）。
6. 重启 gp8 MCP server（不是重启 DSH；按现有 `start-mcp-server.ps1`/`stop-mcp-server.ps1` 由 lead 操作）。
7. 验收：
   - `tools/list` 多出 `gp8_list_capabilities`、`gp8_describe_capability`（readOnlyHint=true）；
   - `tools/call gp8_list_capabilities {}` → count 36（默认只含 implemented）；
   - `tools/call gp8_list_capabilities {"include_planned": true}` → count 54（含 18 planned，均 executable=false）；
   - `tools/call gp8_describe_capability {"id":"add_midi"}` → binding.op=add_midi；`{"id":"harmonic"}` → implemented=false/executable=false + future_function/source_rva/blocker/references；
   - `gp8_apply_edits` 的 `edits[].op` enum 为 34 个已注册 op（不含 planned 技巧与 test-only op），`structure_ops[].op` 只剩 create_beat/remove_beat；
   - 发送 `{"op":"harmonic"}` / `{"op":"trill"}` / `{"op":"seh"}` 的 edits → `-32602 Invalid params: ... unregistered_op`（零写入）。

patch 改动点（7 个 marker 块）：
1. import `gp8_catalog_mcp`（`GP8_CATALOG_DIR` 可覆盖目录，默认 `../catalog`）；
2. `TOOLS.extend(CATALOG_TOOLS)` + `sync_apply_edits_schema(TOOLS)`；
3. `_READONLY_TOOLS` 加入两个新工具；
4. `_ALLOWED_ARGS` 加入两个新工具的参数集；
5. `_validate_arguments` 校验 catalog 工具参数；
6. `_validate_arguments` 的 `gp8_apply_edits` 分支先做目录预校验；
7. `tool_call` 分发两个 catalog 工具。

## 扩展流程（planned → implemented；供 Astra/开发者）

planned 技巧条目就是“待实现接口”：`gp8_describe_capability(id)` 可直接看到
`future_implementation`（未来接入方式）、`future_function`（负责的 GP8 函数/命令/vtable，含 RVA）、
`source_rva`、`blocker`（当前阻塞/待校准项）、`references`、`params`（接口参数草稿）、
`clear_mode`/`mutual_exclusions`/`readback_fields`/`known_quirks`。

从骨架升级为可执行能力的步骤：

1. **读 skeleton + blocker + references**：例如 `harmonic` 的 blocker 是 `Harmonic::Fret` 数值未导出；`dead_slapped` 是高危（清空 notes）；pattern 类是 `std::vector<enum>` ABI/bool 语义未验证。先做必要的只读/动态实验校准参数与枚举；**未验证前不要把 `implemented` 置 true**。
2. **实现后端 op**：在 `mcp\gp8_mcp_server.py` 的 `_EDIT_OP_MAP`/schema 与 `src\Gp8HandM25.cpp` 增加 op/参数校验（或复用已有 wrapper），保证写→读回→undo→保存重开全链路；不改已实现 op 的语义。
3. **registry 升级**：把该条目从 `planned` 移到 `capabilities`（保持 id 与 op 同名），设
   `implemented=true`、`status=implemented`、`executable=true`，填 `binding`
   （`mcp_tool=gp8_apply_edits`、`array=edits`、`op=id`、`pipe_token=id`），补/校准
   `params`（类型/范围/枚举/默认）、`clear_mode`、`mutual_exclusions`、`readback_fields`、
   `known_quirks`，并至少提供 1 个 `examples`（参数通过 `verify_args` 且被 server 接受）。
   `future_implementation/future_function/source_rva/blocker/references` 可作为实现记录保留或移除；
   `planned_note` 可清空或写实现备注。
4. **测试绑定**：在 `test_catalog.py` 增加 `test_<id>_contract`（函数体必须引用 id 字符串）并在
   条目的 `tests` 字段绑定；`check_catalog.py` 会校验函数存在且引用 id。
5. **更新 baseline / catalog_version**：`capabilities.registry.json` 的 `baseline`
   （server 版本/sha256、DLL 版本/sha256/ABI）与 `catalog_version` 递增；README/catalog-report 同步。
6. **跑检查**：`python check_catalog.py`、`python test_catalog.py`、`python -m py_compile`；
   再跑 `patch\verify_integration.py`；重启 MCP server 后做真实 `tools/list`、`gp8_list_capabilities`
   （默认 36 / include_planned 54 会随升级变化）、`gp8_describe_capability` 与未注册 op 拒绝验收。

注意：
- schema 对 `capabilities[]` 强制 `binding` + `tests` + `examples`；对 `category=technique` 的
  `planned[]` 强制 `future_implementation`/`future_function`/`source_rva`/`blocker`/`references`/
  `planned_note` 与至少 1 个 `params`。结构 5 项（add_bars 等）保持原有字段，不需要 future_*。
- planned 仍然不进入默认 list、不进入 `gp8_apply_edits` op enum、`verify_args` 返回 `not_implemented`；
  只有完成上述步骤后才能 `executable=true`。

## 口径/限制

- baseline（task-58 时，registry 同步自 task-56）：server `0.12.0` sha256 `E300E763DABD009022C18D4F419CD0D1BAE35B4FE3F9039C5655A67D0A119512`、DLL `m25-0.10.0` sha256 `0F093BD2D0C96F8C0974283F8DC4A9A73B3D3530DC261E140CC063F1617A591D` ABI `0x00041000`。server/DLL 再变更后 `check_catalog.py` 会 WARN 基线漂移；此时重跑 parity 测试并更新 baseline。
- task-49 后 live server 已 import catalog：集成前 `CAT_ssot_server`/`CAT_mcp_integration` WARN 均已转 PASS；
  `gp8_apply_edits` schema 的 op enum 由 registry 驱动（34 edit ops / 2 structure ops），不再暴露测试 op（`seh` 等）或 planned 技巧。server 未运行时 `tools/list` 与 catalog 调用仍可用（不需要 GP8）；只有真正读写谱面的工具需要 GP8+注入 DLL。
- quirk 来源：`step2-report.md` §8、`mcp\gp8_mcp_server.py` 0.9.0–0.12.0、`src\Gp8HandM25.cpp`、`research\effects-inventory\effects-inventory.md`、`effects-batch2-report.md`、`research\techniques\techniques-plan.md`；没有在本任务内启动 GP8 重跑写入。
- task-58 的 13 个技巧 planned 仅有接口/函数/说明：`future_function`/`source_rva` 是未来实现依据（GPCore RVA，基址 `0x180000000`，运行期=模块基址+RVA）；`params`/枚举/单位多处未校准（见各 `blocker`），不代表已核实的 GP8 API；结构 5 项未改动。
