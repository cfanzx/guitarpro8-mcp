---
name: gp8-transcription
description: >-
  Guitar Pro 8 MCP (v0.24.1+) 官方配套扒谱、审谱与精修工作流 Skill。覆盖原稿隔离与
  SHA256 校验、合批补丁编译与 Undo 检查点、单轨/区间无头 WAV 导出、可选声学探针与逐小节
  CQT 残差验收及 DAW A/B 终听。Use for 扒谱、审谱、精修谱、校对乐谱、GP8 打谱.
---

# Guitar Pro 8 MCP — 配套扒谱与审谱精修指南

> 语言 / Language：**中文** | [English](SKILL.en.md)

本 Skill 是 **Guitar Pro 8 MCP（`v0.24.1+`）** 的官方配套能力包，提供一套可复现、低 Token 消耗的制谱与校对标准流程，适用于**已有 `.gp` 乐谱的系统校对**与**空白小节的从零扒谱**。

---

## 0. 核心安全与协议铁律（所有场景必守）

1. **原稿零污染**：
   - 严禁直接修改原始 `.gp` 文件。开始前记录原稿 SHA256，复制到工作副本（如 `*-v2.gp`）上操作，保存后断言原稿 SHA256 未变。
2. **GP8 进程与 Undo 栈卫生**：
   - 若 `GuitarPro.exe` 已在运行，通过 `gp8_get_score_summary` / `gp8_attach` 复用当前会话，不要重复调用 `gp8_open`。
   - 每次写入后检查 `gp8_apply_edits` 返回的 `undo_remaining` / `undo_low_warning`。GP8 原生 Undo 上限为 **69 步**，每累计约 **45 步**执行一次 `gp8_save` → `gp8_reopen` 检查点。
   - `gp8_reopen` 后同步更新 `newDocumentId`、`newRevision`（同时兼容 `new_revision`）与 `workingCopyPath`。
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

- **主控/执行者（轻量快速模型）**：负责执行 CLI 脚本、音频探针、JSON 切片、`patch_compiler.py` 编译、`gp8_apply_edits` 写入、`gp8_export_wav` 导出与 CQT 残差比对。单次会话建议聚焦 30–50 小节。
- **分轨审谱员（强推理子代理，最多 3 路并行）**：按音轨分组（如：主唱/歌词、贝斯/鼓组、吉他/键盘），仅接收**裁剪后的紧凑切片**，将详报与补丁 JSON 写入临时目录，向主控回复 ≤ 10 行的精简摘要。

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
2. 与对应参考分轨跑逐小节 CQT 余弦相似度：
   ```bash
   ${GP8_MIR_PYTHON:-python} <skill-dir>/scripts/mir_probe.py compare \
     --ref "<stem.wav>" --gp-wav "<scratch>/audit_wav/track5_b1_47.wav" \
     --bpm 120 --offset 0.0 --bar-from 1 --bar-to 47 --threshold 0.72 \
     --out "<scratch>/audit/cqt_track5.json"
   ```
   **按活跃小节（有音符）**统计均值与 P10，避免空小节拉低分数造成误判；同时检查 XML 卫生（鼓 MIDI 集合、歌词行偏移、`FF/FFF` 异常力度、拍长溢出）。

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
3. 并行派发最多 3 路分轨审谱子代理，产出 `<group>_report.md` 与 `<group>_patches.json`。

### Step 3：补丁编译与合批写入
使用 `patch_compiler.py`（纯 Python 标准库）校验、折叠并按 Undo 预算分批：
```bash
python <skill-dir>/scripts/patch_compiler.py \
  --inputs "<scratch>/audit/vox_patches.json" "<scratch>/audit/rhythm_patches.json" "<scratch>/audit/harmony_patches.json" \
  --out "<scratch>/audit/compiled_plan.json" \
  --bars-per-batch 8 --undo-checkpoint 45
```
- 可选传 `--track-meta <track_meta.json>`，在写入前拦截非弦乐轨误用 `stringNumber`；
- 编译器自动过滤 `set_lyrics` 白名单字段、折叠 `add_note + dead_note`、将跨小节 `tie` 拆到独立 Pass-2 批次；
- 按编译计划顺序执行 `gp8_apply_edits` 与 `save_and_restart_gp8` 检查点。

### Step 4：二次 CQT 复测与可选 DAW A/B 终听
1. 对修订轨道重跑 `gp8_export_wav` + `mir_probe.py compare`，输出修复前/后 CQT 对比表。
2. 保存工作副本并验证原稿 SHA256 未变。
3. **人耳终听边界**：自动探针 + 大模型审校通常能稳拿 **80–85%** 的质量（结构、和弦、贝斯律动、鼓件规范、主唱/和声与歌词、明显错音与虚构伴奏清理）；最后 **10–15%**（重失真揉弦/推弦细节、现场抢拍微律动）建议把单轨 WAV 导入 DAW 做左右声道 A/B 试听手修。

---

## 3. 模式 B — 空白小节从零扒谱

面向空白段落从零记谱时，按 30–50 小节分段直接从 **Step 2** 启动（注意在 `structure_ops` 中通过 `create_beat` 预建拍），再依次完成 **Step 3** 与 **Step 4** 验收闭环。
