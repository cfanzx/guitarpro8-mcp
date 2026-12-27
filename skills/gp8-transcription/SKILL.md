---
name: gp8-transcription
description: >-
  Guitar Pro 8 MCP (v0.24.1+) 官方配套扒谱、审谱与精修工作流 Skill。覆盖精简 MCP 模式
  （--compact-schema / --toolset core / compact 响应与字段投影）、原稿隔离与 SHA256 校验、
  紧凑补丁格式（gp8-compact-patches-1.0）、gp8_batch_runner.py 正式批处理执行器、
  单轨/区间无头 WAV 导出与 mir_probe.py compare-batch 批量缓存 CQT 残差验收。
  Use for 扒谱、审谱、精修谱、校对乐谱、GP8 打谱.
---

# Guitar Pro 8 MCP — 配套扒谱与审谱精修指南

> 语言 / Language：**中文** | [English](SKILL.en.md)

本 Skill 是 **Guitar Pro 8 MCP（`v0.24.1+`）** 的官方配套能力包，提供一套可复现、低 Token 消耗的制谱与校对标准流程，适用于**已有 `.gp` 乐谱的系统校对**与**空白小节的从零扒谱**。

---

## 0. 核心安全与协议铁律（所有场景必守）

1. **原稿零污染**：
   - 严禁直接修改原始 `.gp` 文件。开始前记录原稿 SHA256，复制到工作副本（如 `*-v2.gp`）上操作，保存后断言原稿 SHA256 未变。
2. **GP8 进程、精简 MCP 模式与 Undo 栈卫生**：
   - **低 Token 服务端启动建议**：启动 MCP 服务时推荐加 `--compact-schema --toolset core`（或 `mcp/start-mcp-server.ps1 -CompactSchema -Toolset core`），可将初始工具菜单从 ~61.5 KB 压至 ~12.9 KB（仍兼容调用全部 38 个工具）。
   - **精简读写约定**：
     - 查总览默认传 `gp8_get_score_summary(compact=true)`（从 ~90–130 KB 压至 ~1.5–3 KB）；
     - 读小节按需传 `gp8_read_bars(..., fields=["rhythm","notes","techniques"], omit_defaults=true)`；
     - 写谱默认传 `gp8_apply_edits(..., response_mode="compact")`（保留 `new_revision`/`newRevision`、`undo_remaining`、`warnings` 与备份信息，失败时自动保留完整报错）。
   - 若 `GuitarPro.exe` 已在运行，通过 `gp8_get_score_summary(compact=true)` / `gp8_attach` 复用当前会话，不要重复调用 `gp8_open`。
   - 批量写谱一律使用 `gp8_batch_runner.py` 托管动态 Undo 检查点（GP8 原生上限 **69 步**），不要手写临时写谱循环脚本。
   - 手动执行 `gp8_reopen` 后同步更新 `newDocumentId`、`newRevision`（兼容 `new_revision`）与 `workingCopyPath`。
3. **GP8 MCP 制谱避坑规范**：
   - **空白小节（0 拍）**：必须先通过 `structure_ops` 执行 `create_beat`（而非旧名 `insert_beat`）建拍再写音符。
   - **Pass-1 / Pass-2 拆批**：Pass-1 写音高与时值；演奏技巧（`slide`、`tie`、`bend`、`hammer_on_pull_off`、`vibrato` 必带 `mode: "slight"|"wide"`、`palm_mute`、`let_ring`）放 Pass-2，确保目标音符已存在。
   - **跨小节 `tie`**：凡 `to.bar != bar` 的跨小节延音线，必须拆入独立 Pass-2 批次，并扩展 `target_scope.bar_from` / `bar_to` 覆盖起止小节。
   - **弦乐轨 vs 非弦乐轨**：
     - 弦乐轨（吉他、贝斯）：优先使用 1-based `stringNumber`；
     - 非弦乐轨（钢琴、风琴、主唱/和声）：使用 0-based `string`（`stringCount - stringNumber`）。
   - **歌词（`set_lyrics`）**：只传 `{op, track, line, bar_offset, text}`（可选 `visible`），严禁传入 `bar` 字段；向后半段补写歌词时使用新的 `line` 编号，避免覆盖前段歌词。
   - **RSE 力度杂音陷阱**：贝斯或清音吉他误标 `FF` / `FFF` 时，GP8 RSE 可能触发打品/杂音采样层，导致音高正确但声学对比分数骤降；体检时应顺手排查异常高力度点。
   - **鼓轨 MIDI 规范检查**：终稿前扫描鼓轨 XML，确认全部音符落在目标鼓组的合法 MIDI 映射内。

---

## 1. 推荐的 Agent 角色分工（模型无关）

- **主控/执行者（轻量快速模型）**：负责执行 CLI 脚本、音频探针、JSON 切片、`patch_compiler.py` 编译、`gp8_batch_runner.py` 批处理写入、`gp8_export_wav` 导出与 `mir_probe.py compare-batch` 残差比对。单次会话建议聚焦 30–50 小节。
- **分轨审谱员（强推理子代理，最多 3 路并行）**：按音轨分组（如：主唱/歌词、贝斯/鼓组、吉他/键盘），仅接收**裁剪后的紧凑切片**，将详报与 **`gp8-compact-patches-1.0` 紧凑补丁 JSON** 写入临时目录，向主控回复 ≤ 10 行的精简摘要。

---

## 2. 模式 A — 已有乐谱校对与精修（漏斗式 4 步闭环）

适合已有草稿或半成品 `.gp`，需要快速定位薄弱小节并精准修复的场景：

### Step 1：单轨 WAV 导出 + 活跃小节 CQT 体检（0 大模型 Token）
1. 调用 `gp8_export_wav` 按轨分段无头导出单轨 WAV（零污染原谱 Solo/Mute）：
   ```json
   {
     "document_id": "<doc_id>",
     "output_path": "<scratch>/audit_wav/track5_b1_47.wav",
     "bar_from": 1,
     "bar_to": 47,
     "track": 5,
     "overwrite": true,
     "ensure_parent": true
   }
   ```
   检查返回的 `rms`，确认非静音（空轨应为 `0.0`）。
2. 用 `mir_probe.py compare-batch` 单进程批量跑多轨/多区间 CQT 对比（内置有界 CQT 缓存，较逐轨启停提速 ~6×，并自动检出漏音/多音/截断）：
   ```bash
   ${GP8_MIR_PYTHON:-python} <skill-dir>/scripts/mir_probe.py compare-batch \
     --manifest "<scratch>/audit/compare_manifest.json" \
     --cache-mb 128 --out "<scratch>/audit/cqt_summary.json"
   ```
   `compare_manifest.json` 最小格式（支持传数组或 `{"jobs":[...]}`）：
   ```json
   {"jobs":[{"id":"t5_b1_47","ref":"<stem.wav>","gp_wav":"<scratch>/audit_wav/track5_b1_47.wav","bpm":120,"offset":0.0,"bar_from":1,"bar_to":47,"threshold":0.72,"out":"<scratch>/audit/cqt_track5.json"}]}
   ```
   （单条快速排查也可继续用 `mir_probe.py compare --ref ... --gp-wav ...`。）
   **按活跃小节（有音符）**统计均值与 P10，并核查 `missing_bars`/`extra_bars`/`truncated_bars` 与 XML 卫生（鼓 MIDI 集合、歌词行偏移、`FF/FFF` 异常力度、拍长溢出）。

### Step 2：仅对异常区间跑探针与紧凑切片
1. 针对 Step 1 筛出的 `flagged_bars` 连续异常区间（前后各带 1 小节上下文）跑声学探针：
   ```bash
   ${GP8_MIR_PYTHON:-python} <skill-dir>/scripts/mir_probe.py probe \
     --audio "<stem.wav>" --role guitar --bpm 120 --offset 0.0 \
     --bar-from 75 --bar-to 92 --f0 \
     --out "<scratch>/prescreen/guitar_b75_92.json"
   ```
   - 鼓轨加 `--no-basic-pitch`（按需先用鼓拆件工具拆五件套）；
   - **过载吉他 / 高密度 Solo 必查规则**：分轨模型常切碎失真主音并把音符漏进 `other`（其他）分轨。此类区间必须同时对**原曲混音**与 **`other` 分轨**跑探针，三路交叉核对。
2. 用纯标准库脚本 `build_audit_slice.py` 生成 `<100 KB` 紧凑切片（直接从 `.gp` XML 读取含休止拍的精确 0-based `bi` 拍表）：
   ```bash
   python <skill-dir>/scripts/build_audit_slice.py \
     --gp "<working_copy.gp>" --track 2 --bar-from 75 --bar-to 92 \
     --probe "<scratch>/prescreen/guitar_b75_92.json" \
     --out "<scratch>/prescreen/slice_t2_b75_92.json"
   ```
3. 并行派发最多 3 路分轨审谱子代理，产出 `<group>_report.md` 与 **`gp8-compact-patches-1.0` 紧凑补丁 JSON**（比展开格式缩减 60%–83% 输出 Token，100% 无损）：
   ```json
   {
     "schema": "gp8-compact-patches-1.0",
     "defaults": {"staff": 1, "voice": 1},
     "tracks": {
       "2": {
         "75": [["set_fret", 0, 3, 5], ["add_note", 1, 2, 7, {"dead": true}]]
       }
     }
   }
   ```
   **位置速记表**（末尾均可追加 `{...}` 合并额外字段；未列出的操作如 `vibrato`/`bend`/`set_lyrics`/`set_chord` 直接用标准对象写法，仍自动继承 `defaults`/`track`/`bar`）：
   - `set_fret` / `add_note` / `set_note`：`[op, beat, stringNumber, fret]`
   - `delete_note` / `dead_note` / `palm_mute` / `tie`：`[op, beat, stringNumber]`
   - `slide`：`["slide", beat, stringNumber, type]`
   - `add_midi` / `add_drum` / `delete_drum`：`[op, beat, midi]`
   - `set_rhythm`：`["set_rhythm", beat, duration]`；`set_dynamic`：`["set_dynamic", beat, dynamic]`
   - `clear_beat` / `create_beat` / `remove_beat`：`[op, beat]`

### Step 3：补丁编译与 `gp8_batch_runner.py` 托管写入
1. 使用 `patch_compiler.py`（纯标准库，原生兼容标准补丁与 `gp8-compact-patches-1.0`）编译计划（传 `--no-static-checkpoints` 把检查点交给执行器动态控制，避免重复重启）：
   ```bash
   python <skill-dir>/scripts/patch_compiler.py \
     --inputs "<scratch>/audit/vox_patches.json" "<scratch>/audit/rhythm_patches.json" "<scratch>/audit/harmony_patches.json" \
     --track-meta "<scratch>/prescreen/track_meta.json" \
     --out "<scratch>/audit/compiled_plan.json" \
     --bars-per-batch 8 --no-static-checkpoints
   ```
   - 编译器自动过滤 `set_lyrics` 白名单字段、拦截非弦乐轨误用 `stringNumber`、折叠 `add_note + dead_note`、将跨小节 `tie` 拆到独立 Pass-2 批次。
2. 用正式版 `gp8_batch_runner.py` 执行编译计划（默认开启 `--response-mode compact`，内置整计划预检、持久化日志、首错即停、超时不盲重发、动态 Undo 检查点与原稿 SHA256 守卫，并可附带 `--verify-manifest` 自动导出+批量复测）：
   ```bash
   python <skill-dir>/scripts/gp8_batch_runner.py \
     --plan "<scratch>/audit/compiled_plan.json" \
     --journal "<scratch>/audit/run.journal.jsonl" \
     --original-gp "<original.gp>" \
     --track-meta "<scratch>/prescreen/track_meta.json" \
     --response-mode compact \
     --report "<scratch>/audit/run_report.json"
   ```
   - **断点续传与超时恢复**：修复原因后加 `--resume` 跳过已提交批次；若遇超时退出（`exit=3`），先在 GP8 核对该批是否已落盘，再加 `--resume --ack-unknown-batch <BATCH_ID>=committed|not_applied` 继续（绝不盲重发）。
   - **可选自动验收清单（`--verify-manifest`）**：`{"items":[{"track":5,"ref":"<stem.wav>","gp_wav":"<out.wav>","bpm":120,"bar_from":1,"bar_to":47}]}`，执行器会先调 `gp8_export_wav` 再自动跑 `mir_probe.py compare-batch`。

### Step 4：二次批量 CQT 复测与可选 DAW A/B 终听
1. 对修订轨道重跑 `gp8_export_wav` + `mir_probe.py compare-batch`（或在 `gp8_batch_runner.py` 直接挂 `--verify-manifest`），输出修复前/后 CQT 对比表。
2. 保存工作副本并验证原稿 SHA256 未变。
3. **人耳终听边界**：自动探针 + 大模型审校通常能稳拿 **80–85%** 的质量（结构、和弦、贝斯律动、鼓件规范、主唱/和声与歌词、明显错音与虚构伴奏清理）；最后 **10–15%**（重失真揉弦/推弦细节、现场抢拍微律动）建议把单轨 WAV 导入 DAW 做左右声道 A/B 试听手修。

---

## 3. 模式 B — 空白小节从零扒谱

面向空白段落从零记谱时，按 30–50 小节分段直接从 **Step 2** 启动（注意在 `structure_ops` 中通过 `create_beat` 预建拍），再依次完成 **Step 3** 与 **Step 4** 验收闭环。
