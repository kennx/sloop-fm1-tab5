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
 *  - 步数据读口（sloop_ui_step 等，文末）：LOCAL 转调本地 seq 的单步读口（合成 sloop_core_read_step /
 *    鼓 sloop_seq_read_dstep；鼓轨 micro/fill 与 LEN 取 16 列窗口快照），COMPANION 取 fm1_state 的
 *    步数据区（只有设备选中轨有数据）。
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
#include "sloop_store.h"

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

/* 5E-2 Task 8：采样导入 job 投影（state 的 media provider 每拍填好；本读口只拷一行）。
 * out == NULL 无操作。 */
void sloop_ui_sample_job(app_sample_job_t *out);
/* 5E-2 Task 10：USR 槽信息（页面槽卡/下拉用）。LOCAL = sloop_store_sample_info；
 * COMPANION = **不可读**（同步 SMP_INFO 会阻塞 LVGL 锁，页面读口不做协议请求；
 * 槽名/zone 显示 EMPTY，上传/擦除仍走命令路径）。返回 false = 不可读。 */
bool sloop_ui_sample_info(uint8_t slot, sloop_store_sample_info_t *out);

/* 编排配置：LOCAL = 本地引擎真值；COMPANION = fm1_state 的 BK 生效副本。 */
bool sloop_ui_song_config(sloop_song_config_t *out);
bool sloop_ui_song_valid(void);
bool sloop_ui_song_busy(void); /* LOCAL 恒 false（同步 RAM 写）*/
uint8_t sloop_ui_song_rc(void); /* LOCAL 恒 0；COMPANION 同 BK rc，0xFF = 传输失败 */
void sloop_ui_song_refresh(void); /* READ：LOCAL 无操作（下次 view 直读）；COMPANION 登记 BK_GET */

/* DSYN kit（5E-3 Task 13）：LOCAL = sloop_core 的 4 kit（16 lane × 22B + name/crush/src）；
 * COMPANION = fm1_state 的 DSYN kit 缓存（未读 ⇒ false，并登记一次 73 GET，下一拍再读）。
 * busy / rc 只在 COMPANION 有意义（LOCAL 恒 false / 0）。 */
bool sloop_ui_dsyn_copy(uint8_t kit, sloop_dsyn_kit_t *out);
bool sloop_ui_dsyn_busy(void);
uint8_t sloop_ui_dsyn_rc(void);
/* Store 横幅：LOCAL = `sloop_store_dsu_dirty()`；COMPANION = fm1_state 的 unsaved（成功
 * STORE 之后又有编辑）。 */
bool sloop_ui_dsyn_dirty(void);
/* 松手：LOCAL 无操作；COMPANION = fm1_state_task_dsyn_flush()（80 ms 防抖窗立即到点）。 */
void sloop_ui_dsyn_flush(void);

/* FM6 155B patch / 银行（5E-4 Task 18）：LOCAL = sloop_core 的 live patch 与 sloop_store 的
 * 银行；COMPANION = fm1_state 的 FM6 缓存（未读 ⇒ false，并登记一次 68 GET / 70 LIST，
 * 下一拍再读）。`send` 只在 COMPANION 有意义（LOCAL 的编辑已直接写本地引擎，空操作）：
 * live=true = Live 模式最后一次编辑后 150 ms 下发；false = Store 模式的显式 Send（立即单发）。
 * busy / rc 只在 COMPANION 有意义（LOCAL 恒 false / 0；rc 0/1/2/3，0xFF = 传输失败）。 */
bool sloop_ui_fm6_copy(uint8_t track, uint8_t patch[SLOOP_FM6_PATCH_SIZE]);
void sloop_ui_fm6_send(uint8_t track, const uint8_t patch[SLOOP_FM6_PATCH_SIZE], bool live);
void sloop_ui_fm6_refresh(uint8_t track); /* Read from track：COMPANION 登记 68 GET；LOCAL 无操作 */
bool sloop_ui_fm6_bank_get(uint8_t index, uint8_t patch[SLOOP_FM6_PATCH_SIZE]);
/* 工厂槽 F1..F8（COMPANION 的 68 GET target 2；LOCAL 没有工厂 voice 源 ⇒ false）。 */
bool sloop_ui_fm6_factory_get(uint8_t index, uint8_t patch[SLOOP_FM6_PATCH_SIZE]);
/* 银行写（页面 Store in Bn / Erase）：LOCAL 走状态层 CMD_BANK_*，只有 COMPANION 用它们
 * （bank_put 直接送编辑缓冲，不依赖设备上是否已先 Send）。 */
bool sloop_ui_fm6_bank_put(uint8_t index, const uint8_t patch[SLOOP_FM6_PATCH_SIZE]);
bool sloop_ui_fm6_bank_erase(uint8_t index);
bool sloop_ui_fm6_bank_used(uint8_t index);
bool sloop_ui_fm6_bank_name(uint8_t index, char out[11]); /* 10 字符 + NUL；空槽 = 空串 */
/* 槽目录（页面槽下拉/Use/Erase 用；slot 是屏幕槽 0..34 = F1..F8 + B1..B27）：
 * known = 目录是否可读（COMPANION 的 LIST 未到 ⇒ false）；used = 是否占用；
 * name = 占用时的名字（工厂槽在 LOCAL 不可读，name 为空）。 */
bool sloop_ui_fm6_slot_info(uint8_t slot, bool *known, bool *used, char name[11]);
void sloop_ui_fm6_bank_refresh(void);                    /* READ：COMPANION 登记 LIST；LOCAL 无操作 */
bool sloop_ui_fm6_busy(void);
uint8_t sloop_ui_fm6_rc(void);

/* ---- Live 页读口（5D-2 Task 2/3）-------------------------------------------------------------------------------
 * COMPANION = 设备 LIVE 状态的窄口（fm1_state 的 live 块）；LOCAL = 状态层的 live 投影
 * （state_read_live ← sloop_seq_live_read 每拍一次）。页面不为这些字段写模式判断。
 * 唯一的 LOCAL 缺口是 **cpu**：本地没有音频负载计量（上游 audio.c 的 song.cpu_q8 不在 sloop_core
 * 的 TU 里），恒回 0，页面按 N/A 显示（DI-110）。其余字段 LOCAL 与 COMPANION 同编码：
 *  - cpu：设备 CPU %（0..127，上游 clamp 后的值；> 85 才变错误色由页面判）。LOCAL 恒 0。
 *  - master：0 = 交还 MASTER 旋钮，否则页面电平 + 1（协议 op 11 的编码）。
 *  - throws：EDP_LIVE_THR_* 位（1 reverb / 2 echo）。
 *  - recs：REC 轨位掩码（bit per track）。
 *  - punch：punch-in 页接口编码——0 = 无、1..27 = 效果 + 1（见下方 sloop_ui_live_punch_code；
 *    解码后的快照/投影字段是 −1 = 无、0..26 = 效果号，线上是效果 + 1 且 0 = 无）。
 *  - meter：该轨电平（8 log2|peak|：48 = −54 dB、128 = +6 dB、0 = 静音）；track 越界回 0。
 *    LOCAL 下是「上一次读以来的峰值」（每拍 sync 消费一次），与设备快照同义。 */
uint8_t sloop_ui_live_cpu(void);
uint8_t sloop_ui_live_master(void);
uint8_t sloop_ui_live_throws(void);
/* recs / punch / meter：本板固件当前没有消费者（规格要求的读口 / seam；console 与注入脚本直接读
 * `ENG LIVE` / `SYNC LIVE` 的原始字段）。API 保留供后续页面与 host 用例使用。 */
uint8_t sloop_ui_live_recs(void);
/* punch 的三层编码：线上（协议）= 效果 + 1、0 = 无；解码后的快照字段（edp_live_t /
 * sloop_live_t，console 的 ENG LIVE / SYNC LIVE 直接打印）= −1 = 无、0..26 = 效果号；
 * 本读口（页接口）统一成 0 = 无、1..27 = 效果 + 1（页面只判 0 / 非 0 就能画出「哪个垫在生效」；
 * host 由 knob-test 的 case_live_punch_code 钉住）。 */
static inline uint8_t sloop_ui_live_punch_code(int8_t punch)
{
    return punch < 0 ? 0u : (uint8_t)(punch + 1);
}
uint8_t sloop_ui_live_punch(void);
uint8_t sloop_ui_live_meter(uint8_t track);
/* 任意轨的单个轨道参数（5D-2 Task 4：Live 页「按住推满」的读存）。LOCAL = 本地引擎真值（状态层只投影
 * 选中轨，读别的轨要走引擎：一次引擎锁 + 该轨整份参数副本）；COMPANION = 设备快照该轨的 TRACK_DUMP 参数。
 * 越界（track ≥ 4、id ≥ P_COUNT）回 0。 */
int16_t sloop_ui_track_param(uint8_t track, uint8_t id);
/* FILL 表演态（Live 页混音卡的 PERF 列）：bit0 = FILL 保持中（fill_held）、bit1 = NEXT BAR 待命（fill_arm）。
 * LOCAL = 状态层 rec 投影（sloop_seq_rec_read；窄读，不拷整份状态）；COMPANION = 设备 LIVE 的
 * EDP_LIVE_F_FILL_NOW / FILL_NEXT 位。快照不可用 ⇒ 0。 */
#define SLOOP_UI_LIVE_FILL_NOW  0x01u
#define SLOOP_UI_LIVE_FILL_NEXT 0x02u
uint8_t sloop_ui_live_fill(void);
/* LOCAL 没有音频负载计量（DI-110）⇒ false：页面把 CPU 显示成 N/A 且不可点，不显示假的 0%。 */
bool sloop_ui_live_cpu_available(void);
/* UNDO / REDO 可用态（5D-2 Task 5）：COMPANION = 设备 LIVE 的 flags2（EDP_LIVE_F2_UNDO / REDO 位；
 * 快照不可用或模式为 LOCAL 时两项都是 1——本地引擎没有可用性读口，按钮恒可用）。只用于按钮的禁用底色；
 * 动作仍照常下发，拒绝 / NOT_FOUND 由结果码回显。out 允许 NULL。 */
void sloop_ui_live_undo_avail(uint8_t *undo, uint8_t *redo);
/* 轨道参数描述符（文件头）。out 为 NULL 时只判有无。 */
bool sloop_ui_desc_track(uint8_t track, uint32_t id, sloop_desc_t *out);

/* ---- 步数据读口（5D-1a Task 1）----------------------------------------------------------------------------------------
 * 音序页按**绝对步号 0..63** 读（不用 sloop_state 的 16 列步窗）。
 *  - LOCAL：本地引擎真值（合成轨 0..2 / 鼓轨 3，四轨都可读；诊断冻结期间读到全零 / 0 条锁）。
 *  - COMPANION：fm1_state 的步数据区——**只有设备选中轨**（= sloop_ui_selected_track()）有数据：
 *    其它轨一律回 false / 0；选轨后约 80–240 ms 的装载期内选中轨同样回 false（sloop_ui_steps_valid
 *    可先判）。设备快照不可用（未连接 / 初载失败，见 sloop_ui_view_stale）⇒ 全部回 false / 0。
 * 所有读口：越界（track ≥ 4、idx ≥ 64、空指针）回 false 且不动 *out；COMPANION 下内部取 fm1_state
 * 的互斥（本文件的锁序不变）。锁值在 COMPANION 下是协议 v14 线上值（本地是参数原值）。
 * Late 下有草稿的轨：sloop_ui_step / sloop_ui_steps 优先返回草稿（见文末「Now / Late 与草稿」）。 */
#define SLOOP_UI_NSTEP 64u      /* 步数（上游 NSTEP = 设备 INFO nstep） */
#define SLOOP_UI_LANES 16u      /* 鼓轨的 lane 数 */
#define SLOOP_UI_FILL_BYTES 16u /* 64 步 × 2 bit：步 i 在字节 i/4 的位 2*(i%4)..+1（原值 0..3，3 按 NORM 播） */
#define SLOOP_UI_NLOCK 24u      /* 每轨参数锁槽（上游 NLOCK） */
_Static_assert(SLOOP_UI_FILL_BYTES * 4u == SLOOP_UI_NSTEP, "fill 位图维数与步数不同步");

/* 一步的统一形状（合成 / 鼓联合体；10 字节）。lvl / rat 每音符（lane）2 bit：
 * lvl 0 NORM / 1 GHOST / 2 SOFT / 3 HARD；rat = 连击 x1..x4 − 1。
 *  - synth：n、note[4]、time（0 NOTE / 1 TIE / 2 REST）、flags（1 accent / 2 slide）、vel（0..127）、
 *    lvl / rat（音符 k 在位 2k..2k+1）——「有音」= n > 0 且 time == NOTE（state_step_is_on）。
 *  - drum：on 的 bit l = lane l 开着；lvl[l]/rat[l] = 字节 l/4 的位 2(l%4)..+1。 */
typedef struct {
    union {
        struct {
            uint8_t n, note[4], time, flags, vel, lvl, rat;
        } synth;
        struct {
            uint16_t on;
            uint8_t lvl[4], rat[4];
        } drum;
    };
} sloop_ui_step_t;

/* 读一步。失败不动 *out。 */
bool sloop_ui_step(uint8_t track, uint8_t idx, sloop_ui_step_t *out);
/* 整轨 64 步一次取（Sequencer 页每拍重画用；5D-1a Task 3）：与 sloop_ui_step 同一数据源与同一形状，
 * 但一拍只取锁少数几次——LOCAL = 一次 view 互斥 + 4 次 16 列窗口快照（引擎互斥 4 次），COMPANION =
 * 一次 view 互斥 + 一次步区整份副本。LOCAL 恒 true（诊断冻结期间全零）；COMPANION = 设备选中轨且
 * 整轨装载完成（同 sloop_ui_steps_valid）。失败不动 out。 */
bool sloop_ui_steps(uint8_t track, sloop_ui_step_t out[SLOOP_UI_NSTEP]);
/* 该轨第 idx 步的 micro（nudge，−32..31，1/64 步）。 */
bool sloop_ui_micro(uint8_t track, uint8_t idx, int8_t *nudge);
/* 该轨整条 fill 条件位图（SLOOP_UI_FILL_BYTES 字节；每步 2 bit，原值 0..3）。 */
bool sloop_ui_fill(uint8_t track, uint8_t bitmap[SLOOP_UI_FILL_BYTES]);
/* 该轨整张参数锁表（无序）：table 容量须 ≥ SLOOP_UI_NLOCK；返回条数，0 = 无锁或不可用。 */
uint8_t sloop_ui_locks(uint8_t track, sloop_lock_t *table);
/* 该轨的步数据现在可读（LOCAL 恒 true；COMPANION = 设备选中轨且整轨装载完成）。 */
bool sloop_ui_steps_valid(uint8_t track);
/* 该轨 LEN（1..64）；track 越界或 COMPANION 下设备快照不可用 ⇒ 0。 */
uint8_t sloop_ui_seq_len(uint8_t track);
/* Now / Late 与草稿（5D-1a Task 4）：开关与草稿轨的读口是公共 API（sloop_ui.h 的 sloop_ui_seq_late /
 * sloop_ui_seq_drafts），实现见 view.c 文末。Late 下有草稿的轨，sloop_ui_step / sloop_ui_steps 返回草稿。 */
