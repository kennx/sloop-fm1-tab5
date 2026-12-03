/*
 * sloop_ui — 页面读值的执行端视图（5C-3 Task 3，ADR-014 §1/§6；sloop_ui 内部接口）。
 *
 * 同一时刻只有一个执行端：LOCAL 下页面读状态层副本（现状不变）；COMPANION 下页面读 FM-1 设备快照
 * （fm1_state，5C-2）。本文件是两者之间唯一的分叉点——页面代码里不出现 mode 判断：
 *
 *  - sloop_ui_view_copy / sloop_ui_view_apply：状态副本 + 视图。COMPANION 且设备快照可用
 *    （valid && !stale）⇒ 把快照覆盖进副本：选中轨（LIVE sel）、四轨 engine/preset/level/mute/solo、
 *    p[]（设备选中轨的 TRACK_DUMP 参数）、g[]、BPM、走带 playing（LIVE flags 的 bit0 playing / bit1 play
 *    asked，只读；步位置不在快照里）、sound 块（引擎/预置/kit 下标；名字仍取本地上游
 *    静态表）。快照不可用（未连接 / 初载失败 / 工作壳未启动）⇒ 副本原样：页面显示冻结的本地会话值，
 *    不显示陈旧的设备值（ADR-014 §6），提示由 sloop_ui_view_stale() 给出。
 *    页面的编辑仍走 state_apply：被接管的命令入队后，fm1_sync 的乐观更新立刻改快照 ⇒ 下一拍视图就是
 *    写后的值；设备 push / 重载的真值随后覆盖。
 *  - 窄读访问器（sloop_ui_param_value 等）：点击 / 键盘路径不持整份副本，逐字段经这里取——LOCAL 转调
 *    状态层窄读（行为不变），COMPANION 取设备快照副本。
 *  - sloop_ui_desc_track：描述符。卡片成员表仍是本地 sound_layout / page_layout；描述符 LOCAL =
 *    sloop_core_desc_track_live（上游 track_desc），COMPANION 下 P_E0..P_E7 按**设备该轨的引擎**取
 *    （本地引擎可能不同，锁定规则与标签都要跟设备），鼓轨 P_E0 = kit。TP[]/INSERT/ENV SYNC 的标签仍取
 *    本地轨的 ITYPE/ESYNC（已知近似，见 docs/dev/reference/firmware-map.md）。
 *
 * 快照副本放 PSRAM 静态区（≈0.8KB，不占 LVGL / input 任务栈），由本文件的互斥串行化（LVGL 定时器的每拍
 * 视图、input 任务的键盘调值、console 的注入读都会进来）。锁序：调用方可能持 LVGL 锁 / input 互斥，本文件
 * 只取 本互斥 → fm1_state 互斥，不回调上层、不取状态锁之外的任何锁。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sloop_core.h"
#include "sloop_state.h"

/* 建互斥（sloop_ui_start 调一次；之前调用窄读 ⇒ COMPANION 视为快照不可用）。 */
void sloop_ui_view_init(void);

/* 状态层副本 + 执行端视图（页面 refresh 与 ui.c 的每拍刷新用它取执行端视图；页面内部的动作/守卫
 * 仍可能直接 state_get_copy —— 那是本地会话的值，不经这里的覆盖）。 */
void sloop_ui_view_copy(app_state_t *st);
/* 对已有副本做视图覆盖（同上，省一次状态副本）；返回 true = 副本已被改写。 */
bool sloop_ui_view_apply(app_state_t *st);

/* 联动模式（当前执行端是 FM-1）。 */
bool sloop_ui_companion(void);
/* 联动模式下设备快照不可用（最近一次视图：未连接 / 初载失败）⇒ 编辑会被执行端拒绝。LOCAL 恒 false。 */
bool sloop_ui_view_stale(void);

/* 窄读：LOCAL = 状态层投影（选中轨 p[id] / g[id]），COMPANION = 设备快照。越界 id 回 0。
 * sloop_ui_param_value 的 track：COMPANION 下是该轨的 TRACK_DUMP 参数；状态层只有选中轨的投影，
 * LOCAL 下调用方须传选中轨（既有页面都如此）。 */
int16_t sloop_ui_param_value(uint8_t track, uint8_t id);
int16_t sloop_ui_global_value(uint8_t id);
/* 选中轨 / 选中合成轨的引擎（鼓轨 0）：LOCAL = 状态层，COMPANION = 设备 LIVE sel 与该轨引擎。 */
uint8_t sloop_ui_selected_track(void);
uint8_t sloop_ui_selected_engine(void);
/* 轨道电平 0..127：合成轨 = P_LEVEL、鼓轨 = G_DRLVL（两模式同口径）。LOCAL 下 track 0..2 被忽略
 * （状态层只投影选中轨的 P_LEVEL，调用方须先选中该轨；当前唯一调用方 page_mixer.c 如此）；
 * COMPANION 下按 track 取设备快照。 */
uint8_t sloop_ui_track_level(uint8_t track);
/* 选中轨的 sound 块（引擎 / 预置 / kit 下标与名字；COMPANION 下标取快照、名字取本地静态表）。 */
void sloop_ui_read_sound(sloop_sound_snapshot_t *out);
/* 轨道参数描述符（文件头）。out 为 NULL 时只判有无。 */
bool sloop_ui_desc_track(uint8_t track, uint32_t id, sloop_desc_t *out);
