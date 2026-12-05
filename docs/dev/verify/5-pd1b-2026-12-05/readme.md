# 5D-1b 证据（2026-12-05）：钢琴卷帘（Task 6a + 6b）

分支 `feat/phase5d1b`。Tab5 `/dev/ttyACM0`，FM-1 已接。**视觉结论：未目检**——实现会话没有读图能力，
下列 PNG 只有像素探针（脚本断言）与一次 PIL 的像素范围扫描，按 AGENTS.md §5.4 仍欠一次人工目检。

## 卷帘截屏（Task 6 评审 Important 5：待用户目检）

来源：`bash scripts/inject/seq.sh` 最终一轮（同一 boot 的第二次运行，`inject-seq-20261205-185129.log`，
862 PASS / 0 FAIL；同 boot 第一次 857 PASS / 0 FAIL）。SHA256 见 `SHA256SUMS`。

| 文件 | 应看到 | 目检要点 |
|---|---|---|
| `inject-seq-20261205-185129-roll.png` | 空轨卷帘：键列（黑键行更深、C 行音名）、步号表头、4 步粗线 | 无花屏 / 错位；键列与表头不随内容滚走 |
| `…-roll-tap.png` | 4 步长音 + TIE 线 + 键盘光标描边 + 第二行工具条（LEN 4 / Q / TIE 开） | 音符条轨色、TIE 线比轨色深、提示区 `STEP 3 C4 ADD` |
| `…-roll-sel.png` | 选择态：选中的音 2px 白描边、SEL 强调色、DEL 可用 | 描边在音身内侧；未选中的音无描边 |
| `…-roll-drag.png` | `UI DRAG … latch` 的移动预览：音符画在落点 (16,60) 且偏暗，原位 (14,62) 空 | 落点是轨色的 80% 亮度；原位是行底；没有残影 |
| `…-roll-marquee.png` | 长按空格拖出的框选矩形：强调色 15% 底 + 2px 描边，碰到的音带选中描边 | 矩形两角 = 按下点与手指；描边连续 |
| `…-roll-rejected.png` | 载荷池被占满时拖动被拒：第二行右侧 `STEP EDIT: NOT SENT`（UI_ERROR） | 步数据没变（音符仍在原位） |

## 命令

```
bash scripts/build.sh && bash scripts/build.sh      # 第二遍 0 警告
bash scripts/knob-test.sh && bash scripts/seq-notes-test.sh
bash scripts/flash.sh
bash scripts/inject/seq.sh && bash scripts/inject/seq.sh   # 同一 boot 连跑两次，均须 exit 0
```
