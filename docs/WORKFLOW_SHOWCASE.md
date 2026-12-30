# 个人实战工作流分享：基于 GP8 MCP + 本地小模型 + DAW 的多轨扒谱闭环

> 语言 / Language：**中文** | [English](WORKFLOW_SHOWCASE.en.md)  
> **免责声明**：本文为作者个人的实战工作流与配置经验分享，仅供社区交流参考，**不属于 GP8 MCP 核心产品组成部分**。本仓库的核心交付物为 GP8 MCP 服务端、Native DLL 及可独立移植的配套 Skill（[`skills/gp8-transcription/`](../skills/gp8-transcription/SKILL.md)）。

---

## 一、为什么把“本地音频小模型 + 大模型 + GP8 MCP + DAW”串在一起？

在多轨乐队编曲的实战扒谱中，单一手段都有明显短板：
- **纯大模型看裸音频/粗略 MIDI**：要么上下文爆炸、Token 成本失控，要么丢掉推弦、滑音、闷音、泛音、声道渗漏等连续物理细节；
- **纯开源分轨/转谱模型**：面对高密度失真吉他 Solo 或复杂鼓组时容易切碎音符、把主音漏进“其他”分轨，也无法直接产出符合乐器物理把位（≤4 品跨度）的 Guitar Pro 乐谱。

在一首快节奏（~132 BPM）9 轨 J-Rock 乐队编曲的 98 小节两轮实测校对中，我将**本地 GPU 声学探针（0 大模型 Token）**、**多角色 LLM 审谱**、**GP8 MCP 单轨/局部无头 WAV 导出**与 **DAW 左右声道 A/B 终听**串成闭环，在保证听感质量的同时把 Token 消耗压低了 80% 以上。

---

## 二、整体架构与数据流

```text
参考分轨音频（+ 原曲混音）
        │
        ▼
【1. 本地 GPU MIR 探针层 —— 0 大模型 Token】
  • 音源分离 / 鼓组拆件（BS-RoFormer / DrumSep）
  • 复音候选音符与弯音提取（Spotify Basic Pitch）
  • 10ms 连续 F0 音高/推弦/滑音轨迹（torchfcpe）
  • 16 分音符槽位 RMS / Onset / 频谱质心 / 衰减比 / Mid-Side 声道差（librosa）
  • 可选词级歌词对拍（faster-whisper）
        │  仅针对异常区间（±1 小节）裁剪为 <100 KB 紧凑切片 JSON
        ▼
【2. 多角色大模型层】
  • 主控/执行模型（轻量高速）：负责 CLI、本地模型推理、切片、补丁编译、MCP 写入、WAV 导出
  • 分轨审谱子代理（强推理，最多 3 路并行）：
      - 主唱与歌词审谱员
      - 贝斯与鼓组审谱员
      - 吉他与键盘审谱员
        │  审谱子代理输出 gp8-compact-patches-1.0 紧凑补丁（输出 Token -60%~83%），经 patch_compiler.py 编译
        ▼
【3. GP8 MCP 制谱与验收层 —— v0.24.3（单窗多标签 + 原生精简 + 局部快照）】
  • 推荐启动 --compact-schema --toolset core（菜单仅 13.2 KB / ~3.3k tokens，39 工具全放行）
  • 同窗多标签（new_tab=true）、gp8_save(clear_undo=true) 保存清 69 步撤销栈免重启、include_lint 体检、gp8_set_stylesheet 原地改样式
  • 正式执行器 gp8_batch_runner.py 托管写入（response_mode="compact" ~250 tokens、局部快照 2.5 ms、首错即停）
  • 1~3 秒单轨/局部区间无头 WAV 导出（gp8_export_wav，零污染原谱 Solo/Mute）
        │  单进程有界缓存批量 CQT 对比（mir_probe.py compare-batch，提速 ~6×，自动检出漏音/多音/截断）
        ▼
【4. 人耳 + DAW A/B 终听层 —— 最后 10~15%】
  • 在 DAW（如 Cakewalk Sonar）中将原分轨（左声道）与 GP8 导出 WAV（右声道）对轨对比
  • 配合 Marker/选区 或开源插件 NeuralNote v2 VST3 人工微调极少数难点小节
```

---

## 三、实战踩坑与关键经验

1. **漏斗式筛查远胜“全曲硬塞”**：
   - 先用 `gp8_export_wav(bar_from, bar_to, track)` 秒级导出单轨 WAV，再用 `mir_probe.py compare-batch`（有界 CQT 缓存提速 ~6×）**仅按活跃（非空）小节**计算相似度并自动检出漏音/多音/截断，定位出异常区间。
   - 只对异常区间（±1 小节上下文）跑 `mir_probe.py probe-batch`（单进程复用 GPU 模型），并用 `build_audit_slice.py` 结合 `.gp` XML 里的精确 0-based 拍号索引压成 `<100 KB` 切片再喂给强推理子代理；子代理产出 `gp8-compact-patches-1.0` 紧凑补丁，交给 `patch_compiler.py` + `gp8_batch_runner.py` 托管落盘，准确率和成本收益比最高。
2. **过载吉他 Solo 必须“三路交叉探针”**：
   - 实测 16 小节失真 Solo 中，纯吉他分轨仅检出 38 段 F0 轨迹，而**原曲混音**检出 **62 段（+63%）**，且有 **29 段**被分轨模型误切进了“其他（other）”分轨。遇到高密度失真 Solo 时，必须同时跑原曲混音与 `other` 分轨交叉核对。
3. **GP8 RSE 力度杂音陷阱**：
   - 实测贝斯轨某两小节音高完全正确，但 CQT 相似度偏低，排查发现首拍误标为 `FF` 触发了 GP8 RSE 高力度打品/杂音采样层；改为 `MF` 后，单小节 CQT 相似度直接飙升 **`+0.10` 至 `+0.175`**。
4. **诚实划定 AI 与人耳的分工边界**：
   - **AI + 本地 MIR 稳拿约 80–85%**：曲式结构、和弦进行、贝斯律动与力度清理、鼓组规范与加花、主唱/和声漏写与歌词对齐、明显八度错位与虚构伴奏清理。
   - **最后 10–15% 交给耳朵 + DAW**：重失真高密度揉弦/推弦细节，以及鼓手现场 30–40ms 级抢拍微律动；硬逼纯 AI 反复迭代收益极低，直接进 DAW 左右声道 A/B 手修最快。

---

## 四、用到的开源项目出处与致谢推荐

本个人工作流离不开以下优秀的开源音频、MIR 与音乐软件项目。本仓库**不包含**这些第三方工具，请通过其官方仓库自行安装并遵守各自开源协议：

| 开源项目 | 在工作流中的作用 | 官方仓库 / 出处 |
| :--- | :--- | :--- |
| **Basic Pitch**（Spotify） | 轻量级复音音频转 MIDI 候选音符与弯音提取 | [spotify/basic-pitch](https://github.com/spotify/basic-pitch) |
| **torchfcpe** | 高速、高精度的 10ms 连续 F0 音高轨迹提取 | [CNChTu/FCPE](https://github.com/CNChTu/FCPE)（`torchfcpe`） |
| **librosa** | CQT 频谱相似度、Onset 强度、频谱质心等音频物理特征分析 | [librosa/librosa](https://github.com/librosa/librosa) |
| **python-audio-separator** | 命令行封装 BS-RoFormer 人声/乐器分离与 DrumSep 鼓组拆件 | [nomadkaraoke/python-audio-separator](https://github.com/nomadkaraoke/python-audio-separator) |
| **faster-whisper** | 基于 CTranslate2 的高速 Whisper 推理，用于歌词字级对拍 | [SYSTRAN/faster-whisper](https://github.com/SYSTRAN/faster-whisper) |
| **NeuralNote** | 免费开源的 VST3/AU 音频转 MIDI 插件，适合在 DAW 内人机交互微调难点段落 | [DamRsn/NeuralNote](https://github.com/DamRsn/NeuralNote) |
| **PyTorch** & **ONNX Runtime** | 本地 MIR 小模型的 GPU/CPU 推理后端 | [pytorch/pytorch](https://github.com/pytorch/pytorch) / [microsoft/onnxruntime](https://github.com/microsoft/onnxruntime) |

衷心感谢上述开源项目的作者与社区维护者，让高精度本地音乐声学分析能够以极低门槛惠及每一位创作者！
