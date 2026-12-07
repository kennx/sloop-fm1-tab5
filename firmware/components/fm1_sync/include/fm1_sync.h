/*
 * sloop-fm1-tab5 — EditCmd → FM-1 请求翻译与设备快照乐观更新（5C-3，ADR-014 附录 A）。
 * 纯 C、无 RTOS/USB/IDF 依赖；生产者由 main.c 接到 fm1_ctrl_task_enqueue。
 * 5D-1a Task 4 起另有音序映射（ADR-014 附录 A.8）：步编辑（读-改-写）、micro / fill / lock、走带，
 * 以及 Late 草稿的 SEND / CLEAR 整组请求。
 */
#ifndef FM1_SYNC_H
#define FM1_SYNC_H

#include <stddef.h>
#include <stdint.h>

#include "fm1_ctrl.h"
#include "fm1_state.h"
#include "sloop_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 翻译一条编辑命令。返回请求数（0..2，批量参数最多 APP_STATE_PARAM_BATCH_MAX）；
 * 返回 0 = 没有映射或输入非法，out 不写。容量不足以容纳整条命令时整条拒绝，不部分翻译。
 * CMD_SETTINGS_SET 等本地设置由 state_apply 在调用执行端之前分流，不会到这里请求远端写。
 * 5D-1a：音序命令里**不需要当前步数据**的在这里翻译——SET_MICRO / SET_FILL / FILL_STEP（a=轨 b=绝对步，
 * 联动下由 state_apply 把焦点展开进命令）、LOCK_SET / DEL / LOCK_FOCUS（见 fm1_sync.c 文件头）、PLAY / STOP /
 * PLAY_BUTTON（LIVE op 1：PLAY = 1、STOP = 0、PLAY_BUTTON 按下 = 2「同面板 PLAY 键」；松开沿由执行端直接
 * 接管、不发请求）。要读当前步的（TOGGLE_STEP / ERASE_NOTE / STEP_EDIT / DRUM_STEP_WRITE）走 fm1_sync_step_xlate，
 * 整步写（STEP_WRITE）走 fm1_sync_step_write_requests。
 * 5D-1b Task 5：section / song / REC / FILL / pattern 在这里翻译（按下 + 松开两条、TRANSPOSE 每半音一条）；chain 走
 * fm1_sync_chain_xlate，本地态与同模式 SONG_MODE 走 fm1_sync_accepted_silent。
 * 5D-2 Task 2：演奏音符（CMD_NOTE_ON/OFF、CMD_DRUM_HIT）翻成 SYNC_REQ_NOTE；LIVE op 3/6/7/10/11/12 按规格 §3.1
 * 映射。**op 6（ROLL）有 4 个参数、放不进 arg[3] ⇒ 请求带 payload，指向 fm1_sync.c 内的静态 4 字节缓冲**：
 * 调用方必须在**下一次调用 fm1_sync_xlate 之前**把这条请求整组入队（入队即把载荷拷进 fm1_ctrl 的块池），
 * 不得缓存请求或跨调用使用它的 payload。xlate 本身由状态锁串行化（唯一生产调用方是 main.c 的执行端）。 */
size_t fm1_sync_xlate(const edit_cmd_t *cmd, const fm1_state_t *snap, sync_req_t out[], size_t cap);
/* ---- 5D-1b Task 5：transport / section / chain / song / pattern（ADR-014 附录 A.9；语义与依据见 fm1_sync.c 文件头）---- */
#define FM1_SYNC_CHAIN_MAX 8u       /* 上游 CHAIN_MAX：chain 的 section 数上限 */
#define FM1_SYNC_CHAIN_ARGS_MAX 9u  /* LIVE op 9 的参数：n + n × section */

/* 受理但**不发请求**的命令（执行端在 fm1_sync_xlate 之前先问；回 true 即已应用）：CHAIN_BEGIN 只动本地态；
 * CHAIN_CANCEL 与 CHAIN_COMMIT n = 0 在设备**没有链**（LIVE chain_n == 0）时同理——有链则由 fm1_sync_xlate 发一条
 * LIVE op 9 [9, 0] 停链（控制器裁决，覆盖「n = 0 ⇒ 无请求」）；CMD_SONG_MODE 的请求模式 = 设备现行模式（LIVE 状态位 2）
 * ⇒ 无操作——键 13 是翻转键，发出去反而切错。 */
bool fm1_sync_accepted_silent(const edit_cmd_t *cmd, const fm1_state_t *snap);
/* CHAIN_COMMIT 的走带前提与 LOCAL 相同：loop 正在播放且 SONG 未在播放；否则执行端拒绝，不得把设备忽略的 op 9 当成功。 */
bool fm1_sync_chain_commit_allowed(const fm1_state_t *snap);
/* CMD_SEQ_SEND 的 a → 执行端动作（纯判定，main.c 的 exec_send_cmd 据此分派）：0..3 单轨发送、APP_STATE_SEQ_SEND_ALL
 * （0xFF）全部、APP_STATE_SEQ_DISCARD | 轨 丢弃单轨；其余 ⇒ INVALID。track 可空；非单轨 / 丢弃时不动。 */
typedef enum { FM1_SYNC_SEND_INVALID = 0, FM1_SYNC_SEND_TRACK, FM1_SYNC_SEND_ALL, FM1_SYNC_SEND_DISCARD } fm1_sync_send_t;
fm1_sync_send_t fm1_sync_send_action(uint32_t a, uint8_t *track);
/* CMD_CHAIN_COMMIT（n = 1..8）⇒ LIVE op 9「n, n × section 0..3」（n = 1..8；只建 chain 的那一次，n = 0 见上）。参数最多 9 个、
 * 放不进 sync_req_t 的 arg[3] ⇒ 放进调用方的 args[FM1_SYNC_CHAIN_ARGS_MAX]，请求带载荷（kind LIVE_OP、scope 9、
 * id = 0、value = 参数个数、NO_RETRY）。cmd 不是 COMMIT、n == 0 / > 8、p 为空、任一 section > 3 ⇒ false、不写。 */
bool fm1_sync_chain_xlate(const edit_cmd_t *cmd, sync_req_t *out, uint8_t args[FM1_SYNC_CHAIN_ARGS_MAX]);

/* 入队成功后同步更新设备快照；设备 push / 重载的真值随后覆盖。引擎/预置只更新选择字段并置
 * need_reload，不伪造整份新参数集。调用方负责用 fm1_state_task 的互斥发布这次更新。 */
void fm1_sync_optimistic(fm1_state_t *snap, const edit_cmd_t *cmd);

/* 回执回灌（DI-80，5D-0 Task 4）：把一条**成功**回执里的设备值写进快照——SET / TRACK_PARAM 的钳位回显（电平 /
 * 静音视图跟随）、TRACK_MIX 的 level / mute、TRACK 的选中轨、PRESET 实际应用的下标（落在当时的 live.sel 轨上：换非选中轨
 * 的预置 = 先 TRACK 后 PRESET，回执按队列顺序到达）、LIVE / LIVE_OP 回复里的整份状态。GET / BK / 步类没有可写的 ⇒ 不动。
 * 调用方在 fm1_ctrl 的回执回调里、于 fm1_state_task_mutate 内逐条调用：回调按**队列顺序**到来（内核只在队头弹出时回调，
 * 被合并掉的 SET 从没进过队列、没有回执），所以最后一次回执对应最后一次入队的编辑，快照收敛到设备的最新值；中间的
 * 回执可能短暂盖掉更晚编辑的乐观值，但那正是设备此刻的真实值。失败回执不调用（乐观值留着，等 push / 重载）。 */
void fm1_sync_result(fm1_state_t *snap, const sync_req_t *req, const fm1_result_t *res);

typedef enum {
    FM1_SYNC_RES_NONE = 0,     /* 没有可写的（无关 kind、失败回执、步数据区不是这条轨 / 没装载、下标越界）*/
    FM1_SYNC_RES_WRITTEN,      /* 已写进步数据区 */
    FM1_SYNC_RES_EXTRAS,       /* 自源 LOCK_SET 成功：锁表变了但回复里没有整张表 ⇒ 调用方请求重读 extras */
} fm1_sync_res_t;
/* 步类回执回灌到步数据区：STEP / DRUM_STEP 的读回步（写请求 = 写后读回；轨别 / 轨号须与步数据区相符）、MICRO / FILL 单步写的
 * 钳位回显与整轨读、LOCK_GET 的整张表。 */
fm1_sync_res_t fm1_sync_result_steps(fm1_state_steps_t *steps, const sync_req_t *req, const fm1_result_t *res);
/* 锁写回执的设备侧结果码 → seq_status（ADR-014 附录 A.8；受理时写的是 OK，设备改没改成由这条改写）：
 * rc 0 设备已改 ⇒ OK、2 参数不可锁 ⇒ INVALID、3 锁表无空槽 ⇒ FULL、其余（1 越界…）⇒ ERROR。
 * 纯映射：main.c 的回执回调与 host 单测共用同一份。 */
uint8_t fm1_sync_lock_rc_status(uint8_t rc);

/* ---- 5D-1a Task 4：音序映射（ADR-014 附录 A.8）---- */

/* 走步命令路径的 edit_cmd_type（执行端据此进 exec_step_edit）：读-改-写的四种要读该轨当前步才能构造写请求；
 * CMD_STEP_WRITE 不读——整步已在命令里。纯判定，不校验参数 */
bool fm1_sync_is_step_cmd(edit_cmd_type_t type);

typedef struct {
    edp_step_t step;      /* SYNC_REQ_STEP 的载荷 */
    edp_drum_step_t drum; /* SYNC_REQ_DRUM_STEP 的载荷 */
} fm1_sync_step_t;

/* 步命令 → 一条写请求。cur = 该轨「当前步数据」（设备选中轨的步数据区，或 Late 草稿），*payload = 载荷存放处
 * （out->payload 指向它，入队前须有效）。轨号 / 步号越界、轨别不符、载荷为空 ⇒ false。
 *  - CMD_DRUM_STEP_WRITE：整步替换，**信任 cmd.p**（sloop_dstep_t）——发送方（Sequencer 页）已经经 view 步读口
 *    以设备步为底做过读-改-写，命令里没有「改了哪个 lane」的信息，执行端重读也无从合并；只借 cur 校验
 *    「该轨就是鼓轨」与步号。读与写之间的窗口同 LOCAL（DI-85）。
 *  - CMD_TOGGLE_STEP / ERASE_NOTE / STEP_EDIT（合成轨）：在 cur->synth[步] 上改出新的整步（语义见 fm1_sync.c），
 *    写回 TRACK_STEP 30，不动该步的锁 / 微调 / 填充。 */
bool fm1_sync_step_xlate(const edit_cmd_t *cmd, const fm1_state_steps_data_t *cur, fm1_sync_step_t *payload,
                         sync_req_t *out);

/* 入队成功后的步数据区乐观更新（Now 下）：把请求要写的值当作回显回灌——步 = 载荷、micro / fill = 请求值。
 * 回执到达时 fm1_sync_result_steps 以设备读回值覆盖；失败回执不来 ⇒ 乐观值留着。只写步数据区就是该轨的情形
 * （fm1_sync_result_steps 的守卫），LOCK 不乐观（回执后重读 extras）。 */
fm1_sync_res_t fm1_sync_optimistic_steps(fm1_state_steps_t *steps, const sync_req_t *req);

/* Late 草稿整份下发（SEND）：draft->nstep 条写请求按步号 0..nstep−1 排列（含空步），合成轨 = TRACK_STEP、
 * 鼓轨 = DRUM_STEP；载荷指向 draft->synth[] / drum[]（入队把数据拷进块池，之后 draft 可丢）。cap 不足 ⇒ 0。 */
size_t fm1_sync_send_requests(const fm1_state_steps_data_t *draft, sync_req_t out[], size_t cap);
/* 清空（CLEAR，Sloop Go clearPattern 的口径）：LEN（len）之内**非空**的步各一条空步写（合成：休止步 n=0 time=REST；
 * 鼓：无 lane）；LEN 之外与已空的步不发。载荷是模块内的常量空步。返回条数（0 = 没有可清的）。 */
size_t fm1_sync_clear_requests(const fm1_state_steps_data_t *cur, uint8_t len, sync_req_t out[], size_t cap);

/* ---- 5D-1b Task 2：整步写 ---- */

/* 整步写（CMD_STEP_WRITE：钢琴卷帘手势改过的所有步整批提交，载荷契约见 sloop_state.h）：每条一条 TRACK_STEP 写请求
 * {scope=轨, id=idx, flags=SYNC_REQ_WRITE, payload=&payloads[i]}，**不读设备步**（整步在命令里）、不改条目顺序，
 * 返回条数 = cmd->n。载荷逐字段取自条目：idx / n / note[4] / time / flags & 3（线上只有 ACCENT / SLIDE）/ vel / lvl / rat；
 * cmd / track / has_track 为 0 / false（TRACK_STEP 的轨号在 scope）；条目的 micro / fill 忽略（另一组命令）。
 * 非法 ⇒ 0 且 out / payloads 一个字节不写（整批预检，调用方据此整组拒绝）：cmd 不是 STEP_WRITE、p 为空、n == 0 或 > 64、
 * 轨号 ≥ 3（鼓轨没有合成步）、idx ≥ 64 或重复、单步 n > 4、time > 2、任一 note > 127、max < n。 */
size_t fm1_sync_step_write_requests(const edit_cmd_t *cmd, sync_req_t *out, edp_step_t *payloads, size_t max);

#ifdef __cplusplus
}
#endif

#endif /* FM1_SYNC_H */
