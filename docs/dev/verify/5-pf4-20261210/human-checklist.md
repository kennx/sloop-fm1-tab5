# 5F 人眼目检清单（对照 Sloop Go `screenshots/0–11.png`）

> 性质：**人测清单，不计机器 PASS**。逐条由操作员在 Tab5 上翻页/操作并对照上游截图，
> 结论写回本文件的「结论」列（PASS / FAIL + 备注 + 截图路径）。
> 上游参考：`third_party/sloop-fm1-go/screenshots/{0..11}.png`（2412×1080）。
> 设备截图：`docs/dev/verify/5-pf4-20261210/task-12-matrix-run2/matrix-20261210-190938/`
> 与 `5-pf2-20261210/task-7-theme-*.png`。上游截图的像素比例是 Android 手机，Tab5 是
> 1280×720 横屏；**只对照版式/层级/信息密度/颜色角色，不要求逐像素相同**。

## A. 壳与菜单（所有页）

| # | 条目 | 看什么 | 在哪一页 | 期望 | 结论 |
|---|---|---|---|---|---|
| A1 | [人测] 左上簇 | 播放/停止 48×48 + ⋮ 48×48 是否紧贴左上、间距均匀；▶/■ 是否居中、无裁切 | 任意页 | 与 `0.png`/`1.png` 左上簇一致：两个方块按钮，播放态 ▶、走带中 ■ | ☐ |
| A2 | [人测] 页标题 | 当前页全名是否出现在按钮右侧、字号明显大于正文、左对齐 | 任意页；重点 SEQ/MIXER/RECORDER | 标题只有一处（页内无重复标题）；不与 ⋮ 或状态区重叠 | ☐ |
| A3 | [人测] 主/次状态 | 右上第一行链路/执行端（`FM1 READY v12 • LOCAL/COMPANION` 或错误红字），第二行队列 + 层键 | 任意页；按 Ctrl/Alt/Aa 看层提示 | 两行不压页标题；COMPANION 时主状态为 accent 色；错误态红字可读 | ☐ |
| A4 | [人测] ⋮ 菜单 | 点 ⋮ 或 `Ctrl+TAB`：面板从左上方展开、15 页全名 + 分隔 + UNDO/REDO；选中行有底色 + 左侧 accent 条 | 任意页 | 与 `0.png` 的 ⋮ 菜单层级一致；17 行完整、无截断；面板外点只关菜单、不透传页面 | ☐ |
| A5 | [人测] 菜单键盘 | ↑/↓ 移选中、ENTER 落页、ESC 关闭；TAB 关菜单并轮转一页 | 任意页 | 选中行跟随、落页后菜单消失、页面标题随之变化 | ☐ |
| A6 | [人测] 单页作用域 | 连续切 5–6 页再回原页，观察是否闪白/残影/旧页控件残留 | 任意页 | 无空白帧、无旧页残留；`UI MEM built=1` 与屏幕一致（机器已测，人眼复核观感） | ☐ |

## B. 主题与字体

| # | 条目 | 看什么 | 在哪一页 | 期望 | 结论 |
|---|---|---|---|---|---|
| B1 | [人测] SLOOP GO 深色（默认） | 底色近黑、面板深灰、主文本近白、accent 绿（#1ECC70） | SEQ / SOUND | 与 `1.png` 的深色层级一致；无脏灰/偏蓝 | ☐ |
| B2 | [人测] SLOOP GO 浅色 | SYSTEM → COLOR 切 `SLOOP GO LIGHT`：白底深字、accent 绿仍可读 | SYSTEM | 与上游浅色主题同角色；按钮/选中态不消失 | ☐ |
| B3 | [人测] 旧 5 档 | SYSTEM → COLOR 轮 GREEN/AMBER/CYAN/RED/MONO | SYSTEM | 每档 accent/轨色可区分，MONO 为黄 accent；切档后壳与页面同时变 | ☐ |
| B4 | [人测] JetBrains Mono 观感 | 等宽是否一致、字距是否均匀、数字/符号（`⋮`/`•`/`→`/`▶`）是否完整 | 任意页 | 无缺字方框、无字符裁切；20pt 标题与 14pt 正文层级清楚 | ☐ |
| B5 | [人测] 文本不溢出 | 最长页名（RECORDER）、状态行、按钮文字是否在盒内 | RECORDER / FM6P / PRESETS | 文字不被截断/压边；右侧 12px 留白（机器 `TextAnchor` 已测，人眼复核） | ☐ |

## C. 15 页页眉与页面区

| # | 条目 | 对应上游 | 看什么 | 期望 | 结论 |
|---|---|---|---|---|---|
| C1 | [人测] SEQ（鼓格） | `2.png` | 页眉只有壳标题；16 lane 名、64 列表头、亮格颜色/选中表头 | 与 `2.png` 的鼓格密度/行高/选中列一致；无错行 | ☐ |
| C2 | [人测] SEQ（卷帘） | `3.png` | 钢琴卷帘键列、音符条、播放头列、第二行工具条 | 与 `3.png` 的音高行/步列/音符条层级一致；选中步可见 | ☐ |
| C3 | [人测] SOUND | `1.png` | 13 张卡片、旋钮弧、焦点槽 accent 弧、页眉 ENGINE/PRESET | 与 `1.png` 的 Global/Master/Envelope/LFO 卡片布局一致；鼓轨显示 KIT | ☐ |
| C4 | [人测] MIXER | `9.png` | 四条通道条、推子、电平读数、MUTE/SOLO/EDIT | 与 `9.png` 一致：四轨着色、EDITING 态、鼓轨 T4 | ☐ |
| C5 | [人测] LIVE | `10.png` | 工具条（BPM/MST/CPU）、MixCard 5×7、FxCard 四组垫 | 与 `10.png` 的 LOOP/GLITCH/FILTER/MOD 分组和色相一致 | ☐ |
| C6 | [人测] SONG | `7.png` | section A–D 卡、STORED/LIVE、1..16 编排卡、READ/SEND | 与 `7.png` 的卡片/圆点/底部 READ/SEND 一致 | ☐ |
| C7 | [人测] PATTERNS | `8.png` | Piano roll/Drums chip、列表行、缩略图、Load/Rename/Delete | 与 `8.png` 的行高/按钮/缩略图层级一致 | ☐ |
| C8 | [人测] RECORDER | `11.png` | Rec/Stop/Test/计时、NAME/+date、压限/波形卡、四张分析器 | 与 `11.png` 的卡片分区/电源开关/电平条一致；录音态红色徽章 | ☐ |
| C9 | [人测] SAMPLE | `5.png` | 槽下拉、Send/Play on、Files/Chop、波形标记、键垫 | 与 `5.png` 的波形/标记/键垫行一致；页内无重复 `Samples` 标题 | ☐ |
| C10 | [人测] DSYN | `6.png` | SYN kit、Store/Use 横幅、TONE/NOISE/FILTER/OUTPUT 四卡、16 lane 垫 | 与 `6.png` 的卡内旋钮/底部 lane 垫一致 | ☐ |
| C11 | [人测] FM6P | `4.png` | Track/Slot 库条、算法图、Voice、6 算子卡、LFO/PEG | 与 `4.png` 的库条/算法图/算子卡布局一致 | ☐ |
| C12 | [人测] DEVICE | `0.png` | FM-1 链路卡、Firmware 字段、Recording diagnostics | 与 `0.png` 的信息层级一致；已接显示 `link=ready`/proto 12 | ☐ |
| C13 | [人测] PROJECTS / PRESETS | —（上游无直接截图） | 四卡/32 槽、USED/EMPTY、SAVE/LOAD/ERASE | 页眉只有壳标题；文件名/哈希/槽号可读；与 Sloop Go 的文件页风格一致 | ☐ |
| C14 | [人测] SYSTEM | —（上游无直接截图） | COLOR/SCREEN/LIGHTS/AUDIO/SYSTEM 分区、SELFTEST chip | 分区标题清楚、选项值右对齐；`SELFTEST 182/182 PASS` 结果行可读 | ☐ |
| C15 | [人测] TOOLS | —（上游无直接截图） | CLRSEQ/INIT SOUND/NEW、REC 配置行 | 按钮文字/危险动作提示清楚；无截断 | ☐ |

## D. 跨页与交互观感

| # | 条目 | 看什么 | 期望 | 结论 |
|---|---|---|---|---|
| D1 | [人测] 切页过渡 | 连续 `TAB` / 菜单落页 / `ESC` 回 SEQ | 无花屏、撕裂、错位、缺色、残留脏区；切页后标题与页面一致 | ☐ |
| D2 | [人测] 物理触摸 | 点 ⋮、菜单行、页面按钮/旋钮/推子 | 命中位置与视觉一致；菜单外点只关菜单；旋钮拖动方向/幅度自然 | ☐ |
| D3 | [人测] 键盘 | `Ctrl+TAB`、菜单 ↑/↓/ENTER/ESC、`TAB` 新页序、`ESC` 回 SEQ | 与本文 A4/A5 一致；文本输入打开时键盘先写字、不被页面抢走 | ☐ |
| D4 | [人测] 深浅主题切换 | SYSTEM 切深/浅后翻 3–4 页 | 壳与页面同时换色；无半旧半新；切回默认后观感一致 | ☐ |
| D5 | [人测] 字体整体观感 | 标题/正文/状态/按钮四档字号 | 等宽对齐、行距舒适、无过细/过粗；与 Sloop Go 的 JetBrains Mono 观感接近 | ☐ |

## 结论汇总（操作员填写）

- 日期 / 操作员：
- 设备固件：`976337c`（或收口后重新烧录的同一二进制）
- 通过条目：____ / 31
- FAIL 条目与截图路径：
- 备注（手感/亮度/可读性/与上游差异）：
