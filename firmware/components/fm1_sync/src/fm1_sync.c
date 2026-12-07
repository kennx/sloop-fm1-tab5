/* sloop-fm1-tab5 — EditCmd → 编辑器协议请求（ADR-014 附录 A）。
 *
 * 5D-1a Task 4 的音序映射（ADR-014 附录 A.8；字段约定见 fm1_sync.h）：
 *  - 步写一律「读-改-写」，读的是**步数据源**（设备选中轨的步数据区，或 Late 草稿），不是本地引擎的步；
 *  - 合成步的编辑在 edp_step_t 上按 Sloop Go 的线上语义改：关一个开着的步 / CLEAR = 写一个休止步（n=0、REST、
 *    flags/vel/lvl/rat 清 0），该步的锁 / 微调 / 填充不动（协议没有「连锁一起清」的命令：LOCK_SET 的 param ≥ P_COUNT
 *    设备回 rc 1）——与 LOCAL 的 SEQ_STEP_CLEAR（连清 lock/micro/fill）不同，卷帘（5D-1b）定稿；
 *  - CMD_STEP_EDIT 只接单步的 op（NOTE_DEL 按下标 / LVL / RAT / SLIDE / CLEAR）；SPAN 与 NOTE_MOVE / COPY 要改一串
 *    TIE 步（载荷池占不下这么多条、也没有 UI 入口）⇒ 仍拒绝，留 5D-1b；
 *  - CMD_LOCK_FOCUS：联动下 state_apply 把焦点轨 / 聚焦步 / last_param 展开进命令（a=轨 b=绝对步 n=param，
 *    v=1 加锁 / 0 解锁，见 sloop_state.h）；加锁的值取设备快照里**该轨**该参数的现值（上游 LOCK 旋钮从现值起），
 *    解锁不看锁表直接发删锁（设备对不存在的锁回 rc 0 / has 0）⇒ 联动下没有「NO LOCK」这个结果。
 *
 * 5D-1b Task 5 的联动映射（ADR-014 附录 A.9；字节依据 third_party/sloop-fm1/web/EDITOR_PROTOCOL.md「v12: LIVE」
 * 与上游 firmware/src/editor_live.c、ui_layers.c layer_key 的 LY_SONG / LY_MIX 分支）：
 *  - 层键一律 LIVE op 2「layer, 白键 0..15, down 1 / up 0」，白键号 = 协议键号 − 1；按下 + 松开两条一组、NO_RETRY
 *    （协议：切换型请求超时不重发；FILL 保持电平的两条可重试——松开幂等，丢了会锁死 fill_held）。section A..D：LOAD / REQUEST = SAVE 层键 1..4 = 白键 0..3（播放中 = 下一小节、停止 = 立即
 *    装载，与本地 REQUEST / LOAD 的分工同义）、STORE = 键 5..8 = 白键 4..7。**设备上 STORE 到已用过的 section 只武装**
 *    （上游 ui_layers.c：`AGAIN: B`，3 s 内再按一次才存）——一个命令 = 面板上按一次；已用槽要真正存入须在 3 s 内
 *    再发一次。武装态不在 LIVE 状态的 50 字节里，Tab5 侧无从得知，ADR-014 附录 A.9 记为已知差异。
 *    SECTION_ERASE 协议没有等价动作 ⇒ 不翻译（拒绝）；
 *  - SONG / LOOP 模式 = SAVE 层键 13、SONG REC = 键 14（都是翻转键）；REC = LIVE op 4；FILL = GLO 层键 9 按住
 *    （a = 保持电平，按下 / 松开各一条）、键 10 = 下一小节（b = 1 的脉冲；键 10 松开在设备上是空操作，不发）；
 *  - pattern：ROTATE / LENGTH = LIVE op 8 tool 0 / 1，一条、方向取 arg 的符号；TRANSPOSE = tool 2，|arg| 条每半音
 *    一条（Sloop Go 同此）；UNDO / REDO = LIVE op 5。全部 NO_RETRY；op 8 每条各是一次撤销，设备随后推自源 RELOAD
 *    ⇒ 执行端入队成功后 fm1_state_task_mark_self_reload()。CLEAR 仍由执行端用步数据另建空步写；
 *  - chain：LIVE op 9「n, n × section」（参数最多 9 个 ⇒ 载荷，fm1_sync_chain_xlate）；CHAIN_BEGIN 只动本地态、不发
 *    请求；CHAIN_CANCEL 与 CHAIN_COMMIT n = 0 在**设备有链**（LIVE chain_n > 0）时发一条 op 9 [9, 0] 停链（上游 case 9
 *    对 n = 0 只清 chain_n、不动 live_req = 本地「清 chain、保留已排队 section」），没有链时静默受理。
 *  - SEND 的 a（单轨 / SEND ALL = 0xFF / DISCARD = 0x80 | 轨）由 fm1_sync_send_action 判：0xFF 先于标签位匹配。
 */
#include "fm1_sync.h"

#include <stdbool.h>
#include <string.h>

#define FM1_SYNC_G_ENGSEL 20u
#define FM1_SYNC_BPM_MIN 40
#define FM1_SYNC_BPM_MAX 240
#define FM1_SYNC_SECTIONS 4u
#define FM1_SYNC_LIVE_PLAY 1u /* LIVE op 1：0 stop / 1 play / 2 同面板 PLAY 键 */
#define FM1_SYNC_LIVE_REC 4u
#define FM1_SYNC_LIVE_UNDO 5u
#define FM1_SYNC_LIVE_PATTERN 8u
#define FM1_SYNC_LIVE_CHAIN 9u
#define FM1_SYNC_LAYER_GLO 6u /* LIVE op 2 的层号（ui_layers.c LY_SCALE=5 SEL / LY_MIX=6 GLO / LY_SONG=7 SAVE）*/
#define FM1_SYNC_LAYER_SAVE 7u
#define FM1_SYNC_SAVE_KEY_LOOP_SONG 12u /* SAVE 层白键 0..15：0..3 = A..D、4..7 = 存入、12 loop / song、13 SONG REC */
#define FM1_SYNC_SAVE_KEY_SONG_REC 13u
#define FM1_SYNC_GLO_KEY_FILL_HELD 8u /* GLO 层白键：8 fill while held、9 fill the next bar */
#define FM1_SYNC_GLO_KEY_FILL_NEXT 9u
/* 5D-2：LIVE op 3 / 6 / 7 / 10 / 11 / 12 与原始 MIDI 演奏（协议「v12: LIVE」；字节依据 editor_live.c） */
#define FM1_SYNC_LIVE_FX 3u
#define FM1_SYNC_LIVE_ROLL 6u
#define FM1_SYNC_LIVE_ERASE 7u
#define FM1_SYNC_LIVE_THROW 10u
#define FM1_SYNC_LIVE_MASTER 11u
#define FM1_SYNC_LIVE_DRUM 12u
#define FM1_SYNC_LIVE_FX_MAX 27u  /* 上游 PUNCH_NFX：punch_key_of_fx 的 0..26 */
#define FM1_SYNC_CHANNEL_DRUM 10u /* 上游 GLO > MIDI 默认通道：合成 1/2/3、鼓 10（设备配置不读，DI-107） */

/* 鼓 lane → GM canonical 音高（上游 drums.c 的 DRUMS[] 表序；lane 0 = 36 kick） */
static const uint8_t k_gm_note[16] = {36, 35, 38, 39, 42, 46, 44, 37, 40, 43, 48, 49, 51, 70, 63, 56};

/* LIVE op 6 的参数是 4 个（track, note/lane, level, down），放不进 arg[3] ⇒ 长参数表（id = 0、value = 4、
 * 载荷 = 4 字节）。这块缓冲只由本文件的 xlate 写：调用方（state 锁内的执行端）在返回后立刻整组入队，
 * fm1_ctrl 把载荷拷进块池，指针之后失效也无妨；xlate 本身被状态锁串行化。 */
static uint8_t s_roll_args[4];

static bool track_ok(uint32_t track)
{
    return track < FM1_STATE_NTRK;
}

static bool step_ok(uint32_t step)
{
    return step < EDP_NSTEP_MAX;
}

/* 轨号 → MIDI 通道（合成 0..2 = 1..3、鼓轨 = 10；不读设备的 GLO > MIDI 配置，DI-107） */
static uint8_t track_channel(uint32_t track)
{
    return track == FM1_STATE_TRK_DRUM ? FM1_SYNC_CHANNEL_DRUM : (uint8_t)(1u + track);
}

/* 一条原始音符请求（5D-2）：无回复、NO_RETRY；scope = 通道、id = 音高、value = 力度、arg[0] = on/off */
static size_t note_req(sync_req_t out[], size_t cap, uint8_t channel, uint8_t note, uint8_t velocity, bool on)
{
    if (cap == 0) return 0;
    out[0] = (sync_req_t){.kind = SYNC_REQ_NOTE, .scope = channel, .id = note,
                          .value = (int16_t)velocity, .flags = SYNC_REQ_NO_RETRY};
    out[0].arg[0] = on ? 1u : 0u;
    return 1;
}

/* 一条 LIVE op 请求（≤ 3 个参数放 arg[]；更多参数见 s_roll_args 的长参数表）。全部 NO_RETRY：LIVE op 是
 * 与面板同一动作的状态/手势命令，协议要求切换型只发一次，重复发送可能重触发（op 3 接管、op 6 重起 roll） */
static size_t live_op(sync_req_t out[], size_t cap, uint8_t op, const uint8_t args[], size_t n)
{
    if (cap == 0 || n > 3u) return 0;
    out[0] = (sync_req_t){.kind = SYNC_REQ_LIVE_OP, .scope = op, .id = (uint8_t)n, .flags = SYNC_REQ_NO_RETRY};
    for (size_t i = 0; i < n; i++) out[0].arg[i] = args[i];
    return 1;
}

static size_t one(sync_req_t out[], size_t cap, uint8_t kind, uint8_t scope, uint8_t id, int16_t value,
                  uint8_t flags)
{
    if (cap == 0) return 0;
    out[0] = (sync_req_t){.kind = kind, .scope = scope, .id = id, .value = value, .flags = flags};
    return 1;
}

/* 一个层键 = 按下 + 松开两条（NO_RETRY；协议：切换型请求超时不重发）。放不下一对 ⇒ 0 */
static size_t layer_key(sync_req_t out[], size_t cap, uint8_t layer, uint8_t key)
{
    if (cap < 2) return 0;
    out[0] = (sync_req_t){.kind = SYNC_REQ_LIVE, .scope = layer, .id = key, .value = 1, .flags = SYNC_REQ_NO_RETRY};
    out[1] = out[0];
    out[1].value = 0;
    return 2;
}

size_t fm1_sync_xlate(const edit_cmd_t *cmd, const fm1_state_t *snap, sync_req_t out[], size_t cap)
{
    const fm1_state_track_t *tr;
    bool selected;
    int16_t bpm;

    if (cmd == NULL || snap == NULL || out == NULL || cap == 0) return 0;
    switch (cmd->type) {
    case CMD_SET_PARAM:
        if (!track_ok(cmd->a) || cmd->b >= FM1_STATE_P_COUNT) return 0;
        return one(out, cap, SYNC_REQ_TRACK_PARAM, (uint8_t)cmd->a, (uint8_t)cmd->b, (int16_t)cmd->v, 0);
    case CMD_SET_PARAM_BATCH: {
        const sloop_param_pair_t *pairs = cmd->p;
        if (!track_ok(cmd->a) || pairs == NULL || cmd->n == 0 || cmd->n > cap ||
            cmd->n > APP_STATE_PARAM_BATCH_MAX) return 0;
        for (size_t i = 0; i < cmd->n; i++) {
            if (pairs[i].id >= FM1_STATE_P_COUNT) return 0;
        }
        for (size_t i = 0; i < cmd->n; i++) {
            out[i] = (sync_req_t){.kind = SYNC_REQ_TRACK_PARAM, .scope = (uint8_t)cmd->a,
                                  .id = pairs[i].id, .value = pairs[i].v, .flags = 0};
        }
        return cmd->n;
    }
    case CMD_SET_GLOBAL:
        if (cmd->a >= FM1_STATE_G_COUNT) return 0;
        return one(out, cap, SYNC_REQ_SET, 1, (uint8_t)cmd->a, (int16_t)cmd->v, 0);
    case CMD_SET_BPM:
        bpm = (int16_t)cmd->v;
        if (bpm < FM1_SYNC_BPM_MIN) bpm = FM1_SYNC_BPM_MIN;
        if (bpm > FM1_SYNC_BPM_MAX) bpm = FM1_SYNC_BPM_MAX;
        return one(out, cap, SYNC_REQ_SET, 1, FM1_STATE_G_BPM, bpm, 0);
    case CMD_SELECT_TRACK:
    case CMD_SET_TRACK:
        if (!track_ok(cmd->a)) return 0;
        return one(out, cap, SYNC_REQ_TRACK, (uint8_t)cmd->a, 0, 0, 0);
    case CMD_MUTE:
        if (!track_ok(cmd->a)) return 0;
        tr = &snap->tracks[cmd->a];
        return one(out, cap, SYNC_REQ_TRACK_MIX, (uint8_t)cmd->a, !tr->mute, tr->level, 0);
    case CMD_SOLO:
        if (!track_ok(cmd->a) || cap < 2) return 0;
        out[0] = (sync_req_t){.kind = SYNC_REQ_LIVE, .scope = 6, .id = (uint8_t)(4u + cmd->a),
                              .value = 1, .flags = SYNC_REQ_NO_RETRY};
        out[1] = out[0];
        out[1].value = 0;
        return 2;
    case CMD_SET_ENGINE:
        if (!track_ok(cmd->a) || cmd->a == FM1_STATE_TRK_DRUM || cmd->v >= snap->info.nengines) return 0;
        selected = cmd->a == snap->live.sel;
        if (!selected && cap < 2) return 0;
        out[selected ? 0 : 1] = (sync_req_t){.kind = SYNC_REQ_SET, .scope = 1,
                                               .id = FM1_SYNC_G_ENGSEL, .value = (int16_t)cmd->v,
                                               .flags = 0};
        if (!selected) (void)one(out, cap, SYNC_REQ_TRACK, (uint8_t)cmd->a, 0, 0, 0);
        return selected ? 1 : 2;
    case CMD_SET_PRESET:
        if (!track_ok(cmd->a) || cmd->a == FM1_STATE_TRK_DRUM || cmd->v > 0x7F) return 0;
        selected = cmd->a == snap->live.sel;
        if (!selected && cap < 2) return 0;
        out[selected ? 0 : 1] = (sync_req_t){.kind = SYNC_REQ_PRESET,
                                             .scope = snap->tracks[cmd->a].engine,
                                             .id = (uint8_t)cmd->v, .value = 0, .flags = 0};
        if (!selected) (void)one(out, cap, SYNC_REQ_TRACK, (uint8_t)cmd->a, 0, 0, 0);
        return selected ? 1 : 2;
    case CMD_SET_MICRO:
        if (!track_ok(cmd->a) || !step_ok(cmd->b) || (int16_t)cmd->v < EDP_MICRO_MIN ||
            (int16_t)cmd->v > EDP_MICRO_MAX) return 0;
        return one(out, cap, SYNC_REQ_MICRO, (uint8_t)cmd->a, (uint8_t)cmd->b, (int16_t)cmd->v, SYNC_REQ_WRITE);
    case CMD_SET_FILL:
    case CMD_FILL_STEP: /* 联动下 a=轨 b=绝对步（state_apply 已把焦点展开进来）*/
        if (!track_ok(cmd->a) || !step_ok(cmd->b) || cmd->v > 3u) return 0;
        return one(out, cap, SYNC_REQ_FILL, (uint8_t)cmd->a, (uint8_t)cmd->b, (int16_t)cmd->v, SYNC_REQ_WRITE);
    case CMD_LOCK_SET:
    case CMD_LOCK_DEL:
    case CMD_LOCK_FOCUS: {
        /* LOCK：scope=轨 id=步 arg[0]=param arg[1]=带值（1 写 / 0 删）value=v14。DEL 与解锁的 param == P_COUNT
         * （本地 = 清该步全部锁）设备不接受 ⇒ 不翻译。LOCK_FOCUS 的字段展开见文件头。 */
        const bool focus = cmd->type == CMD_LOCK_FOCUS;
        const bool del = cmd->type == CMD_LOCK_DEL || (focus && cmd->v == 0u);
        const uint8_t track = (uint8_t)cmd->a, step = (uint8_t)cmd->b, param = (uint8_t)cmd->n;
        int16_t value;

        if (!track_ok(track) || !step_ok(step) || cmd->n >= FM1_STATE_P_COUNT || (focus && cmd->v > 1u)) return 0;
        value = focus ? snap->tracks[track].params[param] : (int16_t)cmd->v;
        if (one(out, cap, SYNC_REQ_LOCK, track, step, del ? 0 : value, SYNC_REQ_WRITE) == 0) return 0;
        out[0].arg[0] = param;
        out[0].arg[1] = del ? 0u : 1u;
        return 1;
    }
    case CMD_PLAY:
    case CMD_STOP:
    case CMD_PLAY_BUTTON: /* 按下沿 = 同面板 PLAY 键（play / stop）；松开沿由执行端直接接管，这里不翻译 */
        if (cmd->type == CMD_PLAY_BUTTON && cmd->a == 0u) return 0;
        if (one(out, cap, SYNC_REQ_LIVE_OP, FM1_SYNC_LIVE_PLAY, 1, 0, SYNC_REQ_NO_RETRY) == 0) return 0;
        out[0].arg[0] = cmd->type == CMD_PLAY ? 1u : cmd->type == CMD_STOP ? 0u : 2u;
        return 1;
    case CMD_SECTION_LOAD:
    case CMD_SECTION_REQUEST:
        if (cmd->a >= FM1_SYNC_SECTIONS) return 0;
        return layer_key(out, cap, FM1_SYNC_LAYER_SAVE, (uint8_t)cmd->a); /* 协议键 1..4 = 白键 0..3 */
    case CMD_SECTION_STORE:
        if (cmd->a >= FM1_SYNC_SECTIONS) return 0;
        return layer_key(out, cap, FM1_SYNC_LAYER_SAVE, (uint8_t)(4u + cmd->a)); /* 协议键 5..8 = 白键 4..7 */
    case CMD_CHAIN_CANCEL:
    case CMD_CHAIN_COMMIT:
        /* n = 0 且设备有链（LIVE chain_n > 0）⇒ 一条 op 9 [9, 0] 停链：上游 editor_live.c case 9 对 n = 0 只做
         * `chain_n = 0`，不动 live_req——排队的 section 保留，正是本地「清 chain、保留已排队 section」的语义。
         * 没有链 ⇒ 无请求（fm1_sync_accepted_silent）；n ≥ 1 的 COMMIT 走 fm1_sync_chain_xlate。 */
        if (cmd->type == CMD_CHAIN_COMMIT && cmd->n != 0u) return 0;
        if (snap->live.chain_n == 0u) return 0;
        if (one(out, cap, SYNC_REQ_LIVE_OP, FM1_SYNC_LIVE_CHAIN, 1, 0, SYNC_REQ_NO_RETRY) == 0) return 0;
        out[0].arg[0] = 0;
        return 1;
    case CMD_SONG_MODE: /* 与设备现行模式相同 ⇒ 不出请求（执行端先问 fm1_sync_accepted_silent；这里再挡一次：键 13 是翻转键）*/
        if (cmd->a > 1u || fm1_sync_accepted_silent(cmd, snap)) return 0;
        return layer_key(out, cap, FM1_SYNC_LAYER_SAVE, FM1_SYNC_SAVE_KEY_LOOP_SONG);
    case CMD_SONG_REC:
        return layer_key(out, cap, FM1_SYNC_LAYER_SAVE, FM1_SYNC_SAVE_KEY_SONG_REC);
    case CMD_REC_TOGGLE:
        /* LIVE op 4 没有参数，但设备只处理 ≥2 字节的 LIVE 请求（editor_live.c 开头是 `if (na >= 2u)`）且读第一个
         * 参数前不校验个数——上游 web 编辑器与 Sloop Go 都给无参 op 补一个哑参数（`Requests.live`：`it + 0`）。
         * 只发 [4] 时整条请求被设备跳过（REC 不 arm、不开始/停止录音）。 */
        if (one(out, cap, SYNC_REQ_LIVE_OP, FM1_SYNC_LIVE_REC, 1, 0, SYNC_REQ_NO_RETRY) == 0) return 0;
        out[0].arg[0] = 0;
        return 1;
    case CMD_NOTE_ON:
    case CMD_NOTE_OFF: {
        /* 演奏：原始 MIDI 消息（协议「The notes are not SysEx」）。力度 = 命令没有力度字段 ⇒ 默认 100；
         * 松开沿由输入层带回按下时的轨与音高（CMD_NOTE_OFF.a/v），通道仍由轨号决定 */
        const bool on = cmd->type == CMD_NOTE_ON;
        if (!track_ok(cmd->a) || cmd->v > 127u) return 0;
        return note_req(out, cap, track_channel(cmd->a), (uint8_t)cmd->v,
                        on ? (uint8_t)APP_STATE_VEL_DEFAULT : 0u, on);
    }
    case CMD_DRUM_HIT:
        /* 鼓 lane → GM canonical 音高、通道 10；v = 0 是松开 ⇒ note-off（记录自由录音的鼓音符段在这里结束）*/
        if (cmd->a >= 16u || cmd->v > 127u) return 0;
        return note_req(out, cap, FM1_SYNC_CHANNEL_DRUM, k_gm_note[cmd->a], (uint8_t)cmd->v, cmd->v != 0u);
    case CMD_LIVE_FX: {
        /* op 3 punch FX：effect 0..26、on；一次一个（设备自己保证），切换型 ⇒ NO_RETRY */
        const uint8_t args[2] = {(uint8_t)cmd->a, (uint8_t)cmd->v};
        if (cmd->a >= FM1_SYNC_LIVE_FX_MAX || cmd->v > 1u) return 0;
        return live_op(out, cap, FM1_SYNC_LIVE_FX, args, 2);
    }
    case CMD_LIVE_THROW: {
        /* op 10 THROW：bits 1 reverb / 2 echo，0 松 */
        const uint8_t args[1] = {(uint8_t)cmd->a};
        if (cmd->a > 3u) return 0;
        return live_op(out, cap, FM1_SYNC_LIVE_THROW, args, 1);
    }
    case CMD_MASTER: {
        /* op 11 master：0..126 页面电平、127 = 交还 MASTER 旋钮 */
        const uint8_t args[1] = {(uint8_t)cmd->a};
        if (cmd->a > 127u) return 0;
        return live_op(out, cap, FM1_SYNC_LIVE_MASTER, args, 1);
    }
    case CMD_LIVE_ROLL: {
        /* op 6 ROLL：track, note（鼓 lane 0..15）, level 0..3, down；4 个参数 ⇒ 长参数表（见 s_roll_args）*/
        const bool drum = cmd->a == FM1_STATE_TRK_DRUM;
        if (!track_ok(cmd->a) || cmd->v > 3u || cmd->n > 1u || (drum ? cmd->b >= 16u : cmd->b > 127u)) return 0;
        s_roll_args[0] = (uint8_t)cmd->a;
        s_roll_args[1] = (uint8_t)cmd->b;
        s_roll_args[2] = (uint8_t)cmd->v;
        s_roll_args[3] = (uint8_t)cmd->n;
        if (cap == 0) return 0;
        out[0] = (sync_req_t){.kind = SYNC_REQ_LIVE_OP, .scope = FM1_SYNC_LIVE_ROLL, .id = 0,
                              .value = 4, .flags = SYNC_REQ_NO_RETRY, .payload = s_roll_args};
        return 1;
    }
    case CMD_LIVE_ERASE: {
        /* op 7 ERASE：track, note（鼓 lane）, down */
        const uint8_t args[3] = {(uint8_t)cmd->a, (uint8_t)cmd->b, (uint8_t)cmd->n};
        const bool drum = cmd->a == FM1_STATE_TRK_DRUM;
        if (!track_ok(cmd->a) || cmd->n > 1u || (drum ? cmd->b >= 16u : cmd->b > 127u)) return 0;
        return live_op(out, cap, FM1_SYNC_LIVE_ERASE, args, 3);
    }
    case CMD_DRUM_TUNE:
    case CMD_DRUM_DECAY: {
        /* op 12：lane, TUNE + 8 (0..15), DECAY + 4 (0..7)。命令只带一项 ⇒ 另一项取设备 live 状态的解码值 */
        const uint8_t lane = (uint8_t)cmd->a;
        uint8_t args[3];
        if (cmd->a >= 16u) return 0;
        args[0] = lane;
        if (cmd->type == CMD_DRUM_TUNE) {
            if (cmd->v > 15u) return 0;
            args[1] = (uint8_t)cmd->v;
            args[2] = (uint8_t)(snap->live.drum_decay[lane] + 4);
        } else {
            if (cmd->v > 7u) return 0;
            args[1] = (uint8_t)(snap->live.drum_tune[lane] + 8);
            args[2] = (uint8_t)cmd->v;
        }
        return live_op(out, cap, FM1_SYNC_LIVE_DRUM, args, 3);
    }
    case CMD_FILL_CONTROL:
        if (cmd->b > 1u || cmd->a > 1u) return 0;
        if (cmd->b != 0u) return one(out, cap, SYNC_REQ_LIVE, FM1_SYNC_LAYER_GLO, FM1_SYNC_GLO_KEY_FILL_NEXT, 1,
                                    SYNC_REQ_NO_RETRY); /* 翻转 fill_arm：超时不重发 */
        /* 保持电平：按下 / 松开各一条、可重试——松开是幂等的，丢了会让设备的 fill_held 锁死 */
        return one(out, cap, SYNC_REQ_LIVE, FM1_SYNC_LAYER_GLO, FM1_SYNC_GLO_KEY_FILL_HELD, (int16_t)cmd->a, 0);
    case CMD_PATTERN: {
        const int16_t arg = (int16_t)cmd->v;
        size_t n, i;

        if ((int32_t)cmd->b < SEQ_PATTERN_ROTATE || (int32_t)cmd->b > SEQ_PATTERN_REDO) return 0;
        if (cmd->b == SEQ_PATTERN_UNDO || cmd->b == SEQ_PATTERN_REDO) {
            if (one(out, cap, SYNC_REQ_LIVE_OP, FM1_SYNC_LIVE_UNDO, 1, 0, SYNC_REQ_NO_RETRY) == 0) return 0;
            out[0].arg[0] = cmd->b == SEQ_PATTERN_REDO;
            return 1;
        }
        /* CLEAR：执行端用步数据另建空步写（fm1_sync_clear_requests），这里不出请求 */
        if (cmd->b == SEQ_PATTERN_CLEAR || !track_ok(cmd->a) || arg == 0) return 0;
        if (cmd->b == SEQ_PATTERN_TRANSPOSE) {
            if (cmd->a == FM1_STATE_TRK_DRUM) return 0; /* 鼓轨没有音高（本地同拒）*/
            n = (size_t)(arg < 0 ? -arg : arg); /* 每半音一条（Sloop Go 同此）*/
        } else {
            n = 1; /* ROTATE / LENGTH：一步一条，方向 = arg 的符号 */
        }
        if (n > cap) return 0;
        for (i = 0; i < n; i++) {
            out[i] = (sync_req_t){.kind = SYNC_REQ_LIVE_OP, .scope = FM1_SYNC_LIVE_PATTERN, .id = 3,
                                  .flags = SYNC_REQ_NO_RETRY};
            out[i].arg[0] = (uint8_t)cmd->a;
            out[i].arg[1] = cmd->b == SEQ_PATTERN_ROTATE ? 0u : cmd->b == SEQ_PATTERN_LENGTH ? 1u : 2u;
            out[i].arg[2] = arg > 0;
        }
        return n;
    }
        default: /* SECTION_ERASE（协议无等价动作）、CHAIN_BEGIN（本地态）、n ≥ 1 的 CHAIN_COMMIT（fm1_sync_chain_xlate）… */
        return 0;
    }
}

bool fm1_sync_chain_commit_allowed(const fm1_state_t *snap)
{
    return snap != NULL && (snap->live.flags & EDP_LIVE_F_PLAYING) != 0u &&
           (snap->live.flags & EDP_LIVE_F_SONG_PLAYS) == 0u;
}

bool fm1_sync_accepted_silent(const edit_cmd_t *cmd, const fm1_state_t *snap)
{
    if (cmd == NULL || snap == NULL) return false;
    switch (cmd->type) {
    case CMD_CHAIN_BEGIN: return cmd->a < FM1_SYNC_SECTIONS;
    case CMD_CHAIN_CANCEL:
    case CMD_CHAIN_COMMIT: /* n = 0：设备没有链 ⇒ 无请求；有链 ⇒ fm1_sync_xlate 发一条 op 9 [9, 0] 停链 */
        return cmd->n == 0u && snap->live.chain_n == 0u;
    case CMD_SONG_MODE:
        return cmd->a <= 1u && (((snap->live.flags & EDP_LIVE_F_SONG_MODE) != 0u) == (cmd->a != 0u));
    default: return false;
    }
}

fm1_sync_send_t fm1_sync_send_action(uint32_t a, uint8_t *track)
{
    if (a == APP_STATE_SEQ_SEND_ALL) return FM1_SYNC_SEND_ALL; /* 0xFF：先于「0x80 | 轨」匹配 */
    if (a < FM1_STATE_NTRK) {
        if (track != NULL) *track = (uint8_t)a;
        return FM1_SYNC_SEND_TRACK;
    }
    if ((a & APP_STATE_SEQ_DISCARD) != 0u && (a & ~APP_STATE_SEQ_DISCARD) < FM1_STATE_NTRK) {
        if (track != NULL) *track = (uint8_t)(a & ~APP_STATE_SEQ_DISCARD);
        return FM1_SYNC_SEND_DISCARD;
    }
    return FM1_SYNC_SEND_INVALID;
}

bool fm1_sync_chain_xlate(const edit_cmd_t *cmd, sync_req_t *out, uint8_t args[FM1_SYNC_CHAIN_ARGS_MAX])
{
    if (cmd == NULL || out == NULL || args == NULL || cmd->type != CMD_CHAIN_COMMIT || cmd->n == 0u ||
        cmd->n > FM1_SYNC_CHAIN_MAX || cmd->p == NULL) {
        return false;
    }
    const uint8_t *scenes = cmd->p;

    args[0] = (uint8_t)cmd->n;
    for (unsigned i = 0; i < cmd->n; i++) {
        if (scenes[i] > 3u) return false; /* 任一 section 非法：整份不建（本地 COMMIT 同为原子拒绝）*/
        args[1u + i] = scenes[i];
    }
    *out = (sync_req_t){.kind = SYNC_REQ_LIVE_OP, .scope = FM1_SYNC_LIVE_CHAIN, .id = 0,
                        .value = (int16_t)(1u + cmd->n), .flags = SYNC_REQ_NO_RETRY, .payload = args};
    return true; /* 参数 = 1 + n 个，放不进 arg[3] ⇒ 载荷（id = 0、value = 参数个数；入队即拷进块池）*/
}

static void write_begin(fm1_state_t *snap)
{
    snap->version++;
}

static void write_end(fm1_state_t *snap)
{
    snap->version++;
}

static void set_mute(fm1_state_t *snap, uint8_t track, bool mute)
{
    snap->tracks[track].mute = mute;
    snap->tracks[track].params[FM1_STATE_P_MUTE] = mute ? 1 : 0;
    if (mute) snap->live.mutes |= (uint8_t)(1u << track);
    else snap->live.mutes &= (uint8_t)~(1u << track);
}

void fm1_sync_optimistic(fm1_state_t *snap, const edit_cmd_t *cmd)
{
    fm1_state_track_t *tr;
    int16_t bpm;

    if (snap == NULL || cmd == NULL) return;
    write_begin(snap);
    switch (cmd->type) {
    case CMD_SET_PARAM:
        if (!track_ok(cmd->a) || cmd->b >= FM1_STATE_P_COUNT) break;
        tr = &snap->tracks[cmd->a];
        tr->params[cmd->b] = (int16_t)cmd->v;
        if (cmd->b == FM1_STATE_P_LEVEL && cmd->a != FM1_STATE_TRK_DRUM) tr->level = (int16_t)cmd->v;
        if (cmd->b == FM1_STATE_P_MUTE) set_mute(snap, (uint8_t)cmd->a, cmd->v != 0);
        break;
    case CMD_SET_PARAM_BATCH: {
        const sloop_param_pair_t *pairs = cmd->p;
        if (!track_ok(cmd->a) || pairs == NULL) break;
        tr = &snap->tracks[cmd->a];
        for (size_t i = 0; i < cmd->n && i < APP_STATE_PARAM_BATCH_MAX; i++) {
            if (pairs[i].id >= FM1_STATE_P_COUNT) continue;
            tr->params[pairs[i].id] = pairs[i].v;
            if (pairs[i].id == FM1_STATE_P_LEVEL && cmd->a != FM1_STATE_TRK_DRUM) tr->level = pairs[i].v;
            if (pairs[i].id == FM1_STATE_P_MUTE) set_mute(snap, (uint8_t)cmd->a, pairs[i].v != 0);
        }
        break;
    }
    case CMD_SET_GLOBAL:
        if (cmd->a >= FM1_STATE_G_COUNT) break;
        snap->globals[cmd->a] = (int16_t)cmd->v;
        if (cmd->a == FM1_STATE_G_DRLVL) snap->tracks[FM1_STATE_TRK_DRUM].level = (int16_t)cmd->v;
        break;
    case CMD_SET_BPM:
        bpm = (int16_t)cmd->v;
        if (bpm < FM1_SYNC_BPM_MIN) bpm = FM1_SYNC_BPM_MIN;
        if (bpm > FM1_SYNC_BPM_MAX) bpm = FM1_SYNC_BPM_MAX;
        snap->globals[FM1_STATE_G_BPM] = bpm;
        snap->live.bpm = bpm;
        break;
    case CMD_SELECT_TRACK:
    case CMD_SET_TRACK:
        if (track_ok(cmd->a)) snap->live.sel = (uint8_t)cmd->a;
        break;
    case CMD_MUTE:
        if (track_ok(cmd->a)) set_mute(snap, (uint8_t)cmd->a, !snap->tracks[cmd->a].mute);
        break;
    case CMD_SOLO:
        if (track_ok(cmd->a)) snap->live.solos ^= (uint8_t)(1u << cmd->a);
        break;
    case CMD_SET_ENGINE:
        if (track_ok(cmd->a) && cmd->a != FM1_STATE_TRK_DRUM) {
            snap->tracks[cmd->a].engine = (uint8_t)cmd->v;
            snap->need_reload = true;
        }
        break;
    case CMD_SET_PRESET:
        if (track_ok(cmd->a) && cmd->a != FM1_STATE_TRK_DRUM) {
            snap->tracks[cmd->a].preset = (uint8_t)cmd->v;
            snap->need_reload = true;
        }
        break;
    default:
        break;
    }
    write_end(snap);
}

/* 回执回灌（接口注释见 fm1_sync.h）。只写设备回显的值；范围不符（合法请求不会出现）不动快照、不动版本 */
void fm1_sync_result(fm1_state_t *snap, const sync_req_t *req, const fm1_result_t *res)
{
    fm1_state_track_t *tr;
    uint8_t sel;

    if (snap == NULL || req == NULL || res == NULL || !res->ok) return;
    switch (req->kind) {
    case SYNC_REQ_SET:
        if (req->scope > 1 || req->id >= (req->scope == 1 ? FM1_STATE_G_COUNT : FM1_STATE_P_COUNT)) return;
        sel = snap->live.sel;
        if (req->scope == 0 && sel >= FM1_STATE_NTRK) return;
        write_begin(snap);
        if (req->scope == 1) {
            snap->globals[req->id] = res->value;
            if (req->id == FM1_STATE_G_DRLVL) snap->tracks[FM1_STATE_TRK_DRUM].level = res->value;
        } else {
            tr = &snap->tracks[sel];
            tr->params[req->id] = res->value;
            if (req->id == FM1_STATE_P_LEVEL && sel != FM1_STATE_TRK_DRUM) tr->level = res->value;
            if (req->id == FM1_STATE_P_MUTE) set_mute(snap, sel, res->value != 0);
        }
        write_end(snap);
        break;
    case SYNC_REQ_TRACK_PARAM:
        if (req->scope >= FM1_STATE_NTRK || req->id >= FM1_STATE_P_COUNT) return;
        tr = &snap->tracks[req->scope];
        write_begin(snap);
        tr->params[req->id] = res->value;
        if (req->id == FM1_STATE_P_LEVEL && req->scope != FM1_STATE_TRK_DRUM) tr->level = res->value;
        if (req->id == FM1_STATE_P_MUTE) set_mute(snap, req->scope, res->value != 0);
        write_end(snap);
        break;
    case SYNC_REQ_TRACK_MIX:
        if (res->u.mix.track >= FM1_STATE_NTRK) return;
        tr = &snap->tracks[res->u.mix.track];
        write_begin(snap);
        tr->level = res->u.mix.level;
        if (res->u.mix.track == FM1_STATE_TRK_DRUM) snap->globals[FM1_STATE_G_DRLVL] = res->u.mix.level;
        else tr->params[FM1_STATE_P_LEVEL] = res->u.mix.level;
        set_mute(snap, res->u.mix.track, res->u.mix.mute != 0);
        write_end(snap);
        break;
    case SYNC_REQ_TRACK:
        if (res->byte >= FM1_STATE_NTRK) return;
        write_begin(snap);
        snap->live.sel = res->byte;
        write_end(snap);
        break;
    case SYNC_REQ_PRESET:
        sel = snap->live.sel;
        if (sel >= FM1_STATE_TRK_DRUM) return; /* 鼓轨没有预置（xlate 不翻）*/
        write_begin(snap);
        snap->tracks[sel].engine = req->scope;
        snap->tracks[sel].preset = res->byte;
        write_end(snap);
        break;
    case SYNC_REQ_LIVE:
    case SYNC_REQ_LIVE_OP:
        if (res->u.live.sel >= FM1_STATE_NTRK) return;
        write_begin(snap);
        snap->live = res->u.live; /* 回复的 op 是请求的 op（不是 0），不能走 fm1_state_apply_live；状态字节同样是真的 */
        for (unsigned t = 0; t < FM1_STATE_NTRK; t++) set_mute(snap, (uint8_t)t, ((res->u.live.mutes >> t) & 1u) != 0);
        write_end(snap);
        break;
    default:
        break; /* GET / BK / 步类：快照里没有可写的 */
    }
}

fm1_sync_res_t fm1_sync_result_steps(fm1_state_steps_t *sp, const sync_req_t *req, const fm1_result_t *res)
{
    if (sp == NULL || req == NULL || res == NULL || !res->ok || !sp->valid) return FM1_SYNC_RES_NONE;
    const bool write = (req->flags & SYNC_REQ_WRITE) != 0;
    const bool drum_track = sp->d.track == FM1_STATE_TRK_DRUM;
    const fm1_sync_res_t written[] = {FM1_SYNC_RES_NONE, FM1_SYNC_RES_WRITTEN};

    switch (req->kind) {
    case SYNC_REQ_STEP: /* 轨号 / 轨别须与步数据区相符：别的轨的步写不碰选中轨的数据 */
        if (drum_track || req->scope != sp->d.track) return FM1_SYNC_RES_NONE;
        return written[fm1_state_steps_set_synth(sp, req->id, &res->u.step)];
    case SYNC_REQ_DRUM_STEP:
        if (!drum_track) return FM1_SYNC_RES_NONE;
        return written[fm1_state_steps_set_drum(sp, req->id, &res->u.drum)];
    case SYNC_REQ_MICRO:
    case SYNC_REQ_FILL:
    case SYNC_REQ_LOCK:
        /* 读写都只收本轨的：整轨读（micro 64 字节 / fill 位图 / 锁表）与单步回显一样带轨号，别的轨的回执落进来
         * 就让区里装着别的轨的数据却仍 valid；别轨的锁写成功也不该触发本轨的 extras 重读 */
        if (req->scope != sp->d.track) return FM1_SYNC_RES_NONE;
        if (req->kind == SYNC_REQ_MICRO) {
            if (!write) return written[fm1_state_steps_set_extras(sp, &res->u.micro, NULL, NULL)];
            return written[fm1_state_steps_set_micro(sp, req->id, (int8_t)res->value)];
        }
        if (req->kind == SYNC_REQ_FILL) {
            if (!write) return written[fm1_state_steps_set_extras(sp, NULL, &res->u.fill, NULL)];
            return written[fm1_state_steps_set_fill(sp, req->id, (uint8_t)res->value)];
        }
        if (!write) return written[fm1_state_steps_set_extras(sp, NULL, NULL, &res->u.lock)];
        return res->byte == 0 ? FM1_SYNC_RES_EXTRAS : FM1_SYNC_RES_NONE; /* rc 1 越界 / 2 不可锁 / 3 无空槽：设备没改 */
    default:
        return FM1_SYNC_RES_NONE;
    }
}

uint8_t fm1_sync_lock_rc_status(uint8_t rc)
{
    switch (rc) {
    case 0: return SEQ_STATUS_OK;
    case 2: return SEQ_STATUS_INVALID;
    case 3: return SEQ_STATUS_FULL;
    default: return SEQ_STATUS_ERROR;
    }
}

/* ---- 5D-1a Task 4：步编辑的读-改-写、乐观步写、SEND / CLEAR 整组（接口注释见 fm1_sync.h）---- */

bool fm1_sync_is_step_cmd(edit_cmd_type_t type)
{
    return type == CMD_TOGGLE_STEP || type == CMD_ERASE_NOTE || type == CMD_STEP_EDIT ||
           type == CMD_DRUM_STEP_WRITE || type == CMD_STEP_WRITE;
}

/* 「有音」判定（同 state_step_is_on / 上游 sp_on）：n>0 且 time==NOTE */
static bool step_on(const edp_step_t *s)
{
    return s->n > 0 && s->n <= 4u && s->time == EDP_ST_NOTE;
}

/* 2 bit 打包字段 → u32 的 lane l 位段（lane l 在位 2l..2l+1） */
static uint32_t pack2(const uint8_t packed[4], uint8_t lane)
{
    return (uint32_t)((packed[lane / 4u] >> (2u * (lane % 4u))) & 3u) << (2u * lane);
}

static void bits_set(uint8_t *packed, uint8_t k, uint8_t v)
{
    *packed = (uint8_t)((*packed & ~(3u << (2u * k))) | ((v & 3u) << (2u * k)));
}

/* 删掉第 k 个音符（k < n）：其后的音符与它们的 lvl / rat 位依次前移；删完最后一个 = 休止步（同上游 erase_step） */
static void note_remove(edp_step_t *s, uint8_t k)
{
    for (uint8_t i = (uint8_t)(k + 1u); i < s->n; i++) {
        s->note[i - 1u] = s->note[i];
        bits_set(&s->lvl, (uint8_t)(i - 1u), (uint8_t)((s->lvl >> (2u * i)) & 3u));
        bits_set(&s->rat, (uint8_t)(i - 1u), (uint8_t)((s->rat >> (2u * i)) & 3u));
    }
    s->n--;
    s->note[s->n] = 0; /* 空出的槽清 0：载荷规范化（读回值与载荷逐字节可比） */
    bits_set(&s->lvl, s->n, 0);
    bits_set(&s->rat, s->n, 0);
    if (s->n == 0) {
        s->time = EDP_ST_REST;
        s->flags = 0;
        s->vel = 0;
    }
}

static bool note_del(edp_step_t *s, uint8_t note)
{
    if (!step_on(s)) return false;
    for (uint8_t k = 0; k < s->n; k++) {
        if (s->note[k] == note) {
            note_remove(s, k);
            return true;
        }
    }
    return false;
}

/* 合成步的编辑（语义见文件头）。改不了（没这个音 / op 多步 / 值越界）⇒ false */
static bool synth_edit(const edit_cmd_t *cmd, edp_step_t *s)
{
    const sloop_step_edit_t *e = cmd->p;

    switch (cmd->type) {
    case CMD_TOGGLE_STEP:
        if (!step_on(s)) {
            *s = (edp_step_t){.n = 1, .time = EDP_ST_NOTE, .vel = APP_STATE_VEL_DEFAULT};
            s->note[0] = cmd->v != 0u && cmd->v <= 127u ? (uint8_t)cmd->v : APP_STATE_NOTE_DEFAULT;
        } else {
            *s = (edp_step_t){.time = EDP_ST_REST};
        }
        return true;
    case CMD_ERASE_NOTE:
        return cmd->v != 0u && cmd->v <= 127u && note_del(s, (uint8_t)cmd->v);
    case CMD_STEP_EDIT: /* 轨 / 步 / op 的范围已由 fm1_sync_step_xlate 校验 */
        if (e == NULL) return false;
        switch (e->op) {
        case SEQ_STEP_NOTE_DEL:
            if (!step_on(s) || e->index >= s->n) return false;
            note_remove(s, e->index);
            return true;
        case SEQ_STEP_LVL:
        case SEQ_STEP_RAT:
            if (e->value < 0 || e->value > 3 || !step_on(s) || e->index >= s->n) return false;
            bits_set(e->op == SEQ_STEP_LVL ? &s->lvl : &s->rat, e->index, (uint8_t)e->value);
            return true;
        case SEQ_STEP_SLIDE:
            if (e->value < 0 || e->value > 1 || !step_on(s)) return false;
            s->flags = e->value ? (uint8_t)(s->flags | EDP_SF_SLIDE) : (uint8_t)(s->flags & ~EDP_SF_SLIDE);
            return true;
        case SEQ_STEP_CLEAR:
            *s = (edp_step_t){.time = EDP_ST_REST};
            return true;
        default: /* SPAN / NOTE_MOVE / NOTE_COPY：改一串 TIE 步，5D-1b */
            return false;
        }
    default:
        return false;
    }
}

bool fm1_sync_step_xlate(const edit_cmd_t *cmd, const fm1_state_steps_data_t *cur, fm1_sync_step_t *payload,
                         sync_req_t *out)
{
    const sloop_step_edit_t *e = cmd != NULL && cmd->type == CMD_STEP_EDIT ? cmd->p : NULL;
    uint32_t at;

    if (cmd == NULL || cur == NULL || payload == NULL || out == NULL || cur->track >= FM1_STATE_NTRK) return false;
    /* 目标步：STEP_EDIT 在它的 POD 里（track / step），其余命令在 a / b */
    if (e != NULL && (e->op < 0 || e->op > SEQ_STEP_CLEAR || e->track >= FM1_STATE_NTRK)) return false;
    at = e != NULL ? e->step : cmd->b;
    if (at >= cur->nstep) return false;
    const uint8_t idx = (uint8_t)at;

    if (cmd->type == CMD_DRUM_STEP_WRITE) {
        const sloop_dstep_t *d = cmd->p;

        if (d == NULL || cur->track != FM1_STATE_TRK_DRUM) return false;
        payload->drum = (edp_drum_step_t){.idx = idx, .on = (uint16_t)(d->on[0] | ((uint16_t)d->on[1] << 8))};
        for (uint8_t lane = 0; lane < 16u; lane++) { /* 16 lane：on 的 bit l、lvl / rat 的位段 2l */
            payload->drum.lvl |= pack2(d->lvl, lane);
            payload->drum.rat |= pack2(d->rat, lane);
        }
        *out = (sync_req_t){.kind = SYNC_REQ_DRUM_STEP, .id = idx, .flags = SYNC_REQ_WRITE, .payload = &payload->drum};
        return true;
    }
    if (cur->track == FM1_STATE_TRK_DRUM) return false;
    if ((e != NULL ? e->track : cmd->a) != cur->track) return false;
    payload->step = cur->synth[idx];
    if (!synth_edit(cmd, &payload->step)) return false;
    payload->step.cmd = 0;
    payload->step.idx = idx;
    payload->step.track = 0;
    payload->step.has_track = false;
    *out = (sync_req_t){.kind = SYNC_REQ_STEP, .scope = cur->track, .id = idx, .flags = SYNC_REQ_WRITE,
                        .payload = &payload->step};
    return true;
}

fm1_sync_res_t fm1_sync_optimistic_steps(fm1_state_steps_t *steps, const sync_req_t *req)
{
    fm1_result_t res = {.ok = true};

    if (steps == NULL || req == NULL || (req->flags & SYNC_REQ_WRITE) == 0) return FM1_SYNC_RES_NONE;
    res.value = req->value;
    switch (req->kind) {
    case SYNC_REQ_STEP:
    case SYNC_REQ_DRUM_STEP:
        if (req->payload == NULL) return FM1_SYNC_RES_NONE;
        if (req->kind == SYNC_REQ_STEP) res.u.step = *(const edp_step_t *)req->payload;
        else res.u.drum = *(const edp_drum_step_t *)req->payload;
        break;
    case SYNC_REQ_MICRO:
    case SYNC_REQ_FILL:
        break; /* 没有载荷：请求值即乐观值 */
    default:
        return FM1_SYNC_RES_NONE;
    }
    return fm1_sync_result_steps(steps, req, &res);
}

size_t fm1_sync_send_requests(const fm1_state_steps_data_t *draft, sync_req_t out[], size_t cap)
{
    if (draft == NULL || out == NULL || draft->track >= FM1_STATE_NTRK || draft->nstep == 0 ||
        draft->nstep > cap) return 0;
    const bool drum = draft->track == FM1_STATE_TRK_DRUM;

    for (uint8_t i = 0; i < draft->nstep; i++) {
        out[i] = (sync_req_t){
            .kind = drum ? SYNC_REQ_DRUM_STEP : SYNC_REQ_STEP,
            .scope = drum ? 0u : draft->track,
            .id = i,
            .flags = SYNC_REQ_WRITE,
            .payload = drum ? (const void *)&draft->drum[i] : (const void *)&draft->synth[i],
        };
    }
    return draft->nstep;
}

size_t fm1_sync_clear_requests(const fm1_state_steps_data_t *cur, uint8_t len, sync_req_t out[], size_t cap)
{
    static const edp_step_t k_rest = {.time = EDP_ST_REST};
    static const edp_drum_step_t k_empty;
    size_t n = 0;

    if (cur == NULL || out == NULL || cur->track >= FM1_STATE_NTRK) return 0;
    const bool drum = cur->track == FM1_STATE_TRK_DRUM;

    if (len > cur->nstep) len = cur->nstep;
    for (uint8_t i = 0; i < len && n < cap; i++) {
        const bool active = drum ? cur->drum[i].on != 0 : (cur->synth[i].n != 0 || cur->synth[i].time != EDP_ST_REST);
        if (!active) continue;
        out[n++] = (sync_req_t){
            .kind = drum ? SYNC_REQ_DRUM_STEP : SYNC_REQ_STEP,
            .scope = drum ? 0u : cur->track,
            .id = i,
            .flags = SYNC_REQ_WRITE,
            .payload = drum ? (const void *)&k_empty : (const void *)&k_rest,
        };
    }
    return n;
}

size_t fm1_sync_step_write_requests(const edit_cmd_t *cmd, sync_req_t *out, edp_step_t *payloads, size_t max)
{
    if (cmd == NULL || out == NULL || payloads == NULL) return 0;
    const sloop_step_batch_t *batch = cmd->p;
    /* 整批先校验、后写载荷（载荷校验与 LOCAL 执行端同一份 sloop_step_batch_valid）：任一条非法就一条请求都不生成
     * （执行端据此整组拒绝，不留半批） */
    if (!track_ok(cmd->a) || cmd->a == FM1_STATE_TRK_DRUM || cmd->n > max || !sloop_step_batch_valid(cmd)) return 0;
    _Static_assert(EDP_NSTEP_MAX == SLOOP_STEP_BATCH_NMAX, "整步写的条数上限 = 上游 NSTEP");
    for (uint32_t i = 0; i < cmd->n; i++) {
        const sloop_step_t *st = &batch[i].step;
        payloads[i] = (edp_step_t){
            .idx = batch[i].idx,
            .n = st->n,
            .note = {st->note[0], st->note[1], st->note[2], st->note[3]},
            .time = st->time,
            .flags = (uint8_t)(st->flags & (EDP_SF_ACCENT | EDP_SF_SLIDE)),
            .vel = st->vel,
            .lvl = st->lvl,
            .rat = st->rat,
        };
        out[i] = (sync_req_t){.kind = SYNC_REQ_STEP, .scope = (uint8_t)cmd->a, .id = batch[i].idx,
                              .flags = SYNC_REQ_WRITE, .payload = &payloads[i]};
    }
    return cmd->n;
}
