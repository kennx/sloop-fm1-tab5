#!/usr/bin/env python3
"""TEMP（不入库；结果抄进证据 rev-mutation.txt）：5D-0 评审修复波——fm1_state.c / fm1_sync.c 的变异检查。

每条变异把源文件里恰好一处片段替换掉，用同一套 host 用例（fm1-state-test / fm1-sync-test 的编译命令）重编重跑：
任一相关二进制 rc != 0 ⇒ 杀。等价变异体（守卫与下层函数的检查重复）如实记存活。
"""
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
FW = REPO / "firmware" / "components"
UP = REPO / "third_party" / "sloop-fm1" / "firmware"
CC = ["gcc", "-std=c11", "-O2", "-Wall", "-Wextra"]
STATE_INC = ["-I", str(FW / "fm1_state/include"), "-I", str(FW / "editor_proto/include"), "-I", str(UP / "src"), "-I", str(UP / "hal")]
SYNC_INC = ["-I", str(FW / "fm1_sync/include"), "-I", str(FW / "sloop_state/include"), "-I", str(FW / "sloop_core/include"),
            "-I", str(FW / "sloop_state/test/stub"), "-I", str(FW / "fm1_ctrl/include"), "-I", str(FW / "fm1_state/include"),
            "-I", str(FW / "editor_proto/include")]

STATE = "fm1_state.c"
SYNC = "fm1_sync.c"
M = [  # (file, 说明, old, new)
 (STATE, "steps_fail 不清 valid", "    sp->valid = false;\n    sp->loads_failed++;", "    sp->valid = true;\n    sp->loads_failed++;"),
 (STATE, "commit 置 invalid", "    sp->valid = true;\n    sp->loads_ok++;", "    sp->valid = false;\n    sp->loads_ok++;"),
 (STATE, "commit 不计 loads_ok", "    sp->loads_ok++;", "    ;"),
 (STATE, "commit 接受 nstep 0", "data->nstep == 0 || data->nstep > EDP_NSTEP_MAX", "data->nstep > EDP_NSTEP_MAX"),
 (STATE, "commit 接受 nstep 65", "data->nstep == 0 || data->nstep > EDP_NSTEP_MAX", "data->nstep == 0 || data->nstep > EDP_NSTEP_MAX + 1"),
 (STATE, "下标 ≤ nstep", "    return idx < sp->d.nstep &&", "    return idx <= sp->d.nstep &&"),
 (STATE, "轨别判反", "(sp->d.track == FM1_STATE_TRK_DRUM) == drum;", "(sp->d.track == FM1_STATE_TRK_DRUM) != drum;"),
 (STATE, "set_synth 写到步 0", "    sp->d.synth[idx] = *step;", "    sp->d.synth[0] = *step;"),
 (STATE, "set_drum 写到步 0", "    sp->d.drum[idx] = *step;", "    sp->d.drum[0] = *step;"),
 (STATE, "set_extras 丢 micro", "    if (micro) sp->d.micro = *micro;", "    ;"),
 (STATE, "set_extras 丢锁表", "    if (lock) sp->d.locks = *lock;", "    ;"),
 (STATE, "set_micro 写到步 0", "    sp->d.micro.all[idx] = nudge;", "    sp->d.micro.all[0] = nudge;"),
 (STATE, "set_fill 位序错", "2u * (idx & 3u)", "2u * (idx % 3u)"),
 (STATE, "set_fill 掩 1 bit", "((cond & 3u) << shift)", "((cond & 1u) << shift)"),
 (STATE, "copy 不看版本稳定", "        if (sp->version == v1) return true;", "        return true;"),
 (STATE, "copy 不看奇数", "        const uint32_t v1 = sp->version;\n        if (v1 & 1u) continue;", "        const uint32_t v1 = sp->version;\n        ;"),
 (STATE, "current 不看 valid", "    return sp != NULL && sp->valid && sp->d.track == sel;", "    return sp != NULL && sp->d.track == sel;"),
 (STATE, "get_synth 不看 valid", "    if (!sp || !out || !sp->valid || !step_idx_ok(sp, idx, false)) return false;", "    if (!sp || !out || !step_idx_ok(sp, idx, false)) return false;"),
 (STATE, "micro 下标 ≤", "    if (!sp || !nudge || !sp->valid || idx >= sp->d.nstep) return false;", "    if (!sp || !nudge || !sp->valid || idx > sp->d.nstep) return false;"),
 (STATE, "trig_step 不查越界", "if (!sp || !push || push->a0 >= sp->d.nstep ||", "if (!sp || !push ||"),
 (STATE, "trig_step 他轨判反", "push->track != sp->d.track)) {", "push->track == sp->d.track)) {"),
 (STATE, "trig_step 不置 quiet", "    t->quiet = true;\n    t->last_ms = now_ms;", "    t->last_ms = now_ms;"),
 (STATE, "trig_step 不记时刻", "    t->quiet = true;\n    t->last_ms = now_ms;", "    t->quiet = true;"),
 (STATE, "trig_done 整轨全清（丢装载期间的 push）", "        t->pending &= ~started;", "        t->pending = 0;"),
 (STATE, "trig_done 无条件清 quiet", "        if (t->pending == 0) t->quiet = false;", "        t->quiet = false;"),
 (STATE, "trig_done 整轨不清 full", "        t->full = false;\n        t->pending &= ~started;", "        t->pending &= ~started;"),
 (STATE, "trig_done 单步不清位", "        t->pending &= ~done_steps;", "        ;"),
 (STATE, "trig_quiet 边界 <", ">= FM1_STATE_STEP_QUIET_MS;", "> FM1_STATE_STEP_QUIET_MS;"),
 (STATE, "trig_quiet 不看 quiet", "    return t != NULL && t->quiet &&", "    return t != NULL &&"),
 (STATE, "self_reload 边界 <", "    return (uint32_t)(now_ms - armed_ms) < FM1_STATE_SELF_RELOAD_MS;", "    return (uint32_t)(now_ms - armed_ms) <= FM1_STATE_SELF_RELOAD_MS;"),
 (STATE, "self_reload 不清标记", "    *armed = false; /* 取走或作废", "    ; /* 取走或作废"),
 (STATE, "self_reload 不看窗", "    return (uint32_t)(now_ms - armed_ms) < FM1_STATE_SELF_RELOAD_MS;", "    return true;"),
 (SYNC, "TRACK_PARAM 不跟电平", "        if (req->id == FM1_STATE_P_LEVEL && req->scope != FM1_STATE_TRK_DRUM) tr->level = res->value;\n        if (req->id == FM1_STATE_P_MUTE) set_mute(snap, req->scope, res->value != 0);", "        if (req->id == FM1_STATE_P_MUTE) set_mute(snap, req->scope, res->value != 0);"),
 (SYNC, "SET 全局不跟鼓轨电平", "            if (req->id == FM1_STATE_G_DRLVL) snap->tracks[FM1_STATE_TRK_DRUM].level = res->value;\n", "\n"),
 (SYNC, "SET 参数不取回显", "            tr->params[req->id] = res->value;\n            if (req->id == FM1_STATE_P_LEVEL && sel", "            if (req->id == FM1_STATE_P_LEVEL && sel"),
 (SYNC, "TRACK_MIX 不同步静音", "        set_mute(snap, res->u.mix.track, res->u.mix.mute != 0);\n", "\n"),
 (SYNC, "TRACK 不写选中轨", "        snap->live.sel = res->byte;\n", "\n"),
 (SYNC, "PRESET 写请求值", "        snap->tracks[sel].preset = res->byte;", "        snap->tracks[sel].preset = req->id;"),
 (SYNC, "PRESET 鼓轨也写", "        if (sel >= FM1_STATE_TRK_DRUM) return; /* 鼓轨没有预置", "        if (sel >= FM1_STATE_NTRK) return; /* 鼓轨没有预置"),
 (SYNC, "LIVE 不写状态", "        snap->live = res->u.live;", "        ;"),
 (SYNC, "LIVE 不同步静音", "        for (unsigned t = 0; t < FM1_STATE_NTRK; t++) set_mute(snap, (uint8_t)t, ((res->u.live.mutes >> t) & 1u) != 0);\n", "\n"),
 (SYNC, "result 不看 ok", "    if (snap == NULL || req == NULL || res == NULL || !res->ok) return;\n    switch (req->kind) {\n    case SYNC_REQ_SET:", "    if (snap == NULL || req == NULL || res == NULL) return;\n    switch (req->kind) {\n    case SYNC_REQ_SET:"),
 (SYNC, "result STEPS：STEP 不查轨号", "        if (drum_track || req->scope != sp->d.track) return FM1_SYNC_RES_NONE;", "        if (drum_track) return FM1_SYNC_RES_NONE;"),
 (SYNC, "result STEPS：DRUM_STEP 不查轨别", "        if (!drum_track) return FM1_SYNC_RES_NONE;\n", "\n"),
 (SYNC, "result STEPS：micro/fill/lock 不查轨号（修复项）", "        if (req->scope != sp->d.track) return FM1_SYNC_RES_NONE;\n        if (req->kind == SYNC_REQ_MICRO) {", "        if (req->kind == SYNC_REQ_MICRO) {"),
 (SYNC, "result STEPS：micro 整轨读不写", "if (!write) return written[fm1_state_steps_set_extras(sp, &res->u.micro, NULL, NULL)];", "if (!write) return FM1_SYNC_RES_NONE;"),
 (SYNC, "result STEPS：fill 整轨读不写", "if (!write) return written[fm1_state_steps_set_extras(sp, NULL, &res->u.fill, NULL)];", "if (!write) return FM1_SYNC_RES_NONE;"),
 (SYNC, "result STEPS：锁表读不写", "if (!write) return written[fm1_state_steps_set_extras(sp, NULL, NULL, &res->u.lock)];", "if (!write) return FM1_SYNC_RES_NONE;"),
 (SYNC, "result STEPS：锁写 rc≠0 也重读", "return res->byte == 0 ? FM1_SYNC_RES_EXTRAS : FM1_SYNC_RES_NONE;", "return FM1_SYNC_RES_EXTRAS;"),
 (SYNC, "result STEPS：micro 写偏一步", "return written[fm1_state_steps_set_micro(sp, req->id, (int8_t)res->value)];", "return written[fm1_state_steps_set_micro(sp, req->id + 1u, (int8_t)res->value)];"),
]


def build(srcs, incs, extra, out):
    cmd = CC + incs + [str(s) for s in srcs] + extra + ["-o", str(out)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    return r.returncode, (r.stderr or "")[-300:]


def run(binpath):
    return subprocess.run([str(binpath)], capture_output=True, text=True).returncode


with tempfile.TemporaryDirectory() as td:
    td = Path(td)
    st_src = (FW / "fm1_state/src/fm1_state.c").read_text()
    sy_src = (FW / "fm1_sync/src/fm1_sync.c").read_text()
    ep = FW / "editor_proto/src/editor_proto.c"
    state_srcs = lambda st: [FW / "fm1_state/test/fm1_state_test.c", st, ep]
    sync_srcs = lambda st, sy: [FW / "fm1_sync/test/fm1_sync_test.c", sy, st, FW / "fm1_ctrl/src/fm1_ctrl.c",
                                FW / "fm1_ctrl/src/fm1_ctrl_payload.c", ep]
    rc, err = build(state_srcs(FW / "fm1_state/src/fm1_state.c"), STATE_INC, ["-pthread"], td / "base_state")
    rc2, err2 = build(sync_srcs(FW / "fm1_state/src/fm1_state.c", FW / "fm1_sync/src/fm1_sync.c"), SYNC_INC, [], td / "base_sync")
    assert rc == 0 and rc2 == 0 and run(td / "base_state") == 0 and run(td / "base_sync") == 0, (err, err2)
    killed = 0
    lines = [f"变异检查（基线两套用例 rc 0；编译命令同 scripts/fm1-state-test.sh / fm1-sync-test.sh，-O2）"]
    for i, (f, name, old, new) in enumerate(M, 1):
        src = st_src if f == STATE else sy_src
        n = src.count(old)
        if n != 1:
            lines.append(f"SKIP  {i:2d} {f} {name}：片段出现 {n} 次")
            continue
        mut = src.replace(old, new)
        mf = td / f
        mf.write_text(mut)
        if f == STATE:
            rc_a, e1 = build(state_srcs(mf), STATE_INC, ["-pthread"], td / "m_state")
            rc_b, e2 = build(sync_srcs(mf, FW / "fm1_sync/src/fm1_sync.c"), SYNC_INC, [], td / "m_sync")
            fails = []
            if rc_a != 0: fails.append("state 编译失败")
            elif run(td / "m_state") != 0: fails.append("fm1-state-test")
            if rc_b != 0: fails.append("sync 编译失败")
            elif run(td / "m_sync") != 0: fails.append("fm1-sync-test")
        else:
            rc_a, e1 = build(sync_srcs(FW / "fm1_state/src/fm1_state.c", mf), SYNC_INC, [], td / "m_sync")
            fails = ["sync 编译失败"] if rc_a != 0 else (["fm1-sync-test"] if run(td / "m_sync") != 0 else [])
        if fails:
            killed += 1
            lines.append(f"KILL  {i:2d} {f} {name} ← {', '.join(fails)}")
        else:
            lines.append(f"ALIVE {i:2d} {f} {name}")
    total = sum(1 for l in lines if l.startswith(("KILL", "ALIVE")))
    lines.append(f"合计：{total} 条，杀 {killed}，存活 {total - killed}")
    print("\n".join(lines))
