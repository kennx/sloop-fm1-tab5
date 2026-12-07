/* Sequencer 页的鼓 lane 名与 EDIT 层步工具。 */
#include "page_seq_tools.h"

#include <stdio.h>

#include "page_seq.h"
#include "page_seq_internal.h"
#include "view.h"

/* 鼓 lane 短名：与上游 drums.c 的 LANE_SHORT 一致（上游是 static 表、没有公共头；这里只做显示，
 * 不把 vendored 头引进 UI。改上游名字时同步这张 16 项表）。 */
static const char *const k_lane_name[16] = {
    "KICK", "KICK2", "SNARE", "CLAP", "HAT", "OPEN", "PEDAL", "RIM",
    "SNR2", "TOM L", "TOM H", "CRASH", "RIDE", "SHAKE", "CONGA", "BELL"};

const char *sloop_ui_seq_lane_name(uint8_t lane)
{
    return lane < 16u ? k_lane_name[lane] : "?";
}

/* EDIT 层步工具的唯一实现（input.c 的 ACT_STEP_* 派发）：目标 = 选中轨 × 页内选中步，一条状态层命令 →
 * 回读 seq_status → 结果文本进提示邮箱（状态行与 console `KEY` 回显同源）。非 SEQUENCER 页为空操作。
 * 读的是 view 步读口（COMPANION = 设备真值）、写走 state_apply（COMPANION 由执行端下发）——与页面的鼓格
 * 编辑同一口径。锁 / fill 的范围 = 光标步在本轨 LEN 之内（R12：不要求有音）；冻结先于其余判定
 * （冻结时锁表读回 0 条，先查会把解锁误报成 NO LOCK）。快照只有 st 这一份（R13：输入任务栈上至多一份
 * app_state_t）。结果码：app_seq_status_t（OK / NOT_FOUND / INVALID / FULL / FROZEN / BLOCKED…）。 */
void sloop_ui_step_tool(uint8_t tool_id)
{
    static const char *const k_fill_name[3] = {"NORMAL", "FILL ONLY", "NO FILL"};
    char text[SEQ_TEXT_LEN];
    uint8_t error = 1, status;

    if (tool_id > SLOOP_STEP_TOOL_FILL || !sloop_ui_seq_page_active()) return;

    app_state_t st;
    state_get_copy(&st);
    const uint8_t track = sloop_ui_selected_track();
    const uint8_t step = page_seq_cursor_step();
    const bool in_len = step < sloop_ui_seq_len(track);
    const bool has_param = st.last_param.id != 0xFFu && st.last_param.track == track;

    if (tool_id == SLOOP_STEP_TOOL_FILL) {
        uint8_t bitmap[SLOOP_UI_FILL_BYTES] = {0};
        uint8_t cur = 3u; /* raw 3 = NORMAL（上游同） */
        edit_cmd_t cmd = {.type = CMD_SET_FILL, .a = track, .b = step, .v = 0};
        if (sloop_ui_fill(track, bitmap)) cur = seq_get2(bitmap, step) & 3u;
        cmd.v = (uint16_t)(((cur == 3u ? 0u : cur) + 1u) % 3u);
        if (sloop_seq_frozen()) {
            status = SEQ_STATUS_FROZEN;
        } else if (!in_len) {
            status = SEQ_STATUS_NOT_FOUND; /* 光标步在本轨 LEN 之外 */
        } else {
            state_apply(&cmd);
            status = state_read_seq_status();
        }
        switch (status) {
        case SEQ_STATUS_OK: snprintf(text, sizeof(text), "FILL %s", k_fill_name[cmd.v]); error = 0; break;
        case SEQ_STATUS_NOT_FOUND: snprintf(text, sizeof(text), "NO STEP"); break;
        case SEQ_STATUS_FROZEN: snprintf(text, sizeof(text), "FROZEN"); error = 0; break;
        default: snprintf(text, sizeof(text), "FILL ERROR"); break;
        }
    } else {
        const bool lock = tool_id == SLOOP_STEP_TOOL_LOCK;
        const edit_cmd_t cmd = {.type = lock ? CMD_LOCK_SET : CMD_LOCK_DEL,
                                .a = track, .b = step, .n = st.last_param.id};
        if (sloop_seq_frozen()) {
            status = SEQ_STATUS_FROZEN;
        } else if (!in_len || !has_param) {
            status = SEQ_STATUS_NOT_FOUND;
        } else if (lock) {
            /* 锁值 = 该轨当前参数（上游 LOCK 旋钮从现值起）：COMPANION = 设备 TRACK_DUMP 的线上值 */
            edit_cmd_t set = cmd;
            set.v = (uint16_t)sloop_ui_param_value(track, st.last_param.id);
            state_apply(&set);
            status = state_read_seq_status();
        } else {
            /* 解锁：该键有锁才删（读锁表 = view 步读口） */
            sloop_lock_t locks[SLOOP_UI_NLOCK];
            const uint8_t n = sloop_ui_locks(track, locks);
            bool found = false;
            for (uint8_t i = 0; i < n && !found; i++) found = locks[i].step == step && locks[i].param == st.last_param.id;
            if (!found) {
                status = SEQ_STATUS_NOT_FOUND;
            } else {
                state_apply(&cmd);
                status = state_read_seq_status();
            }
        }
        switch (status) {
        case SEQ_STATUS_OK:
            if (lock) {
                char label[12] = "";
                sloop_desc_t d;
                if (sloop_ui_desc_track(track, st.last_param.id, &d)) snprintf(label, sizeof(label), "%s", d.label);
                snprintf(text, sizeof(text), "LOCKED %s", label);
            } else {
                snprintf(text, sizeof(text), "UNLOCKED");
            }
            error = 0;
            break;
        case SEQ_STATUS_NOT_FOUND:
            snprintf(text, sizeof(text), "%s", !in_len ? "NO STEP" : !has_param ? "NO PARAM" : "NO LOCK");
            break;
        case SEQ_STATUS_INVALID: snprintf(text, sizeof(text), "%s", lock ? "NOT LOCKABLE" : "INVALID"); break;
        case SEQ_STATUS_FULL: snprintf(text, sizeof(text), "LOCK TABLE FULL"); break;
        case SEQ_STATUS_FROZEN: snprintf(text, sizeof(text), "FROZEN"); error = 0; break;
        default: snprintf(text, sizeof(text), "%s ERROR", lock ? "LOCK" : "UNLOCK"); break;
        }
    }
    page_seq_hint(text, error);
}

/* EDIT 层 Aa+a–g：删除光标步里所有该音级的音符（按音级匹配、跨八度；命令按精确音符）。音从 view 步读口读
 * （COMPANION = 设备步），CMD_ERASE_NOTE 显式带绝对步号、经 state_apply（COMPANION 由执行端下发）。
 * 合成轨专用（鼓轨没有音名）；非 SEQUENCER 页为空操作。 */
void sloop_ui_step_erase(uint8_t pitch_class)
{
    if (!sloop_ui_seq_page_active()) return;
    const uint8_t track = sloop_ui_selected_track();
    sloop_ui_step_t s;
    if (track >= SEQ_DRUM || !sloop_ui_step(track, page_seq_cursor_step(), &s)) return;
    if (!state_step_is_on(s.synth.n, s.synth.time)) return;
    for (uint8_t k = 0; k < s.synth.n && k < 4u; k++) {
        const uint8_t note = s.synth.note[k];
        if (note == 0 || (int8_t)(note % 12u) != (int8_t)pitch_class) continue;
        const edit_cmd_t cmd = {.type = CMD_ERASE_NOTE, .a = track, .b = page_seq_cursor_step(), .v = note};
        state_apply(&cmd);
    }
}
