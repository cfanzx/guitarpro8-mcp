# task-58 报告：剩余技巧类 planned 骨架（只留接口/函数/说明）

日期：2026-12-17
工作目录：`hand\m25\catalog\`
状态：**完成**；仅修改 catalog（registry/schema/README/check/test/报告），未实现 GP8 写入、未改 C++、未改 server、未启动 GP8、未改原稿/fixture。

## 0. 结果概览

- catalog_version：**1.1.0 → 1.2.0**。
- implemented：**36**（未变；34 edits + 2 structure ops）。
- planned：**5 → 18**（+13 技巧骨架）。
  - 结构/上下文 5（保持现状，未改）：`add_bars`、`remove_bars`、`set_tempo`、`set_time_signature`、`set_key_signature`。
  - 新增 13 技巧骨架（全部 `implemented=false`/`executable=false`/`binding=null`/`tests=[]`/`examples=[]`）：
    - G1/G2 blocked：`harmonic`、`tremolo_picking`、`dead_slapped`
    - G3 未做：`trill`、`whammy`、`grace_notes`
    - G4 pattern：`pick_stroke_pattern`、`pick_stroke_default_pattern`、`arpeggio_pattern`、`brush_pattern`、`golpe_pattern`、`wah_pattern`、`bass_attack_pattern`
- **未加 G5**：`sustain_pedal`、`auto_brush`、`let_ring_throughout`、`palm_mute_intensity` 等未出现在 planned/capabilities。
- 默认 `list_capabilities()` 仍 36；`include_planned=True` 为 54；`category=technique, include_planned=True` 为 38（25 implemented + 13 skeleton）。
- planned 仍不进入 `gp8_apply_edits` op enum，`verify_args` 返回 `not_implemented`，未注册 op 被目录/MCP 拒绝。

## 1. 新增字段（planned 技巧专用）

每个 `category=technique` 的 planned 条目必须含：

| 字段 | 类型 | 含义 |
|---|---|---|
| `future_implementation` | string | 未来接入方式/需补齐的实现步骤（不改现在行为） |
| `future_function` | string | 未来负责的 GP8 函数/命令/vtable 与 RVA（GPCore 基址 0x180000000，运行期=模块基址+RVA） |
| `source_rva` | string[] | GPCore RVA 列表（`0x…` 十六进制）；schema/check 校验格式 |
| `blocker` | string | 当前阻塞原因/待校准参数 |
| `references` | string[] | 依据的盘点/报告/章节 |
| `planned_note` | string | 占位说明 + 升级指引 |

此外每个条目提供 `id/category/title/summary/target_level/applicable_track_types/requires_existing_beat/params/clear_mode/mutual_exclusions/readback_fields/response_fields/known_quirks`。`params` 是接口草稿；未确认处标“待校准/unknown”。

## 2. 13 个技巧骨架明细

| id | target | 负责函数（RVA，GPCore） | 阻塞/未知 | 主要互斥/清理 |
|---|---|---|---|---|
| `harmonic` | note | `setStringedNoteNaturalHarmonic` 0x1B3640；`setStringedNoteArtificialHarmonic` 0x1AF7F0；`unsetStringedNoteHarmonic` 0x1AF850 | `Harmonic::Fret` 数值未导出；Natural/Artificial 分支与清理未动态校准；读侧未输出 harmonicType/harmonicFret | dead/tapping/bend/vibrato 会清或改写 harmonic（待验证优先级） |
| `tremolo_picking` | beat | `setBeatTremolo` 0x145C40（cmd `SetBeatTremolo` vtable 0x70E718） | 需构造 `am::utils::rational`；`<Tremolo>%1%` 速度语义未校准 | 原生清 trill/Tapped/tie |
| `dead_slapped` | beat | `setBeatDeadSlapped` 0x134EE0（cmd vtable 0x70E160） | **高危**：true/false 都先 `Beat::setRest()` 清空 notes；undo/备份/空拍门禁未验证；音频引擎不解释 | 清空同拍全部 notes（破坏性） |
| `trill` | note | `setNoteTrill` 0x1AEA70（cmd vtable 0x7109D8） | 两个 uint（fret/speed）语义未定；trillMidi/trillFret 对应未校准 | tremolo/arpeggio、ornament、tapping 清 trill |
| `whammy` | beat | `setStringedBeatWhammyBar` 0x154CF0（cmd vtable 0x70EC20）；`setWhammyBarExtend` 0x2D4200 | 7-float `WhammyBarParam` 曲线映射、WhammyBar 类型 1..5、独立 WhammyExtend 未校准 | 与 wide_vibrato/bend 关系未验证 |
| `grace_notes` | beat | `setBeatGraceNotes` 0x13A260（cmd vtable 0x70E300，redo 0x13A080） | 只改已有 Beat graceType，不创建 grace 拍/音符；清 grace 会 setRhythm(16分)+propagate；结构步骤未验证 | 与 create_beat/set_rhythm 强耦合 |
| `pick_stroke_pattern` | beat | `setPickStrokePattern` 0x13F6C0 | `vector<PickStrokePattern>` ABI + bool 语义未验证；pattern 与单拍 PickStroke 优先级未定 | 单拍 pick_stroke 已实现；pattern 待测 |
| `pick_stroke_default_pattern` | beat | `setPickStrokeDefaultPattern` 0x13F670 | 默认 pattern 作用域/持久化/getter 未确认；bool 语义未验证 | — |
| `arpeggio_pattern` | beat | `setArpeggioPattern` 0x12F0F0 | ArpeggioPattern 枚举/长度/speed-delay 关系未导出；bool 语义未验证 | 单拍 arpeggio 清 brush/trill/tapping；pattern 优先级待验证 |
| `brush_pattern` | beat | `setBrushPattern` 0x1489E0 | BrushPattern 枚举/长度/与 relativeOffset 关系未验证 | 单拍 brush 清 arpeggio |
| `golpe_pattern` | beat | `setGolpePattern` 0x1396C0 | GolpePattern 长度/bool 语义未验证 | — |
| `wah_pattern` | beat | `setWahPattern` 0x1564C0 | WahPattern 长度/bool 语义未验证；仅记号，音频 Wah 需 RSE 效果链 | — |
| `bass_attack_pattern` | beat | `setBassAttackPattern` 0x1524E0（related `setStringedBeatBassAttack` 0x1525A0） | pattern 的 vector/bool 语义未验证；BassAttack 实测 0=Slapped,1=Popped,2=None（task-56） | slap/pop/tapping 原生互斥（pattern 待验证） |

`params` 草稿要点：harmonic（mode/ fret/ enabled/checked + 位置）；tremolo_picking（mode 音符值候选 + enabled）；dead_slapped（enabled）；trill（fret/speed 待校准）；whammy（mode/points/whammy_extend）；grace_notes（mode on_beat/before_beat/none）；pattern 类（`pattern` 数组或 `mode` 默认 pattern + enabled/checked + 位置）。所有未确认枚举在描述/`blocker` 中标注“待校准”。

## 3. schema / check / test 变更

- `capability.schema.json`：
  - capability 可选属性新增 `future_implementation`（string）、`future_function`（string）、`source_rva`（string[]，`^0x[0-9A-Fa-f]+$`）、`blocker`（string）、`references`（string[]）；
  - 新增 if/then：`implemented=false` 且 `category=technique` 时要求 `future_implementation/future_function/source_rva/blocker/references/planned_note` 且 `source_rva`/`references` ≥1、`params` ≥1；
  - 原有 planned 约束（implemented=false/executable=false/binding=null/tests=[]/examples=[]）不变。
- `check_catalog.py`：
  - 所有 planned 要求 `planned_note` 非空；
  - technique planned 额外检查 5 个 future 字段非空、`source_rva` 格式、`references` 非空、`params` 非空、`clear_mode` 对象；
  - `verify_args` 对每个 planned 返回 `not_implemented`；
  - server 同步检查新增：planned id 不得出现在 server `_EDIT_OP_MAP`/structure op 中（防止泄漏成可执行 op）。
- `gp8_catalog.py`：`list_capabilities` 的 concise item 对含 future 字段的条目附带 `future_function`/`source_rva`/`blocker`（implemented 条目不加），`include_planned` 可直接看到接口/函数/阻塞。
- `test_catalog.py`：
  - 计数：36 implemented / 18 planned / include_planned 54 / technique include_planned 38；
  - `test_planned_verify_not_implemented` 覆盖全部 18 个 planned；
  - 新增 `test_planned_technique_scaffold`：13 个 id、字段非空、`source_rva` 格式、`references`、`params`、`clear_mode`、默认 list 不暴露、include_planned 暴露且不可执行、describe 返回 future 字段、verify_args=not_implemented、find_unregistered_ops 命中 unregistered_op；
  - 明确断言 G5 四类未加入、结构 5 项仍在 planned；
  - **41 tests OK**。

## 4. 验证结果（无 GP8）

| 检查 | 结果 |
|---|---|
| `python check_catalog.py` | **0 error / 0 warning / 2 info**（36 implemented / 18 planned / 8 categories；server 0.12.0 edit=34 struct=2 uses_catalog=True） |
| `python test_catalog.py` | **41 tests OK** |
| `python -m py_compile catalog\*.py mcp\gp8_mcp_server.py` | exit 0 |
| `python patch\verify_integration.py` | PASS（server/catalog 集成未破坏；工具仍 17、enum 仍 34/2） |
| `gp8_catalog.py` 查询 | 默认 list 36；include_planned 54；technique include_planned 38；`describe_capability("harmonic")` 含 future 字段；`verify_args("harmonic",...)` → not_implemented |

证据：`results\check_catalog.txt`、`results\test_catalog.txt`、`results\integration-patch-test.txt`、`results\file-hashes.txt`。

## 5. 后续如何升级（Astra/开发者）

1. 读 `gp8_describe_capability(id)`：看 `future_implementation`/`future_function`/`source_rva`/`blocker`/`references`/`params`/`clear_mode`/`mutual_exclusions`/`readback_fields`/`known_quirks`。
2. 按 blocker 做动态校准实验（如 Harmonic::Fret 数值、trill 两个 uint、pattern vector/bool、grace 结构步骤）；**未验证前不标 implemented**。
3. 在 `src\Gp8HandM25.cpp` 与 `mcp\gp8_mcp_server.py` 增加 op/参数校验（不改已有 op 语义）；保证写→读回→undo→保存重开闭环。
4. 把 registry 条目从 `planned` 移入 `capabilities`：设 `implemented=true/status=implemented/executable=true`，填 `binding`（`mcp_tool=gp8_apply_edits`、`array=edits`、`op=id`、`pipe_token=id`），补 examples/readback_fields/tests；`future_*`/`blocker`/`references` 可保留作实现记录或移除。
5. 在 `test_catalog.py` 增加绑定测试（函数体引用 id）；更新 baseline（server 版本/sha、DLL 版本/sha/ABI）与 catalog_version。
6. 跑 check/test/py_compile/verify_integration；重启 MCP server 后做 tools/list、list（36/54）、describe 与未注册 op 拒绝验收。
7. 详细步骤见 `README.md`「扩展流程（planned → implemented；供 Astra/开发者）」。

## 6. 未验证 / 限制

1. **未实现任何写入**：13 个技巧全部不可执行；`binding=null`；不进入 op enum；未启动 GP8 做动态实验。
2. **参数/枚举未校准**：harmonic 的 `Harmonic::Fret`；tremolo_picking 的 rational 与 GPIF 语义；trill 的 fret/speed；whammy 的 7-float 曲线与 WhammyExtend；grace_notes 的结构步骤；G4 pattern 的 vector ABI/bool 语义/优先级。均在 `blocker`/`known_quirks` 标注。
3. **readback_fields 多为未来字段名**：harmonic/trill/whammy/grace/pattern 的读侧字段尚未实现，字段名按 getter/GPIF 盘点命名，实现时需校准并在 rev3/diff 中补齐。
4. **结构 5 项未改**：add_bars/remove_bars/set_tempo/set_time_signature/set_key_signature 保持原样（无 future_* 字段，schema 不要求）。
5. **未改 server/C++**：server 仍 0.12.0，op enum 仍 34/2；catalog 1.2.0 的 planned 变动不会改变 schema enum（sync 只取 implemented）。
6. 未改原稿/fixture；未启动/杀 GP8。
