/*
 * sloop-fm1-tab5 — fm1_state 工作壳接口（5C-2 Task 3）
 *
 * 把快照纯函数（fm1_state.h）接到 fm1_session 传输的一个 FreeRTOS 任务：链路就绪后初载、RELOAD 重载、
 * LIVE 轮询、push 应用；读取一律取副本。除 5D-3 的编排 BK 工作流外，本壳对 FM-1 的**链路**只读：
 * 只发 DUMP / TRACK_DUMP / TRACK_MIX 读 /
 * LIVE op 0 与步类读（TRACK_STEP / DRUM_STEP 读、MICRO / FILL / LOCK_GET）。编排工作流只经 BK_PUT 写设置对象 1 的
 * 48..83，其余字节先读原样写回。快照本身有两个写入者：初载 / push（真值），以及
 * fm1_state_task_mutate() 的乐观更新（只写内存、不发请求，随后被真值覆盖）。链路事件经
 * fm1_state_task_on_link() 送进来（main.c 把 usb_fm1 的 on_link 同时接到 fm1_session_on_link 与这里）。
 * 5D-0 起本壳还维护**步数据区**（fm1_state_steps_t：设备选中轨的 64 步 + micro / fill / 锁表，同为只读请求），
 * 读口在文末；刷新触发见 fm1_state_task.c 文件头。
 */
#ifndef FM1_STATE_TASK_H
#define FM1_STATE_TASK_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "fm1_ctrl.h"
#include "fm1_state.h"
#include "sloop_core.h"
#include "sloop_store.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 建工作壳任务（栈 6144，PSRAM，优先级 3）并登记 push 订阅者。已启动回 ESP_ERR_INVALID_STATE；
 * 任务建不起来回 ESP_ERR_NO_MEM。快照存 PSRAM 静态区。 */
esp_err_t fm1_state_task_start(void);
/* 取快照副本：全程持有 s_mux（portMAX_DELAY）——从确认工作壳已启动到拷贝结束。写方持锁期间只做内存写入、
 * 不发请求，等待极短；SYNC LOAD 的请求期间不持锁。false = 未启动，或版本在拷贝期间一直变（*out 不动）。 */
bool fm1_state_task_copy(fm1_state_t *out);
/* 在快照互斥内应用一次乐观更新（fn 只做内存写、不发请求、不回调状态层）。用于执行端入队后的
 * 即时 UI 反馈；fn 抛出的内容被后续 push/重载真值覆盖。false = 未启动。 */
typedef void (*fm1_state_mutate_fn)(fm1_state_t *snap, void *user);
bool fm1_state_task_mutate(fm1_state_mutate_fn fn, void *user);
/* 请求一次重载并唤醒工作壳；未启动无效果。 */
void fm1_state_task_request_reload(void);
/* 在调用方上下文同步做一次初载（SYNC LOAD）：与工作壳的初载互斥（同一时刻只有一份在跑）。
 * 返回本次初载的结果；*step 是失败步（成功 = FM1_STATE_STEP_NONE）。未启动回 ESP_ERR_INVALID_STATE；已启动但
 * INFO 缓存无效（链路未协商完或已断开）回 ESP_ERR_NOT_ALLOWED、*step = NONE——两种情况下都不发帧。
 * 成功时顺带解除工作壳的连败告警闸与重试退避。 */
esp_err_t fm1_state_task_load(fm1_state_load_step_t *step);
/* 清 need_reload 标记（SYNC RELOAD 诊断）。未启动无效果。 */
void fm1_state_task_clear_reload(void);
/* 链路事件（usb_fm1 的 on_link，跑在 fm1_cli 任务上下文；未启动无效果）。断开 ⇒ 快照立刻 stale；建立 ⇒
 * 解除初载的连败告警闸与重试退避。两者都唤醒工作壳，使短于轮询周期的拔插也能触发重载。只改标记、
 * 不发请求、不阻塞、不打日志。 */
void fm1_state_task_on_link(bool present);
/* 自源 RELOAD 标记（5D-1b Task 5：执行端在 LIVE op 8 组入队成功后调用，**组内每条请求调一次**——上游 ed_sync 每 5 ms
 * 至多推一条 RELOAD，一条请求至多一条 push）：第一条由主标记接（FM1_STATE_SELF_RELOAD_MS 5 s 窗、单发），同组后续
 * 各条由信用计数接、**只在 FM1_STATE_SELF_EXTRA_MS（300 ms）短窗内有效**（fm1_state_self_reload_take_ext）——合并的 push /
 * 超时丢弃的 op 8 留下的信用过了短窗就作废，不吞 5 s 内真实的外部重载。自源的 RELOAD 只重读步、不重做 10 请求初载
 * （参数已由回执回灌）、不给草稿标「基底已变」。 */
void fm1_state_task_mark_self_reload(void);

/* ---- 编排配置（5D-3 Task 1）：设置 BK 对象 1 的 48..83，生效副本 / 忙碌 / 最近 BK rc ----
 * copy 只读内存；refresh 与 write 都只登记并唤醒工作壳。同一时刻至多一个 BK 会话；刷新或写进行中 ⇒ false。
 * rc 0 = 无错误/进行中，1..5 同上游 BK，0xFE = 模式切换丢弃了未提交的写，0xFF = 传输/队列失败。 */
bool fm1_state_task_song_copy(sloop_song_config_t *out);
bool fm1_state_task_song_busy(void);
uint8_t fm1_state_task_song_rc(void);
bool fm1_state_task_song_request_write(const sloop_song_config_t *cfg);
void fm1_state_task_song_refresh(void);
/* 离开 COMPANION 时丢弃尚未提交的写（已发出的 commit / 提交后的重读让它完成）。未启动无效果。 */
void fm1_state_task_song_cancel(void);
/* fm1_ctrl 回执入口（main.c 调用）：只让纯状态机前进一步并唤醒工作壳，不在回调里入队。 */
void fm1_state_task_song_result(const sync_req_t *req, const fm1_result_t *res);

/* ---- COMPANION 采样上传（5E-2 Task 9a；纯状态机 fm1_smp.h）----
 * 工作壳按 SMP_BEGIN → 256B WRITE … → SMP_END 一次一块推进；同一时刻一个会话与一个 outstanding。
 * 每请求预算 1.5s；协议层 rc ≠ 0 或传输失败即停止并保留 rc（0xFF = 传输/超时），**绝不重试 flash 写**。
 * 不写本地 USR 槽、不碰 sloop_store_sample_*：data 由调用方持有到 busy 落下为止（会话只读）。
 * upload 未启动 / 链路不在 / 会话忙 / 参数非法 ⇒ false；info 是同步只读请求（SMP_INFO），不占会话。 */
bool fm1_state_task_smp_upload(uint8_t slot, const uint8_t hdr[EDP_SMP_HDR_LEN], const uint8_t *data, size_t len);
bool fm1_state_task_smp_busy(void);
uint8_t fm1_state_task_smp_rc(void);
bool fm1_state_task_smp_info(uint8_t slot, sloop_store_sample_info_t *out);
/* 同步 SMP_ERASE（整槽，设备侧 ~1s）：与上传会话互斥（上传忙 ⇒ ESP_ERR_INVALID_STATE，不发帧）；
 * 链路不在 ⇒ ESP_ERR_NOT_ALLOWED。返回传输结果，*rc = 设备协议层 rc（0 = 成功）。只在显式诊断 /
 * 页面 ERASE 时调用，不参与快照。 */
esp_err_t fm1_state_task_smp_erase(uint8_t slot, uint8_t *rc);

/* ---- COMPANION DSYN kit（5E-3 Task 13；纯状态机 fm1_dsyn.h）----
 * copy：缓存有效才回 true；未读 ⇒ 登记一次 73 GET 并回 false（页面下一拍再读）。
 * set/head/factory/store/play：只登记并唤醒工作壳（80 ms 防抖、按 lane 合并、STORE 先发待发编辑）；
 * store/play 在 STORE 在飞或已排队时返回 false。flush 让待发编辑立刻下发（松手）。
 * rc：0 = 成功/进行中，1 = PUT 参数 / 3 = 播放中的 STORE，0xFF = 传输/超时/断链。
 * 请求由工作壳经 fm1_session 发；本组接口只取 s_mux 做内存读写，不阻塞在协议上。 */
bool fm1_state_task_dsyn_copy(uint8_t kit, sloop_dsyn_kit_t *out);
bool fm1_state_task_dsyn_set(uint8_t kit, uint8_t lane, const uint8_t sound[22]);
bool fm1_state_task_dsyn_head(uint8_t kit, const char name[8], uint8_t crush, uint8_t src);
bool fm1_state_task_dsyn_factory(uint8_t kit, uint8_t src);
bool fm1_state_task_dsyn_store(void);
bool fm1_state_task_dsyn_play(uint8_t kit, uint8_t lane, uint8_t velocity);
void fm1_state_task_dsyn_flush(void);
bool fm1_state_task_dsyn_busy(void);
uint8_t fm1_state_task_dsyn_rc(void);
/* 页面 Store 横幅：最近一次成功 STORE 之后又有编辑（COMPANION）。 */
bool fm1_state_task_dsyn_unsaved(void);

/* ---- COMPANION FM6 patch / 银行（5E-4 Task 18；纯状态机 fm1_fm6.h）----
 * copy / bank_get / list：缓存有效才回 true；未读 ⇒ 登记一次 68 GET / 70 LIST 并回 false
 * （页面下一拍再读）。send：Live = 最后一次编辑后 150 ms 下发整 patch（True），Store 的显式
 * Send = live=false，立即单发。bank_put / bank_erase 写 flash（NO_RETRY）；成功自动刷新 LIST。
 * 一次一个 outstanding；本组接口只取 s_mux 做内存读写，不阻塞在协议上。
 * rc：0 = 成功/进行中，1 = 参数 / 2 = flash（或空槽 / 备份还原占用）/ 3 = 走带中，
 * 0xFF = 传输/超时/断链。 */
bool fm1_state_task_fm6_copy(uint8_t track, uint8_t patch[SLOOP_FM6_PATCH_SIZE]);
bool fm1_state_task_fm6_refresh(uint8_t track);              /* 显式重读该轨（Read from track） */
bool fm1_state_task_fm6_send(uint8_t track, const uint8_t patch[SLOOP_FM6_PATCH_SIZE], bool live);
bool fm1_state_task_fm6_bank_get(uint8_t index, uint8_t patch[SLOOP_FM6_PATCH_SIZE]);
bool fm1_state_task_fm6_factory_get(uint8_t index, uint8_t patch[SLOOP_FM6_PATCH_SIZE]); /* F1..F8 */
bool fm1_state_task_fm6_bank_put(uint8_t index, const uint8_t patch[SLOOP_FM6_PATCH_SIZE]);
bool fm1_state_task_fm6_bank_erase(uint8_t index);
bool fm1_state_task_fm6_list(edp_fm6_list_t *out);
void fm1_state_task_fm6_bank_refresh(void);
bool fm1_state_task_fm6_busy(void);
uint8_t fm1_state_task_fm6_rc(void);

/* ---- 步数据回灌（DI-80；main.c 的回执回调调用；都不发帧）---- */
/* TRACK 27 的成功回执：track = 设备回显的选中轨（步数据按它选轨）并唤醒工作壳。未启动无效果。 */
void fm1_state_task_sel_echo(uint8_t track);
/* 在步数据互斥内应用一次更新（fn 只做内存写：回执里的读回步 / 钳位回显）。false = 未启动。 */
typedef void (*fm1_state_steps_mutate_fn)(fm1_state_steps_t *steps, void *user);
bool fm1_state_task_steps_mutate(fm1_state_steps_mutate_fn fn, void *user);
/* 请求重读 extras（micro / fill / 锁表）：自源的 LOCK_SET 之后——上游对编辑器自身的写不推 push，锁表只能重读。
 * 未启动无效果。 */
void fm1_state_task_steps_refresh_extras(void);
/* 请求重读第 idx 步（5D-1a 评审 M1）：步类写**失败**的回执——乐观值可能没落到设备，留着会成为下一次整步写的底。
 * 与 push 的单步重读同一条路：工作壳重读该步并顺带重读 extras（4 条只读请求）；步数据区不是当前轨 / 没装载 ⇒
 * 走整轨重载。未启动无效果；不发任何会改变 FM-1 状态的帧。 */
void fm1_state_task_step_refresh(uint8_t idx);

/* ---- 步数据读口（5D-1 的页面经 view.c 调用；只读内存、不发帧）----
 * 数据属于**设备选中轨**，选轨后约 115 ms 内仍是上一轨的：届时以下读口回 false（= 「装载中」）。
 * 要一次读多个字段（整页重画）用 fm1_state_task_steps_copy 取整区副本（放 PSRAM / 静态区，约 1.1KB），
 * 再用 fm1_state_steps_current(&copy, 快照.live.sel) 判断。 */
bool fm1_state_task_steps_copy(fm1_state_steps_t *out);   /* false = 未启动（版本一直变也照交）*/
bool fm1_state_task_steps_valid(void);
bool fm1_state_task_step(uint8_t idx, edp_step_t *out);          /* 合成轨的步；鼓轨 ⇒ false */
bool fm1_state_task_drum_step(uint8_t idx, edp_drum_step_t *out); /* 鼓轨的步；合成轨 ⇒ false */
bool fm1_state_task_micro(uint8_t idx, int8_t *nudge);
bool fm1_state_task_fill(uint8_t idx, uint8_t *cond);            /* 原值 0..3（3 上游按 NORM 播）*/
bool fm1_state_task_locks(edp_lock_t *out);                      /* 整张锁表：n + lock[n] */

/* ---- Late（Store）草稿与 Now/Late（5D-1a Task 4；纯逻辑 fm1_draft.h；只写内存、不发帧；都在 s_mux 内）----
 * Late 下 Sequencer 页的步编辑经执行端写进这里、不入队；SEND 把草稿整份交给 fm1_ctrl 后丢弃草稿。
 * 断链（fm1_state_task_on_link(false)）⇒ 草稿全丢、回 Now。 */
void fm1_state_task_set_late(bool late);                 /* 切换 Now / Late（不做别的：有无草稿由调用方先问）*/
bool fm1_state_task_late(void);
uint8_t fm1_state_task_draft_mask(void);                 /* 位 t = 轨 t 有草稿 */
bool fm1_state_task_draft_copy(uint8_t track, fm1_state_steps_data_t *out); /* 草稿副本（view 读口）；无草稿 ⇒ false */
/* 「当前步数据」副本：有草稿 ⇒ 草稿；否则 ⇒ 步数据区（须就是这条轨的有效数据）。两者都没有 ⇒ false */
bool fm1_state_task_step_current(uint8_t track, fm1_state_steps_data_t *out);
/* Late 下写草稿的第 idx 步（step / drum 恰给一个）：该轨还没有草稿时从步数据区播种。语义同 fm1_draft_put。 */
bool fm1_state_task_draft_put(uint8_t track, uint8_t idx, const edp_step_t *step, const edp_drum_step_t *drum);
/* Late 下的 CLEAR（见 fm1_draft_clear）：返回清掉的非空步数（0 = 本来就空 / 不是 Late / 步数据不可用；
 * 本来就空且该轨原本没有草稿 ⇒ 不留草稿）*/
uint8_t fm1_state_task_draft_clear(uint8_t track, uint8_t len);
void fm1_state_task_draft_drop(uint8_t track);          /* SEND 成功后：丢弃这一轨的草稿 */
void fm1_state_task_drafts_discard(void);               /* 丢弃全部草稿并回 Now；随后整轨重读（草稿期间忽略过步 push）*/
/* ---- 5D-1b Task 5：基底已变（ADR-014 附录 A.9；纯逻辑 fm1_draft.h）----
 * 外源 RELOAD push 落下（on_push）⇒ 有草稿的轨全部置位；自源的 op 8 入队成功后调 fm1_state_task_draft_mark_stale
 * 给那一条轨置位。SEND 成功（draft_drop）/ drafts_discard / draft_discard 把草稿连同标记清掉。页面经 view.c 读掩码。 */
uint8_t fm1_state_task_draft_reload_mask(void);         /* 位 t = 轨 t 有草稿且基底已变 */
void fm1_state_task_draft_mark_stale(uint8_t track);    /* op 8 作用在 track 上：有草稿才置位 */
/* 重载确认对话框的 DISCARD：只丢这一轨的草稿（留在 Late）；与 drafts_discard 一样置 s_trig.full——草稿期间忽略过
 * 这一轨的 STEP_CHANGED push，丢弃后整轨重读对齐设备。 */
void fm1_state_task_draft_discard(uint8_t track);
/* 测试钩子（console `SYNC SIMRELOAD <track>`）：喂一条外源 RELOAD push 给 push 的同一条路径（不带选中轨字节：
 * 设备选中轨与快照 live.sel 都不动）；不发帧。track ≥ NTRK 无操作。 */
void fm1_state_task_sim_reload(uint8_t track);

#ifdef __cplusplus
}
#endif

#endif /* FM1_STATE_TASK_H */
