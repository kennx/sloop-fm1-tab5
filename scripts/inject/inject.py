#!/usr/bin/env python3
"""inject.py — Tab5 固件串口注入序列（AGENTS.md §5.4 注入约定）

场景脚本（live.sh / mixer.sh / nav.sh / params.sh / store.sh / song.sh / sequence.sh /
synth.sh / sys.sh / sound.sh / device.sh / sync.sh / seq.sh / step_edit.sh）是本文的薄封装。每个场景：
  1. `UI <page>` 同步切页（步窗场景用 `UI WINDOW <start> <len>` 落窗口）；
  2. 若干 `TAP <x> <y>`（或 `KEY`）注入，逐条断言固件回显；Sequencer 页的注入坐标由
     页面布局宏派生（seq_hdr_xy / seq_cell_xy）；合成步的建音/清音走 console
     `SEQ APPLY TOGGLE`（旧 STEP 页 5D-1b 退役，不再有格 TAP）；参数页的注入坐标由
     param_knob_xy() 按 cell/旋钮盒宏派生（± 按钮 + 旋钮焦点）；
  3. `STATE SNAP` / `ENG STEP` / `PARAM` 断言状态变化；
  4. 经 SCR 协议截屏（复用 scripts/screenshot.py 的读取/解码函数），对产物做像素抽检。

原始串口输出逐字节写入日志（不裁剪、不后编辑）。日志里唯一非固件字节是
`# [inject] ...` 前缀的工具注记（标记截屏位置等）；SCR 的 1.8MB 二进制帧体不入日志。

截屏传输失败（DI-5：帧数据超时/短帧/坏尾）时与 `scripts/screenshot.py` 同源处理：
esptool 硬复位 → 等 console 提示符 → 重开串口 → 场景从头重跑（复位把页面/走带
状态清回基线，重跑才能让断言与截图同源），默认最多 3 次。

用法（一般经各场景脚本调用）：
    python3 scripts/inject/inject.py --scenario live --port /dev/ttyACM0 [--retry 3]
产物（默认 $SLOOP_TAB5_PROJECT/build/verify/，可用 --out-dir 覆盖）：
    inject-<scenario>-<时间戳>.log        串口原始回显 + 工具注记
    inject-<scenario>-<时间戳>-<标签>.png 截屏
退出码：0 = 全部断言与像素抽检通过；1 = 任一失败（打印失败项）。
依赖：pyserial + Pillow（scripts/requirements.txt）。
"""
import argparse
import importlib.util
import os
import re
import struct
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

SCRIPTS_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPTS_DIR))
import screenshot as shot  # noqa: E402
import gen_project_fixtures as fixtures  # noqa: E402
import gen_settings_fixture as settings_fixtures  # noqa: E402
import store_raw  # noqa: E402

BAUD = 115200


class InjectError(RuntimeError):
    pass


class ScenarioRestart(Exception):
    """截屏传输失败已复位设备——场景从头重跑（复位后页面/走带状态已回基线）。"""


def require_deps() -> None:
    for name, pip in (("serial", "pyserial"), ("PIL", "pillow")):
        if importlib.util.find_spec(name) is None:
            sys.exit(f"缺少依赖 {name}：pip install -r scripts/requirements.txt（或 pip install {pip}）")


class LoggedSerial:
    """串口代理：读到的字节原样写入日志；截屏帧体期间静默（silent）。"""

    def __init__(self, ser, log_path: Path):
        self._ser = ser
        self._log_path = log_path
        self._log = open(log_path, "ab")
        self.silent = False

    def raw(self, data: bytes) -> None:
        """端口关闭期间（复位 → 等 boot）补写串口原始字节：transcript 仍是逐字节回显。"""
        if not data:
            return
        log = open(self._log_path, "ab")
        try:
            log.write(data)
        finally:
            log.close()

    def read(self, n: int = 1) -> bytes:
        data = self._ser.read(n)
        if data and not self.silent:
            self._log.write(data)
            self._log.flush()
        return data

    def readline(self) -> bytes:
        data = self._ser.readline()
        if data and not self.silent:
            self._log.write(data)
            self._log.flush()
        return data

    def write(self, data: bytes) -> int:
        return self._ser.write(data)

    def flush(self) -> None:
        self._ser.flush()

    def reset_input_buffer(self) -> None:
        self._ser.reset_input_buffer()

    @property
    def in_waiting(self) -> int:
        return self._ser.in_waiting

    @property
    def timeout(self):
        return self._ser.timeout

    @timeout.setter
    def timeout(self, value) -> None:
        self._ser.timeout = value

    def note(self, text: str) -> None:
        if not self.silent:
            self._log.write(f"# [inject] {text}\n".encode())
            self._log.flush()

    def close(self) -> None:
        self._log.close()
        self._ser.close()


# 固件异步日志行（esp_log：`I (1234) tag: ...`）——显示/引擎任务在 console 之后启动，
# 提示符打印后仍可能紧跟一行日志；这种尾随日志不改变「命令已执行完、提示符已出现」，
# 若按「尾部必须恰以 sloop> 结束」判定会把正常启动误报成超时（store 首个
# `ENG AUDIO ON` 的现场：响应与提示符都已到达，只差尾部多一行 sloop_display 日志）。

def _prompt_at(buf: bytearray) -> bool:
    """提示符本身表示上一条命令已完成；其后可能立即跟任意异步输出（SELFTEST
    的逐例哈希并不都是 ESP_LOG 格式），不能再要求尾部只含空白/日志行。"""
    return buf.rfind(b"sloop>") >= 0


# esp_log 整行（`I (1234) tag: msg`）：console 与日志任务共写一个 stdio，字节级交错时
# 日志会插进命令回显的**一行中间**（synth ② 的 `DSYN GET`：`sound=` 后的 44 hex 被
# USB 枚举日志切成四段）。日志段自带 CRLF，摘掉后两侧的回显字节正好拼回原文；
# 独立成行的日志不动（构建日志是断言的数据源，见 strip_log_lines）。
_LOG_LINE = re.compile(r"[IWEVD] \(\d+\) [\w.-]+: [^\r\n]*\r?\n")


def strip_log_lines(text: str) -> str:
    """摘掉**插进行中间**的 esp_log 段（使其两侧的回显字节重新拼接）。

    两种日志一律保留：独立成行的（`页面构建 … 池剩余` 这类构建日志本身就是断言的数据源）
    与提示符**之后**的（超出 response 边界，既有行为怎么给就怎么给）。
    transcript 日志仍是原始字节。"""
    limit = text.rfind("sloop>") + len("sloop>")   # response 边界；其后不再处理
    out, pos, changed = [], 0, False
    for m in _LOG_LINE.finditer(text):
        if m.start() >= limit or m.start() == 0 or text[m.start() - 1] == "\n":
            continue        # 边界外 / 独立成行：保留
        out.append(text[pos:m.start()])
        pos = m.end()
        changed = True
    out.append(text[pos:])
    return "".join(out) if changed else text


def read_response(ser, timeout: float) -> str:
    """读到 console 提示符（sloop>）为止；超时抛 TimeoutError。"""
    buf = bytearray()
    deadline = time.monotonic() + timeout
    ser.timeout = 0.05
    while time.monotonic() < deadline:
        chunk = ser.read(256)
        if chunk:
            buf.extend(chunk)
            continue
        if _prompt_at(buf):
            return buf.decode(errors="replace")
    raise TimeoutError(f"等待提示符超时（已收 {len(buf)} 字节）")


class Session:
    """一条串口会话：命令发送、断言、截屏；所有 PASS/FAIL 都打印到 stdout。

    截屏传输失败（DI-5）时经 esptool 复位设备并重开串口，当前场景从头重跑
    （复位把页面/走带状态清回基线，重跑才能保证断言与截图同源）。
    """

    SCR_WAIT_S = 3.0   # SCR 起帧前等 settings 延迟写落盘的上限（scr_wait_clean，DI-74 排查口径）
    BOOT_QUIET_S = 1.0       # 复位/上电：提示符出现后再要求的串口静默窗口
    BOOT_QUIET_MAX_S = 6.0   # 静默窗口的最长等待（USB 枚举/驱动日志实测 ~0.5s 打完）

    def __init__(self, port: str, log_path: Path, out_dir: Path, stamp: str, scenario: str,
                 timeout: float = 3.0, retries: int = shot.DEFAULT_RETRIES):
        self.port = port
        self.log_path = log_path
        self.out_dir = out_dir
        self.stamp = stamp
        self.scenario = scenario
        self.timeout = timeout
        self.retries = retries
        self.resets = 0
        self.last = ""
        self.failures = 0
        self.warnings = 0
        self.pending = 0    # 操作员在环段落未执行（WAITING_OPERATOR）：不计入 PASS/FAIL，末行单独列出
        # 场景快照的基线 {名字: 任意值}：**跨 ScenarioRestart 存活**（终审 C-I1）。工作工程
        # 快照用 (hash0, 槽入口是否为空)，见 proj_snapshot_open；其它跨重跑只能取一次的值
        # （如 params ⑪ 入口的歌曲顺序）走 session_once。
        self.snapshots: dict = {}
        self.ser = self._open()

    def _open(self) -> LoggedSerial:
        import serial
        try:
            return LoggedSerial(serial.Serial(self.port, BAUD, timeout=0.05), self.log_path)
        except (serial.SerialException, OSError) as e:
            # 重试耗尽后的重开失败（端口被占/设备已掉）要让上层按 InjectError 收口，
            # 不能把 pyserial 异常漏成 traceback（脚本断言/退出码口径一致）。
            raise InjectError(f"打开串口 {self.port} 失败: {e}") from None

    # ---- 打印 ----
    def ok(self, text: str) -> None:
        print(f"  [PASS] {text}")

    def fail(self, text: str) -> None:
        self.failures += 1
        print(f"  [FAIL] {text}")

    def warn(self, text: str) -> None:
        self.warnings += 1
        self.ser.note(f"WARN {text}")
        print(f"  [WARN] {text}")

    def deferred(self, text: str) -> None:
        """操作员待办段（需要人在 FM-1 上动手而无人执行）：醒目打印 + transcript 注记；不是 PASS 也不是 FAIL。"""
        self.pending += 1
        self.ser.note(f"操作员待办 {text}")
        print(f"  [操作员待办] {text}")

    # ---- 命令与断言 ----
    def wait_ready(self, timeout: float = 15.0) -> None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.ser.write(b"\n")
            self.ser.flush()
            try:
                read_response(self.ser, 1.0)  # 提示符由 _prompt_at 判定（允许尾随日志）
                break
            except TimeoutError:
                continue
        else:
            raise InjectError("等待 console 提示符超时（设备未启动或串口被占用？）")
        self.wait_boot_quiet()

    def wait_boot_quiet(self, quiet: float = None, max_wait: float = None) -> None:
        """提示符就绪后再等一段串口静默（复位/上电路径的额外前提）。

        console 提示符先于 USB 枚举/驱动日志出现（esptool 复位实测 ~4.3s 提示符、
        ~4.7s 才打完 `usb_fm1: 新设备 …` 一组日志）；提示符一到就发命令，异步日志会
        插进回显中间（synth ② 的 `DSYN GET` 被切成四段、解析缺字段）。判据：连续
        quiet 秒没有新字节到达；最多等 max_wait 秒，不静默也放行（cmd() 的日志行
        过滤兜底），不抛异常。`self.last` 保持调用前的值。"""
        quiet = self.BOOT_QUIET_S if quiet is None else quiet
        end = time.monotonic() + (self.BOOT_QUIET_MAX_S if max_wait is None else max_wait)
        last = time.monotonic()
        keep = self.last
        self.ser.timeout = 0.05
        try:
            while time.monotonic() < end:
                if self.ser.read(256):
                    last = time.monotonic()
                elif time.monotonic() - last >= quiet:
                    return
        finally:
            self.last = keep

    def _parse_view(self, buf: str) -> str:
        """解析视图：摘掉插进回显的异步 esp_log 段（transcript 仍是原始字节）。"""
        clean = strip_log_lines(buf)
        if clean != buf:
            self.ser.note("回显混入异步 esp_log（已从解析视图摘除 %d 段；transcript 保留原样）"
                          % (buf.count("\n") - clean.count("\n")))
        return clean

    def cmd(self, line: str, timeout: float = None) -> str:
        self.ser.reset_input_buffer()
        self.ser.write((line + "\n").encode())
        self.ser.flush()
        try:
            self.last = self._parse_view(
                read_response(self.ser, self.timeout if timeout is None else timeout))
        except TimeoutError as e:
            raise InjectError(f"命令 {line!r} 无响应：{e}") from None
        return self.last

    def expect(self, pattern: str, label: str = "") -> None:
        if re.search(pattern, self.last, re.MULTILINE):
            self.ok(label or f"/{pattern}/")
        else:
            self.fail(f"{label or pattern}（响应未匹配，见日志）")

    def expect_int(self, pattern: str, value: int, label: str) -> None:
        m = re.search(pattern, self.last, re.MULTILINE)
        if m is None:
            self.fail(f"{label}: 响应缺少 {pattern!r}")
            return
        got = int(m.group(1))
        if got == value:
            self.ok(f"{label} = {got}")
        else:
            self.fail(f"{label} = {got}（期望 {value}）")

    def snap_int(self, pattern: str) -> int:
        m = re.search(pattern, self.last, re.MULTILINE)
        if m is None:
            raise InjectError(f"STATE/ENG 快照缺少 {pattern!r}")
        return int(m.group(1))

    # ---- 快速命令（导航场景的 30ms tick 相位对齐；见 nav_anchor） ----
    def _read_prompts(self, count: int, timeout: float) -> str:
        """非阻塞轮询到 count 个 console 提示符；单次往返 ~1ms。

        `read_response` 用 `read(256)`（pyserial 在无数据时阻塞到 timeout）——
        每次调用 ~50ms，够不上 30ms tick 的对齐精度。这里用 in_waiting 轮询。"""
        buf = bytearray()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            k = self.ser.in_waiting
            if not k:
                time.sleep(0.0003)
                continue
            buf.extend(self.ser.read(k))
            if buf.count(b"sloop>") >= count and _prompt_at(buf):
                return buf.decode(errors="replace")
        raise TimeoutError(f"等待 {count} 个提示符超时（已收 {len(buf)} 字节）")

    def cmd_fast(self, line: str, timeout: float = 2.0) -> None:
        """同 cmd()，走 in_waiting 快速读取（~1ms 往返）。"""
        self.ser.reset_input_buffer()
        self.ser.write((line + "\n").encode())
        self.ser.flush()
        try:
            self.last = self._parse_view(self._read_prompts(1, timeout))
        except TimeoutError as e:
            raise InjectError(f"命令 {line!r} 无响应：{e}") from None

    def cmd_batch(self, lines, timeout: float = 3.0) -> float:
        """多行一次性写入（行间无主机延迟），读到 len(lines) 个提示符。
        返回主机侧耗时 ms。回显行序即固件处理序：同 tick 用例靠它把多条命令压在
        同一个 30ms UI 周期内（若逐条发送，每条 ~50ms 往返，必然跨拍）。"""
        t0 = time.monotonic()
        self.ser.reset_input_buffer()
        self.ser.write(("\n".join(lines) + "\n").encode())
        self.ser.flush()
        try:
            self.last = self._parse_view(self._read_prompts(len(lines), timeout))
        except TimeoutError as e:
            raise InjectError(f"批量命令 {lines!r} 无响应：{e}") from None
        return (time.monotonic() - t0) * 1000.0

    def put_file(self, vol: str, path: str, data: bytes, chunk: int = 120) -> None:
        """FS PUT 上传一个文件（FS PUT BEGIN → FS DATA ≤240 hex/行 → FS END）。

        5E-2 Task 8 起用于把 gen_media_fixtures.py 的 WAV 送进 /storage/in/；
        console 的 USJ RX 环只有 256B，行内 hex 按调用方的 chunk 切（默认 120B =
        240 hex，与 `FS DATA <hex≤240>` 的上限一致）。任一步非 0 回显由调用方断言。
        """
        if not path.startswith("/"):
            path = "/" + path
        self.cmd(f"FS PUT {vol} {path} BEGIN {len(data)}")
        self.expect(rf"^FS PUT BEGIN len={len(data)}\r?$", f"FS PUT BEGIN {path}")
        for off in range(0, len(data), chunk):
            piece = data[off:off + chunk]
            expected = off + len(piece)
            self.cmd(f"FS DATA {piece.hex().upper()}")
            if not re.search(rf"^FS PUT received={expected}\r?$", self.last, re.MULTILINE):
                raise InjectError(f"FS PUT DATA {path} off={off}：未回 received={expected}"
                                  f"（{self.last.strip()[-120:]!r}）")
        self.cmd("FS END")
        self.expect(rf'^FS PUT saved vol={vol} path={re.escape(path)} len={len(data)}\r?$',
                    f"FS PUT saved {path}")

    def page_fast(self) -> int:
        """UI 无参 → 当前页 id（快速路径）。"""
        self.cmd_fast("UI")
        m = re.search(r"UI page=\w+ \((\d+)\)", self.last)
        if m is None:
            raise InjectError(f"UI 回显缺少页号：{self.last!r}")
        return int(m.group(1))

    # ---- 复位（断电语义） ----
    def reboot(self) -> None:
        """esptool 硬复位并等 console 就绪（只读 flash_id，不写 flash）：验证开机路径
        （如 RAM 槽的开机 fetch）用。要赶在 init 之前发命令时不用它——见
        store_early_load_probe（wait_boot 会把命令推迟到 init 之后）。

        启动期间的串口字节写进 transcript（原始回显）并留一份 `boot_text`
        （`boot_version()` 取 IDF 的 `App version:`）。"""
        self.ser.note("复位设备（esptool flash_id --after hard_reset，不写 flash）；"
                      "以下至 console 就绪为启动日志原始回显")
        self._reset_and_reopen()

    def boot_version(self) -> str:
        """最近一次 reboot() 的 `App version:`（IDF app_init 行；缺失回空串）。"""
        m = re.search(r"App version:\s+(\S+)", getattr(self, "boot_text", ""))
        return m.group(1) if m else ""

    # ---- 截屏与像素抽检 ----
    def _reset_and_reopen(self) -> None:
        self.ser.close()  # 关日志 + 关端口，esptool 才能进入 bootloader
        chunks = []

        def on_chunk(data: bytes) -> None:
            chunks.append(data)
            self.ser.raw(data)
        try:
            shot.reset_device(self.port, BAUD, on_chunk=on_chunk)
        except shot.ResetError as e:
            raise InjectError(f"复位失败，无法从截屏传输停滞恢复: {e}") from None
        self.boot_text = b"".join(chunks).decode(errors="replace")
        self.ser = self._open()
        self.wait_ready()

    def scr_wait_clean(self, label: str = "") -> None:
        """SCR 起帧前有界等待 settings 延迟写落盘——DI-74 的**排查口径**，既不是规避也不是修复。

        当初假设「延迟写落盘会让 CDC 字节流停摆」，这个假设已被证伪（等到 `dirty=0` 再起帧
        照样崩）：停摆实为设备崩溃重启，真因是惰性 FPU 换主推进 `main` 的 `pxStack` 造成
        的假栈溢出，已由 main 任务栈 4096 的提交修掉（`docs/dev/device-notes.md` §12）。
        保留这一步只为让起帧条件确定、注记可查。只在真的等过时写 `# [inject] scr-wait
        dirty …`；上限 SCR_WAIT_S，超时照旧起帧（不吞掉随后的传输失败）、只注记。
        `self.last` 保持调用前的值。"""
        keep = self.last
        try:
            self.cmd("STATE SNAP")
            dirty = self.snap_int(r"set_dirty=(\d)")
            if dirty == 0:
                return
            t0 = time.monotonic()
            self.ser.note(f"scr-wait dirty={dirty}{' ' + label if label else ''}：等 settings 延迟写落盘"
                          f"（≤{self.SCR_WAIT_S:g}s；DI-74 排查口径，根因已修：见 device-notes §12）")
            while time.monotonic() - t0 < self.SCR_WAIT_S:
                time.sleep(0.1)
                self.cmd("STATE SNAP")
                dirty = self.snap_int(r"set_dirty=(\d)")
                if dirty == 0:
                    break
            waited = (time.monotonic() - t0) * 1000
            if dirty == 0:
                self.ser.note(f"scr-wait dirty=0（等了 {waited:.0f}ms）")
            else:
                self.ser.note(f"scr-wait dirty={dirty} 超时（等了 {waited:.0f}ms）：照旧起帧，"
                              f"传输若停摆按原失败路径处理")
        finally:
            self.last = keep

    def capture(self, label: str, timeout: float = 30.0, clean: bool = True):
        """截屏并落 PNG。timeout 是单阶段等待上限，与 `screenshot.py --timeout` 默认一致
        （实测整帧 16.4–17.8s，20s 仅约 12% 余量）。起帧前先 `scr_wait_clean`（DI-74 排查口径）；
        clean=False 跳过它——用于 2.4s 级的瞬态画面（拒绝底色），SCR 必须紧跟动作发出。"""
        out = self.out_dir / f"inject-{self.scenario}-{self.stamp}-{label}.png"
        if clean:
            self.scr_wait_clean(label)
        self.ser.note(f"SCR 截屏 -> {out.name}")
        self.ser.write(b"SCR\n")
        self.ser.flush()
        try:
            w, h, fmt, data = shot.read_frame(
                self.ser, timeout, lambda on: setattr(self.ser, "silent", on))
        except shot.FirmwareError as e:
            raise InjectError(f"截屏 {label} 失败: {e}") from None
        except shot.TransferError as e:
            if self.resets >= self.retries:
                fail_path = shot.save_fail_evidence(str(out), e.partial, e, self.resets + 1)
                self.ser.note(f"截屏 {label} 失败（重试耗尽）；证据 {fail_path.name}；"
                              f"做一次 best-effort 复位")
                self.ser.close()
                shot.best_effort_reset(self.port, BAUD)
                self.ser = self._open()
                raise InjectError(
                    f"截屏 {label} 失败（已复位重试 {self.resets} 次）: {e}\n"
                    f"证据: {fail_path}") from None
            self.resets += 1
            self.ser.note(f"截屏 {label} 传输失败（{e}）；esptool 复位后场景重跑"
                          f"（第 {self.resets}/{self.retries} 次重试）")
            self._reset_and_reopen()
            raise ScenarioRestart(f"截屏 {label} 传输失败，设备已复位") from None
        img = shot.rgb565_to_rgb(data, w, h) if fmt == "rgb565" else shot.rgb888_to_rgb(data, w, h)
        img.save(out)
        print(f"  [SHOT] {out}  ({w}x{h} {fmt})")
        return img

    def capture_until(self, label: str, pred, tries: int = 3, settle: float = 0.3):
        """截屏到 `pred(img)` 为真（有界重抓），返回最后一张。

        只用于「状态已生效、但帧缓冲可能还在落定」的抽检：SCR 取 DPI 帧缓冲（单块）前会拿
        LVGL 锁并停 40ms——若页面重绘/分块 flush 还没收尾，第一张会是上一帧（DI 里的
        song ⑤b 卡选中色滞后）。`settle` 给渲染拍留出时间；重抓次数有界，状态真没生效时
        最后一张仍由调用方 `probe` 判 FAIL。"""
        img = self.capture(label)
        for i in range(1, tries):
            if pred(img):
                break
            self.ser.note(f"截屏 {label}：帧未落定（第 {i} 张），{settle:g}s 后重抓")
            time.sleep(settle)
            img = self.capture(f"{label}-settle{i}")
        return img

    def probe(self, img, label: str, x: int, y: int, rgb: tuple, tol: int = 16) -> None:
        good, msg = shot.check_pixel(img, x, y, *rgb, tol)
        (self.ok if good else self.fail)(f"{label}: {msg}")

    def probe_region(self, img, label: str, box: tuple, rgb: tuple, tol: int, min_count: int) -> None:
        colors = img.crop(box).getcolors(maxcolors=1 << 20) or []
        n = sum(c for c, px in colors
                if max(abs(px[0] - rgb[0]), abs(px[1] - rgb[1]), abs(px[2] - rgb[2])) <= tol)
        (self.ok if n >= min_count else self.fail)(
            f"{label}: 区域 {box} 内 {rgb}±{tol} 像素 {n}（阈值 ≥{min_count}）")


# 锚点颜色取主题色经 **RGB565 量化**后的实测值（本机帧缓冲为 rgb565；与
# screenshot.py --check 同口径）。量化误差最大 ~4/通道，调用方容差 10–16 覆盖：
# 例：UI_PANEL_HI 0x242B33=(36,43,51) → (32,40,48)；UI_TEXT 0xF2F5F8=(242,245,248)
# → (240,244,248)。不要按主题 hex 直接改这些值，否则探针会因位扩展差误报。
C_BLUE = (56, 120, 216)   # 轨 0 主题色 0x3B7BD8
C_GREEN = (56, 160, 72)   # 轨 1 主题色 0x3FA34D
C_YELLOW = (224, 176, 40) # 轨 2 / UI_ACCENT 0xE0B32A
C_ORANGE = (224, 104, 24) # 轨 3 主题色 0xE06A1B
C_BG = (16, 20, 24)       # UI_BG 0x101418
C_PANEL = (24, 32, 32)    # UI_PANEL 0x1B2026
C_PANEL_HI = (32, 40, 48) # UI_PANEL_HI 0x242B33 → rgb565 (32,40,48)
C_PANEL_SEL = (40, 52, 64)  # UI_PANEL_SEL 0x2C3540
C_TEXT = (240, 244, 248)  # UI_TEXT 描边（3px 焦点框）/ 焦点旋钮的数值
C_TEXT_DIM = (144, 148, 160)  # UI_TEXT_DIM 0x8A949E → rgb565 (144,148,160)：非焦点旋钮文本
# 页签条几何（ADR-005「导航决策」两行页签；ui_nav.h UI_GROUP_*/UI_SUB_* 同源）：
# 上行组签 y∈[4,36)、**104px** 宽、间距 8（9×104+8×8=1,000，右端 1,016 ≤ 1,280−216；
# P4-F Task 4 起 9 组（新增 MIX）→ 5D-2 Task 6 起 8 组，122→104 见 ADR-005 §2 注）；下行子签 y∈[38,68)、
# 176px，只显示当前组已注册页（固定 5 槽复用，右端 928）。页面区起点仍是 y=72，
# 页内几何全部不变。
# 探针取页签**左上内缘**（x = 签左 + 20，y = 行顶 + 4）：避开 10px 圆角与 16pt
# 文本行（组签文本 ≈10..30，子签 ≈43..63），命中填充色（选中 UI_ACCENT / 未选中
# UI_PANEL_HI）而不是字形抗锯齿。
UI_TAB_X0, UI_TAB_GAP = 16, 8
UI_GROUP_W, UI_GROUP_H, UI_GROUP_Y = 104, 32, 4
UI_SUB_W, UI_SUB_H, UI_SUB_Y = 176, 30, 38
UI_GROUP_SLOTS = 5                # 下行子签固定 5 槽（ui_nav.h UI_GROUP_MAX）
UI_GROUP_NAMES = ("MIXER", "EDIT", "MIX", "SYNTH", "SEQ", "SONG", "FILE", "SYS")


def group_tab_xy(i: int) -> tuple:
    """上行组签 i 的中心（屏幕绝对坐标；仅点击用途）。"""
    return (UI_TAB_X0 + i * (UI_GROUP_W + UI_TAB_GAP) + UI_GROUP_W // 2,
            UI_GROUP_Y + UI_GROUP_H // 2)


def group_tab_probe(i: int) -> tuple:
    """上行组签 i 的左缘内探针（避开圆角/文本）。"""
    return (UI_TAB_X0 + i * (UI_GROUP_W + UI_TAB_GAP) + 20, UI_GROUP_Y + 4)


def group_tab_box(i: int) -> tuple:
    """上行组签 i 的整块矩形（屏幕绝对坐标；区域像素抽检用，与 group_tab_probe 同源几何）。"""
    x = UI_TAB_X0 + i * (UI_GROUP_W + UI_TAB_GAP)
    return (x, UI_GROUP_Y, x + UI_GROUP_W, UI_GROUP_Y + UI_GROUP_H)


def sub_tab_probe(i: int) -> tuple:
    """下行子签 i（当前组内下标）的左缘内探针。"""
    return (UI_TAB_X0 + i * (UI_SUB_W + UI_TAB_GAP) + 20, UI_SUB_Y + 4)


# 单页组（MIXER/EDIT/MIX/SONG）的选中态在上行组签、子行留空（5B-1 起五张族页
# 退役，EDIT/MIX 也只剩一页；5B-2 起 MIXER 取代 TRACKS 组签与页名，页 id 不变；5B-3 起 SYS
# 是 SYSTEM+DEVICE 两成员）；多页组（SYNTH/SEQ/FILE/SYS）的选中态在下行子签。5D-2 Task 6 起
# 8 组 / 13 页，SEQ 组两页 = SEQ/LIVE（子签 0/1；TRANSPORT 与 PLAY 组已退役）。
C_TAB_MIXER = group_tab_probe(0)
C_TAB_EDIT = group_tab_probe(1)
C_TAB_MIX = group_tab_probe(2)     # 5B-1 起 MIX 只有 TOOLS
C_TAB_SYNTH = group_tab_probe(3)   # P4-D Task 8：SAMPLE/DSYN/FM6P 组
C_TAB_SEQ = group_tab_probe(4)
C_TAB_SONG = group_tab_probe(5)
C_TAB_FILE = group_tab_probe(6)
C_TAB_SYS = group_tab_probe(7)
C_TAB_SEQ_PAGE = sub_tab_probe(0)   # SEQ 组子签 0 = SEQUENCER（5D-1a；启动页）
C_TAB_LIVE = sub_tab_probe(1)       # SEQ 组子签 1 = LIVE（5D-2 Task 4；Task 6 起第二张子签）
C_TAB_SUB_EMPTY = sub_tab_probe(0)  # 单页组的子签槽 0：页签条底色（子行为空）
C_TAB_SAMPLE = sub_tab_probe(0)
C_TAB_DSYN = sub_tab_probe(1)
C_TAB_FM6P = sub_tab_probe(2)
C_TAB_PROJECTS = sub_tab_probe(0)
C_TAB_PRESETS = sub_tab_probe(1)
C_TAB_SYSTEM = sub_tab_probe(0)    # SYS 组（5B-3 两页）的子签 0
C_TAB_DEVICE = sub_tab_probe(1)    # SYS 组子签 1
C_ERROR = (224, 84, 40)  # UI_ERROR 0xE0542A → rgb565 (224,84,40)：锁定页页眉红字


# 5D-1b 旧 STEP 页退役：步编辑一律经 console `SEQ APPLY TOGGLE`（state_apply）落状态层，不再有格 TAP；
# Sequencer 页的注入几何见 run_seq 段的 SEQ_* 宏（seq_cell_xy / seq_hdr_xy / seq_bar_xy）。


def seq_cursor_to(s: Session, step: int, label: str) -> None:
    """Sequencer 页把光标移到绝对步 step（→ = sloop_ui_seq_cursor_move，0..LEN−1 环绕；
    KEY 回显的 `seq="STEP n …"` 是光标位置的唯一读口）。前提：已在 SEQ 页、选中轨正确。"""
    for _ in range(64):
        s.cmd("KEY 0x4C down")
        if re.search(rf'seq="STEP {step + 1} ', s.last):
            s.cmd("KEY 0x4C up")
            return
        s.cmd("KEY 0x4C up")
    raise InjectError(f"{label}: 64 次 → 仍未到步 {step}（回显 {s.last.strip()[-120:]!r}）")


def seq_playhead_column(img):
    """Sequencer 页步号表头的播放头列（选中轨；表头格底 = UI_ACCENT），没有 = None。
    取表头格左上内角（避开居中的列号文字）；几何 = SEQ_LANE_W / SEQ_CW / SEQ_TAB_Y / SEQ_BAR_H。"""
    for c in range(16):
        px = img.getpixel((SEQ_LANE_W + c * SEQ_CW + 6, SEQ_TAB_Y + SEQ_BAR_H + 6))
        if max(abs(a - b) for a, b in zip(px, C_YELLOW)) <= 16:
            return c
    return None


def toggle_step(s: Session, track: int, step: int, label: str) -> None:
    """经 console `SEQ APPLY TOGGLE` 切换合成轨的一步（CMD_TOGGLE_STEP，state_apply：空 → 开成
    last_note，开 → 清）。5D-1b 旧 STEP 页退役后，原来用格 TAP 建音/清音的用例都走这里。"""
    s.cmd(f"SEQ APPLY TOGGLE {track} {step}")
    s.expect(r"SEQ APPLY TOGGLE applied=1 seq=\d+ mode=\w+ late=\d drafts=0x[0-9A-F]{2}", label)


# 注入坐标（屏幕绝对坐标 = 页内坐标 + 页签条 UI_TAB_BAR_H，各点取控件矩形中心）。
# 每个数字对应固件里的布局宏——页面布局改动时按同名宏同步这里：
#   UI_TAB_BAR_H  = 72   （ui.c）
#   LIVE_PLAY/STOP = page_live.c 工具条的 LIVE_PLAY_X / LIVE_STOP_X、LIVE_TB_BTN_Y/H（5D-2）
#   SEQ_BAR_H/SEQ_HDR_H/SEQ_LANE_W/SEQ_CW/SEQ_ROW_H = page_seq_roll.h 的 Sequencer 页布局宏（见下；旧 STEP 页的步网格宏随页面在 5D-1b 退役）
#   MIXER_*       = page_mixer.c 通道条宏（见下）
# PLAY / TRANSPORT 两页 5D-2 Task 6 退役：原 TRANSPORT_*（PLAY/STOP/BPM）与 TR_*（REC/fill/
# 聚焦步字段/pattern）坐标随页删除；走带改由 LIVE 工具条（下），pattern 工具在 Sequencer
# 第二行、REC 配置在 TOOLS 页（场景体的迁移见 Task 6b）。
LIVE_PLAY = (16 + 88 // 2, 72 + 14 + 40 // 2)    # LIVE_PLAY 中心：x=16+88/2，y=72+14+40/2
LIVE_STOP = (112 + 88 // 2, 72 + 14 + 40 // 2)   # LIVE_STOP 中心：x=112+88/2，y 同 PLAY

# MIXER（page_mixer.c；5B-2）：通道条 k 的 x = 24 + k*312（宽 296），页内 y 见下；
# 屏幕绝对 y = 页内 + 页签条 72。推子映射按**可见轨道**（页内 166..466）：顶 = 127、
# 底 = 0、中点 ∈ {63,64}；轨道上下的 54px 边距钳位到端点。
MIXER_EST = 10240
MIXER_STRIP_X0 = 24
MIXER_STRIP_W = 296
MIXER_STRIP_PITCH = 312
MIXER_TRACK_TOP = 72 + 112 + 54                       # 238：可见轨道顶（`TAP` ⇒ 127）
MIXER_TRACK_BOTTOM = MIXER_TRACK_TOP + 299            # 537：可见轨道底（⇒ 0）
MIXER_TRACK_MID = MIXER_TRACK_TOP + 150               # 388：中点（⇒ 63/64）
MIXER_FADER_Y = 72 + 112                              # 184：推子带顶
MIXER_FADER_H = 408
MIXER_BTN_Y = 72 + 536 + 22                           # 630：按钮行中心
MIXER_BTN_W = 88
MIXER_BTN_PITCH = 104
MIXER_LEVEL_ROW_Y = 72 + 92                           # 164：读数行（TAP 必须 miss）
MIXER_FADER_BTN_GAP_Y = 72 + 528                      # 600：推子带与按钮行之间（miss）
MIXER_STRIP_GAP_X = MIXER_STRIP_X0 + MIXER_STRIP_W + 8   # 328：通道条之间的 16px 缝
# 鼓轨（轨 3）的电平是全局 G_DRLVL（上游 core.h 的 G_DRLVL = 25；drums.c 的鼓总线增益读
# song.g[G_DRLVL]，fx.c 只对 k < NPART 应用 P_LEVEL）——`ENG SNAP trk k=3 level` 读的是
# 死参数 p[P_LEVEL]，不能作鼓轨电平真值。console：`PARAM GLOBAL 25`。
G_DRLVL = 25
MIXER_DRUM = 3
MIXER_PROBE_LEVEL = 64      # 截屏/矩阵的帧锚点前提：轨道上段是 PANEL_HI、底段是 ACCENT


def mixer_title_xy(k: int) -> tuple:
    """通道条 k 的标题行中心（TAP = 只选轨、留在本页；回显沿用 `-> TRACKS select`）。"""
    return (MIXER_STRIP_X0 + k * MIXER_STRIP_PITCH + MIXER_STRIP_W // 2, 72 + 58)


def mixer_fader_xy(k: int, y: int) -> tuple:
    """通道条 k 的推子 x 中心 + 指定屏幕 y（y 由 MIXER_TRACK_* 派生）。"""
    return (MIXER_STRIP_X0 + k * MIXER_STRIP_PITCH + MIXER_STRIP_W // 2, y)


def mixer_btn_xy(k: int, b: int) -> tuple:
    """通道条 k 的第 b 个按钮中心（0 MUTE / 1 SOLO / 2 EDIT）。"""
    return (MIXER_STRIP_X0 + k * MIXER_STRIP_PITCH + b * MIXER_BTN_PITCH + MIXER_BTN_W // 2,
            MIXER_BTN_Y)

# 页签条（theme.h UI_GROUP_*/UI_SUB_* + ui.c 的两行页签建成）：上行组签 i 的 x 区间 =
# UI_TAB_X0 + i*(UI_GROUP_W+UI_TAB_GAP) .. +UI_GROUP_W，y = UI_GROUP_Y .. +UI_GROUP_H。
# nav 用例①取相邻组签之间 8px 缝的中心：在页签条内、却在所有组签/子签矩形之外
# （TAP 对 y<72 一律 miss，页签切换走 LVGL 回调/UI/KEY tab）。
def tab_gap_xy(i: int) -> tuple:
    """组签 i 与 i+1 之间缝隙的中心（屏幕绝对坐标）。"""
    return (UI_TAB_X0 + (i + 1) * (UI_GROUP_W + UI_TAB_GAP) - UI_TAB_GAP // 2,
            UI_GROUP_Y + UI_GROUP_H // 2)


def ensure_window(s: Session, start: int, window_len: int) -> int:
    """经 console `UI WINDOW <start> <len>` 落步窗，并用 STATE SNAP 断言落地值。
    start 必须是 16 的倍数（0/16/32/48）；len 1..16。返回 window_len（供
    播放头/像素扫描按实际窗口列数设置几何）。"""
    s.cmd(f"UI WINDOW {start} {window_len}")
    s.expect(rf"UI WINDOW bank={start // 16} start={start} len={window_len}",
             f"UI WINDOW {start} {window_len}")
    s.cmd("STATE SNAP")
    s.expect_int(r"window_bank=(\d+)", start // 16, "STATE SNAP window_bank")
    s.expect_int(r"window_start=(\d+)", start, "STATE SNAP window_start")
    s.expect_int(r"window_len=(\d+)", window_len, "STATE SNAP window_len")
    return window_len


def ensure_stopped(s: Session) -> None:
    """走带中的播放头会让截图判读不确定：先停走带。

    5D-2 Task 6 起 TRANSPORT 页退役，STOP 走 LIVE 工具条（page_live.c 的 LIVE_STOP，
    回显 `-> LIVE stop`）。两模式下同一条 CMD_STOP（COMPANION 映射 LIVE op 1 值 0）。
    COMPANION 下 `STATE SNAP playing` 是切换时冻结的**本地**值（设备可能正在走带）⇒ 另读 `SYNC LIVE`
    的 playing，经执行端发 op 1 值 0（`SEQ APPLY STOP`）。"""
    s.cmd("STATE SNAP")
    if s.snap_int(r"playing=(\d)") != 0:
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "UI live")
        s.cmd("TAP %d %d" % LIVE_STOP)
        s.expect(r"-> LIVE stop", "TAP STOP（LIVE 工具条）")
        s.cmd("STATE SNAP")
        s.expect_int(r"playing=(\d)", 0, "STATE SNAP playing")
    if sync_mode(s)["mode"] == "companion" and sync_live(s)["playing"] != 0:
        seq_apply(s, "STOP", "COMPANION：执行端停走带")
        sync_wait_queue(s, 30.0)


# ---- LIVE 场景（5D-2 Task 6b）：工具条 / 混音卡 / 27 垫 / 释放路径 / 原始 MIDI 录音 ----
# 几何与 page_live.c 的宏同源（屏幕绝对坐标 = 页内坐标 + 页签条 72）：
#   LIVE_BPM/MST/SLIDER = LIVE_TB_BTN_Y/H + LIVE_BPM_X/…；混音卡 = LIVE_MIX_X0/LIVE_COL_*/LIVE_ROW_*；
#   27 垫 = LIVE_FX_* 的组布局（左列两列宽垫、右列四列窄垫）。
LIVE_BPM_XY = (281, 106)          # 页内 (216..346, 14..54)
LIVE_MST_XY = (415, 106)          # 页内 (360..470, 14..54)
LIVE_SLIDER_XY = (558, 106)       # 页内 x=558：rel=80 ⇒ 80×126/159 = 63
LIVE_CPU_BOX = (1140, 88, 1256, 124)
LIVE_MIX_X0 = 24                  # LIVE_MIX_X + LIVE_CARD_PAD
LIVE_MIX_COL_PITCH = 127          # LIVE_COL_W 121 + LIVE_COL_GAP 6
LIVE_MIX_ROW_Y0 = 72 + 118 + 34   # 行 0 中心（页内 y=118 起，行高 68 ⇒ 中心 34）
LIVE_MIX_ROW_PITCH = 74           # LIVE_ROW_H 68 + LIVE_ROW_GAP 6
LIVE_FX = (
    ("LOOP", (0x1E, 0xCC, 0x70), (89, 118, 124, 684, 106),
     ((0, 0, 0), (1, 1, 0), (2, 2, 0), (3, 0, 1), (24, 1, 1))),
    ("GLITCH", (0xFF, 0x62, 0x1A), (89, 118, 124, 684, 378),
     ((4, 0, 0), (5, 1, 0), (6, 2, 0), (7, 0, 1), (19, 1, 1), (23, 2, 1))),
    ("FILTER", (0x28, 0x7C, 0xFF), (65, 94, 100, 975, 106),
     ((8, 0, 0), (9, 1, 0), (10, 2, 0), (16, 3, 0), (17, 0, 1), (18, 1, 1))),
    ("MOD", (0xB0, 0x7C, 0xFF), (65, 94, 100, 975, 330),
     ((11, 0, 0), (12, 1, 0), (13, 2, 0), (14, 3, 0), (15, 0, 1), (20, 1, 1), (21, 2, 1), (22, 3, 1),
      (25, 0, 2), (26, 1, 2))),
)
LIVE_FX_LABELS = ("LOOP 4", "LOOP 8", "LOOP 16", "LOOP 32", "STUTTER", "REVERSE", "STOP", "HALF",
                  "LOW", "HIGH", "PHONE", "CRUSH", "ALIAS", "GATE", "ECHO", "WOBBLE", "KILL LOW",
                  "KILL MID", "KILL HIGH", "REWIND", "OCT UP", "FLANGER", "AUTO-PAN", "FREEZE",
                  "LOOP 8T", "MONO", "FADE OUT")


def live_mix_xy(col: int, row: int) -> tuple:
    """混音卡列 col（0..4；4 = PERF）行 row（0..6）中心（屏幕绝对坐标）。"""
    return (LIVE_MIX_X0 + col * LIVE_MIX_COL_PITCH + 60,
            LIVE_MIX_ROW_Y0 + row * LIVE_MIX_ROW_PITCH)


def live_pad_xy(group: int, col: int, row: int) -> tuple:
    """27 垫里分组 group（0 LOOP / 1 GLITCH / 2 FILTER / 3 MOD）的格 (col,row) 中心。"""
    _, _, (w, h, pitch, x0, y0), _ = LIVE_FX[group]
    return (x0 + col * (w + LIVE_FX_PAD_GAP) + w // 2, 72 + y0 + row * pitch + h // 2)


def live_pad_probe(group: int, col: int, row: int) -> tuple:
    """垫左上内角（避开居中的标签字形与 8px 圆角；命中垫底色）。"""
    _, _, (w, h, _pitch, _x0, _y0), _ = LIVE_FX[group]
    x, y = live_pad_xy(group, col, row)
    return (x - w // 2 + 12, y - h // 2 + 12)


LIVE_FX_PAD_GAP = 6


def eng_live(s: Session) -> dict:
    """`ENG LIVE`（只读本地引擎侧 punch/throws/master/recs）。"""
    s.cmd("ENG LIVE")
    m = re.search(r"ENG LIVE punch=(-?\d+) throws=(\d+) master=(\d+) recs=0x([0-9A-Fa-f]+)", s.last)
    if m is None:
        raise InjectError(f"ENG LIVE 回显异常：{s.last.strip()[-160:]!r}")
    return {"punch": int(m.group(1)), "throws": int(m.group(2)), "master": int(m.group(3)),
            "recs": int(m.group(4), 16)}


def live_live(s: Session) -> dict:
    """`SYNC LIVE` + 原始行里的 punch / cpu / master / throws 字段。"""
    d = sync_live(s)
    m = re.search(r"punch=(-?\d+) cpu=(\d+)", s.last)
    if m is None:
        raise InjectError(f"SYNC LIVE 缺 punch/cpu：{s.last.strip()[-160:]!r}")
    d["punch"], d["cpu"] = int(m.group(1)), int(m.group(2))
    m = re.search(r"master=(knob|page)\((\d+)\) throws=0x([0-9A-Fa-f]+)", s.last)
    if m is None:
        raise InjectError(f"SYNC LIVE 缺 master/throws：{s.last.strip()[-160:]!r}")
    d["master_knob"] = m.group(1) == "knob"
    d["master"] = int(m.group(2))
    d["throws"] = int(m.group(3), 16)
    return d


def live_wait_live(s: Session, pred, timeout: float, label: str) -> dict:
    return sync_wait(lambda: live_live(s), pred, timeout)


def live_param(s: Session, pid: int) -> int:
    s.cmd(f"PARAM {pid}")
    return param_value(s)


def run_live(s: Session) -> None:
    """live 场景（5D-2 Task 6b；需要 FM-1 已接）：LIVE 页两模式等价面。

    ⓪ 前提：FM-1 link=ready proto=12；停走带；模式归 LOCAL；`STORE AUTO OFF`；工作工程快照（诊断槽 3）+
      **FM-1 写前捕获**（`fm1_capture steps=True`，四轨 STEPDUMP + 参数/电平/live）——第一条写之前落盘。
    ① LOCAL 结构：`UI live`（id 21）、页 est 1,024（delta ≤ est、build_ms ≤100）、SEQ 组 built=2 / Σ est；
    ② LOCAL 工具条：STOP/PLAY（`STATE SNAP playing`）、BPM tap（`STATE SNAP bpm`）、MST 标签（交还旋钮）+ 滑条
      （`ENG LIVE master`）、CPU 显示 N/A（文字像素）；混音卡 STU（46/48/45 推满→还原）、DST（33）、鼓轨
      REV/DLY（全局 26/32）、MUTE/SOLO（`ENG SNAP`）、FILL 按住（`SEQ REC fill_held`）/下一小节、REV/ECHO THROW
      （`ENG LIVE throws`）；
    ③ LOCAL 27 垫：逐个按下（`ENG LIVE punch = <效果号 0..26>`）松开（`-1`）+ 控制台 TAP 回显；四组色相像素探针（绿/橙/
      蓝/紫）与按下实色；截屏 `live-default` / `live-pressed`；
    ④ 释放路径：垫按住时 `KEY tab` 离页 ⇒ up 已发（本地 punch 回 0）；STU 按住时切 COMPANION ⇒ 在 **旧执行端**
      还原（本地 46/48/45 回原值、FM-1 轨 0 的 46 未变）；
    ⑤ COMPANION 工具条/混音卡：BPM tap ⇒ `SYNC LIVE bpm`、MST 标签/滑条 ⇒ `SYNC LIVE master`、CPU 设备百分比、
      MUTE/SOLO ⇒ `SYNC LIVE mutes/solos`、FILL ⇒ `flags` 的 FILL_NOW、THROW ⇒ `throws`、27 垫 ⇒ `punch=<效果号 0..26>`
      按住 / `-1` 松开、离页 ⇒ `punch=-1`；
    ⑥ COMPANION 原始 MIDI 录音：FM-1 选中轨归 0（录音落到 T0）后播放中 REC（op 4）+ `KEY q`（C4=60）⇒ STOP ⇒
      `FM1 TRACKSTEP` 出现 C4（写前捕获可保真才做；不可保真 fail-closed SKIP + WARN）；
    ⑦ 收口：FM-1 按捕获逐项还原（`sync_restore_fm1` + `fm1_restore_synth`）、LOCAL 工作工程 LOAD（LIVEHASH
      逐位）、模式/页/选中轨/autosave 回入口。"""
    s.cmd("UI")
    m = re.search(r"UI page=(\w+) \((\d+)\)", s.last)
    entry_page = (m.group(1), m.group(2)) if m else ("seq", "20")
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    s.cmd("STORE STATS")
    auto0 = s.snap_int(r"autosave=(\d)")
    s.cmd("FM1 STATUS")
    if not re.search(r"^FM1 STATUS link=ready .*proto=12 .*need_upgrade=0", s.last, re.MULTILINE):
        raise InjectError(f"live 场景要求 FM-1 已接且协议 12：{s.last.strip()[-200:]!r}")
    s.ok("⓪ FM-1 已接：link=ready proto=12 need_upgrade=0")
    ensure_stopped(s)
    if sync_mode(s)["mode"] != "local":
        s.ser.note("⓪ 入口模式非 LOCAL（上一轮未收口）→ 先切回 LOCAL 拍快照")
        s.cmd("SYNC MODE local")
        s.expect(r"^SYNC MODE mode=local", "⓪ SYNC MODE local")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⓪ STORE AUTO OFF（本场景免自动存档）")
    proj_snapshot_open(s, "live.work", 3, "⓪")
    cap = fm1_capture(s, s.out_dir / f"fm1-orig-{s.stamp}.txt", steps=True)
    t0 = cap["dump"][0]
    unwritable = [x["idx"] + 1 for x in t0["steps"] if x["flags"] & ~3]
    extras = ((any(t0["micro"]), any(t0["fill"]), len(t0["locks"])))
    s.ok(f"⓪ 写前捕获已落盘 {cap['path'].name}（sel={cap['sel']} T0 len={len(t0['steps'])} "
         f"不可写标志={unwritable or '无'} micro/fill/锁有值={extras}）")
    st = {"fm1": False}
    resets0 = s.resets

    def restore() -> None:
        try:
            # ⑤ 的 COMPANION PLAY 之后中断时 FM-1 会一直播着：停走带/关 REC **不随 st["fm1"] 门控**
            # （只写过 LIVE 页控件、没走 ⑥ 写步数据的轮次也要收）；sync_restore_fm1 内部还会再调一次（幂等）。
            fm1_quiesce(s, "⓪ 收口")
            if st["fm1"]:
                ok = sync_restore_fm1(s, cap, "⓪ 收口")
                (s.ok if ok else s.fail)("⓪ 收口：FM-1 参数/引擎/电平/选中轨 == 写前捕获")
                if unwritable or extras[0] or extras[1] or extras[2]:
                    s.warn("⓪ 收口：T0 步数据含 STEPWRITE 写不回的内容（CONT/ micro / fill / 锁）——"
                           "步数据不自动还原，按 fm1-orig 捕获文件人工核对")
                else:
                    bad = fm1_restore_synth(s, 0, t0, "⓪ 收口")
                    (s.ok if not bad else s.fail)(
                        f"⓪ 收口：FM-1 T0 步数据 == 写前捕获（不符 {len(bad)} 项）")
            if s.resets != resets0:
                s.ser.note("live 收口：本轮截屏复位（Tab5 已从 flash 恢复）——FM-1 已按捕获还原，跳过 Tab5 还原；"
                           "主循环重跑会重拍入口快照")
                return
            s.cmd("SYNC MODE local")
            s.expect(r"^SYNC MODE mode=local", "⓪ 收口 SYNC MODE local")
            proj_snapshot_close(s, "live.work", 3, "⓪")
            select_track(s, entry_sel)
            s.cmd(f"UI {entry_page[0]}")
            s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "⓪ 收口：回入口页")
        except InjectError as e:
            s.ser.note(f"live 收口未完成：{e}")
            s.fail(f"⓪ 收口未完成：{e}")
        finally:
            try:
                store_cmd(s, "STORE AUTO ON" if auto0 else "STORE AUTO OFF",
                          r"^STORE AUTO (?:on|off)\r?$", "⓪ 收口：autosave 回入口开关")
            except InjectError as e:
                s.ser.note(f"live 收口：autosave 未恢复：{e}")

    try:
        # ---------- ① LOCAL 结构 ----------
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "① UI seq")
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "① UI live（页 id 21）")
        s.cmd("UI MEM")
        m = re.search(r"UI MEM page id=21 title=LIVE state=(\w+) est=(\d+) delta=(-?\d+) build_ms=(\d+)", s.last)
        if m is None:
            raise InjectError(f"UI MEM 缺少 LIVE 页行：{s.last.strip()[-200:]!r}")
        s.ok(f"① UI MEM LIVE state={m.group(1)} est={int(m.group(2)):,} delta={m.group(3)} build_ms={m.group(4)}")
        (s.ok if m.group(1) == "built" and int(m.group(2)) == LIVE_PAGE_EST and 0 < int(m.group(3)) <= LIVE_PAGE_EST
         and 0 < int(m.group(4)) <= NAV_BUILD_BUDGET_MS else s.fail)(
            f"① LIVE est={m.group(2)}（期望 {LIVE_PAGE_EST:,}）delta={m.group(3)}（0 < delta ≤ est）"
            f"build_ms={m.group(4)}（0 < x ≤ {NAV_BUILD_BUDGET_MS}）")
        (s.ok if re.search(rf"UI MEM GROUP SEQ built=2 sum_est={SEQ_SUM_EST} ", s.last) else s.fail)(
            f"① GROUP SEQ built=2 sum_est={SEQ_SUM_EST:,}")

        # ---------- ② LOCAL 工具条 ----------
        s.cmd("TAP %d %d" % LIVE_STOP)
        s.expect(r"-> LIVE stop", "② TAP STOP")
        s.cmd("STATE SNAP")
        s.expect_int(r"playing=(\d)", 0, "② STATE SNAP playing=0")
        s.cmd("TAP %d %d" % LIVE_PLAY)
        s.expect(r"-> LIVE play value=1", "② TAP PLAY")
        wait_playing(s, 1, "② PLAY 落地")
        s.cmd("ENG SNAP")
        s.expect(r"ENG SNAP playing=1 ", "② ENG SNAP playing=1")

        s.cmd("STATE SNAP")
        b0 = s.snap_int(r"bpm=(\d+)")
        # tap 的间隔 ≈ 0.3s + 命令往返；起点 BPM=120 时间隔 ≈0.5s 正好也算出 120（曾因此假红）。先把 BPM
        # 放到这个节奏下 tap 算不出的值（≈150），判据才不依赖往返延迟。
        s.cmd("PARAM GLOBAL 0 40")
        s.expect(r"PARAM GLOBAL id=0 value=40 applied=", "② 归一 BPM=40（tap 的判据不依赖往返延迟）")
        b0 = 40
        tap_v = b0
        for _ in range(5):
            time.sleep(0.30)
            s.cmd("TAP %d %d" % LIVE_BPM_XY)
            m = re.search(r"-> LIVE bpm value=(\d+)", s.last)
            (s.ok if m else s.fail)(f"② TAP BPM → {m.group(0) if m else '无回显'}")
            if m is None:
                break
            tap_v = int(m.group(1))
            if tap_v != b0:
                break
        s.cmd("STATE SNAP")
        s.expect_int(r"bpm=(\d+)", tap_v, f"② BPM tap 落地（{b0} → {tap_v}）")
        (s.ok if tap_v != b0 else s.fail)(f"② BPM tap 改变了本地 BPM（{b0} → {tap_v}）")

        eng = eng_live(s)
        m0 = eng["master"]
        s.cmd("TAP %d %d" % LIVE_MST_XY)
        s.expect(r"-> LIVE mst knob", "② TAP MST 标签 ⇒ 交还旋钮（op 11 值 127）")
        (s.ok if eng_live(s)["master"] == 0 else s.fail)("② ENG LIVE master=0（knob）")
        s.cmd("TAP %d %d" % LIVE_SLIDER_XY)
        s.expect(r"-> LIVE master value=63", "② TAP 滑条 x=558 ⇒ 页面电平 63")
        (s.ok if eng_live(s)["master"] == 64 else s.fail)("② ENG LIVE master=64（页面电平 + 1）")

        # ---------- ②b LOCAL 混音卡 ----------
        select_track(s, 0)
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "②b UI live（选轨 0 后回页）")
        p46, p48, p45 = live_param(s, 46), live_param(s, 48), live_param(s, 45)
        p33 = live_param(s, 33)
        ui_down(s, *live_mix_xy(0, 0), label="②b 按住 STU（T1）")
        s.cmd("STATE SNAP")
        (s.ok if (live_param(s, 46), live_param(s, 48), live_param(s, 45)) == (16, 127, 2) else s.fail)(
            f"②b STU 按下：46/48/45 = {live_param(s, 46)}/{live_param(s, 48)}/{live_param(s, 45)}（期望 16/127/2）")
        ui_up(s, "②b 松开 STU")
        (s.ok if (live_param(s, 46), live_param(s, 48), live_param(s, 45)) == (p46, p48, p45) else s.fail)(
            f"②b STU 松开还原 46/48/45 = {p46}/{p48}/{p45}")
        ui_down(s, *live_mix_xy(0, 1), label="②b 按住 DST（T1）")
        got33 = live_param(s, 33)
        (s.ok if got33 > p33 else s.fail)(f"②b DST 按下：33 {p33} → {got33}（推满）")
        ui_up(s, "②b 松开 DST")
        (s.ok if live_param(s, 33) == p33 else s.fail)(f"②b DST 松开还原 33 = {p33}")

        g26, g32 = param_global(s, 26), param_global(s, 32)
        ui_down(s, *live_mix_xy(3, 3), label="②b 按住 T4 REV（全局 26）")
        (s.ok if param_global(s, 26) > g26 else s.fail)(
            f"②b 鼓轨 REV 按下：G26 {g26} → {param_global(s, 26)}")
        ui_up(s, "②b 松开 T4 REV")
        (s.ok if param_global(s, 26) == g26 else s.fail)(f"②b 鼓轨 REV 松开还原 G26 = {g26}")
        ui_down(s, *live_mix_xy(3, 4), label="②b 按住 T4 DLY（全局 32）")
        (s.ok if param_global(s, 32) > g32 else s.fail)(
            f"②b 鼓轨 DLY 按下：G32 {g32} → {param_global(s, 32)}")
        ui_up(s, "②b 松开 T4 DLY")
        (s.ok if param_global(s, 32) == g32 else s.fail)(f"②b 鼓轨 DLY 松开还原 G32 = {g32}")

        def eng_flag(k: int, what: str) -> int:
            s.cmd("ENG SNAP")
            m2 = re.search(rf"ENG SNAP trk k={k} \S+ \S+ .*? {what}=(\d)", s.last)
            return int(m2.group(1)) if m2 else -1

        m_mute, s_solo = eng_flag(0, "mute"), eng_flag(0, "solo")
        s.cmd("TAP %d %d" % live_mix_xy(0, 5))
        s.expect(r"-> LIVE mute track=1 value=1", "②b TAP MUTE（轨 1）")
        (s.ok if eng_flag(0, "mute") == 1 - m_mute else s.fail)(f"②b ENG SNAP mute={eng_flag(0, 'mute')}")
        s.cmd("TAP %d %d" % live_mix_xy(0, 5))
        s.expect(r"-> LIVE mute track=1 value=0", "②b TAP MUTE（还原）")
        s.cmd("TAP %d %d" % live_mix_xy(0, 6))
        s.expect(rf"-> LIVE solo track=1 value={1 - s_solo}", "②b TAP SOLO（轨 1）")
        (s.ok if eng_flag(0, "solo") == 1 - s_solo else s.fail)(f"②b ENG SNAP solo={eng_flag(0, 'solo')}")
        s.cmd("TAP %d %d" % live_mix_xy(0, 6))
        s.expect(rf"-> LIVE solo track=1 value={s_solo}", "②b TAP SOLO（还原）")

        # fill_arm 由引擎在每个小节起点清零（上游 seq.c 的 ISR）；走带中读它是在和小节边界赛跑 ⇒ 先停走带
        s.cmd("TAP %d %d" % LIVE_STOP)
        s.expect(r"-> LIVE stop", "② 停走带（fill_next 的判据不与小节边界赛跑）")
        s.cmd("STATE SNAP")
        s.expect_int(r"playing=(\d)", 0, "② STATE SNAP playing=0（FILL 段）")
        s.cmd("SEQ REC")
        held0, arm0 = s.snap_int(r"fill_held=(\d)"), s.snap_int(r"fill_arm=(\d)")
        ui_down(s, *live_mix_xy(4, 0), label="②b 按住 FILL")
        s.cmd("SEQ REC")
        (s.ok if s.snap_int(r"fill_held=(\d)") == 1 - held0 else s.fail)(
            f"②b FILL 按住：fill_held={s.snap_int(r'fill_held=(\d)')}（基线 {held0}）")
        ui_up(s, "②b 松开 FILL")
        s.cmd("SEQ REC")
        s.expect_int(r"fill_held=(\d)", held0, "②b FILL 松开回基线")
        s.cmd("TAP %d %d" % live_mix_xy(4, 1))
        s.expect(r"-> LIVE fill_next pulse", "②b TAP FILL NEXT")
        s.cmd("SEQ REC")
        s.expect_int(r"fill_arm=(\d)", 1 - arm0, "②b FILL NEXT 翻转 fill_arm")
        s.cmd("TAP %d %d" % live_mix_xy(4, 1))
        s.expect(r"-> LIVE fill_next pulse", "②b TAP FILL NEXT（还原）")
        ui_down(s, *live_mix_xy(4, 2), label="②b 按住 THROW REV")
        (s.ok if eng_live(s)["throws"] & 1 else s.fail)(
            f"②b THROW REV 按住：ENG LIVE throws=0x{eng_live(s)['throws']:02X}")
        ui_up(s, "②b 松开 THROW REV")
        (s.ok if eng_live(s)["throws"] == 0 else s.fail)("②b THROW REV 松开：throws=0")
        ui_down(s, *live_mix_xy(4, 3), label="②b 按住 THROW ECHO")
        (s.ok if eng_live(s)["throws"] & 2 else s.fail)(
            f"②b THROW ECHO 按住：ENG LIVE throws=0x{eng_live(s)['throws']:02X}")
        ui_up(s, "②b 松开 THROW ECHO")
        (s.ok if eng_live(s)["throws"] == 0 else s.fail)("②b THROW ECHO 松开：throws=0")

        # ---------- ③ LOCAL 27 垫 + 四组色相 + 按下实色 ----------
        img = s.capture("live-default")
        for gi, (name, rgb, _grid, pads) in enumerate(LIVE_FX):
            xy = live_pad_probe(gi, pads[0][1], pads[0][2])
            px = img.getpixel(xy)
            dom = max(range(3), key=lambda i: px[i])
            want_dom = max(range(3), key=lambda i: rgb[i])
            (s.ok if dom == want_dom and px[dom] - min(px) >= 8 else s.fail)(
                f"③ {name} 组垫底色 {px}（主色道 {dom}，期望 {want_dom}：{name}）")
        s.probe_region(img, "③ CPU 位 LOCAL 显示 N/A（文字像素）", LIVE_CPU_BOX, C_TEXT_DIM, 16, 8)
        ui_down(s, *live_pad_xy(0, 0, 0), label="③ 按住 LOOP 4（实色探针）")
        img2 = s.capture("live-pressed")
        px = img2.getpixel(live_pad_probe(0, 0, 0))
        (s.ok if max(abs(a - b) for a, b in zip(px, (24, 204, 112))) <= 24 else s.fail)(
            f"③ 按住态实色：LOOP 4 垫 {px}（期望 ≈ 组色 0x1ECC70 的 rgb565 (24,204,112)）")
        ui_up(s, "③ 松开 LOOP 4")

        for gi, (name, _rgb, _grid, pads) in enumerate(LIVE_FX):
            for fx, col, row in pads:
                x, y = live_pad_xy(gi, col, row)
                s.cmd(f"TAP {x} {y}")
                s.expect(rf'-> LIVE pad fx={fx} label="{re.escape(LIVE_FX_LABELS[fx])}" pulse',
                         f"③ TAP 垫 {fx} {LIVE_FX_LABELS[fx]}")
                ui_down(s, x, y, label=f"③ 按住垫 {fx}")
                (s.ok if eng_live(s)["punch"] == fx else s.fail)(
                    f"③ 垫 {fx} 按住：ENG LIVE punch={eng_live(s)['punch']}（期望 {fx}）")
                ui_up(s, f"③ 松开垫 {fx}")
                (s.ok if eng_live(s)["punch"] == -1 else s.fail)(
                    f"③ 垫 {fx} 松开：ENG LIVE punch={eng_live(s)['punch']}（期望 -1 = 无）")

        # ---------- ④ 释放路径 ----------
        ui_down(s, *live_pad_xy(2, 0, 0), label="④ 按住 FILTER LOW 后离页")
        s.cmd("KEY 0x20 down")
        s.cmd("KEY 0x20 up")

        def page_now() -> int:
            s.cmd("STATE SNAP")
            return s.snap_int(r"page=(\d+)")

        # 待执行的切页由 UI 拍消费；同步 `UI` 会作废它 ⇒ 用只读的 STATE SNAP 等页面真的换过去
        sync_wait(page_now, lambda p: p == 11, 3.0)
        s.cmd("UI")
        s.expect(r"UI page=song \(11\)", "④ tab 离页 ⇒ 下一页（LIVE → SONG）")
        (s.ok if eng_live(s)["punch"] == -1 else s.fail)(
            f"④ 离页释放：ENG LIVE punch={eng_live(s)['punch']}（期望 -1 = 无）")
        ui_up(s, "④ 清理注入指针")
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "④ 回 LIVE")

        p46 = live_param(s, 46)
        fm46 = fm1_trackdump(s, 0)["p"].get(46)
        ui_down(s, *live_mix_xy(0, 0), label="④ 按住 STU 后切模式")
        (s.ok if live_param(s, 46) == 16 else s.fail)(f"④ STU 按住：本地 46={live_param(s, 46)}（期望 16）")
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", "④ STU 按住时切 COMPANION")
        (s.ok if live_param(s, 46) == p46 else s.fail)(
            f"④ 切模式时在旧执行端还原：本地 46={live_param(s, 46)}（期望 {p46}）")
        got46 = fm1_trackdump(s, 0)["p"].get(46)
        (s.ok if got46 == fm46 else s.fail)(f"④ 切模式后 FM-1 轨 0 的 46 未变：{got46}（期望 {fm46}）")
        s.cmd("SYNC MODE local")
        s.expect(r"^SYNC MODE mode=local", "④ 回 LOCAL")
        ui_up(s, "④ 清理注入指针")

        # ---------- ⑤ COMPANION 工具条 / 混音卡 ----------
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", "⑤ SYNC MODE companion")
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "⑤ UI live（COMPANION）")
        lv = live_live(s)
        s.ok(f"⑤ 入口 SYNC LIVE playing={lv['playing']} bpm={lv['bpm']} master="
             f"{'knob' if lv['master_knob'] else 'page(%d)' % lv['master']} cpu={lv['cpu']}")
        (s.ok if 0 <= lv["cpu"] <= 100 else s.fail)(f"⑤ CPU 设备百分比 cpu={lv['cpu']}（0..100）")
        s.cmd("TAP %d %d" % LIVE_PLAY)
        s.expect(r"-> LIVE play value=1", "⑤ TAP PLAY（COMPANION）")
        live_wait_live(s, lambda d: d["playing"] == 1, 2.0, "⑤ COMPANION")
        (s.ok if live_live(s)["playing"] == 1 else s.fail)("⑤ SYNC LIVE playing=1")

        cb0 = live_live(s)["bpm"]
        s.cmd("PARAM GLOBAL 0 40")
        s.expect(r"PARAM GLOBAL id=0 value=40 applied=", "⑤ 归一 BPM=40（tap 的判据不依赖往返延迟）")
        sync_wait(lambda: live_live(s)["bpm"], lambda v: v == 40, 2.0)
        cb_start = 40
        tap_v = cb_start
        for _ in range(5):
            time.sleep(0.30)
            s.cmd("TAP %d %d" % LIVE_BPM_XY)
            m = re.search(r"-> LIVE bpm value=(\d+)", s.last)
            (s.ok if m else s.fail)(f"⑤ TAP BPM（COMPANION）→ {m.group(0) if m else '无回显'}")
            if m is None:
                break
            tap_v = int(m.group(1))
            if tap_v != cb_start:
                break
        got = sync_wait(lambda: live_live(s)["bpm"], lambda v: v == tap_v, 2.0)
        (s.ok if got == tap_v else s.fail)(f"⑤ SYNC LIVE bpm {cb_start} → {got}（期望 {tap_v}）")
        s.cmd(f"PARAM GLOBAL 0 {cb0}")
        s.expect(rf"PARAM GLOBAL id=0 value={cb0} applied=", "⑤ 还原 BPM")

        s.cmd("TAP %d %d" % LIVE_MST_XY)
        s.expect(r"-> LIVE mst knob", "⑤ TAP MST 标签（COMPANION）")
        s.cmd("TAP %d %d" % LIVE_SLIDER_XY)
        s.expect(r"-> LIVE master value=63", "⑤ TAP 滑条（COMPANION）")
        got = sync_wait(lambda: live_live(s)["master"], lambda v: v == 64, 2.0)
        (s.ok if got == 64 else s.fail)(f"⑤ SYNC LIVE master=page({got})（期望 page(64)）")
        s.cmd("SEQ APPLY MASTER 127")
        s.expect(r"SEQ APPLY MASTER applied=1 ", "⑤ 还原 master（交还旋钮）")

        lv = live_live(s)
        for row, name, key in ((5, "MUTE", "mutes"), (6, "SOLO", "solos")):
            bit = 1 << 0
            before = (lv[key] & bit) != 0
            s.cmd("TAP %d %d" % live_mix_xy(0, row))
            s.expect(rf"-> LIVE {name.lower()} track=1 value={0 if before else 1}", f"⑤ TAP {name}")
            got = sync_wait(lambda: (live_live(s)[key] & bit) != 0, lambda v: v != before, 2.0)
            (s.ok if got != before else s.fail)(f"⑤ SYNC LIVE {key} bit0 翻转（{before} → {got}）")
            s.cmd("TAP %d %d" % live_mix_xy(0, row))
            sync_wait(lambda: (live_live(s)[key] & bit) != 0, lambda v: v == before, 2.0)

        ui_down(s, *live_mix_xy(4, 0), label="⑤ 按住 FILL（COMPANION）")
        got = sync_wait(lambda: live_live(s)["flags"] & 0x10, lambda v: v != 0, 2.0)
        (s.ok if got else s.fail)(f"⑤ SYNC LIVE flags FILL_NOW=0x{live_live(s)['flags']:02X}")
        ui_up(s, "⑤ 松开 FILL")
        sync_wait(lambda: live_live(s)["flags"] & 0x10, lambda v: v == 0, 2.0)
        ui_down(s, *live_mix_xy(4, 2), label="⑤ 按住 THROW REV（COMPANION）")
        got = sync_wait(lambda: live_live(s)["throws"] & 1, lambda v: v != 0, 2.0)
        (s.ok if got else s.fail)(f"⑤ SYNC LIVE throws=0x{live_live(s)['throws']:02X}（REV 位）")
        ui_up(s, "⑤ 松开 THROW REV")
        sync_wait(lambda: live_live(s)["throws"], lambda v: v == 0, 2.0)
        (s.ok if live_live(s)["throws"] == 0 else s.fail)("⑤ THROW 松开：throws=0")

        # 27 垫：按住 ⇒ punch = 解码后的效果号 0..26；松开 ⇒ -1（播放中 8Hz 轮询）
        for gi, (name, _rgb, _grid, pads) in enumerate(LIVE_FX):
            for fx, col, row in pads:
                x, y = live_pad_xy(gi, col, row)
                ui_down(s, x, y, label=f"⑤ 按住垫 {fx}")
                got = sync_wait(lambda: live_live(s)["punch"], lambda v: v == fx, 2.0)
                (s.ok if got == fx else s.fail)(
                    f"⑤ COMPANION 垫 {fx} 按住：SYNC LIVE punch={got}（期望 {fx} = 效果号）")
                ui_up(s, f"⑤ 松开垫 {fx}")
                got = sync_wait(lambda: live_live(s)["punch"], lambda v: v == -1, 2.0)
                (s.ok if got == -1 else s.fail)(f"⑤ COMPANION 垫 {fx} 松开：punch={got}（期望 -1）")

        ui_down(s, *live_pad_xy(2, 1, 0), label="⑤ 按住 FILTER HIGH 后离页")
        s.cmd("KEY 0x20 down")
        s.cmd("KEY 0x20 up")
        time.sleep(UI_TICK_S * 3)
        s.cmd("UI")
        got = sync_wait(lambda: live_live(s)["punch"], lambda v: v == -1, 2.0)
        (s.ok if got == -1 else s.fail)(f"⑤ COMPANION 离页释放：SYNC LIVE punch={got}（期望 -1）")
        ui_up(s, "⑤ 清理注入指针")
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "⑤ 回 LIVE")

        # ---------- ⑥ COMPANION 原始 MIDI 录音 ----------
        s.cmd("SEQ APPLY STOP")
        s.expect(r"SEQ APPLY STOP applied=1 ", "⑥ 停走带")
        sync_wait_queue(s)
        rec_ok = not unwritable and not extras[0] and not extras[1] and not extras[2]
        if not rec_ok:
            s.warn(f"⑥ 原始 MIDI 录音 SKIP：FM-1 T0 写前捕获不可保真还原"
                   f"（不可写标志 {unwritable or '无'}；micro/fill/锁有值={extras}）——fail-closed 不写 T0")
        else:
            st["fm1"] = True
            if sync_live(s)["sel"] != 0:
                sync_device_select(s, 0)   # 原始 MIDI 录音落到设备选中轨：先归 0（T0）
            seq_wait_steps(s, 0, "⑥")
            s.cmd("SEQ APPLY PATTERN 0 3 0")
            s.expect(r"SEQ APPLY PATTERN applied=1 ", "⑥ 经执行端清 FM-1 T0（写前已捕获）")
            sync_wait_queue(s, 30.0)
            s.cmd("SEQ APPLY PLAY")
            s.expect(r"SEQ APPLY PLAY applied=1 ", "⑥ 起播")
            live_wait_live(s, lambda d: d["playing"] == 1, 2.0, "⑥ 播放")
            s.cmd("SEQ APPLY RECTOGGLE")
            s.expect(r"SEQ APPLY RECTOGGLE applied=1 ", "⑥ REC（LIVE op 4）")
            time.sleep(0.5)
            for code in (0x21, 0x21, 0x23):
                s.cmd(f"KEY 0x{code:02X} down")
                s.cmd(f"KEY 0x{code:02X} up")
                time.sleep(0.45)
            s.cmd("SEQ APPLY STOP")
            s.expect(r"SEQ APPLY STOP applied=1 ", "⑥ STOP")
            sync_wait_queue(s, 30.0)
            time.sleep(0.5)
            d = fm1_stepdump(s, 0)
            hits = [(x["idx"] + 1, [n for n in x["note"] if n])
                    for x in d["steps"] if x["n"]]
            s.ok(f"⑥ 录音后 FM-1 T0 非空步：{hits[:8]}（共 {len(hits)}）")
            (s.ok if any(60 in notes for _i, notes in hits) else s.fail)(
                "⑥ 原始 MIDI 录音：FM-1 T0 出现 C4（60）")
            (s.ok if any(64 in notes for _i, notes in hits) else s.fail)(
                "⑥ 原始 MIDI 录音：FM-1 T0 出现 E4（64）")
            lv = fm1_rec_off(s, "⑥ 收口")
            (s.ok if lv["recs"] == 0 and (lv["flags2"] & 1) == 0 else s.fail)(
                f"⑥ 收口 REC 已关：recs=0x{lv['recs']:02X} flags2&1={lv['flags2'] & 1}")

        # 操作员在环的其余部分不做：本场景不再写 FM-1
    finally:
        try:
            restore()
        except InjectError as e:
            s.ser.note(f"live finally：收口未完成：{e}")
            raise


# ---------------------------------------------------------------- MIXER（5B-2）---
# 几何与 page_mixer.c 的布局宏同名同值（屏幕绝对 y = 页内坐标 + 页签条 72）：
# 通道条 k 的 x = 24 + k*312（宽 296）；标题行页内 40..76；推子带 112..520，其中
# **可见轨道** 166..466（300 高居中）；三按钮页内 536..580（88 宽、间距 16）。
RE_MIXER_BUILD = re.compile(r"页面构建 page=MIXER\(1\) 池增量=(-?\d+)B 预算=(\d+)B "
                            r"池剩余=(-?\d+)B 耗时=(\d+)ms")


KEY_GLO, KEY_SEL = 0x41, 0x40      # K_ALT = APP_LAYER_GLO(0x08) / K_CTRL = APP_LAYER_SEL(0x04)
KEY_1 = 0x01                       # K_1..K_8 = 0x01..0x08：GLO 1–4 mute / 5–8 solo，SEL 1–4 选轨
# 演奏键位表（input_map.h 的 ACT_NOTE 行）：音符 → 键码，48 = 低八度行 z（C3）… 72 = 高八度行 i
# C4（60）两个键都可达（低八度行 "," = 高八度行 q）；取 q，与其它场景的 last_note 归一同一键。
KEY_FOR_NOTE = {48: 0x42, 49: 0x33, 50: 0x43, 51: 0x34, 52: 0x44, 53: 0x45, 54: 0x36, 55: 0x46,
                56: 0x37, 57: 0x47, 58: 0x38, 59: 0x48, 60: 0x21, 61: 0x02, 62: 0x22, 63: 0x03,
                64: 0x23, 65: 0x24, 66: 0x05, 67: 0x25, 68: 0x06, 69: 0x26, 70: 0x07, 71: 0x27,
                72: 0x28}


def trk_mix(s: Session) -> dict:
    """`ENG SNAP` 四轨的 (mute, armed, solo)——引擎真值（轨号 → 三元组）。"""
    s.cmd("ENG SNAP")
    rows = re.findall(r"ENG SNAP trk k=(\d) \S+ .*? mute=(\d) armed=(\d) solo=(\d)", s.last)
    if len(rows) != 4:
        raise InjectError(f"ENG SNAP trk 行不完整（{len(rows)}/4）：{s.last!r}")
    return {int(k): (int(m), int(a), int(so)) for k, m, a, so in rows}


def key_with_layer(s: Session, layers: tuple, codes: tuple, held_mask: int, label: str) -> None:
    """按住层键 → 依次按下/释放 codes → 松开层键：一次 `cmd_batch` 写入（行间无主机延迟，
    每个 down 都配 up），批内两份 `STATE SNAP` 自证按下期间 `layer_held` == held_mask、
    松开后回 0。逐行断言 `KEY` 回显的顺序（命令都被派发、未被吞）。"""
    lines = [f"KEY 0x{c:02X} down" for c in layers] + ["STATE SNAP"]
    for c in codes:
        lines += [f"KEY 0x{c:02X} down", f"KEY 0x{c:02X} up"]
    lines += [f"KEY 0x{c:02X} up" for c in reversed(layers)] + ["STATE SNAP"]
    s.cmd_batch(lines)
    want = [("down", c) for c in layers] + [(ev, c) for c in codes for ev in ("down", "up")] + \
           [("up", c) for c in reversed(layers)]
    got = [(ev, int(c, 16)) for c, ev in
           re.findall(r"KEY 0x([0-9A-F]{2}) (down|up) \S+ elapsed_us=\d+", s.last)]
    (s.ok if got == want else s.fail)(
        f"{label}: KEY 回显 {len(got)}/{len(want)} 行、顺序{'一致' if got == want else '不一致'}"
        + ("" if got == want else f"（实得 {got}）"))
    held = re.findall(r"layer_held=0x([0-9A-F]{2})", s.last)
    (s.ok if held == [f"{held_mask:02X}", "00"] else s.fail)(
        f"{label}: 按下期间 layer_held={'/'.join(held) or '缺'}（期望 {held_mask:#04x} → 0x00）")


def param_global(s: Session, gid: int) -> int:
    """`PARAM GLOBAL <id>`：全局参数（song.g[]）的真值（console 无 value 时只读回显）。"""
    s.cmd(f"PARAM GLOBAL {gid}")
    m = re.search(rf"PARAM GLOBAL id={gid} value=(-?\d+) ", s.last)
    if m is None:
        raise InjectError(f"PARAM GLOBAL {gid} 回显异常：{s.last.strip()!r}")
    return int(m.group(1))


def param_global_write(s: Session, gid: int, value: int) -> None:
    """`PARAM GLOBAL <id> <value>`：经状态层 CMD_SET_GLOBAL 写全局参数（钳位在引擎）。"""
    s.cmd(f"PARAM GLOBAL {gid} {value}")
    s.expect(rf"PARAM GLOBAL id={gid} value={value} applied={value}\b",
             f"写全局 {gid} 为 {value}")


def eng_trk_level(s: Session, k: int) -> int:
    """`ENG SNAP trk k` 的 level（= 该轨 p[P_LEVEL] 投影；鼓轨上这是死参数，仅用于
    证明 Mixer 的鼓轨推子**不改**它）。"""
    s.cmd("ENG SNAP")
    m = re.search(rf"ENG SNAP trk k={k} \S+ \S+ level=(\d+) ", s.last)
    if m is None:
        raise InjectError(f"ENG SNAP 缺轨 {k} 的 level：{s.last.strip()[:160]!r}")
    return int(m.group(1))


def mixer_truth(s: Session) -> dict:
    """四轨的 (level, mute, armed, solo)——引擎真值（写后下一拍落地）。

    鼓轨（轨 3）的 level 取 `PARAM GLOBAL 25`（G_DRLVL）：`ENG SNAP trk k=3 level` 读的
    是 `p[P_LEVEL]`，鼓总线的增益在上游读全局（drums.c），那个投影没人消费。"""
    s.cmd("ENG SNAP")
    rows = re.findall(r"ENG SNAP trk k=(\d) \S+ \S+ level=(\d+) mute=(\d) armed=(\d) solo=(\d)",
                      s.last)
    if len(rows) != 4:
        raise InjectError(f"ENG SNAP trk 行不完整（{len(rows)}/4）：{s.last!r}")
    out = {int(k): {"level": int(lv), "mute": int(m), "armed": int(a), "solo": int(so)}
           for k, lv, m, a, so in rows}
    out[MIXER_DRUM]["level"] = param_global(s, G_DRLVL)
    return out


def mixer_read_level(s: Session, k: int) -> int:
    """`UI MIXER LEVEL <k>`：console 直读轨 k 的电平（轨 0–2 = `trk[k].level`、鼓轨 =
    全局 `G_DRLVL`；`PARAM` 只作用于选中轨，逐轨读只能走这条）。"""
    s.cmd(f"UI MIXER LEVEL {k}")
    m = re.search(rf"UI MIXER LEVEL track={k} value=(\d+)", s.last)
    if m is None:
        raise InjectError(f"UI MIXER LEVEL {k} 回显异常：{s.last.strip()!r}")
    return int(m.group(1))


def mixer_select(s: Session, k: int) -> None:
    """标题行 TAP 选轨（留在本页）并断言状态层选中/焦点轨。"""
    x, y = mixer_title_xy(k)
    s.cmd(f"TAP {x} {y}")
    s.expect(rf"-> TRACKS select track={k} CMD_SELECT_TRACK", f"TAP 标题 track={k}")
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", k, f"STATE SNAP selected_track={k}")
    s.expect_int(r"focus_track=(\d+)", k, f"STATE SNAP focus_track={k}")
    time.sleep(UI_TICK_S)  # 页面缓存（标题色/EDITING）下一拍落地；trk[] 真值读由
                           # mixer_await_level/mixer_await_flag 有界轮询，不靠固定 sleep


MIXER_SETTLE_S = 0.5   # state_sync 落地预算（30ms 拍；实测慢拍可达 ~270ms）


def mixer_await_level(s: Session, k: int, want, timeout: float = MIXER_SETTLE_S) -> int:
    """有界轮询 `UI MIXER LEVEL k` 到 want（int 或 (lo, hi)），返回落地值。

    固定 30ms sleep 对 30ms 的 state_sync 拍没有余量（慢拍实测 ~270ms）；这里按命令
    往返轮询到超时，settle 时间写进 transcript 注记。超时返回最后读数，由调用方断言
    （失败方向是 FAIL，不会假通过）。"""
    t0 = time.monotonic()
    got = mixer_read_level(s, k)
    while time.monotonic() - t0 < timeout:
        hit = got == want if isinstance(want, int) else want[0] <= got <= want[1]
        if hit:
            break
        time.sleep(0.005)
        got = mixer_read_level(s, k)
    s.ser.note(f"settle level track={k} want={want} got={got} "
               f"{(time.monotonic() - t0) * 1000:.0f}ms")
    return got


def mixer_await_flag(s: Session, k: int, what: str, want: int,
                     timeout: float = MIXER_SETTLE_S) -> int:
    """有界轮询 `ENG SNAP trk k` 的 mute/solo 到 want；返回落地值（调用方断言）。"""
    t0 = time.monotonic()
    got = mixer_truth(s)[k][what]
    while got != want and time.monotonic() - t0 < timeout:
        time.sleep(0.005)
        got = mixer_truth(s)[k][what]
    s.ser.note(f"settle {what} track={k} want={want} got={got} "
               f"{(time.monotonic() - t0) * 1000:.0f}ms")
    return got


def mixer_others_same(s: Session, k: int, ref: dict, label: str) -> None:
    """扇出回归：TAP 推子/按钮只作用于轨 k，其余三轨的 level/mute/solo/armed 必须不变。

    单轨写入靠回显 + 逐轨回读就能抓；但「一次写四轨」的回归会让每个 TAP 把所有轨写成
    同一个值，交叉核对反而自洽——这里拿 TAP 前的 `mixer_truth()` 逐个比其余三轨。"""
    got = mixer_truth(s)
    bad = [f"{j}:{w} {got[j][w]}≠{ref[j][w]}" for j in range(4) if j != k
           for w in ("level", "mute", "solo", "armed") if got[j][w] != ref[j][w]]
    (s.ok if not bad else s.fail)(f"{label}：其余三轨 level/mute/solo/armed 不变"
                                  + ("" if not bad else f"（扇出 {bad}）"))


def mixer_write_level(s: Session, k: int, value: int) -> int:
    """经状态层写电平并轮询落地：轨 0–2 走 `PARAM 0`（选中轨的 P_LEVEL），鼓轨走
    `PARAM GLOBAL 25`（G_DRLVL——鼓总线增益在上游是全局参数）。"""
    if k == MIXER_DRUM:
        param_global_write(s, G_DRLVL, value)
        return mixer_await_level(s, k, value)
    mixer_select(s, k)
    s.cmd(f"PARAM 0 {value}")
    s.expect(rf"PARAM track={k} id=0 value={value} applied={value} ", f"写轨 {k} 电平 {value}")
    return mixer_await_level(s, k, value)


def mixer_flip(s: Session, k: int, what: str, b: int, want: int) -> int:
    """TAP MUTE/SOLO 到 want（1 = 开）并轮询 `ENG SNAP trk` 落地；返回落地值。

    console 无 MUTE/SOLO 命令，写路径只能是 TAP。"""
    x, y = mixer_btn_xy(k, b)
    s.cmd(f"TAP {x} {y}")
    s.expect(rf"-> MIXER {what} track={k} value={want}\b", f"TAP {what.upper()} track={k} → {want}")
    return mixer_await_flag(s, k, what, want)


def mixer_click(s: Session, xy: tuple, label: str) -> None:
    """屏幕坐标点击（console `UI CLICK`）：临时 pointer indev → LVGL 命中测试 → CLICKED →
    页面回调里的 page_mixer_tap。这是**物理触摸**那条链；`TAP` 直接调页面 hit-test，绕过
    LVGL 回调（控件没接回调时 TAP 照样绿）。效果由调用方的 STATE/ENG/PARAM 断言证明。"""
    x, y = xy
    s.cmd(f"UI CLICK {x} {y}")
    s.expect(rf"UI CLICK x={x} y={y}\b", label)
    time.sleep(UI_TICK_S)  # 标题色/读数由下一拍 update 落地


# ---- 拖动 / 长按注入（console `UI DRAG` / `UI LPRESS`，5D-1a Task 1）----
# 与 `UI CLICK` 同一个临时 pointer indev（LVGL 命中测试 / LONG_PRESSED / CLICKED → 控件回调）。
# 坐标 = 屏幕绝对坐标（含页签条）；范围与固件 `eng_uint` 的上限一致，越界在主机侧就拒绝。
UI_INJECT_W = 1280
UI_INJECT_H = 720
UI_DRAG_MAX_STEPS = 64
UI_DRAG_DEFAULT_STEPS = 8
UI_DRAG_MAX_HOLD_MS = 3000
UI_DRAG_HOLD_MS = 450  # 长按起手再拖（5D-1a Task 3）：≥ LVGL long_press_time 400ms
UI_LPRESS_MAX_MS = 3000
UI_LPRESS_DEFAULT_MS = 450  # Sloop Go 的长按阈；LVGL long_press_time 是 400ms
UI_INJECT_SEG_S = 0.010    # 固件每段 1 个 FreeRTOS 拍（CONFIG_FREERTOS_HZ=100）


def _ui_inject_point(x: int, y: int) -> None:
    if not (0 <= x < UI_INJECT_W and 0 <= y < UI_INJECT_H):
        raise InjectError(f"注入坐标越界 ({x},{y})：x 0..{UI_INJECT_W - 1}、y 0..{UI_INJECT_H - 1}")


def ui_drag_cmd(x1: int, y1: int, x2: int, y2: int, steps: int = UI_DRAG_DEFAULT_STEPS,
                hold: int = 0) -> str:
    """`UI DRAG` 命令行（steps 恒显式给出，回显才可比对；hold > 0 才追加第 6 个参数）。"""
    _ui_inject_point(x1, y1)
    _ui_inject_point(x2, y2)
    if not 1 <= steps <= UI_DRAG_MAX_STEPS:
        raise InjectError(f"UI DRAG steps 越界 {steps}：1..{UI_DRAG_MAX_STEPS}")
    if not 0 <= hold <= UI_DRAG_MAX_HOLD_MS:
        raise InjectError(f"UI DRAG hold 越界 {hold}：0..{UI_DRAG_MAX_HOLD_MS}")
    return f"UI DRAG {x1} {y1} {x2} {y2} {steps}" + (f" {hold}" if hold else "")


def ui_drag_echo(x1: int, y1: int, x2: int, y2: int, steps: int = UI_DRAG_DEFAULT_STEPS,
                 hold: int = 0) -> str:
    """`UI DRAG` 成功回显的正则（`UI DRAG x1=… y1=… x2=… y2=… steps=N hold=M ok`）。"""
    return rf"UI DRAG x1={x1} y1={y1} x2={x2} y2={y2} steps={steps} hold={hold} ok\b"


def ui_lpress_cmd(x: int, y: int, ms: int = UI_LPRESS_DEFAULT_MS) -> str:
    _ui_inject_point(x, y)
    if not 1 <= ms <= UI_LPRESS_MAX_MS:
        raise InjectError(f"UI LPRESS ms 越界 {ms}：1..{UI_LPRESS_MAX_MS}")
    return f"UI LPRESS {x} {y} {ms}"


def ui_lpress_echo(x: int, y: int, ms: int = UI_LPRESS_DEFAULT_MS) -> str:
    return rf"UI LPRESS x={x} y={y} ms={ms} ok\b"


def ui_drag(s: Session, x1: int, y1: int, x2: int, y2: int, steps: int = UI_DRAG_DEFAULT_STEPS,
            label: str = "", hold: int = 0) -> None:
    """屏幕坐标拖动：在 (x1,y1) 按下 →（hold ms ≥ 400：同点再读一次 ⇒ LVGL LONG_PRESSED，长按起手
    的手势）→ 沿直线分 steps 段移动 → 在 (x2,y2) 松手（**物理触摸**那条链）。固件全程持 LVGL 锁
    （hold + steps × 10ms），故 timeout 随两者放宽。回显只有参数；拖动了什么由调用方的
    STATE/ENG/SEQ 断言或截屏像素抽检证明。"""
    s.cmd(ui_drag_cmd(x1, y1, x2, y2, steps, hold),
          timeout=max(s.timeout, UI_INJECT_SEG_S * steps + hold / 1000.0 + 1.0))
    s.expect(ui_drag_echo(x1, y1, x2, y2, steps, hold),
             label or f"UI DRAG ({x1},{y1})→({x2},{y2}) ×{steps}" + (f" hold {hold}ms" if hold else ""))
    time.sleep(UI_TICK_S)  # 页面重画由下一拍 update 落地


def ui_down(s: Session, x: int, y: int, label: str = "") -> None:
    """`UI DOWN`：物理触摸路径按下但不松手，供换轨等其它输入插在手势中间。"""
    _ui_inject_point(x, y)
    s.cmd(f"UI DOWN {x} {y}")
    s.expect(rf"UI DOWN x={x} y={y} ok\b", label or f"UI DOWN ({x},{y})")


def ui_move(s: Session, x: int, y: int, label: str = "") -> None:
    """`UI MOVE`：把尚未松开的注入指针移到新坐标。"""
    _ui_inject_point(x, y)
    s.cmd(f"UI MOVE {x} {y}")
    s.expect(rf"UI MOVE x={x} y={y} ok\b", label or f"UI MOVE ({x},{y})")


def ui_up(s: Session, label: str = "") -> None:
    """`UI UP`：松开并销毁 `UI DOWN` 留下的注入指针。"""
    s.cmd("UI UP")
    s.expect(r"UI UP ok\b", label or "UI UP")


def ui_drag_latch(s: Session, x1: int, y1: int, x2: int, y2: int, steps: int = UI_DRAG_DEFAULT_STEPS,
                  hold: int = 0, label: str = "") -> None:
    """`UI DRAG … latch`（5D-1b Task 6b）：Sequencer 页卷帘上的一次拖动**松手不提交**——预览留在屏幕上，紧随的截屏 /
    像素探针据此证明「拖动中音符画在落点」；步数据不变（真值由调用方断言）。回显比 ui_drag 多一段 ` latch`。"""
    s.cmd(f"UI DRAG {x1} {y1} {x2} {y2} {steps} {hold} latch",  # latch 是第 9 个参数：hold 必须显式给出
          timeout=max(s.timeout, UI_INJECT_SEG_S * steps + hold / 1000.0 + 1.0))
    s.expect(rf"UI DRAG x1={x1} y1={y1} x2={x2} y2={y2} steps={steps} hold={hold} latch ok\b",
             label or f"UI DRAG latch ({x1},{y1})→({x2},{y2}) ×{steps}")
    time.sleep(UI_TICK_S)


def step_fields_line(text: str, prefix: str) -> dict:
    """合成轨一步的线上字段行（`<prefix>idx=… n=… note=a,b,c,d time=… flags=… vel=… lvl=… rat=…`：`FM1 TRACKSTEP track=k `
    与 `SYNC STEPS ` / `SYNC DRAFT ` 同形）→ `{idx, n, note[4], time, flags, vel, lvl[4], rat[4]}`。"""
    line = next((l for l in text.splitlines() if l.startswith(prefix + "idx=")), "")
    if not line:
        raise InjectError(f"缺少 `{prefix}idx=` 行：{text.strip()[-160:]!r}")
    body = re.sub(r" micro=-?\d+ fill=\d+$", "", line)  # SYNC STEPS / DRAFT 行尾的 extras 不属于步字段
    d = _fm1_dump_steps("FM1 STEPDUMP track=0 " + body[len(prefix):])
    if len(d) != 1:
        raise InjectError(f"步字段行解析失败：{line!r}")
    return d[0]


def fm1_trackstep(s: Session, k: int, idx: int) -> dict:
    """`FM1 TRACKSTEP k idx`：FM-1 上轨 k 第 idx 步的直接读数（5D-1b Task 6b 的合成轨真值）。"""
    s.cmd(f"FM1 TRACKSTEP {k} {idx}")
    return step_fields_line(s.last, f"FM1 TRACKSTEP track={k} ")


def sync_step(s: Session, idx: int) -> dict:
    """`SYNC STEPS idx`：Tab5 步数据区（COMPANION = 设备步数据源的副本）的第 idx 步。"""
    s.cmd(f"SYNC STEPS {idx}")
    return step_fields_line(s.last, "SYNC STEPS ")


def stepwrite_cmd(track: int, st: dict, idx: int = None) -> str:
    """合成轨一步 → `SEQ APPLY STEPWRITE` 命令行（lvl / rat 按每音符 2bit 打包；idx 缺省取读数自带的）。"""
    i = st["idx"] if idx is None else idx
    pack = lambda v: sum((v[k] & 3) << (2 * k) for k in range(4))  # noqa: E731
    notes = list(st["note"]) + [0] * (4 - len(st["note"]))
    return (f"SEQ APPLY STEPWRITE {track} {i} {st['n']} {' '.join(str(v) for v in notes)} {st['time']} "
            f"{st['flags']} {st['vel']} {pack(st['lvl'])} {pack(st['rat'])}")


def ui_lpress(s: Session, x: int, y: int, ms: int = UI_LPRESS_DEFAULT_MS, label: str = "") -> None:
    """屏幕坐标长按：按下 → 等 ms（LVGL 在此后的按下读里发 LONG_PRESSED）→ 松手（松手照发
    CLICKED——页面回调若按松手点命中，长按同一个控件仍会触发它）。timeout 随 ms 放宽。"""
    s.cmd(ui_lpress_cmd(x, y, ms), timeout=max(s.timeout, ms / 1000.0 + 1.0))
    s.expect(ui_lpress_echo(x, y, ms), label or f"UI LPRESS ({x},{y}) {ms}ms")
    time.sleep(UI_TICK_S)


def mixer_fader_tap(s: Session, k: int, y: int, want, label: str) -> int:
    """TAP 推子：断言回显（want 的正则化形式）并轮询 `UI MIXER LEVEL` 落地后返回。"""
    echo = "(?:63|64)" if isinstance(want, tuple) else str(want)
    x, y = mixer_fader_xy(k, y)
    s.cmd(f"TAP {x} {y}")
    s.expect(rf"-> MIXER level track={k} value={echo}\b", label)
    return mixer_await_level(s, k, want)


def run_mixer(s: Session) -> None:
    """③ MIXER（5B-2）：结构/池 → 推子高度映射（含鼓轨全局）→ MUTE/SOLO（TAP）→ GLO/SEL
    层键 → 标题选轨 → EDIT/ENTER → **物理触摸（UI CLICK，LVGL 回调链）** → 键盘 ←/→/↑/↓
    → 池有序对与往返 → 3 张截屏；收口还原。

    真值：轨 0–2 用 `ENG SNAP trk` / `UI MIXER LEVEL`（console 直读 `trk[k].level`）；
    **鼓轨（轨 3）用 `PARAM GLOBAL 25`（G_DRLVL）**——鼓总线增益在上游读全局，鼓轨的
    `P_LEVEL` 是死参数（drums.c），`ENG SNAP trk k=3 level` 只用来证明推子没动它。
    MUTE/SOLO 没有 console 命令、`PARAM` 只作用于选中轨，故写路径走 TAP/`UI CLICK`
    （与控件回调同一动作函数，写完有界轮询让 `trk[]`/`g[]` 落地）。入口快照（选中轨、
    页、四轨 level/mute/solo）在归一之前拍，`try/finally` 还原——断言不过、InjectError、
    截屏复位重跑都走到；autosave 在场景内关闭、收口恢复入口值。runner 级 `LIVEHASH`
    入口==出口另由收口按入口哈希自证。"""
    s.cmd("UI")
    m = re.search(r"UI page=(\w+) \((\d+)\)", s.last)
    entry_page = (m.group(1), m.group(2))
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    base = mixer_truth(s)
    s.cmd("STORE STATS")
    auto0 = s.snap_int(r"autosave=(\d)")
    ensure_stopped(s)
    entry_hash = live_hash(s)
    resets0 = s.resets   # 截屏复位会在这里之外递增；收口据它跳过旧快照断言
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⓪ STORE AUTO OFF（本场景免自动存档）")

    def restore() -> None:
        if s.resets != resets0:
            # ScenarioRestart：截屏传输失败已把设备硬复位，工程从 flash 恢复——入口快照
            # 是复位前的，拿它去写/断言复位后的设备只会假 FAIL。主循环会重跑并重拍快照。
            s.ser.note("mixer 收口：本轮发生截屏复位（设备已从 flash 恢复）——跳过还原与 "
                       "LIVEHASH 自证；主循环重跑会重新拍入口快照")
            return
        try:
            s.cmd("UI mixer")
            s.expect(r"UI page=mixer \(1\)", "收口：UI mixer")
            for k in range(4):
                if mixer_read_level(s, k) != base[k]["level"]:
                    mixer_write_level(s, k, base[k]["level"])
            cur = mixer_truth(s)
            for k in range(4):
                for what, b in (("mute", 0), ("solo", 1)):
                    if cur[k][what] != base[k][what]:
                        mixer_flip(s, k, what, b, base[k][what])
            after = mixer_truth(s)
            bad = [f"{k}:{w} {after[k][w]}≠{base[k][w]}" for k in range(4)
                   for w in ("level", "mute", "solo") if after[k][w] != base[k][w]]
            (s.ok if not bad else s.fail)("收口：四轨 level/mute/solo 回入口值"
                                          + ("" if not bad else f"（不符 {bad}）"))
            mixer_select(s, entry_sel)
            s.cmd(f"UI {entry_page[0]}")
            s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "收口：回入口页")
            exit_hash = live_hash(s)
            (s.ok if exit_hash == entry_hash else s.fail)(
                f"⑩ LIVEHASH 入口 {entry_hash:08X} == 出口 {exit_hash:08X}（场景自证）")
        except InjectError as e:
            s.ser.note(f"mixer 收口还原未完成：{e}")
            s.fail(f"收口还原未完成：{e}")
        finally:
            try:
                store_cmd(s, "STORE AUTO ON" if auto0 else "STORE AUTO OFF",
                          r"^STORE AUTO (?:on|off)\r?$", "收口：autosave 回入口开关")
            except InjectError as e:
                s.ser.note(f"mixer 收口 autosave 未恢复：{e}")

    try:
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "⓪ UI mixer")
        s.ser.note(f"入口快照：页 {entry_page[0]}、选中轨 {entry_sel}、四轨 {base}、"
                   f"autosave={auto0}、LIVEHASH={entry_hash:08X}")

        # ---------- ① 结构：UI MEM page id=1 title=MIXER est=10,240 ----------
        mem = param_mem(s)
        (s.ok if re.search(r"UI MEM page id=1 title=MIXER state=built", s.last) else s.fail)(
            "① UI MEM 页行 id=1 title=MIXER state=built")
        state_, est, delta = mem["pages"].get(1, ("?", 0, 0))
        (s.ok if est == MIXER_EST else s.fail)(
            f"① MIXER est={est}（期望 {MIXER_EST:,}，不得上抬）")
        (s.ok if 0 < delta <= MIXER_EST else s.fail)(
            f"① MIXER delta={delta}（0 < delta ≤ {MIXER_EST:,}）")
        g = mem["groups"]["MIXER"]
        (s.ok if g["built"] == 1 and g["sum_est"] == MIXER_EST else s.fail)(
            f"① MIXER 组 built={g['built']} sum_est={g['sum_est']}（期望 1 / {MIXER_EST:,}）")
        (s.ok if 0 < g["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
            f"① MIXER build_ms={g['build_ms']}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}）")
        # 退役页名门禁（5B-2 文档写明的契约）：`tracks` 别名已删 ⇒ UI ERR page（非零），
        # 随后回到 MIXER（页名表优先于旧别名）
        s.cmd("UI tracks")
        s.expect(r"UI ERR page\b", "① UI tracks（退役页名）⇒ UI ERR page")
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "① UI tracks 拒绝后 UI mixer 回 MIXER")

        # ---------- ② 电平：推子顶/中/底 × 四轨；回显 + 回读 + 扇出 + 选中轨 ----------
        # 鼓轨（轨 3）的 P_LEVEL 是死参数：先记下 p[P_LEVEL] 投影，② 末证明推子没动它；
        # 鼓轨电平真值一律读全局（PARAM GLOBAL 25 = G_DRLVL）。
        drum_p0 = eng_trk_level(s, MIXER_DRUM)
        g_before = param_global(s, G_DRLVL)
        s.ser.note(f"② 鼓轨入口：p[P_LEVEL]={drum_p0}（死参数）、G_DRLVL={g_before}")
        for k in range(4):
            ref = mixer_truth(s)            # 本轨三次 TAP 前：其余三轨的真值（扇出判据）
            for label, y, want in (("顶", MIXER_TRACK_TOP, 127),
                                   ("底", MIXER_TRACK_BOTTOM, 0),
                                   ("中点", MIXER_TRACK_MID, (63, 64))):
                got = mixer_fader_tap(s, k, y, want, f"② 轨 {k} 推子{label}")
                ok = got == want if isinstance(want, int) else want[0] <= got <= want[1]
                (s.ok if ok else s.fail)(
                    f"② 轨 {k} 推子{label} ⇒ LEVEL={got}（期望 {want}）")
                if k == MIXER_DRUM:
                    # 独立回读全局：证明这次推子写的是 song.g[G_DRLVL]（P_LEVEL 没人读）
                    gl = param_global(s, G_DRLVL)
                    (s.ok if ok and gl == got else s.fail)(
                        f"② 轨 3 推子{label} ⇒ PARAM GLOBAL {G_DRLVL}={gl}"
                        f" == UI MIXER LEVEL={got}（鼓轨电平是全局，不是 P_LEVEL）")
                # 规格 §4：TAP 推子同时选中该轨（非选中条上按也必须切过来）
                s.cmd("STATE SNAP")
                s.expect_int(r"selected_track=(\d+)", k, f"② 轨 {k} 推子{label} 选中该轨")
                mixer_others_same(s, k, ref, f"② 轨 {k} 推子{label}")
        (s.ok if eng_trk_level(s, MIXER_DRUM) == drum_p0 else s.fail)(
            f"② 鼓轨推子不改 ENG SNAP trk 3 level（p[P_LEVEL] 仍在 {drum_p0}）")
        truth = mixer_truth(s)
        for k in range(4):
            lv = mixer_read_level(s, k)
            src = f"PARAM GLOBAL {G_DRLVL}" if k == MIXER_DRUM else "ENG SNAP trk level"
            (s.ok if truth[k]["level"] == lv else s.fail)(
                f"② 轨 {k} UI MIXER LEVEL={lv} == {src}={truth[k]['level']}")

        # ---------- ③ 映射：边距钳位 / 推子区外不改值 ----------
        got = mixer_fader_tap(s, 1, MIXER_FADER_Y + 8, 127, "③ 可见轨道上方边距 → 127")
        (s.ok if got == 127 else s.fail)(f"③ 上方边距钳位 LEVEL={got}（期望 127）")
        got = mixer_fader_tap(s, 1, MIXER_FADER_Y + MIXER_FADER_H - 8, 0, "③ 可见轨道下方边距 → 0")
        (s.ok if got == 0 else s.fail)(f"③ 下方边距钳位 LEVEL={got}（期望 0）")
        before = mixer_read_level(s, 1)
        outside = (("通道条间缝（页内、条外）", (MIXER_STRIP_GAP_X, MIXER_TRACK_MID)),
                   ("读数行", (mixer_fader_xy(1, 0)[0], MIXER_LEVEL_ROW_Y)),
                   ("推子带与按钮行之间", (mixer_fader_xy(1, 0)[0], MIXER_FADER_BTN_GAP_Y)),
                   ("按钮间空隙", (MIXER_STRIP_X0 + MIXER_STRIP_PITCH + MIXER_BTN_W + 8,
                               MIXER_BTN_Y)))
        for label, (x, y) in outside:
            s.cmd(f"TAP {x} {y}")
            s.expect(rf"TAP miss {x},{y} page=1", f"③ {label} TAP miss")
        (s.ok if mixer_read_level(s, 1) == before else s.fail)(
            f"③ 推子区外 4 次 TAP 后轨 1 电平仍 {before}（不改值）")

        # ---------- ④ MUTE / SOLO：TAP 翻转 + `ENG SNAP trk` 回读 + 回翻 ----------
        s.cmd("STATE SNAP")
        sel_before = s.snap_int(r"selected_track=(\d+)")
        for k in range(4):
            ref = mixer_truth(s)            # 本轨四次翻转前：其余三轨的真值（扇出判据）
            for what, b in (("mute", 0), ("solo", 1)):
                v = ref[k][what]
                got = mixer_flip(s, k, what, b, 1 - v)
                (s.ok if got == 1 - v else s.fail)(
                    f"④ 轨 {k} TAP {what.upper()}：ENG SNAP {what}={got}（期望 {1 - v}）")
                mixer_others_same(s, k, ref, f"④ 轨 {k} TAP {what.upper()}")
                got = mixer_flip(s, k, what, b, v)
                (s.ok if got == v else s.fail)(
                    f"④ 轨 {k} 回翻 {what.upper()}：ENG SNAP {what}={got}（期望 {v}）")
                mixer_others_same(s, k, ref, f"④ 轨 {k} 回翻 {what.upper()}")
        s.cmd("STATE SNAP")
        sel_after = s.snap_int(r"selected_track=(\d+)")
        (s.ok if sel_after == sel_before else s.fail)(
            f"④ MUTE/SOLO 不选轨：selected_track {sel_before} → {sel_after}")

        # ---------- ④b GLO/SEL 层键（迁自退役的 TRACKS 场景，P4-F Task 7 / ADR-006） ----------
        s.ser.note("④b GLO/SEL 层键：Alt+1..4 mute / Alt+5..8 solo / Ctrl+1..4 选轨（停止态）")
        s.cmd("STATE SNAP")
        last0 = s.snap_int(r"last_note=(\d+)")
        mix0 = trk_mix(s)
        key_with_layer(s, (), (KEY_1, 0x05), 0x00, "④b 无层键：1 / 5")
        nav_same(s, "④b 无层键时 1 / 5 不改混音", mix0, trk_mix(s))
        s.cmd("STATE SNAP")
        s.expect_int(r"selected_track=(\d+)", sel_after, "④b 无层键时 1 / 5 不改选轨")
        key_with_layer(s, (KEY_GLO,), tuple(KEY_1 + k for k in range(4)), 0x08, "④b Alt+1..4")
        got = trk_mix(s)
        for k in range(4):
            want = (1 - mix0[k][0],) + mix0[k][1:]
            (s.ok if got[k] == want else s.fail)(
                f"④b Alt+{k + 1} ⇒ 轨 {k} mute {mix0[k][0]} → {got[k][0]}（armed/solo 不变）")
        mid = got
        key_with_layer(s, (KEY_GLO,), tuple(KEY_1 + 4 + k for k in range(4)), 0x08, "④b Alt+5..8")
        got = trk_mix(s)
        for k in range(4):
            want = mid[k][:2] + (1 - mid[k][2],)
            (s.ok if got[k] == want else s.fail)(
                f"④b Alt+{k + 5} ⇒ 轨 {k} solo {mid[k][2]} → {got[k][2]}（mute/armed 不变）")
        s.cmd("STATE SNAP")
        sel_l = s.snap_int(r"selected_track=(\d+)")
        mix_l = trk_mix(s)
        key_with_layer(s, (KEY_GLO, KEY_SEL), (KEY_1, 0x05), 0x0C, "④b Alt+Ctrl 同按")
        mix_both = trk_mix(s)
        (s.ok if mix_both[0][0] == 1 - mix_l[0][0] and mix_both[0][2] == 1 - mix_l[0][2]
         and all(mix_both[k][1:] == mix_l[k][1:] for k in (1, 2, 3))
         and all(mix_both[k][0] == mix_l[k][0] for k in (1, 2, 3)) else s.fail)(
            "④b Alt+Ctrl 同按：1 / 5 走 GLO（轨 0 mute 与 solo 翻转），不选轨")
        s.cmd("STATE SNAP")
        s.expect_int(r"selected_track=(\d+)", sel_l, "④b Alt+Ctrl 同按：选轨不变")
        mix_sel = trk_mix(s)     # Alt+Ctrl 已合法翻转轨 0 的 mute/solo ⇒ SEL 段起点真值
        for key, track in ((0x03, 2), (KEY_1, 0), (0x04, 3), (0x02, 1)):
            key_with_layer(s, (KEY_SEL,), (key,), 0x04, f"④b Ctrl+{key - KEY_1 + 1}")
            s.cmd("STATE SNAP")
            s.expect_int(r"selected_track=(\d+)", track,
                         f"④b Ctrl+{key - KEY_1 + 1} ⇒ selected_track")
            s.expect_int(r"focus_track=(\d+)", track,
                         f"④b Ctrl+{key - KEY_1 + 1} ⇒ focus_track")
        # SEL 只选轨：四轨混音必须逐字段不变（放在收口修复之前——否则回归会被修复抹平）
        nav_same(s, "④b SEL 层（Ctrl+1..4）不改混音", mix_sel, trk_mix(s))
        # 收口：mute/solo 回基线（同一 GLO 键路径）、选轨回 ④ 的值、last_note 回入口值
        cur = trk_mix(s)
        fix = []
        for k in range(4):
            if cur[k][0] != mix0[k][0]:
                fix.append(KEY_1 + k)
            if cur[k][2] != mix0[k][2]:
                fix.append(KEY_1 + 4 + k)
        if fix:
            key_with_layer(s, (KEY_GLO,), tuple(fix), 0x08, "④b 收口 GLO")
        nav_same(s, "④b 收口后四轨 mute/armed/solo 回基线", mix0, trk_mix(s))
        key_with_layer(s, (KEY_SEL,), (KEY_1 + sel_after,), 0x04, "④b 收口 SEL")
        s.cmd("STATE SNAP")
        s.expect_int(r"selected_track=(\d+)", sel_after, "④b 收口 selected_track")
        restore_note = last0 if last0 in KEY_FOR_NOTE else 60
        kc = KEY_FOR_NOTE[restore_note]
        s.cmd(f"KEY 0x{kc:02X} down")
        s.expect(rf"KEY 0x{kc:02X} down", f"④b 收口 last_note 回 {restore_note}")
        s.cmd(f"KEY 0x{kc:02X} up")
        s.expect(rf"KEY 0x{kc:02X} up", "④b 收口松键")
        s.cmd("STATE SNAP")
        s.expect_int(r"last_note=(\d+)", restore_note, "④b 收口 last_note")
        s.cmd("KEY PANIC")
        s.expect(r"KEY PANIC", "④b 收口 KEY PANIC")

        # ---------- ⑤ 标题行 TAP：只选轨、留在本页 ----------
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "⑤ UI mixer")
        mixer_select(s, 2)
        s.cmd("UI")
        s.expect(r"UI page=mixer \(1\)", "⑤ 标题 TAP 后仍在 MIXER")

        # ---------- ⑥ EDIT / ENTER：未选中轨 ⇒ 切 SOUND；已选中轨 ⇒ EDIT miss ----------
        mixer_select(s, 1)
        x, y = mixer_btn_xy(3, 2)
        s.cmd(f"TAP {x} {y}")
        s.expect(r"-> MIXER edit track=3", "⑥ TAP EDIT（未选中轨 3）")
        nav_wait_page(s, "sound", 6, "⑥ EDIT 异步切 SOUND")
        s.cmd("STATE SNAP")
        s.expect_int(r"selected_track=(\d+)", 3, "⑥ EDIT 后 selected_track=3")
        s.expect_int(r"focus_track=(\d+)", 3, "⑥ EDIT 后 focus_track=3")
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "⑥ 回 MIXER")
        x, y = mixer_btn_xy(3, 2)
        s.cmd(f"TAP {x} {y}")
        s.expect(rf"TAP miss {x},{y} page=1", "⑥ 已选中轨 3 的 EDIT ⇒ TAP miss")
        s.cmd("UI")
        s.expect(r"UI page=mixer \(1\)", "⑥ EDIT miss 后仍 MIXER")
        sound_keys(s, (SOUND_KEY_ENTER,), "⑥ ENTER")
        nav_wait_page(s, "sound", 6, "⑥ ENTER 进 SOUND")
        s.cmd("STATE SNAP")
        s.expect_int(r"selected_track=(\d+)", 3, "⑥ ENTER 后 selected_track=3")
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "⑥ ENTER 后回 MIXER")

        # ---------- ⑥c 物理触摸：LVGL 命中测试 → CLICKED → 页面回调（`UI CLICK`） ----------
        # `TAP` 直接调页面 hit-test（不经 LVGL 回调），证明不了控件接线；`UI CLICK` 用临时
        # pointer indev 把同一屏幕坐标的按下+松手喂给 LVGL，走物理触摸那条链。
        s.ser.note("⑥c UI CLICK：临时 pointer indev → LVGL 命中测试 → CLICKED → page_mixer_tap")
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "⑥c UI mixer")
        mixer_click(s, mixer_title_xy(2), "⑥c 点击标题 track=2")
        s.cmd("STATE SNAP")
        s.expect_int(r"selected_track=(\d+)", 2, "⑥c 点击标题 ⇒ selected_track=2")
        g0 = param_global(s, G_DRLVL)
        mixer_click(s, mixer_fader_xy(MIXER_DRUM, MIXER_TRACK_TOP), "⑥c 点击鼓轨推子顶")
        got = mixer_await_level(s, MIXER_DRUM, 127)
        (s.ok if got == 127 else s.fail)(f"⑥c 点击鼓轨推子顶 ⇒ G_DRLVL={got}（期望 127）")
        s.cmd("STATE SNAP")
        s.expect_int(r"selected_track=(\d+)", MIXER_DRUM, "⑥c 点击推子选中轨 3")
        gl = param_global(s, G_DRLVL)
        (s.ok if gl == 127 else s.fail)(
            f"⑥c 点击后的 PARAM GLOBAL {G_DRLVL}={gl}（{g0} → 127：写的是 song.g[25]）")
        mute0 = mixer_truth(s)[1]["mute"]
        mixer_click(s, mixer_btn_xy(1, 0), "⑥c 点击 MUTE track=1")
        got = mixer_await_flag(s, 1, "mute", 1 - mute0)
        (s.ok if got == 1 - mute0 else s.fail)(
            f"⑥c 点击 MUTE ⇒ ENG SNAP mute={got}（期望 {1 - mute0}）")
        mixer_click(s, mixer_btn_xy(1, 0), "⑥c 再点 MUTE track=1")
        got = mixer_await_flag(s, 1, "mute", mute0)
        (s.ok if got == mute0 else s.fail)(f"⑥c 再点 MUTE ⇒ mute 回 {mute0}")
        # 按钮间缝：LVGL 命中页背景（没有可点击对象、没有回调）⇒ 状态不变
        gap_x = MIXER_STRIP_X0 + MIXER_BTN_W + 8
        before = mixer_truth(s)
        s.cmd(f"UI CLICK {gap_x} {MIXER_BTN_Y}")
        s.expect(rf"UI CLICK x={gap_x} y={MIXER_BTN_Y}\b", "⑥c 点击按钮缝（无对象）")
        after = mixer_truth(s)
        (s.ok if all(after[k] == before[k] for k in range(4)) else s.fail)(
            "⑥c 按钮缝点击不改四轨 level/mute/armed/solo")
        mixer_click(s, mixer_btn_xy(1, 2), "⑥c 点击 EDIT track=1")
        nav_wait_page(s, "sound", 6, "⑥c 点击 EDIT 异步切 SOUND")
        s.cmd("STATE SNAP")
        s.expect_int(r"selected_track=(\d+)", 1, "⑥c EDIT 后 selected_track=1")
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "⑥c 回 MIXER")

        # ---------- ⑦ 键盘 ←/→ 环绕、↑/↓ ±1 与 0/127 钳位 ----------
        mixer_select(s, 0)
        sound_keys(s, (SOUND_KEY_LEFT,), "⑦ ←（0 → 3 环绕）")
        s.cmd("STATE SNAP")
        s.expect_int(r"selected_track=(\d+)", 3, "⑦ ← 环绕 selected_track=3")
        sound_keys(s, (SOUND_KEY_RIGHT,), "⑦ →（3 → 0 环绕）")
        s.cmd("STATE SNAP")
        s.expect_int(r"selected_track=(\d+)", 0, "⑦ → 环绕 selected_track=0")
        mixer_select(s, 0)
        mixer_write_level(s, 0, 50)
        sound_keys(s, (SOUND_KEY_UP,), "⑦ ↑")
        got = mixer_await_level(s, 0, 51)
        (s.ok if got == 51 else s.fail)(f"⑦ ↑ ⇒ LEVEL={got}（期望 51）")
        sound_keys(s, (SOUND_KEY_DOWN,), "⑦ ↓")
        got = mixer_await_level(s, 0, 50)
        (s.ok if got == 50 else s.fail)(f"⑦ ↓ ⇒ LEVEL={got}（期望 50）")
        mixer_fader_tap(s, 0, MIXER_TRACK_TOP, 127, "⑦ 推子顶（127）")
        sound_keys(s, (SOUND_KEY_UP,), "⑦ ↑（已在 127）")
        got = mixer_await_level(s, 0, 127)
        (s.ok if got == 127 else s.fail)(f"⑦ 127 上钳位 ⇒ LEVEL={got}（期望 127）")
        mixer_fader_tap(s, 0, MIXER_TRACK_BOTTOM, 0, "⑦ 推子底（0）")
        sound_keys(s, (SOUND_KEY_DOWN,), "⑦ ↓（已在 0）")
        got = mixer_await_level(s, 0, 0)
        (s.ok if got == 0 else s.fail)(f"⑦ 0 下钳位 ⇒ LEVEL={got}（期望 0）")
        # 鼓轨 ↑/↓ 与推子同一真值：写全局 G_DRLVL（不是死参数 P_LEVEL）
        mixer_select(s, MIXER_DRUM)
        mixer_write_level(s, MIXER_DRUM, 64)
        sound_keys(s, (SOUND_KEY_UP,), "⑦ 鼓轨 ↑")
        got = mixer_await_level(s, MIXER_DRUM, 65)
        (s.ok if got == 65 else s.fail)(f"⑦ 鼓轨 ↑ ⇒ G_DRLVL={got}（期望 65）")
        sound_keys(s, (SOUND_KEY_DOWN,), "⑦ 鼓轨 ↓")
        got = mixer_await_level(s, MIXER_DRUM, 64)
        (s.ok if got == 64 else s.fail)(f"⑦ 鼓轨 ↓ ⇒ G_DRLVL 回 {got}（期望 64）")

        # ---------- ⑧ 池：SEQ → MIXER 过渡峰值；SEQ ↔ MIXER 往返（热身 2 组） ----------
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "⑧ UI live（SEQ 组全建）")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑧ UI seq（SEQ 组三页全建）")
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "⑧ SEQ → UI mixer")
        m = RE_MIXER_BUILD.search(s.last)
        if m is None:
            raise InjectError(f"SEQ → MIXER 的构建日志缺失：{s.last.strip()[-200:]!r}")
        inc, budget, free, ms = (int(v) for v in m.groups())
        (s.ok if free >= NAV_POOL_FLOOR else s.fail)(
            f"⑧ 有序对 SEQ（SEQ+LIVE 全建）→ MIXER：池剩余={free}B（≥{NAV_POOL_FLOOR:,}）")
        (s.ok if 0 < inc <= budget == MIXER_EST and 0 < ms <= NAV_BUILD_BUDGET_MS else s.fail)(
            f"⑧ MIXER 构建日志 池增量={inc}B 预算={budget}B 耗时={ms}ms"
            f"（期望 0 < 增量 ≤ {MIXER_EST:,}、≤{NAV_BUILD_BUDGET_MS}ms）")
        # 冷态首组 −496B 是框架文本缓存（Task 0 实测）：先热身 2 组（每组 5 轮）再取 5 轮首末差。
        for _ in range(2):
            for _ in range(5):
                s.cmd("UI seq")
                s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "⑧ 热身 2 组后：UI mixer")
        free0 = nav_pool_free(s)
        per_trip = []
        for trip in range(1, NAV_LEAK_TRIPS + 1):
            s.cmd("UI seq")
            s.cmd("UI mixer")
            per_trip.append(nav_pool_free(s))
        s.ser.note(f"⑧ pool_free：热身 2 组后起点 {free0} → 逐次 {per_trip}"
                   f"（{NAV_LEAK_TRIPS} 次 SEQ↔MIXER 往返）")
        (s.ok if abs(free0 - per_trip[-1]) <= NAV_LEAK_NOISE else s.fail)(
            f"⑧ {NAV_LEAK_TRIPS} 次 SEQ↔MIXER 往返后 pool_free 变化 {free0} → {per_trip[-1]}"
            f"（Δ={per_trip[-1] - free0:+d}B，允许 |Δ| ≤ {NAV_LEAK_NOISE}B）")
        steps = [free0] + per_trip
        worst = max(steps[i] - steps[i + 1] for i in range(len(steps) - 1))
        (s.ok if worst <= NAV_LEAK_NOISE else s.fail)(
            f"⑧ 单次往返的最大池下降 {worst}B ≤ {NAV_LEAK_NOISE}B（无逐次增长）")

        # ---------- ⑨ 截屏：default / muted / editing（像素抽检） ----------
        # 先归一：四轨电平回入口值、mute/solo 回入口值、选中轨 0（帧的可判定前提）
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "⑨ UI mixer")
        for k in range(4):
            if mixer_read_level(s, k) != base[k]["level"]:
                mixer_write_level(s, k, base[k]["level"])
        cur = mixer_truth(s)
        for k in range(4):
            for what, b in (("mute", 0), ("solo", 1)):
                if cur[k][what] != base[k][what]:
                    mixer_flip(s, k, what, b, base[k][what])
        mixer_select(s, 0)
        # 帧锚点假定电平在带中（轨道上段 = PANEL_HI、底段 = ACCENT）：写固定 64；
        # 收口（restore）核对四轨回入口值，故这里不复原
        if mixer_read_level(s, 0) != MIXER_PROBE_LEVEL:
            mixer_write_level(s, 0, MIXER_PROBE_LEVEL)
        time.sleep(0.1)  # ≥3 拍：脏检查刷新标题色/按钮底色/推子
        img = s.capture("default")
        k0x = MIXER_STRIP_X0
        k1x = MIXER_STRIP_X0 + MIXER_STRIP_PITCH
        s.probe(img, "⑨ 默认帧：组签选中（MIXER）", *C_TAB_MIXER, C_YELLOW)
        s.probe_region(img, "⑨ 默认帧：选中轨 0 标题（轨色蓝）",
                       (k0x + 4, 112, k0x + MIXER_STRIP_W - 4, 148), C_BLUE, 16, 100)
        s.probe_region(img, "⑨ 默认帧：未选中轨 1 标题（UI_TEXT）",
                       (k1x + 4, 112, k1x + MIXER_STRIP_W - 4, 148), C_TEXT, 16, 100)
        s.probe_region(img, "⑨ 默认帧：电平读数行（UI_TEXT）",
                       (k0x + 90, 152, k0x + MIXER_STRIP_W - 90, 176), C_TEXT, 16, 20)
        s.probe(img, "⑨ 默认帧：推子轨道上段（UI_PANEL_HI）", *mixer_fader_xy(0, MIXER_TRACK_TOP + 10),
                C_PANEL_HI, 10)
        s.probe(img, "⑨ 默认帧：推子已选高度（UI_ACCENT）",
                *mixer_fader_xy(0, MIXER_TRACK_BOTTOM - 6), C_YELLOW, 16)
        mute0_box = (k0x, MIXER_BTN_Y - 22, k0x + MIXER_BTN_W, MIXER_BTN_Y + 22)
        s.probe_region(img, "⑨ 默认帧：MUTE 按钮底（UI_PANEL_HI）", mute0_box, C_PANEL_HI, 10, 500)
        muted_box = (k1x, MIXER_BTN_Y - 22, k1x + MIXER_BTN_W, MIXER_BTN_Y + 22)
        muted_default = count_region(img, muted_box, C_ERROR, 16)
        (s.ok if muted_default == 0 else s.fail)(
            f"⑨ 默认帧：轨 1 MUTE 按钮无 UI_ERROR 像素（实测 {muted_default}）")

        # muted：轨 1 静音（MUTE = UI_ERROR 底 + MUTED 深色文案）+ 轨 2 独奏（SOLO = UI_ACCENT
        # 底）——同一帧覆盖两种按钮样式；两项都回入口值。
        mute_flipped = mixer_truth(s)[1]["mute"] == 0
        if mute_flipped:
            mixer_flip(s, 1, "mute", 0, 1)
        solo_flipped = mixer_truth(s)[2]["solo"] == 0
        if solo_flipped:
            mixer_flip(s, 2, "solo", 1, 1)
        time.sleep(0.1)
        img = s.capture("muted")
        n = count_region(img, muted_box, C_ERROR, 16)
        (s.ok if n >= 500 else s.fail)(f"⑨ 静音帧：轨 1 MUTE 按钮 UI_ERROR 像素 {n}（≥500）")
        s.probe_region(img, "⑨ 静音帧：MUTED 文案（深色 UI_BG）", muted_box, C_BG, 16, 60)
        sx, sy = mixer_btn_xy(2, 1)      # 轨 2 的 SOLO 按钮（不是 MUTE）
        solo_box = (sx - MIXER_BTN_W // 2, sy - 22, sx + MIXER_BTN_W // 2, sy + 22)
        ns = count_region(img, solo_box, C_YELLOW, 16)
        (s.ok if ns >= 500 else s.fail)(f"⑨ 静音帧：轨 2 SOLO 按钮 UI_ACCENT 像素 {ns}（≥500）")
        if solo_flipped:
            mixer_flip(s, 2, "solo", 1, 0)
        if mute_flipped:
            mixer_flip(s, 1, "mute", 0, 0)

        # editing：选中轨 3 ⇒ 标题换轨色（橙）、EDIT 按钮文案 EDITING
        mixer_select(s, 3)
        time.sleep(0.1)
        img = s.capture("editing")
        k3x = MIXER_STRIP_X0 + 3 * MIXER_STRIP_PITCH
        s.probe_region(img, "⑨ 编辑帧：选中轨 3 标题（轨色橙）",
                       (k3x + 4, 112, k3x + MIXER_STRIP_W - 4, 148), C_ORANGE, 16, 100)
        bx, by = mixer_btn_xy(3, 2)
        s.probe_region(img, "⑨ 编辑帧：轨 3 EDIT 按钮 EDITING 文案",
                       (bx - 40, by - 18, bx + 40, by + 18), C_TEXT, 16, 20)
        s.probe_region(img, "⑨ 编辑帧：轨 0 标题不再是选中色（UI_TEXT）",
                       (k0x + 4, 112, k0x + MIXER_STRIP_W - 4, 148), C_TEXT, 16, 100)
        s.cmd("UI")
        s.expect(r"UI page=mixer \(1\)", "⑨ 编辑帧后仍在 MIXER")
    finally:
        restore()


# ---- nav 场景（导航回归）：四条导航行为的注入方法 ----
#
# 四条用例里有两条依赖「两条命令落在同一个 30ms UI tick 内」。单条 console 命令走
# `cmd()` 的慢路径往返 ~50ms（read_response 的 read(256) 在无数据时阻塞到 timeout），
# 逐条发送必然跨拍；因此这两条用例一律**一次性写入多行**（cmd_batch：行间无主机
# 延迟），再用 in_waiting 快速读取（~1ms）确认回显。
#
# 「同一拍」不能只靠时序猜：30ms 定时器的相位随机，且实测拍间隔偶有 ~200–270ms 的
# 迟滞（LVGL 任务被渲染/刷新拖住）。因此：
#
# - 用例③ 用**批内第三条 `UI`** 在设备侧自证前提：tab 与 PANIC 之间若被一拍插入，
#   页面在 PANIC 之前就已前进，批内 UI 立即读出新页——此时前提不成立，重新对齐
#   （工具侧重试，日志注记），不算固件失败；只有「批内 UI 仍是原页（PANIC 执行时
#   请求尚未被消费）+ 观察窗（NAV_SETTLE_S=1.0s，约 33 个 30ms 拍）后无回跳」才判定
#   PANIC 撤销成功。
# - 用例④ 同理：批内第四条 `UI` 仍是起点页 ⇒ press1..press3 之间没有拍执行过
#   （任何一拍都会立即把页面推进一页），3 次请求因此压在同一个邮箱里。
# - 前提不成立的重对齐最多 NAV_ATTEMPTS 次；耗尽即 FAIL（脚本不通过，不放宽断言）。



def count_region(img, box: tuple, rgb: tuple, tol: int) -> int:
    """区域内与 rgb 各通道差 ≤ tol 的像素数（RGB565 量化后口径，同 probe_region）。"""
    colors = img.crop(box).getcolors(maxcolors=1 << 20) or []
    return sum(c for c, px in colors
               if max(abs(px[0] - rgb[0]), abs(px[1] - rgb[1]), abs(px[2] - rgb[2])) <= tol)


# 行 2（track 2 / SAMPLE）的轨色 = UI_ACCENT（黄）⇒ 亮格的填充与播放头描边同色，
# 像素上无法区分「亮格」与「播放头」；该行的播放头判据只要求期望列**在**检测到的列里，
# 不要求唯一（bank1 窗口外的「无残留描边」判据同样排除该行）。
PLAYHEAD_AMBIGUOUS_ROWS = {2}

UI_TICK_S = 0.030
NAV_SETTLE_S = 1.0  # ≈33 个 30ms 拍；实测拍迟滞可达 ~270ms，观察窗留到 1s
                     # （>1s 停摆时用例③的「仍 MIXER」可能被误判为通过，故取 1s）
NAV_ATTEMPTS = 5
# 跨组切换 / 组内首次构建兄弟页的延迟预算（ADR-005 §3；UI MEM 的 GROUP build_ms）
NAV_BUILD_BUDGET_MS = 100
# TAB 扁平整轮顺序（5D-2 Task 6 起 13 页 / 8 组：PLAY 组与 TRANSPORT 页退役——APP_PAGE_PLAY=0
# 与 APP_PAGE_TRANSPORT=3 是空位 id、不注册；SOUND 取代 ANALOG+FM6，独立 FM6 页删除、
# APP_PAGE_FM6=7 是空位 id；五张族页 GLOBAL/FX/MOD/SCALE/VOICE 退役、id 4/5/15/16/17 不注册；
# 5B-3 追加 DEVICE=19 进 SYS 组；5D-1a 追加 SEQUENCER=20 作 SEQ 组首张子签（启动页/ESC 落点）；
# 5D-2 追加 LIVE=21 为 SEQ 组第二张子签；5D-1b 旧 STEP 页退役、APP_PAGE_STEP=2 是空位 id）
# ——group 顺序 + 组内顺序，与 ui_nav.h 的 UI_GROUP_LIST 同源。
NAV_ORDER = ((1, "mixer"), (6, "sound"), (18, "tools"), (8, "sample"), (12, "dsyn"),
             (13, "fm6p"), (20, "seq"), (21, "live"), (11, "song"), (9, "projects"),
             (10, "presets"), (14, "system"), (19, "device"))
# 组表（与 ui_nav.h 的 UI_GROUP_LIST 同源：组顺序 = 组签顺序，成员顺序 = 子签顺序）；平铺后
# 必须等于 NAV_ORDER（run_nav 入口校验）。有序对全矩阵（⑩）与八组签逐组像素（⑨）由它驱动。
NAV_GROUP_PAGES = {"MIXER": ("mixer",),
                   "EDIT": ("sound",),
                   "MIX": ("tools",), "SYNTH": ("sample", "dsyn", "fm6p"),
                   "SEQ": ("seq", "live"), "SONG": ("song",),
                   "FILE": ("projects", "presets"), "SYS": ("system", "device")}
# SEQUENCER 页 est（5D-1a Task 2；ui.c k_builtin_pages：四个自绘对象，实测 916–1,024B +10% 上取整到 512）
SEQ_PAGE_EST = 1536
# LIVE 页 est（5D-2 Task 4；ui.c k_builtin_pages：一个自绘对象，实测 delta 436B + 余量、512 对齐）
LIVE_PAGE_EST = 1024
# SEQ 组 Σ est（5D-2 Task 6 起两页：SEQUENCER + LIVE；TRANSPORT 9,216 随页退役）；
# 页面 est 改了这里必须同步
SEQ_SUM_EST = SEQ_PAGE_EST + LIVE_PAGE_EST
NAV_SUM_EST = 87552   # 13 页 est 之和；5E-4 Task 19：FM6P 7,168 → 10,240（84,480 + 3,072）
# 跨组过渡峰值的门限（ADR-005 §5：构建目标页时源组仍全部驻留，构建日志的「池剩余」即峰值点）
NAV_POOL_FLOOR = 4096
# 跨组往返的池泄漏回归（R34/ADR-008 §3）：每页 styles_init 只跑一次后，PLAY↔MIXER
# 往返不应改变 pool_free。阈值 = 「噪声」（TLSF 块拆分/文本缓存的个位数字节；实测 0）。
NAV_LEAK_TRIPS = 10
NAV_LEAK_NOISE = 128
# 非页面基础占用（`pool_used − Σdelta(已建页)`，只建 PLAY 的稳态）：P4-C Task 11 时点
# 11,624B，P4-F 重测 13,950–14,250B（当时九组组签、18 页注册表、ZOOM label），文档取 14,000
# 记账（ADR-005 §5.5「base 重测」）。旧 STEP 页退役前按它记最坏对 SEQ→PRESETS 纸面超 1,568B
# （DI-56）；退役后回到池内——真门禁仍是实测（构建日志池剩余 ≥4,096）。只用于 transcript 注记。
UI_BASE_BYTES = 14000


NAV_STATE_FIELDS = ("page", "focus_track", "focus_step", "layer_held", "selected_track",
                    "last_note", "bpm", "playing", "window_bank", "window_start", "window_len")


def nav_state_fields(s: Session) -> dict:
    """STATE SNAP 导航相关字段（AppState 首行逐字段）。

    11 个字段必须全部出现：缺字段（固件快照改名/丢字段）时不得以 None==None 静默
    通过比较——直接 InjectError（脚本非零退出），与断言失败同口径暴露。"""
    s.cmd("STATE SNAP")
    m = re.search(r"^STATE SNAP (.*)$", s.last, re.MULTILINE)
    if m is None:
        raise InjectError("STATE SNAP 回显缺失")
    kv = dict(re.findall(r"(\w+)=(\S+)", m.group(1)))
    missing = [k for k in NAV_STATE_FIELDS if k not in kv]
    if missing:
        raise InjectError(f"STATE SNAP 缺少字段: {', '.join(missing)}")
    return {k: kv[k] for k in NAV_STATE_FIELDS}


def nav_eng_snapshot(s: Session) -> list:
    """ENG SNAP 全量：首行（playing/bpm/sel/pos）+ 4 条 trk + 16 条 dstep。"""
    s.cmd("ENG SNAP")
    lines = [l for l in s.last.splitlines()
             if l.startswith(("ENG SNAP playing=", "ENG SNAP trk ", "ENG SNAP dstep "))]
    if len(lines) != 21:
        raise InjectError(f"ENG SNAP 回显不完整（{len(lines)}/21 行）")
    return lines


def nav_same(s: Session, label: str, before, after) -> None:
    """快照逐字段/逐行比对（导航用例的「不变」断言）。"""
    if before == after:
        s.ok(f"{label} 前后一致")
        return
    if isinstance(before, dict):
        diff = [f"{k}: {before[k]} -> {after.get(k)}" for k in before
                if before[k] != after.get(k)]
    else:
        diff = [f"{b} -> {a}" for b, a in zip(before, after) if b != a]
        if len(before) != len(after):
            diff.append(f"行数 {len(before)} -> {len(after)}")
    s.fail(f"{label} 发生变化: " + "; ".join(diff))


def nav_anchor(s: Session, start_page: int) -> dict:
    """单按 tab，快速轮询 UI 直到页翻转；返回 {"page", "lower", "detect"}。

    lower = 最后一次「读到旧页」的主机时刻（初始为 tab 写入时刻）：旧页响应先于
    翻转产生，故 lower ≤ 拍执行时刻，下一拍 ≥ lower + 30ms——批次只要在此之前
    结束，批内命令就同属一个 30ms 周期。detect = 首次读到新页的时刻。"""
    t_write = time.monotonic()
    s.cmd_fast("KEY 0x20 down")  # tab 只在按下沿请求「当前页 + 1」（ADR-006）
    lower = t_write
    polls = 0
    deadline = t_write + 2.0
    while time.monotonic() < deadline:
        page = s.page_fast()
        now = time.monotonic()
        polls += 1
        if page != start_page:
            return {"page": page, "lower": lower, "detect": now, "write": t_write,
                    "polls": polls}
        lower = now
    raise InjectError(f"tab 按下后 2s 内页面未从 {start_page} 前进（UI tick 停摆？）")


def nav_last_page(s: Session) -> int:
    """回显里最后一次 `UI page=...` 的页号（批内 UI 用）。"""
    found = re.findall(r"UI page=\w+ \((\d+)\)", s.last)
    if not found:
        raise InjectError(f"回显缺少 UI 页号：{s.last!r}")
    return int(found[-1])


def nav_pool_free(s: Session) -> int:
    """`UI MEM` 首行的 pool_free（LVGL 池剩余，字节）。"""
    mem = param_mem(s)
    return mem["head"]["free"]


def nav_wait_page(s: Session, name: str, pid: int, label: str, timeout: float = 2.0) -> None:
    """轮询 `STATE SNAP page=` 等到异步 tab 切页落地，再用 `UI` 回显复核。

    不能用 `UI` 轮询：同步切页会**作废**待执行的异步请求（R30），把要等的切页取消掉。
    STATE SNAP 只读状态层投影，不碰邮箱。拍迟滞实测可达 ~270ms，故超时取 2s。"""
    deadline = time.monotonic() + timeout
    while True:
        s.cmd("STATE SNAP")
        m = re.search(r"STATE SNAP page=(\d+)", s.last)
        if m and int(m.group(1)) == pid:
            s.cmd("UI")
            s.expect(rf"UI page={name} \({pid}\)", label)
            return
        if time.monotonic() > deadline:
            raise InjectError(f"{label}: 等待 {timeout:.1f}s 仍不在 {name} ({pid})："
                              f"{s.last.strip()!r}")
        time.sleep(0.05)


def nav_control_tap(s: Session) -> None:
    """在 Sequencer 页的鼓格上做两次 TAP（对照组：TAP 通道会改引擎，后面页签区的 miss 才有意义）。
    5D-1b 旧 STEP 页的合成轨格退役；鼓位点亮会把该 lane 的 lvl/rat 写成 NORM/x1（引擎语义），
    两次 TAP 后不保证逐字节回入口，故一律用整份工程快照包住往返（close 以 LIVEHASH 逐位证明还原）。"""
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    proj_snapshot_open(s, "nav.seqcell", 3, "基线鼓格")
    hash0 = live_hash(s)
    select_track(s, SEQ_DRUM)
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "基线：UI seq（鼓格对照组）")
    time.sleep(0.3)  # 等页面建好并取回鼓步（TAP 命中要列数与鼓轨标志）
    mask0 = seq_dstep_mask(s, 0)
    bit0 = mask0 & 1
    cell = seq_cell_xy(0, 0)
    s.cmd("TAP %d %d" % cell)
    s.expect(rf"-> SEQ drum step=1 lane=1 bit={1 - bit0} CMD_DRUM_STEP_WRITE "
             rf"mask=0x{mask0 ^ 1:04X}", "基线：鼓格 TAP（对照组）")
    (s.ok if seq_dstep_mask(s, 0) == (mask0 ^ 1) else s.fail)(
        f"基线：鼓步 0 on 位图 0x{mask0:04X} -> 0x{seq_dstep_mask(s, 0):04X}（只翻 lane 0）")
    s.cmd("TAP %d %d" % cell)
    s.expect(rf"-> SEQ drum step=1 lane=1 bit={bit0} CMD_DRUM_STEP_WRITE mask=0x{mask0:04X}",
             "基线：鼓格再 TAP（位图落回原值）")
    (s.ok if seq_dstep_mask(s, 0) == mask0 else s.fail)(
        f"基线：两次 TAP 后鼓步 0 位图 = 0x{mask0:04X}")
    hash1 = live_hash(s)
    (s.ok if hash1 == hash0 else s.ser.note)(
        f"基线鼓格 LIVEHASH {hash1:08X} == 入口 {hash0:08X}" if hash1 == hash0 else
        f"基线鼓格：两次 TAP 后 LIVEHASH {hash1:08X} != 入口 {hash0:08X}（lane 0 被点亮时 lvl/rat 写成 "
        f"NORM/x1——引擎语义，由下面的工程快照还原）")
    proj_snapshot_close(s, "nav.seqcell", 3, "基线鼓格")
    select_track(s, entry_sel)
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "基线：回 SEQ（对照组之后）")


def run_nav(s: Session) -> None:
    """nav 场景：导航行为（阶段 4 路由重构最易静默破坏）+ 组作用域生命周期。

    ① 组签缝与组签矩形内的 TAP 均 → `TAP miss`，STATE/ENG 快照逐字段不变；
    ② （已并入对照组）Sequencer 页鼓格 TAP 编辑 lane：回显 `-> SEQ drum …
       CMD_DRUM_STEP_WRITE`、`SEQ DSTEP` 原始位图只翻该位；旧 STEP 页鼓轨行的 TAP /
       状态行用例随页面在 5D-1b 退役（鼓格手势矩阵见 seq 场景）；
    ③ 同一 30ms 拍内 KEY tab + KEY PANIC：批内 UI 自证请求尚未被消费，PANIC 后
       1s（≈33 个 30ms 拍）仍停在原页（撤销待切页，无回跳）；
    ④ 同一 30ms 拍内 3 组 KEY tab 按下/释放：1s 后只前进一页（ADR-006「一拍
       一页」），再 1s 无第二次前进；`TAB` 顺序 = 组顺序扁平轮转
       MIXER→SOUND→…（全序列见 ⑦）；
    ⑤ 组作用域生命周期：MIX→SEQ 后 MIX 组 built=0（含原当前页 TOOLS），同组切换只改
       显隐（SEQUENCER 不重建），build_ms 0 < x ≤100ms（ADR-005 §3/§5）；
    ⑥ 手指导航（`UI TAB`/`UI SUB` 与物理组签/子签同一动作函数，R32）：点组进上次
       子页且记忆跨往返、跨组点组销毁源组并建目标首个子页、子签同组切换不重建；
       同一 30ms 拍内 `KEY tab` 排队时 `UI TAB` 胜出且待切页被丢弃（R30）；
       5B-1 起 EDIT（SOUND）/ MIX（TOOLS）是单页组：子行为空、`UI SUB` 一律越界；FILE 组
       两页、SONG 单页组、**SYNTH 组三页**（P4-D Task 8：`UI TAB synth` / `UI SUB 0..2`、
       离开组 built=0）、**SYS 组两页**（5B-3：SYSTEM + DEVICE，`UI SUB 0..1`）各走一遍；
    ⑦ `TAB` 全 13 页轮转（从 SEQUENCER 起：SEQ→LIVE→SONG→PROJECTS→PRESETS→SYSTEM→
       DEVICE→MIXER→SOUND→TOOLS→SAMPLE→DSYN→FM6P→SEQ），异步切页用 STATE SNAP 轮询等
       落地、回卷到 SEQ；
    ⑧ 跨组往返不泄漏（R34）：SEQ↔MIXER ×10 的 `UI MEM` pool_free 首末差 ≤ 噪声，
       且无逐次递增（每页 `styles_init` 只跑一次）；
    ⑨ 八组签逐组像素（P4-F Task 7 定稿）：`UI TAB <g>` 后该组签唯一选中（104px 的左右
       内缘）、其余未选中、子签数 = 成员数、只有本组已建；
    ⑩ 有序对全矩阵（ADR-005 §5）：源组全建 → 跨组首建目标页，构建日志 `池剩余 ≥ 4,096`
       （8×7 组对、逐目标页；含 EDIT→SEQ / MIX→SEQ / SEQ→MIX / MIX→FILE），
       收尾断言 `lvgl_stack_free ≥ 2,048`。
    """
    if [n for members in NAV_GROUP_PAGES.values() for n in members] != [n for _, n in NAV_ORDER]:
        raise InjectError("NAV_GROUP_PAGES 平铺与 NAV_ORDER 不一致（组表漂移）")
    ensure_stopped(s)
    ensure_window(s, 0, 16)
    # 对照组（TAP 通道会改引擎）：Sequencer 页鼓格 TAP 两次，工程快照包住；结束时回到 SEQ 页。
    nav_control_tap(s)
    time.sleep(0.1)  # ≥3 拍：切页首帧刷新稳定

    # ---------- ① 页签区 TAP：miss 且状态/引擎不变 ----------
    # 两个点都必须在 TAP 路线上 miss：组签缝（页签条内、所有组签/子签矩形外）与
    # 组签矩形内部（PLAY 组签中心）。后者钉住「页签矩形被接进 TAP 路由」的回归——
    # 两行页签的切换走 LVGL 回调/`UI`/`KEY tab`，TAP 只派发页面区控件（y≥72）。
    gap_xy = tab_gap_xy(0)
    tab_xy = group_tab_xy(0)  # MIXER 组签中心（首组）
    s.ser.note(f"用例①：TAP 组签缝 {gap_xy[0]},{gap_xy[1]} 与组签矩形内 "
               f"{tab_xy[0]},{tab_xy[1]}（均须 miss）")
    st1 = nav_state_fields(s)
    eng1 = nav_eng_snapshot(s)
    s.cmd("TAP %d %d" % gap_xy)
    s.expect(rf"TAP miss {gap_xy[0]},{gap_xy[1]} page=20", "① 组签缝 TAP miss")
    s.cmd("TAP %d %d" % tab_xy)
    s.expect(rf"TAP miss {tab_xy[0]},{tab_xy[1]} page=20", "① 组签矩形内 TAP miss")
    nav_same(s, "① STATE SNAP", st1, nav_state_fields(s))
    nav_same(s, "① ENG SNAP", eng1, nav_eng_snapshot(s))
    img_step = s.capture("nav-01-tabbar")
    s.probe(img_step, "① 组签缝底（页签条 UI_PANEL）", *gap_xy, C_PANEL, 10)
    s.probe(img_step, "① 子签选中（SEQ）", *C_TAB_SEQ_PAGE, C_YELLOW)
    s.probe(img_step, "① 组签选中（SEQ）", *C_TAB_SEQ, C_YELLOW)
    s.probe(img_step, "① 组签未选中（MIXER）", *C_TAB_MIXER, C_PANEL_HI, 10)
    # 104px 组签（8×104+7×8=888，右端 904）：选中签的左右内缘都是强调色（签宽确实 104，
    # 不是旧的 122）、签间 8px 缝与最后一张（SYS）右缘之外是页签条底色、MIX 组签未选中。
    g4 = UI_TAB_X0 + 4 * (UI_GROUP_W + UI_TAB_GAP)
    g7 = UI_TAB_X0 + 7 * (UI_GROUP_W + UI_TAB_GAP)
    s.probe(img_step, "① 组签选中（SEQ）左内缘", g4 + 20, UI_GROUP_Y + 4, C_YELLOW)
    s.probe(img_step, "① 组签选中（SEQ）右内缘（104px）", g4 + UI_GROUP_W - 8, UI_GROUP_Y + 4,
            C_YELLOW)
    s.probe(img_step, "① 组签缝（SEQ|SONG 8px）", g4 + UI_GROUP_W + 4, UI_GROUP_Y + 12, C_PANEL, 10)
    s.probe(img_step, "① 第 8 张组签（SYS）填充", *C_TAB_SYS, C_PANEL_HI, 10)
    s.probe(img_step, "① SYS 右内缘（右端 904）", g7 + UI_GROUP_W - 8, UI_GROUP_Y + 4,
            C_PANEL_HI, 10)
    s.probe(img_step, "① 组签行右端之外是页签条底色", g7 + UI_GROUP_W + 4, UI_GROUP_Y + 12,
            C_PANEL, 10)
    s.probe(img_step, "① MIX 组签（未选中）", *C_TAB_MIX, C_PANEL_HI, 10)

    # ---------- ③ 同一拍：KEY tab + KEY PANIC ----------
    premise = False
    for attempt in range(1, NAV_ATTEMPTS + 1):
        s.cmd_fast("UI mixer")
        s.expect(r"UI page=mixer \(1\)", f"③ 起点 MIXER（对齐 {attempt}/{NAV_ATTEMPTS}）")
        anchor = nav_anchor(s, 1)
        s.expect(r"UI page=sound \(6\)", f"③ 锚点单按 tab 前进一页（对齐 {attempt}）")
        span = s.cmd_batch(["KEY 0x20 down", "KEY PANIC", "UI"])
        t_end = time.monotonic()
        mid = nav_last_page(s)
        margin = (anchor["lower"] + UI_TICK_S - t_end) * 1000.0
        s.ser.note(f"③ 对齐 {attempt}: 批次 {span:.1f}ms，锚点下界→批次结束余量 "
                   f"{margin:.1f}ms（tab 写入→翻转 "
                   f"{(anchor['detect'] - anchor['write']) * 1000:.1f}ms，下界→翻转 "
                   f"{(anchor['detect'] - anchor['lower']) * 1000:.1f}ms，轮询 "
                   f"{anchor['polls']} 次），批内 UI 页={mid}")
        if mid != 6:
            s.ser.note("③ 前提不成立：批内 UI 已前进 → 有拍插在 tab 与 PANIC 之间；重新对齐")
            print(f"  [NOTE] ③ 对齐 {attempt}: 拍插在 tab/PANIC 之间（批内页={mid}），重新对齐")
            continue
        premise = True
        break
    if premise:
        s.ok("③ 前提成立：PANIC 执行时 tab 请求尚未被拍消费（批内 UI 仍 SOUND）")
        time.sleep(NAV_SETTLE_S)
        s.cmd_fast("UI")
        s.expect(r"UI page=sound \(6\)", "③ 6 拍后仍 SOUND（撤销待切页、无回跳）")
        time.sleep(NAV_SETTLE_S)
        s.cmd_fast("UI")
        s.expect(r"UI page=sound \(6\)", "③ 再 6 拍后仍 SOUND")
        img = s.capture("nav-04-panic-final")
        s.probe(img, "③ 页签选中（EDIT）", *C_TAB_EDIT, C_YELLOW)
        s.probe(img, "③ MIX 页签未选中", *C_TAB_MIX, C_PANEL_HI, 10)
    else:
        s.fail(f"③ {NAV_ATTEMPTS} 次对齐都未能把 tab/PANIC 压进同一拍（测试前提不成立）")

    # ---------- ④ 同一拍内 3 次 KEY tab：只前进一页 ----------
    premise = False
    for attempt in range(1, NAV_ATTEMPTS + 1):
        s.cmd_fast("UI mixer")
        s.expect(r"UI page=mixer \(1\)", f"④ 起点 MIXER（对齐 {attempt}/{NAV_ATTEMPTS}）")
        anchor = nav_anchor(s, 1)
        s.expect(r"UI page=sound \(6\)", f"④ 锚点单按 tab 前进一页（对齐 {attempt}）")
        # down/up 配对：若输入层将来对「重复按下沿」去抖，连续 3 个 down 会被合并成
        # 1 次请求而假通过；3 组真实按下/释放仍须只前进一页。
        span = s.cmd_batch(["KEY 0x20 down", "KEY 0x20 up"] * 3 + ["UI"])
        t_end = time.monotonic()
        mid = nav_last_page(s)
        margin = (anchor["lower"] + UI_TICK_S - t_end) * 1000.0
        s.ser.note(f"④ 对齐 {attempt}: 批次 {span:.1f}ms，锚点下界→批次结束余量 {margin:.1f}ms"
                   f"（tab 写入→翻转 {(anchor['detect'] - anchor['write']) * 1000:.1f}ms，"
                   f"下界→翻转 {(anchor['detect'] - anchor['lower']) * 1000:.1f}ms，"
                   f"轮询 {anchor['polls']} 次），批内 UI 页={mid}")
        if mid != 6:
            s.ser.note("④ 前提不成立：批内 UI 已前进 → 3 次按下之间夹了拍；重新对齐")
            print(f"  [NOTE] ④ 对齐 {attempt}: 按下之间夹了拍（批内页={mid}），重新对齐")
            continue
        premise = True
        break
    if premise:
        s.ok(f"④ 前提成立：批内 UI 仍 SOUND，3 次按下之间无拍执行"
             f"（时序下界余量 {margin:.1f}ms，仅作参考）")
        time.sleep(NAV_SETTLE_S)
        s.cmd_fast("UI")
        s.expect(r"UI page=tools \(18\)", "④ 3 次 tab 只前进一页（SOUND→TOOLS，MIX 组唯一页）")
        time.sleep(NAV_SETTLE_S)
        s.cmd_fast("UI")
        s.expect(r"UI page=tools \(18\)", "④ 再 6 拍无第二次前进")
        img = s.capture("nav-05-tab3-final")
        s.probe(img, "④ 组签选中（MIX，单页组）", *C_TAB_MIX, C_YELLOW)
        s.probe(img, "④ 子签槽 0 为空（MIX 单页组的子行留空）", *C_TAB_SUB_EMPTY, C_PANEL, 10)
        s.probe(img, "④ 组签未选中（EDIT）", *C_TAB_EDIT, C_PANEL_HI, 10)
    else:
        s.fail(f"④ {NAV_ATTEMPTS} 次对齐都未能把 3 次 tab 压进同一拍（测试前提不成立）")

    # ---------- ⑤ 组作用域生命周期：离开组即销毁（ADR-005 §3/§5，DI-19） ----------
    # 先落到 MIX 组的 TOOLS（5B-1 起 MIX 的唯一页）。MIX→SEQ 后 MIX built 必须回 0（含原
    # 当前页），SEQ 首次进入只建 SEQUENCER；再从 SEQ 切 LIVE（同组）只改显隐、SEQ 不重建。
    s.cmd("UI tools")
    s.expect(r"UI page=tools \(18\)", "⑤ 起点 MIX 组 TOOLS")
    mem_a = param_mem(s)
    ga = mem_a["groups"]
    (s.ok if ga["MIX"]["built"] == 1 and ga["SEQ"]["built"] == 0 else s.fail)(
        f"⑤ 进入前 MIX built={ga['MIX']['built']} / SEQ built={ga['SEQ']['built']}"
        f"（期望 1 / 0）")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑤ 跨组 MIX→SEQ")
    mem_b = param_mem(s)
    gb = mem_b["groups"]
    (s.ok if gb["MIX"]["built"] == 0 and gb["MIX"]["sum_delta"] == 0 else s.fail)(
        f"⑤ 离开 MIX 后 built={gb['MIX']['built']} sum_delta={gb['MIX']['sum_delta']}"
        f"（期望 0 / 0，源组页面含原当前页全部销毁）")
    (s.ok if mem_b["pages"].get(18, ("?",))[0] == "unbuilt" else s.fail)(
        f"⑤ 原当前页 TOOLS state={mem_b['pages'].get(18, ('?',))[0]}（期望 unbuilt）")
    (s.ok if gb["SEQ"]["built"] == 1 else s.fail)(
        f"⑤ SEQ built={gb['SEQ']['built']}（期望 1 = 只建 SEQUENCER）")
    (s.ok if 0 < gb["SEQ"]["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"⑤ 跨组进入 SEQ build_ms={gb['SEQ']['build_ms']}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}）")
    img = s.capture("nav-06-groupscope")
    s.probe(img, "⑤ 组签选中（SEQ）", *C_TAB_SEQ, C_YELLOW)
    s.probe(img, "⑤ 组签未选中（MIX）", *C_TAB_MIX, C_PANEL_HI, 10)
    s.probe(img, "⑤ 子签选中（SEQ）", *C_TAB_SEQ_PAGE, C_YELLOW)
    s.probe(img, "⑤ 子签未选中（LIVE）", *C_TAB_LIVE, C_PANEL_HI, 10)

    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑤ 同组 SEQ→LIVE")
    mem_c = param_mem(s)
    gc = mem_c["groups"]
    (s.ok if gc["SEQ"]["built"] == 2 and mem_c["pages"].get(20, ("?",))[0] == "built" else s.fail)(
        f"⑤ 同组切换后 SEQ built={gc['SEQ']['built']} SEQ={mem_c['pages'].get(20, ('?',))[0]}"
        f"（期望 2 / built：同组切换只改显隐、不重建）")
    s.cmd("UI mixer")
    s.expect(r"UI page=mixer \(1\)", "⑤ 回 MIXER（SEQ 组销毁）")
    mem_d = param_mem(s)
    (s.ok if mem_d["groups"]["SEQ"]["built"] == 0 and mem_d["head"]["built"] == 1 else s.fail)(
        f"⑤ 离开 SEQ 后 SEQ built={mem_d['groups']['SEQ']['built']} 总 built="
        f"{mem_d['head']['built']}（期望 0 / 1 = 仅 MIXER）")

    # ---------- ⑥ 手指路径（R32）：组签/子签点击与 R30 同拍取消 ----------
    # TAP 对 y<72 一律 miss，页签只能经 LVGL 回调；`UI TAB`/`UI SUB` 与回调共用同一
    # 动作函数，故这三段覆盖：①点组进「上次子页」且记忆跨往返；②跨组点组销毁源组
    # 并建目标首个子页；③同拍 `KEY tab` 排队时 `UI TAB` 胜出且待切页被丢弃（R30）。
    s.cmd("UI mixer")
    s.expect(r"UI page=mixer \(1\)", "⑥ 起点 MIXER")
    # ⑥a EDIT 单页组（5B-1：族页退役后只剩 SOUND）：点组落 SOUND、只建这一页、Σ est =
    # SOUND 的 est；单页组的子行为空 ⇒ `UI SUB` 任意下标都是组内越界（不是用法错误），
    # 注入不改页。停在 SOUND 作为 ⑥b 的源组。
    s.cmd("UI tab edit")
    s.expect(r"UI TAB EDIT page=sound \(6\)", "⑥ UI TAB edit（→ SOUND，EDIT 唯一页）")
    mem_e = param_mem(s)
    (s.ok if mem_e["groups"]["EDIT"]["built"] == 1
     and mem_e["groups"]["EDIT"]["sum_est"] == PARAM_EDIT_SUM_EST
     and mem_e["pages"].get(6, ("?",))[0] == "built" else s.fail)(
        f"⑥ 点组只建 SOUND：EDIT built={mem_e['groups']['EDIT']['built']} "
        f"sum_est={mem_e['groups']['EDIT']['sum_est']} "
        f"SOUND={mem_e['pages'].get(6, ('?',))[0]}（期望 1 / {PARAM_EDIT_SUM_EST:,} / built）")
    (s.ok if 0 < mem_e["groups"]["EDIT"]["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"⑥ 点组点击 SOUND build_ms={mem_e['groups']['EDIT']['build_ms']}ms"
        f"（0 < x ≤{NAV_BUILD_BUDGET_MS}）")
    s.cmd("UI SUB 0")
    s.expect(r"UI ERR sub 0", "⑥ EDIT 单页组子行为空：UI SUB 0 → UI ERR sub")
    s.cmd("UI SUB 4")
    s.expect(r"UI ERR sub 4", "⑥ EDIT 单页组：UI SUB 4 越界")
    s.cmd("UI SUB 5")
    s.expect(r"用法: UI SUB <index=0\.\.4>",
             "⑥ UI SUB 5 超出下行槽位（0..4）→ 用法错误（不是组内越界的 UI ERR sub）")
    s.cmd("UI")
    s.expect(r"UI page=sound \(6\)", "⑥ 越界注入不改页（仍 SOUND）")
    # ⑥b 跨组点组：销毁源组 + 建目标组首个子页（MIXER 单页组，首个子页恒为 MIXER）
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 跨组 UI TAB mixer（目标首个子页）")
    mem_g = param_mem(s)
    (s.ok if mem_g["groups"]["EDIT"]["built"] == 0
     and mem_g["pages"].get(6, ("?",))[0] == "unbuilt"
     and mem_g["groups"]["MIXER"]["built"] == 1
     and mem_g["groups"]["MIXER"]["sum_est"] == MIXER_EST else s.fail)(
        f"⑥ 跨组点击后 EDIT built={mem_g['groups']['EDIT']['built']} "
        f"SOUND={mem_g['pages'].get(6, ('?',))[0]} / "
        f"MIXER built={mem_g['groups']['MIXER']['built']} "
        f"sum_est={mem_g['groups']['MIXER']['sum_est']}"
        f"（期望 0 / unbuilt / 1 / {MIXER_EST:,}）")
    (s.ok if 0 < mem_g["groups"]["MIXER"]["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"⑥ 跨组点击 MIXER build_ms={mem_g['groups']['MIXER']['build_ms']}ms"
        f"（0 < x ≤{NAV_BUILD_BUDGET_MS}）")
    # ⑥c EDIT/MIX 单页组（5B-1）：回到 EDIT 仍落 SOUND；MIX 点组落 TOOLS、Σ est = TOOLS 的
    # est、`UI SUB` 越界、子行为空（像素：子签槽是页签条底色）；离开组两页各自销毁。
    s.cmd("UI tab edit")
    s.expect(r"UI TAB EDIT page=sound \(6\)", "⑥ 回 EDIT（仍落 SOUND）")
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 回 MIXER")
    s.cmd("UI TAB MIX")
    s.expect(r"UI TAB MIX page=tools \(18\)", "⑥ UI TAB MIX（→ TOOLS，MIX 唯一页）")
    mem_mix = param_mem(s)
    (s.ok if mem_mix["groups"]["MIX"]["built"] == 1
     and mem_mix["groups"]["MIX"]["sum_est"] == PARAM_MIX_SUM_EST else s.fail)(
        f"⑥ MIX built={mem_mix['groups']['MIX']['built']} "
        f"sum_est={mem_mix['groups']['MIX']['sum_est']}（期望 1 / {PARAM_MIX_SUM_EST:,}）")
    s.cmd("UI SUB 0")
    s.expect(r"UI ERR sub 0", "⑥ MIX 单页组子行为空：UI SUB 0 → UI ERR sub")
    s.cmd("UI SUB 1")
    s.expect(r"UI ERR sub 1", "⑥ MIX 单页组：UI SUB 1 越界")
    s.cmd("UI")
    s.expect(r"UI page=tools \(18\)", "⑥ 越界注入不改页（仍 TOOLS）")
    img_mix = s.capture("nav-06b-mix")
    s.probe(img_mix, "⑥ MIX 组签选中", *C_TAB_MIX, C_YELLOW)
    s.probe(img_mix, "⑥ MIX 子签槽 0 为空（单页组）", *C_TAB_SUB_EMPTY, C_PANEL, 10)
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 回 MIXER（MIX 的 TOOLS 销毁）")
    mem_mix = param_mem(s)
    (s.ok if mem_mix["groups"]["MIX"]["built"] == 0
     and mem_mix["pages"].get(18, ("?",))[0] == "unbuilt" else s.fail)(
        f"⑥ 离开 MIX 后 built={mem_mix['groups']['MIX']['built']} "
        f"18={mem_mix['pages'].get(18, ('?',))[0]}（期望 0 / unbuilt）")
    s.cmd("UI SUB 0")
    s.expect(r"UI ERR sub 0", "⑥ 单页组子行为空：UI SUB 0 → UI ERR sub")
    s.cmd("UI")
    s.expect(r"UI page=mixer \(1\)", "⑥ 单页组 SUB 注入不改页")
    # FILE 组（P4-B Task 12 注册两页）：点组进上次子页、组内子签切换、离开组销毁两页。
    # 先把「上次子页」归一成 PROJECTS（先直达再离开），⑥ 在重复运行/⑦ 之后也确定。
    s.cmd("UI projects")
    s.expect(r"UI page=projects \(9\)", "⑥ UI projects（FILE 组页面已注册）")
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 离开 FILE 组（源组销毁）")
    mem_file = param_mem(s)
    (s.ok if mem_file["groups"]["FILE"]["built"] == 0
     and mem_file["pages"].get(9, ("?",))[0] == "unbuilt"
     and mem_file["pages"].get(10, ("?",))[0] == "unbuilt" else s.fail)(
        f"⑥ 离开 FILE 后 built={mem_file['groups']['FILE']['built']} "
        f"PROJECTS={mem_file['pages'].get(9, ('?',))[0]} "
        f"PRESETS={mem_file['pages'].get(10, ('?',))[0]}（期望 0 / unbuilt / unbuilt）")
    s.cmd("UI TAB FILE")
    s.expect(r"UI TAB FILE page=projects \(9\)", "⑥ UI TAB FILE → 上次子页 PROJECTS")
    mem_file = param_mem(s)
    (s.ok if mem_file["groups"]["FILE"]["built"] == 1 else s.fail)(
        f"⑥ 点组只建目标页：FILE built={mem_file['groups']['FILE']['built']}（期望 1）")
    (s.ok if mem_file["groups"]["FILE"]["sum_est"] > 0 else s.fail)(
        f"⑥ FILE sum_est={mem_file['groups']['FILE']['sum_est']}（两页 est 之和 > 0）")
    s.cmd("UI SUB 1")
    s.expect(r"UI SUB 1 page=presets \(10\)", "⑥ UI SUB 1 切 PRESETS（同组不重建 PROJECTS）")
    mem_file = param_mem(s)
    (s.ok if mem_file["groups"]["FILE"]["built"] == 2
     and mem_file["pages"].get(9, ("?",))[0] == "built" else s.fail)(
        f"⑥ FILE built={mem_file['groups']['FILE']['built']} "
        f"PROJECTS={mem_file['pages'].get(9, ('?',))[0]}（期望 2 / built）")
    s.cmd("UI SUB 2")
    s.expect(r"UI ERR sub 2", "⑥ FILE 组只有 2 张子签：UI SUB 2 越界")
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 回 MIXER（FILE 两页销毁）")
    # SONG 独立组（P4-C Task 11）：单页组——点组进 SONG、离开后 built=0、子行为空。
    s.cmd("UI TAB song")
    s.expect(r"UI TAB SONG page=song \(11\)", "⑥ UI TAB song（SONG 独立组）")
    mem_song = param_mem(s)
    (s.ok if mem_song["groups"]["SONG"]["built"] == 1
     and mem_song["groups"]["SONG"]["sum_est"] == 1024
     and mem_song["pages"].get(11, ("?",))[0] == "built" else s.fail)(
        f"⑥ SONG built={mem_song['groups']['SONG']['built']} "
        f"sum_est={mem_song['groups']['SONG']['sum_est']} "
        f"page={mem_song['pages'].get(11, ('?',))[0]}（期望 1 / 1024 / built）")
    (s.ok if 0 < mem_song["groups"]["SONG"]["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"⑥ SONG build_ms={mem_song['groups']['SONG']['build_ms']}ms"
        f"（0 < x ≤{NAV_BUILD_BUDGET_MS}）")
    s.cmd("UI SUB 0")
    s.expect(r"UI ERR sub 0", "⑥ SONG 单页组：UI SUB 0 → UI ERR sub")
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 回 MIXER（SONG 页销毁）")
    mem_song = param_mem(s)
    (s.ok if mem_song["groups"]["SONG"]["built"] == 0
     and mem_song["pages"].get(11, ("?",))[0] == "unbuilt" else s.fail)(
        f"⑥ 离开 SONG 后 built={mem_song['groups']['SONG']['built']} "
        f"page={mem_song['pages'].get(11, ('?',))[0]}（期望 0 / unbuilt）")
    # SYNTH 组三页（P4-D Task 8：SAMPLE 从 EDIT 移入，DSYN/FM6P 同组）：点组进上次
    # 子页、子签 0..2 依次到 SAMPLE/DSYN/FM6P、`UI SUB 3` 越界、离开组 built=0。
    # 「上次子页」先归一成 SAMPLE（先直达再离开；同 FILE 块）——上一轮可能停在 FM6P。
    s.cmd("UI sample")
    s.expect(r"UI page=sample \(8\)", "⑥ 归一 SYNTH 上次子页 = SAMPLE")
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 离开 SYNTH（归一）")
    s.cmd("UI TAB synth")
    s.expect(r"UI TAB SYNTH page=sample \(8\)", "⑥ UI TAB synth（SYNTH 组首个/上次子页）")
    mem_synth = param_mem(s)
    (s.ok if mem_synth["groups"]["SYNTH"]["built"] == 1
     and mem_synth["groups"]["SYNTH"]["sum_est"] == 27136
     and mem_synth["pages"].get(8, ("?",))[0] == "built" else s.fail)(
        f"⑥ SYNTH built={mem_synth['groups']['SYNTH']['built']} "
        f"sum_est={mem_synth['groups']['SYNTH']['sum_est']} "
        f"SAMPLE={mem_synth['pages'].get(8, ('?',))[0]}（期望 1 / 27136 / built）")
    (s.ok if 0 < mem_synth["groups"]["SYNTH"]["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"⑥ SYNTH build_ms={mem_synth['groups']['SYNTH']['build_ms']}ms"
        f"（0 < x ≤{NAV_BUILD_BUDGET_MS}）")
    s.cmd("UI SUB 1")
    s.expect(r"UI SUB 1 page=dsyn \(12\)", "⑥ UI SUB 1 切 DSYN（同组不重建 SAMPLE）")
    mem_synth = param_mem(s)
    (s.ok if mem_synth["groups"]["SYNTH"]["built"] == 2
     and mem_synth["pages"].get(8, ("?",))[0] == "built" else s.fail)(
        f"⑥ SYNTH built={mem_synth['groups']['SYNTH']['built']} "
        f"SAMPLE={mem_synth['pages'].get(8, ('?',))[0]}（期望 2 / built）")
    s.cmd("UI SUB 2")
    s.expect(r"UI SUB 2 page=fm6p \(13\)", "⑥ UI SUB 2 切 FM6P")
    mem_synth = param_mem(s)
    (s.ok if mem_synth["groups"]["SYNTH"]["built"] == 3 else s.fail)(
        f"⑥ SYNTH 三页已建：built={mem_synth['groups']['SYNTH']['built']}（期望 3）")
    s.cmd("UI SUB 3")
    s.expect(r"UI ERR sub 3", "⑥ SYNTH 组只有 3 张子签：UI SUB 3 越界")
    s.cmd("UI")
    s.expect(r"UI page=fm6p \(13\)", "⑥ 越界注入不改页（仍 FM6P）")
    s.cmd("UI tab synth")
    s.expect(r"UI TAB SYNTH page=fm6p \(13\)", "⑥ 点组回到上次子页（FM6P，记忆跨往返）")
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 回 MIXER（SYNTH 三页销毁）")
    mem_synth = param_mem(s)
    (s.ok if mem_synth["groups"]["SYNTH"]["built"] == 0
     and all(mem_synth["pages"].get(p, ("?",))[0] == "unbuilt" for p in (8, 12, 13))
     else s.fail)(
        f"⑥ 离开 SYNTH 后 built={mem_synth['groups']['SYNTH']['built']} "
        + " ".join(f"{p}={mem_synth['pages'].get(p, ('?',))[0]}" for p in (8, 12, 13))
        + "（期望 0 / unbuilt ×3）")
    # SEQ 组两页（5D-2 Task 6：SEQ/LIVE，TRANSPORT 退役）：子签 0..1、`UI SUB 2` 越界、同组不重建、
    # 离开组两页销毁
    s.cmd("UI TAB seq")
    s.expect(r"UI TAB SEQ page=\w+ \((20|21)\)", "⑥ UI TAB seq（→ 上次子页）")
    s.cmd("UI SUB 0")
    s.expect(r"UI SUB 0 page=seq \(20\)", "⑥ UI SUB 0 切 SEQ")
    s.cmd("UI SUB 1")
    s.expect(r"UI SUB 1 page=live \(21\)", "⑥ UI SUB 1 切 LIVE")
    mem_seq = param_mem(s)
    (s.ok if mem_seq["groups"]["SEQ"]["built"] == 2
     and mem_seq["groups"]["SEQ"]["sum_est"] == SEQ_SUM_EST else s.fail)(
        f"⑥ SEQ built={mem_seq['groups']['SEQ']['built']} "
        f"sum_est={mem_seq['groups']['SEQ']['sum_est']}（期望 2 / {SEQ_SUM_EST:,}）")
    s.cmd("UI SUB 2")
    s.expect(r"UI ERR sub 2", "⑥ SEQ 组只有 2 张子签：UI SUB 2 越界")
    s.cmd("UI")
    s.expect(r"UI page=live \(21\)", "⑥ 越界注入不改页（仍 LIVE）")
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 回 MIXER（SEQ 组销毁）")
    mem_seq = param_mem(s)
    (s.ok if mem_seq["groups"]["SEQ"]["built"] == 0
     and all(mem_seq["pages"].get(p, ("?",))[0] == "unbuilt" for p in (20, 21)) else s.fail)(
        f"⑥ 离开 SEQ 后 built={mem_seq['groups']['SEQ']['built']} "
        + " ".join(f"{p}={mem_seq['pages'].get(p, ('?',))[0]}" for p in (20, 21))
        + "（期望 0 / unbuilt ×2）")
    # SYS 两页组（P4-E Task 6 单页；5B-3 起SYSTEM + DEVICE）：先把「上次子页」归一成 SYSTEM
    # （先直达再离开；同 FILE 块），再点组进 SYSTEM、子签 0..1 依次到 SYSTEM/DEVICE、`UI SUB 2`
    # 越界、同组切换不重建 SYSTEM、离开组两页销毁。像素：两张子签、无子签槽 2。
    s.cmd("UI system")
    s.expect(r"UI page=system \(14\)", "⑥ 归一 SYS 上次子页 = SYSTEM")
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 离开 SYS（归一）")
    s.cmd("UI TAB sys")
    s.expect(r"UI TAB SYS page=system \(14\)", "⑥ UI TAB sys（→ 上次子页 SYSTEM）")
    mem_sys = param_mem(s)
    (s.ok if mem_sys["groups"]["SYS"]["built"] == 1
     and mem_sys["groups"]["SYS"]["sum_est"] == 10240 + DEVICE_EST
     and mem_sys["pages"].get(14, ("?",))[0] == "built" else s.fail)(
        f"⑥ SYS built={mem_sys['groups']['SYS']['built']} "
        f"sum_est={mem_sys['groups']['SYS']['sum_est']} "
        f"SYSTEM={mem_sys['pages'].get(14, ('?',))[0]}（期望 1 / {10240 + DEVICE_EST} / built）")
    (s.ok if 0 < mem_sys["groups"]["SYS"]["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"⑥ SYS build_ms={mem_sys['groups']['SYS']['build_ms']}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}）")
    s.cmd("UI SUB 1")
    s.expect(r"UI SUB 1 page=device \(19\)", "⑥ UI SUB 1 切 DEVICE（同组不重建 SYSTEM）")
    mem_sys = param_mem(s)
    (s.ok if mem_sys["groups"]["SYS"]["built"] == 2
     and mem_sys["pages"].get(14, ("?",))[0] == "built" else s.fail)(
        f"⑥ SYS built={mem_sys['groups']['SYS']['built']} "
        f"SYSTEM={mem_sys['pages'].get(14, ('?',))[0]}（期望 2 / built）")
    s.cmd("UI SUB 0")
    s.expect(r"UI SUB 0 page=system \(14\)", "⑥ UI SUB 0 切回 SYSTEM")
    s.cmd("UI SUB 2")
    s.expect(r"UI ERR sub 2", "⑥ SYS 组只有 2 张子签：UI SUB 2 越界")
    s.cmd("UI")
    s.expect(r"UI page=system \(14\)", "⑥ 越界注入不改页（仍 SYSTEM）")
    img_sys = s.capture("nav-06c-sys")
    s.probe(img_sys, "⑥ SYS 组签选中", *C_TAB_SYS, C_YELLOW)
    s.probe(img_sys, "⑥ 子签选中（SYSTEM）", *C_TAB_SYSTEM, C_YELLOW)
    s.probe(img_sys, "⑥ 子签未选中（DEVICE）", *C_TAB_DEVICE, C_PANEL_HI, 10)
    s.probe(img_sys, "⑥ 子签槽 2 为空（SYS 两页）", *sub_tab_probe(2), C_PANEL, 10)
    s.cmd("UI tab mixer")
    s.expect(r"UI TAB MIXER page=mixer \(1\)", "⑥ 回 MIXER（SYS 两页销毁）")
    mem_sys = param_mem(s)
    (s.ok if mem_sys["groups"]["SYS"]["built"] == 0
     and all(mem_sys["pages"].get(p, ("?",))[0] == "unbuilt" for p in (14, 19)) else s.fail)(
        f"⑥ 离开 SYS 后 built={mem_sys['groups']['SYS']['built']} "
        + " ".join(f"{p}={mem_sys['pages'].get(p, ('?',))[0]}" for p in (14, 19))
        + "（期望 0 / unbuilt ×2）")
    s.cmd("UI TAB nope")
    s.expect(r"UI ERR group nope", "⑥ 未知组名 → UI ERR group")
    # ⑥d R30：同一 30ms 拍内 KEY tab 排队 + UI TAB 点击 ⇒ 点击胜出、待切页丢弃。
    # 锚点 MIXER 的单按 tab 目标 = SOUND（与 UI TAB play 的目标不同），故若未取消，
    # 下一拍会跳到 SOUND（1s 后读页可判别）。批内 UI 自证「点击执行时请求仍在邮箱」。
    premise = False
    for attempt in range(1, NAV_ATTEMPTS + 1):
        s.cmd_fast("UI mixer")
        s.expect(r"UI page=mixer \(1\)", f"⑥d 起点 MIXER（对齐 {attempt}/{NAV_ATTEMPTS}）")
        span = s.cmd_batch(["KEY 0x20 down", "KEY 0x20 up", "UI", "UI TAB song", "UI"])
        pages = re.findall(r"UI page=\w+ \((\d+)\)", s.last)
        if len(pages) < 2:
            raise InjectError(f"⑥d 批内缺少 UI 页回显：{s.last!r}")
        mid, after = int(pages[0]), int(pages[-1])
        s.ser.note(f"⑥d 对齐 {attempt}: 批次 {span:.1f}ms，批内 UI：点击前={mid} 点击后={after}")
        if mid != 1:
            s.ser.note("⑥d 前提不成立：批内 UI 已前进 → 拍插在 tab 与点击之间；重新对齐")
            print(f"  [NOTE] ⑥d 对齐 {attempt}: 拍插在 tab 与 UI TAB 之间（批内点击前={mid}），重新对齐")
            continue
        premise = True
        break
    if premise:
        (s.ok if after == 11 else s.fail)(
            f"⑥d 批内点击后页={after}（期望 11 = SONG；UI TAB 立即生效）")
        time.sleep(NAV_SETTLE_S)
        s.cmd_fast("UI")
        s.expect(r"UI page=song \(11\)", "⑥d 同拍点击胜出：1s 后仍 SONG（待切页已丢弃，R30）")
        time.sleep(NAV_SETTLE_S)
        s.cmd_fast("UI")
        s.expect(r"UI page=song \(11\)", "⑥d 再 6 拍仍 SONG（无 SOUND 回跳）")
    else:
        s.fail(f"⑥d {NAV_ATTEMPTS} 次对齐都未能把 tab 与 UI TAB 压进同一拍（测试前提不成立）")

    # ---------- ⑦ TAB 全 13 页轮转（5D-2 Task 6：13 页 / 8 组，SEQ 组 = SEQ/LIVE） ----------
    # 一拍一页从 SEQUENCER 走完 13 页并回卷到 SEQUENCER：每个目标页都由**当前页**计算
    # （sloop_ui_page_order_next），任何「注册了但不在组表」或「组表与子签顺序不一致」
    # 都会让某一步偏离。异步切页用 STATE SNAP 轮询等落地（UI 会取消待执行请求）。
    s.ser.note("⑦ TAB 扁平整轮：SEQ→LIVE→SONG→PROJECTS→PRESETS→SYSTEM→DEVICE→MIXER→SOUND→"
               "TOOLS→SAMPLE→DSYN→FM6P→SEQ")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑦ 起点 SEQ")
    for pid, name in NAV_ORDER[7:] + NAV_ORDER[:7]:
        s.cmd("KEY 0x20 down")
        s.cmd("KEY 0x20 up")
        nav_wait_page(s, name, pid, f"⑦ TAB → {name} ({pid})")
    img = s.capture("nav-07-tab-cycle")
    s.probe(img, "⑦ 回卷到 SEQ（组签选中）", *C_TAB_SEQ, C_YELLOW)
    s.probe(img, "⑦ 子签选中（SEQUENCER）", *C_TAB_SEQ_PAGE, C_YELLOW)
    mem = param_mem(s)
    (s.ok if mem["head"]["registered"] == len(NAV_ORDER)
     and mem["head"]["sum_est"] == NAV_SUM_EST and len(mem["pages"]) == len(NAV_ORDER) else s.fail)(
        f"⑦ UI MEM registered={mem['head']['registered']} sum_est={mem['head']['sum_est']} "
        f"页行={len(mem['pages'])}（期望 {len(NAV_ORDER)} / {NAV_SUM_EST:,} / {len(NAV_ORDER)}）")

    # ---------- ⑧ 跨组往返不泄漏（R34 / ADR-008 §3）：SEQ↔MIXER ×10 ----------
    # 组作用域生命周期会反复销毁/重建页面；`styles_init()` 若每次重跑 `lv_style_init`
    # 会丢掉静态样式已分配的 props 数组（实测修复前每往返 ~300B）。本用例在修复后要求
    # 首末 `pool_free` 差 ≤ 噪声、且逐次往返无单调下降。
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑧ 起点 SEQ")
    # 预热一次：SEQ/MIXER 的全部状态串首次显示会触发一次性文本/字形缓存（~100B 量级，
    # 不是逐次泄漏；R34 的回归是每往返 ~268B）。之后 10 个测量轮从同一稳态出发，
    # 判据仍是首末差 ≤128B 与单次下降 ≤128B。
    s.cmd("UI mixer")
    s.expect(r"UI page=mixer \(1\)", "⑧ 预热：UI mixer")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑧ 预热：UI seq")
    free0 = nav_pool_free(s)
    per_trip = []
    for trip in range(1, NAV_LEAK_TRIPS + 1):
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", f"⑧ 往返 {trip}/{NAV_LEAK_TRIPS}：UI mixer")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", f"⑧ 往返 {trip}/{NAV_LEAK_TRIPS}：UI seq")
        per_trip.append(nav_pool_free(s))
    free1 = per_trip[-1]
    drop = free0 - free1
    s.ser.note(f"⑧ pool_free：起点 {free0} → 逐次 {per_trip}（{NAV_LEAK_TRIPS} 次往返）")
    (s.ok if abs(drop) <= NAV_LEAK_NOISE else s.fail)(
        f"⑧ {NAV_LEAK_TRIPS} 次 SEQ↔MIXER 往返后 pool_free 变化 {free0} → {free1}"
        f"（Δ={-drop:+d}B，允许 |Δ| ≤ {NAV_LEAK_NOISE}B：styles_init 只跑一次）")
    # 「无逐次增长」：任一单次往返的池下降都不超过噪声（否则是逐次泄漏而非一次性漂移）
    steps = [free0] + per_trip
    worst = max(steps[i] - steps[i + 1] for i in range(len(steps) - 1))
    (s.ok if worst <= NAV_LEAK_NOISE else s.fail)(
        f"⑧ 单次往返的最大池下降 {worst}B ≤ {NAV_LEAK_NOISE}B（无逐次增长）")

    # ---------- ⑨ 八组签逐组像素（104px）+ 组作用域通用断言 ----------
    # 对每个组 `UI TAB <g>`：该组签是唯一选中（强调色，左/右内缘都是 ⇒ 签宽 104）、其余 7 张
    # 未选中、签间缝是页签条底色；下行子签数 = 组成员数（第 n 槽起是页签条底色）、选中
    # 子签 = 当前页在组内的下标；`UI MEM` 只有本组已建（built = 成员数）。
    s.ser.note("⑨ 八组逐组：UI TAB <g> → 组签选中色 / 其余未选中 / 子签数 / 只有本组已建")
    for gi, (gname, members) in enumerate(NAV_GROUP_PAGES.items()):
        s.cmd(f"UI TAB {gname.lower()}")
        m = re.search(rf"UI TAB {gname} page=(\w+) \((\d+)\)", s.last)
        if m is None:
            raise InjectError(f"⑨ UI TAB {gname} 回显异常：{s.last!r}")
        cur_name = m.group(1)
        (s.ok if cur_name in members else s.fail)(
            f"⑨ UI TAB {gname} → {cur_name}（{m.group(2)}）是本组成员")
        mem = param_mem(s)
        built_groups = [g for g in UI_GROUP_NAMES if mem["groups"][g]["built"] != 0]
        # 点组只建落地的那一页（其余成员按需懒建）：总 built = 1，且只有它在组内是 built
        (s.ok if built_groups == [gname] and mem["head"]["built"] == 1
         and mem["head"]["group"] == gname else s.fail)(
            f"⑨ {gname} 为当前组：已建组 {built_groups}、总 built={mem['head']['built']}"
            f"（期望仅 {gname} / 1 = 点组只建落地页）")
        member_ids = [pid for pid, name in NAV_ORDER if name in members]
        (s.ok if len(member_ids) == len(members)
         and all(mem["pages"].get(pid, ("?",))[0] == ("built" if name == cur_name else "unbuilt")
                 for pid, name in NAV_ORDER if name in members) else s.fail)(
            f"⑨ {gname} 的成员页状态：{cur_name} built、其余 unbuilt")
        time.sleep(0.15)  # ≥5 拍：页签条刷新稳定
        img = s.capture(f"nav-09-tab-{gname.lower()}")
        for j, other in enumerate(UI_GROUP_NAMES):
            s.probe(img, f"⑨ {gname}：组签 {other}{'（选中）' if j == gi else '（未选中）'}",
                    *group_tab_probe(j), C_YELLOW if j == gi else C_PANEL_HI, 10)
        gx = UI_TAB_X0 + gi * (UI_GROUP_W + UI_TAB_GAP)
        s.probe(img, f"⑨ {gname} 组签右内缘（签宽 104px）", gx + UI_GROUP_W - 8, UI_GROUP_Y + 4,
                C_YELLOW)
        s.probe(img, f"⑨ {gname} 组签右缘之外（签缝/行尾）", gx + UI_GROUP_W + 4, UI_GROUP_Y + 12,
                C_PANEL, 10)
        # 单页组的选中态在上行组签（下行无子签）；多页组的选中子签 = 落地页在组内的下标
        n_subs = len(members) if len(members) > 1 else 0
        sel_idx = members.index(cur_name) if n_subs and cur_name in members else -1
        for k in range(UI_GROUP_SLOTS):
            want = (C_YELLOW if k == sel_idx else C_PANEL_HI) if k < n_subs else C_PANEL
            s.probe(img, f"⑨ {gname}：子签槽 {k}"
                    + ("（选中）" if k == sel_idx else "（未选中）" if k < n_subs else "（空）"),
                    *sub_tab_probe(k), want, 10)

    # ---------- ⑩ 有序对全矩阵（ADR-005 §5）：源组全建 → 跨组首建目标页 ----------
    # 过渡峰值 = 目标页构建完成那一刻的池余量（源组页面尚未销毁）。构建日志的「池剩余」就是
    # 这个点。9 组 × 8 个目标组、逐目标页（源组每次重新全建）：任何一页低于 4,096 都 FAIL。
    s.ser.note("⑩ 有序对全矩阵：源组全建 → 跨组首建目标页，构建日志 池剩余 ≥ "
               f"{NAV_POOL_FLOOR:,}（{len(UI_GROUP_NAMES)}×{len(UI_GROUP_NAMES) - 1} 组对、逐目标页）")
    pair_min = {}
    for g_src, src_pages in NAV_GROUP_PAGES.items():
        for g_dst, dst_pages in NAV_GROUP_PAGES.items():
            if g_dst == g_src:
                continue
            frees = []
            for d in dst_pages:
                for p in src_pages:  # 上一次跨组已销毁源组：每个目标页之前重新全建
                    s.cmd(f"UI {p}")
                s.cmd(f"UI {d}")
                m = re.search(r"页面构建 page=(\w+)\((\d+)\) 池增量=(\d+)B 预算=(\d+)B 池剩余=(\d+)B",
                              s.last)
                if m is None or m.group(1).lower() != d:
                    s.fail(f"⑩ {g_src} 全建 → {d}：构建日志缺失或页不符（池剩余不可测）")
                    continue
                free = int(m.group(5))
                frees.append(free)
                (s.ok if free >= NAV_POOL_FLOOR else s.fail)(
                    f"⑩ {g_src} 全建 → {d}（{g_dst}）：池剩余={free}B"
                    f"（≥{NAV_POOL_FLOOR:,}）")
            pair_min[(g_src, g_dst)] = min(frees) if frees else -1
            worst = min((f, d) for f, d in zip(frees, dst_pages)) if frees else (-1, "?")
            (s.ok if worst[0] >= NAV_POOL_FLOOR else s.fail)(
                f"有序对 {g_src}→{g_dst}：{len(frees)}/{len(dst_pages)} 个目标页，最小池剩余 "
                f"{worst[0]}B（{worst[1]}）")
    good = sum(1 for v in pair_min.values() if v >= NAV_POOL_FLOOR)
    worst_pair = min(pair_min, key=pair_min.get) if pair_min else None
    s.ser.note(f"⑩ 组对 {good}/{len(pair_min)} 个全部目标页 ≥{NAV_POOL_FLOOR:,}；最紧 "
               f"{worst_pair[0]}→{worst_pair[1]}={pair_min[worst_pair]}B；涉及 EDIT/MIX 的组合 "
               + " ".join(f"{a}→{b}={pair_min[(a, b)]}B" for a, b in (
                   ("EDIT", "SEQ"), ("MIX", "SEQ"), ("SEQ", "MIX"), ("MIX", "FILE"))))
    # LVGL 任务栈余量（R10）：高水位覆盖到此为止的 30ms 拍、切页构建与渲染
    lv = param_mem(s)["head"]["lvgl_stack_free"]
    s.ser.note(f"UI MEM lvgl_stack_free={lv}B（nav 全场景收尾；门禁 ≥{LVGL_STACK_FLOOR}）")
    (s.ok if lv >= LVGL_STACK_FLOOR else s.fail)(
        f"LVGL 任务栈最小余量（nav 全场景）lvgl_stack_free={lv}B（≥{LVGL_STACK_FLOOR}）")

    # 复位：PLAY 页（脚本可重复运行）
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "复位 UI seq")


# ---- params 场景（参数页框架）：8 槽旋钮 + ± 细调 + 键盘 ↑/↓ ----
# 几何与 page_params.c / knob.c 的宏同源：cell 300×290，x = 16 + c·316，
# y = 72(页签条) + 52 + r·298；旋钮盒 160×160 在单元内 (70,26)；± 按钮在页眉
# 右侧 (1096,2)/(1184,2) 80×40（屏幕绝对 y = 72+2+20 = 94）。
PARAM_GRID_X0 = 16
PARAM_GRID_Y0 = 72 + 52
PARAM_CELL_PITCH = 316
PARAM_ROW_PITCH = 298
PARAM_OBJ_DX, PARAM_OBJ_DY, PARAM_OBJ_SIZE = 70, 26, 160
PARAM_BTN_MINUS = (1136, 94)
PARAM_BTN_PLUS = (1224, 94)

# 组 Σ est（ADR-008 §3 / ADR-005 §5.1；组表见 NAV_GROUP_PAGES）：EDIT = SOUND 8,704（5B-1
# 卡片仪表盘 + 页眉两行 + 常驻隐藏的 bank 行）；MIX = TOOLS 3,584（P4-F Task 6：8 个单对象
# label，实测 2,568–2,732）；SYNTH = SAMPLE 8,192 + DSYN 8,704 + FM6P 10,240 = **27,136**。
# 页面 est 改了这里必须同步（params 场景的组预算断言）。
PARAM_EDIT_SUM_EST = 8704
PARAM_MIX_SUM_EST = 3584
TOOLS_EST = 3584
PARAM_SYNTH_SUM_EST = 8192 + 8704 + 10240
# 5B-1 起两组都是单页：EDIT 只有 SOUND，MIX 只有 TOOLS（原 GLOBAL/FX/MOD/SCALE/VOICE 退役）
PARAM_EDIT_PAGES = ("sound",)
PARAM_MIX_PAGES = ("tools",)


def param_knob_xy(slot: int) -> tuple:
    """参数页槽位 slot（0..7，行优先）旋钮盒中心的屏幕绝对坐标。"""
    r, c = divmod(slot, 4)
    x = PARAM_GRID_X0 + c * PARAM_CELL_PITCH + PARAM_OBJ_DX + PARAM_OBJ_SIZE // 2
    y = PARAM_GRID_Y0 + r * PARAM_ROW_PITCH + PARAM_OBJ_DY + PARAM_OBJ_SIZE // 2
    return (x, y)


# bank 存取行（P4-B Task 13 原属 FM6 页；P4-F Task 5 起在 SOUND 页、仅 FM6 引擎时显示）：
# x/宽与 page_params.c 的 BANK_* 宏同名同值。5B-1 仪表盘页把它从页面区底部挪到页眉下方
# （页面区相对 y = 76 = page_layout.h 的 SOUND_BANK_ROW_Y），行高 44；屏幕绝对 y = 72 + 76；
# 行隐藏时这一带被卡片视口盖住（行缺席的判据见 bank_row_absent_probes）。
BANK_ROW_Y = 72 + 76
BANK_ROW_H = 44
BANK_LABEL_X, BANK_LABEL_W = 16, 88
BANK_DEC_X = 112
BANK_VAL_X, BANK_VAL_W = 184, 96
BANK_INC_X = 288
BANK_SLOT_W = 64
BANK_SAVE_X = 368
BANK_ERASE_X = 484
BANK_ACT_W = 100

# SOUND 页眉（P4-F Task 5；page_layout.h 的 SOUND_ROW_* 同名同值）：row 0 = ENGINE（鼓轨 =
# KIT）x=16 w=288、row 1 = PRESET x=320 w=384；页面区相对 y=4 h=32 ⇒ 屏幕 y=76..108；左右各
# 42px 是 ∓1 区、中段是名字区（点开引擎/预置/kit 选择器，归 sound 场景）。行对象不建时（鼓轨的
# PRESET 行）其矩形 TAP miss。
SOUND_ROW_Y = 72 + 4
SOUND_ROW_H = 32
SOUND_ROW_ZONE = 42
SOUND_ROWS = ((16, 288), (320, 384))
SOUND_EST = 8704            # 卡片仪表盘 + 页眉两行 + 常驻隐藏的 bank 行（= PARAM_EDIT_SUM_EST）


def sound_row_xy(row: int, delta: int) -> tuple:
    """SOUND 页眉行的 − / + 区中心（delta<0 = 减；row 0 = ENGINE/KIT、row 1 = PRESET）。"""
    x, w = SOUND_ROWS[row]
    return (x + SOUND_ROW_ZONE // 2 if delta < 0 else x + w - SOUND_ROW_ZONE // 2,
            SOUND_ROW_Y + SOUND_ROW_H // 2)


# SAMPLE 槽管理行（P4-D Task 8）：与 BANK 行同一底部带（页面区相对 y=552、44 高 ⇒
# 屏幕 y=624..668）；槽卡 x0=16、宽 200、间距 208，ERASE 在 x=856（宽 BANK_ACT_W）。
# `SAMPLE_ROW_CY` 是行中心（TAP 用）；`SAMPLE_ROW_Y` 只是顶边（区域探针用）。
SAMPLE_ROW_Y = 72 + 552
SAMPLE_SLOT_X0, SAMPLE_SLOT_W, SAMPLE_SLOT_PITCH = 16, 200, 208
SAMPLE_ERASE_X, SAMPLE_STATUS_X, SAMPLE_STATUS_W = 856, 972, 292
SAMPLE_ROW_H, SAMPLE_ROW_CY = 44, SAMPLE_ROW_Y + 22
SAMPLE_SLOT_BOX = (SAMPLE_SLOT_X0, SAMPLE_ROW_Y, SAMPLE_SLOT_X0 + SAMPLE_SLOT_W,
                   SAMPLE_ROW_Y + SAMPLE_ROW_H)
SAMPLE_STATUS_BOX = (SAMPLE_STATUS_X, SAMPLE_ROW_Y, SAMPLE_STATUS_X + SAMPLE_STATUS_W,
                     SAMPLE_ROW_Y + SAMPLE_ROW_H)


def sample_slot_xy(k: int) -> tuple:
    """槽管理行 U1..U4 卡中心（k=0..3）。"""
    return (SAMPLE_SLOT_X0 + k * SAMPLE_SLOT_PITCH + SAMPLE_SLOT_W // 2, SAMPLE_ROW_CY)


def sample_erase_xy() -> tuple:
    return (SAMPLE_ERASE_X + BANK_ACT_W // 2, SAMPLE_ROW_CY)

# DSYN / FM6P 页眉与底部几何：与 page_dsyn.c / page_fm6p.c 的 **同名宏**一一对应
# （页内坐标 + 页签条 72）。TAP 命中点与像素探针一律由这些宏派生，不写死数字；
# 页面布局改动时先改页面宏、再同步这里（与 seq_hdr_xy / param_knob_xy 同纪律）。
DSYN_HEAD_Y, DSYN_HEAD_H = 72 + 4, 32          # DSYN_HEAD_Y / DSYN_HEAD_H
DSYN_KIT_X0, DSYN_KIT_W, DSYN_KIT_PITCH = 150, 96, 96
DSYN_RESET_X, DSYN_RESET_W = 432, 84        # page_dsyn.c DSYN_RESET_X / DSYN_RESET_W
DSYN_STATUS_X, DSYN_STATUS_W = 524, 740
DSYN_ACTION_Y, DSYN_ACTION_H = 72 + 44, 104
DSYN_BTN_Y, DSYN_BTN_H = 72 + 44 + 30, 32
DSYN_STORE_X, DSYN_STORE_W = 16 + 12, 92
DSYN_USE_X, DSYN_USE_W = 16 + 112, 180
DSYN_EDITNAME_X, DSYN_EDITNAME_W = 16 + 300, 180
DSYN_FROM_X, DSYN_FROM_W = 16 + 488, 170
DSYN_COPY_X, DSYN_COPY_W = 16 + 666, 76
DSYN_PADS_X, DSYN_PADS_Y = 16, 72 + 576
DSYN_PADS_H, DSYN_PAD_W, DSYN_PAD_PITCH = 64, 74, 78
# 四张卡（页面区相对坐标；屏幕 y = +72）：title, x, y, w, h, cols, knobs（与 dsyn_layout.c 同源）。
DSYN_CARDS = (
    ("TONE", 16, 156, 616, 220, 6, 11),
    ("NOISE", 648, 156, 616, 220, 4, 7),
    ("FILTER", 16, 384, 616, 124, 5, 5),
    ("OUTPUT", 648, 384, 616, 124, 4, 4),
)
DSYN_CARD_PAD, DSYN_CARD_TITLE_H, DSYN_CELL_H, DSYN_RING_CY = 8, 28, 96, 52
DSYN_STATUS_BOX = (DSYN_STATUS_X, DSYN_HEAD_Y, DSYN_STATUS_X + DSYN_STATUS_W,
                   DSYN_HEAD_Y + DSYN_HEAD_H)
# 动作卡横幅（page_dsyn.c action_draw：a.y1+8..+26，左右各内缩 12）与 Store 按钮底。
DSYN_BANNER_BOX = (16 + 12, 72 + 44 + 8, 16 + 1248 - 12, 72 + 44 + 8 + 18)
DSYN_STORE_BOX = (DSYN_STORE_X, DSYN_BTN_Y, DSYN_STORE_X + DSYN_STORE_W,
                  DSYN_BTN_Y + DSYN_BTN_H)

def _chip_xy(x0: int, w: int, y: int, h: int, index: int = 0, pitch: int = 0) -> tuple:
    """页眉 chip 中心（屏幕绝对坐标）。"""
    return (x0 + index * pitch + w // 2, y + h // 2)


def _chip_probe(x0: int, y: int, index: int = 0, pitch: int = 0) -> tuple:
    """页眉 chip 左上内缘（x0+20, top+4）：避开 10px 圆角与字形，命中 chip 底色。"""
    return (x0 + index * pitch + 20, y + 4)


def dsyn_kit_chip_xy(k: int = 0) -> tuple:
    return _chip_xy(DSYN_KIT_X0, DSYN_KIT_W, DSYN_HEAD_Y, DSYN_HEAD_H, k, DSYN_KIT_PITCH)


def dsyn_kit_chip_probe(k: int = 0) -> tuple:
    return _chip_probe(DSYN_KIT_X0, DSYN_HEAD_Y, k, DSYN_KIT_PITCH)


def dsyn_knob_xy(flat: int) -> tuple:
    """27 个旋钮的屏幕中心（扁平序 = dsyn_layout.c 的表序）。"""
    first = 0
    for title, x, y, w, h, cols, n in DSYN_CARDS:
        if flat < first + n:
            slot = flat - first
            cell_w = (w - 2 * DSYN_CARD_PAD) // cols
            return (x + DSYN_CARD_PAD + (slot % cols) * cell_w + cell_w // 2,
                    72 + y + DSYN_CARD_TITLE_H + (slot // cols) * DSYN_CELL_H + DSYN_RING_CY)
        first += n
    raise InjectError(f"dsyn 旋钮扁平下标越界: {flat}")


def dsyn_card_title_xy(card: int) -> tuple:
    title, x, y, w, h, cols, n = DSYN_CARDS[card]
    return (x + 12, 72 + y + 6)


def dsyn_lane_xy(lane: int) -> tuple:
    return (DSYN_PADS_X + lane * DSYN_PAD_PITCH + DSYN_PAD_W // 2, DSYN_PADS_Y + DSYN_PADS_H // 2)


def dsyn_action_xy(name: str) -> tuple:
    boxes = {"store": (DSYN_STORE_X, DSYN_STORE_W), "use": (DSYN_USE_X, DSYN_USE_W),
             "name": (DSYN_EDITNAME_X, DSYN_EDITNAME_W), "from": (DSYN_FROM_X, DSYN_FROM_W),
             "copy": (DSYN_COPY_X, DSYN_COPY_W)}
    x, w = boxes[name]
    return (x + w // 2, DSYN_BTN_Y + DSYN_BTN_H // 2)


def dsyn_lane_probe(lane: int) -> tuple:
    """选中 lane 垫的左下内缘（避开 8px 圆角与字形）。"""
    return (DSYN_PADS_X + lane * DSYN_PAD_PITCH + 10, DSYN_PADS_Y + 4)


DSYN_STATUS_BOX = (DSYN_STATUS_X, DSYN_HEAD_Y, DSYN_STATUS_X + DSYN_STATUS_W,
                   DSYN_HEAD_Y + DSYN_HEAD_H)
# 动作卡横幅（page_dsyn.c action_draw：a.y1+8..+26，左右各内缩 12）与 Store 按钮底。
DSYN_BANNER_BOX = (16 + 12, 72 + 44 + 8, 16 + 1248 - 12, 72 + 44 + 8 + 18)
DSYN_STORE_BOX = (DSYN_STORE_X, DSYN_BTN_Y, DSYN_STORE_X + DSYN_STORE_W,
                  DSYN_BTN_Y + DSYN_BTN_H)


def dsyn_reset_xy() -> tuple:
    """页眉 `Reset`（DSYN_RESET_X/W/H 与 page_dsyn.c 同名宏）。"""
    return (DSYN_RESET_X + DSYN_RESET_W // 2, DSYN_HEAD_Y + DSYN_HEAD_H // 2)


def dsyn_focus_probe(flat: int) -> tuple:
    """卡片内焦点框的上边框（cell 左上圆角之外）：焦点 = accent，非焦点 = 卡底 panel。"""
    first = 0
    for title, x, y, w, h, cols, n in DSYN_CARDS:
        if flat < first + n:
            slot = flat - first
            cell_w = (w - 2 * DSYN_CARD_PAD) // cols
            return (x + DSYN_CARD_PAD + (slot % cols) * cell_w + 12,
                    72 + y + DSYN_CARD_TITLE_H + (slot // cols) * DSYN_CELL_H + 2)
        first += n
    raise InjectError(f"dsyn 旋钮扁平下标越界: {flat}")


# 27 个旋钮 → (label, card, field（25/26 = None）, lo, hi, kind)；与 dsyn_layout.c 表序同源。
# kind：field 普通 / flt = FLT_MODE 的低 2 位 / crush / sh = kit crush 的低·高 nibble。
DSYN_KNOBS = (
    ("WAVE", 0, 0, 0, 5, "field"),
    ("PITCH", 0, 3, 0, 127, "field"),
    ("FINE", 0, 4, 0, 15, "field"),
    ("BEND", 0, 5, 0, 96, "field"),
    ("B.TIME", 0, 6, 0, 127, "field"),
    ("HOLD", 0, 7, 0, 127, "field"),
    ("DECAY", 0, 8, 0, 127, "field"),
    ("LEVEL", 0, 9, 0, 127, "field"),
    ("2ND", 0, 10, 0, 31, "field"),
    ("2ND LVL", 0, 11, 0, 127, "field"),
    ("CLICK", 0, 12, 0, 127, "field"),
    ("NOISE", 1, 1, 0, 4, "field"),
    ("CLAP", 1, 2, 0, 1, "field"),
    ("LEVEL", 1, 13, 0, 127, "field"),
    ("HOLD", 1, 14, 0, 127, "field"),
    ("DECAY", 1, 15, 0, 127, "field"),
    ("HPF", 1, 20, 0, 127, "field"),
    ("CHIP", 1, 21, 0, 127, "field"),
    ("FILTER", 2, 16, 0, 3, "flt"),
    ("ON", 2, 16, 0, 1, "all"),
    ("CUTOFF", 2, 18, 0, 127, "field"),
    ("RES", 2, 17, 0, 31, "field"),
    ("ENV", 2, 19, -128, 127, "field"),
    ("DRIVE", 3, 22, 0, 127, "field"),
    ("LEVEL", 3, 23, 0, 255, "field"),
    ("CRUSH", 3, None, 0, 15, "crush"),
    ("S&H", 3, None, 0, 15, "sh"),
)


def dsyn_knob_drag(anchor: int, lo: int, hi: int, deg: int = 180) -> int:
    """与 knob_drag_value 同式（KNOB_DRAG_SPAN_DEG = 270，四舍五入远离零）+ 钳位。"""
    dv = (deg * (hi - lo) + 135) // 270
    return max(lo, min(hi, anchor + dv))


def region_count(img, box: tuple, rgb: tuple, tol: int = 24) -> int:
    """框内 ≈ rgb 的像素数（`Session.probe_region` 的「计数」半边，用于断言某色已消失）。"""
    n = 0
    for count, px in (img.crop(box).getcolors(1 << 20) or []):
        if max(abs(px[0] - rgb[0]), abs(px[1] - rgb[1]), abs(px[2] - rgb[2])) <= tol:
            n += count
    return n


# FM6 页（5E-4 Task 19）：与 firmware/components/sloop_ui/src/page_fm6p_layout.h 同名同值
# （页面区坐标 + 页签条 72）。TAP 命中点与像素探针一律由这些宏派生。
FM6P_LIVE_X, FM6P_LIVE_Y, FM6P_MODE_W, FM6P_CHIP_H = 232, 72 + 4, 72, 28
FM6P_STORE_X, FM6P_STORE_W = 312, 80
FM6P_STATUS_BOX = (16, 72 + 36, 16 + 1248, 72 + 36 + 18)
FM6P_LIB = (8, 58, 1264, 100)
FM6P_LIB_TRACK_X, FM6P_LIB_TRACK_W, FM6P_LIB_TRACK_PITCH = 72, 100, 104
FM6P_LIB_ROW1_Y, FM6P_LIB_ROW2_Y, FM6P_LIB_BTN_H = 6, 42, 30
FM6P_LIB_READ_X, FM6P_LIB_READ_W = 396, 140
FM6P_LIB_SEND_X, FM6P_LIB_SEND_W = 544, 140
FM6P_LIB_SLOT_X, FM6P_LIB_SLOT_W = 72, 250
FM6P_LIB_LOAD_X, FM6P_LIB_LOAD_W = 330, 150
FM6P_LIB_STORE_X, FM6P_LIB_STORE_W = 488, 140
FM6P_LIB_USE_X, FM6P_LIB_USE_W = 636, 150
FM6P_LIB_ERASE_X, FM6P_LIB_ERASE_W = 794, 90
FM6P_LIB_SWITCH_X, FM6P_LIB_SWITCH_Y, FM6P_LIB_SWITCH_W, FM6P_LIB_SWITCH_H = 790, 68, 280, 30
FM6P_VOICE = (8, 164, 1264, 120)
FM6P_NAME_X, FM6P_NAME_Y, FM6P_NAME_W, FM6P_NAME_H = 66, 4, 250, 32
FM6P_INIT_X, FM6P_INIT_W = 12, 80
FM6P_RANDOM_X, FM6P_RANDOM_W = 100, 116
FM6P_RANDOM_PLUS_X, FM6P_RANDOM_PLUS_W = 224, 116
FM6P_VOICE_BTN_Y, FM6P_VOICE_BTN_H = 52, 32
FM6P_ALG_X, FM6P_ALG_Y, FM6P_ALG_W, FM6P_ALG_H = 720, 6, 250, 32
FM6P_ALG_STEP_W = 32
FM6P_VOICE_KNOB_X, FM6P_VOICE_KNOB_W = 990, 86
FM6P_VOICE_KNOB_Y, FM6P_VOICE_KNOB_H = 36, 80
FM6P_OPS_X0, FM6P_OPS_Y0, FM6P_OP_W, FM6P_OP_H = 8, 290, 418, 132
FM6P_OP_PITCH_X, FM6P_OP_PITCH_Y = 427, 136
FM6P_CARD_PAD_X, FM6P_CELL_W, FM6P_CELL_H, FM6P_ROW_Y0 = 9, 50, 36, 22
FM6P_LFO_X, FM6P_LFO_Y, FM6P_LFO_CELL_W = 8, 564, 86
FM6P_PEG_X, FM6P_PEG_Y, FM6P_PEG_CELL_W = 636, 564, 77
FM6P_BLOCK_KNOB_DY = 50
FM6P_KNOBS = 144
FM6P_OP_KNOBS = 126
FM6P_SLOTS = 35
FM6P_MENU_X, FM6P_MENU_Y, FM6P_MENU_TITLE_H, FM6P_MENU_ROW_H = 300, 104, 30, 27
FM6P_MENU_COL_W, FM6P_MENU_COL_GAP = 320, 20
FM6P_ALG_MENU_X, FM6P_ALG_MENU_Y, FM6P_ALG_MENU_CELL_W, FM6P_ALG_MENU_CELL_H = 300, 140, 84, 100


def fm6p_xy(x: int, y: int) -> tuple:
    """页面区坐标 → 屏幕绝对坐标。"""
    return (x, y + 72)


def fm6p_live_xy() -> tuple:
    return (FM6P_LIVE_X + FM6P_MODE_W // 2, FM6P_LIVE_Y + FM6P_CHIP_H // 2)


def fm6p_store_mode_xy() -> tuple:
    return (FM6P_STORE_X + FM6P_STORE_W // 2, FM6P_LIVE_Y + FM6P_CHIP_H // 2)


def fm6p_track_xy(k: int) -> tuple:
    return fm6p_xy(FM6P_LIB[0] + FM6P_LIB_TRACK_X + k * FM6P_LIB_TRACK_PITCH + FM6P_LIB_TRACK_W // 2,
                   FM6P_LIB[1] + FM6P_LIB_ROW1_Y + FM6P_LIB_BTN_H // 2)


def fm6p_read_xy() -> tuple:
    return fm6p_xy(FM6P_LIB[0] + FM6P_LIB_READ_X + FM6P_LIB_READ_W // 2,
                   FM6P_LIB[1] + FM6P_LIB_ROW1_Y + FM6P_LIB_BTN_H // 2)


def fm6p_send_xy() -> tuple:
    return fm6p_xy(FM6P_LIB[0] + FM6P_LIB_SEND_X + FM6P_LIB_SEND_W // 2,
                   FM6P_LIB[1] + FM6P_LIB_ROW1_Y + FM6P_LIB_BTN_H // 2)


def fm6p_slot_xy() -> tuple:
    return fm6p_xy(FM6P_LIB[0] + FM6P_LIB_SLOT_X + FM6P_LIB_SLOT_W // 2,
                   FM6P_LIB[1] + FM6P_LIB_ROW2_Y + FM6P_LIB_BTN_H // 2)


def fm6p_load_xy() -> tuple:
    return fm6p_xy(FM6P_LIB[0] + FM6P_LIB_LOAD_X + FM6P_LIB_LOAD_W // 2,
                   FM6P_LIB[1] + FM6P_LIB_ROW2_Y + FM6P_LIB_BTN_H // 2)


def fm6p_store_btn_xy() -> tuple:
    return fm6p_xy(FM6P_LIB[0] + FM6P_LIB_STORE_X + FM6P_LIB_STORE_W // 2,
                   FM6P_LIB[1] + FM6P_LIB_ROW2_Y + FM6P_LIB_BTN_H // 2)


def fm6p_use_xy() -> tuple:
    return fm6p_xy(FM6P_LIB[0] + FM6P_LIB_USE_X + FM6P_LIB_USE_W // 2,
                   FM6P_LIB[1] + FM6P_LIB_ROW2_Y + FM6P_LIB_BTN_H // 2)


def fm6p_erase_xy() -> tuple:
    return fm6p_xy(FM6P_LIB[0] + FM6P_LIB_ERASE_X + FM6P_LIB_ERASE_W // 2,
                   FM6P_LIB[1] + FM6P_LIB_ROW2_Y + FM6P_LIB_BTN_H // 2)


def fm6p_switch_xy() -> tuple:
    return fm6p_xy(FM6P_LIB[0] + FM6P_LIB_SWITCH_X + FM6P_LIB_SWITCH_W // 2,
                   FM6P_LIB[1] + FM6P_LIB_SWITCH_Y + FM6P_LIB_SWITCH_H // 2)


def fm6p_name_xy() -> tuple:
    return fm6p_xy(FM6P_VOICE[0] + FM6P_NAME_X + FM6P_NAME_W // 2,
                   FM6P_VOICE[1] + FM6P_NAME_Y + FM6P_NAME_H // 2)


def fm6p_init_xy() -> tuple:
    return fm6p_xy(FM6P_VOICE[0] + FM6P_INIT_X + FM6P_INIT_W // 2,
                   FM6P_VOICE[1] + FM6P_VOICE_BTN_Y + FM6P_VOICE_BTN_H // 2)


def fm6p_random_xy() -> tuple:
    return fm6p_xy(FM6P_VOICE[0] + FM6P_RANDOM_X + FM6P_RANDOM_W // 2,
                   FM6P_VOICE[1] + FM6P_VOICE_BTN_Y + FM6P_VOICE_BTN_H // 2)


def fm6p_random_plus_xy() -> tuple:
    return fm6p_xy(FM6P_VOICE[0] + FM6P_RANDOM_PLUS_X + FM6P_RANDOM_PLUS_W // 2,
                   FM6P_VOICE[1] + FM6P_VOICE_BTN_Y + FM6P_VOICE_BTN_H // 2)


def fm6p_alg_prev_xy() -> tuple:
    return fm6p_xy(FM6P_VOICE[0] + FM6P_ALG_X + FM6P_ALG_STEP_W // 2,
                   FM6P_VOICE[1] + FM6P_ALG_Y + FM6P_ALG_H // 2)


def fm6p_alg_next_xy() -> tuple:
    return fm6p_xy(FM6P_VOICE[0] + FM6P_ALG_X + FM6P_ALG_W - FM6P_ALG_STEP_W // 2,
                   FM6P_VOICE[1] + FM6P_ALG_Y + FM6P_ALG_H // 2)


def fm6p_alg_pick_xy() -> tuple:
    return fm6p_xy(FM6P_VOICE[0] + FM6P_ALG_X + FM6P_ALG_W // 2,
                   FM6P_VOICE[1] + FM6P_ALG_Y + FM6P_ALG_H // 2)


def fm6p_menu_row_xy(i: int) -> tuple:
    col, row = divmod(i, 18)
    return (FM6P_MENU_X + 20 + col * (FM6P_MENU_COL_W + FM6P_MENU_COL_GAP) + FM6P_MENU_COL_W // 2,
            FM6P_MENU_Y + FM6P_MENU_TITLE_H + row * FM6P_MENU_ROW_H + FM6P_MENU_ROW_H // 2 + 72)


def fm6p_alg_cell_xy(i: int) -> tuple:
    col, row = i % 8, i // 8
    return fm6p_xy(FM6P_ALG_MENU_X + col * FM6P_ALG_MENU_CELL_W + FM6P_ALG_MENU_CELL_W // 2,
                   FM6P_ALG_MENU_Y + row * FM6P_ALG_MENU_CELL_H + FM6P_ALG_MENU_CELL_H // 2)


def fm6p_knob_rect(flat: int) -> tuple:
    if flat < FM6P_OP_KNOBS:
        op, s = divmod(flat, 21)
        x = FM6P_OPS_X0 + (op % 3) * FM6P_OP_PITCH_X + FM6P_CARD_PAD_X + (s % 8) * FM6P_CELL_W
        y = FM6P_OPS_Y0 + (op // 3) * FM6P_OP_PITCH_Y + FM6P_ROW_Y0 + (s // 8) * FM6P_CELL_H
        return (x, y, FM6P_CELL_W, FM6P_CELL_H)
    if flat < FM6P_OP_KNOBS + 3:
        i = flat - FM6P_OP_KNOBS
        return (FM6P_VOICE_KNOB_X + i * FM6P_VOICE_KNOB_W, FM6P_VOICE[1] + FM6P_VOICE_KNOB_Y,
                FM6P_VOICE_KNOB_W, FM6P_VOICE_KNOB_H)
    if flat < FM6P_OP_KNOBS + 3 + 7:
        i = flat - FM6P_OP_KNOBS - 3
        return (FM6P_LFO_X + i * FM6P_LFO_CELL_W, FM6P_LFO_Y + 22, FM6P_LFO_CELL_W, 52)
    i = flat - FM6P_OP_KNOBS - 3 - 7
    return (FM6P_PEG_X + i * FM6P_PEG_CELL_W, FM6P_PEG_Y + 22, FM6P_PEG_CELL_W, 52)


def fm6p_knob_xy(flat: int) -> tuple:
    x, y, w, h = fm6p_knob_rect(flat)
    if flat < FM6P_OP_KNOBS:
        cy = y + 22
    elif flat < FM6P_OP_KNOBS + 3:
        cy = y + 40
    else:
        cy = y + 28
    return (x + w // 2, cy + 72)


# 像素探针（FM6 页）：Live chip 选中 = 强调色；槽 chip = 面板底色；
# 选中的算子卡右边框 = 强调色。
FM6P_LIVE_PROBE = (FM6P_LIVE_X + FM6P_MODE_W // 2, FM6P_LIVE_Y + FM6P_CHIP_H // 2)
FM6P_SLOT_PROBE = (FM6P_LIB[0] + FM6P_LIB_SLOT_X + 12, FM6P_LIB[1] + FM6P_LIB_ROW2_Y + 8)
FM6P_OP1_BORDER_PROBE = (FM6P_OPS_X0 + FM6P_OP_W - 2, FM6P_OPS_Y0 + FM6P_OP_H // 2)
FM6P_OP3_BORDER_PROBE = (FM6P_OPS_X0 + 2 * FM6P_OP_PITCH_X + FM6P_OP_W - 2,
                         FM6P_OPS_Y0 + FM6P_OP_H // 2)

def bank_slot_btn_xy(delta: int) -> tuple:
    """bank 目标槽 `-` / `+` 按钮中心（delta<0 = 减）。"""
    x = BANK_DEC_X if delta < 0 else BANK_INC_X
    return (x + BANK_SLOT_W // 2, BANK_ROW_Y + BANK_ROW_H // 2)


def bank_act_xy(act: int) -> tuple:
    """bank SAVE（act=0）/ ERASE（act=2）按钮中心。"""
    x = BANK_SAVE_X if act == 0 else BANK_ERASE_X
    return (x + BANK_ACT_W // 2, BANK_ROW_Y + BANK_ROW_H // 2)


def bank_btn_probe(act: int) -> tuple:
    """bank 动作按钮的像素探针点（按钮内左侧 12px，避开居中文本的字形）。"""
    x = BANK_SAVE_X if act == 0 else BANK_ERASE_X
    return (x + 12, BANK_ROW_Y + BANK_ROW_H // 2)


def bank_row_absent_probes(s: Session, img, what: str) -> None:
    """仪表盘页「bank 行缺席」的像素判据（A10）。行隐藏时它原来那一带（页面区 y=76..120）被
    卡片视口盖住——该带的 TAP 落在卡片标题行上（翻折叠位），**不是** miss，所以行缺席不再用
    TAP/底色证明，而是断言 SAVE（绿）/ ERASE（橙）的按钮色在整带内为 0。"""
    band = (BANK_SAVE_X, BANK_ROW_Y, BANK_ERASE_X + BANK_ACT_W, BANK_ROW_Y + BANK_ROW_H)
    for name, rgb in (("SAVE", C_GREEN), ("ERASE", C_ORANGE)):
        n = count_region(img, band, rgb, 16)
        (s.ok if n == 0 else s.fail)(f"{what}：bank 带没有 {name} 按钮色（行缺席）：{n} px")


def param_value(s: Session, key: str = "value") -> int:
    """`PARAM <id>` / `PARAM GLOBAL <id>` 回显里的数值字段。缺字段直接 InjectError
    （固件回显改名时不得静默通过）。"""
    m = re.search(rf"\b{key}=(-?\d+)", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"PARAM 回显缺少 {key}=：{s.last!r}")
    return int(m.group(1))


def param_mem(s: Session) -> dict:
    """`UI MEM` → {page_id: (state, est, delta)} + 首行字段 + 分组行。

    首行字段另含 `lvgl_stack_free`（LVGL 任务栈的历史最小余量，字节；缺失记 -1 —— 固件回显
    改名时不得静默通过，见 LVGL_STACK_FLOOR 的断言）。

    分组行（ADR-005 §5）：`UI MEM GROUP <name> built=<n> sum_est=<B> sum_delta=<B>
    build_ms=<ms>`；sum_est = 组内已注册成员 est（静态预算），sum_delta = 组内已建
    成员的池增量（离开组后 built/sum_delta 回 0）。"""
    s.cmd("UI MEM")
    m = re.search(r"UI MEM pool_used=(\d+) pool_free=(\d+) pool_total=(\d+) registered=(\d+) "
                  r"built=(\d+) failed=(\d+) sum_est=(\d+) reserve=(-?\d+)", s.last)
    if m is None:
        raise InjectError("UI MEM 首行缺失")
    head = dict(zip(("used", "free", "total", "registered", "built", "failed", "sum_est", "reserve"),
                    map(int, m.groups())))
    gm = re.search(r"group=(\w+|-)", s.last)
    head["group"] = gm.group(1) if gm else "?"
    sm = re.search(r"lvgl_stack_free=(\d+)", s.last)
    head["lvgl_stack_free"] = int(sm.group(1)) if sm else -1
    pages = {}
    for line in s.last.splitlines():
        pm = re.search(r"UI MEM page id=(\d+) title=(\S+) state=(\w+) est=(\d+) delta=(-?\d+)", line)
        if pm:
            pages[int(pm.group(1))] = (pm.group(3), int(pm.group(4)), int(pm.group(5)))
    groups = {}
    for line in s.last.splitlines():
        gr = re.search(r"UI MEM GROUP (\w+) built=(\d+) sum_est=(\d+) sum_delta=(\d+) "
                       r"build_ms=(\d+)", line)
        if gr:
            groups[gr.group(1)] = {
                "built": int(gr.group(2)),
                "sum_est": int(gr.group(3)),
                "sum_delta": int(gr.group(4)),
                "build_ms": int(gr.group(5)),
            }
    if len(groups) != len(UI_GROUP_NAMES):
        raise InjectError(f"UI MEM 分组行不完整（{len(groups)}/{len(UI_GROUP_NAMES)}）：{s.last!r}")
    return {"head": head, "pages": pages, "groups": groups}


def param_expect_value(s: Session, read_cmd: str, want: int, label: str) -> None:
    s.cmd(read_cmd)
    got = param_value(s)
    (s.ok if got == want else s.fail)(f"{label}: {read_cmd} → {got}（期望 {want}）")


def knob_cmd(s: Session, slot: int, op: str, dx: int, dy: int, want: int = None) -> None:
    """`UI KNOB <slot> <press|drag> <dx> <dy>`：合成指针事件（物理触摸同一路径）。
    want=None 断言环带外被忽略（`ignored (ring band)`）；否则断言回显 value=want。"""
    s.cmd(f"UI KNOB {slot} {op} {dx} {dy}")
    if want is None:
        s.expect(r"ignored \(ring band\)", f"UI KNOB slot={slot} {op} ({dx},{dy}) 环带外")
        return
    s.expect(rf"UI KNOB page=\d+ slot={slot} {op} dx={dx} dy={dy} value={want}",
             f"UI KNOB slot={slot} {op} ({dx},{dy}) value={want}")


def knob_locked(s: Session, slot: int, op: str, dx: int, dy: int) -> None:
    """引擎页不适用（选中轨引擎与页声明不符）：旋钮事件被拒，令牌 `ignored (locked)`
    ——与环带外的 `ignored (ring band)` 区分（ADR-008 §8.2）。"""
    s.cmd(f"UI KNOB {slot} {op} {dx} {dy}")
    s.expect(rf"UI KNOB page=\d+ slot={slot} {op} dx={dx} dy={dy} ignored \(locked\)",
             f"UI KNOB slot={slot} {op} ({dx},{dy}) 引擎页锁定")


# 上游 core.h 的 per-track 参数 id（与 console 的 CONSOLE_P_SLEN=29 同源）：
# P_SLEN = 图案长度（引擎快照 trk.len）、P_SDIV = 时钟分频
# （trk.div，各轨播放头是否同步）。
P_SLEN_ID, P_SDIV_ID = 29, 30
PATTERN_LEN_DEF, PATTERN_DIV_DEF = 16, 2


def step_is_on(s: Session) -> bool:
    """当前 `ENG STEP` 回显的步是否「开」——与状态层 state_step_is_on 同口径
    （n>0 且 time==NOTE(0)）。TIE 步（n>0、time=1）也算空：CMD_TOGGLE_STEP 对它是
    「空 → 开」，脚本的基线判定不能只看 n（否则会把 TIE 步点成 NOTE、再被下一次
    TAP 关掉——设备实测踩到：store 场景载入的旧格式 fixture 在步 16 留了 TIE）。"""
    n = s.snap_int(r"\bn=(\d+)")
    t = s.snap_int(r"\btime=(\d+)")
    return n != 0 and t == 0


def eng_step(s: Session, track: int, step: int) -> dict:
    """`ENG STEP` 全字段（步的引擎真值；P4-C Task 9 的深度态断言入口）。"""
    s.cmd(f"ENG STEP {track} {step}")
    m = re.search(r"ENG STEP k=(\d+) i=(\d+) n=(\d+) note=(\d+),(\d+),(\d+),(\d+) vel=(\d+) "
                  r"time=(\d+) flags=(\d+) lvl=(\d+) rat=(\d+) micro=(-?\d+) fill=(\d+)", s.last)
    if m is None:
        raise InjectError(f"ENG STEP 回显缺少字段：{s.last.strip()!r}")
    keys = ("k", "i", "n", "note0", "note1", "note2", "note3", "vel", "time", "flags",
            "lvl", "rat", "micro", "fill")
    return {k: int(v) for k, v in zip(keys, m.groups())}


def live_hash(s: Session) -> int:
    """`STORE LIVEHASH` 的当前引擎捕获 hash（十六进制；工程往返门禁）。"""
    s.cmd("STORE LIVEHASH")
    m = re.search(r"LIVEHASH ([0-9A-F]{8})", s.last)
    if m is None:
        raise InjectError(f"STORE LIVEHASH 回显缺少哈希：{s.last.strip()!r}")
    return int(m.group(1), 16)


def seq_dstep_mask(s: Session, step: int) -> int:
    """`SEQ DSTEP <step>` 的原始 16 lane on 位图（bit k = lane k）。"""
    s.cmd(f"SEQ DSTEP {step}")
    m = re.search(r"SEQ DSTEP step=(\d+) on=([0-9A-Fa-f]{2}),([0-9A-Fa-f]{2})", s.last)
    if m is None:
        raise InjectError(f"SEQ DSTEP 回显缺少字段：{s.last.strip()!r}")
    return int(m.group(3), 16) << 8 | int(m.group(2), 16)


def seq_dstep(s: Session, step: int) -> dict:
    """`SEQ DSTEP <step>` 的完整原始字段：on 位图 + lvl/rat（各 4 字节，每字节 4 lane×2bit）。"""
    s.cmd(f"SEQ DSTEP {step}")
    m = re.search(r"SEQ DSTEP step=(\d+) on=([0-9A-F]{2}),([0-9A-F]{2}) "
                  r"lvl=([0-9A-F]{2}),([0-9A-F]{2}),([0-9A-F]{2}),([0-9A-F]{2}) "
                  r"rat=([0-9A-F]{2}),([0-9A-F]{2}),([0-9A-F]{2}),([0-9A-F]{2})", s.last)
    if m is None:
        raise InjectError(f"SEQ DSTEP 回显缺少字段：{s.last.strip()!r}")
    g = [int(x, 16) for x in m.groups()[1:]]
    return {"on": g[1] << 8 | g[0], "lvl": g[2:6], "rat": g[6:10]}


def dstep_bits(arr, lane: int) -> int:
    """鼓步打包字段（lvl/rat）的 lane 2-bit 值（`CMD_DRUM_STEP_WRITE` 载荷与 `sloop_core` 的
    16 lane × 2-bit 打包同式；页侧由 `page_seq.c` 的 `seq_lane_edit` 维护）。"""
    return (arr[lane // 4] >> (2 * (lane % 4))) & 3


def normalize_pattern(s: Session, label: str = "归一图案参数") -> None:
    """把三条合成轨的 LEN/DIV 归一到默认（16 / 2）。

    为什么需要：transport 的「播放头与引擎 step_pos 同列」与各场景的「步 0..15 在 LEN 内」
    都以这两个值为前提，而设备开机恢复的 autosave 可能带着别的工程/旧格式 fixture 的
    LEN=64/DIV=8（div 不同 ⇒ 各轨播放头不同步）——这是**场景假设**问题（原 DI-23），不是
    固件行为差异。脚本须幂等（AGENTS §5.4.1），故在依赖它们的场景开头显式归一。选中轨临时
    改动由调用方后续用例自行归一（transport/sequence 都会显式选轨或只读快照）。"""
    for k in range(3):
        select_track(s, k)
        for pid, want in ((P_SLEN_ID, PATTERN_LEN_DEF), (P_SDIV_ID, PATTERN_DIV_DEF)):
            s.cmd(f"PARAM {pid} {want}")
            s.expect(rf"PARAM track={k} id={pid} value={want} applied={want} ",
                     f"{label}：轨 {k} id={pid}={want}")


def select_track(s: Session, track: int) -> None:
    """MIXER 页点通道条 k 的标题行（x = 24 + k*312 + 148，y = 130）并断言选中轨。

    5B-2 起页名 `mixer`（`tracks` 别名已删）；标题行与旧 TRACKS 卡的 x 几何相同，
    回显沿用 `-> TRACKS select track=`。点后等一拍再读 `trk[]` 派生的状态（推子/标题色
    由页面缓存下一拍刷新）。"""
    s.cmd("UI mixer")
    s.expect(r"UI page=mixer \(1\)", "UI mixer（选轨）")
    x, y = mixer_title_xy(track)
    s.cmd(f"TAP {x} {y}")
    s.expect(rf"-> TRACKS select track={track} CMD_SELECT_TRACK", f"TAP 标题 track={track}")
    time.sleep(UI_TICK_S)
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", track, f"STATE SNAP selected_track={track}")


def param_tap_step(s: Session, xy: tuple, slot: int, param_id: int, delta: int, want: int,
                   label: str) -> None:
    s.cmd("TAP %d %d" % xy)
    s.expect(rf"-> PARAM slot={slot} id={param_id} delta=[+-]1 value={want}", label)


LVGL_STACK_FLOOR = 2048         # LVGL 任务栈最小余量门禁（字节；栈 10,240，ADR-008 §8.10）


# ---------------------------------------------------------------- TOOLS（P4-F Task 6）---
# TOOLS 页三张 chip（page_tools.c 的 TOOLS_CHIP_*：x = 24 + i*384、y=120、360×140）⇒ 屏幕中心
# （y + UI_TAB_BAR_H=72）。顺序 = sloop_tool_t：0 CLEAR SEQ / 1 INIT SOUND / 2 NEW。
TOOLS_CHIP = tuple((24 + i * 384 + 180, 72 + 120 + 70) for i in range(3))
TOOLS_NAMES = ("CLRSEQ", "INITSOUND", "NEWPRJ")
TOOLS_STATUS_BOX = (24, 92, 700, 130)   # 状态行 label (24,20) 28pt
# REC 配置行（5D-2 Task 5 从 TRANSPORT 归置到 TOOLS；page_tools.c 的 TOOLS_REC_*：一个自绘对象，
# 标题行 40 高 + 三格 x=24+i*192、y=316+40、180×56；格间 12px 缝是页面背景）。格顺序 = QNT / MODE / START。
TOOLS_REC = tuple((24 + i * 192 + 90, 72 + 316 + 40 + 28) for i in range(3))
TOOLS_REC_GAP = (24 + 180 + 6, 72 + 316 + 40 + 28)
TR_CFG_TOKEN = ("quant", "mode", "start")
# EDIT 层步工具键（input_map.h / ADR-006；5D-1b 起作用于 Sequencer 页）：Aa 0x31 按住 + k 0x39 / l 0x3A / 9 0x09
KEY_AA, KEY_K, KEY_L, KEY_9 = 0x31, 0x39, 0x3A, 0x09
# EDIT 层音名擦除键（input_map.h 的 ACT_ERASE 行）：键 → 音级。Aa 按住时 a–g 不是演奏键。
KEY_ERASE = {"c": (0x44, 0), "d": (0x34, 2), "e": (0x23, 4), "f": (0x35, 5), "g": (0x36, 7),
             "a": (0x32, 9), "b": (0x46, 11)}
INPUT_STACK_FLOOR = 2048         # 输入任务栈（8,192B）的最小余量门禁（R13）
P_SLEN = 29                      # 上游 P_SLEN：LEN 之外的聚焦步不可锁/不可设条件（R12）


def wait_playing(s: Session, want: int, label: str, timeout: float = 2.5) -> None:
    """轮询 `STATE SNAP playing=`（走带请求在音频块边界才被消费，不能假定命令返回即生效）。"""
    deadline = time.monotonic() + timeout
    got = -1
    while time.monotonic() < deadline:
        s.cmd("STATE SNAP")
        got = s.snap_int(r"playing=(\d)")
        if got == want:
            break
        time.sleep(0.03)
    (s.ok if got == want else s.fail)(f"{label}: STATE SNAP playing={got}（期望 {want}）")


def tools_tap(s: Session, idx: int):
    """点 TOOLS 页第 idx 张 chip。返回 (是否只进入预备态, 状态行文本)；回显缺失记 FAIL。"""
    s.cmd("TAP %d %d" % TOOLS_CHIP[idx])
    m = re.search(rf"-> TOOLS {TOOLS_NAMES[idx]} (armed|value={idx}) status=\"([^\"]*)\"", s.last)
    if m is None:
        lines = [ln for ln in s.last.splitlines() if "TOOLS" in ln]
        s.fail(f"TOOLS {TOOLS_NAMES[idx]} TAP 回显缺失：{lines}")
        return None, None
    armed = m.group(1) == "armed"
    s.ok(f"TAP {TOOLS_NAMES[idx]} → {'armed' if armed else 'executed'} status=\"{m.group(2)}\"")
    return armed, m.group(2)


def rec_cfg_read(s: Session) -> tuple:
    """`SEQ REC` 的三项配置 (quant_off, tempo_mode, count_mode)，各 0/1。"""
    s.cmd("SEQ REC")
    m = re.search(r"quant=(on|off) tempo=(free|tempo) count=(note|count)", s.last)
    if m is None:
        raise InjectError(f"SEQ REC 回显缺少配置三项：{s.last.strip()!r}")
    return (m.group(1) == "off", m.group(2) == "tempo", m.group(3) == "count")


def ensure_step_on(s: Session, track: int, col: int) -> dict:
    """保证轨 track 的绝对步 col 是**开**的 NOTE（n>0 且 time==NOTE(0)），返回 `ENG STEP` 全字段。
    与状态层 state_step_is_on 同口径：残留的 n>0 / time=REST·TIE 的步算空（PARAM 页此前
    的 SPAN/UNDO 用例会留下这种步）——CMD_TOGGLE_STEP 把它开成 NOTE（console
    `SEQ APPLY TOGGLE`，state_apply；与页面无关，任何页都可调用）。"""
    e = eng_step(s, track, col)
    if not (e["n"] > 0 and e["time"] == 0):
        toggle_step(s, track, col,
                    f"开步 ({track},{col})（残留 n={e['n']} time={e['time']} 算空）")
        e = eng_step(s, track, col)
    (s.ok if e["n"] > 0 and e["time"] == 0 else s.fail)(
        f"轨 {track} 绝对步 {col} 是开的 NOTE（n={e['n']} note={e['note0']},{e['note1']}）")
    return e


def ensure_step_on2(s: Session, track: int, col: int):
    """ensure_step_on 的变体：返回 (ENG STEP 全字段, 是否由本次切换新建)。"""
    before = eng_step(s, track, col)
    e = ensure_step_on(s, track, col)
    return e, not (before["n"] > 0 and before["time"] == 0)


def param_input_stack(s: Session) -> None:
    """`KEY STATS` 的输入任务栈余量断言（R13）。**该读数只在物理按键走过深路径后才会下降**：
    console 的 `KEY` 注入跑在 console 任务上，量不到 input 任务的栈。`phys` = input 任务自己
    从键盘轮询派发的事件数；phys == 0 表示本轮没有任何物理按键，读数只说明轮询循环很浅——
    此时显式跳过（记 note，不计 PASS），不得当作通过。"""
    s.cmd("KEY STATS")
    m = re.search(r"input_stack_free=(\d+) phys=(\d+)", s.last)
    if m is None:
        s.fail("KEY STATS 缺少 input_stack_free=/phys= 字段")
        return
    free, phys = int(m.group(1)), int(m.group(2))
    if phys == 0:
        s.ser.note(f"输入任务栈断言跳过：KEY STATS phys=0（本轮没有物理按键，input_stack_free="
                   f"{free}B 只是轮询循环的读数；需人手按一次 Aa+k 等深路径后再读）")
        return
    (s.ok if free >= INPUT_STACK_FLOOR else s.fail)(
        f"输入任务栈最小余量 input_stack_free={free}B（phys={phys} 个物理事件之后；≥{INPUT_STACK_FLOOR}）")


def param_rec_config(s: Session) -> None:
    """TOOLS 的 REC 配置行（5D-2 Task 5 从 TRANSPORT 归置）：三格 TAP = 整份 CMD_REC_CONFIG（只翻转自己
    那一项）、文本/底色像素、格间缝 TAP miss、诊断冻结拒绝。三项在结束时回到起始值。"""
    s.ser.note("⑪ TOOLS REC 配置行（QUANT / MODE / START）")
    s.cmd("UI tools")
    s.expect(r"UI page=tools \(18\)", "⑪ UI tools")
    cfg0 = rec_cfg_read(s)
    img = s.capture("task5-tools-rec-config")
    for i, name in enumerate(("QNT", "MODE", "START")):
        cx, cy = TOOLS_REC[i]
        s.probe(img, f"⑪ REC 配置 {name} 格底 = UI_PANEL_HI", cx - 40, cy - 22, C_PANEL_HI)
        s.probe_region(img, f"⑪ REC 配置 {name} 格内有白字", (cx - 80, cy - 10, cx + 80, cy + 12),
                       C_TEXT, 16, 30)
    s.probe_region(img, "⑪ REC 配置标题行 = 次级文本", (26, 396, 240, 420), C_TEXT_DIM, 20, 120)
    s.probe(img, "⑪ REC 配置格间缝 = 页面背景", *TOOLS_REC_GAP, C_BG)
    # 索引 = 写后回读的原始值：quant_off 0 ON / 1 OFF；tempo_mode 0 FREE / 1 TEMPO；
    # count_mode 0 NOTE / 1 COUNT（上游 seq.c 的 REC 屏变量）
    for i in range(3):
        for flip in (1, 0):   # 翻转一次、再翻回来
            before = rec_cfg_read(s)
            want = list(before)
            want[i] ^= True
            s.cmd("TAP %d %d" % TOOLS_REC[i])
            s.expect(rf"-> TOOLS REC {TR_CFG_TOKEN[i]} value={int(want[i])}",
                     f"⑪ TAP {TR_CFG_TOKEN[i].upper()}（第 {2 - flip} 次）")
            got = rec_cfg_read(s)
            (s.ok if got == tuple(want) else s.fail)(
                f"⑪ SEQ REC 三项 = {got}（期望 {tuple(want)}：只翻转 {TR_CFG_TOKEN[i]}）")
    s.cmd("TAP %d %d" % TOOLS_REC_GAP)
    s.expect(r"TAP miss", "⑪ REC 配置格间缝 TAP miss")
    cfg1 = rec_cfg_read(s)
    (s.ok if cfg1 == cfg0 else s.fail)(f"⑪ REC 配置回到起始值 {cfg1}")
    # 诊断冻结：命令被拒、配置不变（值字段是冻结快照，不比；ERR 令牌 = app_seq_status_t 的 FROZEN）
    s.cmd("ENG FREEZE ON")
    s.cmd("TAP %d %d" % TOOLS_REC[0])
    s.expect(r"-> TOOLS REC quant value=\d+ ERR frozen", "⑪ 冻结：REC 配置 TAP → ERR frozen")
    s.cmd("ENG FREEZE OFF")
    s.expect(r"ENG FREEZE off", "⑪ 解除冻结")
    # 冻结期间 `SEQ REC` 读到的是零快照（sloop_seq_rec_read 的冻结契约），配置是否不变
    # 只能在解除冻结之后判。
    (s.ok if rec_cfg_read(s) == cfg0 else s.fail)("⑪ 冻结：REC 配置不变（解除冻结后读）")
    # 5D-2 Task 5 修复：COMPANION 下三格 = 禁用底 + 标题 `LOCAL ONLY`；点一格 = 执行端拒绝，
    # 标题转 `REC CONFIG: REJECTED`（2.4s 窗口：截屏跳过 scr_wait_clean，SCR 紧跟 TAP 发出）
    time.sleep(2.7)   # 等冻结用例留下的 2.4s 拒绝底色过期，否则 COMPANION 的标题捕获会带红
    s.cmd("FM1 STATUS")
    if re.search(r"^FM1 STATUS link=ready .*proto=12", s.last, re.M):
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", "⑪ REC 配置：COMPANION")
        time.sleep(UI_TICK_S * 3)
        cx, cy = TOOLS_REC[0]
        img = s.capture("task5-tools-rec-companion")
        s.probe(img, "⑪ COMPANION REC 格底 = UI_PANEL（禁用底）", cx - 40, cy - 22, C_PANEL)
        s.probe_region(img, "⑪ COMPANION 标题 = LOCAL ONLY（次级文本）", (26, 396, 300, 420), C_TEXT_DIM, 20, 200)
        s.cmd("TAP %d %d" % TOOLS_REC[0])
        s.expect(r"-> TOOLS REC quant value=\d+ ERR rejected", "⑪ COMPANION REC 配置 TAP → ERR rejected")
        img = s.capture("task5-tools-rec-rejected", clean=False)
        s.probe_region(img, "⑪ 拒绝后标题 = UI_ERROR（红字）", (26, 396, 320, 420), C_ERROR, 20, 200)
        (s.ok if rec_cfg_read(s) == cfg0 else s.fail)("⑪ COMPANION 拒绝后配置不变")
        s.cmd("SYNC MODE local")
        s.expect(r"^SYNC MODE mode=local", "⑪ REC 配置：回 LOCAL")
    else:
        s.ser.note("⑪ COMPANION REC 拒绝路径跳过（FM-1 未接）")


def param_step_keys(s: Session) -> None:
    """Sequencer 页 EDIT 层步工具（5D-1b 起作用于光标步）：SOUND 仪表盘的焦点槽经键盘改参数 ⇒
    last_param；Aa+k 锁到光标步、Aa+l 解锁、Aa+9 循环 fill 条件；不可锁参数 ⇒ NOT LOCKABLE；只有 TIE
    的步同样可锁（R12）；诊断冻结下加锁/解锁都回 FROZEN（锁保持）；Aa+a–g 按音级擦除光标步的音
    （两音只摘一根、无匹配不变、跨八度、鼓轨 / 非 SEQ 页空操作、冻结不写）。本段新建的音符在收尾
    撤掉（只撤销自己建的）。"""
    s.ser.note("⑪ SEQ 页键盘参数锁 / fill 条件（Aa+k / Aa+l / Aa+9）")
    select_track(s, 0)
    ensure_window(s, 0, 16)
    # SOUND 仪表盘 Envelope 卡槽 0（轨 0 的 ATK，与旧 MOD·ENV chip 的槽 0 同一个参数）：
    # `UI SOUND FOCUS` 设焦点、键盘 ↑/↓ 细调 1（经状态层的 CMD_SET_PARAM ⇒ 记 last_param）。
    # 折叠位是跨页面重建保留的 UI 局部态（折叠卡里的槽不可聚焦）：先全部展开。值改用引擎回读
    # 断言（仪表盘 ↑/↓ 的回显归 sound 场景）。
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "⑪ UI sound")
    s.cmd("UI SOUND STATS")
    m = re.search(r"collapsed=0x([0-9A-Fa-f]+)", s.last)
    if m is None:
        raise InjectError(f"UI SOUND STATS 回显缺少 collapsed=：{s.last!r}")
    for card in range(13):
        if (int(m.group(1), 16) >> card) & 1:
            s.cmd(f"UI SOUND CARDTOGGLE {card}")
            s.expect(rf"UI SOUND CARDTOGGLE card={card} collapsed=0", f"⑪ 展开 card {card}（归一）")
    s.cmd("UI SOUND CARD 2 SLOT 0")
    m = re.search(r"UI SOUND SLOT card=2 slot=0 flat=(\d+) present=1 scope=0 id=(\d+) "
                  r"label=\"([^\"]+)\"", s.last)
    if m is None:
        raise InjectError(f"UI SOUND CARD 2 SLOT 0（Envelope·ATK）的槽行缺失/不是轨道参数：{s.last!r}")
    flat, pid, label = int(m.group(1)), int(m.group(2)), m.group(3)
    s.cmd(f"UI SOUND FOCUS {flat}")
    s.expect(rf"UI SOUND FOCUS flat={flat} card=2 slot=0 ", "⑪ SOUND Envelope 卡槽 0：设焦点")
    s.cmd(f"PARAM {pid}")
    v0, vmax = param_value(s), param_value(s, "max")
    up, down = (0x3B, 0x4B) if v0 < vmax else (0x4B, 0x3B)   # ↑ / ↓
    step = 1 if v0 < vmax else -1
    s.cmd("KEY 0x%02X down" % up)
    s.cmd("KEY 0x%02X up" % up)
    param_expect_value(s, f"PARAM {pid}", v0 + step, f"⑪ SOUND 槽（{label}）键盘细调经状态层写参数")
    s.cmd("KEY 0x%02X down" % down)
    s.cmd("KEY 0x%02X up" % down)
    param_expect_value(s, f"PARAM {pid}", v0, f"⑪ {label} 回基线")

    # EDIT 层步工具（5D-1b 起作用在 Sequencer 页的选中轨 × 光标步）
    select_track(s, 0)
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑪ UI seq（步工具作用在 Sequencer 页光标步）")
    seq_cursor_to(s, 5, "⑪ 光标到步 5")
    st5, created5 = ensure_step_on2(s, 0, 5)
    s.cmd(f"PARAM {pid}")
    lock_v = param_value(s)
    s.cmd("KEY 0x%02X down" % KEY_AA)
    s.cmd("KEY 0x%02X down" % KEY_K)
    s.expect(rf'KEY 0x{KEY_K:02X} down k elapsed_us=\d+ seq="LOCKED {re.escape(label)}"',
             f"⑪ Aa+k ⇒ LOCKED {label}（KEY 回显）")
    s.cmd("KEY 0x%02X up" % KEY_K)
    s.cmd("SEQ LOCK LIST 0")
    s.expect(rf"SEQ LOCK step=5 param={pid} value={lock_v}", "⑪ SEQ LOCK LIST：聚焦步 × last_param")
    s.expect(r"SEQ LOCK LIST track=0 count=1", "⑪ 轨 0 恰一把锁")
    # 提示在状态行只顶替 ≈2.4s，而 capture 起帧前可能要等 settings 延迟写落盘（≤3s，DI-74 口径）——
    # 先把延迟写排空，再按一次 Aa+k（同一把锁、同一条 LOCKED 提示）后立刻截屏，帧才落在提示窗口内。
    s.scr_wait_clean("task6-step-locked 预排空")
    s.cmd("KEY 0x%02X down" % KEY_K)
    s.cmd("KEY 0x%02X up" % KEY_K)
    img = s.capture("task6-step-locked")
    s.probe_region(img, "⑪ SEQ 第二行右侧的提示区显示结果（正常字；5D-1b Task 6a 起提示不再顶替第一行状态行）",
                   SEQ_HINT_BOX, C_TEXT, 16, 30)
    s.cmd("KEY 0x%02X down" % KEY_L)
    s.expect(rf'KEY 0x{KEY_L:02X} down l elapsed_us=\d+ seq="UNLOCKED"', "⑪ Aa+l ⇒ UNLOCKED")
    s.cmd("KEY 0x%02X up" % KEY_L)
    s.cmd("SEQ LOCK LIST 0")
    s.expect(r"SEQ LOCK LIST track=0 count=0", "⑪ 解锁后轨 0 无锁")
    s.cmd("KEY 0x%02X down" % KEY_L)
    s.expect(rf'KEY 0x{KEY_L:02X} down l elapsed_us=\d+ seq="NO LOCK"', "⑪ 再解锁 ⇒ NO LOCK")
    s.cmd("KEY 0x%02X up" % KEY_L)

    fill0 = eng_step(s, 0, 5)["fill"] & 3
    fill_name = ("FILL NORMAL", "FILL FILL ONLY", "FILL NO FILL")   # 下标 = 原始 fill 值
    for k, (want_fill, text) in enumerate((
            ((fill0 + 1) % 3, fill_name[(fill0 + 1) % 3]),
            ((fill0 + 2) % 3, fill_name[(fill0 + 2) % 3]),
            (fill0 % 3, fill_name[fill0 % 3]))):
        s.cmd("KEY 0x%02X down" % KEY_9)
        s.expect(rf'KEY 0x{KEY_9:02X} down 9 elapsed_us=\d+ seq="{text}"',
                 f"⑪ Aa+9 第 {k + 1} 次 ⇒ {text}")
        s.cmd("KEY 0x%02X up" % KEY_9)
        got = eng_step(s, 0, 5)["fill"] & 3
        (s.ok if got == want_fill else s.fail)(
            f"⑪ ENG STEP fill={got}（期望 {want_fill}；SEQ FILL 同一字段）")

    # 不可锁的参数：上游 p_lockable 只含声音类（id ≤ P_LD_AMP、SGATE、FX、E0..E7、INSERT…）；
    # 图案/调性/琶音类不在其中。P_TRANS=28（移调）无发声副作用：改它 ⇒ last_param 换成它
    # ⇒ NOT LOCKABLE。（P_LEVEL=0 **是**可锁的：id ≤ P_LD_AMP——设备实测 LOCKED LVL。）
    s.cmd("PARAM 28")
    trans = param_value(s)
    s.cmd("PARAM 28 %d" % (trans + 1 if trans < 24 else trans - 1))
    s.expect(r"PARAM track=0 id=28 .*applied=", "⑪ 改一个不可锁的参数（P_TRANS）")
    s.cmd("KEY 0x%02X down" % KEY_K)
    s.expect(rf'KEY 0x{KEY_K:02X} down k elapsed_us=\d+ seq="NOT LOCKABLE"', "⑪ 不可锁参数 ⇒ NOT LOCKABLE")
    s.cmd("KEY 0x%02X up" % KEY_K)
    s.cmd("SEQ LOCK LIST 0")
    s.expect(r"SEQ LOCK LIST track=0 count=0", "⑪ NOT LOCKABLE 不留锁")
    s.cmd("PARAM 28 %d" % trans)
    param_expect_value(s, "PARAM 28", trans, "⑪ P_TRANS 回基线")

    def touch_atk():
        """把 last_param 摸回可锁的 ATK（P_ATK=1）：上一段改 P_TRANS 之后 last_param 是它——
        那次写能生效（有描述符），只是不可锁。"""
        s.cmd("PARAM 1 5")
        s.expect(r"PARAM track=0 id=1 value=5 applied=5 ", "⑪ 再改一次 ATK（last_param 回到可锁参数）")
        s.cmd("PARAM 1 0")
        param_expect_value(s, "PARAM 1", 0, "⑪ ATK 回基线")

    # R12：只有 TIE 的步（n>0、time=TIE，不是 NOTE）同样在锁的范围内（上游 held-step 循环
    # 只要求 idx < trk_len）：把步 8 的音拉成 3 步 TIE 链，聚焦到 TIE 步 9 再锁。
    touch_atk()
    _, created8 = ensure_step_on2(s, 0, 8)
    s.cmd("SEQ EDIT SPAN 0 8 3")
    s.expect(r"SEQ EDIT SPAN track=0 step=8 OK", "⑪ 步 8 拉成 3 步 TIE 链")
    tie = eng_step(s, 0, 9)
    # TIE 步的编码：time=TIE(1)、n=0（上游 note_set_len 对延续步 memset 后只置 time）
    (s.ok if tie["n"] == 0 and tie["time"] == 1 else s.fail)(
        f"⑪ 前提：步 9 是 TIE（n={tie['n']} time={tie['time']}）")
    seq_cursor_to(s, 9, "⑪ 光标到 TIE 步 9")
    s.cmd("KEY 0x%02X down" % KEY_K)
    s.expect(rf'KEY 0x{KEY_K:02X} down k elapsed_us=\d+ seq="LOCKED {re.escape(label)}"',
             "⑪ 只有 TIE 的步也可以加锁（R12）")
    s.cmd("KEY 0x%02X up" % KEY_K)
    s.cmd("SEQ LOCK LIST 0")
    s.expect(rf"SEQ LOCK step=9 param={pid} ", "⑪ TIE 步的锁在锁表里（step=9）")
    s.cmd("KEY 0x%02X down" % KEY_L)
    s.expect(rf'KEY 0x{KEY_L:02X} down l elapsed_us=\d+ seq="UNLOCKED"', "⑪ TIE 步解锁")
    s.cmd("KEY 0x%02X up" % KEY_L)
    s.cmd("SEQ EDIT SPAN 0 8 1")
    s.expect(r"SEQ EDIT SPAN track=0 step=8 OK", "⑪ TIE 链收回 1 步")

    # 诊断冻结：加锁与解锁都回 FROZEN，且不查锁表（否则解锁会被误报成 NO LOCK）、锁保持
    touch_atk()
    seq_cursor_to(s, 5, "⑪ 光标回步 5（冻结段）")
    s.cmd("KEY 0x%02X down" % KEY_K)
    s.expect(rf'KEY 0x{KEY_K:02X} down k elapsed_us=\d+ seq="LOCKED {re.escape(label)}"', "⑪ 冻结前加锁")
    s.cmd("KEY 0x%02X up" % KEY_K)
    s.cmd("ENG FREEZE ON")
    for key, name in ((KEY_L, "l"), (KEY_K, "k")):
        s.cmd("KEY 0x%02X down" % key)
        s.expect(rf'KEY 0x{key:02X} down {name} elapsed_us=\d+ seq="FROZEN"', f"⑪ 冻结：Aa+{name} ⇒ FROZEN")
        s.cmd("KEY 0x%02X up" % key)
    s.cmd("ENG FREEZE OFF")
    s.cmd("SEQ LOCK LIST 0")
    s.expect(rf"SEQ LOCK step=5 param={pid} ", "⑪ 冻结期间锁没有被解锁（解冻后仍在）")
    s.cmd("KEY 0x%02X down" % KEY_L)
    s.expect(rf'KEY 0x{KEY_L:02X} down l elapsed_us=\d+ seq="UNLOCKED"', "⑪ 解冻后解锁")
    s.cmd("KEY 0x%02X up" % KEY_L)

    # R12 的另一半（LEN 之外的步 ⇒ NO STEP）在 Sequencer 页不再有 UI 入口：光标恒在 0..LEN−1 内
    # （page_seq_update 每拍钳位、←/→ 在 LEN 内环绕），该分支由状态层单测覆盖。

    # ---------- EDIT 层 Aa+a–g：按音级擦除光标步的音（sloop_ui_step_erase → CMD_ERASE_NOTE）----------
    # 旧 step_edit ②g 的替代：作用于 Sequencer 页「选中轨 × 光标步」，只擦与音级匹配的音（跨八度）。
    # 步 10..12 由本段写满再擦空（三步收尾都是 n=0）；入口内容若非空由 params.entry 快照在场景收尾还原。
    e1, e2, e3 = 10, 11, 12
    s.cmd("STATE SNAP")
    s.expect_int(r"layer_held=0x([0-9A-Fa-f]+)", 2, "⑪ 擦音前提：Aa 仍按住（EDIT 层）")

    def erase_key(name):
        key, _cls = KEY_ERASE[name]
        s.cmd("KEY 0x%02X down" % key)
        s.cmd("KEY 0x%02X up" % key)

    def step_write(step, notes):
        """整步写（CMD_STEP_WRITE）：n 条音、NOTE、无 flags、vel 100；micro / fill 不动。"""
        pad = list(notes) + [0] * (4 - len(notes))
        s.cmd(f"SEQ APPLY STEPWRITE 0 {step} {len(notes)} " + " ".join(str(v) for v in pad) + " 0 0 100")
        s.expect(r"SEQ APPLY STEPWRITE applied=1 seq=\d+ ", f"⑪ 步 {step} 整步写 {list(notes)}")

    def erase_check(step, want_n, notes, label):
        got = eng_step(s, 0, step)
        ok = got["n"] == want_n and [got[f"note{k}"] for k in range(want_n)] == list(notes)
        (s.ok if ok else s.fail)(
            f"{label}: n={got['n']} note={got['note0']},{got['note1']}（期望 n={want_n} note={list(notes)}）")

    ensure_step_on(s, 0, e1)            # toggle 路径先播种（空 → 开）
    step_write(e1, (60, 65))            # C4 + F4
    seq_cursor_to(s, e1, "⑪ 光标到步 10（擦音）")
    erase_check(e1, 2, (60, 65), "⑪ 前提：步 10 = C4 + F4")
    erase_key("f")                      # 音级 5：只摘 F4
    erase_check(e1, 1, (60,), "⑪ 两音步只摘一根（Aa+f 摘 F4、留 C4）")
    before = eng_step(s, 0, e1)
    erase_key("d")                      # 音级 2：无匹配
    (s.ok if eng_step(s, 0, e1) == before else s.fail)("⑪ 无匹配音高 ⇒ 步逐字段不变")
    erase_key("c")
    erase_check(e1, 0, (), "⑪ Aa+c 摘掉剩下的 C4")

    step_write(e2, (62, 74))            # D4 + D5
    seq_cursor_to(s, e2, "⑪ 光标到步 11（跨八度）")
    erase_check(e2, 2, (62, 74), "⑪ 前提：步 11 = D4 + D5")
    erase_key("d")
    erase_check(e2, 0, (), "⑪ 跨八度：Aa+d 把 D4 与 D5 一起摘掉")

    step_write(e3, (60,))               # C4：下面三个判据的「不变」对象
    seq_cursor_to(s, e3, "⑪ 光标到步 12（鼓轨 / 非 SEQ 页 / 冻结）")
    st3 = eng_step(s, 0, e3)
    d3 = seq_dstep(s, e3)
    select_track(s, 3)                  # 光标步是页内局部态：切轨后仍是 12（LEN 内）
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑪ UI seq（鼓轨上按擦音键）")
    erase_key("c")
    (s.ok if seq_dstep(s, e3) == d3 and eng_step(s, 0, e3) == st3 else s.fail)(
        "⑪ 鼓轨上 Aa+c 是空操作（鼓步与合成轨同步号的音都不变）")
    select_track(s, 0)
    s.cmd("UI mixer")
    s.expect(r"UI page=mixer \(1\)", "⑪ UI mixer（非 Sequencer 页按擦音键）")
    erase_key("c")
    (s.ok if eng_step(s, 0, e3) == st3 else s.fail)("⑪ 非 SEQUENCER 页 Aa+c 是空操作")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑪ UI seq（冻结段）")
    seq_cursor_to(s, e3, "⑪ 光标回步 12")
    s.cmd("ENG FREEZE ON")
    s.expect(r"ENG FREEZE on", "⑪ ENG FREEZE ON（擦音）")
    erase_key("c")
    # 冻结期间 ENG STEP 读回全零（诊断冻结的读口径），不能拿它判「有没有写」；解冻后再读：音还在 = 没写。
    s.cmd("ENG FREEZE OFF")
    s.expect(r"ENG FREEZE off", "⑪ ENG FREEZE OFF")
    (s.ok if eng_step(s, 0, e3) == st3 else s.fail)("⑪ 冻结时 Aa+c 不写（解冻后步逐字段不变）")
    erase_key("c")
    erase_check(e3, 0, (), "⑪ 解冻后 Aa+c 摘掉 C4（同一键、同一光标）")

    s.cmd("SEQ LOCK LIST 0")
    s.expect(r"SEQ LOCK LIST track=0 count=0", "⑪ 本段收尾：轨 0 无锁")
    s.cmd("KEY 0x%02X up" % KEY_AA)
    s.cmd("STATE SNAP")
    s.expect_int(r"layer_held=0x([0-9A-Fa-f]+)", 0, "⑪ Aa 松开后 layer_held=0")
    # 撤掉本段自己建的音符（step 8 的 TIE 链已收回；只清「原本没有、由本段切换建出」的步）
    if created8:
        toggle_step(s, 0, 8, "⑪ 撤掉本段在步 8 建的音")
    if created5:
        toggle_step(s, 0, 5, "⑪ 撤掉本段在步 5 建的音")
    param_input_stack(s)


def param_tools(s: Session) -> None:
    """TOOLS 页：两段式确认（未确认 ⇒ 状态不变；超时取消）、走带守卫（CLRSEQ/INITSOUND 走带中
    允许、NEW 在 SONG 播放中拒绝）、NEW 的副作用。**破坏性**（NEW 清空工作工程）：先把工作
    工程存进诊断槽 3，结束 LOAD 还原并以 LIVEHASH 逐位证明；section 用诊断槽 D——它与工程
    槽 3 是同一个存储槽，故在捕获 D 之前先 LOAD 回快照，收口以 SECTION ERASE 清空该槽。
    **破坏性**：诊断槽 3 / section D 的入口内容无法保留（工程快照与 D 捕获先后覆盖它；
    入口非空时收口后该槽为空）。歌曲顺序与 SONG/LOOP 模式按入口快照还原（session_once：
    截屏复位后的重跑沿用第一轮的快照）；入口歌曲若引用 D，D 已空——那一项还原后缺 scene。
    快照基线跨重跑保持（proj_snapshot_open，终审 C-I1）。"""
    s.ser.note("⑪ TOOLS 页：两段式确认 / 走带守卫 / NEW（工程快照 → 槽 3，结束还原）")
    # 先停走带再快照：SAVE/LOAD 在走带中都被存储层拒绝（STOP BEFORE …）
    ensure_stopped(s)

    def song_state():
        cfg = song_cfg(s)
        s.cmd("SEQ SONG")
        m = re.search(r"^SEQ SONG mode=(song|loop) ", s.last, re.MULTILINE)
        if m is None:
            raise InjectError(f"SEQ SONG 回显缺少 mode：{s.last.strip()!r}")
        return cfg, m.group(1)

    song0, song_mode0 = session_once(s, "params.tools.song", song_state, "⑪ 歌曲顺序快照")
    s.ser.note(f"⑪ 入口歌曲：count={song0['count']} loop={song0['loop']} mode={song_mode0} "
               f"entries={sorted(song0['entry'].items())[:song0['count']]}")
    # 本段与 section D 都以轨 0 为工作态；必须在项目快照之前选轨，否则 D 的选轨会不同于快照。
    select_track(s, 0)
    h0, _ = proj_snapshot_open(s, "params.tools", 3, "⑪")
    ensure_window(s, 0, 16)
    st5 = ensure_step_on(s, 0, 5)
    s.cmd("UI tools")
    s.expect(r"UI page=tools \(18\)", "⑪ UI tools")
    img = s.capture("task6-tools")
    for i, name in enumerate(("CLEAR SEQ", "INIT SOUND", "NEW")):
        s.probe(img, f"⑪ {name} chip 底 = UI_PANEL_HI", TOOLS_CHIP[i][0] - 150,
                TOOLS_CHIP[i][1] - 52, C_PANEL_HI)
    s.probe_region(img, "⑪ 状态行 READY（灰字）", TOOLS_STATUS_BOX, C_TEXT_DIM, 16, 40)

    # 未确认 ⇒ 状态不变；预备 = chip 强调底 + AGAIN TO CONFIRM
    armed, st = tools_tap(s, 0)
    (s.ok if armed is True and st == "AGAIN TO CONFIRM" else s.fail)(
        f"⑪ 第一次点 CLEAR SEQ 只预备：armed={armed} status={st!r}")
    (s.ok if eng_step(s, 0, 5) == st5 else s.fail)("⑪ 未确认：步表不变")
    img = s.capture("task6-tools-armed")
    s.probe(img, "⑪ 预备 chip 底 = UI_ACCENT", TOOLS_CHIP[0][0] - 150, TOOLS_CHIP[0][1] - 52, C_YELLOW)
    for i in (1, 2):
        s.probe(img, f"⑪ 非预备 chip {i} 底仍是 UI_PANEL_HI", TOOLS_CHIP[i][0] - 150,
                TOOLS_CHIP[i][1] - 52, C_PANEL_HI)
    s.probe_region(img, "⑪ 状态行 AGAIN TO CONFIRM（强调色）", TOOLS_STATUS_BOX, C_YELLOW, 16, 40)
    # 预备期间点另一张 = 改为预备那一张
    tools_tap(s, 2)
    armed, st = tools_tap(s, 1)
    (s.ok if armed is True and st == "AGAIN TO CONFIRM" else s.fail)("⑪ 预备 NEW 时点 INIT SOUND = 改预备")
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK .*OK", "⑪ 轨 0 归一 ANALOG 预置 0")
    time.sleep(1.7)     # > 1.5s 窗口：上一次预备已超时取消
    s.cmd("ENG TRACK 0 0 3")
    armed, st = tools_tap(s, 1)
    (s.ok if armed is True else s.fail)(
        f"⑪ 超时后再点是**重新预备**（未执行：armed={armed} status={st!r}）")
    armed, st = tools_tap(s, 1)
    (s.ok if armed is False and st == "SOUND INIT" else s.fail)(
        f"⑪ 窗口内再点 INIT SOUND 执行：armed={armed} status={st!r}")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=0 preset=0 ", "⑪ INIT SOUND：引擎保留、预置 0")
    s.cmd("ENG TRACK 0 0 0")

    # CLEAR SEQ 走带中允许且不中断；UNDO 可撤销
    ensure_step_on(s, 0, 5)
    s.cmd("KEY 0x4D down")
    s.cmd("KEY 0x4D up")
    wait_playing(s, 1, "⑪ 物理 PLAY")
    s.cmd("UI tools")
    tools_tap(s, 0)
    armed, st = tools_tap(s, 0)
    (s.ok if armed is False and st == "PATTERN CLEARED" else s.fail)(
        f"⑪ 走带中 CLEAR SEQ 执行：armed={armed} status={st!r}")
    (s.ok if step_fields(s, 0, 5)[0] == 0 else s.fail)("⑪ CLEAR SEQ 后步表已清")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 1, "⑪ CLEAR SEQ 走带不中断")
    img = s.capture("task6-tools-cleared")
    s.probe(img, "⑪ 执行后 chip 回普通底", TOOLS_CHIP[0][0] - 150, TOOLS_CHIP[0][1] - 52, C_PANEL_HI)
    s.probe_region(img, "⑪ 状态行 PATTERN CLEARED（成功绿）", TOOLS_STATUS_BOX, C_GREEN, 16, 40)
    ensure_stopped(s)
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑪ UI seq（pattern 工具 UNDO）")
    s.cmd("TAP %d %d" % seq_tool_xy(SEQ_UNDO))
    s.expect(r'-> SEQ tool undo hint="UNDONE"', "⑪ SEQ 第二行 UNDO")
    (s.ok if eng_step(s, 0, 5) == st5 else s.fail)("⑪ UNDO 撤销 CLEAR SEQ（全字段）")

    # 鼓轨的 INIT SOUND：上游 page_desc 不给鼓轨这一项
    select_track(s, 3)
    s.cmd("PARAM 63")
    kit = param_value(s)
    s.cmd("UI tools")
    tools_tap(s, 1)
    armed, st = tools_tap(s, 1)
    (s.ok if armed is False and st == "DRUM TRACK: NO SOUND" else s.fail)(
        f"⑪ 鼓轨 INIT SOUND 拒绝：armed={armed} status={st!r}")
    s.cmd("PARAM 63")
    param_expect_value(s, "PARAM 63", kit, "⑪ 鼓轨 kit 不变")

    # 还原工作工程（此刻还原：section A–D 与工程槽 A–D 是**同一组四个存储槽**，下面的
    # 诊断 section D 就是槽 3——先 LOAD 回快照，D 捕获到的才是与快照相同的状态）
    if proj_slot_state(s, 3) != h0:
        raise InjectError("⑪ 捕获 section D 之前：诊断槽 3 不是工作工程快照——终止（不让 D 捕获"
                          "覆盖来历不明的内容后继续）")
    store_cmd(s, "STORE PROJ LOAD 3", rf"^PROJ 3 LOADED hash={h0:08X}\r?$",
              "⑪ 还原工作工程（捕获 section D 之前）")
    (s.ok if live_hash(s) == h0 else s.fail)("⑪ 还原后 LIVEHASH == 快照")

    # NEW 的唯一守卫：SONG 播放中且 arrangement_enabled ⇒ STOP THE SONG FIRST
    select_track(s, 0)
    s.cmd("SEQ SECTION 3 STORE")
    s.expect(r"SEQ SECTION D STORE OK", "⑪ 诊断 section D = 当前 loop")
    s.cmd("STORE SONG SET 1 0 3:1")
    s.expect(r"STORE SONG SET count=1 loop=0 dirty=1", "⑪ 歌曲 = D ×1")
    s.cmd("SEQ SONG MODE song")
    s.expect(r"SEQ SONG mode=song", "⑪ SONG 模式")
    s.cmd("PARAM GLOBAL 0 137")
    s.expect(r"PARAM GLOBAL id=0 value=137 applied=137 ", "⑪ 标记 BPM=137")
    s.cmd("UI tools")
    s.cmd("KEY 0x4D down")
    s.cmd("KEY 0x4D up")
    wait_playing(s, 1, "⑪ SONG 起播")
    s.cmd("SEQ SONG")
    s.expect(r"SEQ SONG mode=song running=1 ", "⑪ 歌曲播放中")
    ready_before = s.snap_int(r"ready=0x([0-9A-Fa-f]+)") if re.search(r"ready=0x", s.last) else -1
    tools_tap(s, 2)
    armed, st = tools_tap(s, 2)
    (s.ok if armed is False and st == "STOP THE SONG FIRST" else s.fail)(
        f"⑪ SONG 播放中 NEW 拒绝：armed={armed} status={st!r}")
    s.cmd("STATE SNAP")
    s.expect_int(r"bpm=(\d+)", 137, "⑪ 被拒的 NEW 不改 BPM")
    s.expect_int(r"playing=(\d)", 1, "⑪ 被拒的 NEW 不停走带")
    ensure_stopped(s)
    s.cmd("SEQ SONG MODE loop")
    s.expect(r"SEQ SONG mode=loop", "⑪ 回 loop 模式")

    # loop 走带中 NEW：自行停走带后执行（四轨默认声音与参数、BPM 90、A–D 段保留）
    s.cmd("KEY 0x4D down")
    s.cmd("KEY 0x4D up")
    wait_playing(s, 1, "⑪ loop 起播")
    s.cmd("UI tools")
    tools_tap(s, 2)
    armed, st = tools_tap(s, 2)
    (s.ok if armed is False and st == "NEW LOOP, A-D KEPT" else s.fail)(
        f"⑪ NEW 执行：armed={armed} status={st!r}")
    s.cmd("STATE SNAP")
    s.expect_int(r"bpm=(\d+)", 90, "⑪ NEW：BPM 回默认 90")
    wait_playing(s, 0, "⑪ NEW 自行停走带")
    s.cmd("ENG SNAP")
    for k, eng, pre in ((0, 0, 0), (1, 1, 0), (2, 4, 5)):
        s.expect(rf"ENG SNAP trk k={k} engine={eng} preset={pre} ", f"⑪ NEW：轨 {k} = TRK_DEF 声音")
    (s.ok if step_fields(s, 0, 5)[0] == 0 else s.fail)("⑪ NEW：图案清空")
    s.cmd("SEQ SECTION")
    s.expect(rf"SEQ SECTION ready=0x0*{ready_before:X} ", "⑪ NEW：section A–D 保留")

    # 还原：工作工程（LIVEHASH 逐位）→ 擦诊断 section D（= 清空诊断槽 3；先擦 D 再还歌曲：
    # SECTION ERASE 的 arr_drop_scene 会摘掉引用 D 的歌曲项）→ 入口的歌曲顺序与 SONG/LOOP 模式。
    # 槽 3 在此无条件清空：D 捕获已覆盖过快照，入口非空的内容留不住（见段首）。
    proj_snapshot_close(s, "params.tools", 3, "⑪", erase=False)
    s.cmd("SEQ SECTION 3 ERASE")
    s.expect(r"SEQ SECTION D ERASE OK", "⑪ 擦诊断 section D")
    ent = [song0["entry"].get(i, (0, 4)) for i in range(song0["count"])]
    s.cmd("STORE SONG SET %d %d %s" % (song0["count"], song0["loop"],
                                       " ".join(f"{sc}:{bars}" for sc, bars in ent)))
    s.expect(rf"STORE SONG SET count={song0['count']} loop={song0['loop']} dirty=1",
             "⑪ 歌曲顺序回入口快照")
    s.cmd(f"SEQ SONG MODE {song_mode0}")
    s.expect(rf"SEQ SONG mode={song_mode0}", "⑪ SONG/LOOP 模式回入口快照")
    song1 = song_cfg(s)
    (s.ok if (song1["count"], song1["loop"]) == (song0["count"], song0["loop"]) and
     all(song1["entry"].get(i) == song0["entry"].get(i) for i in range(song0["count"])) else s.fail)(
        f"⑪ 歌曲顺序逐项还原：count={song1['count']} loop={song1['loop']}")
    s.cmd("STORE PROJ LIST")
    s.expect(r"PROJ 3 EMPTY", "⑪ 诊断槽 3（= section D）已空")
    del s.snapshots["params.tools.song"]
    select_track(s, 0)



def run_params(s: Session) -> None:
    """④ 参数页：SOUND 页眉/bank 行 + SAMPLE/DSYN/FM6P 编辑 + 池水位 + 截屏。

    5B-1 起 SOUND 是卡片仪表盘、原 GLOBAL/FX/MOD/SCALE/VOICE 五张族页退役（EDIT = SOUND、
    MIX = TOOLS，页表 14 页：5B-3 起 SYS 组多了 DEVICE、5D-1a 起 SEQ 组多了 SEQ、5D-1b 旧 STEP 页退役）。本场景只留与 8 槽旋钮网格无关的部分：SOUND 的 console 别名与
    退役页的 not_registered、页眉 ENGINE/PRESET ±（鼓轨 KIT 行）、FM6 引擎才出现的 bank 行；
    SAMPLE/DSYN/FM6P（SYNTH 组）；TOOLS 的 REC 配置行 / STEP 键盘参数锁。"""
    # 族页（GLOBAL/FX/MOD/SCALE/VOICE）与 SOUND 8 槽旋钮段的断言由 sound 场景接管（Task 8）。
    # 归一前逐轨选中并拍三条合成轨的完整声音、全局与入口选中轨；PARAM 只读当前选中轨。
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    eng0, vec0 = [], []
    for track in range(3):
        select_track(s, track)
        eng0.append(sound_eng(s, track))
        vec0.append(sound_read_vector(s))
    glob0 = sound_read_globals(s)
    # 前段的参数锁用例也改步：先保存真实入口，在进入 param_tools 前恢复并关闭外层括号。
    # 逐轨读取会留下轨 2 选中，必须先回 entry_sel，否则快照里的选轨就是错的。
    select_track(s, entry_sel)
    ensure_stopped(s)
    proj_snapshot_open(s, "params.entry", 3, "入口")
    # 引擎归一到 ANALOG 预置 0：页眉 ± 的环绕断言（ENGINE − → NOISE、PRESET 的 808 DIRTY /
    # 808 BOOM）按 ANALOG 的预置表写；上一轮会话（store 场景的工程载入 / autosave resume）
    # 可能把轨 0 留在别的引擎上。引擎已经是 0 时该命令可能无操作。
    select_track(s, 0)
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "归一轨 0 引擎 = ANALOG 预置 0")

    mem0 = param_mem(s)
    (s.ok if mem0["head"]["registered"] == len(NAV_ORDER) else s.fail)(
        f"UI MEM registered={len(NAV_ORDER)}（4 基础 + EDIT 1 + MIX 1 + 3 SYNTH + SEQ + 2 FILE + SONG + SYSTEM + DEVICE；"
        f"5B-1 退役 GLOBAL/FX/MOD/SCALE/VOICE，id 保留为不注册的枚举值；id 7 仍是空位）"
        f"实得 {mem0['head']['registered']}")

    # ---------- SOUND 页（5B-1 卡片仪表盘；轨 0 = ANALOG）：console 别名、退役页 not_registered、
    # 页眉 ENGINE/PRESET 三区对象、非 FM6 轨没有 bank 行 ----------
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "UI sound")
    mem_sound = param_mem(s)
    st, est, delta = mem_sound["pages"].get(6, ("?", 0, 0))
    (s.ok if st == "built" and 0 < delta <= est <= SOUND_EST else s.fail)(
        f"UI MEM SOUND state={st} delta={delta} est={est}（0<delta≤est≤{SOUND_EST}）")
    (s.ok if mem_sound["groups"]["EDIT"]["built"] == 1
     and mem_sound["groups"]["EDIT"]["sum_est"] == PARAM_EDIT_SUM_EST else s.fail)(
        f"UI MEM EDIT built={mem_sound['groups']['EDIT']['built']} "
        f"sum_est={mem_sound['groups']['EDIT']['sum_est']}（期望 1 / {PARAM_EDIT_SUM_EST:,}：5B-1 起 "
        f"EDIT 只有 SOUND）")
    # 切页保值：经 `UI analog` / `UI fm6` 两个别名切回都是 SOUND
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "切 SEQ")
    s.cmd("UI analog")
    s.expect(r"UI page=sound \(6\)", "切回 SOUND（`UI analog` 是 SOUND 的 console 别名）")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "切 SEQ（别名对照）")
    s.cmd("UI fm6")
    s.expect(r"UI page=sound \(6\)", "切回 SOUND（`UI fm6` 是 SOUND 的 console 别名）")
    for name, pid in (("global", 4), ("fx", 5), ("mod", 15), ("scale", 16), ("voice", 17)):
        s.cmd(f"UI {name}")
        s.expect(rf"UI ERR not_registered {pid}", f"UI {name}（5B-1 退役页）→ not_registered")
    s.cmd("UI unused")
    s.expect(r"UI ERR not_registered 7", "UI unused（空位 id 7）→ not_registered")
    s.cmd("UI")
    s.expect(r"UI page=sound \(6\)", "越界注入不改页（仍 SOUND）")

    # 页眉 ENGINE / PRESET ±（三区对象；TAP 与控件回调同一动作函数 = 一条状态层命令）
    s.cmd("TAP %d %d" % sound_row_xy(0, -1))
    s.expect(r'-> SOUND ENGINE value=11 name="NOISE" status="OK"',
             "SOUND ENGINE −（ANALOG 环绕到 NOISE）")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=11 preset=0 level=", "ENG SNAP 轨 0 = NOISE 预置 0")
    s.cmd("TAP %d %d" % sound_row_xy(0, +1))
    s.expect(r'-> SOUND ENGINE value=0 name="ANALOG" status="OK"',
             "SOUND ENGINE +（NOISE 环绕回 ANALOG）")
    s.cmd("TAP %d %d" % sound_row_xy(1, +1))
    s.expect(r'-> SOUND PRESET value=1 name="808 DIRTY" status="OK"', "SOUND PRESET + → 预置 1")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=0 preset=1 level=", "ENG SNAP 轨 0 预置 = 1")
    s.cmd("TAP %d %d" % sound_row_xy(1, -1))
    s.cmd("TAP %d %d" % sound_row_xy(1, -1))
    s.expect(r'-> SOUND PRESET value=21 name="SINE PAD" status="OK"',
             "SOUND PRESET −（预置 0 环绕到 21）")
    s.cmd("TAP %d %d" % sound_row_xy(1, +1))
    s.expect(r'-> SOUND PRESET value=0 name="808 BOOM" status="OK"', "SOUND PRESET + 回预置 0")

    img = s.capture("params-sound")
    s.probe(img, "组签选中（EDIT）", *C_TAB_EDIT, C_YELLOW)
    s.probe(img, "子签槽 0 为空（EDIT 单页组）", *C_TAB_SUB_EMPTY, C_PANEL, 10)
    # 页眉两行（ENGINE / PRESET 三区对象）：行底色、名字列强调色、上下文行灰字
    s.probe(img, "ENGINE 行底色", 16 + 3, SOUND_ROW_Y + 4, C_PANEL_HI, 10)
    s.probe(img, "PRESET 行底色", 320 + 3, SOUND_ROW_Y + 4, C_PANEL_HI, 10)
    s.probe(img, "页眉行上方 2px 仍是页面背景", 16 + 3, SOUND_ROW_Y - 2, C_BG, 10)
    s.probe_region(img, "ENGINE 行名字列（ANALOG，UI_ACCENT）",
                   (16 + 130, SOUND_ROW_Y + 4, 16 + 288 - 54, SOUND_ROW_Y + 32), C_YELLOW, 24, 12)
    s.probe_region(img, "PRESET 行名字列（808 BOOM，UI_ACCENT）",
                   (320 + 130, SOUND_ROW_Y + 4, 320 + 384 - 54, SOUND_ROW_Y + 32), C_YELLOW, 24, 12)
    s.probe_region(img, "上下文行（SOUND · TRACK 1，灰字）",
                   (720, SOUND_ROW_Y + 4, 1080, SOUND_ROW_Y + 32), C_TEXT_DIM, 32, 12)
    # A10：非 FM6 轨没有 bank 行（仪表盘页上行缺席 = 卡片视口盖住那一带，见 bank_row_absent_probes）
    bank_row_absent_probes(s, img, "SOUND（ANALOG 轨）")

    # ---------- 鼓轨：页眉换成单行 KIT（写 P_E0）、没有 PRESET 行、bank 行隐藏 ----------
    select_track(s, 3)
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "UI sound（轨 3 = 鼓轨）")
    s.cmd("PARAM 63")
    kit0 = param_value(s)
    kit_max = param_value(s, "max")
    (s.ok if kit_max == 45 else s.fail)(f"鼓轨 P_E0 的描述符 = DRUM_KIT_DESC（max={kit_max}，期望 45）")
    want = kit0 + 1 if kit0 < kit_max else 0
    s.cmd("TAP %d %d" % sound_row_xy(0, +1))
    s.expect(rf'-> SOUND KIT value={want} name="[A-Z0-9+ ]+" status="OK"',
             "鼓轨 KIT + 写 P_E0（一条 CMD_SET_PARAM）")
    param_expect_value(s, "PARAM 63", want, "PARAM 63（KIT +1 回读）")
    s.cmd("TAP %d %d" % sound_row_xy(0, -1))
    param_expect_value(s, "PARAM 63", kit0, "PARAM 63（KIT 回基线）")
    for d in (-1, +1):
        s.cmd("TAP %d %d" % sound_row_xy(1, d))
        s.expect(r"TAP miss", f"鼓轨没有 PRESET 行：其 {'+' if d > 0 else '−'} 区 TAP miss")
    img = s.capture("params-sound-drum")
    bank_row_absent_probes(s, img, "鼓轨 SOUND")
    s.probe_region(img, "鼓轨页眉红字（SOUND · TRACK 4 (DRUM) — NO SOUND）",
                   (320, SOUND_ROW_Y + 4, 1080, SOUND_ROW_Y + 32), C_ERROR, 16, 200)
    s.probe(img, "KIT 行底色（row 0 仍在）", 16 + 3, SOUND_ROW_Y + 4, C_PANEL_HI, 10)
    s.probe(img, "PRESET 行矩形左上角是页面背景（行缺席）", 320 + 3, SOUND_ROW_Y + 4, C_BG, 10)

    # ---------- 页眉 ENGINE / PRESET ±（轨 1）：环绕、ENG SNAP 真值、FM6 才出现的 bank 行 ----------
    select_track(s, 1)
    s.cmd("ENG TRACK 1 9 0")
    s.expect(r"ENG TRACK k=1 engine=9 preset=0 OK", "归一轨 1 = FM6 预置 0")
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "UI sound（轨 1）")
    s.cmd("TAP %d %d" % sound_row_xy(0, -1))
    s.expect(r'-> SOUND ENGINE value=8 name="GRAIN" status="OK"',
             "SOUND ENGINE −（FM6 → GRAIN；预置回 0）")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=1 engine=8 preset=0 level=", "ENG SNAP 轨 1 = GRAIN 预置 0")
    img = s.capture("params-sound-grain")
    bank_row_absent_probes(s, img, "GRAIN 轨 SOUND")
    s.cmd("TAP %d %d" % sound_row_xy(0, +1))
    s.expect(r'-> SOUND ENGINE value=9 name="FM6" status="OK"', "SOUND ENGINE +（GRAIN → FM6）")
    s.cmd("TAP %d %d" % bank_slot_btn_xy(-1))
    s.expect(r"-> BANK slot=26 delta=-1", "FM6 轨：bank 行出现（槽 − 命中：B1 → B27，环绕）")
    s.cmd("TAP %d %d" % bank_slot_btn_xy(+1))
    s.expect(r"-> BANK slot=0 delta=\+1", "FM6 轨：bank 槽 + 回 B1")
    s.cmd("TAP %d %d" % sound_row_xy(1, +1))
    s.expect(r'-> SOUND PRESET value=1 name="[A-Z0-9 ]+" status="OK"', "SOUND PRESET + → 预置 1（FM6）")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=1 engine=9 preset=1 level=", "ENG SNAP 轨 1 预置 = 1")
    s.cmd("TAP %d %d" % sound_row_xy(1, -1))
    s.cmd("TAP %d %d" % sound_row_xy(1, -1))
    s.expect(r'-> SOUND PRESET value=7 name="[A-Z0-9 ]+" status="OK"',
             "SOUND PRESET −（FM6 预置 0 环绕到 7）")
    s.cmd("TAP %d %d" % sound_row_xy(1, +1))
    s.expect(r'-> SOUND PRESET value=0 name="[A-Z0-9 ]+" status="OK"', "SOUND PRESET + 回预置 0")
    # bank 行在仪表盘页挪到页眉下方（BANK_ROW_Y）：SAVE 绿 / ERASE 橙
    img = s.capture("params-sound-bank")
    s.probe(img, "BANK 行 SAVE 按钮底（绿）", *bank_btn_probe(0), C_GREEN)
    s.probe(img, "BANK 行 ERASE 按钮底（橙）", *bank_btn_probe(2), C_ORANGE)
    # bank 行 SAVE / ERASE 往返（槽 0；SAVE 的字节与 console 的 LIVE 一致）
    s.cmd("STORE BANK ERASE 0")
    s.expect(r"(^BANK 0 ERASED\r?$)|(^STORE ERR empty\r?$)", "归一 bank 槽 0（空）")
    s.cmd("TAP %d %d" % bank_act_xy(0))
    s.expect(r'-> BANK slot=0 action=save status="SAVE OK"', "FM6 轨 TAP BANK SAVE → SAVE OK")
    s.cmd("STORE BANK GET 0")
    got = s.last.split("BANK 0 GET ")[1].split()[0].strip()
    s.cmd("STORE BANK LIVE")
    live = s.last.split("BANK LIVE ")[1].split()[0].strip()
    (s.ok if got == live and len(live) == 256 else s.fail)(
        f"TAP SAVE 后 GET 0 == LIVE（{len(live)} hex）")
    s.cmd("TAP %d %d" % bank_act_xy(2))
    s.expect(r'-> BANK slot=0 action=erase status="ERASE OK"', "FM6 轨 TAP BANK ERASE → ERASE OK")
    store_cmd(s, "STORE BANK GET 0", r"^STORE ERR empty\r?$", "TAP ERASE 后 GET 0 → empty")

    # ---------- SAMPLE 页（SYNTH 组首个子页；ENGINES[4]->edit[0..7]，空槽 5/7 不建旋钮） ----------
    s.cmd("ENG TRACK 1 4 0")
    s.expect(r"ENG TRACK k=1 engine=4 preset=0 OK", "ENG TRACK 轨 1 → SAMPLE")
    s.cmd("UI sample")
    s.expect(r"UI page=sample \(8\)", "UI sample（SAMPLE 页解锁；SYNTH 组）")
    mem_synth0 = param_mem(s)
    (s.ok if mem_synth0["groups"]["SYNTH"]["built"] == 1
     and mem_synth0["head"]["group"] == "SYNTH" else s.fail)(
        f"UI MEM 当前组 SYNTH built={mem_synth0['groups']['SYNTH']['built']} "
        f"group={mem_synth0['head']['group']}（期望 1 / SYNTH；SAMPLE 已不在 EDIT）")
    s.cmd("ENG DESC engine 4 0")
    s.expect(r'label="SET" fmt=\d+ min=0 max=11 def=0 unit="[^"]*" enums=12 first="PIANO" last="USR4"',
             "ENG DESC SAMPLE SET：12 名（PIANO..USR4）")
    s.cmd("PARAM 63 0")  # SET=0：环顶探针不被指示弧盖住（恢复的工程可能 SET>0）
    s.expect(r"PARAM track=1 id=63 value=0 applied=0", "归一 SAMPLE SET=0（环顶探针前提）")
    s.cmd("PARAM 63")
    set0 = param_value(s)
    s.cmd("PARAM 66")
    loop0 = param_value(s)
    s.cmd("PARAM 67")
    cut0 = param_value(s)
    s.ser.note(f"SAMPLE 基线 set={set0} loop={loop0} cut={cut0}")

    # 槽管理行（P4-D Task 8）：点槽 = 把 SET 宏切到 USR1（8）；ERASE 只在 SET ∈ 8..11
    # 时下发。几何由 SAMPLE_SLOT_*/SAMPLE_ERASE_X 派生（与 page_params.c 同名宏）。

    s.cmd("TAP %d %d" % sample_slot_xy(0))
    s.expect(r"-> SAMPLE slot=0 select", "TAP 槽 U1 → SET 宏切到 USR1")
    param_expect_value(s, "PARAM 63", 8, "PARAM 63（SET=8 = USR1）")
    s.cmd("TAP %d %d" % sample_erase_xy())
    s.expect(r'-> SAMPLE slot=0 action=erase status="ERASE OK"',
             "TAP ERASE（USR1 空槽擦除 → ERASE OK）")
    # 状态行「SET U1」= 选中槽文本（绿）；槽 U1 标签文字用 UI_ACCENT（选中色）
    img = s.capture("params-sample")
    s.probe(img, "组签选中（SYNTH）", *C_TAB_SYNTH, C_YELLOW)
    s.probe(img, "子签选中（SAMPLE）", *C_TAB_SAMPLE, C_YELLOW)
    s.probe(img, "子签未选中（DSYN）", *C_TAB_DSYN, C_PANEL_HI, 10)
    # SET=8（USR1）时旋钮 0 的指示弧跨过 12 点方向，环顶探针在改值态（SET=1）另做
    # 空槽 5/7 没有旋钮：其环顶像素应是页面背景（UI_BG）
    s.probe(img, "空槽 5（行 1 列 1）无旋钮", 482, 454, C_BG, 12)
    s.probe(img, "空槽 7（行 1 列 3）无旋钮", 1114, 454, C_BG, 12)
    s.probe_region(img, "槽 U1 标签（选中 = UI_ACCENT）", SAMPLE_SLOT_BOX, C_YELLOW, 24, 30)
    s.probe_region(img, "状态行（SET U1 = 轨 1 绿）", SAMPLE_STATUS_BOX, C_GREEN, 24, 30)
    s.cmd("TAP %d %d" % sample_slot_xy(0))  # 重复点槽：幂等（重发 SET=8）
    s.expect(r"-> SAMPLE slot=0 select", "TAP 槽 U1 幂等")
    mem_sample = param_mem(s)
    st, est, delta = mem_sample["pages"].get(8, ("?", 0, 0))
    (s.ok if st == "built" and 0 < delta <= est else s.fail)(
        f"UI MEM SAMPLE state={st} delta={delta} est={est}（0<delta≤est）")
    # 槽点击把 SET 写成 8：环顶/± 的下一段按基线 set0 断言，先还原
    s.cmd(f"PARAM 63 {set0}")
    s.expect(rf"PARAM track=1 id=63 value={set0} applied={set0}", "SAMPLE SET 回基线（槽行测后）")

    # SET（F_ENUM 12 名）：TAP + / −
    s.cmd("TAP %d %d" % param_knob_xy(0))
    s.expect(r"-> PARAM slot=0 focus", "TAP 旋钮 0（SET）设焦点")
    if set0 < 11:
        param_tap_step(s, PARAM_BTN_PLUS, 0, 63, +1, set0 + 1, "TAP +（SAMPLE SET）")
        param_expect_value(s, "PARAM 63", set0 + 1, "PARAM 63（SET +1）")
        param_tap_step(s, PARAM_BTN_MINUS, 0, 63, -1, set0, "TAP −（SAMPLE SET 回基线）")
        param_expect_value(s, "PARAM 63", set0, "PARAM 63（SET 回基线）")
    else:
        s.ser.note("SAMPLE 基线 SET=11（钳位态），跳过 +/− 断言")

    # LOOP（槽 3，F_ENUM 0..1）
    s.cmd("TAP %d %d" % param_knob_xy(3))
    s.expect(r"-> PARAM slot=3 focus", "TAP 旋钮 3（LOOP）设焦点")
    if loop0 == 0:
        param_tap_step(s, PARAM_BTN_PLUS, 3, 66, +1, 1, "TAP +（SAMPLE LOOP）")
        param_expect_value(s, "PARAM 66", 1, "PARAM 66（LOOP=1）")
        param_tap_step(s, PARAM_BTN_MINUS, 3, 66, -1, 0, "TAP −（LOOP 回基线）")
        param_expect_value(s, "PARAM 66", 0, "PARAM 66（LOOP 回基线）")
    else:
        param_tap_step(s, PARAM_BTN_MINUS, 3, 66, -1, 0, "TAP −（LOOP=1 → 0）")
        param_expect_value(s, "PARAM 66", 0, "PARAM 66（LOOP=0）")
        param_tap_step(s, PARAM_BTN_PLUS, 3, 66, +1, 1, "TAP +（LOOP 回基线）")
        param_expect_value(s, "PARAM 66", 1, "PARAM 66（LOOP=1）")

    # CUT（槽 4，F_INT 0..127）：TAP +1 + 触摸拖拽
    s.cmd("TAP %d %d" % param_knob_xy(4))
    s.expect(r"-> PARAM slot=4 focus", "TAP 旋钮 4（CUT）设焦点")
    if cut0 < 127:
        param_tap_step(s, PARAM_BTN_PLUS, 4, 67, +1, cut0 + 1, "TAP +（SAMPLE CUT）")
        param_expect_value(s, "PARAM 67", cut0 + 1, "PARAM 67（CUT +1）")
        knob_cmd(s, 4, "press", 0, -73, cut0 + 1)
        knob_cmd(s, 4, "drag", 73, 0, cut0 + 43)  # 127 range：+90° → +42.33 → 43（四舍五入）
        param_expect_value(s, "PARAM 67", cut0 + 43, "相对拖拽改 CUT（引擎真值）")
        knob_cmd(s, 4, "drag", 0, -73, cut0 + 1)
        param_tap_step(s, PARAM_BTN_MINUS, 4, 67, -1, cut0, "TAP −（CUT 回基线）")
        param_expect_value(s, "PARAM 67", cut0, "PARAM 67（CUT 回基线）")
    else:
        s.ser.note("SAMPLE 基线 CUT=127（钳位态），跳过编辑断言")

    # 非 USR 选择（SET=0 PIANO）：ERASE 由页面本地拒绝（`NOT USR`，不下发命令）
    s.cmd("PARAM 63 0")
    s.expect(r"PARAM track=1 id=63 value=0 applied=0", "SAMPLE SET=0（非 USR 选择）")
    s.cmd("TAP %d %d" % sample_erase_xy())
    s.expect(r'-> SAMPLE slot=- action=erase status="NOT USR"',
             "TAP ERASE（SET 不在 USR1..USR4 → NOT USR、无命令）")
    param_expect_value(s, "PARAM 63", 0, "PARAM 63（NOT USR 拒绝不改 SET）")

    # 锁定页（选中轨引擎 ≠ SAMPLE）：槽点击/ERASE/KNOB 全部拒绝，且保留 `NOT USR`
    s.cmd("ENG TRACK 1 0 0")
    s.expect(r"ENG TRACK k=1 engine=0 preset=0 OK", "ENG TRACK 轨 1 → ANALOG（SAMPLE 页锁定）")
    s.cmd("TAP %d %d" % sample_slot_xy(0))
    s.expect(r'-> SAMPLE slot=- select status="NOT USR"',
             "锁定页 TAP 槽 → SAMPLE slot=- select status=NOT USR（未下发命令）")
    s.cmd("TAP %d %d" % sample_erase_xy())
    s.expect(r'-> SAMPLE slot=- action=erase status="NOT USR"',
             "锁定页 TAP ERASE → NOT USR")
    knob_locked(s, 0, "press", 0, -73)
    s.cmd("ENG TRACK 1 4 0")
    s.expect(r"ENG TRACK k=1 engine=4 preset=0 OK", "ENG TRACK 轨 1 → SAMPLE（解锁）")

    # 改值态截屏：SET=1（枚举名 "BASS"）
    s.cmd("PARAM 63 1")
    s.expect(r"PARAM track=1 id=63 value=1 applied=1", "PARAM 63 1（SAMPLE SET 改值态）")
    img = s.capture("params-sample-set")
    s.probe(img, "页签选中（SAMPLE，改值态）", *C_TAB_SAMPLE, C_YELLOW)
    s.probe(img, "旋钮 0 弧线底（改值态）", 166, 158, C_PANEL_HI, 10)
    s.probe_region(img, "旋钮 0 数值文本（SET 枚举名）", (100, 214, 232, 246), C_TEXT_DIM, 16, 30)
    s.cmd(f"PARAM 63 {set0}")
    s.expect(rf"PARAM track=1 id=63 value={set0} applied={set0}", "SAMPLE SET 回基线")

    # 复位引擎/轨：轨 1 回 ANALOG（共享 P_E* 槽位先归零）；当前页仍在 SYNTH 组
    for pid in (63, 64, 66, 67):
        s.cmd(f"PARAM {pid} 0")
    s.cmd("ENG TRACK 1 0 0")
    s.expect(r"ENG TRACK k=1 engine=0 preset=0 OK", "ENG TRACK 轨 1 → ANALOG（复位）")

    # ---------- DSYN 页（SYNTH 第 2 张子签；与选中轨无关，无锁定态） ----------
    s.cmd("UI dsyn")
    s.expect(r"UI page=dsyn \(12\)", "UI dsyn（SYNTH 第 2 张子签）")
    mem_dsyn = param_mem(s)
    st, est, delta = mem_dsyn["pages"].get(12, ("?", 0, 0))
    (s.ok if st == "built" and 0 < delta <= est else s.fail)(
        f"UI MEM DSYN state={st} delta={delta} est={est}（0<delta≤est）")
    s.cmd("UI DSYN KIT 0")
    s.expect(r"UI DSYN kit=0 lane=\d+ page=\d+", "UI DSYN KIT 0")
    s.cmd("UI DSYN LANE 0")
    s.expect(r"UI DSYN kit=0 lane=0 page=\d+", "UI DSYN LANE 0")
    s.cmd("UI DSYN PAGE 1")
    s.expect(r"UI DSYN kit=0 lane=0 page=1", "UI DSYN PAGE 1（NOISE 卡）")
    s.cmd("STATE SNAP")
    s.expect_int(r"dsyn_kit=(\d+)", 0, "STATE SNAP dsyn_kit（与页面选择同源）")
    s.expect_int(r"dsyn_lane=(\d+)", 0, "STATE SNAP dsyn_lane（与页面选择同源）")
    s.cmd("TAP %d %d" % dsyn_knob_xy(11))       # NOISE 卡首旋钮
    s.expect(r"-> DSYN kit=0 lane=0 card=1 knob=11 select", "TAP NOISE 旋钮 → 焦点")
    s.cmd("TAP %d %d" % dsyn_lane_xy(3))
    s.expect(r"-> DSYN kit=0 lane=3 action=LANE value=100", "TAP lane 垫 HAT → 切 lane + 试听")
    s.cmd("TAP %d %d" % dsyn_action_xy("from"))
    s.expect(r"-> DSYN kit=0 lane=3 action=FROM value=\d+", "TAP From → 循环工厂 kit")
    s.cmd("UI DSYN LANE 0")
    s.expect(r"UI DSYN kit=0 lane=0 page=\d+", "UI DSYN LANE 0（还原）")
    s.cmd("UI DSYN PAGE 0")
    s.expect(r"UI DSYN kit=0 lane=0 page=0", "UI DSYN PAGE 0（TONE 卡）")

    # ---------- FM6P 页（SYNTH 第 3 张子签，5E-4 Task 19 重做）：锁定页拒绝 ----------
    # 选中轨不是 FM6 时：焦点/选择仍可写（页内量），Read/Send/Load/Store/Erase 在动作
    # 函数里拒绝（不下发命令），状态行 NOT FM6。卡片本身仍按 144 个旋钮绘制。
    s.cmd("UI fm6p")
    s.expect(r"UI page=fm6p \(13\)", "UI fm6p（SYNTH 第 3 张子签）")
    mem_fm6p = param_mem(s)
    st, est, delta = mem_fm6p["pages"].get(13, ("?", 0, 0))
    (s.ok if st == "built" and 0 < delta <= est else s.fail)(
        f"UI MEM FM6P state={st} delta={delta} est={est}（0<delta≤est）")
    s.cmd("UI FM6P OP 0")
    s.expect(r"UI FM6P track=\d+ slot=\d+ op=0 focus=\d+ live=\d", "UI FM6P OP 0（锁定页也可写页内量）")
    s.cmd("UI FM6P FOCUS 0")
    s.expect(r"UI FM6P track=\d+ slot=\d+ op=0 focus=0 live=\d", "UI FM6P FOCUS 0（OP1 R1）")
    s.cmd("STATE SNAP")
    s.expect_int(r"fm6p_engine_ok=(\d+)", 0, "STATE SNAP fm6p_engine_ok=0（选中轨不是 FM6）")
    s.cmd("TAP %d %d" % fm6p_knob_xy(0))
    s.expect(r"-> FM6P track=\d+ slot=\d+ op=1 knob=R1 select",
             "锁定页 TAP 旋钮 → 只设焦点（op=1 knob=R1）")
    s.cmd("TAP %d %d" % fm6p_read_xy())
    s.expect(r'-> FM6P track=\d+ slot=\d+ action=read value=\d+ err=1 status="NOT FM6"',
             "锁定页 TAP Read → NOT FM6（未下发 GET）")
    s.cmd("TAP %d %d" % fm6p_store_btn_xy())
    s.expect(r'-> FM6P track=\d+ slot=\d+ action=store value=\d+ err=1 status="NOT FM6"',
             "锁定页 TAP Store → NOT FM6（未下发 CMD_BANK_PUT）")
    s.cmd("TAP %d %d" % fm6p_slot_xy())
    s.expect(r"-> FM6P track=\d+ slot=\d+ op=\d+ select", "锁定页 TAP Slot → 槽菜单可开（页内量）")
    s.cmd("TAP 16 400")
    s.expect(r"TAP miss 16,400 page=13", "槽菜单外点 → TAP miss（菜单关闭）")
    img = s.capture("params-fm6p-locked")
    s.probe(img, "组签选中（SYNTH）", *C_TAB_SYNTH, C_YELLOW)
    s.probe(img, "子签选中（FM6P）", *C_TAB_FM6P, C_YELLOW)
    s.probe(img, "子签未选中（SAMPLE）", *C_TAB_SAMPLE, C_PANEL_HI, 10)
    s.probe_region(img, "锁定页状态行红字（NOT FM6）", FM6P_STATUS_BOX, C_ERROR, 16, 40)

    # ---------- SYNTH 组 Σ（三页全建：built=3 / sum_est 27,136） ----------
    mem_synth = param_mem(s)
    gs = mem_synth["groups"]["SYNTH"]
    (s.ok if gs["built"] == 3 else s.fail)(
        f"UI MEM SYNTH built={gs['built']}（期望 3 = SAMPLE/DSYN/FM6P）")
    (s.ok if gs["sum_est"] == PARAM_SYNTH_SUM_EST else s.fail)(
        f"UI MEM SYNTH sum_est={gs['sum_est']}"
        f"（期望 {PARAM_SYNTH_SUM_EST:,} = 8192 + 8704 + 10240）")
    (s.ok if 0 < gs["sum_delta"] <= gs["sum_est"] else s.fail)(
        f"UI MEM SYNTH sum_delta={gs['sum_delta']}（0 < Σdelta ≤ Σest）")
    (s.ok if 0 < gs["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"UI MEM SYNTH build_ms={gs['build_ms']}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}）")

    # ---------- 池水位：组作用域（ADR-005 §3/§5；DI-19 收口口径） ----------
    # 中途 select_track(1) 走过 UI mixer（跨组）⇒ EDIT 的 SOUND 已被销毁；进 SYNTH
    # （SAMPLE/DSYN/FM6P）时 EDIT 组全部销毁。离开 SYNTH 后 built 必须回 0（含原当前页）；
    # 每页 delta ≤ est 已各自断言。
    select_track(s, 0)
    mem_left = param_mem(s)
    (s.ok if mem_left["groups"]["SYNTH"]["built"] == 0
     and all(mem_left["pages"].get(p, ("?",))[0] == "unbuilt" for p in (8, 12, 13))
     else s.fail)(
        f"UI MEM 离开 SYNTH 后 built={mem_left['groups']['SYNTH']['built']} "
        + " ".join(f"{p}={mem_left['pages'].get(p, ('?',))[0]}" for p in (8, 12, 13))
        + "（期望 0 / unbuilt ×3）")

    # 逐组访问：同一时刻只保留**当前组**的页面（组作用域生命周期）。
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "池水位：UI seq")
    mem_seq = param_mem(s)
    (s.ok if mem_seq["head"]["built"] == 1 and mem_seq["groups"]["SEQ"]["built"] == 1
     else s.fail)(
        f"UI MEM SEQ 组 built={mem_seq['groups']['SEQ']['built']} 总 built="
        f"{mem_seq['head']['built']}（期望 1 / 1：只建 SEQUENCER）")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "池水位：同组 UI live（同组切换只改显隐）")
    s.cmd("UI tools")
    mem_mix = param_mem(s)
    gm = mem_mix["groups"]
    (s.ok if mem_mix["head"]["built"] == 1 and gm["MIX"]["built"] == 1
     and gm["MIX"]["sum_est"] == PARAM_MIX_SUM_EST else s.fail)(
        f"UI MEM built={mem_mix['head']['built']} / MIX built={gm['MIX']['built']} "
        f"sum_est={gm['MIX']['sum_est']}（期望 1 / 1 / {PARAM_MIX_SUM_EST:,}：5B-1 起 MIX 只有 "
        f"TOOLS；SEQ 已随跨组销毁）")
    s.cmd("UI sound")
    mem3 = param_mem(s)
    g3 = mem3["groups"]
    (s.ok if mem3["head"]["built"] == 1 and g3["EDIT"]["built"] == 1 else s.fail)(
        f"UI MEM built={mem3['head']['built']} / EDIT built={g3['EDIT']['built']}"
        f"（期望 1 / 1：5B-1 起只有当前组 EDIT 的 SOUND 常驻）")
    (s.ok if all(g3[g]["built"] == 0 for g in ("MIXER", "MIX", "SYNTH", "SEQ", "SONG",
                                               "FILE")) else s.fail)(
        "UI MEM 非当前组 built=0（"
        + " ".join(f"{g}={g3[g]['built']}" for g in ("MIXER", "MIX", "SYNTH", "SEQ", "SONG",
                                                    "FILE")) + "）")
    # 组作用域后的池余量必须显著高于九页平铺的 2.2–2.7KB（DI-19 的池悬崖），
    # 取 ≥20KB 作为回归下界：base 重测后见证据文件。
    (s.ok if mem3["head"]["free"] >= 20480 else s.fail)(
        f"UI MEM pool_free={mem3['head']['free']}（组作用域后 ≥20KB，DI-19 收口）")
    # EDIT Σ est = SOUND 8,704（卡片仪表盘 + 页眉两行 + 常驻隐藏的 bank 行）
    (s.ok if g3["EDIT"]["sum_est"] == PARAM_EDIT_SUM_EST else s.fail)(
        f"UI MEM EDIT sum_est={g3['EDIT']['sum_est']}（期望 {PARAM_EDIT_SUM_EST:,}）")
    (s.ok if 0 < g3["EDIT"]["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"UI MEM EDIT build_ms={g3['EDIT']['build_ms']}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}）")

    # 有序对峰值（ADR-005 §5）：源组全建 → 跨组首建目标页，构建日志的池剩余 ≥ 4,096
    # （EDIT/MIX 自 5B-1 起是单页组；全矩阵见 nav ⑩）。
    for label, src, dst in (("EDIT 全建 → SEQ", ("sound",), "seq"),
                            ("MIX 全建 → SEQ", ("tools",), "seq"),
                            ("SEQ 全建 → MIX（TOOLS）", ("seq", "live"), "tools")):
        for p in src:
            s.cmd(f"UI {p}")
        s.cmd(f"UI {dst}")
        m = re.search(r"池剩余=(\d+)B", s.last)
        free = int(m.group(1)) if m else -1
        (s.ok if free >= 4096 else s.fail)(
            f"有序对 {label}：构建日志 池剩余={free}B（≥4,096）")
    # LVGL 任务栈余量（Task 5 评审 R10）：高水位是累计最小值，覆盖到此为止的 30ms 拍、
    # TAB/切页构建与渲染（控件回调跑在同一任务，但 TAP 注入在 console 任务，量不到）。
    lv = param_mem(s)["head"]["lvgl_stack_free"]
    s.ser.note(f"UI MEM lvgl_stack_free={lv}B（SOUND/SYNTH 段之后；门禁 ≥{LVGL_STACK_FLOOR}）")
    (s.ok if lv >= LVGL_STACK_FLOOR else s.fail)(
        f"LVGL 任务栈最小余量 lvgl_stack_free={lv}B（≥{LVGL_STACK_FLOOR}）")

    # P4-F Task 6：TOOLS 页的 REC 配置行 / STEP 页键盘参数锁与 fill 条件
    param_rec_config(s)
    param_step_keys(s)
    proj_snapshot_close(s, "params.entry", 3, "入口")
    param_tools(s)
    # 段落之后的 TOOLS 池水位（上面的有序对已建过一次；这里在 MIX 组内复核 Σ est）
    s.cmd("UI tools")
    mem_t = param_mem(s)
    gt = mem_t["groups"]["MIX"]
    tt = mem_t["pages"][18]
    (s.ok if gt["built"] == 1 and gt["sum_est"] == PARAM_MIX_SUM_EST and tt[0] == "built"
     and tt[1] == TOOLS_EST and 0 < tt[2] <= TOOLS_EST
     and 0 < gt["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"⑪ UI MEM TOOLS state={tt[0]} est={tt[1]} delta={tt[2]} / MIX built={gt['built']} "
        f"sum_est={gt['sum_est']} build_ms={gt['build_ms']}（期望 built / {TOOLS_EST} / "
        f"0<delta≤est / 1 / {PARAM_MIX_SUM_EST:,} / ≤{NAV_BUILD_BUDGET_MS}）")

    # FILE 页不是参数页：`UI KNOB` 必须回文档化的 UI ERR not_params（Task 14 终审：
    # 旧判定只排除 page < GLOBAL，PROJECTS(9)/PRESETS(10) 会掉进旋钮路径）。
    s.cmd("UI projects")
    s.expect(r"UI page=projects \(9\)", "⑨ UI KNOB on FILE：UI projects")
    s.cmd("UI KNOB 0 press 0 0")
    s.expect(r"^UI ERR not_params\r?$", "⑨ UI KNOB on FILE → UI ERR not_params")

    # 全场景收尾再读一次：高水位只降不升，这里是整个 params 的最小余量
    lv_end = param_mem(s)["head"]["lvgl_stack_free"]
    s.ser.note(f"UI MEM lvgl_stack_free={lv_end}B（params 全场景收尾）")
    (s.ok if lv_end >= LVGL_STACK_FLOOR else s.fail)(
        f"LVGL 任务栈最小余量（全场景）lvgl_stack_free={lv_end}B（≥{LVGL_STACK_FLOOR}）")

    # 复位：三条合成轨的完整声音、全局与入口选中轨，再回 SEQ 页（入口 hash 不因场景改变）
    for track in range(3):
        select_track(s, track)
        if sound_eng(s, track) != eng0[track]:
            s.cmd(f"ENG TRACK {track} {eng0[track][0]} {eng0[track][1]}")
            s.expect(rf"ENG TRACK k={track} engine={eng0[track][0]} preset={eng0[track][1]} OK",
                     f"收口：轨 {track} 引擎·预置回入口")
        sound_write_vector(s, vec0[track], f"收口：轨 {track} 参数向量回入口")
        (s.ok if sound_read_vector(s) == vec0[track] else s.fail)(f"收口：轨 {track} 参数读回与入口一致")
    for gid, value in sound_read_globals(s).items():
        if gid in glob0 and value != glob0[gid]:
            s.cmd(f"PARAM GLOBAL {gid} {glob0[gid]}")
    (s.ok if sound_read_globals(s) == glob0 else s.fail)("收口：全局参数读回与入口一致")
    select_track(s, entry_sel)
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "复位 UI seq")


# ---------------------------------------------------------------- STORE ---
# 存储门禁（ADR-009 §5/§9）：工程 A–D 的「RAM 槽（PSRAM）+ flash」双层往返，以及
# 开机 fetch。console 契约（main/console.c 的 STORE 命令族）：
#   STORE STATS                 -> "STORE STATS ready=… base=… span=… map=… objects=… faults=… armed=…"
#   STORE PROJ LIST             -> 每槽一行 "PROJ n EMPTY" / "PROJ n USED hash=XXXXXXXX"
#   STORE PROJ SAVE|LOAD|ERASE n-> "PROJ n SAVED|LOADED hash=XXXXXXXX" / "PROJ n ERASED"
#   STORE PROJ HASH n           -> "PROJ n HASH=XXXXXXXX"（只读 RAM 槽；空槽回 STORE ERR empty）
#   STORE LIVEHASH              -> "LIVEHASH XXXXXXXX"（当前引擎状态的捕获 hash）
#   错误统一 "STORE ERR <no_storage|playing|empty|invalid|save>"
STORE_HASH8 = r"([0-9A-Fa-f]{8})"
# 热复位早探的重对齐次数：主机侧可能晚于 init 才读到提示符（不是固件失败）
STORE_WARM_ATTEMPTS = 5
# 用户预置（upreset.c）：32 槽 / 2 个银行对象（0xDC000..0xDFFFF，A/B 扇区对）。
#   STORE PRESET LIST            -> 32 行 "PRESET k USED <ENGINE> <NAME>" / "PRESET k EMPTY" + "PRESET COUNT used=n total=32"
#   STORE PRESET SAVE n          -> "PRESET n SAVED <ENGINE> <NAME>"（当前选中轨 → 槽）
#   STORE PRESET LOAD n [track]  -> "PRESET n LOADED track=t"（缺省 track = STATE SNAP 的选中轨）
#   STORE PRESET ERASE n         -> "PRESET n ERASED"
#   错误令牌：no_storage（未就绪）/ playing（走带中）/ empty（空槽）/ invalid（槽或轨号越界）/
#   save（擦写或回读校验失败）/ drum（鼓轨没有声音可存可载）
STORE_PRESET_SLOTS = 32
# 记录里的 8 个「声音」参数：P_ATK..P_ED_FX（id 1..8）。都不在上游 param_kept 里
# （载入预置会覆盖），且 ANALOG 轨默认值 ≠ 下面两组 ⇒ SAVE/LOAD 的往返可判读。
PRESET_PARAM_IDS = (1, 2, 3, 4, 5, 6, 7, 8)
PRESET_PARAM_A = {1: 20, 2: 40, 3: 60, 4: 70, 5: -10, 6: 15, 7: -25, 8: 8}
PRESET_PARAM_B = {1: 100, 2: 110, 3: 20, 4: 30, 5: 30, 6: -30, 7: 20, 8: -8}


def store_expect(s: Session, pattern: str, label: str) -> re.Match:
    """断言当前回显匹配 pattern；不匹配抛 InjectError（固件缺命令/回显改名时不得
    静默通过，RED 阶段就是这条路径先炸）。"""
    m = re.search(pattern, s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"{label}: 回显缺少 /{pattern}/（响应 {s.last.strip()!r}）")
    s.ok(label)
    return m


def store_cmd(s: Session, cmd: str, pattern: str, label: str = "") -> re.Match:
    s.cmd(cmd)
    return store_expect(s, pattern, label or cmd)


def proj_erase(s: Session, slot: int, label: str) -> None:
    """`STORE PROJ ERASE n`：空槽现在回 `STORE ERR empty`（上游 `EMPTY SECTION`：槽本来就空，
    不写 flash），非空才 `PROJ n ERASED`。两种回显都表示「结束时该槽为空」——调用方仍用
    LIST/FIELDS 断言终态。"""
    s.cmd(f"STORE PROJ ERASE {slot}")
    if re.search(rf"^PROJ {slot} ERASED\r?$", s.last, re.MULTILINE):
        s.ok(label)
        return
    if re.search(r"^STORE ERR empty\r?$", s.last, re.MULTILINE):
        s.ok(label + "（空槽：上游 EMPTY SECTION，未写 flash）")
        return
    raise InjectError(f"{label}: 回显缺少 ERASED/STORE ERR empty（响应 {s.last.strip()!r}）")


def proj_slot_state(s: Session, slot: int) -> int:
    """`STORE PROJ HASH <slot>`：空槽回 -1，否则 RAM 槽的哈希。"""
    s.cmd(f"STORE PROJ HASH {slot}")
    if re.search(r"^STORE ERR empty\r?$", s.last, re.MULTILINE):
        return -1
    m = re.search(rf"^PROJ {slot} HASH=([0-9A-F]{{8}})\r?$", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"STORE PROJ HASH {slot}: 回显缺少哈希（响应 {s.last.strip()!r}）")
    return int(m.group(1), 16)


def session_once(s: Session, key: str, produce, tag: str):
    """跨 ScenarioRestart **只求值一次**的快照：首轮调用执行 produce() 并记在 Session 上，
    截屏复位后的重跑直接回第一轮的值（重跑时设备已复位，此刻读到的可能已是场景改过的
    状态）。"""
    if key not in s.snapshots:
        s.snapshots[key] = produce()
    else:
        s.ser.note(f"{tag} 重跑：沿用第一轮的快照")
    return s.snapshots[key]


def proj_snapshot_open(s: Session, name: str, slot: int, tag: str) -> tuple:
    """工作工程快照的**开括号**：把当前工作工程存进诊断槽，返回 (hash0, 槽入口是否为空)。

    **基线跨 ScenarioRestart 保持**（终审 C-I1）：截屏传输失败 ⇒ 设备复位 ⇒ 场景从头重跑，
    本函数被第二次调到。复位不擦 flash——槽里已经是第一轮的快照；旧实现在重跑时看到
    「槽非空」就再 SAVE 一次，快照被复位后的状态覆盖，收口 LOAD 还原的不再是入口的工作
    工程，而场景照样 exit 0。现在：基线记在 Session 上，重跑**不再 SAVE**，只核对槽里仍是
    快照（`STORE PROJ HASH`）。
    - 相等 ⇒ 沿用第一轮的基线；
    - 入口为空且槽现在仍空 ⇒ 第一轮的 SAVE 根本没发生，补存一次不覆盖任何东西；
    - 其它（槽被改写 / 第一轮 SAVE 未落盘而槽里是别的工程）⇒ InjectError 终止场景（非零
      退出），不再拿一个来历不明的槽去「还原」。
    """
    base = s.snapshots.get(name)
    if base is not None:
        hash0, was_empty = base
        cur = proj_slot_state(s, slot)
        if cur == hash0:
            s.ok(f"{tag} 重跑：诊断槽 {slot} 仍是第一轮的快照 hash={hash0:08X}（不再 SAVE）")
            return hash0, was_empty
        if was_empty and cur < 0:
            hash0 = live_hash(s)
            store_cmd(s, f"STORE PROJ SAVE {slot}", rf"^PROJ {slot} SAVED hash={hash0:08X}\r?$",
                      f"{tag} 重跑：第一轮的快照未落盘，补存")
            s.snapshots[name] = (hash0, True)
            return hash0, True
        got = "empty" if cur < 0 else f"hash={cur:08X}"
        raise InjectError(
            f"{tag} 重跑后诊断槽 {slot} 不是工作工程快照（槽 {got}，快照 hash={hash0:08X}）："
            f"快照已被改写，无法还原工作工程——终止场景。设备 RAM 里的工作工程可能停在场景"
            f"中途态；若期间没有落进 autosave 窗口，硬复位即回到最近一次 autosave 副本")
    empty = proj_slot_state(s, slot) < 0
    if not empty:
        s.ser.note(f"{tag} 诊断槽 {slot} 入口非空（用户工程？）：被工作工程快照覆盖，收口不擦")
    hash0 = live_hash(s)
    s.snapshots[name] = (hash0, empty)
    store_cmd(s, f"STORE PROJ SAVE {slot}", rf"^PROJ {slot} SAVED hash={hash0:08X}\r?$",
              f"{tag} 工作工程快照 → 诊断槽 {slot}（hash = LIVEHASH）")
    return hash0, empty


def proj_snapshot_load(s: Session, name: str, slot: int, tag: str) -> int:
    """LOAD 前核对诊断槽仍是指名快照；身份不符时拒绝载入并保留现场。"""
    hash0 = s.snapshots[name][0]
    cur = proj_slot_state(s, slot)
    if cur != hash0:
        got = "empty" if cur < 0 else f"hash={cur:08X}"
        raise InjectError(
            f"{tag}：诊断槽 {slot} 不是工作工程快照（槽 {got}，快照 hash={hash0:08X}）——"
            f"不 LOAD 来历不明的内容，终止场景")
    store_cmd(s, f"STORE PROJ LOAD {slot}", rf"^PROJ {slot} LOADED hash={hash0:08X}\r?$",
              f"{tag} LOAD {slot}（工作工程快照）")
    return hash0


def proj_snapshot_close(s: Session, name: str, slot: int, tag: str, erase=None) -> None:
    """工作工程快照的**闭括号**（与 proj_snapshot_open 成对）：槽必须仍是快照（否则
    InjectError 终止）→ LOAD → LIVEHASH 逐位等于快照（断言）→ 仅相等才允许擦槽；不等保槽并报错。
    erase：None = 入口为空才擦（非空入口的槽留着快照，transport ⑩g 等）；
    True = 无条件擦（调用方之后还要用这个槽或断言它为空，params ⑪）。"""
    hash0, was_empty = s.snapshots[name]
    proj_snapshot_load(s, name, slot, f"{tag} 收口")
    hash1 = live_hash(s)
    (s.ok if hash1 == hash0 else s.fail)(
        f"{tag} 收口后 LIVEHASH {hash1:08X} == 入口 {hash0:08X}（工作工程逐位还原）")
    if hash1 != hash0:
        raise InjectError(
            f"{tag} 收口后 LIVEHASH {hash1:08X} != 入口 {hash0:08X}：工作工程已被改变；"
            f"已知良好快照仍保存在诊断槽 {slot}，不会擦除。可发 STORE PROJ LOAD {slot} 恢复")
    if erase or (erase is None and was_empty):
        proj_erase(s, slot, f"{tag} 收口擦诊断槽 {slot}")
    del s.snapshots[name]


def store_hash(s: Session, cmd: str, pattern: str, label: str = "") -> int:
    return int(store_cmd(s, cmd, pattern, label).group(1), 16)


def store_bpm(s: Session) -> int:
    s.cmd("STATE SNAP")
    return s.snap_int(r"STATE SNAP global bpm=(-?\d+)")


def store_bpm_settled(s: Session, want: int, timeout: float = 1.0, step: float = 0.05) -> bool:
    """`PROJ LOAD` 之后等 AppState 的 g[] 投影对齐：LOAD 直接写引擎，`STATE SNAP` 读的是
    状态层每 30ms 同步一次的投影——不能假定命令返回时已经过了下一拍。轮询到 want 或超时
    （超时返回 False，由调用方判失败）。"""
    deadline = time.monotonic() + timeout
    while True:
        got = store_bpm(s)
        if got == want:
            return True
        if time.monotonic() >= deadline:
            print(f"  [NOTE] STATE SNAP bpm 轮询 {timeout:.1f}s 后仍为 {got}（期望 {want}）")
            return False
        time.sleep(step)


def preset_list(s: Session) -> tuple:
    """`STORE PRESET LIST` → ({(slot): (engine, name)}, 已列出的槽号集合, (used, total))。
    枚举/计数行缺失时不报错（由调用方断言），但行数不符会被 `seen` 暴露。"""
    s.cmd("STORE PRESET LIST")
    used, seen = {}, set()
    for raw in s.last.splitlines():
        line = raw.strip()
        m = re.match(r"^PRESET (\d+) USED (\S+) (.+)$", line)
        if m:
            k = int(m.group(1))
            seen.add(k)
            used[k] = (m.group(2), m.group(3))
            continue
        m = re.match(r"^PRESET (\d+) EMPTY$", line)
        if m:
            seen.add(int(m.group(1)))
    m = re.search(r"^PRESET COUNT used=(\d+) total=(\d+)\r?$", s.last, re.MULTILINE)
    count = (int(m.group(1)), int(m.group(2))) if m else None
    return used, seen, count


def preset_params_write(s: Session, values: dict, label: str) -> dict:
    """`PARAM BATCH` 一次写 8 个参数（一次状态层批量命令）；返回**回显的 applied**
    （引擎钳位后的真值，作为后面 LOAD 的期望值）。"""
    pairs = " ".join(f"{pid} {values[pid]}" for pid in PRESET_PARAM_IDS)
    s.cmd(f"PARAM BATCH {pairs}")
    applied = {int(m.group(1)): int(m.group(2)) for m in
               re.finditer(r"id=(\d+) value=-?\d+ applied=(-?\d+)", s.last)}
    if set(applied) != set(PRESET_PARAM_IDS):
        raise InjectError(f"{label}: PARAM BATCH 回显缺参数（{s.last!r}）")
    s.ok(f"{label}: applied={[applied[pid] for pid in PRESET_PARAM_IDS]}")
    return applied


def preset_params_read(s: Session) -> dict:
    """`PARAM <id>` 只读回读 8 个参数的引擎真值（不走状态层投影，无需等 30ms 拍）。"""
    out = {}
    for pid in PRESET_PARAM_IDS:
        s.cmd(f"PARAM {pid}")
        out[pid] = param_value(s, "value")
    return out


# ---- 换引擎/预置 = 换声音（上游 apply_preset_to/set_engine_of 移植，Task 5） ----
# `ENG PRESET <k> <engine> <preset>` 打印 71 行 `P<id>=<v>`：同一「当前 p[] + 引擎 +
# 预置」的**纯写值向量**（无副作用：不改引擎/预置、不触发 panic）。`ENG TRACK` 应用后
# 逐项读回引擎真值（`PARAM <id>` 只读、不经状态层投影）必须与它 71/71 相同——这正是
# 旧 `sloop_core_track` 的缺陷面（只写 eng_req/preset 索引，音频路径读的 p[] 不变）。
ENG_PARAM_COUNT = 71
ENG_P_LEVEL = 0   # P_LEVEL：混音（上游 param_kept，载入声音不覆盖）
ENG_P_MUTE = 40   # P_MUTE：静音（⑪d 用，走上游 trk_silent() 的可听路径）
ENG_P_ATK = 1     # P_ATK：包络（预置覆盖）
ENG_P_SLEN = 29   # P_SLEN：图案参数（param_kept，载入声音不覆盖）
ENG_P_E0 = 63     # P_E0..P_E7：引擎槽
# 与 ENG SNAP 的默认值同源（TP[] 表：LEVEL 104、LEN 16）；⑩ 收口时还原，后续用例
# 的归一基线不受本节影响。
ENG_LEVEL_DEF = 104
ENG_SLEN_DEF = 16

# ---- 独立 oracle（评审 R17）：硬编码的上游表字面量，不来自固件 ---------------------
# 71/71 的「ENG PRESET 期望向量 vs ENG TRACK 之后的 p[]」两步都走固件的 preset_values，
# 写值实现内部的错会被同时复制到期望与实际两边、门禁全盲。下面两组期望值直接抄自
# vendored 上游表（只读参考，不改 third_party/），用于独立的硬编码判等。
#
# 参数 id = 上游 core.h 的 P_* 枚举（与 ENG DESC/PARAM 同口径）：
#   1 ATK, 2 DEC, 3 SUS, 4 REL, 5 ED_FLT, 6 ED_PIT, 8 ED_FX, 9 LRATE, 16 LD_AMP,
#   28 TRANS, 33 DIST, 34 CHOR, 35 DLY, 36 REV, 37 VOICE, 38 GLIDE, 41 GLMODE,
#   63..70 P_E0..P_E7。V_POLY=0 / V_LEGATO=2（core.h:14）。
#
# A) 引擎 1（DIGITAL）预置 0 "RHODES"——third_party/sloop-fm1/firmware/src/eng_digital.c:117：
#    e[] = {4, 1, 1, 14, 26, 35, 0, 0}；env = {0, 85, 35, 55}；fenv = 0；mono = 0（→ V_POLY）；
#    FX(0, 30, 12, 26) → fx[] 存 +1，写值时 -1 ⇒ DIST/CHOR/DLY/REV = 0/30/12/26；
#    XP(P_LD_AMP+1, 26, P_LRATE+1, 84) ⇒ LD_AMP=26、LRATE=84；
#    P_ED_FX = preset_trim(1, 0) = PRESET_TRIM[1][0] = 23（third_party/.../preset_trim.h）。
DIGITAL_RHODES_ORACLE = {
    63: 4, 64: 1, 65: 1, 66: 14, 67: 26, 68: 35, 69: 0, 70: 0,   # e[]（eng_digital.c:117）
    1: 0, 2: 85, 3: 35, 4: 55,                                    # env[0..3]（同上）
    5: 0, 8: 23, 37: 0,                                          # fenv / PRESET_TRIM[1][0] / mono→V_POLY
    33: 0, 34: 30, 35: 12, 36: 26,                               # FX(0,30,12,26)
    9: 84, 16: 26,                                               # XP(P_LRATE,84, P_LD_AMP,26)
}
# B) 引擎 0（ANALOG）预置 0 "808 BOOM"——third_party/sloop-fm1/firmware/src/eng_analog.c:128：
#    e[] = {3, 0, 0, 0, 127, 0, 48, 0}；env = {0, 112, 0, 52}；fenv = 0；mono = 1（→ V_LEGATO）；
#    FX(0, 0, 0, 0)：表里存 +1（即 1）⇒ 写值时 -1 ⇒ 四个发送都是 0；
#    XP(P_GLIDE+1,59, P_GLMODE+1,1, P_ED_PIT+1,18, P_TRANS+1,-24)；
#    P_ED_FX = preset_trim(0, 0) = PRESET_TRIM[0][0] = -9（third_party/.../preset_trim.h）。
ANALOG_808_ORACLE = {
    63: 3, 64: 0, 65: 0, 66: 0, 67: 127, 68: 0, 69: 48, 70: 0,   # e[]（eng_analog.c:128）
    1: 0, 2: 112, 3: 0, 4: 52,                                   # env[0..3]（同上）
    5: 0, 8: -9, 37: 2,                                          # fenv / PRESET_TRIM[0][0] / mono→V_LEGATO
    33: 0, 34: 0, 35: 0, 36: 0,                                  # FX(0,0,0,0)
    6: 18, 28: -24, 38: 59, 41: 1,                               # XP(P_ED_PIT,18, P_TRANS,-24, P_GLIDE,59, P_GLMODE,1)
}


def eng_param_vector(s: Session) -> dict:
    """选中轨的 71 个参数（引擎真值）。`PARAM <id>` 只读回显，cmd_fast 往返 ~1ms。"""
    out = {}
    for pid in range(ENG_PARAM_COUNT):
        s.cmd_fast(f"PARAM {pid}")
        out[pid] = param_value(s, "value")
    return out


def eng_preset_vector(s: Session, track: int, engine: int, preset: int) -> dict:
    """`ENG PRESET` → 期望向量（71 行 `P<id>=<v>`）。缺行/缺命令直接 InjectError
    （RED 阶段固件还没有该命令，就在这里失败，不得静默通过）。"""
    s.cmd(f"ENG PRESET {track} {engine} {preset}")
    vec = {int(m.group(1)): int(m.group(2))
           for m in re.finditer(r"^P(\d+)=(-?\d+)\r?$", s.last, re.MULTILINE)}
    if set(vec) != set(range(ENG_PARAM_COUNT)):
        raise InjectError(f"ENG PRESET {track} {engine} {preset}: 回显 {len(vec)}/"
                          f"{ENG_PARAM_COUNT} 项（{s.last!r}）")
    return vec


def eng_vector_expect(s: Session, expected: dict, actual: dict, label: str) -> None:
    bad = [(pid, expected[pid], actual[pid]) for pid in sorted(expected)
           if expected[pid] != actual[pid]]
    if bad:
        s.fail(f"{label}: {len(bad)}/{ENG_PARAM_COUNT} 项不符"
               f"（id 期望/实得：{bad[:8]}）")
    else:
        s.ok(f"{label}: {ENG_PARAM_COUNT}/{ENG_PARAM_COUNT} 项一致")


def eng_oracle_expect(s: Session, oracle: dict, actual: dict, label: str) -> None:
    """独立 oracle（评审 R17）：期望值是**硬编码的上游表字面量**，不经过固件的
    `preset_values`/`ENG PRESET`——否则「预览 vs 应用」的 71/71 只是同一份实现自己
    和自己比，写值实现内部的错会被同时复制到两边。每组 oracle 的来源见调用点的注释。"""
    bad = [(pid, want, actual[pid]) for pid, want in sorted(oracle.items())
           if actual[pid] != want]
    if bad:
        s.fail(f"{label}: {len(bad)}/{len(oracle)} 项与上游表不符"
               f"（id 上游/实得：{bad}）")
    else:
        s.ok(f"{label}: {len(oracle)}/{len(oracle)} 项与上游表一致（{sorted(oracle)}）")


def eng_voices_poll(s: Session, want: int, track: int = 0, timeout: float = 1.0) -> int:
    """轮询 `ENG SNAP` 的 trk 行 `voices=<n>`（引擎真值：该轨 active 的话音数）。
    回到 want 或超时即返回当前值（由调用方判定）。"""
    deadline = time.monotonic() + timeout
    while True:
        s.cmd_fast("ENG SNAP")
        m = re.search(rf"^ENG SNAP trk k={track} .* voices=(\d+)\r?$", s.last, re.MULTILINE)
        if m is None:
            raise InjectError(f"ENG SNAP trk k={track} 回显缺 voices=（{s.last!r}）")
        got = int(m.group(1))
        if got == want or time.monotonic() >= deadline:
            return got
        time.sleep(0.02)


def run_store_engine(s: Session) -> None:
    """⑩ 换引擎/预置 = 换声音（`sloop_core_track` 的缺陷：只写索引、p[] 不变）。

    放在 ⓪ 归一之后最先跑：RED 阶段（旧固件无 `ENG PRESET`）快速失败，不拖整套场景。

    ① 归一 `ENG TRACK 0 0 0` → 写混音/图案参数（P_LEVEL=90、P_SLEN=12）→
       `ENG PRESET 0 2 1` 取期望向量 → `ENG TRACK 0 2 1` ⇒ 71/71 一致；且
       P_LEVEL/P_SLEN 保持（上游 param_kept：混音与图案不随声音走）；
    ② 换引擎 `ENG TRACK 0 1 0` ⇒ 71/71 与「引擎 1 预置 0」的期望向量一致，P_E0..P_E7
       取**预置写值**（不是 `ENG DESC` 的 edit[] def：DIGITAL RHODES 的 ALG=4 覆盖 def 0
       ——上游 apply_preset_to 先写默认、再用预置的 e[] 覆盖）；
    ③ 独立 oracle（评审 R17）：上面 71/71 的两边都来自固件的 `preset_values`，实现内部的
       错会被同时复制；故另用**硬编码上游表字面量**判等（DIGITAL RHODES/ANALOG 808 BOOM，
       来源见 `DIGITAL_RHODES_ORACLE`/`ANALOG_808_ORACLE` 的注释）；
    ④ panic：按住一个键（`KEY 0x42 down` = 低八度行 C）⇒ `ENG SNAP` voices≥1；换预置后
       挂音在 ≤1s 内释放（voices=0），`STATE SNAP playing` 不变；
    ⑤ project_load 的两条 fallback（评审 R18，`STORE PROJ SYNTH fmt1|foreign`）：格式 1
       的 `preset == 0xFF` 轨取默认声音 + steps_clear、未知引擎的轨走 `proj_foreign_parts`
       （图案保留）——诊断槽 3，破坏性，收口 ERASE。

    ⑩ 的起点来自开机恢复的 autosave（原 DI-23，已按此思路收口）：选中轨的 `P_MUTE` 与
    轨 1 的步表是 `param_kept`/工程的一部分，人工改过设备或在别的注入场景之后直接跑会让
    ④ 的 `voices≥1` 与 ⑤ 的绝对 `steps=1` 假红。故本段①显式写 `P_MUTE=0`（④ 的发声
    前提），⑤ 先把轨 1 的步 5 清空、再保证一个非 5 的步，foreign 的步数期望 = 同轮
    `fmt1` 捕获的轨 1 步数 + 1（只多出 diagnostic 自己放的步 5）。
    """
    s.ser.note("⑩ 换引擎/预置 = 换声音：ENG PRESET 期望向量 vs ENG TRACK 应用后的 p[]")
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "⑩ 归一 engine=0 preset=0（ANALOG）")
    # 原 DI-23：P_MUTE 是 param_kept（换引擎/预置都不覆盖），autosave 恢复后可能仍置位；
    # ④ 的「按住键 ⇒ voices≥1」需要选中轨未静音。显式清零，不依赖历史。
    s.cmd("PARAM 40 0")
    s.expect(r"PARAM track=0 id=40 value=0 applied=0", "⑩ 归一 P_MUTE=0（原 DI-23：④ 的发声前提）")

    # 评审 minor 1：诊断冻结时 `ENG PRESET` 必须明确拒绝，不得打印零向量（否则注入侧
    # 会把「全零」当成合法期望值）。冻结用 `ENG FREEZE on`（与 `ENG SELFTEST` 内部同一
    # 入口；`UI QUIESCE` 只停 UI 定时器/输入，不冻结引擎读写，故测不到这条路径）。
    s.ser.note("⑩0 冻结态 ENG PRESET → ENG PRESET ERR frozen（不打印 P<id>= 行）")
    s.cmd("ENG FREEZE on")
    s.expect(r"^ENG FREEZE on\r?$", "⑩ ENG FREEZE on（诊断冻结）")
    s.cmd("ENG PRESET 0 2 1")
    s.expect(r"^ENG PRESET ERR frozen\r?$", "⑩ 冻结态 ENG PRESET → ERR frozen")
    (s.fail if re.search(r"^P\d+=-?\d+", s.last, re.MULTILINE) else s.ok)(
        "⑩ 冻结态没有打印任何 P<id>=<v>（零向量不得被当成期望）")
    s.cmd("ENG FREEZE off")
    s.expect(r"^ENG FREEZE off\r?$", "⑩ ENG FREEZE off（恢复）")
    s.cmd("ENG PRESET 0 2 1")
    s.expect(r"^ENG PRESET k=0 engine=2 preset=1\r?$", "⑩ 解冻后 ENG PRESET 恢复出向量")

    s.cmd(f"PARAM {ENG_P_LEVEL} 90")
    s.expect(rf"PARAM track=0 id={ENG_P_LEVEL} value=90 applied=90", "⑩ P_LEVEL=90（混音）")
    s.cmd(f"PARAM {ENG_P_SLEN} 12")
    s.expect(rf"PARAM track=0 id={ENG_P_SLEN} value=12 applied=12", "⑩ P_SLEN=12（图案）")

    s.ser.note("⑩a ENG PRESET 0 2 1（期望向量）→ ENG TRACK 0 2 1（应用）→ 71/71")
    expected = eng_preset_vector(s, 0, 2, 1)
    s.ok(f"⑩ ENG PRESET 0 2 1：{len(expected)}/71 项")
    s.cmd("ENG TRACK 0 2 1")
    s.expect(r"ENG TRACK k=0 engine=2 preset=1 OK", "⑩ ENG TRACK 0 2 1")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=2 preset=1 ", "⑩ ENG SNAP engine=2 preset=1")
    actual = eng_param_vector(s)
    eng_vector_expect(s, expected, actual, "⑩ ENG TRACK 0 2 1 的 p[] == ENG PRESET 向量")
    (s.ok if actual[ENG_P_LEVEL] == 90 else s.fail)(
        f"⑩ 换预置后 P_LEVEL={actual[ENG_P_LEVEL]}（混音保留 90）")
    (s.ok if actual[ENG_P_SLEN] == 12 else s.fail)(
        f"⑩ 换预置后 P_SLEN={actual[ENG_P_SLEN]}（图案参数保留 12）")

    s.ser.note("⑩b 换引擎 ENG TRACK 0 1 0（引擎 1 预置 0）→ 71/71")
    expected = eng_preset_vector(s, 0, 1, 0)
    s.cmd("ENG TRACK 0 1 0")
    s.expect(r"ENG TRACK k=0 engine=1 preset=0 OK", "⑩ ENG TRACK 0 1 0（换引擎）")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=1 preset=0 ", "⑩ ENG SNAP engine=1 preset=0")
    actual = eng_param_vector(s)
    eng_vector_expect(s, expected, actual, "⑩ 换引擎后的 p[] == ENG PRESET 0 1 0 向量")
    (s.ok if actual[ENG_P_ATK] == expected[ENG_P_ATK] else s.fail)(
        f"⑩ P_ATK={actual[ENG_P_ATK]} == 新引擎预置的 ATK {expected[ENG_P_ATK]}"
        "（包络随声音走）")
    engine_slots = [actual[ENG_P_E0 + i] for i in range(8)]
    expected_slots = [expected[ENG_P_E0 + i] for i in range(8)]
    (s.ok if engine_slots == expected_slots else s.fail)(
        f"⑩ P_E0..P_E7={engine_slots} 由新引擎的预置写值覆盖（期望 {expected_slots}）")
    # R17：独立 oracle（硬编码上游表字面量，不经过 preset_values）——写值实现内部的错
    # 不会被「预览 vs 应用」同时复制，这一组必须炸。
    eng_oracle_expect(s, DIGITAL_RHODES_ORACLE, actual,
                      "⑩ R17 oracle：引擎 1 预置 0 = DIGITAL RHODES（eng_digital.c:117 + preset_trim.h）")

    s.ser.note("⑩b2 独立 oracle 2：ENG TRACK 0 0 0 → ANALOG 808 BOOM（eng_analog.c:128）")
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "⑩ ENG TRACK 0 0 0（回 ANALOG）")
    actual = eng_param_vector(s)
    eng_oracle_expect(s, ANALOG_808_ORACLE, actual,
                      "⑩ R17 oracle：引擎 0 预置 0 = ANALOG 808 BOOM（eng_analog.c:128 + preset_trim.h）")

    s.ser.note("⑩c panic：按住 C（KEY 0x42 down）→ 换预置 ⇒ 挂音释放、playing 不变")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=0 preset=0 ", "⑩ panic 基线 engine=0 preset=0")
    s.cmd("ENG AUDIO")
    s.expect(r"ENG AUDIO streaming=1", "⑩ ENG AUDIO streaming=1（panic 由渲染块消费）")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d+)", 0, "⑩ STATE SNAP playing=0（基线）")
    s.cmd("KEY 0x42 down")
    s.expect(r"KEY 0x42 down", "⑩ KEY 0x42 down（按住 C）")
    v = eng_voices_poll(s, 1)
    (s.ok if v >= 1 else s.fail)(f"⑩ 按住一个键后 voices={v}（≥1 = 确实在发声）")
    s.cmd("ENG TRACK 0 2 1")
    s.expect(r"ENG TRACK k=0 engine=2 preset=1 OK", "⑩ 发声时换预置 ENG TRACK 0 2 1")
    v = eng_voices_poll(s, 0)
    (s.ok if v == 0 else s.fail)(f"⑩ 换预置后 voices={v}（panic 路径：挂音已释放）")
    s.cmd("KEY 0x42 up")
    s.expect(r"KEY 0x42 up", "⑩ KEY 0x42 up（收口）")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d+)", 0, "⑩ STATE SNAP playing=0（换预置不动走带）")

    s.ser.note("⑩d 收口：还原混音/图案参数（后续用例的归一基线不受本节影响）")
    s.cmd(f"PARAM {ENG_P_LEVEL} {ENG_LEVEL_DEF}")
    s.expect(rf"PARAM track=0 id={ENG_P_LEVEL} value={ENG_LEVEL_DEF} applied={ENG_LEVEL_DEF}",
             "⑩ P_LEVEL 回默认")
    s.cmd(f"PARAM {ENG_P_SLEN} {ENG_SLEN_DEF}")
    s.expect(rf"PARAM track=0 id={ENG_P_SLEN} value={ENG_SLEN_DEF} applied={ENG_SLEN_DEF}",
             "⑩ P_SLEN 回默认")

    # R18：project_load 的两条 fallback（真机上原本不可达）经诊断命令 `STORE PROJ SYNTH`
    # 触发。命令以当前引擎状态捕获工程 → 改写出要验的边界 → 存到**诊断槽 3**（破坏性，
    # 槽 0–2 不碰）→ 清 RAM 槽强制 flash 回落（proj_import）→ 公共 LOAD → 回读。
    # 回显每轨 engine/preset/steps/atk/e0；期望值指向上游 project.c 的语义：
    #   ① fmt1：格式 1 的 `preset == 0xFF` 轨取 `TRK_DEF[k][1]` 默认声音 + steps_clear
    #      （project.c:663-667）——工程里的 P_ATK=99/WAVE=99/1 个步都必须被换成
    #      ANALOG 808 BOOM（engine 0 preset 0、atk 0、e0 3）且步清空；
    #   ② foreign：引擎号 ≥ NENGINES 的轨改回默认声音（project.c:639-647 的
    #      proj_foreign_parts，TRK_DEF[1] = DIGITAL/RHODES）——engine 1 preset 0、
    #      atk 0、e0 4（RHODES 的 ALG），而它的图案保留（steps 1）。
    # 场景假设（原 DI-23）：⑩ 的起点来自 autosave 恢复的历史，轨 1 的图案步数不可假定；
    # 且 `STORE PROJ SYNTH foreign` 自己会在轨 1 的**步 5** 补一个音（diagnostic 的构造），
    # fmt1 不碰轨 1。故先把「步 5 空 + 另有一个非 5 的步」造好：foreign 的步数必须恰为
    # fmt1 同轮捕获的轨 1 步数 +1（图案保留 + 只多了诊断自己放的那个音）。
    s.ser.note("⑩e0 轨 1 图案归一：步 5 空、步 6 有音（foreign 的 +1 步可预测）")
    select_track(s, 1)
    ensure_window(s, 0, 16)
    if step_fields(s, 1, 5)[0] != 0:
        toggle_step(s, 1, 5, "⑩e0 清空轨 1 步 5")
    (s.ok if step_fields(s, 1, 5)[0] == 0 else s.fail)("⑩e0 轨 1 步 5 为空（foreign 的 +1 可预测）")
    if step_fields(s, 1, 6)[0] == 0:
        toggle_step(s, 1, 6, "⑩e0 建轨 1 步 6（图案判别力）")
    (s.ok if step_fields(s, 1, 6)[0] != 0 else s.fail)(
        "⑩e0 轨 1 步 6 有音（步数 ≥1，清空型错误会被抓到）")
    select_track(s, 0)

    s.ser.note("⑩e R18 fmt1：preset==0xFF 的轨取默认声音 + steps_clear（诊断槽 3，破坏性）")
    store_cmd(s, "STORE PROJ SYNTH fmt1", r"^PROJ 3 SYNTH case=fmt1 OK\r?$",
              "⑩e SYNTH fmt1")
    store_expect(s, r"^PROJ 3 SYNTH case=fmt1 trk k=0 engine=0 preset=0 steps=0 atk=0 e0=3\r?$",
                 "⑩e 轨 0：默认声音 ANALOG 808 BOOM（e0=3）+ 工程里的 99 被覆盖 + 步清空")
    store_expect(s, r"^PROJ 3 SYNTH case=fmt1 trk k=1 engine=1 preset=1 ",
                 "⑩e 轨 1：不带 0xFF ⇒ 保留工程里的 engine/preset（1/1）")
    m = re.search(r"^PROJ 3 SYNTH case=fmt1 trk k=1 .*?steps=(\d+)", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"⑩e 缺少轨 1 的 steps 字段（无法相对比较）：{s.last[-300:]!r}")
    track1_steps = int(m.group(1))
    (s.ok if track1_steps >= 1 else s.fail)(
        f"⑩ 轨 1 的捕获含 {track1_steps} 步（≥1 = 图案保留断言有判别力）")

    s.ser.note("⑩f R18 foreign：引擎号 ≥ NENGINES 的轨走 proj_foreign_parts（图案保留）")
    store_cmd(s, "STORE PROJ SYNTH foreign", r"^PROJ 3 SYNTH case=foreign OK\r?$",
              "⑩f SYNTH foreign")
    store_expect(s,
                 rf"^PROJ 3 SYNTH case=foreign trk k=1 engine=1 preset=0 "
                 rf"steps={track1_steps + 1} atk=0 e0=4\r?$",
                 f"⑩f 轨 1：未知引擎 → DIGITAL RHODES（engine 1 preset 0、e0=4）、"
                 f"图案保留（steps={track1_steps} → {track1_steps + 1}：只多了诊断放的步 5）")
    store_expect(s, r"^PROJ 3 SYNTH case=foreign trk k=0 engine=0 preset=0 ",
                 "⑩f 轨 0：不受 foreign 分支影响（engine/preset 保持 0/0）")
    proj_erase(s, 3, "⑩f 收口 ERASE 3（诊断槽）")


# ---- 自动存档与上电恢复（上游 autosave_tick/autosave_resume，Task 6） ----
# console 契约（main/console.c）：
#   STORE STATS  -> 行尾 "autosave=<0|1> autosave_hash=XXXXXXXX autosave_writes=n"
#   STORE AUTO ON|OFF -> "STORE AUTO on" / "STORE AUTO off"（诊断开关，默认 on）
# 上游门限原值：无输入 ≥2.5s（AUTOSAVE_IDLE）、两次写间隔 ≥20s（AUTOSAVE_GAP）、
# 停走带且无发声（audio_quiet）、捕获 hash 与上次不同才写；tick 1s 一拍。
AUTOSAVE_IDLE_S = 2.5
AUTOSAVE_GAP_S = 20.0
AUTOSAVE_STEP_TRACK = 0
AUTOSAVE_STEP_COL = 5    # 窗口 0..16 内的绝对步 5（轨 0）：「步表随工程恢复」的判据


def autosave_fields(s: Session) -> dict:
    """`STORE STATS` 的自动存档三项。缺字段（旧固件）抛 InjectError——RED 阶段在这里炸。"""
    s.cmd("STORE STATS")
    m = re.search(r"^STORE STATS .*autosave=(\d) autosave_hash=" + STORE_HASH8 +
                  r" autosave_writes=(\d+)(?:\s[^\r\n]*)?\r?$", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(
            "STORE STATS: 缺少 autosave=…/autosave_hash=…/autosave_writes=… 字段"
            f"（{s.last.strip()!r}）")
    return {"on": int(m.group(1)), "hash": int(m.group(2), 16), "writes": int(m.group(3))}


def autosave_wait_writes(s: Session, want: int, timeout: float, label: str) -> float:
    """轮询到 `autosave_writes == want`，返回实测耗时（秒）；超时判失败并返回耗时。
    轮询只发 `STORE STATS`（不产生输入活动、不改引擎），每 0.5s 一次。"""
    t0 = time.monotonic()
    while True:
        got = autosave_fields(s)
        elapsed = time.monotonic() - t0
        if got["writes"] == want:
            s.ok(f"{label}：{elapsed:.1f}s 后 autosave_writes={want}")
            return elapsed
        if got["writes"] > want:
            s.fail(f"{label}：autosave_writes 超出期望（实得 {got['writes']}，期望 {want}）")
            return elapsed
        if elapsed >= timeout:
            s.fail(f"{label}：{timeout:.1f}s 内 autosave_writes 未到 {want}"
                   f"（实得 {got['writes']}）")
            return elapsed
        time.sleep(0.5)


def autosave_no_write(s: Session, writes: int, wait: float, label: str) -> None:
    """等 wait 秒再读计数：不得变化（不该写的时候一个字节都不写）。"""
    time.sleep(wait)
    got = autosave_fields(s)
    (s.ok if got["writes"] == writes else s.fail)(
        f"{label}（{wait:.1f}s 后 autosave_writes={got['writes']}，期望仍 {writes}）")


def autosave_bump_bpm(s: Session, prefer: int) -> int:
    """改全局 BPM 到一个**与当前不同**的值（同一状态不会触发写，hash 相同就测不出东西）。
    返回落地值。PARAM GLOBAL 经状态层 → 引擎，同时算一次输入活动（重置 idle 计时）。"""
    cur = store_bpm(s)
    want = prefer if cur != prefer else (prefer + 7 if prefer + 7 <= 240 else prefer - 7)
    store_cmd(s, f"PARAM GLOBAL 0 {want}", rf"^PARAM GLOBAL id=0 value={want} applied={want} ",
              f"BPM {cur} → {want}")
    (s.ok if store_bpm_settled(s, want) else s.fail)(f"STATE SNAP bpm={want}（改值生效）")
    return want


def step_fields(s: Session, track: int, idx: int) -> tuple:
    """`ENG STEP` 的 (n, note 列表, vel, time)：步表的逐字段判据。"""
    s.cmd(f"ENG STEP {track} {idx}")
    m = re.search(r"^ENG STEP k=(\d+) i=(\d+) n=(\d+) note=([\d,]+) vel=(\d+) time=(\d+)",
                  s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"ENG STEP: 回显不匹配（{s.last.strip()!r}）")
    return (int(m.group(3)), m.group(4), int(m.group(5)), int(m.group(6)))


def ensure_step_note(s: Session, track: int, col: int) -> tuple:
    """保证轨 track 的绝对步 col 有音（幂等：先读，空才经 `SEQ APPLY TOGGLE` 建）。
    返回落地后的步字段，供复位前后逐字段比较。"""
    st = step_fields(s, track, col)
    if st[0] == 0:
        toggle_step(s, track, col, f"开步 ({track},{col}) 建音")
        st = step_fields(s, track, col)
    (s.ok if st[0] >= 1 else s.fail)(f"轨 {track} 绝对步 {col} 有音（n={st[0]} note={st[1]}）")
    return st


def ensure_silent_tracks(s: Session) -> list:
    """让**播放中**没有音符发声（⑪d 的前提），且**不破坏用户工程**：把三条合成轨的
    `P_MUTE` 置 1（走上游 `trk_silent()`：播放触发不分配 voice）；返回原值，由
    `restore_mutes()` 还原。

    为什么需要：⑪d 要证明「只有 `song.playing` 能拦住写入」。若播放期间有音符在响，
    `audio_quiet()` 也会拦住同一个写——把 playing 门删掉，断言照样绿（评审 R23 的同一类
    问题）。静音后窗口内 `voices` 恒 0，⑪d 前后各采样一次 `ENG SNAP voices` 作前提断言，
    发声门则交给 ⑪e（走带已停、按住一个键）单独隔离。

    早先的写法是缩 pattern（P_SLEN=1）并清步 0——只恢复了 P_SLEN，被清掉的步没恢复，
    场景因此不幂等（同一设备连跑两轮会丢用户的步）。静音不需要动图案。"""
    saved = []
    for k in range(3):
        select_track(s, k)
        s.cmd(f"PARAM {ENG_P_MUTE}")
        m = re.search(rf"PARAM track={k} id={ENG_P_MUTE} value=(\d+)", s.last)
        if m is None:
            raise InjectError(f"⑪d 读不到轨 {k} 的 P_MUTE：{s.last[-200:]!r}")
        saved.append(int(m.group(1)))
        if saved[-1] != 1:
            store_cmd(s, f"PARAM {ENG_P_MUTE} 1",
                      rf"^PARAM track={k} id={ENG_P_MUTE} value=1 applied=1 ",
                      f"⑪d 轨 {k} P_MUTE=1（播放不发声）")
    select_track(s, 0)
    return saved


def restore_mutes(s: Session, saved: list) -> None:
    """把 `ensure_silent_tracks()` 暂存的 P_MUTE 原值写回（幂等；调用方已停走带）。"""
    for k, v in enumerate(saved):
        select_track(s, k)
        store_cmd(s, f"PARAM {ENG_P_MUTE} {v}",
                  rf"^PARAM track={k} id={ENG_P_MUTE} value={v} applied={v} ",
                  f"⑪d 轨 {k} P_MUTE 还原 {v}")
    select_track(s, 0)


def store_early_load_probe(s: Session, timeout: float = 20.0) -> str:
    """热复位后的**早探**：console 一接受命令就发 `STORE PROJ LOAD 0`（不等 init 完成）。

    `.noinit` 的哨兵/指针跨热复位存活，而 PSRAM 堆与 HAL 的 ready（.bss）是新的；若公共
    API 只看哨兵，这一发就会拿着上一次会话的悬垂信号量取锁 → 挂死或崩溃。故这里复位后
    **不调 wait_boot**（它会等到 boot 日志不再插行、天然错过 3.0s→4.1s 的窗口），而是
    自己读串口，一看到 `sloop>` 就立刻发命令，读到「STORE 结果令牌」为止。

    返回的原始回显里含 boot 日志，调用方按 `sloop_store: ready` 的位置判断这次命令是
    落在 init 之前（窗口内）还是之后（主机侧迟到）。
    """
    s.ser.note("⑦ 早探：esptool 复位（不等提示符）→ 见到 sloop> 立即发 STORE PROJ LOAD 0")
    s.ser.close()
    try:
        shot.esptool_reset(s.port, BAUD)
    except shot.ResetError as e:
        raise InjectError(f"⑦ 早探复位失败: {e}") from None
    deadline = time.monotonic() + 5.0
    while True:  # 复位后端口可能短暂重新枚举
        try:
            s.ser = s._open()
            break
        except InjectError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.05)

    needle = (b"STORE ERR", b"PROJ 0 ")
    buf = bytearray()
    sent = False
    deadline = time.monotonic() + timeout
    s.ser.timeout = 0.05
    while time.monotonic() < deadline:
        try:
            chunk = s.ser.read(256)
        except Exception:  # 重新枚举期间读失败：稍等再试
            time.sleep(0.05)
            continue
        if chunk:
            buf.extend(chunk)
            if not sent and b"sloop>" in buf:
                s.ser.write(b"STORE PROJ LOAD 0\n")
                s.ser.flush()
                sent = True
            if sent and any(n in buf for n in needle):
                break
    s.last = buf.decode(errors="replace")
    return s.last


def store_warm_verdict(text: str):
    """解析早探回显：(在 init 之前?, 结果令牌)。令牌 = 回显里最早出现的 STORE 结果行。"""
    tokens = ("STORE ERR no_storage", "STORE ERR empty", "STORE ERR playing",
              "STORE ERR invalid", "STORE ERR save", "PROJ 0 LOADED", "PROJ 0 SAVED")
    hit = min(((text.find(t), t) for t in tokens if text.find(t) >= 0), default=None)
    ready = text.find("sloop_store: ready")
    if hit is None:
        return (None, None)  # 没有结果令牌（挂死/崩溃）
    in_window = ready < 0 or hit[0] < ready
    return (in_window, hit[1])


def run_store(s: Session) -> None:
    """store 场景：工程 A–D 的 RAM 槽 + flash 双层往返 + 开机 fetch（brief Step 1）。

    ① 归一：四槽 ERASE → LIST 全 EMPTY（脚本可重复）；
    ② BPM 100 → LIVEHASH=h0 → SAVE 0 → HASH 0==h0（RAM 槽 hash 与捕获同源）；
    ③ BPM 120 → LIVEHASH=h1≠h0（保存的确实是快照，不是活状态）；
    ④ LOAD 0 → LIVEHASH==h0、STATE SNAP bpm 回 100；
    ⑤ ERASE 0 → LIST EMPTY、LIVEHASH 不变（擦除只动存储，不动引擎）；
    ⑥ 再 SAVE 0 → h2==h0（同一引擎状态 ⇒ 同一 hash，往返稳定）；
    ⑦ esptool 硬复位 → **早探**（console 一接受命令就发 LOAD 0，必须回 STORE ERR
       no_storage、绝不挂死：`.noinit` 哨兵跨热复位存活，而 HAL ready 在 .bss）→
       LIST 仍 USED、**HASH 0==h2**（HASH 只读 RAM 槽、不走 flash 回落 ⇒ 这是「开机
       fetch 填充了 RAM 槽」的证据）、LOAD 0 → LIVEHASH==h2（bpm 轮询等投影对齐）；
    ⑧ 单例 ENG SELFTEST 之后 HASH 0 仍==h2（PSRAM 指针在 .noinit，自检 restore
       不回滚——本任务最险的失效模式）；
    ⑨ 用户预置 32 槽（run_store_presets）：SAVE/LIST/LOAD/ERASE 往返 + 跨轨/跨银行 +
       播放守卫 + 鼓轨拒绝 + SELFTEST/硬复位后仍可读（up_boot）。
    ⑩ 换引擎/预置 = 换声音（run_store_engine，最先跑）：`ENG PRESET` 的期望向量 vs
       `ENG TRACK` 应用后的 p[]（71/71）+ param_kept 保留 + 换引擎 + **独立上游表 oracle**
       （R17）+ 发声时换预置的 panic 路径（`ENG SNAP` 的 voices 归零）+ **project_load 的
       两条 fallback**（R18：`STORE PROJ SYNTH fmt1|foreign`，诊断槽 3）。
    ⑪ 自动存档与上电恢复（run_store_autosave）：空闲写 / 20s gap / 同态不写 /
       播放与发声抑制 / `STORE AUTO OFF` 抑制（每一条都只有被测的那道门能拦住写入，
       见该函数的 docstring）/ 硬复位后 LIVEHASH+bpm+步表恢复且开机不重写。
       它会写 autosave 对象；全场景收尾把三条合成轨、全局与入口选轨恢复到本轮回入口，
       因此下一轮不再继承本场景的归一化工程。断言里的 h0/h1/h2 仍只在同轮内比较。
    ⑫ FM6 银行 27 槽（run_store_bank，最后跑）：live patch → PUT/GET 往返 → LIST →
       自检后**紧跟**写（`.bss` 的 used 位回滚，ADR-009 §8）→ 硬复位后仍 USED →
       PTCH=11 读回槽 3 的字节 → ERASE/空槽/越界/播放与鼓轨拒绝。本段全程
       `STORE AUTO OFF`（它改了轨 1 的引擎；AUTO 开着会把它写进 autosave 漂进下一轮），
       结束时槽 3/4/5 已擦除。
    ⑬ 设备侧 torn-write 套件（run_store_torn，最后跑）：先 `SAVE 3`（非空槽，空槽擦除
       现在不写 flash）→ `FAULT 1` + `PROJ ERASE 3` ⇒ `STORE ERR save`、`STORE STATS
       faults=1 armed=0`、LIST 仍 USED + `FIELDS 3` 证 flash 侧旧副本 → `STORE TEST`
       六场景 PASS 6/6（两次）→ 播放中拒绝 → 停止后仍 PASS。
    ⑭ 旧格式兼容门禁（run_store_fields）：FUN5/FUN4/FUN1 fixture 经
       `STORE RAW BEGIN/<hex>/END` 写诊断槽 3 → `STORE PROJ LOAD 3` → `STORE PROJ FIELDS 3`
       与 `gen_project_fixtures.py` 的 62 项期望逐项比对；截断 fixture ⇒ LOAD 回
       `STORE ERR invalid` 且 `LIVEHASH` 不变；槽 0–2 不动、收口 ERASE 3。
    ⓯ FILE 组两页（run_store_file，最后跑；Task 12）：`UI projects` 的空态（初始**无选中
       槽**，提示 SELECT A SLOT）/used 截屏 → TAP SAVE/LOAD/ERASE（`STORE PROJ LIST`/
       `HASH`/`LIVEHASH` 证明与 console 命令同一动作函数）→ 键盘从「无选中」`→`×4 +
       `ENTER` 落在 D（槽 3，判别力：若选中槽没动，ENTER 不动作）→ 播放中 TAP LOAD/SAVE
       都回 `STOP BEFORE <ACT>` 且 LIST 逐槽不变（project LOAD 会整份替换引擎，上游也要求
       先停走带）；`UI presets` 32 槽 + TAP SAVE/LOAD（换引擎后回到预置引擎）/ERASE +
       鼓轨 `DRUM TRACK: NO SOUND` + 播放中 **LOAD 允许**而 SAVE 拒绝（`up_load_to` 只
       读不写 flash）+ `UI MEM` 的 FILE 组水位；跨组 `UI live` 量过渡峰值（≥4KB）；离开组
       两页回 `unbuilt`；收口全空 + 轨 0 回 ANALOG。
    ⓰ SOUND 页的 bank 存取行（run_store_ui_bank，最后跑；Task 13 / P4-F Task 5 A10）：**行
       缺席**（轨 0 = ANALOG / 轨 3 = 鼓轨：bank 带没有 SAVE/ERASE 按钮色——5B-1 仪表盘页上
       该带被卡片视口盖住，不发 TAP；原「锁定页 NOT FM6」页面拒绝态随独立 FM6 页删除）→ `UI sound`（轨 1 =
       FM6 ⇒ 行出现）+ BANK 行截屏（SAVE 绿/ERASE 橙/槽号 B1）→ 槽环绕
       （`−` B1→B27、`+` 回 B1、再 `+`×3 到 B4；`PARAM 70` 的 PTCH 不变）→ `TAP BANK
       SAVE` ⇒ `status="SAVE OK"` 且 `STORE BANK GET 3` == `STORE BANK LIVE` → `TAP BANK
       ERASE` ⇒ `status="ERASE OK"`、`GET 3` → empty → **先 ERASE 再 PLAY** 的 SAVE ⇒
       `STOP BEFORE SAVE` 且槽保持空；收口擦槽 + 轨 0/1 回 ANALOG + `STORE AUTO ON`。

    ⓪ 归一：esptool 硬复位——引擎参数/选轨/引擎号不带上一次运行 ⑨ 载入的预置参数。
       Task 6 起复位会恢复 autosave 里的工作工程；入口向量已在复位前拍下，全场景收尾恢复，
       故归一化只影响本轮断言，不改变下一轮或用户工程。再 `ENG AUDIO ON` + 停止：走带请求
       （transport_req）只由渲染循环消费，停流时残留的请求会让写 API 回 playing。
       选中轨（`song.sel`，工程的一部分、随 autosave 恢复）显式归一到 0：⑩ 的 `PARAM`
       作用于选中轨，不归一就会写到上一轮剩下的轨上（设备实测：autosave 里 sel=1）。
    """
    # 硬复位与后续归一之前拍下入口；PARAM 只读当前选中轨，故必须逐轨显式选中。
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    eng0, vec0 = [], []
    for track in range(3):
        select_track(s, track)
        eng0.append(sound_eng(s, track))
        vec0.append(sound_read_vector(s))
    glob0 = sound_read_globals(s)

    # 归一：硬复位到工厂态（不写 flash，只 esptool 硬复位）
    s.ser.note("⓪ 归一：esptool 硬复位到工厂态（不带上一轮载入的预置参数）")
    s.reboot()
    # 走带请求（transport_req）只由渲染循环消费——音频停流时它会一直挂着，让每个写 API
    # 都回 STORE ERR playing。上一轮若在 ENG AUDIO OFF 处中断就会这样。
    s.cmd("ENG AUDIO ON")
    s.expect(r"ENG AUDIO streaming=1", "⓪ ENG AUDIO streaming=1（归一：走带请求靠渲染循环消费）")
    ensure_stopped(s)
    store_cmd(s, "STORE STATS", r"^STORE STATS ready=1 ", "STORE STATS ready=1")
    # 选中轨是**工程的一部分**（proj_capture 的 sel）：Task 6 起复位会从 autosave 恢复
    # 上一轮的选中轨，故 ⓪ 必须显式归一到轨 0——否则 ⑩ 的 `PARAM`（作用于选中轨）会写到
    # 别的轨、而 `ENG PRESET 0 …` 比对的是轨 0（设备上真实踩到：autosave 里 sel=1）。
    select_track(s, 0)
    # 自动存档（Task 6）默认 ON：本场景的断言是「某个状态在某个时刻的 hash/对象」，
    # 空闲时的一次擦写会让 LIVEHASH 与 STORE STATS 的读数错拍，故先关掉；⑪ 段自己打开。
    # 注意 **`STORE AUTO` 不跨复位**（init 每次回到默认 ON）：⑦/⑨g/⑪g 每次硬复位后
    # 都重新下发一次（⑪g 之后是本场景最后一段，⑪ 段自己会在复位后按需再次打开）。
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⓪ STORE AUTO OFF（本场景其余段免干扰）")

    # ⑩ 换引擎/预置 = 换声音（Task 5）：最先跑——旧固件没有 `ENG PRESET`，RED 快速失败
    run_store_engine(s)

    s.ser.note("① 归一：四槽 ERASE + LIST 全 EMPTY")
    for i in range(4):
        proj_erase(s, i, f"① ERASE {i}")
    s.cmd("STORE PROJ LIST")
    for i in range(4):
        store_expect(s, rf"^PROJ {i} EMPTY\r?$", f"① LIST PROJ {i} EMPTY")

    s.ser.note("② BPM 100 → LIVEHASH h0 → SAVE 0")
    store_cmd(s, "PARAM GLOBAL 0 100", r"^PARAM GLOBAL id=0 value=100 applied=100 ",
              "② BPM=100")
    (s.ok if store_bpm(s) == 100 else s.fail)("② STATE SNAP bpm=100")
    h0 = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8, "② LIVEHASH h0")
    # 保存前先归一 hash 非零（0 = 无效工程；捕获失败会静默「通过」后续相等断言）
    (s.ok if h0 != 0 else s.fail)(f"② h0={h0:08X} 非零（捕获有效）")
    store_cmd(s, "STORE PROJ SAVE 0", rf"^PROJ 0 SAVED hash={STORE_HASH8}\r?$", "② SAVE 0")
    # spec §5 的时序口径：STORE STATS 报告上一次写动作的 xrun 增量与耗时（≤150ms 目标）
    s.cmd("STORE STATS")
    m = re.search(r"last_xrun=(-?\d+) last_save_ms=(\d+)", s.last)
    if m is None:
        s.fail("② STORE STATS 缺 last_xrun/last_save_ms（spec §4.4/§5 的报告面）")
    else:
        xr, ms = int(m.group(1)), int(m.group(2))
        (s.ok if xr <= 16 else s.fail)(f"② 上次 SAVE 的 xrun 增量 {xr} ≤16")
        (s.ok if 0 < ms <= 150 else s.fail)(f"② 上次 SAVE 耗时 {ms}ms ∈ (0,150]（spec §5）")
    (s.ok if store_hash(s, "STORE PROJ HASH 0", r"^PROJ 0 HASH=" + STORE_HASH8,
                        "② HASH 0（RAM 槽）") == h0 else s.fail)(f"② HASH 0 == h0={h0:08X}")

    s.ser.note("③ BPM 120 → LIVEHASH h1 != h0")
    store_cmd(s, "PARAM GLOBAL 0 120", r"^PARAM GLOBAL id=0 value=120 applied=120 ",
              "③ BPM=120")
    (s.ok if store_bpm(s) == 120 else s.fail)("③ STATE SNAP bpm=120")
    h1 = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8, "③ LIVEHASH h1")
    (s.ok if h1 != h0 else s.fail)(f"③ h1={h1:08X} != h0={h0:08X}")

    s.ser.note("④ LOAD 0 → 引擎回到 h0（含 bpm）")
    store_cmd(s, "STORE PROJ LOAD 0", rf"^PROJ 0 LOADED hash={STORE_HASH8}\r?$", "④ LOAD 0")
    (s.ok if store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                        "④ LIVEHASH==h0") == h0 else s.fail)(
        f"④ LIVEHASH 回到 h0={h0:08X}")
    (s.ok if store_bpm_settled(s, 100) else s.fail)("④ STATE SNAP bpm=100（保存时的值）")

    s.ser.note("⑤ ERASE 0 → LIST EMPTY、LIVEHASH 不变")
    proj_erase(s, 0, "⑤ ERASE 0")
    s.cmd("STORE PROJ LIST")
    for i in range(4):
        store_expect(s, rf"^PROJ {i} EMPTY\r?$", f"⑤ LIST PROJ {i} EMPTY")
    (s.ok if store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                        "⑤ LIVEHASH 不变") == h0 else s.fail)("⑤ LIVEHASH 仍为 h0（擦除不动引擎）")

    s.ser.note("⑥ 再 SAVE 0（为开机 fetch 用例留一个 USED 槽）")
    h2 = store_hash(s, "STORE PROJ SAVE 0", rf"^PROJ 0 SAVED hash={STORE_HASH8}\r?$", "⑥ SAVE 0")
    (s.ok if h2 == h0 else s.fail)(f"⑥ 再保存 hash h2={h2:08X} == h0={h0:08X}")

    s.ser.note("⑦ 硬复位（不写 flash）→ 先在 console 一接受命令时早探 LOAD 0（热复位哨兵）")
    early = False
    for attempt in range(1, STORE_WARM_ATTEMPTS + 1):
        text = store_early_load_probe(s)
        in_window, token = store_warm_verdict(text)
        s.ser.note(f"⑦ 早探 {attempt}/{STORE_WARM_ATTEMPTS}: in_window={in_window} "
                   f"token={token!r} 回显={text.strip()[-400:]!r}")
        if token is None:
            raise InjectError(
                "⑦ 热复位后早探 STORE PROJ LOAD 0 无结果令牌（挂死或崩溃？）："
                f"{text.strip()[-400:]!r}")
        if in_window and token == "STORE ERR no_storage":
            early = True
            s.ok(f"⑦ init 之前发 STORE PROJ LOAD 0 → {token}（第 {attempt} 次，窗口内）")
            s.wait_ready(timeout=20.0)  # 等 boot 日志结束 + init 完成
            break
        if in_window:
            s.fail(f"⑦ init 之前发 STORE PROJ LOAD 0 却回了 {token!r}（应为 STORE ERR no_storage）")
            s.wait_ready(timeout=20.0)
            break
        print(f"  [NOTE] ⑦ 早探 {attempt}: 主机侧迟到（init 已完成，回 {token!r}），重新对齐")
    if not early and s.failures == 0:
        print(f"  [NOTE] ⑦ {STORE_WARM_ATTEMPTS} 次早探都没命中 init 之前的窗口"
              "（测试前提未成立；不判固件失败，但本项无证据）")
        s.wait_ready(timeout=20.0)

    store_cmd(s, "STORE STATS", r"^STORE STATS ready=1 ", "⑦ 复位后 STORE STATS ready=1")
    # STORE AUTO 不跨复位（init 每次都回到默认 ON）：每次硬复位后重新关掉，否则本段的
    # 空闲擦写会与下面的 hash/对象断言抢时序（⑪ 段自己再打开）。
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⑦ 复位后 STORE AUTO OFF")
    s.cmd("STORE PROJ LIST")
    store_expect(s, rf"^PROJ 0 USED hash={STORE_HASH8}\r?$", "⑦ LIST PROJ 0 USED")
    (s.ok if store_hash(s, "STORE PROJ HASH 0", r"^PROJ 0 HASH=" + STORE_HASH8,
                        "⑦ HASH 0（RAM 槽开机 fetch）") == h2 else s.fail)(
        f"⑦ HASH 0 == h2={h2:08X}")
    store_cmd(s, "STORE PROJ LOAD 0", rf"^PROJ 0 LOADED hash={STORE_HASH8}\r?$", "⑦ LOAD 0")
    (s.ok if store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                        "⑦ LIVEHASH==h2") == h2 else s.fail)(
        f"⑦ LIVEHASH 恢复 h2={h2:08X}")
    (s.ok if store_bpm_settled(s, 100) else s.fail)("⑦ STATE SNAP bpm=100（工程内的值）")

    s.ser.note("⑧ 诊断期 selftest 之后存储仍可用（.noinit 指针/RAM 槽不被 restore 回滚）")
    s.cmd("ENG AUDIO OFF")
    s.expect(r"ENG AUDIO streaming=0", "⑧ ENG AUDIO OFF")
    s.cmd("ENG SELFTEST preset/ANALOG/00_808_BOOM", timeout=90)
    store_expect(s, r"^ENG SELFTEST .*result=PASS\r?$", "⑧ 单例 selftest PASS")
    s.cmd("ENG AUDIO ON")
    s.expect(r"ENG AUDIO streaming=1", "⑧ ENG AUDIO ON")
    (s.ok if store_hash(s, "STORE PROJ HASH 0", r"^PROJ 0 HASH=" + STORE_HASH8,
                        "⑧ selftest 后 HASH 0（RAM 槽）") == h2 else s.fail)(
        f"⑧ HASH 0 == h2={h2:08X}（自检 restore 未回滚存储指针与 RAM 槽）")

    run_store_presets(s)
    run_store_autosave(s)
    run_store_bank(s)
    run_store_torn(s)
    run_store_fields(s)
    run_store_file(s)
    run_store_ui_bank(s)

    # 入口还原：引擎/预置先于参数，入口选轨最后；不让 store 的归一化改变用户工程。
    for track in range(3):
        select_track(s, track)
        if sound_eng(s, track) != eng0[track]:
            s.cmd(f"ENG TRACK {track} {eng0[track][0]} {eng0[track][1]}")
            s.expect(rf"ENG TRACK k={track} engine={eng0[track][0]} preset={eng0[track][1]} OK",
                     f"收口：轨 {track} 引擎·预置回入口")
        sound_write_vector(s, vec0[track], f"收口：轨 {track} 参数向量回入口")
        (s.ok if sound_read_vector(s) == vec0[track] else s.fail)(f"收口：轨 {track} 参数读回与入口一致")
    for gid, value in sound_read_globals(s).items():
        if gid in glob0 and value != glob0[gid]:
            s.cmd(f"PARAM GLOBAL {gid} {glob0[gid]}")
    (s.ok if sound_read_globals(s) == glob0 else s.fail)("收口：全局参数读回与入口一致")
    select_track(s, entry_sel)
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "收口 UI seq")


def run_store_presets(s: Session) -> None:
    """⑨ 用户预置 32 槽（upreset.c，Task 4）：

    ① 归一基线：选中轨 0 + `ENG TRACK 0 0 0`（ANALOG/工厂预置）+ `PARAM BATCH` 写 8 个
       已知参数（ATK/DEC/…/TRIM，回显 applied）→ 两次运行的起点逐位相同；再 ERASE 0/1 →
       LIST 32 槽全 EMPTY、COUNT used=0 total=32；
    ② SAVE 0（默认名 = 引擎名 + 槽号 "ANALOG 01"）→ LIST 与 COUNT 反映 USED；
    ③ 改成另一组值 → LOAD 0 0 → 8 个参数逐项回到 SAVE 时（预置覆盖 param_kept 之外的全部）；
    ④ LOAD 0（缺省 track = 选中轨）同样生效；
    ⑤ `ENG TRACK 0 4 0` 换成 SAMPLE 后 LOAD ⇒ 引擎回到预置里的 ANALOG、参数不变（换声音）；
    ⑥ 跨轨载入（LOAD 0 1）：选中轨 0 的 8 参数不变、轨 1 取到预置的 8 参数；
    ⑦ 银行 1（槽 16）：SAVE/LIST/LOAD 往返 + ERASE 不碰银行 0 的槽 0；
    ⑧ ERASE 0 → EMPTY；再 SAVE（为复位用例留一个 USED 槽）；
    ⑨ 鼓轨（TAP MIXER 通道条 3 的标题行）SAVE 1 / LOAD 0 3 → `STORE ERR drum`，槽 1 仍 EMPTY；
    ⑩ 单例 ENG SELFTEST 之后 LIST/LOAD 仍可用（读路径重扫）；第二次 selftest 后**紧跟**
       SAVE 1（不先读预置）⇒ 同银行的槽 0 必须保留（写路径重扫）；
    ⑪ 播放中 SAVE/ERASE ⇒ `STORE ERR playing`；播放中鼓轨 SAVE ⇒ `STORE ERR drum`
       （上游 up_ui 的判定顺序：鼓轨先于播放守卫）；
    ⑫ esptool 硬复位后 LIST 仍 USED（`up_boot` 的 flash 扫描证据）+ LOAD 0 0 还原同一组值。
    """
    s.ser.note("⑨ 用户预置：归一基线 → ERASE → SAVE/LIST/LOAD → 跨轨/跨银行 → 鼓轨 → 自检/复位")
    # 归一基线：已知轨/引擎/工厂预置/已知参数 + 已知页面（select_track 落 MIXER 页）。
    # 两次运行（以及任何上一个场景）都从这里起跑，SAVE 写出的记录与期望值才逐位可比。
    select_track(s, 0)
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "⑨ 归一基线 engine=0 preset=0（ANALOG）")
    saved = preset_params_write(s, PRESET_PARAM_A, "⑨ 归一基线参数（8 个，ATK…TRIM）")
    for k in (0, 1):
        store_cmd(s, f"STORE PRESET ERASE {k}", rf"^PRESET {k} ERASED\r?$", f"⑨ ERASE {k}（归一）")
    used, seen, count = preset_list(s)
    (s.ok if seen == set(range(STORE_PRESET_SLOTS)) else s.fail)(
        f"⑨ LIST 列出全部 {STORE_PRESET_SLOTS} 槽（实得 {len(seen)}）")
    (s.ok if not used else s.fail)(f"⑨ 归一后 LIST 无 USED（实得 {sorted(used)}）")
    (s.ok if count == (0, STORE_PRESET_SLOTS) else s.fail)(
        f"⑨ PRESET COUNT used=0 total={STORE_PRESET_SLOTS}（实得 {count}）")

    s.ser.note("⑨a SAVE 0（当前轨 0 的声音 = 归一基线的 8 参数）")
    store_cmd(s, "STORE PRESET SAVE 0", r"^PRESET 0 SAVED ANALOG ANALOG 01\r?$",
              "⑨ SAVE 0（默认名 = 引擎名 + 槽号）")
    used, _, count = preset_list(s)
    (s.ok if used.get(0) == ("ANALOG", "ANALOG 01") else s.fail)(
        f"⑨ LIST → PRESET 0 USED ANALOG ANALOG 01（实得 {used.get(0)}）")
    (s.ok if count == (1, STORE_PRESET_SLOTS) else s.fail)(
        f"⑨ PRESET COUNT used=1（实得 {count}）")

    s.ser.note("⑨b 改参数组 B → LOAD 0 0 → 8 参数逐项回到 A")
    preset_params_write(s, PRESET_PARAM_B, "⑨ 写参数组 B")
    changed = preset_params_read(s)
    (s.ok if changed != saved else s.fail)(
        f"⑨ 改值生效（{changed[1]},{changed[2]}… ≠ SAVE 时的 {saved[1]},{saved[2]}…）")
    store_cmd(s, "STORE PRESET LOAD 0 0", r"^PRESET 0 LOADED track=0\r?$", "⑨ LOAD 0 0")
    back = preset_params_read(s)
    for pid in PRESET_PARAM_IDS:
        (s.ok if back[pid] == saved[pid] else s.fail)(
            f"⑨ LOAD 后 id={pid} value={back[pid]} == SAVE 时 {saved[pid]}")

    s.ser.note("⑨c LOAD 0（缺省 track = 选中轨）")
    store_cmd(s, "STORE PRESET LOAD 0", r"^PRESET 0 LOADED track=0\r?$", "⑨ LOAD 0（缺省轨）")

    s.ser.note("⑨c' 换成 SAMPLE 引擎再 LOAD：预置带回它自己的引擎（SAVE 的是 ANALOG）")
    s.cmd("ENG TRACK 0 4 0")
    s.expect(r"ENG TRACK k=0 engine=4 preset=0 OK", "⑨ ENG TRACK 0 4 0（切 SAMPLE）")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=4 ", "⑨ 换引擎后 ENG SNAP engine=4")
    store_cmd(s, "STORE PRESET LOAD 0 0", r"^PRESET 0 LOADED track=0\r?$", "⑨ 换引擎后 LOAD 0 0")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=0 ", "⑨ LOAD 后 engine 回到 0（预置里的引擎）")
    back = preset_params_read(s)
    for pid in PRESET_PARAM_IDS:
        (s.ok if back[pid] == saved[pid] else s.fail)(
            f"⑨ 换引擎后 LOAD id={pid} value={back[pid]} == SAVE 时 {saved[pid]}")

    s.ser.note("⑨c2 跨轨载入：LOAD 0 1 → 选中轨(0) 的 p[] 不变、轨 1 取到预置")
    before0 = preset_params_read(s)  # 选中轨仍是 0
    store_cmd(s, "STORE PRESET LOAD 0 1", r"^PRESET 0 LOADED track=1\r?$", "⑨ LOAD 0 1（跨轨）")
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", 0, "⑨ 跨轨 LOAD 后 selected_track 仍 0")
    after0 = preset_params_read(s)
    for pid in PRESET_PARAM_IDS:
        (s.ok if after0[pid] == before0[pid] else s.fail)(
            f"⑨ 跨轨 LOAD 后选中轨(0) id={pid} value={after0[pid]} 不变")
    select_track(s, 1)
    t1 = preset_params_read(s)
    for pid in PRESET_PARAM_IDS:
        (s.ok if t1[pid] == saved[pid] else s.fail)(
            f"⑨ 轨 1 id={pid} value={t1[pid]} == 预置 {saved[pid]}")
    select_track(s, 0)

    s.ser.note("⑨c3 银行 1（槽 16）：SAVE/LIST/LOAD 往返；ERASE 16 不碰银行 0 的槽 0")
    b16 = preset_params_write(s, PRESET_PARAM_B, "⑨ 写参数组 B（槽 16 用）")
    store_cmd(s, "STORE PRESET SAVE 16", r"^PRESET 16 SAVED ANALOG ANALOG 17\r?$",
              "⑨ SAVE 16（bank1）")
    used, _, count = preset_list(s)
    (s.ok if used.get(16) == ("ANALOG", "ANALOG 17") and used.get(0) == ("ANALOG", "ANALOG 01")
     and count == (2, STORE_PRESET_SLOTS) else s.fail)(
        f"⑨ LIST 槽 0/16 均 USED、COUNT used=2（实得 {sorted(used)} count={count}）")
    preset_params_write(s, PRESET_PARAM_A, "⑨ 改回参数组 A")
    store_cmd(s, "STORE PRESET LOAD 16 0", r"^PRESET 16 LOADED track=0\r?$", "⑨ LOAD 16")
    back16 = preset_params_read(s)
    for pid in PRESET_PARAM_IDS:
        (s.ok if back16[pid] == b16[pid] else s.fail)(
            f"⑨ LOAD 16 后 id={pid} value={back16[pid]} == 保存时 {b16[pid]}")
    preset_params_write(s, PRESET_PARAM_A, "⑨ 收口写回参数组 A")
    store_cmd(s, "STORE PRESET ERASE 16", r"^PRESET 16 ERASED\r?$", "⑨ 收口 ERASE 16")
    used, _, count = preset_list(s)
    (s.ok if 16 not in used and used.get(0) == ("ANALOG", "ANALOG 01")
     and count == (1, STORE_PRESET_SLOTS) else s.fail)(
        f"⑨ ERASE 16 后槽 0 仍 USED、槽 16 EMPTY（实得 {sorted(used)} count={count}）")

    s.ser.note("⑨d ERASE 0 → EMPTY；再 SAVE（为后面的复位用例留一个 USED 槽）")
    store_cmd(s, "STORE PRESET ERASE 0", r"^PRESET 0 ERASED\r?$", "⑨ ERASE 0")
    used, _, count = preset_list(s)
    (s.ok if 0 not in used and count == (0, STORE_PRESET_SLOTS) else s.fail)(
        f"⑨ ERASE 后 PRESET 0 EMPTY、COUNT used=0（实得 used={sorted(used)} count={count}）")
    store_cmd(s, "STORE PRESET SAVE 0", r"^PRESET 0 SAVED ANALOG ANALOG 01\r?$", "⑨ 再 SAVE 0")

    s.ser.note("⑨e 鼓轨：SAVE 1 / LOAD 0 3 均被拒（STORE ERR drum），槽 1 仍 EMPTY")
    select_track(s, 3)
    store_cmd(s, "STORE PRESET SAVE 1", r"^STORE ERR drum\r?$", "⑨ 鼓轨 SAVE → STORE ERR drum")
    store_expect(s, r"^DRUM TRACK: NO SOUND\r?$", "⑨ 鼓轨 SAVE 出上游消息 DRUM TRACK: NO SOUND")
    store_cmd(s, "STORE PRESET LOAD 0 3", r"^STORE ERR drum\r?$", "⑨ 鼓轨 LOAD → STORE ERR drum")
    store_expect(s, r"^DRUM TRACK: NO SOUND\r?$",
                 "⑨ 鼓轨 LOAD 也出 DRUM TRACK: NO SOUND（对齐上游 up_ui）")
    used, _, _ = preset_list(s)
    (s.ok if 1 not in used else s.fail)(f"⑨ 鼓轨 SAVE 未写槽 1（used={sorted(used)}）")
    select_track(s, 0)

    s.ser.note("⑨f 单例 ENG SELFTEST 之后预置仍可用（银行指针在 .bss，restore 会清空）")
    s.cmd("ENG AUDIO OFF")
    s.expect(r"ENG AUDIO streaming=0", "⑨ ENG AUDIO OFF")
    s.cmd("ENG SELFTEST preset/ANALOG/00_808_BOOM", timeout=90)
    store_expect(s, r"^ENG SELFTEST .*result=PASS\r?$", "⑨ 单例 selftest PASS")
    s.cmd("ENG AUDIO ON")
    s.expect(r"ENG AUDIO streaming=1", "⑨ ENG AUDIO ON")
    # 读路径：restore 清空了银行索引，LIST/LOAD 必须自己重扫（否则预置读成空）
    used, _, _ = preset_list(s)
    (s.ok if used.get(0) == ("ANALOG", "ANALOG 01") else s.fail)(
        f"⑨ selftest 后 LIST → PRESET 0 USED（实得 {used.get(0)}）")
    store_cmd(s, "STORE PRESET LOAD 0 0", r"^PRESET 0 LOADED track=0\r?$", "⑨ selftest 后 LOAD 0 0")

    # 写路径：再来一次 selftest（索引重新被清），**紧跟** SAVE 1、不先做任何预置读——
    # 写路径必须自己重扫，否则 up_put 从空的 XIP 副本起笔，把同银行里已用的槽 0 抹掉。
    s.ser.note("⑨f' 第二次 selftest → 紧跟 SAVE 1（不先读预置）：同银行的槽 0 必须保留")
    s.cmd("ENG AUDIO OFF")
    s.expect(r"ENG AUDIO streaming=0", "⑨ ENG AUDIO OFF（第二次）")
    s.cmd("ENG SELFTEST preset/ANALOG/00_808_BOOM", timeout=90)
    store_expect(s, r"^ENG SELFTEST .*result=PASS\r?$", "⑨ 第二次单例 selftest PASS")
    s.cmd("ENG AUDIO ON")
    s.expect(r"ENG AUDIO streaming=1", "⑨ ENG AUDIO ON（第二次）")
    store_cmd(s, "STORE PRESET SAVE 1", r"^PRESET 1 SAVED ANALOG ANALOG 02\r?$",
              "⑨ selftest 后 SAVE 1（未经过任何预置读）")
    used, _, _ = preset_list(s)
    (s.ok if used.get(0) == ("ANALOG", "ANALOG 01") and used.get(1) == ("ANALOG", "ANALOG 02")
     else s.fail)(f"⑨ selftest 后 SAVE 1：槽 0/1 均 USED（实得 {used}）")
    store_cmd(s, "STORE PRESET ERASE 1", r"^PRESET 1 ERASED\r?$", "⑨ 收口 ERASE 1")
    used, _, _ = preset_list(s)
    (s.ok if used.get(0) == ("ANALOG", "ANALOG 01") and 1 not in used else s.fail)(
        f"⑨ ERASE 1 后槽 0 仍 USED、槽 1 EMPTY（实得 {sorted(used)}）")

    s.ser.note("⑨g esptool 硬复位 → LIST 仍 USED（up_boot）+ LOAD 还原同一组值")
    s.reboot()
    store_cmd(s, "STORE STATS", r"^STORE STATS ready=1 ", "⑨ 复位后 STORE STATS ready=1")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⑨ 复位后 STORE AUTO OFF")
    used, _, _ = preset_list(s)
    (s.ok if used.get(0) == ("ANALOG", "ANALOG 01") else s.fail)(
        f"⑨ 复位后 LIST → PRESET 0 USED（实得 {used.get(0)}）")
    select_track(s, 0)
    store_cmd(s, "STORE PRESET LOAD 0 0", r"^PRESET 0 LOADED track=0\r?$", "⑨ 复位后 LOAD 0 0")
    back = preset_params_read(s)
    for pid in PRESET_PARAM_IDS:
        (s.ok if back[pid] == saved[pid] else s.fail)(
            f"⑨ 复位后 LOAD id={pid} value={back[pid]} == 保存时 {saved[pid]}")

    s.ser.note("⑨h 播放守卫：SAVE/ERASE ⇒ STORE ERR playing；播放中鼓轨 SAVE ⇒ drum（上游顺序）")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑨ UI live")
    s.cmd("TAP %d %d" % LIVE_PLAY)
    s.expect(r"-> LIVE play value=1", "⑨ TAP PLAY")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 1, "⑨ STATE SNAP playing=1")
    store_cmd(s, "STORE PRESET SAVE 0", r"^STORE ERR playing\r?$", "⑨ 播放中 SAVE → playing")
    store_cmd(s, "STORE PRESET ERASE 0", r"^STORE ERR playing\r?$", "⑨ 播放中 ERASE → playing")
    select_track(s, 3)
    store_cmd(s, "STORE PRESET SAVE 2", r"^STORE ERR drum\r?$",
              "⑨ 播放中鼓轨 SAVE → drum（鼓轨检查先于播放守卫）")
    store_expect(s, r"^DRUM TRACK: NO SOUND\r?$", "⑨ 播放中鼓轨 SAVE 的 DRUM TRACK: NO SOUND")
    select_track(s, 0)
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑨ UI live（收口）")
    s.cmd("TAP %d %d" % LIVE_STOP)
    s.expect(r"-> LIVE stop", "⑨ TAP STOP")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 0, "⑨ STATE SNAP playing=0（收口）")
    used, _, _ = preset_list(s)
    (s.ok if used.get(0) == ("ANALOG", "ANALOG 01") and 2 not in used else s.fail)(
        f"⑨ 被拒的 SAVE/ERASE 未改存储：槽 0 仍 USED、槽 2 仍 EMPTY（实得 {sorted(used)}）")


def run_store_autosave(s: Session) -> None:
    """⑪ 自动存档与上电恢复（Task 6，上游 autosave_tick/autosave_resume 语义）。

    `STORE AUTO OFF` 由 run_store ⓪ 下发（其它段的断言不受「空闲时的一次 flash 擦写」
    干扰；**它不跨复位**——⑦/⑨g 每次硬复位后都重新下发）；本段归一再打开。

    每条断言都必须**只有被测的那一道门**能拦住写入——否则删掉门也照样绿（评审 R20）：
    ⓐ 首次空闲写：改 BPM → 1.0s 时不得写（idle 2.5s 未到）→ 轮询到写一次；`autosave_hash`
       == `LIVEHASH`（写的就是当前工作工程）。本次距 reboot 不足 20s，上游 `autosave_ms`
       从 0 起算的**boot gap** 也参与（首个写只能落在 uptime ≥20s 之后），故实测可能 3–20s。
    ⓒ gap 20s（紧跟 ⓐ 的写）：改 BPM → 4s 内不写；若 gap 门被删，idle 一到（2.5s +
       一拍 ≤3.5s）就会写，4s 的读数必须抓到；随后在 20s 窗口到点才写，实测「改值 → 写」≥6s。
    ⓑ hash 门（紧跟 ⓒ 的写）：状态**不变**等 25s（>gap 20s + idle 2.5s ⇒ gap/idle 都已满足，
       只有「hash 相同」能拦住）→ 计数不变。
    ⓓ 播放门（ⓑ 之后，gap 已在 25s 外过期）：先把三条合成轨临时静音（`ensure_silent_tracks`：
       P_MUTE=1，播放不分配 voice ⇒ `audio_quiet` 恒成立；窗口结束后
       还原 P_MUTE；不动图案/长度，场景可重复）→ TAP PLAY →
       **改 BPM**（`proj_capture` 真捕获的值）⇒ 前提断言 `autosave_hash != LIVEHASH`（hash
       门不成立）→ 10s + 3s 两读都不写，且窗口**前后**各采样一次 `ENG SNAP voices`（都须为 0）
       ——此刻 idle/gap/hash/发声四道门都成立，唯一能拦的是 `song.playing`。
    ⓔ 发声门（`audio_quiet`，上一次写已在 20s 之外）：按住 C（`voices≥1`）→ 改 BPM →
       **先睡 3.5s 让 idle 过期**，再观察 3s 不写（整个窗口 idle/gap 都满足，只有发声能拦）；
       松开 → 2.5–6s（纯 idle）写一次。
    ⓕ 开关门：`STORE AUTO OFF` → 改 BPM（到 140）→ 等 26s（>gap 20s ⇒ idle/gap 都满足）→
       再观察 5s 窗口（两次读）不写；`STORE AUTO ON` → 开闸即写一次（≤5s，写的就是 OFF
       期间改出来的现状，`autosave_hash == LIVEHASH`）——证明是开关在拦，不是 gap。
    ⓖ 复位恢复（bpm=140 就是 ⑪f 那一份）：`ENG STEP 0 5` 已有音 → esptool 硬复位 →
       `LIVEHASH` == 该 hash、`STATE SNAP` bpm=140、`ENG STEP 0 5` 逐字段相同、
       `autosave_writes=0`；再等过 boot 的 20s gap → 计数仍 0（resume 记住了 hash，
       第一拍不把刚读回的东西重写一遍）。

    RED 判据：旧固件没有 `STORE AUTO`（run_store ⓪ 就炸）也没有 autosave=… 字段。
    """
    s.ser.note("⑪ 自动存档：空闲写 → gap 20s → 同态不写 → 播放/发声抑制 → OFF → 复位恢复")
    select_track(s, 0)
    # 原 DI-23（场景假设）：⑨g 等硬复位会把 autosave 恢复的工作工程装回引擎，而
    # P_MUTE / P_LEVEL / P_AMODE（ARP）/ P_AHOLD（KBD HOLD）都是 param_kept
    # （`ENG TRACK` 不重置）。实测从旧格式 fixture 漂进来的 mute=1 / AMODE=14 / AHOLD=1
    # 会让 ⑪e 的「按住 C ⇒ voices≥1」与「松开 ⇒ audio_quiet 恢复」前提不成立：
    #   - ARP：走带停止时不发声（音符被 arp 持有）⇒ voices=0；
    #   - KBD HOLD（`!AMODE && AHOLD`）：松开键后音符继续持有 ⇒ voice 永不释放、
    #     audio_quiet 恒 false ⇒ ⑪e/⑪f 的写入断言假红。
    # 四项显式归一（只影响选中轨 0）：
    s.cmd("PARAM 40 0")
    s.expect(r"PARAM track=0 id=40 value=0 applied=0", "⑪ 归一 P_MUTE=0（发声门前提）")
    s.cmd(f"PARAM {ENG_P_LEVEL} {ENG_LEVEL_DEF}")
    s.expect(rf"PARAM track=0 id={ENG_P_LEVEL} value={ENG_LEVEL_DEF} applied={ENG_LEVEL_DEF}",
             "⑪ 归一 P_LEVEL=104（发声门前提）")
    s.cmd("PARAM 17 0")
    s.expect(r"PARAM track=0 id=17 value=0 applied=0", "⑪ 归一 P_AMODE=0（ARP 关）")
    s.cmd("PARAM 23 0")
    s.expect(r"PARAM track=0 id=23 value=0 applied=0",
             "⑪ 归一 P_AHOLD=0（KBD HOLD 关：松开键必须释放）")
    ensure_stopped(s)
    ensure_window(s, 0, 16)
    step_before = ensure_step_note(s, AUTOSAVE_STEP_TRACK, AUTOSAVE_STEP_COL)

    store_cmd(s, "STORE AUTO ON", r"^STORE AUTO on\r?$", "⑪ STORE AUTO ON")
    st = autosave_fields(s)
    (s.ok if st["on"] == 1 else s.fail)("⑪ STORE STATS autosave=1")

    s.ser.note("⑪a 改 BPM → 首次写一次、autosave_hash == LIVEHASH")
    autosave_bump_bpm(s, 100)
    autosave_no_write(s, st["writes"], 1.0, "⑪a 改值后 1.0s 不写（idle 2.5s 未到）")
    w1 = st["writes"] + 1
    elapsed = autosave_wait_writes(s, w1, 25.0,
                                   "⑪a 空闲后写一次（含 boot 的 20s gap：autosave_ms 从 0 起）")
    (s.ok if elapsed >= AUTOSAVE_IDLE_S else s.fail)(
        f"⑪a 首次写不早于 idle 2.5s（实测 {elapsed:.1f}s；本次距 boot 不足 20s，"
        "上游从 0 起算的 boot gap 也参与——⑪e 单独量纯 idle）")
    st = autosave_fields(s)
    live = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8, "⑪a LIVEHASH")
    (s.ok if st["hash"] == live else s.fail)(
        f"⑪a autosave_hash={st['hash']:08X} == LIVEHASH={live:08X}")

    s.ser.note("⑪c gap 20s（紧跟上一次写）：改值后 4s 不写、20s 窗口到点才写")
    autosave_bump_bpm(s, 110)
    # 4.0s > idle 2.5s + 一拍任务 1s：若 gap 门被删，这一拍就会写，4.0s 的读数必须抓到；
    # 窗口内前 2.5s 是 idle 在拦，后 1.5s 只有 gap 能拦（读数落在后者）。
    autosave_no_write(s, w1, 4.0,
                      "⑪c 改值后 4s 不写（若忽略 gap，idle 一到 2.5s+一拍就会写）")
    elapsed = autosave_wait_writes(s, w1 + 1, 20.0, "⑪c gap 到点后写一次")
    total = 4.0 + elapsed
    (s.ok if total >= 5.5 else s.fail)(
        f"⑪c「改值 → 写」实测 {total:.1f}s ≥ 5.5s（gap 20s 在起作用，不是 idle 一到就写）")
    (s.ok if total <= AUTOSAVE_GAP_S + 2.0 else s.fail)(
        f"⑪c 实测 {total:.1f}s ≤ {AUTOSAVE_GAP_S + 2.0:.1f}s（gap 到点即写）")
    w2 = w1 + 1

    s.ser.note("⑪b hash 门（紧跟上一次写）：状态不变等 25s（>gap+idle）不写")
    autosave_no_write(s, w2, 25.0, "⑪b 同一状态 25s 不重复写（gap/idle 都已满足，只有 hash 门在拦）")

    s.ser.note("⑪d 播放门（R23）：先让播放无声，再 PLAY 中改 BPM ⇒ 只有 song.playing 能拦")
    mutes = ensure_silent_tracks(s)
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑪ UI live")
    s.cmd("TAP %d %d" % LIVE_PLAY)
    s.expect(r"-> LIVE play value=1", "⑪ TAP PLAY")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 1, "⑪ STATE SNAP playing=1")
    # 只停走带不改值的话，hash 与上次写相同 ⇒ **hash 门**也会拦住写入，删掉 playing 门
    # 照样绿（评审 R23）。所以这里改一个 proj_capture 真正捕获的值（全局 BPM），让 hash
    # 与上次写不同；此后 idle（2.5s）与 gap（20s，上次写已在 25s 之外）都满足，唯一还能
    # 拦住写入的就是 song.playing。
    autosave_bump_bpm(s, 120)
    live_play = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                           "⑪d 播放中的 LIVEHASH")
    st_play = autosave_fields(s)
    (s.ok if st_play["hash"] != live_play else s.fail)(
        f"⑪d 前提：autosave_hash={st_play['hash']:08X} != 当前 LIVEHASH={live_play:08X}"
        "（hash 门不成立 ⇒ 只剩 playing 门）")
    autosave_no_write(s, w2, 10.0,
                      "⑪d 播放中改 BPM 后 10s 不写（hash 已不同、idle/gap 满足，只有 playing 能拦）")
    s.cmd("ENG SNAP")
    voices_play = [int(v) for v in re.findall(r"ENG SNAP trk k=\d+ .*voices=(\d+)", s.last)]
    (s.ok if voices_play and max(voices_play) == 0 else s.fail)(
        f"⑪d 窗口前前提：播放中无发声 voices={voices_play}"
        "（0 ⇒ audio_quiet 恒成立，只有 song.playing 能拦）")
    autosave_no_write(s, w2, 3.0, "⑪d 播放中再 3s 不写")
    s.cmd("ENG SNAP")
    voices_play2 = [int(v) for v in re.findall(r"ENG SNAP trk k=\d+ .*voices=(\d+)", s.last)]
    (s.ok if voices_play2 and max(voices_play2) == 0 else s.fail)(
        f"⑪d 窗口后前提：仍无发声 voices={voices_play2}（整个窗口 audio_quiet 都成立）")
    s.cmd("TAP %d %d" % LIVE_STOP)
    s.expect(r"-> LIVE stop", "⑪ TAP STOP")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 0, "⑪ STATE SNAP playing=0")
    # 收尾（必须在 STOP 之后：select_track 会把当前页切到 MIXER，STOP 的 TAP 就命不中了）：
    # 把 ⑪d 临时置上的 P_MUTE 还原。场景不动图案/长度，故连跑两轮不丢用户的步。
    restore_mutes(s, mutes)

    s.ser.note("⑪e 发声门（audio_quiet）：按住 C 改值、先睡过 idle，再观察 3s 不写")
    s.cmd("KEY 0x42 down")
    s.expect(r"KEY 0x42 down", "⑪ KEY 0x42 down（按住 C）")
    s.cmd("ENG SNAP")
    voices = int(re.search(r"ENG SNAP trk k=0 .*voices=(\d+)", s.last, re.MULTILINE).group(1))
    (s.ok if voices >= 1 else s.fail)(f"⑪ 按住 C 时 voices={voices}（≥1 = 确实在发声）")
    autosave_bump_bpm(s, 130)
    # 先睡过 idle（改值即活动）：这样**整个**观察窗里 idle 与 gap 都已满足，唯一能拦住
    # 写入的是 audio_quiet()（发声）。不先睡的话，窗口前 2.5s 是 idle 在拦（评审 minor 4）。
    time.sleep(AUTOSAVE_IDLE_S + 1.0)
    autosave_no_write(s, w2, 3.0,
                      "⑪e 发声时 3s 不写（idle 已过期、gap 满足，只有 audio_quiet 能拦）")
    s.cmd("KEY 0x42 up")
    s.expect(r"KEY 0x42 up", "⑪ KEY 0x42 up（松开）")
    w3 = w2 + 1
    elapsed = autosave_wait_writes(s, w3, 12.0, "⑪e 释放尾音结束后写一次")
    (s.ok if AUTOSAVE_IDLE_S <= elapsed <= 6.0 else s.fail)(
        f"⑪e 纯 idle 写实测 {elapsed:.1f}s（idle 2.5s + 一拍 1s 任务；上一次写已在 20s 之外）")

    s.ser.note("⑪f 开关门：AUTO OFF 后改值、等过 gap（26s）再观察 5s 不写 → AUTO ON 开闸即写")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⑪ STORE AUTO OFF")
    st = autosave_fields(s)
    (s.ok if st["on"] == 0 else s.fail)("⑪ STORE STATS autosave=0")
    bpm_off = autosave_bump_bpm(s, 140)
    time.sleep(AUTOSAVE_GAP_S + 6.0)  # 26s：idle 2.5s 与 gap 20s 都已满足
    autosave_no_write(s, w3, 2.5, "⑪f AUTO OFF：过 gap 后 2.5s 不写")
    autosave_no_write(s, w3, 2.5, "⑪f AUTO OFF：再过 2.5s 仍不写（5s 窗口）")
    # 开关一开就应立刻写（idle/gap 都早已满足）：这里**不再改值**——改值在 OFF 期间已经
    # 做了，若 ON 后再改一次，可能正好落在 tick 之后、让「刚写下的」与「当前状态」错拍。
    store_cmd(s, "STORE AUTO ON", r"^STORE AUTO on\r?$", "⑪ STORE AUTO ON（恢复）")
    w4 = w3 + 1
    elapsed = autosave_wait_writes(s, w4, 8.0, "⑪f AUTO ON 后立即写一次（开关在拦，不是 gap）")
    (s.ok if elapsed <= 5.0 else s.fail)(
        f"⑪f 开闸即写（实测 {elapsed:.1f}s ≤ 5s：idle/gap 早已满足，写的是 OFF 期间改的现状）")
    st = autosave_fields(s)
    live = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8, "⑪f 写入后的 LIVEHASH")
    (s.ok if st["hash"] == live else s.fail)(
        f"⑪f autosave_hash={st['hash']:08X} == LIVEHASH={live:08X}（写的就是现状 bpm={bpm_off}）")

    s.ser.note("⑪g 复位恢复：硬复位 → LIVEHASH/bpm/步表回来，且开机不重写")
    step_saved = ensure_step_note(s, AUTOSAVE_STEP_TRACK, AUTOSAVE_STEP_COL)
    (s.ok if step_saved == step_before else s.fail)(
        f"⑪ 步表未被本段改动（{step_saved} == {step_before}）")
    bpm_saved = store_bpm(s)
    (s.ok if bpm_saved == bpm_off else s.fail)(f"⑪g 复位前 bpm={bpm_saved} == {bpm_off}")

    s.reboot()
    store_cmd(s, "STORE STATS", r"^STORE STATS ready=1 ", "⑪g 复位后 STORE STATS ready=1")
    st = autosave_fields(s)
    (s.ok if st["writes"] == 0 else s.fail)(
        f"⑪g 本次开机 autosave_writes={st['writes']}（0 = 还没写）")
    (s.ok if st["hash"] == live else s.fail)(
        f"⑪g resume 记住的 autosave_hash={st['hash']:08X} == 复位前的 {live:08X}")
    got = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8, "⑪g 复位后 LIVEHASH")
    (s.ok if got == live else s.fail)(f"⑪g 复位后 LIVEHASH={got:08X} == {live:08X}（工作工程回来了）")
    (s.ok if store_bpm_settled(s, bpm_saved) else s.fail)(
        f"⑪g STATE SNAP bpm={bpm_saved}（工程内的值）")
    step_after = step_fields(s, AUTOSAVE_STEP_TRACK, AUTOSAVE_STEP_COL)
    (s.ok if step_after == step_saved else s.fail)(
        f"⑪g ENG STEP {AUTOSAVE_STEP_TRACK} {AUTOSAVE_STEP_COL} 复位后 {step_after} == 复位前 {step_saved}")

    s.ser.note("⑪h 开机不重写：等过 boot 的 20s gap，autosave_writes 仍为 0")
    time.sleep(AUTOSAVE_GAP_S + 5.0)
    st = autosave_fields(s)
    (s.ok if st["writes"] == 0 else s.fail)(
        f"⑪h boot gap 过后 autosave_writes={st['writes']}（0 = resume 的 hash 让第一拍跳过）")
    (s.ok if st["hash"] == live else s.fail)(
        f"⑪h autosave_hash 仍为 {st['hash']:08X}")


# ---- FM6 银行 27 槽（上游 fm6_bank.c，Task 7） ----
# console 契约（main/console.c 的 STORE BANK）：
#   STORE BANK LIST     -> 27 行 "B<k> USED" / "B<k> EMPTY" + "BANK COUNT used=n total=27"
#   STORE BANK PUT n    -> "BANK n SAVED"（选中轨 live patch；播放中 "STORE ERR playing"）
#   STORE BANK GET n    -> "BANK n GET <256 hex>"；空槽 "STORE ERR empty"
#   STORE BANK LIVE     -> "BANK LIVE <256 hex>"（选中轨当前 packed patch，不写 flash）
#   STORE BANK ERASE n  -> "BANK n ERASED"
# 上游语义：27 个 128B packed patch 在一个 storage.c 对象里（A/B 0xE5000/0xE6000）；
# **PTCH = 8 + 槽号**（fm6_slot_get：< 8 是工厂槽 F1..F8）。PTCH 是 FM6 的 P_E7
# （core.h 的引擎槽第 8 项，参数 id 70）——`ENG TRACK 1 9 <preset>` 选的是**工厂预置**
# （FM6_PRESETS[i] 把 P_E7 写成 i），故 PTCH=11 要经 `PARAM 70 11`。
BANK_SLOTS = 27
BANK_PACKED_HEX = 256   # 128B packed 记录 = 256 个 hex 字符
BANK_PTCH_ID = 70       # P_E7：FM6 引擎的 8 号槽（描述符名 PTCH，范围 0..34）
BANK_PTCH_BASE = 8      # PTCH ≥ 8 读银行（FM6_NFACTORY）


def bank_hex(s: Session, cmd: str, pattern: str, label: str) -> str:
    """发命令并取回显里的 hex 记录。

    回显里**没有** hex 行（命令缺失/回 STORE ERR）时抛 InjectError——拿不到值就没法继续
    断言（RED 阶段固件还没有该命令，就在这里失败）；长度不是 128 字节只记 FAIL 并返回，
    让后续的字节比较也把差异暴露出来（不掩盖「读到了但读错了」）。"""
    for attempt in range(3):
        s.cmd(cmd)
        m = re.search(pattern, s.last, re.MULTILINE)
        if m is not None and len(m.group(1)) == BANK_PACKED_HEX:
            val = m.group(1).upper()
            s.ok(f"{label}: {len(val)} hex 字符（{BANK_PACKED_HEX // 2} 字节 packed 记录）")
            return val
        if attempt < 2:
            time.sleep(0.1)          # 启动时 USB host 日志可与行长 hex 交错；GET/LIVE 都是只读，可安全重试
    if m is None:
        raise InjectError(f"{label}: 回显缺少 hex 记录（{s.last.strip()!r}）")
    val = m.group(1).upper()
    s.fail(f"{label}: {len(val)} hex 字符（{BANK_PACKED_HEX // 2} 字节 packed 记录）")
    return val


def bank_live(s: Session) -> str:
    return bank_hex(s, "STORE BANK LIVE", r"^BANK LIVE ([0-9A-Fa-f]+)\r?$", "STORE BANK LIVE")


def bank_get(s: Session, slot: int) -> str:
    return bank_hex(s, f"STORE BANK GET {slot}", rf"^BANK {slot} GET ([0-9A-Fa-f]+)\r?$",
                    f"STORE BANK GET {slot}")


def bank_list(s: Session) -> tuple:
    """`STORE BANK LIST` → ({槽号: used}, (used, total))。缺行由调用方的数量断言暴露。"""
    s.cmd("STORE BANK LIST")
    used = {}
    for raw in s.last.splitlines():
        m = re.match(r"^B(\d+) (USED|EMPTY)$", raw.strip())
        if m:
            used[int(m.group(1))] = m.group(2) == "USED"
    m = re.search(r"^BANK COUNT used=(\d+) total=(\d+)\r?$", s.last, re.MULTILINE)
    count = (int(m.group(1)), int(m.group(2))) if m else None
    return used, count


def bank_wait_live(s: Session, want: str, timeout: float = 1.0) -> str:
    """轮询 `STORE BANK LIVE` 到 want：PTCH 改动后 patch 由渲染拍的 fm6_poll 载入
    （`fm6_poll` 在主循环/引擎锁内），命令返回不等于已经过了下一拍。"""
    deadline = time.monotonic() + timeout
    while True:
        got = bank_live(s)
        if got == want or time.monotonic() >= deadline:
            return got
        time.sleep(0.02)


def bank_normalize_fm6(s: Session, preset: int = 0) -> None:
    """把选中轨归一到 FM6 工厂预置 `preset`（FM6_PRESETS[i] 把 P_E7 写成 i ⇒ PTCH=i ⇒
    工厂 patch F<preset+1>，同步载入）。

    **两步**是必须的：`sloop_core_track` 只在 (engine, preset) 变化时应用预置，而
    `fm6_track_loaded` 才把 patch 同步写进 fm6_patch（引擎未变则是无操作）。上一轮结束时
    轨 1 就是 FM6 的某个预置（只是 PTCH 被改成 11），直接 `ENG TRACK 1 9 n` 会什么都不做、
    LIVE 读到的仍是银行槽的 patch。先换到 DIGITAL 再换回 FM6 ⇒ 必定走一次引擎变更。
    """
    s.cmd("ENG TRACK 1 1 0")
    s.expect(r"ENG TRACK k=1 engine=1 preset=0 OK",
             "⑫ ENG TRACK 1 1 0（先离开 FM6：保证下一步是「换引擎」而不是无操作）")
    s.cmd(f"ENG TRACK 1 9 {preset}")
    s.expect(rf"ENG TRACK k=1 engine=9 preset={preset} OK",
             f"⑫ ENG TRACK 1 9 {preset}（FM6 预置 {preset} ⇒ PTCH={preset} ⇒ 工厂 patch "
             f"F{preset + 1} 同步载入）")


def run_store_bank(s: Session) -> None:
    """⑫ FM6 银行 27 槽（上游 fm6_bank.c，Task 7）：

    ① 归一：`STORE AUTO OFF`（本段改轨 1 的引擎，AUTO 开着会把它写进 autosave、漂到下一轮
       的 ② h0）；槽 3/4/5 若 USED 先 ERASE；选中轨 1 → FM6 工厂预置 0（`bank_normalize_fm6`）
       ⇒ `STORE BANK LIVE` = L（工厂 patch F1 的 packed 记录）；空槽 GET 3 ⇒ `STORE ERR empty`；
    ② PUT 3（L）→ GET 3 == L（PUT/GET 往返字节一致）→ LIST `B3 USED` + COUNT used=1；
    ③ 换工厂预置 1（PTCH=1 ⇒ patch F2）⇒ L2 ≠ L（两个槽的内容可区分）→ PUT 4（L2）⇒
       GET 3 仍是 L（整银行重写不碰别的槽）、GET 4 == L2、LIST B3+B4、COUNT used=2；
    ④ 单例 ENG SELFTEST 之后**紧跟** PUT 5（中间不做任何银行读）：自检 restore 把
       `fm6_bank_cur/fm6_bank_used`（fm6_bank.c 的普通 .bss）清成 -1/0，写路径若不重扫就会
       从空副本起笔、把 B3/B4 抹掉——LIST 必须仍是 B3+B4+B5（ADR-009 §8 的判别口）；
    ⑤ ERASE 5 ⇒ B3+B4、GET 5 → empty；从未用过的槽 GET 26 → empty；
    ⑥ esptool 硬复位（`fm6_bank_boot` 的开机扫描证据）⇒ LIST 仍 B3+B4、GET 3/4 字节不变；
    ⑦ PTCH=11（= bank 槽 3）⇒ `STORE BANK LIVE` 从 F2（归一到 PTCH=1 时同步载入的工厂
       patch）变成槽 3 的 L（**银行槽的字节真的载入了轨道**，不是 init voice、也不是停在
       F2——R24：归一到 F1 会让这条断言假绿）+ `ENG TRIG synth 1 60` 出声无错；
    ⑧ ERASE 3/4 ⇒ COUNT used=0、GET 3 → empty；槽号越界（27）⇒ `STORE ERR invalid`；
    ⑨ 播放守卫：PLAY 中 PUT/ERASE ⇒ `STORE ERR playing`，停止后 COUNT 仍 0（未写）；
    ⑩ 鼓轨（选中轨 3）PUT/LIVE ⇒ `STORE ERR drum`（fm6_patch 只对合成轨存在）。
    """
    s.ser.note("⑫ FM6 银行 27 槽：live patch → PUT/GET → LIST → 自检后写路径 → 复位 → PTCH=11")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⑫ STORE AUTO OFF（本段免自动存档干扰）")
    select_track(s, 1)
    bank_normalize_fm6(s)

    used, _ = bank_list(s)
    for k in (3, 4, 5):
        if used.get(k):
            store_cmd(s, f"STORE BANK ERASE {k}", rf"^BANK {k} ERASED\r?$", f"⑫ 归一 ERASE {k}")
    used, count = bank_list(s)
    (s.ok if set(used) == set(range(BANK_SLOTS)) else s.fail)(
        f"⑫ LIST 列出全部 {BANK_SLOTS} 槽（实得 {len(used)}）")
    (s.ok if not any(used.values()) and count == (0, BANK_SLOTS) else s.fail)(
        f"⑫ 归一后 27 槽全 EMPTY（实得 used={[k for k, v in used.items() if v]} count={count}）")

    s.ser.note("⑫a 空槽 GET / LIVE：空槽回 STORE ERR empty，LIVE = 工厂 patch F1 的 packed 记录")
    store_cmd(s, "STORE BANK GET 3", r"^STORE ERR empty\r?$", "⑫ 空槽 GET 3 → STORE ERR empty")
    live1 = bank_live(s)
    print(f"  [NOTE] ⑫ L(F1)={live1[:32]}…")

    s.ser.note("⑫b PUT 3（选中轨 live patch）→ GET 3 == LIVE")
    store_cmd(s, "STORE BANK PUT 3", r"^BANK 3 SAVED\r?$", "⑫ PUT 3")
    (s.ok if bank_get(s, 3) == live1 else s.fail)("⑫ GET 3 == LIVE（PUT/GET 往返字节一致）")
    used, count = bank_list(s)
    (s.ok if used.get(3) and count == (1, BANK_SLOTS) else s.fail)(
        f"⑫ LIST → B3 USED、COUNT used=1（实得 {used.get(3)} count={count}）")

    s.ser.note("⑫c 换工厂预置 1（PTCH=1 ⇒ F2）→ L2 ≠ L → PUT 4：不碰槽 3")
    s.cmd("ENG TRACK 1 9 1")
    s.expect(r"ENG TRACK k=1 engine=9 preset=1 OK", "⑫ ENG TRACK 1 9 1（FM6 预置 1 ⇒ PTCH=1）")
    live2 = bank_live(s)
    (s.ok if live2 != live1 else s.fail)(
        f"⑫ 工厂 patch F2 的 packed 记录 ≠ F1（{live2[:16]}… vs {live1[:16]}…）")
    store_cmd(s, "STORE BANK PUT 4", r"^BANK 4 SAVED\r?$", "⑫ PUT 4（F2）")
    (s.ok if bank_get(s, 3) == live1 else s.fail)("⑫ PUT 4 后 GET 3 不变（整银行重写不碰别的槽）")
    (s.ok if bank_get(s, 4) == live2 else s.fail)("⑫ GET 4 == LIVE2")
    used, count = bank_list(s)
    (s.ok if used.get(3) and used.get(4) and count == (2, BANK_SLOTS) else s.fail)(
        f"⑫ LIST → B3+B4 USED、COUNT used=2（实得 {sorted(k for k, v in used.items() if v)} "
        f"count={count}）")

    s.ser.note("⑫d 单例 SELFTEST 后**紧跟** PUT 5（中间不做银行读）：写路径必须自己重扫")
    s.cmd("ENG AUDIO OFF")
    s.expect(r"ENG AUDIO streaming=0", "⑫ ENG AUDIO OFF")
    s.cmd("ENG SELFTEST preset/ANALOG/00_808_BOOM", timeout=90)
    store_expect(s, r"^ENG SELFTEST .*result=PASS\r?$", "⑫ 单例 selftest PASS")
    s.cmd("ENG AUDIO ON")
    s.expect(r"ENG AUDIO streaming=1", "⑫ ENG AUDIO ON")
    # selftest restore 把引擎回滚到工厂态（选中轨 0、轨 1 = DIGITAL）：重新归一到 FM6 F1；
    # 这两条命令都不读银行（PTCH=0 < FM6_NFACTORY 走工厂表），故 PUT 仍是「紧跟」。
    select_track(s, 1)
    bank_normalize_fm6(s)
    store_cmd(s, "STORE BANK PUT 5", r"^BANK 5 SAVED\r?$",
              "⑫ 自检后紧跟 PUT 5（未经过任何银行读）")
    used, count = bank_list(s)
    (s.ok if used.get(3) and used.get(4) and used.get(5) and count == (3, BANK_SLOTS) else s.fail)(
        f"⑫ 自检后 PUT 5：B3/B4/B5 均 USED（实得 "
        f"{sorted(k for k, v in used.items() if v)} count={count}）")
    (s.ok if bank_get(s, 3) == live1 else s.fail)("⑫ 自检后 GET 3 仍是 L（同银行其它槽未丢）")
    (s.ok if bank_get(s, 4) == live2 else s.fail)("⑫ 自检后 GET 4 仍是 L2")

    s.ser.note("⑫e ERASE 5 → B3+B4；GET 5/26 → STORE ERR empty")
    store_cmd(s, "STORE BANK ERASE 5", r"^BANK 5 ERASED\r?$", "⑫ ERASE 5")
    used, count = bank_list(s)
    (s.ok if used.get(3) and used.get(4) and not used.get(5) and count == (2, BANK_SLOTS) else s.fail)(
        f"⑫ ERASE 5 后 B3+B4 USED、B5 EMPTY（实得 "
        f"{sorted(k for k, v in used.items() if v)} count={count}）")
    store_cmd(s, "STORE BANK GET 5", r"^STORE ERR empty\r?$", "⑫ ERASE 后 GET 5 → empty")
    store_cmd(s, "STORE BANK GET 26", r"^STORE ERR empty\r?$", "⑫ 从未用过的槽 GET 26 → empty")

    s.ser.note("⑫f esptool 硬复位 → LIST 仍 B3+B4（fm6_bank_boot 的开机扫描）+ 字节不变")
    s.reboot()
    store_cmd(s, "STORE STATS", r"^STORE STATS ready=1 ", "⑫ 复位后 STORE STATS ready=1")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⑫ 复位后 STORE AUTO OFF")
    used, count = bank_list(s)
    (s.ok if used.get(3) and used.get(4) and count == (2, BANK_SLOTS) else s.fail)(
        f"⑫ 复位后 LIST → B3+B4 USED（实得 {sorted(k for k, v in used.items() if v)} count={count}）")
    (s.ok if bank_get(s, 3) == live1 else s.fail)("⑫ 复位后 GET 3 == L（flash 里的字节）")
    (s.ok if bank_get(s, 4) == live2 else s.fail)("⑫ 复位后 GET 4 == L2")

    # R24：归一到 PTCH=0（F1）时，槽 3 里存的正是 F1 的字节——即使 PTCH→银行的重载是死的，
    # LIVE 也仍是归一时同步载入的 F1，断言会**假绿**。故先把轨归一到 PTCH=1（工厂 F2）、
    # 断言 LIVE 是 F2 的字节（且 ≠ 槽 3 的 F1），再 `PARAM 70 11`：LIVE 必须从 F2 变成槽 3 的
    # F1'（= ⑫b 存下的 L）——只有「真的去读了银行」才会发生。
    s.ser.note("⑫g PTCH=1（工厂 F2）→ PARAM 70 11（银行槽 3）⇒ LIVE 从 F2 变成槽 3 的 F1'")
    select_track(s, 1)
    bank_normalize_fm6(s, 1)
    live_f2 = bank_live(s)
    (s.ok if live_f2 == live2 else s.fail)(
        f"⑫ 前提：PTCH=1 的 LIVE 是 F2 的字节（== ⑫c 的 L2 {live2[:16]}…；实得 {live_f2[:16]}…）")
    (s.ok if live_f2 != live1 else s.fail)(
        f"⑫ 前提：F2（{live_f2[:16]}…）≠ 槽 3 里的 F1（{live1[:16]}…）⇒ 切换可观测")
    s.cmd(f"PARAM {BANK_PTCH_ID} 11")
    s.expect(rf"PARAM track=1 id={BANK_PTCH_ID} value=11 applied=11 ", "⑫ PARAM 70 11（PTCH=11）")
    got = bank_wait_live(s, live1)
    (s.ok if got == live1 else s.fail)(
        f"⑫ PTCH=11 后 LIVE 轮询到槽 3 的字节（实得 {got[:16]}…，期望 {live1[:16]}…）")
    (s.ok if got != live_f2 else s.fail)(
        f"⑫ 真的发生了 F2 → 槽 3 的切换（不是停在归一后的 F2：{got[:16]}…）")
    s.cmd("ENG TRIG synth 1 60")
    store_expect(s, r"^ENG TRIG synth track=1 note=60 .* OK\r?$", "⑫ PTCH=11 时 ENG TRIG 出声无错")

    s.ser.note("⑫h ERASE 3/4 → COUNT used=0；槽号越界 → STORE ERR invalid")
    store_cmd(s, "STORE BANK ERASE 3", r"^BANK 3 ERASED\r?$", "⑫ ERASE 3")
    store_cmd(s, "STORE BANK ERASE 4", r"^BANK 4 ERASED\r?$", "⑫ ERASE 4")
    used, count = bank_list(s)
    (s.ok if not any(used.values()) and count == (0, BANK_SLOTS) else s.fail)(
        f"⑫ 收口后 27 槽全 EMPTY（实得 {sorted(k for k, v in used.items() if v)} count={count}）")
    store_cmd(s, "STORE BANK GET 3", r"^STORE ERR empty\r?$", "⑫ ERASE 后 GET 3 → empty")
    store_cmd(s, "STORE BANK GET 27", r"^STORE ERR invalid\r?$", "⑫ 槽号越界 GET 27 → invalid")
    store_cmd(s, "STORE BANK PUT 27", r"^STORE ERR invalid\r?$", "⑫ 槽号越界 PUT 27 → invalid")
    store_cmd(s, "STORE BANK ERASE 27", r"^STORE ERR invalid\r?$", "⑫ 槽号越界 ERASE 27 → invalid")

    s.ser.note("⑫i 播放守卫：PLAY 中 PUT/ERASE ⇒ STORE ERR playing，存储不变")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑫ UI live")
    s.cmd("TAP %d %d" % LIVE_PLAY)
    s.expect(r"-> LIVE play value=1", "⑫ TAP PLAY")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 1, "⑫ STATE SNAP playing=1")
    store_cmd(s, "STORE BANK PUT 3", r"^STORE ERR playing\r?$", "⑫ 播放中 PUT → playing")
    store_cmd(s, "STORE BANK ERASE 3", r"^STORE ERR playing\r?$", "⑫ 播放中 ERASE → playing")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑫ UI live（收口）")
    s.cmd("TAP %d %d" % LIVE_STOP)
    s.expect(r"-> LIVE stop", "⑫ TAP STOP")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 0, "⑫ STATE SNAP playing=0")
    used, count = bank_list(s)
    (s.ok if not any(used.values()) and count == (0, BANK_SLOTS) else s.fail)(
        f"⑫ 被拒的 PUT/ERASE 未写存储（实得 {sorted(k for k, v in used.items() if v)} count={count}）")

    s.ser.note("⑫j 鼓轨（选中轨 3）：fm6_patch 只对合成轨存在 ⇒ PUT/LIVE 回 STORE ERR drum")
    select_track(s, 3)
    store_cmd(s, "STORE BANK PUT 3", r"^STORE ERR drum\r?$", "⑫ 鼓轨 PUT → STORE ERR drum")
    store_cmd(s, "STORE BANK LIVE", r"^STORE ERR drum\r?$", "⑫ 鼓轨 LIVE → STORE ERR drum")
    select_track(s, 0)


def store_test_diag(s: Session, tag: str) -> None:
    """`STORE TEST` 的内部诊断（Task 8 评审 minor 1/2）：seq 的双向胜者（copy1→copy0）与
    三个 arm 场景的故障分类/胜出副本。缺任一行即失败。"""
    store_expect(s, r"sloop_store: STORE TEST seq: v2 winner=copy1 seq=2 ok=1; "
                    r"v3 winner=copy0 seq=3 ok=1",
                 f"{tag} seq 双向（v2→copy1、v3→copy0）")
    for case, op in (("erase-fail", "erase"), ("half-write", "prog-payload"),
                     ("header-fail", "prog-header")):
        store_expect(s, rf"sloop_store: STORE TEST {case}: faults=1 armed=0 op={op} "
                        r"survivor=copy1",
                     f"{tag} {case}: faults=1 op={op} survivor=copy1")


def run_store_torn(s: Session) -> None:
    """⑬ 设备侧 torn-write 故障注入套件（Task 8）：`STORE TEST` 的六场景。

    对象 = OBJ_SETTINGS（P4-B 不写设置；套件内部 `st_load` 快照 / `st_save` 恢复——
    **破坏性**诊断，console 帮助里写明）。六个场景全部由固件断言（返回
    `STORE TEST PASS 6/6` / `STORE TEST FAIL <name>`），脚本断言结果令牌与「故障真的
    走到 HAL」，不让套件自证：

    ① **HAL 故障探针**（脚本可见的 `STORE STATS` 证据）：**先给槽 3 存一份工程**（erase
       空槽现在不写 flash，见下）→ `STORE FAULT 1` → `STORE PROJ ERASE 3`。erase 是
       `st_save` 的第一次写操作 ⇒ 命中故障 ⇒ `STORE ERR save`；`STORE STATS` 的
       `faults=1 armed=0` 证明命中一次且自动解除（故障不会漏到后续命令）；槽 3 的**旧
       副本仍在**（`STORE PROJ LIST` 仍 USED、`STORE PROJ FIELDS 3` 可读——被拒的擦除
       没落盘）；`STORE FAULT CLEAR` 回 `cleared taken=1`（计数器看到的命中次数），随后
       正常 ERASE 3 收口。
    ② `STORE TEST` ⇒ `STORE TEST PASS 6/6`；`STORE STATS` 的 faults=0 armed=0（套件
       结束必须 `fault_clear`，否则下一次写命令会被残留注入打坏）。
    ③ 再跑一次 ⇒ 仍 PASS 6/6（套件结束恢复了设置对象，场景可重复）。
    ④ 播放中 `STORE TEST` ⇒ `STORE ERR playing`（与其它写 API 同一走带守卫；守卫在取
       锁/快照**之前**，故这次拒绝不消费故障、也碰不到设置对象），停止后再跑 ⇒ PASS 6/6。
       收口 LIST 槽 3 仍 EMPTY。

    另外断言套件的内部诊断日志（Task 8 评审 minor 2）：`seq` 的**双向**判定
    （v2 在 copy1 胜、v3 回 copy0 胜——不是「永远偏好 B」）与三个 arm 场景的
    `faults=1 op=<erase|prog-payload|prog-header> survivor=copy1`。这些是套件内部断言的
    可读投影：日志缺行 = 断言消失，不能只靠代码。
    """
    s.ser.note("⑬ 设备侧 torn-write 套件：HAL 故障探针 + STORE TEST 六场景")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⑬ STORE AUTO OFF")
    ensure_stopped(s)
    s.cmd("STORE STATS")
    store_expect(s, r"^STORE STATS ready=1 .*faults=0 armed=0 ",
                 "⑬ 起点 STORE STATS faults=0 armed=0（无残留注入）")

    s.ser.note("⑬a HAL 故障探针：槽 3 有旧副本 → FAULT 1 命中擦除 ⇒ STORE ERR save")
    proj_erase(s, 3, "⑬a 归一 ERASE 3（诊断槽为空）")
    store_cmd(s, "STORE PROJ SAVE 3", r"^PROJ 3 SAVED hash=[0-9A-F]{8}\r?$",
              "⑬a SAVE 3（给擦除一个非空槽：空槽不写 flash）")
    store_cmd(s, "STORE FAULT 1", r"^STORE FAULT armed nth=1 half=0\r?$", "⑬a STORE FAULT 1")
    store_cmd(s, "STORE PROJ ERASE 3", r"^STORE ERR save\r?$",
              "⑬a 擦除命中故障 → STORE ERR save（第一次写操作）")
    s.cmd("STORE STATS")
    store_expect(s, r"^STORE STATS ready=1 .*faults=1 armed=0 ",
                 "⑬a STORE STATS faults=1 armed=0（命中一次并自动解除）")
    s.cmd("STORE PROJ LIST")
    store_expect(s, r"^PROJ 3 USED hash=[0-9A-F]{8}\r?$", "⑬a LIST 槽 3 仍 USED（被拒的擦除没落盘）")
    s.cmd("STORE PROJ FIELDS 3")
    store_expect(s, r"^PROJ 3 FIELDS fmt=6 ",
                 "⑬a FIELDS 3 仍可读（flash 侧旧副本完好；LIST 只证 RAM 槽）")
    store_cmd(s, "STORE FAULT CLEAR", r"^STORE FAULT cleared taken=1\r?$",
              "⑬a FAULT CLEAR cleared taken=1")
    proj_erase(s, 3, "⑬a 探针收口 ERASE 3（旧副本清掉）")

    s.ser.note("⑬b STORE TEST ⇒ PASS 6/6；套件清故障（faults=0 armed=0）")
    store_cmd(s, "STORE TEST", r"^STORE TEST PASS 6/6\r?$", "⑬b STORE TEST PASS 6/6")
    store_test_diag(s, "⑬b")
    s.cmd("STORE STATS")
    store_expect(s, r"^STORE STATS ready=1 .*faults=0 armed=0 ",
                 "⑬b 套件结束 STORE STATS faults=0 armed=0（fault_clear）")

    s.ser.note("⑬c 再跑一次 ⇒ 仍 PASS 6/6（快照恢复后场景可重复）")
    store_cmd(s, "STORE TEST", r"^STORE TEST PASS 6/6\r?$", "⑬c STORE TEST 第二轮 PASS 6/6")

    s.ser.note("⑬d 播放守卫：PLAY 中 STORE TEST ⇒ playing；停止后仍 PASS 6/6")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑬d UI live")
    s.cmd("TAP %d %d" % LIVE_PLAY)
    s.expect(r"-> LIVE play value=1", "⑬d TAP PLAY")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 1, "⑬d STATE SNAP playing=1")
    store_cmd(s, "STORE TEST", r"^STORE ERR playing\r?$", "⑬d 播放中 STORE TEST → STORE ERR playing")
    s.cmd("TAP %d %d" % LIVE_STOP)
    s.expect(r"-> LIVE stop", "⑬d TAP STOP")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 0, "⑬d STATE SNAP playing=0")
    store_cmd(s, "STORE TEST", r"^STORE TEST PASS 6/6\r?$",
              "⑬d 停止后 STORE TEST PASS 6/6（播放中的拒绝早于取锁/快照，套件仍可跑）")
    s.cmd("STORE PROJ LIST")
    store_expect(s, r"^PROJ 3 EMPTY\r?$", "⑬d 收口 LIST 槽 3 EMPTY")


# ------------------------------------------------ ⑭ 旧格式 fixture（FUN5/FUN4/FUN1） ---
def store_proj_slots(s: Session) -> dict:
    """`STORE PROJ LIST` → {槽号: "USED hash=XXXXXXXX" / "EMPTY"}（槽 0–2 的「未被动过」判据）"""
    s.cmd("STORE PROJ LIST")
    out = {}
    for raw in s.last.splitlines():
        m = re.match(r"^PROJ (\d+) (USED hash=[0-9A-F]{8}|EMPTY)\r?$", raw.strip())
        if m:
            out[int(m.group(1))] = m.group(2)
    return out


def store_fields_read(s: Session, slot: int = 3):
    """`STORE PROJ FIELDS <slot>` → (键顺序列表, {key: value}, 原始行)。

    行首 `PROJ <slot> FIELDS ` 之后的每个 token 是 `key=value`；键顺序即固件的固定打印序
    （脚本与生成器共用 field_keys()，顺序错也判失败）。"""
    s.cmd(f"STORE PROJ FIELDS {slot}")
    line = None
    for raw in s.last.splitlines():
        if raw.strip().startswith(f"PROJ {slot} FIELDS "):
            line = raw.strip()
    if line is None:
        raise InjectError(f"STORE PROJ FIELDS {slot}: 回显缺少 `PROJ {slot} FIELDS ` 行"
                          f"（响应 {s.last.strip()[-300:]!r}）")
    keys, vals = [], {}
    for tok in line.split()[3:]:
        key, sep, value = tok.partition("=")
        if not sep:
            raise InjectError(f"STORE PROJ FIELDS {slot}: token {tok!r} 不是 key=value")
        keys.append(key)
        vals[key] = value
    return keys, vals, line


def store_fields_expect(s: Session, expected: dict, order: list, label: str) -> None:
    """逐项比对：键顺序一致 + 62 项全部相等（任何一项不同都单独 FAIL，带值）。"""
    keys, vals, line = store_fields_read(s)
    (s.ok if keys == order else s.fail)(
        f"{label} 键顺序 == 生成器的 field_keys()（实得 {len(keys)} 键）")
    bad = [(k, expected.get(k), vals.get(k)) for k in order if vals.get(k) != str(expected.get(k))]
    for k in order:
        (s.ok if vals.get(k) == str(expected.get(k)) else s.fail)(
            f"{label} {k}={vals.get(k)}（期望 {expected.get(k)}）")
    s.ser.note(f"{label} 行（{len(keys)} 项，{len(bad)} 项不符）：{line}")


def store_raw_grammar(s: Session) -> None:
    """RAW 通道的语法/错误令牌（不含 fixture）：超长、越界块、未 BEGIN、不完整、ABORT，
    以及 R27/R28 的三条：长度上限 = 3,840（一个 flash 对象的 payload）、穿插其它 STORE
    子命令会丢弃未完成上传（END 回 invalid、不落盘、之后可重新上传）、播放中 END 拒绝。"""
    s.ser.note("⑭a STORE RAW 语法与错误令牌：size / invalid / ABORT / R27 / R28")
    store_cmd(s, "STORE RAW BEGIN 4097", r"^STORE ERR size\r?$",
              "⑭a BEGIN 4097（> 3,840）→ STORE ERR size")
    store_cmd(s, "STORE RAW BEGIN 3841", r"^STORE ERR size\r?$",
              "⑭a BEGIN 3841（= ST_PAYLOAD_MAX + 1）→ 当场 size，不等到 END 的 save")
    store_cmd(s, "STORE RAW BEGIN 3840", r"^STORE RAW BEGIN len=3840\r?$",
              "⑭a BEGIN 3840（= ST_PAYLOAD_MAX）接受")
    store_cmd(s, "STORE RAW ABORT", r"^STORE RAW ABORTED\r?$", "⑭a 收口 ABORT")
    store_cmd(s, "STORE RAW BEGIN 2", r"^STORE RAW BEGIN len=2\r?$", "⑭a BEGIN 2")
    store_cmd(s, "STORE RAW 010203", r"^STORE ERR size\r?$",
              "⑭a 追加 3B 超过声明的 2B → STORE ERR size")
    store_cmd(s, "STORE RAW ABORT", r"^STORE RAW ABORTED\r?$", "⑭a ABORT")
    store_cmd(s, "STORE RAW END project 3", r"^STORE ERR invalid\r?$",
              "⑭a 未 BEGIN 的 END → STORE ERR invalid")
    store_cmd(s, "STORE RAW BEGIN 4", r"^STORE RAW BEGIN len=4\r?$", "⑭a BEGIN 4")
    store_cmd(s, "STORE RAW 0102", r"^STORE RAW received=2\r?$", "⑭a 追加 2B")
    store_cmd(s, "STORE RAW END project 3", r"^STORE ERR invalid\r?$",
              "⑭a 只收到 2/4 字节的 END → STORE ERR invalid（不写 flash）")
    store_cmd(s, "STORE RAW ABORT", r"^STORE RAW ABORTED\r?$", "⑭a 收口 ABORT")
    s.cmd("STORE PROJ LIST")
    store_expect(s, r"^PROJ 3 EMPTY\r?$", "⑭a 被拒的 END 没写槽 3（仍 EMPTY）")

    s.ser.note("⑭a2 R27：上传中途穿插其它 STORE 子命令 ⇒ 未完成上传被丢弃，END 回 invalid")
    store_cmd(s, "STORE RAW BEGIN 4", r"^STORE RAW BEGIN len=4\r?$", "⑭a2 BEGIN 4")
    store_cmd(s, "STORE RAW AABB", r"^STORE RAW received=2\r?$", "⑭a2 追加 2B")
    store_cmd(s, "STORE PROJ LIST", r"^PROJ 0 (USED|EMPTY)", "⑭a2 穿插 STORE PROJ LIST")
    store_cmd(s, "STORE RAW CCDD", r"^STORE ERR invalid\r?$",
              "⑭a2 穿插命令后的追加 → invalid（上传已被丢弃，状态机不再接受数据）")
    store_cmd(s, "STORE RAW END project 3", r"^STORE ERR invalid\r?$",
              "⑭a2 END → invalid（不会把别人的字节写进 flash）")
    s.cmd("STORE PROJ LIST")
    store_expect(s, r"^PROJ 3 EMPTY\r?$", "⑭a2 被丢弃的上传没有落盘（槽 3 仍 EMPTY）")
    store_cmd(s, "STORE RAW BEGIN 3", r"^STORE RAW BEGIN len=3\r?$", "⑭a2 重新 BEGIN 3")
    store_cmd(s, "STORE RAW 010203", r"^STORE RAW received=3\r?$", "⑭a2 追加 3B")
    store_cmd(s, "STORE RAW END project 3", r"^STORE RAW END project 3 saved len=3\r?$",
              "⑭a2 新上传仍能 END（状态机已复位）")
    proj_erase(s, 3, "⑭a2 收口 ERASE 3")

    s.ser.note("⑭a3 R28：播放中 STORE RAW END 拒绝（写 API 的走带守卫）")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑭a3 UI live")
    s.cmd("TAP %d %d" % LIVE_PLAY)
    s.expect(r"-> LIVE play value=1", "⑭a3 TAP PLAY")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 1, "⑭a3 STATE SNAP playing=1")
    store_cmd(s, "STORE RAW BEGIN 4", r"^STORE RAW BEGIN len=4\r?$",
              "⑭a3 播放中 BEGIN 允许（只写暂存）")
    store_cmd(s, "STORE RAW AABB", r"^STORE RAW received=2\r?$", "⑭a3 播放中追加 2B")
    store_cmd(s, "STORE RAW END project 3", r"^STORE ERR playing\r?$",
              "⑭a3 播放中 END → STORE ERR playing（未写 flash、上传态保持）")
    s.cmd("STORE PROJ LIST")
    store_expect(s, r"^PROJ 3 EMPTY\r?$", "⑭a3 播放中的 END 没落盘（槽 3 仍 EMPTY）")
    s.cmd("TAP %d %d" % LIVE_STOP)
    s.expect(r"-> LIVE stop", "⑭a3 TAP STOP")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 0, "⑭a3 STATE SNAP playing=0")
    store_cmd(s, "STORE RAW ABORT", r"^STORE RAW ABORTED\r?$", "⑭a3 收口 ABORT")


def run_store_fields(s: Session) -> None:
    """⑭ 旧格式兼容门禁（Task 9，spec §6.3）：FUN5/FUN4/FUN1 fixture 经 `STORE RAW` 上传到
    诊断槽 3 → `STORE PROJ LOAD 3` → `STORE PROJ FIELDS 3` 与生成器的 62 项期望逐项比对。

    为什么需要这条通道：console 单行放不下 3,816B（一行 ≤240 hex = 120B：USB-Serial-JTAG
    驱动 RX 环 256B，整行必须一次入环），firmware 用 `STORE RAW BEGIN/<hex>/END` 把
    payload 原样交给 `st_save`（CRC/提交头由 storage.c 生成），`scripts/store_raw.py`
    是同一实现（独立入口/注入场景共用）。

    期望值的来源（独立性）：`scripts/gen_project_fixtures.py` 按上游 `project.c` 的
    结构体与 `tests/project_test.c` 的构造器**生成字节**，再用 Python 独立实现的上游
    转换（proj_from_v5/v4、v1→v3→v6）从字节算出字段；`--host-check` 另用 vendored
    `project.c` 的宿主程序交叉校验（`scripts/fixture_host_check.c`）。故固件侧 FIELDS
    若错（字段/偏移/转换），比对必红——不是拿固件输出当期望。

    断言：
      ① 槽 0–2 的 `PROJ LIST` 行逐字节不变（诊断槽 3 专用）；
      ② 三个 fixture 各：RAW 上传 → LOAD 3 回 `PROJ 3 LOADED` → LIST 槽 3 USED →
         FIELDS 3 的 62 项（含键顺序）与 expected.json 一致；
      ③ 截断 fixture（fun5[:100]）：`STORE PROJ LOAD 3` 回 `STORE ERR invalid`（对象存在但
         不是任何已知格式——与「空槽」的 empty 区分），`STORE LIVEHASH` 不变（LOAD 在
         导入失败处退出，从未 proj_apply），`FIELDS 3` 同样回 invalid；收口 ERASE 3。
    """
    s.ser.note("⑭ 旧格式兼容：生成 FUN5/FUN4/FUN1 fixture（含 expected.json）")
    out_dir = s.out_dir / f"fixtures-{s.stamp}"
    doc = fixtures.generate(out_dir)
    order = doc["order"]
    print(f"  [NOTE] ⑭ fixtures → {out_dir}（{len(order)} 项/格式）")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⑭ STORE AUTO OFF（本段不写 autosave）")
    ensure_stopped(s)
    proj_erase(s, 3, "⑭ 归一 ERASE 3")
    before = store_proj_slots(s)
    (s.ok if all(i in before for i in range(4)) else s.fail)(
        f"⑭ PROJ LIST 列出 4 槽（{before}）")

    store_raw_grammar(s)

    for key in ("fun5", "fun4", "fun1"):
        data = (out_dir / f"{key}.bin").read_bytes()
        s.ser.note(f"⑭b {key}.bin（{len(data)}B）→ STORE RAW → LOAD 3 → FIELDS 3")
        proj_erase(s, 3, f"⑭ {key} 归一 ERASE 3")
        store_raw.upload_raw(s.cmd, data, "project", 3)
        s.ok(f"⑭ {key} STORE RAW 上传（{len(data)}B，{(len(data) + 119) // 120} 块）")
        store_cmd(s, "STORE PROJ LOAD 3", rf"^PROJ 3 LOADED hash={STORE_HASH8}\r?$",
                  f"⑭ {key} LOAD 3（proj_import + proj_apply）")
        slots = store_proj_slots(s)
        (s.ok if slots.get(3, "").startswith("USED") else s.fail)(
            f"⑭ {key} LIST 槽 3 USED（{slots.get(3)}）")
        store_fields_expect(s, doc["fixtures"][key], order, f"⑭ {key} FIELDS 3")

    s.ser.note("⑭c 截断 FUN5（前 100B）：LOAD 3 → STORE ERR invalid，LIVEHASH 不变")
    truncated = (out_dir / "fun5.bin").read_bytes()[:100]
    proj_erase(s, 3, "⑭c 归一 ERASE 3")
    live = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8, "⑭c 截断前的 LIVEHASH")
    store_raw.upload_raw(s.cmd, truncated, "project", 3)
    s.ok(f"⑭c 截断 fixture 上传（{len(truncated)}B）")
    store_cmd(s, "STORE PROJ LOAD 3", r"^STORE ERR invalid\r?$",
              "⑭c 截断对象 LOAD 3 → STORE ERR invalid（不是空槽的 empty）")
    (s.ok if store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                        "⑭c LOAD 失败后的 LIVEHASH") == live else s.fail)(
        f"⑭c LIVEHASH 不变（{live:08X}；LOAD 在导入失败处退出，从未 proj_apply）")
    store_cmd(s, "STORE PROJ FIELDS 3", r"^STORE ERR invalid\r?$",
              "⑭c FIELDS 3 也回 STORE ERR invalid（st_load 成功但 proj_import 拒绝）")
    store_cmd(s, "STORE PROJ LOAD 9", r"^STORE ERR invalid\r?$", "⑭c 槽号越界 LOAD 9 → invalid")

    s.ser.note("⑭d 收口：ERASE 3；槽 0–2 与 ⑭ 开始时逐字节相同")
    proj_erase(s, 3, "⑭d 收口 ERASE 3")
    after = store_proj_slots(s)
    untouched = {i: before.get(i) for i in range(3)}
    (s.ok if {i: after.get(i) for i in range(3)} == untouched else s.fail)(
        f"⑭d 槽 0–2 未被触碰（{untouched} vs { {i: after.get(i) for i in range(3)} }）")
    (s.ok if after.get(3) == "EMPTY" else s.fail)(
        f"⑭d 槽 3 收口 EMPTY（{after.get(3)}）")


# ---- FILE 组（PROJECTS / PRESETS 页，P4-B Task 12）----
# 几何与 page_projects.c / page_presets.c 的布局宏同源（屏幕绝对坐标 = 页内 + 72）：
# PROJECTS 卡 296×400 @ (24 + k·312, 100)，卡内按钮 100×40 @ x=98、y=170/234/298；
# PRESETS 格 144×72 @ (30 + c·152, 88 + r·80)，底部按钮 100×40 @ y=460、x=24/140/256。
PROJ_CARD_X0, PROJ_CARD_Y, PROJ_CARD_W, PROJ_CARD_H, PROJ_CARD_PITCH = 24, 100, 296, 400, 312
PROJ_BTN_X, PROJ_BTN_Y0, PROJ_BTN_W, PROJ_BTN_H, PROJ_BTN_PITCH = 98, 170, 100, 40, 64
PRE_CELL_X0, PRE_CELL_Y0, PRE_CELL_W, PRE_CELL_H = 30, 88, 144, 72
PRE_CELL_PITCH_X, PRE_CELL_PITCH_Y = 152, 80
PRE_BTN_X0, PRE_BTN_Y, PRE_BTN_W, PRE_BTN_H, PRE_BTN_PITCH = 24, 460, 100, 40, 116
FILE_ACT_NAMES = ("save", "load", "erase")
# 状态行（两页共用：页内 (24,20) 28pt，宽 1200）；OK=轨绿、STOP/ERROR/NO STORAGE=
# UI_ERROR、DRUM=UI_ACCENT、EMPTY/初始=UI_TEXT_DIM（theme.h 的 ui_file_status_text）。
FILE_STATUS_BOX = (24, 72 + 18, 720, 72 + 62)


def proj_card_xy(k: int) -> tuple:
    """PROJECTS 卡 k 的字母区中心（屏幕绝对坐标；x 在卡内按钮列 x=98 左侧）。"""
    return (PROJ_CARD_X0 + k * PROJ_CARD_PITCH + 56, 72 + PROJ_CARD_Y + 70)


def proj_btn_xy(k: int, act: int) -> tuple:
    """PROJECTS 卡 k 的第 act 个按钮中心（0=SAVE 1=LOAD 2=ERASE）。"""
    return (PROJ_CARD_X0 + k * PROJ_CARD_PITCH + PROJ_BTN_X + PROJ_BTN_W // 2,
            72 + PROJ_CARD_Y + PROJ_BTN_Y0 + act * PROJ_BTN_PITCH + PROJ_BTN_H // 2)


def pre_cell_xy(slot: int) -> tuple:
    """PRESETS 槽 slot（0..31，行优先 4×8）中心。"""
    r, c = divmod(slot, 8)
    return (PRE_CELL_X0 + c * PRE_CELL_PITCH_X + PRE_CELL_W // 2,
            72 + PRE_CELL_Y0 + r * PRE_CELL_PITCH_Y + PRE_CELL_H // 2)


def pre_btn_xy(layout: int) -> tuple:
    """PRESETS 底部按钮的**点击**中心（版面 0=LOAD 1=SAVE 2=ERASE）。

    版面顺序 ≠ 动作语义（page_presets.c 的 k_btn_act：LOAD=1/SAVE=0/ERASE=2，
    TAP 回显的 action= 是语义名）——几何只按版面 x 计算。"""
    return (PRE_BTN_X0 + layout * PRE_BTN_PITCH + PRE_BTN_W // 2,
            72 + PRE_BTN_Y + PRE_BTN_H // 2)


def proj_btn_probe(k: int, act: int) -> tuple:
    """PROJECTS 按钮的**像素探针**点：按钮内左侧 12px（避开居中文本的字形）。"""
    return (PROJ_CARD_X0 + k * PROJ_CARD_PITCH + PROJ_BTN_X + 12,
            72 + PROJ_CARD_Y + PROJ_BTN_Y0 + act * PROJ_BTN_PITCH + PROJ_BTN_H // 2)


def pre_btn_probe(layout: int) -> tuple:
    """PRESETS 按钮的像素探针点（按钮内左侧 12px，避开居中文本的字形）。"""
    return (PRE_BTN_X0 + layout * PRE_BTN_PITCH + 12, 72 + PRE_BTN_Y + PRE_BTN_H // 2)


def file_action(s: Session, page: str, xy: tuple, slot: int, act: int, want: str,
                label: str) -> None:
    """TAP 一个 FILE 页动作按钮，断言回显里的槽号/动作/**状态行文案**。

    状态行文案是 TAP 回显的一部分（console 从 `sloop_ui_file_status_text()` 取，
    与屏幕上的文本同源），所以「播放中 → STOP BEFORE SAVE」是机器可判的。"""
    s.cmd("TAP %d %d" % xy)
    s.expect(rf'-> FILE {page} slot={slot} action={FILE_ACT_NAMES[act]} '
             rf'status="{re.escape(want)}"', label)


def file_keys(s: Session, code: int, times: int = 1, label: str = "") -> None:
    """FILE 页键盘：←/→（0x4A/0x4C）改选中槽、ENTER（0x3D）= LOAD。按下沿触发。"""
    for _ in range(times):
        s.cmd(f"KEY {code} down")
        s.cmd(f"KEY {code} up")
    if label:
        s.ok(label)


def key_space(s: Session) -> None:
    """space（0x4D）= 播放/停止切换（InputManager 的 ACT_PLAY_TOGGLE）。"""
    s.cmd("KEY 0x4D down")
    s.cmd("KEY 0x4D up")


def run_store_file(s: Session) -> None:
    """⓯ FILE 组两页（Task 12）：TAP 动作与 console 命令走**同一动作函数**的机器证明。

    判据链（不是「页面画出来了」）：
      - PROJECTS：TAP 卡 k 的 SAVE ⇒ `STORE PROJ LIST` 槽 k USED 且 `HASH k` == SAVE 前的
        `LIVEHASH`；改 BPM 后 TAP LOAD ⇒ `LIVEHASH` 回到保存值、`STATE SNAP bpm` 回到
        保存时的值；TAP ERASE ⇒ 槽 EMPTY 且 LIVEHASH 不变（擦除不动引擎）；
      - 键盘：TAP 卡 0 把选中槽归零 → `→`×3 + `ENTER` ⇒ LOAD 落在**槽 3**（选中槽已移动，
        否则 LOAD 0 空槽不会改引擎）；
      - 播放中 TAP SAVE ⇒ 状态行 `STOP BEFORE SAVE` 且 `STORE PROJ LIST` 逐字节不变；
      - PRESETS：TAP 槽 3 + SAVE ⇒ `PRESET 3 USED ANALOG ANALOG 04`；换引擎后 TAP LOAD ⇒
        `ENG SNAP` 的 engine/preset 回到预置里的值；键盘 `→`×3 + ENTER 同样生效；
        鼓轨 SAVE ⇒ 状态行 `DRUM TRACK: NO SOUND`；播放中 SAVE ⇒ `STOP BEFORE SAVE`；
      - `UI MEM`：FILE 组 built/sum_delta/sum_est 与两页 `delta ≤ est`；
      - 离开 FILE 组后两页回 `unbuilt`（组作用域生命周期，ADR-005 §3）。
    """
    s.ser.note("⓯ FILE 组：PROJECTS（卡/SAVE/LOAD/ERASE/键盘 ←→ ENTER/播放拒绝）"
               "+ PRESETS（32 槽/换引擎 LOAD/鼓轨/播放拒绝）+ 组作用域")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⓯ STORE AUTO OFF（本段不写 autosave）")
    ensure_stopped(s)
    select_track(s, 0)
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "⓯ 归一轨 0 = ANALOG 预置 0")
    for i in range(4):
        proj_erase(s, i, f"⓯ 归一 ERASE PROJ {i}")
    for i in (0, 1, 3):
        store_cmd(s, f"STORE PRESET ERASE {i}", rf"^PRESET {i} ERASED\r?$",
                  f"⓯ 归一 ERASE PRESET {i}")

    # ---------- PROJECTS 页：注册 / 池水位 / 空态截屏 ----------
    s.cmd("UI projects")
    s.expect(r"UI page=projects \(9\)", "⓯ UI projects（FILE 组页面已注册）")
    mem = param_mem(s)
    (s.ok if mem["head"]["group"] == "FILE" else s.fail)(
        f"⓯ UI MEM group={mem['head']['group']}（期望 FILE）")
    gr = mem["groups"]["FILE"]
    (s.ok if gr["built"] == 1 and gr["sum_est"] > 0 else s.fail)(
        f"⓯ FILE built={gr['built']} sum_est={gr['sum_est']}（期望 1 / 两页 est 之和 > 0）")
    pg = mem["pages"].get(9, ("?", 0, 0))
    (s.ok if pg[0] == "built" and 0 < pg[2] <= pg[1] else s.fail)(
        f"⓯ PROJECTS state={pg[0]} delta={pg[2]} ≤ est={pg[1]}")
    (s.ok if 0 < gr["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"⓯ FILE build_ms={gr['build_ms']}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}）")

    img = s.capture("task-12-projects-empty")
    # 初始**无选中槽**：提示 "SELECT A SLOT" 时没有任何卡被描边成已选（minor 6）
    s.probe(img, "⓯ 卡 0 未选中底（初始无选中槽）", PROJ_CARD_X0 + 40, 72 + PROJ_CARD_Y + 200,
            C_PANEL, 8)
    s.probe(img, "⓯ 卡 1 未选中底", PROJ_CARD_X0 + PROJ_CARD_PITCH + 40,
            72 + PROJ_CARD_Y + 200, C_PANEL, 8)
    s.probe(img, "⓯ 卡 0 未选中描边（3px）", PROJ_CARD_X0 + 100, 72 + PROJ_CARD_Y - 3,
            C_PANEL_HI, 10)
    s.probe(img, "⓯ SAVE 按钮底（卡 0）", *proj_btn_probe(0, 0), C_GREEN)
    s.probe(img, "⓯ LOAD 按钮底（卡 0）", *proj_btn_probe(0, 1), C_YELLOW)
    s.probe(img, "⓯ ERASE 按钮底（卡 0）", *proj_btn_probe(0, 2), C_ORANGE)
    s.probe_region(img, "⓯ 状态行初始文本（SELECT A SLOT 灰字）", FILE_STATUS_BOX, C_TEXT_DIM,
                   24, 20)
    s.probe(img, "⓯ 组签选中（FILE）", *C_TAB_FILE, C_YELLOW)
    s.probe(img, "⓯ 子签选中（PROJECTS）", *C_TAB_PROJECTS, C_YELLOW)
    s.probe(img, "⓯ 子签未选中（PRESETS）", *C_TAB_PRESETS, C_PANEL_HI, 10)

    # 点卡设选中槽（TAP 与物理点击同一动作函数；回显 kind/slot）
    s.cmd("TAP %d %d" % proj_card_xy(1))
    s.expect(r"-> FILE projects slot=1 select", "⓯ TAP 卡 1 设选中槽")

    # ---------- TAP SAVE：槽 2 USED 且 hash == 捕获 ----------
    b0 = store_bpm(s)
    live = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8, "⓯ SAVE 前的 LIVEHASH")
    (s.ok if live != 0 else s.fail)(f"⓯ LIVEHASH={live:08X} 非零（捕获有效）")
    file_action(s, "projects", proj_btn_xy(2, 0), 2, 0, "SAVE OK", "⓯ TAP SAVE（卡 2）→ SAVE OK")
    store_cmd(s, "STORE PROJ LIST", r"^PROJ 0 EMPTY\r?$", "⓯ TAP SAVE 只写槽 2（槽 0 EMPTY）")
    saved = store_expect(s, rf"^PROJ 2 USED hash={STORE_HASH8}\r?$", "⓯ TAP SAVE 后 LIST 槽 2 USED")
    (s.ok if int(saved.group(1), 16) == live else s.fail)(
        f"⓯ 槽 2 的 hash {int(saved.group(1), 16):08X} == SAVE 前 LIVEHASH {live:08X}")
    (s.ok if store_hash(s, "STORE PROJ HASH 2", r"^PROJ 2 HASH=" + STORE_HASH8,
                        "⓯ HASH 2（RAM 槽）") == live else s.fail)("⓯ HASH 2 == LIVEHASH")

    img = s.capture("task-12-projects-used")
    s.probe(img, "⓯ 卡 2 选中底（SAVE 后）", PROJ_CARD_X0 + 2 * PROJ_CARD_PITCH + 40,
            72 + PROJ_CARD_Y + 200, C_PANEL_SEL, 8)
    s.probe(img, "⓯ 卡 0 未选中底（SAVE 后）", PROJ_CARD_X0 + 40, 72 + PROJ_CARD_Y + 200,
            C_PANEL, 8)
    s.probe(img, "⓯ 卡 2 选中描边（SAVE 后）", PROJ_CARD_X0 + 2 * PROJ_CARD_PITCH + 100,
            72 + PROJ_CARD_Y - 3, C_YELLOW)
    s.probe_region(img, "⓯ 状态行文本（SAVE OK 绿字）", FILE_STATUS_BOX, C_GREEN, 24, 20)
    s.probe_region(img, f"⓯ 卡 2 详情区文本（USED + hash 前 4 位）",
                   (PROJ_CARD_X0 + 2 * PROJ_CARD_PITCH + 8, 72 + PROJ_CARD_Y + 76,
                    PROJ_CARD_X0 + 2 * PROJ_CARD_PITCH + 170, 72 + PROJ_CARD_Y + 130),
                   C_TEXT, 24, 40)

    # ---------- TAP LOAD：改值后回到保存时的引擎状态 ----------
    other = 120 if b0 != 120 else 100
    store_cmd(s, f"PARAM GLOBAL 0 {other}", rf"^PARAM GLOBAL id=0 value={other} applied={other} ",
              f"⓯ 改 BPM={other}（LOAD 的判别力）")
    (s.ok if store_bpm(s) == other else s.fail)(f"⓯ STATE SNAP bpm={other}")
    (s.ok if store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                        "⓯ 改值后 LIVEHASH") != live else s.fail)(
        "⓯ 改值后 LIVEHASH ≠ 保存值（LOAD 有判别力）")
    file_action(s, "projects", proj_btn_xy(2, 1), 2, 1, "LOAD OK", "⓯ TAP LOAD（卡 2）→ LOAD OK")
    (s.ok if store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                        "⓯ LOAD 后 LIVEHASH") == live else s.fail)(
        f"⓯ TAP LOAD 后 LIVEHASH == 保存值 {live:08X}")
    (s.ok if store_bpm_settled(s, b0) else s.fail)(
        f"⓯ STATE SNAP bpm={b0}（LOAD 恢复保存时的值）")

    # ---------- TAP ERASE：槽空、引擎不变 ----------
    file_action(s, "projects", proj_btn_xy(2, 2), 2, 2, "ERASE OK", "⓯ TAP ERASE（卡 2）→ ERASE OK")
    store_cmd(s, "STORE PROJ LIST", r"^PROJ 2 EMPTY\r?$", "⓯ TAP ERASE 后槽 2 EMPTY")
    (s.ok if store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                        "⓯ ERASE 后 LIVEHASH") == live else s.fail)(
        "⓯ ERASE 不动引擎（LIVEHASH 不变）")

    # ---------- 键盘：←/→ 选槽 + ENTER = LOAD（从「无选中」开始） ----------
    # 槽 3 存一份（TAP 卡 3 的 SAVE）→ 离开并重进 FILE（组作用域重建把选中态复位）→
    # 改 BPM → `→`×4（无选中 → A→B→C→D）+ ENTER。若 → 没移动选中槽，ENTER 不动作
    # ⇒ LIVEHASH 停在改后的值（判别力来自「选中槽必须移动」）。
    file_action(s, "projects", proj_btn_xy(3, 0), 3, 0, "SAVE OK", "⓯ TAP SAVE（卡 3）→ SAVE OK")
    live3 = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8, "⓯ 槽 3 的 LIVEHASH")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⓯ 离开 FILE（重建后选中态复位）")
    s.cmd("UI projects")
    s.expect(r"UI page=projects \(9\)", "⓯ 重进 PROJECTS（无选中槽）")
    store_cmd(s, f"PARAM GLOBAL 0 {other}", rf"^PARAM GLOBAL id=0 value={other} applied={other} ",
              f"⓯ 改 BPM={other}（键盘 LOAD 的判别力）")
    file_keys(s, 0x4C, 4, "⓯ 键盘 → ×4（无选中 → A→B→C→D）")
    s.cmd("KEY 0x3D down")
    s.cmd("KEY 0x3D up")
    (s.ok if store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                        "⓯ 键盘 ENTER 后 LIVEHASH") == live3 else s.fail)(
        f"⓯ 键盘 ENTER = LOAD：LIVEHASH 回到槽 3 的 {live3:08X}（选中槽已随 → 移动）")
    (s.ok if store_bpm_settled(s, b0) else s.fail)(f"⓯ 键盘 LOAD 后 bpm={b0}")

    # ---------- 播放中：SAVE 与 LOAD 都被拒（STOP BEFORE …），存储逐字节不变 ----------
    # project LOAD 会整份替换引擎状态并停走带——storage 层用 store_playing() 拒绝
    # （与 SAVE/ERASE 同序）；PRESETS 的 LOAD 是例外（下一段覆盖）。
    ensure_stopped(s)
    key_space(s)
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 1, "⓯ KEY space → playing=1")
    store_cmd(s, f"PARAM GLOBAL 0 {other}", rf"^PARAM GLOBAL id=0 value={other} applied={other} ",
              f"⓯ 播放中改 BPM={other}（拒绝的判别力：LOAD 若被放行 bpm 会变回）")
    live_play = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                           "⓯ 播放中的 LIVEHASH（= 改值后）")
    (s.ok if live_play != live3 else s.fail)(
        "⓯ 播放中改值后 LIVEHASH ≠ 槽 3（被拒的 LOAD 有判别力）")
    before_list = store_proj_slots(s)
    file_action(s, "projects", proj_btn_xy(3, 1), 3, 1, "STOP BEFORE LOAD",
                "⓯ 播放中 TAP LOAD → STOP BEFORE LOAD")
    (s.ok if store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                        "⓯ 被拒的 LOAD 后 LIVEHASH") == live_play else s.fail)(
        "⓯ 被拒的 LOAD 不动引擎（LIVEHASH 不变）")
    file_action(s, "projects", proj_btn_xy(3, 0), 3, 0, "STOP BEFORE SAVE",
                "⓯ 播放中 TAP SAVE → STOP BEFORE SAVE")
    after_list = store_proj_slots(s)
    (s.ok if after_list == before_list else s.fail)(
        f"⓯ 播放中被拒后 PROJ LIST 逐槽不变（{before_list} vs {after_list}）")
    (s.ok if after_list.get(3, "").startswith("USED") else s.fail)(
        "⓯ 播放中被拒的 SAVE 没有改写槽 3（仍 USED）")
    img = s.capture("task-12-save-playing")
    s.probe_region(img, "⓯ 状态行 STOP BEFORE SAVE（UI_ERROR 红字）", FILE_STATUS_BOX,
                   C_ERROR, 24, 20)
    key_space(s)
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 0, "⓯ 再按 space → playing=0（收口）")
    file_action(s, "projects", proj_btn_xy(3, 2), 3, 2, "ERASE OK", "⓯ 收口 TAP ERASE（卡 3）")

    # ---------- PRESETS 页：32 槽网格 / SAVE / LOAD / ERASE ----------
    s.cmd("UI presets")
    s.expect(r"UI page=presets \(10\)", "⓯ UI presets（同组切页）")
    mem = param_mem(s)
    gr = mem["groups"]["FILE"]
    (s.ok if gr["built"] == 2 and mem["pages"].get(9, ("?",))[0] == "built" else s.fail)(
        f"⓯ 同组切页不重建兄弟页：FILE built={gr['built']} PROJECTS="
        f"{mem['pages'].get(9, ('?',))[0]}（期望 2 / built）")
    pg9, pg10 = mem["pages"].get(9, ("?", 0, 0)), mem["pages"].get(10, ("?", 0, 0))
    (s.ok if pg10[0] == "built" and 0 < pg10[2] <= pg10[1] and pg9[2] <= pg9[1] else s.fail)(
        f"⓯ 两页 delta ≤ est：PROJECTS {pg9[2]}/{pg9[1]}、PRESETS {pg10[2]}/{pg10[1]}")
    (s.ok if gr["sum_delta"] <= gr["sum_est"] else s.fail)(
        f"⓯ FILE sum_delta={gr['sum_delta']} ≤ sum_est={gr['sum_est']}")

    # 点槽 3（选中描边）+ TAP SAVE → PRESET 3 USED ANALOG ANALOG 04
    s.cmd("TAP %d %d" % pre_cell_xy(3))
    s.expect(r"-> FILE presets slot=3 select", "⓯ TAP PRESETS 槽 3 设选中槽")
    file_action(s, "presets", pre_btn_xy(1), 3, 0, "SAVE OK", "⓯ TAP SAVE（PRESETS）→ SAVE OK")
    used, seen, count = preset_list(s)
    (s.ok if used.get(3) == ("ANALOG", "ANALOG 04") else s.fail)(
        f"⓯ TAP SAVE 后 LIST PRESET 3 USED ANALOG ANALOG 04（实得 {used.get(3)}）")
    (s.ok if count == (1, STORE_PRESET_SLOTS) else s.fail)(
        f"⓯ PRESET COUNT used=1（实得 {count}）")

    img = s.capture("task-12-presets")
    s.probe(img, "⓯ 槽 3 选中底", *pre_cell_xy(3), C_PANEL_SEL, 8)
    s.probe(img, "⓯ 槽 0 未选中底", *pre_cell_xy(0), C_PANEL, 8)
    s.probe(img, "⓯ LOAD 按钮底", *pre_btn_probe(0), C_YELLOW)
    s.probe(img, "⓯ SAVE 按钮底", *pre_btn_probe(1), C_GREEN)
    s.probe(img, "⓯ ERASE 按钮底", *pre_btn_probe(2), C_ORANGE)
    s.probe(img, "⓯ 子签选中（PRESETS）", *C_TAB_PRESETS, C_YELLOW)
    s.probe_region(img, "⓯ 槽 3 文本（U04 + 引擎名）",
                   (pre_cell_xy(3)[0] - 60, pre_cell_xy(3)[1] - 26,
                    pre_cell_xy(3)[0] + 60, pre_cell_xy(3)[1] + 26), C_TEXT, 24, 40)
    s.probe_region(img, "⓯ 状态行文本（SAVE OK 绿字）", FILE_STATUS_BOX, C_GREEN, 24, 20)

    # 换引擎 → TAP LOAD 恢复预置里的引擎/预置（LOAD 落选中轨 = 轨 0）
    s.cmd("ENG TRACK 0 1 0")
    s.expect(r"ENG TRACK k=0 engine=1 preset=0 OK", "⓯ 换引擎 DIGITAL（LOAD 的判别力）")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=1 ", "⓯ ENG SNAP 轨 0 engine=1")
    file_action(s, "presets", pre_btn_xy(0), 3, 1, "LOAD OK", "⓯ TAP LOAD（PRESETS）→ LOAD OK")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=0 ", "⓯ TAP LOAD 后轨 0 回到 ANALOG（预置里的引擎）")

    # 键盘：选中槽归零 → → ×3 + ENTER 也载入槽 3（先再换一次引擎作判别）
    s.cmd("TAP %d %d" % pre_cell_xy(0))
    s.expect(r"-> FILE presets slot=0 select", "⓯ TAP 槽 0 归零")
    s.cmd("ENG TRACK 0 3 0")
    s.expect(r"ENG TRACK k=0 engine=3 preset=0 OK", "⓯ 换引擎 LOFI（键盘 LOAD 的判别力）")
    file_keys(s, 0x4C, 3, "⓯ PRESETS 键盘 → ×3（槽 0→3）")
    s.cmd("KEY 0x3D down")
    s.cmd("KEY 0x3D up")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=0 ",
             "⓯ PRESETS 键盘 ENTER = LOAD（轨 0 回到 ANALOG）")

    # ERASE：槽空
    file_action(s, "presets", pre_btn_xy(2), 3, 2, "ERASE OK", "⓯ TAP ERASE（PRESETS）→ ERASE OK")
    used, _, count = preset_list(s)
    (s.ok if 3 not in used and count == (0, STORE_PRESET_SLOTS) else s.fail)(
        f"⓯ TAP ERASE 后 PRESET 3 EMPTY / COUNT used=0（实得 {used.get(3)} / {count}）")

    # 鼓轨：SAVE/LOAD 都被拒（status=DRUM），存储不变。选中轨 = 3 用 SEL 层 Ctrl+4
    # （与物理键盘同入口，不离开 FILE 页）。层键按下/松开成对。
    s.cmd("KEY 0x40 down")
    s.cmd("KEY 0x04 down")
    s.cmd("KEY 0x04 up")
    s.cmd("KEY 0x40 up")
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", 3, "⓯ SEL 层 Ctrl+4 → 选中鼓轨")
    before_list = preset_list(s)[0]
    file_action(s, "presets", pre_btn_xy(1), 3, 0, "DRUM TRACK: NO SOUND",
                "⓯ 鼓轨 TAP SAVE → DRUM TRACK: NO SOUND")
    file_action(s, "presets", pre_btn_xy(0), 3, 1, "DRUM TRACK: NO SOUND",
                "⓯ 鼓轨 TAP LOAD → DRUM TRACK: NO SOUND")
    (s.ok if preset_list(s)[0] == before_list else s.fail)(
        "⓯ 鼓轨拒绝后 PRESET LIST 不变（没有写入）")
    s.cmd("KEY 0x40 down")
    s.cmd("KEY 0x01 down")
    s.cmd("KEY 0x01 up")
    s.cmd("KEY 0x40 up")
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", 0, "⓯ SEL 层 Ctrl+1 → 选中轨 0")

    # 播放中：PRESETS 的 LOAD **允许**（up_load_to 只读 flash、panic 该轨），SAVE 拒绝。
    # 先存回槽 3（上一段 ERASE 过），再在播放中换引擎 → LOAD 应生效。
    ensure_stopped(s)
    file_action(s, "presets", pre_btn_xy(1), 3, 0, "SAVE OK", "⓯ 播放前 SAVE PRESET 3（下面播放中 LOAD 用）")
    before_list = preset_list(s)[0]
    key_space(s)
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 1, "⓯ PRESETS：KEY space → playing=1")
    s.cmd("ENG TRACK 0 1 0")
    s.expect(r"ENG TRACK k=0 engine=1 preset=0 OK", "⓯ 播放中换引擎 DIGITAL")
    file_action(s, "presets", pre_btn_xy(0), 3, 1, "LOAD OK",
                "⓯ 播放中 TAP LOAD（PRESETS）→ LOAD OK（不写 flash，上游 MIDI PC 语义）")
    s.cmd("ENG SNAP")
    s.expect(r"ENG SNAP trk k=0 engine=0 ", "⓯ 播放中 LOAD 生效：轨 0 回到 ANALOG")
    file_action(s, "presets", pre_btn_xy(1), 3, 0, "STOP BEFORE SAVE",
                "⓯ 播放中 TAP SAVE（PRESETS）→ STOP BEFORE SAVE")
    (s.ok if preset_list(s)[0] == before_list else s.fail)(
        "⓯ 播放中被拒后 PRESET LIST 不变")
    key_space(s)
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d)", 0, "⓯ PRESETS：再按 space → playing=0（收口）")

    # ---------- 过渡峰值（ADR-005 §5）与组作用域 ----------
    # FILE 两页全建 → 跨组首建 LIVE（SEQ 组次重的页）：构建日志里「池剩余」是销毁 FILE
    # 之前的 free（峰值），必须 ≥ 4KB 的弧线 mask 余量（ADR-005 §5 的不变量口径）。
    s.ser.note("⓯ 过渡峰值：FILE 两页全建 → 跨组首建 LIVE（销毁源组之前的 free）")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⓯ 跨组 FILE→SEQ 首建 LIVE")
    m = re.search(r"页面构建 page=LIVE\(21\) 池增量=(\d+)B 预算=(\d+)B 池剩余=(\d+)B", s.last)
    if m is None:
        raise InjectError(f"⓯ 缺少 LIVE 构建日志行（无法量过渡峰值）：{s.last[-400:]!r}")
    peak_delta, step_est, peak_free = (int(g) for g in m.groups())
    (s.ok if peak_free >= 4096 else s.fail)(
        f"⓯ 过渡峰值 free={peak_free}B ≥4096B（LIVE 首建增量 {peak_delta}B / est {step_est}B；"
        f"销毁 FILE 之前）")
    mem = param_mem(s)
    gr = mem["groups"]["FILE"]
    (s.ok if gr["built"] == 0 and gr["sum_delta"] == 0 else s.fail)(
        f"⓯ 离开 FILE 后 built={gr['built']} sum_delta={gr['sum_delta']}（期望 0 / 0）")
    (s.ok if mem["pages"].get(9, ("?",))[0] == "unbuilt"
     and mem["pages"].get(10, ("?",))[0] == "unbuilt" else s.fail)(
        f"⓯ 离开 FILE 后 PROJECTS={mem['pages'].get(9, ('?',))[0]} "
        f"PRESETS={mem['pages'].get(10, ('?',))[0]}（期望 unbuilt / unbuilt）")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⓯ 复位 PLAY")

    # 收口：四槽 + 预置槽全空、轨 0 回 ANALOG（脚本可重复、下一段/下一轮起点确定）
    for i in range(4):
        proj_erase(s, i, f"⓯ 收口 ERASE PROJ {i}")
    for i in (0, 1, 3):
        store_cmd(s, f"STORE PRESET ERASE {i}", rf"^PRESET {i} ERASED\r?$",
                  f"⓯ 收口 ERASE PRESET {i}")
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "⓯ 收口轨 0 = ANALOG 预置 0")


def run_store_ui_bank(s: Session) -> None:
    """⓰ SOUND 页的 bank 存取行（Task 13；P4-F Task 5 起随 FM6 引擎出现在 SOUND 页底部）：
    TAP 与 console 命令走**同一动作函数**的证明。

    判据链（不是「页面画出来了」）：
      - **行缺席（A10）**：选中轨 0（ANALOG）时 SOUND 页没有 bank 行——bank 带内 SAVE（绿）/
        ERASE（橙）按钮色为 0（`bank_row_absent_probes`；5B-1 仪表盘页上该带被卡片视口盖住，
        TAP 会落在卡片上，所以不发 TAP）；鼓轨同理（行只在「合成轨 + 引擎 FM6」时出现，
        比原 R36 的页面拒绝更强）；
      - `UI sound`（选中轨 1 = FM6 ⇒ 行出现）+ `UI MEM`：SOUND `delta ≤ est`、EDIT 组
        built=1；截屏抽检 BANK 行的标签/槽号/SAVE(绿)/ERASE(橙) 像素；
      - 目标槽：`−` 从 B1 → B27（环绕）、`+` 回 B1，再 `+`×3 → B4；槽 ± 序列**前后**
        各读一次 `PARAM 70`（PTCH = 音源选择）并断言相等——± 只改**目标槽**（单次
        前后对照，不是每步都读）；
      - `TAP BANK SAVE` ⇒ 回显 `status="SAVE OK"`、`STORE BANK GET 3` == `STORE BANK LIVE`
        （按钮发的 CMD_BANK_PUT 与 console 的 PUT 同一存储入口，字节一致）；
      - `TAP BANK ERASE` ⇒ `status="ERASE OK"`、`GET 3` → `STORE ERR empty`；
      - 播放中 `TAP BANK SAVE` ⇒ `status="STOP BEFORE SAVE"` 且槽**保持空**
        （先 ERASE 再 PLAY：若拒绝被绕过，这次 SAVE 会写出一个非空槽——有判别力）。

    关于「非 FM6 轨的 patch」：每个合成轨都有 `fm6_patch` 槽（上电是 INIT VOICE，之后是
    该轨最后一次载入的 patch），所以旧行为下锁定页 SAVE 会把这份 patch 写进用户槽；A10
    让整行只在 FM6 引擎时出现（TAP 不命中），本段因此先归一到 FM6 工厂预置 0
    （`bank_normalize_fm6`）再做 SAVE——此时 LIVE 才是真实的工厂 patch。另注意 FM6 的 8
    个 EDIT 值是宏（上游 `fm6_sync` 叠加在 patch 上）、不写回 `fm6_patch`，故 `PARAM 63 0`
    不影响 LIVE/GET 的字节比较。
    """
    restored = False
    try:
        s.ser.note("⓰ SOUND 页 bank 存取行：行缺席（按钮色缺席） → UI sound → 槽环绕/±/SAVE/ERASE → 播放拒绝 + 截屏")
        store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⓰ STORE AUTO OFF（本段不写 autosave）")
        ensure_stopped(s)

        # bank 归一（脚本可重复）：已用槽全部擦掉 → COUNT used=0
        used, _ = bank_list(s)
        for k in sorted(used):
            if used[k]:
                store_cmd(s, f"STORE BANK ERASE {k}", rf"^BANK {k} ERASED\r?$",
                          f"⓰ 归一 ERASE {k}")
        used, count = bank_list(s)
        (s.ok if not any(used.values()) and count == (0, BANK_SLOTS) else s.fail)(
            f"⓰ 归一后 BANK LIST 全 EMPTY（实得 {sorted(k for k, v in used.items() if v)} "
            f"count={count}）")

        # ---------- A10：行缺席（选中轨不是 FM6 引擎的合成轨，含鼓轨）⇒ bank 带没有按钮 ----------
        # 选中轨 0 = ANALOG（上电/⑮ 收口状态）：SOUND 页没有 bank 行（原 R36 的「锁定页 NOT FM6」
        # 页面拒绝态随独立 FM6 页删除）。5B-1 仪表盘页上这一带被卡片视口盖住，TAP 会落在卡片上，
        # 故不发 TAP；行缺席由像素判定（bank_row_absent_probes），下面只对 FM6 轨发 SAVE/ERASE。
        select_track(s, 0)
        s.cmd("UI sound")
        s.expect(r"UI page=sound \(6\)", "⓰ UI sound（轨 0 是 ANALOG ⇒ 没有 bank 行）")
        before = bank_list(s)[0]
        img = s.capture("task5-sound-bank-absent")
        bank_row_absent_probes(s, img, "⓰ ANALOG 轨")
        (s.ok if bank_list(s)[0] == before else s.fail)(
            "⓰ 行缺席段前后 BANK LIST 逐槽不变")

        # 鼓轨（选中轨 3）同样没有 bank 行（行只在「合成轨 + 引擎 FM6」时出现）
        select_track(s, 3)
        s.cmd("UI sound")
        s.expect(r"UI page=sound \(6\)", "⓰ UI sound（轨 3 是鼓轨 ⇒ 没有 bank 行）")
        img = s.capture("task5-sound-bank-absent-drum")
        bank_row_absent_probes(s, img, "⓰ 鼓轨")

        # ---------- 解锁：轨 1 = FM6 工厂预置 0（PTCH=0 ⇒ patch F1） ----------
        select_track(s, 1)
        bank_normalize_fm6(s, 0)  # 轨 1：DIGITAL → FM6 预置 0
        # 环顶像素探针前提：ALG=0（宏值非 0 时指示弧会盖住 12 点方向；与 params 场景同口径）。
        # 宏不写回 fm6_patch ⇒ 不影响下面的 LIVE / GET 字节比较。
        s.cmd("PARAM 63 0")
        s.expect(r"PARAM track=1 id=63 value=0 applied=0", "⓰ 归一 FM6 ALG=0（环顶探针前提）")
        live = bank_live(s)
        (s.ok if set(live) != {"0"} and set(live) != {"0", "F"} else s.fail)(
            f"⓰ LIVE 是真实的 FM6 工厂 patch（非全 0/全 F，{live[:16]}…）")
        s.cmd(f"PARAM {BANK_PTCH_ID}")
        pit0 = param_value(s)  # PTCH（音源）基线

        # ---------- 页面：FM6 引擎 ⇒ bank 行出现 + 截屏 ----------
        s.cmd("UI sound")
        s.expect(r"UI page=sound \(6\)", "⓰ UI sound（轨 1 是 FM6 ⇒ bank 行出现）")
        mem = param_mem(s)
        st, est, delta = mem["pages"].get(6, ("?", 0, 0))
        (s.ok if st == "built" and 0 < delta <= est else s.fail)(
            f"⓰ SOUND state={st} delta={delta} est={est}（bank 行建入，0<delta≤est）")
        (s.ok if mem["groups"]["EDIT"]["built"] == 1 else s.fail)(
            f"⓰ EDIT built={mem['groups']['EDIT']['built']}（期望 1：只有 SOUND）")
        # 仪表盘没有 chip 行也没有 8 槽旋钮：裸读恒回 chip=255、不打逐槽行（卡片槽的机读口是 UI SOUND CARD/SLOT）
        s.cmd("UI SOUND CHIP")
        (s.ok if re.search(r"UI sound chip=255\r?\n(?!UI sound slot=)", s.last) else s.fail)(
            "⓰ UI SOUND CHIP 只读回 chip=255、无逐槽行（SOUND 仪表盘无 chip 行）")

        img = s.capture("task5-sound-bank")
        s.probe(img, "⓰ BANK 行 SAVE 按钮底（绿）", *bank_btn_probe(0), C_GREEN)
        s.probe(img, "⓰ BANK 行 ERASE 按钮底（橙）", *bank_btn_probe(2), C_ORANGE)
        s.probe_region(img, "⓰ BANK 行目标槽文本（B1，UI_ACCENT）",
                       (BANK_VAL_X, BANK_ROW_Y, BANK_VAL_X + BANK_VAL_W, BANK_ROW_Y + BANK_ROW_H),
                       C_YELLOW, 16, 8)
        s.probe_region(img, "⓰ BANK 行标签文本（BANK 灰字）",
                       (BANK_LABEL_X, BANK_ROW_Y, BANK_LABEL_X + BANK_LABEL_W,
                        BANK_ROW_Y + BANK_ROW_H), C_TEXT_DIM, 16, 24)
        # 旋钮区仍在原位（bank 行不挤压旋钮）：旋钮 0 环顶探针（与 params 场景同点；
        # 已归一 ALG=0 ⇒ 指示弧不盖 12 点方向）
        s.probe(img, "⓰ 旋钮 0 弧线底（环顶，未被 bank 行挤压）", 166, 158, C_PANEL_HI, 10)

        # ---------- 目标槽：B1 → B27（− 环绕）→ B1（+ 环绕）→ B4；PTCH 不变 ----------
        s.cmd("TAP %d %d" % bank_slot_btn_xy(-1))
        s.expect(r"-> BANK slot=26 delta=-1", "⓰ TAP BANK −（B1 → B27，环绕）")
        s.cmd("TAP %d %d" % bank_slot_btn_xy(+1))
        s.expect(r"-> BANK slot=0 delta=\+1", "⓰ TAP BANK +（B27 → B1，环绕）")
        for k in range(1, 4):
            s.cmd("TAP %d %d" % bank_slot_btn_xy(+1))
            s.expect(rf"-> BANK slot={k} delta=\+1", f"⓰ TAP BANK +（{k}/3 → slot {k}）")
        s.cmd("TAP %d %d" % bank_slot_btn_xy(-1))
        s.expect(r"-> BANK slot=2 delta=-1", "⓰ TAP BANK −（3 → 2）")
        s.cmd("TAP %d %d" % bank_slot_btn_xy(+1))
        s.expect(r"-> BANK slot=3 delta=\+1", "⓰ TAP BANK +（2 → 3，回到目标槽）")
        param_expect_value(s, f"PARAM {BANK_PTCH_ID}", pit0,
                           "⓰ 槽 ± 序列前后 PTCH 不变（PARAM 70）")

        # ---------- TAP SAVE → 槽 3 == 当前 live patch ----------
        s.cmd("TAP %d %d" % bank_act_xy(0))
        s.expect(r'-> BANK slot=3 action=save status="SAVE OK"',
                 "⓰ TAP BANK SAVE → SAVE OK")
        (s.ok if bank_get(s, 3) == live else s.fail)(
            "⓰ TAP SAVE 后 GET 3 == 保存前的 LIVE（字节一致）")
        (s.ok if bank_live(s) == live else s.fail)("⓰ SAVE 不动 live patch（LIVE 不变）")
        used, count = bank_list(s)
        (s.ok if used.get(3) and count == (1, BANK_SLOTS) else s.fail)(
            f"⓰ LIST → B3 USED、COUNT used=1（实得 {sorted(k for k, v in used.items() if v)} "
            f"count={count}）")

        img = s.capture("task5-sound-bank-saved")
        s.probe_region(img, "⓰ 状态行文本（SAVE OK 绿字）",
                       (600, BANK_ROW_Y, 1000, BANK_ROW_Y + BANK_ROW_H), C_GREEN, 24, 20)
        s.probe_region(img, "⓰ 目标槽文本（B4）",
                       (BANK_VAL_X, BANK_ROW_Y, BANK_VAL_X + BANK_VAL_W, BANK_ROW_Y + BANK_ROW_H),
                       C_YELLOW, 16, 8)

        # ---------- TAP ERASE → 槽空 ----------
        s.cmd("TAP %d %d" % bank_act_xy(2))
        s.expect(r'-> BANK slot=3 action=erase status="ERASE OK"',
                 "⓰ TAP BANK ERASE → ERASE OK")
        store_cmd(s, "STORE BANK GET 3", r"^STORE ERR empty\r?$", "⓰ TAP ERASE 后 GET 3 → empty")
        used, count = bank_list(s)
        (s.ok if not used.get(3) and count == (0, BANK_SLOTS) else s.fail)(
            f"⓰ TAP ERASE 后 B3 EMPTY、COUNT used=0（实得 count={count}）")

        # ---------- 播放中 SAVE：拒绝且槽保持空（判别力：先 ERASE 再 PLAY） ----------
        # 槽 3 此刻是空的；若「播放中拒绝」被绕过，这次 SAVE 会写出一个非空槽。
        key_space(s)
        s.cmd("STATE SNAP")
        s.expect_int(r"playing=(\d)", 1, "⓰ KEY space → playing=1")
        s.cmd("TAP %d %d" % bank_act_xy(0))
        s.expect(r'-> BANK slot=3 action=save status="STOP BEFORE SAVE"',
                 "⓰ 播放中 TAP BANK SAVE → STOP BEFORE SAVE")
        store_cmd(s, "STORE BANK GET 3", r"^STORE ERR empty\r?$",
                  "⓰ 播放中被拒的 SAVE 没写槽 3（GET 3 → empty）")
        used, count = bank_list(s)
        (s.ok if not any(used.values()) and count == (0, BANK_SLOTS) else s.fail)(
            f"⓰ 播放中被拒后 BANK 仍全 EMPTY（实得 count={count}）")
        img = s.capture("task5-sound-bank-playing")
        s.probe_region(img, "⓰ 状态行 STOP BEFORE SAVE（UI_ERROR 红字）",
                       (600, BANK_ROW_Y, 1000, BANK_ROW_Y + BANK_ROW_H), C_ERROR, 24, 20)
        key_space(s)
        s.cmd("STATE SNAP")
        s.expect_int(r"playing=(\d)", 0, "⓰ 再按 space → playing=0（收口）")

        # 收口：bank 空、轨 0/1 回 ANALOG、选中轨 0、PLAY；最后恢复自动存档（默认 ON）
        used, _ = bank_list(s)
        for k in sorted(used):
            if used[k]:
                store_cmd(s, f"STORE BANK ERASE {k}", rf"^BANK {k} ERASED\r?$",
                          f"⓰ 收口 ERASE {k}")
        used, count = bank_list(s)
        (s.ok if not any(used.values()) and count == (0, BANK_SLOTS) else s.fail)(
            f"⓰ 收口后 BANK 全 EMPTY（count={count}）")
        s.cmd("ENG TRACK 1 0 0")
        s.expect(r"ENG TRACK k=1 engine=0 preset=0 OK", "⓰ 收口轨 1 = ANALOG 预置 0")
        select_track(s, 0)
        s.cmd("ENG TRACK 0 0 0")
        s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "⓰ 收口轨 0 = ANALOG 预置 0")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⓰ 复位 UI seq")
        # 自动存档恢复默认 ON（store.sh 其余段为了确定性把它关掉；后续场景/下一轮按默认跑）
        store_cmd(s, "STORE AUTO ON", r"^STORE AUTO on\r?$", "⓰ 收口 STORE AUTO ON（恢复默认）")
        restored = True
    finally:
        # 异常中止也要把自动存档开关恢复默认（后续场景/下一轮按默认跑）；
        # 正常路径已在收口断言过 STORE AUTO on，这里不重复。
        if not restored:
            try:
                s.cmd("STORE AUTO ON")
            except (InjectError, OSError):  # 会话已坏时尽力而为，不掩盖原始异常
                pass


# ---- song 场景（5D-3 Task 3）：SONG 编排编辑器（LOCAL + COMPANION） ----
# 几何与 page_song.c 的布局宏**同源**（页内相对坐标；屏幕绝对 y = 页内 + 72 页签条）：
#   section 卡 (16..) 300×62 @64；动作行 y134（section 16 起、SONG 640 起，148 间距 140×40）；
#   编排卡 y182 140×314、148 间距（可见 8 张，横向滚动）；底栏 y570：LOOP 360、ADD 540、
#   READ 740、SEND 940。卡内命中（rx/ry 相对卡左上）与 draw_editor 同一组数字：
#   序号/◀38../▶70../X102..、section 2×2 @(8+68·x,58+50·y)、BARS 174..222、TIMES 246..294。
# 页面改布局时这里必须同步（screenshot_matrix / soak / sequence 都复用这里的坐标）。
SONG_CARD_X0, SONG_CARD_Y = 16, 64
SONG_CARD_W, SONG_CARD_H, SONG_CARD_PITCH = 300, 62, 312
SONG_SEC_X0, SONG_SEC_Y = 16, 134
SONG_ACT_PITCH, SONG_ACT_W, SONG_ACT_H = 148, 140, 40
SONG_MODE_X0 = 640
SONG_EDITOR_Y = 182
SONG_ENTRY_X0, SONG_ENTRY_W, SONG_ENTRY_PITCH, SONG_ENTRY_H = 16, 140, 148, 314
SONG_VISIBLE_CARDS = 8
SONG_CTL_Y = 570
SONG_CTL_H = 44
SONG_CTL_XY = {"LOOP": (430, 72 + SONG_CTL_Y), "ADD": (630, 72 + SONG_CTL_Y),
               "READ": (830, 72 + SONG_CTL_Y), "SEND": (1050, 72 + SONG_CTL_Y)}
SONG_SEC_ACTS = ("STORE", "LOAD", "ERASE", "JUMP")
SONG_TOP_ACTS = ("SONG", "CHAIN", "CANCEL", "REC")
# 卡内子控件中心（rx, ry，相对卡左上；与 page_song.c 的 song_hit 区间同源）。
SONG_SUB_XY = {
    "LEFT": (53, 27), "RIGHT": (85, 27), "DELETE": (117, 27),
    "A": (37, 83), "B": (105, 83), "C": (37, 133), "D": (105, 133),
    "BARS-": (23, 198), "BARS+": (116, 198), "TIMES-": (23, 270), "TIMES+": (116, 270),
}
SONG_EST = 1024  # 5D-3 Task 2：单对象自绘，实测 delta 472B + 余量、512 对齐


def song_card_xy(k: int) -> tuple:
    return (SONG_CARD_X0 + k * SONG_CARD_PITCH + SONG_CARD_W // 2,
            72 + SONG_CARD_Y + SONG_CARD_H // 2)


def song_sec_xy(i: int) -> tuple:
    return (SONG_SEC_X0 + i * SONG_ACT_PITCH + SONG_ACT_W // 2,
            72 + SONG_SEC_Y + SONG_ACT_H // 2)


def song_top_xy(i: int) -> tuple:
    return (SONG_MODE_X0 + i * SONG_ACT_PITCH + SONG_ACT_W // 2,
            72 + SONG_SEC_Y + SONG_ACT_H // 2)


def song_sel_xy(row: int, first: int = 0) -> tuple:
    """编排卡 SELECT 区（卡内左上 +20,+20；避开 ◀/▶/X 的 ry 8..46 控制带）。"""
    return (SONG_ENTRY_X0 + (row - first) * SONG_ENTRY_PITCH + 20,
            72 + SONG_EDITOR_Y + 20)


song_entry_xy = song_sel_xy  # 旧名（soak 复用）：编排卡选择中心


def song_sub_xy(row: int, ctl: str, first: int = 0) -> tuple:
    rx, ry = SONG_SUB_XY[ctl]
    return (SONG_ENTRY_X0 + (row - first) * SONG_ENTRY_PITCH + rx, 72 + SONG_EDITOR_Y + ry)


def song_action(s: Session, xy: tuple, name: str, label: str, want: str = None,
                section: str = None, err: str = None) -> None:
    """TAP 一个 SONG 页**动作** chip（section 动作 / SONG·CHAIN·CANCEL·REC）并断言回显。

    `want` = 期望的 status 文本片段（如 `STORE A: OK`）；`err` = 期望的 ERR 令牌。"""
    s.cmd("TAP %d %d" % xy)
    prefix = rf"TAP \d+,\d+ page=11 -> SONG {re.escape(name)}"
    if section is not None:
        prefix += rf" section={section}"
    if err is not None:
        s.expect(prefix + rf" ERR {err} value=-?\d+ status=\"", label)
    else:
        s.expect(prefix + r" value=-?\d+ status=\"", label)
    if want is not None:
        s.expect(r'status="[^"]*' + re.escape(want) + r'[^"]*"', label + f" → status {want}")


def song_edit(s: Session, xy: tuple, name: str, label: str, entry: int = None,
              want: str = None, err: str = None) -> None:
    """TAP 编排编辑器控件（SLOOP_TAP_SONG_EDIT=53）并断言回显（`entry` 1 起；底栏不带 entry）。"""
    s.cmd("TAP %d %d" % xy)
    prefix = rf"TAP \d+,\d+ page=11 -> SONG {re.escape(name)}"
    if entry is not None:
        prefix += rf" entry={entry}"
    prefix += r" value=-?\d+"
    if err is not None:
        s.expect(prefix + rf" ERR {re.escape(err)} status=\"", label)
    else:
        s.expect(prefix + r' status="', label)
    if want is not None:
        s.expect(r'status="[^"]*' + re.escape(want) + r'[^"]*"', label + f" → status {want}")


def song_cfg(s: Session) -> dict:
    """`STORE SONG` 解析（LOCAL 引擎真值）：count/loop/dirty + 每项 scene/bars。"""
    s.cmd("STORE SONG")
    m = re.search(r"STORE SONG count=(\d+) loop=(\d+) dirty=(\d)", s.last)
    if m is None:
        raise InjectError(f"STORE SONG 回显缺少 count/loop：{s.last.strip()!r}")
    entries = {}
    for em in re.finditer(r"^SONG (\d+) scene=(\d+) bars=(\d+)\r?$", s.last, re.MULTILINE):
        entries[int(em.group(1))] = (int(em.group(2)), int(em.group(3)))
    return {"count": int(m.group(1)), "loop": int(m.group(2)), "dirty": int(m.group(3)),
            "entry": entries}


def song_section(s: Session) -> dict:
    """`SEQ SECTION` 解析：ready 位、live、播放位置。"""
    s.cmd("SEQ SECTION")
    m = re.search(r"SEQ SECTION ready=0x([0-9A-F]{2}) live=(\S+) dirty=(\d) index=(\d+) bar=(\d+)",
                  s.last)
    if m is None:
        raise InjectError(f"SEQ SECTION 回显异常：{s.last.strip()!r}")
    return {"ready": int(m.group(1), 16), "live": m.group(2), "dirty": int(m.group(3))}


def song_chain(s: Session) -> dict:
    s.cmd("SEQ CHAIN")
    m = re.search(r"SEQ CHAIN count=(\d+) index=(\d+) bars=(\d+)", s.last)
    if m is None:
        raise InjectError(f"SEQ CHAIN 回显异常：{s.last.strip()!r}")
    scenes = [int(x) for x in re.findall(r"^SEQ CHAIN \d+ scene=(\d+)\r?$", s.last, re.MULTILINE)]
    return {"count": int(m.group(1)), "index": int(m.group(2)), "bars": int(m.group(3)),
            "scenes": scenes}


def song_pool_free(s: Session) -> int:
    return nav_pool_free(s)


def song_wait_running(s: Session, want: int, timeout: float = 2.0) -> bool:
    """轮询 `SEQ SONG` 的 running 位（PLAY/STOP 请求只由渲染循环消费）。"""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        s.cmd("SEQ SONG")
        m = re.search(r"SEQ SONG mode=\w+ running=(\d)", s.last)
        if m is not None and int(m.group(1)) == want:
            return True
        time.sleep(0.05)
    return False


def song_wait_srec(s: Session, want: str, timeout: float = 4.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        s.cmd("SEQ SREC")
        m = re.search(r"SEQ SREC srec=(\w+) last=(\w+)", s.last)
        if m is not None and m.group(1) == want:
            return True
        time.sleep(0.02)
    return False


# ---- COMPANION：BK 对象与 SYNC SONG 的设备真值 ---------------------------------------------
def song_bkget(s: Session, obj: int = 1, label: str = "FM1 BKGET") -> dict:
    """`FM1 BKGET <obj>`（只读）：返回对象长度与原始字节（默认整份，≤256B）。

    BKGET 的 LIST 会重置设备的备份暂存，固件在编排会话（刷新或写）进行中回 `ERR busy`；
    脚本把它当真值口，所以先等工作壳回 IDLE。"""
    song_wait_fm1_busy(s)
    s.cmd(f"FM1 BKGET {obj}")
    m = re.search(r"^FM1 BKGET obj=(\d+) off=(\d+) count=(\d+) rc=(\d+) data=([0-9A-Fa-f-]*)\r?$",
                  s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"{label}：回显异常（{s.last.strip()[-160:]!r}）")
    if m.group(4) != "0" or m.group(5) == "-":
        raise InjectError(f"{label}：rc={m.group(4)} data={m.group(5)}")
    raw = bytes.fromhex(m.group(5))
    if len(raw) != int(m.group(3)):
        raise InjectError(f"{label}：data 字节数 {len(raw)} != count {m.group(3)}")
    return {"len": int(m.group(2)) + len(raw), "off": int(m.group(2)),
            "count": int(m.group(3)), "raw": raw}


def song_arr_from_bk(raw: bytes) -> dict:
    """PER3 设置对象的编排段（48..83）→ {count,loop,entry[16]}（与上游 Backup.kt 同布局）。"""
    if len(raw) < 84:
        raise InjectError(f"BK 对象长度 {len(raw)} < 84（魔数/长度不符）")
    if raw[0:4] != b"\x33\x52\x45\x50":
        # 上游 PERSIST_MAGIC = 0x50455233 按小端存储 ⇒ 字节序是 33 52 45 50（ASCII "3REP"）。
        raise InjectError(f"BK 对象魔数不是 PER3：{raw[0:4].hex()}")
    return {"count": raw[48], "loop": raw[49],
            "entry": [(raw[52 + 2 * i], raw[53 + 2 * i]) for i in range(16)]}


def song_arr_from_cfg(cfg: dict) -> dict:
    """`STORE SONG` / `SYNC SONG` 的 cfg → 与 song_arr_from_bk 同构（未用项按 16 项补齐）。"""
    return {"count": cfg["count"], "loop": cfg["loop"],
            "entry": [cfg["entry"].get(i, (i % 4, 4)) for i in range(16)]}


def song_cfg_from_arr(arr: dict) -> dict:
    return {"count": arr["count"], "loop": arr["loop"],
            "entry": {i: arr["entry"][i] for i in range(arr["count"])}}


def song_fm1(s: Session) -> dict:
    """`SYNC SONG`（只读，不发帧）：FM-1 编排生效副本（显示层真值）。"""
    s.cmd("SYNC SONG")
    m = re.search(r"^SYNC SONG valid=(\d) busy=(\d) rc=(\d+) count=(\d+) loop=(\d+) entries=(\S+)",
                  s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"SYNC SONG 回显异常：{s.last.strip()[-160:]!r}")
    entries = []
    if m.group(6) != "-":
        for item in m.group(6).split(","):
            a, b = item.split(":")
            entries.append((int(a), int(b)))
    return {"valid": int(m.group(1)), "busy": int(m.group(2)), "rc": int(m.group(3)),
            "count": int(m.group(4)), "loop": int(m.group(5)), "entry": entries}


def song_wait_fm1_busy(s: Session, timeout: float = 8.0) -> dict:
    """等 `SYNC SONG busy=0`（BK 写/读会话结束），返回最终副本。"""
    deadline = time.monotonic() + timeout
    st = song_fm1(s)
    while st["busy"] and time.monotonic() < deadline:
        time.sleep(0.05)
        st = song_fm1(s)
    return st


def song_bkget_busy(s: Session, label: str) -> None:
    """编排会话进行中 `FM1 BKGET` 必须拒绝（LIST 会重置设备暂存 ⇒ 破坏在飞的写）。"""
    s.cmd("FM1 BKGET 1")
    s.expect(r"^FM1 BKGET ERR busy\r?$", label)


def song_wait_live(s: Session, pred, label: str, timeout: float = 6.0) -> dict:
    deadline = time.monotonic() + timeout
    lv = sync_live(s)
    while not pred(lv) and time.monotonic() < deadline:
        time.sleep(0.1)
        lv = sync_live(s)
    (s.ok if pred(lv) else s.fail)(label if pred(lv) else f"{label}（实得 {lv}）")
    return lv


def song_live_bar(s: Session) -> int:
    """`SYNC LIVE` 的 song_bar（loop 走带的当前小节；`_sync_live_parse` 不取这一列）。"""
    s.cmd("SYNC LIVE")
    m = re.search(r" song=(\d+)/(\d+) bar=(\d+)/(\d+)", s.last)
    if m is None:
        raise InjectError(f"SYNC LIVE 回显缺少 song/bar：{s.last.strip()[-160:]!r}")
    return int(m.group(3))


def song_set_local(s: Session, count: int, loop: int, entries, label: str) -> None:
    args = " ".join("%d:%d" % (entries[i][0], entries[i][1]) for i in range(count))
    store_cmd(s, f"STORE SONG SET {count} {loop} {args}",
              rf"^STORE SONG SET count={count} loop={loop} ", label)


def song_restore_companion_arrangement(s: Session, entry: dict, edited, tag: str) -> bool:
    """把 FM-1 编排还原成入口（只在「当前对象 == 本场景最后一次写的编排」时自动做）。

    `edited` 是场景最近一次 SEND 的完整编排（`{count,loop,entry[]}`）——必须在发起
    SEND **之前**登记，这样 commit 已发生而随后的读回失败/异常时，`finally` 仍能识别
    并逆编辑。可逆差异仅限编排卡 1 的 BARS（逐档步进）与 LOOP 位（页面开关）；count /
    其它条目的差异拒绝还原（不猜）。
    读对象 → 判差异 → 页面 READ（要求 READ 结果就绪且 busy=0）→ 逐档 BARS / LOOP
    → SEND（停走带前提）→ 重读核对。返回 True = 设备 48..83 已等于入口。"""
    try:
        cur = song_arr_from_bk(song_bkget(s, 1, tag)["raw"])
    except InjectError as e:
        s.fail(f"{tag}：读 FM-1 编排失败（{e}）")
        return False
    if cur == entry:
        s.ok(f"{tag}：FM-1 编排已是入口（48..83 一致）")
        return True
    if edited is None:
        s.fail(f"{tag}：FM-1 编排与入口不同且没有本场景的写回记录（无法自动还原）：{cur}")
        return False
    if cur != edited:
        s.fail(f"{tag}：FM-1 编排不是本场景最后一次写入的内容（无法自动还原）："
               f"实得 {cur} 期望 {edited}")
        return False
    if cur["count"] != entry["count"] or any(
            cur["entry"][i] != entry["entry"][i] for i in range(1, entry["count"])):
        s.fail(f"{tag}：差异涉及 count/非首项条目（无法用页面步进安全还原）：{cur}")
        return False
    delta = entry["entry"][0][1] - cur["entry"][0][1]
    loop_diff = cur["loop"] != entry["loop"]
    if not delta and not loop_diff:
        return False
    s.cmd("UI song")
    s.expect(r"UI page=song \(11\)", f"{tag}：UI song")
    time.sleep(UI_TICK_S * 2)
    song_edit(s, SONG_CTL_XY["READ"], "READ", f"{tag}：READ（载入当前设备编排）",
              want="READ REQUESTED")
    if "READ REQUESTED" not in s.last:
        s.fail(f"{tag}：READ 未被受理（页面回显 {s.last.strip()[-80:]!r}），拒绝步进")
        return False
    st = song_wait_fm1_busy(s)
    if st["busy"] or st["valid"] != 1:
        s.fail(f"{tag}：READ 未完成（busy={st['busy']} valid={st['valid']}）")
        return False
    time.sleep(UI_TICK_S * 2)
    now = song_arr_from_bk(song_bkget(s, 1, f"{tag}：READ 后复核")["raw"])
    if now != cur:
        s.fail(f"{tag}：READ 后设备编排已变化（{cur} → {now}），拒绝步进")
        return False
    if loop_diff:
        want = "LOOP ON" if entry["loop"] else "LOOP OFF"
        song_edit(s, SONG_CTL_XY["LOOP"], "LOOP", f"{tag}：LOOP → {want}", want=want)
    steps = "BARS+" if delta > 0 else "BARS-"
    for k in range(abs(delta)):
        song_edit(s, song_sub_xy(0, steps), steps, f"{tag}：{steps} {k + 1}/{abs(delta)}", entry=1)
    song_edit(s, SONG_CTL_XY["SEND"], "SEND", f"{tag}：SEND 还原", want="SENDING...")
    st = song_wait_fm1_busy(s)
    time.sleep(UI_TICK_S * 2)
    (s.ok if st["rc"] == 0 else s.fail)(f"{tag}：还原写 rc={st['rc']}（期望 0）")
    after = song_arr_from_bk(song_bkget(s, 1, f"{tag} 复核")["raw"])
    (s.ok if after == entry else s.fail)(
        f"{tag}：还原后 FM-1 48..83 == 入口（实得 {after}）")
    return after == entry


def run_song(s: Session) -> None:
    """song 场景（5D-3 Task 3 重写）：SONG 编排编辑器在 **LOCAL 与 COMPANION** 两模式的矩阵。

    LOCAL（页 + 引擎真值）：
      ① `UI song`(11)/`UI TAB SONG`/`UI SUB` 令牌 + `UI MEM` 的 SONG est/组预算；
      ② 初始帧与像素抽检（状态行、A–D 卡、动作行、编排卡、底栏、组签）；
      ③ section 卡 STORE/LOAD/JUMP/ERASE（只用**入口为空**的槽，收尾擦回空）；
         空 scene 的 LOAD/JUMP 可见拒绝（`ERR not_found` + `* : EMPTY`）；
         ERASE 已存 scene ⇒ `arr_drop_scene` 把歌曲引用拿走；
      ④ 编排编辑：SELECT/◀/▶/X/section/BARS/TIMES/LOOP/ADD、BARS 1/64 与 TIMES 容量钳位；
      ⑤ 折叠/展开：TIMES+ 后 `STORE SONG` 仍是引擎旧值；SEND 展开成逐项；READ 折回；
      ⑥ 走带守卫（LOCAL playing）：编辑/模式/SEND 回 `STOP FIRST` 且引擎歌曲不变；
      ⑦ live 播放中的 JUMP（空 scene 拒绝 + 已存 scene 生效）与 chain begin/commit/cancel；
      ⑧ SONG 模式 + 缺 scene 整首拒播；SONG REC 空 take = `last=no_song` 且不覆盖歌曲；
      ⑨ SONG↔SEQ ×10、SEQ↔SONG ×10 的 pool_free 往返 + FILE→LIVE 过渡峰值。

    COMPANION（FM-1 真值）：
      ⑩ `SYNC SONG` 与 `FM1 BKGET 1` 的 48..83 逐项一致（显示真值）；
         页面显示 = 设备编排（BARS± 回显）；READ 丢弃未提交编辑、回到设备编排；
         编辑 → SEND ⇒ 48..83 等于编辑、**48 之前与 84 之后的字节与写前逐字节相同**；
         走带中 SEND ⇒ 设备 rc 3（STOP FIRST）且缓冲/dirty 保留（停后 SEND 成功）；
         链 / SONG 模式 / SONG REC 往返（链提交需 loop 走带），逐项还原。

    **Review Focus 5**：⓪ 捕获入口本地编排 + FM-1 48..83（跨 ScenarioRestart 只拍一次）；
    `finally` 恢复入口编排（本地 `STORE SONG SET`、FM-1 逆编辑 + SEND），不写默认 A4/B4/C4/D4。
    本场景**破坏性**：临时占用入口为空的一个 section 槽与歌曲顺序；自带归一、可重复。
    """
    s.cmd("UI")
    m = re.search(r"UI page=(\w+) \((\d+)\)", s.last)
    entry_page = (m.group(1), m.group(2)) if m else ("seq", "20")

    def capture_entry() -> dict:
        """入口快照（命令会改变状态，但跨 ScenarioRestart 只求值一次）。"""
        mode = sync_mode(s)["mode"]
        s.cmd("FM1 STATUS")
        link_ok = bool(re.search(r"^FM1 STATUS link=ready .*proto=12 .*need_upgrade=0", s.last,
                                 re.MULTILINE))
        s.cmd("STORE STATS")
        auto = s.snap_int(r"autosave=(\d)")
        s.cmd("STATE SNAP")
        playing = s.snap_int(r"playing=(\d)")
        sel = s.snap_int(r"selected_track=(\d)")   # 选中轨在 LIVEHASH 里：收口必须回入口值
        cfg = song_cfg(s)
        sec = song_section(s)
        song = seq_song(s)
        live = sync_live(s) if link_ok else None   # 含每轨 LEN：收口按轨写回（song 不写 LEN，但 section 装载会）
        if live is not None and sorted(live["len"]) != [0, 1, 2, 3]:
            raise InjectError(f"⓪ SYNC LIVE 缺每轨 LEN（{sorted(live['len'])}）：{s.last.strip()[-200:]!r}")
        bk = song_bkget(s, 1, "⓪ 入口 FM-1 设置对象") if link_ok else None
        return {"mode": mode, "page": entry_page, "auto": auto,
                "playing": playing, "sel": sel, "cfg": cfg, "sec": sec, "song": song,
                "live": live, "bk": bk, "link": link_ok}

    entry = session_once(s, "song.entry", capture_entry, "⓪ 入口快照")
    if not entry["link"]:
        raise InjectError("song 场景要求 FM-1 已接且协议 12（COMPANION 段需要设备真值）："
                          "FM1 STATUS 不是 link=ready proto=12 need_upgrade=0")
    entry_arr_fm1 = song_arr_from_bk(entry["bk"]["raw"])
    edited = s.snapshots.get("song.fm1.edited")
    touched = []
    companion_started = False

    def restore_local() -> None:
        """恢复 LOCAL 入口：歌曲顺序、临时 section 槽、SONG 模式/live、autosave、页。"""
        try:
            ensure_stopped(s)
            cur = song_cfg(s)
            if cur["count"] != entry["cfg"]["count"] or cur["loop"] != entry["cfg"]["loop"] or \
                    any(cur["entry"].get(i) != entry["cfg"]["entry"].get(i)
                        for i in range(entry["cfg"]["count"])):
                song_set_local(s, entry["cfg"]["count"], entry["cfg"]["loop"],
                               [entry["cfg"]["entry"][i] for i in range(entry["cfg"]["count"])],
                               "收口：恢复入口歌曲顺序（不写默认 A4/B4/C4/D4）")
            for slot in list(touched):
                if not (entry["sec"]["ready"] & (1 << slot)):
                    proj_erase(s, slot, f"收口：擦临时 section {'ABCD'[slot]}")
            touched.clear()
            if entry["song"]["mode"] == "song":
                s.cmd("SEQ SONG MODE song")
                s.expect(r"SEQ SONG mode=song", "收口：SONG 模式回入口")
            else:
                s.cmd("SEQ SONG MODE loop")
                s.expect(r"SEQ SONG mode=loop", "收口：LOOP 模式回入口")
            want_live = entry["sec"]["live"]
            if want_live in "ABCD" and song_section(s)["live"] != want_live:
                s.cmd(f"SEQ SECTION {want_live} LOAD")
                s.expect(rf"SEQ SECTION {want_live} LOAD OK", "收口：live section 回入口")
                (s.ok if song_section(s)["live"] == want_live else s.fail)(
                    f"收口：live={song_section(s)['live']}（入口 {want_live}）")
            s.cmd("STATE SNAP")
            if s.snap_int(r"selected_track=(\d)") != entry["sel"]:
                # 选中轨在 LIVEHASH 里（`proj_capture` 的 p->sel）：FM-1 LEN 还原要经 LOCAL 选轨，
                # 会改本地选中轨，收口必须放回入口值，否则 runner 的 LIVEHASH 门禁假红。
                select_track(s, entry["sel"])
            if entry["playing"] and seq_playing(s) == 0:
                seq_apply(s, "PLAY", "收口：恢复入口本地走带")
            store_cmd(s, "STORE AUTO ON" if entry["auto"] else "STORE AUTO OFF",
                      r"^STORE AUTO (?:on|off)\r?$", "收口：autosave 回入口开关")
            s.cmd(f"UI {entry['page'][0]}")
            s.expect(rf"UI page={entry['page'][0]} \({entry['page'][1]}\)", "收口：回入口页")
        except InjectError as e:
            s.ser.note(f"收口：LOCAL 还原未完成：{e}")
            s.fail(f"收口：LOCAL 还原未完成：{e}")

    def restore_companion() -> None:
        """恢复 FM-1：停走带、清链、入口编排、入口 SONG 模式；再回入口模式。"""
        try:
            if sync_mode(s)["mode"] != "companion":
                s.cmd("SYNC MODE companion")
                s.expect(r"^SYNC MODE mode=companion", "收口：进入 COMPANION 还原 FM-1")
            s.cmd("SYNC HOLD off")   # 异常停在 HOLD on 时也要放行队列
            sync_wait_queue(s, 30.0)
            if sync_live(s)["playing"]:
                seq_apply(s, "STOP", "收口：停 FM-1 走带")
                song_wait_live(s, lambda lv: not lv["playing"], "收口：FM-1 playing=0")
            lv = sync_live(s)
            if lv["chain"][0]:
                seq_apply(s, "CHAIN COMMIT", "收口：清 FM-1 链（op 9 [9,0]）")
                sync_wait_queue(s, 30.0)
                song_wait_live(s, lambda v: v["chain"][0] == 0, "收口：FM-1 chain=0")
            ok = song_restore_companion_arrangement(s, entry_arr_fm1, edited, "收口")
            if ok:
                after = song_bkget(s, 1, "收口：FM-1 复核")["raw"]
                (s.ok if after[:48] == entry["bk"]["raw"][:48] and
                 after[84:] == entry["bk"]["raw"][84:] else s.fail)(
                    "收口：FM-1 对象 48..83 之外的字节与入口逐字节相同")
            # LEN 属于 FM-1 的工作程序（section 装载 / op 8 组会改它），48..83 的编排逆编辑不覆盖它：
            # ⓪ 捕获的四轨 LEN 在收口逐项写回，并断言与入口一致（跨场景污染会让 seq ⑨ 的手势窗口不足）。
            want_len = (entry["live"] or {}).get("len", {})
            if want_len:
                for t in sorted(want_len):
                    cur = fm1_trackdump(s, t)["p"].get(SEQ_LEN_ID)
                    if cur == want_len[t]:
                        continue
                    if not fm1_track_len_set(s, t, want_len[t],
                                             f"收口：FM-1 T{t} LEN {cur}→{want_len[t]}"):
                        s.fail(f"收口：FM-1 T{t} LEN 未落到入口 {want_len[t]}")
                got_len = {t: fm1_trackdump(s, t)["p"].get(SEQ_LEN_ID) for t in sorted(want_len)}
                bad = {t: (want_len[t], got_len.get(t)) for t in want_len
                       if got_len.get(t) != want_len[t]}
                (s.ok if not bad else s.fail)(
                    f"收口：FM-1 四轨 LEN == 入口 {want_len}" + ("" if not bad else f" 不符 {bad}"))
                if entry["live"]["sel"] != sync_live(s)["sel"]:
                    sync_device_select(s, entry["live"]["sel"])
            live = sync_live(s)
            want_song = bool(entry["live"]["song_mode"]) if entry["live"] else False
            if bool(live["song_mode"]) != want_song:
                s.cmd("UI song")
                s.expect(r"UI page=song \(11\)", "收口：UI song（SONG 模式回入口）")
                time.sleep(UI_TICK_S * 2)
                song_action(s, song_top_xy(0), "SONG", "收口：SONG 模式回入口", "MODE:")
                song_wait_live(s, lambda v: bool(v["song_mode"]) == want_song,
                               "收口：FM-1 SONG 模式回入口")
            if entry["live"] and entry["live"]["playing"]:
                seq_apply(s, "PLAY", "收口：恢复入口的 FM-1 走带")
                song_wait_live(s, lambda v: v["playing"], "收口：FM-1 playing 回入口")
            if sync_mode(s)["mode"] != entry["mode"]:
                s.cmd(f"SYNC MODE {entry['mode']}")
                s.expect(rf"^SYNC MODE mode={entry['mode']}", "收口：模式回入口")
        except InjectError as e:
            s.ser.note(f"收口：FM-1 还原未完成：{e}")
            s.fail(f"收口：FM-1 还原未完成：{e}")

    try:
        # ---------- ⓪ 归一（LOCAL 已知编排；临时 section 只用入口为空的槽） ----------
        if entry["mode"] != "local":
            s.cmd("SYNC MODE local")
            s.expect(r"^SYNC MODE mode=local", "⓪ 归一到 LOCAL")
        ensure_stopped(s)
        store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⓪ STORE AUTO OFF")
        s.cmd("SEQ SONG MODE loop")
        s.expect(r"SEQ SONG mode=loop", "⓪ 归一到 loop 模式")
        song_set_local(s, 4, 0, [(0, 4), (1, 4), (2, 4), (3, 4)], "⓪ 编排归一到 A4 B4 C4 D4（仅本场景基线）")
        empties = [i for i in range(4) if not (entry["sec"]["ready"] & (1 << i))]
        s.ser.note(f"⓪ 入口 section ready=0x{entry['sec']['ready']:02X}；空槽 {empties}；"
                   f"FM-1 编排入口 count={entry_arr_fm1['count']} loop={entry_arr_fm1['loop']}")

        # ---------- ① 页面入口与组水位 ----------
        s.cmd("UI song")
        s.expect(r"UI page=song \(11\)", "① UI song → 页 11")
        s.cmd("UI TAB song")
        s.expect(r"UI TAB SONG page=song \(11\)", "① UI TAB song（与物理组签同一路径）")
        s.cmd("UI SUB 0")
        s.expect(r"UI ERR sub 0", "① SONG 单页组：UI SUB 0 → UI ERR sub")
        mem = param_mem(s)
        page11 = mem["pages"].get(11, ("?", 0, 0))
        (s.ok if page11[0] == "built" and page11[1] == SONG_EST and 0 < page11[2] <= SONG_EST
         else s.fail)(
            f"① SONG 页 state={page11[0]} est={page11[1]} delta={page11[2]}"
            f"（0 < delta ≤ {SONG_EST}）")
        grp = mem["groups"]["SONG"]
        (s.ok if grp["built"] == 1 and grp["sum_est"] == SONG_EST else s.fail)(
            f"① GROUP SONG built={grp['built']} sum_est={grp['sum_est']}"
            f"（期望 1 / {SONG_EST}）")
        (s.ok if 0 < grp["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
            f"① SONG build_ms={grp['build_ms']}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}）")

        # ---------- ② 初始帧 + 像素抽检 ----------
        time.sleep(UI_TICK_S * 2)
        img = s.capture("task3-song-local")
        s.probe_region(img, "② 状态行文本（两行 UI_TEXT）", (16, 72 + 8, 1260, 72 + 56),
                       C_TEXT, 16, 40)
        for k, letter in enumerate("ABCD"):
            x0 = SONG_CARD_X0 + k * SONG_CARD_PITCH
            s.probe(img, f"② 卡 {letter} 底（{'选中' if k == 0 else '未选中'}）",
                    x0 + 20, 72 + SONG_CARD_Y + 12, C_PANEL_SEL if k == 0 else C_PANEL, 14)
        for i, name in enumerate(SONG_SEC_ACTS):
            s.probe(img, f"② {name} chip 底", SONG_SEC_X0 + i * SONG_ACT_PITCH + 20,
                    72 + SONG_SEC_Y + 6, C_PANEL_HI, 14)
        for i, name in enumerate(SONG_TOP_ACTS):
            if name == "CANCEL":  # 非链采集态隐藏（不绘制 ⇒ 页面底色）
                s.probe(img, "② CANCEL 隐藏（采集态外）", SONG_MODE_X0 + i * SONG_ACT_PITCH + 20,
                        72 + SONG_SEC_Y + 6, C_BG, 12)
                continue
            s.probe(img, f"② {name} chip 底", SONG_MODE_X0 + i * SONG_ACT_PITCH + 20,
                    72 + SONG_SEC_Y + 6, C_PANEL_HI, 14)
        s.probe(img, "② 编排卡 1 选中底", SONG_ENTRY_X0 + 20, 72 + SONG_EDITOR_Y + 20,
                C_PANEL_SEL, 14)
        s.probe(img, "② 编排卡 2 未选中底", SONG_ENTRY_X0 + SONG_ENTRY_PITCH + 20,
                72 + SONG_EDITOR_Y + 20, C_PANEL, 14)
        s.probe(img, "② 第 5 张卡不存在（页面底色）", SONG_ENTRY_X0 + 4 * SONG_ENTRY_PITCH + 20,
                72 + SONG_EDITOR_Y + 20, C_BG, 12)
        s.probe(img, "② 底栏 LOOP OFF chip 底", SONG_CTL_XY["LOOP"][0], SONG_CTL_XY["LOOP"][1],
                C_PANEL_HI, 14)
        s.probe(img, "② 底栏 SEND 干净态 chip 底（非强调）", SONG_CTL_XY["SEND"][0],
                SONG_CTL_XY["SEND"][1], C_PANEL_HI, 14)
        s.probe(img, "② SONG 组签选中（八组导航）", *C_TAB_SONG, C_YELLOW)

        # ---------- ③ section 卡：STORE / LOAD / 空槽 ERASE（只用入口为空槽） ----------
        stored_slot = None
        empty_slot = empties[1] if len(empties) >= 2 else None
        if not empties:
            s.warn("③ section STORE/LOAD/JUMP/ERASE：入口四个 section 全部非空——无人值守下不覆盖用户 section，SKIP")
        else:
            stored_slot = empties[0]
            letter = "ABCD"[stored_slot]
            s.cmd("TAP %d %d" % song_card_xy(stored_slot))
            s.expect(rf"-> SONG card={letter} select", f"③ 选中空槽 {letter}")
            song_action(s, song_sec_xy(0), "STORE", f"③ TAP STORE({letter})", f"STORE {letter}: OK",
                        section=letter)
            touched.append(stored_slot)
            sec = song_section(s)
            (s.ok if sec["ready"] & (1 << stored_slot) else s.fail)(
                f"③ STORE {letter} 后 ready=0x{sec['ready']:02X}（bit{stored_slot}）")
            song_action(s, song_sec_xy(1), "LOAD", f"③ TAP LOAD({letter})", f"LOAD {letter}: OK",
                        section=letter)
            (s.ok if song_section(s)["live"] == letter else s.fail)(
                f"③ LOAD {letter} 后 live={song_section(s)['live']}")
            if empty_slot is not None:
                el = "ABCD"[empty_slot]
                s.cmd("TAP %d %d" % song_card_xy(empty_slot))
                s.expect(rf"-> SONG card={el} select", f"③ 选中空槽 {el}（ERASE 拒绝）")
                song_action(s, song_sec_xy(2), "ERASE", f"③ TAP ERASE 空槽 {el}",
                            f"ERASE {el}: EMPTY", section=el, err="not_found")
                sec = song_section(s)
                (s.ok if not (sec["ready"] & (1 << empty_slot)) else s.fail)(
                    f"③ 空槽 ERASE 后 ready=0x{sec['ready']:02X}（bit{empty_slot} 仍 0）")
            else:
                s.warn("③ 空槽 ERASE 的可见拒绝：只有一个空槽（已用于 STORE）——SKIP")

        # ---------- ④ 编排编辑：SELECT/◀/▶/X/section/BARS/TIMES/LOOP/ADD + 钳位 ----------
        s.cmd("UI song")
        s.expect(r"UI page=song \(11\)", "④ 回 SONG")
        time.sleep(UI_TICK_S * 2)
        song_edit(s, song_sel_xy(0), "SELECT", "④ TAP 卡 1 SELECT", entry=1, want="ENTRY SELECTED")
        song_edit(s, song_sub_xy(0, "B"), "SECTION", "④ 卡 1 section B", entry=1, want="EDIT")
        (s.ok if song_cfg(s)["count"] == 4 else s.fail)("④ 页面编辑不立即写引擎（STORE SONG count 仍 4）")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "④ READ 丢弃未提交的 section 编辑",
                  want="READ LOCAL")
        time.sleep(UI_TICK_S)
        # ◀/▶：交换卡 1/2；回显 entry 是**被按的卡**（1 起），焦点移到移动后的位置。
        song_edit(s, song_sub_xy(0, "RIGHT"), "RIGHT", "④ 卡 1 ▶（与卡 2 交换）", entry=1,
                  want="ENTRY 2 EDIT *")
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "④ SEND 交换后的顺序", want="SONG SENT")
        cfg = song_cfg(s)
        (s.ok if cfg["entry"].get(0) == (1, 4) and cfg["entry"].get(1) == (0, 4) else s.fail)(
            f"④ ▶ 交换经 SEND 落引擎：{cfg['entry']}（期望 0:(1,4) 1:(0,4)）")
        time.sleep(UI_TICK_S * 2)
        song_edit(s, song_sub_xy(3, "RIGHT"), "RIGHT", "④ 末卡 ▶ → 边界拒绝", entry=4,
                  err="invalid", want="LIMIT")
        song_edit(s, song_sub_xy(1, "LEFT"), "LEFT", "④ 卡 2 ◀ 还原", entry=2,
                  want="ENTRY 1 EDIT *")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "④ READ 还原基线", want="READ LOCAL")
        time.sleep(UI_TICK_S)
        # BARS 1/64 钳位：先用参数层 seed 到边界，再点按钮验证「不再越界」。
        song_set_local(s, 4, 0, [(0, 1), (1, 4), (2, 4), (3, 4)], "④ seed 卡 1 BARS=1")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "④ READ（载入 BARS=1）", want="READ LOCAL")
        time.sleep(UI_TICK_S)
        song_edit(s, song_sub_xy(0, "BARS-"), "BARS-", "④ BARS- 在 1 钳位", entry=1,
                  err="invalid", want="LIMIT")
        song_edit(s, song_sub_xy(0, "BARS+"), "BARS+", "④ BARS+ 1→2", entry=1, want="EDIT")
        song_set_local(s, 4, 0, [(0, 64), (1, 4), (2, 4), (3, 4)], "④ seed 卡 1 BARS=64")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "④ READ（载入 BARS=64）", want="READ LOCAL")
        time.sleep(UI_TICK_S)
        song_edit(s, song_sub_xy(0, "BARS+"), "BARS+", "④ BARS+ 在 64 钳位", entry=1,
                  err="invalid", want="LIMIT")
        # TIMES 容量：只剩 1 卡 1 step，TIMES 最大 16；到 16 后 TIMES+ 回 LIMIT。
        song_set_local(s, 1, 0, [(0, 4)], "④ seed 单卡（TIMES 容量 16）")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "④ READ（载入单卡）", want="READ LOCAL")
        time.sleep(UI_TICK_S)
        for want in range(2, 17):
            song_edit(s, song_sub_xy(0, "TIMES+"), "TIMES+", f"④ TIMES+ → {want}", entry=1,
                      want="EDIT")
        song_edit(s, song_sub_xy(0, "TIMES+"), "TIMES+", "④ TIMES+ 在容量 16 钳位", entry=1,
                  err="invalid", want="LIMIT")
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "④ SEND 16 个同 section", want="SONG SENT")
        cfg = song_cfg(s)
        (s.ok if cfg["count"] == 16 and all(cfg["entry"].get(i) == (0, 4) for i in range(16))
         else s.fail)(f"④ TIMES 展开：count={cfg['count']}（期望 16 × A4）")
        song_set_local(s, 4, 0, [(0, 4), (1, 4), (2, 4), (3, 4)], "④ 恢复基线 4 卡")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "④ READ（回基线）", want="READ LOCAL")
        time.sleep(UI_TICK_S)
        # ADD / DELETE：ADD 继承上一卡 section+1、bars；满 16 step 再 ADD 拒绝。
        song_edit(s, SONG_CTL_XY["ADD"], "ADD", "④ ADD 第 5 卡", want="ADD: 5 STEPS")
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "④ SEND ADD 后的顺序", want="SONG SENT")
        cfg = song_cfg(s)
        (s.ok if cfg["count"] == 5 and cfg["entry"].get(4) == (0, 4) else s.fail)(
            f"④ ADD：count={cfg['count']} 末项={cfg['entry'].get(4)}（D→A 轮转、继承 bars 4）")
        time.sleep(UI_TICK_S * 2)
        song_edit(s, song_sub_xy(4, "DELETE"), "DELETE", "④ X 删除第 5 卡", entry=5,
                  want="ENTRY 4 EDIT *")
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "④ SEND 删除后", want="SONG SENT")
        (s.ok if song_cfg(s)["count"] == 4 else s.fail)("④ DELETE：count 回 4")
        song_set_local(s, 1, 0, [(0, 4)], "④ seed 单卡（DELETE 下界）")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "④ READ（单卡）", want="READ LOCAL")
        time.sleep(UI_TICK_S)
        song_edit(s, song_sub_xy(0, "DELETE"), "DELETE", "④ 单卡 X → 边界拒绝", entry=1,
                  err="invalid", want="LIMIT")
        # LOOP 往返（SEND 才落引擎）
        song_set_local(s, 4, 0, [(0, 4), (1, 4), (2, 4), (3, 4)], "④ 恢复基线（LOOP 用例）")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "④ READ（LOOP 用例）", want="READ LOCAL")
        time.sleep(UI_TICK_S)
        song_edit(s, SONG_CTL_XY["LOOP"], "LOOP", "④ LOOP ON", want="LOOP ON")
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "④ SEND LOOP ON", want="SONG SENT")
        (s.ok if song_cfg(s)["loop"] == 1 else s.fail)("④ STORE SONG loop=1")
        song_edit(s, SONG_CTL_XY["LOOP"], "LOOP", "④ LOOP OFF", want="LOOP OFF")
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "④ SEND LOOP OFF", want="SONG SENT")
        (s.ok if song_cfg(s)["loop"] == 0 else s.fail)("④ STORE SONG loop=0")

        # ---------- ⑤ 折叠 / 展开 / READ ----------
        song_set_local(s, 4, 0, [(0, 4), (1, 4), (2, 4), (3, 4)], "⑤ 恢复基线（折叠用例）")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "⑤ READ（折叠用例）", want="READ LOCAL")
        time.sleep(UI_TICK_S)
        song_edit(s, song_sub_xy(0, "TIMES+"), "TIMES+", "⑤ 卡 1 TIMES 1→2", entry=1,
                  want="EDIT")
        (s.ok if song_cfg(s)["count"] == 4 else s.fail)(
            "⑤ 折叠：TIMES2 在 SEND 前不改变引擎顺序（count 仍 4）")
        img = s.capture("task3-song-dirty")
        s.probe(img, "⑤ SEND* 脏态（UI_ACCENT 底）", SONG_CTL_XY["SEND"][0],
                SONG_CTL_XY["SEND"][1], C_YELLOW, 14)
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "⑤ SEND 展开 TIMES", want="SONG SENT")
        cfg = song_cfg(s)
        (s.ok if cfg["count"] == 5 and cfg["entry"].get(0) == (0, 4)
         and cfg["entry"].get(1) == (0, 4) and cfg["entry"].get(2) == (1, 4) else s.fail)(
            f"⑤ SEND 展开：count={cfg['count']} entry={cfg['entry']}（期望 A4 A4 B4 C4 D4）")
        time.sleep(UI_TICK_S * 2)
        song_edit(s, SONG_CTL_XY["READ"], "READ", "⑤ READ 折回 4 卡", want="READ LOCAL")
        time.sleep(UI_TICK_S)
        song_edit(s, song_sub_xy(0, "TIMES-"), "TIMES-", "⑤ READ 后 TIMES 仍是 2（→1）",
                  entry=1, want="EDIT")
        song_edit(s, song_sub_xy(0, "TIMES+"), "TIMES+", "⑤ TIMES 还原 2", entry=1, want="EDIT")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "⑤ READ 清脏", want="READ LOCAL")
        time.sleep(UI_TICK_S)
        song_set_local(s, 4, 0, [(0, 4), (1, 4), (2, 4), (3, 4)], "⑤ 恢复基线")

        # ---------- ⑤b 键盘路由（新页）：←/→ 条目焦点、↑/↓ section、ENTER = LOAD ----------
        # 键盘只改页内焦点（s_entry/s_sec），选中卡以 UI_PANEL_SEL 底的像素为真值；
        # section 移动后回到本场景的临时槽做 ENTER=LOAD（绝不 LOAD 用户 section）。
        song_edit(s, song_sel_xy(0), "SELECT", "⑤b 归一到 entry 1", entry=1, want="ENTRY SELECTED")
        time.sleep(UI_TICK_S * 2)

        # 抽检点（与下面的 probe 同源）：选中底 C_PANEL_SEL / 未选中底 C_PANEL。
        ex1 = (SONG_ENTRY_X0 + 20, 72 + SONG_EDITOR_Y + 20)
        ex2 = (SONG_ENTRY_X0 + SONG_ENTRY_PITCH + 20, 72 + SONG_EDITOR_Y + 20)
        ca = (SONG_CARD_X0 + 20, 72 + SONG_CARD_Y + 12)
        cb = (SONG_CARD_X0 + SONG_CARD_PITCH + 20, 72 + SONG_CARD_Y + 12)

        def want_colors(img, *pts) -> bool:
            """(x, y, rgb) 全对（容差 14）——给 capture_until 判「本帧已落定」。"""
            return all(shot.check_pixel(img, x, y, *rgb, 14)[0] for x, y, rgb in pts)

        img = s.capture_until("task3-song-key-entry0",
                              lambda im: want_colors(im, (*ex1, C_PANEL_SEL), (*ex2, C_PANEL)))
        s.probe(img, "⑤b ←/→ 起点：卡 1 选中", *ex1, C_PANEL_SEL, 14)
        s.probe(img, "⑤b ←/→ 起点：卡 2 未选中", *ex2, C_PANEL, 14)
        s.cmd("KEY 0x4C down")  # →
        s.cmd("KEY 0x4C up")
        time.sleep(UI_TICK_S * 2)
        img = s.capture_until("task3-song-key-entry1",
                              lambda im: want_colors(im, (*ex1, C_PANEL), (*ex2, C_PANEL_SEL)))
        s.probe(img, "⑤b → 后卡 1 未选中", *ex1, C_PANEL, 14)
        s.probe(img, "⑤b → 后卡 2 选中", *ex2, C_PANEL_SEL, 14)
        s.cmd("KEY 0x4A down")  # ←
        s.cmd("KEY 0x4A up")
        time.sleep(UI_TICK_S * 2)
        img = s.capture_until("task3-song-key-entry0-back",
                              lambda im: want_colors(im, (*ex1, C_PANEL_SEL), (*ex2, C_PANEL)))
        s.probe(img, "⑤b ← 后卡 1 选中", *ex1, C_PANEL_SEL, 14)
        s.probe(img, "⑤b ← 后卡 2 未选中", *ex2, C_PANEL, 14)
        # ↑/↓：卡 A 选中 → ↓ 到 B（B 选中底、A 失选）→ ↑ 回 A。
        s.cmd("TAP %d %d" % song_card_xy(0))
        s.expect(r"-> SONG card=A select", "⑤b 归一到 section A")
        time.sleep(UI_TICK_S * 2)
        img = s.capture_until("task3-song-key-secA",
                              lambda im: want_colors(im, (*ca, C_PANEL_SEL), (*cb, C_PANEL)))
        s.probe(img, "⑤b ↑/↓ 起点：卡 A 选中", *ca, C_PANEL_SEL, 14)
        s.probe(img, "⑤b ↑/↓ 起点：卡 B 未选中", *cb, C_PANEL, 14)
        s.cmd("KEY 0x4B down")  # ↓
        s.cmd("KEY 0x4B up")
        time.sleep(UI_TICK_S * 2)
        img = s.capture_until("task3-song-key-secB",
                              lambda im: want_colors(im, (*ca, C_PANEL), (*cb, C_PANEL_SEL)))
        s.probe(img, "⑤b ↓ 后卡 A 未选中", *ca, C_PANEL, 14)
        s.probe(img, "⑤b ↓ 后卡 B 选中", *cb, C_PANEL_SEL, 14)
        s.cmd("KEY 0x3B down")  # ↑
        s.cmd("KEY 0x3B up")
        time.sleep(UI_TICK_S * 2)
        img = s.capture_until("task3-song-key-secA-back",
                              lambda im: want_colors(im, (*ca, C_PANEL_SEL), (*cb, C_PANEL)))
        s.probe(img, "⑤b ↑ 后卡 A 选中", *ca, C_PANEL_SEL, 14)
        s.probe(img, "⑤b ↑ 后卡 B 未选中", *cb, C_PANEL, 14)
        ready_now = song_section(s)["ready"]
        temp_ready = stored_slot is not None and (ready_now & (1 << stored_slot))
        if temp_ready:
            letter = "ABCD"[stored_slot]
            s.cmd("TAP %d %d" % song_card_xy(stored_slot))
            s.expect(rf"-> SONG card={letter} select", f"⑤b 选中临时 {letter}（ENTER=LOAD）")
            s.cmd("KEY 0x3D down")
            s.cmd("KEY 0x3D up")
            deadline = time.monotonic() + 1.0
            live = None
            while time.monotonic() < deadline:
                live = song_section(s)["live"]
                if live == letter:
                    break
                time.sleep(0.05)
            (s.ok if live == letter else s.fail)(f"⑤b ENTER → LOAD {letter}：live={live}")
        else:
            s.warn("⑤b ENTER=LOAD：没有本场景的临时 section（入口无空槽）——"
                   "不 LOAD 用户 section，SKIP")
        # ENTER 载入的是 ③ 存下的同一内容；回基线并清脏。
        song_set_local(s, 4, 0, [(0, 4), (1, 4), (2, 4), (3, 4)], "⑤b 恢复基线（键盘路由收口）")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "⑤b READ（键盘路由收口）", want="READ LOCAL")
        time.sleep(UI_TICK_S)

        # ---------- ⑥ LOCAL 走带守卫 ----------
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "⑥ UI live")
        s.cmd("TAP %d %d" % LIVE_PLAY)
        s.expect(r"-> LIVE play value=1", "⑥ TAP PLAY")
        s.cmd("STATE SNAP")
        s.expect_int(r"playing=(\d)", 1, "⑥ STATE SNAP playing=1")
        s.cmd("UI song")
        s.expect(r"UI page=song \(11\)", "⑥ 回 SONG（播放中）")
        time.sleep(UI_TICK_S * 2)
        cfg_before = song_cfg(s)
        for xy, name, label, entry_no in (
                (song_sub_xy(0, "BARS+"), "BARS+", "⑥ 播放中 BARS+", 1),
                (song_sub_xy(0, "TIMES+"), "TIMES+", "⑥ 播放中 TIMES+", 1),
                (song_sub_xy(0, "B"), "SECTION", "⑥ 播放中 section", 1),
                (SONG_CTL_XY["LOOP"], "LOOP", "⑥ 播放中 LOOP", None),
                (SONG_CTL_XY["ADD"], "ADD", "⑥ 播放中 ADD", None),
                (SONG_CTL_XY["SEND"], "SEND", "⑥ 播放中 SEND", None)):
            song_edit(s, xy, name, label, entry=entry_no, err="blocked", want="STOP FIRST")
        song_action(s, song_top_xy(0), "SONG", "⑥ 播放中 MODE", "STOP FIRST", err="blocked")
        cfg_after = song_cfg(s)
        (s.ok if cfg_after == cfg_before else s.fail)(
            f"⑥ 走带中的编辑不改歌曲：{cfg_after} vs {cfg_before}")
        s.cmd("SEQ SONG")
        s.expect(r"SEQ SONG mode=loop", "⑥ 走带中的 MODE 未切换")
        # JUMP / chain：只有已存 section 才能成功；空槽拒绝可判别。
        empty_slot = empties[1] if len(empties) >= 2 else (
            empties[0] if empties and empties[0] != stored_slot else None)
        if stored_slot is not None:
            letter = "ABCD"[stored_slot]
            if empty_slot is not None:
                el = "ABCD"[empty_slot]
                s.cmd("TAP %d %d" % song_card_xy(empty_slot))
                s.expect(rf"-> SONG card={el} select", f"⑥ 选空槽 {el}（JUMP 拒绝）")
                before = song_section(s)["live"]
                song_action(s, song_sec_xy(3), "JUMP", f"⑥ JUMP 空 scene {el}",
                            f"JUMP {el}: EMPTY", section=el, err="not_found")
                (s.ok if song_section(s)["live"] == before else s.fail)(
                    f"⑥ 空 scene JUMP 被拒后 live 仍 {before}")
            s.cmd("TAP %d %d" % song_card_xy(stored_slot))
            s.expect(rf"-> SONG card={letter} select", f"⑥ 选已存 {letter}（JUMP）")
            song_action(s, song_sec_xy(3), "JUMP", f"⑥ JUMP {letter}", f"JUMP {letter}: OK",
                        section=letter)
            deadline = time.monotonic() + 3.0
            live = None
            while time.monotonic() < deadline:
                live = song_section(s)["live"]
                if live == letter:
                    break
                time.sleep(0.05)
            (s.ok if live == letter else s.fail)(f"⑥ 下一小节生效：SEQ SECTION live={live}（期望 {letter}）")
            img = s.capture("task3-song-live")
            s.probe_region(img, "⑥ 状态行 LIVE/PLAY 文本", (16, 72 + 8, 1260, 72 + 56),
                           C_TEXT, 16, 40)
            # chain：BEGIN（立即请求首项）→ 再点同一卡进列表 → COMMIT；同 section 两项即可。
            song_action(s, song_top_xy(1), "CHAIN", f"⑥ CHAIN begin {letter}", f"CHAIN: {letter}")
            (s.ok if song_chain(s)["count"] == 0 else s.fail)(
                "⑥ CHAIN begin 只是采集（SEQ CHAIN count 仍 0）")
            s.cmd("TAP %d %d" % song_card_xy(stored_slot))
            s.expect(rf"-> SONG card={letter} select", f"⑥ 链中再点 {letter} 进列表")
            song_action(s, song_top_xy(1), "CHAIN", "⑥ CHAIN commit", f"CHAIN: {letter} {letter}")
            chain = song_chain(s)
            (s.ok if chain["count"] == 2 and chain["scenes"] == [stored_slot] * 2 else s.fail)(
                f"⑥ SEQ CHAIN count={chain['count']} scenes={chain['scenes']}（期望 2 / [{stored_slot}]*2）")
            s.cmd("SEQ CHAIN A")  # 单 tap = 取消已安装的链（与页面 CANCEL 同一 CMD_CHAIN_CANCEL）
            s.expect(r"SEQ CHAIN count=0 index=0", "⑥ 取消链 → SEQ CHAIN count=0")
            if empty_slot is not None:
                el = "ABCD"[empty_slot]
                s.cmd("TAP %d %d" % song_card_xy(stored_slot))
                s.expect(rf"-> SONG card={letter} select", "⑥ 空链用例：选已存 scene")
                song_action(s, song_top_xy(1), "CHAIN", f"⑥ 再起链 {letter}", f"CHAIN: {letter}")
                s.cmd("TAP %d %d" % song_card_xy(empty_slot))
                s.expect(rf"-> SONG card={el} select", f"⑥ 链中 tap 空 {el}")
                song_action(s, song_top_xy(1), "CHAIN", "⑥ commit 空 scene → ERR not_found",
                            "CHAIN: EMPTY", err="not_found")
                (s.ok if song_chain(s)["count"] == 0 else s.fail)(
                    "⑥ 空 scene 整份拒绝：不装半条（count=0）")
                song_action(s, song_top_xy(2), "CANCEL", "⑥ CANCEL 清被拒的采集列表",
                            "CHAIN: CANCEL")
            else:
                s.warn("⑥ 空 scene 的 chain 整份拒绝：没有第二个空槽——SKIP")
        else:
            s.warn("⑥ JUMP / CHAIN：入口没有空 section 槽（无法在不覆盖用户 section 的前提下建临时场景）——SKIP")

        # 走带中 JUMP/chain 之后的收口：停走带，ERASE 已存临时 section 验证 arr_drop_scene。
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "⑥ 回 LIVE 停走带")
        s.cmd("TAP %d %d" % LIVE_STOP)
        s.expect(r"-> LIVE stop", "⑥ TAP STOP")
        s.cmd("STATE SNAP")
        s.expect_int(r"playing=(\d)", 0, "⑥ STATE SNAP playing=0")
        # ---------- ⑦ SONG 模式 + 缺 scene 拒播 ----------
        ready = song_section(s)["ready"]
        if ready:
            first_ready = next(i for i in range(4) if ready & (1 << i))
            missing = next((i for i in range(4) if not (ready & (1 << i))), None)
            if missing is not None:
                song_set_local(s, 2, 0, [(first_ready, 2), (missing, 3)], "⑦ 编排引用空 scene")
            else:
                s.warn("⑦ 缺 scene 拒播：四个 section 都有内容——SKIP（无法造出缺 scene 的歌曲）")
                song_set_local(s, 2, 0, [(first_ready, 2), (first_ready, 3)], "⑦ 编排（无缺 scene）")
            s.cmd("UI song")
            s.expect(r"UI page=song \(11\)", "⑦ UI song")
            time.sleep(UI_TICK_S * 2)
            song_action(s, song_top_xy(0), "SONG", "⑦ 切 SONG 模式", "MODE: SONG")
            s.cmd("SEQ SONG")
            s.expect(r"SEQ SONG mode=song", "⑦ SEQ SONG mode=song")
            if missing is not None:
                s.cmd("UI live")
                s.expect(r"UI page=live \(21\)", "⑦ UI live（缺 scene PLAY）")
                s.cmd("TAP %d %d" % LIVE_PLAY)
                s.expect(r"-> LIVE play value=1", "⑦ TAP PLAY（缺 scene 的 SONG）")
                time.sleep(1.2)
                s.cmd("STATE SNAP")
                s.expect_int(r"playing=(\d)", 0, "⑦ 缺 scene 拒播：playing 仍 0")
                s.cmd("SEQ SONG")
                s.expect(r"SEQ SONG mode=song running=0", "⑦ 缺 scene 拒播：SEQ SONG running=0")
                s.cmd("UI song")
                s.expect(r"UI page=song \(11\)", "⑦ 回 SONG（缺 scene 态）")
                img = s.capture("task3-song-missing")
                s.probe_region(img, "⑦ READY 行（空位 '-'）", (16, 72 + 8, 1260, 72 + 56),
                               C_TEXT, 16, 30)
            else:
                s.warn("⑦ 缺 scene 整首拒播：没有空 section——SKIP")
            song_action(s, song_top_xy(0), "SONG", "⑦ 回 LOOP 模式", "MODE: LOOP")
            s.cmd("SEQ SONG")
            s.expect(r"SEQ SONG mode=loop", "⑦ SEQ SONG mode=loop")
        else:
            s.warn("⑦ SONG 模式 / 缺 scene：没有已存 section——SKIP")

        # ---------- ⑧ SONG REC 空 take（不覆盖歌曲；只 LOAD 本场景 ③ 存的临时 section） ----------
        ready = song_section(s)["ready"]
        temp_ready = stored_slot is not None and bool(ready & (1 << stored_slot))
        if ready:
            hash0 = live_hash(s)
            s.cmd("UI song")
            s.expect(r"UI page=song \(11\)", "⑧ UI song")
            time.sleep(UI_TICK_S * 2)
            if temp_ready:
                letter = "ABCD"[stored_slot]
                (s.ok if stored_slot in touched else s.fail)(
                    f"⑧ LOAD 目标是本场景 ③ 存的临时 section {letter}（touched 记录）")
                s.cmd("TAP %d %d" % song_card_xy(stored_slot))
                s.expect(rf"-> SONG card={letter} select", f"⑧ 选中临时 {letter}")
                sec = song_section(s)
                (s.ok if sec["ready"] & (1 << stored_slot) else s.fail)(
                    f"⑧ 临时 {letter} 仍就绪：ready=0x{sec['ready']:02X}（bit{stored_slot}）")
                song_action(s, song_sec_xy(1), "LOAD", f"⑧ LOAD 临时 {letter}",
                            f"LOAD {letter}: OK", section=letter)
                (s.ok if song_section(s)["live"] == letter else s.fail)(
                    f"⑧ live={letter}（本场景临时 section，不碰用户 section）")
            else:
                s.warn("⑧ 本场景临时 section 未就绪：不 LOAD 任何已存 section（无人值守），"
                       "SONG REC 空 take 改在入口工作 loop 上测")
            song_action(s, song_top_xy(3), "REC", "⑧ REC arm", "REC: ARMED")
            s.cmd("SEQ SREC")
            s.expect(r"SEQ SREC srec=armed", "⑧ SEQ SREC srec=armed")
            cfg_before = song_cfg(s)
            s.cmd("UI live")
            s.expect(r"UI page=live \(21\)", "⑧ UI live")
            s.cmd("TAP %d %d" % LIVE_PLAY)
            s.expect(r"-> LIVE play value=1", "⑧ PLAY（SONG REC 从下一小节起）")
            (s.ok if song_wait_srec(s, "recording", 4.0) else s.fail)(
                "⑧ SONG REC 进入 recording（下一个小节）")
            s.cmd("TAP %d %d" % LIVE_STOP)
            s.expect(r"-> LIVE stop", "⑧ 小节内 STOP 收尾空 take")
            s.cmd("STATE SNAP")
            s.expect_int(r"playing=(\d)", 0, "⑧ STOP 后 playing=0")
            s.cmd("SEQ SREC")
            s.expect(r"SEQ SREC srec=off last=no_song", "⑧ 空 take = last=no_song")
            cfg = song_cfg(s)
            (s.ok if cfg["count"] == cfg_before["count"] and
             all(cfg["entry"].get(i) == cfg_before["entry"].get(i)
                 for i in range(cfg_before["count"])) else s.fail)(
                f"⑧ NO SONG 不覆盖原歌曲：count={cfg['count']} entry={cfg['entry']}")
            hash1 = live_hash(s)
            (s.ok if hash1 == hash0 else s.fail)(
                f"⑧ 临时 section LOAD/空 take 收尾后工作工程 LIVEHASH {hash1:08X} == "
                f"起点 {hash0:08X}（未被 section LOAD 改写）")
        else:
            s.warn("⑧ SONG REC：没有已存 section——SKIP")
        song_set_local(s, 4, 0, [(0, 4), (1, 4), (2, 4), (3, 4)], "⑧ 恢复基线")

        if stored_slot is not None:
            letter = "ABCD"[stored_slot]
            other = (stored_slot + 1) % 4
            song_set_local(s, 2, 0, [(stored_slot, 2), (other, 4)], "⑥ 编排引用临时 section")
            s.cmd("UI song")
            s.expect(r"UI page=song \(11\)", "⑥ UI song（ERASE 引用用例）")
            time.sleep(UI_TICK_S * 2)
            s.cmd("TAP %d %d" % song_card_xy(stored_slot))
            s.expect(rf"-> SONG card={letter} select", f"⑥ 选中 {letter}（ERASE）")
            song_action(s, song_sec_xy(2), "ERASE", f"⑥ TAP ERASE({letter})",
                        f"ERASE {letter}: OK", section=letter)
            cfg = song_cfg(s)
            (s.ok if cfg["count"] == 1 and cfg["entry"].get(0) == (other, 4) else s.fail)(
                f"⑥ ERASE {letter} 后歌曲引用消失：count={cfg['count']} entry={cfg['entry']}")
            sec = song_section(s)
            (s.ok if not (sec["ready"] & (1 << stored_slot)) else s.fail)(
                f"⑥ ERASE 后 ready=0x{sec['ready']:02X}（bit{stored_slot} 清零）")
            if stored_slot in touched:
                touched.remove(stored_slot)
        song_set_local(s, 4, 0, [(0, 4), (1, 4), (2, 4), (3, 4)], "⑥ 恢复基线")

        # ---------- ⑨ 组预算 ----------
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑨ 起点 SEQ")
        free0 = song_pool_free(s)
        per_trip = []
        for trip in range(1, NAV_LEAK_TRIPS + 1):
            s.cmd("UI song")
            s.expect(r"UI page=song \(11\)", f"⑨ SONG↔SEQ {trip}/{NAV_LEAK_TRIPS}：UI song")
            s.cmd("UI seq")
            s.expect(r"UI page=seq \(20\)", f"⑨ SONG↔SEQ {trip}/{NAV_LEAK_TRIPS}：UI seq")
            per_trip.append(song_pool_free(s))
        drop = free0 - per_trip[-1]
        s.ser.note(f"⑨ SONG↔SEQ pool_free：{free0} → 逐次 {per_trip}")
        (s.ok if abs(drop) <= NAV_LEAK_NOISE else s.fail)(
            f"⑨ {NAV_LEAK_TRIPS} 次 SONG↔SEQ 往返后 pool_free 变化 {free0} → {per_trip[-1]}"
            f"（Δ={-drop:+d}B，允许 |Δ| ≤ {NAV_LEAK_NOISE}B）")
        steps = [free0] + per_trip
        worst = max(steps[i] - steps[i + 1] for i in range(len(steps) - 1))
        (s.ok if worst <= NAV_LEAK_NOISE else s.fail)(
            f"⑨ 单次 SONG↔SEQ 的最大池下降 {worst}B ≤ {NAV_LEAK_NOISE}B（无逐次增长）")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑨ SEQ↔SONG 起点 SEQ")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑨ SEQ↔SONG 预热：UI seq")
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "⑨ SEQ↔SONG 预热：UI live")
        s.cmd("UI song")
        s.expect(r"UI page=song \(11\)", "⑨ SEQ↔SONG 预热：UI song")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑨ SEQ↔SONG 预热：回 SEQ")
        free0 = song_pool_free(s)
        per_trip = []
        for trip in range(1, NAV_LEAK_TRIPS + 1):
            s.cmd("UI seq")
            s.expect(r"UI page=seq \(20\)", f"⑨ SEQ↔SONG {trip}/{NAV_LEAK_TRIPS}：UI seq")
            s.cmd("UI live")
            s.expect(r"UI page=live \(21\)", f"⑨ SEQ↔SONG {trip}/{NAV_LEAK_TRIPS}：UI live")
            s.cmd("UI song")
            s.expect(r"UI page=song \(11\)", f"⑨ SEQ↔SONG {trip}/{NAV_LEAK_TRIPS}：UI song")
            s.cmd("UI seq")
            s.expect(r"UI page=seq \(20\)", f"⑨ SEQ↔SONG {trip}/{NAV_LEAK_TRIPS}：UI seq")
            per_trip.append(song_pool_free(s))
        drop = free0 - per_trip[-1]
        s.ser.note(f"⑨ SEQ↔SONG pool_free：{free0} → 逐次 {per_trip}")
        (s.ok if abs(drop) <= NAV_LEAK_NOISE else s.fail)(
            f"⑨ {NAV_LEAK_TRIPS} 次 SEQ↔SONG 往返后 pool_free 变化 {free0} → {per_trip[-1]}"
            f"（Δ={-drop:+d}B，允许 |Δ| ≤ {NAV_LEAK_NOISE}B）")
        steps = [free0] + per_trip
        worst = max(steps[i] - steps[i + 1] for i in range(len(steps) - 1))
        (s.ok if worst <= NAV_LEAK_NOISE else s.fail)(
            f"⑨ 单次 SEQ↔SONG 的最大池下降 {worst}B ≤ {NAV_LEAK_NOISE}B（无逐次增长）")
        s.cmd("UI TAB FILE")
        s.expect(r"UI TAB FILE page=", "⑨ UI TAB FILE")
        s.cmd("UI SUB 1")
        s.expect(r"UI SUB 1 page=presets \(10\)", "⑨ FILE 组两页（PRESETS）")
        s.cmd("UI live", timeout=5.0)
        s.expect(r"UI page=live \(21\)", "⑨ FILE 全建 → 首建 LIVE")
        m = re.search(r"页面构建 page=LIVE\(21\) 池增量=(\d+)B 预算=(\d+)B 池剩余=(\d+)B", s.last)
        if m is None:
            s.fail("⑨ 过渡构建日志缺少 LIVE 行（池剩余不可测）")
        else:
            delta, est, free_after = (int(g) for g in m.groups())
            (s.ok if free_after >= 4096 else s.fail)(
                f"⑨ FILE→LIVE 过渡峰值 pool_free={free_after}B ≥4,096（LIVE delta={delta} 预算={est}）")

        # ---------- ⑩ COMPANION：BK 真值 / 显示 / READ / SEND / rc 3 / chain·模式·REC ----------
        s.ser.note("⑩ COMPANION：入口先读 FM-1 设置对象，收尾逆编辑回入口（Review Focus 5）")
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", "⑩ 进入 COMPANION")
        companion_started = True
        sync_wait_queue(s, 30.0)
        song_wait_live(s, lambda lv: lv["valid"], "⑩ COMPANION 快照有效")
        st = song_fm1(s)
        (s.ok if st["valid"] == 1 else s.fail)(f"⑩ SYNC SONG valid=1（实得 {st['valid']}）")
        # 上一次中断留下的逆编辑：先还原入口（不覆盖入口编排）。
        pre = song_bkget(s, 1, "⑩ 写前 BKGET")
        if song_arr_from_bk(pre["raw"]) != entry_arr_fm1:
            s.ser.note("⑩ 写前 FM-1 编排 != 入口：先按记录的逆编辑还原（上次中断的残留）")
            if not song_restore_companion_arrangement(s, entry_arr_fm1, edited, "⑩ 预还原"):
                raise InjectError("⑩ FM-1 编排与入口不符且无法自动还原——拒绝在未知编排上继续")
            pre = song_bkget(s, 1, "⑩ 预还原后 BKGET")
        arr_pre = song_arr_from_bk(pre["raw"])
        (s.ok if arr_pre == entry_arr_fm1 else s.fail)("⑩ 写前 FM-1 48..83 == 入口编排")
        # 显示真值：SYNC SONG 与 BK 48..83 逐项一致（等 fm1_state 跟随入口）。
        st = song_fm1(s)
        (s.ok if st["count"] == arr_pre["count"] and st["loop"] == arr_pre["loop"] and
         st["entry"] == arr_pre["entry"] else s.fail)(
            f"⑩ SYNC SONG 与 FM1 BKGET 1 的 48..83 一致：SONG={st['count']}/{st['loop']} "
            f"{st['entry']} BK={arr_pre['count']}/{arr_pre['loop']} {arr_pre['entry']}")
        s.cmd("UI song")
        s.expect(r"UI page=song \(11\)", "⑩ UI song（COMPANION）")
        time.sleep(UI_TICK_S * 2)
        img = s.capture("task3-song-companion")
        s.probe_region(img, "⑩ 状态行（COMPANION 显示 SONG/LOOP 与 LIVE）",
                       (16, 72 + 8, 1260, 72 + 56), C_TEXT, 16, 40)
        bar0 = arr_pre["entry"][0][1]
        d = 1 if bar0 < 64 else -1
        step_name = "BARS+" if d > 0 else "BARS-"
        inv_name = "BARS-" if d > 0 else "BARS+"
        want_edit = bar0 + d
        song_edit(s, song_sub_xy(0, step_name), step_name, "⑩ 页面显示 = 设备编排（BARS 回显）",
                  entry=1, want="EDIT")
        m = re.search(rf"SONG {re.escape(step_name)} entry=1 value=(\d+)", s.last)
        if m is None:
            s.fail("⑩ 页面显示：回显缺少 value")
        else:
            (s.ok if int(m.group(1)) == want_edit else s.fail)(
                f"⑩ 页面 BARS 显示 = 设备 {bar0} → {m.group(1)}（期望 {want_edit}）")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "⑩ READ 丢弃未提交编辑", want="READ REQUESTED")
        song_wait_fm1_busy(s)
        time.sleep(UI_TICK_S * 2)
        song_edit(s, song_sub_xy(0, step_name), step_name,
                  "⑩ READ 后页面回到设备编排（同一 BARS 回显）", entry=1, want="EDIT")
        m = re.search(rf"SONG {re.escape(step_name)} entry=1 value=(\d+)", s.last)
        (s.ok if m is not None and int(m.group(1)) == want_edit else s.fail)(
            "⑩ READ 后 buffer == 设备编排（BARS 回显一致）")
        song_edit(s, song_sub_xy(0, inv_name), inv_name, "⑩ 撤销显示用例的编辑（buffer 回入口）",
                  entry=1, want="EDIT")
        song_edit(s, SONG_CTL_XY["READ"], "READ", "⑩ READ 清脏（SEND 前）", want="READ REQUESTED")
        song_wait_fm1_busy(s)
        time.sleep(UI_TICK_S * 2)
        # 编辑 → SEND：48..83 == 编辑；其余字节逐字节相同。
        song_edit(s, song_sub_xy(0, step_name), step_name, "⑩ 编辑卡 1 BARS（SEND 用例）",
                  entry=1, want="EDIT")
        # 先把「本场景将写入的完整编排」登记为快照（DI-96：读回失败/异常也要能逆编辑），
        # 再发 SEND——commit 一旦发生，finally 的还原必须覆盖这次尝试。
        edited = {"count": arr_pre["count"], "loop": arr_pre["loop"],
                  "entry": list(arr_pre["entry"])}
        edited["entry"][0] = (edited["entry"][0][0], want_edit)
        s.snapshots["song.fm1.edited"] = edited
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "⑩ SEND 编排", want="SENDING...")
        st = song_wait_fm1_busy(s, 10.0)
        s.ser.note(f"⑩ SEND 结果：busy={st['busy']} rc={st['rc']}")
        (s.ok if st["rc"] == 0 else s.fail)(f"⑩ SEND rc=0（实得 {st['rc']}）")
        post = song_bkget(s, 1, "⑩ SEND 后 BKGET")
        arr_post = song_arr_from_bk(post["raw"])
        want_arr = edited
        (s.ok if arr_post == want_arr else s.fail)(
            f"⑩ SEND 后 48..83 == 编辑（实得 {arr_post} 期望 {want_arr}）")
        (s.ok if post["raw"][:48] == pre["raw"][:48] and
         post["raw"][84:] == pre["raw"][84:] else s.fail)(
            "⑩ SEND 只改 48..83：之前/之后的字节与写前逐字节相同")
        time.sleep(UI_TICK_S * 2)
        st = song_fm1(s)
        (s.ok if st["count"] == want_arr["count"] and st["entry"] == want_arr["entry"] else s.fail)(
            f"⑩ SEND 后 SYNC SONG 跟随编辑：{st['count']}/{st['entry']}")
        # rc 3：停走带先登记写，再在同一条队列里起播（HOLD 保证 PLAY 先于 commit 到达设备）。
        song_edit(s, song_sub_xy(0, inv_name), inv_name, "⑩ 缓冲改回入口编排（rc 3 用例）",
                  entry=1, want="EDIT")
        s.cmd("SYNC HOLD on")
        s.expect(r"^SYNC HOLD on", "⑩ SYNC HOLD on（先登记写、后起播）")
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "⑩ 走带前登记 SEND", want="SENDING...")
        # 写会话在飞：BKGET 拒绝（LIST 会重置设备暂存），编辑器锁住（SEND 成功后的重读不吞编辑）。
        song_bkget_busy(s, "⑩ SEND 中 FM1 BKGET → ERR busy")
        song_edit(s, song_sub_xy(0, step_name), step_name, "⑩ SEND 中编辑 → SEND IN PROGRESS",
                  entry=1, err="blocked", want="SEND IN PROGRESS")
        seq_apply(s, "PLAY", "⑩ 同队列 PLAY（BK commit 前到达设备）")
        s.cmd("SYNC HOLD off")
        s.expect(r"^SYNC HOLD off", "⑩ SYNC HOLD off")
        song_wait_live(s, lambda lv: lv["playing"], "⑩ FM-1 已起播")
        st = song_wait_fm1_busy(s, 10.0)
        (s.ok if st["rc"] == 3 else s.fail)(
            f"⑩ 播放中改编排 ⇒ 设备 rc=3（实得 {st['rc']}，busy={st['busy']}）")
        arr_after = song_arr_from_bk(song_bkget(s, 1, "⑩ rc3 后 BKGET")["raw"])
        (s.ok if arr_after == arr_post else s.fail)(
            f"⑩ rc 3 不写对象：48..83 仍是写前编辑 {arr_after}")
        time.sleep(UI_TICK_S * 2)
        # rc 3 后页面自身也要留下正确反馈：状态行 STOP FIRST（红字）+ SEND 仍是脏态。
        img = s.capture("task3-song-rc3-done")
        s.probe_region(img, "⑩ rc 3 后页面状态行 STOP FIRST（UI_ERROR 红字）",
                       (16, 72 + 8, 1260, 72 + 56), C_ERROR, 14, 20)
        s.probe(img, "⑩ rc 3 后 SEND* 脏态（缓冲保留）", SONG_CTL_XY["SEND"][0],
                SONG_CTL_XY["SEND"][1], C_YELLOW, 14)
        # 页面守卫：FM-1 播放中 SEND ⇒ STOP FIRST（overlay 的 playing 生效），不再登记写。
        enq0 = sync_stats(s)["enqueued"]
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "⑩ 播放中页面 SEND → STOP FIRST", err="blocked",
                  want="STOP FIRST")
        (s.ok if sync_stats(s)["enqueued"] == enq0 else s.fail)(
            "⑩ 播放中页面 SEND 没有登记新的 FM-1 请求（enqueued 不变）")
        img = s.capture("task3-song-rc3")
        s.probe_region(img, "⑩ 状态行 STOP FIRST（UI_ERROR 红字）", (16, 72 + 8, 1260, 72 + 56),
                       C_ERROR, 14, 20)
        seq_apply(s, "STOP", "⑩ 停 FM-1 走带")
        song_wait_live(s, lambda lv: not lv["playing"], "⑩ FM-1 playing=0")
        time.sleep(UI_TICK_S * 2)
        # 被拒的缓冲还在（回到入口编排）：BARS 往编辑值再回来，SEND 成功 ⇒ 对象 == 入口。
        song_edit(s, song_sub_xy(0, step_name), step_name, "⑩ rc 3 后缓冲仍是入口编排",
                  entry=1, want="EDIT")
        m = re.search(rf"SONG {re.escape(step_name)} entry=1 value=(\d+)", s.last)
        (s.ok if m is not None and int(m.group(1)) == want_edit else s.fail)(
            "⑩ rc 3 后缓冲保留了被拒的编辑（BARS 回显 = 编辑值）")
        song_edit(s, song_sub_xy(0, inv_name), inv_name, "⑩ 再改回入口编排（准备还原 SEND）",
                  entry=1, want="EDIT")
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "⑩ 停走后 SEND 还原入口编排", want="SENDING...")
        st = song_wait_fm1_busy(s, 10.0)
        (s.ok if st["rc"] == 0 else s.fail)(f"⑩ 还原 SEND rc=0（实得 {st['rc']}）")
        post2 = song_bkget(s, 1, "⑩ 还原后 BKGET")
        (s.ok if song_arr_from_bk(post2["raw"]) == entry_arr_fm1 else s.fail)(
            "⑩ 还原后 48..83 == 入口编排")
        (s.ok if post2["raw"][:48] == pre["raw"][:48] and
         post2["raw"][84:] == pre["raw"][84:] else s.fail)(
            "⑩ 还原后 48..83 之外的字节与写前逐字节相同")
        time.sleep(UI_TICK_S * 2)
        s.snapshots.pop("song.fm1.edited", None)
        edited = None
        # LOOP 映射（不只 BARS）：翻 LOOP → SEND ⇒ 设备 loop 位实际变化、count/条目不变；
        # 随后翻回并 SEND ⇒ 对象逐项回入口。快照仍先登记再发 SEND。
        want_loop = 0 if entry_arr_fm1["loop"] else 1
        loop_arr = {"count": entry_arr_fm1["count"], "loop": want_loop,
                    "entry": list(entry_arr_fm1["entry"])}
        edited = loop_arr
        s.snapshots["song.fm1.edited"] = edited
        song_edit(s, SONG_CTL_XY["LOOP"], "LOOP", "⑩ LOOP 翻转（loop 映射用例）",
                  want="LOOP ON" if want_loop else "LOOP OFF")
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "⑩ SEND LOOP 翻转", want="SENDING...")
        st = song_wait_fm1_busy(s, 10.0)
        (s.ok if st["rc"] == 0 else s.fail)(f"⑩ LOOP SEND rc=0（实得 {st['rc']}）")
        post3 = song_bkget(s, 1, "⑩ LOOP SEND 后 BKGET")
        (s.ok if song_arr_from_bk(post3["raw"]) == loop_arr else s.fail)(
            f"⑩ LOOP SEND 后 48..83 == 翻转后的编排（loop={want_loop}）")
        (s.ok if post3["raw"][:48] == pre["raw"][:48] and
         post3["raw"][84:] == pre["raw"][84:] else s.fail)(
            "⑩ LOOP SEND 只改 48..83：之前/之后的字节与写前逐字节相同")
        time.sleep(UI_TICK_S * 2)
        song_edit(s, SONG_CTL_XY["LOOP"], "LOOP", "⑩ LOOP 还原",
                  want="LOOP ON" if entry_arr_fm1["loop"] else "LOOP OFF")
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "⑩ SEND LOOP 还原", want="SENDING...")
        st = song_wait_fm1_busy(s, 10.0)
        (s.ok if st["rc"] == 0 else s.fail)(f"⑩ LOOP 还原 SEND rc=0（实得 {st['rc']}）")
        (s.ok if song_arr_from_bk(song_bkget(s, 1, "⑩ LOOP 还原后 BKGET")["raw"])
         == entry_arr_fm1 else s.fail)("⑩ LOOP 还原后 48..83 == 入口编排")
        s.snapshots.pop("song.fm1.edited", None)
        edited = None
        # 链：需要 loop 走带与已存 section；提交后立即 op 9 [9,0] 清链。
        if sync_live(s)["song_mode"]:
            s.cmd("UI song")
            s.expect(r"UI page=song \(11\)", "⑩ UI song（链前切 LOOP）")
            time.sleep(UI_TICK_S * 2)
            song_action(s, song_top_xy(0), "SONG", "⑩ 链前切 LOOP", "MODE: LOOP")
            song_wait_live(s, lambda v: not v["song_mode"], "⑩ LOOP 模式（链前提）")
        song_wait_live(s, lambda lv: not lv["song_mode"], "⑩ LOOP 模式（链前提）")
        lv = sync_live(s)
        ready_bits = lv["stored"]
        live_before = lv["section"]
        if not ready_bits:
            s.warn("⑩ chain：设备没有存好的 section（stored=0x00）——提交是设备侧空操作，改测 begin/CANCEL 往返")
        seq_apply(s, "PLAY", "⑩ 链用例起播（loop）")
        song_wait_live(s, lambda v: v["playing"], "⑩ 链用例 playing=1")
        s.cmd("UI song")
        s.expect(r"UI page=song \(11\)", "⑩ UI song（链）")
        time.sleep(UI_TICK_S * 2)
        if ready_bits:
            sec_idx = next(i for i in range(4) if ready_bits & (1 << i))
            letter = "ABCD"[sec_idx]
            s.cmd("TAP %d %d" % song_card_xy(sec_idx))
            s.expect(rf"-> SONG card={letter} select", f"⑩ 链首 {letter}")
            song_action(s, song_top_xy(1), "CHAIN", f"⑩ CHAIN begin {letter}", f"CHAIN: {letter}")
            (s.ok if sync_live(s)["chain"][0] == 0 else s.fail)(
                "⑩ CHAIN begin 只动本地态（设备 chain 仍 0）")
            s.cmd("TAP %d %d" % song_card_xy(sec_idx))
            s.expect(rf"-> SONG card={letter} select", "⑩ 链中再点同卡进列表")
            # 提交会请求首 section（下一小节装载）；等刚到小节边界再发，收尾清链的窗口
            # 有一整个小节（BPM 82 时约 3s），避免在边界前提交触发用户 section 装载。
            bar0 = song_live_bar(s)
            deadline = time.monotonic() + 8.0
            while time.monotonic() < deadline and song_live_bar(s) == bar0:
                time.sleep(0.05)
            song_action(s, song_top_xy(1), "CHAIN", "⑩ CHAIN commit（op 9，两项）",
                        f"CHAIN: {letter} {letter}")
            song_wait_live(s, lambda v: v["chain"][0] == 2, f"⑩ FM-1 chain=2/0（{letter}{letter}）")
            seq_apply(s, "CHAIN COMMIT", "⑩ 清链（op 9 [9,0]）")
            sync_wait_queue(s, 30.0)
            song_wait_live(s, lambda v: v["chain"][0] == 0, "⑩ 清链后 chain=0/0")
            after_sec = sync_live(s)["section"]
            (s.ok if after_sec == live_before else s.fail)(
                f"⑩ 链提交+清零后设备 section 仍 {live_before}（实得 {after_sec}；DI-111 窗口内未装载）")
        else:
            sec_idx = 0
            letter = "A"
            s.cmd("TAP %d %d" % song_card_xy(sec_idx))
            s.expect(r"-> SONG card=A select", "⑩ 链首 A（本地态）")
            song_action(s, song_top_xy(1), "CHAIN", "⑩ CHAIN begin A", "CHAIN: A")
            song_action(s, song_top_xy(2), "CANCEL", "⑩ CANCEL 采集列表", "CHAIN: CANCEL")
            (s.ok if song_chain(s)["count"] == 0 else s.fail)("⑩ 空设备上 CANCEL 后本地 chain=0")
        seq_apply(s, "STOP", "⑩ 链用例停走带")
        song_wait_live(s, lambda v: not v["playing"], "⑩ 链用例 playing=0")
        # 停止态 chain commit：执行端拒绝（LOCAL 同一条走带前提），页面必须显示拒绝且保留采集列表。
        s.cmd("UI song")
        s.expect(r"UI page=song \(11\)", "⑩ UI song（停止态 chain 拒绝）")
        time.sleep(UI_TICK_S * 2)
        s.cmd("TAP %d %d" % song_card_xy(sec_idx))
        s.expect(rf"-> SONG card={letter} select", "⑩ 停止态链首选卡")
        song_action(s, song_top_xy(1), "CHAIN", "⑩ 停止态 CHAIN begin", f"CHAIN: {letter}")
        s.cmd("TAP %d %d" % song_card_xy(sec_idx))
        s.expect(rf"-> SONG card={letter} select", "⑩ 停止态链中再点同卡")
        song_action(s, song_top_xy(1), "CHAIN", "⑩ 停止态 commit → 执行端拒绝",
                    "CHAIN: BLOCKED", err="blocked")
        (s.ok if sync_live(s)["chain"][0] == 0 else s.fail)(
            "⑩ 停止态 commit 被拒：设备 chain 仍 0（没有假成功）")
        # 被拒不清采集列表：CANCEL 仍可命中（未采集中 CANCEL 不可点），并且能清空。
        song_action(s, song_top_xy(2), "CANCEL", "⑩ 被拒后采集列表保留（CANCEL 可点）",
                    "CHAIN: CANCEL")
        (s.ok if song_chain(s)["count"] == 0 else s.fail)("⑩ CANCEL 后本地 list/count=0")
        # SONG 模式往返（设备真值：从当前模式翻到另一侧再翻回）。
        s.cmd("UI song")
        s.expect(r"UI page=song \(11\)", "⑩ UI song（模式往返）")
        time.sleep(UI_TICK_S * 2)
        cur_song = bool(sync_live(s)["song_mode"])
        want_song = not cur_song
        song_action(s, song_top_xy(0), "SONG", "⑩ SONG 模式切换",
                    "MODE: SONG" if want_song else "MODE: LOOP")
        song_wait_live(s, lambda v: bool(v["song_mode"]) == want_song,
                       f"⑩ FM-1 song_mode={int(want_song)}")
        song_action(s, song_top_xy(0), "SONG", "⑩ 模式切回",
                    "MODE: LOOP" if want_song else "MODE: SONG")
        song_wait_live(s, lambda v: bool(v["song_mode"]) == cur_song,
                       f"⑩ FM-1 song_mode={int(cur_song)}")
        # SONG REC 往返（入口未开时才动）。
        f0 = sync_live(s)["flags"]
        if f0 & 0x40:
            s.warn("⑩ SONG REC：入口已开——不动它（再按会收尾并落盘）")
        else:
            song_action(s, song_top_xy(3), "REC", "⑩ SONG REC 开", "REC: ARMED")
            song_wait_live(s, lambda v: (v["flags"] & 0x40) != 0, "⑩ FM-1 SONG REC 位=1")
            song_action(s, song_top_xy(3), "REC", "⑩ SONG REC 关（空录制 = NO SONG）", "REC: OFF")
            song_wait_live(s, lambda v: (v["flags"] & 0x40) == 0, "⑩ FM-1 SONG REC 位=0")
        (s.ok if (sync_live(s)["flags"] & 0x40) == (f0 & 0x40) else s.fail)(
            "⑩ SONG REC 往返后 flags bit6 == 入口")
        # 编排已还原，补充检查页面在 COMPANION 的 ERASE 拒绝（无人值守不覆盖 FM-1 section）。
        # 先把页面的 section 落点显式归到卡 A（链路测试可能停在别的字母），回显即期望值。
        time.sleep(UI_TICK_S * 2)
        s.cmd("TAP %d %d" % song_card_xy(0))
        s.expect(r"-> SONG card=A select", "⑩ COMPANION ERASE：选卡 A 定落点")
        song_action(s, song_sec_xy(2), "ERASE", "⑩ COMPANION ERASE 拒绝",
                    "ERASE N/A IN COMPANION", section="A", err="blocked")
        # 模式切换隔离：COMPANION 的 dirty 缓冲不能跟着执行端切到 LOCAL 后被 SEND 出去。
        s.cmd("UI song")
        s.expect(r"UI page=song \(11\)", "⑩ UI song（模式切换隔离）")
        time.sleep(UI_TICK_S * 2)
        song_wait_fm1_busy(s)  # 活切换前确保没有刷新会话（否则页面先报 SONG BUSY）
        song_edit(s, song_sub_xy(0, step_name), step_name, "⑩ 切模式前制造 COMPANION dirty",
                  entry=1, want="EDIT")
        local_before = song_cfg(s)
        s.cmd("SYNC MODE local")
        s.expect(r"^SYNC MODE mode=local", "⑩ 活切换 SYNC MODE local")
        time.sleep(UI_TICK_S * 2)
        # 缓冲已按新执行端重置并从本地重播种：SEND 不再是脏态（旧 COMPANION 缓冲若留着会是强调色）。
        img = s.capture("task3-song-mode-switch")
        s.probe(img, "⑩ 切 LOCAL 后 SEND 非脏（缓冲已重置）", SONG_CTL_XY["SEND"][0],
                SONG_CTL_XY["SEND"][1], C_PANEL_HI, 14)
        song_edit(s, SONG_CTL_XY["SEND"], "SEND", "⑩ 切 LOCAL 后 SEND 只发本地基线",
                  want="SONG SENT")
        local_after = song_cfg(s)
        same = (local_after["count"] == local_before["count"] and
                local_after["loop"] == local_before["loop"] and
                all(local_after["entry"].get(i) == local_before["entry"].get(i)
                    for i in range(local_before["count"])))
        (s.ok if same else s.fail)(
            f"⑩ 模式切换后旧缓冲没有被 SEND 到本地引擎：{local_after} vs {local_before}")
    finally:
        if companion_started:
            restore_companion()
        if sync_mode(s)["mode"] != "local":
            try:
                s.cmd("SYNC MODE local")
                s.expect(r"^SYNC MODE mode=local", "收口：回 LOCAL（本地还原前提）")
            except InjectError as e:
                s.ser.note(f"收口：回 LOCAL 失败：{e}")
        restore_local()
        if entry["mode"] != "local":
            try:
                s.cmd(f"SYNC MODE {entry['mode']}")
                s.expect(rf"^SYNC MODE mode={entry['mode']}", "收口：模式回入口")
            except InjectError as e:
                s.ser.note(f"收口：模式回入口失败：{e}")


# ---- sequence 场景（P4-C Task 12）：步/锁/工具 → 录音 → sections → chain → SONG ---
# 这是第八条设备场景，把 P4-C 的公共 API 与页面 UI（SEQ/LIVE/SONG）串成一条
# 端到端矩阵。段与段之间显式归一（AUTO / 走带 / 选中轨 / 步窗 / 诊断槽 D / 工程槽
# A–C / 四条轨的图案与 LEN / BPM / 歌曲顺序），因此可重复运行。
#
# 设备侧的「拍」边界（transport_req 由渲染循环消费、live_bar 在块尾推进、section
# 延迟写由 1s 任务按 idle 门限完成）都比一条命令慢，故所有走带/小节/落盘相关断言
# 都**轮询**到落地值；只有变量级的两种 FILL 语义与锁容量是同步可读的。
#
# Task 6 的 deferral 在这里按设备口径收口：
#   - take 结果（`take=`）是一次性令牌，30ms sync 通常已消费（DI-27）：断言录音的
#     **持久效果**（LEN/BPM/步内容/playing），令牌只在自由录音进行中读 state；
#   - 物理 PLAY 与 API PLAY 的分叉（drop vs close）各一条用例；
#   - 松开键在切到鼓轨后仍回原轨（`ENG SNAP ... voices` 归 0）；
#   - REC 配置不持久化（本场景只在本会话内设置）。
# DI-31（孤立 TIE 步的 CLEAR 是 no-op）的归一用 `SEQ PATTERN CLEAR`（memset + REST）
# 与「开一步再清」；入口不依赖 CLEAR 的窄路径。
SEQ_TRACK = 0
SEQ_DRUM = 3
SEQ_DIAG_SLOT = 3           # 诊断槽 D：入口/收口擦除（旧格式 fixture 的落点）
SEQ_SEC_A, SEQ_SEC_B, SEQ_SEC_C = 0, 1, 2
SEQ_LOCK_MAX = 24           # 上游 NLOCK
SEQ_LOCK_PARAM = 1          # P_ATK：p_lockable（id ≤ P_LD_AMP）
SEQ_LOCK_BAD = 29           # P_SLEN：console 接受（0..70），adapter 判非声音参数 → invalid
SEQ_LEN_ID, SEQ_DIV_ID, SEQ_MUTE_ID, SEQ_AMODE_ID, SEQ_AHOLD_ID, SEQ_VOICE_ID = 29, 30, 40, 17, 23, 37
SEQ_SIG_IDX = (0, 1, 2, 3, 4, 5)   # pattern 工具段的步内容签名（种子 0/2/4，右移一步后的对位可逐项写出）
SEQ_KEY_NOTE = 0x42         # 低行白键 z：合成轨 = 音符，鼓轨 = lane 0
SEQ_DRUM_LOW = (0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49)
SEQ_DRUM_HIGH = (0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28)
SEQ_FREE_TAKE_S = 8.0       # 自由录音按 4 小节（BPM 120）：门限 ±3% 内的抖动不影响 takt
# section A/B 用**轨道字段**区分（BPM 是 globals，arranger 刻意不随 scene 应用）：
# A 轨 0 level=104、B 轨 0 level=80；SONG 恢复的判别字段落在**选中轨 1**（level 70），
# 因此「恢复工作 loop」与「停在最后应用的 scene」hash 可区分。
SEQ_LEVEL_A = 104
SEQ_LEVEL_B = 80
SEQ_LEVEL_WORK = 70


def seq_rec_fields(s: Session) -> dict:
    """`SEQ REC` 的状态/配置投影（`take` 是一次性令牌，DI-27 不作判据）。"""
    s.cmd("SEQ REC")
    m = re.search(r"SEQ REC state=(\w+) track=(\d+) quant=(\w+) tempo=(\w+) count=(\w+) "
                  r"take=(\w+) fill_held=(\d) fill_arm=(\d)", s.last)
    if m is None:
        raise InjectError(f"SEQ REC 回显异常：{s.last.strip()!r}")
    return {"state": m.group(1), "track": int(m.group(2)), "quant": m.group(3),
            "tempo": m.group(4), "count": m.group(5), "take": m.group(6),
            "fill_held": int(m.group(7)), "fill_arm": int(m.group(8))}


def seq_locks(s: Session, track: int) -> tuple:
    """`SEQ LOCK LIST <track>` → (count, [(step, param, value)])。"""
    s.cmd(f"SEQ LOCK LIST {track}")
    m = re.search(r"SEQ LOCK LIST track=(\d+) count=(\d+)", s.last)
    if m is None:
        raise InjectError(f"SEQ LOCK LIST 回显异常：{s.last.strip()!r}")
    items = [(int(a), int(b), int(c)) for a, b, c in re.findall(
        r"^SEQ LOCK step=(\d+) param=(\d+) value=(-?\d+)\r?$", s.last, re.MULTILINE)]
    return int(m.group(2)), items


def seq_song(s: Session) -> dict:
    """`SEQ SONG` 头行（mode/running/index/bar/ready/live/dirty/chain/srec/count/loop）。"""
    s.cmd("SEQ SONG")
    m = re.search(r"SEQ SONG mode=(\w+) running=(\d+) index=(\d+) bar=(\d+) "
                  r"ready=0x([0-9A-F]{2}) live=(\S+) dirty=(\d) chain=(\d+) "
                  r"srec=(\w+) count=(\d+) loop=(\d+)", s.last)
    if m is None:
        raise InjectError(f"SEQ SONG 回显异常：{s.last.strip()!r}")
    return {"mode": m.group(1), "running": int(m.group(2)), "index": int(m.group(3)),
            "bar": int(m.group(4)), "ready": int(m.group(5), 16), "live": m.group(6),
            "dirty": int(m.group(7)), "chain": int(m.group(8)), "srec": m.group(9),
            "count": int(m.group(10)), "loop": int(m.group(11))}


def seq_srec(s: Session) -> dict:
    s.cmd("SEQ SREC")
    m = re.search(r"SEQ SREC srec=(\w+) last=(\w+)", s.last)
    if m is None:
        raise InjectError(f"SEQ SREC 回显异常：{s.last.strip()!r}")
    return {"srec": m.group(1), "last": m.group(2)}


def seq_param(s: Session, param_id: int) -> int:
    """选中轨的参数引擎真值（`PARAM <id>` 只读）。"""
    s.cmd(f"PARAM {param_id}")
    m = re.search(rf"PARAM track=(\d+) id={param_id} value=(-?\d+)", s.last)
    if m is None:
        raise InjectError(f"PARAM {param_id} 回显异常：{s.last.strip()!r}")
    return int(m.group(2))


def eng_track_level(s: Session, track: int) -> int:
    """`ENG SNAP` 的轨道 level（section 应用/恢复的判别字段；BPM 是 globals 不随 scene 走）。"""
    s.cmd("ENG SNAP")
    m = re.search(rf"ENG SNAP trk k={track} .* level=(\d+) ", s.last)
    if m is None:
        raise InjectError(f"ENG SNAP 缺少 trk k={track} 的 level：{s.last.strip()!r}")
    return int(m.group(1))


def seq_playing(s: Session) -> int:
    s.cmd("STATE SNAP")
    return s.snap_int(r"\bplaying=(\d)")


def seq_wait_playing(s: Session, want: int, timeout: float = 3.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if seq_playing(s) == want:
            return True
        time.sleep(0.05)
    return False


def seq_play_raw(s: Session, label: str) -> None:
    """只发 PLAY 的 TAP（负例用：缺 scene 的 PLAY 必须被拒，不能断言 playing=1）。

    5D-2 Task 6：PLAY/STOP 走 LIVE 工具条（回显 `-> LIVE play` / `-> LIVE stop`）。"""
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", f"{label} UI live")
    s.cmd("TAP %d %d" % LIVE_PLAY)
    s.expect(r"-> LIVE play", f"{label} TAP PLAY")


def seq_play(s: Session, label: str) -> None:
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", f"{label} UI live")
    s.cmd("TAP %d %d" % LIVE_PLAY)
    s.expect(r"-> LIVE play", f"{label} TAP PLAY")
    (s.ok if seq_wait_playing(s, 1) else s.fail)(
        f"{label} playing=1（渲染循环消费走带请求）")


def seq_stop(s: Session, label: str) -> None:
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", f"{label} UI live")
    s.cmd("TAP %d %d" % LIVE_STOP)
    s.expect(r"-> LIVE stop", f"{label} TAP STOP")
    (s.ok if seq_wait_playing(s, 0) else s.fail)(f"{label} playing=0")


def seq_wait_song(s: Session, key: str, want, timeout: float = 6.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if seq_song(s)[key] == want:
            return True
        time.sleep(0.1)
    return False


def seq_wait_srec(s: Session, want: str, timeout: float = 5.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if seq_srec(s)["srec"] == want:
            return True
        time.sleep(0.05)
    return False


def seq_wait_dirty_clear(s: Session, label: str, timeout: float = 16.0) -> bool:
    """等 1s 任务的延迟写把 dirty 清掉（停止 + 无发声 + 输入空闲 ≥1.5s + 间隔 ≥5s）。"""
    t0 = time.monotonic()
    sec = song_section(s)
    while time.monotonic() - t0 < timeout:
        sec = song_section(s)
        song = seq_song(s)
        if sec["dirty"] == 0 and song["dirty"] == 0:
            s.ok(f"{label}：{time.monotonic() - t0:.1f}s 后 dirty=0（段落+歌曲已落盘）")
            return True
        time.sleep(0.4)
    s.fail(f"{label}：{timeout:.0f}s 内 dirty 未清（section={sec}）")
    return False


def pattern_clear(s: Session, track: int, label: str) -> None:
    """整轨清空（上游 steps_clear：memset + REST + 清 lock/micro/fill，不改 LEN）。
    这是 DI-31 的**归一入口**：孤立 TIE 步也回 REST，不经过 STEP_CLEAR 的窄路径。"""
    s.cmd(f"SEQ PATTERN CLEAR {track}")
    s.expect(rf"SEQ PATTERN CLEAR track={track} arg=0 OK", label)


def seq_key(s: Session, code: int, down: bool, label: str = "") -> None:
    s.cmd(f"KEY 0x{code:02X} {'down' if down else 'up'}")
    s.expect(rf"KEY 0x{code:02X} {'down' if down else 'up'}", label)


def seq_set_track_param(s: Session, track: int, param_id: int, value: int, label: str) -> None:
    s.cmd(f"PARAM {param_id} {value}")
    s.expect(rf"PARAM track={track} id={param_id} value={value} applied={value} ", label)


def seq_normalize_tracks(s: Session, label: str) -> None:
    """四条轨的 LEN 16 / DIV 1/16（`section_bars` 取各轨最长图案；自由录音收尾会把
    NTRK 全部设成 16×bars，不归一会让 chain/section 的 bars 变成 4）。"""
    for k in range(4):
        select_track(s, k)
        seq_set_track_param(s, k, SEQ_LEN_ID, 16, f"{label}：轨 {k} LEN 16")
        seq_set_track_param(s, k, SEQ_DIV_ID, 2, f"{label}：轨 {k} DIV 1/16")
    select_track(s, SEQ_TRACK)


def seq_tap_step(s: Session, track: int, col: int, label: str) -> str:
    """合成步建音/清音：5D-1b 旧 STEP 页退役后走 console `SEQ APPLY TOGGLE`（与页面/键盘同一
    状态层命令 CMD_TOGGLE_STEP），与当前页无关。"""
    toggle_step(s, track, col, label)
    return s.last


def seq_notes_in(s: Session, track: int, steps=range(16)) -> list:
    """扫描步表，返回 [(步, 音高), …]（录音门禁用：断言持久效果，不看一次性 take 令牌）。
    音高由键位（INPUT_BASE_NOTE + offset）决定，不写死 C4——只看「有音被记下」。"""
    hits = []
    for idx in steps:
        st = eng_step(s, track, idx)
        for k in range(min(st["n"], 4)):
            hits.append((idx, st["note%d" % k]))
    return hits


def _run_sequence_body(s: Session) -> None:
    """sequence 场景（P4-C Task 12）：音序器的端到端设备矩阵。

    覆盖（每段自带归一）：
      ⓪ 归一：记录 autosave / 歌曲 / REC / 整份工作工程快照（D 保留）→ AUTO OFF / 停走带 /
         选中轨 0 / 步窗 0..16 / 擦 section A–C / 工作歌曲 A4 B4 C4 + loop / BPM 120 /
         轨 0 的 POLY·非静音·ARP OFF·HOLD OFF / 四条轨的图案清空；
      ① 深度步与工具：SPAN 的 TIE 链、micro/fill、LVL/RAT/SLIDE、24+25 锁与非法锁、
         ROTATE/UNDO/REDO 的「只动 step[]」语义、TRANSPOSE（鼓轨拒绝）、LENGTH×2÷2、
         CLEAR 清 lock/micro/fill 且不改 LEN、DI-31 的孤立 TIE 归一；
      ② 录音：自由录音的 API PLAY 收尾（LEN/BPM/步内容）与物理 PLAY 丢弃（不留步）、
         TEMPO 模式的常规录音、16 lane 鼓录音（KEY 全键位）、切轨后松键回原轨、
         FILL held/arm 两个独立变量（STOP 清 held）；
      ③ live sections：STORE 的 dirty 延迟写落盘（FIELDS/HASH 证明）、播放中 STORE
         允许、下一小节 REQUEST 生效；A/B 在**轨道字段**（轨 0 level 104/80）上也不同
         （BPM 是 globals，arranger 不随 scene 应用），HASH 因此可判别；
      ④ quick chain：A B A 的逐小节推进、9 项整份拒绝、8 项接受 + 单 tap 取消、
         空 scene 的 STORE/REQUEST/CHAIN 拒绝；
      ⑤ SONG：工作 loop 用**选中轨 1 的 level 70** 与 A/B 区分；A2+B3 自然结束与
         SONG 模式 loop=1 的 STOP 都恢复该工作 loop（LIVEHASH+轨 level+选中轨）、
         播放中应用 scene（A=104 / B=80）可观测；缺 scene 整首拒播 + 空 scene JUMP；
      ⑥ SONG REC：未到下一小节取消不写配置（REC IS ON 时 MODE 被拒）、真实 take 录到
         A→B 两项（count/entries/dirty/SAVE/INFO/LOAD）；**loop 模式**下 REQUEST B 是
         live 段切换、STOP 后停在 B（无 song_restore），与 ⑤ 的 SONG 模式区分；
      ⑦ STORE TEST 与单例 SELFTEST 之后歌曲保持（自检的 `.bss` 回滚 + song_reload）；
      ⑧ esptool 硬复位后 PER3 歌曲与 section A/B 从 flash 恢复；
      ⑨ 收口：擦 section A–C → LOAD 入口快照并断言 LIVEHASH → 歌曲/REC 回入口 → PLAY 页、
         autosave 回入口开关；异常另走尽力还原，ScenarioRestart 保持快照供重跑。

    本场景**破坏性**：占用工程槽 A–C、歌曲顺序与四条轨的图案；入口工作工程先存到诊断槽 D，
    内部只用 A–C，收口 LOAD 并断言 LIVEHASH 逐位还原，再还原歌曲/REC 配置。可重复运行。
    """
    s.ser.note("sequence 场景开始：⓪ 归一（AUTO/走带/遗留录音/选轨/步窗/诊断槽/工程槽/图案/歌曲）")
    session_once(s, "sequence.autosave", lambda: autosave_fields(s)["on"], "⓪ autosave 开关快照")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⓪ STORE AUTO OFF")
    # 上一轮异常中断可能留下 free take / SONG REC / 非默认 REC 配置：先收口再停走带
    # （REC 关闭 free take 会启动走带，故 ensure_stopped 放在它后面）。
    rec = seq_rec_fields(s)
    if rec["state"] != "off":
        s.cmd("SEQ REC TOGGLE")
        s.expect(r"SEQ REC state=\w+", "⓪ 收口遗留录音/free take")
        deadline = time.monotonic() + 2.0
        while time.monotonic() < deadline and seq_rec_fields(s)["state"] != "off":
            time.sleep(0.05)
    srec = seq_srec(s)
    if srec["srec"] != "off":
        s.cmd("SEQ SREC TOGGLE")
        s.expect(r"SEQ SREC srec=off", "⓪ 收口遗留 SONG REC")
    ensure_stopped(s)

    def song_state():
        cfg = song_cfg(s)
        s.cmd("SEQ SONG")
        m = re.search(r"^SEQ SONG mode=(song|loop) ", s.last, re.MULTILINE)
        if m is None:
            raise InjectError(f"SEQ SONG 回显缺少 mode：{s.last.strip()!r}")
        return cfg, m.group(1)

    song0, song_mode0 = session_once(s, "sequence.song", song_state, "⓪ 歌曲顺序快照")
    rec0 = session_once(s, "sequence.rec", lambda: seq_rec_fields(s), "⓪ REC 配置快照")
    proj_snapshot_open(s, "sequence.full", SEQ_DIAG_SLOT, "⓪")
    s.cmd("SEQ REC CONFIG 0 0 0")
    s.expect(r"SEQ REC state=\w+ track=\d+ quant=on tempo=free count=note",
             "⓪ REC 配置归一（quant on / FREE / NOTE）")
    ensure_window(s, 0, 16)
    select_track(s, SEQ_TRACK)
    for slot in (SEQ_SEC_A, SEQ_SEC_B, SEQ_SEC_C):
        proj_erase(s, slot, f"⓪ 清工程槽 {'ABCD'[slot]}")
    s.cmd("SEQ SONG MODE loop")
    s.expect(r"SEQ SONG mode=loop", "⓪ loop 模式")
    store_cmd(s, "STORE SONG SET 3 0 0:4 1:4 2:4",
              r"^STORE SONG SET count=3 loop=0", "⓪ 工作歌曲 A4 B4 C4（D 保留入口快照）")
    s.cmd("PARAM GLOBAL 0 120")
    s.expect(r"PARAM GLOBAL id=0 value=120 applied=120 ", "⓪ BPM 120")
    seq_normalize_tracks(s, "⓪")
    for tid, want, label in ((0, SEQ_LEVEL_A, "level 104"), (SEQ_MUTE_ID, 0, "非静音"),
                             (SEQ_AMODE_ID, 0, "ARP OFF"), (SEQ_AHOLD_ID, 0, "HOLD OFF"),
                             (SEQ_VOICE_ID, 0, "POLY")):
        seq_set_track_param(s, SEQ_TRACK, tid, want, f"⓪ 轨 0 {label}")
    select_track(s, 1)
    seq_set_track_param(s, 1, 0, SEQ_LEVEL_A, "⓪ 轨 1 level 104（⑤ 工作 loop 判别字段归一）")
    select_track(s, SEQ_DRUM)
    seq_set_track_param(s, SEQ_DRUM, SEQ_MUTE_ID, 0, "⓪ 鼓轨非静音")
    for k in range(4):
        pattern_clear(s, k, f"⓪ 清轨 {k} 图案（DI-31 归一入口）")
    select_track(s, SEQ_TRACK)
    sec = song_section(s)
    (s.ok if sec["ready"] == 1 << SEQ_DIAG_SLOT else s.fail)(
        f"⓪ 归一后 ready=0x{sec['ready']:02X}（期望只有 D 的入口快照）")

    # ---------- ① 深度步 / 锁 / 工具 ----------
    s.ser.note("① 深度步（SPAN/TIE/micro/fill）+ 24+25 锁与非法锁 + pattern 工具")
    ensure_window(s, 0, 16)
    seq_tap_step(s, SEQ_TRACK, 0, "① 步 0 建音（CMD_TOGGLE_STEP，经状态层）")
    st0 = eng_step(s, SEQ_TRACK, 0)
    (s.ok if st0["n"] == 1 and st0["time"] == 0 else s.fail)(
        f"① 步 0 = NOTE（n={st0['n']} time={st0['time']}）")
    s.cmd("SEQ EDIT SPAN 0 0 3")
    s.expect(r"SEQ EDIT SPAN track=0 step=0 OK", "① SPAN 3（步 1/2 长成 TIE）")
    t1 = eng_step(s, SEQ_TRACK, 1)
    t2 = eng_step(s, SEQ_TRACK, 2)
    (s.ok if (t1["time"] == 1 and t1["n"] == 0 and t2["time"] == 1) else s.fail)(
        f"① TIE 链：步1 time={t1['time']} n={t1['n']}、步2 time={t2['time']}（期望 1/0/1）")
    for cmd, pattern, label in (
            ("SEQ MICRO 0 0 -5", r"SEQ MICRO track=0 step=0 value=-5 OK", "① micro -5"),
            ("SEQ FILL 0 0 2", r"SEQ FILL track=0 step=0 value=2 OK", "① fill x2"),
            ("SEQ EDIT LVL 0 0 0 3", r"SEQ EDIT LVL track=0 step=0 OK", "① LVL HARD"),
            ("SEQ EDIT RAT 0 0 0 1", r"SEQ EDIT RAT track=0 step=0 OK", "① RAT x2"),
            ("SEQ EDIT SLIDE 0 0 1", r"SEQ EDIT SLIDE track=0 step=0 OK", "① SLIDE on")):
        s.cmd(cmd)
        s.expect(pattern, label)
    st0 = eng_step(s, SEQ_TRACK, 0)
    ok = (st0["micro"] == -5 and st0["fill"] == 2 and (st0["lvl"] & 3) == 3
          and (st0["rat"] & 3) == 1 and (st0["flags"] & 2) == 2)
    (s.ok if ok else s.fail)(
        f"① 步 0 深度字段 micro={st0['micro']} fill={st0['fill']} lvl={st0['lvl']} "
        f"rat={st0['rat']} flags=0x{st0['flags']:02X}（期望 -5/2/…3/…1/SLIDE）")

    # 深度步的像素证据（旧 STEP 页的 NOTE 实心 / TIE 空心 / micro 文本）随页面在 5D-1b 退役：
    # 深度字段由上面的 ENG STEP 断言覆盖，卷帘（5D-1b）落地后再补视觉证据。

    # 24 锁 + 第 25 锁 full + 非法（非声音参数）锁不变
    for i in range(SEQ_LOCK_MAX):
        s.cmd(f"SEQ LOCK SET 0 {i} {SEQ_LOCK_PARAM} {10 + i}")
        s.expect(rf"SEQ LOCK SET track=0 step={i} param={SEQ_LOCK_PARAM} value={10 + i} OK",
                 f"① 锁 {i + 1}/{SEQ_LOCK_MAX}")
    count, items = seq_locks(s, SEQ_TRACK)
    (s.ok if count == SEQ_LOCK_MAX and len(items) == SEQ_LOCK_MAX else s.fail)(
        f"① 锁满：count={count} 条目={len(items)}（期望 {SEQ_LOCK_MAX}）")
    s.cmd(f"SEQ LOCK SET 0 {SEQ_LOCK_MAX} {SEQ_LOCK_PARAM} 99")
    s.expect(r"^SEQ ERR full\r?$", "① 第 25 锁 → SEQ ERR full（判别性反例）")
    s.cmd(f"SEQ LOCK SET 0 0 {SEQ_LOCK_BAD} 5")
    s.expect(r"^SEQ ERR invalid\r?$", "① 非法锁（P_SLEN 非声音参数）→ SEQ ERR invalid")
    count2, items2 = seq_locks(s, SEQ_TRACK)
    unchanged = (count2 == SEQ_LOCK_MAX and items2 == items
                 and not any(p == SEQ_LOCK_BAD for _, p, _ in items2))
    (s.ok if unchanged else s.fail)(
        f"① 被拒的锁不改状态：count={count2}（期望 {SEQ_LOCK_MAX}）且无 param={SEQ_LOCK_BAD}")
    # CLEAR 清 lock/micro/fill（不改 LEN），锚点删除顺带把 TIE 尾巴收回
    s.cmd("SEQ EDIT CLEAR 0 0")
    s.expect(r"SEQ EDIT CLEAR track=0 step=0 OK", "① CLEAR 步 0")
    st0 = eng_step(s, SEQ_TRACK, 0)
    count3, items3 = seq_locks(s, SEQ_TRACK)
    ok = (st0["n"] == 0 and st0["micro"] == 0 and st0["fill"] == 0
          and count3 == SEQ_LOCK_MAX - 1 and all(s != 0 for s, _, _ in items3)
          and seq_param(s, SEQ_LEN_ID) == 16)
    (s.ok if ok else s.fail)(
        f"① CLEAR 清 lock/micro/fill 且不改 LEN：count={count3} micro={st0['micro']} "
        f"fill={st0['fill']} len={seq_param(s, SEQ_LEN_ID)}")
    for i in range(1, SEQ_LOCK_MAX):
        s.cmd(f"SEQ LOCK DEL 0 {i} 71")
        s.expect(rf"SEQ LOCK DEL track=0 step={i} param=71 OK", f"① 删锁步 {i}")
    count4, _ = seq_locks(s, SEQ_TRACK)
    (s.ok if count4 == 0 else s.fail)(f"① 锁清空 count={count4}")

    # 重建锚点 + SPAN + micro，做 ROTATE/UNDO/REDO 的「只动 step[]」语义
    seq_tap_step(s, SEQ_TRACK, 0, "① 重建步 0 锚点")
    s.cmd("SEQ EDIT SPAN 0 0 3")
    s.expect(r"SEQ EDIT SPAN track=0 step=0 OK", "① 重建 TIE 链")
    s.cmd("SEQ MICRO 0 0 -5")
    s.expect(r"SEQ MICRO track=0 step=0 value=-5 OK", "① 重建 micro -5")
    s.cmd("SEQ PATTERN ROTATE 0 1")
    s.expect(r"SEQ PATTERN ROTATE track=0 arg=1 OK", "① ROTATE +1")
    r0 = eng_step(s, SEQ_TRACK, 0)
    r1 = eng_step(s, SEQ_TRACK, 1)
    r2 = eng_step(s, SEQ_TRACK, 2)
    ok = (r0["n"] == 0 and r1["n"] == 1 and r2["time"] == 1 and r0["micro"] == -5)
    (s.ok if ok else s.fail)(
        f"① ROTATE 只动 step[]：步0 n={r0['n']} micro={r0['micro']}、步1 n={r1['n']}、"
        f"步2 time={r2['time']}（期望 0/-5、1、1）")
    s.cmd("SEQ PATTERN UNDO 0")
    s.expect(r"SEQ PATTERN UNDO track=0 arg=0 OK", "① UNDO")
    u0 = eng_step(s, SEQ_TRACK, 0)
    u1 = eng_step(s, SEQ_TRACK, 1)
    (s.ok if (u0["n"] == 1 and u1["time"] == 1 and u0["micro"] == -5) else s.fail)(
        f"① UNDO 恢复 steps/micro：步0 n={u0['n']} micro={u0['micro']} 步1 time={u1['time']}")
    s.cmd("SEQ PATTERN REDO 0")
    s.expect(r"SEQ PATTERN REDO track=0 arg=0 OK", "① REDO")
    d1 = eng_step(s, SEQ_TRACK, 1)
    (s.ok if d1["n"] == 1 else s.fail)(f"① REDO 回到旋转态：步1 n={d1['n']}")
    note_before = d1["note0"]
    # 上游 pattern_transpose 只取 arg 的符号（每次 1 个半音），不是「+arg」
    s.cmd("SEQ PATTERN TRANSPOSE 0 2")
    s.expect(r"SEQ PATTERN TRANSPOSE track=0 arg=2 OK", "① TRANSPOSE（arg>0）")
    d1b = eng_step(s, SEQ_TRACK, 1)
    (s.ok if d1b["note0"] == note_before + 1 else s.fail)(
        f"① TRANSPOSE arg>0：note {note_before} → {d1b['note0']}（上游每次 1 个半音）")
    s.cmd("SEQ PATTERN TRANSPOSE 0 -1")
    s.expect(r"SEQ PATTERN TRANSPOSE track=0 arg=-1 OK", "① TRANSPOSE（arg<0）")
    d1c = eng_step(s, SEQ_TRACK, 1)
    (s.ok if d1c["note0"] == note_before else s.fail)(
        f"① TRANSPOSE arg<0 回到原音：{d1c['note0']}（期望 {note_before}）")
    select_track(s, SEQ_DRUM)
    s.cmd("SEQ PATTERN TRANSPOSE 3 2")
    s.expect(r"^SEQ ERR invalid\r?$", "① 鼓轨 TRANSPOSE → SEQ ERR invalid（判别性反例）")
    select_track(s, SEQ_TRACK)
    s.cmd("SEQ PATTERN LENGTH 0 1")
    s.expect(r"SEQ PATTERN LENGTH track=0 arg=1 OK", "① LENGTH ×2")
    (s.ok if seq_param(s, SEQ_LEN_ID) == 32 else s.fail)(
        f"① LENGTH ×2：LEN={seq_param(s, SEQ_LEN_ID)}（期望 32）")
    l17 = eng_step(s, SEQ_TRACK, 17)
    (s.ok if l17["note0"] == d1c["note0"] else s.fail)(
        f"① LENGTH 复制图案：步 17 note={l17['note0']}（期望 {d1c['note0']}）")
    s.cmd("SEQ PATTERN LENGTH 0 -1")
    s.expect(r"SEQ PATTERN LENGTH track=0 arg=-1 OK", "① LENGTH ÷2")
    (s.ok if seq_param(s, SEQ_LEN_ID) == 16 else s.fail)(
        f"① LENGTH ÷2：LEN={seq_param(s, SEQ_LEN_ID)}（期望 16）")

    # DI-31：ROTATE -1 把 TIE 挪到 0、锚点挪到 15 → 孤立 TIE；CLEAR 是 no-op（已知
    # deferral，只记录不判失败），用「开一步再清」自愈。先清轨：SPAN 只往**空步**长，
    # 前面用例在步 1 留下的音符会让它停在 1 步（前提不成立）。
    pattern_clear(s, SEQ_TRACK, "① DI-31 用例：清轨 0（保证步 1 是空步）")
    seq_tap_step(s, SEQ_TRACK, 0, "① DI-31 用例：步 0 开音")
    s.cmd("SEQ EDIT SPAN 0 0 2")
    s.expect(r"SEQ EDIT SPAN track=0 step=0 OK", "① DI-31 用例：SPAN 2")
    s.cmd("SEQ PATTERN ROTATE 0 -1")
    s.expect(r"SEQ PATTERN ROTATE track=0 arg=-1 OK", "① DI-31 用例：ROTATE -1")
    orphan = eng_step(s, SEQ_TRACK, 0)
    # 先证明前提真的成立（旋转把 TIE 与锚点分离）：否则后面的「复现」只是空话
    orphan_ok = orphan["time"] == 1 and orphan["n"] == 0
    (s.ok if orphan_ok else s.fail)(
        f"① DI-31 前提：旋转后步 0 是孤立 TIE（time={orphan['time']} n={orphan['n']}，期望 1/0）")
    s.cmd("SEQ EDIT CLEAR 0 0")
    s.expect(r"SEQ EDIT CLEAR track=0 step=0 OK", "① DI-31 用例：CLEAR（已知 no-op 路径）")
    after_clear = eng_step(s, SEQ_TRACK, 0)
    if orphan_ok and after_clear["time"] == 1 and after_clear["n"] == 0:
        s.ser.note("① DI-31 复现（前提已断言）：孤立 TIE 步 CLEAR 后仍 time=1，"
                   "自愈走「开一步再清」")
    elif orphan_ok:
        s.ser.note(f"① DI-31 未复现（前提成立但 CLEAR 后 time={after_clear['time']} "
                   f"n={after_clear['n']}）：deferral 可能已修")
    else:
        s.ser.note(f"① DI-31 前提未成立（旋转后 time={orphan['time']} n={orphan['n']}）："
                   "本用例不判定复现")
    seq_tap_step(s, SEQ_TRACK, 0, "① DI-31 自愈：TAP 把 TIE 开成 NOTE")
    s.cmd("SEQ EDIT CLEAR 0 0")
    s.expect(r"SEQ EDIT CLEAR track=0 step=0 OK", "① DI-31 自愈：再 CLEAR")
    healed = eng_step(s, SEQ_TRACK, 0)
    (s.ok if healed["n"] == 0 and healed["time"] == 2 else s.fail)(
        f"① DI-31 自愈后步 0 = REST（n={healed['n']} time={healed['time']}，期望 0/2）")
    for k in range(4):
        pattern_clear(s, k, f"① 收口清轨 {k} 图案（自由录音要求整工程为空）")
    select_track(s, SEQ_TRACK)

    # ---------- ② 录音 / free take / 16 lane 鼓 / cross-track release / fill ----------
    s.ser.note("② 录音：自由录音 API PLAY 收尾、物理 PLAY 丢弃、TEMPO 常规录音、16 lane 鼓、"
               "切轨松键、FILL held/arm")
    s.cmd("SEQ REC CONFIG 0 0 0")
    s.expect(r"SEQ REC state=\w+ track=0 quant=on tempo=free count=note",
             "② REC 配置归一（quant on / FREE / NOTE）")
    s.cmd("SEQ REC TOGGLE")
    s.expect(r"SEQ REC state=armed track=0", "② 自由录音：REC arm（停止 + 空工程）")
    seq_key(s, SEQ_KEY_NOTE, True, "② 自由录音：按下第一个音（ft_start）")
    rec = seq_rec_fields(s)
    (s.ok if rec["state"] == "free_take" else s.fail)(
        f"② 自由录音进行中：SEQ REC state={rec['state']}（期望 free_take）")
    time.sleep(SEQ_FREE_TAKE_S)
    seq_key(s, SEQ_KEY_NOTE, False, "② 自由录音：松开")
    seq_play(s, "② 自由录音 API PLAY 收尾")
    rec = seq_rec_fields(s)
    (s.ok if rec["state"] == "off" else s.fail)(f"② 收尾后 SEQ REC state={rec['state']}（off）")
    length = seq_param(s, SEQ_LEN_ID)
    bpm = store_bpm(s)
    hits = seq_notes_in(s, SEQ_TRACK)
    (s.ok if length == 64 else s.fail)(
        f"② API PLAY 收尾的持久效果：LEN={length}（8s@120 ⇒ 4 小节 = 64）")
    # ft_fit 以 CTL 块计时、Tab5 的渲染块是 8×CTL：实测 8s 的 take 拟合到 112 BPM
    # （4 小节），LEN=64 才是判据；BPM 只要求落在 4 小节拟合的合理范围。
    (s.ok if 100 <= bpm <= 140 else s.fail)(
        f"② 收尾的 take 拟合出 4 小节 loop：BPM={bpm}（观测 108..132 区间；LEN=64 为判据）")
    (s.ok if hits else s.fail)(f"② 录制写回步表：{hits}")
    seq_stop(s, "② 自由录音收尾后停走带")
    for k in range(4):
        pattern_clear(s, k, f"② 清轨 {k}（丢弃收尾的 take，重建空工程）")

    # 物理 PLAY 丢弃：不留步、不改 LEN（与 API PLAY 的 close 分叉）。
    # 收尾（API close）后的 300ms 内 REC 会被 ft_owns_press() 吞掉：显式跨过窗口再 arm。
    time.sleep(0.4)
    length0 = seq_param(s, SEQ_LEN_ID)
    s.cmd("SEQ REC TOGGLE")
    s.expect(r"SEQ REC state=armed track=0", "② 丢弃用例：REC arm（再次空工程）")
    seq_key(s, SEQ_KEY_NOTE, True, "② 丢弃用例：按下音符启动自由录音")
    (s.ok if seq_rec_fields(s)["state"] == "free_take" else s.fail)(
        "② 丢弃用例：free_take 已启动")
    time.sleep(1.5)
    seq_key(s, SEQ_KEY_NOTE, False, "② 丢弃用例：松开")
    s.cmd("SEQ REC BUTTON 1")   # 物理面板 PLAY 的按下沿（ft_block 丢弃 take）
    s.expect(r"SEQ REC BUTTON down=1 OK", "② 物理 PLAY down")
    time.sleep(0.1)             # 跨过至少一个音频块（ft_block 的上升沿）
    s.cmd("SEQ REC BUTTON 0")
    s.expect(r"SEQ REC BUTTON down=0 OK", "② 物理 PLAY up")
    time.sleep(0.1)
    rec = seq_rec_fields(s)
    (s.ok if rec["state"] == "off" else s.fail)(
        f"② 物理 PLAY 丢弃后 state={rec['state']}（off，不进入播放）")
    (s.ok if seq_playing(s) == 0 else s.fail)("② 物理 PLAY 丢弃不启动走带（playing=0）")
    st0 = eng_step(s, SEQ_TRACK, 0)
    (s.ok if st0["n"] == 0 else s.fail)(
        f"② 丢弃的 take 不留步（步 0 n={st0['n']}，期望 0）")
    length_now = seq_param(s, SEQ_LEN_ID)
    (s.ok if length_now == length0 else s.fail)(
        f"② 丢弃的 take 不改 LEN（{length_now}，期望 {length0}）")

    # TEMPO 模式常规录音（播放中 rec_begin + 量化的首音）；丢弃 take 后同样等过 300ms 窗口
    time.sleep(0.4)
    s.cmd("SEQ REC CONFIG 0 1 0")
    s.expect(r"SEQ REC state=\w+ track=0 quant=on tempo=tempo count=note",
             "② TEMPO 模式配置（quant on / TEMPO / NOTE）")
    seq_set_track_param(s, SEQ_TRACK, SEQ_LEN_ID, 16, "② 常规录音：LEN 16")
    s.cmd("SEQ REC TOGGLE")
    s.expect(r"SEQ REC state=armed track=0", "② 常规录音：arm")
    seq_play(s, "② 常规录音 PLAY（arm + 播放 ⇒ 从顶录制）")
    rec = seq_rec_fields(s)
    (s.ok if rec["state"] == "recording" else s.fail)(
        f"② 播放中录音：state={rec['state']}（recording，rec 位跟随选中轨）")
    time.sleep(0.4)
    seq_key(s, SEQ_KEY_NOTE, True, "② 常规录音：弹一个音")
    time.sleep(0.1)
    seq_key(s, SEQ_KEY_NOTE, False, "② 常规录音：松开")
    time.sleep(0.4)
    s.cmd("SEQ REC TOGGLE")   # 再按一次：关录音，播放继续
    s.expect(r"SEQ REC state=off", "② 再按 REC：关录音（播放继续）")
    (s.ok if seq_playing(s) == 1 else s.fail)("② REC off 不停播放（playing=1）")
    hits = seq_notes_in(s, SEQ_TRACK)
    (s.ok if hits else s.fail)(f"② 常规录音写回步表：{hits}")
    seq_stop(s, "② 常规录音收尾 STOP")
    for k in range(4):
        pattern_clear(s, k, f"② 清轨 {k}（常规录音用例收口）")

    # cross-track release：按住合成轨音符 → 切到鼓轨 → 松开必须回原轨
    select_track(s, SEQ_TRACK)
    seq_key(s, SEQ_KEY_NOTE, True, "② 跨轨松键：轨 0 按下音符")
    (s.ok if eng_voices_poll(s, 1, SEQ_TRACK, 1.0) >= 1 else s.fail)(
        "② 跨轨松键：轨 0 voices≥1（音符在响）")
    select_track(s, SEQ_DRUM)
    seq_key(s, SEQ_KEY_NOTE, False, "② 跨轨松键：切到鼓轨后松开同一个键")
    (s.ok if eng_voices_poll(s, 0, SEQ_TRACK, 1.5) == 0 else s.fail)(
        "② 跨轨松键：轨 0 voices=0（释放回按下时的轨，未被鼓分支吞掉）")

    # 16 lane 鼓：KEY 全键位（低行 0..7 / 高行 8..15）经 CMD_DRUM_HIT 写入 dstep
    s.cmd("PARAM GLOBAL 0 40")
    s.expect(r"PARAM GLOBAL id=0 value=40 applied=40 ", "② 鼓录音用 40 BPM（步长足够容纳 32 个键事件）")
    seq_set_track_param(s, SEQ_DRUM, SEQ_LEN_ID, 16, "② 鼓轨 LEN 16")
    seq_play(s, "② 鼓录音 PLAY")
    s.cmd("SEQ REC TOGGLE")
    s.expect(r"SEQ REC state=recording track=3", "② 鼓轨录音开启（rec 位 = 选中鼓轨）")
    for lane, code in enumerate(SEQ_DRUM_LOW + SEQ_DRUM_HIGH):
        seq_key(s, code, True, f"② 鼓 lane {lane} down")
        seq_key(s, code, False, f"② 鼓 lane {lane} up")
    s.cmd("SEQ REC TOGGLE")
    s.expect(r"SEQ REC state=off", "② 鼓录音关闭")
    seq_stop(s, "② 鼓录音收尾 STOP")
    union = 0
    hit_steps = []
    for idx in range(16):
        d = seq_dstep(s, idx)
        if d["on"]:
            hit_steps.append((idx, d["on"]))
            union |= d["on"]
    (s.ok if union == 0xFFFF else s.fail)(
        f"② 16 lane 鼓录音：步 {hit_steps} 的 on 位并集=0x{union:04X}（期望 0xFFFF）")
    select_track(s, SEQ_TRACK)

    # FILL held / arm 是两个独立变量（NEXT 只翻转 arm；STOP 清 held 与 arm）
    for cmd, pattern, label in (
            ("SEQ REC FILL HOLD 1", r"SEQ REC FILL HOLD 1 OK", "② FILL 保持 down"),
            ("SEQ REC FILL NEXT", r"SEQ REC FILL NEXT OK", "② FILL NEXT 脉冲")):
        s.cmd(cmd)
        s.expect(pattern, label)
    rec = seq_rec_fields(s)
    (s.ok if rec["fill_held"] == 1 and rec["fill_arm"] == 1 else s.fail)(
        f"② 两个变量并存：held={rec['fill_held']} arm={rec['fill_arm']}（期望 1/1）")
    s.cmd("SEQ REC FILL HOLD 0")
    s.expect(r"SEQ REC FILL HOLD 0 OK", "② FILL 保持 up")
    rec = seq_rec_fields(s)
    (s.ok if rec["fill_held"] == 0 and rec["fill_arm"] == 1 else s.fail)(
        f"② NEXT 不写 held：held={rec['fill_held']} arm={rec['fill_arm']}（期望 0/1）")
    s.cmd("SEQ REC FILL NEXT")
    s.expect(r"SEQ REC FILL NEXT OK", "② FILL NEXT 再脉冲")
    rec = seq_rec_fields(s)
    (s.ok if rec["fill_arm"] == 0 else s.fail)(f"② 脉冲翻转 arm={rec['fill_arm']}（期望 0）")
    seq_play(s, "② FILL 的 STOP 收口")
    s.cmd("SEQ REC FILL HOLD 1")
    s.expect(r"SEQ REC FILL HOLD 1 OK", "② 走带中按住 FILL")
    time.sleep(0.1)
    s.cmd("SEQ REC FILL NEXT")
    s.expect(r"SEQ REC FILL NEXT OK", "② 走带中再 NEXT")
    seq_stop(s, "② STOP 清 FILL")
    rec = seq_rec_fields(s)
    (s.ok if rec["fill_held"] == 0 and rec["fill_arm"] == 0 else s.fail)(
        f"② STOP 清 FILL：held={rec['fill_held']} arm={rec['fill_arm']}（期望 0/0）")
    for k in range(4):
        pattern_clear(s, k, f"② 收口清轨 {k}")
    select_track(s, SEQ_TRACK)
    s.cmd("PARAM GLOBAL 0 120")
    s.expect(r"PARAM GLOBAL id=0 value=120 applied=120 ", "② 回 BPM 120")

    # ---------- ③ live sections / dirty 延迟写 ----------
    s.ser.note("③ live sections：STORE 的 dirty 落盘、播放中 STORE、下一小节 REQUEST")
    seq_normalize_tracks(s, "③")
    seq_set_track_param(s, SEQ_TRACK, SEQ_LEN_ID, 4, "③ section 用 LEN 4（section_bars=1）")
    seq_tap_step(s, SEQ_TRACK, 0, "③ 步 0 建音（section A 的内容）")
    s.cmd("SEQ SECTION A STORE")
    s.expect(r"SEQ SECTION A STORE OK", "③ STORE A（停止态）")
    sec = song_section(s)
    (s.ok if (sec["ready"] & 0x01) and sec["live"] == "A" and sec["dirty"] == 1 else s.fail)(
        f"③ STORE A 后 ready=0x{sec['ready']:02X} live={sec['live']} dirty={sec['dirty']}"
        f"（期望 bit0/A/1）")
    seq_wait_dirty_clear(s, "③ A 的延迟写")
    hash_a = store_hash(s, "STORE PROJ HASH 0", r"^PROJ 0 HASH=([0-9A-Fa-f]{8})\r?$",
                        "③ A 的 RAM 槽 hash")
    (s.ok if hash_a != 0 else s.fail)(f"③ A 的 RAM 槽 hash={hash_a:08X}（非空）")
    s.cmd("STORE PROJ FIELDS 0")
    store_expect(s, r"^PROJ 0 FIELDS fmt=6 .*t0\.lvl=104 .*t0\.s0=1:\d+",
                 "③ A 已落 flash（FIELDS 走 st_load + proj_import；轨 0 level=104）")

    # section B 与 A 在**轨道字段**上也不同（level 104 → 80）：BPM 是 globals，arranger
    # 刻意不随 scene 应用，只靠 BPM 的 A/B 在「应用/恢复」上不可判别。
    seq_set_track_param(s, SEQ_TRACK, 0, SEQ_LEVEL_B, "③ section B 的轨 0 level=80")
    s.cmd("PARAM GLOBAL 0 132")
    s.expect(r"PARAM GLOBAL id=0 value=132 applied=132 ", "③ 改 BPM（section B 的内容）")
    seq_play(s, "③ 播放中 STORE B")
    s.cmd("SEQ SECTION B STORE")
    s.expect(r"SEQ SECTION B STORE OK", "③ 播放中 STORE B（允许）")
    sec = song_section(s)
    playing_now = seq_playing(s)
    (s.ok if (sec["ready"] & 0x02) and sec["live"] == "B" and playing_now == 1 else s.fail)(
        f"③ 播放中 STORE B 不停走带：ready=0x{sec['ready']:02X} live={sec['live']} "
        f"playing={playing_now}")
    s.cmd("SEQ SECTION A REQUEST")
    s.expect(r"SEQ SECTION A REQUEST OK", "③ 下一小节 REQUEST A")
    if seq_wait_song(s, "live", "A", 6.0):
        s.ok("③ REQUEST 在下一小节生效：SEQ SECTION live=A")
    else:
        s.fail("③ REQUEST 6s 内未生效（live 仍非 A）")
    seq_stop(s, "③ 停走带等 B 落盘")
    seq_wait_dirty_clear(s, "③ B 的延迟写")
    hash_b = store_hash(s, "STORE PROJ HASH 1", r"^PROJ 1 HASH=([0-9A-Fa-f]{8})\r?$",
                        "③ B 的 RAM 槽 hash")
    (s.ok if hash_b != 0 and hash_b != hash_a else s.fail)(
        f"③ A/B 是不同的 section：A={hash_a:08X} B={hash_b:08X}")
    s.cmd("STORE PROJ FIELDS 1")
    store_expect(s, r"^PROJ 1 FIELDS fmt=6 .*bpm=132 .*t0\.lvl=80 ",
                 "③ B 已落 flash（FIELDS：bpm=132、轨 0 level=80）")
    seq_set_track_param(s, SEQ_TRACK, 0, SEQ_LEVEL_A, "③ 轨 0 level 回 104（后续 LOAD A 同值）")

    # ---------- ④ quick chain ----------
    s.ser.note("④ quick chain：A B A 的逐小节推进、9 项整份拒绝、8 项接受 + 取消、空 scene 拒绝")
    s.cmd("SEQ SECTION A LOAD")
    s.expect(r"SEQ SECTION A LOAD OK", "④ LOAD A（工作 loop + live=A）")
    seq_play(s, "④ chain 起播")
    s.cmd("SEQ CHAIN A B A")
    s.expect(r"SEQ CHAIN count=3 index=0 bars=1", "④ SEQ CHAIN A B A")
    chain = song_chain(s)
    (s.ok if chain["scenes"] == [0, 1, 0] else s.fail)(
        f"④ chain 场景序={chain['scenes']}（期望 [0,1,0]）")
    t0 = time.monotonic()
    advanced = False
    while time.monotonic() - t0 < 8.0:
        ch = song_chain(s)
        if ch["index"] >= 1:
            advanced = True
            break
        time.sleep(0.2)
    (s.ok if advanced else s.fail)(
        "④ chain 按 section_bars 推进：8s 内 index ≥ 1（每小节 1 项）")
    s.cmd("SEQ CHAIN A B A B A B A B A")
    s.expect(r"^SEQ ERR invalid\r?$", "④ 9 项 chain → SEQ ERR invalid（判别性反例）")
    chain = song_chain(s)
    (s.ok if chain["count"] == 3 else s.fail)(
        f"④ 9 项被拒后 chain 不变：count={chain['count']}（期望 3）")
    s.cmd("SEQ CHAIN A B A B A B A B")
    s.expect(r"SEQ CHAIN count=8 index=0 bars=1", "④ 8 项 chain 接受")
    s.cmd("SEQ CHAIN A")
    s.expect(r"SEQ CHAIN count=0 index=0", "④ 单 tap（再次 CHAIN 一项）= 取消")
    s.cmd("SEQ CHAIN A C")
    s.expect(r"^SEQ ERR not_found\r?$", "④ 空 scene C 的 chain → SEQ ERR not_found")
    (s.ok if song_chain(s)["count"] == 0 else s.fail)("④ 空 scene 整份拒绝：不装半条（count=0）")
    s.cmd("SEQ SECTION C REQUEST")
    s.expect(r"^SEQ ERR not_found\r?$", "④ 空 scene C 的 REQUEST → SEQ ERR not_found（判别性反例）")

    # ---------- ⑤ live loop JUMP / SONG A2+B3 / loop 恢复 / 缺 scene 拒播 ----------
    s.ser.note("⑤ live loop 的 JUMP（空 scene 可见拒绝 + B 生效）；SONG A2+B3 自然结束与 "
               "SONG 模式 loop=1 的 STOP 都恢复 playback 前的**工作 loop**；缺 scene 整首拒播")
    seq_stop(s, "⑤ 先停走带")
    s.cmd("SEQ SECTION A LOAD")
    s.expect(r"SEQ SECTION A LOAD OK", "⑤ 工作 loop 归一到 A")
    lvl = eng_track_level(s, SEQ_TRACK)
    (s.ok if lvl == SEQ_LEVEL_A else s.fail)(
        f"⑤ LOAD A：轨 0 level={lvl}（section A 的 {SEQ_LEVEL_A}）")
    select_track(s, 1)
    s.cmd("SEQ SONG MODE loop")
    s.expect(r"SEQ SONG mode=loop", "⑤ loop 模式")
    seq_play(s, "⑤ live loop 播放（JUMP 用例）")
    s.cmd("UI song")
    s.expect(r"UI page=song \(11\)", "⑤ UI song（live loop）")
    s.cmd("TAP %d %d" % song_card_xy(SEQ_SEC_C))
    s.expect(r"-> SONG card=C select", "⑤ 选中空 scene C")
    song_action(s, song_sec_xy(3), "JUMP", "⑤ live loop 中 JUMP 空 scene C", "JUMP C: EMPTY",
                section="C", err="not_found")
    (s.ok if seq_song(s)["live"] != "C" else s.fail)("⑤ 空 scene 被拒后 live 不变")
    s.cmd("TAP %d %d" % song_card_xy(SEQ_SEC_B))
    s.expect(r"-> SONG card=B select", "⑤ 选中 B")
    song_action(s, song_sec_xy(3), "JUMP", "⑤ live loop 中 JUMP B", "JUMP B: OK", section="B")
    (s.ok if seq_wait_song(s, "live", "B", 6.0) else s.fail)(
        "⑤ JUMP 在下一小节生效：SEQ SECTION live=B")
    # JUMP 真的应用了**另一份**工程：section B 的轨 0 level = 80（A = 104）
    lvl = eng_track_level(s, SEQ_TRACK)
    (s.ok if lvl == SEQ_LEVEL_B else s.fail)(
        f"⑤ JUMP B 应用 section B：轨 0 level={lvl}（B 的 {SEQ_LEVEL_B}）")
    seq_stop(s, "⑤ JUMP 用例收尾")
    # 工作 loop 与 A、B 都不同：**选中轨 1** 的 level = 70。song_restore 若失效会停在最后
    # 应用的 scene（A=104 / B=80），不会撞上 h0 ⇒ 「恢复工作 loop」的断言可判别。
    seq_set_track_param(s, 1, 0, SEQ_LEVEL_WORK, "⑤ 工作 loop 的判别字段：轨 1 level 70")
    h0 = live_hash(s)
    s.ser.note(f"⑤ 判别哈希：A={hash_a:08X} B={hash_b:08X} 工作 loop(h0)={h0:08X}")
    (s.ok if h0 not in (hash_a, hash_b) else s.fail)(
        f"⑤ 工作 loop 的 hash 与 A/B 都不同（h0={h0:08X}）")
    # SONG：A2+B3 自然结束（5 小节 @120 = 10s）后必须恢复 playback 前的工作 loop 与选中轨
    store_cmd(s, "STORE SONG SET 2 0 0:2 1:3", r"^STORE SONG SET count=2 loop=0",
              "⑤ 歌曲 A2+B3 / loop=0")
    s.cmd("SEQ SONG MODE song")
    s.expect(r"SEQ SONG mode=song", "⑤ SONG 模式")
    seq_play(s, "⑤ SONG 播放")
    (s.ok if seq_wait_song(s, "running", 1, 3.0) else s.fail)("⑤ SEQ SONG running=1")
    time.sleep(1.0)   # 第一个小节：应用 section A（轨 0/1 level 都回到 104）
    l0, l1 = eng_track_level(s, SEQ_TRACK), eng_track_level(s, 1)
    (s.ok if l0 == SEQ_LEVEL_A and l1 == SEQ_LEVEL_A else s.fail)(
        f"⑤ SONG 播放中应用 section A：轨 0/1 level={l0}/{l1}（期望 {SEQ_LEVEL_A}/{SEQ_LEVEL_A}）")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑤ 回 LIVE 等自然结束")
    if seq_wait_playing(s, 0, 18.0):
        s.ok("⑤ A2+B3 自然结束：playing=0")
    else:
        s.fail("⑤ A2+B3 18s 内未自然结束")
    song = seq_song(s)
    (s.ok if song["running"] == 0 and song["index"] == 1 else s.fail)(
        f"⑤ 自然结束：running={song['running']} index={song['index']}（期望 0/1，count 夹取）")
    h_end = live_hash(s)
    (s.ok if h_end == h0 else s.fail)(
        f"⑤ 自然结束恢复工作 loop：LIVEHASH={h_end:08X}（期望 {h0:08X}）")
    l1 = eng_track_level(s, 1)
    (s.ok if l1 == SEQ_LEVEL_WORK else s.fail)(
        f"⑤ 恢复后轨 1 level={l1}（工作 loop 的 {SEQ_LEVEL_WORK}，不是 scene 的 "
        f"{SEQ_LEVEL_A}/{SEQ_LEVEL_B}）")
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", 1, "⑤ 恢复选中轨 1（song_backup/song_restore）")
    (s.ok if song_section(s)["live"] == "B" else s.fail)("⑤ live 保持 B（song 应用不改 live）")
    # SONG 模式 + loop=1：中途 STOP 走 seq_stop 的 arrangement_clock.running 分支 → song_restore
    store_cmd(s, "STORE SONG SET 2 1 0:2 1:3", r"^STORE SONG SET count=2 loop=1",
              "⑤ 歌曲 loop=1")
    s.cmd("SEQ SONG MODE song")
    s.expect(r"SEQ SONG mode=song", "⑤ SONG 模式（loop=1）")
    seq_play(s, "⑤ loop=1 播放")
    (s.ok if seq_wait_song(s, "running", 1, 3.0) else s.fail)("⑤ loop=1 running=1")
    time.sleep(4.5)   # A2 播完 → section B 生效（轨 0 level=80、轨 1=104）
    l0, l1 = eng_track_level(s, SEQ_TRACK), eng_track_level(s, 1)
    (s.ok if l0 == SEQ_LEVEL_B and l1 == SEQ_LEVEL_A else s.fail)(
        f"⑤ loop=1 播到 section B：轨 0/1 level={l0}/{l1}（期望 {SEQ_LEVEL_B}/{SEQ_LEVEL_A}）")
    h_mid = live_hash(s)
    s.ser.note(f"⑤ loop=1 播到 B 时的 hash={h_mid:08X}（工作 loop h0={h0:08X}）")
    (s.ok if h_mid != h0 else s.fail)(
        "⑤ loop=1 中途引擎是 scene B 的状态（≠ 工作 loop，恢复断言不是空话）")
    # 视觉证据：SONG 页在 SONG 播放中（loop=1 会一直循环，截屏期间不结束）
    s.cmd("UI song")
    s.expect(r"UI page=song \(11\)", "⑤ UI song（截 SONG 播放态）")
    time.sleep(0.3)
    img = s.capture("song-live")
    s.probe_region(img, "⑤ SONG 状态行文本（两行 UI_TEXT）",
                   (16, 72 + 8, 1260, 72 + 56), C_TEXT, 16, 40)
    s.probe_region(img, "⑤ 卡文本（A/B 已存 = UI_TEXT）",
                   (16, 72 + SONG_CARD_Y + 10, 1260, 72 + SONG_CARD_Y + SONG_CARD_H - 4),
                   C_TEXT, 14, 40)
    s.probe_region(img, "⑤ 编排卡文本（序号/section/BARS/TIMES）",
                   (16, 72 + SONG_EDITOR_Y, 1260, 72 + SONG_EDITOR_Y + SONG_ENTRY_H),
                   C_TEXT, 14, 30)
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑤ 回 LIVE")
    time.sleep(0.2)
    seq_stop(s, "⑤ loop=1 中途 STOP")
    h_stop = live_hash(s)
    (s.ok if h_stop == h0 else s.fail)(
        f"⑤ SONG 模式 loop=1 的 STOP 恢复工作 loop：LIVEHASH={h_stop:08X}（期望 {h0:08X}）")
    l1 = eng_track_level(s, 1)
    (s.ok if l1 == SEQ_LEVEL_WORK else s.fail)(
        f"⑤ STOP 后轨 1 level={l1}（恢复工作 loop 的 {SEQ_LEVEL_WORK}）")
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", 1, "⑤ STOP 后选中轨仍 1")
    song = seq_song(s)
    # loop=1 的 STOP 可以落在循环任一 entry（index 0/1 都可能）；恢复由 hash/level 判
    (s.ok if song["running"] == 0 and song["index"] in (0, 1) else s.fail)(
        f"⑤ STOP 后 SEQ SONG running={song['running']} index={song['index']}（期望 0，index∈0/1）")
    (s.ok if song_section(s)["live"] == "B" else s.fail)("⑤ STOP 后 live 仍是 B（song 不改 live）")
    # 缺 scene 整首拒播（C 为空）：PLAY 被拒，playing/running 都不动
    store_cmd(s, "STORE SONG SET 2 0 0:2 2:3", r"^STORE SONG SET count=2 loop=0",
              "⑤ 歌曲第 2 项改到空 scene C")
    s.cmd("SEQ SONG MODE song")
    s.expect(r"SEQ SONG mode=song", "⑤ SONG 模式（缺 scene）")
    seq_play_raw(s, "⑤ 缺 scene PLAY")
    time.sleep(1.5)
    (s.ok if seq_playing(s) == 0 else s.fail)("⑤ 缺 scene 整首拒播：playing=0")
    song = seq_song(s)
    (s.ok if song["running"] == 0 else s.fail)(
        f"⑤ 缺 scene 拒播：SEQ SONG running={song['running']}（期望 0）")
    store_cmd(s, "STORE SONG SET 2 0 0:2 1:3", r"^STORE SONG SET count=2 loop=0",
              "⑤ 恢复 A2+B3")

    # ---------- ⑥ SONG REC ----------
    # loop 模式下 REQUEST B 是**live 段切换**（arrangement_apply），没有 song_restore：
    # STOP 后引擎停在 B——不声称「恢复原 loop」（与 ⑤ 的 SONG 模式区分）。
    s.ser.note("⑥ SONG REC：未到下一小节取消不写配置、REC IS ON 拒 MODE、真实 take 录到 A→B；"
               "loop 模式的 live 切换在 STOP 后保留（停在 B，无 song_restore）")
    s.cmd("SEQ SONG MODE loop")
    s.expect(r"SEQ SONG mode=loop", "⑥ loop 模式")
    s.cmd("SEQ SECTION A LOAD")
    s.expect(r"SEQ SECTION A LOAD OK", "⑥ 工作 loop = A")
    h1 = live_hash(s)
    lvl = eng_track_level(s, SEQ_TRACK)
    (s.ok if lvl == SEQ_LEVEL_A else s.fail)(
        f"⑥ LOAD A：轨 0 level={lvl}（A 的 {SEQ_LEVEL_A}）")
    cfg0 = song_cfg(s)
    dirty0 = seq_song(s)["dirty"]
    seq_play(s, "⑥ 空 SONG REC 用例播放")
    s.cmd("SEQ SONG REC")
    s.expect(r"SEQ SREC srec=armed", "⑥ SONG REC arm（下一小节起录）")
    s.cmd("SEQ SONG MODE song")
    s.expect(r"^SEQ ERR blocked\r?$", "⑥ REC IS ON：MODE 切换 → SEQ ERR blocked（判别性反例）")
    s.cmd("SEQ SREC TOGGLE")     # armed 态再按一次：取消，不写配置
    s.expect(r"SEQ SREC srec=off last=none", "⑥ 未到下一小节取消：last=none（无 take）")
    seq_stop(s, "⑥ 空录制收尾")
    cfg1 = song_cfg(s)
    (s.ok if cfg1 == cfg0 else s.fail)(
        f"⑥ 空 SONG REC 不写配置：{cfg1}（期望 {cfg0}）")
    dirty1 = seq_song(s)["dirty"]
    (s.ok if dirty1 == dirty0 else s.fail)(
        f"⑥ 空 SONG REC 不置 dirty：{dirty1}（期望 {dirty0}）")

    seq_play(s, "⑥ 真实 take 播放")
    s.cmd("SEQ SECTION A LOAD")   # 播放中 LOAD 会被拒；这里只为记录拒绝路径
    s.expect(r"^SEQ ERR blocked\r?$", "⑥ 播放中 LOAD → SEQ ERR blocked（判别性反例）")
    s.cmd("SEQ SONG REC")
    s.expect(r"SEQ SREC srec=armed", "⑥ 真实 take：arm")
    (s.ok if seq_wait_srec(s, "recording", 4.0) else s.fail)(
        "⑥ 下一小节进入 recording")
    time.sleep(2.0)               # A 播满一小节（120 BPM = 2s）
    s.cmd("SEQ SECTION B REQUEST")
    s.expect(r"SEQ SECTION B REQUEST OK", "⑥ take 中 REQUEST B（下一小节切段）")
    time.sleep(2.4)               # B 从下一小节起播 ≥1 小节
    live_take = song_section(s)["live"]
    (s.ok if live_take == "B" else s.fail)(
        f"⑥ take 中 live 段={live_take}（期望 B）")
    lvl = eng_track_level(s, SEQ_TRACK)
    (s.ok if lvl == SEQ_LEVEL_B else s.fail)(
        f"⑥ REQUEST B 应用 section B：轨 0 level={lvl}（B 的 {SEQ_LEVEL_B}）")
    h_take = live_hash(s)
    s.ser.note(f"⑥ take STOP 前：live=B、轨 0 level={SEQ_LEVEL_B}、hash={h_take:08X}"
               f"（A 工作 loop h1={h1:08X}）")
    (s.ok if h_take != h1 else s.fail)("⑥ live 段切到 B 后引擎 ≠ A 工作 loop（判别的前提）")
    seq_stop(s, "⑥ take 收尾 STOP")
    srec = seq_srec(s)
    (s.ok if srec["srec"] == "off" and srec["last"] == "2" else s.fail)(
        f"⑥ take 结果：srec={srec['srec']} last={srec['last']}（期望 off/2 项）")
    cfg = song_cfg(s)
    ok = (cfg["count"] == 2 and cfg["entry"].get(0, (None, 0))[0] == SEQ_SEC_A
          and cfg["entry"].get(1, (None, 0))[0] == SEQ_SEC_B
          and cfg["entry"][0][1] >= 1 and cfg["entry"][1][1] >= 1 and cfg["loop"] == 0)
    (s.ok if ok else s.fail)(
        f"⑥ 录到的歌曲顺序：{cfg['entry']}（期望 count=2、A…/B… 各 ≥1 小节、loop=0）")
    (s.ok if seq_song(s)["dirty"] == 1 else s.fail)("⑥ take 结束置 song dirty=1（延迟写待办）")
    # loop 模式没有 song_restore：STOP 后停在 live 段 B（引擎与 STOP 前一致）
    h_after = live_hash(s)
    live_after = song_section(s)["live"]
    (s.ok if live_after == "B" else s.fail)(
        f"⑥ STOP 后 live 段={live_after}（期望 B：live 切换保留）")
    (s.ok if h_after == h_take else s.fail)(
        f"⑥ STOP 后引擎停在 B 的 live 段：LIVEHASH={h_after:08X}（期望 {h_take:08X}）")
    (s.ok if h_after != h1 else s.fail)(
        "⑥ 未回到 A 工作 loop（与 ⑤ SONG 模式的 song_restore 区分）")
    lvl = eng_track_level(s, SEQ_TRACK)
    (s.ok if lvl == SEQ_LEVEL_B else s.fail)(
        f"⑥ STOP 后轨 0 level={lvl}（B 的 {SEQ_LEVEL_B}）")
    store_cmd(s, "STORE SONG SAVE", r"^STORE SONG SAVED len=\d+ side=1\r?$",
              "⑥ STORE SONG SAVE（写 PER3）")
    s.cmd("STORE SONG INFO")
    store_expect(s, r"^STORE SONG INFO kind=per3 len=\d+ side=1 count=2 loop=0\r?$",
                 "⑥ flash 里的 PER3 歌曲 count=2 loop=0")
    s.cmd("STORE SONG LOAD")
    store_expect(s, r"^STORE SONG LOAD count=2 loop=0 dirty=0\r?$",
                 "⑥ STORE SONG LOAD 读回同一首歌")
    cfg2 = song_cfg(s)
    (s.ok if cfg2["entry"] == cfg["entry"] else s.fail)(
        f"⑥ LOAD 后逐项一致：{cfg2['entry']}")
    s.cmd("UI song")
    s.expect(r"UI page=song \(11\)", "⑥ UI song（截 take 态）")
    img = s.capture("song-rec")
    s.probe_region(img, "⑥ SONG 状态行 LAST 文本（两行 UI_TEXT）",
                   (16, 72 + 8, 1260, 72 + 56), C_TEXT, 16, 40)
    s.probe_region(img, "⑥ 编排卡文本（take 后）",
                   (16, 72 + SONG_EDITOR_Y, 1260, 72 + SONG_EDITOR_Y + SONG_ENTRY_H),
                   C_TEXT, 14, 30)

    # ---------- ⑦ STORE TEST / SELFTEST 之后歌曲保持 ----------
    s.ser.note("⑦ STORE TEST 与单例 ENG SELFTEST 之后歌曲与 section 保持")
    seq_stop(s, "⑦ 停走带（STORE TEST 要求）")
    s.cmd("STORE TEST")
    store_expect(s, r"^STORE TEST PASS 6/6\r?$", "⑦ STORE TEST PASS 6/6")
    store_test_diag(s, "⑦")
    cfg3 = song_cfg(s)
    (s.ok if cfg3["entry"] == cfg["entry"] else s.fail)(
        f"⑦ STORE TEST 后歌曲逐项不变：{cfg3['entry']}")
    s.cmd("ENG AUDIO OFF")
    s.expect(r"ENG AUDIO streaming=0", "⑦ ENG AUDIO OFF（自检前置）")
    s.cmd("ENG SELFTEST drums/gm_kit", timeout=30.0)
    s.expect(r"^ENG SELFTEST cases=1 identical=1 mismatch=0", "⑦ 单例 SELFTEST 逐例同源")
    s.expect(r"result=PASS", "⑦ 单例 SELFTEST result=PASS")
    s.cmd("ENG AUDIO ON")
    s.expect(r"ENG AUDIO streaming=1", "⑦ ENG AUDIO ON（恢复流式）")
    cfg4 = song_cfg(s)
    (s.ok if cfg4["entry"] == cfg["entry"] and cfg4["count"] == 2 else s.fail)(
        f"⑦ SELFTEST 后歌曲保持（song_reload 以 flash 为准）：{cfg4['entry']}")
    s.cmd("STORE SONG INFO")
    store_expect(s, r"^STORE SONG INFO kind=per3 .*count=2 loop=0\r?$",
                 "⑦ SELFTEST 后 flash 歌曲仍 per3/2 项")
    dirty7 = seq_song(s)["dirty"]
    (s.ok if dirty7 == 0 else s.fail)(f"⑦ SELFTEST 后 song dirty={dirty7}（期望 0）")
    sec = song_section(s)
    (s.ok if sec["ready"] & 0x03 == 0x03 else s.fail)(
        f"⑦ SELFTEST 后 section A/B 仍在（ready=0x{sec['ready']:02X}）")

    # ---------- ⑧ 硬复位：PER3 歌曲与 section 从 flash 恢复 ----------
    s.ser.note("⑧ esptool 硬复位（不写 flash）→ PER3 歌曲/section/工程槽开机恢复")
    seq_wait_dirty_clear(s, "⑧ 复位前的段落/歌曲落盘")
    s.cmd("STORE SONG SAVE")
    s.expect(r"^STORE SONG SAVED len=\d+ side=1\r?$", "⑧ 复位前 SAVE 歌曲")
    s.reboot()
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⑧ 复位后 STORE AUTO OFF")
    s.cmd("STORE SONG")
    store_expect(s, r"^STORE SONG count=2 loop=0 dirty=0\r?$", "⑧ 复位后歌曲 count=2 loop=0")
    cfg5 = song_cfg(s)
    (s.ok if cfg5["entry"] == cfg["entry"] else s.fail)(
        f"⑧ 复位后歌曲逐项恢复：{cfg5['entry']}")
    s.cmd("STORE SONG INFO")
    store_expect(s, r"^STORE SONG INFO kind=per3 .*count=2 loop=0\r?$",
                 "⑧ 复位后 PER3 对象从 flash 读出")
    song = seq_song(s)
    (s.ok if song["count"] == 2 and song["loop"] == 0 else s.fail)(
        f"⑧ 复位后 SEQ SONG count={song['count']} loop={song['loop']}")
    sec = song_section(s)
    (s.ok if sec["ready"] & 0x03 == 0x03 else s.fail)(
        f"⑧ 复位后 section A/B 就绪：ready=0x{sec['ready']:02X}（开机 fetch RAM 槽）")
    # 开机 fetch 的 RAM 槽必须与 ③ 捕获的字节一致（hash 相等，不是「非空」）
    for slot, ref in ((SEQ_SEC_A, hash_a), (SEQ_SEC_B, hash_b)):
        got = store_hash(s, f"STORE PROJ HASH {slot}",
                         rf"^PROJ {slot} HASH=([0-9A-Fa-f]{{8}})\r?$",
                         f"⑧ 复位后工程槽 {'AB'[slot]} 的 RAM hash")
        (s.ok if got == ref else s.fail)(
            f"⑧ 复位后工程槽 {'AB'[slot]} 的 RAM hash={got:08X} == ③ 捕获的 {ref:08X}")

    # ---------- ⑨ 收口 ----------
    s.ser.note("⑨ 收口：擦 section A–C、LOAD 入口快照、歌曲/REC 配置还原、PLAY、AUTO ON")
    seq_stop(s, "⑨ 收口停走带")
    for slot in (SEQ_SEC_A, SEQ_SEC_B, SEQ_SEC_C):
        proj_erase(s, slot, f"⑨ 擦工程槽 {'ABCD'[slot]}")
    store_cmd(s, "STORE SONG SET 3 0 0:4 1:4 2:4",
              r"^STORE SONG SET count=3 loop=0", "⑨ 工作歌曲 A4 B4 C4（D 保留入口快照）")
    s.cmd("SEQ SONG MODE loop")
    s.expect(r"SEQ SONG mode=loop", "⑨ loop 模式")
    select_track(s, SEQ_TRACK)
    for tid, want, label in ((0, SEQ_LEVEL_A, "level 104"), (SEQ_AMODE_ID, 0, "ARP OFF"),
                             (SEQ_AHOLD_ID, 0, "HOLD OFF"), (SEQ_VOICE_ID, 0, "POLY"),
                             (SEQ_LEN_ID, 16, "LEN 16")):
        seq_set_track_param(s, SEQ_TRACK, tid, want, f"⑨ 轨 0 {label}")
    select_track(s, 1)
    seq_set_track_param(s, 1, 0, SEQ_LEVEL_A, "⑨ 轨 1 level 回 104（⑤ 的工作 loop 字段）")
    select_track(s, SEQ_TRACK)
    s.cmd("PARAM GLOBAL 0 120")
    s.expect(r"PARAM GLOBAL id=0 value=120 applied=120 ", "⑨ BPM 120")
    for k in range(4):
        pattern_clear(s, k, f"⑨ 清轨 {k} 图案")
    proj_snapshot_close(s, "sequence.full", SEQ_DIAG_SLOT, "⑨")
    ent = [song0["entry"].get(i, (0, 4)) for i in range(song0["count"])]
    s.cmd("STORE SONG SET %d %d %s" % (song0["count"], song0["loop"],
                                       " ".join(f"{sc}:{bars}" for sc, bars in ent)))
    s.expect(rf"STORE SONG SET count={song0['count']} loop={song0['loop']} dirty=1",
             "⑨ 歌曲顺序回入口快照")
    s.cmd(f"SEQ SONG MODE {song_mode0}")
    s.expect(rf"SEQ SONG mode={song_mode0}", "⑨ SONG/LOOP 模式回入口快照")
    song1 = song_cfg(s)
    (s.ok if (song1["count"], song1["loop"]) == (song0["count"], song0["loop"]) and
     all(song1["entry"].get(i) == song0["entry"].get(i) for i in range(song0["count"])) else s.fail)(
        f"⑨ 歌曲顺序逐项还原：count={song1['count']} loop={song1['loop']}")
    quant = 0 if rec0["quant"] == "on" else 1
    tempo = 0 if rec0["tempo"] == "free" else 1
    count = 0 if rec0["count"] == "note" else 1
    s.cmd(f"SEQ REC CONFIG {quant} {tempo} {count}")
    s.expect(rf"quant={rec0['quant']} tempo={rec0['tempo']} count={rec0['count']}", "⑨ REC 配置回入口快照")
    del s.snapshots["sequence.song"]
    del s.snapshots["sequence.rec"]
    del s.snapshots["sequence.autosave"]
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑨ 回 SEQ")
    store_cmd(s, "STORE AUTO ON", r"^STORE AUTO on\r?$", "⑨ STORE AUTO ON（恢复默认）")


def _sequence_cleanup_on_error(s: Session) -> None:
    """异常路径的尽力还原；ScenarioRestart 由外层排除。每步独立报告，原异常继续上抛。"""
    s.ser.note("sequence 异常收口：尽力还原工程 / 歌曲 / REC / autosave（失败项另记 FAIL）")
    try:
        ensure_stopped(s)
    except Exception as e:
        s.fail(f"sequence 异常收口：停走带未确认：{e}")
    base = s.snapshots.get("sequence.full")
    if base is not None:
        hash0, was_empty = base
        try:
            cur = proj_slot_state(s, SEQ_DIAG_SLOT)
            if cur != hash0:
                got = "empty" if cur < 0 else f"hash={cur:08X}"
                raise InjectError(f"诊断槽 {SEQ_DIAG_SLOT} 已非入口快照（{got}）")
            store_cmd(s, f"STORE PROJ LOAD {SEQ_DIAG_SLOT}",
                      rf"^PROJ {SEQ_DIAG_SLOT} LOADED hash={hash0:08X}\r?$", "sequence 异常收口 LOAD")
            hash1 = live_hash(s)
            if hash1 != hash0:
                raise InjectError(f"LOAD 后 LIVEHASH {hash1:08X} != 入口 {hash0:08X}；快照保留")
            s.ok(f"sequence 异常收口：LIVEHASH {hash1:08X} == 入口 {hash0:08X}")
            if was_empty:
                proj_erase(s, SEQ_DIAG_SLOT, "sequence 异常收口擦诊断槽")
            del s.snapshots["sequence.full"]
        except Exception as e:
            s.fail(f"sequence 异常收口：工程还原未验证：{e}；可发 STORE PROJ LOAD {SEQ_DIAG_SLOT} 恢复")
    song0 = s.snapshots.get("sequence.song")
    if song0 is not None:
        try:
            cfg0, mode0 = song0
            ent = [cfg0["entry"].get(i, (0, 4)) for i in range(cfg0["count"])]
            s.cmd("STORE SONG SET %d %d %s" % (cfg0["count"], cfg0["loop"],
                                               " ".join(f"{sc}:{bars}" for sc, bars in ent)))
            s.expect(rf"STORE SONG SET count={cfg0['count']} loop={cfg0['loop']} dirty=1",
                     "sequence 异常收口歌曲顺序")
            s.cmd(f"SEQ SONG MODE {mode0}")
            s.expect(rf"SEQ SONG mode={mode0}", "sequence 异常收口 SONG/LOOP 模式")
            cfg1 = song_cfg(s)
            if ((cfg1["count"], cfg1["loop"]) != (cfg0["count"], cfg0["loop"]) or
                    any(cfg1["entry"].get(i) != cfg0["entry"].get(i) for i in range(cfg0["count"]))):
                raise InjectError("歌曲顺序读回不一致")
            del s.snapshots["sequence.song"]
        except Exception as e:
            s.fail(f"sequence 异常收口：歌曲还原未验证：{e}")
    rec0 = s.snapshots.get("sequence.rec")
    if rec0 is not None:
        try:
            quant = 0 if rec0["quant"] == "on" else 1
            tempo = 0 if rec0["tempo"] == "free" else 1
            count = 0 if rec0["count"] == "note" else 1
            s.cmd(f"SEQ REC CONFIG {quant} {tempo} {count}")
            s.expect(rf"quant={rec0['quant']} tempo={rec0['tempo']} count={rec0['count']}",
                     "sequence 异常收口 REC 配置")
            del s.snapshots["sequence.rec"]
        except Exception as e:
            s.fail(f"sequence 异常收口：REC 配置还原未验证：{e}")
    auto0 = s.snapshots.get("sequence.autosave")
    if auto0 is not None:
        try:
            store_cmd(s, f"STORE AUTO {'on' if auto0 else 'off'}",
                      rf"^STORE AUTO {'on' if auto0 else 'off'}\r?$", "sequence 异常收口 autosave")
            del s.snapshots["sequence.autosave"]
        except Exception as e:
            s.fail(f"sequence 异常收口：autosave 开关还原未验证：{e}")


def run_sequence(s: Session) -> None:
    try:
        _run_sequence_body(s)
    except ScenarioRestart:
        raise
    except BaseException:
        _sequence_cleanup_on_error(s)
        raise


# ---- synth 场景（P4-D Task 11）：SYNTH 组三页 + 采样槽 + DSYN/FM6P 持久化 ----
#
# 覆盖 spec §5「设备」段：采样上传/擦除/BEGIN 中断/CRC 负例/走带拒绝、DSYN 编辑 → STORE →
# 硬复位 → SELFTEST 后仍逐字节一致、FM6P 编辑/ALG 清宏/锁定拒绝/银行往返与复位保持、
# 三页截屏与像素抽检、SYNTH 组 Σ/delta、SYNTH 全建 → LIVE 首建 ≥4KB、跨组往返 ≤128B。
#
# 采样上传复用 scripts/sample_upload.py 的编码器与切块器（与上游 web 编辑器逐字节同一
# 实现）：本文件只把每行经 Session.cmd 发给 `SMP` console（同一串口会话，不重开端口）。
# fixture 是 2s 正弦（44,100 样本 @ 22050Hz）——1,000 样本（~45ms）太短，一次「按住键 →
# ENG SNAP voices」的读数会与采样结束赛跑；2s 给 ~0.5s 的观测窗留足余量。
SYNTH_SAMPLE_SLOT = 0          # USR1（`SMP BEGIN 0` / `PARAM 63 8`）
SYNTH_SAMPLE_SAMPLES = 44100   # 2s @ 22050 Hz
SYNTH_BANK_SLOT = 1
SYNTH_DSYN_KIT = 0
SYNTH_DSYN_LANE = 0
SYNTH_FM6_TRACK = 1
SYNTH_FM6_LOCKED_TRACK = 0
SYNTH_MUTE_ID = 40     # P_MUTE（param_kept：autosave 恢复后可能仍置位 ⇒ 发声前提先清零）
SYNTH_KIT_ID = 63      # P_E0（鼓轨 kit 选择；SYN1..SYN4 = 42..45）
# FM6 155B patch 的绝对偏移（Task 3 冻结：op 0..5 各 21B，全局块 FP_PR1=126）
FM6P_OFF_ALG = 126 + 8         # 全局字段 8 = FP_ALG − FP_PR1
FM6P_OFF_R1 = 0                # op0 字段 0
FM6P_OFF_OL = 16               # op0 字段 16


def _smp_module():
    """延迟导入 sample_upload（编码器在 third_party/sloop-fm1/tools/sampleio.py）。"""
    import sample_upload
    return sample_upload


# ---- Samples 页（5E-2 Task 10/11）：页面几何与文件导入 ---------------------------------------------------
# 坐标镜 `page_sample_layout.h`（页面区相对坐标；屏幕绝对 y = 页面区 + UI_TAB_BAR_H=72）。
SAMPLE_TAB_H = 72
SAMPLE_FIXTURES = ("tone.wav", "piano_C4.wav", "pad_G5.wav")
SAMPLE_FIXTURE_DIR = "/in"   # FS/SMP 的路径是卷内相对路径（不是 /storage/in）
SAMPLE_HEADER_Y, SAMPLE_HEADER_H = 4, 32
SAMPLE_SLOT_X, SAMPLE_SLOT_W = 104, 250
SAMPLE_MENU_ROW_H = 28
SAMPLE_OPEN_X, SAMPLE_OPEN_Y, SAMPLE_OPEN_W, SAMPLE_OPEN_H = 32, 120, 108, 32
SAMPLE_FILES_X, SAMPLE_CHOP_X, SAMPLE_MODE_Y, SAMPLE_MODE_W, SAMPLE_MODE_H = 1076, 1172, 120, 84, 32
SAMPLE_ENG_Y, SAMPLE_ENG_H, SAMPLE_ENG_X0, SAMPLE_ENG_W, SAMPLE_ENG_PITCH = 46, 60, 16, 204, 208
SAMPLE_CARD_X, SAMPLE_CARD_W = 16, 1248
SAMPLE_CARD_Y, SAMPLE_CARD_H = 112, 480
SAMPLE_FILE_ROW_Y, SAMPLE_FILE_ROW_H, SAMPLE_FILE_ROW_PITCH = 206, 40, 44
SAMPLE_COL_PLAY_X, SAMPLE_COL_PLAY_W = 36, 30
SAMPLE_COL_NAME_X, SAMPLE_COL_NAME_W = 74, 360
SAMPLE_USAGE_X, SAMPLE_USAGE_Y, SAMPLE_USAGE_W, SAMPLE_USAGE_H = 32, 162, 900, 14
SAMPLE_WAVE_X, SAMPLE_WAVE_Y, SAMPLE_WAVE_W, SAMPLE_WAVE_H = 32, 158, 1216, 160
SAMPLE_HITS_X, SAMPLE_HITS_W = 36, 110
SAMPLE_GRID_X, SAMPLE_GRID_W = 280, 64
SAMPLE_EQUAL_X, SAMPLE_EQUAL_W = 422, 60
SAMPLE_EQN_DN_X, SAMPLE_EQN_UP_X, SAMPLE_EQN_W = 486, 522, 32
SAMPLE_TOOL1_Y, SAMPLE_TOOL_H = 444, 32
SAMPLE_TOOL2_Y = 484
SAMPLE_CLR_X, SAMPLE_CLR_W = 628, 80
SAMPLE_PAD_Y, SAMPLE_PAD_H, SAMPLE_PAD_X0, SAMPLE_PAD_W, SAMPLE_PAD_PITCH = 600, 44, 16, 74, 78


def _sample_xy(x: int, y: int) -> tuple:
    return (x, SAMPLE_TAB_H + y)


def sample_ui_slot_xy() -> tuple:
    return _sample_xy(SAMPLE_SLOT_X + SAMPLE_SLOT_W // 2, SAMPLE_HEADER_Y + SAMPLE_HEADER_H // 2)


def sample_ui_menu_row_xy(row: int) -> tuple:
    return _sample_xy(SAMPLE_SLOT_X + SAMPLE_SLOT_W // 2,
                      SAMPLE_HEADER_Y + SAMPLE_HEADER_H + 2 + row * SAMPLE_MENU_ROW_H +
                      SAMPLE_MENU_ROW_H // 2)


def sample_ui_playon_xy(track: int) -> tuple:
    return _sample_xy(700 + track * 48 + 22, SAMPLE_HEADER_Y + SAMPLE_HEADER_H // 2)


def sample_ui_files_xy() -> tuple:
    return _sample_xy(SAMPLE_FILES_X + SAMPLE_MODE_W // 2, SAMPLE_MODE_Y + SAMPLE_MODE_H // 2)


def sample_ui_chop_xy() -> tuple:
    return _sample_xy(SAMPLE_CHOP_X + SAMPLE_MODE_W // 2, SAMPLE_MODE_Y + SAMPLE_MODE_H // 2)


def sample_ui_hits_xy() -> tuple:
    return _sample_xy(SAMPLE_HITS_X + SAMPLE_HITS_W // 2, SAMPLE_TOOL1_Y + SAMPLE_TOOL_H // 2)


def sample_ui_grid_xy() -> tuple:
    return _sample_xy(SAMPLE_GRID_X + SAMPLE_GRID_W // 2, SAMPLE_TOOL1_Y + SAMPLE_TOOL_H // 2)


def sample_ui_equal_xy() -> tuple:
    return _sample_xy(SAMPLE_EQUAL_X + SAMPLE_EQUAL_W // 2, SAMPLE_TOOL1_Y + SAMPLE_TOOL_H // 2)


def sample_ui_eqn_dn_xy() -> tuple:
    return _sample_xy(SAMPLE_EQN_DN_X + SAMPLE_EQN_W // 2, SAMPLE_TOOL1_Y + SAMPLE_TOOL_H // 2)


def sample_ui_eqn_up_xy() -> tuple:
    return _sample_xy(SAMPLE_EQN_UP_X + SAMPLE_EQN_W // 2, SAMPLE_TOOL1_Y + SAMPLE_TOOL_H // 2)


def sample_ui_clear_marks_xy() -> tuple:
    return _sample_xy(SAMPLE_CLR_X + SAMPLE_CLR_W // 2, SAMPLE_TOOL2_Y + SAMPLE_TOOL_H // 2)


def sample_ui_pad_xy(i: int) -> tuple:
    return _sample_xy(SAMPLE_PAD_X0 + i * SAMPLE_PAD_PITCH + SAMPLE_PAD_W // 2,
                      SAMPLE_PAD_Y + SAMPLE_PAD_H // 2)


def sample_ui_file_row_box(i: int, x0: int = None, x1: int = None) -> tuple:
    y = SAMPLE_TAB_H + SAMPLE_FILE_ROW_Y + i * SAMPLE_FILE_ROW_PITCH
    return ((SAMPLE_CARD_X + 8 if x0 is None else x0), y,
            (SAMPLE_CARD_X + SAMPLE_CARD_W - 8 if x1 is None else x1), y + SAMPLE_FILE_ROW_H)


def sample_ui_status_box() -> tuple:
    return (852, SAMPLE_TAB_H + SAMPLE_HEADER_Y, 1264, SAMPLE_TAB_H + SAMPLE_HEADER_Y + SAMPLE_HEADER_H)


def fs_ls(s, vol: str, path: str) -> list:
    """`FS LS <vol> <path>` → [{name, size, dir}]（固件按名字排序；picker 用同一列表）。"""
    s.cmd(f"FS LS {vol} {path}")
    if re.search(r"^FS LS vol=\w+ dir=\S+ count=0 shown=0\r?$", s.last, re.MULTILINE):
        return []
    m = re.search(r"^FS LS vol=(\w+) dir=(\S+) count=(\d+) shown=(\d+)\r?$", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"FS LS 回显缺头行：{s.last[-200:]!r}")
    rows = [{"name": r[0], "size": int(r[1]), "dir": int(r[2])} for r in
            re.findall(r'^FS LS name="([^"]+)" size=(\d+) dir=(\d+)\r?$', s.last, re.MULTILINE)]
    if len(rows) != int(m.group(4)):
        raise InjectError(f"FS LS 行数 {len(rows)} ≠ shown={m.group(4)}")
    return rows


def ensure_sample_fixtures(s, names=SAMPLE_FIXTURES) -> None:
    """把 `gen_media_fixtures.py` 的 3 份 WAV 送进 `/storage/in`（尺寸相同则跳过上传）。

    覆盖同名的旧文件前先 `FS RM`：设备实测 FATFS 目录项在**原地覆盖为更大文件**后仍报旧
    尺寸（`FS LS`/`stat` 未刷新，`sloop_fs_read_all` 会按旧长度截断），删掉重写才可靠。"""
    import gen_media_fixtures as media
    wanted = {name: media.device_wav(name) for name in names}
    for name, data in wanted.items():
        path = f"{SAMPLE_FIXTURE_DIR}/{name}"
        hit = next((e for e in fs_ls(s, "storage", "/in") if e["name"] == name), None)
        if hit is not None and hit["size"] == len(data):
            s.ser.note(f"fixture {name} 已在设备上（{len(data)}B）")
            continue
        if hit is not None:
            s.ser.note(f"fixture {name} 尺寸 {hit['size']} ≠ {len(data)}：先删再写")
            s.cmd(f"FS RM storage {path}")
            s.expect(rf"^FS RM storage {re.escape(path)} removed\r?$", f"FS RM {name}")
            deadline = time.monotonic() + 5.0
            while True:
                left = [e for e in fs_ls(s, "storage", "/in") if e["name"] == name]
                if not left or time.monotonic() >= deadline:
                    break
                time.sleep(0.2)
            if left:
                raise InjectError(f"FS RM 后 {name} 仍在列表：{left}")
        s.ser.note(f"上传 fixture {name}（{len(data)}B）")
        s.put_file("storage", path, data)
        deadline = time.monotonic() + 5.0
        while True:
            now = next((e for e in fs_ls(s, "storage", "/in") if e["name"] == name), None)
            if now is not None and now["size"] == len(data):
                break
            if time.monotonic() >= deadline:
                break
            time.sleep(0.2)
        (s.ok if now is not None and now["size"] == len(data) else s.fail)(
            f"fixture {name} 落盘尺寸 {None if now is None else now['size']}（期望 {len(data)}）")


def sample_fixture_indices(s, names=SAMPLE_FIXTURES) -> dict:
    """`.wav` 列表里的下标（storage/in 后接 sd/WAV；与 `page_sample.c` 的 picker_build 同序）。"""
    entries = [e["name"] for e in fs_ls(s, "storage", "/in")
               if not e["dir"] and e["name"].lower().endswith(".wav")]
    entries += [e["name"] for e in fs_ls(s, "sd", "/WAV")
                if not e["dir"] and e["name"].lower().endswith(".wav")]
    out = {}
    for name in names:
        if name not in entries:
            raise InjectError(f"文件列表没有 {name}（{entries}）")
        out[name] = entries.index(name)
    return out


def smp_src_list(s) -> list:
    """`SMP SRC LIST` → [{name, root, lo, hi, loop, frames}]（空列表 = []）。"""
    s.cmd("SMP SRC LIST")
    if re.search(r"^SMP SRC EMPTY\r?$", s.last, re.MULTILINE):
        return []
    rows = [{"name": r[0], "root": int(r[1]), "lo": int(r[2]), "hi": int(r[3]),
             "loop": int(r[4]), "frames": int(r[5])} for r in
            re.findall(r'^SMP SRC \d+ name="([^"]*)" root=(\d+) lo=(\d+) hi=(\d+) loop=(\d+) '
                       r'frames=(\d+)\r?$', s.last, re.MULTILINE)]
    if not rows:
        raise InjectError(f"SMP SRC LIST 既非 EMPTY 也无行：{s.last[-200:]!r}")
    return rows


def load_sample_sources(s, names=SAMPLE_FIXTURES) -> list:
    """清列表 → Files 模式 → OPEN → PICK 3 个 fixture（同一页面动作路径），返回源列表。"""
    ensure_sample_fixtures(s, names)
    idx = sample_fixture_indices(s, names)
    s.cmd("UI SAMPLE CLEAR")
    s.expect(r"^UI SAMPLE clear ok\r?$", "SAMPLE 清源列表")
    s.cmd("UI SAMPLE MODE files")
    s.expect(r"^UI SAMPLE mode=files\r?$", "SAMPLE Files 模式")
    s.cmd("UI SAMPLE OPEN")
    m = re.search(r"^UI SAMPLE open files=(\d+)\r?$", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"UI SAMPLE OPEN 回显异常：{s.last[-200:]!r}")
    for name in names:
        if idx[name] >= int(m.group(1)):
            raise InjectError(f"{name} 的下标 {idx[name]} 超出 OPEN files={m.group(1)}")
        s.cmd(f"UI SAMPLE PICK {idx[name]}")
        s.expect(rf"^UI SAMPLE pick={idx[name]} ok\r?$", f"SAMPLE PICK {name}")
    rows = smp_src_list(s)
    got = [r["name"] for r in rows]
    if got != list(names):
        raise InjectError(f"源列表顺序/内容 {got} ≠ {list(names)}")
    # 行焦点也是页内静态量（跨运行保留）：点第 0 行的播放格 ⇒ 焦点回到第 0 行（矩阵的文件行锚点依赖它）
    s.cmd("TAP %d %d" % (SAMPLE_COL_PLAY_X + SAMPLE_COL_PLAY_W // 2,
                         SAMPLE_TAB_H + SAMPLE_FILE_ROW_Y + SAMPLE_FILE_ROW_H // 2))
    s.expect(r"-> SAMPLE action=play row=0", "SAMPLE 文件行焦点 = 第 0 行")
    return rows


def sample_normalize_chop(s, label: str = "") -> None:
    """把 Grid 分度归一到 1 bar（div=0）、Equal 份数归一到 8（都是页内静态量，跨运行保留）。

    走页面的 TAP 同一动作函数（Grid 循环、Equal ±）；调用前须在 Chop 模式且有源。"""
    div = None
    for _ in range(6):
        s.cmd("TAP %d %d" % sample_ui_grid_xy())
        m = re.search(r"-> SAMPLE chop op=grid div=(\d+)", s.last)
        if m is None:
            raise InjectError(f"{label} Grid TAP 回显缺 div=：{s.last[-160:]!r}")
        div = int(m.group(1))
        if div == 0:
            break
    (s.ok if div == 0 else s.fail)(f"{label} Grid 归一：div={div}（期望 0 = 1 bar）")
    s.cmd("TAP %d %d" % sample_ui_equal_xy())
    m = re.search(r"-> SAMPLE chop op=equal value=(\d+)", s.last)
    if m is None:
        raise InjectError(f"{label} Equal TAP 回显缺 value=：{s.last[-160:]!r}")
    eqn = int(m.group(1))
    for _ in range(20):
        if eqn == 8:
            break
        s.cmd("TAP %d %d" % (sample_ui_eqn_up_xy() if eqn < 8 else sample_ui_eqn_dn_xy()))
        m = re.search(r"-> SAMPLE chop op=equal value=(\d+)", s.last)
        if m is None:
            raise InjectError(f"{label} Equal ± TAP 回显缺 value=：{s.last[-160:]!r}")
        eqn = int(m.group(1))
    (s.ok if eqn == 8 else s.fail)(f"{label} Equal 归一：value={eqn}（期望 8）")


def wait_sample_job(s, kind: str, timeout: float = 30.0, label: str = "") -> dict:
    """轮询 `SMP JOB` 到 ok/err；返回 job 字段。err 是失败（带 msg）。"""
    deadline = time.monotonic() + timeout
    job = {}
    while True:
        s.cmd("SMP JOB")
        m = re.search(r'^SMP JOB state=(\w+) slot=(\d+) kind=(\w+) pct=(\d+) msg="([^"]*)"\r?$',
                      s.last, re.MULTILINE)
        if m is None:
            raise InjectError(f"SMP JOB 回显异常：{s.last[-200:]!r}")
        job = {"state": m.group(1), "slot": int(m.group(2)), "kind": m.group(3),
               "pct": int(m.group(4)), "msg": m.group(5)}
        if job["state"] in ("ok", "err") or time.monotonic() >= deadline:
            break
        time.sleep(0.05)
    (s.ok if job["state"] == "ok" and job["kind"] == kind and job["msg"] == "ok" else s.fail)(
        f"{label or 'SMP JOB'}：{job}（期望 state=ok kind={kind} msg=ok）")
    return job


def smp_info_all(s, fm1: bool = False) -> dict:
    """`SMP INFO [FM1]` → {槽号: None（EMPTY）| {name, zones, kb}}。"""
    s.cmd("SMP INFO FM1" if fm1 else "SMP INFO")
    prefix = r"SMP FM1" if fm1 else r"SMP"
    out = {}
    for k in range(4):
        m = re.search(rf"^{prefix} {k} (EMPTY|USED name=(\S+) zones=(\d+) kb=(\d+))\r?$",
                      s.last, re.MULTILINE)
        if m is None:
            raise InjectError(f"SMP INFO{' FM1' if fm1 else ''} 缺少槽 {k}：{s.last[-240:]!r}")
        out[k] = None if m.group(1) == "EMPTY" else {
            "name": m.group(2), "zones": int(m.group(3)), "kb": int(m.group(4))}
    return out


def smp_send_slot(s, slot: int, hdr: bytes, data: bytes, end_pattern: str,
                  label: str) -> None:
    """BEGIN → DATA（120B/块，整行 ≤240B）→ 4×HDR(120B) → END；END 的回显按
    end_pattern 断言（正常 `SMP END slot=… OK`、CRC 负例 `SMP ERR crc`）。"""
    smp = _smp_module()
    s.cmd(f"SMP BEGIN {slot}", timeout=20.0)
    s.expect(rf"^SMP BEGIN slot={slot} OK\r?$", f"{label}：SMP BEGIN {slot}")
    blocks = 0
    for off, chunk in smp.chunk_lines(slot, data):
        s.cmd(f"SMP DATA {slot} {off} {chunk.hex().upper()}")
        s.expect(rf"^SMP DATA slot={slot} off={off} n={len(chunk)} OK\r?$",
                 f"{label}：SMP DATA off={off}")
        blocks += 1
    for i in range(0, smp.SMP_HDR_LEN, 120):
        s.cmd(f"SMP HDR {hdr[i:i + 120].hex().upper()}")
        s.expect(r"^SMP HDR n=120 total=\d+ OK\r?$", f"{label}：SMP HDR {i // 120}")
    s.cmd(f"SMP END {slot}", timeout=30.0)
    s.expect(end_pattern, f"{label}：SMP END {slot} → {end_pattern}")
    s.ser.note(f"{label}：{len(data)}B ADPCM / {blocks} 块 DATA / 480B header（USR{slot + 1}）")


def smp_upload_sine(s, slot: int = SYNTH_SAMPLE_SLOT, name: str = "SINE") -> bytes:
    """上传 2s 正弦到 USR{slot+1}，返回 ADPCM 数据（CRC 负例据此改坏一个字节）。"""
    smp = _smp_module()
    hdr, data = smp.build_sine_slot(name, n=SYNTH_SAMPLE_SAMPLES)
    smp.check_slot(hdr, data)  # 本地预检：失败不必开始擦写
    smp_send_slot(s, slot, hdr, data, rf"^SMP END slot={slot} OK\r?$", f"上传 {name}")
    return data


def smp_info_slot(s, slot: int):
    """`SMP INFO` 里槽 slot 的事实：None = EMPTY；dict(name, zones, kb) = USED。"""
    s.cmd("SMP INFO")
    m = re.search(rf"^SMP {slot} (EMPTY|USED name=(\S+) zones=(\d+) kb=(\d+))\r?$",
                  s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"SMP INFO 缺少槽 {slot} 的行：{s.last!r}")
    if m.group(1) == "EMPTY":
        return None
    return {"name": m.group(2), "zones": int(m.group(3)), "kb": int(m.group(4))}


def eng_voices(s, track: int) -> int:
    """`ENG SNAP` 的 trk track 行 voices（引擎真值）。"""
    s.cmd_fast("ENG SNAP")
    m = re.search(rf"^ENG SNAP trk k={track} .* voices=(\d+)\r?$", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"ENG SNAP trk k={track} 缺 voices=（{s.last!r}）")
    return int(m.group(1))


def eng_voices_max(s, track: int, seconds: float) -> int:
    """在 seconds 窗口内**最大**的 voices（空格静音的判据：整窗恒 0）。"""
    end = time.monotonic() + seconds
    best = 0
    while time.monotonic() < end:
        best = max(best, eng_voices(s, track))
        time.sleep(0.02)
    return best


def synth_key(s, code: int, down: bool) -> None:
    s.cmd(f"KEY 0x{code:02X} {'down' if down else 'up'}")
    s.expect(rf"KEY 0x{code:02X} {'down' if down else 'up'}",
             f"KEY 0x{code:02X} {'down' if down else 'up'}")


def dsyn_get(s, kit: int, lane: int) -> dict:
    """`DSYN GET <kit> <lane>` → name/crush/src/dirty/sound(44 hex)。"""
    s.cmd(f"DSYN GET {kit} {lane}")
    m = re.search(r"DSYN GET k=(\d+) l=(\d+) name=(\S+) crush=(\d+) src=(\d+) dirty=(\d+) "
                  r"sound=([0-9A-Fa-f]{44})", s.last)
    if m is None:
        raise InjectError(f"DSYN GET 回显缺字段：{s.last.strip()!r}")
    return {"kit": int(m.group(1)), "lane": int(m.group(2)), "name": m.group(3),
            "crush": int(m.group(4)), "src": int(m.group(5)), "dirty": int(m.group(6)),
            "sound": m.group(7).upper()}


def dsyn_fields(s) -> dict:
    """`DSYN INFO` 的 f=（24 个虚拟字段值，顺序即协议）+ kit/lane/crush/src/dirty。"""
    s.cmd("DSYN INFO")
    m = re.search(r"^DSYN INFO kit=(\d+) lane=(\d+) name=(\S+) crush=(\d+) src=(\d+) "
                  r"dirty=(\d+) f=([-\d,]+)\r?$", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"DSYN INFO 回显缺字段：{s.last.strip()!r}")
    values = [int(v) for v in m.group(7).split(",")]
    if len(values) != 24:
        raise InjectError(f"DSYN INFO f= 不是 24 项（{len(values)}）")
    return {"kit": int(m.group(1)), "lane": int(m.group(2)), "name": m.group(3),
            "crush": int(m.group(4)), "src": int(m.group(5)), "dirty": int(m.group(6)),
            "f": values}


def dsyn_set(s, kit: int, lane: int, field: int, value: int, label: str) -> None:
    s.cmd(f"DSYN SET {kit} {lane} {field} {value}")
    s.expect(rf"DSYN SET k={kit} l={lane} f={field} value={value} status=\"ok\"", label)


def dsyn_set_crush(s, kit: int, value: int, label: str) -> None:
    s.cmd(f"DSYN CRUSH {kit} {value}")
    s.expect(rf"DSYN CRUSH k={kit} crush={value} status=\"ok\"", label)


def dsyn_knob_value(s, flat: int) -> int:
    """LOCAL：焦点/抽样旋钮的当前值（24 虚拟字段 + CRUSH/S&H 的 nibble）。"""
    f = dsyn_fields(s)
    _, _, field, _, _, kind = DSYN_KNOBS[flat]
    if kind == "crush":
        return f["crush"] & 0x0F
    if kind == "sh":
        return (f["crush"] >> 4) & 0x0F
    if kind == "flt":
        return f["f"][field] & 3
    if kind == "all":
        return (f["f"][field] >> 2) & 1
    return f["f"][field]


def dsyn_knob_set(s, flat: int, value: int, label: str) -> None:
    """把抽样旋钮写到 value：只动它自己的字段/位（FLT 保留 ALL 位、CRUSH/S&H 保留另一半）。"""
    _, _, field, _, _, kind = DSYN_KNOBS[flat]
    if kind == "crush":
        crush = dsyn_fields(s)["crush"]
        dsyn_set_crush(s, 0, (crush & 0xF0) | (value & 0x0F), label)
    elif kind == "sh":
        crush = dsyn_fields(s)["crush"]
        dsyn_set_crush(s, 0, (crush & 0x0F) | ((value & 0x0F) << 4), label)
    elif kind == "flt":
        cur = dsyn_fields(s)["f"][field]
        dsyn_set(s, 0, 0, field, (cur & 4) | (value & 3), label)
    elif kind == "all":
        cur = dsyn_fields(s)["f"][field]
        dsyn_set(s, 0, 0, field, (cur & 3) | ((value & 1) << 2), label)
    else:
        dsyn_set(s, 0, 0, field, value, label)
    # 页内镜像（s_kit/s_values）由 30ms 拍刷新：直接 DSYN SET 之后要走页面拖动/键盘的用例先等一拍，
    # 否则 `UI DSYN KNOB press` 的锚点与回显读到旧值。
    time.sleep(UI_TICK_S)


SYNC_DSYN_RE = re.compile(r"^SYNC DSYN kit=(\d+) valid=(\d) busy=(\d) rc=(\d+)", re.MULTILINE)


def sync_dsyn(s, kit: int) -> dict:
    """`SYNC DSYN <kit>`（只读设备副本）：kit/valid/busy/rc/name/crush/src + 16×22B lane hex。"""
    s.cmd(f"SYNC DSYN {kit}")
    m = SYNC_DSYN_RE.search(s.last)
    if m is None:
        raise InjectError(f"SYNC DSYN 回显缺字段：{s.last.strip()[-200:]!r}")
    out = {"kit": int(m.group(1)), "valid": int(m.group(2)), "busy": int(m.group(3)),
           "rc": int(m.group(4)), "name": "", "crush": 0, "src": 0, "lanes": []}
    if out["valid"]:
        h = re.search(r"^SYNC DSYN kit=\d+ valid=1 busy=\d+ rc=\d+ name=(\S+) crush=(\d+) src=(\d+)",
                      s.last, re.MULTILINE)
        if h is None:
            raise InjectError(f"SYNC DSYN 有效副本缺 name/crush/src：{s.last.strip()[-200:]!r}")
        out.update(name=h.group(1), crush=int(h.group(2)), src=int(h.group(3)),
                   lanes=["".join(v.split()).upper() for v in
                          re.findall(r"^SYNC DSYN lane=\d+ ((?:[0-9A-Fa-f]{2} ){21}[0-9A-Fa-f]{2})\r?$",
                                     s.last, re.MULTILINE)])
        if len(out["lanes"]) != 16:
            raise InjectError(f"SYNC DSYN lane 行不是 16（{len(out['lanes'])}）")
    return out


def sync_dsyn_wait(s, kit: int, label: str, timeout: float = 10.0) -> dict:
    """有效副本未读（valid=0，面板刚登记 GET）时轮询；超时抛 InjectError（不静默通过）。"""
    deadline = time.monotonic() + timeout
    while True:
        d = sync_dsyn(s, kit)
        if d["valid"]:
            return d
        if time.monotonic() >= deadline:
            raise InjectError(f"{label}: SYNC DSYN {kit} 在 {timeout:g}s 内没有有效副本（busy/rc 见日志）")
        time.sleep(0.1)


def fm6p_get(s, track: int) -> dict:
    s.cmd(f"FM6P GET {track}")
    m = re.search(r"FM6P GET track=(\d+) slot=(\d+) engine_ok=(\d+) ([0-9A-Fa-f]{310})", s.last)
    if m is None:
        raise InjectError(f"FM6P GET 回显缺字段：{s.last.strip()!r}")
    return {"track": int(m.group(1)), "slot": int(m.group(2)),
            "engine_ok": int(m.group(3)), "patch": m.group(4).upper()}


def fm6p_info(s, track: int) -> dict:
    s.cmd(f"FM6P INFO {track}")
    m = re.search(r'FM6P INFO track=(\d+) slot=(\d+) engine_ok=(\d+) name="([^"]*)" '
                  r'alg=(-?\d+) macro=(\d+)', s.last)
    if m is None:
        raise InjectError(f"FM6P INFO 回显缺字段：{s.last.strip()!r}")
    return {"track": int(m.group(1)), "slot": int(m.group(2)), "engine_ok": int(m.group(3)),
            "name": m.group(4), "alg": int(m.group(5)), "macro": int(m.group(6))}


def fm6p_byte(patch_hex: str, offset: int) -> int:
    return int(patch_hex[offset * 2:offset * 2 + 2], 16)


def run_synth(s: Session) -> None:
    """synth 场景（P4-D Task 11）：SYNTH 组三页 + 采样槽 + DSYN/FM6P 持久化 + 池水位。

    ⓪ 归一（SYNC MODE local / AUTO OFF / 停走带 / 轨 0 / USR1 空 / DSYN 工厂 808 / 银行 0..2 空 / 窗口）；
       FM-1 写前捕获（四轨 + 四槽 `SMP INFO FM1`）
    ① 采样（5E-2 Task 11）：`FS PUT` 3 份 fixture（tone/piano_C4/pad_G5）→ `UI SAMPLE OPEN/PICK`
       → Files SEND ⇒ zones=3、键域按根音中点 → Play on 1 + 按住键 voices≥1 → Chop 的
       add/hits/grid/equal 各 SEND 一次（zones == 该路标记数）→ 页面 Erase U1 ⇒ `SMP INFO EMPTY`
       → 走带中 SEND / `SMP IMPORT` 拒绝；COMPANION 对同一批文件 `SEND` 到 FM-1 空槽 ⇒
       `SMP INFO FM1` 的 name/zones、本地槽事实与 LIVEHASH 不变、`SYNC STATS` 零增量 ⇒ 擦除还原
    ①b 键盘八度移转（DI-53）：del −1 / backspace +1 / 同按 = 0 / 钳位 ±3（音高 12、108 不回绕）/
       按住中换八度松开不留挂音（oct −3 的 z = 12：释放沿之前 voices≥1、释放后 0）/ PANIC 清按住态不动八度（del 按着时
       PANIC 后 backspace ⇒ 2（oct 1 起），不是同按的 0）/ FX 层透明
       （`KEY` 回显 `oct=` + `STATE SNAP last_note`）；Sequencer 卷帘键列的音域括号在 oct −2 / +2 各截屏一次
       （像素：括号占的行 = 该八度的 25 个键盘可达音高；状态行右贴文本多出 ` | OCT n`，鼓轨同样显示）
    ② DSYN LOCAL：`UI DSYN KIT 0..3` / `LANE 0..15` / `PAGE 0..3`；四卡各 ≥3 个抽样旋钮
       （TAP 焦点 → 键盘 ±1 → `UI DSYN KNOB` 环带拖动）；CRUSH/S&H；Reset（当前 lane 回工厂）；
       Copy（工厂 1 → 当前、再工厂 0 复原）；Use on drum track（鼓轨 P_E0 还原）；Store 横幅
       `Not stored yet`(accent) → `STORE` → `Stored`(绿)；硬复位与单例 SELFTEST 后 16 lane 逐字节
       与 `DSYN INFO` 逐字段一致（DSU 从 PER3 恢复 / reload）。
       COMPANION：`SYNC DSYN 0` 读设备 kit → 改 2 个 lane（页面拖动 + 键盘，80ms 防抖）→ 读回 →
       播放中 Store ⇒ 设备 rc 3 + 状态行 `STOP BEFORE STORE` + 横幅仍 `Not stored yet` → Reset 回
       `RESET: LOCAL ONLY` 且不写设备 → Use 的设备侧（sel=鼓轨、P_E0=SYN1=42）与 Copy 的
       设备侧（仅当设备 kit == 本地工厂 808 时做工厂 1→0 往返，否则跳过不覆盖用户 kit）；
       收尾还原 2 个 lane、P_E0、设备选轨并对四轨写前捕获 `fm1_diff`。
    ③ FM6P：FM6 轨 GET 155B → SET ALG/OP1 R1/OL → 回读字节 → ALG 清宏 → 非 FM6 轨
       SET `locked` 且 patch 不变 → `STORE BANK PUT` + GET==LIVE → 硬复位后银行槽仍在
    ④ UI：三页截屏 + 像素抽检（组签/子签/SAMPLE 文件行与用量条/DSYN 字段页/FM6P 锁定 `--`）、
       `UI MEM` SYNTH Σ 27,136 与逐页 delta ≤ est、TAP 回显与屏幕状态行同源
    ⑤ 池：SYNTH 三页全建 → LIVE 首建（SEQ 组的 LIVE 子签）`pool_free ≥4,096`；SYNTH/PLAY/SONG/FILE 往返 ≤128B
    ⑥ 收口：擦 USR1、DSYN 工厂 808 + STORE、银行槽擦除、轨 1/0 → ANALOG、AUTO ON；
       随后恢复入口轨 0/1 的引擎/预置与参数向量、入口选轨与入口模式，`LIVEHASH` 入口==出口。

    **破坏性**（占用 USR1、SYN kit 0、银行槽 1、可能改写 autosave 工程），自带归一、可重复。
    注：DSYN 的 AUDITION 只断言命令/状态行——鼓引擎的 voices 不在 `ENG SNAP` 里
    （trk[3].voices 恒 0，鼓声走 drums.v[]），可听性仍是人耳门禁。
    """
    # ---------- ⓪ 归一 ----------
    s.ser.note("⓪ 归一：SYNC MODE local / AUTO OFF / 停走带 / 轨 0 / USR1 空 / DSYN 工厂 808 / 银行 0..2 空；"
               "FM-1 写前捕获（四轨 + 四槽）")
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    entry_mode = sync_mode(s)["mode"]
    h_entry = live_hash(s)
    if entry_mode != "local":
        s.cmd("SYNC MODE local")
        s.expect(r"^SYNC MODE mode=local", "⓪ SYNC MODE local（入口是 COMPANION 也先归一）")
    eng0, vec0 = [], []
    for track in range(2):
        select_track(s, track)
        eng0.append(sound_eng(s, track))
        vec0.append(sound_read_vector(s))
    s.cmd("STORE AUTO OFF")
    s.expect(r"^STORE AUTO off", "⓪ STORE AUTO OFF")
    ensure_window(s, 0, 16)
    ensure_stopped(s)
    select_track(s, 0)
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "⓪ 轨 0 → ANALOG 预置 0")
    # P_MUTE 是 param_kept：上一轮场景/autosave 可能把轨 0 留在静音（原 DI-23），
    # 静音时 note-on 不分配 voice ⇒ ① 的 voices 断言会假红。记原值、清零、收口还原。
    s.cmd(f"PARAM {SYNTH_MUTE_ID}")
    mute0 = param_value(s)
    s.cmd(f"PARAM {SYNTH_MUTE_ID} 0")
    s.expect(rf"PARAM track=0 id={SYNTH_MUTE_ID} value=0 applied=0",
             "⓪ 归一 P_MUTE=0（① 的发声前提）")
    s.cmd(f"SMP ERASE {SYNTH_SAMPLE_SLOT}")
    s.expect(rf"^SMP ERASE slot={SYNTH_SAMPLE_SLOT} OK\r?$", "⓪ 擦 USR1")
    s.cmd("SMP INFO")
    s.expect(rf"^SMP {SYNTH_SAMPLE_SLOT} EMPTY\r?$", "⓪ SMP INFO：USR1 空")
    s.cmd(f"DSYN KIT {SYNTH_DSYN_KIT} 0")   # 工厂 kit 0 = 808（src 0）
    s.expect(rf"DSYN KIT k={SYNTH_DSYN_KIT} src=0 status=\"ok\"",
             "⓪ DSYN kit 0 = 工厂 808")
    for slot in range(3):
        s.cmd(f"STORE BANK ERASE {slot}")
        s.expect(rf"^BANK {slot} ERASED\r?$", f"⓪ 擦银行槽 {slot}")

    # FM-1 写前捕获（spec §9 无人值守纪律）：四轨 TRACKDUMP/TRACKMIX/GET/LIVE 落盘 + 四槽
    # `SMP INFO FM1` 基线。只读，不发任何写帧。COMPANION 段需要 FM-1 已接（本场景现在覆盖两模式）。
    s.cmd("FM1 STATUS")
    fm1_ready = bool(re.search(r"^FM1 STATUS link=ready .*info=yes", s.last, re.MULTILINE))
    fm1_cap = None
    fm1_slots0 = {}
    if fm1_ready:
        fm1_cap = fm1_capture(s, s.out_dir / f"fm1-orig-{s.stamp}.txt", steps=False)
        fm1_slots0 = smp_info_all(s, fm1=True)
        s.ok(f"⓪ FM-1 写前捕获：{fm1_cap['path'].name}；槽 "
             + " / ".join(f"{k}={'EMPTY' if v is None else v['name']}" for k, v in fm1_slots0.items()))
    else:
        s.fail("⓪ FM-1 未接（link=ready info=yes）：① 的 COMPANION 段无法执行——先接 FM-1 再跑")
    s.cmd("UI sample")
    s.expect(r"UI page=sample \(8\)", "⓪ UI sample")

    # ---------- ① 采样导入：文件列表 → 槽 → 出声 → Chop → 擦除 → 走带拒绝 ----------
    s.ser.note("① LOCAL 采样：FS PUT 3 WAV → OPEN/PICK → SEND(files) → zones/键域 → 出声 → Chop add/hits/grid/equal"
               " → 擦除 → 走带拒绝；COMPANION：同一批 SEND 到 FM-1 空槽 → SMP INFO FM1 → 本地槽/LIVEHASH 不变 → 还原")
    # 入口归一：停走带、清源列表、空槽（USR1；本场景是破坏性的，AGENTS §5.1 已注明）
    ensure_stopped(s)
    s.cmd("UI sample")
    s.expect(r"UI page=sample \(8\)", "① UI sample")
    s.cmd("UI SAMPLE CLEAR")
    s.expect(r"^UI SAMPLE clear ok\r?$", "① 清源列表")
    s.cmd(f"UI SAMPLE SLOT {SYNTH_SAMPLE_SLOT}")
    s.expect(rf"^UI SAMPLE slot={SYNTH_SAMPLE_SLOT}\r?$", "① 选 USR1")
    s.cmd(f"SMP ERASE {SYNTH_SAMPLE_SLOT}")
    s.expect(rf"^SMP ERASE slot={SYNTH_SAMPLE_SLOT} OK\r?$", "① 擦 USR1（空槽）")
    s.cmd("SMP INFO")
    s.expect(rf"^SMP {SYNTH_SAMPLE_SLOT} EMPTY\r?$", "① SMP INFO：USR1 空")

    srcs = load_sample_sources(s)
    s.ser.note("① 源列表：" + " / ".join(
        f"{r['name']} root={r['root']} {r['lo']}-{r['hi']} frames={r['frames']}" for r in srcs))
    # 键域 = 按根音排序取中点（与 page_sample.c 的 files_resplit / sample_src_build 同口径）
    roots = sorted(r["root"] for r in srcs)
    want_range = {}
    for j, root in enumerate(roots):
        lo = 0 if j == 0 else (roots[j - 1] + root) // 2 + 1
        hi = 127 if j + 1 == len(roots) else (root + roots[j + 1]) // 2
        if lo > root:
            lo = root
        if hi < root:
            hi = root
        want_range.setdefault(root, []).append((lo, hi))
    for r in srcs:
        want = want_range[r["root"]].pop(0)
        (s.ok if (r["lo"], r["hi"]) == want else s.fail)(
            f"① 键域中点：{r['name']} root={r['root']} lo-hi={r['lo']}-{r['hi']}（期望 {want[0]}-{want[1]}）")

    # Files → SEND：3 源 = 3 zone，名字取第一个源（TONE）
    s.cmd("UI SAMPLE MODE files")
    s.expect(r"^UI SAMPLE mode=files\r?$", "① SAMPLE Files 模式")
    s.cmd("UI SAMPLE SEND")
    s.expect(r"^UI SAMPLE send ok\r?$", "① Files SEND")
    wait_sample_job(s, "files", 30.0, "① Files 导入")
    info = smp_info_slot(s, SYNTH_SAMPLE_SLOT)
    (s.ok if info is not None and info["name"] == "TONEWAV" and info["zones"] == len(srcs) else s.fail)(
        f"① SMP INFO：USR1 {info}（期望 name=TONEWAV zones={len(srcs)}）")

    # 选 USR1 + SAMPLE 引擎 + 按住键出声（Play on 1 = 页面动作：引擎/SET/选中轨一次落地）
    s.cmd("TAP %d %d" % sample_ui_playon_xy(0))
    s.expect(r"-> SAMPLE action=playon track=1 value=0 status=\"PLAY ON 1\"", "① TAP Play on 1")
    s.cmd("PARAM 63")
    param_expect_value(s, "PARAM 63", 8 + SYNTH_SAMPLE_SLOT, "① PARAM 63 = USR1（SET 宏）")
    synth_key(s, 0x42, True)
    vmax = eng_voices_max(s, 0, 0.6)
    (s.ok if vmax >= 1 else s.fail)(
        f"① 按住 C：轨 0 voices 峰值 {vmax}（期望 ≥1 = 采样出声）")
    synth_key(s, 0x42, False)
    (s.ok if eng_voices_poll(s, 0, 0, 1.0) == 0 else s.fail)("① 松键后轨 0 voices 回 0")

    # Chop 三路（+ 手加一个标记）：每路 SEND 后 zones == 该路的标记数
    s.cmd("UI SAMPLE MODE chop")
    s.expect(r"^UI SAMPLE mode=chop\r?$", "① SAMPLE Chop 模式")
    # Grid 分度 / Equal 份数是**页内静态量**、跨场景运行保留：先经页面控件归一（Grid 循环到 1 bar，
    # Equal 调到 8）。归一动作本身也走 TAP 的同一动作函数。
    sample_normalize_chop(s, "①")
    s.cmd("TAP %d %d" % sample_ui_clear_marks_xy())
    s.expect(r"-> SAMPLE chop op=clear marks=0", "① 清空标记（MARK add 的前置）")

    s.cmd("UI SAMPLE MARK add -1")
    s.expect(r"^UI SAMPLE mark add ok\r?$", "① MARK add（源中点）")
    s.cmd("UI SAMPLE SEND")
    s.expect(r"^UI SAMPLE send ok\r?$", "① Chop SEND（add）")
    wait_sample_job(s, "chop", 30.0, "① Chop add 导入")
    info = smp_info_slot(s, SYNTH_SAMPLE_SLOT)
    (s.ok if info is not None and info["zones"] == 1 else s.fail)(
        f"① Chop add：SMP INFO {info}（期望 zones=1 = 1 个标记）")

    s.cmd("UI SAMPLE MARK hits")
    s.expect(r"^UI SAMPLE mark hits ok\r?$", "① MARK hits")
    # 标记数只在 TAP 回显（UI SAMPLE STATE 不含 marks）：再点一次 HITS 读 marks=；随后按它核 zone 数
    s.cmd("TAP %d %d" % sample_ui_hits_xy())
    m = re.search(r"-> SAMPLE chop op=hits marks=(\d+)", s.last)
    if m is None:
        raise InjectError(f"HITS TAP 回显缺 marks=：{s.last[-160:]!r}")
    hits_n = int(m.group(1))
    (s.ok if hits_n > 0 else s.fail)(f"① hits：{hits_n} 个标记（tone.wav 的三个拨弦；期望 >0）")
    s.cmd("UI SAMPLE SEND")
    s.expect(r"^UI SAMPLE send ok\r?$", "① Chop SEND（hits）")
    wait_sample_job(s, "chop", 30.0, "① Chop hits 导入")
    info = smp_info_slot(s, SYNTH_SAMPLE_SLOT)
    (s.ok if info is not None and info["zones"] == hits_n else s.fail)(
        f"① Chop hits：SMP INFO {info}（期望 zones={hits_n} = 标记数）")

    s.cmd("UI SAMPLE MARK grid")
    s.expect(r"^UI SAMPLE mark grid ok\r?$", "① MARK grid（默认 1 bar @120 BPM）")
    # tone.wav = 3 s @ 22 050 Hz；1 bar = 44 100 帧 ⇒ 网格在 0 / 44 100 两处，共 2 个标记
    grid_n = 2
    s.cmd("UI SAMPLE SEND")
    s.expect(r"^UI SAMPLE send ok\r?$", "① Chop SEND（grid）")
    wait_sample_job(s, "chop", 30.0, "① Chop grid 导入")
    info = smp_info_slot(s, SYNTH_SAMPLE_SLOT)
    (s.ok if info is not None and info["zones"] == grid_n else s.fail)(
        f"① Chop grid：SMP INFO {info}（期望 zones={grid_n}）")

    s.cmd("UI SAMPLE MARK equal")
    s.expect(r"^UI SAMPLE mark equal ok\r?$", "① MARK equal（默认 8 等分）")
    s.cmd("UI SAMPLE SEND")
    s.expect(r"^UI SAMPLE send ok\r?$", "① Chop SEND（equal）")
    wait_sample_job(s, "chop", 30.0, "① Chop equal 导入")
    info = smp_info_slot(s, SYNTH_SAMPLE_SLOT)
    (s.ok if info is not None and info["zones"] == 8 else s.fail)(
        f"① Chop equal：SMP INFO {info}（期望 zones=8）")

    # 页面 ERASE（槽下拉的 Erase U1 行）→ 槽空
    s.cmd("TAP %d %d" % sample_ui_slot_xy())
    s.expect(r"-> SAMPLE action=slot open=1", "① TAP 槽下拉")
    s.cmd("TAP %d %d" % sample_ui_menu_row_xy(4 + SYNTH_SAMPLE_SLOT))
    s.expect(r'-> SAMPLE slot=0 action=erase status="ERASE OK"', "① TAP Erase U1")
    s.cmd("SMP INFO")
    s.expect(rf"^SMP {SYNTH_SAMPLE_SLOT} EMPTY\r?$", "① 擦除后 SMP INFO：USR1 EMPTY")

    # 走带中拒绝 SEND / SMP IMPORT（Tab5 安全差异，spec §3.5）
    seq_play(s, "① 走带")
    s.cmd("UI sample")
    s.expect(r"UI page=sample \(8\)", "① 走带中回 SAMPLE")
    s.cmd("UI SAMPLE MODE files")
    s.expect(r"^UI SAMPLE mode=files\r?$", "① 走带中 Files 模式")
    s.cmd("UI SAMPLE SEND")
    s.expect(r"^UI SAMPLE send err\r?$", "① 播放中 SEND → err")
    s.cmd("SMP JOB")
    m = re.search(r'^SMP JOB state=err .* msg="playing"\r?$', s.last, re.MULTILINE)
    (s.ok if m else s.fail)(f"① 播放中 SEND：SMP JOB msg=playing（{s.last.strip()[-100:]}）")
    s.cmd(f"SMP IMPORT {SYNTH_SAMPLE_SLOT} {SAMPLE_FIXTURE_DIR}/tone.wav", timeout=20.0)
    s.expect(r"^SMP ERR playing\r?$", "① 播放中 SMP IMPORT → SMP ERR playing")
    seq_stop(s, "① 停走带")
    (s.ok if [r["name"] for r in smp_src_list(s)] == list(SAMPLE_FIXTURES) else s.fail)(
        "① 被拒的 SEND/IMPORT 不清源列表")

    # ---------- ① COMPANION：同一批文件 → FM-1 空槽（绝不写本地槽） ----------
    if fm1_ready:
        s.ser.note("① COMPANION：同一批文件 → FM-1 空槽；本地槽 / LIVEHASH 不变；SMP INFO FM1 逐槽对照后擦除还原")
        target = next((k for k, v in fm1_slots0.items() if v is None), None)
        if target is None:
            s.fail("① COMPANION：FM-1 四个槽都非空——没有可还原的空槽（拒绝覆盖用户采样）")
        else:
            s.cmd("SYNC MODE companion")
            s.expect(r"^SYNC MODE mode=companion", "① COMPANION：SYNC MODE companion")
            s.cmd("UI sample")
            s.expect(r"UI page=sample \(8\)", "① COMPANION UI sample")
            s.cmd("UI SAMPLE STATE")
            m = re.search(r"^UI SAMPLE slot=(\d+) ", s.last, re.MULTILINE)
            if m is None:
                raise InjectError(f"UI SAMPLE STATE 缺 slot：{s.last[-160:]!r}")
            page_slot = int(m.group(1))
            if page_slot != target:
                # SLOT 会同时写本地的 SET 宏（engine_editable）；COMPANION 下这条 CMD_SET_PARAM
                # 交执行端 ⇒ 会在 FM-1 T0 上写一次。能避免就避免（这里通常是 0 == 0）。
                s.cmd(f"UI SAMPLE SLOT {target}")
                s.expect(rf"^UI SAMPLE slot={target}\r?$", f"① COMPANION 目标槽 USR{target + 1}")
            else:
                s.ser.note(f"① COMPANION 页面已指向 USR{target + 1}：跳过 SLOT（不写 FM-1 的 SET 宏）")
            s.cmd("UI SAMPLE MODE files")
            s.expect(r"^UI SAMPLE mode=files\r?$", "① COMPANION Files 模式")
            local_before = smp_info_all(s)
            hash_before = live_hash(s)
            stats0 = sync_stats(s)
            s.cmd("UI SAMPLE SEND")
            s.expect(r"^UI SAMPLE send ok\r?$", "① COMPANION SEND")
            wait_sample_job(s, "files", 60.0, "① COMPANION 上传")
            fm1_now = smp_info_all(s, fm1=True)
            got = fm1_now.get(target)
            (s.ok if got is not None and got["name"] == "TONEWAV" and got["zones"] == len(srcs) else s.fail)(
                f"① COMPANION SMP INFO FM1：槽 {target} {got}（期望 name=TONEWAV zones={len(srcs)}）")
            local_after = smp_info_all(s)
            (s.ok if local_after == local_before else s.fail)(
                f"① COMPANION 本地槽事实不变：{local_before} → {local_after}")
            (s.ok if live_hash(s) == hash_before else s.fail)(
                f"① COMPANION 本地 LIVEHASH 不变：{hash_before:08X} → {live_hash(s):08X}")
            stats1 = sync_stats(s)
            quiet = (stats1["queue"] == 0 and
                     stats1["timed_out"] == stats0["timed_out"] and
                     stats1["dropped"] == stats0["dropped"] and
                     stats1["dropped_on_disconnect"] == stats0["dropped_on_disconnect"])
            (s.ok if quiet else s.fail)(
                "① COMPANION SYNC STATS：queue=0、timeouts/drops 增量 0"
                f"（{stats0} → {stats1}）")
            # 还原：擦掉写进 FM-1 的测试槽，逐槽回到写前基线；四轨按捕获核对（有漂移才逐项还原）
            s.cmd(f"SMP ERASE {target}")
            s.expect(rf"^SMP ERASE slot={target} OK\r?$", f"① COMPANION 擦 FM-1 槽 {target}")
            fm1_back = smp_info_all(s, fm1=True)
            (s.ok if fm1_back == fm1_slots0 else s.fail)(
                f"① COMPANION 还原后 SMP INFO FM1 == 写前基线（{fm1_slots0} → {fm1_back}）")
            bad = fm1_diff(s, fm1_cap)
            if bad:
                s.ser.note(f"① COMPANION 四轨漂移 {bad[:6]}：经执行端逐项还原")
                sync_restore_fm1(s, fm1_cap, "① COMPANION 收尾")
                bad = fm1_diff(s, fm1_cap)
            (s.ok if not bad else s.fail)(
                "① COMPANION FM-1 四轨 == 写前捕获" + ("" if not bad else f"；不符 {bad[:6]}"))
            s.cmd("SYNC MODE local")
            s.expect(r"^SYNC MODE mode=local", "① COMPANION 收尾回 LOCAL")

    # 为 ①b/② 再上传一次（USR1 保持 USED；SET=USR1 + 轨 0 = SAMPLE）
    s.cmd("UI sample")
    s.expect(r"UI page=sample \(8\)", "① 回 SAMPLE（为 ①b 再上传）")
    s.cmd(f"UI SAMPLE SLOT {SYNTH_SAMPLE_SLOT}")
    s.expect(rf"^UI SAMPLE slot={SYNTH_SAMPLE_SLOT}\r?$", "① 回 USR1")
    s.cmd("UI SAMPLE MODE files")
    s.expect(r"^UI SAMPLE mode=files\r?$", "① Files 模式（①b 前）")
    s.cmd("UI SAMPLE SEND")
    s.expect(r"^UI SAMPLE send ok\r?$", "① ①b 前重传 SEND")
    wait_sample_job(s, "files", 30.0, "① ①b 前重传")
    s.cmd("TAP %d %d" % sample_ui_playon_xy(0))
    s.expect(r"-> SAMPLE action=playon track=1 value=0 status=\"PLAY ON 1\"",
             "① TAP Play on 1（①b 前提）")
    param_expect_value(s, "PARAM 63", 8 + SYNTH_SAMPLE_SLOT, "① PARAM 63 = USR1（①b 前提）")

    # ---------- ①b 键盘八度移转（DI-53；轨 0 = SAMPLE，USR1 已上传）----------
    s.ser.note("①b 八度移转：del −1 / backspace +1 / 同按 = 0 / 钳位 ±3 不回绕 / 按住中换八度不留挂音 / "
               "FX 层透明 / 卷帘键列括号随八度移动 + 状态行 OCT")
    # 入口八度未知（RAM 态：上一轮中途退出可能非 0）：先由一次无动作的松开沿读出，再两键同按 = 复位 0
    s.cmd(f"KEY 0x{KEY_BSP:02X} up")
    s.expect(rf"^KEY 0x{KEY_BSP:02X} up backspace elapsed_us=\d+ oct=-?\d+\r?$", "①b 入口：未按下的 backspace 松开（无动作）")
    entry_oct = int(re.search(r"oct=(-?\d+)", s.last).group(1))
    if entry_oct != 0:
        s.ser.note(f"①b 入口八度 {entry_oct:+d}（非 0）：两键同按归零后继续")
    s.cmd(f"KEY 0x{KEY_DEL:02X} down")
    s.expect(rf"^KEY 0x{KEY_DEL:02X} down del elapsed_us=\d+ oct=-?\d+\r?$", "①b 归一：del 按下")
    oct_edge(s, KEY_BSP, True, 0, "①b 归一：del + backspace 同按 ⇒ oct=0")
    oct_edge(s, KEY_DEL, False, 0, "①b 归一：del 松开 ⇒ 仍 0")
    oct_edge(s, KEY_BSP, False, 0, "①b 归一：backspace 松开 ⇒ 仍 0")
    oct_note(s, OCT_KEY_Z, 48, "①b 八度 0：z ⇒ 音高 48")

    # 单键步进
    oct_tap(s, KEY_DEL, -1, "①b del")
    oct_note(s, OCT_KEY_Z, 36, "①b del 之后：z ⇒ 音高 36")
    oct_tap(s, KEY_BSP, 0, "①b backspace ×1")
    oct_tap(s, KEY_BSP, 1, "①b backspace ×2")
    oct_note(s, OCT_KEY_Z, 60, "①b 两次 backspace 之后：z ⇒ 音高 60")

    # 两键同按 = 0：从 +2 起步；另一键还按着时再按仍是 0；全部松开后停在 0
    oct_tap(s, KEY_BSP, 2, "①b 同按前：backspace")
    oct_edge(s, KEY_DEL, True, 1, "①b del 按下 ⇒ +1（backspace 未按）")
    oct_edge(s, KEY_BSP, True, 0, "①b backspace 也按下 ⇒ 同按 = 0")
    oct_edge(s, KEY_DEL, False, 0, "①b del 松开（backspace 仍按着）⇒ 0")
    oct_edge(s, KEY_DEL, True, 0, "①b backspace 按着时再按 del ⇒ 仍 0")
    oct_edge(s, KEY_BSP, False, 0, "①b backspace 松开（del 仍按着）⇒ 0")
    oct_edge(s, KEY_DEL, False, 0, "①b del 松开 ⇒ 0")
    oct_note(s, OCT_KEY_Z, 48, "①b del + backspace 同按后松开：z ⇒ 音高 48")

    # 钳位 ±3（不回绕）
    oct_tap(s, KEY_DEL, -1, "①b 钳位 del ×1")
    oct_tap(s, KEY_DEL, -2, "①b 钳位 del ×2")
    oct_tap(s, KEY_DEL, -3, "①b 钳位 del ×3")
    oct_tap(s, KEY_DEL, -3, "①b −3 再 del")
    oct_note(s, OCT_KEY_Z, 12, "①b −3：z ⇒ 音高 12（下钳位，不回绕）", sound=False)
    oct_note(s, OCT_KEY_I, 36, "①b −3：i ⇒ 音高 36", sound=False)

    # 按住 z 后换八度再松开：松开用按下时的音高（s_note_val，不重算）⇒ 不留挂音。**在低八度做**：USR1 是 2s
    # 采样，oct +3 时音高 84 放得比原速快、按键期间就自己收尾（voices 在释放前已经是 0），释放后回 0 证明不了
    # 任何东西；oct −3 的 z = 12 比原速慢 8 倍（≈16s），**释放沿之前**必须还在发声。
    synth_key(s, OCT_KEY_Z, True)
    s.cmd("STATE SNAP")
    s.expect_int(r"last_note=(\d+)", 12, "①b 按住中换八度前：z ⇒ 12（oct −3）")
    oct_tap(s, KEY_BSP, -2, "①b z 按住时 backspace")   # −3 上按 del 被钳位不动，换八度要用 +1
    time.sleep(0.5)   # 换八度后再过一小段：证明这一声仍在响，不是刚按下的瞬态
    v = eng_voices(s, 0)
    (s.ok if v >= 1 else s.fail)(
        f"①b 释放沿之前（已换八度）轨 0 voices={v}（≥1 = 12 的那一声还在响）")
    synth_key(s, OCT_KEY_Z, False)
    (s.ok if eng_voices_poll(s, 0, 0, 1.0) == 0 else s.fail)(
        "①b 按住 z 换八度后松开：轨 0 voices 回 0（无挂音）")
    v = eng_voices(s, 0)
    (s.ok if v == 0 else s.fail)(f"①b 松开后再读一次 voices={v}（仍 0 = 没有残留话音）")

    for n, want in enumerate((-1, 0, 1, 2, 3, 3), 1):
        oct_tap(s, KEY_BSP, want, f"①b backspace ×{n}（−2 → +3 → 上钳位）")
    oct_note(s, OCT_KEY_I, 108, "①b +3：i ⇒ 音高 108（上钳位，不回绕）", sound=False)
    oct_note(s, OCT_KEY_Z, 84, "①b +3：z ⇒ 音高 84", sound=False)

    # FX 层（Sym 按住）演奏透明：层位自证，演奏键与八度键照常
    synth_key(s, KEY_SYM, True)
    s.cmd("STATE SNAP")
    s.expect_int(r"layer_held=0x([0-9A-Fa-f]+)", 1, "①b Sym 按住：layer_held=0x01（FX）")
    oct_note(s, OCT_KEY_Z, 84, "①b FX 层：z ⇒ 音高 84（oct +3）", sound=False)
    oct_edge(s, KEY_DEL, True, 2, "①b FX 层：del")
    oct_edge(s, KEY_DEL, False, 2, "①b FX 层：del 松开")
    oct_note(s, OCT_KEY_Z, 72, "①b FX 层 del 之后：z ⇒ 音高 72", sound=False)
    synth_key(s, KEY_SYM, False)
    s.cmd("STATE SNAP")
    s.expect_int(r"layer_held=0x([0-9A-Fa-f]+)", 0, "①b Sym 松开：layer_held=0")
    oct_tap(s, KEY_DEL, 1, "①b FX 层之后 del ×1")
    oct_tap(s, KEY_DEL, 0, "①b FX 层之后 del ×2")

    # PANIC 清八度键的按住态、不动八度值（a78ef13）：del 物理上还按着时 PANIC，再按 backspace 必须 +1——
    # 按住态没被清的话会被当成两键同按而复位成 0。del 要一直按到 backspace 按下之后（先松开 del 的话两边结果相同，断言是空的）。
    # 起点抬到 oct 2 ⇒ del 按住时是 1：PANIC 若动了八度值（回 0）或没清按住态（同按回 0），backspace 之后都读不到 2
    oct_tap(s, KEY_BSP, 1, "①b PANIC 用例前：backspace（oct +1）")
    oct_tap(s, KEY_BSP, 2, "①b PANIC 用例前：backspace ×2（oct 2）")
    oct_edge(s, KEY_DEL, True, 1, "①b PANIC 用例：del 按下 ⇒ oct 1（按住不放）")
    s.cmd("KEY PANIC")
    s.expect(r"^KEY PANIC OK", "①b del 仍按着时 KEY PANIC")
    oct_edge(s, KEY_BSP, True, 2, "①b PANIC 之后 backspace ⇒ oct 2（八度值仍是 del 按下时的 1、按住态已清：否则读到 1 或 0）")
    oct_edge(s, KEY_DEL, False, 2, "①b PANIC 用例：del 松开（按住态已被 PANIC 清掉）")
    oct_edge(s, KEY_BSP, False, 2, "①b PANIC 用例：backspace 松开")
    oct_tap(s, KEY_DEL, 1, "①b PANIC 用例后 del ×1")
    oct_tap(s, KEY_DEL, 0, "①b PANIC 用例后 del ×2（回 0）")

    # Sequencer 卷帘：键列音域括号随八度移动（像素），状态行八度 ≠ 0 时多一段 OCT（右贴文本向左长）
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "①b UI seq（合成轨 = 卷帘）")
    time.sleep(UI_TICK_S)   # 首拍 FIT 落地后再读行高 / 滚量
    R = ui_roll(s)
    img0 = s.capture("synth-oct-0")
    left0 = oct_status_left(img0)
    s.ser.note(f"①b 状态行墨迹左缘（oct 0）：x={left0}；卷帘 rh={R['rh']} scroll=({R['sx']},{R['sy']})")
    bands, sys_ = {}, {}
    for oct, tag in ((-2, "m2"), (2, "p2")):
        taps = [(KEY_DEL, -1), (KEY_DEL, -2)] if oct < 0 else \
               [(KEY_BSP, -1), (KEY_BSP, 0), (KEY_BSP, 1), (KEY_BSP, 2)]
        for code, want in taps:
            oct_tap(s, code, want, f"①b 截屏前（目标 {oct:+d}）")
        # 把括号的 25 行滚到视口中间（行 = 127 − 音高；内容坐标 = 表头 + 行×行高）
        r_mid = 127 - (OCT_BASE_NOTE + oct * 12) - OCT_NOTE_SPAN // 2
        ui_scroll(s, 0, SEQ_HDR_H + r_mid * R["rh"] - ROLL_BODY_H // 2, f"①b UI SCROLL（括号居中，oct {oct:+d}）")
        Rs = ui_roll(s)
        img = s.capture(f"synth-oct-{tag}")
        band = oct_range_band(img)
        exp = oct_range_expect(Rs["sy"], Rs["rh"], oct)
        if band is None:
            s.fail(f"①b oct {oct:+d}：键列 x∈{OCT_RANGE_X} 没有音域括号（期望 y {exp[0]}..{exp[1]}）")
        else:
            (s.ok if abs(band[0] - exp[0]) <= 1 and abs(band[1] - exp[1]) <= 1 else s.fail)(
                f"①b oct {oct:+d}：括号占 y {band[0]}..{band[1]}（期望 {exp[0]}..{exp[1]} = 音高 "
                f"{48 + oct * 12}..{72 + oct * 12} 的行；rh={Rs['rh']} scroll_y={Rs['sy']}）")
            bands[oct] = band
        sys_[oct] = Rs["sy"]
        left = oct_status_left(img)
        (s.ok if left <= left0 - 40 else s.fail)(
            f"①b oct {oct:+d}：状态行墨迹左缘 x={left}（oct 0 时 {left0}；右贴文本多出 ` | OCT {oct:+d}` ⇒ 左移 ≥40）")
    # 两张截图括号都居中（屏上 y 几乎相同），把它带回中间所需的滚量差 = 括号换过的行数：4 个八度 = 48 行
    if -2 in sys_ and 2 in sys_ and -2 in bands and 2 in bands:
        moved = sys_[-2] - sys_[2]
        (s.ok if abs(moved - 48 * R["rh"]) <= R["rh"] else s.fail)(
            f"①b 括号随八度移动：−2 → +2 的居中滚量差 {moved}px = {moved // R['rh']} 行（期望 48 行 × rh {R['rh']}）")
    for code, want in ((KEY_DEL, 1), (KEY_DEL, 0)):
        oct_tap(s, code, want, "①b 收口")

    # 鼓轨同样显示 OCT（评审裁决：八度键在任何页都生效）：同一鼓轨页 oct 0 与 +2 各截屏一次，状态行墨迹左缘左移
    select_track(s, SEQ_DRUM_TRACK)
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "①b UI seq（鼓轨 = 鼓格）")
    time.sleep(UI_TICK_S)
    imgd = s.capture("synth-oct-drum0")
    left_d0 = oct_status_left(imgd)
    oct_tap(s, KEY_BSP, 1, "①b 鼓轨：backspace")
    oct_tap(s, KEY_BSP, 2, "①b 鼓轨：backspace")
    imgd = s.capture("synth-oct-drum-p2")
    left_d2 = oct_status_left(imgd)
    (s.ok if left_d2 <= left_d0 - 40 else s.fail)(
        f"①b 鼓轨 oct +2：状态行墨迹左缘 x={left_d2}（同页 oct 0 时 {left_d0}；` | OCT +2` ⇒ 左移 ≥40）")
    for code, want in ((KEY_DEL, 1), (KEY_DEL, 0)):
        oct_tap(s, code, want, "①b 鼓轨收口")
    s.ser.note(f"①b 鼓轨状态行墨迹左缘：oct 0 x={left_d0}，oct +2 x={left_d2}")
    select_track(s, 0)
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "①b 回 SEQ")

    # ---------- ② DSYN：选择器 / 四卡旋钮 / CRUSH·S&H / Reset·Copy·Use / Store 横幅 / 两模式 ----------
    s.ser.note("② DSYN LOCAL：KIT 0..3 / LANE 0..15 / PAGE 0..3；四卡各 ≥3 个抽样旋钮（TAP 焦点 + 键盘 ±1 + "
               "UI DSYN KNOB 拖动）；CRUSH/S&H；Reset/Copy/Use；Store 横幅 Not stored→Stored；硬复位与 "
               "ENG SELFTEST 后逐字节一致；COMPANION：SYNC DSYN 读回 + 80ms 防抖 + 播放中 Store rc3 + "
               "Reset LOCAL ONLY + Use/Copy 设备侧（收尾还原）")
    ensure_stopped(s)
    s.cmd("UI dsyn")
    s.expect(r"UI page=dsyn \(12\)", "② UI dsyn")
    # ⓪ 已把本地 kit 0 置工厂 808：16 lane 基线（Reset/Copy/硬复位对照）。
    factory = [dsyn_get(s, SYNTH_DSYN_KIT, lane)["sound"] for lane in range(16)]
    base_info = dsyn_fields(s)
    s.ser.note(f"② LOCAL 工厂基线：name={base_info['name']} crush={base_info['crush']} "
               f"src={base_info['src']} lane0={factory[0]}")

    # kit chip 0..3（与页面 chip 同一入口；STATE SNAP 的 dsyn_kit 是同一真值）
    for kit in range(4):
        s.cmd(f"UI DSYN KIT {kit}")
        s.expect(rf"UI DSYN kit={kit} lane=\d+ page=\d+", f"② UI DSYN KIT {kit}")
        s.cmd("STATE SNAP")
        s.expect_int(r"dsyn_kit=(\d+)", kit, f"② STATE SNAP dsyn_kit={kit}")
    s.cmd(f"UI DSYN KIT {SYNTH_DSYN_KIT}")
    s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane=\d+ page=\d+", "② 回 kit 0")
    # lane 0..15 选择器 + 物理垫路径抽一个（TAP 与页面同一动作函数：切 lane + 试听）
    for lane in range(16):
        s.cmd(f"UI DSYN LANE {lane}")
        s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane={lane} page=\d+", f"② UI DSYN LANE {lane}")
    s.cmd("TAP %d %d" % dsyn_lane_xy(15))
    s.expect(r'-> DSYN kit=0 lane=15 action=LANE value=100 status="AUDITION( DIRTY)?"',
             "② TAP lane 15（切 lane + 试听）")
    s.cmd("STATE SNAP")
    s.expect_int(r"dsyn_lane=(\d+)", 15, "② STATE SNAP dsyn_lane=15")
    s.cmd(f"UI DSYN LANE {SYNTH_DSYN_LANE}")
    s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane={SYNTH_DSYN_LANE} page=\d+", "② 回 lane 0")
    for page in range(4):
        s.cmd(f"UI DSYN PAGE {page}")
        s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane={SYNTH_DSYN_LANE} page={page}",
                 f"② UI DSYN PAGE {page}（焦点挪到该卡首旋钮）")

    # 四卡抽样旋钮：每卡 ≥3 个（TONE/NOISE/FILTER/OUTPUT），走 TAP 焦点 → 键盘 ±1 → 环带拖动。
    samples = (0, 1, 6, 11, 12, 13, 18, 20, 21, 23, 24, 26)
    knob_base = {flat: dsyn_knob_value(s, flat) for flat in samples}
    for flat in samples:
        label, card, _field, lo, hi, _kind = DSYN_KNOBS[flat]
        start = knob_base[flat]
        mid = start if lo < start < hi else lo + (hi - lo) // 2
        if dsyn_knob_value(s, flat) != mid:
            dsyn_knob_set(s, flat, mid, f"② {label} 归一 {mid}")
        s.cmd("TAP %d %d" % dsyn_knob_xy(flat))
        s.expect(rf"-> DSYN kit=0 lane=0 card={card} knob={flat} select",
                 f"② TAP {label}（card {card} 焦点）")
        s.cmd("KEY 0x3B down")   # ↑
        s.cmd("KEY 0x3B up")
        v = dsyn_knob_value(s, flat)
        (s.ok if v == mid + 1 else s.fail)(f"② {label} 键盘 ↑：{mid} → {v}（期望 {mid + 1}）")
        s.cmd("KEY 0x4B down")   # ↓
        s.cmd("KEY 0x4B up")
        v = dsyn_knob_value(s, flat)
        (s.ok if v == mid else s.fail)(f"② {label} 键盘 ↓：回 {v}（期望 {mid}）")
        s.cmd(f"UI DSYN KNOB {flat} press 0 -30")
        s.expect(rf"UI DSYN KNOB flat={flat} press value={mid}",
                 f"② {label} KNOB press（环带内、锚点 {mid}）")
        want = dsyn_knob_drag(mid, lo, hi)
        s.cmd(f"UI DSYN KNOB {flat} drag 0 30")
        s.expect(rf"UI DSYN KNOB flat={flat} drag value={want}",
                 f"② {label} KNOB drag +180° → {want}")
        v = dsyn_knob_value(s, flat)
        (s.ok if v == want else s.fail)(f"② {label} 拖动后回读 {v}（期望 {want}）")
        dsyn_knob_set(s, flat, start, f"② {label} 回基线 {start}")

    # CRUSH（S&H 已在抽样里）：kit 级 crush 的低 nibble；拖到 15，高 nibble 不动
    crush0 = dsyn_fields(s)["crush"]
    dsyn_set_crush(s, SYNTH_DSYN_KIT, (crush0 & 0xF0) | 5, "② CRUSH 归一到 5")
    time.sleep(UI_TICK_S)
    s.cmd("TAP %d %d" % dsyn_knob_xy(25))
    s.expect(r"-> DSYN kit=0 lane=0 card=3 knob=25 select", "② TAP CRUSH（card 3 焦点）")
    s.cmd("UI DSYN KNOB 25 press 0 -30")
    s.expect(r"UI DSYN KNOB flat=25 press value=5", "② CRUSH KNOB press（锚点 5）")
    s.cmd("UI DSYN KNOB 25 drag 0 30")
    s.expect(r"UI DSYN KNOB flat=25 drag value=15", "② CRUSH KNOB drag +180° → 15")
    f = dsyn_fields(s)
    (s.ok if (f["crush"] & 0x0F) == 15 and ((f["crush"] >> 4) & 0x0F) == ((crush0 >> 4) & 0x0F)
     else s.fail)(f"② CRUSH 回读 crush=0x{f['crush']:02X}（低 15、高不动 0x{crush0 >> 4:X}）")
    dsyn_set_crush(s, SYNTH_DSYN_KIT, crush0, "② CRUSH 回基线")

    # Reset：当前 lane 回工厂（lane 1 先造可判别的改动）
    dsyn_set(s, SYNTH_DSYN_KIT, 1, 0, 2, "② Reset 前置：lane 1 WAVE = 2")
    dsyn_set(s, SYNTH_DSYN_KIT, 1, 3, 55, "② Reset 前置：lane 1 PITCH = 55")
    (s.ok if dsyn_get(s, SYNTH_DSYN_KIT, 1)["sound"] != factory[1] else s.fail)(
        "② Reset 前置：lane 1 22B 已偏离工厂")
    s.cmd("UI DSYN LANE 1")
    s.expect(r"UI DSYN kit=0 lane=1 page=\d+", "② UI DSYN LANE 1（Reset 目标）")
    s.cmd("TAP %d %d" % dsyn_reset_xy())
    s.expect(r'-> DSYN kit=0 lane=1 action=RESET value=1 status="RESET OK( DIRTY)?"',
             "② TAP Reset（当前 lane 回工厂）")
    got = dsyn_get(s, SYNTH_DSYN_KIT, 1)["sound"]
    (s.ok if got == factory[1] else s.fail)(f"② Reset 后 lane 1 == 工厂（{got}）")

    # Copy：From 工厂 1 → 当前 kit（可判别），再 From 工厂 0 复原（Copy 两端都是工厂装载）
    def dsyn_copy_from(want: int, tag: str) -> None:
        for _ in range(33):
            s.cmd("TAP %d %d" % dsyn_action_xy("from"))
            m = re.search(r"-> DSYN kit=0 lane=0 action=FROM value=(\d+)", s.last)
            if m is None:
                raise InjectError(f"{tag} TAP From 回显异常：{s.last.strip()[-160:]!r}")
            s.ok(f"{tag} From → {m.group(1)}")
            if int(m.group(1)) == want:
                return
        s.fail(f"{tag} From 循环 32 次没有到 {want}")

    s.cmd("UI DSYN LANE 0")
    s.expect(r"UI DSYN kit=0 lane=0 page=\d+", "② UI DSYN LANE 0（Copy 目标）")
    dsyn_copy_from(1, "② Copy 选工厂 1")
    s.cmd("TAP %d %d" % dsyn_action_xy("copy"))
    s.expect(r'-> DSYN kit=0 lane=0 action=COPY value=1 status="COPY OK( DIRTY)?"',
             "② TAP Copy（工厂 1 → 当前 kit 0）")
    time.sleep(UI_TICK_S)
    f = dsyn_fields(s)
    (s.ok if f["src"] == 1 else s.fail)(f"② Copy 后 src={f['src']}（期望 1）")
    copied = [dsyn_get(s, SYNTH_DSYN_KIT, lane)["sound"] for lane in range(16)]
    (s.ok if copied != factory else s.fail)("② Copy 工厂 1 后 16 lane 与工厂 808 不同（判别的前提）")
    dsyn_copy_from(0, "② Copy 复原选工厂 0")
    s.cmd("TAP %d %d" % dsyn_action_xy("copy"))
    s.expect(r'-> DSYN kit=0 lane=0 action=COPY value=0 status="COPY OK( DIRTY)?"',
             "② TAP Copy（工厂 0 → 复原）")
    time.sleep(UI_TICK_S)
    restored = [dsyn_get(s, SYNTH_DSYN_KIT, lane)["sound"] for lane in range(16)]
    (s.ok if restored == factory else s.fail)("② Copy 复原：16 lane 逐字节 == 工厂 808")
    f = dsyn_fields(s)
    (s.ok if f["src"] == 0 and f["name"] == base_info["name"] else s.fail)(
        f"② Copy 复原 name={f['name']} src={f['src']}（期望 {base_info['name']} / 0）")

    # Use on drum track：选鼓轨 + P_E0 = SYN1（42）；收尾还原 kit 与选轨
    select_track(s, SEQ_DRUM_TRACK)
    s.cmd(f"PARAM {SYNTH_KIT_ID}")
    kit0 = param_value(s)
    s.cmd("UI dsyn")
    s.expect(r"UI page=dsyn \(12\)", "② Use 前回 DSYN")
    s.cmd("TAP %d %d" % dsyn_action_xy("use"))
    s.expect(r'-> DSYN kit=0 lane=0 action=USE value=1 status="USE OK( DIRTY)?"',
             "② TAP Use on drum track")
    time.sleep(UI_TICK_S)
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", SEQ_DRUM_TRACK, "② Use 选中鼓轨")
    param_expect_value(s, f"PARAM {SYNTH_KIT_ID}", 42, "② 鼓轨 P_E0 = SYN1（42）")
    s.cmd(f"PARAM {SYNTH_KIT_ID} {kit0}")
    s.expect(rf"PARAM track={SEQ_DRUM_TRACK} id={SYNTH_KIT_ID} value={kit0} applied={kit0}",
             f"② 鼓轨 P_E0 还原 {kit0}")
    select_track(s, 0)
    s.cmd("UI dsyn")
    s.expect(r"UI page=dsyn \(12\)", "② Use 收尾回 DSYN")

    # Store 横幅：dirty（Not stored yet, accent）→ Store → Stored（绿），硬复位逐字段保持
    s.cmd(f"UI DSYN KIT {SYNTH_DSYN_KIT}")
    s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane=\d+ page=\d+", "② Store 前回 kit 0")
    s.cmd(f"UI DSYN LANE {SYNTH_DSYN_LANE}")
    s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane={SYNTH_DSYN_LANE} page=\d+", "② Store 前回 lane 0")
    pre_store = dsyn_fields(s)
    (s.ok if pre_store["dirty"] == 1 else s.fail)(
        f"② Store 前 dirty={pre_store['dirty']}（横幅 Not stored yet）")
    img = s.capture("synth-dsyn-store-dirty")
    s.probe_region(img, "② 横幅 Not stored yet（accent 字）", DSYN_BANNER_BOX, C_YELLOW, 24, 100)
    s.probe_region(img, "② Store 按钮底（accent 实色）", DSYN_STORE_BOX, C_YELLOW, 24, 500)
    s.cmd("TAP %d %d" % dsyn_action_xy("store"))
    s.expect(r'-> DSYN kit=0 lane=0 action=STORE value=0 status="STORE OK"',
             "② TAP Store（DSU 写回 PER3）")
    f = dsyn_fields(s)
    (s.ok if f["dirty"] == 0 else s.fail)(f"② Store 后 dirty={f['dirty']}（横幅 Stored）")
    img = s.capture("synth-dsyn-store-stored")
    s.probe_region(img, "② 横幅 Stored on the FM-1（绿字）", DSYN_BANNER_BOX, C_GREEN, 24, 100)
    n = region_count(img, DSYN_BANNER_BOX, C_YELLOW)
    (s.ok if n < 10 else s.fail)(f"② 横幅不再有 accent 字（accent 像素 {n}）")
    (s.ok if smp_info_slot(s, SYNTH_SAMPLE_SLOT) is not None else s.fail)(
        "② Store 后 USR1 仍 USED")

    s.reboot()
    s.cmd("STORE AUTO OFF")
    s.expect(r"^STORE AUTO off", "② 复位后 STORE AUTO OFF")
    time.sleep(0.1)
    after = [dsyn_get(s, SYNTH_DSYN_KIT, lane)["sound"] for lane in range(16)]
    (s.ok if after == factory else s.fail)("② 硬复位后 16 lane 逐字节 == 工厂 808")
    pf = dsyn_fields(s)
    same = (pf["f"] == pre_store["f"] and pf["crush"] == pre_store["crush"] and
            pf["name"] == pre_store["name"] and pf["src"] == pre_store["src"])
    (s.ok if same and pf["dirty"] == 0 else s.fail)(
        f"② 硬复位后 DSYN INFO 与 Store 前逐字段一致（dirty={pf['dirty']}）")
    ensure_stopped(s)
    s.cmd("ENG AUDIO OFF")
    s.expect(r"ENG AUDIO streaming=0", "② ENG AUDIO OFF（自检前置）")
    s.cmd("ENG SELFTEST drums/gm_kit", timeout=30.0)
    s.expect(r"^ENG SELFTEST cases=1 identical=1 mismatch=0", "② 单例 SELFTEST 同源")
    s.expect(r"result=PASS", "② 单例 SELFTEST PASS")
    s.cmd("ENG AUDIO ON")
    s.expect(r"ENG AUDIO streaming=1", "② ENG AUDIO ON（恢复流式）")
    post = [dsyn_get(s, SYNTH_DSYN_KIT, lane)["sound"] for lane in range(16)]
    (s.ok if post == factory else s.fail)(
        "② SELFTEST 后 16 lane 仍逐字节 == 工厂 808（DSU reload）")

    # ---------- ② COMPANION：设备 kit 读写 / 防抖 / 播放中 Store rc3 / LOCAL ONLY / Use·Copy ----------
    if fm1_ready:
        s.ser.note("② COMPANION：SYNC DSYN 0 读设备 kit → 改 2 lane（页面拖动 + 键盘）→ 防抖读回 → "
                   "播放中 Store rc3（状态行 STOP BEFORE STORE）→ Reset LOCAL ONLY → Use/Copy 设备侧 → 还原")
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", "② COMPANION：SYNC MODE companion")
        s.cmd("UI dsyn")
        s.expect(r"UI page=dsyn \(12\)", "② COMPANION UI dsyn")
        s.cmd(f"UI DSYN KIT {SYNTH_DSYN_KIT}")
        s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane=\d+ page=\d+", "② COMPANION kit 0")
        s.cmd(f"UI DSYN LANE {SYNTH_DSYN_LANE}")
        s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane={SYNTH_DSYN_LANE} page=\d+",
                 "② COMPANION lane 0")
        dev0 = sync_dsyn_wait(s, SYNTH_DSYN_KIT, "② COMPANION 入口设备 kit")
        s.ser.note(f"② COMPANION 设备 kit 0 基线：name={dev0['name']} crush={dev0['crush']} "
                   f"src={dev0['src']} lane0={dev0['lanes'][0]}")
        w0 = int(dev0["lanes"][0][0:2], 16)
        w1 = int(dev0["lanes"][1][0:2], 16)
        want0 = dsyn_knob_drag(w0, 0, 5)
        want1 = min(5, w1 + 1)
        s.cmd("TAP %d %d" % dsyn_knob_xy(0))
        s.expect(r"-> DSYN kit=0 lane=0 card=0 knob=0 select", "② COMPANION TAP WAVE（焦点）")
        s.cmd("UI DSYN KNOB 0 press 0 -30")
        s.expect(rf"UI DSYN KNOB flat=0 press value={w0}", "② COMPANION WAVE press")
        s.cmd("UI DSYN KNOB 0 drag 0 30")
        s.expect(rf"UI DSYN KNOB flat=0 drag value={want0}",
                 "② COMPANION WAVE drag（页面写 → DSYN_PUT）")
        s.cmd("UI DSYN LANE 1")
        s.expect(r"UI DSYN kit=0 lane=1 page=\d+", "② COMPANION lane 1")
        s.cmd("TAP %d %d" % dsyn_knob_xy(0))
        s.expect(r"-> DSYN kit=0 lane=1 card=0 knob=0 select", "② COMPANION lane 1 TAP WAVE")
        s.cmd("KEY 0x3B down")   # ↑：焦点 WAVE +1（80ms 防抖后 PUT）
        s.cmd("KEY 0x3B up")
        time.sleep(0.25)
        sync_wait_quiet(s)
        dev1 = sync_dsyn_wait(s, SYNTH_DSYN_KIT, "② COMPANION 防抖后读回")
        (s.ok if dev1["lanes"][0][:2] == f"{want0:02X}" and
                 dev1["lanes"][1][:2] == f"{want1:02X}" else s.fail)(
            f"② COMPANION 2 lane 读回 lane0={dev1['lanes'][0][:2]} lane1={dev1['lanes'][1][:2]}"
            f"（期望 {want0:02X} / {want1:02X}）")
        (s.ok if dev1["lanes"][2:] == dev0["lanes"][2:] and
                 dev1["lanes"][0][2:] == dev0["lanes"][0][2:] and
                 dev1["lanes"][1][2:] == dev0["lanes"][1][2:] else s.fail)(
            "② COMPANION 只改了 2 个 WAVE 字节（其余 lane/字节不变）")
        # 还原走页面键盘路径（焦点 WAVE ±1）：console `DSYN SET` 在 COMPANION 下回显的是本地
        # 冻结投影的 synth_status（stale ⇒ `DSYN ERR error`），不能作断言；页面路径才是被测对象。
        cur0 = int(dev1["lanes"][0][:2], 16)
        cur1 = int(dev1["lanes"][1][:2], 16)
        for lane, cur, want in ((0, cur0, w0), (1, cur1, w1)):
            s.cmd(f"UI DSYN LANE {lane}")
            s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane={lane} page=\d+",
                     f"② COMPANION 还原 lane {lane} 前选择")
            s.cmd("TAP %d %d" % dsyn_knob_xy(0))
            s.expect(rf"-> DSYN kit=0 lane={lane} card=0 knob=0 select",
                     f"② COMPANION 还原 lane {lane}：TAP WAVE")
            key = 0x4B if want < cur else 0x3B
            for _ in range(abs(want - cur)):
                s.cmd(f"KEY 0x{key:02X} down")
                s.cmd(f"KEY 0x{key:02X} up")
        time.sleep(0.25)
        sync_wait_quiet(s)
        dev2 = sync_dsyn_wait(s, SYNTH_DSYN_KIT, "② COMPANION 还原读回")
        (s.ok if dev2["lanes"] == dev0["lanes"] and dev2["crush"] == dev0["crush"] and
                 dev2["name"] == dev0["name"] and dev2["src"] == dev0["src"] else s.fail)(
            "② COMPANION 还原后设备 kit 0 == 写前基线（16 lane + 头）")

        # 播放中 Store：设备回 rc 3 ⇒ 页面状态行 STOP BEFORE STORE；横幅仍 Not stored yet
        s.cmd(f"UI DSYN LANE {SYNTH_DSYN_LANE}")
        s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane={SYNTH_DSYN_LANE} page=\d+",
                 "② COMPANION Store 前回 lane 0")
        seq_apply(s, "PLAY", "② COMPANION 走带")
        lv = sync_wait(lambda: sync_live(s), lambda v: v["playing"] == 1, 5.0)
        (s.ok if lv["playing"] == 1 else s.fail)("② COMPANION 设备走带中")
        s.cmd("TAP %d %d" % dsyn_action_xy("store"))
        # 点击瞬间 Store 请求刚入队：回显可能是 STORE OK 或 STORING（异步），权威结果是 rc 与截屏状态行
        s.expect(r'-> DSYN kit=0 lane=0 action=STORE value=\d+ status="(?:STORE OK|STORING)',
                 "② COMPANION TAP Store（播放中）")
        sync_wait_quiet(s)
        dev3 = sync_dsyn_wait(s, SYNTH_DSYN_KIT, "② COMPANION Store rc")
        (s.ok if dev3["rc"] == 3 and dev3["busy"] == 0 else s.fail)(
            f"② COMPANION 播放中 Store rc={dev3['rc']} busy={dev3['busy']}（期望 3/0 = STOP BEFORE STORE）")
        img = s.capture("synth-dsyn-companion-store-rc3")
        s.probe_region(img, "② COMPANION 状态行 STOP BEFORE STORE（UI_ERROR 字）",
                       DSYN_STATUS_BOX, C_ERROR, 24, 100)
        s.probe_region(img, "② COMPANION Store 被拒后横幅仍 Not stored yet（accent 字）",
                       DSYN_BANNER_BOX, C_YELLOW, 24, 100)
        seq_apply(s, "STOP", "② COMPANION 停走带")
        lv = sync_wait(lambda: sync_live(s), lambda v: v["playing"] == 0, 5.0)
        (s.ok if lv["playing"] == 0 else s.fail)("② COMPANION 设备停走带")

        # Reset：COMPANION 的缓存没有工厂 kit ⇒ 页面拒绝且不写设备
        s.cmd("TAP %d %d" % dsyn_reset_xy())
        s.expect(r'-> DSYN kit=0 lane=0 action=RESET value=0 ERR error status="RESET: LOCAL ONLY( DIRTY)?"',
                 "② COMPANION TAP Reset（RESET: LOCAL ONLY）")
        dev4 = sync_dsyn_wait(s, SYNTH_DSYN_KIT, "② COMPANION Reset 后设备 kit")
        (s.ok if dev4["lanes"] == dev0["lanes"] else s.fail)("② COMPANION Reset 不写设备 kit")

        # Use on drum track：设备选鼓轨 + P_E0 = SYN1（42）；P_E0 经 SYNC ENQUE 还原、选轨回捕获
        sync_device_select(s, SEQ_DRUM_TRACK)
        kit0 = fm1_get(s, 0, SYNTH_KIT_ID)
        s.cmd("UI dsyn")
        s.expect(r"UI page=dsyn \(12\)", "② COMPANION Use 前回 DSYN")
        s.cmd("TAP %d %d" % dsyn_action_xy("use"))
        s.expect(r'-> DSYN kit=0 lane=0 action=USE value=1 status="USE OK( DIRTY)?"',
                 "② COMPANION TAP Use on drum track")
        sync_wait_quiet(s)
        got = fm1_get(s, 0, SYNTH_KIT_ID)
        (s.ok if got == 42 else s.fail)(f"② COMPANION Use：设备鼓轨 P_E0={got}（期望 42 = SYN1）")
        lv = sync_live(s)
        (s.ok if lv["sel"] == SEQ_DRUM_TRACK else s.fail)(
            f"② COMPANION Use：设备选中轨 sel={lv['sel']}（期望 {SEQ_DRUM_TRACK}）")
        s.cmd(f"SYNC ENQUE 0 {SYNTH_KIT_ID} {kit0}")
        s.expect(rf"^SYNC ENQUE scope=0 id={SYNTH_KIT_ID} value={kit0} queue=\d+",
                 "② COMPANION 还原鼓轨 P_E0")
        sync_wait_quiet(s)
        got = fm1_get(s, 0, SYNTH_KIT_ID)
        (s.ok if got == kit0 else s.fail)(f"② COMPANION 鼓轨 P_E0 还原 {got}（期望 {kit0}）")

        # Copy：只有设备 kit 完全等于本地工厂 808 才执行（工厂 1 → 0 往返，数据可逆）；
        # 否则绝不覆盖用户 kit，只记录跳过。
        dev_factory = (dev0["name"] == base_info["name"] and dev0["crush"] == base_info["crush"] and
                       dev0["src"] == base_info["src"] and dev0["lanes"] == factory)
        if dev_factory:
            s.cmd(f"UI DSYN LANE {SYNTH_DSYN_LANE}")
            s.expect(rf"UI DSYN kit={SYNTH_DSYN_KIT} lane={SYNTH_DSYN_LANE} page=\d+",
                     "② COMPANION Copy 前回 lane 0")
            dsyn_copy_from(1, "② COMPANION Copy 选工厂 1")
            s.cmd("TAP %d %d" % dsyn_action_xy("copy"))
            s.expect(r'-> DSYN kit=0 lane=0 action=COPY value=1 status="COPY OK( DIRTY)?"',
                     "② COMPANION TAP Copy（工厂 1 → 设备 kit 0）")
            sync_wait_quiet(s)
            devc = sync_dsyn_wait(s, SYNTH_DSYN_KIT, "② COMPANION Copy 后设备 kit")
            (s.ok if devc["src"] == 1 and devc["lanes"] != factory else s.fail)(
                f"② COMPANION Copy 设备侧：src={devc['src']}（期望 1）、16 lane 与工厂 808 不同")
            dsyn_copy_from(0, "② COMPANION Copy 复原选工厂 0")
            s.cmd("TAP %d %d" % dsyn_action_xy("copy"))
            s.expect(r'-> DSYN kit=0 lane=0 action=COPY value=0 status="COPY OK( DIRTY)?"',
                     "② COMPANION TAP Copy（工厂 0 → 复原）")
            sync_wait_quiet(s)
            devf = sync_dsyn_wait(s, SYNTH_DSYN_KIT, "② COMPANION Copy 复原读回")
            (s.ok if devf["lanes"] == dev0["lanes"] and devf["name"] == dev0["name"] and
                     devf["crush"] == dev0["crush"] and devf["src"] == dev0["src"] else s.fail)(
                "② COMPANION Copy 复原：设备 kit 0 == 写前基线")
        else:
            s.ser.note("② COMPANION Copy 跳过：设备 kit 0 不是工厂 808（不覆盖用户 kit）")

        # 选轨回写前捕获，再核对四轨（Use/P_E0 之外不得有漂移）
        sync_device_select(s, fm1_cap["sel"])
        bad = fm1_diff(s, fm1_cap)
        if bad:
            s.ser.note(f"② COMPANION 四轨漂移 {bad[:6]}：经执行端逐项还原")
            sync_restore_fm1(s, fm1_cap, "② COMPANION 收尾")
            bad = fm1_diff(s, fm1_cap)
        (s.ok if not bad else s.fail)(
            "② COMPANION FM-1 四轨 == 写前捕获" + ("" if not bad else f"；不符 {bad[:6]}"))
        s.cmd("SYNC MODE local")
        s.expect(r"^SYNC MODE mode=local", "② COMPANION 收尾回 LOCAL")

    # ---------- ③ FM6P：编辑 / ALG 清宏 / 锁定拒绝 / 银行槽 ----------
    s.ser.note("③ FM6P：FM6 轨编辑 + ALG 清宏 + 非 FM6 锁定 + 银行往返 + 复位保持")
    select_track(s, SYNTH_FM6_TRACK)
    s.cmd(f"ENG TRACK {SYNTH_FM6_TRACK} 9 0")
    s.expect(r"ENG TRACK k=1 engine=9 preset=0 OK", "③ 轨 1 → FM6 预置 0")
    info = fm6p_info(s, SYNTH_FM6_TRACK)
    (s.ok if info["engine_ok"] == 1 else s.fail)(
        f"③ FM6P INFO engine_ok={info['engine_ok']}（期望 1）")
    p0 = fm6p_get(s, SYNTH_FM6_TRACK)
    (s.ok if p0["engine_ok"] == 1 else s.fail)("③ FM6P GET 155B（engine_ok=1）")
    s.cmd(f"FM6P SET {SYNTH_FM6_TRACK} 6 8 12")
    s.expect(r'FM6P SET track=1 op=6 field=8 value=12 status="ok"', "③ SET ALG = 12")
    s.cmd(f"FM6P SET {SYNTH_FM6_TRACK} 0 0 20")
    s.expect(r'FM6P SET track=1 op=0 field=0 value=20 status="ok"', "③ SET OP1 R1 = 20")
    s.cmd(f"FM6P SET {SYNTH_FM6_TRACK} 0 16 70")
    s.expect(r'FM6P SET track=1 op=0 field=16 value=70 status="ok"', "③ SET OP1 OL = 70")
    p1 = fm6p_get(s, SYNTH_FM6_TRACK)
    got = (fm6p_byte(p1["patch"], FM6P_OFF_ALG), fm6p_byte(p1["patch"], FM6P_OFF_R1),
           fm6p_byte(p1["patch"], FM6P_OFF_OL))
    (s.ok if got == (12, 20, 70) else s.fail)(
        f"③ 155B 偏移回读 ALG@134={got[0]} R1@0={got[1]} OL@16={got[2]}（期望 12/20/70）")
    info = fm6p_info(s, SYNTH_FM6_TRACK)
    (s.ok if info["alg"] == 12 and info["macro"] == 0 else s.fail)(
        f"③ FM6P INFO alg={info['alg']} macro={info['macro']}（期望 12 / 0）")
    # ALG 宏覆盖：`PARAM 63 5`（ALG 宏 = 5）→ `FM6P ALG 0`（PAT）只清宏、不动 patch
    s.cmd("PARAM 63 5")
    s.expect(r"PARAM track=1 id=63 value=5 applied=5", "③ PARAM 63 = 5（ALG 宏）")
    s.cmd(f"FM6P ALG {SYNTH_FM6_TRACK} 0")
    s.expect(r'FM6P ALG track=1 value=0 alg=12 macro=0 status="ok"',
             "③ FM6P ALG 0 = PAT：宏清零、patch 的 ALG 保持 12")
    param_expect_value(s, "PARAM 63", 0, "③ PARAM 63（宏已被清）")
    # 锁定：非 FM6 轨（track 0 = SAMPLE）写入被拒且 patch 不变
    select_track(s, SYNTH_FM6_LOCKED_TRACK)
    locked0 = fm6p_get(s, SYNTH_FM6_LOCKED_TRACK)
    s.cmd(f"FM6P SET {SYNTH_FM6_LOCKED_TRACK} 0 0 50")
    s.expect(r"^FM6P ERR locked\r?$", "③ 非 FM6 轨 FM6P SET → FM6P ERR locked")
    locked1 = fm6p_get(s, SYNTH_FM6_LOCKED_TRACK)
    (s.ok if locked1["patch"] == locked0["patch"] else s.fail)(
        "③ 锁定页 SET 被拒后 patch 155B 逐字节不变")
    # 银行：PUT = 选中轨 live patch；GET == LIVE
    select_track(s, SYNTH_FM6_TRACK)
    s.cmd(f"STORE BANK PUT {SYNTH_BANK_SLOT}")
    s.expect(rf"^BANK {SYNTH_BANK_SLOT} SAVED\r?$", f"③ STORE BANK PUT {SYNTH_BANK_SLOT}")
    saved_bank = bank_get(s, SYNTH_BANK_SLOT)
    (s.ok if saved_bank == bank_live(s) else s.fail)(
        f"③ BANK GET {SYNTH_BANK_SLOT} == BANK LIVE（128B packed 逐字节）")

    s.reboot()
    s.cmd("STORE AUTO OFF")
    s.expect(r"^STORE AUTO off", "③ 复位后 STORE AUTO OFF")
    got_bank = bank_get(s, SYNTH_BANK_SLOT)
    (s.ok if got_bank == saved_bank else s.fail)(
        f"③ 硬复位后 BANK GET {SYNTH_BANK_SLOT} 逐字节保持（{got_bank[:16]}…）")
    s.cmd("STORE BANK LIST")
    s.expect(rf"^B{SYNTH_BANK_SLOT} USED\r?$", f"③ 复位后 B{SYNTH_BANK_SLOT} USED")
    ensure_stopped(s)

    # ---------- ④ UI：三页截屏 + 像素抽检 + SYNTH Σ ----------
    s.ser.note("④ UI：SAMPLE/DSYN/FM6P 三页截屏与像素抽检 + SYNTH Σ/delta")
    # SAMPLE：轨 0 = SAMPLE + SET=USR1（USR1 已上传；③ 的硬复位清了源列表，这里按 fixture 重载）
    select_track(s, 0)
    s.cmd("ENG TRACK 0 4 0")
    s.expect(r"ENG TRACK k=0 engine=4 preset=0 OK", "④ 轨 0 → SAMPLE")
    s.cmd(f"PARAM 63 {8 + SYNTH_SAMPLE_SLOT}")
    s.expect(r"PARAM track=0 id=63 value=8 applied=8", "④ SET = USR1")
    s.cmd("UI sample")
    s.expect(r"UI page=sample \(8\)", "④ UI sample")
    load_sample_sources(s)
    s.cmd(f"UI SAMPLE SLOT {SYNTH_SAMPLE_SLOT}")
    s.expect(rf"^UI SAMPLE slot={SYNTH_SAMPLE_SLOT}\r?$", "④ UI SAMPLE SLOT USR1")
    s.cmd("TAP %d %d" % sample_ui_slot_xy())   # 槽下拉
    s.expect(r"-> SAMPLE action=slot open=1", "④ TAP 槽下拉")
    s.cmd("TAP %d %d" % sample_ui_menu_row_xy(SYNTH_SAMPLE_SLOT))   # U1 行 → 选中
    s.expect(r"-> SAMPLE slot=0 select", "④ TAP 菜单 U1（选中）")
    s.cmd("UI SAMPLE STATE")
    s.expect(r"^UI SAMPLE slot=0 mode=files name=\"TONEWAV\" sens=\d+\r?$", "④ UI SAMPLE STATE")
    img = s.capture("synth-sample")
    s.probe(img, "④ 组签选中（SYNTH）", *C_TAB_SYNTH, C_YELLOW)
    s.probe(img, "④ 子签选中（SAMPLE）", *C_TAB_SAMPLE, C_YELLOW)
    s.probe_region(img, "④ 页眉槽 chip（U1 底）",
                   (SAMPLE_SLOT_X + 8, SAMPLE_TAB_H + SAMPLE_HEADER_Y + 4,
                    SAMPLE_SLOT_X + SAMPLE_SLOT_W - 8,
                    SAMPLE_TAB_H + SAMPLE_HEADER_Y + SAMPLE_HEADER_H - 4), C_PANEL_HI, 24, 500)
    s.probe_region(img, "④ Files chip 选中（accent）",
                   (SAMPLE_FILES_X + 4, SAMPLE_TAB_H + SAMPLE_MODE_Y + 4,
                    SAMPLE_FILES_X + SAMPLE_MODE_W - 4,
                    SAMPLE_TAB_H + SAMPLE_MODE_Y + SAMPLE_MODE_H - 4), C_YELLOW, 24, 500)
    s.probe_region(img, "④ 用量条（3 源 > 0 = accent）",
                   (SAMPLE_USAGE_X, SAMPLE_TAB_H + SAMPLE_USAGE_Y,
                    SAMPLE_USAGE_X + SAMPLE_USAGE_W,
                    SAMPLE_TAB_H + SAMPLE_USAGE_Y + SAMPLE_USAGE_H), C_YELLOW, 24, 1000)
    s.probe_region(img, "④ 文件行 0 选中底（panel_sel）",
                   sample_ui_file_row_box(0), C_PANEL_SEL, 24, 100)
    s.probe_region(img, "④ 文件行 0 文件名（text）",
                   (SAMPLE_COL_NAME_X, SAMPLE_TAB_H + SAMPLE_FILE_ROW_Y,
                    SAMPLE_COL_NAME_X + SAMPLE_COL_NAME_W,
                    SAMPLE_TAB_H + SAMPLE_FILE_ROW_Y + SAMPLE_FILE_ROW_H), C_TEXT, 24, 30)
    s.probe_region(img, "④ 引擎槽 0 数值（SAMPLE 轨 = accent）",
                   (SAMPLE_ENG_X0 + 10, SAMPLE_TAB_H + SAMPLE_ENG_Y + 28,
                    SAMPLE_ENG_X0 + SAMPLE_ENG_W - 10,
                    SAMPLE_TAB_H + SAMPLE_ENG_Y + SAMPLE_ENG_H - 6), C_YELLOW, 24, 10)
    s.probe_region(img, "④ 状态行（SET U1 = 轨 1 绿）", sample_ui_status_box(), C_GREEN, 24, 20)
    mem = param_mem(s)
    st, est, delta = mem["pages"].get(8, ("?", 0, 0))
    (s.ok if st == "built" and 0 < delta <= est else s.fail)(
        f"④ UI MEM SAMPLE state={st} delta={delta} est={est}（0<delta≤est）")

    # DSYN：FILTER 卡 + 选中 SYN1；TAP 旋钮设焦点、键盘 ↑/↓ 写 FCUT
    s.cmd("UI dsyn")
    s.expect(r"UI page=dsyn \(12\)", "④ UI dsyn")
    s.cmd("UI DSYN PAGE 2")
    s.expect(r"UI DSYN kit=0 lane=0 page=2", "④ UI DSYN PAGE 2（FILTER 卡）")
    # FCUT 归一 100（工厂 kit 0 的默认是 127）：键盘上/下各一步才有真值变化
    s.cmd(f"DSYN SET {SYNTH_DSYN_KIT} {SYNTH_DSYN_LANE} 18 100")
    s.expect(r"DSYN SET k=0 l=0 f=18 value=100 status=\"ok\"", "④ DSYN SET FCUT = 100")
    s.cmd("TAP %d %d" % dsyn_knob_xy(20))   # FILTER 卡 CUTOFF
    s.expect(r"-> DSYN kit=0 lane=0 card=2 knob=20 select", "④ TAP DSYN CUTOFF 旋钮")
    img = s.capture("synth-dsyn")
    s.probe(img, "④ 组签选中（SYNTH）", *C_TAB_SYNTH, C_YELLOW)
    s.probe(img, "④ 子签选中（DSYN）", *C_TAB_DSYN, C_YELLOW)
    s.probe(img, "④ lane 0 垫（选中）", *dsyn_lane_probe(0), C_YELLOW)
    s.probe_region(img, "④ 卡标题 TONE", (24, 72 + 156 + 4, 120, 72 + 156 + 26), C_TEXT, 16, 24)
    # 键盘 ↑/↓（sloop_ui_dsyn_adjust → knob_write：输入任务路径上只写状态层，控件由下一拍刷新）
    def dsyn_fcut() -> int:
        s.cmd("DSYN INFO")
        m = re.search(r"f=([-\d,]+)", s.last)
        if m is None:
            raise InjectError("DSYN INFO 缺少 f= 字段表")
        return int(m.group(1).split(",")[18])   # FCUT = 第 18 个虚拟字段

    f0 = dsyn_fcut()
    s.cmd("KEY 0x3B down")   # ↑：焦点槽 +1
    s.cmd("KEY 0x3B up")
    f1 = dsyn_fcut()
    (s.ok if f1 == f0 + 1 else s.fail)(f"④ DSYN 键盘 ↑ → FCUT {f0} → {f1}")
    s.cmd("KEY 0x4B down")   # ↓：回原值
    s.cmd("KEY 0x4B up")
    (s.ok if dsyn_fcut() == f0 else s.fail)(f"④ DSYN 键盘 ↓ → FCUT 回 {f0}")
    mem = param_mem(s)
    st, est, delta = mem["pages"].get(12, ("?", 0, 0))
    (s.ok if st == "built" and 0 < delta <= est else s.fail)(
        f"④ UI MEM DSYN state={st} delta={delta} est={est}（0<delta≤est）")

    # FM6P（5E-4 Task 19）：OP3 R1 + ALG ±；解锁态（轨 1 = FM6）先把轨 1 置 FM6。
    select_track(s, SYNTH_FM6_TRACK)
    s.cmd(f"ENG TRACK {SYNTH_FM6_TRACK} 9 0")
    s.expect(r"ENG TRACK k=1 engine=9 preset=0 OK", "④ 轨 1 → FM6（解锁 FM6P 页）")
    s.cmd("UI fm6p")
    s.expect(r"UI page=fm6p \(13\)", "④ UI fm6p")
    s.cmd(f"UI FM6P TRACK {SYNTH_FM6_TRACK}")
    s.expect(rf"UI FM6P track={SYNTH_FM6_TRACK} slot=\d+ op=\d+ focus=\d+ live=\d",
             "④ UI FM6P TRACK 1")
    s.cmd("UI FM6P OP 2")
    s.expect(r"UI FM6P track=1 slot=\d+ op=2 focus=42 live=\d", "④ UI FM6P OP 2（OP3 R1）")
    # ALG 归一到 4（工厂预置的 ALG 很高；写 ALG 也会清 ALG 宏）
    s.cmd(f"FM6P ALG {SYNTH_FM6_TRACK} 5")
    s.expect(r'FM6P ALG track=1 value=5 alg=4 macro=0 status="ok"',
             "④ FM6P ALG = 4（宏清零）")
    s.cmd("TAP %d %d" % fm6p_knob_xy(42))   # OP3 R1
    s.expect(r"-> FM6P track=1 slot=\d+ op=3 knob=R1 select", "④ TAP FM6P OP3 R1（设焦点）")
    img = s.capture("synth-fm6p")
    s.probe(img, "④ 组签选中（SYNTH）", *C_TAB_SYNTH, C_YELLOW)
    s.probe(img, "④ 子签选中（FM6P）", *C_TAB_FM6P, C_YELLOW)
    s.probe(img, "④ Live chip 选中（accent）", *FM6P_LIVE_PROBE, C_YELLOW)
    s.probe(img, "④ OP3 卡选中边框", *FM6P_OP3_BORDER_PROBE, C_YELLOW)
    # ALG ±（Voice 卡的 ‹ ›）：写后回读 + 还原
    s.cmd("TAP %d %d" % fm6p_alg_next_xy())
    s.expect(r'-> FM6P ALG value=\d+ status="ALG \d+"', "④ FM6P ALG › → 写后回读")
    s.cmd("TAP %d %d" % fm6p_alg_prev_xy())
    s.expect(r'-> FM6P ALG value=\d+ status="ALG \d+"', "④ FM6P ALG ‹（回原位）")
    # 键盘 ↑/↓（sloop_ui_fm6p_adjust：焦点槽 OP3 R1，整条链只持一份快照）
    def fm6p_r1() -> int:
        s.cmd(f"FM6P GET {SYNTH_FM6_TRACK}")
        m = re.search(r"engine_ok=\d ([0-9A-F]+)", s.last)
        if m is None:
            raise InjectError("FM6P GET 缺少 155B hex")
        return int(m.group(1)[42 * 2:42 * 2 + 2], 16)   # OP3 R1 = op2*21+0

    v0 = fm6p_r1()
    s.cmd("KEY 0x3B down")   # ↑：焦点槽 +1
    s.cmd("KEY 0x3B up")
    v1 = fm6p_r1()
    (s.ok if v1 == (v0 + 1) & 0xFF else s.fail)(f"④ FM6P 键盘 ↑ → R1 {v0} → {v1}")
    s.cmd("KEY 0x4B down")   # ↓：回原值
    s.cmd("KEY 0x4B up")
    (s.ok if fm6p_r1() == v0 else s.fail)(f"④ FM6P 键盘 ↓ → R1 回 {v0}")
    s.cmd("STATE SNAP")
    s.expect_int(r"fm6p_engine_ok=(\d+)", 1, "④ STATE SNAP fm6p_engine_ok=1")
    # select_track(1) 走过 MIXER（跨组）已销毁 SYNTH 的 SAMPLE/DSYN：同组重建兄弟页，
    # 让 SYNTH Σ 覆盖三页（同组切换只改显隐、不重建本页）
    s.cmd("UI sample")
    s.expect(r"UI page=sample \(8\)", "④ 回 SAMPLE（同组重建兄弟页）")
    s.cmd("UI dsyn")
    s.expect(r"UI page=dsyn \(12\)", "④ 回 DSYN（SYNTH 三页全建）")
    mem = param_mem(s)
    st, est, delta = mem["pages"].get(13, ("?", 0, 0))
    (s.ok if st == "built" and 0 < delta <= est else s.fail)(
        f"④ UI MEM FM6P state={st} delta={delta} est={est}（0<delta≤est）")
    gs = mem["groups"]["SYNTH"]
    (s.ok if gs["built"] == 3 and gs["sum_est"] == 27136 else s.fail)(
        f"④ UI MEM SYNTH built={gs['built']} sum_est={gs['sum_est']}（期望 3 / 27,136）")
    (s.ok if 0 < gs["sum_delta"] <= gs["sum_est"] else s.fail)(
        f"④ UI MEM SYNTH sum_delta={gs['sum_delta']}（0 < Σdelta ≤ Σest）")
    (s.ok if 0 < gs["build_ms"] <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"④ UI MEM SYNTH build_ms={gs['build_ms']}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}）")

    # ---------- ⑤ 池：SYNTH 全建 → SEQ 组的 LIVE 首建（TRANSPORT 页 5D-2 退役）；跨组往返 ----------
    s.ser.note("⑤ 池：SYNTH 三页全建 → LIVE 首建 ≥4KB；SYNTH/PLAY/SONG/FILE 往返 ≤128B")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑤ SYNTH → LIVE（跨组销毁 SYNTH）")
    free_step = nav_pool_free(s)
    (s.ok if free_step >= 4096 else s.fail)(
        f"⑤ SYNTH 全建 → LIVE 首建后 pool_free={free_step}B（期望 ≥4,096B）")
    mem = param_mem(s)
    (s.ok if mem["groups"]["SYNTH"]["built"] == 0 else s.fail)(
        f"⑤ 离开 SYNTH 后 built={mem['groups']['SYNTH']['built']}（期望 0）")

    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑤ 池往返起点 SEQ")
    # 预热**两轮**：跨组首次重建有一次文本/字形缓存（DSYN 的 KIT 名/状态行、SAMPLE 的
    # 槽行文本），一轮后仍有 ~776B 的一次性落账（实测第一轮 −776B、之后 ±60B）。
    # SYNTH 的代表页**每轮轮换**（DSYN→SAMPLE→FM6P）：只固定一个代表会让另两页的
    # 重建泄漏永远不被测到。
    synth_reps = ("dsyn", "sample", "fm6p")
    for _ in range(2):
        for group in ("live", "song", "projects") + synth_reps:
            s.cmd(f"UI {group}")
        s.cmd("UI seq")
    free0 = nav_pool_free(s)
    per_trip = []
    for trip in range(1, NAV_LEAK_TRIPS + 1):
        rep = synth_reps[(trip - 1) % len(synth_reps)]
        for group in ("live", "song", "projects", rep):
            s.cmd(f"UI {group}")
        s.cmd("UI seq")
        per_trip.append(nav_pool_free(s))
    drop = free0 - per_trip[-1]
    s.ser.note(f"⑤ pool_free：起点 {free0} → 逐次 {per_trip}（{NAV_LEAK_TRIPS} 次 "
               "transport/song/projects + SYNTH 代表页 dsyn/sample/fm6p 轮换往返）")
    (s.ok if abs(drop) <= NAV_LEAK_NOISE else s.fail)(
        f"⑤ {NAV_LEAK_TRIPS} 次 SYNTH/FILE/SONG/SEQ 往返后 pool_free {free0} → {per_trip[-1]}"
        f"（Δ={-drop:+d}B，允许 |Δ| ≤ {NAV_LEAK_NOISE}B）")
    steps = [free0] + per_trip
    worst = max(steps[i] - steps[i + 1] for i in range(len(steps) - 1))
    (s.ok if worst <= NAV_LEAK_NOISE else s.fail)(
        f"⑤ 单次往返最大池下降 {worst}B ≤ {NAV_LEAK_NOISE}B（无逐次增长）")

    # ---------- ⑥ 收口 ----------
    s.ser.note("⑥ 收口：擦 USR1、DSYN 工厂 808 + STORE、银行槽擦除、轨 0/ANALOG、AUTO ON")
    ensure_stopped(s)
    s.cmd(f"SMP ERASE {SYNTH_SAMPLE_SLOT}")
    s.expect(rf"^SMP ERASE slot={SYNTH_SAMPLE_SLOT} OK\r?$", "⑥ 擦 USR1")
    s.cmd(f"DSYN KIT {SYNTH_DSYN_KIT} 0")
    s.expect(rf"DSYN KIT k={SYNTH_DSYN_KIT} src=0 status=\"ok\"", "⑥ DSYN kit 0 回工厂 808")
    s.cmd("DSYN STORE")
    s.expect(r'DSYN STORE dirty=0 status="ok"', "⑥ DSYN STORE（dirty=0）")
    for slot in range(3):
        s.cmd(f"STORE BANK ERASE {slot}")
        s.expect(rf"^BANK {slot} ERASED\r?$", f"⑥ 擦银行槽 {slot}")
    # 轨 1 复位：③/④ 把它留在 FM6（引擎 9）与编辑后的 live patch；只复位轨 0 会让
    # AUTO ON 后的自动存档把「轨 1 = FM6」写进工作工程（评审发现的泄漏）。
    # `ENG TRACK` 换引擎会按预置整份写 p[]（含 ALG 宏 P_E0 / PTCH P_E7），故一次即可。
    select_track(s, SYNTH_FM6_TRACK)
    s.cmd(f"ENG TRACK {SYNTH_FM6_TRACK} 0 0")
    s.expect(r"ENG TRACK k=1 engine=0 preset=0 OK", "⑥ 轨 1 → ANALOG（复位引擎/预置）")
    s.cmd("PARAM 63 0")
    s.expect(r"PARAM track=1 id=63 value=0 applied=0", "⑥ 轨 1 PARAM 63 = 0（ALG 宏/PAT）")
    select_track(s, 0)
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "⑥ 轨 0 → ANALOG")
    s.cmd(f"PARAM {SYNTH_MUTE_ID} {mute0}")
    s.expect(rf"PARAM track=0 id={SYNTH_MUTE_ID} value={mute0} applied={mute0}",
             f"⑥ P_MUTE 还原 {mute0}")
    s.cmd("PARAM 63 0")
    s.expect(r"PARAM track=0 id=63 value=0 applied=0", "⑥ PARAM 63 = 0")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑥ 回 PLAY")
    s.cmd("STORE AUTO ON")
    s.expect(r"^STORE AUTO on", "⑥ STORE AUTO ON（恢复默认）")
    # 收口的机读证据：AUTO ON 之后读一次引擎真值——轨 0 与轨 1 都必须回 ANALOG
    # （③/④ 把轨 1 留在 FM6；只信 ENG TRACK 的回显不够，这里读 ENG SNAP）。
    s.cmd("ENG SNAP")
    for k in (0, 1):
        s.expect(rf"^ENG SNAP trk k={k} engine=0 ", f"⑥ ENG SNAP 轨 {k} engine=0（无 FM6 泄漏）")

    # 上述 ANALOG 归一断言之后恢复真实入口：引擎/预置先于参数，入口选轨最后。
    for track in range(2):
        select_track(s, track)
        if sound_eng(s, track) != eng0[track]:
            s.cmd(f"ENG TRACK {track} {eng0[track][0]} {eng0[track][1]}")
            s.expect(rf"ENG TRACK k={track} engine={eng0[track][0]} preset={eng0[track][1]} OK",
                     f"收口：轨 {track} 引擎·预置回入口")
        sound_write_vector(s, vec0[track], f"收口：轨 {track} 参数向量回入口")
        (s.ok if sound_read_vector(s) == vec0[track] else s.fail)(f"收口：轨 {track} 参数读回与入口一致")
    select_track(s, entry_sel)
    h_out = live_hash(s)
    (s.ok if h_out == h_entry else s.fail)(
        f"⑥ LIVEHASH 入口==出口：{h_entry:08X} → {h_out:08X}")
    if entry_mode != "local":
        s.cmd(f"SYNC MODE {entry_mode}")
        s.expect(rf"^SYNC MODE mode={entry_mode}", f"⑥ 恢复入口模式 {entry_mode}")


# ---- sys 场景（P4-E 设置页）：存储/状态/SYSTEM 页/持久化/golden/池全矩阵 -----------
SETTINGS_INFO_RE = (
    r"^STORE SETTINGS INFO kind=(\w+) len=(\d+) side=([01]) "
    r"palette=(\d+) lowcut=(\d+) zoom=(\d+) lights=(\d+) theme_on=(\d+) reso=(\d+) "
    r"rec_tempo=(\d+) rec_count=(\d+) rec_quant=(\d+) dirty=([01]) "
    r"theme=(\S+) theme_valid=([01])\r?$"
)


def settings_info(s: Session) -> dict:
    """`STORE SETTINGS INFO` → dict：flash 对象的 kind/len/side + 九个生效字段 + dirty +
    theme 名/有效位。INFO 读的是 flash 的事实与 RAM 生效副本，不写任何东西。"""
    s.cmd("STORE SETTINGS INFO")
    m = store_expect(s, SETTINGS_INFO_RE, "STORE SETTINGS INFO")
    keys = ("kind", "len", "side", "palette", "lowcut", "zoom", "lights", "theme_on", "reso",
            "rec_tempo", "rec_count", "rec_quant", "dirty", "theme", "theme_valid")
    info = {k: m.group(i + 1) for i, k in enumerate(keys)}
    for k in keys:
        if k not in ("kind", "theme"):
            info[k] = int(info[k])
    return info


def settings_set(s: Session, field: str, value: int, dirty: int = 1, label: str = "") -> None:
    """`STORE SETTINGS SET <field> <v>`：回显写后值（钳位后）与 dirty。"""
    s.cmd(f"STORE SETTINGS SET {field} {value}")
    s.expect(rf"^STORE SETTINGS SET {field}={value} dirty={dirty}\r?$",
             label or f"STORE SETTINGS SET {field} {value}")


def settings_save(s: Session, label: str) -> int:
    """`STORE SETTINGS SAVE`：回显提交的 payload 长度与 side 有效性，返回 len。"""
    s.cmd("STORE SETTINGS SAVE")
    m = store_expect(s, r"^STORE SETTINGS SAVED len=(\d+) side=([01])\r?$",
                     label or "STORE SETTINGS SAVE")
    return int(m.group(1))


def settings_expect(s: Session, want: dict, label: str) -> None:
    """逐字段比对 `STORE SETTINGS INFO`（want 里没有的键不断言）。"""
    info = settings_info(s)
    for key, value in want.items():
        (s.ok if info[key] == value else s.fail)(
            f"{label} {key}={info[key]}（期望 {value}）")


MONO_PALETTE = 4


def palette_read(s: Session, timeout: float = 5.0) -> tuple:
    """生效的 (palette, theme_on)（`STORE SETTINGS INFO`，只读、不打印断言）。存储未就绪
    （console 先于存储 init 起来，复位/上电刚见提示符）在 timeout 内重试；仍读不到抛
    InjectError。"""
    deadline = time.monotonic() + timeout
    while True:
        s.cmd("STORE SETTINGS INFO")
        m = re.search(SETTINGS_INFO_RE, s.last, re.MULTILINE)
        if m:
            return int(m.group(4)), int(m.group(8))    # SETTINGS_INFO_RE：palette / theme_on
        if not re.search(r"^STORE ERR no_storage\r?$", s.last, re.MULTILINE) or \
                time.monotonic() >= deadline:
            raise InjectError(f"STORE SETTINGS INFO: 回显缺少 palette/theme_on"
                              f"（响应 {s.last.strip()!r}）")
        time.sleep(0.25)


def palette_persist(s: Session, what: str) -> None:
    """把生效副本立即落盘（`STORE SETTINGS SAVE`，需要停止态；播放中先停走带）。SAVE 只改
    settings 对象与 NVS，不动 autosave/工程对象。被拒（停流时挂着的走带请求、损坏对象按
    设计拒写）只记 transcript 注记——RAM 副本照常生效，1s 任务的静默窗口会再写。"""
    s.cmd("STATE SNAP")
    if s.snap_int(r"playing=(\d)") != 0:
        ensure_stopped(s)
    s.cmd("STORE SETTINGS SAVE")
    if re.search(r"^STORE SETTINGS SAVED len=\d+ side=[01]\r?$", s.last, re.MULTILINE):
        s.ok(f"R23 {what}：settings 已落盘")
    else:
        s.ser.note(f"R23 {what}：STORE SETTINGS SAVE 被拒（{s.last.strip()!r}）——调色板只在 "
                   f"RAM 生效，1s 任务的静默窗口落盘；此前的硬复位会回到 flash 里的调色板")


def palette_normalise(s: Session) -> tuple:
    """像素探针场景的**入口归一**（R23，与 R20 同类）：场景的颜色常量（`C_*` 与页签/轨色）
    全部是 MONO 主题的 rgb565 实测值；设备停在别的调色板/主题时（上一轮 `sys` 中断、用户
    改过），像素探针会成片假红（实测 `palette=2 CYAN` 上旧 step_edit 306/14）。归一为 MONO
    （palette 4）+ 主题开关关，返回入口的 (palette, theme_on)，由 `palette_restore` 闭括号。

    - 入口值**跨 ScenarioRestart 只读一次**（session_once）；重跑时读设备当前值——复位 ⇒
      flash 里的调色板，未落盘时可能又是入口调色板，所以每一轮都重新核对并归一。
    - 已是 MONO 且主题关 ⇒ 不发任何写命令（默认入口零副作用，断言计数不变）。
    - 归一之后立即落盘：SET 只改 RAM 副本，落盘本由 1s 任务的静默窗口完成（idle ≥1.5s +
      gap ≥5s）；场景开头/中途的硬复位（`store` ⓪、`sys` ① …）赶在它之前，调色板就随复位
      回到入口值。入口值记在 `s.snapshots["palette_entry"]`：归一途中异常时 main 的
      finally 仍拿得到它。"""
    first = "palette_entry" not in s.snapshots
    entry = session_once(s, "palette_entry", lambda: palette_read(s), "R23 调色板入口")
    cur = entry if first else palette_read(s)
    if cur == (MONO_PALETTE, 0):
        return entry
    s.ser.note(f"R23 调色板归一：入口 palette={entry[0]} theme_on={entry[1]} → MONO（像素探针前提）")
    if cur[0] != MONO_PALETTE:
        settings_set(s, "palette", MONO_PALETTE, label=f"R23 归一 palette=4（入口 {cur[0]}）")
    if cur[1] != 0:
        settings_set(s, "theme_on", 0, label=f"R23 归一 theme_on=0（入口 {cur[1]}）")
    palette_persist(s, "归一")
    return entry


def palette_restore(s: Session, entry) -> None:
    """`palette_normalise` 的**闭括号**（main 的 finally：正常结束、断言未过、InjectError
    异常终止都走到）：写回入口调色板/主题开关并落盘——不落盘则紧接着的下一条场景开头的硬
    复位会把还原丢掉。入口本就是 MONO、或归一从没发生过（entry 为 None）⇒ 不发任何命令。
    还原失败只记 FAIL + 注记，不抛：不盖掉场景自己的结果/异常。"""
    if entry is None or entry == (MONO_PALETTE, 0):
        return
    try:
        cur = palette_read(s)
        if cur[0] != entry[0]:
            settings_set(s, "palette", entry[0], label=f"R23 还原入口 palette={entry[0]}")
        if cur[1] != entry[1]:
            settings_set(s, "theme_on", entry[1], label=f"R23 还原入口 theme_on={entry[1]}")
        deadline = time.monotonic() + 2.0            # console 直调的 SET 由下一拍 sync 采纳
        while True:
            s.cmd("STATE SNAP")
            got = (s.snap_int(r"set_palette=(\d+)"), s.snap_int(r"set_theme=(\d+)"))
            if got == tuple(entry) or time.monotonic() >= deadline:
                break
            time.sleep(0.05)
        (s.ok if got == tuple(entry) else s.fail)(
            f"R23 调色板回到入口：palette={got[0]} theme_on={got[1]}（期望 {entry[0]}/{entry[1]}）")
        palette_persist(s, "还原")
    except (InjectError, OSError) as e:
        s.ser.note(f"R23 调色板还原未完成：{e}")
        s.fail(f"R23 调色板还原未完成：{e}")


def sys_palette_default(s: Session, label: str, info_palette: int) -> None:
    """R13：settings 读不到（空/损坏/未就绪）⇒ 生效 palette = 4（MONO）。INFO 的 palette 是
    生效副本（reload 之后），`STATE SNAP set_palette` 是 UI 消费的同一投影，两者都查。"""
    (s.ok if info_palette == 4 else s.fail)(f"{label} INFO palette={info_palette}（期望 4 = MONO，R13）")
    s.cmd("STATE SNAP")
    s.expect_int(r"set_palette=(\d+)", 4, f"{label} STATE SNAP set_palette=4")


# 上游 arr_defaults（arranger.c:23）填 count 之外条目的方式：scene = i % 4、bars = 4。
SYS_DEFAULT_BARS = 4
# 上游 panel.c PANEL_DEFAULT = song_persist.h 的 SONG_PANEL_DEF（"PAN5" + 14 按钮 + 7 编码器 + 7 方向）
SYS_PANEL_DEF = bytes([
    0x35, 0x4E, 0x41, 0x50,
    2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 0, 1,
    0, 1, 6, 2, 3, 4, 5,
    1, 1, 1, 1, 1, 1, 1,
])


def sys_per3_88(palette: int, song: dict) -> bytes:
    """88B 的合法 PER3（上游 persist_t：magic "PER3" / palette@4 / lowcut@8 / zoom@12 /
    panel@16 / arrangement@48 / lights@84；没有 DSU 与 MIDI 尾段，kind=per3、len=88）。
    48..83 是 arr_config_t（count / loop / reserved[2] / 16×(scene, bars)）：`song` 给出
    count/loop 与 count 内的条目，count 之外按上游 arr_defaults 填。下一次保存会由固件补成
    canonical 1,552B（当前 RAM 的 DSU）。"""
    arr = bytearray(36)
    arr[0], arr[1] = song["count"], song["loop"]
    for i in range(16):
        scene, bars = song["entry"].get(i, (i % 4, SYS_DEFAULT_BARS))
        arr[4 + 2 * i], arr[5 + 2 * i] = scene, bars
    lights = struct.pack("<I", 0)  # 84：上游默认 lights word（本固件拥有的位全 0）
    return struct.pack("<IIII", 0x50455233, palette, 0, 0) + SYS_PANEL_DEF + bytes(arr) + lights


# 与 page_system.c 的布局宏同源；坐标换成屏幕绝对坐标（页区 y + 72）。
SYS_ROW_Y = (32, 76, 106, 174, 254, 298, 342, 372, 510)
SYS_CHIP_ROWS = {1, 6}


def sys_tap(s: Session, row: int, delta: int = 1) -> None:
    if row in SYS_CHIP_ROWS:
        x, y = 304 + 70, SYS_ROW_Y[row] + 15
    elif row == 8:
        x, y = 24 + 70, SYS_ROW_Y[row] + 22
    else:
        x = 24 + (21 if delta < 0 else 420 - 21)
        y = SYS_ROW_Y[row] + 22
    s.cmd(f"TAP {x} {y + 72}", timeout=10.0 if row == 8 else None)


def sys_key(s: Session, code: int) -> None:
    s.cmd(f"KEY 0x{code:02X} down")
    s.cmd(f"KEY 0x{code:02X} up")


def sys_wait_nvs(s: Session, want: int, label: str, timeout: float = 16.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        s.cmd("STATE SNAP")
        if s.snap_int(r"set_nvs=(\d+)") == want:
            s.ok(f"{label} set_nvs={want}")
            return
        time.sleep(0.2)
    s.fail(f"{label} 超时（set_nvs 未到 {want}）")


def sys_wait_settings_dirty(s: Session, want: int, label: str, timeout: float = 16.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        info = settings_info(s)
        if info["dirty"] == want:
            s.ok(f"{label} dirty={want}")
            return
        time.sleep(0.2)
    s.fail(f"{label} 超时（dirty 未到 {want}）")


# soak 的流式占空比上限（2× 阶段 2 静默渲染基线 9.44%，AGENTS §5.5）；自检后的坏态实测 ≈220%。
SYS_DUTY_MAX_PCT = 18.88


def sys_perf_healthy(s: Session, label: str, window: float = 3.0) -> None:
    """DI-40 回归：自检之后音频任务不得进入持续超预算态。流式 `ENG PERF` 的 duty_mean ≤ soak
    上限、`window` 秒内 xrun 增量为 0（坏态：音频任务栈落进 LP SRAM ⇒ 每块 ≈13ms、
    duty ≈220%、xrun == render_blocks，直到复位）。坏态下 console 还会被饿死（最长 >400s
    无提示符）——那由 Session 的命令超时以 InjectError 判场景失败。"""
    s.cmd("ENG PERF")
    s.expect_int(r"streaming=(\d+) xrun=(\d+)", 1, f"{label} streaming=1")
    xrun0 = s.snap_int(r"streaming=1 xrun=(\d+)")
    m = re.search(r"render_mean_us=(\d+) render_max_us=(\d+) duty_mean=([\d.]+)%", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"{label}: ENG PERF 回显缺少 duty_mean：{s.last!r}")
    duty = float(m.group(3))
    (s.ok if duty <= SYS_DUTY_MAX_PCT else s.fail)(
        f"{label} duty_mean={duty:.2f}% render_mean_us={m.group(1)}（≤ {SYS_DUTY_MAX_PCT}%）")
    time.sleep(window)
    s.cmd("ENG PERF")
    xrun1 = s.snap_int(r"streaming=1 xrun=(\d+)")
    (s.ok if xrun1 == xrun0 else s.fail)(
        f"{label} {window:.0f}s 窗口 xrun {xrun0} → {xrun1}（期望增量 0）")


def sys_wait_selftest(s: Session, timeout: float = 180.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        s.cmd("STATE SNAP")
        if s.snap_int(r"selftest_done=(\d+)") == 1:
            ran = s.snap_int(r"selftest_ran=(\d+)")
            failed = s.snap_int(r"selftest_failed=(\d+)")
            (s.ok if ran == 182 and failed == 0 else s.fail)(
                f"⑧ SYSTEM 状态行数据 SELFTEST {ran - failed}/{ran} "
                f"{'PASS' if ran > 0 and failed == 0 else 'FAIL'}")
            return
        time.sleep(0.5)
    s.fail("⑧ SELFTEST chip 超时（180s 内无结果；既有全量实测约 157–165s）")


def sys_device_selftest(s: Session) -> None:
    """释放串口后运行真实 182 例设备 golden 门禁，再恢复原 Session。"""
    s.ser.note("⑤ device-selftest.py（本 Session 暂时关闭串口；完整 182 例 golden 比对）")
    s.ser.close()
    try:
        cp = subprocess.run([sys.executable, str(SCRIPTS_DIR / "device-selftest.py"), s.port],
                            cwd=SCRIPTS_DIR.parent, capture_output=True, text=True, timeout=240)
        print(cp.stdout, end="")
        if cp.stderr:
            print(cp.stderr, end="", file=sys.stderr)
    finally:
        s.ser = s._open()
    # console 全量自检之后 device-selftest.py 已 `ENG AUDIO ON`：这是 DI-40 的原始路径
    # （chip worker 走同一段起流），先断言音频没进入持续超预算态再复位取干净基线（DI-26 的堆泄漏已修，复位不再是必需）。
    sys_perf_healthy(s, "⑤ console 全量自检后音频")
    # 同一 boot 内读（复位之前）：自检的 restore 把 s_set/fx_lowcut/flt_reso 回滚成 0，收尾的
    # settings_reload 以 flash 重放——INFO 读的是生效副本，这里才是 D7「收尾 reload」那一半的断言
    # （复位后的读数只是开机 reload，证明不了它）。
    settings_expect(s, {"lowcut": 1, "reso": 6, "dirty": 0}, "⑤ 同一 boot 自检后 settings（收尾 reload）")
    s.reboot()
    (s.ok if cp.returncode == 0 else s.fail)(f"⑤ device-selftest.py exit={cp.returncode}（期望 0）")


def run_sys(s: Session) -> None:
    """sys 场景（P4-E）：设置页的存储层 → 状态层 → SYSTEM 页的端到端矩阵。

    ① settings 生效副本：`STORE SETTINGS INFO` 解析 → `SET palette 2` ⇒ `dirty=1` →
       `SAVE` ⇒ `STORE SETTINGS SAVED len=<n> side=<0|1>`、`dirty=0` → esptool 硬复位 →
       INFO 仍 `palette=2`（开机 reload 以 flash 为准）
    ①b `STORE RAW END settings 0` 往返：上传 88B PER3（palette=1、歌曲 count=2 loop=1）⇒
       INFO/SONG INFO 报上传的字节；RAM 的 `STORE SONG` 也是上传的歌（R15：歌曲/DSU/生效
       副本按新对象重载）且随后一次 `STORE SONG SAVE` 不把它写回旧值；**工程槽 A 的 RAM
       缓存逐位不变**（`STORE PROJ HASH 0` 前后相同——settings 与 project 的 slot 都是 0）
    ② SYSTEM/SYS 注册、10,240B 预算、两页组导航（5B-3：SYSTEM + DEVICE）、SYS 组签像素与 ABOUT 版本行（P4-F Task 7：
       两行暗色文字的像素探针；① 另断言启动日志 `App version`，transcript 含启动日志回显）；
    ③ 全部设置行 + THEME 第 6 档 + 键盘 + 播放中 20 次平台写（xrun 不增）；
    ④ settings/NVS/REC 三项的延迟写与硬复位保持；⑤ lowcut=1/reso=6 下 182 例 golden；
    ⑥ SEQ↔SYS 有序对过渡峰值；⑦ 归一 SAVE + AUTO ON；⑧ SELFTEST chip 的一次性 worker、
    STOP/RESET 守卫与工作工程恢复（先 `SYS SELFTEST ARM`，worker 全路径必跑；DI-40：⑤/⑧ 自检后
    `ENG PERF` duty ≤ soak 上限、xrun 增量 0；DI-42：①/①b-a 空/损坏对象 ⇒ palette 4）；
    ⑨ RAW settings + SIDE theme 往返、硬复位与 STORE TEST。
    ①b 收口先恢复槽 A 的空/非空状态，再恢复歌曲，避免 `arr_drop_scene` 截断待恢复歌曲。

    **破坏性**（整份替换 OBJ_SETTINGS：上传的 88B 没有 SYN kit 银行 ⇒ 之后落工厂 SYN kit；
    palette/歌曲顺序由收口恢复），自带归一、可重复；`STORE AUTO OFF` 防止 autosave 把
    中途状态写进工作工程（不跨复位，复位后重新下发）。
    """
    s.ser.note("sys 场景开始：① 归一（AUTO OFF / 停走带 / ENG AUDIO ON）")
    s.cmd("STATE SNAP")
    bpm0 = s.snap_int(r"bpm=(\d+)")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "① STORE AUTO OFF")
    s.cmd("ENG AUDIO ON")
    s.expect(r"ENG AUDIO streaming=1", "① ENG AUDIO streaming=1")
    ensure_stopped(s)
    base = settings_info(s)
    # R13 的默认 palette 只在 reload 那一刻成立（开机/RAW 之后）：起点 RAM 里的 palette 可能
    # 是用户此后改过的，故空/损坏对象的断言放在 ①b-a（RAW 写入触发的 reload）而不是这里。
    if base["kind"] == "invalid":
        # 起点是损坏对象（上一轮在 ①b-a 之后异常终止）：SAVE 按设计被拒（`STORE ERR invalid`、
        # 不覆盖），先用 RAW 写回一份合法的默认 PER3（palette=MONO、默认歌曲）再继续。
        store_raw.upload_raw(s.cmd, sys_per3_88(4, {"count": 4, "loop": 0, "entry": {}}), "settings", 0)
        base = settings_info(s)
        (s.ok if base["kind"] == "per3" and base["palette"] == 4 else s.fail)(
            f"① 损坏对象归一 kind={base['kind']} palette={base['palette']}（期望 per3 / 4）")
    if base["dirty"] != 0:
        settings_save(s, "① 起点 dirty=1：先 SAVE 归一（允许上次中断后续跑）")
        base = settings_info(s)
    (s.ok if base["kind"] in ("per3", "empty") and base["dirty"] == 0 else s.fail)(
        f"① 起点 kind={base['kind']} dirty={base['dirty']}（期望 per3|empty / 0）")

    s.ser.note("① settings 生效副本：SET → dirty → SAVE → 硬复位 → INFO")
    settings_set(s, "palette", 2, label="① SET palette 2")
    settings_expect(s, {"palette": 2, "dirty": 1}, "① SET 后 INFO")
    before = settings_info(s)
    len_saved = settings_save(s, "① SAVE")
    settings_expect(s, {"palette": 2, "dirty": 0, "len": len_saved}, "① SAVE 后 INFO")
    (s.ok if len_saved >= 1552 else s.fail)(
        f"① SAVE 的 len={len_saved}（canonical PER3 ≥ 1,552）")
    (s.ok if before["len"] in (0, len_saved) or len_saved >= before["len"] else s.fail)(
        f"① SAVE 不缩短对象：{before['len']} → {len_saved}")

    s.reboot()
    # ABOUT 行（② 的像素探针）对照的版本号：IDF app_init 的 `App version:`（本脚本的 reboot 把
    # 启动日志写进 transcript）。与主机构建树的 HEAD 只作注记——构建与运行之间若有提交，
    # 固件版本本就落后于 HEAD，是否 HEAD 构建由烧录门禁判（AGENTS §5.5），不在这里判。
    boot_ver = s.boot_version()
    (s.ok if re.fullmatch(r"[0-9a-f]{7,40}(-dirty)?", boot_ver) else s.fail)(
        f"① 启动日志 App version={boot_ver!r}（期望 git 短哈希，可带 -dirty）")
    host_ver = subprocess.run(["git", "rev-parse", "--short=7", "HEAD"], cwd=SCRIPTS_DIR.parent,
                              capture_output=True, text=True).stdout.strip()
    s.ser.note(f"固件 App version={boot_ver} / 主机 HEAD={host_ver}"
               f"{'（一致）' if boot_ver.split('-')[0] == host_ver else '（不一致：见上注记）'}")
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "① 复位后 STORE AUTO OFF")
    settings_expect(s, {"palette": 2, "dirty": 0, "kind": "per3", "len": len_saved},
                    "① 硬复位后 INFO")

    # ---------- ①b STORE RAW END settings 0：原样落盘 + RAM 重载 + 不碰工程槽 A ----------
    s.ser.note("①b RAW settings 往返：88B PER3 → 落盘 + 重载；工程槽 A 的 RAM 缓存不受影响")
    ensure_stopped(s)
    song0 = song_cfg(s)
    side0 = settings_info(s)["side"]
    s.cmd("STORE PROJ HASH 0")
    created_slot0 = False
    if re.search(r"^STORE ERR empty\r?$", s.last, re.MULTILINE):
        created_slot0 = True
        store_cmd(s, "STORE PROJ SAVE 0", r"^PROJ 0 SAVED hash=[0-9A-F]{8}\r?$",
                  "①b 槽 A 为空：先 SAVE 0 造一个非空槽（HASH 往返的判别前提）")
    else:
        s.expect(r"^PROJ 0 HASH=[0-9A-F]{8}\r?$", "①b RAW 前 STORE PROJ HASH 0（槽 A 已在用）")
    hash0 = store_hash(s, "STORE PROJ HASH 0", r"^PROJ 0 HASH=([0-9A-F]{8})\r?$", "①b RAW 前 HASH 0")
    # 上传的歌：固定值；起点恰好就是它（上一轮在上传之后异常终止）时换一首，保证
    # 「RAM 歌曲被重载」的断言有判别力。
    up_song = {"count": 2, "loop": 1, "entry": {0: (1, 2), 1: (0, 3)}}
    if (song0["count"], song0["loop"], song0["entry"]) == (up_song["count"], up_song["loop"], up_song["entry"]):
        up_song = {"count": 3, "loop": 0, "entry": {0: (2, 1), 1: (3, 2), 2: (0, 1)}}
    up_want = (up_song["count"], up_song["loop"])
    s.ser.note(f"①b 上传歌曲 count={up_want[0]} loop={up_want[1]}（起点 count={song0['count']} loop={song0['loop']}）")
    # R13：没有对象 / 对象损坏 / 存储未就绪 ⇒ 同一个 `!from_flash` 分支，生效 palette 必须是 4
    # （MONO）。开发机上永远有对象，这里用 64B 垃圾对象走同一分支（INFO 报 invalid）；随后的
    # 88B PER3 上传把它覆盖回合法对象。
    store_raw.upload_raw(s.cmd, bytes([0xA5]) * 64, "settings", 0)
    info = settings_info(s)
    (s.ok if info["kind"] == "invalid" and info["len"] == 64 else s.fail)(
        f"①b-a 损坏对象 kind={info['kind']} len={info['len']}（期望 invalid / 64）")
    sys_palette_default(s, "①b-a 损坏对象", info["palette"])
    store_raw.upload_raw(s.cmd, sys_per3_88(1, up_song), "settings", 0)
    s.ok("①b STORE RAW END settings 0 saved len=88（88B PER3，palette=1）")
    settings_expect(s, {"kind": "per3", "len": 88, "palette": 1, "dirty": 0, "side": side0},
                    "①b RAW 后 INFO（上传的字节 + 现有 side 随新副本）")
    s.cmd("STORE SONG INFO")
    s.expect(rf"^STORE SONG INFO kind=per3 len=88 side=\d count={up_want[0]} loop={up_want[1]}\r?$",
             f"①b RAW 后 STORE SONG INFO = 上传的歌曲 count={up_want[0]} loop={up_want[1]}")
    s.cmd("STORE SONG")
    s.expect(rf"^STORE SONG count={up_want[0]} loop={up_want[1]} dirty=0\r?$",
             "①b RAW 后 RAM 歌曲已重载（R15）：count/loop")
    for i, (sc, bars) in sorted(up_song["entry"].items()):
        s.expect(rf"^SONG {i} scene={sc} bars={bars}\r?$", f"①b RAW 后 RAM 歌曲条目 {i}（R15）")
    hash1 = store_hash(s, "STORE PROJ HASH 0", r"^PROJ 0 HASH=([0-9A-F]{8})\r?$", "①b RAW 后 HASH 0")
    (s.ok if hash1 == hash0 else s.fail)(
        f"①b 工程槽 A 的 RAM 缓存不受 RAW settings 影响：HASH 0 {hash1:08X}（期望 {hash0:08X}）")
    s.cmd("STORE SONG SAVE")
    m = store_expect(s, r"^STORE SONG SAVED len=(\d+) side=([01])\r?$", "①b RAW 之后 STORE SONG SAVE")
    (s.ok if int(m.group(1)) >= 1552 else s.fail)(
        f"①b 保存把 88B 补成 canonical：len={m.group(1)}（≥ 1,552）")
    s.cmd("STORE SONG INFO")
    s.expect(rf"^STORE SONG INFO kind=per3 len=\d+ side=\d count={up_want[0]} loop={up_want[1]}\r?$",
             "①b 随后的保存写的是已重载的歌（不是上传前的旧 RAM）")

    s.ser.note("收口：槽 A 先回起点状态，再恢复 palette/歌曲顺序 + SAVE；AUTO ON")
    if created_slot0:
        proj_erase(s, 0, "收口 先擦回起点为空的槽 A（避免 arr_drop_scene 截断待恢复歌曲）")
    song_restore = " ".join(f"{song0['entry'][i][0]}:{song0['entry'][i][1]}" for i in range(song0["count"]))
    store_cmd(s, f"STORE SONG SET {song0['count']} {song0['loop']} {song_restore}",
              rf"^STORE SONG SET count={song0['count']} loop={song0['loop']} ", "收口 恢复起点歌曲顺序")
    settings_set(s, "palette", base["palette"], label="收口 SET palette")
    len_restored = settings_save(s, "收口 SAVE（歌曲 + settings 同一次提交）")
    settings_expect(s, {"palette": base["palette"], "dirty": 0, "len": len_restored}, "收口后 INFO")
    (s.ok if len_restored >= 1552 else s.fail)(f"收口后对象 len={len_restored}（≥ 1,552）")
    s.cmd("STORE SONG")
    s.expect(rf"^STORE SONG count={song0['count']} loop={song0['loop']} dirty=0\r?$",
             "收口后 STORE SONG（dirty=0）")
    for i in range(song0["count"]):
        scene, bars = song0["entry"][i]
        s.expect(rf"^SONG {i} scene={scene} bars={bars}\r?$", f"收口后 SONG {i}")

    # ---------- ② SYSTEM 页 / SYS 两页组 / 8 组签（SYS = 第 8 张，组表派生；5B-3 起组内多了 DEVICE） ----------
    s.ser.note("② SYSTEM 页：UI system / UI MEM / UI TAB sys / UI SUB 0·2 / 截屏")
    settings_set(s, "palette", 4, label="② 归一 MONO（组签像素锚点）")
    settings_save(s, "② 归一 SAVE")
    s.cmd("UI system")
    s.expect(r"^UI page=system \(14\)\r?$", "② UI system → SYSTEM(14)")
    mem = param_mem(s)
    grp = mem["groups"].get("SYS", {})
    (s.ok if grp.get("built") == 1 and grp.get("sum_est") == 10240 + DEVICE_EST else s.fail)(
        f"② GROUP SYS built={grp.get('built')} sum_est={grp.get('sum_est')}（期望 1 / {10240 + DEVICE_EST:,}）")
    (s.ok if 0 < grp.get("build_ms", 0) <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"② GROUP SYS build_ms={grp.get('build_ms')}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}）")
    state, est, delta = mem["pages"].get(14, ("?", 0, 0))
    (s.ok if state == "built" and est == 10240 and 0 < delta <= est else s.fail)(
        f"② SYSTEM state={state} est={est} delta={delta}（期望 built / 10,240 / 0<delta≤est）")
    s.cmd("UI TAB sys")
    s.expect(r"^UI TAB SYS page=system \(14\)\r?$", "② UI TAB sys")
    s.cmd("UI SUB 0")
    s.expect(r"^UI SUB 0 page=system \(14\)\r?$", "② SYS 两页组：UI SUB 0 = SYSTEM（子行非空）")
    s.cmd("UI SUB 2")
    s.expect(r"^UI ERR sub 2\r?$", "② SYS 两页组：UI SUB 2 越界回 ERR（成员只有 SYSTEM/DEVICE）")
    img = s.capture("system")
    sys_gi = UI_GROUP_NAMES.index("SYS")
    s.probe_region(img, f"② 第 {sys_gi + 1} 张组签（SYS）高亮", group_tab_box(sys_gi), C_YELLOW, 16, 500)
    # ABOUT：SYSTEM 节下的版本行（page_system.c：label (24,454) 700×48、UI_TEXT_DIM 16pt，
    # 两行 "APP <esp_app_desc.version>" / "SLOOP 2.8.5 (bac9c05)"）。屏幕绝对 y = 72+454=526。
    # 像素只能证明「两行都渲染出暗色文字、文字不越过 label 盒」；与启动日志版本号同源
    # （esp_app_get_description），这里按行 1 的文字宽度与版本串长度的量级对照。
    ver_box = (24, 72 + 454, 24 + 700, 72 + 454 + 48)
    n1 = count_region(img, (ver_box[0], ver_box[1], ver_box[2], ver_box[1] + 22), C_TEXT_DIM, 16)
    n2 = count_region(img, (ver_box[0], ver_box[1] + 22, ver_box[2], ver_box[3]), C_TEXT_DIM, 16)
    (s.ok if n1 >= 120 else s.fail)(
        f"② 版本行第 1 行（APP <version>）暗色文字像素 {n1}（≥120）")
    (s.ok if n2 >= 120 else s.fail)(
        f"② 版本行第 2 行（SLOOP 2.8.5 (bac9c05)）暗色文字像素 {n2}（≥120）")
    spill = count_region(img, (ver_box[2], ver_box[1], 1100, ver_box[3]), C_TEXT_DIM, 16)
    (s.ok if spill == 0 else s.fail)(
        f"② 版本行文字不越出 label 盒（x≥724 的暗色像素 {spill}，期望 0）")
    px = img.load()
    xs = [x for y in range(ver_box[1], ver_box[1] + 22) for x in range(ver_box[0], ver_box[2])
          if max(abs(px[x, y][0] - C_TEXT_DIM[0]), abs(px[x, y][1] - C_TEXT_DIM[1]),
                 abs(px[x, y][2] - C_TEXT_DIM[2])) <= 16]
    w1 = (max(xs) - min(xs) + 1) if xs else 0
    # 16pt 等宽量级 ≈16px/字符："APP " + 7 位短哈希 ≈176px（实测 176）；带 -dirty ≈250
    (s.ok if 100 <= w1 <= 420 else s.fail)(
        f"② 版本行第 1 行文字宽度 {w1}px（与 App version={boot_ver!r} 的长度量级一致；100..420）")
    s.ser.note(f"ABOUT 版本行：App version={boot_ver!r}（启动日志）；第 1 行文字 x "
               f"{min(xs) if xs else '-'}..{max(xs) if xs else '-'}（{w1}px），第 2 行像素 {n2}")

    # ---------- ③ TAP / 键盘 / 走带中平台写 ----------
    s.ser.note("③ SYSTEM 行编辑：COLOR/ZOOM/BRIGHT/LIGHTS/VOLUME/OUTPUT/LOWCUT/RESO + 键盘")
    ensure_stopped(s)
    settings_set(s, "palette", 4, label="③ 归一 palette=MONO")
    settings_set(s, "theme_on", 1, label="③ 归一到 THEME 档（下一档才是 GREEN）")
    settings_set(s, "zoom", 0, label="③ 归一 ZOOM OFF")
    settings_set(s, "lights", 0, label="③ 归一 LIGHTS OFF")
    settings_set(s, "lowcut", 0, label="③ 归一 LOWCUT OFF")
    settings_set(s, "reso", 0, label="③ 归一 RESO OFF")
    s.cmd("DISP BRIGHT 100")
    s.expect(r"^DISP BRIGHT applied=100\r?$", "③ 归一 BRIGHT 100")
    s.cmd("AUD VOL 70")
    s.expect(r"^AUD VOL applied=70\r?$", "③ 归一 VOLUME 70")
    s.cmd("AUD OUT speaker")
    s.expect(r"^AUD OUT applied=speaker\r?$", "③ 归一 OUTPUT speaker")
    s.cmd("UI system")
    s.expect(r"^UI page=system \(14\)\r?$", "③ UI system")

    palette_rgb = ((120, 255, 148), (255, 164, 40), (140, 220, 255),
                   (255, 108, 92), C_YELLOW)
    palette_names = ("GREEN", "AMBER", "CYAN", "RED", "MONO")
    mono_accent = None
    for palette in range(5):
        sys_tap(s, 0, 1)
        s.expect(rf"-> SYS COLOR value={palette_names[palette]} status=\"OK\"",
                 f"③ COLOR + → {palette_names[palette]}")
        settings_expect(s, {"palette": palette, "theme_on": 0}, f"③ COLOR {palette_names[palette]} INFO")
        img = s.capture(f"color-{palette_names[palette].lower()}")
        s.probe(img, f"③ {palette_names[palette]} accent", *C_TAB_SYS, palette_rgb[palette])
        if palette == 4:
            mono_accent = img.getpixel(C_TAB_SYS)
        if palette == 2:
            s.cmd("UI mixer")
            s.expect(r"^UI page=mixer \(1\)\r?$", "③ CYAN 兄弟页 UI mixer")
            img = s.capture("mixer-cyan")
            s.probe(img, "③ MIXER 兄弟页采用 CYAN accent", *C_TAB_MIXER, palette_rgb[palette])
            s.cmd("UI system")
            s.expect(r"^UI page=system \(14\)\r?$", "③ 回 SYSTEM")

    theme = settings_info(s)
    if theme["theme_valid"]:
        sys_tap(s, 0, 1)
        s.expect(rf"-> SYS COLOR value={re.escape(theme['theme'])} status=\"OK\"",
                 "③ COLOR 第 6 档 = side theme")
        settings_expect(s, {"palette": 4, "theme_on": 1}, "③ THEME_ON=1 且 palette 保持 MONO")
        img = s.capture("color-theme")
        (s.ok if img.getpixel(C_TAB_SYS) != mono_accent else s.fail)(
            "③ THEME accent 与 MONO 不同")
        sys_tap(s, 0, 1)
        s.expect(r"-> SYS COLOR value=GREEN status=\"OK\"",
                 "③ THEME→GREEN：先 THEME_ON=0 再 PALETTE=0")
        settings_expect(s, {"palette": 0, "theme_on": 0}, "③ 回内置 palette")

    sys_tap(s, 2, -1)
    s.expect(r"-> SYS BRIGHT value=90 status=\"OK\"", "③ BRIGHT − → 90")
    sys_tap(s, 2, -1)
    s.expect(r"-> SYS BRIGHT value=80 status=\"OK\"", "③ BRIGHT − → 80")
    s.cmd("DISP BRIGHT")
    s.expect(r"^DISP BRIGHT applied=80\r?$", "③ DISP BRIGHT 读回 80")
    s.cmd("STATE SNAP")
    s.expect_int(r"sys_bright=(\d+)", 80, "③ STATE sys_bright")
    s.expect_int(r"set_nvs=(\d+)", 1, "③ BRIGHT 置 NVS dirty")

    sys_tap(s, 4, 1)
    s.expect(r"-> SYS VOLUME value=75 status=\"OK\"", "③ VOLUME + → 75")
    s.cmd("AUD VOL")
    s.expect(r"^AUD VOL applied=75\r?$", "③ AUD VOL 读回 75")

    sys_tap(s, 3, 1)
    s.expect(r"-> SYS LIGHTS value=1 status=\"OK\"", "③ LIGHTS + → LOW")
    time.sleep(0.1)
    s.cmd("KBD RGB")
    s.expect(r"^KBD RGB applied=low\r?$", "③ LIGHTS 经 30ms UI 拍驱动 KBD RGB low")

    sys_tap(s, 5, 1)
    s.expect(r"-> SYS OUTPUT value=0 status=\"N/A\"", "③ OUTPUT headphone 不支持：N/A")
    s.cmd("STATE SNAP")
    s.expect_int(r"sys_out=(\d+)", 0, "③ OUTPUT 失败后 sys.out 不变")

    sys_tap(s, 6)
    s.expect(r"-> SYS LOWCUT value=ON status=\"OK\"", "③ LOWCUT chip ON")
    settings_expect(s, {"lowcut": 1}, "③ LOWCUT INFO")
    for reso in (1, 2, 3):
        sys_tap(s, 7, 1)
        s.expect(rf"-> SYS RESO value={reso} status=\"OK\"", f"③ RESO + → {reso}")
    settings_expect(s, {"reso": 3}, "③ RESO INFO")

    sys_tap(s, 1)
    s.expect(r"-> SYS ZOOM value=ON status=\"OK\"", "③ ZOOM chip ON")
    sys_key(s, 0x4B)  # ↓：ZOOM → BRIGHT
    sys_key(s, 0x3B)  # ↑：BRIGHT → ZOOM
    sys_key(s, 0x3D)  # ENTER：ZOOM toggle
    settings_expect(s, {"zoom": 0}, "③ 键盘焦点环 + ENTER 将 ZOOM 切回 OFF")
    sys_tap(s, 7, 1)  # 焦点落到 RESO，3→4
    sys_key(s, 0x4A)  # ←：4→3
    settings_expect(s, {"reso": 3}, "③ 键盘 ← 调 RESO")
    sys_key(s, 0x3D)  # ENTER：3→4
    sys_key(s, 0x4A)  # ←：回 3
    settings_expect(s, {"reso": 3}, "③ 键盘 ENTER/← 往返")

    s.ser.note("③ 走带中平台写：LIVE PLAY + 20 次亮度交替，xrun 增量必须为 0")
    s.cmd("UI live")
    s.cmd("TAP %d %d" % LIVE_PLAY)
    s.expect(r"-> LIVE play value=1", "③ PLAY")
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d+)", 1, "③ 走带中 playing=1")
    s.cmd("ENG PERF")
    xrun0 = s.snap_int(r"xrun=(\d+)")
    for i in range(20):
        value = 90 if i % 2 == 0 else 80
        s.cmd(f"DISP BRIGHT {value}")
        s.expect(rf"^DISP BRIGHT applied={value}\r?$", f"③ 播放中 DISP BRIGHT {value}")
    s.cmd("ENG PERF")
    s.expect_int(r"xrun=(\d+)", xrun0, "③ 20 次播放中亮度写 xrun 增量 0")
    s.cmd("STATE SNAP")
    s.expect_int(r"set_nvs=(\d+)", 1, "③ 播放中 NVS dirty 持续置位")
    s.cmd("TAP %d %d" % LIVE_STOP)
    s.expect(r"-> LIVE stop", "③ STOP")
    sys_wait_nvs(s, 0, "③ 停止后静默窗口提交 NVS")
    s.cmd("UI system")

    # ---------- ④ settings/NVS 延迟写与硬复位保持；REC 三项 ----------
    s.ser.note("④ 持久化：settings dirty 窗口、side 不变、硬复位、REC CONFIG")
    ensure_stopped(s)
    s.cmd("STORE SONG INFO")
    side0 = s.snap_int(r"side=(\d+)")
    settings_set(s, "palette", 3, label="④ SET palette=RED")
    settings_expect(s, {"palette": 3, "dirty": 1}, "④ 改值后即时 INFO")
    sys_wait_settings_dirty(s, 0, "④ 停止+空闲窗口落盘 settings")
    s.cmd("STORE SONG INFO")
    s.expect_int(r"side=(\d+)", side0, "④ settings 保存不改变 side")
    expected = settings_info(s)
    s.reboot()
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "④ 复位后 AUTO OFF")
    settings_expect(s, {k: expected[k] for k in
                        ("palette", "lowcut", "zoom", "lights", "theme_on", "reso", "dirty")},
                    "④ 硬复位保持 settings")
    s.cmd("DISP BRIGHT")
    s.expect(r"^DISP BRIGHT applied=80\r?$", "④ 硬复位保持 NVS bright=80")
    s.cmd("AUD VOL")
    s.expect(r"^AUD VOL applied=75\r?$", "④ 硬复位保持 NVS vol=75")

    s.cmd("SEQ REC CONFIG 1 1 1")
    s.expect(r"quant=off tempo=tempo count=count", "④ REC CONFIG 1 1 1 即时生效")
    settings_expect(s, {"rec_tempo": 1, "rec_count": 1, "rec_quant": 1, "dirty": 1},
                    "④ REC 三项置 settings dirty")
    sys_wait_settings_dirty(s, 0, "④ REC 三项过静默窗口落盘")
    s.reboot()
    store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "④ REC 复位后 AUTO OFF")
    s.cmd("SEQ REC")
    s.expect(r"quant=off tempo=tempo count=count", "④ 硬复位保持 REC quant/tempo/count")
    settings_expect(s, {"rec_tempo": 1, "rec_count": 1, "rec_quant": 1}, "④ REC settings INFO")

    # ---------- ⑤ lowcut=1 / reso=6 下完整 golden 自检 ----------
    s.ser.note("⑤ golden：lowcut=1 reso=6，自检运行期归零、结束后按 settings 重载")
    settings_set(s, "lowcut", 1, label="⑤ SET lowcut=1")
    settings_set(s, "reso", 6, label="⑤ SET reso=6")
    settings_save(s, "⑤ 自检前 SAVE")
    sys_device_selftest(s)
    settings_expect(s, {"lowcut": 1, "reso": 6}, "⑤ 自检后 settings 保持")
    # sys_device_selftest 已硬复位，后续池与 chip 门禁不继承自检后的设备状态（原 DI-26 的堆泄漏
    # 已修，复位只为干净基线）。

    # ---------- ⑥ SEQ↔SYS 有序对过渡峰值 ----------
    s.ser.note("⑥ 有序对：SEQ 两页全建（SEQ+LIVE）→SYS、SYS→LIVE，构建后池剩余 ≥4,096")
    s.cmd("UI live")
    s.expect(r"^UI page=live \(21\)\r?$", "⑥ UI live（SEQ 全建）")
    s.cmd("UI seq")
    s.expect(r"^UI page=seq \(20\)\r?$", "⑥ UI seq（SEQ 两页全建）")
    s.cmd("UI system")
    s.expect(r"^UI page=system \(14\)\r?$", "⑥ SEQ→SYSTEM")
    m = re.search(r"页面构建 page=SYSTEM\(14\) 池增量=(\d+)B 预算=(\d+)B 池剩余=(\d+)B", s.last)
    if m is None:
        s.fail("⑥ SEQ→SYS 构建日志缺 SYSTEM 池剩余")
    else:
        (s.ok if int(m.group(3)) >= 4096 else s.fail)(
            f"⑥ SEQ→SYS 过渡池剩余={m.group(3)}B（≥4,096）")
    mem = param_mem(s)
    (s.ok if mem["groups"]["SEQ"]["sum_est"] == SEQ_SUM_EST else s.fail)(
        f"⑥ GROUP SEQ sum_est={mem['groups']['SEQ']['sum_est']}（期望 {SEQ_SUM_EST:,}）")
    s.cmd("UI live")
    s.expect(r"^UI page=live \(21\)\r?$", "⑥ SYS→LIVE")
    m = re.search(r"页面构建 page=LIVE\(21\) 池增量=(\d+)B 预算=(\d+)B 池剩余=(\d+)B", s.last)
    if m is None:
        s.fail("⑥ SYS→LIVE 构建日志缺 LIVE 池剩余")
    else:
        (s.ok if int(m.group(3)) >= 4096 else s.fail)(
            f"⑥ SYS→LIVE 过渡池剩余={m.group(3)}B（≥4,096）")

    # ---------- ⑦ 收口 ----------
    s.ser.note("⑦ 收口：palette 4 / zoom 0 / lights 0 / lowcut 0 / reso 0 / bright 100 / vol 70")
    ensure_stopped(s)
    for field, value in (("palette", 4), ("zoom", 0), ("lights", 0),
                         ("lowcut", 0), ("reso", 0), ("theme_on", 0)):
        settings_set(s, field, value, label=f"⑦ SET {field}={value}")
    s.cmd("DISP BRIGHT 100")
    s.expect(r"^DISP BRIGHT applied=100\r?$", "⑦ BRIGHT 100")
    s.cmd("AUD VOL 70")
    s.expect(r"^AUD VOL applied=70\r?$", "⑦ VOLUME 70")
    s.cmd("AUD OUT speaker")
    s.expect(r"^AUD OUT applied=speaker\r?$", "⑦ OUTPUT speaker")
    s.cmd("SEQ REC CONFIG 0 0 0")
    s.expect(r"quant=on tempo=free count=note", "⑦ REC 配置回默认")
    settings_save(s, "⑦ STORE SETTINGS SAVE（含 NVS flush）")
    settings_expect(s, {"palette": 4, "zoom": 0, "lights": 0, "lowcut": 0,
                        "reso": 0, "theme_on": 0, "dirty": 0}, "⑦ 收口 INFO")
    s.cmd("STATE SNAP")
    s.expect_int(r"set_nvs=(\d+)", 0, "⑦ NVS dirty 已清")
    s.cmd("STORE AUTO ON")
    s.expect(r"^STORE AUTO on", "⑦ STORE AUTO ON（恢复默认）")

    # ---------- ⑧ SELFTEST chip：每 boot 一次，独立 worker 停流/恢复 ----------
    # ⑤ 已跑过一次全量 console 自检；先复位取干净基线，再测产品 chip。
    s.ser.note("⑧ SELFTEST chip：SYS SELFTEST ARM → 播放守卫 → 未落盘编辑+设置 → 完整 worker（先落盘）"
               " → 工作工程/设置/流/AUTO 恢复 → PERF")
    s.reboot()
    ensure_stopped(s)
    # R8 的「每 boot 一次」标记在 .noinit，跨 esptool 硬复位存活；R25 的诊断注入清掉它与结果
    # 缓存，chip 才走完整 worker 路径（否则下面只会得到 RESET FIRST + 上一轮的缓存结果）。
    s.cmd("SYS SELFTEST ARM")
    s.expect(r"^SYS SELFTEST ARMED\r?$", "⑧ SYS SELFTEST ARM（R25：清每 boot 一次标记与结果缓存）")
    s.cmd("UI system")
    s.expect(r"^UI page=system \(14\)\r?$", "⑧ UI system")
    auto = autosave_fields(s)
    if auto["on"] == 0:
        store_cmd(s, "STORE AUTO ON", r"^STORE AUTO on\r?$", "⑧ 准备 autosave：AUTO ON")
        auto = autosave_fields(s)
    autosave_bump_bpm(s, 120)
    autosave_wait_writes(s, auto["writes"] + 1, 25.0,
                         "⑧ 先落一份当前工作工程（worker 的 resume 来源）")

    seq_play(s, "⑧ 走带中守卫前提")
    s.cmd("UI system")
    s.expect(r"^UI page=system \(14\)\r?$", "⑧ 回 SYSTEM")
    sys_tap(s, 8)
    s.expect(r"-> SYS SELFTEST status=\"STOP FIRST\"", "⑧ 播放中 chip 预热（建立状态文本路径）")
    s.cmd("ENG MEM")
    mem_before = s.snap_int(r"internal_free=(\d+)")
    mem_min_before = s.snap_int(r"internal_min=(\d+)")
    sys_tap(s, 8)
    s.expect(r"-> SYS SELFTEST status=\"STOP FIRST\"", "⑧ 播放中 chip → STOP FIRST")
    s.cmd("ENG MEM")
    mem_after = s.snap_int(r"internal_free=(\d+)")
    mem_min_after = s.snap_int(r"internal_min=(\d+)")
    # 启动自检会建一个 5,632B 栈的 worker：free 与 min 都掉 >5KB 并持续到自检结束——free 的
    # ≤64B 门限已经能判。`internal_min` 是自启动以来的低水位，只在**一次瞬时分配把 free 压到
    # 旧低水位以下**时才移动：那需要 ≈ free − min（本机 ≈3.8KB）的瞬时分配，越过后新低水位
    # 只比旧的低「超出量」。所以 min 的下移量本身很小（首跑实测下移 44B，超出量的来源未定位）
    # 与是否启动 worker 无关；对 min 用与 free 同一 64B 噪声门限是安全的，不要求逐字节不变。
    (s.ok if abs(mem_after - mem_before) <= 64 and mem_min_after >= mem_min_before - 64
     else s.fail)(
        f"⑧ STOP FIRST 未启动自检（free {mem_before}→{mem_after}，噪声 ≤64B；"
        f"min {mem_min_before}→{mem_min_after}，下移 ≤64B）")
    s.cmd("ENG AUDIO")
    s.expect_int(r"streaming=(\d+)", 1, "⑧ STOP FIRST 后音频仍 ON")
    s.cmd("STATE SNAP")
    s.expect_int(r"selftest_req=(\d+)", 0, "⑧ STOP FIRST 未发 CMD_SELFTEST_RUN")
    ensure_stopped(s)
    # 终审 I1：chip 之前刻意**不等**落盘——改 BPM（工作工程，autosave 的 20s gap 未到）与 RESO
    # （settings 的 1.5s/5s 延迟写窗口未到），随后立刻点 chip。没有 worker 的自检前落盘，
    # 自检的 restore 会把这两处都丢掉（BPM 回到上一次 autosave、RESO 回到 0）。
    autosave_bump_bpm(s, 124)
    settings_set(s, "reso", 7, label="⑧ 自检前未落盘 RESO=7")
    st0 = autosave_fields(s)
    (s.ok if st0["writes"] == auto["writes"] + 1 else s.fail)(
        f"⑧ chip 前 autosave_writes={st0['writes']}（期望仍 {auto['writes'] + 1}：编辑尚未自动存档）")
    settings_expect(s, {"reso": 7, "dirty": 1}, "⑧ chip 前设置仍 dirty（延迟写窗口未到）")
    hash_before = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                             "⑧ 自检前 LIVEHASH（含未存档的 BPM）")
    (s.ok if hash_before != st0["hash"] else s.fail)(
        f"⑧ 判别力：LIVEHASH {hash_before:08X} != autosave_hash {st0['hash']:08X}")
    s.cmd("UI system")
    sys_tap(s, 8)
    chip_ran = "RESET FIRST" not in s.last
    if chip_ran:
        s.expect(r"-> SYS SELFTEST status=\"SELFTEST RUNNING\"", "⑧ 停止后 chip 只入队")
        s.cmd("SYS SELFTEST ARM")
        s.expect(r"^SYS SELFTEST ARM ERR busy\r?$", "⑧ 自检进行中 ARM 被拒（busy）")
        sys_wait_selftest(s)
        s.cmd("STORE STATS")
        s.expect(r"^STORE STATS .*autosave=1 ", "⑧ worker 结束后 STORE AUTO 回 on")
        hash_after = store_hash(s, "STORE LIVEHASH", r"^LIVEHASH " + STORE_HASH8,
                                "⑧ 自检后 LIVEHASH")
        (s.ok if hash_after == hash_before else s.fail)(
            f"⑧ 工作工程恢复：LIVEHASH {hash_after:08X} == 自检前 {hash_before:08X}")
        st1 = autosave_fields(s)
        (s.ok if st1["hash"] == hash_after else s.fail)(
            f"⑧ 未存档的编辑已由 worker 落盘：autosave_hash {st1['hash']:08X} == LIVEHASH（I1）")
        (s.ok if store_bpm_settled(s, 124, 3.0) else s.fail)(
            "⑧ 自检前未存档的 BPM 编辑保持（STATE SNAP bpm=124）")
        s.cmd("ENG AUDIO")
        s.expect_int(r"streaming=(\d+)", 1, "⑧ worker 恢复流式")
        sys_perf_healthy(s, "⑧ worker 恢复流式后音频")
        # settings：worker 自检前落盘 + 收尾 reload ⇒ chip 之前**没保存**的 RESO 原值回来、dirty 清。
        settings_expect(s, {"reso": 7, "dirty": 0}, "⑧ 自检后 settings（chip 前未保存的 RESO 保持）")
        autosave_bump_bpm(s, 120)  # ⑨ 的工作工程回到 120（下一次 autosave 窗口自会落盘）
    else:
        s.fail("⑧ ARM 之后 chip 仍回 RESET FIRST：worker 全路径未执行")
    # 离开/重返不得再次清 R8 标记；PASS 或此前的 PASS 缓存都在重建后显示。
    s.cmd("UI seq")
    s.expect(r"^UI page=seq \(20\)\r?$", "⑧ 自检后离开 SYSTEM")
    s.cmd("UI system")
    s.expect(r"^UI page=system \(14\)\r?$", "⑧ 自检后重返 SYSTEM")
    img = s.capture("selftest-pass")
    (s.ok if img.size == (1280, 720) and img.mode == "RGB" else s.fail)(
        f"⑧ SELFTEST PASS PNG 解码 size={img.size} mode={img.mode}（期望 1280×720 RGB）")
    s.probe_region(img, "⑧ SELFTEST PASS 状态行（accent）", (24, 672, 700, 712),
                   C_YELLOW, 16, 40)
    sys_tap(s, 8)
    s.expect(r"-> SYS SELFTEST status=\"RESET FIRST\"", "⑧ 第二次 chip → RESET FIRST")

    # ---------- ⑨ RAW settings + SIDE theme：写后/复位/STORE TEST ----------
    s.ser.note("⑨ RAW settings + SIDE：palette=3、THM2 theme、COLOR THEME、复位与 STORE TEST")
    ensure_stopped(s)
    s.cmd("STATE SNAP")
    s.expect_int(r"playing=(\d+)", 0, "⑨ RAW settings 上传前走带已停")
    if chip_ran:
        s.expect_int(r"selftest_done=(\d+)", 1, "⑨ RAW settings 上传前 SELFTEST 已收尾")
    theme_name = "P4E7"
    per3 = settings_fixtures.build_per3()
    side = settings_fixtures.build_side(theme_name)
    settings_fixtures.validate(per3, side, theme_name)
    store_raw.upload_raw(s.cmd, per3, "settings", 0)
    s.ok("⑨ STORE RAW END settings 0 saved len=88")
    store_cmd(s, "STORE RAW SIDE 00", r"^STORE ERR invalid\r?$", "⑨ SIDE 短记录 → invalid")
    store_cmd(s, "STORE RAW SIDE " + "G" * 160, r"^STORE ERR invalid\r?$",
              "⑨ SIDE 非 hex → invalid")
    store_raw.upload_side(s.cmd, side)
    s.ok("⑨ STORE RAW SIDE saved len=80")
    settings_expect(s, {"kind": "per3", "len": 88, "palette": 3, "theme": theme_name,
                        "theme_valid": 1, "theme_on": 0, "side": 1}, "⑨ RAW settings+SIDE 后 INFO")
    s.cmd("UI system")
    s.expect(r"^UI page=system \(14\)\r?$", "⑨ UI system（COLOR 有第 6 档）")
    sys_tap(s, 0, 1)
    s.expect(r"-> SYS COLOR value=MONO status=\"OK\"", "⑨ COLOR RED→MONO")
    sys_tap(s, 0, 1)
    s.expect(rf"-> SYS COLOR value={theme_name} status=\"OK\"", "⑨ COLOR MONO→THEME")
    settings_expect(s, {"palette": 4, "theme": theme_name, "theme_valid": 1, "theme_on": 1},
                    "⑨ 选中 THEME 后 INFO")
    img = s.capture("raw-theme")
    s.probe(img, "⑨ THEME accent == side.hi RGB565(0xF81F)", *C_TAB_SYS, (255, 0, 255))
    s.reboot()
    ensure_stopped(s)
    settings_expect(s, {"palette": 4, "theme": theme_name, "theme_valid": 1, "theme_on": 1,
                        "side": 1}, "⑨ 硬复位后 theme/palette 保持")
    s.cmd("UI system")
    img = s.capture("raw-theme-reset")
    s.probe(img, "⑨ 复位后 THEME accent 仍 == side.hi", *C_TAB_SYS, (255, 0, 255))
    store_cmd(s, "STORE TEST", r"^STORE TEST PASS 6/6\r?$", "⑨ STORE TEST PASS 6/6")
    settings_set(s, "theme_on", 0, label="⑨ 收口 THEME_ON=0")
    settings_set(s, "palette", 4, label="⑨ 收口 palette=MONO")
    settings_save(s, "⑨ 收口 SAVE（保留有效 side，回内置 MONO）")
    store_cmd(s, f"PARAM GLOBAL 0 {bpm0}", rf"^PARAM GLOBAL id=0 value={bpm0} applied={bpm0} ",
              "⑨ 收口 BPM 回入口")
    store_cmd(s, "STORE AUTO ON", r"^STORE AUTO on\r?$", "⑨ 收口 AUTO ON")


# ---------------------------------------------------------------- SOUND（5B-1 卡片仪表盘）---
# Sound 仪表盘（page_sound.c / sound_layout.h / page_sound_picker.c）的几何与成员表镜像：TAP 坐标、
# 像素探针与「期望存在性 / 锁定态」都由这里派生（与 seq_hdr_xy / param_knob_xy 同纪律：页面宏改了
# 先改这里，不写死数字）。槽级旋钮注入 `UI SOUND KNOB <flat> <press|drag> <dx> <dy>`：dx/dy 相对槽圆心，
# 环带 30..52px（SOUND_RING_MIN_R/MAX_R，比页级 `UI KNOB` 的 55..95 小一圈）；锚点角度 =
# lv_atan2(dy, dx)（LVGL 的整数反正切：轴点与 45° 对角点都是整度数），drag = 锚点值 + 角度差×值域/270。
SOUND_TAB = 72                                   # UI_TAB_BAR_H：页面区 → 屏幕坐标
SOUND_COL_W, SOUND_COL_GAP, SOUND_CARD_PAD, SOUND_TITLE_H = 616, 16, 12, 36
SOUND_CELL_W, SOUND_CELL_H = 140, 132
SOUND_RING_TOP, SOUND_KNOB_D = 12, 96            # 环外缘到槽矩形顶 / 旋钮直径
SOUND_RING_R = SOUND_KNOB_D // 2 - 4             # 环中心线半径 44
SOUND_RING_MIN_R, SOUND_RING_MAX_R = 30, 52      # 环带（SOUND_RING_MIN_R/MAX_R）
SOUND_CARD_GAP = 8
SOUND_VIEW_X, SOUND_VIEW_W, SOUND_VIEW_BOTTOM = 16, 1248, 644
SOUND_VIEW_Y, SOUND_VIEW_Y_BANK = 80, 128        # 视口顶（银行行隐藏 / 显示）
SOUND_SEL_X, SOUND_SEL_Y, SOUND_SEL_CELL_W = 960, 4, 76      # 选轨条（页面区 (960,4) 304×32，格宽 76）
SOUND_BTN_MINUS, SOUND_BTN_PLUS = (1096 + 40, SOUND_TAB + 40 + 20), (1184 + 40, SOUND_TAB + 40 + 20)
SOUND_PICK_X, SOUND_PICK_Y, SOUND_PICK_W, SOUND_PICK_H = 160, 120, 960, 440      # 选择器面板（页面区）
SOUND_PICK_LIST_X, SOUND_PICK_LIST_W, SOUND_PICK_ROW_H = 176, 928, 32
SOUND_PICK_LIST_Y_SYNTH, SOUND_PICK_LIST_Y_DRUM = 56, 24     # 列表顶（页面区相对；合成轨 = chip 行 8+40+8）
SOUND_PICK_CHIP_Y = SOUND_TAB + 120 + 8 + 20                 # chip 行中心（屏幕 y = 220）
SOUND_PICK_CHIP_X0, SOUND_PICK_CHIP_GAP = 176, 8
SOUND_PICK_CHIP_PAD, SOUND_PICK_CHIP_CHAR_W = 24, 11         # chip 宽 = 11px/字符 + 24
SOUND_NAME_ROW0, SOUND_NAME_ROW1 = (160, 92), (512, 92)      # 页眉 ENGINE/KIT 行、PRESET 行的名字区
# 13 卡成员数（sound_layout.c 的 SOUND_CARD_LIST）与鼓轨可编辑的轨道参数（TD 宏：(卡, 卡内槽)）
SOUND_CARD_TITLE = ("Global", "Master", "Envelope", "LFO", "Engine edit", "Voice", "FX", "Scale", "Arp",
                    "Pattern", "Drums", "MIDI", "Texture")
SOUND_CARD_SLOTS = (4, 5, 9, 11, 9, 9, 22, 7, 8, 4, 4, 10, 7)
SOUND_CARD_BASE = tuple(sum(SOUND_CARD_SLOTS[:c]) for c in range(len(SOUND_CARD_SLOTS)))
SOUND_FLAT_MAX = sum(SOUND_CARD_SLOTS)           # 成员表总数 = 109（扁平下标 0..108）
# 成员表（sound_layout.c 的 SOUND_CARD_LIST × param_ids.h 的 id）：扁平下标 → (作用域, 参数 id)。
# GS = 全局、TS/TD/TA = 轨道；描述符查询与 scope/id 回显核对都用它（ absent 槽的回显是 scope=- id=-）。
SOUND_SCOPE_TRACK, SOUND_SCOPE_GLOBAL = 0, 1
_G, _T = SOUND_SCOPE_GLOBAL, SOUND_SCOPE_TRACK


def _members():
    table, flat = [], 0
    for scope_ids in (
            ((_G, 0), (_G, 1), (_G, 2), (_G, 3)),                                   # Global
            ((_G, 27), (_G, 28), (_G, 29), (_G, 30), (_T, 50)),                      # Master
            tuple((_T, pid) for pid in (1, 2, 3, 4, 5, 6, 7, 8, 59)),               # Envelope
            tuple((_T, pid) for pid in (9, 10, 11, 12, 60, 61, 62, 13, 14, 15, 16)),  # LFO
            tuple((_T, 63 + k) for k in range(8)) + ((_T, 58),),                    # Engine edit（+ P_FTYPE）
            tuple((_T, pid) for pid in (0, 37, 38, 41, 42, 43, 44, 39, 40)),         # Voice
            tuple((_T, pid) for pid in (33, 34, 35, 36, 45, 46, 47, 48)) + ((_G, 49),)
            + tuple((_G, pid) for pid in (4, 5, 6, 7, 8, 9, 10, 11))
            + tuple((_T, pid) for pid in (53, 54, 55, 56, 57)),                      # FX
            tuple((_T, pid) for pid in (25, 26, 27, 49, 28, 51, 52)),               # Scale
            tuple((_T, pid) for pid in (17, 18, 19, 20, 21, 22, 23, 24)),            # Arp
            tuple((_T, pid) for pid in (29, 30, 31, 32)),                            # Pattern
            tuple((_G, pid) for pid in (24, 25, 26, 32)),                            # Drums
            tuple((_G, pid) for pid in (33, 34, 35, 24, 36, 44, 45, 46, 47, 48)),    # MIDI
            tuple((_G, pid) for pid in (37, 38, 39, 40, 41, 42, 43))):               # Texture
        table += list(scope_ids)
    assert list(SOUND_CARD_SLOTS) == [4, 5, 9, 11, 9, 9, 22, 7, 8, 4, 4, 10, 7]
    return {i: m for i, m in enumerate(table)}


SOUND_MEMBERS = _members()
assert len(SOUND_MEMBERS) == SOUND_FLAT_MAX == 109
del _G, _T, _members
SOUND_DRUM_EDITABLE = frozenset({(1, 4), (5, 0), (5, 7), (6, 4), (6, 5), (6, 6), (6, 7), (6, 17), (6, 18),
                                 (6, 19), (6, 20), (6, 21), (9, 0), (9, 1), (9, 2), (9, 3)})
assert len(SOUND_DRUM_EDITABLE) == 16
SOUND_FTYPE = (4, 8)                             # P_FTYPE：仅 ANALOG 合成轨出现（TA 宏）
SOUND_FLAT_FTYPE = SOUND_CARD_BASE[4] + 8        # = 37
SOUND_CARD_ENGINE, SOUND_CARD_PATTERN, SOUND_CARD_FX, SOUND_CARD_ENV = 4, 9, 6, 2
SOUND_SLOT_ATK = SOUND_CARD_BASE[SOUND_CARD_ENV]         # Envelope 卡首槽 = P_ATK（STATE SNAP 的 atk 字段）
SOUND_SLOT_SLEN = SOUND_CARD_BASE[SOUND_CARD_PATTERN]    # Pattern 卡首槽 = P_SLEN
SOUND_SLOT_ITYPE = SOUND_CARD_BASE[SOUND_CARD_FX] + 17   # FX 卡第 17 槽 = P_ITYPE（其后 4 槽随它改名）
SOUND_EST = 8704                                 # SOUND 页预算（= PARAM_EDIT_SUM_EST，不得抬）
SOUND_KEY_LEFT, SOUND_KEY_RIGHT, SOUND_KEY_UP, SOUND_KEY_DOWN = 0x4A, 0x4C, 0x3B, 0x4B
SOUND_KEY_ENTER, SOUND_KEY_ESC = 0x3D, 0x00
SOUND_PARAM_LOCKED = r"locked \(page or slot N/A\)"
# `STATE SNAP` 能直接对照的槽（参数投影行 / 全局行）；其余槽的真值走 `PARAM <id>` / `PARAM GLOBAL <id>`
SOUND_STATE_TRACK = {0: "level", 1: "atk", 2: "dec", 3: "sus", 4: "rel", 29: "slen", 40: "mute"}
SOUND_STATE_GLOBAL = {0: "bpm", 1: "swing"}
# 拖动选项（按下点, 拖动点, 角度差）：按下点 = 锚点方向（270° / 0°）；对角点 (±28,∓28) 的半径 39.6
# 仍在环带内。+90° 优先；值域太小（R<3 时 +90° 不足 1）或已在端点时依次换 −90° / 180° / −135° / ±45°
SOUND_DRAGS = (((0, -40), (40, 0), 90), ((0, -40), (-40, 0), -90), ((0, -40), (0, 40), 180),
               ((40, 0), (-28, -28), -135), ((0, -40), (28, -28), 45), ((0, -40), (-28, -28), -45))
RE_SOUND_SLOT = re.compile(r"UI SOUND SLOT card=(\d+) slot=(\d+) flat=(\d+) present=(\d) scope=(-|\d+) "
                           r"id=(-|\d+) label=\"([^\"]*)\" locked=(\d) value=(-?\d+) "
                           r"x=(-?\d+) y=(-?\d+) w=(-?\d+) h=(-?\d+)")
RE_ENG_DESC = re.compile(r"ENG DESC scope=(\w+) (?:track|engine)=(\d+) id=(\d+) label=\"([^\"]*)\" fmt=(\d+) "
                         r"min=(-?\d+) max=(-?\d+) def=(-?\d+) unit=\"[^\"]*\" enums=(\d+)")
RE_SOUND_FOCUS = re.compile(r'UI SOUND FOCUS flat=(\d+) card=(\d+) slot=(\d+) label="([^"]*)"')
RE_SOUND_STATS = re.compile(r"UI SOUND STATS cards=(\d+) slots=(\d+) scroll_max=(-?\d+) collapsed=0x([0-9A-F]{4})")
RE_SOUND_SCROLL = re.compile(r"UI SOUND SCROLL y=(-?\d+) max=(-?\d+)")
RE_SOUND_KNOB = re.compile(r"UI SOUND KNOB flat=(\d+) (press|drag) dx=(-?\d+) dy=(-?\d+) "
                           r"(?:value=(-?\d+)|ignored \((ring band|locked)\))")
RE_SOUND_PICK = re.compile(r"UI SOUND PICK open=1 row=(\d) engine=(\d+) highlight=(\d+) rows=(\d+)")
RE_SOUND_PICK_ROW = re.compile(r'UI SOUND PICK n=(\d+) text="([^"]*)" current=(\d) x=(-?\d+) y=(-?\d+) '
                               r"w=(-?\d+) h=(-?\d+)")
RE_SOUND_BUILD = re.compile(r"页面构建 page=SOUND\(6\) 池增量=(-?\d+)B 预算=(\d+)B 池剩余=(-?\d+)B 耗时=(\d+)ms")


def sound_place(collapsed: int):
    """sound_layout_place 的镜像：每卡 (列, 内容 y, 高) 与内容总高（内容坐标）。"""
    pos, bottom = [], [0, 0]
    for c, n in enumerate(SOUND_CARD_SLOTS):
        h = (SOUND_TITLE_H if collapsed >> c & 1
             else SOUND_TITLE_H + ((n + 3) // 4) * SOUND_CELL_H + SOUND_CARD_PAD)
        col = 1 if bottom[1] < bottom[0] else 0
        pos.append((col, bottom[col], h))
        bottom[col] += h + SOUND_CARD_GAP
    return pos, max(bottom) - SOUND_CARD_GAP


def sound_scroll_max(collapsed: int, bank: bool = False) -> int:
    _, height = sound_place(collapsed)
    return max(0, height - (SOUND_VIEW_BOTTOM - (SOUND_VIEW_Y_BANK if bank else SOUND_VIEW_Y)))


def sound_slot_rect(collapsed: int, scroll: int, card: int, slot: int) -> tuple:
    """槽矩形（屏幕绝对坐标，银行行隐藏）：与 `UI SOUND CARD n SLOT m` 的 x/y/w/h 同源比对。"""
    col, y, _ = sound_place(collapsed)[0][card]
    return (SOUND_VIEW_X + col * (SOUND_COL_W + SOUND_COL_GAP) + SOUND_CARD_PAD + slot % 4 * SOUND_CELL_W,
            SOUND_TAB + SOUND_VIEW_Y + y + SOUND_TITLE_H + (slot // 4) * SOUND_CELL_H - scroll,
            SOUND_CELL_W, SOUND_CELL_H)


def sound_card_rect(collapsed: int, scroll: int, card: int) -> tuple:
    """卡片矩形（屏幕绝对坐标，银行行隐藏）。"""
    col, y, h = sound_place(collapsed)[0][card]
    return (SOUND_VIEW_X + col * (SOUND_COL_W + SOUND_COL_GAP), SOUND_TAB + SOUND_VIEW_Y + y - scroll,
            SOUND_COL_W, h)


def sound_card_probe(collapsed: int, scroll: int, card: int) -> tuple:
    """卡片左内边距里的一点（x = 卡左 + 5，槽从 +12 起；折叠卡 = 标题行内）：卡片底 UI_PANEL。"""
    x, y, _, h = sound_card_rect(collapsed, scroll, card)
    return (x + 5, y + min(h - 12, 100))


def sound_gap_probe(collapsed: int, scroll: int, card: int) -> tuple:
    """卡片上方 8px 间隙的中点（卡片之间 / 折叠卡与下一张卡之间）：页面背景 UI_BG。"""
    x, y, _, _ = sound_card_rect(collapsed, scroll, card)
    return (x + 100, y - SOUND_CARD_GAP // 2)


def sound_slot_xy(rect: tuple) -> tuple:
    """槽圆心（屏幕绝对坐标）：x = 矩形中心，y = 矩形顶 + 12 + 48。"""
    return (rect[0] + rect[2] // 2, rect[1] + SOUND_RING_TOP + SOUND_KNOB_D // 2)


def sound_sel_xy(k: int) -> tuple:
    """选轨条第 k 格中心（避开居中的轨号字形：取格左缘 + 10）。"""
    return (SOUND_SEL_X + k * SOUND_SEL_CELL_W + 2 + 10, SOUND_TAB + SOUND_SEL_Y + 16)


def sound_sel_tap_xy(k: int) -> tuple:
    return (SOUND_SEL_X + k * SOUND_SEL_CELL_W + SOUND_SEL_CELL_W // 2, SOUND_TAB + SOUND_SEL_Y + 16)


def sound_chip_probe(names: tuple, e: int) -> tuple:
    """chip 内左上的一点（chip 左缘 + 24、顶 + 4：避开 10px 圆角与居中的字形）：chip 底色。"""
    return (sound_chip_xy(names, e)[0] - (SOUND_PICK_CHIP_CHAR_W * len(names[e]) + SOUND_PICK_CHIP_PAD) // 2
            + 24, SOUND_PICK_CHIP_Y - 16)


def sound_chip_xy(names: tuple, e: int) -> tuple:
    """选择器 chip 行第 e 个 chip 的中心（屏幕坐标；只用于前几个 chip——整行放得下、不滚动）。"""
    x = SOUND_PICK_CHIP_X0
    for name in names[:e]:
        x += SOUND_PICK_CHIP_CHAR_W * len(name) + SOUND_PICK_CHIP_PAD + SOUND_PICK_CHIP_GAP
    return (x + (SOUND_PICK_CHIP_CHAR_W * len(names[e]) + SOUND_PICK_CHIP_PAD) // 2, SOUND_PICK_CHIP_Y)


def knob_drag_expect(lo: int, hi: int, anchor: int, delta_deg: int) -> int:
    """knob_math.c 的 knob_drag_value：anchor + 角度差×值域/270（半值远离零取整、钳位到 [lo, hi]）。"""
    num = delta_deg * (hi - lo)
    dv = (num + 135) // 270 if num >= 0 else -((-num + 135) // 270)
    return max(lo, min(hi, anchor + dv))


def sound_slot(s: Session, card: int, slot: int) -> dict:
    s.cmd(f"UI SOUND CARD {card} SLOT {slot}")
    m = RE_SOUND_SLOT.search(s.last)
    if m is None:
        raise InjectError(f"UI SOUND CARD {card} SLOT {slot} 回显异常：{s.last.strip()[-160:]!r}")
    g = m.groups()
    return {"card": int(g[0]), "slot": int(g[1]), "flat": int(g[2]), "present": g[3] == "1",
            "scope": -1 if g[4] == "-" else int(g[4]), "id": -1 if g[5] == "-" else int(g[5]),
            "label": g[6], "locked": g[7] == "1", "value": int(g[8]),
            "rect": tuple(int(v) for v in g[9:13])}


def sound_flat(s: Session, flat: int) -> dict:
    """按扁平下标取槽（卡片 / 卡内槽由成员表换算）。"""
    card = max(c for c in range(len(SOUND_CARD_SLOTS)) if SOUND_CARD_BASE[c] <= flat)
    return sound_slot(s, card, flat - SOUND_CARD_BASE[card])


def sound_desc(s: Session, scope: int, pid: int, track: int = 0):
    """槽的描述符（与页面同一来源）：轨道参数走 `ENG DESC live <track> <id>`（随 ITYPE/ESYNC/引擎变），
    全局走 `ENG DESC global 0 <id>`；该上下文没有这个参数回 None。"""
    s.cmd(f"ENG DESC live {track} {pid}" if scope == SOUND_SCOPE_TRACK else f"ENG DESC global 0 {pid}")
    m = RE_ENG_DESC.search(s.last)
    if m is not None:
        return {"label": m.group(4), "min": int(m.group(6)), "max": int(m.group(7)), "enums": int(m.group(9))}
    if re.search(r"^ENG DESC ERR ", s.last, re.MULTILINE):
        return None
    raise InjectError(f"ENG DESC（scope={scope} id={pid}）回显异常：{s.last.strip()[-160:]!r}")


def sound_expect_present(card: int, slot: int, d, analog_synth: bool) -> bool:
    """页面解析存在性的规则（page_sound.c resolve_slots）：描述符取到、名称非空、值域不退化
    （min≠max 或有枚举），且引擎门槛满足（只有 P_FTYPE 要 ANALOG 合成轨）。"""
    return (d is not None and d["label"] != "" and (d["min"] != d["max"] or d["enums"] > 0)
            and (analog_synth or (card, slot) != SOUND_FTYPE))


def sound_truth(s: Session, scope: int, pid: int) -> tuple:
    """槽的引擎真值 (value, min, max)：`PARAM <id>`（选中轨）/ `PARAM GLOBAL <id>`（只读形式）。"""
    s.cmd(f"PARAM {pid}" if scope == SOUND_SCOPE_TRACK else f"PARAM GLOBAL {pid}")
    m = re.search(r"value=(-?\d+) min=(-?\d+) max=(-?\d+)", s.last)
    if m is None:
        raise InjectError(f"PARAM（scope={scope} id={pid}）回显异常：{s.last.strip()[-160:]!r}")
    return int(m.group(1)), int(m.group(2)), int(m.group(3))


def sound_truth_expect(s: Session, sl: dict, want: int, label: str) -> None:
    """真值核对：PARAM（引擎读回）；`STATE SNAP` 有对应字段的槽再核一次（投影真值）。"""
    got, _, _ = sound_truth(s, sl["scope"], sl["id"])
    (s.ok if got == want else s.fail)(f"{label}: PARAM 真值 {got}（期望 {want}）")
    line, field = (("param", SOUND_STATE_TRACK.get(sl["id"])) if sl["scope"] == SOUND_SCOPE_TRACK
                   else ("global", SOUND_STATE_GLOBAL.get(sl["id"])))
    if field is not None:
        s.cmd("STATE SNAP")
        m = re.search(rf"STATE SNAP {line} [^\r\n]*\b{field}=(-?\d+)", s.last)
        got_state = int(m.group(1)) if m else None
        (s.ok if got_state == want else s.fail)(f"{label}: STATE SNAP {field}={got_state}（期望 {want}）")


def sound_focus(s: Session, flat: int = None) -> dict:
    s.cmd("UI SOUND FOCUS" if flat is None else f"UI SOUND FOCUS {flat}")
    m = RE_SOUND_FOCUS.search(s.last)
    if m is None:
        raise InjectError(f"UI SOUND FOCUS 回显异常：{s.last.strip()[-160:]!r}")
    return {"flat": int(m.group(1)), "card": int(m.group(2)), "slot": int(m.group(3)), "label": m.group(4)}


def sound_stats(s: Session) -> dict:
    s.cmd("UI SOUND STATS")
    m = RE_SOUND_STATS.search(s.last)
    if m is None:
        raise InjectError(f"UI SOUND STATS 回显异常：{s.last.strip()[-160:]!r}")
    return {"cards": int(m.group(1)), "slots": int(m.group(2)), "scroll_max": int(m.group(3)),
            "collapsed": int(m.group(4), 16)}


def sound_scroll(s: Session, y: int = None) -> tuple:
    s.cmd("UI SOUND SCROLL" if y is None else f"UI SOUND SCROLL {y}")
    m = RE_SOUND_SCROLL.search(s.last)
    if m is None:
        raise InjectError(f"UI SOUND SCROLL 回显异常：{s.last.strip()[-160:]!r}")
    return int(m.group(1)), int(m.group(2))


def sound_knob(s: Session, flat: int, op: str, dx: int, dy: int):
    """`UI SOUND KNOB`：返回 ("value", v) / ("ring band", None) / ("locked", None)。"""
    s.cmd(f"UI SOUND KNOB {flat} {op} {dx} {dy}")
    m = RE_SOUND_KNOB.search(s.last)
    if m is None or int(m.group(1)) != flat or m.group(2) != op:
        raise InjectError(f"UI SOUND KNOB {flat} {op} 回显异常：{s.last.strip()[-160:]!r}")
    return ("value", int(m.group(5))) if m.group(5) is not None else (m.group(6), None)


def sound_knob_ignored(s: Session, flat: int, op: str, dx: int, dy: int, why: str, label: str) -> None:
    kind, _ = sound_knob(s, flat, op, dx, dy)
    (s.ok if kind == why else s.fail)(
        f"{label}: UI SOUND KNOB {op} ({dx},{dy}) → {kind}（期望 {why}）")


def sound_keys(s: Session, codes, label: str) -> None:
    """一次按键序列（每个码 down + up 配对，一次批写）；断言 KEY 回显按序 2n 行。"""
    want = [(f"{c:02X}", ev) for c in codes for ev in ("down", "up")]
    s.cmd_batch([f"KEY 0x{c} {ev}" for c, ev in want])
    got = re.findall(r"KEY 0x([0-9A-F]{2}) (down|up) \S+ elapsed_us=\d+", s.last)
    (s.ok if got == want else s.fail)(f"{label}: KEY 回显 {len(got)}/{len(want)} 行、顺序"
                                      f"{'一致' if got == want else '不一致'}")


def sound_select(s: Session, track: int) -> None:
    """Ctrl+数字键选轨（SEL 层，与 MIXER 标题行 / 选轨条同一命令）并断言选中轨。"""
    key_with_layer(s, (KEY_SEL,), (track + 1,), 0x04, f"Ctrl+{track + 1} 选轨 {track}")
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", track, f"STATE SNAP selected_track={track}")


def sound_eng(s: Session, track: int) -> tuple:
    """`ENG SNAP` 里轨 track 的 (engine, preset)。"""
    s.cmd("ENG SNAP")
    m = re.search(rf"ENG SNAP trk k={track} engine=(\d+) preset=(\d+) ", s.last)
    if m is None:
        raise InjectError(f"ENG SNAP 缺少轨 {track} 行：{s.last.strip()[-160:]!r}")
    return int(m.group(1)), int(m.group(2))


def sound_read_vector(s: Session) -> dict:
    """选中轨的 71 个轨道参数真值（`PARAM <id>` 只读）；该轨上无描述符的 id 不进字典。"""
    out = {}
    for pid in range(ENG_PARAM_COUNT):
        s.cmd(f"PARAM {pid}")
        m = re.search(rf"PARAM track=\d+ id={pid} value=(-?\d+)", s.last)
        if m:
            out[pid] = int(m.group(1))
        elif not re.search(r"reason=invalid_id", s.last):
            raise InjectError(f"PARAM {pid} 回显异常：{s.last.strip()[-160:]!r}")
    return out


def sound_write_vector(s: Session, vec: dict, label: str) -> None:
    ids = sorted(vec)
    bad = []
    for i in range(0, len(ids), 14):            # PARAM BATCH ≤14 对（esp_console 的参数上限）
        chunk = ids[i:i + 14]
        s.cmd("PARAM BATCH " + " ".join(f"{pid} {vec[pid]}" for pid in chunk))
        got = {int(a): int(b) for a, b in re.findall(r" id=(\d+) value=-?\d+ applied=(-?\d+)", s.last)}
        bad += [pid for pid in chunk if got.get(pid) != vec[pid]]
    (s.ok if not bad else s.fail)(f"{label}: 参数向量回写 {len(ids) - len(bad)}/{len(ids)}"
                                  + ("" if not bad else f"；不符 {bad}"))


def sound_read_globals(s: Session) -> dict:
    out = {}
    for gid in range(50):                       # 上游 PROJ_NG = 50
        s.cmd(f"PARAM GLOBAL {gid}")
        m = re.search(rf"PARAM GLOBAL id={gid} value=(-?\d+)", s.last)
        if m:
            out[gid] = int(m.group(1))
    return out


def sound_kit(s: Session) -> int:
    """鼓轨的 kit（选中轨须是 3）。"""
    s.cmd("PARAM 63")
    m = re.search(r"PARAM track=3 id=63 value=(-?\d+)", s.last)
    if m is None:
        raise InjectError(f"鼓轨 PARAM 63（KIT）回显异常：{s.last.strip()[-160:]!r}")
    return int(m.group(1))


def sound_expand_all(s: Session, label: str) -> None:
    for card in range(len(SOUND_CARD_SLOTS)):
        if sound_stats(s)["collapsed"] >> card & 1:
            s.cmd(f"UI SOUND CARDTOGGLE {card}")
    st = sound_stats(s)
    (s.ok if st["collapsed"] == 0 else s.fail)(f"{label}: 全部卡片展开 collapsed=0x{st['collapsed']:04X}")


def sound_drag_to(s: Session, sl: dict, target: int, label: str) -> None:
    """按下并拖到使槽值 == target 的方向（按下点 = 新锚点 = 当前值）；没有这样的方向时改用
    `PARAM <id> <target>`（console 写，同一状态层命令）并在回显里核对 applied。"""
    cur, lo, hi = sound_truth(s, sl["scope"], sl["id"])
    if cur == target:
        return
    for press, drag, deg in SOUND_DRAGS:
        if knob_drag_expect(lo, hi, cur, deg) == target:
            kind, got = sound_knob(s, sl["flat"], "press", *press)
            (s.ok if kind == "value" and got == cur else s.fail)(
                f"{label}: KNOB press {press} → {kind} {got}（期望 value {cur}）")
            kind, got = sound_knob(s, sl["flat"], "drag", *drag)
            (s.ok if kind == "value" and got == target else s.fail)(
                f"{label}: KNOB drag {drag}（{deg:+d}°）→ {kind} {got}（期望 value {target}）")
            return
    s.cmd(f"PARAM {sl['id']} {target}" if sl["scope"] == SOUND_SCOPE_TRACK
          else f"PARAM GLOBAL {sl['id']} {target}")
    s.expect(rf"applied={target} ", f"{label}: PARAM 写回 {target}（没有一步到位的拖动方向）")


def sound_drag_change(s: Session, sl: dict, label: str) -> int:
    """在槽上按下并拖到一个**会改值**的方向：断言 press 不改值、drag 回显 = knob_drag_value 的期望
    与 PARAM 真值；返回拖后的值（调用方负责还原）。"""
    v0, lo, hi = sound_truth(s, sl["scope"], sl["id"])
    for press, drag, deg in SOUND_DRAGS:
        want = knob_drag_expect(lo, hi, v0, deg)
        if want != v0:
            break
    else:
        raise InjectError(f"{label}: 值 {v0} 在 [{lo}..{hi}] 上任何拖动方向都不改值（值域退化）")
    kind, got = sound_knob(s, sl["flat"], "press", *press)
    (s.ok if kind == "value" and got == v0 else s.fail)(
        f"{label}: KNOB press {press} → {kind} {got}（期望 value {v0}：按下只记锚点、不改值）")
    kind, got = sound_knob(s, sl["flat"], "drag", *drag)
    (s.ok if kind == "value" and got == want else s.fail)(
        f"{label}: KNOB drag {drag}（{deg:+d}°）→ {kind} {got}"
        f"（期望 value {want} = {v0} {deg:+d}°×[{lo}..{hi}]/270）")
    sound_truth_expect(s, sl, want, label + " 拖后")
    return want


def sound_structure(s: Session, label: str, engine: int, drum: bool, per_card: bool,
                     track: int = 0) -> int:
    """结构核对：逐成员读 `UI SOUND CARD n SLOT m`，present / label 与描述符对照（规则见
    sound_expect_present；鼓轨另核锁定态 = 轨道参数且不在鼓轨可编辑表里），并与 STATS 的 slots 对账；
    返回存在槽数。per_card：逐卡一条断言（ANALOG 基线）；否则整上下文一条。"""
    analog = not drum and engine == 0
    bad, per_card_bad, n_present = [], [[] for _ in SOUND_CARD_SLOTS], 0
    for card, n in enumerate(SOUND_CARD_SLOTS):
        for slot in range(n):
            sl = sound_slot(s, card, slot)
            scope, pid = SOUND_MEMBERS[sl["flat"]]     # absent 槽的回显是 scope=- id=-：作用域/id 取成员表
            d = sound_desc(s, scope, pid, track)
            want = sound_expect_present(card, slot, d, analog)
            if sl["present"] != want:
                per_card_bad[card].append(f"卡{card}槽{slot} present={int(sl['present'])}≠{int(want)}")
            elif want:
                n_present += 1
                if (sl["scope"], sl["id"]) != (scope, pid):
                    per_card_bad[card].append(f"flat={sl['flat']} scope/id={(sl['scope'], sl['id'])}"
                                              f"≠{(scope, pid)}")
                if sl["label"] != d["label"]:
                    per_card_bad[card].append(f"flat={sl['flat']} label={sl['label']!r}≠{d['label']!r}")
                want_lock = drum and scope == SOUND_SCOPE_TRACK and (card, slot) not in SOUND_DRUM_EDITABLE
                if sl["locked"] != want_lock:
                    per_card_bad[card].append(f"flat={sl['flat']} locked={int(sl['locked'])}≠{int(want_lock)}")
            if sl["flat"] != SOUND_CARD_BASE[card] + slot:
                per_card_bad[card].append(f"flat={sl['flat']}≠{SOUND_CARD_BASE[card] + slot}")
        bad += per_card_bad[card]
        if per_card:
            (s.ok if not per_card_bad[card] else s.fail)(
                f"{label}：{SOUND_CARD_TITLE[card]} 卡 {n} 槽 flat/present/label"
                f"{'/locked' if drum else ''} 与成员表·ENG DESC 一致" + ("" if not per_card_bad[card]
                                                                      else f"：{per_card_bad[card]}"))
    what = "/label/locked" if drum else "/label"
    if not per_card:
        (s.ok if not bad else s.fail)(f"{label}：{n_present} 个存在槽 present{what} 与 ENG DESC 一致"
                                      + ("" if not bad else f"：{bad}"))
    st = sound_stats(s)
    (s.ok if st["cards"] == 13 and st["slots"] == n_present else s.fail)(
        f"{label}: UI SOUND STATS cards={st['cards']} slots={st['slots']}（期望 13 / {n_present} = 逐槽核对的存在数）")
    return n_present


def sound_slot_matches_desc(s: Session, sl: dict) -> tuple:
    """槽的 present / label 与描述符对照（ANALOG 合成轨）；返回 (一致?, 槽)。"""
    scope, pid = SOUND_MEMBERS[sl["flat"]]
    d = sound_desc(s, scope, pid)
    return (sl["present"] and sl["label"] == d["label"]
            if sound_expect_present(sl["card"], sl["slot"], d, True) else not sl["present"]), sl


def sound_pick_status(s: Session) -> dict:
    s.cmd("UI SOUND PICK")
    m = RE_SOUND_PICK.search(s.last)
    if m is None:
        if re.search(r"^UI SOUND PICK open=0\r?$", s.last, re.MULTILINE):
            return {"open": False}
        raise InjectError(f"UI SOUND PICK 回显异常：{s.last.strip()[-160:]!r}")
    return {"open": True, "row": int(m.group(1)), "engine": int(m.group(2)), "highlight": int(m.group(3)),
            "rows": int(m.group(4))}


def sound_pick_expect(s: Session, row: int, engine: int, highlight: int, rows: int, label: str) -> None:
    got = sound_pick_status(s)
    (s.ok if got == {"open": True, "row": row, "engine": engine, "highlight": highlight, "rows": rows}
     else s.fail)(f"{label}: UI SOUND PICK {got}（期望 open row={row} engine={engine} highlight={highlight} "
                  f"rows={rows}）")


def sound_pick_row(s: Session, n: int) -> dict:
    """列表第 n 行（文字 / 当前项 / 屏幕矩形）。不在一屏里的行查询时先滚进视口——要点它就先查再点。"""
    s.cmd(f"UI SOUND PICK {n}")
    m = RE_SOUND_PICK_ROW.search(s.last)
    if m is None:
        raise InjectError(f"UI SOUND PICK {n} 回显异常：{s.last.strip()[-160:]!r}")
    x, y, w, h = (int(v) for v in m.groups()[3:7])
    return {"n": int(m.group(1)), "text": m.group(2), "current": m.group(3) == "1",
            "xy": (x + w // 2, y + h // 2), "rect": (x, y, w, h)}


def sound_pick_tap(s: Session, n: int, pattern: str, label: str) -> dict:
    """TAP 列表第 n 行的中心（先 `UI SOUND PICK n` 取矩形）。"""
    row = sound_pick_row(s, n)
    s.cmd("TAP %d %d" % row["xy"])
    s.expect(pattern, label)
    return row


def sound_ring_probe(s: Session, img, rect: tuple, what: str, colour: tuple) -> None:
    """环起点 135° 的左下点（中心线半径 44）：page_sound.c 先画整圈 UI_PANEL_HI，再从 135° 起叠
    数值弧；rounded 起点帽不盖这个像素，而 150° 已落在数值弧上。名称画在槽顶，也不经过这里。"""
    cx, cy = sound_slot_xy(rect)
    s.probe(img, what, cx - 31, cy + 31, colour)


def run_sound(s: Session) -> None:
    """Sound 仪表盘（5B-1）注入：归一 → 池 → 结构 → 写入（KNOB / 键盘 / ±）→ 滚动与折叠 → 选轨条与
    选择器 → 鼓轨锁定 → ITYPE 标签与切页保值 → 12 引擎 → 有序对与往返 → 6 张截屏；收口还原。

    真值一律取 `PARAM <id>` / `PARAM GLOBAL <id>`（引擎读回；能对上 `STATE SNAP` 字段的另核一次）；
    存在性 / 标签的期望取自 `ENG DESC`（与页面同一描述符来源）。入口快照（轨 0/1 引擎·预置·参数、
    鼓轨 kit、50 个全局、选中轨、页）在归一**之前**拍，`try/finally` 还原——断言不过、InjectError、
    截屏复位重跑都走到；autosave 为 ON 时落盘的就是还原后的状态（折叠位回入口、滚动清零、焦点是 UI 局部态）。
    括号覆盖第一次选轨/设置写入，入口快照不完整时原异常继续上抛。轨 0 声音须来自工厂预置：换引擎后
    `ENG TRACK` 回不去用户预置。"""
    s.cmd("UI")
    m = re.search(r"UI page=(\w+) \((\d+)\)", s.last)
    entry_page = (m.group(1), m.group(2))
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    eng0 = sound_eng(s, 0)
    eng1 = sound_eng(s, 1)
    s.cmd("UI sound")
    collapsed0 = sound_stats(s)["collapsed"]
    vec0, vec1, glob0, kit0, zoom0 = {}, {}, {}, None, None

    def restore() -> None:
        try:
            sound_select(s, 0)
            if sound_eng(s, 0) != eng0:
                s.cmd(f"ENG TRACK 0 {eng0[0]} {eng0[1]}")
                s.expect(rf"ENG TRACK k=0 engine={eng0[0]} preset={eng0[1]} OK", "收口：轨 0 引擎·预置")
            if vec0:
                sound_write_vector(s, vec0, "收口：轨 0 参数向量")
                after = sound_read_vector(s)
                (s.ok if after == vec0 else s.fail)(
                    f"收口核对：轨 0 参数 {sum(after.get(k) == v for k, v in vec0.items())}/{len(vec0)} 回到入口值")
            else:
                s.ser.note("收口：入口轨 0 参数向量未拍到，跳过该项（原异常继续上抛）")
            if vec1:
                sound_select(s, 1)
                if sound_eng(s, 1) != eng1:
                    s.cmd(f"ENG TRACK 1 {eng1[0]} {eng1[1]}")
                    s.expect(rf"ENG TRACK k=1 engine={eng1[0]} preset={eng1[1]} OK",
                             "收口：轨 1 引擎·预置")
                sound_write_vector(s, vec1, "收口：轨 1 参数向量")
                (s.ok if sound_read_vector(s) == vec1 else s.fail)("收口：轨 1 参数读回与入口一致")
            if glob0:
                glob1 = sound_read_globals(s)
                for gid, v in glob0.items():
                    if glob1.get(gid) != v:
                        s.cmd(f"PARAM GLOBAL {gid} {v}")
                glob1 = sound_read_globals(s)
                (s.ok if glob1 == glob0 else s.fail)(
                    f"收口核对：全局参数 {sum(glob1.get(k) == v for k, v in glob0.items())}/{len(glob0)} 回到入口值")
            else:
                s.ser.note("收口：入口全局向量未拍到，跳过该项（原异常继续上抛）")
            if kit0 is not None:
                sound_select(s, 3)
                if sound_kit(s) != kit0:
                    s.cmd(f"PARAM 63 {kit0}")
                    s.expect(rf"PARAM track=3 id=63 value={kit0} applied={kit0} ", "收口：鼓轨 kit")
            s.cmd("UI sound")
            current = sound_stats(s)["collapsed"]
            for card in range(len(SOUND_CARD_SLOTS)):
                if (current ^ collapsed0) >> card & 1:
                    s.cmd(f"UI SOUND CARDTOGGLE {card}")
            st = sound_stats(s)
            (s.ok if st["collapsed"] == collapsed0 else s.fail)(
                f"收口：折叠位恢复 collapsed=0x{st['collapsed']:04X}（入口 0x{collapsed0:04X}）")
            s.cmd("UI SOUND SCROLL 0")
            if zoom0 is not None and zoom0 != 0:
                s.cmd(f"STORE SETTINGS SET zoom {zoom0}")
                s.expect(rf"STORE SETTINGS SET zoom={zoom0} dirty=", "收口：ZOOM 回入口值")
            sound_select(s, entry_sel)
            s.cmd(f"UI {entry_page[0]}")
            s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "收口：回入口页")
        except InjectError as e:
            s.ser.note(f"sound 收口还原未完成：{e}")
            s.fail(f"收口还原未完成：{e}")

    try:
        sound_select(s, 0)
        vec0 = sound_read_vector(s)
        glob0 = sound_read_globals(s)
        sound_select(s, 1)
        vec1 = sound_read_vector(s)
        if eng1[0] != 0:  # ⑧ 选轨条用例要求轨 1 = ANALOG（109 槽）；finally 恢复真实入口
            s.cmd("ENG TRACK 1 0 0")
            s.expect(r"ENG TRACK k=1 engine=0 preset=0 OK", "归一轨 1 = ANALOG（⑧ 的选轨条前提）")
        sound_select(s, 3)
        kit0 = sound_kit(s)
        s.cmd("STATE SNAP")
        zoom0 = s.snap_int(r"set_zoom=(\d+)")
        if zoom0 != 0:                          # ZOOM 开时提示行换成读数行（UI_TEXT）：像素探针按 ZOOM 关
            s.cmd("STORE SETTINGS SET zoom 0")
            s.expect(r"STORE SETTINGS SET zoom=0 dirty=", "归一 ZOOM 关（提示行像素前提）")
        s.ser.note(f"入口快照：轨 0 engine={eng0[0]} preset={eng0[1]}，kit={kit0}，选中轨 {entry_sel}，"
                   f"页 {entry_page[0]}，轨 0 参数 {len(vec0)} 项，全局 {len(glob0)} 项，zoom={zoom0}，"
                   f"collapsed=0x{collapsed0:04X}")
        sound_segments(s, kit0)
    finally:
        restore()


def sound_segments(s: Session, kit0: int) -> None:
    """run_sound 的段落 ①–⑫（快照与还原在 run_sound）。"""
    n_cards = len(SOUND_CARD_SLOTS)

    # ---------- ① 归一：停走带、轨 0、ANALOG 预置 0、SOUND 页、滚动 0、全部展开 ----------
    ensure_stopped(s)
    sound_select(s, 0)
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "① 归一轨 0 = ANALOG 预置 0")
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "① UI sound")
    sound_expand_all(s, "①")
    y, _ = sound_scroll(s, 0)
    (s.ok if y == 0 else s.fail)(f"① UI SOUND SCROLL 0 → y={y}")
    s.cmd("UI sound CHIP")
    s.expect(r"^UI sound chip=255\r?$", "① `UI sound CHIP` → chip=255（仪表盘没有 chip 行）")
    (s.ok if "UI sound slot=" not in s.last else s.fail)("① `UI sound CHIP` 没有逐槽行")

    # ---------- ② 池：est 8,704（不得抬）/ 0 < delta ≤ est / build_ms ≤ 100 ----------
    mem = param_mem(s)
    state_, est, delta = mem["pages"].get(6, ("?", 0, 0))
    (s.ok if state_ == "built" and est == SOUND_EST else s.fail)(
        f"② UI MEM SOUND state={state_} est={est}（期望 built / {SOUND_EST:,}）")
    (s.ok if 0 < delta <= SOUND_EST else s.fail)(f"② UI MEM SOUND delta={delta}（0 < delta ≤ {SOUND_EST:,}）")
    g = mem["groups"]["EDIT"]
    s.ser.note(f"② UI MEM SOUND est={est} delta={delta}；EDIT build_ms={g['build_ms']}")
    (s.ok if g["built"] == 1 and g["sum_est"] == SOUND_EST and 0 < g["build_ms"] <= NAV_BUILD_BUDGET_MS
     else s.fail)(f"② UI MEM EDIT built={g['built']} sum_est={g['sum_est']} build_ms={g['build_ms']}ms"
                  f"（期望 1 / {SOUND_EST:,} / 0 < x ≤ {NAV_BUILD_BUDGET_MS}）")

    # ---------- ③ 结构（ANALOG）：13 卡 109 槽，逐槽 label == ENG DESC；P_FTYPE 只在 ANALOG ----------
    st = sound_stats(s)
    (s.ok if st["cards"] == 13 and st["scroll_max"] == sound_scroll_max(0) else s.fail)(
        f"③ UI SOUND STATS cards={st['cards']} scroll_max={st['scroll_max']}（期望 13 / {sound_scroll_max(0)}）")
    n = sound_structure(s, "③ ANALOG", 0, False, per_card=True)
    (s.ok if n == 109 else s.fail)(f"③ ANALOG 存在槽 {n}/109")
    ft = sound_slot(s, *SOUND_FTYPE)
    (s.ok if ft["present"] and ft["flat"] == SOUND_FLAT_FTYPE else s.fail)(
        f"③ P_FTYPE（Engine edit 卡槽 8）present={int(ft['present'])} flat={ft['flat']} label={ft['label']!r}"
        f"（期望 present=1 / flat={SOUND_FLAT_FTYPE}）")

    # ---------- ④ 写：每张卡的首个可编辑槽——press 不改值、drag 改值（= knob_drag_value）、拖回还原 ----------
    for card in range(n_cards):
        sl = next(x for x in (sound_slot(s, card, k) for k in range(SOUND_CARD_SLOTS[card]))
                  if x["present"] and not x["locked"])
        v0, _, _ = sound_truth(s, sl["scope"], sl["id"])
        label = f"④ {SOUND_CARD_TITLE[card]} 卡 {sl['label']}"
        sound_drag_change(s, sl, label)
        sound_drag_to(s, sl, v0, label + " 拖回")

    # ---------- ⑤ 拖动门禁：环带外 / 无锚点忽略且值不变（锁定槽见 ⑨）----------
    atk = sound_flat(s, SOUND_SLOT_ATK)
    v0, _, _ = sound_truth(s, atk["scope"], atk["id"])
    sound_knob_ignored(s, atk["flat"], "press", 0, SOUND_RING_MIN_R - 10, "ring band", "⑤ 环带内缘之内")
    sound_knob_ignored(s, atk["flat"], "drag", 40, 0, "ring band", "⑤ 环带外按下之后的 drag")
    sound_knob_ignored(s, atk["flat"], "press", 0, SOUND_RING_MAX_R + 8, "ring band", "⑤ 环带外缘之外")
    sound_truth_expect(s, atk, v0, "⑤ 环带外两次注入之后")
    sound_select(s, 1)                           # 换轨 ⇒ 页面作废拖动锚点
    sound_select(s, 0)
    sound_knob_ignored(s, atk["flat"], "drag", 40, 0, "ring band", "⑤ 无锚点（换轨后）的 drag")
    sound_truth_expect(s, atk, v0, "⑤ 无锚点 drag 之后")

    # ---------- ⑥ 键盘：焦点 ±1 与环绕、↑↓ / ENTER / ± 调值、折叠跳过、全折叠拒绝 ----------
    sound_focus(s, SOUND_SLOT_ATK)
    sound_keys(s, (SOUND_KEY_LEFT,), "⑥ ←")
    f = sound_focus(s)
    (s.ok if f["flat"] == SOUND_SLOT_ATK - 1 else s.fail)(
        f"⑥ ←：焦点 flat={f['flat']} {f['label']!r}（期望 {SOUND_SLOT_ATK - 1}）")
    sound_keys(s, (SOUND_KEY_RIGHT, SOUND_KEY_RIGHT), "⑥ → →")
    f = sound_focus(s)
    (s.ok if f["flat"] == SOUND_SLOT_ATK + 1 else s.fail)(
        f"⑥ → →：焦点 flat={f['flat']} {f['label']!r}（期望 {SOUND_SLOT_ATK + 1}）")
    sound_focus(s, 0)
    sound_keys(s, (SOUND_KEY_LEFT,), "⑥ 焦点在首槽按 ←")
    f = sound_focus(s)
    (s.ok if f["flat"] == SOUND_FLAT_MAX - 1 else s.fail)(
        f"⑥ ← 环绕：flat={f['flat']}（期望 {SOUND_FLAT_MAX - 1} = 末槽）")
    sound_keys(s, (SOUND_KEY_RIGHT,), "⑥ 焦点在末槽按 →")
    f = sound_focus(s)
    (s.ok if f["flat"] == 0 else s.fail)(f"⑥ → 环绕：flat={f['flat']}（期望 0）")
    sound_focus(s, SOUND_SLOT_ATK)
    orig, lo, hi = sound_truth(s, atk["scope"], atk["id"])
    if not lo < orig < hi:                      # 入口值在端点：先挪到中值，±1 才都有判别力
        sound_drag_to(s, atk, (lo + hi) // 2, "⑥ ATK 入口值在端点：先挪到中值")
    v0, lo, hi = sound_truth(s, atk["scope"], atk["id"])
    (s.ok if lo < v0 < hi else s.fail)(f"⑥ ATK 基线 {v0} 在 ({lo}..{hi}) 内（±1 都有判别力）")
    sound_keys(s, (SOUND_KEY_UP,), "⑥ ↑")
    sound_truth_expect(s, atk, v0 + 1, "⑥ ↑ = +1")
    sound_keys(s, (SOUND_KEY_DOWN,), "⑥ ↓")
    sound_truth_expect(s, atk, v0, "⑥ ↓ = −1（回基线）")
    sound_keys(s, (SOUND_KEY_ENTER,), "⑥ ENTER")
    sound_truth_expect(s, atk, v0 + 1, "⑥ ENTER = +1")
    s.cmd("TAP %d %d" % SOUND_BTN_MINUS)
    s.expect(rf"-> PARAM slot={SOUND_SLOT_ATK} id={atk['id']} delta=-1 value={v0}", "⑥ TAP −（焦点槽）")
    sound_truth_expect(s, atk, v0, "⑥ TAP − 之后")
    s.cmd("TAP %d %d" % SOUND_BTN_PLUS)
    s.expect(rf"-> PARAM slot={SOUND_SLOT_ATK} id={atk['id']} delta=\+1 value={v0 + 1}", "⑥ TAP +（焦点槽）")
    sound_truth_expect(s, atk, v0 + 1, "⑥ TAP + 之后")
    s.cmd("TAP %d %d" % SOUND_BTN_MINUS)
    s.expect(rf"-> PARAM slot={SOUND_SLOT_ATK} id={atk['id']} delta=-1 value={v0}", "⑥ TAP −（回基线）")
    sound_truth_expect(s, atk, v0, "⑥ TAP − 回基线")
    if v0 != orig:
        sound_drag_to(s, atk, orig, "⑥ ATK 回入口值")
    # 折叠跳过：焦点在 Envelope 卡（卡 2）槽 0，折叠该卡 ⇒ 焦点重指到扁平序里下一个可聚焦槽；←/→ 跳过整卡
    sound_focus(s, SOUND_SLOT_ATK)
    s.cmd(f"UI SOUND CARDTOGGLE {SOUND_CARD_ENV}")
    s.expect(rf"UI SOUND CARDTOGGLE card={SOUND_CARD_ENV} collapsed=1", "⑥ 折叠 Envelope 卡")
    f = sound_focus(s)
    (s.ok if f["flat"] == SOUND_CARD_BASE[SOUND_CARD_ENV + 1] else s.fail)(
        f"⑥ 焦点槽被折叠：重指到 flat={f['flat']} {f['label']!r}（期望 {SOUND_CARD_BASE[SOUND_CARD_ENV + 1]}）")
    sound_keys(s, (SOUND_KEY_LEFT,), "⑥ ←（跳过折叠卡）")
    f = sound_focus(s)
    (s.ok if f["flat"] == SOUND_CARD_BASE[SOUND_CARD_ENV] - 1 else s.fail)(
        f"⑥ ← 跳过折叠的 Envelope 卡：flat={f['flat']}（期望 {SOUND_CARD_BASE[SOUND_CARD_ENV] - 1}）")
    sound_keys(s, (SOUND_KEY_RIGHT,), "⑥ →（跳过折叠卡）")
    f = sound_focus(s)
    (s.ok if f["flat"] == SOUND_CARD_BASE[SOUND_CARD_ENV + 1] else s.fail)(
        f"⑥ → 跳过折叠的 Envelope 卡：flat={f['flat']}（期望 {SOUND_CARD_BASE[SOUND_CARD_ENV + 1]}）")
    s.cmd(f"UI SOUND CARDTOGGLE {SOUND_CARD_ENV}")
    s.expect(rf"UI SOUND CARDTOGGLE card={SOUND_CARD_ENV} collapsed=0", "⑥ 展开 Envelope 卡")
    # R12：全部折叠 ⇒ 焦点保持原槽（它仍存在）、↑/↓ 与 ± 拒绝（值不变）
    for card in range(n_cards):
        if card == n_cards - 1:
            focus_before_last = sound_focus(s)["flat"]
        s.cmd(f"UI SOUND CARDTOGGLE {card}")
    st = sound_stats(s)
    (s.ok if st["collapsed"] == (1 << n_cards) - 1 else s.fail)(
        f"⑥ 全部折叠：collapsed=0x{st['collapsed']:04X}（期望 0x{(1 << n_cards) - 1:04X}）")
    # R12：逐卡折叠时焦点按「扁平序里下一个可聚焦槽」顺次重指（随折叠顺序走），**全部折叠后**每拍的重指
    # 找不到可聚焦槽 ⇒ 焦点保持（page_sound.c:277-297）；这里断言与最后一张展开卡折叠前的 flat 完全相等
    f = sound_focus(s)
    slk = sound_flat(s, f["flat"])
    time.sleep(0.1)
    f2 = sound_focus(s)
    (s.ok if slk["present"] and f["flat"] == focus_before_last and f2["flat"] == focus_before_last else s.fail)(
        f"⑥ 全折叠下焦点保持：flat={f['flat']} {f['label']!r}（最后展开卡折叠前={focus_before_last}；"
        f"跨拍读回 {f2['flat']}；存在的槽）")
    vk, _, _ = sound_truth(s, slk["scope"], slk["id"])
    sound_keys(s, (SOUND_KEY_UP, SOUND_KEY_DOWN, SOUND_KEY_ENTER), "⑥ 全折叠下 ↑ ↓ ENTER")
    s.cmd("TAP %d %d" % SOUND_BTN_PLUS)
    s.expect(rf"-> PARAM slot={f['flat']} {SOUND_PARAM_LOCKED}", "⑥ 全折叠下 TAP + → locked")
    sound_truth_expect(s, slk, vk, "⑥ 全折叠下 ↑↓/ENTER/+ 之后（值不变）")
    sound_expand_all(s, "⑥")

    # ---------- ⑦ 滚动与折叠：钳位、重排、焦点槽自动滚入视口；截屏 default / scrolled / collapsed ----------
    sound_focus(s, 0)
    y, mx = sound_scroll(s, 0)
    (s.ok if (y, mx) == (0, sound_scroll_max(0)) else s.fail)(
        f"⑦ SCROLL 0 → y={y} max={mx}（期望 0 / {sound_scroll_max(0)} = 内容高 − 视口高）")
    img = s.capture("default")
    s.probe(img, "⑦ 默认帧：Global 卡底（UI_PANEL）", *sound_card_probe(0, 0, 0), C_PANEL, 10)
    s.probe(img, "⑦ 默认帧：Master 卡底（UI_PANEL）", *sound_card_probe(0, 0, 1), C_PANEL, 10)
    s.probe(img, "⑦ 默认帧：卡间 8px 缝是页面背景", *sound_gap_probe(0, 0, SOUND_CARD_ENV), C_BG, 10)
    s.probe(img, "⑦ 默认帧：列间 16px 缝是页面背景", SOUND_VIEW_X + SOUND_COL_W + SOUND_COL_GAP // 2, 400,
            C_BG, 10)
    s.probe(img, "⑦ 默认帧：选轨条第 1 格（当前轨）UI_PANEL_SEL", *sound_sel_xy(0), C_PANEL_SEL, 10)
    s.probe(img, "⑦ 默认帧：选轨条第 2 格 UI_PANEL", *sound_sel_xy(1), C_PANEL, 10)
    s.probe_region(img, "⑦ 默认帧：提示行灰字", (16, SOUND_TAB + 46, 1088, SOUND_TAB + 72), C_TEXT_DIM, 24, 40)
    rect = sound_slot(s, 0, 0)["rect"]
    (s.ok if rect == sound_slot_rect(0, 0, 0, 0) else s.fail)(
        f"⑦ 槽 0 矩形 {rect}（期望 {sound_slot_rect(0, 0, 0, 0)}：页面区 + 视口顶 + 标题行）")
    s.probe(img, "⑦ 默认帧：焦点槽（BPM）描边 UI_ACCENT", rect[0] + 2, rect[1] + 66, C_YELLOW, 10)
    sound_ring_probe(s, img, rect, "⑦ 默认帧：BPM 环顶 UI_PANEL_HI", C_PANEL_HI)
    cx, cy = sound_slot_xy(rect)
    s.probe_region(img, "⑦ 默认帧：BPM 值文本（UI_TEXT）", (cx - 40, cy - 9, cx + 40, cy + 9), C_TEXT, 24, 20)
    s.probe_region(img, "⑦ 默认帧：BPM 名称灰字", (cx - 40, rect[1], cx + 40, rect[1] + 16), C_TEXT_DIM, 24, 12)
    y, mx = sound_scroll(s, 99999)
    (s.ok if (y, mx) == (sound_scroll_max(0), sound_scroll_max(0)) else s.fail)(
        f"⑦ SCROLL 99999 钳到底：y={y}（期望 max={sound_scroll_max(0)}）")
    img = s.capture("scrolled")
    s.probe(img, "⑦ 滚到底：Texture 卡底（UI_PANEL）", *sound_card_probe(0, y, 12), C_PANEL, 10)
    s.probe(img, "⑦ 滚到底：MIDI 卡底（UI_PANEL）", *sound_card_probe(0, y, 11), C_PANEL, 10)
    s.probe(img, "⑦ 滚到底：Drums/Texture 卡间缝是页面背景", *sound_gap_probe(0, y, 12), C_BG, 10)
    s.probe_region(img, "⑦ 滚到底：提示行灰字（不随卡片滚动）", (16, SOUND_TAB + 46, 1088, SOUND_TAB + 72),
                   C_TEXT_DIM, 24, 40)
    sl = sound_slot(s, SOUND_CARD_ENGINE, 0)
    (s.ok if sl["rect"] == sound_slot_rect(0, y, SOUND_CARD_ENGINE, 0) else s.fail)(
        f"⑦ 滚到底后 Engine edit 卡槽 0 矩形 {sl['rect']}（期望 {sound_slot_rect(0, y, SOUND_CARD_ENGINE, 0)}）")
    y, _ = sound_scroll(s, -5)
    (s.ok if y == 0 else s.fail)(f"⑦ SCROLL -5 钳到顶：y={y}")
    y, _ = sound_scroll(s, 500)
    (s.ok if y == 500 else s.fail)(f"⑦ SCROLL 500 → y={y}")
    sl = sound_slot(s, SOUND_CARD_ENGINE, 0)
    (s.ok if sl["rect"] == sound_slot_rect(0, 500, SOUND_CARD_ENGINE, 0) else s.fail)(
        f"⑦ 滚动 500 后 Engine edit 卡槽 0 矩形 {sl['rect']}（期望 {sound_slot_rect(0, 500, SOUND_CARD_ENGINE, 0)}）")
    sound_focus(s, SOUND_SLOT_ATK)
    y, _ = sound_scroll(s)
    top = sound_slot(s, SOUND_CARD_ENV, 0)["rect"][1]
    content_y = sound_slot_rect(0, 0, SOUND_CARD_ENV, 0)[1] - SOUND_TAB - SOUND_VIEW_Y     # 224：卡 y + 标题行
    want_y = max(0, content_y - 8)               # 焦点槽滚进视口：越过上缘（留 8px 边距）才滚、滚到刚好可见
    (s.ok if y == want_y and top == sound_slot_rect(0, want_y, SOUND_CARD_ENV, 0)[1]
     and top >= SOUND_TAB + SOUND_VIEW_Y else s.fail)(
        f"⑦ 焦点落到 ATK：自动滚入视口 y={y}，槽矩形顶 {top}（期望 y={want_y} = 内容 y {content_y} − 8、"
        f"顶 {sound_slot_rect(0, want_y, SOUND_CARD_ENV, 0)[1]} ≥ 视口顶 {SOUND_TAB + SOUND_VIEW_Y}）")
    # 折叠重排：Envelope / FX 折成 36px 标题行 ⇒ 右列 / 左列后续卡上移；scroll_max 按镜像对账
    mask = (1 << SOUND_CARD_ENV) | (1 << (SOUND_CARD_ENV + 1))
    for card in (SOUND_CARD_ENV, SOUND_CARD_ENV + 1):     # Envelope / LFO：折叠后仍在首屏（视口 152..716）
        s.cmd(f"UI SOUND CARDTOGGLE {card}")
    st = sound_stats(s)
    (s.ok if st["collapsed"] == mask and st["scroll_max"] == sound_scroll_max(mask) else s.fail)(
        f"⑦ 折叠 Envelope + LFO：scroll_max={st['scroll_max']} collapsed=0x{st['collapsed']:04X}"
        f"（期望 {sound_scroll_max(mask)} / 0x{mask:04X}）")
    y, _ = sound_scroll(s, 0)
    img = s.capture("collapsed")
    for card in (SOUND_CARD_ENV, SOUND_CARD_ENV + 1):
        dead = sound_slot(s, card, 0)
        (s.ok if dead["present"] and dead["rect"] == (0, 0, 0, 0) else s.fail)(
            f"⑦ 折叠卡 {SOUND_CARD_TITLE[card]} 的槽仍有描述符但无矩形：present={int(dead['present'])} "
            f"rect={dead['rect']}（期望 present=1 / (0, 0, 0, 0)）")
        s.probe(img, f"⑦ 折叠帧：{SOUND_CARD_TITLE[card]} 卡折成标题行（UI_PANEL）",
                *sound_card_probe(mask, 0, card), C_PANEL, 10)
    # 折叠卡原来的槽区：后面的卡顶上来（Engine edit 卡的 WAVE 槽环顶），折叠的 LFO 与它之间是 8px 缝
    nxt = sound_slot(s, SOUND_CARD_ENGINE, 0)["rect"]
    (s.ok if nxt == sound_slot_rect(mask, 0, SOUND_CARD_ENGINE, 0) else s.fail)(
        f"⑦ 折叠后重排：Engine edit 卡槽 0 矩形 {nxt}（期望 {sound_slot_rect(mask, 0, SOUND_CARD_ENGINE, 0)}："
        f"原 {sound_slot_rect(0, 0, SOUND_CARD_ENGINE, 0)}）")
    s.probe(img, "⑦ 折叠帧：LFO 卡与其下 Engine edit 卡之间是页面背景", *sound_gap_probe(mask, 0, SOUND_CARD_ENGINE),
            C_BG, 10)
    sound_ring_probe(s, img, nxt, "⑦ 折叠帧：上移后的 Engine edit 首槽环顶 UI_PANEL_HI", C_PANEL_HI)
    sound_expand_all(s, "⑦")
    y, mx = sound_scroll(s, 0)
    (s.ok if mx == sound_scroll_max(0) else s.fail)(f"⑦ 重新展开：scroll_max={mx}（期望 {sound_scroll_max(0)}）")

    # ---------- ⑧ 选轨条 + 页眉选择器（R16）；截屏 picker-engine / picker-preset ----------
    s.cmd("TAP %d %d" % sound_sel_tap_xy(1))
    s.expect(r"-> TRACKS select track=1 CMD_SELECT_TRACK", "⑧ TAP 选轨条第 2 格")
    s.cmd("UI")
    s.expect(r"UI page=sound \(6\)", "⑧ 选轨后仍在 SOUND 页")
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", 1, "⑧ STATE SNAP selected_track=1")
    st = sound_stats(s)
    (s.ok if st["slots"] == 109 else s.fail)(f"⑧ 轨 1 的仪表盘 slots={st['slots']}（轨 1 = ANALOG ⇒ 109）")
    s.cmd("TAP %d %d" % sound_sel_tap_xy(0))
    s.expect(r"-> TRACKS select track=0 CMD_SELECT_TRACK", "⑧ TAP 选轨条第 1 格回轨 0")
    s.cmd("STATE SNAP")
    s.expect_int(r"selected_track=(\d+)", 0, "⑧ STATE SNAP selected_track=0")
    s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
    s.expect(r"-> SOUND pick open row=0", "⑧ TAP 页眉 ENGINE 行名字区 → 选择器 row 0")
    sound_pick_expect(s, 0, 0, 0, 12, "⑧ 打开引擎选择器")
    names = tuple(sound_pick_row(s, e)["text"] for e in range(12))
    (s.ok if names[0] == "ANALOG" and names[9] == "FM6" and len(set(names)) == 12 else s.fail)(
        f"⑧ 引擎列表 12 行：{' / '.join(names)}（期望 ANALOG 起、FM6 = 第 10 行、互不重名）")
    s.cmd("UI SOUND PICK 12")
    s.expect(r"^UI ERR sound \(absent\)\r?$", "⑧ `UI SOUND PICK 12`（越界）→ absent")
    s.cmd("UI SOUND PICK x")
    s.expect(r"^UI ERR sound \(invalid\)\r?$", "⑧ `UI SOUND PICK x` → invalid")
    row = sound_pick_row(s, 0)
    (s.ok if row["current"] else s.fail)("⑧ 引擎行 0（ANALOG）current=1")
    sound_pick_tap(s, 0, r"-> SOUND pick engine=0 unchanged", "⑧ TAP 当前引擎行 → unchanged（不下发）")
    (s.ok if sound_pick_status(s) == {"open": False} else s.fail)("⑧ 确认当前项后选择器关闭")
    (s.ok if sound_eng(s, 0) == (0, 0) else s.fail)(f"⑧ unchanged 之后 ENG SNAP 轨 0 = {sound_eng(s, 0)}")
    s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
    s.expect(r"-> SOUND pick open row=0", "⑧ 再开引擎选择器")
    s.cmd("TAP %d %d" % sound_chip_xy(names, 1))
    s.expect(r"-> SOUND pick engine=1 highlight", "⑧ TAP chip DIGITAL → 只高亮")
    sound_pick_expect(s, 0, 0, 1, 12, "⑧ chip 高亮 ≠ 当前引擎")
    (s.ok if sound_eng(s, 0) == (0, 0) else s.fail)("⑧ chip 高亮不下发（ENG SNAP 轨 0 仍 ANALOG）")
    s.cmd("TAP %d %d" % sound_chip_xy(names, 1))
    s.expect(r"-> SOUND pick engine=1 CMD_SET_ENGINE", "⑧ 再 TAP 已高亮的 chip → CMD_SET_ENGINE")
    (s.ok if sound_eng(s, 0) == (1, 0) and sound_pick_status(s) == {"open": False} else s.fail)(
        f"⑧ 换引擎后 ENG SNAP 轨 0 = {sound_eng(s, 0)}，选择器关闭")
    s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
    sound_pick_expect(s, 0, 1, 1, 12, "⑧ 当前 = DIGITAL 时再开")
    row = sound_pick_row(s, 1)
    (s.ok if row["current"] and row["text"] == "DIGITAL" else s.fail)(f"⑧ 引擎行 1：{row}")
    img = s.capture("picker-engine")
    s.probe(img, "⑧ 选择器帧：面板左缘 2px 描边 UI_PANEL_HI", SOUND_PICK_X, 420, C_PANEL_HI, 10)
    s.probe(img, "⑧ 选择器帧：面板顶缘 2px 描边 UI_PANEL_HI", 600, SOUND_TAB + SOUND_PICK_Y, C_PANEL_HI, 10)
    s.probe(img, "⑧ 选择器帧：面板底 UI_PANEL（列表右端的空白）", 1000, 420, C_PANEL, 10)
    s.probe(img, "⑧ 选择器帧：面板外的页眉行底 UI_PANEL_HI", 16 + 3, SOUND_ROW_Y + 4, C_PANEL_HI, 10)
    chip = sound_chip_xy(names, 1)
    s.probe_region(img, "⑧ 选择器帧：高亮 chip（DIGITAL）UI_ACCENT", (chip[0] - 20, chip[1] - 16, chip[0] + 20, chip[1] + 16),
                   C_YELLOW, 24, 200)
    s.probe(img, "⑧ 选择器帧：未高亮 chip（ANALOG）UI_PANEL_HI", *sound_chip_probe(names, 0), C_PANEL_HI, 10)
    y0 = SOUND_TAB + SOUND_PICK_Y + SOUND_PICK_LIST_Y_SYNTH
    s.probe(img, "⑧ 选择器帧：高亮行（DIGITAL）条 UI_PANEL_HI", 1000, y0 + SOUND_PICK_ROW_H + SOUND_PICK_ROW_H // 2,
            C_PANEL_HI, 10)
    s.probe(img, "⑧ 选择器帧：非高亮行（ANALOG）是面板底", 1000, y0 + SOUND_PICK_ROW_H // 2, C_PANEL, 10)
    s.probe_region(img, "⑧ 选择器帧：当前项强调色文字", (SOUND_PICK_LIST_X + 12, y0 + SOUND_PICK_ROW_H + 4,
                                                  SOUND_PICK_LIST_X + 200, y0 + 2 * SOUND_PICK_ROW_H - 2),
                   C_YELLOW, 24, 20)
    s.probe_region(img, "⑧ 选择器帧：底行提示灰字", (SOUND_PICK_LIST_X, SOUND_TAB + SOUND_PICK_Y + SOUND_PICK_H - 28,
                                                SOUND_PICK_LIST_X + SOUND_PICK_LIST_W, SOUND_TAB + SOUND_PICK_Y + SOUND_PICK_H - 4),
                   C_TEXT_DIM, 24, 40)
    sound_pick_tap(s, 0, r"-> SOUND pick engine=0 CMD_SET_ENGINE", "⑧ TAP 引擎行 0（ANALOG）")
    (s.ok if sound_eng(s, 0) == (0, 0) else s.fail)(f"⑧ TAP 引擎行后 ENG SNAP 轨 0 = {sound_eng(s, 0)}")
    s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
    sound_keys(s, (SOUND_KEY_UP,), "⑧ 选择器里 ↑（列表高亮环绕）")
    sound_pick_expect(s, 0, 0, 11, 12, "⑧ ↑ 之后高亮 NOISE")
    sound_keys(s, (SOUND_KEY_ENTER,), "⑧ 选择器里 ENTER")
    (s.ok if sound_eng(s, 0) == (11, 0) and sound_pick_status(s) == {"open": False} else s.fail)(
        f"⑧ row 0 列表焦点 ENTER ⇒ ENG SNAP 轨 0 = {sound_eng(s, 0)}，选择器关闭")
    s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
    sound_pick_tap(s, 0, r"-> SOUND pick engine=0 CMD_SET_ENGINE", "⑧ TAP 引擎行 0 回 ANALOG")

    # 评审 I1：触摸注入是屏幕坐标，X 不扣 72。chip 行第二次点击才换引擎；修复前第二次 release
    # 在 (324,220) 回 outside、引擎仍 ANALOG（task-9-fix4-picker-x-red2-*）。
    s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
    s.expect(r"-> SOUND pick open row=0", "⑧ 触摸 X 回归：打开引擎选择器")
    chip_xy = sound_chip_xy(names, 1)
    for touch_no in (1, 2):
        s.cmd("UI SOUND PICK press %d %d" % chip_xy)
        s.expect(rf"UI SOUND PICK press x={chip_xy[0]} y={chip_xy[1]} hit",
                 f"⑧ 触摸 X 回归 {touch_no}：press chip DIGITAL → hit")
        s.cmd("UI SOUND PICK release %d %d" % chip_xy)
        s.expect(rf"UI SOUND PICK release x={chip_xy[0]} y={chip_xy[1]} hit",
                 f"⑧ 触摸 X 回归 {touch_no}：release chip DIGITAL → hit")
        want = (0, 0) if touch_no == 1 else (1, 0)
        (s.ok if sound_eng(s, 0) == want else s.fail)(
            f"⑧ 触摸 X 回归 {touch_no}：ENG SNAP 轨 0 = {sound_eng(s, 0)}（期望 {want}）")
    s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
    sound_pick_tap(s, 0, r"-> SOUND pick engine=0 CMD_SET_ENGINE", "⑧ 触摸 X 回归后回 ANALOG")
    # 预置选择器（row 1 = 高亮引擎的预置；current 只在 chip 高亮 == 当前引擎时可能为 1）
    s.cmd("TAP %d %d" % SOUND_NAME_ROW1)
    s.expect(r"-> SOUND pick open row=1", "⑧ TAP 页眉 PRESET 行名字区 → 选择器 row 1")
    sound_pick_expect(s, 1, 0, 0, 22, "⑧ 打开预置选择器（ANALOG 22 个预置）")
    row = sound_pick_row(s, 0)
    (s.ok if row["current"] and row["text"].endswith("808 BOOM") else s.fail)(f"⑧ 预置行 0：{row}")
    img = s.capture("picker-preset")
    s.probe(img, "⑧ 预置选择器帧：面板左缘描边 UI_PANEL_HI", SOUND_PICK_X, 420, C_PANEL_HI, 10)
    s.probe_region(img, "⑧ 预置选择器帧：高亮 chip（ANALOG）UI_ACCENT", (sound_chip_xy(names, 0)[0] - 20,
                                                                   chip[1] - 16, sound_chip_xy(names, 0)[0] + 20,
                                                                   chip[1] + 16), C_YELLOW, 24, 200)
    s.probe(img, "⑧ 预置选择器帧：高亮行（预置 1）条 UI_PANEL_HI", 1000, y0 + SOUND_PICK_ROW_H // 2, C_PANEL_HI, 10)
    s.probe(img, "⑧ 预置选择器帧：非高亮行（预置 2）是面板底", 1000, y0 + SOUND_PICK_ROW_H + SOUND_PICK_ROW_H // 2,
            C_PANEL, 10)
    s.probe_region(img, "⑧ 预置选择器帧：当前项强调色文字", (SOUND_PICK_LIST_X + 12, y0 + 4, SOUND_PICK_LIST_X + 200,
                                                  y0 + SOUND_PICK_ROW_H - 2), C_YELLOW, 24, 20)
    sound_pick_tap(s, 3, r"-> SOUND pick preset=3 CMD_SET_PRESET", "⑧ TAP 预置行 3")
    (s.ok if sound_eng(s, 0) == (0, 3) else s.fail)(f"⑧ TAP 预置行后 ENG SNAP 轨 0 = {sound_eng(s, 0)}")
    s.cmd("TAP %d %d" % SOUND_NAME_ROW1)
    (s.ok if sound_pick_row(s, 3)["current"] else s.fail)("⑧ 再开：预置行 3 current=1")
    sound_pick_tap(s, 3, r"-> SOUND pick preset=3 unchanged", "⑧ TAP 当前预置行 → unchanged")
    (s.ok if sound_eng(s, 0) == (0, 3) else s.fail)("⑧ unchanged 之后预置仍 3")
    # R16：chip 高亮 ≠ 当前引擎 ⇒ 列表只是预览：点行不执行、列表焦点的 ENTER 不动作；chip 焦点 ENTER 换引擎
    s.cmd("TAP %d %d" % SOUND_NAME_ROW1)
    sound_keys(s, (SOUND_KEY_RIGHT,), "⑧ 预置选择器里 →（chip 高亮到 DIGITAL）")
    st = sound_pick_status(s)
    (s.ok if (st["row"], st["engine"], st["highlight"]) == (1, 0, 1) and st["rows"] > 0 else s.fail)(
        f"⑧ → 之后 {st}（row 1 / 当前引擎 0 / 高亮 1）")
    row = sound_pick_row(s, 0)
    (s.ok if not row["current"] else s.fail)(f"⑧ 预览态：预置行 0 {row['text']!r} current=0")
    sound_pick_tap(s, 0, r"-> SOUND pick preview engine=1", "⑧ 预览态 TAP 预置行 → preview（不下发）")
    sound_pick_expect(s, 1, 0, 1, st["rows"], "⑧ 预览态点行后面板保持打开")
    (s.ok if sound_eng(s, 0) == (0, 3) else s.fail)("⑧ 预览态点行：ENG SNAP 轨 0 仍 ANALOG 预置 3")
    sound_keys(s, (SOUND_KEY_DOWN, SOUND_KEY_ENTER), "⑧ 预览态 ↓ + ENTER（焦点在列表）")
    sound_pick_expect(s, 1, 0, 1, st["rows"], "⑧ 列表焦点的 ENTER 不动作（面板仍开）")
    (s.ok if sound_eng(s, 0) == (0, 3) else s.fail)("⑧ 列表焦点的 ENTER：轨 0 仍 ANALOG 预置 3")
    sound_keys(s, (SOUND_KEY_RIGHT,), "⑧ 预览态 →（焦点回 chip 行；高亮 1 → 2）")
    st2 = sound_pick_status(s)
    (s.ok if (st2["open"], st2["row"], st2["engine"], st2["highlight"]) == (True, 1, 0, 2) and st2["rows"] > 0
     else s.fail)(f"⑧ → 之后 {st2}（期望 row 1 / 当前引擎 0 / 高亮 2；rows = 高亮引擎的预置数）")
    sound_keys(s, (SOUND_KEY_ENTER,), "⑧ 预览态 chip 焦点 ENTER")
    (s.ok if sound_eng(s, 0) == (2, 0) and sound_pick_status(s) == {"open": False} else s.fail)(
        f"⑧ chip 焦点 ENTER ⇒ ENG SNAP 轨 0 = {sound_eng(s, 0)}（期望 (2, 0)：CMD_SET_ENGINE），选择器关闭")
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "⑧ 轨 0 回 ANALOG 预置 0")
    time.sleep(0.1)  # ENG TRACK 直写 core；等 state_sync 刷新 sound 投影，否则选择器下一拍按上下文变化关闭
    s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
    s.expect(r"-> SOUND pick open row=0", "⑧ 再开选择器（ESC 用例）")
    sound_keys(s, (SOUND_KEY_ESC,), "⑧ ESC")
    (s.ok if sound_pick_status(s) == {"open": False} else s.fail)("⑧ ESC 关闭选择器")
    s.cmd("UI")
    s.expect(r"UI page=sound \(6\)", "⑧ ESC 不切页（仍 SOUND）")

    # ---------- ⑨ 锁定：鼓轨上未标 drum_ok 的轨道参数全锁（PATTERN 卡可编辑）；截屏 drum ----------
    sound_select(s, 3)
    s.cmd("UI")
    s.expect(r"UI page=sound \(6\)", "⑨ Ctrl+4 后仍在 SOUND 页")
    st = sound_stats(s)
    (s.ok if st["slots"] == 101 else s.fail)(f"⑨ 鼓轨 UI SOUND STATS slots={st['slots']}（期望 101 = 109 − E1..E7 − FTYPE）")
    n = sound_structure(s, "⑨ 鼓轨", 0, True, per_card=False, track=3)
    (s.ok if n == 101 else s.fail)(f"⑨ 鼓轨存在槽 {n}/101")
    eng_card = [sound_slot(s, SOUND_CARD_ENGINE, k) for k in range(SOUND_CARD_SLOTS[SOUND_CARD_ENGINE])]
    (s.ok if sum(x["locked"] for x in eng_card) == 1 and sum(x["present"] for x in eng_card) == 1
     and eng_card[0]["present"] and eng_card[0]["label"] == "KIT" else s.fail)(
        f"⑨ Engine edit 卡：{' '.join(f'{x['label'] if x['present'] else '-'}/{'L' if x['locked'] else 'e'}' for x in eng_card)}"
        f"（期望只有 KIT present 且 locked；E1..E7 与 P_FTYPE absent）")
    pat = [sound_slot(s, SOUND_CARD_PATTERN, k) for k in range(4)]
    (s.ok if all(x["present"] and not x["locked"] for x in pat) else s.fail)(
        f"⑨ Pattern 卡：{' '.join(f'{x['label']}/{'L' if x['locked'] else 'e'}' for x in pat)}（期望 4 个 present 且可编辑）")
    atk = sound_slot(s, SOUND_CARD_ENV, 0)
    (s.ok if atk["locked"] else s.fail)(f"⑨ 鼓轨 ATK 槽 locked={int(atk['locked'])}")
    va, _, _ = sound_truth(s, SOUND_SCOPE_TRACK, atk["id"])
    sound_knob_ignored(s, atk["flat"], "press", 0, -40, "locked", "⑤/⑨ 锁定槽 press")
    sound_knob_ignored(s, atk["flat"], "drag", 40, 0, "locked", "⑤/⑨ 锁定槽 drag")
    sound_focus(s, atk["flat"])
    sound_keys(s, (SOUND_KEY_UP, SOUND_KEY_ENTER), "⑨ 锁定槽 ↑ ENTER")
    s.cmd("TAP %d %d" % SOUND_BTN_PLUS)
    s.expect(rf"-> PARAM slot={atk['flat']} {SOUND_PARAM_LOCKED}", "⑨ 锁定槽 TAP + → locked")
    s.cmd("STATE SNAP")
    s.expect_int(r"atk=(-?\d+)", va, "⑨ STATE SNAP atk（锁定槽注入后不变）")
    sound_truth_expect(s, atk, va, "⑤/⑨ 锁定槽注入之后")
    sl = sound_slot(s, SOUND_CARD_PATTERN, 0)
    vs, lo, hi = sound_truth(s, SOUND_SCOPE_TRACK, sl["id"])
    label = "⑨ Pattern 卡 LEN（鼓轨可编辑）"
    want = sound_drag_change(s, sl, label)
    sound_drag_to(s, sl, vs, label + " 拖回")
    s.cmd("TAP %d %d" % SOUND_NAME_ROW1)
    s.expect(r"TAP miss 512,92 page=6", "⑨ 鼓轨没有 PRESET 行：其名字区 TAP miss")
    s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
    s.expect(r"-> SOUND pick open row=0", "⑨ TAP 页眉 KIT 行名字区 → 选择器 row 0")
    sound_pick_expect(s, 0, 0, 0, 46, "⑨ 打开 kit 选择器（46 个 kit）")
    # 打开时列表滚到当前 kit；入口 kit 不一定是 0（Task 14 后实测 42），先查 row 0 把视口
    # 归一到顶（rect(n) 的既有语义：不在视口里的行先滚进来）。此时第 row_n 行的屏幕 y =
    # 列表顶 + row_n×行高；取非当前项（kit0 == 1 时用 row 2）。
    row_n = 1 if kit0 != 1 else 2
    sound_pick_row(s, 0)
    row = sound_pick_row(s, row_n)
    (s.ok if not row["current"]
     and row["rect"][1] == SOUND_TAB + SOUND_PICK_Y + SOUND_PICK_LIST_Y_DRUM + row_n * SOUND_PICK_ROW_H
     else s.fail)(f"⑨ kit 行 {row_n}：{row}（鼓轨列表从面板顶起、非当前项）")
    want_kit = 1 if kit0 != 1 else 2
    sound_pick_tap(s, want_kit, rf"-> SOUND pick kit={want_kit} CMD_SET_PARAM", "⑨ TAP kit 行")
    (s.ok if sound_kit(s) == want_kit else s.fail)(f"⑨ TAP kit 行后 PARAM 63 = {sound_kit(s)}（期望 {want_kit}）")
    s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
    (s.ok if sound_pick_row(s, want_kit)["current"] else s.fail)(f"⑨ 再开：kit 行 {want_kit} current=1")
    sound_pick_tap(s, want_kit, rf"-> SOUND pick kit={want_kit} unchanged", "⑨ TAP 当前 kit 行 → unchanged")
    (s.ok if sound_kit(s) == want_kit else s.fail)("⑨ unchanged 之后 kit 不变")
    s.cmd(f"PARAM 63 {kit0}")
    s.expect(rf"PARAM track=3 id=63 value={kit0} applied={kit0} ", "⑨ kit 回入口值")
    sound_focus(s, SOUND_CARD_BASE[1] + 4)      # FILT：Master 卡的轨道参数、鼓轨可编辑
    s.cmd("UI SOUND SCROLL 0")
    atk = sound_flat(s, SOUND_SLOT_ATK)
    img = s.capture("drum")
    s.probe(img, "⑨ 鼓轨帧：KIT 行底色 UI_PANEL_HI", 16 + 3, SOUND_ROW_Y + 4, C_PANEL_HI, 10)
    s.probe(img, "⑨ 鼓轨帧：PRESET 行缺席（页面背景）", 320 + 3, SOUND_ROW_Y + 4, C_BG, 10)
    s.probe_region(img, "⑨ 鼓轨帧：页眉红字（NO SOUND）", (320, SOUND_ROW_Y + 4, 1080, SOUND_ROW_Y + 32),
                   C_ERROR, 16, 200)
    s.probe(img, "⑨ 鼓轨帧：选轨条第 4 格（当前轨）UI_PANEL_SEL", *sound_sel_xy(3), C_PANEL_SEL, 10)
    sound_ring_probe(s, img, atk["rect"], "⑨ 鼓轨帧：锁定槽（ATK）环位是卡片底 UI_PANEL", C_PANEL)
    cx, cy = sound_slot_xy(atk["rect"])
    s.probe_region(img, "⑨ 鼓轨帧：锁定槽的值 `--`（UI_TEXT）", (cx - 20, cy - 9, cx + 20, cy + 9), C_TEXT, 24, 8)
    filt = sound_slot(s, 1, 4)["rect"]
    sound_ring_probe(s, img, filt, "⑨ 鼓轨帧：可编辑槽（FILT）环顶 UI_PANEL_HI", C_PANEL_HI)
    s.probe(img, "⑨ 鼓轨帧：焦点槽（FILT）描边 UI_ACCENT", filt[0] + 2, filt[1] + 66, C_YELLOW, 10)
    s.cmd("TAP %d %d" % SOUND_NAME_ROW1)
    s.expect(r"TAP miss 512,92 page=6", "⑨ 鼓轨 PRESET 行矩形 TAP miss")
    sound_select(s, 0)
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "⑨ 回轨 0（SOUND 页）")
    st = sound_stats(s)
    (s.ok if st["slots"] == 109 else s.fail)(f"⑨ 回合成轨：slots={st['slots']}（期望 109）")

    # ---------- ⑩ INSERT 槽标签随 ITYPE 重解析；编辑跨页保值 ----------
    ity = sound_flat(s, SOUND_SLOT_ITYPE)
    ins = [sound_flat(s, SOUND_SLOT_ITYPE + k) for k in (1, 2, 3, 4)]
    labels0 = [x["label"] for x in ins]
    v_it, lo_it, hi_it = sound_truth(s, SOUND_SCOPE_TRACK, ity["id"])
    want_it = v_it + 1 if v_it < hi_it else v_it - 1
    sound_drag_to(s, ity, want_it, "⑩ ITYPE 槽改值")
    (s.ok if sound_truth(s, SOUND_SCOPE_TRACK, ity["id"])[0] == want_it else s.fail)(
        f"⑩ ITYPE {v_it} → {want_it}（PARAM {ity['id']}）")
    after = [sound_slot_matches_desc(s, sound_flat(s, x["flat"])) for x in ins]
    (s.ok if all(ok for ok, _ in after) else s.fail)(
        "⑩ ITYPE 改后 INS A / INS B / INS C / MIX 四槽 present/label 重解析 == ENG DESC live："
        + " | ".join(f"{a['label']!r}→{b['label']!r}" for a, (_, b) in zip(ins, after))
        + ("" if all(ok for ok, _ in after) else f"；不符 {[m for _, (ok, m) in zip(after, after) if not ok]}"))
    (s.ok if sum(a["label"] != b["label"] for a, (_, b) in zip(ins, after)) >= 1 else s.fail)(
        "⑩ ITYPE 改后至少一个 INSERT 槽的标签变了（随 ITYPE 重解析）")
    sound_drag_to(s, ity, v_it, "⑩ ITYPE 槽拖回")
    back = [sound_slot_matches_desc(s, sound_flat(s, x["flat"])) for x in ins]
    (s.ok if all(ok for ok, _ in back) and all(b["label"] == lab for (_, b), lab in zip(back, labels0)) else s.fail)(
        "⑩ ITYPE 还原后四槽标签回到入口值：" + " | ".join(f"{lab!r}" for lab in labels0))
    atk = sound_flat(s, SOUND_SLOT_ATK)
    va, _, _ = sound_truth(s, SOUND_SCOPE_TRACK, atk["id"])
    want = sound_drag_change(s, atk, "⑩ ATK 经 KNOB 改值")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑩ UI live")
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "⑩ UI sound")
    y = sound_flat(s, SOUND_SLOT_ATK)
    (s.ok if y["value"] == want else s.fail)(f"⑩ 切页回来槽显示 ATK value={y['value']}（期望 {want}）")
    sound_truth_expect(s, atk, want, "⑩ 切页回来")
    sound_drag_to(s, atk, va, "⑩ ATK 还原")

    # ---------- ③b 12 引擎轮换：每个引擎的每个存在槽 label == ENG DESC live；P_FTYPE 只在 ANALOG ----------
    counts = {}
    for e in range(12):
        s.cmd(f"ENG TRACK 0 {e} 0")
        s.expect(rf"ENG TRACK k=0 engine={e} preset=0 OK", f"③ 换引擎 {e}（{names[e]}）")
        time.sleep(0.1)
        n = sound_structure(s, f"③ 引擎 {e}（{names[e]}）", e, False, per_card=False)
        ft = sound_slot(s, *SOUND_FTYPE)
        (s.ok if ft["present"] == (e == 0) else s.fail)(
            f"③ 引擎 {e}（{names[e]}）：P_FTYPE present={int(ft['present'])}（期望 {int(e == 0)}：仅 ANALOG）"
            f"；slots={n}")
        counts[e] = n
    s.ser.note(f"③ 12 引擎存在槽数：{counts}")
    expected_counts = (109, 107, 107, 108, 106, 108, 108, 108, 108, 108, 108, 108)
    (s.ok if tuple(counts[e] for e in range(12)) == expected_counts else s.fail)(
        f"③ 12 引擎存在槽数完整元组={tuple(counts[e] for e in range(12))}（期望 {expected_counts}）")
    s.cmd("ENG TRACK 0 0 0")
    s.expect(r"ENG TRACK k=0 engine=0 preset=0 OK", "③ 回 ANALOG")
    st = sound_stats(s)
    (s.ok if st["slots"] == 109 and st["scroll_max"] == sound_scroll_max(0) else s.fail)(
        f"③ 回 ANALOG：slots={st['slots']} scroll_max={st['scroll_max']}")

    # ---------- ⑪ 有序对 SEQ→SOUND 过渡峰值；SOUND↔SEQ ×10 往返不泄漏 ----------
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "⑪ UI seq")
    s.cmd("UI live")
    s.expect(r"UI page=live \(21\)", "⑪ UI live")
    s.cmd("UI sound")
    m = RE_SOUND_BUILD.search(s.last)
    if m is None:
        raise InjectError(f"SEQ → SOUND 的构建日志缺失：{s.last.strip()[-200:]!r}")
    inc, budget, free, ms = (int(v) for v in m.groups())
    (s.ok if free >= NAV_POOL_FLOOR else s.fail)(
        f"⑪ 有序对 SEQ（SEQ + LIVE 全建）→ SOUND：构建日志 池剩余={free}B（≥{NAV_POOL_FLOOR}）")
    (s.ok if 0 < inc <= budget == SOUND_EST and 0 < ms <= NAV_BUILD_BUDGET_MS else s.fail)(
        f"⑪ SOUND 构建日志 池增量={inc}B 预算={budget}B 耗时={ms}ms（期望 0 < 增量 ≤ 8,704、≤100ms）")
    # 12 引擎扫描给 LVGL 文本缓存留下多批新标签；一轮预热不足（首轮实测其后 5 轮才稳），先往返 5 轮。
    for _ in range(5):
        s.cmd("UI seq")
        s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "⑪ 预热：UI sound")
    free0 = nav_pool_free(s)
    for _ in range(5):                           # 起点须与下一次预热读数同处噪声带，排除单次 TLSF 碎片离群值
        s.cmd("UI seq")
        s.cmd("UI sound")
        free1 = nav_pool_free(s)
        if abs(free1 - free0) <= NAV_LEAK_NOISE:
            free0 = free1
            break
        free0 = free1
    else:
        raise InjectError("SOUND↔SEQ 预热 10 轮后池读数仍未稳定（相邻两轮 >128B）")
    per_trip = []
    for trip in range(1, NAV_LEAK_TRIPS + 1):
        s.cmd("UI seq")
        s.cmd("UI sound")
        per_trip.append(nav_pool_free(s))
    s.ser.note(f"⑪ pool_free：起点 {free0} → 逐次 {per_trip}（{NAV_LEAK_TRIPS} 次 SOUND↔SEQ 往返）")
    (s.ok if abs(free0 - per_trip[-1]) <= NAV_LEAK_NOISE else s.fail)(
        f"⑪ {NAV_LEAK_TRIPS} 次 SOUND↔SEQ 往返后 pool_free 变化 {free0} → {per_trip[-1]}"
        f"（Δ={per_trip[-1] - free0:+d}B，允许 |Δ| ≤ {NAV_LEAK_NOISE}B）")
    steps = [free0] + per_trip
    worst = max(steps[i] - steps[i + 1] for i in range(len(steps) - 1))
    (s.ok if worst <= NAV_LEAK_NOISE else s.fail)(f"⑪ 单次往返的最大池下降 {worst}B ≤ {NAV_LEAK_NOISE}B（无逐次增长）")
    st = sound_stats(s)
    (s.ok if st["slots"] == 109 and st["collapsed"] == 0 else s.fail)(
        f"⑪ 往返后重建的仪表盘：slots={st['slots']} collapsed=0x{st['collapsed']:04X}（焦点/折叠位跨重建保留）")


# ---- device 场景（5B-3）：FM-1 链路状态只读页 ----
# 几何与 page_device.c 的同名宏同源（页面区相对坐标 + 页签条 72）：行高 36、色点 x=24 r=6、
# 文字 x=48；行号 LINK 0 / PRODUCT 1 / IFACE 2 / VERSION 3 / PROTO 4 / UPGRADE 5 / STATS 6 /
# TAB5 7，升级行缺席时 STATS/TAB5 上移一行（page_device.c row_slot）。页面布局改动时先改
# 页面宏、再同步这里（与 seq_hdr_xy / param_knob_xy 同纪律）。
DEVICE_EST = 3072                 # 单对象自绘表的预算（规格 §3.3，不得上抬）
DEV_ROW_H, DEV_DOT_X, DEV_DOT_R, DEV_TEXT_X = 36, 24, 6, 48
DEV_ROW = {"link": 0, "product": 1, "iface": 2, "version": 3, "proto": 4, "upgrade": 5,
           "stats": 6, "tab5": 7}
DEV_SUPPORTED_PROTO = 12          # page_device.c DEV_PROTO_SUPPORTED（升级行判据）
DEV_TEXT_ROWS = ("product", "iface", "version", "proto", "stats")   # 已接时的 UI_TEXT 行
DEV_DASH_ROWS = ("product", "iface", "version", "proto")             # 未接时显示 `-` 的行
# `-` 行的墨量带（行文字区内 C_TEXT±16 的像素数）。page_device.c 把未接的 `-` 行画在 **UI_TEXT**
# （与真实文字行同色，不是次级色），所以只能按墨量区分：设备实测（MONO，16pt Montserrat 连字符）
# `-` 行核心 4 px（4×1 实心，x=49..52）、含抗锯齿边缘 14 px；同一帧的真实文字行（stats，随计数
# 位数）415–539 px、空行 0。带 = (2, 64)：下界排除空行（0）与单像素噪点，上界离 `-` 16×、离最短真实行 6×。
DEV_DASH_INK = (2, 64)


def device_row_box(row: str, upgrade: bool, x1: int = 900) -> tuple:
    """行 row 的文字区（屏幕绝对坐标）。upgrade = 升级行是否出现（其后的行整体下移一行）。"""
    slot = DEV_ROW[row] - (1 if row in ("stats", "tab5") and not upgrade else 0)
    y0 = 72 + slot * DEV_ROW_H
    return (DEV_TEXT_X, y0, x1, y0 + DEV_ROW_H)


def dash_ink(img, box: tuple) -> int:
    """box 内 C_TEXT±16 的像素数——`-` 行判据的墨量（见 DEV_DASH_INK）。"""
    return count_region(img, box, C_TEXT, 16)


def device_dot_xy() -> tuple:
    """连接色点中心（屏幕绝对坐标）。"""
    return (DEV_DOT_X + DEV_DOT_R, 72 + (DEV_ROW_H - 2 * DEV_DOT_R) // 2 + DEV_DOT_R)


def _kv_line(text: str, prefix: str) -> dict:
    """console 的 `<prefix> k=v k=v … version="…"` 行 → dict（引号值保留引号，便于与
    `UI DEVICE` 的 `version="…"` 逐字对照）；行缺失即 InjectError。"""
    m = re.search(rf"^{re.escape(prefix)} (.*)$", text, re.MULTILINE)
    if m is None:
        raise InjectError(f"{prefix} 回显缺失：{text.strip()[-200:]!r}")
    return dict(re.findall(r'(\w+)=("[^"]*"|\S+)', m.group(1)))


def device_truth(s: Session) -> dict:
    """链路真值口：`FM1 STATUS`（usb_fm1）/ `FM1 INFO`（会话 info，一问一答）/ `FM1 EVENTS`
    （会话 stats）。`FM1 STATUS ERR no_host` ⇒ host_ok=0（其余两口的字段按无链路处理）。"""
    s.cmd("FM1 STATUS")
    if re.search(r"^FM1 STATUS ERR no_host", s.last, re.MULTILINE):
        return {"host_ok": 0, "status": {}, "info": {}, "events": {}}
    st = _kv_line(s.last, "FM1 STATUS")
    s.cmd("FM1 INFO")
    info = {} if re.search(r"^FM1 INFO ERR", s.last, re.MULTILINE) else _kv_line(s.last, "FM1 INFO")
    s.cmd("FM1 EVENTS")
    ev = {} if re.search(r"^FM1 EVENTS ERR", s.last, re.MULTILINE) else _kv_line(s.last, "FM1 EVENTS")
    return {"host_ok": 1, "status": st, "info": info, "events": ev}


def device_projection(s: Session, tag: str) -> tuple:
    """`UI DEVICE` 逐字段对照真值：真值 → `UI DEVICE` → 真值（lo / hi 夹住投影读数）。

    单调计数器 rx/tx（会话每秒保活 ping 让它们持续增长）只要求落在 [lo, hi] 闭区间；其余
    字段必须与 **hi** 真值读数逐字相等——期间链路状态翻转（拔插）会如实判 FAIL，不放宽。
    `pings` 没有 console 真值口，只记录。返回 (投影 dict, hi 真值)；投影的 `_bad` 列出不符字段。"""
    lo = device_truth(s)
    s.cmd("UI DEVICE")
    p = _kv_line(s.last, "UI DEVICE")
    hi = device_truth(s)
    bad = []

    def eq(field: str, want: str, label: str) -> None:
        got = p.get(field)
        if got == want:
            s.ok(f"{tag} {field}={got} == {label}")
        else:
            bad.append(field)
            s.fail(f"{tag} {field}={got}（期望 {label}）")

    def rng(field: str) -> None:
        a, b, got = int(lo["status"][field]), int(hi["status"][field]), int(p[field])
        if a <= got <= b:
            s.ok(f"{tag} {field}={got} ∈ [{a}, {b}]（FM1 STATUS {field} 前后读数；保活计数器单调）")
        else:
            bad.append(field)
            s.fail(f"{tag} {field}={got} ∉ [{a}, {b}]（FM1 STATUS {field} 前后读数）")

    st, info, ev = hi["status"], hi["info"], hi["events"]
    linked = st.get("link") == "ready"
    info_ok = st.get("info") == "yes"
    eq("valid", "1", "1（provider 已注册）")
    eq("host_ok", str(hi["host_ok"]), f"{hi['host_ok']}（FM1 STATUS 有无 no_host）")
    eq("link", "1" if linked else "0", f"FM1 STATUS link={st.get('link')}")
    eq("vid", st.get("vid"), f"FM1 STATUS vid={st.get('vid')}")
    eq("pid", st.get("pid"), f"FM1 STATUS pid={st.get('pid')}")
    eq("product", st.get("product"), f"FM1 STATUS product={st.get('product')}")
    eq("midi_if", st.get("midi_if", "0") if linked else "0", f"FM1 STATUS midi_if={st.get('midi_if', '-')}")
    for f in ("ep_in", "ep_out"):     # 两口都是 `0x%02X` 字面量，直接比串
        eq(f, st.get(f, "0x00") if linked else "0x00", f"FM1 STATUS {f}={st.get(f, '-')}")
    rng("rx")
    rng("tx")
    eq("drops", st.get("drops"), f"FM1 STATUS drops={st.get('drops')}")
    eq("open_fail", st.get("open_fail"), f"FM1 STATUS open_fail={st.get('open_fail')}")
    eq("info_valid", "1" if info_ok else "0", f"FM1 STATUS info={st.get('info')}")
    eq("version", info.get("version", '""') if info_ok else '""',
       f"FM1 INFO version={info.get('version', '-')}（无 info 时为空串）")
    for f in ("nengines", "p_count", "g_count", "nstep", "pe0", "ntrk"):
        eq(f, info.get(f, "0") if info_ok else "0", f"FM1 INFO {f}={info.get(f, '-')}")
    eq("proto", (st.get("proto") if info_ok else "0"), f"FM1 STATUS proto={st.get('proto')}")
    eq("timeouts", ev.get("timeouts"), f"FM1 EVENTS timeouts={ev.get('timeouts')}")
    eq("stray", ev.get("stray"), f"FM1 EVENTS stray={ev.get('stray')}")
    eq("events_total", ev.get("total"), f"FM1 EVENTS total={ev.get('total')}")
    eq("watch_on", "0" if st.get("watch", "0") == "0" else "1", f"FM1 STATUS watch={st.get('watch')}")
    s.ser.note(f"{tag} pings={p.get('pings')}（无 console 真值口，仅记录）")
    p["_bad"] = bad
    return p, hi


def device_stable_fields(proj: dict) -> dict:
    """`UI DEVICE` 里不随保活变化的字段（TAP 前后「状态不变」的比较口径）。"""
    return {k: v for k, v in proj.items() if k not in ("rx", "tx", "pings", "_bad")}


def run_device(s: Session) -> None:
    """device 场景（5B-3）：FM-1 链路状态只读页——投影真值对照、池、TAP miss、导航与像素。

    ① 自动判定链路条件（`FM1 STATUS link=ready|none`）：`UI DEVICE` 逐字段 == `FM1 STATUS` /
       `FM1 INFO` / `FM1 EVENTS`（rx/tx 为单调计数器，只要求落在投影前后两次读数之间），并按
       条件断言已接（info_valid=1、version 前缀 `FELUCCA SLOOP 2.`、proto=12、watch_on=1）或
       未接（info_valid=0、`-` 行、协议字段全 0）；`FM1 STATUS need_upgrade` 与升级行只共享
       协议项（前者另查版本前缀 `FELUCCA SLOOP 2.8`，`state_link_t` 未带该位——5C 对齐）；
    ② `UI MEM page id=19 title=DEVICE est=3072 delta ≤ est build_ms ≤100`、Σest 92,160、
       registered=13（5D-2 Task 6 页表：13 页 / 8 组）、构建日志；`SEQ → DEVICE` 有序对池剩余 ≥4,096；`UI seq ↔ UI device`
       往返（热身 2 组后 10 次，|Δ| ≤128B、单次 ≤128B——**池往返判据对池历史敏感（DI-71/DI-72）**，
       越限按「记录不隐藏 + 同顺序复跑一次」留档，阈值不放宽）；
    ③ TAP 若干点 ⇒ `TAP miss … page=19`，STATE/ENG 快照与投影（除计数器）不变；`UI device` /
       `UI system` 同组切换不重建、`UI Device`（非精确大写）仍是切页而 `UI DEVICE` 只读打印；
       `UI TAB SYS` 落在 SYS 成员、`UI SUB 1` 到 DEVICE、`UI SUB 2` 越界；
    ④ 截屏 + 像素锚点：色点（已接 = 强调色 / 未接 = 次级文本色）、行文字（未接的 `-` 行与真实文字同色，
       按 C_TEXT 墨量带 DEV_DASH_INK 判，并用同一帧的真实文字行 / 空行自证判别力）、升级行仅在需要时
       出现（不需要时整页无 UI_ERROR 像素、末行之后为页面底色）。
    入口快照（页 / 选中轨 / autosave）在 `try/finally` 还原；场景不改工程、不动 autosave、
    不写 flash；runner 级 `LIVEHASH` 入口==出口另由收口按入口哈希自证。"""
    s.cmd("UI")
    m = re.search(r"UI page=(\w+) \((\d+)\)", s.last)
    entry_page = (m.group(1), m.group(2))
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    s.cmd("STORE STATS")
    auto0 = s.snap_int(r"autosave=(\d)")
    ensure_stopped(s)
    entry_hash = live_hash(s)
    resets0 = s.resets

    def restore() -> None:
        if s.resets != resets0:
            s.ser.note("device 收口：本轮发生截屏复位（设备已从 flash 恢复）——跳过还原与 "
                       "LIVEHASH 自证；主循环重跑会重新拍入口快照")
            return
        try:
            s.cmd("STATE SNAP")
            if s.snap_int(r"selected_track=(\d+)") != entry_sel:
                select_track(s, entry_sel)
            s.cmd(f"UI {entry_page[0]}")
            s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "收口：回入口页")
            exit_hash = live_hash(s)
            (s.ok if exit_hash == entry_hash else s.fail)(
                f"⑤ LIVEHASH 入口 {entry_hash:08X} == 出口 {exit_hash:08X}（场景自证）")
            s.cmd("STORE STATS")
            (s.ok if s.snap_int(r"autosave=(\d)") == auto0 else s.fail)(
                f"⑤ autosave={auto0} 全程未动（场景不改工程）")
        except InjectError as e:
            s.ser.note(f"device 收口还原未完成：{e}")
            s.fail(f"收口还原未完成：{e}")

    try:
        # ---------- ① 链路条件自动判定 + 投影逐字段对照 ----------
        proj, hi = device_projection(s, "①")
        if hi["host_ok"] == 0:
            raise InjectError("FM1 STATUS ERR no_host：USB host 未就绪，无法判定链路条件")
        linked = hi["status"].get("link") == "ready"
        info_ok = hi["status"].get("info") == "yes"
        cond = "connected" if linked else "no-link"
        s.ser.note(f"① 链路条件：FM1 STATUS {hi['status']} / FM1 INFO {hi['info']} "
                   f"⇒ 本轮按 **{cond}** 断言")
        (s.ok if not proj["_bad"] else s.fail)(
            f"① UI DEVICE 投影与真值口逐字段一致（不符 {len(proj['_bad'])} 项：{proj['_bad']}）")
        proto = int(proj["proto"])
        if linked:
            (s.ok if info_ok else s.fail)(f"① 已接：info_valid={proj['info_valid']}（期望 1）")
            (s.ok if proj["version"].startswith('"FELUCCA SLOOP 2.') else s.fail)(
                f"① 已接：version={proj['version']}（前缀 FELUCCA SLOOP 2.）")
            (s.ok if proto == DEV_SUPPORTED_PROTO else s.fail)(
                f"① 已接：proto={proto}（期望 {DEV_SUPPORTED_PROTO}）")
            (s.ok if proj["watch_on"] == "1" else s.fail)(
                f"① 已接：watch_on={proj['watch_on']}（期望 1：会话保活已开）")
            (s.ok if proj["product"] != "-" else s.fail)(
                f"① 已接：product={proj['product']}（非空）")
        else:
            (s.ok if proj["info_valid"] == "0" and proj["version"] == '""' else s.fail)(
                f"① 未接：info_valid={proj['info_valid']} version={proj['version']}（期望 0 / 空）")
            zeros = {f: proj[f] for f in ("proto", "nengines", "p_count", "g_count", "nstep", "pe0", "ntrk")
                     if proj[f] != "0"}
            (s.ok if not zeros else s.fail)(f"① 未接：协议字段全 0（不符 {zeros}）")
            (s.ok if proj["watch_on"] == "0" else s.fail)(f"① 未接：watch_on={proj['watch_on']}（期望 0）")
            (s.ok if proj["product"] == "-" and proj["vid"] == "0x0000" else s.fail)(
                f"① 未接：product={proj['product']} vid={proj['vid']}（期望 - / 0x0000）")
        upgrade = linked and (not info_ok or proto != DEV_SUPPORTED_PROTO)
        if linked and info_ok:
            (s.ok if hi["status"].get("need_upgrade") == ("1" if upgrade else "0") else s.fail)(
                f"① 升级判据（与 need_upgrade 的协议项同源）：link && (!info_valid || proto != {DEV_SUPPORTED_PROTO}) ⇒ "
                f"upgrade={int(upgrade)} == FM1 STATUS need_upgrade={hi['status'].get('need_upgrade')}")

        # ---------- ② 结构 / 池：UI MEM、构建日志、有序对、往返 ----------
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "② 起点 SEQ（只建 SEQUENCER）")
        s.cmd("UI device")
        m = re.search(r"页面构建 page=DEVICE\(19\) 池增量=(\d+)B 预算=(\d+)B 池剩余=(\d+)B 耗时=(\d+)ms",
                      s.last)
        if m is None:
            raise InjectError(f"② UI device 的构建日志缺失：{s.last.strip()[-200:]!r}")
        inc, budget, free, ms = (int(v) for v in m.groups())
        s.expect(r"UI page=device \(19\)", "② UI device → DEVICE(19)")
        (s.ok if 0 < inc <= budget == DEVICE_EST else s.fail)(
            f"② DEVICE 构建日志 池增量={inc}B 预算={budget}B（期望 0 < 增量 ≤ {DEVICE_EST:,}，不得上抬）")
        (s.ok if 0 < ms <= NAV_BUILD_BUDGET_MS else s.fail)(
            f"② DEVICE 构建 耗时={ms}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}）")
        mem = param_mem(s)
        state_, est, delta = mem["pages"].get(19, ("?", 0, 0))
        (s.ok if state_ == "built" and est == DEVICE_EST and 0 < delta <= est else s.fail)(
            f"② UI MEM page id=19 title=DEVICE state={state_} est={est} delta={delta}"
            f"（期望 built / {DEVICE_EST:,} / 0<delta≤est）")
        bm = re.search(r"UI MEM page id=19 title=DEVICE state=built est=3072 delta=\d+ build_ms=(\d+)", s.last)
        (s.ok if bm and 0 < int(bm.group(1)) <= NAV_BUILD_BUDGET_MS else s.fail)(
            f"② DEVICE build_ms={bm.group(1) if bm else '?'}（期望 0 < x ≤{NAV_BUILD_BUDGET_MS}）")
        (s.ok if mem["head"]["registered"] == len(NAV_ORDER) and mem["head"]["built"] == 1
         and mem["head"]["failed"] == 0 and mem["head"]["sum_est"] == NAV_SUM_EST else s.fail)(
            f"② UI MEM registered={mem['head']['registered']} built={mem['head']['built']} "
            f"failed={mem['head']['failed']} sum_est={mem['head']['sum_est']}"
            f"（期望 {len(NAV_ORDER)} / 1 / 0 / {NAV_SUM_EST:,}）")
        g = mem["groups"]["SYS"]
        (s.ok if g["built"] == 1 and g["sum_est"] == 10240 + DEVICE_EST else s.fail)(
            f"② GROUP SYS built={g['built']} sum_est={g['sum_est']}（期望 1 / {10240 + DEVICE_EST:,}）")
        (s.ok if mem["head"]["group"] == "SYS" else s.fail)(
            f"② UI MEM group={mem['head']['group']}（期望 SYS：DEVICE 是 SYS 组成员）")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "② UI seq")
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "② UI live（SEQ 两页全建）")
        s.cmd("UI device")
        m = re.search(r"页面构建 page=DEVICE\(19\) 池增量=(\d+)B 预算=(\d+)B 池剩余=(\d+)B 耗时=(\d+)ms",
                      s.last)
        if m is None:
            raise InjectError(f"② SEQ → DEVICE 的构建日志缺失：{s.last.strip()[-200:]!r}")
        inc, budget, free, ms = (int(v) for v in m.groups())
        (s.ok if free >= NAV_POOL_FLOOR else s.fail)(
            f"② 有序对 SEQ（SEQ+LIVE 全建）→ DEVICE：池剩余={free}B（≥{NAV_POOL_FLOOR:,}）")
        (s.ok if 0 < inc <= budget == DEVICE_EST and 0 < ms <= NAV_BUILD_BUDGET_MS else s.fail)(
            f"② SEQ → DEVICE 构建日志 池增量={inc}B 预算={budget}B 耗时={ms}ms")
        # 往返泄漏（R34 口径）：冷态首组有一次性的文本缓存，先热身 2 组（每组 5 轮）再取 10 轮首末差。
        for _ in range(2):
            for _ in range(5):
                s.cmd("UI seq")
                s.cmd("UI device")
        s.expect(r"UI page=device \(19\)", "② 热身 2 组后：UI device")
        free0 = nav_pool_free(s)
        per_trip = []
        for trip in range(1, NAV_LEAK_TRIPS + 1):
            s.cmd("UI seq")
            s.cmd("UI device")
            per_trip.append(nav_pool_free(s))
        s.ser.note(f"② pool_free：热身 2 组后起点 {free0} → 逐次 {per_trip}"
                   f"（{NAV_LEAK_TRIPS} 次 SEQ↔DEVICE 往返；判据对池历史敏感，见 DI-71/DI-72）")
        steps = [free0] + per_trip
        worst = max(steps[i] - steps[i + 1] for i in range(len(steps) - 1))
        s.ser.note(f"② 单次往返最大池下降 {worst}B")
        (s.ok if abs(free0 - per_trip[-1]) <= NAV_LEAK_NOISE else s.fail)(
            f"② {NAV_LEAK_TRIPS} 次 SEQ↔DEVICE 往返后 pool_free 变化 {free0} → {per_trip[-1]}"
            f"（Δ={per_trip[-1] - free0:+d}B，允许 |Δ| ≤ {NAV_LEAK_NOISE}B）")
        (s.ok if worst <= NAV_LEAK_NOISE else s.fail)(
            f"② 单次往返的最大池下降 {worst}B ≤ {NAV_LEAK_NOISE}B（无逐次增长）")

        # ---------- ③ TAP miss / 导航 / 大小写规则 ----------
        s.cmd("UI")
        s.expect(r"UI page=device \(19\)", "③ 起点 DEVICE")
        st1 = nav_state_fields(s)
        eng1 = nav_eng_snapshot(s)
        p1 = device_stable_fields(device_projection(s, "③ 前")[0])
        for xy in (device_dot_xy(), (100, 90), (640, 300), (1200, 650), (0, 72), (640, 719)):
            s.cmd("TAP %d %d" % xy)
            s.expect(rf"TAP miss {xy[0]},{xy[1]} page=19", f"③ TAP {xy} → miss")
        nav_same(s, "③ STATE SNAP", st1, nav_state_fields(s))
        nav_same(s, "③ ENG SNAP", eng1, nav_eng_snapshot(s))
        p2 = device_stable_fields(device_projection(s, "③ 后")[0])
        nav_same(s, "③ UI DEVICE 投影（除计数器）", p1, p2)
        s.cmd("UI")
        s.expect(r"UI page=device \(19\)", "③ TAP 后仍 DEVICE")
        # 同组切换：SYSTEM 首建、DEVICE 不重建（回显无构建日志、UI MEM 的 DEVICE delta 不变——
        # 与紧邻切换前的读数比，前面的有序对/往返已经重建过 DEVICE）；再回 DEVICE 同样不重建
        delta = param_mem(s)["pages"].get(19, ("?", 0, -1))[2]
        s.cmd("UI system")
        s.expect(r"UI page=system \(14\)", "③ UI system（同组，SYSTEM 首建）")
        mem_sys = param_mem(s)
        (s.ok if mem_sys["groups"]["SYS"]["built"] == 2
         and mem_sys["pages"].get(19, ("?",))[2] == delta else s.fail)(
            f"③ 同组：SYS built={mem_sys['groups']['SYS']['built']} DEVICE delta="
            f"{mem_sys['pages'].get(19, ('?', 0, -1))[2]}（期望 2 / {delta}：DEVICE 未重建）")
        s.cmd("UI device")
        s.expect(r"UI page=device \(19\)", "③ UI device（同组，不重建）")
        (s.ok if "页面构建" not in s.last else s.fail)("③ UI device 回显无构建日志（同组切换只改显隐）")
        # 大小写规则：只有精确 `UI DEVICE` 是只读投影；其它大小写都是页名（切页）
        s.cmd("UI Device")
        s.expect(r"UI page=device \(19\)", "③ UI Device（非精确大写）= 切页")
        (s.ok if "UI DEVICE valid=" not in s.last else s.fail)("③ UI Device 不打印投影")
        s.cmd("UI DEVICE")
        s.expect(r"^UI DEVICE valid=1 ", "③ UI DEVICE（精确大写）= 只读投影")
        (s.ok if "UI page=" not in s.last else s.fail)("③ UI DEVICE 不切页")
        s.expect(rf"link={1 if linked else 0} ", "③ UI DEVICE link 与链路条件一致")
        s.cmd("UI TAB SYS")
        s.expect(r"UI TAB SYS page=(?:system|device) \((?:14|19)\)", "③ UI TAB SYS 落在 SYS 成员")
        s.cmd("UI SUB 1")
        s.expect(r"UI SUB 1 page=device \(19\)", "③ UI SUB 1 → DEVICE")
        s.cmd("UI SUB 2")
        s.expect(r"UI ERR sub 2", "③ UI SUB 2 越界（SYS 两成员）")
        s.cmd("UI")
        s.expect(r"UI page=device \(19\)", "③ 越界注入不改页")

        # ---------- ④ 截屏 + 像素锚点 ----------
        time.sleep(0.15)  # ≥5 拍：页签条与行文本刷新稳定
        img = s.capture("device")
        dot = device_dot_xy()
        s.probe(img, f"④ 色点（{cond}）", *dot, C_YELLOW if linked else C_TEXT_DIM)
        s.probe_region(img, f"④ 行 0 文字（{'CONNECTED' if linked else 'NO LINK'}）",
                       device_row_box("link", upgrade, 400), C_YELLOW if linked else C_TEXT_DIM, 16, 80)
        for row in (DEV_TEXT_ROWS if linked else DEV_DASH_ROWS):
            box = device_row_box(row, upgrade)
            if linked:
                s.probe_region(img, f"④ 行 y={box[1]} 文字（{row}）", box, C_TEXT, 16, 40)
                continue
            # `-` 行与真实文字同色（UI_TEXT），按墨量带判：空行 / 真实文字行都必须落在带外
            n = dash_ink(img, box)
            (s.ok if DEV_DASH_INK[0] <= n <= DEV_DASH_INK[1] else s.fail)(
                f"④ 行 y={box[1]} 文字（{row}）：`-` 行 {C_TEXT}±16 墨 {n}"
                f"（期望 {DEV_DASH_INK[0]}..{DEV_DASH_INK[1]}）")
        if not linked:
            # 判据自证（同一帧）：带外两侧都不得被判成 `-` 行——真实文字行（stats）在上界之上、
            # 空行（TAB5 之后）在下界之下；任一侧落回带内即探针失去判别力
            n_real = dash_ink(img, device_row_box("stats", upgrade))
            (s.ok if n_real > DEV_DASH_INK[1] else s.fail)(
                f"④ 判据判别力：真实文字行（stats）墨 {n_real} > 上界 {DEV_DASH_INK[1]}（不被当成 `-` 行）")
            tab5_box = device_row_box("tab5", upgrade)
            n_empty = dash_ink(img, (0, tab5_box[3], 1280, tab5_box[3] + DEV_ROW_H))
            (s.ok if n_empty < DEV_DASH_INK[0] else s.fail)(
                f"④ 判据判别力：空行（TAB5 之后）墨 {n_empty} < 下界 {DEV_DASH_INK[0]}（不被当成 `-` 行）")
        s.probe_region(img, "④ TAB5 行（次级文本色）", device_row_box("tab5", upgrade), C_TEXT_DIM, 16, 40)
        page_box = (0, 72, 1280, 72 + len(DEV_ROW) * DEV_ROW_H)
        n_err = count_region(img, page_box, C_ERROR, 16)
        if upgrade:
            s.probe_region(img, "④ 升级行（UI_ERROR，仅需要时出现）",
                           device_row_box("upgrade", True), C_ERROR, 16, 40)
        else:
            (s.ok if n_err == 0 else s.fail)(
                f"④ 升级行缺席（{cond}）：页面区 {page_box} 内 UI_ERROR 像素 {n_err}（期望 0）")
            last = device_row_box("tab5", upgrade)
            empty = (0, last[3], 1280, last[3] + DEV_ROW_H)
            ink = 1280 * DEV_ROW_H - count_region(img, empty, C_BG, 2)
            (s.ok if ink == 0 else s.fail)(
                f"④ TAB5 行之后的一行是页面底色（{empty} 内非底色像素 {ink}，期望 0：升级行不占位）")
        s.probe(img, "④ 组签选中（SYS）", *C_TAB_SYS, C_YELLOW)
        s.probe(img, "④ 子签选中（DEVICE）", *C_TAB_DEVICE, C_YELLOW)
        s.probe(img, "④ 子签未选中（SYSTEM）", *C_TAB_SYSTEM, C_PANEL_HI, 10)
        s.probe(img, "④ 子签槽 2 为空（SYS 两页）", *sub_tab_probe(2), C_PANEL, 10)
    finally:
        restore()



# ==================================================================================================
# sync（5C-3 Task 4，ADR-014）：双模式切换往返、编辑经 companion 执行端下发（`FM1 GET` 读回）、乐观更新与同 key
# 合并、联动下未映射命令的拒绝、[操作员] FM-1 旋钮 push 与拔插、Device/Sound 截屏像素；FM-1 **写前捕获** + 收尾经
# 执行端还原并逐项核对（spec §5 硬规则）。全部 FM-1 写都走 companion 执行端（UI 手势 / `PARAM` / `PARAM GLOBAL` /
# 选择器 / Mixer），场景不发 `FM1 SET` / `SYNC ENQUE` / `LIVE op ≠ 0`。
# 真值口：`FM1 GET <scope> <id>`（scope 0 = FM-1 **选中轨**的参数、scope 1 = 全局）/ `FM1 TRACKDUMP <k>`（该轨
# 引擎·预置 + 71 参数）/ `FM1 TRACKMIX <k>`（level + mute）/ `FM1 EVENTS`（push 计数）/ `SYNC SNAP` / `SYNC LIVE` /
# `SYNC STATS` / `ENG SNAP` / `STORE LIVEHASH`。
# ==================================================================================================
SYNC_P_SAMPLE = (1, 9, 25, 39, 63)     # `SYNC SNAP` 每轨抽样的 5 个参数（console.c sync_print_snap 同源）
SYNC_G_SAMPLE = (0, 1, 25, 27, 29)     # 5 个抽样全局
SYNC_G_BPM, SYNC_G_SWING, SYNC_G_DRLVL, SYNC_P_ATK = 0, 1, 25, 1
SYNC_QUEUE_S = 3.0                     # 队列排空轮询上限
SYNC_RELOAD_S = 6.0                    # RELOAD push / 初载落地轮询上限
SYNC_LINK_S = 30.0                     # 截屏复位后等链路与快照就绪
SYNC_OP_WAIT_S, SYNC_REPLUG_WAIT_S = 60.0, 120.0
# Device 页模式块（page_device.c：行 14..17 = MODE / 提示 / SYNC / SNAP；按钮在 MODE/提示两行右侧，与绘制同源）
DEV_MODE_ROW = 14
DEV_BTN_XY = (960 + (1280 - 960 - 24) // 2, 72 + DEV_MODE_ROW * DEV_ROW_H + 4 + (72 - 9) // 2)
DEV_BTN_BOX = (968, 72 + DEV_MODE_ROW * DEV_ROW_H + 8, 1252, 72 + (DEV_MODE_ROW + 2) * DEV_ROW_H - 8)
DEV_MODE_BOX = (DEV_TEXT_X, 72 + DEV_MODE_ROW * DEV_ROW_H, 900, 72 + (DEV_MODE_ROW + 1) * DEV_ROW_H)
DEV_HINT_BOX = (DEV_TEXT_X, 72 + (DEV_MODE_ROW + 1) * DEV_ROW_H, 900, 72 + (DEV_MODE_ROW + 2) * DEV_ROW_H)
DEV_SYNC_BOX = (DEV_TEXT_X, 72 + (DEV_MODE_ROW + 2) * DEV_ROW_H, 1280, 72 + (DEV_MODE_ROW + 3) * DEV_ROW_H)
DEV_SNAP_BOX = (DEV_TEXT_X, 72 + (DEV_MODE_ROW + 3) * DEV_ROW_H, 900, 72 + (DEV_MODE_ROW + 4) * DEV_ROW_H)
DEV_HINT_LOCAL, DEV_HINT_STALE = "FM-1 CONNECTED - TAP TO SWITCH", "FM-1 NOT CONNECTED"
SOUND_HINT_BOX = (16, SOUND_TAB + 46, 1088, SOUND_TAB + 72)   # Sound 页提示/读数行（拒绝提示顶替 ZOOM 读数）
# 5D-2 Task 2 起行内多一个 note_dropped=（位于 dropped_on_disconnect 与 queue 之间）；固件与脚本同批
# 交付，这里要求新格式（旧固件的 STATS 行不再匹配——跨版本混跑不在门禁口径内）
RE_SYNC_STATS = re.compile(r"SYNC STATS enqueued=(\d+) coalesced=(\d+) sent=(\d+) acked=(\d+) timed_out=(\d+) "
                           r"retried=(\d+) dropped=(\d+) dropped_on_disconnect=(\d+) note_dropped=(\d+) "
                           r"queue=(\d+)/(\d+) retries=(\d+)")


def _fm1_get_parse(text: str, scope: int, pid: int) -> int:
    m = re.search(rf"^FM1 GET scope={scope} id={pid} value=(-?\d+)", text, re.MULTILINE)
    if m is None:
        raise InjectError(f"FM1 GET {scope} {pid} 回显异常：{text.strip()[-160:]!r}")
    return int(m.group(1))


def fm1_get(s: Session, scope: int, pid: int) -> int:
    """`FM1 GET <scope> <id>`（只读）：scope 0 = FM-1 **选中轨**的参数、scope 1 = 全局。"""
    s.cmd(f"FM1 GET {scope} {pid}")
    return _fm1_get_parse(s.last, scope, pid)


def _fm1_trackdump_parse(text: str, k: int) -> dict:
    head = re.search(rf"^FM1 TRACKDUMP track={k} engine=(\d+) preset=(\d+) p_count=(\d+)", text, re.MULTILINE)
    if head is None:
        raise InjectError(f"FM1 TRACKDUMP {k} 回显异常：{text.strip()[-160:]!r}")
    p = {int(i): int(v) for i, v in re.findall(r"^P(\d+)=(-?\d+)", text, re.MULTILINE)}
    if len(p) != int(head.group(3)) or not p:
        raise InjectError(f"FM1 TRACKDUMP {k} 参数行不全（{len(p)}/{head.group(3)}）")
    return {"engine": int(head.group(1)), "preset": int(head.group(2)), "p_count": int(head.group(3)), "p": p}


def fm1_trackdump(s: Session, k: int) -> dict:
    """`FM1 TRACKDUMP <k>`（只读）：轨 k 的引擎 / 预置 / 71 个参数。"""
    s.cmd(f"FM1 TRACKDUMP {k}")
    return _fm1_trackdump_parse(s.last, k)


def _fm1_trackmix_parse(text: str, k: int) -> tuple:
    m = re.search(rf"^FM1 TRACKMIX track={k} level=(-?\d+) mute=(\d)", text, re.MULTILINE)
    if m is None:
        raise InjectError(f"FM1 TRACKMIX {k} 回显异常：{text.strip()[-160:]!r}")
    return int(m.group(1)), int(m.group(2))


def fm1_trackmix(s: Session, k: int) -> tuple:
    """`FM1 TRACKMIX <k>`（只读）：(level, mute)——合成轨 level = P_LEVEL、鼓轨 level = G_DRLVL。"""
    s.cmd(f"FM1 TRACKMIX {k}")
    return _fm1_trackmix_parse(s.last, k)


def _sync_live_parse(text: str) -> dict:
    m = re.search(r"^SYNC LIVE valid=(\d) playing=(\d) play_asked=\d song_mode=(\d) flags=0x([0-9A-Fa-f]+) "
                  r"flags2=0x([0-9A-Fa-f]+) bpm=(-?\d+) section=(\S) asked=\S chain=(\d+)/(\d+) "
                  r"mutes=0x([0-9A-Fa-f]+) solos=0x([0-9A-Fa-f]+) recs=0x([0-9A-Fa-f]+) sel=(\d).*?stored=0x([0-9A-Fa-f]+)",
                  text, re.MULTILINE)
    if m is None:
        raise InjectError(f"SYNC LIVE 回显异常：{text.strip()[-200:]!r}")
    return {"valid": int(m.group(1)), "playing": int(m.group(2)), "bpm": int(m.group(6)),
            "section": m.group(7), "mutes": int(m.group(10), 16), "solos": int(m.group(11), 16),
            "recs": int(m.group(12), 16), "sel": int(m.group(13)),
            # 5D-1b Task 5（sync ⑩）：SONG 模式 / REC·SONG REC·undo·redo 位 / chain n,i / 存好的 section 位图
            "song_mode": int(m.group(3)), "flags": int(m.group(4), 16), "flags2": int(m.group(5), 16),
            "chain": (int(m.group(8)), int(m.group(9))), "stored": int(m.group(14), 16),
            # 每轨 LEN（`SYNC LIVE T<t> step=… len=…` 行）：FM-1 工作程序的一部分（section 装载 / op 8 组会改它），
            # 跨场景还原（song 的 ⓪ 捕获、seq ⑨ 的手势窗口）必须按轨逐项对齐，不能只看步数据。
            "len": {int(t): int(n) for t, n in re.findall(
                r"^SYNC LIVE T(\d+) step=\d+ len=(\d+)", text, re.MULTILINE)}}


def sync_live(s: Session) -> dict:
    """`SYNC LIVE`（只读）：LIVE 快照里场景用到的字段（含每轨 `len`，见 `_sync_live_parse`）。"""
    s.cmd("SYNC LIVE")
    return _sync_live_parse(s.last)


def _sync_snap_parse(text: str) -> dict:
    head = re.search(r"^SYNC SNAP valid=(\d) stale=(\d) reload=(\d) version=(\d+) info=(\w+) p=(\d+) g=(\d+) "
                     r"loads=(\d+) failed=(\d+) step=(\w+)", text, re.MULTILINE)
    push = re.search(r"^SYNC SNAP PUSH changed=(\d+) track_changed=(\d+) reload=(\d+) step_changed=(\d+) "
                     r"live_polls=(\d+) last=(.*)$", text, re.MULTILINE)
    if head is None or push is None:
        raise InjectError(f"SYNC SNAP 回显异常：{text.strip()[-200:]!r}")
    trk = {}
    for k, e, pr, lv, mu, sel, pairs in re.findall(
            r"^SYNC SNAP T(\d) engine=(\d+) preset=(\d+) level=(-?\d+) mute=(\d) sel=(\d)((?: p\d+=-?\d+)+)", text, re.M):
        trk[int(k)] = {"engine": int(e), "preset": int(pr), "level": int(lv), "mute": int(mu), "sel": int(sel),
                       "params": {int(i): int(v) for i, v in re.findall(r" p(\d+)=(-?\d+)", pairs)}}
    g = {int(i): int(v) for i, v in re.findall(r" g(\d+)=(-?\d+)", re.search(r"^SYNC SNAP G(.*)$", text, re.M).group(1))}
    last = re.search(r"cmd=(\d+) a0=(\d+) a1=(\d+) value=(-?\d+)", push.group(6))
    return {"valid": int(head.group(1)), "stale": int(head.group(2)), "reload": int(head.group(3)),
            "loads": int(head.group(8)), "failed": int(head.group(9)),
            "push": {"changed": int(push.group(1)), "track_changed": int(push.group(2)), "reload": int(push.group(3)),
                     "step_changed": int(push.group(4)), "last": last.groups() if last else None},
            "trk": trk, "g": g}


def sync_snap(s: Session) -> dict:
    """`SYNC SNAP`（只读，不发帧）：设备快照——valid/stale/loads、push 计数、每轨 engine/preset/level/mute/sel +
    5 个抽样参数（`SYNC_P_SAMPLE`）、5 个抽样全局（`SYNC_G_SAMPLE`）。"""
    s.cmd("SYNC SNAP")
    return _sync_snap_parse(s.last)


def sync_mode(s: Session) -> dict:
    """`SYNC MODE`（无参，只读）：mode / valid / stale / queue。"""
    s.cmd("SYNC MODE")
    m = re.search(r"^SYNC MODE mode=(\w+) valid=(\d) stale=(\d) queue=(\d+)", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"SYNC MODE 回显异常：{s.last.strip()[-160:]!r}")
    return {"mode": m.group(1), "valid": int(m.group(2)), "stale": int(m.group(3)), "queue": int(m.group(4))}


def sync_stats(s: Session) -> dict:
    """`SYNC STATS`（只读）：fm1_ctrl 队列统计。"""
    s.cmd("SYNC STATS")
    m = RE_SYNC_STATS.search(s.last)
    if m is None:
        raise InjectError(f"SYNC STATS 回显异常：{s.last.strip()[-160:]!r}")
    keys = ("enqueued", "coalesced", "sent", "acked", "timed_out", "retried", "dropped", "dropped_on_disconnect",
            "note_dropped", "queue", "cap", "retries")
    return dict(zip(keys, (int(v) for v in m.groups())))


def fm1_events(s: Session) -> dict:
    """`FM1 EVENTS`（只读）：会话 push 计数（total/changed/reload/step_changed/track_changed/timeouts/stray）与最后一条。"""
    s.cmd("FM1 EVENTS")
    m = re.search(r"^FM1 EVENTS total=(\d+) changed=(\d+) reload=(\d+) step_changed=(\d+) track_changed=(\d+) "
                  r"timeouts=(\d+) stray=(\d+) last=(?:cmd=(\d+) scope=(\d+) id=(\d+) value=(-?\d+))?(\w*)", s.last, re.M)
    if m is None:
        raise InjectError(f"FM1 EVENTS 回显异常：{s.last.strip()[-160:]!r}")
    keys = ("total", "changed", "reload", "step_changed", "track_changed", "timeouts", "stray")
    out = dict(zip(keys, (int(v) for v in m.groups()[:7])))
    out["last"] = None
    if m.group(8) is not None:      # group 8..11 = cmd / scope / id / value（1 起）
        out["last"] = tuple(int(v) for v in m.groups()[7:11])
    return out


def sync_out_muted(s: Session) -> int:
    s.cmd("ENG OUT")
    return s.snap_int(r"muted=(\d)")


def sync_wait(read, pred, timeout: float):
    """有界轮询：read() 取读数、pred 判定；返回最后读数（超时由调用方断言，失败方向是 FAIL）。"""
    t0 = time.monotonic()
    v = read()
    while not pred(v) and time.monotonic() - t0 < timeout:
        time.sleep(0.02)
        v = read()
    return v


def sync_wait_queue(s: Session, timeout: float = SYNC_QUEUE_S) -> dict:
    """等 fm1_ctrl 队列排空（`queue=0`，含在飞），返回此时的统计。"""
    return sync_wait(lambda: sync_stats(s), lambda st: st["queue"] == 0, timeout)


def sync_wait_quiet(s: Session, settle: float = 0.4, timeout: float = SYNC_QUEUE_S) -> dict:
    """等队列排空且 `enqueued` 在 settle 秒内不再变化，返回最后一次统计。

    计数窗口的基线不能只等 `queue=0`：RELOAD push 会让 fm1_state 的 SONG 刷新另起一组
    **设备读**（BK LIST + 分块 GET），它与场景编辑共用 fm1_ctrl 队列。队列刚空的瞬间刷新组
    可能还没入队，窗口里就会混进它的条数（sync ⑩h 的 `+12` 实测 13：多出的是刷新 LIST）。
    这里等到「队列空 + 无新入队」的静默期再取基线；返回值的 enqueued 才是窗口起点。"""
    deadline = time.monotonic() + timeout
    last = sync_stats(s)
    last_enq = last["enqueued"]
    stable_since = time.monotonic()
    while time.monotonic() < deadline:
        if last["queue"] != 0 or last["enqueued"] != last_enq:
            last_enq = last["enqueued"]
            stable_since = time.monotonic()
        elif time.monotonic() - stable_since >= settle:
            return last
        time.sleep(0.1)
        last = sync_stats(s)
    return last


def sync_hold_count(s: Session, command: str, echo: str, label: str,
                    timeout: float = 15.0) -> tuple:
    """在一次批写里 `SYNC HOLD on → command → SYNC STATS → SYNC HOLD off`，返回 (基线统计, 窗口终值 enqueued)。

    基线先 `sync_wait_quiet`（队列空 + enqueued 静默）——RELOAD push 触发的 SONG 刷新组是另一路
    生产者，只等 `queue=0` 会把它的 LIST/GET 算进窗口（sync ⑩h 实测 +13、seq ⑨a +16）。HOLD 期间
    队列不发送 ⇒ 窗口里没有本组的 RELOAD push、也就没有新刷新组；四条命令在同一个批写里处理，
    HOLD 只持续几条命令的处理时间，不会让组内后续 op 8 的 RELOAD 越过 300ms 自源信用窗（拖久了会
    被当外源做整份重载，`SYNC SNAP loads` 上升）。`echo` 是 command 的回显断言（不含提示符）。"""
    base = sync_wait_quiet(s, settle=0.6)
    s.cmd_batch(["SYNC HOLD on", command, "SYNC STATS", "SYNC HOLD off"], timeout=timeout)
    s.expect(r"^SYNC HOLD on", f"{label}：SYNC HOLD on（计数窗口）")
    s.expect(echo, label)
    m = re.search(r"^SYNC STATS enqueued=(\d+) ", s.last, re.MULTILINE)
    if m is None:
        raise InjectError(f"{label}：批写里缺少 SYNC STATS 行：{s.last.strip()[-200:]!r}")
    s.expect(r"^SYNC HOLD off", f"{label}：SYNC HOLD off")
    return base, int(m.group(1))


def sync_device_select(s: Session, track: int) -> None:
    """经 Sound 页选轨条 TAP（`CMD_SELECT_TRACK` → TRACK 27）改 **FM-1** 选中轨并等 LIVE 落地。"""
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", f"选轨：UI sound")
    s.cmd("TAP %d %d" % sound_sel_tap_xy(track))
    s.expect(rf"-> TRACKS select track={track} CMD_SELECT_TRACK", f"选轨：TAP 选轨条 track={track}")
    sync_wait_queue(s)
    lv = sync_wait(lambda: sync_live(s), lambda l: l["sel"] == track, SYNC_RELOAD_S)
    if lv["sel"] != track:
        raise InjectError(f"FM-1 选中轨未落到 {track}（SYNC LIVE sel={lv['sel']}）")


def fm1_track_len_set(s: Session, track: int, value: int, label: str,
                      timeout: float = 30.0) -> bool:
    """经 console `PARAM 29`（执行端 SET）把 FM-1 **指定轨**的 LEN 写成 value，返回是否落地。

    console PARAM 家族的轨号取**本地**选中轨（联动下本地冻结，见 sync_restore_fm1）：写非当前本地
    选中轨时先回 LOCAL、`select_track` 选中目标轨、再进 COMPANION 发写。写后等队列排空并用
    `FM1 TRACKDUMP` 的 P_SLEN 读回设备真值（联动的 `applied=` 是本地冻结引擎的回读，不作判据）。
    调用方的页会停在 MIXER（选轨路径）——需要 SEQ 页的段自己重新 `UI seq`。"""
    mode = sync_mode(s)["mode"]
    if mode != "local":
        s.cmd("SYNC MODE local")
        s.expect(r"^SYNC MODE mode=local", f"{label}：回 LOCAL（console PARAM 取本地选中轨）")
    select_track(s, track)
    if mode != "local":
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", f"{label}：回 COMPANION 写 FM-1")
    s.cmd(f"PARAM {SEQ_LEN_ID} {value}")
    s.expect(rf"PARAM track={track} id={SEQ_LEN_ID} value={value} applied=\d+ ", label)
    sync_wait_queue(s, timeout)
    # 读回走 TRACKDUMP（直接读、立即）；SYNC LIVE 的 len 依赖 LIVE 轮询/回执，可能晚于写回执。
    got = sync_wait(lambda: fm1_trackdump(s, track)["p"].get(SEQ_LEN_ID),
                    lambda v: v == value, SYNC_RELOAD_S)
    return got == value


def sync_fader_set(s: Session, k: int, want: int) -> bool:
    """Mixer 推子 TAP 到精确电平（page_mixer.c level_from_y 的反函数 + ±4px 搜索，以 `FM1 TRACKMIX` 为准）；
    当前页须是 MIXER。推子 TAP 同时选中该轨。"""
    y0 = MIXER_TRACK_TOP + 12 + round(276 * (1 - want / 127))
    for dy in (0, 1, -1, 2, -2, 3, -3, 4, -4):
        s.cmd("TAP %d %d" % mixer_fader_xy(k, y0 + dy))
        sync_wait_queue(s)
        if fm1_trackmix(s, k)[0] == want:
            return True
    return False


def sync_pick(s: Session, row: int, index: int, pattern: str, label: str) -> None:
    """Sound 页选择器：TAP 页眉名字区（row 0 = ENGINE/KIT、1 = PRESET）打开，TAP 列表第 index 行。"""
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", f"{label}：UI sound")
    s.cmd("TAP %d %d" % (SOUND_NAME_ROW0 if row == 0 else SOUND_NAME_ROW1))
    s.expect(rf"-> SOUND pick open row={row}", f"{label}：打开选择器 row={row}")
    sound_pick_tap(s, index, pattern, label)


def fm1_capture(s: Session, path: Path, steps: bool = False) -> dict:
    """写前捕获（spec §5 硬规则）：只读命令逐条落盘到 path（每条带时间戳 + 原始回显，只增不改）——`FM1 STATUS` /
    `FM1 INFO`（版本·协议·维数）/ `SYNC SNAP` / `SYNC LIVE`（选中轨·mute·solo）/ `FM1 TRACKDUMP 0..3`（引擎·预置 +
    71 参数 × 4）/ `FM1 TRACKMIX 0..3` / `FM1 GET 1 0..49`（全局 50）/ `FM1 GET 0 0..70`（选中轨参数 71）。
    steps=True（5D-1a：场景会写步数据）另加 `FM1 STEPDUMP 0..3`（四轨各 64 步 + micro / fill / 锁的直接读数）、
    `SYNC STEPS 0..63` / `SYNC MICRO` / `SYNC FILL` / `SYNC LOCKS`（Tab5 侧步数据区）与 `SYNC DRAFT`，返回 dict 多一个
    `dump`（轨号 → fm1_stepdump 的解析结果）。返回解析后的 dict（`td` / `mix` / `g` / `scope0` / `live` / `sel` /
    `path` [/ `dump`]）。"""
    recs = []

    def cmd(line: str) -> str:
        s.cmd(line)
        recs.append(f"[{datetime.now().isoformat(timespec='milliseconds')}] CMD {line}\n{s.last.strip()}\n")
        return s.last

    st = cmd("FM1 STATUS")
    if not re.search(r"^FM1 STATUS link=ready .*info=yes", st, re.MULTILINE):
        raise InjectError(f"写前捕获要求 FM-1 已接：{st.strip()[-160:]!r}")
    cmd("FM1 INFO")
    cmd("SYNC SNAP")
    live = _sync_live_parse(cmd("SYNC LIVE"))
    td = [_fm1_trackdump_parse(cmd(f"FM1 TRACKDUMP {k}"), k) for k in range(4)]
    mix = [_fm1_trackmix_parse(cmd(f"FM1 TRACKMIX {k}"), k) for k in range(4)]
    g = [_fm1_get_parse(cmd(f"FM1 GET 1 {i}"), 1, i) for i in range(50)]
    scope0 = [_fm1_get_parse(cmd(f"FM1 GET 0 {i}"), 0, i) for i in range(71)]
    dump = {}
    if steps:
        dump = {}
        for k in range(4):
            for attempt in range(3):  # 回显偶发行数不全（串口读截断：实测 fill= 只有 63 个值）⇒ 重读，读不全不得写 FM-1
                text = cmd(f"FM1 STEPDUMP {k}")
                try:
                    dump[k] = fm1_stepdump_parse(text, k)
                    break
                except InjectError as e:
                    s.ser.note(f"写前捕获：FM1 STEPDUMP {k} 回显不全（第 {attempt + 1} 次）：{str(e)[:100]}——重读")
            else:
                raise InjectError(f"写前捕获：FM1 STEPDUMP {k} 三次都没读全（不得在捕获不完整时写 FM-1）")
        for i in range(64):
            cmd(f"SYNC STEPS {i}")
        cmd("SYNC MICRO")
        cmd("SYNC FILL")
        cmd("SYNC LOCKS")
        cmd("SYNC DRAFT")
    path.write_text(f"# FM-1 original capture (READ ONLY) before the first write of scenario sync, started={s.stamp}\n"
                    f"# selected track={live['sel']} T0 engine={td[0]['engine']} preset={td[0]['preset']} "
                    f"BPM={g[0]} DRLVL={g[25]} mix={mix} mutes=0x{live['mutes']:X} solos=0x{live['solos']:X}\n"
                    + "\n".join(recs))
    out = {"td": td, "mix": mix, "g": g, "scope0": scope0, "live": live, "sel": live["sel"], "path": path}
    if steps:
        out["dump"] = dump
    return out


def fm1_diff(s: Session, orig: dict) -> list:
    """FM-1 现值对写前捕获逐项核对：4×TRACKDUMP（engine/preset/71 参数）、TRACKMIX ×4、LIVE sel/mutes/solos、
    `FM1 GET 1 0..49`、选中轨一致时再核 `FM1 GET 0 0..70`。返回不符项列表（空 = 完全一致）。"""
    bad = []
    for k in range(4):
        td, o = fm1_trackdump(s, k), orig["td"][k]
        if (td["engine"], td["preset"]) != (o["engine"], o["preset"]):
            bad.append(f"T{k} engine/preset {td['engine']}/{td['preset']}≠{o['engine']}/{o['preset']}")
        d = {i: (v, td["p"].get(i)) for i, v in o["p"].items() if td["p"].get(i) != v}
        if d:
            bad.append(f"T{k} params {d}")
        if fm1_trackmix(s, k) != orig["mix"][k]:
            bad.append(f"T{k} mix {fm1_trackmix(s, k)}≠{orig['mix'][k]}")
    lv = sync_live(s)
    if (lv["sel"], lv["mutes"], lv["solos"]) != (orig["sel"], orig["live"]["mutes"], orig["live"]["solos"]):
        bad.append(f"LIVE sel/mutes/solos {lv['sel']}/{lv['mutes']}/{lv['solos']}≠"
                   f"{orig['sel']}/{orig['live']['mutes']}/{orig['live']['solos']}")
    gbad = [f"G{i} {fm1_get(s, 1, i)}≠{orig['g'][i]}" for i in range(50) if fm1_get(s, 1, i) != orig["g"][i]]
    bad += gbad
    if lv["sel"] == orig["sel"]:
        sbad = [f"P{i} {fm1_get(s, 0, i)}≠{orig['scope0'][i]}" for i in range(71) if fm1_get(s, 0, i) != orig["scope0"][i]]
        bad += sbad
    else:
        bad.append(f"LIVE sel={lv['sel']}≠{orig['sel']}（选中轨参数不可比）")
    return bad


# ---- 5D-1a：步数据的直接读数、比对与经执行端还原 --------------------------------------------------------------------------------
RE_FM1_DUMP_HDR = re.compile(r"^FM1 STEPDUMP track=(\d) kind=(\w+)\r?$", re.M)
RE_FM1_DUMP_OK = re.compile(r"^FM1 STEPDUMP track=(\d) ok\r?$", re.M)


def _pack2(values: list) -> int:
    """逐 lane / 音符的 2 bit 值 → 32 位打包值（第 l 个在位 2l..2l+1；`SEQ APPLY DSTEP` 的 lvl32 / rat32）。"""
    return sum((v & 3) << (2 * l) for l, v in enumerate(values))


def _fm1_dump_steps(text: str) -> list:
    drum = [dict(idx=int(m[0]), on=int(m[1], 16), lvl=[int(x) for x in m[2].split(",")], rat=[int(x) for x in m[3].split(",")])
            for m in re.findall(r"^FM1 STEPDUMP track=\d idx=(\d+) on=0x([0-9A-F]{4}) lvl=([\d,]+) rat=([\d,]+)\r?$", text, re.M)]
    synth = [dict(idx=int(m[0]), n=int(m[1]), note=[int(x) for x in m[2].split(",")], time=int(m[3]), flags=int(m[4]),
                  vel=int(m[5]), lvl=[int(x) for x in m[6].split(",")], rat=[int(x) for x in m[7].split(",")])
             for m in re.findall(r"^FM1 STEPDUMP track=\d idx=(\d+) n=(\d+) note=([\d,]+) time=(\d+) flags=(\d+) "
                                 r"vel=(\d+) lvl=([\d,]+) rat=([\d,]+)\r?$", text, re.M)]
    return drum if drum else synth


def fm1_stepdump_parse(text: str, k: int) -> dict:
    """解析 `FM1 STEPDUMP <k>` 的回显：`{track, drum, steps[64], micro[64], fill[64], locks[(step, param, val)]}`；
    鼓轨的 step = `{idx, on, lvl[16], rat[16]}`，合成轨 = `{idx, n, note[4], time, flags, vel, lvl[4], rat[4]}`。"""
    head = RE_FM1_DUMP_HDR.search(text)
    if head is None or int(head.group(1)) != k or RE_FM1_DUMP_OK.search(text) is None:
        raise InjectError(f"FM1 STEPDUMP {k} 回显异常或不完整：{text.strip()[-200:]!r}")
    micro = re.search(rf"^FM1 STEPDUMP track={k} micro=((-?\d+,)*-?\d+)\r?$", text, re.M)
    fill = re.search(rf"^FM1 STEPDUMP track={k} fill=((\d+,)*\d+)\r?$", text, re.M)
    nlocks = re.search(rf"^FM1 STEPDUMP track={k} locks n=(\d+)\r?$", text, re.M)
    if micro is None or fill is None or nlocks is None:
        raise InjectError(f"FM1 STEPDUMP {k} 缺 micro / fill / locks 行：{text.strip()[-200:]!r}")
    locks = [(int(a), int(b), int(c)) for a, b, c in
             re.findall(rf"^FM1 STEPDUMP track={k} lock \d+ step=(\d+) param=(\d+) val=(-?\d+)\r?$", text, re.M)]
    steps = _fm1_dump_steps(text)
    mv = [int(x) for x in micro.group(1).split(",")]
    fv = [int(x) for x in fill.group(1).split(",")]
    if len(steps) != 64 or len(mv) != 64 or len(fv) != 64 or len(locks) != int(nlocks.group(1)):
        raise InjectError(f"FM1 STEPDUMP {k} 行数不全：steps={len(steps)} micro={len(mv)} fill={len(fv)} "
                          f"locks={len(locks)}/{nlocks.group(1)}")
    return {"track": k, "drum": head.group(2) == "drum", "steps": steps, "micro": mv, "fill": fv, "locks": locks}


def fm1_stepdump(s: Session, k: int) -> dict:
    """`FM1 STEPDUMP <k>`（只读；≈67 次请求）：FM-1 上轨 k 的 64 步 + micro / fill / 锁的直接读数。"""
    s.cmd(f"FM1 STEPDUMP {k}", timeout=10.0)
    return fm1_stepdump_parse(s.last, k)


def fm1_drum_step(s: Session, idx: int) -> dict:
    """`FM1 DRUMSTEP <idx>`（只读）：`{idx, on, lvl[16], rat[16]}`。"""
    s.cmd(f"FM1 DRUMSTEP {idx}")
    d = _fm1_dump_steps(re.sub(r"^FM1 DRUMSTEP ", "FM1 STEPDUMP track=0 ", s.last, flags=re.M))
    if len(d) != 1 or d[0]["idx"] != idx:
        raise InjectError(f"FM1 DRUMSTEP {idx} 回显异常：{s.last.strip()[-160:]!r}")
    return d[0]


def fm1_stepdump_diff(a: dict, b: dict) -> list:
    """两份 fm1_stepdump 结果逐项比对（64 步的每个字段 + micro 64 + fill 64 + 锁表）；返回不符项（空 = 一致）。"""
    bad = []
    for i, (x, y) in enumerate(zip(a["steps"], b["steps"])):
        for f in x:
            if x[f] != y.get(f):
                bad.append(f"T{a['track']} step {i} {f} {y.get(f)}≠{x[f]}")
    for f in ("micro", "fill"):
        d = [f"T{a['track']} {f}[{i}] {y}≠{x}" for i, (x, y) in enumerate(zip(a[f], b[f])) if x != y]
        bad += d
    if sorted(map(tuple, a["locks"])) != sorted(map(tuple, b["locks"])):
        bad.append(f"T{a['track']} locks {sorted(map(tuple, b['locks']))}≠{sorted(map(tuple, a['locks']))}")
    return bad


def sync_draft(s: Session) -> dict:
    """`SYNC DRAFT`（只读）：`{late, mask, tracks: [有草稿的轨]}`。"""
    s.cmd("SYNC DRAFT")
    m = re.search(r"^SYNC DRAFT late=(\d) mask=0x([0-9A-F]{2}) sel=(\d)", s.last, re.M)
    if m is None:
        raise InjectError(f"SYNC DRAFT 回显异常：{s.last.strip()[-160:]!r}")
    rl = re.search(r"^SYNC DRAFT late=\d mask=0x[0-9A-F]{2} sel=\d reload=0x([0-9A-F]{2})\r?$", s.last, re.M)
    return {"late": int(m.group(1)), "mask": int(m.group(2), 16), "sel": int(m.group(3)),
            "reload": int(rl.group(1), 16) if rl else -1,
            "tracks": [int(t) for t in re.findall(r"^SYNC DRAFT T(\d) track=", s.last, re.M)]}


def _sync_step_line(text: str, prefix: str) -> str:
    """`SYNC STEPS idx=… <步字段> micro=… fill=…` / `SYNC DRAFT idx=… …` 的那一行 → 去掉尾部的 micro / fill（属于
    extras，另行比对）并换成 STEPDUMP 的前缀，交给 _fm1_dump_steps 解析。回显末尾是提示符 `sloop> `，所以按前缀取行
    而不是取最后一行。"""
    line = next((l for l in text.splitlines() if l.startswith(prefix + "idx=")), "")
    body = re.sub(r" micro=-?\d+ fill=\d+$", "", line)
    return re.sub(r"^" + re.escape(prefix), "FM1 STEPDUMP track=0 ", body)


def fm1_steps_equal_source(s: Session, k: int, dump: dict, label: str, ok, fail) -> None:
    """Tab5 侧步数据区（`SYNC STEPS <idx>` 逐字段）== FM-1 直接读数（fm1_stepdump）——64 步全比。"""
    bad = []
    for i in range(64):
        s.cmd(f"SYNC STEPS {i}")
        src = _fm1_dump_steps(_sync_step_line(s.last, "SYNC STEPS "))
        if not src:
            bad.append(f"step {i}: SYNC STEPS 无步行")
            continue
        x, y = dump["steps"][i], src[0]
        for f in x:
            if x[f] != y.get(f):
                bad.append(f"step {i} {f} src={y.get(f)}≠fm1={x[f]}")
    (ok if not bad else fail)(f"{label}：`SYNC STEPS` 64 步 == `FM1 STEPDUMP {k}`" + ("" if not bad else f" 不符 {bad[:6]}"))


def fm1_restore_steps(s: Session, want: dict, label: str) -> list:
    """经 companion 执行端把**鼓轨**（FM-1 的轨 3；本脚本的步写只碰它）还原成写前捕获 want（fm1_stepdump 的结果）并核对：
    须已在 COMPANION、Now（有草稿先丢弃）、FM-1 选中轨 = 3（`SEQ APPLY DSTEP` 的读-改-写以设备步为底）。
    逐条 `SEQ APPLY DSTEP / MICRO / FILL / LOCK / LOCKDEL`（每条一条写请求），再 `FM1 STEPDUMP 3` 与捕获逐项比对。
    返回不符项（空 = 已一致）。合成轨场景不改，不在此还原（由调用方核对）。"""
    def cur() -> dict:
        return fm1_stepdump(s, 3)

    def apply(line: str) -> bool:
        s.cmd(line)
        return re.search(r"^SEQ APPLY \S+ applied=1 ", s.last, re.M) is not None

    bad: list = []
    d = cur()
    diff = fm1_stepdump_diff(want, d)
    if not diff:
        return []
    s.ser.note(f"{label}: 鼓轨步数据还原开始（与捕获不符 {len(diff)} 项：{diff[:4]}…）")
    if sync_mode(s)["mode"] != "companion":
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", f"{label}：还原前进入 COMPANION")
    if sync_draft(s)["late"]:
        apply("SEQ APPLY MODE 2")
    if sync_live(s)["sel"] != 3:
        sync_device_select(s, 3)
    n = 0
    for i, (x, y) in enumerate(zip(want["steps"], d["steps"])):
        if x != y:
            apply(f"SEQ APPLY DSTEP {i} {x['on']} {_pack2(x['lvl'])} {_pack2(x['rat'])}")
            n += 1
    for i, (x, y) in enumerate(zip(want["micro"], d["micro"])):
        if x != y:
            apply(f"SEQ APPLY MICRO 3 {i} {x}")
            n += 1
    for i, (x, y) in enumerate(zip(want["fill"], d["fill"])):
        if x != y:
            apply(f"SEQ APPLY FILL 3 {i} {x}")
            n += 1
    for lock in sorted(set(map(tuple, d["locks"])) - set(map(tuple, want["locks"]))):
        apply(f"SEQ APPLY LOCKDEL 3 {lock[0]} {lock[1]}")
        n += 1
    for lock in sorted(set(map(tuple, want["locks"])) - set(map(tuple, d["locks"]))):
        apply(f"SEQ APPLY LOCK 3 {lock[0]} {lock[1]} {lock[2]}")
        n += 1
    sync_wait_queue(s, timeout=30.0)
    time.sleep(0.5)
    s.ser.note(f"{label}: 已发 {n} 条还原写请求")
    bad = fm1_stepdump_diff(want, cur())
    return bad


def fm1_restore_synth(s: Session, k: int, want: dict, label: str) -> list:
    """经 companion 执行端把 FM-1 **合成轨** k 的 64 步还原成写前捕获 want（5D-1b Task 6b 的 ⑨）：逐条
    `SEQ APPLY STEPWRITE k idx n n1..n4 time flags vel lvl rat`（载荷含每音符 lvl / rat）。须已在 COMPANION、Now
    （有草稿先全部丢弃）；步写自带轨号，不依赖设备选中轨。返回不符项（空 = 已一致）。"""
    def cur() -> dict:
        return fm1_stepdump(s, k)

    bad = fm1_stepdump_diff(want, cur())
    if not bad:
        return []
    s.ser.note(f"{label}: FM-1 合成轨 T{k} 步数据还原开始（与捕获不符 {len(bad)} 项：{bad[:4]}…）")
    if sync_mode(s)["mode"] != "companion":
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", f"{label}：还原前进入 COMPANION")
    if sync_draft(s)["late"]:
        s.cmd("SEQ APPLY MODE 2")
        s.expect(r"^SEQ APPLY MODE applied=1 ", f"{label}：丢弃草稿回 Now")
    n = 0
    for x, y in zip(want["steps"], cur()["steps"]):
        if x == y:
            continue
        s.cmd(stepwrite_cmd(k, x))
        if re.search(r"^SEQ APPLY STEPWRITE applied=1 ", s.last, re.M) is None:
            s.fail(f"{label}: T{k} 步 {x['idx'] + 1} 的还原写被拒：{s.last.strip()[-120:]!r}")
        n += 1
    sync_wait_queue(s, timeout=30.0)
    time.sleep(0.5)
    s.ser.note(f"{label}: 已发 {n} 条合成轨还原写请求")
    return fm1_stepdump_diff(want, cur())


def fm1_restore_extras(s: Session, k: int, want: dict, label: str) -> list:
    """经 companion 执行端把 FM-1 轨 k 的 micro / fill / 锁表还原成写前捕获 want（fm1_stepdump 的结果；5D-1b Task 8 的 ⑩
    改合成轨的 extras）：须已在 COMPANION、Now、FM-1 选中轨 = k（extras 读写只收本轨的）。只发有差异的项
    （`SEQ APPLY MICRO / FILL / LOCK / LOCKDEL`），再 `FM1 STEPDUMP k` 与捕获逐项比对。返回不符项（空 = 已一致）。"""
    def cur() -> dict:
        return fm1_stepdump(s, k)

    d = cur()
    bad = [x for x in fm1_stepdump_diff(want, d) if not x.startswith(f"T{k} step ")]
    if not bad:
        return []
    s.ser.note(f"{label}: FM-1 T{k} micro / fill / 锁还原开始（与捕获不符 {len(bad)} 项：{bad[:4]}…）")
    if sync_draft(s)["late"]:
        s.cmd("SEQ APPLY MODE 2")
        s.expect(r"^SEQ APPLY MODE applied=1 ", f"{label}：丢弃草稿回 Now")
    if sync_live(s)["sel"] != k:
        sync_device_select(s, k)

    def apply(line: str) -> bool:
        s.cmd(line)
        return re.search(r"^SEQ APPLY \S+ applied=1 ", s.last, re.M) is not None

    n = 0
    for i, (x, y) in enumerate(zip(want["micro"], d["micro"])):
        if x != y:
            apply(f"SEQ APPLY MICRO {k} {i} {x}")
            n += 1
    for i, (x, y) in enumerate(zip(want["fill"], d["fill"])):
        if x != y:
            apply(f"SEQ APPLY FILL {k} {i} {x}")
            n += 1
    for lock in sorted(set(map(tuple, d["locks"])) - set(map(tuple, want["locks"]))):
        apply(f"SEQ APPLY LOCKDEL {k} {lock[0]} {lock[1]}")
        n += 1
    for lock in sorted(set(map(tuple, want["locks"])) - set(map(tuple, d["locks"]))):
        apply(f"SEQ APPLY LOCK {k} {lock[0]} {lock[1]} {lock[2]}")
        n += 1
    sync_wait_queue(s, timeout=30.0)
    time.sleep(0.5)
    s.ser.note(f"{label}: 已发 {n} 条 extras 还原写请求")
    return [x for x in fm1_stepdump_diff(want, cur()) if not x.startswith(f"T{k} step ")]


def fm1_rec_off(s: Session, label: str) -> dict:
    """REC 确实开着 / armed 才经执行端 toggle 关掉（上游 `rec_toggle`：置位时按一次即全清
    `song.rec/rec_wait`），发完重读并断言 REC 已关。已关时**不发** op 4——发一次反而会把 REC
    重新 armed（真机 repro 的 `flags2=0x03`）。返回最终 `SYNC LIVE` 快照。前提 COMPANION。"""
    lv = sync_live(s)
    if not (lv["recs"] or (lv["flags2"] & 1)):
        return lv
    seq_apply(s, "RECTOGGLE", f"{label}：关 REC")
    sync_wait_queue(s, 30.0)
    lv = sync_wait(lambda: sync_live(s), lambda d: d["recs"] == 0 and (d["flags2"] & 1) == 0, 2.0)
    if lv["recs"] or (lv["flags2"] & 1):
        s.fail(f"{label}: FM-1 REC 未关（recs=0x{lv['recs']:02X} flags2=0x{lv['flags2']:02X}）")
    return lv


def fm1_quiesce(s: Session, label: str) -> None:
    """经执行端把 FM-1 停走带、关 REC（收口/还原前的公共前置）。

    判据一律用 STOP **之后的重读**：上游 STOP 自己会清 `song.rec/rec_wait`
    （`third_party/sloop-fm1/firmware/src/seq.c:3301-3305`），STOP 之前的 `flags2&1 || recs`
    不能拿来决定是否发 op 4——那样会把 REC 重新 armed。链路不可用（或快照 stale）时记注记并
    跳过：调用方自己的链路断言负责报红。"""
    m = sync_wait(lambda: sync_mode(s), lambda d: d["valid"] == 1 and d["stale"] == 0, 5.0)
    if not (m["valid"] == 1 and m["stale"] == 0):
        s.ser.note(f"{label}: FM-1 链路不可用（{m}），跳过停走带/关 REC")
        return
    lv = sync_live(s)
    need = lv["playing"] != 0 or lv["recs"] != 0 or (lv["flags2"] & 1) != 0
    if need and m["mode"] != "companion":
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", f"{label}：停走带前进 COMPANION")
        lv = sync_live(s)
    if lv["playing"]:
        seq_apply(s, "STOP", f"{label}：停走带")
        sync_wait_queue(s, 30.0)
        lv = sync_wait(lambda: sync_live(s), lambda d: d["playing"] == 0, 2.0)
        if lv["playing"] != 0:
            s.fail(f"{label}: FM-1 未停下（SYNC LIVE playing=1）——还原写会与走带赛跑")
            return
    lv = fm1_rec_off(s, label)
    (s.ok if lv["playing"] == 0 and lv["recs"] == 0 and (lv["flags2"] & 1) == 0 else s.fail)(
        f"{label}: SYNC LIVE playing={lv['playing']} recs=0x{lv['recs']:02X} "
        f"flags2=0x{lv['flags2']:02X}（走带停、REC 关）")


def sync_restore_fm1(s: Session, orig: dict, label: str) -> bool:
    """经 companion 执行端把 FM-1 还原到写前捕获并逐项核对（spec §5 硬规则；不用 `FM1 SET`）：引擎/预置经
    Sound 选择器、kit 经 KIT 选择器、参数经 `PARAM RAW`（本地选中轨须为 0）、电平经 Mixer 推子 / `PARAM GLOBAL 25`、
    mute/solo/选中轨经 Mixer / 选轨条；`SYNC LOAD` 后 `fm1_diff` 对捕获逐项比对。幂等；可跨截屏复位重入
    （Tab5 复位后 LOCAL 先把本地选中轨归 0 再进联动）。入口先 `fm1_quiesce` 停走带、关 REC（场景在 REC 开着 /
    走带中异常中断时留下的演奏态；判据用 STOP 之后的重读）。链路不可用 ⇒ 还原无法进行：记 FAIL 并高声提示按捕获文件
    手动还原。返回 True = 已核对无差异。"""
    path = orig["path"].name
    s.ser.note(f"{label}: FM-1 还原开始（捕获 {path}）")
    m = sync_wait(lambda: sync_mode(s), lambda m: m["valid"] == 1 and m["stale"] == 0, SYNC_LINK_S)
    if not (m["valid"] == 1 and m["stale"] == 0):
        s.fail(f"{label}: FM-1 链路/快照不可用（{m}）——无法还原！先按 {path} 手动还原，再允许任何重跑")
        return False
    try:
        s.cmd("STATE SNAP")
        if m["mode"] != "companion" or s.snap_int(r"selected_track=(\d+)") != 0:
            # console PARAM 家族的轨号取**本地**选中轨（联动下本地冻结）：先在 LOCAL 归 0 再进联动
            if m["mode"] != "local":
                s.cmd("SYNC MODE local")
                s.expect(r"^SYNC MODE mode=local", f"{label}：还原前回 LOCAL 以归一本地选中轨")
            select_track(s, 0)
            s.cmd("SYNC MODE companion")
            s.expect(r"^SYNC MODE mode=companion", f"{label}：还原前进入 COMPANION")
        sync_device_select(s, 0)
        # 场景可能在 REC 开着 / 走带中异常中断：恢复步数据之前先停走带、关 REC（`fm1_quiesce`：
        # STOP 之后重读，仍在录音/armed 才 toggle），否则 FM-1 留在演奏态，还原写也会与录音赛跑。
        fm1_quiesce(s, f"{label}（还原前）")
        if "dump" in orig:
            fm1_restore_all_tracks(s, orig, f"{label} 步级")
        want = orig["td"][0]
        for _ in range(3):
            if fm1_trackdump(s, 0)["engine"] == want["engine"]:
                break
            sync_pick(s, 0, want["engine"], rf"-> SOUND pick engine={want['engine']} (?:CMD_SET_ENGINE|unchanged)",
                      f"{label}：还原引擎 {want['engine']}")
            sync_wait(lambda: fm1_trackdump(s, 0)["engine"], lambda e: e == want["engine"], SYNC_RELOAD_S)
        for _ in range(3):
            if fm1_trackdump(s, 0)["preset"] == want["preset"]:
                break
            sync_pick(s, 1, want["preset"], rf"-> SOUND pick preset={want['preset']} (?:CMD_SET_PRESET|unchanged)",
                      f"{label}：还原预置 {want['preset']}")
            sync_wait(lambda: fm1_trackdump(s, 0)["preset"], lambda p: p == want["preset"], SYNC_RELOAD_S)
        for _ in range(2):
            diff = {i: v for i, v in want["p"].items() if fm1_trackdump(s, 0)["p"].get(i) != v}
            if not diff:
                break
            s.ser.note(f"{label}: 还原轨 0 参数 {diff}")
            for i, v in diff.items():
                s.cmd(f"PARAM RAW {i} {v}")
            sync_wait_queue(s)
            time.sleep(0.3)
        td3 = fm1_trackdump(s, 3)
        diff3 = {i: v for i, v in orig["td"][3]["p"].items() if td3["p"].get(i) != v}
        if diff3:
            if set(diff3) != {63}:
                s.fail(f"{label}: 鼓轨出现 kit 以外的参数差异 {diff3}（场景不改鼓轨参数，无法经执行端还原）")
            sync_device_select(s, 3)
            sync_pick(s, 0, diff3[63], rf"-> SOUND pick kit={diff3[63]} CMD_SET_PARAM", f"{label}：还原 kit")
            sync_wait_queue(s)
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", f"{label}：UI mixer（还原电平/mute/solo）")
        for k in range(4):
            cur = fm1_trackmix(s, k)
            if cur[0] == orig["mix"][k][0]:
                continue
            if k == 3:
                s.cmd(f"PARAM GLOBAL {SYNC_G_DRLVL} {orig['mix'][k][0]}")
                sync_wait_queue(s)
            elif not sync_fader_set(s, k, orig["mix"][k][0]):
                s.fail(f"{label}: 轨 {k} 电平未能还原到 {orig['mix'][k][0]}（FM1 TRACKMIX {fm1_trackmix(s, k)}）")
        lv = sync_live(s)
        for k in range(4):
            want_mute, want_solo = (orig["live"]["mutes"] >> k) & 1, (orig["live"]["solos"] >> k) & 1
            if ((lv["mutes"] >> k) & 1) != want_mute:
                s.cmd("TAP %d %d" % mixer_btn_xy(k, 0))
                s.expect(rf"-> MIXER mute track={k} value={want_mute}", f"{label}：还原 mute track {k}")
                sync_wait_queue(s)
            if ((lv["solos"] >> k) & 1) != want_solo:
                s.cmd("TAP %d %d" % mixer_btn_xy(k, 1))
                s.expect(rf"-> MIXER solo track={k} value={want_solo}", f"{label}：还原 solo track {k}")
                sync_wait_queue(s)
        for k in (1, 2):   # 场景只改轨 1/2 的 mute/solo（P_MUTE 随 TRACK_MIX 回落）：其余参数须与捕获一致
            tdk = fm1_trackdump(s, k)
            d = {i: v for i, v in orig["td"][k]["p"].items() if tdk["p"].get(i) != v}
            if d:
                s.fail(f"{label}: 轨 {k} 出现意料之外的参数差异 {d}")
        if sync_live(s)["sel"] != orig["sel"]:
            sync_device_select(s, orig["sel"])
        for gid in SYNC_G_SAMPLE:          # 抽样全局（含 BPM / G_DRLVL）：只写有差异的
            if fm1_get(s, 1, gid) != orig["g"][gid]:
                s.cmd(f"PARAM GLOBAL {gid} {orig['g'][gid]}")
                sync_wait_queue(s)
        time.sleep(0.5)
        s.cmd("SYNC LOAD")
        s.expect(r"^SYNC LOAD ok", f"{label}：SYNC LOAD")
        bad = fm1_diff(s, orig)
        (s.ok if not bad else s.fail)(
            f"{label}: FM-1 已还原并逐项核对（4×TRACKDUMP 71 参数 + TRACKMIX×4 + LIVE sel/mutes/solos + GET scope1×50 "
            f"+ GET scope0×71 对捕获 {path}）" + ("" if not bad else f" 不符 {bad}"))
        return not bad
    except InjectError as e:
        s.fail(f"{label}: FM-1 还原未完成：{e} —— 先按 {path} 手动还原，再允许任何重跑")
        return False


def op_prompt(s: Session, text: str) -> None:
    """操作员提示（stdout 醒目框 + transcript 注记）。"""
    print("\n" + "#" * 96 + f"\n#  [操作员待办] {text}\n" + "#" * 96)
    sys.stdout.flush()
    s.ser.note(f"[操作员待办] {text}")


def sync_drag_atk(s: Session, sl: dict, d: dict, cur: int, used: set, label: str) -> int:
    """Sound 页 ATK 槽：按下并拖到一个**会改值**且方向不在 used 里的方向；断言 press 不改值、drag 回显 = knob_math
    期望；返回拖后的值（真值由调用方 `FM1 GET` 核对）。"""
    for press, drag, deg in SOUND_DRAGS:
        want = knob_drag_expect(d["min"], d["max"], cur, deg)
        if want != cur and deg not in used:
            used.add(deg)
            break
    else:
        raise InjectError(f"{label}: ATK {cur} 在 [{d['min']}..{d['max']}] 上没有未用过的改值方向")
    kind, got = sound_knob(s, sl["flat"], "press", *press)
    (s.ok if kind == "value" and got == cur else s.fail)(
        f"{label}: KNOB press {press} → {kind} {got}（期望 value {cur}：按下只记锚点）")
    kind, got = sound_knob(s, sl["flat"], "drag", *drag)
    (s.ok if kind == "value" and got == want else s.fail)(
        f"{label}: KNOB drag {drag}（{deg:+d}°）→ {kind} {got}（期望 value {want} = {cur} {deg:+d}°×[{d['min']}..{d['max']}]/270）")
    return want


def sync_live_mapping(s: Session, cap: dict) -> None:
    """sync 场景 ⑩（5D-1b Task 5，ADR-014 附录 A.9）：transport / section / chain / song / pattern 的联动映射在真机上往返。
    前提 COMPANION、Now。全部写经 `SEQ APPLY`（执行端）或页面 TAP；每个开关切回去并断言；全程 `SYNC STATS` 无超时无丢弃。

    - **section LOAD / STORE：无人值守下不对 FM-1 做**（控制器裁决：装载会改写四轨工作图案与 undo 栈，脚本没有保真的
      还原路径——合成步整步写把 lvl / rat 写 0）；真机确认待操作员在场（点 SONG 页卡片）。做得下的：`SECTION 2 0`
      （ERASE：协议无等价动作）⇒ applied=0、不入队。
    - chain：`CHAIN BEGIN` / 设备无链时的 `CHAIN CANCEL` 为本地态；`CHAIN COMMIT` 先核对 loop 走带前提，停止 / SONG
      播放中 applied=0、不入队。**停链（LIVE op 9 [9, 0]）只在设备有链时发**：本设备入口 `chain=0/0` ⇒ 不发，链的线上验证列入待办（建链要播放中装载
      section，不是无人值守能做的）；入口就有链时同样 SKIP（停链会改动 FM-1 的编排）。
    - SONG 模式开 → 关、SONG REC 开 → 关：经 `SYNC LIVE` 读回，切回后与入口一致；与设备现行模式相同的 `SONGMODE`
      受理但不入队。
    - REC（op 4）：只断言线上事实（入队 + 回执 + 往返后 rec_wait 位 == 入口），并把每次 op 4 回执里的 `flags2` 记进
      transcript；停止态应 arm 而 2026-12-05 实测本机不 arm（原因未定位，DI-91）⇒ armed 位**待操作员在 FM-1 面板对照**，
      不计 FAIL。
    - undo / redo（`PATTERN 1 4` / `PATTERN 1 5`，LIVE op 5）：四轨步级捕获可保真还原且设备有可撤销项才做；redo 在
      finally 配对，段尾四轨步 + extras 按捕获还原，异常也不把全局 undo 留在 FM-1。
    - `PATTERN 1 2 12` 再 `-12`（每半音一条 op 8）：轨 1 的音高全部 ≤ 115 才做，−12 在 finally 配对，前后 `FM1 STEPDUMP 1` 逐项一致；
      op 8 的 RELOAD 按自源处理（`SYNC SNAP loads` 不增）。
    - 基底已变：`SYNC SIMRELOAD 1` + Store 草稿 ⇒ `SYNC DRAFT reload=0x02`；TAP SEND ⇒ 重载确认对话框；CANCEL 留着草稿；
      SEND 确认 ⇒ 正好 64 条、草稿清空。
    - **SEND ALL**（评审 Critical：`a = 0xFF` 曾被「0x80 | 轨」的 DISCARD 掩码吃掉，一条都没发）：轨 0 / 轨 1 各一条草稿
      → TAP LIVE 芯片（Store → Live）弹对话框 → SEND ALL ⇒ 正好 128 条、草稿清空、`FM1 TRACKSTEP` 直读 == 草稿写下去的步。"""
    def apply(line: str, label: str, applied: int = 1) -> None:
        seq_apply(s, line, label, applied)

    def clean(tag: str, st0: dict) -> dict:
        st1 = sync_stats(s)
        (s.ok if st1["timed_out"] == st0["timed_out"] and st1["dropped"] == st0["dropped"] else s.fail)(
            f"⑩{tag} SYNC STATS 无超时无丢弃（timed_out {st0['timed_out']}→{st1['timed_out']}、"
            f"dropped {st0['dropped']}→{st1['dropped']}）")
        return st1

    def wait_live(pred, label: str, want: str) -> dict:
        lv = sync_live(s)
        for _ in range(24):
            if pred(lv):
                break
            time.sleep(0.25)
            lv = sync_live(s)
        (s.ok if pred(lv) else s.fail)(f"⑩{label}：{want}" if pred(lv) else f"⑩{label}：{want}（实得 {lv}）")
        return lv

    if sync_mode(s)["mode"] != "companion":
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", "⑩ 进入 COMPANION")
    if sync_draft(s)["late"]:
        apply("MODE 2", "⑩ 有草稿先丢弃、回 Now")
    s.ser.note("⑩ 联动映射（5D-1b Task 5，ADR-014 A.9）：transport / section / chain / song / pattern 往返")
    live0 = sync_live(s)
    play0, song0 = live0["playing"], live0["song_mode"]
    dump1 = fm1_stepdump(s, 1)
    st0 = sync_stats(s)

    # ---- section：ERASE 拒绝；LOAD / STORE 见 docstring ----
    apply("SECTION 2 0", "⑩a SECTION ERASE（协议无等价动作）被拒", applied=0)
    st1 = sync_stats(s)
    (s.ok if st1["enqueued"] == st0["enqueued"] else s.fail)("⑩a SECTION ERASE 不入队")
    stored = live0["stored"]
    if stored == 0:
        s.warn("⑩b section LOAD / STORE：设备上没有存好的 section（stored=0x00）——SKIP（无处可装、存了也擦不掉）")
    else:
        s.warn(f"⑩b section LOAD / STORE：设备有存好的 section（stored=0x{stored:02X}）——控制器裁决：无人值守下不对 FM-1 做"
               " LOAD / STORE（装载会改写四轨工作图案与 undo 栈）；真机确认待操作员在场（点 SONG 页卡片）——SKIP")

    # ---- chain：BEGIN / 无链时的 CANCEL、COMMIT n=0 = 本地态不入队；停链（op 9 [9, 0]）只在设备有链时发 ----
    chained = live0["chain"][0] > 0
    if chained:
        s.warn(f"⑩c 设备入口就有链在播（chain={live0['chain'][0]}/{live0['chain'][1]}）：停链请求会改动 FM-1 的编排——SKIP")
    apply("CHAIN BEGIN 0", "⑩c CHAIN BEGIN（本地态，受理）")
    if not chained:
        apply("CHAIN CANCEL", "⑩c CHAIN CANCEL（设备无链：本地态，受理）")
        commit_ok = bool(play0) and (live0["flags"] & 0x08) == 0
        apply("CHAIN COMMIT", "⑩c CHAIN COMMIT n=0（loop 走带中才受理）", applied=1 if commit_ok else 0)
        if not commit_ok:
            apply("CHAIN COMMIT 0", "⑩c 非 loop 走带：带 section 的 CHAIN COMMIT 同样拒绝", applied=0)
        st1 = sync_stats(s)
        (s.ok if st1["enqueued"] == st0["enqueued"] else s.fail)(
            f"⑩c CHAIN BEGIN / CANCEL / COMMIT n=0 不入队（enqueued {st0['enqueued']}→{st1['enqueued']}）")
        s.warn("⑩c 链的停发（有链时 CANCEL / COMMIT n=0 = 一条 LIVE op 9 [9, 0]）：本设备 chain=0/0 ⇒ 按裁决不发——"
               "线上验证待操作员在场时补（建链要播放中装载 section）；字节由 host 单测 case_xlate_chain_stop 覆盖")
    else:
        st1 = sync_stats(s)
    if stored:
        s.warn("⑩c chain 提交：第一项会在下一小节装载 section（改写工作图案）——SKIP")

    # ---- SONG 模式 / REC / SONG REC：各开 → 关 ----
    if song0:
        apply("SONGMODE 0", "⑩d 入口在 SONG 模式：先切到 LOOP")
        wait_live(lambda lv: not lv["song_mode"], "d", "SONG 模式已关")
        st1 = clean("d", st1)
    apply("SONGMODE 1", "⑩d SONG 模式开（SAVE 层键 13）")
    wait_live(lambda lv: lv["song_mode"], "d SONG 模式开", "song_mode=1")
    apply("SONGMODE 0", "⑩d SONG 模式关")
    wait_live(lambda lv: not lv["song_mode"], "d SONG 模式关", "song_mode=0")
    apply("SONGMODE 0", "⑩d SONGMODE 与设备现行模式相同 ⇒ 静默受理")
    st2 = clean("d", st1)
    (s.ok if st2["enqueued"] == st1["enqueued"] + 4 else s.fail)(
        f"⑩d SONG 模式两次切换 = 2×（按下 + 松开）= 4 条、同模式再发不入队（enqueued {st1['enqueued']}→{st2['enqueued']}）")
    st1 = st2
    # REC（LIVE op 4 = 面板 REC 键）：停止态按上游 rec_toggle 应 arm（flags2 bit0 rec_wait）。2026-12-05 曾实测
    # 位不翻转（当时 op 4 只发了 1 字节、被设备 `na >= 2u` 跳过）；5D-2 Task 2 评审修复（补哑参数 0）后已 arm。
    # 断言写的是「往返后位 == 入口」与「恰好 1 条入队并回执」；位仍未翻转（异常）记 WARN、不判 FAIL；再发一次翻回，
    # 保证不留 armed 态。
    f2_entry = sync_live(s)["flags2"]
    rec0 = f2_entry & 1
    st_r = sync_stats(s)
    apply("RECTOGGLE", "⑩e REC 翻转（LIVE op 4）")
    st_r2 = clean("e", st_r)
    (s.ok if st_r2["enqueued"] == st_r["enqueued"] + 1 and st_r2["acked"] == st_r["acked"] + 1 else s.fail)(
        f"⑩e REC ⇒ 正好 1 条 LIVE op 4 入队并回执（enqueued {st_r['enqueued']}→{st_r2['enqueued']}）")
    f2_reply = sync_live(s)["flags2"] # op 4 的回复即快照的 LIVE（fm1_sync_result 回灌）：这一行就是回执里的原始状态
    rec1 = f2_reply & 1
    s.ser.note(f"⑩e REC op 4 回执 flags2：入口 0x{f2_entry:02X} → 按下后 0x{f2_reply:02X}（bit0 = rec_wait「armed」）")
    apply("RECTOGGLE", "⑩e REC 翻回")
    st_r3 = clean("e", st_r2)
    sync_wait_queue(s)
    f2_back = sync_live(s)["flags2"]
    rec2 = f2_back & 1
    s.ser.note(f"⑩e REC 再按一次回执 flags2：0x{f2_back:02X}（入口 0x{f2_entry:02X}）")
    (s.ok if rec2 == rec0 else s.fail)(f"⑩e REC 往返后 rec_wait 位 == 入口 {rec0}")
    if rec1 == rec0:
        s.warn(f"⑩e REC 翻转后 flags2 bit0（rec_wait）未变（入口 {rec0}、回执 0x{f2_reply:02X}）：设备停止态没有 arm——"
               "armed 位待操作员在 FM-1 面板对照（DI-91），不计 FAIL")
    st1 = st_r3
    srec0 = sync_live(s)["flags"] & 0x40
    if srec0:
        s.warn("⑩f 入口 SONG REC 已开：不动它（再按会收尾并落盘）——SKIP")
    else:
        apply("SONGREC", "⑩f SONG REC 开（SAVE 层键 14）")
        wait_live(lambda lv: (lv["flags"] & 0x40) != 0, "f SONG REC 开", "flags bit6 SONG_REC=1")
        apply("SONGREC", "⑩f SONG REC 关（空录制 = NO SONG，不覆盖原歌曲）")
        wait_live(lambda lv: (lv["flags"] & 0x40) == 0, "f SONG REC 关", "flags bit6 SONG_REC=0")
    if song0: # SONG REC 开着时会强制 LOOP 模式：入口是 SONG 模式则切回去
        apply("SONGMODE 1", "⑩f 回入口的 SONG 模式")
        wait_live(lambda lv: lv["song_mode"], "f", "SONG 模式回入口")
    st1 = clean("f", st1)

    # ---- undo / redo 与 TRANSPOSE：op 5 不是轨级动作；只有四轨步级捕获可逐字还原才许 unattended ----
    capture_ok = sync_pattern_capture_restorable(cap)
    try:
        if not capture_ok:
            s.warn("⑩g/h undo / redo / TRANSPOSE：步级捕获含 STEPWRITE 写不回的 synth flags，无法保真还原——SKIP（不写 FM-1）")
            st1 = clean("g/h", st1)
        else:
            if sync_live(s)["flags2"] & 2:
                try:
                    apply("PATTERN 1 4", "⑩g undo（LIVE op 5）")
                    wait_live(lambda lv: (lv["flags2"] & 4) != 0, "g undo", "redo 可用")
                finally:
                    apply("PATTERN 1 5", "⑩g redo（finally：undo 已尝试就必须配对）")
                    sync_wait_queue(s)
                bad = fm1_stepdump_diff(dump1, fm1_stepdump(s, 1))
                (s.ok if not bad else s.fail)(f"⑩g undo / redo 后轨 1 步数据 == 入口" if not bad else f"⑩g 轨 1 != 入口：{bad[:4]}")
            else:
                s.warn("⑩g undo / redo：设备没有可撤销项（flags2 bit1 = 0）——SKIP")
            st1 = clean("g", st1)

            max_note = max((n for st in dump1["steps"] for n in st["note"][:st["n"]]), default=0)
            if max_note > 115:
                s.warn(f"⑩h TRANSPOSE ±12：轨 1 有音高 {max_note} > 115（+12 会在 127 钳位、−12 回不来）——SKIP")
            else:
                loads0 = sync_snap(s)["loads"]

                def transpose_measured(line: str, label: str) -> dict:
                    """在隔离窗口里发 TRANSPOSE（+12 / −12 各一次），返回窗口终值。

                    op 8 每条会推一条 RELOAD，fm1_state 随即另起一组 SONG 刷新**设备读**（BK LIST +
                    分块 GET）——它与编辑共用 `SYNC STATS` 的 enqueued。基线只等 queue=0 不够：实测
                    +12 窗口里混进刷新 LIST/GET。`sync_hold_count` 把 `HOLD on → apply → STATS →
                    HOLD off` 压进一次批写：窗口里组内 12 条一条都不发（无 RELOAD push ⇒ 无刷新组），
                    且 HOLD 只持续几毫秒，组内后续 op 8 的自源 RELOAD 信用（300ms）不会被拖过期。"""
                    base, got = sync_hold_count(s, f"SEQ APPLY {line}", r"^SEQ APPLY \S+ applied=1 ",
                                                label)
                    clean("h", base)   # 只核超时/丢弃；enqueued 用批内读数（窗口后的刷新组不计）
                    return {"base": base, "got": got}

                try:
                    m = transpose_measured("PATTERN 1 2 12", "⑩h TRANSPOSE +12（12 条 op 8）")
                    (s.ok if m["got"] == m["base"]["enqueued"] + 12 else s.fail)(
                        f"⑩h +12 ⇒ 正好 12 条（enqueued {m['base']['enqueued']}→{m['got']}）")
                    # 读步之前等 op 8 组发完：STEPDUMP 的直接读与队列共用请求互斥，中途读到的是半截状态
                    sync_wait_queue(s)
                    up = fm1_stepdump(s, 1)
                    want = [(i, n) for i, st in enumerate(dump1["steps"]) for n in st["note"][:st["n"]]]
                    got = [(i, n) for i, st in enumerate(up["steps"]) for n in st["note"][:st["n"]]]
                    (s.ok if got == [(i, min(n + 12, 127)) for i, n in want] else s.fail)("⑩h +12 后轨 1 每个音高 +12（钳 127）")
                finally:
                    m = transpose_measured("PATTERN 1 2 -12", "⑩h TRANSPOSE −12（finally：+12 已尝试就必须配对）")
                    (s.ok if m["got"] == m["base"]["enqueued"] + 12 else s.fail)(
                        f"⑩h −12 ⇒ 正好 12 条（enqueued {m['base']['enqueued']}→{m['got']}）")
                    sync_wait_queue(s)
                bad = fm1_stepdump_diff(dump1, fm1_stepdump(s, 1))
                (s.ok if not bad else s.fail)(f"⑩h ±12 后轨 1 步数据 == 入口" if not bad else f"⑩h ±12 后轨 1 != 入口：{bad[:4]}")
                loads1 = sync_snap(s)["loads"]
                (s.ok if loads1 - loads0 <= 2 else s.fail)(
                    f"⑩h op 8 的 RELOAD 按自源处理（SYNC SNAP loads {loads0}→{loads1}，≤ 2：24 条 push 不重做初载）")
    finally:
        if capture_ok:
            fm1_restore_all_tracks(s, cap, "⑩g/h finally")

    # ---- 基底已变：SIMRELOAD + Store 草稿 ⇒ SEND 出确认对话框 ----
    rest = next((i for i, st in enumerate(dump1["steps"]) if st["n"] == 0 and st["time"] == 2), None)
    if rest is None:
        s.warn("⑩i 轨 1 没有空步可做草稿——SKIP")
    else:
        sync_device_select(s, 1) # SEND 按钮发的是页面选中轨的草稿：本地与 FM-1 都选轨 1
        apply("MODE 1", "⑩i 进 Store")
        apply(f"TOGGLE 1 {rest}", f"⑩i 轨 1 步 {rest} 只进草稿")
        s.cmd("SYNC DRAFT")
        m = re.search(r"^SYNC DRAFT late=1 mask=0x([0-9A-F]{2}) sel=\d+ reload=0x([0-9A-F]{2})", s.last, re.M)
        (s.ok if m and m.group(1) == "02" and m.group(2) == "00" else s.fail)("⑩i 草稿在轨 1、基底未变（reload=0x00）")
        s.cmd("SYNC SIMRELOAD 1")
        s.expect(r"^SYNC SIMRELOAD track=1 reload=0x02", "⑩i SIMRELOAD（外源 RELOAD）⇒ 轨 1 草稿基底已变")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑩i UI seq")
        time.sleep(0.3) # 首拍 update 把页面的 Now/Late 镜像对齐真值（SEND 按钮随 Store 占位）
        seq_tap(s, seq_bar_xy(True, SEQ_SEND), r'TAP .* page=20 -> SEQ send track=1 confirm hint="FM-1 RELOADED: SEND WILL OVERWRITE"',
                "⑩i TAP SEND ⇒ 重载确认对话框（不发）")
        s.capture("reload-dialog")
        seq_tap(s, seq_dlg_xy(SEQ_DLG_CANCEL), r'TAP .* page=20 -> SEQ dialog cancel hint="STORE: DRAFT KEPT"',
                "⑩i CANCEL：草稿留着")
        (s.ok if sync_draft(s)["mask"] == 0x02 else s.fail)("⑩i CANCEL 后草稿仍在、未发出")
        seq_tap(s, seq_bar_xy(True, SEQ_SEND), r'TAP .* page=20 -> SEQ send track=1 confirm', "⑩i 再弹对话框")
        st2 = sync_stats(s)
        seq_tap(s, seq_dlg_xy(SEQ_DLG_SEND_ALL), r'TAP .* page=20 -> SEQ dialog send hint="SEND TRACK 2: SENT"',
                "⑩i SEND：确认后发出")
        st3 = clean("i", st2)
        (s.ok if st3["enqueued"] == st2["enqueued"] + 64 else s.fail)(
            f"⑩i SEND 确认 ⇒ 正好 64 条（enqueued {st2['enqueued']}→{st3['enqueued']}）")
        s.cmd("SYNC DRAFT")
        s.expect(r"^SYNC DRAFT late=1 mask=0x00 .*reload=0x00", "⑩i SEND 后草稿清空、标记清零（仍在 Store）")
        apply("MODE 0", "⑩i 回 Now（无草稿直接切）")
        apply(f"STEPWRITE 1 {rest} 0 0 0 0 0 2 0 0", f"⑩i 轨 1 步 {rest} 还原为休止")
        sync_wait_queue(s) # 还原写排在 SEND 的 64 条之后：排空再读
        bad = fm1_stepdump_diff(dump1, fm1_stepdump(s, 1))
        (s.ok if not bad else s.fail)(f"⑩i 轨 1 步数据 == 入口" if not bad else f"⑩i 轨 1 != 入口：{bad[:4]}")
        if live0["sel"] != 1:
            sync_device_select(s, live0["sel"])
        st1 = st3

    # ---- SEND ALL（评审 Critical：0xFF 曾被「0x80 | 轨」的 DISCARD 掩码吃掉）----
    dump0 = fm1_stepdump(s, 0)
    rest0 = next((i for i, st in enumerate(dump0["steps"]) if st["n"] == 0 and st["time"] == 2), None)
    if rest0 is None or rest is None:
        s.warn("⑩k SEND ALL：轨 0 / 轨 1 没有可做草稿的空步——SKIP")
    else:
        apply("MODE 1", "⑩k 进 Store")
        apply(f"TOGGLE 0 {rest0}", f"⑩k 轨 0 步 {rest0} 只进草稿")
        sync_device_select(s, 1) # 草稿第一次从**设备选中轨**的步数据区播种：轨 1 的草稿要先把 FM-1 选到轨 1
        seq_wait_steps(s, 1, "⑩k 轨 1 草稿播种")
        apply(f"TOGGLE 1 {rest}", f"⑩k 轨 1 步 {rest} 只进草稿")
        st2 = sync_stats(s) # 基线取在选轨（一条 TRACK 请求）之后：SEND ALL 的增量才是纯 128
        s.cmd("SYNC DRAFT")
        s.expect(r"^SYNC DRAFT late=1 mask=0x03 ", "⑩k 两条轨各有一份草稿")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑩k UI seq")
        time.sleep(0.3)
        seq_tap(s, seq_bar_xy(False, SEQ_LIVE), r"TAP .* page=20 -> SEQ mode dialog( reload)? hint=", "⑩k TAP LIVE 芯片（Store → Live）⇒ 对话框")
        seq_tap(s, seq_dlg_xy(SEQ_DLG_SEND_ALL), r'TAP .* page=20 -> SEQ dialog send_all hint="SEND ALL: SENT"', "⑩k SEND ALL")
        st3 = clean("k", st2)
        (s.ok if st3["enqueued"] == st2["enqueued"] + 128 else s.fail)(
            f"⑩k SEND ALL ⇒ 正好 128 条 = 2 × 64（enqueued {st2['enqueued']}→{st3['enqueued']}）")
        s.cmd("SYNC DRAFT")
        s.expect(r"^SYNC DRAFT late=0 mask=0x00 ", "⑩k SEND ALL 后草稿清空、回 Now（CMD_SEQ_STORE 0 未被拒）")
        sync_wait_queue(s)
        s.cmd(f"FM1 TRACKSTEP 0 {rest0}")
        s.expect(r"^FM1 TRACKSTEP track=0 .*n=1 note=60,0,0,0", f"⑩k FM1 TRACKSTEP 0 {rest0} 直读 == 草稿写下去的步")
        s.cmd(f"FM1 TRACKSTEP 1 {rest}")
        s.expect(r"^FM1 TRACKSTEP track=1 .*n=1 note=60,0,0,0", f"⑩k FM1 TRACKSTEP 1 {rest} 直读 == 草稿写下去的步")
        apply(f"STEPWRITE 0 {rest0} 0 0 0 0 0 2 0 0", f"⑩k 轨 0 步 {rest0} 还原为休止")
        apply(f"STEPWRITE 1 {rest} 0 0 0 0 0 2 0 0", f"⑩k 轨 1 步 {rest} 还原为休止")
        sync_wait_queue(s)
        bad0 = fm1_stepdump_diff(dump0, fm1_stepdump(s, 0))
        (s.ok if not bad0 else s.fail)(f"⑩k 轨 0 步数据 == 入口" if not bad0 else f"⑩k 轨 0 != 入口：{bad0[:4]}")
        bad1 = fm1_stepdump_diff(dump1, fm1_stepdump(s, 1))
        (s.ok if not bad1 else s.fail)(f"⑩k 轨 1 步数据 == 入口" if not bad1 else f"⑩k 轨 1 != 入口：{bad1[:4]}")
        if sync_draft(s)["late"]:
            apply("MODE 2", "⑩k 收口：丢弃残留草稿回 Now")
        if live0["sel"] != 1:
            sync_device_select(s, live0["sel"])
        st1 = st3

    # ---- 收口：走带回入口态 ----
    apply("PLAY" if play0 else "STOP", "⑩j 走带回入口态")
    wait_live(lambda lv: lv["playing"] == play0, "j", f"playing == 入口 {play0}")
    clean("j", st1)


def run_sync(s: Session) -> None:
    """sync 场景（5C-3 Task 4，ADR-014）：双模式切换往返 + 编辑经 companion 执行端下发 + 乐观更新 / 合并 + 拒绝 +
    [操作员] FM-1 旋钮 push / 拔插 + 截屏像素；FM-1 写前捕获、收尾经执行端还原并逐项核对。

    ⓪ 前提（只读）：FM-1 已接（link=ready proto=12）；入口模式归一 LOCAL、停走带；Tab5 入口快照（页 / 选中轨 /
       autosave / `ENG SNAP` / `LIVEHASH`）；**写前捕获** `build/verify/fm1-orig-<时间戳>.txt`（FM1 INFO / TRACKDUMP ×4 /
       TRACKMIX ×4 / GET 1 0..49 / GET 0 0..70 / 四轨 STEPDUMP 步 + micro/fill/锁，逐条带时间戳）——第一条写之前落盘；`STORE AUTO OFF`；本地选中轨归 0
       （console `PARAM` 家族的轨号取本地选中轨，联动下本地冻结）。
    ① `SYNC MODE companion` ⇒ `ENG OUT muted=1`、本地 `ENG SNAP` 逐行冻结且 playing=0；`SYNC MODE local` ⇒ muted=0、
       `ENG SNAP` == 入口、`LIVEHASH` == 入口；Device 页 LOCAL 截屏（⑧ 的一半：按钮 / MODE 行 / `FM-1 CONNECTED - SWITCH?`）。
    ② 下发（全部经执行端，不用 `FM1 SET`）：Mixer 标题 TAP 选轨 → TRACK；`PARAM GLOBAL 0` BPM；Sound 槽拖动 ATK →
       TRACK_PARAM；`PARAM BATCH` 两条；Mixer MUTE / SOLO；鼓轨推子 → G_DRLVL——每项 `FM1 GET` / `TRACKMIX` / `SYNC LIVE`
       读回；`SYNC STATS` enqueued/acked 前进、0 超时 0 丢弃；Tab5 `ENG SNAP` 不变。
    ③ 乐观更新：`SYNC HOLD on` 扣住队列 ⇒ 拖动后 `SYNC SNAP` 立即显示新值而 `FM1 GET` 仍是旧值 ⇒ `HOLD off` ⇒ FM-1 到达。
    ④ 选择器换引擎 / 预置 ⇒ `FM1 EVENTS reload` 递增、`SYNC SNAP` 跟随（RELOAD push + loads）。
    ⑤ 合并：`HOLD on` 下 5 条同参数编辑（`PARAM GLOBAL 1` G_SWING——fm1_ctrl 只对瞬时 SET（同 scope+id）合并，
       TRACK_PARAM 保序不合并）⇒ `coalesced ≥ 1`、队列只剩合并后的一条、FM-1 终值 == 最后一次编辑。
    ⑧ 截屏（提前到 ⑥ 之前：⑥ 的拒绝提示会顶替 Sound 页提示行）：Device 页 COMPANION（MODE 行强调色、按钮文案变为
       LOCAL、无 SWITCH? 提示）+ Sound 页 COMPANION（BPM 槽显示 FM-1 值）。
    ⑥ 拒绝：STEP 格 TAP（`CMD_TOGGLE_STEP`，联动下无映射）⇒ Tab5 `ENG SNAP` / `ENG STEP` / `LIVEHASH` 不变、不入队、
       FM-1 四轨 TRACKDUMP 不变；Sound 页提示行 `NOT AVAILABLE IN COMPANION`（UI_ERROR）。
    ⑦ **[操作员]** 拧旋钮 ⇒ `FM1 EVENTS changed ≥ 1` + `SYNC SNAP PUSH last` 与 `FM1 GET` 一致；拔线 ⇒ `SYNC SNAP
       stale=1`、模式保持、队列清空（`dropped_on_disconnect` 计入被扣住的待发项）、Device 页 `FM-1 NOT CONNECTED`
       （UI_ERROR）、断线期间编辑被拒；重插 ⇒ `valid=1` 重载、新编辑到达 FM-1。无操作员时每段打印 `[操作员待办]`
       并**不计入 PASS/FAIL**（pending 计数；旋钮轮询 60s；拔插段只在旋钮已被观察到时才轮询）。
    ⑩ 联动映射（`sync_live_mapping`）：section ERASE 拒绝；CHAIN BEGIN / CANCEL 与 COMMIT 的走带门；SONG 模式、REC、
       SONG REC 往返；四轨步级捕获可保真时才做 undo/redo 与轨 1 TRANSPOSE ±12（后半对在 finally、段尾四轨还原）；
       SIMRELOAD + Store 草稿的 SEND 重载确认（CANCEL / SEND）；两轨草稿 SEND ALL（正好 128 条）并还原。
    ⑨ 还原：`sync_restore_fm1`（引擎/预置/kit 经选择器、参数经 `PARAM RAW`、电平 / mute / solo / 选中轨经 Mixer /
       `PARAM GLOBAL`）⇒ `SYNC LOAD` 后对捕获逐项核对；`SYNC MODE local` ⇒ `ENG SNAP` / `LIVEHASH` == 入口、本地选中轨 /
       页 / autosave 回入口。`try/finally`：断言未过、InjectError、截屏复位重跑都先还原 FM-1（Tab5 部分在复位后跳过，
       主循环重跑会重拍入口快照）。"""
    s.cmd("UI")
    m = re.search(r"UI page=(\w+) \((\d+)\)", s.last)
    entry_page = (m.group(1), m.group(2))
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    s.cmd("STORE STATS")
    auto0 = s.snap_int(r"autosave=(\d)")
    st = {"orig": None, "eng0": None, "h0": None, "h_entry": None, "restored": False}
    resets0 = s.resets

    def restore() -> None:
        try:
            if st["orig"] is not None:
                st["restored"] = sync_restore_fm1(s, st["orig"], "⑨")
            if st["orig"] is None:
                pass
            elif s.resets != resets0:
                # ScenarioRestart：截屏传输失败已把 Tab5 硬复位（从 flash 恢复）——FM-1 已还原，Tab5 入口快照是
                # 复位前的，拿它去写/断言复位后的设备只会假 FAIL；主循环重跑会重拍入口快照
                s.ser.note("sync 收口：本轮发生截屏复位（Tab5 已从 flash 恢复）——FM-1 已还原，跳过 Tab5 还原与 "
                           "LIVEHASH 自证；主循环重跑会重新拍入口快照")
            else:
                s.cmd("SYNC MODE local")
                s.expect(r"^SYNC MODE mode=local", "⑨ 收口：SYNC MODE local")
                (s.ok if sync_out_muted(s) == 0 else s.fail)("⑨ 收口：LOCAL 下 ENG OUT muted=0")
                nav_same(s, "⑨ 收口：本地 ENG SNAP == 入口", st["eng0"], nav_eng_snapshot(s))
                select_track(s, entry_sel)
                s.cmd(f"UI {entry_page[0]}")
                s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "⑨ 收口：回入口页")
                exit_hash = live_hash(s)
                (s.ok if exit_hash == st["h_entry"] else s.fail)(
                    f"⑨ 收口：LIVEHASH 入口 {st['h_entry']:08X} == 出口 {exit_hash:08X}（场景自证）")
        except InjectError as e:
            s.ser.note(f"sync 收口：Tab5 还原未完成：{e}")
            s.fail(f"⑨ 收口：Tab5 还原未完成：{e}")
        finally:
            try:
                store_cmd(s, "STORE AUTO ON" if auto0 else "STORE AUTO OFF",
                          r"^STORE AUTO (?:on|off)\r?$", "⑨ 收口：autosave 回入口开关")
            except InjectError as e:
                s.ser.note(f"sync 收口：autosave 未恢复：{e}")

    try:
        # ---------- ⓪ 前提 + 写前捕获 + 入口快照 ----------
        s.cmd("FM1 STATUS")
        if not re.search(r"^FM1 STATUS link=ready .*proto=12 .*need_upgrade=0", s.last, re.MULTILINE):
            raise InjectError(f"sync 场景要求 FM-1 已接且协议 12：{s.last.strip()[-200:]!r}")
        s.ok("⓪ FM-1 已接：link=ready proto=12 need_upgrade=0")
        m0 = sync_mode(s)
        if m0["mode"] != "local":
            s.ser.note(f"⓪ 入口模式为 {m0['mode']}（上一轮未收口）——先切回 LOCAL 拍入口快照")
            s.cmd("SYNC MODE local")
        # 开机后初载要 ~5s（10 个请求）；刚烧录/刚复位时起跑必须等快照变有效，
        # 否则入口断言测的是时序而不是状态。有界等待 ≤20s，等过才写注记。
        t_wait = time.monotonic()
        snap0 = sync_snap(s)
        while (snap0.get("valid") != 1 or snap0.get("stale") != 0) and time.monotonic() - t_wait < 20.0:
            time.sleep(0.5)
            snap0 = sync_snap(s)
        if time.monotonic() - t_wait >= 0.5:
            s.ser.note(f"⓪ 等初载完成 {time.monotonic() - t_wait:.1f}s（valid={snap0.get('valid')} stale={snap0.get('stale')}）")
        m0 = sync_mode(s)
        (s.ok if m0["valid"] == 1 and m0["stale"] == 0 else s.fail)(
            f"⓪ 入口 SYNC MODE {m0}（LOCAL 且快照 valid=1 stale=0；已等初载）")
        ensure_stopped(s)
        st["eng0"] = nav_eng_snapshot(s)
        st["h0"] = live_hash(s)
        ev_entry = fm1_events(s)
        s.ser.note(f"⓪ 入口 FM1 EVENTS {ev_entry}")
        s.cmd("PARAM 1")
        local_atk_entry = s.snap_int(r"PARAM track=\d+ id=1 value=(-?\d+)")   # 入口选中轨的 ATK（仅记录）
        local_bpm = param_global(s, SYNC_G_BPM)
        local_swing = param_global(s, SYNC_G_SWING)
        orig = fm1_capture(s, s.out_dir / f"fm1-orig-{s.stamp}.txt", steps=True)
        st["orig"] = orig
        s.ser.note(f"⓪ 入口快照：页 {entry_page[0]}、本地选中轨 {entry_sel}、autosave={auto0}、LIVEHASH={st['h0']:08X}、"
                   f"本地 ATK(轨 {entry_sel}) {local_atk_entry} / BPM {local_bpm}；FM-1 sel={orig['sel']} T0 engine={orig['td'][0]['engine']} "
                   f"preset={orig['td'][0]['preset']} BPM={orig['g'][0]} DRLVL={orig['g'][25]} mix={orig['mix']}")
        s.ok(f"⓪ 写前捕获已落盘 {orig['path'].name}（第一条写之前；sel={orig['sel']} "
             f"T0 engine={orig['td'][0]['engine']} preset={orig['td'][0]['preset']} BPM={orig['g'][0]} "
             f"DRLVL={orig['g'][25]} mix={orig['mix']} mutes=0x{orig['live']['mutes']:X} solos=0x{orig['live']['solos']:X}）")
        store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⓪ STORE AUTO OFF（本场景免自动存档）")
        st["h_entry"] = st["h0"]
        select_track(s, 0)
        # 归一化到轨 0 会改本地选中轨（选中轨在 LIVEHASH 里）：①/② 的「冻结/不变」基线取归一化后的状态；
        # 真入口哈希留给 ⑨（收口把选中轨还原到 entry_sel 之后再比）。入口本来就在轨 0 时两者相同。
        st["eng0"] = nav_eng_snapshot(s)
        st["h0"] = live_hash(s)
        s.cmd("PARAM 1")
        local_atk = s.snap_int(r"PARAM track=0 id=1 value=(-?\d+)")   # ② 的「本地 ATK 不变」读的是轨 0
        if st["h0"] != st["h_entry"]:
            s.ser.note(f"⓪ 入口选中轨 {entry_sel} ≠ 0：归一化后重拍基线（入口 {st['h_entry']:08X} → 基线 {st['h0']:08X}）")

        # ---------- ① 模式切换往返 ----------
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion valid=1 stale=0", "① SYNC MODE companion ⇒ mode=companion valid=1 stale=0")
        (s.ok if sync_out_muted(s) == 1 else s.fail)("① 联动：ENG OUT muted=1（本地引擎不出声）")
        eng_c = nav_eng_snapshot(s)
        nav_same(s, "① 联动：本地 ENG SNAP 冻结 == 入口", st["eng0"], eng_c)
        (s.ok if re.search(r"^ENG SNAP playing=0 ", eng_c[0]) else s.fail)("① 联动：ENG SNAP playing=0")
        (s.ok if live_hash(s) == st["h0"] else s.fail)(
            f"① 联动：LIVEHASH {live_hash(s):08X} == 入口 {st['h0']:08X}")
        s.cmd("SYNC MODE local")
        s.expect(r"^SYNC MODE mode=local", "① SYNC MODE local")
        # 触摸入口：Device 页提示行文字本身可点（曾是被当成按钮的纯文字），右侧按钮切回
        s.cmd("UI device")
        s.expect(r"UI page=device \(19\)", "① UI device")
        s.cmd("TAP 300 630")
        s.expect(r"TAP 300,630 page=19 -> MODE companion", "① 点提示行 'FM-1 CONNECTED - TAP TO SWITCH' ⇒ MODE companion")
        s.cmd("SYNC MODE")
        s.expect(r"^SYNC MODE mode=companion", "① 提示行切换后 mode=companion")
        s.cmd("TAP 1108 611")
        s.expect(r"TAP 1108,611 page=19 -> MODE local", "① 点模式按钮 ⇒ MODE local")
        s.cmd("SYNC MODE")
        s.expect(r"^SYNC MODE mode=local", "① 按钮切换后 mode=local")
        (s.ok if sync_out_muted(s) == 0 else s.fail)("① 切回：ENG OUT muted=0")
        nav_same(s, "① 切回：本地 ENG SNAP == 入口", st["eng0"], nav_eng_snapshot(s))
        (s.ok if live_hash(s) == st["h0"] else s.fail)(
            f"① 切回：LIVEHASH {live_hash(s):08X} == 入口 {st['h0']:08X}")
        s.cmd("UI device")
        s.expect(r"UI page=device \(19\)", "⑧ Device 页（LOCAL）")
        time.sleep(0.3)
        img_local = s.capture("device-local")
        s.probe(img_local, "⑧ LOCAL：模式按钮底色 UI_ACCENT", 1000, DEV_BTN_XY[1], C_YELLOW)
        n_local = count_region(img_local, DEV_BTN_BOX, C_BG, 16)
        (s.ok if n_local >= 20 else s.fail)(f"⑧ LOCAL：按钮文字（UI_BG 压在强调色上）像素 {n_local}（阈值 ≥20）")
        s.probe_region(img_local, "⑧ LOCAL：MODE 行文字 UI_TEXT", DEV_MODE_BOX, C_TEXT, 16, 20)
        s.probe_region(img_local, f"⑧ LOCAL：提示行 '{DEV_HINT_LOCAL}' UI_ACCENT", DEV_HINT_BOX, C_YELLOW, 16, 20)
        s.probe_region(img_local, "⑧ LOCAL：SYNC 行 UI_TEXT_DIM", DEV_SYNC_BOX, C_TEXT_DIM, 16, 20)
        s.probe_region(img_local, "⑧ LOCAL：SNAP 行 UI_TEXT_DIM", DEV_SNAP_BOX, C_TEXT_DIM, 16, 20)
        s.cmd("UI DEVICE")
        s.expect(r"^UI DEVICE valid=1 .*mode=local snap_valid=1 snap_stale=0 ", "⑧ LOCAL：UI DEVICE mode=local snap_valid=1 snap_stale=0")

        # ---------- ② 下发：全部经 companion 执行端 ----------
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion valid=1 stale=0", "② SYNC MODE companion")
        stats0 = sync_stats(s)
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "② UI mixer")
        x, y = mixer_title_xy(1)
        s.cmd(f"TAP {x} {y}")
        s.expect(r"-> TRACKS select track=1 CMD_SELECT_TRACK", "② Mixer 标题 TAP track=1 → CMD_SELECT_TRACK")
        sync_wait_queue(s)
        lv = sync_wait(lambda: sync_live(s), lambda l: l["sel"] == 1, SYNC_RELOAD_S)
        (s.ok if lv["sel"] == 1 else s.fail)(f"② 选轨：FM-1 LIVE sel={lv['sel']}（期望 1）")
        bpm_new = orig["g"][0] + 7 if orig["g"][0] + 7 <= 240 else orig["g"][0] - 7
        s.cmd(f"PARAM GLOBAL {SYNC_G_BPM} {bpm_new}")
        s.expect(rf"^PARAM GLOBAL id={SYNC_G_BPM} value={bpm_new} applied={local_bpm} ",
                 f"② BPM：PARAM GLOBAL 0 {bpm_new}（applied={local_bpm} = 本地值不动）")
        sync_wait_queue(s)
        got = fm1_get(s, 1, SYNC_G_BPM)
        (s.ok if got == bpm_new else s.fail)(f"② BPM：FM1 GET 1 0 = {got}（期望 {bpm_new}）")
        (s.ok if sync_snap(s)["g"][SYNC_G_BPM] == bpm_new else s.fail)(f"② BPM：SYNC SNAP g0 = {bpm_new}")
        sync_device_select(s, 0)
        s.cmd("UI sound")
        s.expect(r"UI page=sound \(6\)", "② UI sound")
        sound_expand_all(s, "②")
        sl = sound_slot(s, 2, 0)
        if (sl["label"] != "ATK" or sl["scope"] != 0 or sl["id"] != SYNC_P_ATK or not sl["present"] or sl["locked"]):
            raise InjectError(f"② Sound 卡 2 槽 0 不是可编辑的 ATK：{sl}")
        cur = fm1_get(s, 0, SYNC_P_ATK)
        (s.ok if sl["value"] == cur else s.fail)(f"② Sound 页 ATK 槽显示 FM-1 值 {sl['value']}（FM1 GET 0 1 = {cur}）")
        d_atk = sound_desc(s, 0, SYNC_P_ATK)
        used = set()
        want = sync_drag_atk(s, sl, d_atk, cur, used, "② 参数：ATK 槽拖动")
        sync_wait_queue(s)
        got = fm1_get(s, 0, SYNC_P_ATK)
        (s.ok if got == want else s.fail)(f"② 参数：FM1 GET 0 1 = {got}（期望 {want}；TRACK_PARAM[0]）")
        (s.ok if sync_snap(s)["trk"][0]["params"][SYNC_P_ATK] == want else s.fail)(f"② 参数：SYNC SNAP T0 p1 = {want}")
        dec, sus = fm1_get(s, 0, 2), fm1_get(s, 0, 3)
        d_dec, d_sus = sound_desc(s, 0, 2), sound_desc(s, 0, 3)
        v_dec = dec + 1 if dec < d_dec["max"] else dec - 1
        v_sus = sus + 1 if sus < d_sus["max"] else sus - 1
        s.cmd(f"PARAM BATCH 2 {v_dec} 3 {v_sus}")
        s.expect(rf"^PARAM BATCH track=0 n=2 id=2 value={v_dec} applied=\d+ id=3 value={v_sus} applied=\d+",
                 f"② 批量：PARAM BATCH 2 {v_dec} 3 {v_sus}")
        sync_wait_queue(s)
        got = (fm1_get(s, 0, 2), fm1_get(s, 0, 3))
        (s.ok if got == (v_dec, v_sus) else s.fail)(
            f"② 批量：FM1 GET 0 2/0 3 = {got}（期望 ({v_dec}, {v_sus})；两条 TRACK_PARAM 保序）")
        s.cmd("UI mixer")
        s.expect(r"UI page=mixer \(1\)", "② UI mixer（mute/solo/鼓轨）")
        # FM-1 的 mute/solo 是用户状态（入口可能已置位）：先把轨 1 的 MUTE/SOLO 归一到 0，
        # 判据才不依赖入口；收口按写前捕获还原。
        tm1 = fm1_trackmix(s, 1)
        if tm1[1]:
            s.cmd("TAP %d %d" % mixer_btn_xy(1, 0))
            s.expect(r"-> MIXER mute track=1 value=0", "② 归一：MUTE 轨 1 回 0（入口已置位）")
            sync_wait_queue(s)
        if sync_live(s)["solos"] & 0b10:
            s.cmd("TAP %d %d" % mixer_btn_xy(1, 1))
            s.expect(r"-> MIXER solo track=1 value=0", "② 归一：SOLO 轨 1 回 0（入口已置位）")
            sync_wait_queue(s)
        tm1 = fm1_trackmix(s, 1)
        s.cmd("TAP %d %d" % mixer_btn_xy(1, 0))
        s.expect(r"-> MIXER mute track=1 value=1", "② MUTE TAP track=1")
        sync_wait_queue(s)
        tm = fm1_trackmix(s, 1)
        (s.ok if tm == (tm1[0], 1) else s.fail)(f"② mute：FM1 TRACKMIX 1 = {tm}（期望 ({tm1[0]}, 1)：level 不变）")
        (s.ok if sync_snap(s)["trk"][1]["mute"] == 1 else s.fail)("② mute：SYNC SNAP T1 mute=1")
        s.cmd("TAP %d %d" % mixer_btn_xy(1, 1))
        s.expect(r"-> MIXER solo track=1 value=1", "② SOLO TAP track=1")
        sync_wait_queue(s)
        lv = sync_wait(lambda: sync_live(s), lambda l: l["solos"] == 0b10, SYNC_RELOAD_S)
        (s.ok if lv["solos"] == 0b10 else s.fail)(
            f"② solo：FM-1 LIVE solos=0x{lv['solos']:X}（期望 0x2：LIVE op6 key5 按下/松开两条）")
        # 入口 G_DRLVL 可能就在 y=TOP+40 的落点（实测 114）：改用会改变值的落点（±4px 搜索到精确值）
        want_g = 64 if orig["g"][SYNC_G_DRLVL] != 64 else 80
        (s.ok if sync_fader_set(s, 3, want_g) else s.fail)(f"② 鼓轨推子 TAP ⇒ G_DRLVL={want_g}")
        dv = want_g
        g = fm1_get(s, 1, SYNC_G_DRLVL)
        (s.ok if g == dv and g != orig["g"][SYNC_G_DRLVL] else s.fail)(
            f"② 鼓轨电平：FM1 GET 1 25 = {g}（期望 {dv} = 推子值；原值 {orig['g'][SYNC_G_DRLVL]}）")
        s.cmd(f"UI MIXER LEVEL {MIXER_DRUM}")
        s.expect(rf"^UI MIXER LEVEL track={MIXER_DRUM} value={dv}", "② 鼓轨电平：UI MIXER LEVEL 3 == 推子值")
        (s.ok if sync_snap(s)["trk"][3]["level"] == dv else s.fail)(f"② 鼓轨电平：SYNC SNAP T3 level = {dv}")
        stats1 = sync_wait_queue(s)
        (s.ok if stats1["enqueued"] > stats0["enqueued"] and stats1["acked"] > stats0["acked"] else s.fail)(
            f"② SYNC STATS enqueued {stats0['enqueued']}→{stats1['enqueued']} acked {stats0['acked']}→{stats1['acked']}")
        (s.ok if stats1["timed_out"] == 0 and stats1["dropped"] == 0 else s.fail)(
            f"② 无超时/丢弃：timed_out={stats1['timed_out']} dropped={stats1['dropped']}")
        ev_now = fm1_events(s)
        if ev_now["timeouts"] > ev_entry["timeouts"]:
            s.warn(f"② 会话层请求超时 FM1 EVENTS timeouts {ev_entry['timeouts']}→{ev_now['timeouts']}"
                   f"（fm1_session 的计数，含后台 LIVE 轮询；队列 timed_out={stats1['timed_out']}）")
        nav_same(s, "② Tab5 ENG SNAP 不变", st["eng0"], nav_eng_snapshot(s))
        s.cmd("PARAM 1")
        s.expect(rf"^PARAM track=0 id=1 value={local_atk} ", f"② 本地 ATK 仍为 {local_atk}（PARAM 读的是本地引擎）")
        (s.ok if param_global(s, SYNC_G_BPM) == local_bpm else s.fail)(f"② 本地 BPM 仍为 {local_bpm}")

        # ---------- ③ 乐观更新：HOLD 扣住队列 ----------
        sync_device_select(s, 0)
        s.cmd("UI sound")
        s.expect(r"UI page=sound \(6\)", "③ UI sound")
        sl = sound_slot(s, 2, 0)
        cur = fm1_get(s, 0, SYNC_P_ATK)
        s.cmd("SYNC HOLD on")
        s.expect(r"^SYNC HOLD on", "③ SYNC HOLD on")
        want = sync_drag_atk(s, sl, d_atk, cur, used, "③ 乐观更新：ATK 槽拖动（队列被扣住）")
        sn = sync_snap(s)
        stq = sync_stats(s)
        (s.ok if sn["trk"][0]["params"][SYNC_P_ATK] == want else s.fail)(
            f"③ 乐观更新：SYNC SNAP T0 p1 = {sn['trk'][0]['params'][SYNC_P_ATK]}（期望 {want}：入队即更新）")
        (s.ok if stq["queue"] >= 1 else s.fail)(f"③ 队列被 HOLD 扣住：queue={stq['queue']}（期望 ≥1）")
        got = fm1_get(s, 0, SYNC_P_ATK)
        (s.ok if got == cur else s.fail)(f"③ FM-1 尚未收到：FM1 GET 0 1 = {got}（期望旧值 {cur}）")
        s.cmd("SYNC HOLD off")
        s.expect(r"^SYNC HOLD off", "③ SYNC HOLD off")
        sync_wait_queue(s)
        got = fm1_get(s, 0, SYNC_P_ATK)
        (s.ok if got == want else s.fail)(f"③ HOLD off 后 FM1 GET 0 1 = {got}（期望 {want}）")

        # ---------- ④ 引擎 / 预置经选择器 ⇒ RELOAD push ----------
        ev0 = fm1_events(s)
        sn0 = sync_snap(s)
        new_engine = 5 if orig["td"][0]["engine"] != 5 else 6
        s.cmd("UI sound")
        s.expect(r"UI page=sound \(6\)", "④ UI sound")
        s.cmd("TAP %d %d" % SOUND_NAME_ROW0)
        s.expect(r"-> SOUND pick open row=0", "④ 打开引擎选择器")
        rows = sound_pick_status(s)["rows"]
        sound_pick_tap(s, new_engine, rf"-> SOUND pick engine={new_engine} CMD_SET_ENGINE", f"④ 选择引擎 {new_engine}")
        # 快照的 engine 字段是乐观更新（入队即写）：落地判据取 RELOAD push 计数与 **loads**（重载完成）
        both = sync_wait(lambda: (sync_snap(s), fm1_events(s)),
                         lambda b: b[1]["reload"] > ev0["reload"] and b[0]["loads"] > sn0["loads"]
                         and b[0]["trk"][0]["engine"] == new_engine, SYNC_RELOAD_S)
        sn1, ev1 = both
        (s.ok if ev1["reload"] > ev0["reload"] else s.fail)(
            f"④ FM1 EVENTS reload {ev0['reload']}→{ev1['reload']}（CMD_SET_ENGINE ⇒ RELOAD push）")
        (s.ok if sn1["push"]["reload"] > sn0["push"]["reload"] and sn1["loads"] > sn0["loads"] else s.fail)(
            f"④ SYNC SNAP PUSH reload {sn0['push']['reload']}→{sn1['push']['reload']} loads {sn0['loads']}→{sn1['loads']}")
        (s.ok if sn1["trk"][0]["engine"] == new_engine else s.fail)(
            f"④ SYNC SNAP T0 engine = {sn1['trk'][0]['engine']}（期望 {new_engine}）")
        td = fm1_trackdump(s, 0)
        (s.ok if td["engine"] == new_engine else s.fail)(f"④ FM1 TRACKDUMP 0 engine = {td['engine']}（期望 {new_engine}）")
        s.ser.note(f"④ 引擎选择器 rows={rows}；TRACKDUMP 0 preset 仍 {td['preset']}")
        new_preset = 3 if td["preset"] != 3 else 2
        s.cmd("TAP %d %d" % SOUND_NAME_ROW1)
        s.expect(r"-> SOUND pick open row=1", "④ 打开预置选择器")
        stp = sound_pick_status(s)
        new_preset = min(new_preset, stp["rows"] - 1)
        sound_pick_tap(s, new_preset, rf"-> SOUND pick preset={new_preset} CMD_SET_PRESET", f"④ 选择预置 {new_preset}")
        both = sync_wait(lambda: (sync_snap(s), fm1_events(s)),
                         lambda b: b[1]["reload"] > ev1["reload"] and b[0]["loads"] > sn1["loads"]
                         and b[0]["trk"][0]["preset"] == new_preset, SYNC_RELOAD_S)
        sn2, ev2 = both
        (s.ok if ev2["reload"] > ev1["reload"] else s.fail)(
            f"④ FM1 EVENTS reload {ev1['reload']}→{ev2['reload']}（CMD_SET_PRESET ⇒ RELOAD push）")
        (s.ok if sn2["push"]["reload"] > sn1["push"]["reload"] and sn2["loads"] > sn1["loads"]
         and sn2["trk"][0]["preset"] == new_preset else s.fail)(
            f"④ SYNC SNAP PUSH reload {sn1['push']['reload']}→{sn2['push']['reload']} loads {sn1['loads']}→{sn2['loads']} "
            f"T0 preset = {sn2['trk'][0]['preset']} engine = {sn2['trk'][0]['engine']}"
            f"（期望 {new_preset} / {new_engine}）")
        td = fm1_trackdump(s, 0)
        (s.ok if (td["engine"], td["preset"]) == (new_engine, new_preset) else s.fail)(
            f"④ FM1 TRACKDUMP 0 engine/preset = {td['engine']}/{td['preset']}（期望 {new_engine}/{new_preset}）")
        s.cmd("UI SOUND PICK")
        s.expect(r"UI SOUND PICK open=0", "④ 选择器已关闭")

        # ---------- ⑤ 合并：HOLD 下 5 条同参数编辑 ----------
        # fm1_ctrl 的瞬时合并只对 `SYNC_REQ_SET`（同一 scope+id：全局参数写）生效；轨道参数（TRACK_PARAM）
        # 保序不合并——所以用全局 G_SWING（id 1）做 5 条连续写
        cur = fm1_get(s, 1, SYNC_G_SWING)
        d_sw = sound_desc(s, 1, SYNC_G_SWING)
        vals = [v for v in range(d_sw["min"], d_sw["max"] + 1) if v != cur][:5]
        if len(vals) < 5:
            raise InjectError(f"⑤ G_SWING 值域 [{d_sw['min']}..{d_sw['max']}] 不足以取 5 个不同值")
        s.cmd("SYNC HOLD on")
        s.expect(r"^SYNC HOLD on", "⑤ SYNC HOLD on")
        st0 = sync_stats(s)
        s.cmd_batch([f"PARAM GLOBAL {SYNC_G_SWING} {v}" for v in vals])
        got = re.findall(rf"^PARAM GLOBAL id={SYNC_G_SWING} value=(-?\d+) applied={local_swing}", s.last, re.MULTILINE)
        (s.ok if got == [str(v) for v in vals] else s.fail)(
            f"⑤ 5 条 PARAM GLOBAL 1 写入回显 {got}（期望 {vals}；applied={local_swing} 本地不动）")
        st1 = sync_stats(s)
        coal = st1["coalesced"] - st0["coalesced"]
        (s.ok if st1["enqueued"] - st0["enqueued"] == 5 and st1["queue"] == 5 - coal else s.fail)(
            f"⑤ HOLD 下 enqueued +{st1['enqueued'] - st0['enqueued']}、queue={st1['queue']}（期望 +5、{5 - coal}）")
        (s.ok if coal >= 1 else s.fail)(f"⑤ coalesced {st0['coalesced']}→{st1['coalesced']}（期望 ≥1：同 scope+id 队尾合并）")
        (s.ok if sync_snap(s)["g"][SYNC_G_SWING] == vals[-1] else s.fail)(
            f"⑤ SYNC SNAP g1 = 最后一次编辑 {vals[-1]}")
        s.cmd("SYNC HOLD off")
        s.expect(r"^SYNC HOLD off", "⑤ SYNC HOLD off")
        st2 = sync_wait_queue(s)
        got = fm1_get(s, 1, SYNC_G_SWING)
        (s.ok if got == vals[-1] else s.fail)(f"⑤ FM-1 终值 FM1 GET 1 1 = {got}（期望最后一次编辑 {vals[-1]}）")
        (s.ok if st2["acked"] == st2["enqueued"] - st2["coalesced"] else s.fail)(
            f"⑤ 恒等式 enqueued − coalesced == acked（{st2['enqueued']} − {st2['coalesced']} == {st2['acked']}）")

        # ---------- ⑧ 截屏（COMPANION）：Device + Sound ----------
        s.cmd("UI device")
        s.expect(r"UI page=device \(19\)", "⑧ Device 页（COMPANION）")
        time.sleep(0.3)
        img_c = s.capture("device-companion")
        s.probe(img_c, "⑧ COMPANION：模式按钮底色 UI_ACCENT", 1000, DEV_BTN_XY[1], C_YELLOW)
        n_c = count_region(img_c, DEV_BTN_BOX, C_BG, 16)
        (s.ok if n_c >= 20 else s.fail)(f"⑧ COMPANION：按钮文字像素 {n_c}（阈值 ≥20）")
        (s.ok if n_c != n_local else s.fail)(
            f"⑧ 按钮文案随模式变化：LOCAL 帧文字像素 {n_local} ≠ COMPANION 帧 {n_c}（COMPANION ↔ LOCAL 字数不同）")
        s.probe_region(img_c, "⑧ COMPANION：MODE 行文字 UI_ACCENT", DEV_MODE_BOX, C_YELLOW, 16, 20)
        n_hint = count_region(img_c, DEV_HINT_BOX, C_YELLOW, 16)
        (s.ok if n_hint < 10 else s.fail)(f"⑧ COMPANION：提示行无 '{DEV_HINT_LOCAL}'（accent 像素 {n_hint} < 10）")
        s.probe_region(img_c, "⑧ COMPANION：SYNC 行 UI_TEXT_DIM", DEV_SYNC_BOX, C_TEXT_DIM, 16, 20)
        s.probe_region(img_c, "⑧ COMPANION：SNAP 行 UI_TEXT_DIM", DEV_SNAP_BOX, C_TEXT_DIM, 16, 20)
        s.cmd("UI DEVICE")
        s.expect(r"^UI DEVICE valid=1 .*mode=companion snap_valid=1 snap_stale=0 ", "⑧ COMPANION：UI DEVICE mode=companion")
        sync_device_select(s, 0)
        s.cmd("UI sound")
        s.expect(r"UI page=sound \(6\)", "⑧ Sound 页（COMPANION）")
        sound_focus(s, 0)
        sound_scroll(s, 0)
        time.sleep(0.3)
        img_s = s.capture("sound-companion")
        s.probe(img_s, "⑧ Sound：Global 卡底 UI_PANEL", *sound_card_probe(0, 0, 0), C_PANEL, 10)
        s.probe_region(img_s, "⑧ Sound：提示行灰字（无拒绝/断线提示）", SOUND_HINT_BOX, C_TEXT_DIM, 24, 40)
        (s.ok if count_region(img_s, SOUND_HINT_BOX, C_ERROR, 16) == 0 else s.fail)("⑧ Sound：提示行无 UI_ERROR 像素")
        bpm_slot = sound_slot(s, 0, 0)
        rect = bpm_slot["rect"]
        s.probe(img_s, "⑧ Sound：焦点槽（BPM）描边 UI_ACCENT", rect[0] + 2, rect[1] + 66, C_YELLOW, 10)
        g = fm1_get(s, 1, SYNC_G_BPM)
        (s.ok if bpm_slot["value"] == g and g == bpm_new else s.fail)(
            f"⑧ Sound：BPM 槽显示 FM-1 值 {bpm_slot['value']}（FM1 GET 1 0 = {g}）")
        cx, cy = sound_slot_xy(rect)
        s.probe_region(img_s, "⑧ Sound：BPM 值文本（UI_TEXT）", (cx - 40, cy - 9, cx + 40, cy + 9), C_TEXT, 24, 20)

        # ---------- ⑥ 拒绝：联动下 TOOLS 的 INIT SOUND（CMD_TOOLS 无执行端映射，ADR-014 A.3）----------
        # 旧 ⑥（旧 STEP 页 local_based 步编辑被拒）随页面在 5D-1b 退役；不变量换成一个同样「无执行端
        # 映射」的页面入口：TOOLS 页两段式确认后的 INIT SOUND——state_apply 回 false、edit_rejected
        # 置位（Sound 页提示行据此显示 NOT AVAILABLE IN COMPANION）、本地引擎与 FM-1 都不变、不入队。
        before_eng = nav_eng_snapshot(s)
        before_hash = live_hash(s)
        st0 = sync_stats(s)
        td_before = [fm1_trackdump(s, k) for k in range(4)]
        s.cmd("UI tools")
        s.expect(r"UI page=tools \(18\)", "⑥ UI tools")
        armed, _status = tools_tap(s, 1)
        (s.ok if armed is True else s.fail)("⑥ INIT SOUND 第一次点：只进入预备态（未下发）")
        armed, _status = tools_tap(s, 1)
        (s.ok if armed is False else s.fail)("⑥ INIT SOUND 窗口内再点：执行（state_apply 被拒）")
        nav_same(s, "⑥ Tab5 ENG SNAP 不变（INIT SOUND 未写本地引擎）", before_eng, nav_eng_snapshot(s))
        (s.ok if live_hash(s) == before_hash else s.fail)("⑥ LIVEHASH 不变")
        st1 = sync_stats(s)
        (s.ok if st1["enqueued"] == st0["enqueued"] else s.fail)(
            f"⑥ 无执行端映射的命令被拒、不入队（ADR-014 A.3）：enqueued {st0['enqueued']}→{st1['enqueued']}")
        td_after = [fm1_trackdump(s, k) for k in range(4)]
        (s.ok if td_after == td_before else s.fail)("⑥ FM-1 四轨 TRACKDUMP（引擎/预置/71 参数）不变")
        s.cmd("UI sound")
        s.expect(r"UI page=sound \(6\)", "⑥ UI sound（看拒绝提示）")
        time.sleep(0.3)
        img_r = s.capture("sound-rejected")
        n_err = count_region(img_r, SOUND_HINT_BOX, C_ERROR, 16)
        (s.ok if n_err >= 20 else s.fail)(
            f"⑥ Sound 页提示行 'NOT AVAILABLE IN COMPANION'（UI_ERROR 像素 {n_err} ≥ 20）")
        (s.ok if re.search(r"^ENG SNAP playing=0 ", nav_eng_snapshot(s)[0]) else s.fail)("⑥ 本地引擎仍停止")
        try:
            sync_live_mapping(s, orig)
        finally:
            s.cmd("UI sound")

        # ---------- ⑦ [操作员] FM-1 旋钮 push / 拔插 ----------
        ev = fm1_events(s)
        base = ev["changed"]
        op_prompt(s, f"⑦a 请在 FM-1 上拧一个**声音参数**旋钮（不要切换引擎或预置）——等待 {SYNC_OP_WAIT_S:.0f}s")
        t0 = time.monotonic()
        while True:
            ev = fm1_events(s)
            if ev["changed"] > base:
                break
            if time.monotonic() - t0 >= SYNC_OP_WAIT_S:
                break
            time.sleep(1.0)
        knob_seen = ev["changed"] > base
        if knob_seen:
            waited = time.monotonic() - t0
            s.ok(f"⑦a 操作员拧旋钮：FM1 EVENTS changed {base}→{ev['changed']}（等了 {waited:.1f}s）")
            sn = sync_snap(s)
            (s.ok if sn["push"]["changed"] > 0 and sn["push"]["last"] == ev["last"] else s.fail)(
                f"⑦a SYNC SNAP PUSH changed={sn['push']['changed']} last={sn['push']['last']} == FM1 EVENTS last={ev['last']}")
            cmd, scope, pid, value = ev["last"]
            got = fm1_get(s, scope, pid)
            (s.ok if got == value else s.fail)(f"⑦a push 值 FM1 GET {scope} {pid} = {got}（期望 {value}）")
            lv = sync_live(s)
            if scope == 0 and pid in SYNC_P_SAMPLE:
                sn = sync_snap(s)
                (s.ok if sn["trk"][lv["sel"]]["params"][pid] == value else s.fail)(
                    f"⑦a SYNC SNAP T{lv['sel']} p{pid} = {sn['trk'][lv['sel']]['params'][pid]}（期望 {value}：快照随 push 变化）")
            else:
                s.ser.note(f"⑦a push 的 scope/id ({scope},{pid}) 不在 SYNC SNAP 抽样集里：以 PUSH last 与 FM1 GET 对照为准")
            # ⑦b 拔线：先扣住一条待发项，断线应清空队列并计入 dropped_on_disconnect
            s.cmd("SYNC HOLD on")
            s.expect(r"^SYNC HOLD on", "⑦b SYNC HOLD on（扣住一条待发项）")
            st0 = sync_stats(s)
            s.cmd(f"PARAM GLOBAL {SYNC_G_SWING} {vals[0]}")
            stq = sync_stats(s)
            (s.ok if stq["queue"] == 1 else s.fail)(f"⑦b 待发项入队：queue={stq['queue']}（期望 1）")
            op_prompt(s, f"⑦b 请拔掉 FM-1 的 USB 线——等待 {SYNC_OP_WAIT_S:.0f}s")
            t0 = time.monotonic()
            while True:
                s.cmd("FM1 STATUS")
                if re.search(r"^FM1 STATUS link=none", s.last, re.MULTILINE):
                    break
                if time.monotonic() - t0 >= SYNC_OP_WAIT_S:
                    break
                time.sleep(1.0)
            unplugged = re.search(r"^FM1 STATUS link=none", s.last, re.MULTILINE) is not None
            if unplugged:
                s.ok(f"⑦b 操作员拔线：FM1 STATUS link=none（等了 {time.monotonic() - t0:.1f}s）")
                sn = sync_wait(lambda: sync_snap(s), lambda x: x["stale"] == 1, SYNC_RELOAD_S)
                (s.ok if sn["valid"] == 0 and sn["stale"] == 1 else s.fail)(
                    f"⑦b SYNC SNAP valid={sn['valid']} stale={sn['stale']}（期望 0 / 1）")
                m = sync_mode(s)
                (s.ok if m["mode"] == "companion" else s.fail)(f"⑦b 模式保持联动：{m}")
                st1 = sync_stats(s)
                (s.ok if st1["queue"] == 0 and st1["dropped_on_disconnect"] >= st0["dropped_on_disconnect"] + 1 else s.fail)(
                    f"⑦b 队列清空 queue={st1['queue']}，dropped_on_disconnect "
                    f"{st0['dropped_on_disconnect']}→{st1['dropped_on_disconnect']}（期望 ≥+1）")
                s.cmd("SYNC HOLD off")
                s.expect(r"^SYNC HOLD off", "⑦b SYNC HOLD off")
                st2 = sync_stats(s)
                s.cmd(f"PARAM GLOBAL {SYNC_G_SWING} {vals[1]}")
                st3 = sync_stats(s)
                (s.ok if st3["enqueued"] == st2["enqueued"] else s.fail)(
                    f"⑦b 断线期间编辑被拒绝：enqueued {st2['enqueued']}→{st3['enqueued']}")
                s.cmd("UI device")
                s.expect(r"UI page=device \(19\)", "⑦b Device 页（断线）")
                time.sleep(0.3)
                img_x = s.capture("device-stale")
                s.probe_region(img_x, f"⑦b 提示行 '{DEV_HINT_STALE}'（UI_ERROR）", DEV_HINT_BOX, C_ERROR, 16, 20)
                (s.ok if count_region(img_x, DEV_HINT_BOX, C_YELLOW, 16) < 10 else s.fail)("⑦b 提示行无强调色像素")
                s.cmd("UI DEVICE")
                s.expect(r"^UI DEVICE .*mode=companion snap_valid=0 snap_stale=1 ", "⑦b UI DEVICE mode=companion snap_valid=0 snap_stale=1")
                op_prompt(s, f"⑦c 请把 FM-1 的 USB 线插回——等待 {SYNC_REPLUG_WAIT_S:.0f}s")
                t0 = time.monotonic()
                m = sync_wait(sync_mode, lambda x: x["valid"] == 1 and x["stale"] == 0, SYNC_REPLUG_WAIT_S)
                if m["valid"] == 1 and m["stale"] == 0:
                    s.ok(f"⑦c 操作员重插：SYNC MODE {m}（等了 {time.monotonic() - t0:.1f}s；初载已重做）")
                    (s.ok if m["mode"] == "companion" else s.fail)("⑦c 模式仍为联动")
                    s.cmd(f"PARAM GLOBAL {SYNC_G_SWING} {vals[2]}")
                    sync_wait_queue(s)
                    got = fm1_get(s, 1, SYNC_G_SWING)
                    (s.ok if got == vals[2] else s.fail)(
                        f"⑦c 新编辑到达 FM-1：FM1 GET 1 1 = {got}（期望 {vals[2]}）")
                else:
                    s.cmd("SYNC HOLD off")
                    s.deferred(f"⑦c 重插：{SYNC_REPLUG_WAIT_S:.0f}s 内 SYNC MODE 未回到 valid=1 stale=0（{m}）——FM-1 处于断线，"
                               f"收尾还原需要链路；请插回后重跑")
            else:
                s.cmd("SYNC HOLD off")
                s.expect(r"^SYNC HOLD off", "⑦b SYNC HOLD off（未拔线，放行待发项）")
                sync_wait_queue(s)
                s.deferred(f"⑦b 拔线：{SYNC_OP_WAIT_S:.0f}s 内 FM1 STATUS 未报 link=none（未拔线）——stale/模式保持/队列清空/"
                           f"NOT CONNECTED 提示未验证")
                s.deferred("⑦c 重插：因 ⑦b 未拔线而未执行——重载 valid=1 与新编辑到达未验证")
        else:
            s.deferred(f"⑦a FM-1 旋钮 push：{SYNC_OP_WAIT_S:.0f}s 内 FM1 EVENTS changed 未递增（{base}）——未验证")
            s.deferred("⑦b 拔线：无操作员（⑦a 未观察到），未轮询——stale/模式保持/队列清空/NOT CONNECTED 提示未验证")
            s.deferred("⑦c 重插：无操作员，未执行——重载 valid=1 与新编辑到达未验证")
    finally:
        restore()


# ==================================================================================================
# seq 场景（5D-1a Task 5）：Sequencer 页（页 id 20 = `seq`，page_seq.c）——① 页结构与池 → ② LOCAL 鼓格（点 / 拖画 /
# 力度四档 / 键盘环绕 + ENTER / LEN 64 横滚命中 / CLEAR 两段式 / FIT；真值 `SEQ DSTEP`）→ ③ COMPANION 鼓格（真值
# `FM1 DRUMSTEP` / `FM1 STEPDUMP` + `SYNC STEPS`，`SYNC STATS` 入队计数）→ ④ Store 草稿 / SEND / 对话框 → ⑤ 未映射命令
# 的拒绝 → ⑥ 截屏 → ⑦ 还原（FM-1 步级 + 本地鼓步 + Tab5 入口 LIVEHASH）。
# FM-1 **写前步级捕获**（fm1_capture(steps=True)：四轨 64 步 + micro/fill/锁 + 参数/电平/LIVE/选中轨）；发往 FM-1 的
# LIVE op 只有 1（PLAY / STOP / PLAYBUTTON，经执行端），不发 FM1 SET / SYNC ENQUE。
# ==================================================================================================
SEQ_TAB_Y = 72                                   # 页签条高度（页面区 → 屏幕坐标）
# page_seq.c 的布局宏（绘制 / 命中同一组算式；格宽 = Fit = 64）
SEQ_BAR_H, SEQ_HDR_H, SEQ_LANE_W, SEQ_CW = 108, 26, 64, 64   # 控制条两行（5D-1b：第二行 = 工具行占位）
SEQ_VIEW_H = 720 - SEQ_TAB_Y - SEQ_BAR_H                   # 540：网格视口高（page_seq.c SEQ_VIEW_H）
SEQ_ROW_H = (SEQ_VIEW_H - SEQ_HDR_H) // 16                 # 32：鼓轨行高（SEQ_ROW_H）
SEQ_BAR_Y = SEQ_TAB_Y + 18 + 16                  # 106：控制条按钮中心（y 18..50）
SEQ_STATUS_BOX = (900, SEQ_TAB_Y + 18, 1264, SEQ_TAB_Y + 50)   # 控制条右贴的状态行（SEQ_STATUS_X/SEQ_STATUS_W）
SEQ_BTN_X0, SEQ_BAR_GAP = 368, 8
SEQ_BTN_W = (88, 80, 96, 72, 64, 64)             # LIVE SEND CLEAR FIT -12 +12（k_btn_w）
SEQ_LIVE, SEQ_SEND, SEQ_CLEAR, SEQ_FIT = range(4)
SEQ_DLG_BTN_Y = SEQ_TAB_Y + SEQ_BAR_H + (SEQ_VIEW_H - 150) // 2 + 56 + 12 + 22   # 465：对话框按钮中心
SEQ_DLG_X0, SEQ_DLG_PITCH, SEQ_DLG_BTN_W = 380, 200, 184                 # 按钮左缘 / 间距 / 宽（页面区 x）
SEQ_DLG_SEND_ALL, SEQ_DLG_DISCARD, SEQ_DLG_CANCEL = range(3)
SEQ_LANES = ("KICK", "KICK2", "SNARE", "CLAP", "HAT", "OPEN", "PEDAL", "RIM",
             "SNR2", "TOM L", "TOM H", "CRASH", "RIDE", "SHAKE", "CONGA", "BELL")   # page_seq.c k_lane_name
SEQ_KICK, SEQ_SNARE, SEQ_HAT = 0, 2, 4
SEQ_KEY_ENTER = 0x3D                             # input_map.h K_ENTER（箭头键复用 SOUND_KEY_*）
KEY_SPACE = 0x4D                                 # input_map.h K_SPACE（物理 PLAY，两沿下发）
KEY_SYM = 0x30                                   # input_map.h K_SYM = APP_LAYER_FX；Sym+enter = 模式切换
SEQ_DRUM_TRACK = 3
SEQ_STATUS_TOKEN = ("idle", "ok", "not_found", "invalid", "full", "blocked", "frozen", "error")  # seq_status_token
KEY_REREAD_S = 0.5                               # KEY 回显读窗口截断的有界再读上限
SEQ_C_NORM = (184, 88, 24)                       # 鼓轨色（C_ORANGE）80% 压在 UI_BG 上的 rgb565 实测值（NORM 档）


def ui_scroll(s: Session, x: int, y: int, label: str = "") -> None:
    """`UI SCROLL x y`（5D-1b Task 4）：Sequencer 页滚动容器滚到内容坐标 (x, y)（LVGL 钳位）。回显只有参数，
    落点由调用方的 TAP 卷帘命中回显 / 截屏证明。"""
    s.cmd(f"UI SCROLL {x} {y}")
    s.expect(rf"UI SCROLL {x} {y} ok\b", label or f"UI SCROLL ({x},{y})")
    time.sleep(UI_TICK_S)


ROLL_RH = (8, 12, 16, 22, 32, 44)                 # page_seq.c k_roll_rh：卷帘行高档表
ROLL_BODY_H = SEQ_VIEW_H - SEQ_HDR_H              # 514
ROLL_TAB_Y = SEQ_TAB_Y + SEQ_BAR_H + SEQ_HDR_H    # 卷帘主体的屏幕 y（视口顶 + 表头）


def roll_fit(notes: list) -> tuple:
    """卷帘 FIT 的期望（page_seq.c roll_fit 的镜像）：notes = [(start, len, pitch)…] ⇒ (行高, scroll_x, scroll_y)。
    无音 36..60 / 单音 ±12 / 再各留 2 行 ⇒ 不超过 ROLL_BODY_H/span 的最大档；竖向居中（钳进内容）、横向到第一个音。"""
    lo, hi, first = 128, -1, 64
    if notes:
        lo, hi = min(p for _, _, p in notes), max(p for _, _, p in notes)
        first = min(st for st, _, _ in notes)
    if lo > hi:
        lo, hi = 36, 60
    elif lo == hi:
        lo, hi = lo - 12, hi + 12
    lo, hi = max(lo - 2, 0), min(hi + 2, 127)
    span = hi - lo + 1
    rh = ROLL_RH[0]   # 至少 8：跨度 > 64 行时 8×span 也放不下，固件同样回退到最小档
    rh = max([k for k in ROLL_RH if k * span <= ROLL_BODY_H] or [rh])
    content = SEQ_HDR_H + 128 * rh
    sy = (2 * 127 - hi - lo + 1) * rh // 2 - ROLL_BODY_H // 2
    sy = min(max(sy, 0), content - SEQ_VIEW_H)
    return rh, (first * SEQ_CW if notes else 0), sy


def roll_xy(step: int, pitch: int, rh: int, sx: int = 0, sy: int = 0, dx: int = 0, dy: int = 0) -> tuple:
    """卷帘格 (step, pitch) 的屏幕中心（内容坐标 = 页面区 (64 + step×cw, 表头下 + (127−pitch)×rh) − 滚量）。"""
    return (SEQ_LANE_W + step * SEQ_CW + SEQ_CW // 2 - sx + dx,
            ROLL_TAB_Y + (127 - pitch) * rh + rh // 2 - sy + dy)


# 控制条第二行工具条（page_seq_roll.c k_tool_w / SEQ_TOOL_*）：SEL 64 / DEL 64 / ♪ 72 / Q 64 / TIE 64 /
# R− 56 / R+ 56 / STEP n 96（x 512..608），5D-2 Task 5 起再接 pattern 工具 ROT 56 / x2 48 / /2 48 / UNDO 64 /
# REDO 64（x 616..928，右端 < 提示区 960）。x 从 16 起、间隔 8，按钮行 y 72..104（页面区）。
SEQ_BAR_ROW1_H = 68
SEQ_TOOL_W = (64, 64, 72, 64, 64, 56, 56, 96, 56, 48, 48, 64, 64)   # 第 8 个 = `STEP n`；后 5 个 = pattern 工具
(SEQ_SEL, SEQ_DEL, SEQ_LEN, SEQ_QUANT, SEQ_TIE, SEQ_RH_DOWN, SEQ_RH_UP, SEQ_STEP_BTN,
 SEQ_ROT, SEQ_LEN_X2, SEQ_LEN_D2, SEQ_UNDO, SEQ_REDO) = range(13)
SEQ_TOOL_X0 = 16
SEQ_HINT_X = 960
SEQ_HINT_BOX = (SEQ_HINT_X, SEQ_TAB_Y + SEQ_BAR_ROW1_H, 1264, SEQ_TAB_Y + SEQ_BAR_H)
SD_KEY_BASE = 48                                # 屏上钢琴 C3..B4（page_seq.c SEQ_SD_KEY_BASE）

# 步编辑对话框（5D-1b Task 8；page_seq.c SEQ_SD_* 的镜像）：卡片页面区 (26,138) 1228×480 ⇒ 屏幕左上 (26,210)。
# 下面的矩形都是**卡片内**坐标 (x, y, w, h)；绘制与命中共用同一组数。
SEQ_SD_X0, SEQ_SD_Y0 = 26, SEQ_TAB_Y + SEQ_BAR_H + (SEQ_VIEW_H - 480) // 2
SD_ROW_A, SD_ROW_B, SD_CHIP_H = 44, 84, 32      # LENGTH·REST·TIE·ACCENT·SLIDE 行 / NUDGE·FILL 行
SD_LEN_DN, SD_LEN_UP = (120, SD_ROW_A, 40, SD_CHIP_H), (224, SD_ROW_A, 40, SD_CHIP_H)
SD_REST, SD_TIE, SD_ACCENT, SD_SLIDE = ((290 + i * 96, SD_ROW_A, 88, SD_CHIP_H) for i in range(4))
SD_NUDGE_DN, SD_NUDGE_UP = (120, SD_ROW_B, 40, SD_CHIP_H), (240, SD_ROW_B, 40, SD_CHIP_H)
SD_FILL = ((330, SD_ROW_B, 110, SD_CHIP_H), (448, SD_ROW_B, 90, SD_CHIP_H), (546, SD_ROW_B, 130, SD_CHIP_H))
SD_PREV, SD_NEXT, SD_CLOSE = ((SEQ_SD_W0 := 1228) - 152, 4, 40, 32), (1228 - 104, 4, 40, 32), (1228 - 56, 4, 40, 32)
SD_LOCK_ADD = (1228 - 152, 236, 136, 24)        # LOCKS 标签行右侧的 `+ LOCK`
SD_LOCK_ROW_H = 24
SD_DRUM_ROW_H, SD_DRUM_ROW_HGT = 26, 24         # 鼓步对话框：16 行 lane（y = 40 + lane×26）
SD_PICK_X0, SD_PICK_Y0 = 140, 138 + 26          # 锁选择器卡片（页面区）⇒ 屏幕 (140, 236+72)
SD_PICK_ROWS, SD_PICK_COL_PITCH = 14, 328       # 3 列 × 14 行；条目 (16 + 列×328, 52 + 行×26, 316, 24)
KEY_LEFT, KEY_RIGHT = 0x4A, 0x4C                # input_map.h K_LEFT / K_RIGHT
KEY_OCT_UP, KEY_OCT_DOWN = 0x2D, 0x0D           # 八度键（DI-53；同下方 KEY_BSP / KEY_DEL）：backspace +1 / del −1
SD_NAME = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")


def sd_rect_xy(rect: tuple, dy: int = 0) -> tuple:
    """卡片内矩形 → 屏幕中心。"""
    x, y, w, h = rect
    return (SEQ_SD_X0 + x + w // 2, SEQ_SD_Y0 + y + h // 2 + dy)


def sd_key_xy(pitch: int) -> tuple:
    """屏上钢琴键（48..71）的中心：行 = 八度（C3..B3 在上）、列 = 半音。"""
    k = pitch - SD_KEY_BASE
    assert 0 <= k < 24
    return sd_rect_xy((16 + (k % 12) * 100, 126 + (k // 12) * 52, 96, 48))


def sd_lock_del_xy(row: int) -> tuple:
    return sd_rect_xy((1228 - 56, 268 + row * SD_LOCK_ROW_H, 40, 24))


def sd_drum_xy(what: str, lane: int, k: int = 0) -> tuple:
    """鼓步对话框一行：what = on / lvl / rat（lvl / rat 的 k = 第几个芯片）。"""
    y = 40 + lane * SD_DRUM_ROW_H
    return sd_rect_xy({"on": (180, y, 64, 24), "lvl": (312 + k * 96, y, 88, 24), "rat": (752 + k * 64, y, 56, 24)}[what])


def sd_pick_xy(i: int) -> tuple:
    """锁选择器第 i 条（列优先：每列 14 行）的中心。"""
    return (SD_PICK_X0 + 16 + (i // SD_PICK_ROWS) * SD_PICK_COL_PITCH + 158, SD_PICK_Y0 + SEQ_TAB_Y + 52 + (i % SD_PICK_ROWS) * 26 + 12)


def sd_tap(s: Session, xy: tuple, desc: str, label: str, hint: str = None, err: str = None) -> None:
    """步对话框里的 TAP：回显 `TAP x,y page=20 -> SEQ stepdlg <desc>`（desc = 正则片段）+ 可选 ` ERR <tok>` +
    ` hint="<字面量>"`（hint = 邮箱里的最后一条提示，与屏幕同源）。"""
    pat = rf"TAP {xy[0]},{xy[1]} page=20 -> SEQ stepdlg {desc}"
    if err:
        pat += rf" ERR {err}"
    if hint is not None:
        pat += rf' hint="{re.escape(hint)}"'
    seq_tap(s, xy, pat, label)


def ui_stepdlg(s: Session, kind: str, step: int, label: str) -> None:
    """`UI STEPDLG`（只读）== 期望的 kind / step（1 起）。"""
    s.cmd("UI STEPDLG")
    s.expect(rf"^UI STEPDLG {kind} step={step + 1}\r?$", label)


def sd_open(s: Session, step: int, kind: str, label: str) -> None:
    """`UI STEPDLG open <step>` ⇒ 回显与一拍后的状态都是 kind / step+1。"""
    s.cmd(f"UI STEPDLG open {step}")
    s.expect(rf"^UI STEPDLG {kind} step={step + 1}\r?$", f"{label}：UI STEPDLG open {step}")
    time.sleep(UI_TICK_S * 2)
    ui_stepdlg(s, kind, step, f"{label}：对话框保持打开")


def sync_extras_at(s: Session, idx: int, what: str) -> int:
    """`SYNC MICRO` / `SYNC FILL`（Tab5 步数据区 = 设备 extras 的副本）第 idx 步的值。"""
    s.cmd(f"SYNC {what.upper()}")
    m = re.search(rf"^SYNC {what.upper()} valid=1 current=1 track=\d+ sel=\d+ ((?:-?\d+,)*-?\d+)\r?$", s.last, re.M)
    if m is None:
        raise InjectError(f"SYNC {what.upper()} 回显异常：{s.last.strip()[-160:]!r}")
    return [int(v) for v in m.group(1).split(",")][idx]


def sync_lock_list(s: Session) -> list:
    """`SYNC LOCKS` → [(step, param, val)]（Tab5 步数据区的锁表 = 设备 LOCK_GET 的副本）。"""
    s.cmd("SYNC LOCKS")
    if not re.search(r"^SYNC LOCKS valid=1 current=1 ", s.last, re.M):
        raise InjectError(f"SYNC LOCKS 回显异常：{s.last.strip()[-160:]!r}")
    return [(int(a), int(b), int(c)) for a, b, c in
            re.findall(r"^SYNC LOCKS \d+ step=(\d+) param=(\d+) val=(-?\d+)\r?$", s.last, re.M)]


def last_note(s: Session) -> int:
    s.cmd("STATE SNAP")
    return s.snap_int(r"last_note=(\d+)")


def seq_tool_xy(tool: int) -> tuple:
    x = SEQ_TOOL_X0 + sum(w + SEQ_BAR_GAP for w in SEQ_TOOL_W[:tool])
    return (x + SEQ_TOOL_W[tool] // 2, SEQ_TAB_Y + SEQ_BAR_ROW1_H + 4 + 16)


def ui_roll(s: Session) -> dict:
    """`UI ROLL`（5D-1b Task 6a）→ dict(rh, sx, sy, sel_mode, sel, new_len, quant, tie, step, pitch)。行高与滚量
    不依赖 `SEQ NOTES`——R−/R+ 与 ↑/↓「滚进视口」的断言据此。"""
    s.cmd("UI ROLL")
    m = re.search(r"UI ROLL rh=(\d+) scroll=(-?\d+),(-?\d+) sel_mode=(\d) sel=(\d+) new_len=(\d+) quant=(\d+) "
                  r"tie=(\d) step=(\d+) pitch=(\d+) drag=(\d+)", s.last)
    if m is None:
        raise InjectError(f"UI ROLL 回显异常：{s.last.strip()[-160:]!r}")
    g = [int(v) for v in m.groups()]
    return {"rh": g[0], "sx": g[1], "sy": g[2], "sel_mode": g[3], "sel": g[4], "new_len": g[5], "quant": g[6],
            "tie": g[7], "step": g[8], "pitch": g[9], "drag": g[10]}


def roll_cell_xy(R: dict, step: int, pitch: int) -> tuple:
    """按 `UI ROLL` 读数的几何（行高 + 滚量）算卷帘格 (step, pitch) 的屏幕中心。"""
    return roll_xy(step, pitch, R["rh"], R["sx"], R["sy"])


# ---- 键盘八度移转（DI-53；ADR-006）：input_map.h K_DEL / K_BSP = ACT_OCT_DOWN / ACT_OCT_UP（基础层）----
KEY_DEL, KEY_BSP = 0x0D, 0x2D                 # 0x2D = 第 3 行第 14 列（row<<4|col，col 从 0 起）
OCT_KEY_Z, OCT_KEY_I = 0x42, 0x28                 # input_map.h K_Z / K_I：24 音矩阵的最低（偏移 0）/ 最高（偏移 24）键
OCT_BASE_NOTE, OCT_NOTE_SPAN = 48, 24            # input_map.h INPUT_BASE_NOTE / INPUT_NOTE_SPAN
# 键列音域括号的竖线在帧里的 x 带（page_seq_roll.h SEQ_ROLL_RANGE_GAP / _W：宽 3，右端离键列右边界 6）
SEQ_ROLL_RANGE_GAP = 6
OCT_RANGE_X = (SEQ_LANE_W - SEQ_ROLL_RANGE_GAP - 3, SEQ_LANE_W - SEQ_ROLL_RANGE_GAP)   # 55..57


def oct_edge(s: Session, code: int, down: bool, want: int, label: str) -> None:
    """八度键的一沿：断言 `KEY` 回显行尾的 `oct=<n>`（console 的 KEY 回显带当前八度，不发声即可读）。"""
    ev = "down" if down else "up"
    s.cmd(f"KEY 0x{code:02X} {ev}")
    s.expect(rf"^KEY 0x{code:02X} {ev} \S+ elapsed_us=\d+( seq=\"[^\"]*\")? oct={want}\r?$", label)


def oct_tap(s: Session, code: int, want: int, label: str) -> None:
    """八度键点按：按下 ⇒ oct=want，松开不改。"""
    oct_edge(s, code, True, want, f"{label} ⇒ oct={want}")
    oct_edge(s, code, False, want, f"{label}：松开不改八度")


def oct_note(s: Session, code: int, want_note: int, label: str, sound: bool = True) -> None:
    """按住一个演奏键：音高 = `STATE SNAP last_note`（note-on 下发的值；`ENG SNAP` 没有音高字段）。sound 时
    另断言 `ENG SNAP voices≥1`（确实在发声），松开后 voices 回 0。"""
    synth_key(s, code, True)
    s.cmd("STATE SNAP")
    s.expect_int(r"last_note=(\d+)", want_note, label)
    if sound:
        vmax = eng_voices_max(s, 0, 0.4)
        (s.ok if vmax >= 1 else s.fail)(f"{label}：按住时轨 0 voices 峰值 {vmax}（≥1 = 在发声）")
    synth_key(s, code, False)
    if sound:
        (s.ok if eng_voices_poll(s, 0, 0, 1.0) == 0 else s.fail)(f"{label}：松开后 voices 回 0")


def oct_range_band(img):
    """键列音域括号在帧里的行范围：x ∈ OCT_RANGE_X 内与 UI_ACCENT 同色的像素 ⇒ (y_min, y_max)；没有 ⇒ None。"""
    x0, x1 = OCT_RANGE_X
    ys = [y for y in range(ROLL_TAB_Y, 720)
          if any(max(abs(p[0] - C_YELLOW[0]), abs(p[1] - C_YELLOW[1]), abs(p[2] - C_YELLOW[2])) <= 16
                 for p in (img.getpixel((x, y)) for x in range(x0, x1)))]
    return (ys[0], ys[-1]) if ys else None


def oct_range_expect(sy: int, rh: int, oct: int) -> tuple:
    """滚量 sy 下八度 oct 的括号应占的屏幕 y 范围（闭区间）：音高 48+oct×12 … 72+oct×12 共 25 行，裁到卷帘主体。"""
    r_hi = 127 - (OCT_BASE_NOTE + OCT_NOTE_SPAN + oct * 12)
    y_top = ROLL_TAB_Y + r_hi * rh - sy
    y_bot = ROLL_TAB_Y + (r_hi + OCT_NOTE_SPAN + 1) * rh - sy - 1
    return (max(y_top, ROLL_TAB_Y), min(y_bot, ROLL_TAB_Y + ROLL_BODY_H - 1))


def oct_status_left(img) -> int:
    """控制条状态行（右贴、UI_TEXT_DIM）最左的墨迹 x（SEQ_STATUS_BOX 内没有字 ⇒ 盒子右缘）。"""
    x0, y0, x1, y1 = SEQ_STATUS_BOX
    for x in range(x0, x1):
        for y in range(y0, y1):
            p = img.getpixel((x, y))
            if max(abs(p[0] - C_TEXT_DIM[0]), abs(p[1] - C_TEXT_DIM[1]), abs(p[2] - C_TEXT_DIM[2])) <= 16:
                return x
    return x1


def darker(p: tuple, q: tuple, margin: int = 60) -> bool:
    return sum(p) < sum(q) - margin


def seq_cell_xy(step: int, lane: int, dy: int = 0) -> tuple:
    return (SEQ_LANE_W + SEQ_CW * step + SEQ_CW // 2,
            SEQ_TAB_Y + SEQ_BAR_H + SEQ_HDR_H + SEQ_ROW_H // 2 + SEQ_ROW_H * lane + dy)


def seq_hdr_xy(step: int) -> tuple:
    return (SEQ_LANE_W + SEQ_CW * step + SEQ_CW // 2, SEQ_TAB_Y + SEQ_BAR_H + SEQ_HDR_H // 2)


def seq_lane_xy(lane: int) -> tuple:
    return (SEQ_LANE_W // 2, SEQ_TAB_Y + SEQ_BAR_H + SEQ_HDR_H + SEQ_ROW_H // 2 + SEQ_ROW_H * lane)


def seq_bar_xy(late: bool, btn: int) -> tuple:
    """控制条按钮中心：SEND 只在 Store（late）下占位，其后的按钮跟着右移一格。"""
    x = SEQ_BTN_X0
    for i in range(btn):
        if i == SEQ_SEND and not late:
            continue
        x += SEQ_BTN_W[i] + SEQ_BAR_GAP
    assert btn != SEQ_SEND or late
    return (x + SEQ_BTN_W[btn] // 2, SEQ_BAR_Y)


def seq_dlg_xy(choice: int) -> tuple:
    return (SEQ_DLG_X0 + SEQ_DLG_PITCH * choice + SEQ_DLG_BTN_W // 2, SEQ_DLG_BTN_Y)


def key(s: Session, code: int, ev: str, seq: str = None, label: str = "") -> None:
    """KEY 注入并断言回显（`KEY 0x<code> <ev> <键名> elapsed_us=<n>[ seq="<提示>"] oct=<八度>`）。seq = 期望的提示文本
    （字面量，自动转义；与屏幕状态行同源）；按下沿产生新提示、松开沿不产生——松开沿不给 seq（行尾锚定：
    松开沿多出一段 seq= 也算 FAIL）。行尾 `oct=`（DI-53）是当前键盘八度，这里不断言其值。
    读窗口截断（5D-1a Task 4 实测偶发）：`read_response` 以提示符为界，行尾偶尔落在下一个读窗口 ⇒ `s.last`
    里还没有期望文本；这里有界再读 ≤KEY_REREAD_S（追加进 `s.last`，transcript 仍是逐字节原始回显），仍未匹配
    才 FAIL，并把 `s.last` 尾部带进 FAIL 行。"""
    s.cmd(f"KEY 0x{code:02X} {ev}")
    tail = (rf"KEY 0x{code:02X} {ev} \S+ elapsed_us=\d+" + (f' seq="{re.escape(seq)}"' if seq else "")
            + r" oct=-?\d+\r?$")
    name = label or f"KEY 0x{code:02X} {ev}" + (f' seq="{seq}"' if seq else "")
    if not re.search(tail, s.last, re.M):
        deadline = time.monotonic() + KEY_REREAD_S
        while time.monotonic() < deadline:
            chunk = s.ser.read(max(1, s.ser.in_waiting))
            if chunk:
                s.last += chunk.decode(errors="replace")
                if re.search(tail, s.last, re.M):
                    break
    if not re.search(tail, s.last, re.M):
        name += f" | last={s.last[-160:]!r}"
    s.expect(tail, name)


def seq_tap(s: Session, xy: tuple, pattern: str, label: str) -> None:
    s.cmd(f"TAP {xy[0]} {xy[1]}")
    s.expect(pattern, label)


def seq_apply(s: Session, line: str, label: str, applied: int = 1) -> None:
    """`SEQ APPLY …`（经 state_apply 的音序编辑入口）；applied=0 = 被执行端拒绝。"""
    s.cmd(f"SEQ APPLY {line}")
    s.expect(rf"^SEQ APPLY \S+ applied={applied} ", label)


def seq_stats(s: Session) -> dict:
    """队列排空后的 `SYNC STATS` + 回执计数（`results_ok` / `results_fail`，5D-0 起随行）。"""
    st = sync_wait_queue(s, timeout=30.0)
    s.cmd("SYNC STATS")
    m = re.search(r"results_ok=(\d+) results_fail=(\d+)", s.last)
    if m is None:
        raise InjectError(f"SYNC STATS 缺少 results_ok/results_fail：{s.last.strip()[-160:]!r}")
    st["ok"], st["fail"] = int(m.group(1)), int(m.group(2))
    return st


def seq_model(dump: dict) -> dict:
    """深拷贝：步的 lvl / rat 列表也各拷一份（模型就地推进，不得改动被拷的读数）。"""
    return {"track": dump["track"], "drum": dump["drum"],
            "steps": [dict(x, lvl=list(x["lvl"]), rat=list(x["rat"])) for x in dump["steps"]],
            "micro": list(dump["micro"]), "fill": list(dump["fill"]), "locks": list(dump["locks"])}


def seq_toggle(model: dict, step: int, lane: int) -> None:
    """点格 / ENTER 的期望：开 ⇒ 该 lane lvl=NORM、rat=x1；关 ⇒ 只清 on 位（Sloop Go toggleDrum）。"""
    st = model["steps"][step]
    if (st["on"] >> lane) & 1:
        st["on"] &= ~(1 << lane)
    else:
        st["on"] |= 1 << lane
        st["lvl"][lane] = 0
        st["rat"][lane] = 0


def seq_empty_cell(model: dict, lo: int, hi: int, what: str) -> tuple:
    """步 lo..hi−1 内任意 lane 的第一个空格（步号 0 起）：本机图案哪条 lane 有空格不预设。"""
    for lane in range(16):
        for c in range(lo, hi):
            if not (model["steps"][c]["on"] >> lane) & 1:
                return (c, lane)
    raise InjectError(f"{what}：16 条 lane 在步 {lo + 1}..{hi} 内都没有空格")


def seq_paint_run(model: dict, lo: int, hi: int, what: str) -> tuple:
    """拖画起手：某 lane 上连续三格都空（起手格必须空——长按亮格起手是力度拖动）。"""
    for lane in range(16):
        for a in range(lo, hi - 2):
            if all(not (model["steps"][i]["on"] >> lane) & 1 for i in range(a, a + 3)):
                return (lane, a)
    raise InjectError(f"{what}：16 条 lane 在步 {lo + 1}..{hi} 内都没有连续三个空格")


def seq_two_empty_cells(model: dict, lo: int, hi: int, what: str) -> list:
    """两个不同 lane 上的空格（不够时同一 lane 的两格）。"""
    out = []
    for lane in range(16):
        for c in range(lo, hi):
            if not (model["steps"][c]["on"] >> lane) & 1:
                out.append((c, lane))
                break
    if len(out) >= 2:
        return out[:2]
    for lane in range(16):
        for c in range(lo, hi):
            if not (model["steps"][c]["on"] >> lane) & 1 and (c, lane) not in out:
                out.append((c, lane))
    if len(out) < 2:
        raise InjectError(f"{what}：凑不出两个空格（{out}）")
    return out[:2]


def seq_draft_step(s: Session, idx: int) -> dict:
    """`SYNC DRAFT 3 <idx>` 的草稿步（`SYNC DRAFT idx=… on=… lvl=… rat=… micro=… fill=…`）。"""
    s.cmd(f"SYNC DRAFT {SEQ_DRUM_TRACK} {idx}")
    d = _fm1_dump_steps(_sync_step_line(s.last, "SYNC DRAFT "))
    if len(d) != 1:
        raise InjectError(f"SYNC DRAFT {SEQ_DRUM_TRACK} {idx} 回显异常：{s.last.strip()[-160:]!r}")
    return d[0]


def seq_extras_row(s: Session, name: str) -> list:
    """`SYNC MICRO` / `SYNC FILL` 的 64 个值：与头字段同行（`SYNC <name> valid=… sel=3 v,v,…`）。"""
    s.cmd(f"SYNC {name}")
    m = re.search(rf"^SYNC {name} .*? sel=\d+ ((?:-?\d+,)*-?\d+)\r?$", s.last, re.M)
    if m is None:
        raise InjectError(f"SYNC {name} 回显异常：{s.last.strip()[-160:]!r}")
    return [int(v) for v in m.group(1).split(",")]


def seq_same(s: Session, label: str, want: dict, got: dict) -> None:
    bad = fm1_stepdump_diff(want, got)
    (s.ok if not bad else s.fail)(f"{label}（64 步 × on/lvl/rat + micro 64 + fill 64 + 锁表）"
                                  + ("" if not bad else f" 不符 {bad[:5]}"))


def seq_step_same(s: Session, label: str, want: dict, got: dict) -> None:
    bad = [f for f in ("on", "lvl", "rat") if want[f] != got[f]]
    (s.ok if not bad else s.fail)(f"{label}：on=0x{got['on']:04X} lvl={got['lvl'][:5]} rat={got['rat'][:5]}"
                                  + ("" if not bad else f" 不符 {bad} 期望 on=0x{want['on']:04X} lvl={want['lvl'][:5]} rat={want['rat'][:5]}"))


def seq_wait_steps(s: Session, track: int, label: str) -> None:
    """等 Tab5 步数据区装载成轨 track 的有效数据（选轨后 ≈80–240ms 内读口回 false）。"""
    def head() -> str:
        s.cmd("SYNC STEPS")
        return s.last
    got = sync_wait(head, lambda t: re.search(rf"^SYNC STEPS valid=1 current=1 track={track} ", t, re.M) is not None,
                    SYNC_RELOAD_S)
    (s.ok if re.search(rf"^SYNC STEPS valid=1 current=1 track={track} ", got, re.M) else s.fail)(
        f"{label}：步数据区 = 轨 {track} 的有效数据")


def local_drum_steps(s: Session) -> list:
    """`SEQ DSTEP`（无参 = 64 步）→ 与 fm1_stepdump 鼓轨同形的 64 步 `[{idx, on, lvl[16], rat[16]}]`（LOCAL 真值）。"""
    s.cmd("SEQ DSTEP")
    out = {}
    pat = (r"SEQ DSTEP step=(\d+) on=([0-9A-F]{2}),([0-9A-F]{2}) lvl=([0-9A-F]{2}),([0-9A-F]{2}),([0-9A-F]{2}),"
           r"([0-9A-F]{2}) rat=([0-9A-F]{2}),([0-9A-F]{2}),([0-9A-F]{2}),([0-9A-F]{2})")
    for m in re.finditer(pat, s.last):
        g = [int(x, 16) for x in m.groups()[1:]]
        out[int(m.group(1))] = {"on": g[1] << 8 | g[0],
                                "lvl": [(g[2 + l // 4] >> (2 * (l % 4))) & 3 for l in range(16)],
                                "rat": [(g[6 + l // 4] >> (2 * (l % 4))) & 3 for l in range(16)]}
    if len(out) != 64:
        raise InjectError(f"SEQ DSTEP 只解析到 {len(out)}/64 步：{s.last.strip()[-160:]!r}")
    return [dict(idx=i, **out[i]) for i in range(64)]


def local_len(s: Session, k: int) -> int:
    s.cmd("ENG SNAP")
    m = re.search(rf"ENG SNAP trk k={k} .*?\blen=(\d+)", s.last)
    if m is None:
        raise InjectError(f"ENG SNAP 缺少轨 {k} 的 len：{s.last.strip()[-160:]!r}")
    return int(m.group(1))


def seq_grid_edits(s: Session, model: dict, hi: int, tag: str, read, enq, companion: bool) -> tuple:
    """鼓格手势段——两模式同一套动作与期望（② LOCAL / ③ COMPANION 各调一次）。model = 期望模型（就地推进）；
    read(idx) → 该步 `{on, lvl[16], rat[16]}` 的真值；enq() → 当前入队计数（LOCAL 传 None：不下发、不计数）。
    点格开 / 关 → 长按拖画三格 → 键盘 ENTER 关 / 开 → 长按亮格力度四档（含钳位，终态 HARD）。返回 (步, lane)：
    收尾时的光标格（= 力度拖动的格）。"""
    sa, la = seq_empty_cell(model, 0, hi, f"{tag} 点格")
    x, y = seq_cell_xy(sa, la)
    e0 = enq()
    seq_toggle(model, sa, la)
    seq_tap(s, (x, y), rf"TAP {x},{y} page=20 -> SEQ drum step={sa + 1} lane={la + 1} bit=1 CMD_DRUM_STEP_WRITE "
                         rf'mask=0x{model["steps"][sa]["on"]:04X} hint="STEP {sa + 1} {re.escape(SEQ_LANES[la])} ON"',
            f"{tag} TAP 空格 ⇒ 开")
    if companion:
        (s.ok if enq() - e0 == 1 else s.fail)(f"{tag} 一条 DRUM_STEP 入队：enqueued +{enq() - e0}（期望 1）")
    seq_step_same(s, f"{tag} 写后真值 == 模型（步 {sa + 1}）", model["steps"][sa], read(sa))
    seq_toggle(model, sa, la)
    seq_tap(s, (x, y), rf"-> SEQ drum step={sa + 1} lane={la + 1} bit=0 CMD_DRUM_STEP_WRITE "
                         rf'mask=0x{model["steps"][sa]["on"]:04X} hint="STEP {sa + 1} {re.escape(SEQ_LANES[la])} OFF"',
            f"{tag} 再点 ⇒ 关")
    if companion:
        (s.ok if enq() - e0 == 2 else s.fail)(f"{tag} 两条 DRUM_STEP 入队：enqueued +{enq() - e0}（期望 2）")
    seq_step_same(s, f"{tag} 关后真值 == 模型（步 {sa + 1}）", model["steps"][sa], read(sa))
    # 拖画：长按空格起手，横向拖过三格 ⇒ 三格都开（NORM）；光标落在起手格
    plane, pa = seq_paint_run(model, 0, hi, f"{tag} 拖画")
    for i in range(pa, pa + 3):
        seq_toggle(model, i, plane)
    e1 = enq()
    ui_drag(s, *seq_cell_xy(pa, plane), *seq_cell_xy(pa + 2, plane), 6, hold=UI_DRAG_HOLD_MS,
                   label=f"{tag} 长按拖画 lane {SEQ_LANES[plane]}：(S{pa + 1})→(S{pa + 3})")
    st = enq()
    if companion:
        (s.ok if st - e1 == 3 else s.fail)(f"{tag} 拖画 3 格 ⇒ 3 条 DRUM_STEP（保序不合并）：enqueued +{st - e1}")
    for i in range(pa, pa + 3):
        seq_step_same(s, f"{tag} 拖画后真值 == 模型（步 {i + 1} lane {SEQ_LANES[plane]}）", model["steps"][i], read(i))
    # 键盘 ENTER：光标在起手格 (S{pa}, lane)，切两次
    la = pa
    e = enq()
    seq_toggle(model, la, plane)
    key(s, SEQ_KEY_ENTER, "down", f"STEP {la + 1} {SEQ_LANES[plane]} OFF", f"{tag} ENTER ⇒ 光标格关")
    key(s, SEQ_KEY_ENTER, "up")
    seq_toggle(model, la, plane)
    key(s, SEQ_KEY_ENTER, "down", f"STEP {la + 1} {SEQ_LANES[plane]} ON", f"{tag} ENTER ⇒ 再开（NORM）")
    key(s, SEQ_KEY_ENTER, "up")
    if companion:
        (s.ok if enq() - e == 2 else s.fail)(f"{tag} 两次 ENTER ⇒ 两条 DRUM_STEP（enqueued +{enq() - e}）")
    seq_step_same(s, f"{tag} ENTER 后真值 == 模型（步 {la + 1}）", model["steps"][la], read(la))
    # 力度：长按亮格（NORM）上下拖，每档 30px；档序 GHOST(1) SOFT(2) NORM(0) HARD(3)，换档才写
    for name, dy, steps, want, n in (("上拖 30px", -30, 3, 3, 1), ("下拖 60px", 60, 2, 2, 2),
                                     ("下拖 30px", 30, 3, 1, 1), ("下拖 30px（已在最低档：钳位）", 30, 3, 1, 0),
                                     ("上拖 90px", -90, 3, 3, 3)):
        e = enq()
        x, y = seq_cell_xy(la, plane)
        ui_drag(s, x, y, x, y + dy, steps, hold=UI_DRAG_HOLD_MS,
                       label=f"{tag} 长按亮格 (S{la + 1}, {SEQ_LANES[plane]}) {name}")
        model["steps"][la]["lvl"][plane] = want
        got = read(la)
        (s.ok if got["lvl"][plane] == want and (got["on"] >> plane) & 1 else s.fail)(
            f"{tag} 力度 {name} ⇒ {SEQ_LVL_NAME[want]}（真值 lvl={got['lvl'][plane]} on=0x{got['on']:04X}）")
        if companion:
            (s.ok if enq() - e == n else s.fail)(f"{tag} 力度 {name} ⇒ {n} 条 DRUM_STEP（enqueued +{enq() - e}）")
    seq_step_same(s, f"{tag} 力度拖动后真值 == 模型（步 {la + 1}）", model["steps"][la], read(la))
    return (la, plane)


SEQ_LVL_NAME = ("NORM", "GHOST", "SOFT", "HARD")


# ---- 卷帘 / 步数据断言的共用件（run_seq 与 run_step_edit 共用；几何与回显口径同 run_seq 段的宏）------------------
NOTE_NAME = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")


def note_name(pitch: int) -> str:
    return f"{NOTE_NAME[pitch % 12]}{pitch // 12 - 1}"


def roll_tap_echo(s: Session, xy: tuple, step: int, note: int, op: str, sel: int, edge: int, label: str,
                  hint: str = None, err: str = None) -> None:
    """卷帘点按的 TAP 回显（`-> SEQ roll step=<1 起> note=<p> op=… sel=<n> edge=<e>`）：step / note = 期望的命中（音符 = 起点步）；
    hint = 这一下应当产生的提示（字面量；None = 不比对、但允许回显带一条）；err = `ERR <tok>`。"""
    pat = rf"TAP {xy[0]},{xy[1]} page=20 -> SEQ roll step={step} note={note} op={op} sel={sel} edge={edge}"
    if err:
        pat += rf" ERR {err}"
    pat += rf' hint="{re.escape(hint)}"' if hint is not None else r'( hint="[^"]*")?'
    seq_tap(s, xy, pat + r"\r?$", label)


def seq_tool_tap(s: Session, tool: int, echo: str, hint: str, label: str) -> None:
    """控制条第二行工具按钮的 TAP：回显 `-> <echo> hint="<字面量>"`（提示与屏幕状态行同源）。"""
    xy = seq_tool_xy(tool)
    seq_tap(s, xy, rf'TAP {xy[0]},{xy[1]} page=20 -> {echo} hint="{re.escape(hint)}"\r?$', label)


def roll_rh_to(s: Session, want: int, label: str) -> None:
    """卷帘行高归一到表内指定档；只走 R−/R+ 的真实按钮路径。"""
    for _ in range(len(ROLL_RH)):
        cur = ui_roll(s)["rh"]
        if cur == want:
            return
        nxt = ROLL_RH[ROLL_RH.index(cur) + (1 if cur < want else -1)]
        seq_tool_tap(s, SEQ_RH_UP if cur < want else SEQ_RH_DOWN,
                     f"SEQ tool rh {nxt}", f"ROW HEIGHT {nxt}", f"{label}：{cur} → {nxt}")
    raise InjectError(f"{label}：行高循环一周没到 {want}")


def roll_cycle_tool(s: Session, tool: int, key: str, table: tuple, fmt, label: str) -> str:
    """把工具态 key（`UI ROLL` 的 new_len / quant / …）循环回 table[0]：每一跳到下一个更大的档（到顶回 table[0]）。
    fmt(nxt) → 按钮回显片段 / 提示文本（同一个值：♪ = `NEW NOTE LEN n`；Q 换非 0 档 = `QUANT n: TAP AGAIN TO APPLY`，
    只换标签、不施加）。返回最后一下的提示（没点 = None）。"""
    last = None
    for _ in range(len(table)):
        cur = ui_roll(s)[key]
        if cur == table[0]:
            return last
        nxt = next((v for v in table if v > cur), table[0])
        hint = {"new_len": f"NEW NOTE LEN {nxt}",
                "quant": "QUANT OFF" if nxt == 0 else f"QUANT {nxt}: TAP AGAIN TO APPLY"}[key]
        seq_tool_tap(s, tool, fmt(nxt), hint, f"{label}：{cur} → {nxt}")
        if key == "quant" and nxt != 0:
            # 调用方须在空轨归一：同档第二下只是 0 MOVED 的确认，第三下才继续循环
            seq_tool_tap(s, tool, fmt(nxt), f"QUANT {nxt}", f"{label}：Q {nxt} 空轨确认（不挪音）")
        last = hint
    raise InjectError(f"{label}：循环一周没回到 {table[0]}")


def roll_expect_step(s: Session, track: int, idx: int, n: int, note0: int, time: int, label: str) -> None:
    """`ENG STEP track idx` 的 n / note0 / time == 期望（空步 = 休止：n=0 time=2；TIE = n=0 time=1）。"""
    e = eng_step(s, track, idx)
    (s.ok if e["n"] == n and e["time"] == time and e["note0"] == note0 else s.fail)(
        f"{label}：ENG STEP {track} {idx} n={e['n']} note0={e['note0']} time={e['time']}（期望 n={n} note0={note0} time={time}）")


def roll_expect_len(s: Session, track: int, start: int, ln: int, pitch: int, label: str) -> None:
    """长音 start..start+ln−1 = NOTE + (ln−1)×TIE，其后一步无发声音（休止）。"""
    for k in range(ln):
        roll_expect_step(s, track, start + k, 1 if k == 0 else 0, pitch if k == 0 else 0, 0 if k == 0 else 1,
                         f"{label}（步 {start + k + 1}）")
    e = eng_step(s, track, start + ln)
    (s.ok if e["n"] == 0 else s.fail)(f"{label}：音后一步（{start + ln + 1}）无发声音（n={e['n']}）")


def seq_notes_is(s: Session, text: str, label: str) -> None:
    """`SEQ NOTES` 的整行 == text（提示符不参与比较）。"""
    s.cmd("SEQ NOTES")
    line = next((l for l in s.last.splitlines() if l.startswith("SEQ NOTES n=")), "").strip()
    (s.ok if line == text else s.fail)(f"{label}：{line}（期望 {text}）")


def seq_notes_list(s: Session) -> list:
    """`SEQ NOTES` → [(start, len, pitch), …]（n= 与条目数必须一致；不一致抛 InjectError）。"""
    s.cmd("SEQ NOTES")
    line = next((l for l in s.last.splitlines() if l.startswith("SEQ NOTES n=")), "").strip()
    m = re.match(r"SEQ NOTES n=(\d+)\b", line)
    notes = [(int(a), int(b), int(c)) for a, b, c in re.findall(r"\((\d+),(\d+),(\d+)\)", line)]
    if m is None or int(m.group(1)) != len(notes):
        raise InjectError(f"SEQ NOTES 回显异常：{line[-160:]!r}")
    return notes


def roll_playhead_round(s: Session, tag: str, y_free: int) -> None:
    """PLAY → `roll-play` 截屏 → 表头播放头列 = UI_ACCENT 且该列着色比邻列更接近强调色 → STOP。前提：滚量 sx = 0（列 c 的
    表头格在 x = SEQ_LANE_W + c×SEQ_CW）、LEN ≥ 16；y_free = 一个无音符的白键行的屏幕 y（列着色的取色行）。"""
    seq_apply(s, "PLAY", f"{tag} PLAY（卷帘播放头）")
    (s.ok if seq_wait_playing(s, 1) else s.fail)(f"{tag} 走带中")
    img = s.capture("roll-play")
    ph = seq_playhead_column(img)
    (s.ok if ph is not None and ph < 15 else s.fail)(f"{tag} 播放头列表头 = UI_ACCENT：col={ph}")
    if ph is not None and ph < 15:
        def tint(p): return sum((a - b) ** 2 for a, b in zip(p, C_YELLOW))
        p_on = img.getpixel((SEQ_LANE_W + ph * SEQ_CW + 32, y_free))
        p_off = img.getpixel((SEQ_LANE_W + (ph + 1) * SEQ_CW + 32, y_free))
        (s.ok if tint(p_on) + 144 < tint(p_off) else s.fail)(
            f"{tag} 播放头列着色：列 {ph + 1} 实测 {p_on} 比邻列 {p_off} 更接近强调色")
    seq_apply(s, "STOP", f"{tag} STOP")
    (s.ok if seq_wait_playing(s, 0) else s.fail)(f"{tag} 已停走带")


def roll_bar_run(img, x: int, y: int, rgb: tuple, x_min: int, x_max: int, tol: int = 16) -> tuple:
    """帧里从 (x, y) 起沿行 y 向两侧延伸的同色（rgb±tol）连续段的 (x0, x1)（闭区间；起点不同色 ⇒ None）。搜索夹在
    [x_min, x_max]。音符条的像素宽度 = x1 − x0 + 1。"""
    def same(px) -> bool:
        return max(abs(px[0] - rgb[0]), abs(px[1] - rgb[1]), abs(px[2] - rgb[2])) <= tol
    if not same(img.getpixel((x, y))):
        return None
    x0 = x
    while x0 - 1 >= x_min and same(img.getpixel((x0 - 1, y))):
        x0 -= 1
    x1 = x
    while x1 + 1 <= x_max and same(img.getpixel((x1 + 1, y))):
        x1 += 1
    return (x0, x1)


def pixel_is(img, xy: tuple, rgb: tuple, tol: int = 16) -> bool:
    p = img.getpixel(xy)
    return max(abs(p[0] - rgb[0]), abs(p[1] - rgb[1]), abs(p[2] - rgb[2])) <= tol


def fm1_dump_extras(dump: dict) -> tuple:
    """合成轨一份 fm1_stepdump 读数里 STEPWRITE 写不回的 extras：micro 非零的步、fill 非零的步、锁条数。"""
    return ([i + 1 for i, v in enumerate(dump["micro"]) if v], [i + 1 for i, v in enumerate(dump["fill"]) if v],
            len(dump["locks"]))


def fm1_dump_locked(dump: dict) -> bool:
    """fail-closed：这条 FM-1 合成轨的捕获能不能经执行端逐字写回（fm1_restore_synth 只还原步的 NOTE / TIE / accent /
    slide 之外的标志写不回；micro / fill / 锁由 fm1_restore_extras 另行还原，但入口的 PATTERN CLEAR 可能连带清掉它们）⇒
    带 STEPWRITE 写不回的标志、或带 micro / fill / 锁的轨不清、不做 COMPANION 步写。"""
    ex = fm1_dump_extras(dump)
    return bool([x for x in dump["steps"] if x["flags"] & ~3]) or bool(ex[0]) or bool(ex[1]) or ex[2] != 0


def sync_pattern_capture_restorable(cap: dict, track: int = None) -> bool:
    """sync ⑩ 的 pattern 对能否无人值守执行：步级四轨捕获必须齐全；还原会触碰的合成轨不得带 STEPWRITE 写不回的 flags。
    undo / redo 不是轨级动作 ⇒ track=None 检查三条合成轨；TRANSPOSE 只传它实际改的轨。"""
    if not cap or not isinstance(cap.get("dump"), dict) or any(k not in cap["dump"] for k in range(4)):
        return False
    tracks = range(3) if track is None else (track,)
    return all(not any(st["flags"] & ~3 for st in cap["dump"][k]["steps"]) for k in tracks)


def fm1_restore_all_tracks(s: Session, cap: dict, tag: str) -> None:
    """FM-1 四轨步数据按写前捕获还原并逐项核对（合成轨 0..2：fm1_restore_synth + fm1_restore_extras；鼓轨：fm1_restore_steps）。
    须已在 COMPANION、Now。"""
    for k in range(3):
        bad = fm1_restore_synth(s, k, cap["dump"][k], tag)
        (s.ok if not bad else s.fail)(f"{tag}：FM-1 T{k} 步已按捕获还原" + ("" if not bad else f" 不符 {bad[:6]}"))
        bad = fm1_restore_extras(s, k, cap["dump"][k], tag)
        (s.ok if not bad else s.fail)(f"{tag}：FM-1 T{k} micro / fill / 锁已按捕获还原" + ("" if not bad else f" 不符 {bad[:6]}"))
    bad = fm1_restore_steps(s, cap["dump"][SEQ_DRUM_TRACK], tag)
    (s.ok if not bad else s.fail)(f"{tag}：FM-1 鼓轨步 + micro / fill / 锁已按捕获还原" + ("" if not bad else f" 不符 {bad[:6]}"))


def run_seq(s: Session) -> None:
    """seq 场景（5D-1a Task 5）：Sequencer 页的页结构与池 → LOCAL 鼓格手势 / 键盘 / 横滚 / CLEAR / FIT（真值
    `SEQ DSTEP`）→ COMPANION 鼓格（真值 `FM1 DRUMSTEP` / `FM1 STEPDUMP` + `SYNC STEPS`，`SYNC STATS` 入队计数）→
    Store 草稿 / SEND / 对话框 → 未映射命令的拒绝 → 截屏 → 还原。

    ⓪ 前提：FM-1 已接（link=ready proto=12）；入口模式归一 LOCAL、停走带；Tab5 入口快照（页 / 选中轨 / autosave /
       `LIVEHASH`）；**写前捕获** `fm1-orig-<时间戳>.txt`（fm1_capture(steps=True)：FM1 STEPDUMP 0..3 四轨 64 步 +
       micro / fill / 锁 + TRACKDUMP·TRACKMIX ×4 + GET scope1×50 · scope0×71 + SYNC LIVE / STEPS / MICRO / FILL /
       LOCKS / DRAFT）——第一条写之前落盘；`STORE AUTO OFF`；场景级队列计数基线（timed_out / dropped，⑦ 收口核）；本地选中轨归 0 后**重拍基线**（选中轨在 LIVEHASH 里）。
    ① 页结构：`UI MEM page id=20 title=SEQ est=1536`、delta ≤ est、build_ms ≤100；有序对 SYNTH（三页全建）→ SEQ 与
       SEQ（两页全建）→ FILE（PRESETS，最紧的一对）的构建日志 `池剩余 ≥ 4,096`；热身后 SEQ↔PRESETS 10 次往返
       pool_free 首末差 ≤128B 且单次最大下降 ≤128B。
    ⓪b 卷帘渲染（5D-1b Task 4；合成轨 0，LOCAL，工作工程快照从本段开括号）：清轨 0 + LEN 32 + `SEQ APPLY STEPWRITE` 种子
       （重音长音 / 和弦 / 单音）⇒ `SEQ NOTES` 逐条 ⇒ TAP FIT ⇒ 行高 / 滚量与 `roll_fit` 镜像一致 ⇒ **选择态**下点音符（音身 /
       左右把手区 / 单步音；6a 起点按会写步，选择态只切选择位、点空格清选择）、键列、粘性表头的回显 ⇒ 追加一音（脏检查）⇒ `roll` 截屏 + 像素探针（音符条轨色 / 重音亮条 / 把手 / C 行粗线
       与音名 / 黑白键行底 / 4 步粗线）⇒ 走带中 `roll-play` 截屏的播放头列着色 ⇒ `UI SCROLL` 往返 ⇒ 回 FIT。
    ⑧ LOCAL 卷帘点按 / 工具条 / 键盘（5D-1b Task 6a；合成轨 0；真值 `ENG STEP` NOTE+TIE 与 `SEQ NOTES`，页内态读 `UI ROLL`）：
       FIT ⇒ `UI ROLL` == `roll_fit` 镜像、工具态初值 ⇒ ♪ / Q / TIE 循环 ⇒ 点空格加 4 步音（`roll-tap` 截屏：音符条 / TIE 线 /
       光标描边 / 工具条按钮；TIE 关后线消失）⇒ 点音符任意处删整音、♪ 跟着被点中的音长走 ⇒ ↑/↓ 音高光标（`STEP n <音名>`）、
       ENTER 加 / 删、←/→、127↔0 环绕并把该行滚进视口 ⇒ R−/R+ 逐档换行高（两端钳位、光标行居中、命中跟随新几何）⇒ SEL
       选择态（点音入选择 / 点空格清选择、`roll-sel` 截屏的选中描边、DEL 删选中 / 无选择禁用）⇒ 物理触摸路径（`UI CLICK`
       加删；从音符上拖 = 移到下一格、长按音符 / 空格都不算点击、容器不滚）⇒ 第 5 个音高 ⇒ `MAX 4 NOTES PER STEP`、整轨不改。
    ⑧h LOCAL 卷帘拖动（5D-1b Task 6b；合成轨 0）：拖右缘时值 4→6 ⇒ 拖音身移动 ⇒ 拖左缘起点改、终点不变（`ENG STEP`
       NOTE+TIE 与 `SEQ NOTES`）⇒ `UI DRAG … latch` 的移动预览截屏 `roll-drag`（落点 80% 亮度、原位行底）⇒ 长按框选截屏
       `roll-marquee`（矩形描边 + 15% 底）+ 真框选 + DEL ⇒ Q 的施加（无选择全轨 / 有选择只动选中音、选择跟着音走）⇒ ±12
       （有选择整步写 / 无选择图案级）⇒ 非选择态空格拖动 = 容器横滚 ⇒ 清轨。
    ② LOCAL（选中鼓轨）：`seq default`（合成轨）截屏；表头 / lane 名选择、键盘 ←/→ 步环绕（1→LEN）、↑/↓ lane 环绕
       （16→1）；点格 / 拖画 / 力度四档 / ENTER（`seq_grid_edits`，真值 `SEQ DSTEP`）；`drum-grid` 截屏；LEN 64 ⇒
       普通拖动横滚后 x=96 的表头 / 格命中同一列 ⇒ FIT 归零；CLEAR 两段式（第一次武装不改、点格作废、再点才清
       LEN 内全部）；真值全程 `SEQ DSTEP`。本段改动的 64 步 + LEN 在 ⑦ 逐字写回。
    ③ COMPANION（FM-1 选鼓轨）：`seq_grid_edits` ⇒ `SYNC STATS enqueued` +N 且 `coalesced +0`、`FM1 DRUMSTEP`
       直接读 == 模型；micro / fill 经 `SEQ APPLY` 立即下发（Now 下不入草稿）；PLAY / STOP ⇒ `SYNC LIVE playing`
       跟随（LIVE op 1）。（旧 STEP 页 TAP 被拒的检查随页面在 5D-1b 删除；同类拒绝见 `sync` ⑥。）
    ④ Store：点格只进草稿（enqueued 不变、FM-1 不变、`SYNC DRAFT` = 新值）⇒ SEND ⇒ 正好 64 条（不合并、全部
       回执）⇒ FM-1 == 草稿；Store→Live 对话框：模态、CANCEL（触摸 + 键盘 ←/→ 环绕 + ENTER）、DISCARD（整轨重读、
       FM-1 不变）、SEND ALL（+64）。
    ⑤ 拒绝：FM-1 选合成轨后 `SEQ APPLY STEPEDIT … SPAN …`（未映射）⇒ applied=0、不入队、Sound 提示行
       `NOT AVAILABLE IN COMPANION`（edit_rejected，UI_ERROR）。
    ⑩ 步编辑对话框（5D-1b Task 8；Sloop Go 的 StepEditor / DrumStepEditor）：⑩a LOCAL 合成轨 0——第二行 `STEP n` 打开光标步，
       LENGTH / ACCENT·SLIDE / 屏上钢琴 / NUDGE·FILL / 加锁·删锁（锁选择器截屏 `stepdlg-lockpick`）/ REST·TIE / 截屏
       `stepdlg-synth` + 像素探针 / 键盘 ←/→·空格·ENTER·esc / 实体琴键 = 切换音高（不发 NOTE_ON，八度键生效）/ 鼓轨的
       鼓步对话框 ON·LVL·RAT（截屏 `stepdlg-drum`）；⑩b COMPANION（FM-1 选 T0；真值 `FM1 TRACKSTEP` / `SYNC MICRO`·`FILL`·
       `LOCKS` + 入队·回执计数）——CLEAR T0 后同一串编辑即时下发、console 预置锁表到 24 条 ⇒ `LOCK TABLE FULL`、
       鼓步对话框（`FM1 DRUMSTEP`），收尾 T0 步 + extras 按捕获还原。
    ⑨ COMPANION 卷帘（5D-1b Task 6b；FM-1 选中合成轨 0；真值 `FM1 TRACKSTEP` 直读 + `SYNC STEPS`）：⑨a Now——点加 / 拖右缘 /
       拖音身 / 拖左缘（全部成功回执）⇒ ±12 有选择（整步写）/ 无选择（12 条 LIVE op；T0 有 CONT 标志或最高音 > 114 时降级
       WARN）⇒ ⑨b Store 点按与拖动只进草稿（FM-1 不变、不入队）⇒ SEND ⇒ 设备 == 草稿 ⇒ Store ±12 进草稿后 `MODE 2` 丢弃 ⇒
       ⑨c 载荷池被占满（`SYNC HOLD on` + 256 条别轨 `SEQ APPLY STEPWRITE`）：卷帘手势整组被拒、截屏 `roll-rejected` ⇒
       `SYNC FLUSH` ⇒ ⑨d T0 按写前捕获还原（`fm1_restore_synth`；⑦ 收口再核）。入口先经执行端 CLEAR T0（既有图案没有
       13 步的空窗；CMD_PATTERN CLEAR = 64 条空步写），手势在空轨的步 1..13、音高 C3 / E3 上做。
    ⑪ pattern 工具并入（5D-2 Task 5）：两种轨型第二行的 ROT / LEN x2·÷2 / UNDO / REDO。COMPANION（FM-1 T0：清轨 +
       三音种子 ⇒ ROT 一步、LEN 32/16、UNDO/REDO 往返 == 写前 / 转后；真值 `FM1 TRACKSTEP` + `SYNC LIVE` 的轨 LEN；
       收尾按写前捕获还原并置 st["t0"] 供 ⑦ 再核）与 LOCAL（合成轨 0：`ENG STEP` + `ENG SNAP` len、UNDO/REDO 往返；
       鼓轨 ROT 真值 `SEQ DSTEP`）+ 两种轨型的第二行截屏 `seq-row2-synth` / `seq-row2-drum` 与像素探针。
    ⑥ 截屏：seq default（合成轨）/ drum-grid（LOCAL）/ store-draft / dialog / sound-rejected + 像素探针。
    ⑦ 还原：FM-1 经 `fm1_restore_steps` 还原鼓轨并对捕获逐项核对（四轨 STEPDUMP + 参数 / 电平 / mute·solo / 选中轨）、
       Now/Late 回 Now；本地鼓轨（64 步 + LEN）经入口工程快照 `STORE PROJ LOAD 3` 还原（LIVEHASH 逐位 == 快照、鼓步 == 入口）；
       选中轨 / 页 / autosave 回
       入口、`LIVEHASH` 入口==出口；场景级队列计数（③→⑨ 之间无自己的窗口：对 ⓪ 的基线 timed_out +0、dropped 只许 ⑨c 的 FLUSH 批）。
       跳过，主循环重拍入口快照）。"""
    s.cmd("UI")
    m = re.search(r"UI page=(\w+) \((\d+)\)", s.last)
    entry_page = (m.group(1), m.group(2))
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    s.cmd("STORE STATS")
    auto0 = s.snap_int(r"autosave=(\d)")
    ensure_stopped(s)
    entry_hash = live_hash(s)
    resets0 = s.resets
    st = {"cap": None, "fm1": False, "local0": None, "len0": None}

    def restore() -> None:
        """收口：FM-1 → 本地鼓步 → Tab5 入口。每一步各自兜住异常——一步失败不跳过后面的还原。"""
        def step(name, fn):
            try:
                fn()
            except InjectError as e:
                s.fail(f"⑦ 收口·{name}未完成：{e}" + (" —— FM-1 若未还原，先按捕获文件手动还原再允许任何重跑"
                                                       if "FM-1" in name else ""))

        def release():
            """无条件先放开执行端：丢弃还扣在队列里的请求（⑨c 的 HOLD、崩溃时的残留）并解除 HOLD，再做步还原——
            HOLD 开着时后面的还原写只会排队、不会到设备。"""
            s.ser.reset_input_buffer()
            s.cmd("SYNC FLUSH", timeout=10.0)
            s.cmd("SYNC HOLD off")
            s.expect(r"^SYNC HOLD off", "⑦ 收口：解除 HOLD")
            time.sleep(0.5)

        def fm1_side():
            m = sync_wait(lambda: sync_mode(s), lambda x: x["valid"] == 1 and x["stale"] == 0, SYNC_LINK_S)
            if not (m["valid"] == 1 and m["stale"] == 0):
                raise InjectError(f"FM-1 链路/快照不可用（{m}）——无法还原！先按 {st['cap']['path'].name} 手动还原")
            s.cmd("SYNC MODE companion")
            s.expect(r"^SYNC MODE mode=companion", "⑦ 收口：进入 COMPANION")
            if sync_live(s)["playing"] == 1:
                seq_apply(s, "STOP", "⑦ 收口：FM-1 停走带")
            bad = fm1_restore_steps(s, st["cap"]["dump"][SEQ_DRUM_TRACK], "⑦ 收口")
            (s.ok if not bad else s.fail)("⑦ 收口：FM-1 鼓轨步 + micro / fill / 锁已按捕获还原并逐项核对"
                                          + ("" if not bad else f" 不符 {bad[:6]}"))
            for k in (0, 1):
                if st.get(f"t{k}"):
                    bad = fm1_restore_synth(s, k, st["cap"]["dump"][k], "⑦ 收口")
                    (s.ok if not bad else s.fail)(f"⑦ 收口：FM-1 合成轨 T{k} 步（⑨ 的卷帘编辑）已按捕获还原"
                                                  + ("" if not bad else f" 不符 {bad[:6]}"))
                    bad = fm1_restore_extras(s, k, st["cap"]["dump"][k], "⑦ 收口")
                    (s.ok if not bad else s.fail)(f"⑦ 收口：FM-1 合成轨 T{k} extras 已按捕获还原"
                                                  + ("" if not bad else f" 不符 {bad[:6]}"))
            if st.get("t0_len_bumped"):
                # ⑨ 为手势窗口把 T0 LEN 提到 16：步还原不覆盖 LEN（工作程序字段），这里兜底写回入口值。
                want_len = st["t0_len0"]
                ok_len = fm1_track_len_set(s, 0, want_len, f"⑦ 收口：FM-1 T0 LEN 回入口 {want_len}")
                got_len = fm1_trackdump(s, 0)["p"].get(SEQ_LEN_ID)
                (s.ok if ok_len and got_len == want_len else s.fail)(
                    f"⑦ 收口：FM-1 T0 LEN == 入口 {want_len}（实得 {got_len}）")
                st["t0_len_bumped"] = False
            for k in range(4):
                bad = fm1_stepdump_diff(st["cap"]["dump"][k], fm1_stepdump(s, k))
                (s.ok if not bad else s.fail)(f"⑦ 收口：FM-1 T{k} 步 / extras == 写前捕获"
                                              + ("" if not bad else f" 不符 {bad[:5]}"))
            if sync_live(s)["sel"] != st["cap"]["sel"]:
                sync_device_select(s, st["cap"]["sel"])
            bad = fm1_diff(s, st["cap"])
            (s.ok if not bad else s.fail)("⑦ 收口：FM-1 参数 / 电平 / mute·solo / 选中轨 == 写前捕获"
                                          + ("" if not bad else f" 不符 {bad[:5]}"))
            seq_apply(s, "MODE 0", "⑦ 收口：Now/Late 回 Now")
            (s.ok if sync_draft(s)["late"] == 0 else s.fail)("⑦ 收口：Now/Late = Now（LOCAL 下 Store 芯片不可用）")

        def queue_window():
            """场景级队列计数窗口：③ / ⑨ / ⑩ 各有自己的增量断言，③→⑨ 之间（④–⑥）没有——这里对 ⓪ 的基线核一次：
            无新增回执超时；丢弃只允许 ⑨c 的 SYNC FLUSH 那一批（实测增量）。截屏复位后计数归零 ⇒ 不比。"""
            base = st.get("stats0")
            if base is None or s.resets != resets0:
                return
            s.cmd("SYNC STATS")
            now = {k: int(re.search(rf"{k}=(\d+)", s.last).group(1)) for k in base}
            flush = st.get("flush_dropped", 0)
            extra_dropped = now["dropped"] - base["dropped"] - flush
            (s.ok if now["timed_out"] - base["timed_out"] == 0 and extra_dropped == 0 else s.fail)(
                f"⑦ 收口：全场景无窗外回执超时 / 丢弃（timed_out +{now['timed_out'] - base['timed_out']}、"
                f"dropped +{now['dropped'] - base['dropped']} − ⑨c FLUSH {flush} = {extra_dropped}）")

        if st["cap"] is not None:
            step("场景级队列计数窗口（③→⑨ 之间）", queue_window)
            step("释放执行端（FLUSH + HOLD off）", release)
            step("FM-1 还原与核对", fm1_side) if st["fm1"] else s.ser.note(
                "⑦ 收口：本轮未进入 COMPANION（FM-1 未被写）——只读核对省略")
            step("捕获文件留存", lambda: s.ser.note(f"写前捕获 {st['cap']['path'].name}"))
        if s.resets != resets0:
            s.ser.note("⑦ 收口：本轮发生截屏复位（Tab5 已从 flash 恢复）——跳过本地鼓步 / 入口还原与 LIVEHASH 自证")
            return

        def local_side():
            s.cmd("SYNC MODE")
            if re.search(r"mode=companion", s.last):
                s.cmd("SYNC MODE local")
                s.expect(r"^SYNC MODE mode=local", "⑦ 收口：回 LOCAL")
            proj_snapshot_close(s, "seq-local", 3, "⑦ 收口")

        if "seq-local" in s.snapshots:
            step("本地鼓步还原（工程快照 LOAD）", local_side)
            if local_len(s, SEQ_DRUM_TRACK) == st["len0"]:
                now = local_drum_steps(s)
                (s.ok if now == st["local0"] else s.fail)("⑦ 收口：本地鼓轨 64 步 on/lvl/rat == 入口")

        def tab5_entry():
            s.cmd("STATE SNAP")
            if s.snap_int(r"selected_track=(\d+)") != entry_sel:
                select_track(s, entry_sel)
            s.cmd(f"UI {entry_page[0]}")
            s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "⑦ 收口：回入口页")
            exit_hash = live_hash(s)
            (s.ok if exit_hash == entry_hash else s.fail)(
                f"⑦ 收口：LIVEHASH 入口 {entry_hash:08X} == 出口 {exit_hash:08X}")

        step("Tab5 入口还原", tab5_entry)
        try:
            store_cmd(s, "STORE AUTO ON" if auto0 else "STORE AUTO OFF",
                      r"^STORE AUTO (?:on|off)\r?$", "⑦ 收口：autosave 回入口开关")
        except InjectError as e:
            s.ser.note(f"⑦ 收口 autosave 未恢复：{e}")

    try:
        # ---------- ⓪ 前提 + 写前步级捕获 + 入口快照 ----------
        s.cmd("FM1 STATUS")
        if not re.search(r"^FM1 STATUS link=ready .*proto=12 .*need_upgrade=0", s.last, re.MULTILINE):
            raise InjectError(f"seq 场景要求 FM-1 已接且协议 12：{s.last.strip()[-200:]!r}")
        s.ok("⓪ FM-1 已接：link=ready proto=12 need_upgrade=0")
        m0 = sync_mode(s)
        if m0["mode"] != "local":
            s.ser.note(f"⓪ 入口模式为 {m0['mode']}（上一轮未收口）——先切回 LOCAL 拍入口快照")
            s.cmd("SYNC MODE local")
        snap0 = sync_wait(lambda: sync_snap(s), lambda x: x.get("valid") == 1 and x.get("stale") == 0, 20.0)
        m0 = sync_mode(s)
        (s.ok if m0["mode"] == "local" and m0["valid"] == 1 and m0["stale"] == 0 else s.fail)(
            f"⓪ 入口 SYNC MODE {m0}（LOCAL 且快照 valid=1 stale=0；已等初载）")
        cap = fm1_capture(s, s.out_dir / f"fm1-orig-{s.stamp}.txt", steps=True)
        st["cap"] = cap
        d3 = cap["dump"][SEQ_DRUM_TRACK]
        s.ok(f"⓪ 写前步级捕获已落盘 {cap['path'].name}（第一条写之前；sel={cap['sel']} 鼓轨非空步 "
             f"{[i + 1 for i, x in enumerate(d3['steps']) if x['on']]} 锁 {len(d3['locks'])} 条 micro 非零 "
             f"{[i for i, v in enumerate(d3['micro']) if v]} fill 非零 {[i for i, v in enumerate(d3['fill']) if v]}）")
        store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⓪ STORE AUTO OFF（本场景免自动存档）")
        select_track(s, 0)
        base_hash = live_hash(s)   # 选中轨在 LIVEHASH 里：归一后的基线（5C-3 的教训）
        if base_hash != entry_hash:
            s.ser.note(f"⓪ 入口选中轨 {entry_sel} ≠ 0：归一后重拍基线（入口 {entry_hash:08X} → 基线 {base_hash:08X}）")
        s.ser.note(f"⓪ 入口快照：页 {entry_page[0]}、选中轨 {entry_sel}、autosave={auto0}、LIVEHASH={entry_hash:08X}")
        # 场景级队列计数基线：③→⑨ 之间（④–⑥）等没有自己计数窗口的段，由 ⑦ 收口对这里核一次（计数只增不减，不必等队列）
        s.cmd("SYNC STATS")
        st["stats0"] = {k: int(re.search(rf"{k}=(\d+)", s.last).group(1)) for k in ("timed_out", "dropped")}
        s.ok(f"⓪ 场景级队列计数基线：{st['stats0']}（⑦ 收口核对；⑨c 的 SYNC FLUSH 丢弃另计）")

        # ---------- ① 页结构与池 ----------
        for page in ("sample", "dsyn", "fm6p"):   # SYNTH 组三页全建 → SEQ 首建
            s.cmd(f"UI {page}")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "① SYNTH 组全建 → UI seq")
        m = re.search(r"页面构建 page=SEQ\(20\) 池增量=(-?\d+)B 预算=(\d+)B 池剩余=(-?\d+)B 耗时=(\d+)ms", s.last)
        if m is None:
            raise InjectError(f"SEQ 首建的构建日志缺失：{s.last.strip()[-200:]!r}")
        inc, budget, free, ms = (int(v) for v in m.groups())
        (s.ok if free >= NAV_POOL_FLOOR else s.fail)(
            f"① 有序对 SYNTH（SAMPLE+DSYN+FM6P 全建）→ SEQ：池剩余={free}B（≥{NAV_POOL_FLOOR:,}）")
        s.cmd("UI MEM")
        m = re.search(r"UI MEM page id=20 title=SEQ state=(\w+) est=(\d+) delta=(-?\d+) build_ms=(\d+)", s.last)
        if m is None:
            raise InjectError(f"UI MEM 缺少 SEQ 页行：{s.last.strip()[-200:]!r}")
        state_, est, delta, bms = m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4))
        (s.ok if state_ == "built" and est == SEQ_PAGE_EST else s.fail)(
            f"① UI MEM 页行 id=20 title=SEQ state={state_} est={est:,}（期望 {SEQ_PAGE_EST:,}，不得上抬）")
        (s.ok if 0 < delta <= est and 0 < inc <= budget == est else s.fail)(
            f"① SEQ delta={delta}B（0 < delta ≤ est；构建日志 池增量={inc}B 预算={budget}B）")
        (s.ok if 0 < bms <= NAV_BUILD_BUDGET_MS and 0 < ms <= NAV_BUILD_BUDGET_MS else s.fail)(
            f"① SEQ build_ms={bms}ms（0 < x ≤{NAV_BUILD_BUDGET_MS}；构建日志 耗时={ms}ms）")
        for page in ("live", "seq"):   # SEQ 组两页全建 → FILE（PRESETS：账面最紧的一对）
            s.cmd(f"UI {page}")
        s.expect(r"UI page=seq \(20\)", "① SEQ 组两页全建 → UI seq")
        s.cmd("UI MEM")
        m = re.search(r"UI MEM GROUP SEQ built=(\d+) sum_est=(\d+) sum_delta=(-?\d+) build_ms=(\d+)", s.last)
        if m is None:
            raise InjectError(f"UI MEM 缺少 GROUP SEQ 行：{s.last.strip()[-200:]!r}")
        (s.ok if int(m.group(1)) == 2 and int(m.group(2)) == SEQ_SUM_EST else s.fail)(
            f"① GROUP SEQ built={m.group(1)} sum_est={int(m.group(2)):,}（期望 2 / {SEQ_SUM_EST:,}）")
        s.cmd("UI presets")
        s.expect(r"UI page=presets \(10\)", "① SEQ 组全建 → UI presets（FILE 组首建）")
        m = re.search(r"页面构建 page=PRESETS\(10\) 池增量=(\d+)B 预算=(\d+)B 池剩余=(-?\d+)B", s.last)
        if m is None:
            raise InjectError(f"SEQ→FILE 的构建日志缺失：{s.last.strip()[-200:]!r}")
        (s.ok if int(m.group(3)) >= NAV_POOL_FLOOR else s.fail)(
            f"① 有序对 SEQ（SEQ+LIVE 全建）→ FILE（PRESETS）：池剩余={m.group(3)}B（≥{NAV_POOL_FLOOR:,}）")
        # 热身 2 组后 SEQ↔PRESETS 10 次往返（每次各重建一页）：首末差与「低于起点的最大下降」
        # 都 ≤128B（池历史敏感，DI-71/72 口径；TLSF 块拆分的单次摆动不作泄漏判据）
        for _ in range(2):
            for _ in range(5):
                s.cmd("UI seq")
                s.cmd("UI presets")
        s.expect(r"UI page=presets \(10\)", "① 热身 2 组后：UI presets")
        free0 = nav_pool_free(s)
        per_trip = []
        for _ in range(NAV_LEAK_TRIPS):
            s.cmd("UI seq")
            s.cmd("UI presets")
            per_trip.append(nav_pool_free(s))
        s.ser.note(f"① pool_free：热身 2 组后起点 {free0} → 逐次 {per_trip}（{NAV_LEAK_TRIPS} 次 SEQ↔PRESETS 往返）")
        (s.ok if abs(free0 - per_trip[-1]) <= NAV_LEAK_NOISE else s.fail)(
            f"① {NAV_LEAK_TRIPS} 次 SEQ↔PRESETS 往返后 pool_free 变化 {free0} → {per_trip[-1]}"
            f"（Δ={per_trip[-1] - free0:+d}B，允许 |Δ| ≤ {NAV_LEAK_NOISE}B）")
        steps_ = [free0] + per_trip
        worst = max(steps_[i] - steps_[i + 1] for i in range(NAV_LEAK_TRIPS))
        # TLSF 的 pool_free 是「空闲块字节和」：页面反复建/拆时块拆分与合并会让单次读数
        # 上下摆动（Task 16 实测 52–172B，完整回收、无趋势），单次下降不是泄漏。判据改为
        # 「任一次读数不得低于起点 128B」：单调泄漏会逐次跌出带宽，瞬时摆动仍受同一门限约束。
        low = max(0, free0 - min(per_trip))
        (s.ok if low <= NAV_LEAK_NOISE else s.fail)(
            f"① 往返中低于起点的最大池下降 {low}B ≤ {NAV_LEAK_NOISE}B"
            f"（单次最大摆动 {worst}B，回收后；无逐次增长）")

        # ---------- ⓪b 卷帘渲染（5D-1b Task 4；合成轨 0，LOCAL；工作工程快照包住种子音符与 LEN）----------
        ensure_stopped(s)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⓪b UI seq（合成轨 0）")
        proj_snapshot_open(s, "seq-local", 3, "⓪b")
        pattern_clear(s, SEQ_TRACK, "⓪b 清轨 0（入口音符不参与种子）")
        seq_set_track_param(s, SEQ_TRACK, SEQ_LEN_ID, 32, "⓪b 轨 0 LEN 32（横滚有余量）")
        for line, what in (("0 0 1 60 0 0 0 0 1 96", "重音 NOTE{60}"),
                           ("0 1 0 0 0 0 0 1 0 96", "TIE 1"), ("0 2 0 0 0 0 0 1 0 96", "TIE 2"),
                           ("0 4 2 64 67 0 0 0 0 80", "和弦 NOTE{64,67}"), ("0 8 1 72 0 0 0 0 0 100", "单音 NOTE{72}")):
            seq_apply(s, f"STEPWRITE {line}", f"⓪b 种子：{what}")
        time.sleep(UI_TICK_S * 3)
        seed = [(0, 3, 60), (4, 1, 64), (4, 1, 67), (8, 1, 72)]
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=4 \(0,3,60\) \(4,1,64\) \(4,1,67\) \(8,1,72\)\r?$",
                 "⓪b SEQ NOTES == 种子（TIE 并成长度、和弦逐音、步序 / 槽序）")
        notes0 = s.last.strip()
        rh, sx, sy = roll_fit(seed)
        (s.ok if rh == 22 and sx == 0 and sy == 1096 else s.fail)(
            f"⓪b FIT 期望几何：rh={rh} scroll=({sx},{sy})（音高 58..74 ⇒ 跨度 17 ⇒ 行高 22、首音列 0、范围居中 ⇒ sy 123×22/2−257）")
        fit = seq_bar_xy(False, SEQ_FIT)
        seq_tap(s, fit, rf'TAP {fit[0]},{fit[1]} page=20 -> SEQ fit hint="FIT"', "⓪b TAP FIT")
        time.sleep(UI_TICK_S * 3)

        # 点按回显（5D-1b Task 6a 起点按会写步）⇒ 命中探针在**选择态**下做：点音只切选择位、点空格清选择，
        # 不动步。回显 `-> SEQ roll step=<1 起> note=<p> op=select|deselect|clear sel=<选择音数> edge=<e>`；
        # hint= 是邮箱里的**最后一条**提示（TAP 回显的既有口径：选择态点按不产生新提示 ⇒ 仍是上一条）
        sel_btn = seq_tool_xy(SEQ_SEL)
        hint_now = ["SEL MODE ON"]

        def roll_tap(xy: tuple, step: int, note: int, op: str, sel: int, edge: int, label: str, err: str = None) -> None:
            roll_tap_echo(s, xy, step, note, op, sel, edge, label, hint=hint_now[0], err=err)

        seq_tap(s, sel_btn, rf'TAP {sel_btn[0]},{sel_btn[1]} page=20 -> SEQ tool sel on hint="SEL MODE ON"', "⓪b SEL 开（选择态）")

        y60 = ROLL_TAB_Y + (127 - 60) * rh + rh // 2 - sy
        y64 = ROLL_TAB_Y + (127 - 64) * rh + rh // 2 - sy
        col0 = SEQ_LANE_W  # sx = 0：列 c 的左缘
        roll_tap((col0 + 32, y60), 1, 60, "select", 1, 0, "⓪b 点音符音身 ⇒ 起点步 1、edge=0（选择态：切入选择）")
        roll_tap((col0 + 2, y60), 1, 60, "deselect", 0, -1, "⓪b 长音左缘把手区 ⇒ edge=-1（切出选择）")
        roll_tap((col0 + 3 * SEQ_CW - 3, y60), 1, 60, "select", 1, 1, "⓪b 右缘把手区 ⇒ edge=1")
        roll_tap((col0 + 4 * SEQ_CW + 2, y64), 5, 64, "select", 2, 0, "⓪b 单步音的左缘不算把手（len = 1）⇒ edge=0")
        roll_tap((col0 + 5 * SEQ_CW - 3, y64), 5, 64, "deselect", 1, 1, "⓪b 单步音右缘 ⇒ edge=1")
        roll_tap(roll_xy(12, 60, rh, sx, sy), 13, 60, "clear", 0, 0, "⓪b 选择态点空格 ⇒ 清选择（不加音）")
        s.cmd(f"TAP 32 {y60}")
        s.expect(rf"^TAP 32,{y60} page=20 -> SEQ keys note=60\r?$", "⓪b 粘性键列 ⇒ SEQ keys note=60")
        seq_tap(s, seq_hdr_xy(7), rf"TAP {seq_hdr_xy(7)[0]},{seq_hdr_xy(7)[1]} page=20 -> SEQ header step=8\r?$",
                "⓪b 粘性表头 ⇒ 选中步 8")
        hint_now[0] = None  # 表头点按写了新提示（鼓 lane 口径）；之后的回显不再比对 hint
        seq_tap(s, sel_btn, rf'TAP {sel_btn[0]},{sel_btn[1]} page=20 -> SEQ tool sel off hint="SEL MODE OFF"', "⓪b SEL 关")
        def sel_probe(xy: tuple, step: int, note: int, op: str, sel: int, edge: int, label: str) -> None:
            """非选择态的点按会写步 ⇒ 空格 / 音符的纯命中探针都包在「SEL 开 → 点按 → SEL 关」里。"""
            seq_tap(s, sel_btn, rf'TAP {sel_btn[0]},{sel_btn[1]} page=20 -> SEQ tool sel on hint="SEL MODE ON"', f"{label}：SEL 开")
            roll_tap(xy, step, note, op, sel, edge, label)
            seq_tap(s, sel_btn, rf'TAP {sel_btn[0]},{sel_btn[1]} page=20 -> SEQ tool sel off hint="SEL MODE OFF"', f"{label}：SEL 关")

        s.cmd("SEQ NOTES")
        (s.ok if s.last.strip() == notes0 else s.fail)(
            "⓪b 点音符 / 空格 / 键列 / 表头 / SEL 都不写步（SEQ NOTES 前后一致）" + ("" if s.last.strip() == notes0 else f"：{s.last.strip()[-80:]!r}"))
        R = ui_roll(s)
        (s.ok if R["sel_mode"] == 0 and R["sel"] == 0 and R["pitch"] == 60 else s.fail)(
            f"⓪b UI ROLL：SEL 关、选择清空、音高光标 = 键列点选的 60（{R}）")

        # 脏检查：新增一个音 ⇒ 不动滚量也重画（音符表重解码）
        seq_apply(s, "STEPWRITE 0 12 1 65 0 0 0 0 1 100", "⓪b 追加重音 NOTE{65}（视口内的空行）")
        time.sleep(UI_TICK_S * 3)
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=5 \(0,3,60\) \(4,1,64\) \(4,1,67\) \(8,1,72\) \(12,1,65\)\r?$", "⓪b SEQ NOTES n=5")
        img = s.capture("roll")
        bar_h = rh - 4
        top60 = ROLL_TAB_Y + (127 - 60) * rh - sy + (rh - bar_h) // 2   # 音符条顶
        s.probe(img, "⓪b 卷帘：音符条 = 轨色（轨 0 蓝）", col0 + 32, y60, C_BLUE)
        s.probe(img, "⓪b 卷帘：重音 = 顶部亮条（UI_TEXT）", col0 + 32, top60 + 1, C_TEXT)
        s.probe(img, "⓪b 卷帘：亮条之下紧贴左缘的第 1 列是轨色（重音条下没有 1px 亮脚）", col0 + 1, top60 + 3, C_BLUE)
        s.probe(img, "⓪b 卷帘：非重音顶部仍是轨色", col0 + 4 * SEQ_CW + 40, y64 - bar_h // 2 + 1, C_BLUE)
        s.probe(img, "⓪b 卷帘：右端 3px 把手（背景色）", col0 + 3 * SEQ_CW - 3 - 5, top60 + bar_h // 2, C_BG)
        s.probe(img, "⓪b 卷帘：长音左端把手（背景色）", col0 + 5, top60 + bar_h // 2, C_BG)
        s.probe(img, "⓪b 卷帘：新增音符（脏检查路径）已重画", *roll_xy(12, 65, rh, sx, sy), C_BLUE)
        c_line = ROLL_TAB_Y + (127 - 60) * rh + rh - 1 - sy   # C4 行的底线
        s.probe(img, "⓪b 键列：C 行粗线（UI_TEXT_DIM）", 40, c_line, C_TEXT_DIM)
        s.probe_region(img, "⓪b 键列：C 行音名墨量（UI_TEXT）", (4, c_line - rh + 1, 60, c_line), C_TEXT, 16, 20)
        free = 14   # 无音符的列
        y61 = ROLL_TAB_Y + (127 - 61) * rh + rh // 2 - sy   # C#4 = 黑键行
        s.probe(img, "⓪b 卷帘：黑键行底 = UI_BG（更深）", *roll_xy(free, 61, rh, sx, sy), C_BG)
        s.probe(img, "⓪b 卷帘：白键行底 = UI_PANEL", *roll_xy(free, 62, rh, sx, sy), C_PANEL)
        y62line = ROLL_TAB_Y + (127 - 62) * rh + rh // 2 - sy   # D4 白键行中心（无音符）
        s.probe(img, "⓪b 卷帘：每 4 步的粗竖线（UI_TEXT_DIM）", SEQ_LANE_W + 4 * SEQ_CW, y62line, C_TEXT_DIM)

        # 播放头列：表头格强调色 + 表头下整列强调色 20%
        roll_playhead_round(s, "⓪b", y62line)

        # UI SCROLL 往返：同一屏幕点 ⇒ 内容上移 8 行、左移 4 列；粘性表头 / 键列照常命中
        ui_scroll(s, 256, sy + 8 * rh, "⓪b UI SCROLL（内容坐标：右 4 列、下 8 行）")
        hint_now[0] = "SEL MODE ON"
        sel_probe((col0 + 32, y60), 5, 52, "clear", 0, 0, "⓪b 滚后同一点 ⇒ 步 5 / 音高 52（命中减去的滚量 = 绘制加上的）")
        hint_now[0] = None
        s.cmd(f"TAP 32 {y60}")
        s.expect(rf"^TAP 32,{y60} page=20 -> SEQ keys note=52\r?$", "⓪b 滚后键列 ⇒ 音高 52")
        seq_tap(s, seq_hdr_xy(0), rf"TAP {seq_hdr_xy(0)[0]},{seq_hdr_xy(0)[1]} page=20 -> SEQ header step=5\r?$",
                "⓪b 滚后粘性表头 ⇒ 步 5")
        ui_scroll(s, 0, 0, "⓪b UI SCROLL 归零")
        seq_tap(s, seq_hdr_xy(0), rf"TAP {seq_hdr_xy(0)[0]},{seq_hdr_xy(0)[1]} page=20 -> SEQ header step=1\r?$",
                "⓪b 归零后表头 ⇒ 步 1")
        seq_tap(s, fit, rf'TAP {fit[0]},{fit[1]} page=20 -> SEQ fit hint="FIT"', "⓪b 回 FIT（竖向复位）")
        time.sleep(UI_TICK_S * 3)
        rh2, sx2, sy2 = roll_fit(seed + [(12, 1, 65)])   # 再 FIT：音高范围不变 ⇒ 几何回到原位
        (s.ok if (rh2, sx2, sy2) == (rh, sx, sy) else s.fail)(f"⓪b 再 FIT 的期望几何 {(rh2, sx2, sy2)} == 首次 {(rh, sx, sy)}")
        hint_now[0] = "SEL MODE ON"
        sel_probe(roll_xy(1, 60, rh2, sx2, sy2), 1, 60, "select", 1, 0, "⓪b FIT 后音符回原位")
        hint_now[0] = None

        # FIT 的横向目标不被「光标列滚进视口」覆盖：轨 0 只留步 12 的一个音、光标在步 1 ⇒ 离开 SEQ 组再回来
        # （页面重建 = 首拍）⇒ 首音列贴视口左缘（x=96 的表头 = 步 13；单音 ±12 ⇒ 行高 16）；换到另一条合成轨同理
        pattern_clear(s, SEQ_TRACK, "⓪b FIT 横向：清轨 0")
        seq_apply(s, "STEPWRITE 0 12 1 60 0 0 0 0 0 90", "⓪b FIT 横向：只留步 12 的一个音")
        seq_tap(s, seq_hdr_xy(0), rf"TAP {seq_hdr_xy(0)[0]},{seq_hdr_xy(0)[1]} page=20 -> SEQ header step=1\r?$", "⓪b 光标到步 1")
        s.cmd("UI presets")
        s.expect(r"UI page=presets \(10\)", "⓪b 离开 SEQ 组")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⓪b 回 SEQ（页面重建）")
        time.sleep(UI_TICK_S * 3)
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=1 \(12,1,60\)\r?$", "⓪b 重建后音符表是轨 0 的（旧轨音符不残留）")
        rh1, sx1, sy1 = roll_fit([(12, 1, 60)])
        (s.ok if (rh1, sx1, sy1) == (16, 768, 823) else s.fail)(
            f"⓪b 单音 FIT 期望几何：rh={rh1} scroll=({sx1},{sy1})（单音 60 ⇒ 48..72 ⇒ 跨度 25 ⇒ 行高 16、sy 135×16/2−257；首音列 12）")
        seq_tap(s, seq_hdr_xy(0), rf"TAP {seq_hdr_xy(0)[0]},{seq_hdr_xy(0)[1]} page=20 -> SEQ header step=13\r?$",
                "⓪b 重建后 FIT 横向到首音（光标在步 1 也不被滚回）")
        hint_now[0] = "SEL MODE ON"
        sel_probe(roll_xy(12, 60, rh1, sx1, sy1), 13, 60, "select", 1, 0, "⓪b 首音条落在预期位置（绘制与命中同一滚量）")
        hint_now[0] = None
        s.cmd("UI presets")
        s.expect(r"UI page=presets \(10\)", "⓪b 再离开 SEQ 组")
        select_track(s, 1)   # PARAM 只写选中轨：先选轨 1 再归一 LEN
        pattern_clear(s, 1, "⓪b 换轨：清轨 1")
        seq_set_track_param(s, 1, SEQ_LEN_ID, 32, "⓪b 轨 1 LEN 32")
        seq_apply(s, "STEPWRITE 1 8 1 55 0 0 0 0 0 90", "⓪b 换轨：轨 1 步 8 一个音")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⓪b 回 SEQ（轨 1：选中轨落到合成轨 ⇒ FIT）")
        time.sleep(UI_TICK_S * 3)
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=1 \(8,1,55\)\r?$", "⓪b 换轨后音符表是轨 1 的（旧轨音符不残留）")
        seq_tap(s, seq_hdr_xy(0), rf"TAP {seq_hdr_xy(0)[0]},{seq_hdr_xy(0)[1]} page=20 -> SEQ header step=9\r?$",
                "⓪b 换轨后 FIT 横向到轨 1 的首音（步 8 ⇒ x=96 的表头 = 步 9）")
        select_track(s, SEQ_TRACK)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⓪b 回轨 0")
        time.sleep(UI_TICK_S * 3)
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=1 \(12,1,60\)\r?$", "⓪b 回轨 0：音符表随轨刷新")
        ui_scroll(s, 0, sy1, "⓪b 横滚归零（② 的表头探针假定步 1 在视口左缘）")
        seq_tap(s, seq_hdr_xy(0), rf"TAP {seq_hdr_xy(0)[0]},{seq_hdr_xy(0)[1]} page=20 -> SEQ header step=1\r?$", "⓪b 归零后表头 ⇒ 步 1")

        # ---------- ⑧ LOCAL 卷帘点按 / 工具条 / 键盘音高光标（5D-1b Task 6a；合成轨 0；真值 ENG STEP + SEQ NOTES）----------
        # 前提：⓪b 收尾 = 轨 0 只剩步 12 的一个音、光标步 1。页内态（行高 / ♪ / Q / TIE / SEL / 选择 / 音高光标 / 滚量）
        # 用 `UI ROLL` 读回；点按与 ENTER 的真值 = `ENG STEP 0 <idx>`（NOTE + TIE）与 `SEQ NOTES`。拖动 / 框选 /
        # 量化 / ±12 / COMPANION 下的卷帘编辑留 6b。
        hint_now[0] = None

        def tool_tap(tool: int, echo: str, hint: str, label: str) -> None:
            hint_now[0] = hint
            seq_tool_tap(s, tool, echo, hint, label)

        def expect_step(idx: int, n: int, note0: int, time: int, label: str) -> None:
            roll_expect_step(s, SEQ_TRACK, idx, n, note0, time, label)

        def expect_len(start: int, ln: int, pitch: int, label: str) -> None:
            roll_expect_len(s, SEQ_TRACK, start, ln, pitch, label)

        def op_tap(step: int, pitch: int, n1: int, op: str, hint: str, label: str, dx: int = 0, edge: int = 0,
                   sel: int = 0) -> None:
            """sel = 回显里的选择音数（选择保留期间的非选择态点按回显 sel = 现有选择数，不是 0）。"""
            xy = roll_cell_xy(R, step, pitch)
            hint_now[0] = hint
            roll_tap((xy[0] + dx, xy[1]), n1, pitch, op, sel, edge, label)

        def roll_expect(label: str, **want) -> None:
            got = ui_roll(s)
            bad = [f"{k}={got[k]}（期望 {v}）" for k, v in want.items() if got[k] != v]
            (s.ok if not bad else s.fail)(f"{label}：UI ROLL {got}" + ("" if not bad else f" 不符 {bad}"))

        NAME = {55: "G3", 57: "A3", 59: "B3", 60: "C4", 62: "D4", 112: "E8"}
        # 工具态是页内静态、跨页面重建（与场景重跑）保留：先循环归一到默认档（♪ 1 / Q 关 / TIE 关 / SEL 关）
        def cycle_to(tool: int, key: str, table: tuple, fmt, label: str) -> None:
            last = roll_cycle_tool(s, tool, key, table, fmt, label)
            if last is not None:
                hint_now[0] = last

        fit = seq_bar_xy(False, SEQ_FIT)
        pattern_clear(s, SEQ_TRACK, "⑧ 清轨 0（点按段从空轨开始）")
        s.cmd("UI presets")
        s.expect(r"UI page=presets \(10\)", "⑧ 清轨 0 后离开 SEQ 组")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑧ 回 SEQ（页面重建）")
        time.sleep(UI_TICK_S * 3)
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=0\r?$", "⑧ 清轨 0 → 离开 SEQ 组 → 回来：SEQ NOTES n=0（换轨 / 重建不留上一条轨的音符）")
        if ui_roll(s)["sel_mode"]:
            tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑧ 归一：SEL 关")
        if ui_roll(s)["tie"]:
            tool_tap(SEQ_TIE, "SEQ tool tie off", "TIE LINES OFF", "⑧ 归一：TIE 关")
        cycle_to(SEQ_LEN, "new_len", (1, 2, 3, 4, 6, 8, 16), lambda v: f"SEQ tool len {v}", "⑧ 归一：♪ 循环回 1")
        cycle_to(SEQ_QUANT, "quant", (0, 2, 4, 8, 16), lambda v: f"SEQ tool quant {v}", "⑧ 归一：Q 循环回关")
        seq_tap(s, fit, rf'TAP {fit[0]},{fit[1]} page=20 -> SEQ fit hint="FIT"', "⑧ TAP FIT（空轨）")
        time.sleep(UI_TICK_S * 3)
        R = ui_roll(s)
        rh8, sx8, sy8 = roll_fit([])
        (s.ok if (R["rh"], R["sx"], R["sy"]) == (rh8, sx8, sy8) else s.fail)(
            f"⑧ UI ROLL 行高 / 滚量 == roll_fit 镜像：{R}（期望 rh={rh8} scroll=({sx8},{sy8})）")
        kx, ky = 32, ROLL_TAB_Y + (127 - 60) * R["rh"] + R["rh"] // 2 - R["sy"]
        s.cmd(f"TAP {kx} {ky}")
        s.expect(rf"^TAP {kx},{ky} page=20 -> SEQ keys note=60\r?$", "⑧ 键列点选 ⇒ 音高光标 60")
        s.cmd(f"TAP {seq_hdr_xy(0)[0]} {seq_hdr_xy(0)[1]}")
        s.expect(rf"^TAP {seq_hdr_xy(0)[0]},{seq_hdr_xy(0)[1]} page=20 -> SEQ header step=1\r?$", "⑧ 光标步 1")
        roll_expect("⑧ 归一后的工具态：SEL 关、选择 0、♪ 1、Q 0、TIE 0、音高光标 60、光标步 0",
                    sel_mode=0, sel=0, new_len=1, quant=0, tie=0, pitch=60, step=0)

        # ⑧a 工具条循环 + 点空格加音（♪ = 4 ⇒ NOTE + 3×TIE）
        for v in (2, 3, 4):
            tool_tap(SEQ_LEN, f"SEQ tool len {v}", f"NEW NOTE LEN {v}", f"⑧a ♪ 循环 ⇒ 新音长 {v}")
        for q in (2, 4, 8, 16, 0):
            h = "QUANT OFF" if q == 0 else f"QUANT {q}: TAP AGAIN TO APPLY"
            tool_tap(SEQ_QUANT, f"SEQ tool quant {q}", h, f"⑧a Q 循环 ⇒ {q}（换标签）")
            if q != 0:
                tool_tap(SEQ_QUANT, f"SEQ tool quant {q}", f"QUANT {q}", f"⑧a Q {q} 同档空轨确认（0 MOVED）")
        tool_tap(SEQ_TIE, "SEQ tool tie on", "TIE LINES ON", "⑧a TIE 开")
        roll_expect("⑧a UI ROLL：♪ 4 / Q 0 / TIE 1", new_len=4, quant=0, tie=1)
        op_tap(2, 60, 3, "add", "STEP 3 C4 ADD", "⑧a 点空格 ⇒ 加音（♪ = 4）")
        expect_len(2, 4, 60, "⑧a 加音")
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=1 \(2,4,60\)\r?$", "⑧a SEQ NOTES == (2,4,60)")
        roll_expect("⑧a 光标落到点按处", step=2, pitch=60)
        bx = SEQ_LANE_W + 2 * SEQ_CW + 1                      # 音符条左缘 = 列左缘 + 1
        row = ROLL_TAB_Y + (127 - 60) * R["rh"] - R["sy"]     # 音高 60 的行顶
        btop = row + 2                                        # 音符条顶 = 行顶 + (rh − h) / 2
        bar_h = R["rh"] - 4
        yb = min(btop + bar_h * 8 // 10, btop + bar_h - 3)    # TIE 线（下移后的一行；固件同式）
        ya = yb - 2
        tool_y = SEQ_TAB_Y + SEQ_BAR_ROW1_H + 8               # 工具条按钮顶 + 4（避开文字）
        img = s.capture("roll-tap")
        s.probe(img, "⑧a 音符条 = 轨色（轨 0 蓝）", bx + 30, btop + 5, C_BLUE)
        s.probe(img, "⑧a 音符条跨 4 步（第 4 步仍是轨色）", bx + 3 * SEQ_CW + 20, btop + 5, C_BLUE)
        p_a, p_b = img.getpixel((bx + 20, ya)), img.getpixel((bx + SEQ_CW + 20, yb))
        (s.ok if darker(p_a, C_BLUE) and darker(p_b, C_BLUE) else s.fail)(
            f"⑧a TIE 显示线：第一段 {p_a} / 其后 {p_b} 比轨色 {C_BLUE} 深")
        s.probe(img, "⑧a TIE 线过步界下移 2px：第一段那一行、步界之后是轨色", bx + SEQ_CW + 20, ya, C_BLUE)
        s.probe(img, "⑧a TIE 线过步界下移 2px：下移后那一行、步界之前是轨色", bx + 20, yb, C_BLUE)
        s.probe(img, "⑧a 键盘光标 = 选中步 3 × 音高 60 的格（2px UI_TEXT，格顶）", bx + 30, row, C_TEXT)
        s.probe(img, "⑧a 工具条：SEL（关）= UI_PANEL_HI", SEQ_TOOL_X0 + 4, tool_y, C_PANEL_HI)
        s.probe(img, "⑧a 工具条：DEL（无选择 = 禁用）= UI_BG", SEQ_TOOL_X0 + SEQ_TOOL_W[0] + SEQ_BAR_GAP + 4, tool_y, C_BG)
        s.probe(img, "⑧a 工具条：TIE（开）= UI_ACCENT",
                seq_tool_xy(SEQ_TIE)[0] - SEQ_TOOL_W[SEQ_TIE] // 2 + 4, tool_y, C_YELLOW)
        s.probe(img, "⑧a 工具条：R+ = UI_PANEL_HI",
                seq_tool_xy(SEQ_RH_UP)[0] - SEQ_TOOL_W[SEQ_RH_UP] // 2 + 4, tool_y, C_PANEL_HI)
        tool_tap(SEQ_TIE, "SEQ tool tie off", "TIE LINES OFF", "⑧a TIE 关")
        img = s.capture("roll-tie-off")
        s.probe(img, "⑧a TIE 关：同一像素回到轨色（线不再画）", bx + 20, ya, C_BLUE)

        # ⑧b 点音符（音身任意处）⇒ 删整音；♪ 跟着被点中的音的长度走
        op_tap(4, 60, 3, "remove", "STEP 3 C4 DEL", "⑧b 点音符条第 3 步 ⇒ 删整音（回显起点步 3）")
        for k in range(4):
            expect_step(2 + k, 0, 0, 2, f"⑧b 删后（步 {3 + k}）")
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=0\r?$", "⑧b SEQ NOTES n=0")
        roll_expect("⑧b 光标 = 音符起点步 3、♪ 记住被点中音的长度 4", step=2, new_len=4)
        for v in (6, 8, 16, 1):
            tool_tap(SEQ_LEN, f"SEQ tool len {v}", f"NEW NOTE LEN {v}", f"⑧b ♪ 循环到 {v}")
        op_tap(2, 61, 3, "add", "STEP 3 C#4 ADD", "⑧b ♪ = 1 ⇒ 加 1 步的音")
        expect_step(2, 1, 61, 0, "⑧b 1 步的音")
        expect_step(3, 0, 0, 2, "⑧b 其后一步无音")
        for v in (2, 3, 4):
            tool_tap(SEQ_LEN, f"SEQ tool len {v}", f"NEW NOTE LEN {v}", f"⑧b ♪ 循环到 {v}")
        op_tap(8, 64, 9, "add", "STEP 9 E4 ADD", "⑧b ♪ = 4 ⇒ 加 4 步的音")
        expect_len(8, 4, 64, "⑧b 4 步的音")
        op_tap(10, 64, 9, "remove", "STEP 9 E4 DEL", "⑧b 点 4 步音的第 3 步 ⇒ 删整音")
        expect_step(8, 0, 0, 2, "⑧b 删后（步 9）")
        op_tap(2, 61, 3, "remove", "STEP 3 C#4 DEL", "⑧b 删 1 步的音")
        roll_expect("⑧b 删掉 1 步的音之后 ♪ = 1（跟着被点中的音走）", new_len=1)
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=0\r?$", "⑧b SEQ NOTES n=0")

        # ⑧c 键盘：↑/↓ 音高光标（提示 `STEP n <音名>`）+ ENTER 在光标处 toggle(步, 音高, ♪) + ←/→
        def pitch_key(code: int, name: str, pitch: int, label: str) -> None:
            key(s, code, "down", f"STEP 3 {name}", label)
            key(s, code, "up")
            roll_expect(label, pitch=pitch)

        pitch_key(SOUND_KEY_UP, "D4", 62, "⑧c ↑ ⇒ 音高光标 61→62（提示 STEP 3 D4）")
        pitch_key(SOUND_KEY_UP, "D#4", 63, "⑧c ↑ ⇒ 63（D#4）")
        pitch_key(SOUND_KEY_DOWN, "D4", 62, "⑧c ↓ ⇒ 62（D4）")
        key(s, SEQ_KEY_ENTER, "down", "STEP 3 D4 ADD", "⑧c ENTER ⇒ 光标处加音（♪ = 1）")
        key(s, SEQ_KEY_ENTER, "up")
        expect_step(2, 1, 62, 0, "⑧c ENTER 加的音")
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=1 \(2,1,62\)\r?$", "⑧c SEQ NOTES == (2,1,62)")
        key(s, SEQ_KEY_ENTER, "down", "STEP 3 D4 DEL", "⑧c 再 ENTER ⇒ 删")
        key(s, SEQ_KEY_ENTER, "up")
        expect_step(2, 0, 0, 2, "⑧c ENTER 删后")
        key(s, SOUND_KEY_LEFT, "down", "STEP 2 D4", "⑧c ← ⇒ 步 2（合成轨的提示同样是音名）")
        key(s, SOUND_KEY_LEFT, "up")
        key(s, SOUND_KEY_RIGHT, "down", "STEP 3 D4", "⑧c → ⇒ 步 3")
        key(s, SOUND_KEY_RIGHT, "up")
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=0\r?$", "⑧c 方向键与 ENTER 往返后 SEQ NOTES n=0")
        # 环绕 + 带出视口：滚到顶（音高 127 的行可见）⇒ 键列点选 127 ⇒ ↑ 环绕到 0 并把第 0 行滚进视口 ⇒ ↓ 回 127
        ui_scroll(s, R["sx"], 0, "⑧c UI SCROLL 到顶（音高 127 的行可见）")
        s.cmd(f"TAP 32 {ROLL_TAB_Y + R['rh'] // 2}")
        s.expect(rf"^TAP 32,{ROLL_TAB_Y + R['rh'] // 2} page=20 -> SEQ keys note=127\r?$", "⑧c 键列点选 ⇒ 音高光标 127")
        key(s, SOUND_KEY_UP, "down", "STEP 3 C-1", "⑧c ↑ 在 127 上环绕到 0（提示 STEP 3 C-1）")
        key(s, SOUND_KEY_UP, "up")
        # 滚动由输入任务之后的下一个 30ms UI 拍落地：紧跟着读可能早一拍（实测偶发 sy 仍为 0）⇒ 有界等到滚量离开 0
        deadline = time.monotonic() + 0.6
        R2 = ui_roll(s)
        while R2["sy"] == 0 and R2["pitch"] == 0 and time.monotonic() < deadline:
            time.sleep(UI_TICK_S)
            R2 = ui_roll(s)
        # 行 r 的内容 y = 表头 26 + r×行高；可见 ⇔ 行顶 ≥ sy + 26 且行底 ≤ sy + 视口高
        def row_visible(pitch: int, Rd: dict) -> bool:
            top = SEQ_HDR_H + (127 - pitch) * Rd["rh"]
            return top >= Rd["sy"] + SEQ_HDR_H and top + Rd["rh"] <= Rd["sy"] + SEQ_VIEW_H
        (s.ok if R2["pitch"] == 0 and R2["sy"] > 0 and row_visible(0, R2) else s.fail)(
            f"⑧c 光标 0 且第 0 行被滚进视口（{R2}；滚前 sy=0）")
        key(s, SOUND_KEY_DOWN, "down", "STEP 3 G9", "⑧c ↓ 在 0 上环绕回 127（提示 STEP 3 G9）")
        key(s, SOUND_KEY_DOWN, "up")
        R2 = ui_roll(s)
        (s.ok if R2["pitch"] == 127 and row_visible(127, R2) else s.fail)(f"⑧c 光标回 127 且该行可见（{R2}）")

        # ⑧d R−/R+：行高逐档换（两端钳位），光标的音高行竖向居中；网格命中跟随新行高 / 滚量
        def rh_key(tool: int, want: int, label: str) -> None:
            tool_tap(tool, f"SEQ tool rh {want}", f"ROW HEIGHT {want}", label)
            roll_expect(label, rh=want)

        def centre_sy(pitch: int, rh: int) -> int:
            sy = SEQ_HDR_H + (127 - pitch) * rh + rh // 2 - SEQ_VIEW_H // 2
            return max(0, min(sy, SEQ_HDR_H + 128 * rh - SEQ_VIEW_H))

        rh_key(SEQ_RH_UP, 22, "⑧d R+ ⇒ 行高 22")
        roll_expect("⑧d 音高 127 的行居中 ⇒ 钳在内容顶（sy = 0）", sy=0)
        rh_key(SEQ_RH_UP, 32, "⑧d R+ ⇒ 行高 32")
        rh_key(SEQ_RH_DOWN, 22, "⑧d R− ⇒ 行高 22")
        R = ui_roll(s)
        s.cmd(f"TAP 32 {ROLL_TAB_Y + 17 * R['rh'] + R['rh'] // 2 - R['sy']}")
        s.expect(rf"^TAP 32,{ROLL_TAB_Y + 17 * R['rh'] + R['rh'] // 2 - R['sy']} page=20 -> SEQ keys note=110\r?$",
                 "⑧d 键列点选 ⇒ 音高光标 110（第 17 行）")
        rh_key(SEQ_RH_DOWN, 16, "⑧d R− ⇒ 行高 16")
        roll_expect("⑧d 换档后光标的音高行竖向居中（音高 110、行高 16）", sy=centre_sy(110, 16))
        rh_key(SEQ_RH_DOWN, 12, "⑧d R− ⇒ 行高 12")
        roll_expect("⑧d 居中目标越界 ⇒ 钳在内容顶", sy=0)
        rh_key(SEQ_RH_DOWN, 8, "⑧d R− ⇒ 行高 8")
        rh_key(SEQ_RH_DOWN, 8, "⑧d 最小档再 R− ⇒ 仍 8（钳位）")
        for want in (12, 16, 22, 32, 44):
            rh_key(SEQ_RH_UP, want, f"⑧d R+ ⇒ 行高 {want}")
            roll_expect(f"⑧d 行高 {want}：光标音高行竖向居中", sy=centre_sy(110, want))
        rh_key(SEQ_RH_UP, 44, "⑧d 最大档再 R+ ⇒ 仍 44（钳位）")
        R = ui_roll(s)
        op_tap(16, 112, 17, "add", "STEP 17 E8 ADD", "⑧d 行高 44 下的点按：命中跟随新行高 / 滚量")
        expect_step(16, 1, 112, 0, "⑧d 行高 44 下加的音")
        op_tap(16, 112, 17, "remove", "STEP 17 E8 DEL", "⑧d 行高 44 下删")
        for want in (32, 22, 16):
            rh_key(SEQ_RH_DOWN, want, f"⑧d R− ⇒ 行高 {want}")
        seq_tap(s, fit, rf'TAP {fit[0]},{fit[1]} page=20 -> SEQ fit hint="FIT"', "⑧d 回 FIT（空轨几何）")
        time.sleep(UI_TICK_S * 3)
        R = ui_roll(s)
        (s.ok if (R["rh"], R["sx"], R["sy"]) == (rh8, sx8, sy8) else s.fail)(
            f"⑧d 回 FIT：UI ROLL {R} == 空轨几何 rh={rh8} scroll=({sx8},{sy8})")
        s.cmd(f"TAP 32 {ROLL_TAB_Y + (127 - 60) * R['rh'] + R['rh'] // 2 - R['sy']}")
        s.expect(rf"^TAP 32,{ROLL_TAB_Y + (127 - 60) * R['rh'] + R['rh'] // 2 - R['sy']} page=20 -> SEQ keys note=60\r?$",
                 "⑧d 键列点选 ⇒ 音高光标回 60")

        # ⑧e 选择态：点音切选择位（回显 sel = 选择音数）、点空格清选择；DEL 删选中的音；选中描边
        op_tap(8, 60, 9, "add", "STEP 9 C4 ADD", "⑧e 加音 A（步 9）")
        op_tap(12, 55, 13, "add", "STEP 13 G3 ADD", "⑧e 加音 B（步 13）")
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=2 \(8,1,60\) \(12,1,55\)\r?$", "⑧e SEQ NOTES == A + B")
        tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑧e SEL 开")
        hint_now[0] = "SEL MODE ON"
        roll_tap(roll_cell_xy(R, 8, 60), 9, 60, "select", 1, 0, "⑧e 选择态点音符 A ⇒ 入选（sel=1）")
        roll_tap(roll_cell_xy(R, 16, 60), 17, 60, "clear", 0, 0, "⑧e 选择态点空格 ⇒ 清选择（不加音）")
        xy = roll_cell_xy(R, 12, 55)
        roll_tap((xy[0] + 12, xy[1]), 13, 55, "select", 1, 1, "⑧e 选择态点音符 B 的右缘把手区 ⇒ 仍只是入选（edge=1）")
        roll_expect("⑧e UI ROLL：选择态、选择 1", sel_mode=1, sel=1)
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=2 \(8,1,60\) \(12,1,55\)\r?$", "⑧e 选择态的三次点按不写步（SEQ NOTES 不变）")
        key(s, SOUND_KEY_LEFT, "down", "STEP 12 G3", "⑧e 光标挪到 B 左边一格（它的描边与选中描边同色）")
        key(s, SOUND_KEY_LEFT, "up")
        time.sleep(UI_TICK_S * 2)
        R = ui_roll(s)
        bx = SEQ_LANE_W + 12 * SEQ_CW + 1
        row = ROLL_TAB_Y + (127 - 55) * R["rh"] - R["sy"]
        img = s.capture("roll-sel")
        s.probe(img, "⑧e 选中的音：2px UI_TEXT 描边（上缘）", bx + 30, row + 2, C_TEXT)
        s.probe(img, "⑧e 选中的音：描边下缘", bx + 30, row + 2 + R["rh"] - 4 - 1, C_TEXT)
        s.probe(img, "⑧e 选中的音：音身仍是轨色", bx + 30, row + 2 + (R["rh"] - 4) // 2, C_BLUE)
        s.probe(img, "⑧e 描边在音身内侧：音身上方两行不是 UI_TEXT（光标已挪开）", bx + 30, row - 1, C_PANEL)
        s.probe(img, "⑧e 工具条：SEL（开）= UI_ACCENT", SEQ_TOOL_X0 + 4, tool_y, C_YELLOW)
        s.probe(img, "⑧e 工具条：DEL（有选择 = 可用）= UI_PANEL_HI", SEQ_TOOL_X0 + SEQ_TOOL_W[0] + SEQ_BAR_GAP + 4,
                tool_y, C_PANEL_HI)
        tool_tap(SEQ_DEL, "SEQ tool del n=1", "DELETED 1 NOTE", "⑧e DEL ⇒ 删选中的音 B")
        expect_step(12, 0, 0, 2, "⑧e DEL 后（步 13）")
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=1 \(8,1,60\)\r?$", "⑧e DEL 后 SEQ NOTES == A")
        roll_expect("⑧e DEL 后选择清空", sel=0)
        hint_now[0] = "NOTHING SELECTED"
        xy = seq_tool_xy(SEQ_DEL)
        seq_tap(s, xy, rf'TAP {xy[0]},{xy[1]} page=20 -> SEQ tool del n=0 ERR disabled hint="NOTHING SELECTED"\r?$',
                "⑧e 没有选择时 DEL = 禁用态（不写步）")
        expect_step(8, 1, 60, 0, "⑧e 禁用的 DEL 不动 A")
        tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑧e SEL 关")

        # ⑧f 物理触摸路径（UI CLICK / DRAG / LPRESS → LVGL 回调 → gesture_*）：点 = 加 / 删；拖过或长按过的松手不算点击
        ui_scroll(s, 0, sy8, "⑧f 滚量归位（空轨 FIT 的几何）")
        R = ui_roll(s)
        cx, cy = roll_cell_xy(R, 16, 60)
        s.cmd(f"UI CLICK {cx} {cy}")
        s.expect(rf"^UI CLICK x={cx} y={cy}\r?$", "⑧f UI CLICK 空格（物理触摸路径）")
        expect_step(16, 1, 60, 0, "⑧f UI CLICK 空格 ⇒ 加音")
        s.cmd(f"UI CLICK {cx} {cy}")
        s.expect(rf"^UI CLICK x={cx} y={cy}\r?$", "⑧f 再 UI CLICK 同一格")
        expect_step(16, 0, 0, 2, "⑧f 再 CLICK ⇒ 删音")
        op_tap(16, 60, 17, "add", "STEP 17 C4 ADD", "⑧f 加一个音（下面从它身上起手）")
        R2 = ui_roll(s)
        ui_drag(s, cx, cy, cx + 40, cy, 4, label="⑧f 从音符身上拖 40px")
        # 6b 起音身上的拖动 = 移动：手指已进入下一列 ⇒ 音挪到步 18（仍在、不是点击——点击会删音）
        expect_step(17, 1, 60, 0, "⑧f 拖动 = 移到下一格（音还在）")
        expect_step(16, 0, 0, 2, "⑧f 移动后原位（步 17）休止")
        roll_expect("⑧f 按在音符上 ⇒ 容器本次按压不滚（滚量不变）", sx=R2["sx"], sy=R2["sy"])
        ui_lpress(s, cx + SEQ_CW, cy, 450, label="⑧f 长按音符 450ms")
        expect_step(17, 1, 60, 0, "⑧f 长按后的松手不算点击（音还在）")
        ex, ey = roll_cell_xy(R, 14, 60)
        ui_lpress(s, ex, ey, 450, label="⑧f 长按空格 450ms")
        expect_step(14, 0, 0, 2, "⑧f 长按空格不加音")
        op_tap(17, 60, 18, "remove", "STEP 18 C4 DEL", "⑧f 删掉它")

        # ⑧g MAX 4：同一格加第 5 个音高 ⇒ 提示、整轨不改
        for i, p in enumerate((55, 57, 59, 60)):
            op_tap(4, p, 5, "add", f"STEP 5 {NAME[p]} ADD", f"⑧g 步 5 加第 {i + 1} 个音高 {p}（{NAME[p]}）")
        s.cmd("SEQ NOTES")
        notes4 = s.last.strip()
        e = eng_step(s, SEQ_TRACK, 4)
        (s.ok if e["n"] == 4 else s.fail)(f"⑧g 和弦步：ENG STEP 0 4 n={e['n']}（期望 4）")
        xy = roll_cell_xy(R, 4, 62)
        hint_now[0] = "MAX 4 NOTES PER STEP"
        roll_tap(xy, 5, 62, "none", 0, 0, "⑧g 第 5 个音高 ⇒ op=none ERR max4", err="max4")
        e = eng_step(s, SEQ_TRACK, 4)
        (s.ok if e["n"] == 4 and e["note3"] == 60 else s.fail)(
            f"⑧g 被拒后 ENG STEP 0 4 n={e['n']} note3={e['note3']}（期望 4 / 60）")
        s.cmd("SEQ NOTES")
        (s.ok if s.last.strip() == notes4 else s.fail)("⑧g 被拒后 SEQ NOTES 不变")
        img = s.capture("roll-max4")
        s.probe_region(img, "⑧g 第二行右侧的提示区 'MAX 4 NOTES PER STEP'（UI_ERROR）", SEQ_HINT_BOX, C_ERROR, 16, 20)
        pattern_clear(s, SEQ_TRACK, "⑧g 清轨 0")
        s.cmd("SEQ NOTES")
        s.expect(r"^SEQ NOTES n=0\r?$", "⑧g SEQ NOTES n=0")

        # ---------- ⑧h LOCAL 卷帘拖动 / 框选 / Q / ±12（5D-1b Task 6b；UI DRAG / LPRESS 走物理触摸链；真值 ENG STEP + SEQ NOTES）----------
        # 前提：⑧g 收尾 = 轨 0 空、SEL 关、几何 = 空轨 FIT（音高 34..62 可见）。记法 (起点, 长度, 音高)；把手区 = min(0.4×格宽, 24)。
        C_DIM = (44, 96, 172)  # 轨 0 蓝 0x3B7BD8 的 80% 亮度（预览里被改动的音）
        R = ui_roll(s)
        (s.ok if R["sel_mode"] == 0 and R["sel"] == 0 else s.fail)(f"⑧h 入口：SEL 关、无选择 {R}")

        def drag(a: tuple, b: tuple, label: str, steps: int = 6, hold: int = 0) -> None:
            ui_drag(s, a[0], a[1], b[0], b[1], steps, hold=hold, label=label)

        def len_to(want: int, label: str) -> None:
            for _ in range(8):
                cur = ui_roll(s)["new_len"]
                if cur == want:
                    return
                nxt = next((v for v in (1, 2, 3, 4, 6, 8, 16) if v > cur), 1)
                tool_tap(SEQ_LEN, f"SEQ tool len {nxt}", f"NEW NOTE LEN {nxt}", f"{label}：♪ {cur} → {nxt}")
            raise InjectError(f"{label}：♪ 循环一周没到 {want}")

        def notes_is(text: str, label: str) -> None:
            seq_notes_is(s, text, label)

        def tr_tap(semis: int, hint: str, label: str, late: bool = False) -> None:
            xy = seq_bar_xy(late, SEQ_FIT + (2 if semis > 0 else 1))
            hint_now[0] = hint
            seq_tap(s, xy, rf'TAP {xy[0]},{xy[1]} page=20 -> SEQ {"[+]" if semis > 0 else "-"}12 '
                              rf'hint="{re.escape(hint)}"\r?$', label)

        def quant_tap(q: int, hint: str, label: str) -> None:
            if q == 0:
                tool_tap(SEQ_QUANT, "SEQ tool quant 0", "QUANT OFF", label)
                return
            s.cmd("SEQ NOTES")
            before = s.last.strip()
            tool_tap(SEQ_QUANT, f"SEQ tool quant {q}", f"QUANT {q}: TAP AGAIN TO APPLY", f"{label}（第一下只换标签）")
            s.cmd("SEQ NOTES")
            (s.ok if s.last.strip() == before else s.fail)(f"{label}：第一下不写步")
            tool_tap(SEQ_QUANT, f"SEQ tool quant {q}", hint, f"{label}（同档再点施加一次）")

        def quant_off(label: str) -> None:
            """Q 循环回关；换非 0 档只改标签，绝不施加。"""
            for _ in range(5):
                cur = ui_roll(s)["quant"]
                if cur == 0:
                    return
                nxt = next((v for v in (2, 4, 8, 16) if v > cur), 0)
                if nxt == 0:
                    quant_tap(0, "QUANT OFF", f"{label}：Q {cur} → 关")
                else:
                    xy = seq_tool_xy(SEQ_QUANT)
                    seq_tap(s, xy, rf'TAP {xy[0]},{xy[1]} page=20 -> SEQ tool quant {nxt} '
                                    rf'hint="QUANT {nxt}: TAP AGAIN TO APPLY"\r?$', f"{label}：Q {cur} → {nxt}（归零途中）")
            raise InjectError(f"{label}：Q 循环一周没回到关")

        # ⑧h-1 拖右缘 ⇒ 时值：加 4 步的音 (4,4,60)，从第 4 步的右缘把手区拖 2 格 ⇒ (4,6,60)；♪ 记住 6
        len_to(4, "⑧h-1")
        op_tap(4, 60, 5, "add", "STEP 5 C4 ADD", "⑧h-1 加 4 步的音")
        expect_len(4, 4, 60, "⑧h-1 加音")
        a = roll_cell_xy(R, 7, 60)
        drag((a[0] + 20, a[1]), roll_cell_xy(R, 9, 60), "⑧h-1 拖右缘把手区 2 格")
        expect_len(4, 6, 60, "⑧h-1 拉长后")
        notes_is("SEQ NOTES n=1 (4,6,60)", "⑧h-1 SEQ NOTES == (4,6,60)")
        roll_expect("⑧h-1 拉长后：♪ 记住 6、没有进行中的手势", new_len=6, drag=0, sel=0)
        # ⑧h-2 拖音身 ⇒ 移动：落点 = 起点 + 列差、音高 = 手指所在行（越阈即起手；松手不是点击）
        drag(roll_cell_xy(R, 5, 60), roll_cell_xy(R, 12, 62), "⑧h-2 拖音身 7 格、上 2 行")
        expect_len(11, 6, 62, "⑧h-2 移动后")
        expect_step(4, 0, 0, 2, "⑧h-2 移动后原位（步 5）休止")
        notes_is("SEQ NOTES n=1 (11,6,62)", "⑧h-2 SEQ NOTES == (11,6,62)")
        roll_expect("⑧h-2 移动后：音高光标 = 落点 62、手势已结束", pitch=62, drag=0)
        # ⑧h-3 拖左缘 ⇒ 起点改、终点不变：(11,6,62) 左缘拖 2 格 ⇒ (13,6,62)（终点 18 不变）
        a = roll_cell_xy(R, 11, 62)
        drag((a[0] - 24, a[1]), roll_cell_xy(R, 13, 62), "⑧h-3 拖左缘把手区 2 格")
        expect_len(13, 6, 62, "⑧h-3 起点改后")
        expect_step(11, 0, 0, 2, "⑧h-3 原起点（步 12）休止")
        notes_is("SEQ NOTES n=1 (13,6,62)", "⑧h-3 SEQ NOTES == (13,6,62)")
        # ⑧h-4 预览：latch 的拖动松手不提交——音符画在落点（80% 亮度）、原位不再画；步数据不变
        ui_drag_latch(s, *roll_cell_xy(R, 14, 62), *roll_cell_xy(R, 16, 60), 6, label="⑧h-4 拖音身（latch：松手不提交）")
        R2 = ui_roll(s)
        (s.ok if R2["drag"] == 1 else s.fail)(f"⑧h-4 latch 之后 UI ROLL drag={R2['drag']}（期望 1 = 移动预览留在屏幕上）")
        notes_is("SEQ NOTES n=1 (13,6,62)", "⑧h-4 没有提交：SEQ NOTES 不变")
        img = s.capture("roll-drag")
        s.probe(img, "⑧h-4 预览：音符画在落点 (16,60)、80% 亮度", *roll_cell_xy(R2, 16, 60), C_DIM, tol=16)
        s.probe(img, "⑧h-4 预览：原位 (14,62) 不再画音符（行底）", *roll_cell_xy(R2, 14, 62), C_PANEL, tol=12)
        # ⑧h-5 长按空格 ⇒ 框选立即起手（矩形与音条相交即选）；latch 的框选截屏后再做一次真框选 ⇒ DEL
        tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑧h-5 SEL 开")
        ma, mb = roll_cell_xy(R, 10, 56), roll_cell_xy(R, 14, 62)
        ui_drag_latch(s, *ma, *mb, 6, hold=UI_DRAG_HOLD_MS, label="⑧h-5 长按空格拖出框选矩形（latch）")
        R2 = ui_roll(s)
        (s.ok if R2["drag"] == 5 else s.fail)(f"⑧h-5 框选进行中：UI ROLL drag={R2['drag']}（期望 5）")
        img = s.capture("roll-marquee")
        s.probe(img, "⑧h-5 框选矩形下缘 2px 强调色描边（画在矩形内侧）", ma[0] + 60, ma[1] - 1, C_YELLOW, tol=16)
        s.probe(img, "⑧h-5 框选矩形内 15% 强调色底（白键行 UI_PANEL 上）", mb[0] - 40, mb[1] + 40, (56, 56, 32), tol=14)
        drag(ma, mb, "⑧h-5 长按空格拖出框选矩形 ⇒ 松手提交", hold=UI_DRAG_HOLD_MS)
        roll_expect("⑧h-5 框选松手：(13,6,62) 入选、手势结束", sel=1, sel_mode=1, drag=0)
        notes_is("SEQ NOTES n=1 (13,6,62)", "⑧h-5 框选不写步")
        tool_tap(SEQ_DEL, "SEQ tool del n=1", "DELETED 1 NOTE", "⑧h-5 DEL ⇒ 删框选的音")
        notes_is("SEQ NOTES n=0", "⑧h-5 DEL 后 SEQ NOTES n=0")
        tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑧h-5 SEL 关")
        # ⑧h-5b 选择态的三个手势：从选中的音拖 = 群移；从未选中的音拖 = 先加选再群移；长按选中的音再拖 = 拷贝拖
        len_to(2, "⑧h-5b")
        op_tap(4, 60, 5, "add", "STEP 5 C4 ADD", "⑧h-5b 加音 A (4,2,60)")
        op_tap(10, 55, 11, "add", "STEP 11 G3 ADD", "⑧h-5b 加音 B (10,2,55)")
        tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑧h-5b SEL 开")
        roll_tap(roll_cell_xy(R, 4, 60), 5, 60, "select", 1, 0, "⑧h-5b 点音 A ⇒ 入选")
        roll_tap(roll_cell_xy(R, 10, 55), 11, 55, "select", 2, 0, "⑧h-5b 点音 B ⇒ 入选（sel=2）")
        key(s, SEQ_KEY_ENTER, "down", "SEL MODE: TAP TO SELECT", "⑧h-5b 选择态 ENTER = no-op + 提示")
        key(s, SEQ_KEY_ENTER, "up")
        roll_expect("⑧h-5b ENTER 后两个选择不变", sel=2, sel_mode=1)
        notes_is("SEQ NOTES n=2 (4,2,60) (10,2,55)", "⑧h-5b 选择态 ENTER 不改音符")
        key(s, SEQ_KEY_ENTER, "down", "SEL MODE: TAP TO SELECT", "⑧h-5b 再 ENTER 仍 no-op + 提示")
        key(s, SEQ_KEY_ENTER, "up")
        roll_expect("⑧h-5b 再 ENTER 后选择仍 = 2", sel=2, sel_mode=1)
        # Review Focus #2（LOCAL）：两个选择的群移**保持按下**，用键盘 SEL 层换轨后才松手；release-time 轨守卫不得写新轨。
        R_latched = R
        pattern_clear(s, 1, "⑧h-5b 换轨测试：清 LOCAL 轨 1（工程快照收口还原）")
        # 轨 B 必须有同 (起点, 音高) 的音：无守卫时选择位图会在轨 B 上产生真实群移，而不是空轨零变化。
        seq_apply(s, "STEPWRITE 1 4 1 60 0 0 0 0 0 100", "⑧h-5b 轨 1 预置同坐标音 (4,1,60)（无守卫则松手会移动它）")
        b1 = eng_step(s, 1, 4)
        ui_down(s, *roll_cell_xy(R, 4, 60), label="⑧h-5b 在选中音 A 上按下（不松手）")
        ui_move(s, *roll_cell_xy(R, 6, 62), label="⑧h-5b 保持按下拖两个选择 2 格、上 2 行")
        R2 = ui_roll(s)
        (s.ok if R2["drag"] != 0 and R2["sel"] == 2 else s.fail)(f"⑧h-5b 换轨前群移进行中且选择非空：{R2}")
        # 同批完成换轨与松手，避免 30ms update 先把拖动取消；批内 UI ROLL 证明松手前手势仍在。
        s.cmd_batch(["KEY 0x40 down", "KEY 0x02 down", "KEY 0x02 up", "KEY 0x40 up",
                     "STATE SNAP", "UI ROLL", "SEQ NOTES", "UI UP"])
        s.expect_int(r"selected_track=(\d+)", 1, "⑧h-5b Ctrl+2 在松手前换到轨 1")
        m = re.search(r"UI ROLL [^\n]*sel=(\d+)[^\n]*drag=(\d+)", s.last)
        (s.ok if m is not None and int(m.group(1)) == 2 and int(m.group(2)) != 0 else s.fail)(
            "⑧h-5b UI UP 之前拖动仍在（排除 update-time 取消造成的假通过）")
        notes1 = re.findall(r"^SEQ NOTES n=.*", s.last, re.M)
        (s.ok if len(notes1) == 1 else s.fail)("⑧h-5b 松手前取到轨 1 的 SEQ NOTES")
        s.expect(r"UI UP ok\b", "⑧h-5b 换轨后才松手")
        notes_is(notes1[0].strip() if notes1 else "SEQ NOTES n=missing", "⑧h-5b 松手未写轨 1")
        (s.ok if eng_step(s, 1, 4) == b1 else s.fail)("⑧h-5b 轨 1 的同坐标音逐字段不变（删掉 gesture_end 轨守卫则此条变红）")
        roll_expect("⑧h-5b 松手后拖动与两个选择均清空", drag=0, sel=0)
        time.sleep(UI_TICK_S * 3)
        tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑧h-5b 新轨加删前关 SEL")
        R1 = ui_roll(s)
        ui_scroll(s, 0, R1["sy"], "⑧h-5b 种子触发 FIT 横滚，点按前滚回步 1")
        R1 = ui_roll(s)
        xy1 = roll_cell_xy(R1, 0, 60)
        roll_tap_echo(s, xy1, 1, 60, "add", 0, 0, "⑧h-5b 新轨点空格正常加音", hint="STEP 1 C4 ADD")
        roll_expect_step(s, 1, 0, 1, 60, 0, "⑧h-5b 新轨加音落在轨 1")
        roll_tap_echo(s, xy1, 1, 60, "remove", 0, 0, "⑧h-5b 新轨再点正常删音", hint="STEP 1 C4 DEL")
        roll_expect_step(s, 1, 0, 0, 0, 2, "⑧h-5b 新轨删音后休止")
        select_track(s, SEQ_TRACK)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑧h-5b 回轨 0")
        time.sleep(UI_TICK_S * 3)
        roll_rh_to(s, R_latched["rh"], "⑧h-5b 回轨后恢复行高")
        ui_scroll(s, R_latched["sx"], R_latched["sy"], "⑧h-5b 回轨后恢复进入时的视口")
        R = ui_roll(s)
        notes_is("SEQ NOTES n=2 (4,2,60) (10,2,55)", "⑧h-5b 换轨往返未提交群移")
        tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑧h-5b 回轨后重开 SEL")
        hint_now[0] = None
        roll_tap(roll_cell_xy(R, 4, 60), 5, 60, "select", 1, 0, "⑧h-5b 回轨后重选 A")
        roll_tap(roll_cell_xy(R, 10, 55), 11, 55, "select", 2, 0, "⑧h-5b 回轨后重选 B")
        drag(roll_cell_xy(R, 4, 60), roll_cell_xy(R, 6, 62), "⑧h-5b 从选中的音 A 拖 2 格、上 2 行 ⇒ 群移")
        expect_len(6, 2, 62, "⑧h-5b 群移后 A")
        expect_len(12, 2, 57, "⑧h-5b 群移后 B（与 A 同步换步 / 换高）")
        expect_step(4, 0, 0, 2, "⑧h-5b 群移后 A 的原位休止")
        roll_expect("⑧h-5b 群移后选择跟着音走（仍 2 个）", sel=2, sel_mode=1, drag=0)
        tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑧h-5b SEL 关（加一个未选中的音）")
        op_tap(16, 48, 17, "add", "STEP 17 C3 ADD", "⑧h-5b 加音 C (16,2,48)（未选中）", sel=2)
        tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑧h-5b SEL 开")
        roll_expect("⑧h-5b SEL 关过之后选择保留（仍 2 个）", sel=2)
        drag(roll_cell_xy(R, 16, 48), roll_cell_xy(R, 14, 48), "⑧h-5b 从未选中的音 C 拖 ⇒ 先加选、三个音一起左移 2 格")
        notes_is("SEQ NOTES n=3 (4,2,62) (10,2,57) (14,2,48)", "⑧h-5b 未选中的音入选择后群移")
        roll_expect("⑧h-5b 群移后选择 = 3 个", sel=3)
        a = roll_cell_xy(R, 4, 62)
        ui_drag(s, a[0], a[1], *roll_cell_xy(R, 6, 62), 6, hold=UI_DRAG_HOLD_MS, label="⑧h-5b 长按选中的音再拖 2 格 ⇒ 拷贝拖")
        notes_is("SEQ NOTES n=6 (4,2,62) (6,2,62) (10,2,57) (12,2,57) (14,2,48) (16,2,48)",
                 "⑧h-5b 拷贝拖：原音保留、副本出现在落点")
        roll_expect("⑧h-5b 拷贝拖后选择 = 副本（3 个）", sel=3, drag=0)
        tr_tap(-12, "TRANSPOSE -12: 3 NOTES", "⑧h-5b 选择态 -12 只动副本（选择跟到副本：roll_sel_follow 的拷贝分支）")
        notes_is("SEQ NOTES n=6 (4,2,62) (6,2,50) (10,2,57) (12,2,45) (14,2,48) (16,2,36)",
                 "⑧h-5b 副本下移八度、原音不动 ⇒ 选择确实是副本")
        ui_drag(s, a[0], a[1], a[0], a[1], 1, hold=UI_DRAG_HOLD_MS, label="⑧h-5b 长按选中的音不移动就松手（零位移拷贝拖）")
        notes_is("SEQ NOTES n=6 (4,2,62) (6,2,50) (10,2,57) (12,2,45) (14,2,48) (16,2,36)",
                 "⑧h-5b 零位移的拷贝拖不复制")
        hint_now[0] = "TRANSPOSE -12: 3 NOTES"
        roll_tap(roll_cell_xy(R, 2, 40), 3, 40, "clear", 0, 0, "⑧h-5b 选择态点空格 ⇒ 清选择")
        tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑧h-5b SEL 关")
        pattern_clear(s, SEQ_TRACK, "⑧h-5b 清轨 0")
        notes_is("SEQ NOTES n=0", "⑧h-5b SEQ NOTES n=0")
        # ⑧h-6 Q：换档只改标签，同档再点才施加一次——无选择全轨、有选择只动选中音；选择跟着音走
        len_to(6, "⑧h-6")  # ⑧h-5b 把 ♪ 归到 2；本段的期望按 6 步的音写
        op_tap(5, 60, 6, "add", "STEP 6 C4 ADD", "⑧h-6 加奇数步的音 A (5,6,60)")
        op_tap(17, 55, 18, "add", "STEP 18 G3 ADD", "⑧h-6 加奇数步的音 B (17,6,55)（与 A 不重叠：规范化不截断）")
        quant_off("⑧h-6")  # 入口 Q = 0（⑧a 循环回关）：不施加；空轨上归零也无副作用
        quant_tap(2, "QUANT 2: 2 MOVED", "⑧h-6 Q 0 → 2：无选择 ⇒ 全轨量化到 2 的倍数")
        notes_is("SEQ NOTES n=2 (6,6,60) (18,6,55)", "⑧h-6 全轨量化后")
        expect_len(6, 6, 60, "⑧h-6 A 挪到步 7")
        tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑧h-6 SEL 开")
        roll_tap(roll_cell_xy(R, 6, 60), 7, 60, "select", 1, 0, "⑧h-6 点音 A ⇒ 入选")
        quant_tap(4, "QUANT 4: 1 MOVED", "⑧h-6 Q 2 → 4：有选择 ⇒ 只量化选中的 A")
        notes_is("SEQ NOTES n=2 (8,6,60) (18,6,55)", "⑧h-6 只有 A 挪到 4 的倍数、B 不动")
        roll_expect("⑧h-6 量化后选择跟着音走（仍 1 个）", sel=1)
        quant_tap(8, "QUANT 8", "⑧h-6 Q 4 → 8：A 已在格上 ⇒ 0 MOVED")
        # ⑧h-7 ±12：有选择 ⇒ 只移选中音（整步写）；无选择 ⇒ 图案级 TRANSPOSE
        tr_tap(12, "TRANSPOSE +12: 1 NOTE", "⑧h-7 有选择 +12 ⇒ 只动 A")
        notes_is("SEQ NOTES n=2 (8,6,72) (18,6,55)", "⑧h-7 A 上移八度、B 不动")
        roll_expect("⑧h-7 移调后选择跟着音走", sel=1)
        tr_tap(-12, "TRANSPOSE -12: 1 NOTE", "⑧h-7 有选择 -12 ⇒ 回去")
        notes_is("SEQ NOTES n=2 (8,6,60) (18,6,55)", "⑧h-7 A 回原音高")
        roll_tap(roll_cell_xy(R, 2, 48), 3, 48, "clear", 0, 0, "⑧h-7 选择态点空格 ⇒ 清选择")
        tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑧h-7 SEL 关")
        tr_tap(12, "TRANSPOSE +12: 2 NOTES", "⑧h-7 无选择 +12 ⇒ 全轨（LOCAL：音符表移调整步写——CMD_PATTERN 一次只动半音）")
        notes_is("SEQ NOTES n=2 (8,6,72) (18,6,67)", "⑧h-7 全轨上移八度")
        tr_tap(-12, "TRANSPOSE -12: 2 NOTES", "⑧h-7 无选择 -12 ⇒ 全轨回去")
        notes_is("SEQ NOTES n=2 (8,6,60) (18,6,55)", "⑧h-7 全轨回原音高")
        # ⑧h-8 非选择态空格的拖动 = 容器横滚（不框选、不写步）；滚回 FIT 的几何
        drag(roll_cell_xy(R, 16, 48), roll_cell_xy(R, 2, 48), "⑧h-8 空格上普通拖动 14 格", steps=12)
        R2 = ui_roll(s)
        (s.ok if R2["sx"] > 0 and R2["drag"] == 0 else s.fail)(f"⑧h-8 容器横滚了（{R2}；期望 sx > 0、drag=0）")
        notes_is("SEQ NOTES n=2 (8,6,60) (18,6,55)", "⑧h-8 普通拖动不写步")
        ui_scroll(s, R["sx"], R["sy"], "⑧h-8 滚量归位")
        roll_expect("⑧h-8 滚量归位", sx=R["sx"], sy=R["sy"])
        quant_tap(16, "QUANT 16: 2 MOVED", "⑧h-8 Q 8 → 16：全轨（无选择）到 16")
        quant_tap(0, "QUANT OFF", "⑧h-8 Q 16 → 0（关）")
        notes_is("SEQ NOTES n=2 (16,6,55) (16,6,60)", "⑧h-8 全轨量化到 16")
        (s.ok if ui_roll(s)["quant"] == 0 else s.fail)("⑧h-8 出口 Q = 关（后续段不受 Q 影响）")
        pattern_clear(s, SEQ_TRACK, "⑧h-8 清轨 0")
        notes_is("SEQ NOTES n=0", "⑧h-8 SEQ NOTES n=0")
        time.sleep(UI_TICK_S * 3)

        # ---------- ② LOCAL 鼓格（真值 SEQ DSTEP）----------
        ensure_stopped(s)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "② UI seq（选中轨 0：合成轨）")
        seq_tap(s, seq_hdr_xy(5), rf"TAP {seq_hdr_xy(5)[0]},{seq_hdr_xy(5)[1]} page=20 -> SEQ header step=6\r?$",
                "⑥ 光标定到步 6（表头选中态的帧前提；页内光标跨重建保留）")
        time.sleep(UI_TICK_S * 3)
        img = s.capture("default")
        s.probe(img, "⑥ seq default：LIVE 芯片底色 UI_ACCENT", SEQ_BTN_X0 + 10, SEQ_BAR_Y, C_YELLOW)
        s.probe(img, "⑥ seq default：选中步（6）表头底 UI_PANEL_SEL", SEQ_LANE_W + 5 * SEQ_CW + 6, SEQ_TAB_Y + SEQ_BAR_H + 8,
                C_PANEL_SEL)
        s.probe(img, "⑥ seq default：CLEAR 按钮底 UI_PANEL_HI", SEQ_BTN_X0 + SEQ_BTN_W[0] + SEQ_BAR_GAP + 10, SEQ_BAR_Y, C_PANEL_HI)
        s.probe(img, "⑥ seq default：-12（合成轨，5D-1b 6b 起可用）= UI_PANEL_HI", *seq_bar_xy(False, 4), C_PANEL_HI)
        s.probe(img, "⑥ seq default：步号表头第 1 组底 UI_PANEL（步 1）", SEQ_LANE_W + 6, SEQ_TAB_Y + SEQ_BAR_H + 8, C_PANEL)
        s.probe(img, "⑥ seq default：步号表头第 2 组底 UI_PANEL_HI", SEQ_LANE_W + 4 * SEQ_CW + 6,
                SEQ_TAB_Y + SEQ_BAR_H + 8, C_PANEL_HI)
        s.probe(img, "⑥ seq default：控制条第二行 R+ 之后（提示区之前）的面板底 UI_PANEL", 640, SEQ_TAB_Y + 68 + 20, C_PANEL)
        s.probe(img, "⑥ seq default：卷帘键列角格 UI_PANEL", 8, SEQ_TAB_Y + SEQ_BAR_H + 4, C_PANEL)
        s.probe(img, "⑥ seq default：网格视口顶 = 表头（步号表头第 1 组底）", SEQ_LANE_W + 6, SEQ_TAB_Y + SEQ_BAR_H + 8, C_PANEL)
        select_track(s, SEQ_DRUM_TRACK)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "② UI seq（选中轨 3：鼓轨）")
        len0 = local_len(s, SEQ_DRUM_TRACK)
        st["len0"] = len0
        local0 = local_drum_steps(s)
        st["local0"] = local0
        hi = min(len0, 12)
        (s.ok if len0 >= 8 else s.fail)(f"② 本地鼓轨 LEN={len0}（脚本在步 1..{hi} 内编辑）")
        model = seq_model({"track": SEQ_DRUM_TRACK, "drum": True, "steps": local0, "micro": [0] * 64, "fill": [0] * 64, "locks": []})
        # 工作工程快照在 ⓪b 已开（包住 ⓪b 的种子音符与 ② 的全部本地写；CLEAR 连清鼓轨的锁 / fill——没有逐项
        # 逐项读口，只能整份 LOAD 还原）
        lane15 = 15
        seq_tap(s, seq_hdr_xy(0), rf"TAP {seq_hdr_xy(0)[0]},{seq_hdr_xy(0)[1]} page=20 -> SEQ header step=1\r?$", "② 点表头 ⇒ 选中步 1")
        seq_tap(s, seq_lane_xy(lane15), rf"TAP {seq_lane_xy(lane15)[0]},{seq_lane_xy(lane15)[1]} page=20 -> SEQ lane=16\r?$", "② 点 lane 名 ⇒ 选中 lane 16（BELL）")
        # 物理触摸路径（UI CLICK → LVGL 命中 → names_event_cb → 同一动作函数）：点 lane 15 的名字 ⇒ `UI LANE` = 15
        lx, ly = seq_lane_xy(lane15 - 1)
        s.cmd(f"UI CLICK {lx} {ly}")
        s.expect(rf"^UI CLICK x={lx} y={ly}\r?$", "② UI CLICK 物理触摸路径：点 lane 15 的名字")
        s.cmd("UI LANE")
        s.expect(r"^UI LANE lane=14\r?$", "② UI LANE ⇒ 14（第 15 条 lane RIM）：触摸回调与 TAP 同一动作函数")
        seq_tap(s, seq_lane_xy(lane15), rf"TAP {seq_lane_xy(lane15)[0]},{seq_lane_xy(lane15)[1]} page=20 -> SEQ lane=16\r?$", "② 点回 lane 16（BELL）")
        hint = f"{SEQ_LANES[lane15]} {'ON' if (model['steps'][0]['on'] >> lane15) & 1 else 'OFF'}"
        key(s, SOUND_KEY_LEFT, "down", f"STEP {len0} {hint}", "② ← 在步 1 上环绕到 LEN")
        key(s, SOUND_KEY_LEFT, "up")
        time.sleep(UI_TICK_S * 2)
        key(s, SOUND_KEY_RIGHT, "down", f"STEP 1 {hint}", "② → 从 LEN 环绕回步 1")
        key(s, SOUND_KEY_RIGHT, "up")
        hint0 = f"{'ON' if (model['steps'][0]['on'] >> 0) & 1 else 'OFF'}"
        key(s, SOUND_KEY_DOWN, "down", f"STEP 1 {SEQ_LANES[0]} {hint0}", "② ↓ 在 lane 16 上环绕到 lane 1（KICK）")
        key(s, SOUND_KEY_DOWN, "up")
        key(s, SOUND_KEY_UP, "down", f"STEP 1 {hint}", "② ↑ 环绕回 lane 16（BELL）")
        key(s, SOUND_KEY_UP, "up")
        (s.ok if local_drum_steps(s) == local0 else s.fail)("② 表头 / lane 名 / 四个方向键只动光标：64 步不变")
        cur, cur_lane = seq_grid_edits(s, model, hi, "②", lambda i: local_drum_steps(s)[i], lambda: 0, False)
        time.sleep(UI_TICK_S * 3)
        img = s.capture("drum-grid")
        s.probe(img, "⑥ drum grid：光标格力度 HARD = 轨色（鼓轨橙，不透明）", *seq_cell_xy(cur, cur_lane), C_ORANGE)
        lit = next((i, l) for i in range(hi) for l in range(16)
                   if (model["steps"][i]["on"] >> l) & 1 and model["steps"][i]["lvl"][l] == 0 and (i, l) != (cur, cur_lane))
        s.probe(img, "⑥ drum grid：力度 NORM 格 = 轨色 80%", *seq_cell_xy(*lit), SEQ_C_NORM)
        off = next((i, l) for i in range(hi) for l in range(16) if not (model["steps"][i]["on"] >> l) & 1)
        s.probe(img, "⑥ drum grid：空格 = 组交替底（第 1 组 UI_PANEL）", *seq_cell_xy(*off), C_PANEL)
        s.probe(img, "⑥ drum grid：光标格描边（UI_TEXT，2px，格左缘）", SEQ_LANE_W + SEQ_CW * cur, seq_cell_xy(cur, cur_lane)[1],
                C_TEXT)
        s.probe_region(img, "⑥ drum grid：lane 名列可见（16 个 lane 名的灰字墨量；列须盖在整页宽的网格之上）",
                       (2, SEQ_TAB_Y + SEQ_BAR_H + SEQ_HDR_H, SEQ_LANE_W - 2, 712), C_TEXT_DIM, 16, 1200)

        # LEN 64 ⇒ 普通拖动横滚；x=96 的表头与格命中同一列；FIT 归零
        s.cmd(f"PARAM {P_SLEN} 64")
        s.expect(rf"^PARAM track={SEQ_DRUM_TRACK} id={P_SLEN} value=64 applied=64 ", "② 鼓轨 LEN 64（横滚前提）")
        (s.ok if local_len(s, SEQ_DRUM_TRACK) == 64 else s.fail)("② 本地鼓轨 LEN=64")
        time.sleep(UI_TICK_S * 3)
        ui_drag(s, 1100, 420, 260, 420, 12, label="② 普通拖动（无长按）横滚 840px")
        seq_tap(s, seq_hdr_xy(0), rf"TAP {seq_hdr_xy(0)[0]},{seq_hdr_xy(0)[1]} page=20 -> SEQ header step=(\d+)\r?$", "② 横滚后点 x=96 的表头")
        m = re.search(r"-> SEQ header step=(\d+)\r?$", s.last, re.M)
        n = int(m.group(1)) if m else 0
        (s.ok if n > 1 and (n - 1) * SEQ_CW >= 780 else s.fail)(
            f"② 横滚后 x=96 ⇒ 表头步 {n}（> 1，且滚过 ≥780px：{(n - 1) * SEQ_CW}px）")
        seq_toggle(model, n - 1, 0)
        seq_tap(s, seq_cell_xy(0, 0), rf"TAP {seq_cell_xy(0, 0)[0]},{seq_cell_xy(0, 0)[1]} page=20 -> SEQ drum step={n} lane=1 ",
                "② 同一列的格：命中同一绝对步")
        seq_step_same(s, f"② 滚动偏移下的格命中（步 {n} lane KICK）", model["steps"][n - 1], local_drum_steps(s)[n - 1])
        time.sleep(UI_TICK_S * 2)
        fit = seq_bar_xy(False, SEQ_FIT)
        seq_tap(s, fit, rf'TAP {fit[0]},{fit[1]} page=20 -> SEQ fit hint="FIT"', "② TAP FIT")
        time.sleep(UI_TICK_S * 3)
        seq_tap(s, seq_hdr_xy(0), rf"TAP {seq_hdr_xy(0)[0]},{seq_hdr_xy(0)[1]} page=20 -> SEQ header step=1\r?$", "② FIT 后 x=96 ⇒ 步 1（横滚归零）")
        s.cmd(f"PARAM {P_SLEN} {len0}")
        s.expect(rf"^PARAM track={SEQ_DRUM_TRACK} id={P_SLEN} value={len0} applied={len0} ", f"② 鼓轨 LEN 回 {len0}")

        # CLEAR 两段式：第一次只武装；点格作废；窗口内再点才清 LEN 内全部
        cx = seq_bar_xy(False, SEQ_CLEAR)[0]
        before = local_drum_steps(s)
        n_on = sum(1 for i in range(len0) if before[i]["on"])
        (s.ok if n_on > 0 else s.fail)(f"② CLEAR 前 LEN {len0} 内非空步 {n_on}（有可清内容）")
        seq_tap(s, (cx, SEQ_BAR_Y), rf'TAP {cx},{SEQ_BAR_Y} page=20 -> SEQ clear track=3 hint="CLEAR PATTERN\? TAP AGAIN"',
                "② TAP CLEAR ⇒ 武装")
        (s.ok if local_drum_steps(s) == before else s.fail)("② 第一次点：鼓轨 64 步不变")
        dc, dl = seq_empty_cell(model, 0, hi, "② 点格作废")
        seq_toggle(model, dc, dl)
        dx, dy = seq_cell_xy(dc, dl)
        seq_tap(s, (dx, dy), rf"TAP {dx},{dy} page=20 -> SEQ drum step={dc + 1} lane={dl + 1} bit=1 ", "② 武装后点格：切格（CLEAR 确认作废）")
        seq_tap(s, (cx, SEQ_BAR_Y), rf'TAP {cx},{SEQ_BAR_Y} page=20 -> SEQ clear track=3 hint="CLEAR PATTERN\? TAP AGAIN"',
                "② 再点 CLEAR ⇒ 重新武装（没有清）")
        (s.ok if local_drum_steps(s)[dc]["on"] == model["steps"][dc]["on"] else s.fail)("② 重新武装的一次点：格仍在（没清）")
        seq_tap(s, (cx, SEQ_BAR_Y), rf'TAP {cx},{SEQ_BAR_Y} page=20 -> SEQ clear track=3 cleared hint="PATTERN CLEARED"',
                "② 窗口内再点 ⇒ 清")
        after = local_drum_steps(s)
        cleared = [i + 1 for i in range(len0) if after[i]["on"]]
        (s.ok if not cleared else s.fail)(f"② CLEAR 后 LEN {len0} 内全部步 on=0" + ("" if not cleared else f"（仍有 {cleared[:8]}）"))
        bad = [i + 1 for i in range(len0, 64) if after[i] != before[i]]
        (s.ok if not bad else s.fail)("② CLEAR 只清 LEN 内：LEN 之外的步不变" + ("" if not bad else f" 不符 {bad[:6]}"))
        (s.ok if local_len(s, SEQ_DRUM_TRACK) == len0 else s.fail)(f"② CLEAR 不改 LEN（仍 {len0}）")

        # ---------- ③ COMPANION（FM-1 选鼓轨；真值 = FM-1 直接读数）----------
        st["fm1"] = True
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion valid=1 stale=0", "③ SYNC MODE companion")
        if cap["sel"] != SEQ_DRUM_TRACK:
            sync_device_select(s, SEQ_DRUM_TRACK)
        seq_wait_steps(s, SEQ_DRUM_TRACK, "③")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "③ UI seq")
        pre = fm1_stepdump(s, SEQ_DRUM_TRACK)
        seq_same(s, "③ 入口：FM-1 鼓轨 == 写前捕获", cap["dump"][SEQ_DRUM_TRACK], pre)
        s.cmd("SYNC LIVE")
        dlen = int(re.search(rf"^SYNC LIVE T{SEQ_DRUM_TRACK} step=\d+ len=(\d+)", s.last, re.M).group(1))
        hi_c = min(dlen, 12)
        (s.ok if dlen >= 8 else s.fail)(f"③ FM-1 鼓轨 LEN={dlen}（脚本在步 1..{hi_c} 内编辑）")
        dr = sync_draft(s)
        (s.ok if dr["late"] == 0 and dr["mask"] == 0 else s.fail)(f"③ 入口：Now、无草稿 {dr}")
        ev0 = fm1_events(s)
        st0 = seq_stats(s)
        mc = seq_model(pre)
        seq_grid_edits(s, mc, hi_c, "③", lambda i: fm1_drum_step(s, i), lambda: seq_stats(s)["enqueued"], True)
        st1 = seq_stats(s)
        # 计数是开机累计的（⑨c 的 SYNC FLUSH 会让 dropped / results_fail 各 +256，热复跑不归零）⇒ 断言增量
        (s.ok if st1["coalesced"] == st0["coalesced"] and st1["timed_out"] == st0["timed_out"]
         and st1["dropped"] == st0["dropped"] and st1["fail"] == st0["fail"] else s.fail)(
            f"③ 步写保序不合并、无新增超时 / 丢弃 / 失败回执（增量）：coalesced +{st1['coalesced'] - st0['coalesced']} "
            f"timed_out +{st1['timed_out'] - st0['timed_out']} dropped +{st1['dropped'] - st0['dropped']} "
            f"results_fail +{st1['fail'] - st0['fail']}")
        (s.ok if st1["ok"] - st0["ok"] == st1["enqueued"] - st0["enqueued"] else s.fail)(
            f"③ 每条步写都有成功回执：enqueued +{st1['enqueued'] - st0['enqueued']} results_ok +{st1['ok'] - st0['ok']}")
        now = fm1_stepdump(s, SEQ_DRUM_TRACK)
        seq_same(s, "③ Now 编辑后：FM-1 鼓轨 == 模型", mc, now)
        fm1_steps_equal_source(s, SEQ_DRUM_TRACK, now, "③ Tab5 步数据区", s.ok, s.fail)
        ev1 = fm1_events(s)
        (s.ok if ev1["step_changed"] == ev0["step_changed"] else s.warn)(
            f"③ 自源步写不产生 STEP_CHANGED push（{ev0['step_changed']}→{ev1['step_changed']}）")
        # micro / fill：Now 下经 SEQ APPLY 立即下发（不进草稿）
        n_req = 0
        mi = next((i for i in range(hi_c) if mc["micro"][i] == 0), None)
        if mi is not None:
            seq_apply(s, f"MICRO {SEQ_DRUM_TRACK} {mi} 7", "③ SEQ APPLY MICRO（经状态层：立即下发）")
            got = fm1_stepdump(s, SEQ_DRUM_TRACK)
            (s.ok if got["micro"][mi] == 7 else s.fail)(f"③ FM-1 micro[{mi + 1}]={got['micro'][mi]}（期望 7）")
            (s.ok if seq_extras_row(s, "MICRO")[mi] == 7 else s.fail)("③ Tab5 步数据区 micro == 回执回灌值 7")
            mc["micro"] = got["micro"]
            n_req += 1
        fi = next((i for i in range(hi_c) if mc["fill"][i] == 0), None)
        if fi is not None:
            seq_apply(s, f"FILL {SEQ_DRUM_TRACK} {fi} 2", "③ SEQ APPLY FILL（经状态层：立即下发）")
            got = fm1_stepdump(s, SEQ_DRUM_TRACK)
            (s.ok if got["fill"][fi] == 2 else s.fail)(f"③ FM-1 fill[{fi + 1}]={got['fill'][fi]}（期望 2）")
            (s.ok if seq_extras_row(s, "FILL")[fi] == 2 else s.fail)("③ Tab5 步数据区 fill == 回执回灌值 2")
            mc["fill"] = got["fill"]
            n_req += 1
        stm = seq_stats(s)
        (s.ok if stm["enqueued"] - st1["enqueued"] == n_req and stm["fail"] - st1["fail"] == 0 and sync_draft(s)["mask"] == 0
         else s.fail)(f"③ micro / fill 共 {n_req} 条立即下发、全部回执、不进草稿（enqueued +{stm['enqueued'] - st1['enqueued']}）")
        # PLAY / STOP ⇒ LIVE op 1
        e = seq_stats(s)["enqueued"]
        seq_apply(s, "PLAY", "③ SEQ APPLY PLAY")
        lv = sync_wait(lambda: sync_live(s), lambda l: l["playing"] == 1, 4.0)
        (s.ok if lv["playing"] == 1 else s.fail)(f"③ PLAY ⇒ SYNC LIVE playing={lv['playing']}")
        seq_apply(s, "STOP", "③ SEQ APPLY STOP")
        lv = sync_wait(lambda: sync_live(s), lambda l: l["playing"] == 0, 4.0)
        (s.ok if lv["playing"] == 0 else s.fail)(f"③ STOP ⇒ playing={lv['playing']}")
        stp = seq_stats(s)
        (s.ok if stp["enqueued"] - e == 2 and stp["retried"] == stm["retried"] else s.fail)(
            f"③ PLAY + STOP = 两条 LIVE op 1（enqueued +{stp['enqueued'] - e}，NO_RETRY：retried +{stp['retried'] - stm['retried']}）")
        seq_same(s, "③ 走带往返不改步数据", mc, fm1_stepdump(s, SEQ_DRUM_TRACK))
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "③ 回 SEQ 页")
        seq_same(s, "③ 走带往返不改鼓轨步数据", mc, fm1_stepdump(s, SEQ_DRUM_TRACK))
        for k in range(3):
            seq_same(s, f"③ FM-1 合成轨 T{k} 未变", cap["dump"][k], fm1_stepdump(s, k))

        # ---------- ④ Store：草稿 / SEND / 对话框 ----------
        chip = seq_bar_xy(False, SEQ_LIVE)
        seq_tap(s, chip, rf'TAP {chip[0]},{chip[1]} page=20 -> SEQ mode store hint="STORE: EDITS WAIT FOR SEND"',
                "④ TAP LIVE 芯片 ⇒ Store")
        dr = sync_wait(lambda: sync_draft(s), lambda q: q["late"] == 1, 2.0)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0 else s.fail)(f"④ Now/Late = Late、尚无草稿 {dr}")
        st11 = seq_stats(s)
        draft = seq_model(mc)
        cells = seq_two_empty_cells(draft, 0, hi_c, "④ Store 点格")
        i, lane = cells[0]
        seq_toggle(draft, i, lane)
        x, y = seq_cell_xy(i, lane)
        seq_tap(s, (x, y), rf"TAP {x},{y} page=20 -> SEQ drum step={i + 1} lane={lane + 1} bit=1 CMD_DRUM_STEP_WRITE "
                             rf'mask=0x{draft["steps"][i]["on"]:04X} hint="STEP {i + 1} {re.escape(SEQ_LANES[lane])} ON"',
                "④ Store TAP 空格 ⇒ 开")
        dr = sync_wait(lambda: sync_draft(s), lambda q: q["mask"] == 1 << SEQ_DRUM_TRACK, 2.0)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0x08 and dr["tracks"] == [SEQ_DRUM_TRACK] else s.fail)(
            f"④ 草稿：轨 4 有草稿 {dr}")
        ds = seq_draft_step(s, i)
        (s.ok if all(ds[f] == draft["steps"][i][f] for f in ("on", "lvl", "rat")) else s.fail)(
            f"④ SYNC DRAFT 3 {i}：on={ds['on']:04X}（草稿 = 新值 {draft['steps'][i]['on']:04X}）")
        s.cmd(f"SYNC STEPS {i}")
        s.expect(rf"^SYNC STEPS idx={i} on=0x{mc['steps'][i]['on']:04X} ", "④ Tab5 步数据区仍是设备值（没变）")
        d = fm1_drum_step(s, i)
        (s.ok if d["on"] == mc["steps"][i]["on"] else s.fail)(f"④ FM-1 DRUMSTEP {i} 未变（on={d['on']:04X}）")
        i2, lane2 = cells[1]
        x2, y2 = seq_cell_xy(i2, lane2)
        seq_toggle(draft, i2, lane2)
        seq_tap(s, (x2, y2), rf"-> SEQ drum step={i2 + 1} lane={lane2 + 1} bit=1 ", "④ Store TAP 第二格")
        seq_toggle(draft, i2, lane2)
        seq_tap(s, (x2, y2), rf"-> SEQ drum step={i2 + 1} lane={lane2 + 1} bit=0 ", "④ Store 再点 ⇒ 关（草稿里）")
        seq_toggle(draft, i2, lane2)
        key(s, SEQ_KEY_ENTER, "down", f"STEP {i2 + 1} {SEQ_LANES[lane2]} ON", "④ Store 下键盘 ENTER ⇒ 开")
        key(s, SEQ_KEY_ENTER, "up")
        st13 = seq_stats(s)
        (s.ok if st13["enqueued"] == st11["enqueued"] else s.fail)(
            f"④ Store 下四次草稿编辑不入队：enqueued {st11['enqueued']}→{st13['enqueued']}")
        time.sleep(2.6)   # 等提示（≈2.4 s）过去，状态行回到 `LEN n | drafts 4 | queue n`
        time.sleep(UI_TICK_S * 2)
        img = s.capture("store-draft")
        s.probe(img, "⑥ store draft：芯片底色 UI_ACCENT", chip[0] - 38, SEQ_BAR_Y, C_YELLOW)
        n = count_region(img, (seq_bar_xy(True, SEQ_SEND)[0] - 40, 90, seq_bar_xy(True, SEQ_SEND)[0] + 40, 122), C_PANEL_HI, 16)
        (s.ok if n >= 200 else s.fail)(f"⑥ store draft：SEND 按钮出现（UI_PANEL_HI 像素 {n} ≥200）")
        s.probe_region(img, "⑥ store draft：状态行（`LEN n | drafts 4 | queue n`，UI_TEXT_DIM）", (900, 90, 1264, 122),
                       C_TEXT_DIM, tol=16, min_count=20)
        s.probe(img, "⑥ store draft：网格显示草稿的亮格（轨色 80%）", x2, y2, SEQ_C_NORM)
        st15 = seq_stats(s)
        sx = seq_bar_xy(True, SEQ_SEND)[0]
        seq_tap(s, (sx, SEQ_BAR_Y), rf'TAP {sx},{SEQ_BAR_Y} page=20 -> SEQ send track=3 hint="SEND TRACK 4: SENT"', "④ TAP SEND")
        st16 = seq_stats(s)
        (s.ok if st16["enqueued"] - st15["enqueued"] == 64 and st16["coalesced"] == st15["coalesced"] and st16["queue"] == 0
         else s.fail)(f"④ SEND ⇒ 正好 64 条、不合并：enqueued {st15['enqueued']}→{st16['enqueued']} "
                      f"coalesced {st15['coalesced']}→{st16['coalesced']} queue={st16['queue']}")
        (s.ok if st16["ok"] - st15["ok"] == 64 and st16["fail"] == st15["fail"] else s.fail)(
            f"④ 64 份成功回执：results_ok +{st16['ok'] - st15['ok']} results_fail +{st16['fail'] - st15['fail']}")
        dr = sync_draft(s)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0 else s.fail)(f"④ SEND 后草稿清空、仍在 Store：{dr}")
        sent = fm1_stepdump(s, SEQ_DRUM_TRACK)
        seq_same(s, "④ SEND 后：FM-1 鼓轨 == 草稿", draft, sent)
        fm1_steps_equal_source(s, SEQ_DRUM_TRACK, sent, "④ SEND 后 Tab5 步数据区", s.ok, s.fail)

        def redraft(tag: str, base: dict) -> dict:
            """在 Store 下改两格（草稿）；返回草稿模型。"""
            m_ = seq_model(base)
            for c, l in seq_two_empty_cells(m_, 0, hi_c, tag):
                seq_toggle(m_, c, l)
                xx, yy = seq_cell_xy(c, l)
                seq_tap(s, (xx, yy), rf"TAP {xx},{yy} page=20 -> SEQ drum step={c + 1} lane={l + 1} bit=1 ", f"{tag} TAP (S{c + 1})")
            return m_

        def dialog_open(label: str) -> None:
            seq_tap(s, chip, rf"TAP {chip[0]},{chip[1]} page=20 -> SEQ mode dialog", label)

        m7 = redraft("④c", sent)
        dialog_open("④c TAP STORE 芯片（有草稿）⇒ 弹对话框")
        dr = sync_draft(s)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0x08 else s.fail)(f"④c 仍在 Store、草稿还在：{dr}")
        time.sleep(UI_TICK_S * 3)
        img = s.capture("dialog")
        s.probe(img, "⑥ dialog：面板（UI_PANEL）", 400, SEQ_TAB_Y + SEQ_BAR_H + (SEQ_VIEW_H - 150) // 2 + 138, C_PANEL, tol=8)
        cxy = seq_dlg_xy(SEQ_DLG_CANCEL)
        axy = seq_dlg_xy(SEQ_DLG_SEND_ALL)
        n_can = count_region(img, (cxy[0] - 92, cxy[1] - 22, cxy[0] + 92, cxy[1] + 22), C_YELLOW, 16)
        n_snd = count_region(img, (axy[0] - 92, axy[1] - 22, axy[0] + 92, axy[1] + 22), C_PANEL_HI, 16)
        n_snd_y = count_region(img, (axy[0] - 92, axy[1] - 22, axy[0] + 92, axy[1] + 22), C_YELLOW, 16)
        (s.ok if n_can >= 300 else s.fail)(f"⑥ dialog：焦点在 CANCEL（强调色像素 {n_can} ≥300）")
        (s.ok if n_snd >= 300 and n_snd_y < 50 else s.fail)(
            f"⑥ dialog：SEND ALL 无焦点（UI_PANEL_HI {n_snd} ≥300、强调色 {n_snd_y} <50）")
        st17 = seq_stats(s)
        s.cmd(f"TAP {seq_cell_xy(0, SEQ_KICK)[0]} {seq_cell_xy(0, SEQ_KICK)[1]}")
        s.expect(r"^TAP miss ", "④c 对话框开着：点格 miss（模态）")
        s.cmd(f"TAP {seq_bar_xy(True, SEQ_CLEAR)[0]} {SEQ_BAR_Y}")
        s.expect(r"^TAP miss ", "④c 对话框开着：点 CLEAR miss（模态）")
        # 键盘同样模态（评审 M4）：SEL 1（选轨）/ 空格（PLAY）/ Sym+enter（模式切换）都被吞掉。KEY 回显的 seq=
        # 取决于上一次 KEY 打印之后的提示序号，这里只断言键码与沿，不断言行尾
        def raw_key(code: int, ev: str, label: str) -> None:
            s.cmd(f"KEY 0x{code:02X} {ev}")
            s.expect(rf"^KEY 0x{code:02X} {ev} ", label)

        sel0 = sync_live(s)["sel"]
        for code in (KEY_SEL, KEY_1):
            raw_key(code, "down", f"④c SEL+{KEY_1} down（code 0x{code:02X}）")
        for code in (KEY_1, KEY_SEL):
            raw_key(code, "up", f"④c SEL+1 up（code 0x{code:02X}）")
        raw_key(KEY_SPACE, "down", "④c 空格 down")
        raw_key(KEY_SPACE, "up", "④c 空格 up")
        for code in (KEY_SYM, SEQ_KEY_ENTER):
            raw_key(code, "down", f"④c Sym+enter down（code 0x{code:02X}）")
        for code in (SEQ_KEY_ENTER, KEY_SYM):
            raw_key(code, "up", f"④c Sym+enter up（code 0x{code:02X}）")
        lv_dlg = sync_live(s)
        (s.ok if lv_dlg["sel"] == sel0 and lv_dlg["playing"] == 0 else s.fail)(
            f"④c 模态期间 SEL 1 不选轨、空格不起播：sel {sel0}→{lv_dlg['sel']} playing={lv_dlg['playing']}")
        (s.ok if sync_mode(s)["mode"] == "companion" else s.fail)("④c 模态期间 Sym+enter 不切模式（仍 companion）")
        st18 = seq_stats(s)
        dr = sync_draft(s)
        (s.ok if st18["enqueued"] == st17["enqueued"] and dr["mask"] == 0x08 and dr["late"] == 1 else s.fail)(
            "④c 模态期间（触摸 + 键盘）不入队、草稿不变")
        seq_tap(s, cxy, rf'TAP {cxy[0]},{cxy[1]} page=20 -> SEQ dialog cancel hint="STORE: DRAFTS KEPT"', "④c TAP CANCEL")
        dr = sync_draft(s)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0x08 else s.fail)(f"④c CANCEL 后：仍在 Store、草稿还在 {dr}")
        seq_same(s, "④c FM-1 未变（草稿没发）", sent, fm1_stepdump(s, SEQ_DRUM_TRACK))
        dialog_open("④d 再弹对话框")
        for code, name, txt in ((SOUND_KEY_LEFT, "←", "DISCARD ?"), (SOUND_KEY_LEFT, "←", "SEND ALL ?"),
                                (SOUND_KEY_RIGHT, "→", "DISCARD ?"), (SOUND_KEY_RIGHT, "→", "CANCEL")):
            key(s, code, "down", txt, f"④d {name} ⇒ 焦点 {txt}")
            key(s, code, "up")
        key(s, SEQ_KEY_ENTER, "down", "STORE: DRAFTS KEPT", "④d ENTER ⇒ CANCEL")
        key(s, SEQ_KEY_ENTER, "up")
        dr = sync_draft(s)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0x08 else s.fail)(f"④d 键盘 CANCEL 后：仍在 Store {dr}")

        def loads() -> int:
            s.cmd("SYNC STEPS")
            return int(re.search(r" loads=(\d+)", s.last).group(1))
        loads0 = loads()
        dialog_open("④e 再弹对话框")
        dxy = seq_dlg_xy(SEQ_DLG_DISCARD)
        seq_tap(s, dxy, rf'TAP {dxy[0]},{dxy[1]} page=20 -> SEQ dialog discard hint="DRAFTS DISCARDED"', "④e TAP DISCARD")
        dr = sync_wait(lambda: sync_draft(s), lambda q: q["late"] == 0 and q["mask"] == 0, 2.0)
        (s.ok if dr["late"] == 0 and dr["mask"] == 0 else s.fail)(f"④e DISCARD 后：Now、无草稿 {dr}")
        sync_wait(loads, lambda v: v > loads0, SYNC_RELOAD_S)
        (s.ok if loads() > loads0 else s.fail)(f"④e 丢弃草稿后步数据区整轨重读一次（loads {loads0}→{loads()}）")
        seq_same(s, "④e FM-1 未变（草稿已丢弃）", sent, fm1_stepdump(s, SEQ_DRUM_TRACK))
        live_chip = seq_bar_xy(False, SEQ_LIVE)
        seq_tap(s, live_chip, rf'TAP {live_chip[0]},{live_chip[1]} page=20 -> SEQ mode store hint="STORE: EDITS WAIT FOR SEND"',
                "④f 回 Store")
        m8 = redraft("④f", sent)
        dialog_open("④f 弹对话框")
        st19 = seq_stats(s)
        seq_tap(s, axy, rf'TAP {axy[0]},{axy[1]} page=20 -> SEQ dialog send_all hint="SEND ALL: SENT"', "④f TAP SEND ALL")
        st20 = seq_stats(s)
        dr = sync_draft(s)
        (s.ok if dr["late"] == 0 and dr["mask"] == 0 else s.fail)(f"④f SEND ALL 后：Now、无草稿 {dr}")
        (s.ok if st20["enqueued"] - st19["enqueued"] == 64 and st20["coalesced"] == st19["coalesced"] else s.fail)(
            f"④f SEND ALL ⇒ 正好 64 条（enqueued +{st20['enqueued'] - st19['enqueued']}）")
        seq_same(s, "④f SEND ALL 后：FM-1 鼓轨 == 草稿", m8, fm1_stepdump(s, SEQ_DRUM_TRACK))

        # ---------- ⑤ 拒绝：执行端没有映射的命令（SEQ APPLY STEPEDIT 的 SPAN）----------
        if sync_live(s)["sel"] != 0:
            sync_device_select(s, 0)
        seq_wait_steps(s, 0, "⑤")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑤ UI seq（FM-1 选中合成轨）")
        e = seq_stats(s)["enqueued"]
        s.cmd("FM1 TRACKSTEP 0 0")
        ts0 = s.last
        s.cmd("SEQ APPLY STEPEDIT 0 0 0 0 0 0")
        s.expect(r"^SEQ APPLY STEPEDIT applied=0 seq=\d+ mode=companion ", "⑤ SEQ APPLY STEPEDIT（SPAN：执行端未映射）⇒ applied=0")
        (s.ok if seq_stats(s)["enqueued"] == e else s.fail)(f"⑤ 被拒的命令不入队：enqueued 仍 {e}")
        s.cmd("FM1 TRACKSTEP 0 0")
        (s.ok if s.last == ts0 else s.fail)("⑤ FM-1 TRACKSTEP 0 0 未变")
        s.cmd("UI sound")
        s.expect(r"UI page=sound \(6\)", "⑤ UI sound（看拒绝提示）")
        time.sleep(0.3)
        img = s.capture("sound-rejected")
        n_err = count_region(img, SOUND_HINT_BOX, C_ERROR, 16)
        (s.ok if n_err >= 20 else s.fail)(f"⑤ Sound 页提示行 'NOT AVAILABLE IN COMPANION'（UI_ERROR 像素 {n_err} ≥ 20）")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑤ 回 SEQ 页")

        # ---------- ⑨ COMPANION 卷帘（5D-1b Task 6b；FM-1 选合成轨 0；真值 = FM1 TRACKSTEP 直读 + SYNC STEPS）----------
        # 前提：⑤ 收尾 = COMPANION、Now、FM-1 选中轨 0、SEQ 页。T0 的写前捕获在 ⓪（cap["dump"][0]）；本段改 T0 ⇒
        # st["t0"] 让 ⑦ 收口按捕获还原（fm1_restore_synth，收尾也先还原一次）。
        if sync_live(s)["sel"] != 0:
            sync_device_select(s, 0)
        seq_wait_steps(s, 0, "⑨")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑨ UI seq（FM-1 选中合成轨 0）")
        t0 = cap["dump"][0]
        s.cmd("SYNC LIVE")
        ml = re.search(r"^SYNC LIVE T0 step=\d+ len=(\d+)", s.last, re.M)
        if ml is None:
            raise InjectError(f"⑨ SYNC LIVE 缺 T0 的 LEN：{s.last.strip()[-160:]!r}")
        dlen = int(ml.group(1))
        nm = lambda p: ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")[p % 12] + str(p // 12 - 1)  # noqa: E731
        # 先判 T0 能不能逐字还原（fail-closed），再判 LEN。本段只还原步（fm1_restore_synth；micro / fill / 锁不写回），
        # 而 STEPWRITE 写不回 accent / slide 之外的标志、入口的 PATTERN CLEAR 可能连带清掉 micro / fill / 锁 ⇒
        # 捕获里带这些的 T0 不清。
        cont = [x["idx"] + 1 for x in t0["steps"] if x["flags"] & ~3]
        t0_extras = fm1_dump_extras(t0)
        t0_locked = fm1_dump_locked(t0)
        # LEN 是 FM-1 工作程序的一部分（song 的 section 装载等会把它留在 8）：手势窗口需要步 0..15，
        # 不足 16 时经 console PARAM（执行端 SET）把 T0 LEN 提到 16，记下入口值在 ⑨d / ⑦ 收口写回；
        # 设不上去只 WARN + SKIP 本段（不再 abort 整个 seq 场景）。
        len_need = 16
        len_bumped = False
        if not t0_locked and dlen < len_need:
            if fm1_track_len_set(s, 0, len_need, f"⑨ FM-1 T0 LEN {dlen}→{len_need}"):
                len_bumped = True
                st["t0_len0"] = dlen
                st["t0_len_bumped"] = True
                s.ok(f"⑨ FM-1 T0 LEN {dlen}→{len_need}（卷帘手势窗口；收尾按入口值写回）")
            else:
                s.warn(f"⑨ FM-1 T0 LEN={dlen} 设不到 {len_need}（SYNC LIVE {sync_live(s)['len']}）："
                       "卷帘手势段需要 ≥16 步的窗口——SKIP（不 abort 场景）")
        len_shadow = True
        if len_bumped:
            # 执行端 CLEAR 取影子快照的 `live.len`（不是刚刚 SET 的参数表）：LIVE 是 1 Hz 轮询，
            # 写回执只覆盖 tracks[].params。等 SYNC LIVE 跟上，否则 CLEAR 只清旧 LEN 的步。
            lv_len = sync_wait(lambda: sync_live(s)["len"].get(0), lambda v: v == len_need, 6.0)
            if lv_len != len_need:
                len_shadow = False
                s.warn(f"⑨ FM-1 T0 LEN 设备已是 {len_need}，但 SYNC LIVE 影子仍 {lv_len}（LIVE 轮询未跟上）："
                       "CLEAR 会按影子 LEN 清步——手势段 SKIP（LEN 由 ⑨d / ⑦ 收口写回）")
        st["t0"] = not t0_locked and (dlen >= len_need or len_bumped) and len_shadow
        if st["t0"] or (not t0_locked and dlen < len_need):
            # LEN 写要回 LOCAL 选轨（console PARAM 取本地选中轨），会把页切到 MIXER；下面的手势段用
            # `UI ROLL` / `UI SCROLL` / 工具条都要求 SEQ 页在台前。
            s.cmd("UI seq")
            s.expect(r"UI page=seq \(20\)", "⑨ 回 SEQ 页（LEN 写在 LOCAL 选轨后）")
        if st["t0"]:
            # T0 的既有图案每 3 步一个 4 音和弦（步 0..15），没有可加音的 13 步空窗：先经执行端 CLEAR（64 条空步写，
            # 与页面 CLEAR 同一条命令），手势在空轨上做，收尾 fm1_restore_synth 按写前捕获逐字写回（⑦ 收口再核）。
            seq_apply(s, "PATTERN 0 3 0", "⑨ 经执行端清 FM-1 T0（CMD_PATTERN CLEAR；收尾按捕获还原）")
            sync_wait_queue(s, timeout=30.0)
            time.sleep(0.5)
            d0 = fm1_stepdump(s, 0)
            (s.ok if all(x["n"] == 0 for x in d0["steps"]) else s.fail)(
                f"⑨ CLEAR 后 FM-1 T0 全部休止（非空步 {[x['idx'] + 1 for x in d0['steps'] if x['n']]}）")
            hi_note = 0  # 空轨：无选择的 ±12（设备全轨移调）没有 clamp 风险
            s0, p0, p1 = 0, 48, 52
            s.ser.note(f"⑨ T0 LEN={len_need if len_bumped else dlen}"
                       f"{f'（入口 {dlen}，收尾写回）' if len_bumped else ''}：先 CLEAR，"
                       f"手势窗口 步 {s0 + 1}..{s0 + 13}、音高 {nm(p0)} / {nm(p1)}；带 CONT 标志的步 {cont or '无'}")
            # 几何：让 p1+3 .. p1−7 可见（行高档最粗 44 时一屏 11 行），滚量落定后按 UI ROLL 算格中心
            R0 = ui_roll(s)
            ui_scroll(s, R0["sx"], (127 - (p1 + 3)) * R0["rh"], "⑨ 竖滚到手势窗口")
            R = ui_roll(s)
            cx, cy = roll_cell_xy(R, s0, p0)
            (s.ok if SEQ_TAB_Y + SEQ_BAR_H + SEQ_HDR_H <= cy and roll_cell_xy(R, s0, p1)[1] <= 720 else s.fail)(
                f"⑨ 窗口的两个音高都在视口内（{R}；({s0},{nm(p0)}) 屏幕坐标 ({cx},{cy})）")
            if R["sel_mode"] or R["sel"]:
                if not R["sel_mode"]:
                    tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑨ 归一：SEL 开（清残留选择）")
                hint_now[0] = None
                roll_tap(roll_cell_xy(R, s0, p0), s0 + 1, p0, "clear", 0, 0, "⑨ 归一：选择态点空格 ⇒ 清选择")
                tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑨ 归一：SEL 关")

            def dev(idx: int) -> dict:
                return fm1_trackstep(s, 0, idx)

            def dev_note(start: int, ln: int, pitch: int, label: str) -> None:
                """FM-1 直读：start..start+ln−1 = NOTE + (ln−1)×TIE、音后一步休止；Tab5 步数据区（SYNC STEPS）== 设备。"""
                for k in range(ln):
                    d = dev(start + k)
                    (s.ok if d["n"] == (1 if k == 0 else 0) and d["time"] == (0 if k == 0 else 1)
                     and d["note"][0] == (pitch if k == 0 else 0) else s.fail)(
                        f"{label}：FM1 TRACKSTEP {start + k + 1} n={d['n']} note0={d['note'][0]} time={d['time']}"
                        f"（期望 n={1 if k == 0 else 0} note0={pitch if k == 0 else 0} time={0 if k == 0 else 1}）")
                d = dev(start + ln)
                (s.ok if d["n"] == 0 and d["time"] == 2 else s.fail)(
                    f"{label}：音后一步（{start + ln + 1}）休止（n={d['n']} time={d['time']}）")
                src = sync_step(s, start)
                (s.ok if src["n"] == 1 and src["note"][0] == pitch else s.fail)(
                    f"{label}：Tab5 步数据区 SYNC STEPS {start} == 设备（n={src['n']} note0={src['note'][0]}）")

            def settled(label: str) -> None:
                sync_wait_queue(s, timeout=15.0)
                time.sleep(UI_TICK_S * 3)

            def enq() -> int:
                s.cmd("SYNC STATS")
                return int(re.search(r"enqueued=(\d+)", s.last).group(1))

            s.cmd("SYNC STATS")
            fail0 = int(re.search(r"results_fail=(\d+)", s.last).group(1))
            to0 = int(re.search(r"timed_out=(\d+)", s.last).group(1))  # 开机累计：⑨ 只断言增量

            # ⑨a Now：同一串手势——点加 / 拖右缘 / 拖音身 / 拖左缘，每一步都是一条整步写 ⇒ 立即下发 ⇒ FM-1 直读
            len_to(2, "⑨a")
            e0 = enq()
            op_tap(s0, p0, s0 + 1, "add", f"STEP {s0 + 1} {nm(p0)} ADD", "⑨a Now 点空格 ⇒ 加 2 步的音")
            settled("⑨a")
            dev_note(s0, 2, p0, "⑨a 加音")
            (s.ok if enq() - e0 >= 2 else s.fail)(f"⑨a 加音 ⇒ 下发 ≥2 条步写（enqueued +{enq() - e0}）")
            a = roll_cell_xy(R, s0 + 1, p0)
            ui_drag(s, a[0] + 20, a[1], *roll_cell_xy(R, s0 + 2, p0), 6, label="⑨a 拖右缘 1 格 ⇒ 时值 2 → 3")
            settled("⑨a")
            dev_note(s0, 3, p0, "⑨a 拉长后")
            ui_drag(s, *roll_cell_xy(R, s0 + 1, p0), *roll_cell_xy(R, s0 + 4, p1), 6, label="⑨a 拖音身 ⇒ 移到 3 格后、上 4 行")
            settled("⑨a")
            dev_note(s0 + 3, 3, p1, "⑨a 移动后")
            d = dev(s0)
            (s.ok if d["n"] == 0 and d["time"] == 2 else s.fail)(f"⑨a 移动后原位（步 {s0 + 1}）在 FM-1 上休止（n={d['n']}）")
            a = roll_cell_xy(R, s0 + 3, p1)
            ui_drag(s, a[0] - 24, a[1], *roll_cell_xy(R, s0 + 4, p1), 6, label="⑨a 拖左缘 1 格 ⇒ 起点改、终点不变")
            settled("⑨a")
            dev_note(s0 + 4, 3, p1, "⑨a 起点改后")
            st9 = seq_stats(s)
            (s.ok if st9["fail"] - fail0 == 0 and st9["timed_out"] - to0 == 0 else s.fail)(
                f"⑨a Now 的卷帘写全部成功回执：results_fail +{st9['fail'] - fail0}、timed_out +{st9['timed_out'] - to0}")
            # ±12：有选择 ⇒ 选中音走整步写；没有选择 ⇒ 图案级 TRANSPOSE（12 条每半音的 LIVE op 8，设备全轨移调）
            tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑨a SEL 开")
            roll_tap(roll_cell_xy(R, s0 + 4, p1), s0 + 5, p1, "select", 1, 0, "⑨a 点音 ⇒ 入选")
            tr_tap(12, "TRANSPOSE +12: 1 NOTE", "⑨a 有选择 +12（整步写）")
            settled("⑨a")
            dev_note(s0 + 4, 3, p1 + 12, "⑨a 选中音上移八度")
            roll_expect("⑨a 移调后选择跟着音走", sel=1)
            tr_tap(-12, "TRANSPOSE -12: 1 NOTE", "⑨a 有选择 -12（整步写）")
            settled("⑨a")
            dev_note(s0 + 4, 3, p1, "⑨a 选中音回原音高")
            hint_now[0] = "TRANSPOSE -12: 1 NOTE"  # 邮箱里还是上一条的提示：回显照带
            roll_tap(roll_cell_xy(R, s0, p0), s0 + 1, p0, "clear", 0, 0, "⑨a 选择态点空格 ⇒ 清选择")
            tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑨a SEL 关")
            if not cont and hi_note <= 114:
                # 计数窗口隔离同 sync ⑩h：op 8 的 RELOAD 会驱动一组 SONG 刷新设备读，基线只等
                # 队列空不够（实测 +16 = 12 条 + 刷新组 LIST/GET）。`sync_hold_count` 把
                # `HOLD on → TAP → STATS → HOLD off` 压进一次批写：窗口只含本组，且 HOLD 只持续
                # 几毫秒，组内后续 op 8 的 RELOAD 仍在 300ms 自源信用窗内（不会被当外源整载）。
                xy12 = seq_bar_xy(False, SEQ_FIT + 2)
                hint12 = "TRANSPOSE +12"
                hint_now[0] = hint12
                base, got = sync_hold_count(
                    s, f"TAP {xy12[0]} {xy12[1]}",
                    rf'TAP {xy12[0]},{xy12[1]} page=20 -> SEQ [+]12 hint="{re.escape(hint12)}"\r?$',
                    "⑨a 无选择 +12 ⇒ CMD_PATTERN TRANSPOSE")
                (s.ok if got - base["enqueued"] == 12 else s.fail)(
                    f"⑨a 无选择 +12 ⇒ 正好 12 条 LIVE op（enqueued {base['enqueued']}→{got}）")
                settled("⑨a")
                dev_note(s0 + 4, 3, p1 + 12, "⑨a 设备全轨上移八度")
                tr_tap(-12, "TRANSPOSE -12", "⑨a 无选择 -12 ⇒ 全轨回去")
                settled("⑨a")
                dev_note(s0 + 4, 3, p1, "⑨a 设备全轨回原音高")
            else:
                s.warn(f"⑨a 无选择的 ±12（设备全轨移调）未跑：T0 有 CONT 标志的步 {cont or '无'} 或最高音 {hi_note} > 114"
                       "（clamp 不可逆）——无选择的 ±12 由 ⑧h 的 LOCAL 段覆盖")
            # ⑨a2 选择态的三个手势（COMPANION-Now，真值 = FM-1 直读）：群移 / 从未选中的音拖 = 先加选再群移 / 拷贝拖（选择 = 副本）
            # 起点：⑨a 的 ±12 之后轨上只有 N = (s0+4, 3, p1)。记 pA = p1−1、pM = p0−4、pK = p0+2。
            pA, pM, pK = p1 - 1, p0 - 4, p0 + 2

            def dev_is(idx: int, n: int, note0: int, time: int, label: str) -> None:
                d = dev(idx)
                (s.ok if (d["n"], d["note"][0], d["time"]) == (n, note0, time) else s.fail)(
                    f"{label}：FM1 TRACKSTEP {idx + 1} n={d['n']} note0={d['note'][0]} time={d['time']}"
                    f"（期望 n={n} note0={note0} time={time}）")

            op_tap(s0 + 12, pM, s0 + 13, "add", f"STEP {s0 + 13} {nm(pM)} ADD", "⑨a2 加音 M")
            settled("⑨a2")
            dev_note(s0 + 12, 3, pM, "⑨a2 加音 M")
            # 几何按设备实读重算（不能拿种子常量反推）：⑨ 的滚动窗口只保证 p1+3..p1−7 可见，pM = p0−4 的底边在视口外
            # 半行 ⇒ 点它会触发「音高光标行滚进视口」（sy 3168→3652），此后用旧 R 算的坐标全部落空。种音后 `SEQ NOTES`
            # 就是固件的音符表，FIT 的 rh / 滚量只能由它决定；镜像与设备不一致照样 FAIL（不绕过）。
            notes_dev = seq_notes_list(s)
            (s.ok if sorted(notes_dev) == sorted([(s0 + 4, 3, p1), (s0 + 12, 3, pM)]) else s.fail)(
                f"⑨a2 播种后 SEQ NOTES == N/M（设备读回 {notes_dev}）")
            seq_tap(s, fit, rf'TAP {fit[0]},{fit[1]} page=20 -> SEQ fit hint="FIT"', "⑨a2 TAP FIT（按设备读回的音符表）")
            time.sleep(UI_TICK_S * 3)
            rh_f, sx_f, sy_f = roll_fit(notes_dev)
            sx_f = min(sx_f, max(0, SEQ_LANE_W + dlen * SEQ_CW - UI_INJECT_W))
            R = ui_roll(s)
            (s.ok if (R["rh"], R["sx"], R["sy"]) == (rh_f, sx_f, sy_f) else s.fail)(
                f"⑨a2 FIT 几何 == roll_fit 镜像（设备音符表 {notes_dev}）：UI ROLL {R}（期望 rh={rh_f} scroll=({sx_f},{sy_f})）")
            tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑨a2 SEL 开")
            hint_now[0] = "SEL MODE ON"  # 邮箱里是上一条工具条的提示：回显照带
            roll_tap(roll_cell_xy(R, s0 + 4, p1), s0 + 5, p1, "select", 1, 0, "⑨a2 点音 N ⇒ 入选")
            roll_tap(roll_cell_xy(R, s0 + 12, pM), s0 + 13, pM, "select", 2, 0, "⑨a2 点音 M ⇒ 入选（sel=2）")
            # Review Focus #2（COMPANION）：轨 1 预置与 N 同 (起点, 音高) 的音，保持按下换轨后才松手；
            # 无守卫时全局选择位图会在轨 1 上产生真实群移。轨 1 的步与 extras 在下方及 finally 都按捕获还原。
            R_latched = R
            s.cmd("SYNC LIVE")
            len1 = re.search(r"^SYNC LIVE T1 step=\d+ len=(\d+)", s.last, re.M)
            if len1 is None or int(len1.group(1)) <= s0 + 4:
                raise InjectError(f"⑨a2 轨 1 LEN 不能容纳同坐标种子步 {s0 + 5}：{s.last.strip()[-160:]!r}")
            st["t1"] = True
            seq_apply(s, f"STEPWRITE 1 {s0 + 4} 1 {p1} 0 0 0 0 0 100",
                      "⑨a2 轨 1 预置与 N 同坐标音（无守卫则松手会移动它）")
            sync_wait_queue(s, timeout=15.0)
            b1 = fm1_trackstep(s, 1, s0 + 4)
            (s.ok if b1["n"] == 1 and b1["note"][0] == p1 and b1["time"] == 0 else s.fail)(
                f"⑨a2 轨 1 种子已落到 FM-1（n={b1['n']} note0={b1['note'][0]} time={b1['time']}）")
            ui_down(s, *roll_cell_xy(R, s0 + 4, p1), label="⑨a2 在选中音 N 上按下（不松手）")
            ui_move(s, *roll_cell_xy(R, s0 + 3, pA), label="⑨a2 保持按下群移 1 步、下 1 行")
            R2 = ui_roll(s)
            (s.ok if R2["drag"] != 0 and R2["sel"] == 2 else s.fail)(f"⑨a2 换轨前群移 + 两个选择确实在：{R2}")
            # 选轨的乐观更新立即改 live.sel；同批自证并在 update 取消前松手。
            s.cmd_batch(["KEY 0x40 down", "KEY 0x02 down", "KEY 0x02 up", "KEY 0x40 up",
                         "SYNC LIVE", "UI ROLL", "UI UP"])
            s.expect_int(r"^SYNC LIVE .*? sel=(\d+)", 1, "⑨a2 Ctrl+2 在松手前换到设备轨 1")
            m = re.search(r"UI ROLL [^\n]*sel=(\d+)[^\n]*drag=(\d+)", s.last)
            (s.ok if m is not None and int(m.group(1)) == 2 and int(m.group(2)) != 0 else s.fail)(
                "⑨a2 UI UP 之前拖动仍在（排除 update-time 取消造成的假通过）")
            s.expect(r"UI UP ok\b", "⑨a2 换轨后才松手")
            (s.ok if fm1_trackstep(s, 1, s0 + 4) == b1 else s.fail)(
                "⑨a2 轨 1 的同坐标音逐字段不变（删掉 gesture_end 轨守卫则此条变红）")
            roll_expect("⑨a2 松手后 drag=0 sel=0", drag=0, sel=0)
            seq_wait_steps(s, 1, "⑨a2 换轨后装载")
            s.cmd("UI seq")
            s.expect(r"UI page=seq \(20\)", "⑨a2 UI seq（设备选中轨 1）")
            time.sleep(UI_TICK_S * 3)
            tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑨a2 新轨加删前关 SEL")
            rest1 = next((i for i, st in enumerate(cap["dump"][1]["steps"])
                          if i != s0 + 4 and st["n"] == 0 and st["time"] == 2), None)
            if rest1 is None:
                s.warn("⑨a2 新轨点按：轨 1 没有空步——SKIP")
            else:
                R1 = ui_roll(s)
                ui_scroll(s, R1["sx"], (127 - 64) * R1["rh"], "⑨a2 轨 1 滚到 C4 可见")
                R1 = ui_roll(s)
                xy1 = roll_cell_xy(R1, rest1, 60)
                roll_tap_echo(s, xy1, rest1 + 1, 60, "add", 0, 0, "⑨a2 新设备轨点按正常加音",
                              hint=f"STEP {rest1 + 1} C4 ADD")
                settled("⑨a2 新轨加音")
                (s.ok if fm1_trackstep(s, 1, rest1)["n"] == 1 else s.fail)("⑨a2 新轨加音到达 FM-1 轨 1")
                roll_tap_echo(s, xy1, rest1 + 1, 60, "remove", 0, 0, "⑨a2 新轨再点正常删音",
                              hint=f"STEP {rest1 + 1} C4 DEL")
                settled("⑨a2 新轨删音")
                (s.ok if fm1_trackstep(s, 1, rest1) == cap["dump"][1]["steps"][rest1] else s.fail)(
                    "⑨a2 新轨删音后回到捕获步")
            bad1 = fm1_restore_synth(s, 1, cap["dump"][1], "⑨a2")
            (s.ok if not bad1 else s.fail)("⑨a2 FM-1 轨 1 步 == 写前捕获" + ("" if not bad1 else f" 不符 {bad1[:6]}"))
            bad1 = fm1_restore_extras(s, 1, cap["dump"][1], "⑨a2")
            (s.ok if not bad1 else s.fail)("⑨a2 FM-1 轨 1 extras == 写前捕获" + ("" if not bad1 else f" 不符 {bad1[:6]}"))
            sync_device_select(s, 0)
            seq_wait_steps(s, 0, "⑨a2 release 测试后回轨 0")
            s.cmd("UI seq")
            s.expect(r"UI page=seq \(20\)", "⑨a2 回设备选中轨 0")
            time.sleep(UI_TICK_S * 3)
            roll_rh_to(s, R_latched["rh"], "⑨a2 回轨后恢复行高")
            ui_scroll(s, R_latched["sx"], R_latched["sy"], "⑨a2 回轨后恢复进入时的视口")
            R = ui_roll(s)
            dev_note(s0 + 4, 3, p1, "⑨a2 换轨往返未提交群移")
            tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑨a2 回轨后重开 SEL")
            hint_now[0] = None
            roll_tap(roll_cell_xy(R, s0 + 4, p1), s0 + 5, p1, "select", 1, 0, "⑨a2 回轨后重选 N")
            roll_tap(roll_cell_xy(R, s0 + 12, pM), s0 + 13, pM, "select", 2, 0, "⑨a2 回轨后重选 M")
            ui_drag(s, *roll_cell_xy(R, s0 + 4, p1), *roll_cell_xy(R, s0 + 3, pA), 6, label="⑨a2 从选中的音 N 拖 ⇒ 群移 1 步、下 1 行")
            settled("⑨a2")
            dev_note(s0 + 3, 3, pA, "⑨a2 群移后 N")
            dev_note(s0 + 11, 3, pM - 1, "⑨a2 群移后 M（与 N 同步换步 / 换高）")
            dev_is(s0 + 6, 0, 0, 2, "⑨a2 群移后 N 的终点之后（步 7）休止")  # N′ 占 4..6、M′ 占 12..14：原位被自己盖住
            roll_expect("⑨a2 群移后选择跟着音走（仍 2 个）", sel=2, sel_mode=1, drag=0)
            tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑨a2 SEL 关（加一个未选中的音）")
            op_tap(s0 + 8, pK, s0 + 9, "add", f"STEP {s0 + 9} {nm(pK)} ADD", "⑨a2 加音 K（未选中）", sel=2)
            settled("⑨a2")
            tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑨a2 SEL 开")
            hint_now[0] = "SEL MODE ON"
            ui_drag(s, *roll_cell_xy(R, s0 + 8, pK), *roll_cell_xy(R, s0 + 7, pK), 6, label="⑨a2 从未选中的音 K 拖 ⇒ 先加选、三个音一起左移")
            settled("⑨a2")
            dev_note(s0 + 2, 3, pA, "⑨a2 未选中的音入选择后群移：N")
            for k in range(3):  # K 占 8..10，紧挨 M′（11）：只查自己的三步
                dev_is(s0 + 7 + k, 1 if k == 0 else 0, pK if k == 0 else 0, 0 if k == 0 else 1, f"⑨a2 未选中的音入选择后群移：K（步 {s0 + 8 + k}）")
            dev_note(s0 + 10, 3, pM - 1, "⑨a2 未选中的音入选择后群移：M")
            roll_expect("⑨a2 群移后选择 = 3 个", sel=3)
            a = roll_cell_xy(R, s0 + 2, pA)
            ui_drag(s, a[0], a[1], *roll_cell_xy(R, s0 + 4, pA), 6, hold=UI_DRAG_HOLD_MS, label="⑨a2 长按选中的音再拖 2 格 ⇒ 拷贝拖")
            settled("⑨a2")
            # 规范化：原音被自己 2 格后的副本截到 2 步（N′ 2..3、K′ 7..8、M′ 10..11），副本 3 步（4..6、9..11、12..14）
            for idx, n, nt, tm in ((2, 1, pA, 0), (3, 0, 0, 1), (4, 1, pA, 0), (5, 0, 0, 1), (6, 0, 0, 1),
                                   (7, 1, pK, 0), (8, 0, 0, 1), (9, 1, pK, 0), (10, 1, pM - 1, 0), (11, 0, 0, 1),
                                   (12, 1, pM - 1, 0), (13, 0, 0, 1), (14, 0, 0, 1), (15, 0, 0, 2)):
                dev_is(s0 + idx, n, nt, tm, f"⑨a2 拷贝拖后（步 {s0 + idx + 1}）")
            roll_expect("⑨a2 拷贝拖后选择 = 副本（3 个）", sel=3, drag=0)
            tr_tap(12, "TRANSPOSE +12: 3 NOTES", "⑨a2 选择态 +12 只动副本（选择跟到副本）")
            settled("⑨a2")
            for idx, pitch in ((4, pA + 12), (9, pK + 12), (12, pM - 1 + 12)):
                dev_is(s0 + idx, 1, pitch, 0, f"⑨a2 副本上移八度（步 {s0 + idx + 1}）")
            for idx, pitch in ((2, pA), (7, pK), (10, pM - 1)):
                dev_is(s0 + idx, 1, pitch, 0, f"⑨a2 原音不动（步 {s0 + idx + 1}）")
            tr_tap(-12, "TRANSPOSE -12: 3 NOTES", "⑨a2 选择态 -12 回去")
            settled("⑨a2")
            dev_is(s0 + 4, 1, pA, 0, "⑨a2 -12 后副本回原音高")
            # 零位移的拷贝拖不复制：前后 `FM1 STEPDUMP 0` 逐项一致（64 步 + micro / fill / 锁），不只看步 16
            before = fm1_stepdump(s, 0)
            ui_drag(s, a[0], a[1], a[0], a[1], 1, hold=UI_DRAG_HOLD_MS, label="⑨a2 长按选中的音不移动就松手（零位移拷贝拖）")
            time.sleep(UI_TICK_S * 3)
            sync_wait_queue(s, timeout=10.0)
            bad = fm1_stepdump_diff(before, fm1_stepdump(s, 0))
            (s.ok if not bad else s.fail)("⑨a2 零位移的拷贝拖不复制（前后 FM1 STEPDUMP 0 逐项一致）"
                                          + ("" if not bad else f" 不符 {bad[:6]}"))
            # 收尾：清选择、SEL 关、清轨——⑨b 从空窗开始
            hint_now[0] = "TRANSPOSE -12: 3 NOTES"
            roll_tap(roll_cell_xy(R, s0, p0), s0 + 1, p0, "clear", 0, 0, "⑨a2 清选择")
            tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑨a2 SEL 关")
            seq_apply(s, "PATTERN 0 3 0", "⑨a2 再清 FM-1 T0（⑨b 从空窗开始）")
            sync_wait_queue(s, timeout=30.0)
            time.sleep(0.5)
            d0 = fm1_stepdump(s, 0)
            (s.ok if all(x["n"] == 0 for x in d0["steps"]) else s.fail)("⑨a2 再清后 FM-1 T0 全部休止")
            # ⑨b Store：点格 / 拖动只进草稿（FM-1 不变、不入队、SYNC DRAFT = 新值）⇒ SEND ⇒ 设备 == 草稿；±12 进草稿后丢弃
            chip = seq_bar_xy(False, SEQ_LIVE)
            seq_tap(s, chip, rf'TAP {chip[0]},{chip[1]} page=20 -> SEQ mode store hint="STORE: EDITS WAIT FOR SEND"', "⑨b TAP LIVE 芯片 ⇒ Store")
            sync_wait(lambda: sync_draft(s), lambda q: q["late"] == 1, 2.0)
            e0 = enq()
            op_tap(s0 + 9, p0, s0 + 10, "add", f"STEP {s0 + 10} {nm(p0)} ADD", "⑨b Store 点空格 ⇒ 只进草稿")
            d = dev(s0 + 9)
            (s.ok if d["n"] == 0 else s.fail)(f"⑨b 草稿的音没下发：FM1 TRACKSTEP {s0 + 10} 仍休止（n={d['n']}）")
            s.cmd(f"SYNC DRAFT 0 {s0 + 9}")
            ds = step_fields_line(s.last, "SYNC DRAFT ")
            (s.ok if ds["n"] == 1 and ds["note"][0] == p0 else s.fail)(f"⑨b SYNC DRAFT 0 {s0 + 9} = 草稿里的音（n={ds['n']} note0={ds['note'][0]}）")
            dr = sync_draft(s)
            (s.ok if dr["late"] == 1 and dr["mask"] & 1 else s.fail)(f"⑨b 草稿位图含轨 1（T0）{dr}")
            (s.ok if enq() == e0 else s.fail)(f"⑨b Store 的点按不入队（enqueued {e0} → {enq()}）")
            ui_drag(s, *roll_cell_xy(R, s0 + 9, p0), *roll_cell_xy(R, s0 + 10, p0), 6, label="⑨b Store 拖音身 1 格 ⇒ 只进草稿")
            time.sleep(UI_TICK_S * 3)
            s.cmd(f"SYNC DRAFT 0 {s0 + 10}")
            ds = step_fields_line(s.last, "SYNC DRAFT ")
            (s.ok if ds["n"] == 1 and ds["note"][0] == p0 else s.fail)(f"⑨b 拖动后草稿的音在步 {s0 + 11}（n={ds['n']} note0={ds['note'][0]}）")
            d = dev(s0 + 10)
            (s.ok if d["n"] == 0 and enq() == e0 else s.fail)(f"⑨b 拖动没下发：FM1 TRACKSTEP {s0 + 11} 仍休止（n={d['n']}）、enqueued {enq()}")
            send = seq_bar_xy(True, SEQ_SEND)
            seq_tap(s, send, rf'TAP {send[0]},{send[1]} page=20 -> SEQ send track=0 hint="SEND TRACK 1: SENT"', "⑨b SEND")
            sync_wait_queue(s, timeout=30.0)
            time.sleep(0.5)
            dev_note(s0 + 10, 3, p0, "⑨b SEND 后设备 == 草稿")
            (s.ok if not sync_draft(s)["mask"] else s.fail)("⑨b SEND 后草稿清空")
            chip = seq_bar_xy(True, SEQ_LIVE)
            seq_tap(s, chip, rf'TAP {chip[0]},{chip[1]} page=20 -> SEQ mode live hint="LIVE: EDITS SENT NOW"', "⑨b 回 Now")
            chip = seq_bar_xy(False, SEQ_LIVE)
            seq_tap(s, chip, rf'TAP {chip[0]},{chip[1]} page=20 -> SEQ mode store hint="STORE: EDITS WAIT FOR SEND"', "⑨b 再进 Store（±12 进草稿）")
            sync_wait(lambda: sync_draft(s), lambda q: q["late"] == 1, 2.0)
            e0 = enq()
            xy = seq_bar_xy(True, SEQ_FIT + 2)
            seq_tap(s, xy, rf'TAP {xy[0]},{xy[1]} page=20 -> SEQ \+12 hint="TRANSPOSE \+12: \d+ NOTES?"', "⑨b Store 下无选择 +12 ⇒ 全轨进草稿")
            time.sleep(UI_TICK_S * 3)
            s.cmd(f"SYNC DRAFT 0 {s0 + 10}")
            ds = step_fields_line(s.last, "SYNC DRAFT ")
            (s.ok if ds["n"] == 1 and ds["note"][0] == p0 + 12 else s.fail)(f"⑨b 草稿里的音上移八度（note0={ds['note'][0]}，期望 {p0 + 12}）")
            d = dev(s0 + 10)
            (s.ok if d["n"] == 1 and d["note"][0] == p0 and enq() == e0 else s.fail)(
                f"⑨b 草稿的移调没下发：FM1 TRACKSTEP {s0 + 11} note0={d['note'][0]}（期望 {p0}）、enqueued {enq()}（期望 {e0}）")
            op_tap(s0 + 2, p0, s0 + 3, "add", f"STEP {s0 + 3} {nm(p0)} ADD", "⑨b 再加一个草稿音（选择清理用例）")
            R = ui_roll(s)
            ui_scroll(s, R["sx"], (2 * 127 - (p0 + 12) - p0 + 1) * R["rh"] // 2 - ROLL_BODY_H // 2,
                      "⑨b 两个草稿音都居进视口")
            R = ui_roll(s)
            tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑨b SEL 开（造非空选择）")
            hint_now[0] = None
            roll_tap(roll_cell_xy(R, s0 + 10, p0 + 12), s0 + 11, p0 + 12, "select", 1, 0, "⑨b 选草稿音 A")
            roll_tap(roll_cell_xy(R, s0 + 2, p0), s0 + 3, p0, "select", 2, 0, "⑨b 选草稿音 B（sel=2）")
            ui_drag_latch(s, *roll_cell_xy(R, s0 + 10, p0 + 12), *roll_cell_xy(R, s0 + 11, p0 + 12), 6,
                          label="⑨b 两个草稿选择的 latch 群移（随后 DISCARD）")
            R2 = ui_roll(s)
            (s.ok if R2["drag"] != 0 and R2["sel"] == 2 else s.fail)(f"⑨b 丢弃前拖动预览与两个选择确实留着：{R2}")
            seq_apply(s, "MODE 2", "⑨b 丢弃草稿回 Now（同时作废 latch 拖动）")
            sync_wait_queue(s, timeout=10.0)
            time.sleep(0.5)
            dev_note(s0 + 10, 3, p0, "⑨b 丢弃草稿后步数据区 == 设备")
            roll_expect("⑨b 草稿丢弃后 latch 拖动与两个选择均清空", drag=0, sel=0)
            tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑨b 丢弃后 SEL 关")
            # ⑨c 载荷池被占满：HOLD 扣住 256 条别的轨的步写（每条一块载荷 = 整池）⇒ 卷帘手势整组被拒——SEQ NOTES / SYNC STEPS /
            # FM-1 都不变、不入队，提示是 REJECTED 类（UI_ERROR）；FLUSH 丢弃占位请求（不下发）
            s.cmd("SYNC HOLD on")
            s.expect(r"^SYNC HOLD on", "⑨c SYNC HOLD on")
            lines = [stepwrite_cmd(t, cap["dump"][t]["steps"][i]) for _ in range(2) for t in (1, 2) for i in range(64)]
            # 一次写满 256 行会撑爆 console 的 RX 缓冲（实测第 6 条起丢字节 ⇒ 用法错误、后续失步）：分小批写入，每批读满提示符
            applied = 0
            for k in range(0, len(lines), 4):
                s.cmd_batch(lines[k:k + 4], timeout=10.0)
                applied += len(re.findall(r"^SEQ APPLY STEPWRITE applied=1 ", s.last, re.M))
            (s.ok if applied == 256 else s.fail)(f"⑨c 占位的 256 条步写全部入队（实得 {applied}）")
            s.cmd("SYNC STATS")
            q0 = int(re.search(r"queue=(\d+)", s.last).group(1))
            (s.ok if q0 == 256 else s.fail)(f"⑨c 队列里扣着 256 条带载荷的请求（queue={q0} = 载荷池 256 块全占）")
            dr0 = int(re.search(r"dropped=(\d+)", s.last).group(1))  # ⑦ 收口的场景级窗口按实测扣除紧随的 FLUSH 这一批
            s.cmd("SEQ NOTES")
            notes0 = s.last.strip()
            a = roll_cell_xy(R, s0 + 11, p0)
            ui_drag(s, a[0], a[1], *roll_cell_xy(R, s0 + 12, p0), 6, label="⑨c 池满时拖音身 ⇒ 整组被拒")
            time.sleep(UI_TICK_S)
            s.cmd("SEQ NOTES")
            (s.ok if s.last.strip() == notes0 else s.fail)(f"⑨c 被拒后 SEQ NOTES 不变（{s.last.strip()[-80:]}）")
            d = dev(s0 + 10)
            src = sync_step(s, s0 + 10)
            s.cmd("SYNC STATS")
            q1 = int(re.search(r"queue=(\d+)", s.last).group(1))
            (s.ok if d["n"] == 1 and d["note"][0] == p0 and d["time"] == 0 else s.fail)(f"⑨c 被拒后 FM-1 不变（步 {s0 + 11} n={d['n']}）")
            (s.ok if src["n"] == 1 and src["note"][0] == p0 else s.fail)(f"⑨c 被拒后 SYNC STEPS 不变（步 {s0 + 10} n={src['n']}）")
            (s.ok if q1 == 256 else s.fail)(f"⑨c 被拒的手势一条都没入队（queue {q0} → {q1}）")
            img = s.capture("roll-rejected")
            n_err = count_region(img, SEQ_HINT_BOX, C_ERROR, 16)
            (s.ok if n_err >= 20 else s.fail)(f"⑨c 第二行右侧的拒绝提示（UI_ERROR 像素 {n_err} ≥ 20）")
            s.cmd("SYNC FLUSH")
            s.expect(r"^SYNC FLUSH cleared=256", "⑨c SYNC FLUSH 丢弃占位请求")
            s.cmd("SYNC HOLD off")
            s.expect(r"^SYNC HOLD off", "⑨c SYNC HOLD off")
            time.sleep(2.0)
            sync_wait_queue(s, timeout=10.0)
            s.cmd("SYNC STATS")
            st["flush_dropped"] = int(re.search(r"dropped=(\d+)", s.last).group(1)) - dr0
            fm1_steps_equal_source(s, 0, fm1_stepdump(s, 0), "⑨c 池释放后", s.ok, s.fail)
            for t in (1, 2):
                bad = fm1_stepdump_diff(cap["dump"][t], fm1_stepdump(s, t))
                (s.ok if not bad else s.fail)(f"⑨c 占位的步写没有下发：FM-1 T{t} == 写前捕获" + ("" if not bad else f" 不符 {bad[:5]}"))
            # ⑨d 收尾：T0 按写前捕获还原（⑦ 收口再核一次）；选择清空、SEL 关、Now
            if ui_roll(s)["sel_mode"] or ui_roll(s)["sel"]:
                if not ui_roll(s)["sel_mode"]:
                    tool_tap(SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", "⑨d 归一：SEL 开")
                hint_now[0] = "STEP EDIT: NOT SENT"  # 邮箱里是 ⑨c 被拒手势的提示：回显照带
                roll_tap(roll_cell_xy(R, s0, p0), s0 + 1, p0, "clear", 0, 0, "⑨d 归一：清选择")
                tool_tap(SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", "⑨d 归一：SEL 关")
            bad = fm1_restore_synth(s, 0, cap["dump"][0], "⑨d")
            (s.ok if not bad else s.fail)("⑨d FM-1 T0 步 == 写前捕获" + ("" if not bad else f" 不符 {bad[:6]}"))
            if st.get("t0_len_bumped"):
                want = st["t0_len0"]
                if fm1_track_len_set(s, 0, want, f"⑨d FM-1 T0 LEN 回入口 {want}"):
                    st["t0_len_bumped"] = False
                got_len = fm1_trackdump(s, 0)["p"].get(SEQ_LEN_ID)
                (s.ok if got_len == want else s.fail)(
                    f"⑨d FM-1 T0 LEN == 入口 {want}（实得 {got_len}）")
            st9 = seq_stats(s)
            (s.ok if st9["timed_out"] - to0 == 0 else s.fail)(f"⑨ 全段无新增回执超时（timed_out +{st9['timed_out'] - to0}）")
        elif t0_locked:
            s.warn(f"⑨ 整段 SKIP：FM-1 T0 的写前捕获里有还原不回的内容（STEPWRITE 写不回的标志：步 {cont}；micro 非零 "
                   f"{t0_extras[0]}；fill 非零 {t0_extras[1]}；锁 {t0_extras[2]} 条）"
                   "——fail-closed：不清 T0、不做 COMPANION 卷帘手势；本轮不写 T0")
        elif len_bumped:
            s.warn(f"⑨ 整段 SKIP：FM-1 T0 LEN 已写到 {len_need}，但 SYNC LIVE 影子快照未跟上（CLEAR 会按旧 LEN 清步）"
                   "——本轮不写 T0；LEN 由收口写回入口值")
        else:
            s.warn(f"⑨ 整段 SKIP：FM-1 T0 LEN={dlen} 设不到 {len_need}——卷帘手势段需要 ≥16 步的窗口；本轮不写 T0")

        # ---------- ⑩ 步编辑对话框（5D-1b Task 8；Sloop Go 的 StepEditor / DrumStepEditor）----------
        # ⑩a LOCAL（合成轨 0；真值 `ENG STEP` / `SEQ NOTES` / `SEQ LOCK LIST`）：`STEP n` 按钮打开（光标步）⇒ LENGTH +/− 与最短时
        # 的禁用态 ⇒ ACCENT / SLIDE 翻转 ⇒ 屏上钢琴加音 ⇒ NUDGE / FILL（选中态芯片 = 禁用态）⇒ `+ LOCK` ⇒ 锁选择器截屏
        # `stepdlg-lockpick` ⇒ 选参数加锁（值 = 该轨当前参数）⇒ × 删锁 ⇒ REST（非起音步的 ACCENT 禁用）⇒ TIE ⇒ 钢琴在 TIE 步
        # 加音 ⇒ 截屏 `stepdlg-synth` + 像素探针 ⇒ 键盘 ←/→ 步进、空格被吞、esc 关闭 ⇒ 实体琴键 = 切换音高（不发 NOTE_ON；
        # 八度键生效）⇒ 鼓轨的 `STEP n` ⇒ 鼓步对话框 ON / LVL / RAT（`SEQ DSTEP`；未开 lane 的 LVL 禁用）⇒ 截屏 `stepdlg-drum`。
        # ⑩b COMPANION（FM-1 选 T0；真值 `FM1 TRACKSTEP` 直读 + `SYNC MICRO` / `FILL` / `LOCKS`、`SYNC STATS` 的入队与回执计数）：
        # 先经执行端 CLEAR T0，同一串编辑 ⇒ 每一下即时下发 ⇒ 锁表从 console 预置到 24 条 ⇒ 再加锁 = `LOCK TABLE FULL`
        # （页内预检：不发、不入队）⇒ 清掉预置 ⇒ ←/→ / esc ⇒ 实体琴键 ⇒ 鼓步对话框改 RAT（`FM1 DRUMSTEP`）⇒ T0 步与
        # micro / fill / 锁按写前捕获还原。LOCAL 段的改动由 ⓪b 的 `seq-local` 快照在 ⑦ 还原。
        st10 = seq_stats(s)  # 开机累计：⑩ 只断言增量
        to10, fail10 = st10["timed_out"], st10["fail"]
        s.cmd("SYNC MODE local")
        s.expect(r"^SYNC MODE mode=local", "⑩a 回 LOCAL")
        ensure_stopped(s)
        select_track(s, 0)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑩a UI seq（LOCAL，合成轨 0）")
        pattern_clear(s, SEQ_TRACK, "⑩a 清轨 0")
        if local_len(s, SEQ_TRACK) < 8:
            seq_set_track_param(s, SEQ_TRACK, SEQ_LEN_ID, 16, "⑩a 轨 0 LEN 16（对话框的步 5..6 在 LEN 内）")
        s10 = 4  # 0 起：屏显 `STEP 5`
        seq_apply(s, "STEPWRITE 0 4 1 60 0 0 0 0 0 96", "⑩a 种子：步 5 NOTE{60}")
        for line in ("MICRO 0 4 0", "FILL 0 4 0"):
            seq_apply(s, line, f"⑩a 归一：{line}")
        n_lock, locks10 = seq_locks(s, SEQ_TRACK)
        if (s10, 1) in [(a, b) for a, b, _ in locks10]:
            s.cmd(f"SEQ LOCK DEL {SEQ_TRACK} {s10} 1")
            s.expect(r"^SEQ LOCK DEL ", "⑩a 归一：删步 5 的 P_ATK 旧锁")
            n_lock, locks10 = seq_locks(s, SEQ_TRACK)
        seq_tap(s, seq_hdr_xy(s10), rf"TAP {seq_hdr_xy(s10)[0]},{seq_hdr_xy(s10)[1]} page=20 -> SEQ header step={s10 + 1}\r?$",
                "⑩a 表头 ⇒ 选中步 5")
        step_btn = seq_tool_xy(SEQ_STEP_BTN)
        seq_tap(s, step_btn, rf'TAP {step_btn[0]},{step_btn[1]} page=20 -> SEQ step button step={s10 + 1} hint="STEP {s10 + 1}"',
                "⑩a 第二行 `STEP 5` 按钮 ⇒ 打开步编辑对话框")
        time.sleep(UI_TICK_S * 2)
        ui_stepdlg(s, "step_synth", s10, "⑩a UI STEPDLG = step_synth step=5")
        s.cmd("UI ROLL")
        (s.ok if re.search(r"step=4 ", s.last) else s.fail)("⑩a 打开后页内光标 = 对话框步（UI ROLL step=4）")

        def es(i: int) -> dict:
            return eng_step(s, SEQ_TRACK, i)

        def notes_expect(pat: str, label: str) -> None:
            s.cmd("SEQ NOTES")
            s.expect(rf"^SEQ NOTES {pat}\r?$", label)

        # LENGTH：+ ⇒ 2 步（步 6 = TIE）；− ⇒ 1；最短时 − = 禁用态（ignored、不写）
        sd_tap(s, sd_rect_xy(SD_LEN_UP), rf"len up step={s10 + 1} value=2", "⑩a LENGTH + ⇒ 2 步", "LEN 2")
        d = es(s10 + 1)
        (s.ok if d["n"] == 0 and d["time"] == 1 else s.fail)(f"⑩a LENGTH + 后步 6 = TIE（n={d['n']} time={d['time']}）")
        notes_expect(r"n=1 \(4,2,60\)", "⑩a SEQ NOTES == (4,2,60)")
        sd_tap(s, sd_rect_xy(SD_LEN_DN), rf"len dn step={s10 + 1} value=1", "⑩a LENGTH − ⇒ 1 步", "LEN 1")
        d = es(s10 + 1)
        (s.ok if d["n"] == 0 and d["time"] == 2 else s.fail)(f"⑩a LENGTH − 后步 6 = 休止（n={d['n']} time={d['time']}）")
        sd_tap(s, sd_rect_xy(SD_LEN_DN), rf"len dn step={s10 + 1} value=1 ignored \(disabled\)", "⑩a 最短时 LENGTH − = 禁用态", "LEN 1")
        notes_expect(r"n=1 \(4,1,60\)", "⑩a 禁用态的 − 不写步（SEQ NOTES 仍是 1 步）")
        # ACCENT / SLIDE：翻转（整步写，音不动）
        for ctl, name, bit in ((SD_ACCENT, "accent", 1), (SD_SLIDE, "slide", 2)):
            sd_tap(s, sd_rect_xy(ctl), rf"{name} step={s10 + 1} flags={bit}", f"⑩a {name.upper()} ⇒ 开", f"{name.upper()} ON")
            (s.ok if es(s10)["flags"] == bit else s.fail)(f"⑩a ENG STEP flags == {bit}")
            sd_tap(s, sd_rect_xy(ctl), rf"{name} step={s10 + 1} flags=0", f"⑩a {name.upper()} ⇒ 关", f"{name.upper()} OFF")
            (s.ok if es(s10)["flags"] == 0 else s.fail)("⑩a ENG STEP flags == 0")
        sd_tap(s, sd_rect_xy(SD_ACCENT), rf"accent step={s10 + 1} flags=1", "⑩a ACCENT 再开（留给截屏）", "ACCENT ON")
        # 屏上钢琴：E4 加音 / 再点删音
        sd_tap(s, sd_key_xy(64), rf"note step={s10 + 1} note=64 op=add", "⑩a 屏上钢琴 E4 ⇒ 加音", f"STEP {s10 + 1} E4 ADD")
        notes_expect(r"n=2 \(4,1,60\) \(4,1,64\)", "⑩a SEQ NOTES == 和弦 {60,64}")
        (s.ok if es(s10)["flags"] == 1 else s.fail)("⑩a 加音不动重音位（整步写的 flags 取旧 NOTE 步）")
        sd_tap(s, sd_key_xy(64), rf"note step={s10 + 1} note=64 op=remove", "⑩a 屏上钢琴 E4 ⇒ 删音", f"STEP {s10 + 1} E4 DEL")
        notes_expect(r"n=1 \(4,1,60\)", "⑩a SEQ NOTES 回到 {60}")
        # NUDGE / FILL：即时写；两端 / 已选中 = 禁用态
        sd_tap(s, sd_rect_xy(SD_NUDGE_UP), rf"nudge up step={s10 + 1} value=1", "⑩a NUDGE +", "NUDGE +1")
        (s.ok if es(s10)["micro"] == 1 else s.fail)(f"⑩a ENG STEP micro == 1（{es(s10)['micro']}）")
        sd_tap(s, sd_rect_xy(SD_NUDGE_DN), rf"nudge dn step={s10 + 1} value=0", "⑩a NUDGE −", "NUDGE 0")
        (s.ok if es(s10)["micro"] == 0 else s.fail)("⑩a ENG STEP micro == 0")
        sd_tap(s, sd_rect_xy(SD_FILL[1]), rf"fill fill step={s10 + 1} value=1", "⑩a FILL ⇒ FILL ONLY", "FILL ONLY")
        (s.ok if es(s10)["fill"] == 1 else s.fail)(f"⑩a ENG STEP fill == 1（{es(s10)['fill']}）")
        sd_tap(s, sd_rect_xy(SD_FILL[2]), rf"fill no fill step={s10 + 1} value=2", "⑩a FILL ⇒ NO FILL", "FILL NO FILL")
        sd_tap(s, sd_rect_xy(SD_FILL[0]), rf"fill always step={s10 + 1} value=0", "⑩a FILL ⇒ ALWAYS", "FILL NORMAL")
        (s.ok if es(s10)["fill"] in (0, 3) else s.fail)(f"⑩a ENG STEP fill 回 NORMAL（{es(s10)['fill']}）")
        sd_tap(s, sd_rect_xy(SD_FILL[0]), rf"fill always step={s10 + 1} value=0 ignored \(disabled\)", "⑩a 已选中的 FILL 芯片 = 禁用态", "FILL NORMAL")
        # 锁：`+ LOCK` ⇒ 锁选择器（截屏）⇒ 选 P_ATK（列表按 id 升序：TP 0..16 ⇒ 条目下标 = id）⇒ 锁值 = 该轨当前参数
        sd_tap(s, sd_rect_xy(SD_LOCK_ADD), rf"lock add step={s10 + 1} items=\d+", "⑩a `+ LOCK` ⇒ 锁选择器")
        ui_stepdlg(s, "lock_pick", s10, "⑩a UI STEPDLG = lock_pick")
        time.sleep(UI_TICK_S * 4)  # 等一拍：对话框的重画在 update 之后（TAP 返回时帧还是旧的）
        img = s.capture("stepdlg-lockpick")
        s.probe(img, "⑩a 锁选择器：标题行右侧的说明是面板底", SD_PICK_X0 + 600, SD_PICK_Y0 + SEQ_TAB_Y + 20, C_PANEL)
        s.probe(img, "⑩a 锁选择器：第一条（LVL）是次级按钮底", SD_PICK_X0 + 24, SD_PICK_Y0 + SEQ_TAB_Y + 56, C_PANEL_HI)
        s.probe(img, "⑩a 锁选择器开着：合成卡片被盖住（A 行 ACCENT 原位是选择器的面板底）",
                sd_rect_xy(SD_ACCENT)[0] - 40, sd_rect_xy(SD_ACCENT)[1], C_PANEL)
        s.cmd("PARAM 1")
        atk = s.snap_int(r"^PARAM track=0 id=1 value=(-?\d+) ")  # 只读形态：不带 applied
        sd_tap(s, sd_pick_xy(1), rf"lock step={s10 + 1} param=1 value={atk}", "⑩a 选 ATK ⇒ 以当前值加锁", "LOCKED ATK")
        ui_stepdlg(s, "step_synth", s10, "⑩a 选完回步对话框")
        cnt, lk = seq_locks(s, SEQ_TRACK)
        (s.ok if cnt == n_lock + 1 and (s10, 1, atk) in lk else s.fail)(
            f"⑩a SEQ LOCK LIST 多了（步 5, P_ATK, {atk}）：{lk[-3:]}")
        # REST：n = 0、time = REST（非起音步的 ACCENT = 禁用态）；TIE；钢琴在 TIE 步加音
        sd_tap(s, sd_rect_xy(SD_REST), rf"rest step={s10 + 1} time=2", "⑩a REST", "REST")
        d = es(s10)
        (s.ok if d["n"] == 0 and d["time"] == 2 else s.fail)(f"⑩a REST 后 ENG STEP n={d['n']} time={d['time']}")
        sd_tap(s, sd_rect_xy(SD_ACCENT), rf"accent step={s10 + 1} flags=\d+ ignored \(disabled\)", "⑩a 非起音步的 ACCENT = 禁用态", "REST")
        (s.ok if es(s10)["n"] == 0 else s.fail)("⑩a 禁用态的 ACCENT 不写步")
        sd_tap(s, sd_rect_xy(SD_TIE), rf"tie step={s10 + 1} time=1", "⑩a TIE", "TIE")
        (s.ok if es(s10)["time"] == 1 else s.fail)("⑩a TIE 后 ENG STEP time == 1")
        sd_tap(s, sd_key_xy(60), rf"note step={s10 + 1} note=60 op=add", "⑩a 屏上钢琴 C4（TIE 步）⇒ 加音", f"STEP {s10 + 1} C4 ADD")
        notes_expect(r"n=1 \(4,1,60\)", "⑩a SEQ NOTES == {60}（TIE 步成了起音步）")
        (s.ok if es(s10)["flags"] == 0 else s.fail)("⑩a TIE 步上加音 = 新起音步，重音位不带过来（flags 0）")
        sd_tap(s, sd_rect_xy(SD_ACCENT), rf"accent step={s10 + 1} flags=1", "⑩a 截屏前再开 ACCENT", "ACCENT ON")
        time.sleep(UI_TICK_S * 4)
        img = s.capture("stepdlg-synth")
        # seq_draw_text 的字在矩形里靠上（16pt 字形占芯片 32px 的上 ~14 行）⇒ 取色点放在芯片下半
        s.probe(img, "⑩a 步对话框：ACCENT 芯片选中 = 强调色（下半、避开圆角与字）",
                SEQ_SD_X0 + SD_ACCENT[0] + 40, SEQ_SD_Y0 + SD_ACCENT[1] + 24, C_YELLOW)
        s.probe(img, "⑩a 步对话框：C4 键有音 = 轨色（轨 0 蓝）", sd_key_xy(60)[0] - 40, sd_key_xy(60)[1] - 16, C_BLUE)
        s.probe(img, "⑩a 步对话框：C#4 键无音 = 黑键底", sd_key_xy(61)[0] - 40, sd_key_xy(61)[1] - 16, C_BG)
        s.probe(img, "⑩a 步对话框：卡片是面板底（标题右侧空白）", SEQ_SD_X0 + 400, SEQ_SD_Y0 + 20, C_PANEL)
        # 锁的 × ⇒ 删锁（行 = 该步的锁按参数 id 升序后的位置；入口若在步 5 还有别的锁，ATK 不一定是第 0 行）
        row10 = sorted(b for a, b, _ in locks10 + [(s10, 1, atk)] if a == s10).index(1)
        s.probe(img, "⑩a 步对话框：锁行的 × 是次级按钮底", sd_lock_del_xy(row10)[0] - 12, sd_lock_del_xy(row10)[1] - 4, C_PANEL_HI)
        sd_tap(s, sd_lock_del_xy(row10), rf"lock del step={s10 + 1} param=1 value={atk}", "⑩a × ⇒ 删锁", "UNLOCKED")
        cnt, lk = seq_locks(s, SEQ_TRACK)
        (s.ok if cnt == n_lock and (s10, 1, atk) not in lk else s.fail)("⑩a SEQ LOCK LIST 回到入口条数")
        # 键盘：←/→ 步进（光标跟随）、空格被吞、esc 关闭
        key(s, KEY_RIGHT, "down", f"STEP {s10 + 2}", "⑩a 键盘 → ⇒ 下一步")
        key(s, KEY_RIGHT, "up", None, "⑩a 键盘 → 松开")
        ui_stepdlg(s, "step_synth", s10 + 1, "⑩a → 后对话框 = step_synth step=6")
        s.cmd("UI ROLL")
        (s.ok if re.search(rf"step={s10 + 1} ", s.last) else s.fail)("⑩a → 后页内光标 = 步 6")
        key(s, KEY_LEFT, "down", f"STEP {s10 + 1}", "⑩a 键盘 ← ⇒ 上一步")
        key(s, KEY_LEFT, "up", None, "⑩a 键盘 ← 松开")
        ui_stepdlg(s, "step_synth", s10, "⑩a ← 后对话框 = step_synth step=5")
        ln0 = last_note(s)
        key(s, KEY_SPACE, "down", None, "⑩a 空格被模态闸吞掉（不发声、不提示）")
        key(s, KEY_SPACE, "up", None, "⑩a 空格松开")
        s.cmd("STATE SNAP")
        (s.ok if s.snap_int(r"playing=(\d)") == 0 else s.fail)("⑩a 对话框开着时空格不是 PLAY（playing 仍 0）")
        key(s, SEQ_KEY_ENTER, "down", None, "⑩a ENTER 在步对话框里无动作")
        key(s, SEQ_KEY_ENTER, "up", None, "⑩a ENTER 松开")
        ui_stepdlg(s, "step_synth", s10, "⑩a ENTER 后对话框仍开着")
        key(s, 0x00, "down", None, "⑩a esc ⇒ 关闭")
        key(s, 0x00, "up", None, "⑩a esc 松开")
        ui_stepdlg(s, "closed", s10, "⑩a esc 后 UI STEPDLG = closed")
        s.cmd("UI")
        (s.ok if re.search(r"UI page=seq \(20\)", s.last) else s.fail)("⑩a esc 关对话框不切页（仍在 SEQ）")
        # 同组子页签（Task 8 评审 Important）：对话框开着按 tab ⇒ 切到 LIVE，对话框由**被隐藏的** SEQ 页的下一拍 update
        # 关闭；在 LIVE 上琴键是普通演奏键（不挂音、不改隐藏的 SEQ 步）；回 SEQ 对话框已关、容器滚动没被锁
        sd_open(s, s10, "step_synth", "⑩a 离页前再开")
        key(s, 0x20, "down", f"STEP {s10 + 1}", "⑩a 对话框开着按 tab（模态闸放行；回显带的是上一条 `STEP 5` 提示）")
        key(s, 0x20, "up", None, "⑩a tab 松开")
        s.cmd("UI live")
        s.expect(r"UI page=live \(21\)", "⑩a 已切到 LIVE（同组子页签）")
        ui_stepdlg(s, "closed", s10, "⑩a 离页后 UI STEPDLG = closed")
        key(s, 0x42, "down", None, "⑩a LIVE 页按 z = 普通演奏键（不被隐藏的对话框截走）")
        key(s, 0x42, "up", None, "⑩a z 松开")
        notes_expect(r"n=1 \(4,1,60\)", "⑩a LIVE 上的琴键没有改隐藏的 SEQ 步")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑩a 回 SEQ")
        ui_stepdlg(s, "closed", s10, "⑩a 回 SEQ 后对话框仍是关的")
        R = ui_roll(s)
        # 滚动锁已解除：`UI SCROLL` 走 lv_obj_scroll_to、不受 scroll_dir 限制（锁着也能滚）⇒ 用 `UI DRAG`（indev，受方向限制）
        # 在空格上竖拖（非选择态空格不起手、容器照常滚；LEN 16 没有横滚余量）断言滚量真的动了、步数据没被写
        pan = roll_cell_xy(R, s10 + 4, 60)
        ui_drag(s, pan[0], pan[1], pan[0], pan[1] + 64, 8, label="⑩a 对话框关闭后在空格上竖拖 4 行")
        R1 = ui_roll(s)
        (s.ok if R1["sy"] < R["sy"] and R1["sx"] == R["sx"] and R1["drag"] == 0 else s.fail)(
            f"⑩a 对话框关闭后滚动锁已解除（indev 竖拖生效：sy {R['sy']} → {R1['sy']}、sx 不变、无拖动手势；{R1}）")
        notes_expect(r"n=1 \(4,1,60\)", "⑩a 容器竖拖不写步（SEQ NOTES 仍是 1 步）")
        ui_scroll(s, R["sx"], R["sy"], "⑩a 滚量回原位")
        # 实体琴键 = 切换该步的音高（不发 NOTE_ON：last_note 不变）；八度键照常生效
        sd_open(s, s10, "step_synth", "⑩a console 打开")
        sd_tap(s, sd_key_xy(64), rf"note step={s10 + 1} note=64 op=add", "⑩a 屏上钢琴 E4 ⇒ 加音（给琴键删）", f"STEP {s10 + 1} E4 ADD")
        ln0 = last_note(s)  # 上一段在 LIVE 页按过普通演奏键（NOTE_ON 已更新 last_note）：基线在这里重读
        key(s, 0x42, "down", f"STEP {s10 + 1} C3 ADD", "⑩a 实体琴键 z（C3）⇒ 步 5 加音")
        key(s, 0x42, "up", None, "⑩a 实体琴键 z 松开（空操作）")
        (s.ok if last_note(s) == ln0 else s.fail)(f"⑩a 琴键没有发 NOTE_ON（last_note 仍 {ln0}）")
        notes_expect(r"n=3 \(4,1,60\) \(4,1,64\) \(4,1,48\)", "⑩a SEQ NOTES == {C4, E4, C3}（槽位序：旧槽在前、新音追加）")
        key(s, KEY_OCT_UP, "down", None, "⑩a 八度 +1")
        key(s, KEY_OCT_UP, "up", None, "⑩a 八度键松开")
        key(s, 0x42, "down", f"STEP {s10 + 1} C4 DEL", "⑩a 八度 +1 下实体琴键 z（C4）⇒ 删音")
        key(s, 0x42, "up", None, "⑩a 实体琴键 z 松开")
        key(s, KEY_OCT_DOWN, "down", None, "⑩a 八度 −1（回 0）")
        key(s, KEY_OCT_DOWN, "up", None, "⑩a 八度键松开")
        notes_expect(r"n=2 \(4,1,64\) \(4,1,48\)", "⑩a SEQ NOTES == {E4, C3}")
        s.cmd("UI STEPDLG close")
        s.expect(r"^UI STEPDLG closed", "⑩a UI STEPDLG close")
        # 鼓轨：第二行只有 `STEP n`；鼓步对话框 ON / LVL / RAT（未开 lane 的 LVL = 禁用态）
        select_track(s, SEQ_DRUM_TRACK)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑩a UI seq（LOCAL，鼓轨）")
        s.cmd(f"SEQ APPLY DSTEP {s10} 0 0 0")
        s.expect(r"^SEQ APPLY DSTEP applied=1 ", "⑩a 归一：鼓步 5 清空")
        seq_tap(s, seq_hdr_xy(s10), rf"TAP {seq_hdr_xy(s10)[0]},{seq_hdr_xy(s10)[1]} page=20 -> SEQ header step={s10 + 1}\r?$",
                "⑩a 鼓轨表头 ⇒ 选中步 5")
        step_btn = seq_tool_xy(SEQ_STEP_BTN)
        seq_tap(s, step_btn, rf'TAP {step_btn[0]},{step_btn[1]} page=20 -> SEQ step button step={s10 + 1} hint="STEP {s10 + 1}"',
                "⑩a 鼓轨的 `STEP 5` 按钮 ⇒ 鼓步对话框")
        time.sleep(UI_TICK_S * 2)
        ui_stepdlg(s, "step_drum", s10, "⑩a UI STEPDLG = step_drum step=5")
        sd_tap(s, sd_drum_xy("on", SEQ_KICK), rf"drum on step={s10 + 1} lane={SEQ_KICK + 1} bit=1 mask=0x0001",
               "⑩a KICK ON", f"STEP {s10 + 1} KICK ON")
        d = seq_dstep(s, s10)
        (s.ok if d["on"] == 1 and d["lvl"][SEQ_KICK] == 0 and d["rat"][SEQ_KICK] == 0 else s.fail)(
            f"⑩a SEQ DSTEP：KICK 开（NORM、x1）on=0x{d['on']:04X} lvl={d['lvl'][SEQ_KICK]} rat={d['rat'][SEQ_KICK]}")
        sd_tap(s, sd_drum_xy("lvl", SEQ_KICK, 2), rf"drum lvl step={s10 + 1} lane={SEQ_KICK + 1} value=2", "⑩a KICK LVL ⇒ SOFT",
               f"STEP {s10 + 1} KICK SOFT")
        sd_tap(s, sd_drum_xy("rat", SEQ_KICK, 2), rf"drum rat step={s10 + 1} lane={SEQ_KICK + 1} value=2", "⑩a KICK RAT ⇒ x3",
               f"STEP {s10 + 1} KICK RAT x3")
        d = seq_dstep(s, s10)
        (s.ok if d["on"] == 1 and d["lvl"][SEQ_KICK] == 2 and d["rat"][SEQ_KICK] == 2 else s.fail)(
            f"⑩a SEQ DSTEP：KICK SOFT x3（lvl={d['lvl'][SEQ_KICK]} rat={d['rat'][SEQ_KICK]}）")
        sd_tap(s, sd_drum_xy("lvl", SEQ_HAT, 1), rf"drum lvl step={s10 + 1} lane={SEQ_HAT + 1} value=0 ignored \(disabled\)",
               "⑩a 未开 lane（HAT）的 LVL = 禁用态", f"STEP {s10 + 1} KICK RAT x3")
        d = seq_dstep(s, s10)
        (s.ok if d["on"] == 1 else s.fail)("⑩a 禁用态的 LVL 不开 lane（SEQ DSTEP on 仍 0x0001）")
        time.sleep(UI_TICK_S * 4)
        img = s.capture("stepdlg-drum")
        s.probe(img, "⑩a 鼓步对话框：KICK 行的 ON 选中 = 强调色（上沿内 4px）", sd_drum_xy("on", SEQ_KICK)[0],
                sd_drum_xy("on", SEQ_KICK)[1] - 8, C_YELLOW)
        s.probe(img, "⑩a 鼓步对话框：KICK 行的 SOFT 选中 = 强调色（上沿内 4px）", sd_drum_xy("lvl", SEQ_KICK, 2)[0],
                sd_drum_xy("lvl", SEQ_KICK, 2)[1] - 8, C_YELLOW)
        s.probe(img, "⑩a 鼓步对话框：第 16 行（BELL）在卡片内——ON 芯片未选中的次级按钮底", sd_drum_xy("on", 15)[0],
                sd_drum_xy("on", 15)[1] - 8, C_PANEL_HI)
        sd_tap(s, sd_drum_xy("on", SEQ_KICK), rf"drum on step={s10 + 1} lane={SEQ_KICK + 1} bit=0 mask=0x0000", "⑩a KICK ON ⇒ 关",
               f"STEP {s10 + 1} KICK OFF")
        (s.ok if seq_dstep(s, s10)["on"] == 0 else s.fail)("⑩a SEQ DSTEP：KICK 关")

        # ⑩b COMPANION：同一串编辑经执行端即时下发；锁表满 = 页内预检的 LOCK TABLE FULL；收尾按捕获还原
        t0_locked = bool([x for x in cap["dump"][0]["steps"] if x["flags"] & ~3])
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", "⑩b 换 COMPANION")
        got = sync_wait(lambda: (s.cmd("UI STEPDLG"), s.last)[1], lambda t: re.search(r"^UI STEPDLG closed ", t, re.M) is not None, 3.0)
        (s.ok if re.search(r"^UI STEPDLG closed ", got, re.M) else s.fail)(
            f"⑩b 换执行端 ⇒ 打开着的鼓步对话框关闭（{got.strip().splitlines()[-2] if got.strip() else got!r}）")
        if sync_live(s)["sel"] != 0:
            sync_device_select(s, 0)
        seq_wait_steps(s, 0, "⑩b")
        if sync_draft(s)["late"]:
            seq_apply(s, "MODE 2", "⑩b 丢弃草稿回 Now")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑩b UI seq（FM-1 选中合成轨 0）")
        if t0_locked:
            s.warn("⑩b COMPANION 段 SKIP：FM-1 T0 的写前捕获里有 STEPWRITE 写不回的标志（同 ⑨ 的 fail-closed）——本轮不写 T0")
        else:
            st["t0"] = True  # ⑦ 收口按捕获还原 T0（本段改它的步与 extras）
            seq_apply(s, "PATTERN 0 3 0", "⑩b 经执行端清 FM-1 T0（既有图案没有空窗；收尾按捕获还原）")
            sync_wait_queue(s, timeout=30.0)
            time.sleep(0.5)

            def settled10(tag: str) -> None:
                sync_wait_queue(s, timeout=15.0)
                time.sleep(UI_TICK_S * 3)

            def enq10() -> dict:
                sync_wait_queue(s, timeout=15.0)
                return seq_stats(s)

            base = enq10()
            sd_open(s, s10, "step_synth", "⑩b console 打开（设备选中轨 0）")
            sd_tap(s, sd_key_xy(60), rf"note step={s10 + 1} note=60 op=add", "⑩b 屏上钢琴 C4 ⇒ 加音", f"STEP {s10 + 1} C4 ADD")
            settled10("⑩b")
            d = fm1_trackstep(s, 0, s10)
            src = sync_step(s, s10)
            (s.ok if d["n"] == 1 and d["note"][0] == 60 and d["time"] == 0 else s.fail)(
                f"⑩b FM1 TRACKSTEP {s10 + 1} == 加的音（n={d['n']} note0={d['note'][0]}）")
            (s.ok if src["n"] == 1 and src["note"][0] == 60 else s.fail)("⑩b Tab5 步数据区 SYNC STEPS == 设备")
            e1 = enq10()
            (s.ok if e1["enqueued"] - base["enqueued"] == 1 else s.fail)(
                f"⑩b 加音 ⇒ 正好 1 条步写入队（+{e1['enqueued'] - base['enqueued']}）")
            sd_tap(s, sd_rect_xy(SD_LEN_UP), rf"len up step={s10 + 1} value=2", "⑩b LENGTH + ⇒ 2 步", "LEN 2")
            settled10("⑩b")
            d = fm1_trackstep(s, 0, s10 + 1)
            (s.ok if d["n"] == 0 and d["time"] == 1 else s.fail)(f"⑩b FM-1 步 {s10 + 2} = TIE（n={d['n']} time={d['time']}）")
            sd_tap(s, sd_rect_xy(SD_LEN_DN), rf"len dn step={s10 + 1} value=1", "⑩b LENGTH − ⇒ 1 步", "LEN 1")
            settled10("⑩b")
            d = fm1_trackstep(s, 0, s10 + 1)
            (s.ok if d["n"] == 0 and d["time"] == 2 else s.fail)(f"⑩b FM-1 步 {s10 + 2} 回休止（n={d['n']} time={d['time']}）")
            sd_tap(s, sd_rect_xy(SD_REST), rf"rest step={s10 + 1} time=2", "⑩b REST", "REST")
            settled10("⑩b")
            (s.ok if fm1_trackstep(s, 0, s10)["n"] == 0 else s.fail)("⑩b FM-1 REST 后 n == 0")
            sd_tap(s, sd_key_xy(60), rf"note step={s10 + 1} note=60 op=add", "⑩b 屏上钢琴 C4 ⇒ 加音", f"STEP {s10 + 1} C4 ADD")
            sd_tap(s, sd_rect_xy(SD_ACCENT), rf"accent step={s10 + 1} flags=1", "⑩b ACCENT", "ACCENT ON")
            settled10("⑩b")
            d = fm1_trackstep(s, 0, s10)
            (s.ok if d["n"] == 1 and d["flags"] == 1 else s.fail)(f"⑩b FM-1 重音位（n={d['n']} flags={d['flags']}）")
            sd_tap(s, sd_rect_xy(SD_NUDGE_UP), rf"nudge up step={s10 + 1} value=1", "⑩b NUDGE +", "NUDGE +1")
            settled10("⑩b")
            (s.ok if sync_extras_at(s, s10, "micro") == 1 else s.fail)("⑩b Tab5 步数据区 micro == 1")
            sd_tap(s, sd_rect_xy(SD_NUDGE_DN), rf"nudge dn step={s10 + 1} value=0", "⑩b NUDGE −", "NUDGE 0")
            sd_tap(s, sd_rect_xy(SD_FILL[2]), rf"fill no fill step={s10 + 1} value=2", "⑩b FILL ⇒ NO FILL", "FILL NO FILL")
            settled10("⑩b")
            (s.ok if sync_extras_at(s, s10, "fill") == 2 else s.fail)("⑩b Tab5 步数据区 fill == 2")
            sd_tap(s, sd_rect_xy(SD_FILL[0]), rf"fill always step={s10 + 1} value=0", "⑩b FILL ⇒ ALWAYS", "FILL NORMAL")
            e1 = enq10()
            (s.ok if e1["enqueued"] - base["enqueued"] >= 8 else s.fail)(
                f"⑩b 加音 / 时值×2 / REST / 加音 / 重音 / nudge×2 / fill×2 全部入队（+{e1['enqueued'] - base['enqueued']} ≥ 8）")
            # 锁：选 P_ATK ⇒ LOCK_SET（值 = 设备 TRACK_DUMP 的线上值）⇒ SYNC LOCKS 与 FM-1 直读 ⇒ × ⇒ LOCK_DEL
            locks0 = sync_lock_list(s)
            sd_tap(s, sd_rect_xy(SD_LOCK_ADD), rf"lock add step={s10 + 1} items=\d+", "⑩b `+ LOCK` ⇒ 锁选择器")
            ui_stepdlg(s, "lock_pick", s10, "⑩b UI STEPDLG = lock_pick")
            atk = fm1_get(s, 0, 1)  # scope 0 = FM-1 选中轨（T0）的参数：锁值 = 设备 TRACK_DUMP 的线上值
            sd_tap(s, sd_pick_xy(1), rf"lock step={s10 + 1} param=1 value={atk}", "⑩b 选 ATK ⇒ 加锁", "LOCKED ATK")
            settled10("⑩b")
            lk = sync_lock_list(s)
            (s.ok if (s10, 1, atk) in lk and len(lk) == len(locks0) + 1 else s.fail)(f"⑩b SYNC LOCKS 多了（步 5, P_ATK, {atk}）")
            d0 = fm1_stepdump(s, 0)
            (s.ok if (s10, 1, atk) in [tuple(x) for x in d0["locks"]] else s.fail)("⑩b FM-1 直读：锁表里有这条锁")
            row = sorted(b for a, b, _ in lk if a == s10).index(1)  # 该步的锁按参数 id 升序后的行
            sd_tap(s, sd_lock_del_xy(row), rf"lock del step={s10 + 1} param=1 value={atk}", "⑩b × ⇒ 删锁", "UNLOCKED")
            settled10("⑩b")
            lk = sync_lock_list(s)
            (s.ok if sorted(lk) == sorted(locks0) else s.fail)("⑩b SYNC LOCKS 回到加锁前")
            # 锁表满：console 把 T0 的锁表预置到 24 条（上游 NLOCK；经执行端 LOCK_SET）⇒ 再加锁 = 页内预检 ⇒
            # `LOCK TABLE FULL`、不发不入队（设备侧 rc 3 走同一条 seq_status 路径，见 firmware-map）
            have = {(a, b) for a, b, _ in lk}
            added = []
            j = 0
            while len(lk) + len(added) < SEQ_LOCK_MAX and j < 64:
                key_ = (j % 16, 3 + j // 16)  # 步 0..15（T0 LEN 内）× 参数 3..；避开正在编辑的步 5
                j += 1
                if key_[0] == s10:
                    continue
                if key_ in have:
                    continue
                seq_apply(s, f"LOCK 0 {key_[0]} {key_[1]} 7", f"⑩b 预置锁表（步 {key_[0] + 1} 参数 {key_[1]}）")
                added.append(key_)
            settled10("⑩b")
            lk = sync_lock_list(s)
            (s.ok if len(lk) == SEQ_LOCK_MAX else s.fail)(f"⑩b T0 锁表已满：SYNC LOCKS n={len(lk)}（期望 {SEQ_LOCK_MAX}）")
            sd_tap(s, sd_rect_xy(SD_LOCK_ADD), rf"lock add step={s10 + 1} items=\d+", "⑩b 锁表满时 `+ LOCK` 仍可开选择器")
            ui_stepdlg(s, "lock_pick", s10, "⑩b UI STEPDLG = lock_pick")
            e1 = enq10()
            sd_tap(s, sd_pick_xy(2), rf"lock step={s10 + 1} param=2 value=-?\d+ ERR full", "⑩b 锁表满 ⇒ 加锁被拒（页内预检：没发）", "LOCK TABLE FULL")
            ui_stepdlg(s, "step_synth", s10, "⑩b 被拒后回步对话框")
            e2 = enq10()
            (s.ok if e2["enqueued"] == e1["enqueued"] else s.fail)(
                f"⑩b 锁表满的加锁没有入队（enqueued {e1['enqueued']} → {e2['enqueued']}）")
            settled10("⑩b")
            lk = sync_lock_list(s)
            (s.ok if len(lk) == SEQ_LOCK_MAX and not any(a == s10 and b == 2 for a, b, _ in lk) else s.fail)(
                "⑩b 锁表满的加锁在设备上也没发生（SYNC LOCKS 仍 24 条、无步 5 的 P_DEC）")
            for a, b in added:
                seq_apply(s, f"LOCKDEL 0 {a} {b}", f"⑩b 清掉预置锁（步 {a + 1} 参数 {b}）")
            settled10("⑩b")
            (s.ok if sorted(sync_lock_list(s)) == sorted(locks0) else s.fail)("⑩b 预置锁清空：SYNC LOCKS == 预置前")
            # 键盘 ←/→ / esc 与实体琴键（COMPANION：同一条整步写路径，立即下发）
            key(s, KEY_RIGHT, "down", f"STEP {s10 + 2}", "⑩b 键盘 → ⇒ 下一步")
            key(s, KEY_RIGHT, "up", None, "⑩b 键盘 → 松开")
            ui_stepdlg(s, "step_synth", s10 + 1, "⑩b → 后对话框 = step_synth step=6")
            key(s, KEY_LEFT, "down", f"STEP {s10 + 1}", "⑩b 键盘 ← ⇒ 上一步")
            key(s, KEY_LEFT, "up", None, "⑩b 键盘 ← 松开")
            ln0 = last_note(s)
            key(s, 0x42, "down", f"STEP {s10 + 1} C3 ADD", "⑩b 实体琴键 z（C3）⇒ 步 5 加音")
            key(s, 0x42, "up", None, "⑩b 实体琴键 z 松开")
            settled10("⑩b")
            d = fm1_trackstep(s, 0, s10)
            (s.ok if d["n"] == 2 and 48 in d["note"] and 60 in d["note"] else s.fail)(
                f"⑩b FM1 TRACKSTEP {s10 + 1} == {d['note']}（C3 + C4）")
            (s.ok if last_note(s) == ln0 else s.fail)(f"⑩b 琴键没有发 NOTE_ON（last_note 仍 {ln0}）")
            key(s, 0x00, "down", None, "⑩b esc ⇒ 关闭")
            key(s, 0x00, "up", None, "⑩b esc 松开")
            ui_stepdlg(s, "closed", s10, "⑩b esc 后 UI STEPDLG = closed")
            # 鼓步对话框（FM-1 选鼓轨）：换轨 ⇒ 对话框关闭；RAT / LVL 经执行端（`FM1 DRUMSTEP` 直读）
            sd_open(s, s10, "step_synth", "⑩b 再开（验证换轨关闭）")
            sync_device_select(s, SEQ_DRUM_TRACK)
            seq_wait_steps(s, SEQ_DRUM_TRACK, "⑩b")
            time.sleep(UI_TICK_S * 3)
            ui_stepdlg(s, "closed", s10, "⑩b FM-1 换选中轨 ⇒ 对话框关闭")
            s.cmd("UI seq")
            s.expect(r"UI page=seq \(20\)", "⑩b UI seq（FM-1 选中鼓轨）")
            sd_open(s, s10, "step_drum", "⑩b 鼓步对话框（设备选中轨 = 鼓轨）")
            f0 = fm1_drum_step(s, s10)
            on0 = f0["on"] & 1  # 写前 KICK 是否开着：没开先点 ON（开了不动——LVL / RAT 只对开着的 lane 可用）
            if not on0:
                sd_tap(s, sd_drum_xy("on", SEQ_KICK), rf"drum on step={s10 + 1} lane={SEQ_KICK + 1} bit=1 mask=0x[0-9A-F]{{4}}",
                       "⑩b KICK ON", f"STEP {s10 + 1} KICK ON")
            sd_tap(s, sd_drum_xy("lvl", SEQ_KICK, 2), rf"drum lvl step={s10 + 1} lane={SEQ_KICK + 1} value=2", "⑩b KICK LVL ⇒ SOFT",
                   f"STEP {s10 + 1} KICK SOFT")
            sd_tap(s, sd_drum_xy("rat", SEQ_KICK, 2), rf"drum rat step={s10 + 1} lane={SEQ_KICK + 1} value=2", "⑩b KICK RAT ⇒ x3",
                   f"STEP {s10 + 1} KICK RAT x3")
            settled10("⑩b")
            d = fm1_drum_step(s, s10)
            want_on = f0["on"] | 1
            (s.ok if d["on"] == want_on and d["lvl"][SEQ_KICK] == 2 and d["rat"][SEQ_KICK] == 2 else s.fail)(
                f"⑩b FM1 DRUMSTEP {s10 + 1} == 对话框的编辑（on=0x{d['on']:04X} 期望 0x{want_on:04X} lvl={d['lvl'][SEQ_KICK]} rat={d['rat'][SEQ_KICK]}）")
            # 还原鼓步：LVL / RAT 回原档（lane 须开着）、刚才点开的 ON 再关掉（⑦ 收口还会按捕获整体核对）
            sd_tap(s, sd_drum_xy("lvl", SEQ_KICK, f0["lvl"][SEQ_KICK]), rf"drum lvl step={s10 + 1} lane={SEQ_KICK + 1} value={f0['lvl'][SEQ_KICK]}",
                   "⑩b KICK LVL 回原档", f"STEP {s10 + 1} KICK {SEQ_LVL_NAME[f0['lvl'][SEQ_KICK]]}")
            sd_tap(s, sd_drum_xy("rat", SEQ_KICK, f0["rat"][SEQ_KICK]), rf"drum rat step={s10 + 1} lane={SEQ_KICK + 1} value={f0['rat'][SEQ_KICK]}",
                   "⑩b KICK RAT 回原档", f"STEP {s10 + 1} KICK RAT x{f0['rat'][SEQ_KICK] + 1}")
            if not on0:
                sd_tap(s, sd_drum_xy("on", SEQ_KICK), rf"drum on step={s10 + 1} lane={SEQ_KICK + 1} bit=0 mask=0x[0-9A-F]{{4}}",
                       "⑩b KICK ON ⇒ 关（回写前）", f"STEP {s10 + 1} KICK OFF")
            s.cmd("UI STEPDLG close")
            s.expect(r"^UI STEPDLG closed", "⑩b UI STEPDLG close")
            settled10("⑩b")
            f1 = fm1_drum_step(s, s10)
            (s.ok if f1 == f0 else s.fail)(
                "⑩b 鼓步按对话框翻回原值（FM1 DRUMSTEP == 写前）" + ("" if f1 == f0 else f"：{f1} ≠ {f0}"))
            # T0 还原：64 步（fm1_restore_synth）+ micro / fill / 锁（fm1_restore_extras），与写前捕获逐项比对
            if sync_live(s)["sel"] != 0:
                sync_device_select(s, 0)
                seq_wait_steps(s, 0, "⑩b")
            bad = fm1_restore_synth(s, 0, cap["dump"][0], "⑩b")
            (s.ok if not bad else s.fail)("⑩b FM-1 T0 步 == 写前捕获" + ("" if not bad else f" 不符 {bad[:6]}"))
            bad = fm1_restore_extras(s, 0, cap["dump"][0], "⑩b")
            (s.ok if not bad else s.fail)("⑩b FM-1 T0 micro / fill / 锁 == 写前捕获" + ("" if not bad else f" 不符 {bad[:6]}"))
            st10b = seq_stats(s)
            (s.ok if st10b["fail"] - fail10 == 0 and st10b["timed_out"] - to10 == 0 else s.fail)(
                f"⑩ 全段无新增回执失败 / 超时（results_fail +{st10b['fail'] - fail10}、timed_out +{st10b['timed_out'] - to10}）")

        # ---------- ⑪ pattern 工具并入第二行（5D-2 Task 5；原 TRANSPORT 的 ROT / LEN ×2÷2 / UNDO / REDO）----------
        # 两种轨型第二行都有这 5 个按钮（同一 CMD_PATTERN）。COMPANION（FM-1 选中 T0，Now）：清 T0 + 三音种子 ⇒
        # ROT（`FM1 TRACKSTEP` 直读）⇒ ×2 / ÷2（`SYNC LIVE` 的轨 LEN）⇒ UNDO / REDO 往返（步内容 == 写前 / 转后）
        # ⇒ T0 按捕获还原（⑦ 再核）。与 ⑨ / ⑩b 同一条 fail-closed：写前捕获带 STEPWRITE 写不回的内容
        # （`fm1_dump_locked`）⇒ SKIP + WARN、不写 T0；T0 LEN 不在 6..32 ⇒ 段内 FAIL、不写。LOCAL（合成轨 0）：
        # 同一串（真值 `ENG STEP` + `ENG SNAP` len）；鼓轨再点 ROT（真值 `SEQ DSTEP`）。另截屏两种轨型的第二行 +
        # 像素探针。
        def pattern_tap(tool: int, echo: str, hint: str, label: str) -> None:
            xy = seq_tool_xy(tool)
            seq_tap(s, xy, rf'TAP {xy[0]},{xy[1]} page=20 -> {echo} hint="{re.escape(hint)}"\r?$', label)

        def fm1_sig(idxs=SEQ_SIG_IDX) -> tuple:
            return tuple((fm1_trackstep(s, 0, i)["n"], fm1_trackstep(s, 0, i)["note"][0]) for i in idxs)

        def local_sig(idxs=SEQ_SIG_IDX) -> tuple:
            out = []
            for i in idxs:
                e = eng_step(s, 0, i)
                out.append((e["n"], e["note0"], e["time"]))
            return tuple(out)

        def device_len(k: int) -> int:
            s.cmd("SYNC LIVE")
            m = re.search(rf"^SYNC LIVE T{k} step=\d+ len=(\d+)", s.last, re.M)
            return int(m.group(1)) if m else -1

        # --- COMPANION：FM-1 选中 T0（⑩b 收尾已选 0），Now ---
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑪ COMPANION UI seq")
        if sync_live(s)["sel"] != 0:
            sync_device_select(s, 0)
        seq_wait_steps(s, 0, "⑪")
        len0 = sync_wait(lambda: device_len(0), lambda v: 6 <= v <= 32, 5.0)
        t0_locked = fm1_dump_locked(cap["dump"][0])
        if t0_locked:
            ex = fm1_dump_extras(cap["dump"][0])
            s.warn(f"⑪ COMPANION 段 SKIP：FM-1 T0 的写前捕获里有 STEPWRITE 写不回的内容（不可写标志 "
                   f"{[x['idx'] + 1 for x in cap['dump'][0]['steps'] if x['flags'] & ~3] or '无'}；micro {ex[0]} / "
                   f"fill {ex[1]} / 锁 {ex[2]} 条）——fail-closed：本轮不写 T0")
        elif not 6 <= len0 <= 32:
            s.fail(f"⑪ COMPANION T0 LEN={len0}（×2/÷2 的期望依赖它；要求 6..32）")
        else:
            st["t0"] = True  # ⑦ 收口按捕获还原 T0（本段改它的步与 LEN）
            seq_apply(s, "PATTERN 0 3 0", "⑪ 经执行端清 FM-1 T0（pattern 工具的起点）")
            for idx, note in ((0, 60), (2, 64), (4, 67)):
                seq_apply(s, f"STEPWRITE 0 {idx} 1 {note} 0 0 0 0 0 100", f"⑪ T0 步 {idx + 1} 种音符 {note}")
            sig_pre = sync_wait(lambda: fm1_sig(), lambda t: t[4] == (1, 67) and t[0] == (1, 60), 8.0)
            (s.ok if sig_pre[0] == (1, 60) and sig_pre[4] == (1, 67) else s.fail)(
                f"⑪ COMPANION 种子：FM1 TRACKSTEP 步 1/3/5 = {sig_pre[0][1]}/{sig_pre[2][1]}/{sig_pre[4][1]}")
            last_pre = (fm1_trackstep(s, 0, len0 - 1)["n"], fm1_trackstep(s, 0, len0 - 1)["note"][0])
            sig_rot = (last_pre,) + sig_pre[:5]   # 右移一步：步 i ← 步 i−1，步 0 ← 末步
            pattern_tap(SEQ_ROT, "SEQ tool rot", "ROTATED", "⑪ COMPANION ROT")
            got = sync_wait(lambda: fm1_sig(), lambda t: t[1] == sig_pre[0] and t[0] == last_pre, 8.0)
            (s.ok if got == sig_rot else s.fail)(f"⑪ COMPANION ROT：步内容右移一步 {got}（期望 {sig_rot}）")
            pattern_tap(SEQ_UNDO, "SEQ tool undo", "UNDONE", "⑪ COMPANION UNDO（撤 ROT）")
            back = sync_wait(lambda: fm1_sig(), lambda t: t == sig_pre, 8.0)
            (s.ok if back == sig_pre else s.fail)(f"⑪ COMPANION UNDO 往返：步内容 == 写前 {back}")
            pattern_tap(SEQ_REDO, "SEQ tool redo", "REDONE", "⑪ COMPANION REDO（重做 ROT）")
            again = sync_wait(lambda: fm1_sig(), lambda t: t[1] == sig_pre[0] and t[0] == last_pre, 8.0)
            (s.ok if again == sig_rot else s.fail)(f"⑪ COMPANION REDO：步内容 == 转后 {again}")
            pattern_tap(SEQ_UNDO, "SEQ tool undo", "UNDONE", "⑪ COMPANION UNDO（回写前）")
            (s.ok if sync_wait(lambda: fm1_sig(), lambda t: t == sig_pre, 8.0) == sig_pre else s.fail)(
                "⑪ COMPANION 收尾：步内容回到写前")
            pattern_tap(SEQ_LEN_X2, r"SEQ tool lenx2 len=\d+", "LEN SENT", "⑪ COMPANION LEN x2")
            lx2 = sync_wait(lambda: device_len(0), lambda v: v == len0 * 2, 8.0)
            (s.ok if lx2 == len0 * 2 else s.fail)(f"⑪ COMPANION LEN x2：SYNC LIVE T0 len={lx2}（期望 {len0 * 2}）")
            def step_sig(i: int) -> tuple:
                e = fm1_trackstep(s, 0, i)
                return (e["n"], e["note"][0], e["time"])
            # ×2 把 0..len0−1 复制到 len0..2·len0−1（复制偏移是**入口 LEN**，不是固定的 16：⑨ 收口
            # 会把入口 LEN 写回（本机 8），硬编码 16 只在入口 LEN=16 时成立）。
            copied = sync_wait(lambda: tuple(step_sig(len0 + i) for i in range(len0)),
                               lambda t: t[0] == step_sig(0), 8.0)
            orig = tuple(step_sig(i) for i in range(len0))
            (s.ok if copied == orig else s.fail)(
                f"⑪ COMPANION LEN x2：FM1 TRACKSTEP 步 {len0 + 1}..{len0 * 2} == 步 1..{len0}（复制语义）"
                + ("" if copied == orig else f"：{copied} ≠ {orig}"))
            pattern_tap(SEQ_LEN_D2, r"SEQ tool lend2 len=\d+", "LEN SENT", "⑪ COMPANION LEN ÷2")
            ld2 = sync_wait(lambda: device_len(0), lambda v: v == len0, 8.0)
            (s.ok if ld2 == len0 else s.fail)(f"⑪ COMPANION LEN ÷2：SYNC LIVE T0 len={ld2}（期望 {len0}）")
            bad = fm1_restore_synth(s, 0, cap["dump"][0], "⑪")
            (s.ok if not bad else s.fail)("⑪ COMPANION T0 步 == 写前捕获" + ("" if not bad else f" 不符 {bad[:6]}"))
            bad = fm1_restore_extras(s, 0, cap["dump"][0], "⑪")
            (s.ok if not bad else s.fail)("⑪ COMPANION T0 micro / fill / 锁 == 写前捕获" + ("" if not bad else f" 不符 {bad[:6]}"))

        # --- LOCAL：合成轨 0 ---
        s.cmd("SYNC MODE")
        if "mode=local" not in s.last:
            s.cmd("SYNC MODE local")
            s.expect(r"^SYNC MODE mode=local", "⑪ 回 LOCAL")
        select_track(s, SEQ_TRACK)   # MIXER 页的选轨条路径（会把页面切到 MIXER）
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑪ LOCAL UI seq")
        seq_set_track_param(s, SEQ_TRACK, SEQ_LEN_ID, 16, "⑪ 轨 0 LEN 16")
        pattern_clear(s, SEQ_TRACK, "⑪ LOCAL 清轨 0")
        for idx, note in ((0, 60), (2, 64), (4, 67)):
            seq_apply(s, f"STEPWRITE 0 {idx} 1 {note} 0 0 0 0 0 100", f"⑪ 本地步 {idx + 1} 种音符 {note}")
        pre = local_sig()
        (s.ok if pre[0] == (1, 60, 0) and pre[4] == (1, 67, 0) else s.fail)(
            f"⑪ LOCAL 种子：ENG STEP 步 1/3/5 = {pre[0]}/{pre[2]}/{pre[4]}")
        img = s.capture("seq-row2-synth")
        row_y = seq_tool_xy(SEQ_ROT)[1]
        for t, name in ((SEQ_ROT, "ROT"), (SEQ_LEN_X2, "x2"), (SEQ_LEN_D2, "/2"), (SEQ_UNDO, "UNDO"),
                        (SEQ_REDO, "REDO")):
            cx, cy = seq_tool_xy(t)
            s.probe(img, f"⑪ 第二行 {name}（合成轨）= UI_PANEL_HI",
                    cx - SEQ_TOOL_W[t] // 2 + 4, cy, C_PANEL_HI)
        s.probe_region(img, "⑪ 第二行 ROT 有白字", (seq_tool_xy(SEQ_ROT)[0] - 20, row_y - 10,
                                                  seq_tool_xy(SEQ_ROT)[0] + 20, row_y + 10), C_TEXT, 8, 20)
        e_last = eng_step(s, SEQ_TRACK, 15)
        last_local = (e_last["n"], e_last["note0"], e_last["time"])
        rot_expect = (last_local,) + pre[:5]   # 右移一步：步 i ← 步 i−1，步 0 ← 末步（LEN 16 的末步 = REST）
        pattern_tap(SEQ_ROT, "SEQ tool rot", "ROTATED", "⑪ LOCAL ROT")
        rot = local_sig()
        (s.ok if rot == rot_expect else s.fail)(f"⑪ LOCAL ROT：步内容右移一步 {rot}（期望 {rot_expect}）")
        pattern_tap(SEQ_UNDO, "SEQ tool undo", "UNDONE", "⑪ LOCAL UNDO")
        (s.ok if local_sig() == pre else s.fail)("⑪ LOCAL UNDO：ENG STEP == 写前")
        pattern_tap(SEQ_REDO, "SEQ tool redo", "REDONE", "⑪ LOCAL REDO")
        (s.ok if local_sig() == rot else s.fail)("⑪ LOCAL REDO：ENG STEP == 转后")
        pattern_tap(SEQ_UNDO, "SEQ tool undo", "UNDONE", "⑪ LOCAL UNDO（回写前）")
        (s.ok if local_sig() == pre else s.fail)("⑪ LOCAL UNDO 往返：ENG STEP == 写前")
        pattern_tap(SEQ_LEN_X2, "SEQ tool lenx2 len=32", "LEN 32", "⑪ LOCAL LEN x2")
        lx = local_len(s, SEQ_TRACK)
        (s.ok if lx == 32 else s.fail)(f"⑪ LOCAL LEN x2：ENG SNAP len={lx}（期望 32）")
        e = eng_step(s, SEQ_TRACK, 16)
        (s.ok if e["n"] == 1 and e["note0"] == 60 else s.fail)(
            f"⑪ LOCAL LEN x2：步 17 是图案的复制（n={e['n']} note0={e['note0']}，期望 1/60）")
        pattern_tap(SEQ_LEN_D2, "SEQ tool lend2 len=16", "LEN 16", "⑪ LOCAL LEN ÷2")
        lx = local_len(s, SEQ_TRACK)
        (s.ok if lx == 16 else s.fail)(f"⑪ LOCAL LEN ÷2：ENG SNAP len={lx}（期望 16）")

        # --- LOCAL：鼓轨（5 个 pattern 工具同样可用；ROT 用 `SEQ DSTEP` 真值）---
        select_track(s, SEQ_DRUM_TRACK)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑪ LOCAL UI seq（鼓轨）")
        seq_apply(s, "DSTEP 0 1 0 0", "⑪ 鼓轨步 1 KICK ON")
        d0 = seq_dstep(s, 0)["on"]
        dlen = local_len(s, SEQ_DRUM_TRACK)
        dlast = seq_dstep(s, dlen - 1)["on"]   # 旋转一步：步 1 ← 步 0、步 0 ← 步 LEN−1
        img = s.capture("seq-row2-drum")
        for t, name in ((SEQ_ROT, "ROT"), (SEQ_LEN_X2, "x2"), (SEQ_LEN_D2, "/2"), (SEQ_UNDO, "UNDO"),
                        (SEQ_REDO, "REDO")):
            cx, cy = seq_tool_xy(t)
            s.probe(img, f"⑪ 第二行 {name}（鼓轨）= UI_PANEL_HI",
                    cx - SEQ_TOOL_W[t] // 2 + 4, cy, C_PANEL_HI)
        s.probe(img, "⑪ 鼓轨第二行 SEL 位 = UI_PANEL（合成轨专有按钮不画）",
                SEQ_TOOL_X0 + 20, seq_tool_xy(SEQ_SEL)[1], C_PANEL)
        (s.ok if d0 & 1 else s.fail)(f"⑪ 鼓轨种子：SEQ DSTEP 步 1 KICK 开（on=0x{d0:04X}）")
        pattern_tap(SEQ_ROT, "SEQ tool rot", "ROTATED", "⑪ 鼓轨 ROT")
        (s.ok if seq_dstep(s, 1)["on"] == d0 and seq_dstep(s, 0)["on"] == dlast else s.fail)(
            f"⑪ 鼓轨 ROT：步 2 = 原步 1（0x{d0:04X}）、步 1 = 原末步（0x{dlast:04X}；len={dlen}）")
        pattern_tap(SEQ_UNDO, "SEQ tool undo", "UNDONE", "⑪ 鼓轨 UNDO")
        (s.ok if seq_dstep(s, 0)["on"] & 1 else s.fail)("⑪ 鼓轨 UNDO：步 1 KICK 回开")
        pattern_tap(SEQ_LEN_X2, "SEQ tool lenx2 len=32", "LEN 32", "⑪ 鼓轨 LEN x2")
        (s.ok if local_len(s, SEQ_DRUM_TRACK) == 2 * dlen else s.fail)(
            f"⑪ 鼓轨 LEN x2：ENG SNAP len={local_len(s, SEQ_DRUM_TRACK)}（期望 {2 * dlen}）")
        (s.ok if seq_dstep(s, dlen)["on"] == d0 else s.fail)(
            f"⑪ 鼓轨 LEN x2：SEQ DSTEP 步 {dlen + 1} 的 on=0x{seq_dstep(s, dlen)['on']:04X} == 步 1（0x{d0:04X}）")
        pattern_tap(SEQ_UNDO, "SEQ tool undo", "UNDONE", "⑪ 鼓轨 UNDO（撤 LEN x2）")
        (s.ok if local_len(s, SEQ_DRUM_TRACK) == dlen and seq_dstep(s, 0)["on"] == d0 else s.fail)(
            "⑪ 鼓轨 UNDO：LEN 与步 1 回写前")
        select_track(s, SEQ_TRACK)
    except InjectError as e:
        s.fail(f"场景中断：{e}")
    finally:
        try:
            restore()
        except Exception as e:  # noqa: BLE001 — 还原自身出错也要走到 runner 的 LIVEHASH 核对
            s.fail(f"还原异常：{e!r}")


STEP_EDIT_PITCH = 60          # ①–⑤ 的音高光标起点（C4：空轨 FIT 的可见行）


def run_step_edit(s: Session) -> None:
    """step_edit 场景（5D-1b Task 9b：旧 STEP 页 ②a–②g 的卷帘版重写；两模式）：Sequencer 页钢琴卷帘上的加删 / LEN 变化 /
    深步态显示 / 播放头 / 音名擦除 / COMPANION 的 Now·Late·重载确认。

    ⓪ 前提：FM-1 已接（link=ready proto=12；⑤⑥ 的 COMPANION 段需要）；入口模式归一 LOCAL、停走带；Tab5 入口快照（页 / 选中轨 /
       步窗 `UI WINDOW` / autosave / `LIVEHASH`）；**写前捕获** `fm1-orig-<时间戳>.txt`（fm1_capture(steps=True)：四轨 64 步 +
       micro / fill / 锁 + 参数 / 电平 / LIVE）——第一条写之前落盘；`STORE AUTO OFF`；队列计数基线；工作工程快照 `STORE PROJ SAVE 3`
       从 ① 开括号（包住全部本地写）。
    ① 默认窗口加删（LOCAL，合成轨 0，LEN 16；真值 `ENG STEP` + `SEQ NOTES`，页内态 `UI ROLL`）：清轨 → 离开 SEQ 组再回来（页面重建）⇒
       FIT 几何 == `roll_fit` 镜像、工具态归一（SEL / TIE / Q / ♪）⇒ 键列点选音高、表头点选步 ⇒ ♪ = 4 点空格加音（NOTE + 3×TIE、其后休止；
       截屏 `roll-add`：音符条轨色 / 跨 4 步 / 光标描边 / 像素宽度）⇒ 点音符条第 3 步 ⇒ 删整音、♪ 记住音长 ⇒ 键盘 ←/→/↑/↓ 光标 +
       ENTER 加 / 删（和弦、逐个摘掉）⇒ 表头点选步 + 第二行 `STEP n` 打开 / 关闭步对话框。
    ② LEN 8 / 32（LOCAL，console `PARAM P_SLEN`；收尾回 16）：LEN 8 ⇒ 第 9 列起不画表头、无横滚余量（`UI SCROLL` 钳 0）、♪ = 4 在末步
       点加 ⇒ 截断成 1 步（LEN 之外无 TIE；截屏 `roll-len8`）；LEN 32 ⇒ 横滚上限 = 键列 + 32×格宽 − 页宽（`UI SCROLL` + `UI ROLL`）、
       滚后 x=96 的表头 = 步 14、末两步的 4 步音截断成 2 / 1、改 LEN 后 TAP FIT 的几何 == 镜像（横滚钳在上限；截屏 `roll-len32`）。
    ③ 深步态在卷帘上的样子（LOCAL；Sloop Go 同款）：TIE 链 = 一条长条（像素宽度 ≈ 4 格）、重音 = 顶部亮条、和弦 = 同一列两条音高行
       （截屏 `roll-span` + `roll_bar_run`）；SLIDE / NUDGE / FILL 不画在卷帘上（滑音条顶部仍是轨色）——经步对话框的回显读数断言
       （SLIDE / NUDGE / FILL 芯片的 TAP 回显 + `ENG STEP` flags / micro / fill；截屏 `stepdlg-slide`）。
    ④ 播放头（LOCAL，轻量）：PLAY ⇒ `roll-play` 截屏的播放头列（表头强调色 + 列着色）⇒ STOP。
    ⑤ Aa + a–g 按音名擦除光标步：⑤a LOCAL（合成轨 0，真值 `ENG STEP`）——两音步只摘匹配的一根（截屏 `roll-erase`：被摘的行回行底、
       留下的仍是轨色）、无匹配音级 ⇒ 步逐字段不变、跨八度一起摘、鼓轨（本地选中轨 3）空操作；⑤b COMPANION（FM-1 选中 T0；真值
       `FM1 TRACKSTEP` / `FM1 DRUMSTEP` 直读 + `SYNC STATS` 入队计数）——同一套键：两音步只摘一根（正好 1 条步写、成功回执）、无匹配
       ⇒ 设备步逐字段不变且不入队（截屏 `roll-erase-fm1`）、设备选中鼓轨时空操作；T0 的写前捕获带 STEPWRITE 写不回的内容 ⇒ ⑤b 整段
       SKIP（WARN，fail-closed，同 seq ⑨）。
    ⑥ COMPANION 两模式（FM-1 选中 T0；真值 `FM1 TRACKSTEP` 直读 + `SYNC DRAFT` + `SYNC STEPS` + `SYNC STATS`）：⑥a Now——点加 /
       拖音身即时下发；⑥b Late——点按 / 拖动只进草稿（`SYNC DRAFT` 位图与草稿步 = 新值、设备不变、不入队；`SEQ NOTES` 与卷帘画的是草稿，
       截屏 `roll-store`）⇒ SEND ⇒ 正好 64 条、设备 == 草稿；⑥c `SYNC SIMRELOAD 0`（外源 RELOAD 的测试钩子：步数据区整轨重读
       `loads` +1、有草稿的轨置位）⇒ SEND 弹重载确认（截屏 `reload-confirm`）⇒ CANCEL（草稿留着、没发）/ SEND（发完清位：下一次 SEND
       不再确认）/ DISCARD（只丢这一轨的草稿、卷帘按重读的设备步重画，截屏 `roll-reload`；之后 SEND 不再确认）；T0 步 + extras 按捕获还原。
    ⑦ STEP_CHANGED 刷新：console 没有绕过执行端直写 FM-1 步的命令 ⇒ 设备端改一步只能由操作员在 FM-1 面板上做——本轮记
       WAITING_OPERATOR 待办（`s.deferred`：不是 PASS），verification-gates 登记为操作员待办。
    ⑧ 收尾：FM-1 四轨步 + extras 经执行端按捕获还原并逐项核对、参数 / 电平 / mute·solo / 选中轨 == 捕获、Now/Late 回 Now、模式回入口；
       本地工程经 `STORE PROJ LOAD 3` 还原（LIVEHASH 逐位 == 快照）；工具态归一（♪ 1 / Q 关 / TIE 关 / SEL 关）、步窗 == 入口、
       选中轨 / 页 / autosave 回入口；runner 级 LIVEHASH 入口==出口。"""

    def hdr_tap(col: int, want: int, label: str) -> None:
        """点 x = 键列右缘起第 col（0 起）个表头格 ⇒ 选中绝对步 want（1 起）。表头点按不产生新提示，但邮箱里可能还有上一条
        （≈2.4 s 内）⇒ 提示段可选。"""
        xy = seq_hdr_xy(col)
        seq_tap(s, xy, rf"TAP {xy[0]},{xy[1]} page=20 -> SEQ header step={want}( hint=\"[^\"]*\")?\r?$", label)

    def notes_set() -> set:
        s.cmd("SEQ NOTES")
        return {(int(a), int(b), int(c)) for a, b, c in re.findall(r"\((\d+),(\d+),(\d+)\)", s.last)}

    def aa_down(tag: str) -> None:
        s.cmd(f"KEY 0x{KEY_AA:02X} down")
        s.expect(rf"^KEY 0x{KEY_AA:02X} down ", f"{tag} Aa 按下")
        s.cmd("STATE SNAP")
        s.expect_int(r"layer_held=0x([0-9A-Fa-f]+)", 2, f"{tag} Aa 按住（EDIT 层）")

    def aa_up(tag: str) -> None:
        s.cmd(f"KEY 0x{KEY_AA:02X} up")
        s.expect(rf"^KEY 0x{KEY_AA:02X} up ", f"{tag} Aa 松开")
        s.cmd("STATE SNAP")
        s.expect_int(r"layer_held=0x([0-9A-Fa-f]+)", 0, f"{tag} Aa 松开后 layer_held=0")

    def erase_key(name: str, tag: str) -> None:
        code, _cls = KEY_ERASE[name]
        s.cmd(f"KEY 0x{code:02X} down")
        s.expect(rf"^KEY 0x{code:02X} down ", f"{tag} Aa+{name}")
        s.cmd(f"KEY 0x{code:02X} up")
        s.expect(rf"^KEY 0x{code:02X} up ", f"{tag} {name} 松开")

    # ---- 入口快照 ----
    s.cmd("UI")
    m = re.search(r"UI page=(\w+) \((\d+)\)", s.last)
    entry_page = (m.group(1), m.group(2))
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    s.cmd("STORE STATS")
    auto0 = s.snap_int(r"autosave=(\d)")
    s.cmd("UI WINDOW")
    win0 = next((l.strip() for l in s.last.splitlines() if l.startswith("UI WINDOW")), "")
    ensure_stopped(s)
    entry_hash = live_hash(s)
    resets0 = s.resets
    st = {"cap": None, "fm1": False, "mode0": "local"}

    def restore() -> None:
        """收口：FM-1 → 本地工程 → Tab5 入口。每一步各自兜住异常——一步失败不跳过后面的还原。"""
        def step(name, fn):
            try:
                fn()
            except InjectError as e:
                s.fail(f"⑧ 收口·{name}未完成：{e}" + (" —— FM-1 若未还原，先按捕获文件手动还原再允许任何重跑"
                                                       if "FM-1" in name else ""))

        def release():
            """无条件先放开执行端（丢弃还扣在队列里的请求并解除 HOLD），再做步还原。"""
            s.ser.reset_input_buffer()
            s.cmd("SYNC FLUSH", timeout=10.0)
            s.cmd("SYNC HOLD off")
            s.expect(r"^SYNC HOLD off", "⑧ 收口：解除 HOLD")
            time.sleep(0.5)

        def fm1_side():
            m_ = sync_wait(lambda: sync_mode(s), lambda x: x["valid"] == 1 and x["stale"] == 0, SYNC_LINK_S)
            if not (m_["valid"] == 1 and m_["stale"] == 0):
                raise InjectError(f"FM-1 链路/快照不可用（{m_}）——无法还原！先按 {st['cap']['path'].name} 手动还原")
            s.cmd("SYNC MODE companion")
            s.expect(r"^SYNC MODE mode=companion", "⑧ 收口：进入 COMPANION")
            if sync_live(s)["playing"] == 1:
                seq_apply(s, "STOP", "⑧ 收口：FM-1 停走带")
            fm1_restore_all_tracks(s, st["cap"], "⑧ 收口")
            for k in range(4):
                bad = fm1_stepdump_diff(st["cap"]["dump"][k], fm1_stepdump(s, k))
                (s.ok if not bad else s.fail)(f"⑧ 收口：FM-1 T{k} 步 / extras == 写前捕获"
                                              + ("" if not bad else f" 不符 {bad[:5]}"))
            if sync_live(s)["sel"] != st["cap"]["sel"]:
                sync_device_select(s, st["cap"]["sel"])
            bad = fm1_diff(s, st["cap"])
            (s.ok if not bad else s.fail)("⑧ 收口：FM-1 参数 / 电平 / mute·solo / 选中轨 == 写前捕获"
                                          + ("" if not bad else f" 不符 {bad[:5]}"))
            seq_apply(s, "MODE 0", "⑧ 收口：Now/Late 回 Now")
            (s.ok if sync_draft(s)["late"] == 0 else s.fail)("⑧ 收口：Now/Late = Now")

        def device_sel():
            """本轮没有写过 FM-1 的步（⑤b/⑥ 被跳过，或在决定写入之前异常终止），但 ⑤b 入口归一可能已经把设备选中轨改到
            轨 0：链路可用时放回捕获值；Late 下遗留的草稿一并丢弃（丢弃全部 = 回 Now，不发请求）。"""
            m_ = sync_wait(lambda: sync_mode(s), lambda x: x["valid"] == 1 and x["stale"] == 0, SYNC_LINK_S)
            if not (m_["valid"] == 1 and m_["stale"] == 0):
                s.ser.note("⑧ 收口：FM-1 链路/快照不可用——设备选中轨未核对，先按捕获文件手动核对")
                return
            if m_["mode"] != "companion":
                s.cmd("SYNC MODE companion")
                s.expect(r"^SYNC MODE mode=companion", "⑧ 收口：进入 COMPANION（核对设备选中轨）")
            if sync_live(s)["playing"] == 1:
                seq_apply(s, "STOP", "⑧ 收口：FM-1 停走带")
            if sync_live(s)["sel"] != st["cap"]["sel"]:
                sync_device_select(s, st["cap"]["sel"])
            (s.ok if sync_live(s)["sel"] == st["cap"]["sel"] else s.fail)(
                f"⑧ 收口：FM-1 选中轨 == 写前捕获（本轮未写 FM-1 的步；sel={sync_live(s)['sel']}）")
            if sync_draft(s)["late"]:
                seq_apply(s, "MODE 2", "⑧ 收口：丢弃遗留草稿回 Now")
            (s.ok if sync_draft(s)["late"] == 0 else s.fail)("⑧ 收口：Now/Late = Now")

        def queue_window():
            base = st.get("stats0")
            if base is None or s.resets != resets0:
                return
            s.cmd("SYNC STATS")
            now = {k: int(re.search(rf"{k}=(\d+)", s.last).group(1)) for k in base}
            (s.ok if now["timed_out"] - base["timed_out"] == 0 and now["dropped"] - base["dropped"] == 0 else s.fail)(
                f"⑧ 收口：全场景无回执超时 / 丢弃（timed_out +{now['timed_out'] - base['timed_out']}、"
                f"dropped +{now['dropped'] - base['dropped']}）")

        if st["cap"] is not None:
            step("场景级队列计数窗口", queue_window)
            if st["fm1"]:   # 只在 ⑤b/⑥ 真的写过 FM-1 时才还原四轨（SKIP 分支 / 写入决策之前异常终止时没写过）
                step("释放执行端（FLUSH + HOLD off）", release)
                step("FM-1 还原与核对", fm1_side)
            else:
                step("设备选中轨核对（本轮未写 FM-1 的步）", device_sel)
            step("捕获文件留存", lambda: s.ser.note(f"写前捕获 {st['cap']['path'].name}"))
        if s.resets != resets0:
            s.ser.note("⑧ 收口：本轮发生截屏复位（Tab5 已从 flash 恢复）——跳过本地工程 / 入口还原与 LIVEHASH 自证")
            return

        def local_side():
            s.cmd("SYNC MODE")
            if re.search(r"mode=companion", s.last):
                s.cmd("SYNC MODE local")
                s.expect(r"^SYNC MODE mode=local", "⑧ 收口：回 LOCAL")
            s.cmd("STATE SNAP")
            if s.snap_int(r"selected_track=(\d+)") != SEQ_TRACK:
                select_track(s, SEQ_TRACK)
            proj_snapshot_close(s, "step_edit.local", 3, "⑧ 收口")

        if "step_edit.local" in s.snapshots:
            step("本地工程还原（工程快照 LOAD）", local_side)

        def tab5_entry():
            s.cmd("SYNC MODE")
            if st["mode0"] == "companion" and not re.search(r"mode=companion", s.last):
                s.cmd("SYNC MODE companion")
                s.expect(r"^SYNC MODE mode=companion", "⑧ 收口：模式回入口（COMPANION）")
            elif st["mode0"] == "local" and re.search(r"mode=companion", s.last):
                s.cmd("SYNC MODE local")
                s.expect(r"^SYNC MODE mode=local", "⑧ 收口：模式回入口（LOCAL）")
            s.cmd("STATE SNAP")
            if s.snap_int(r"selected_track=(\d+)") != entry_sel:
                select_track(s, entry_sel)
            s.cmd(f"UI {entry_page[0]}")
            s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "⑧ 收口：回入口页")
            s.cmd("UI WINDOW")
            win1 = next((l.strip() for l in s.last.splitlines() if l.startswith("UI WINDOW")), "")
            (s.ok if win1 == win0 else s.fail)(f"⑧ 收口：步窗 == 入口（{win1 or '无回显'}）")
            exit_hash = live_hash(s)
            (s.ok if exit_hash == entry_hash else s.fail)(
                f"⑧ 收口：LIVEHASH 入口 {entry_hash:08X} == 出口 {exit_hash:08X}")

        step("Tab5 入口还原", tab5_entry)
        try:
            store_cmd(s, "STORE AUTO ON" if auto0 else "STORE AUTO OFF",
                      r"^STORE AUTO (?:on|off)\r?$", "⑧ 收口：autosave 回入口开关")
        except InjectError as e:
            s.ser.note(f"⑧ 收口 autosave 未恢复：{e}")

    try:
        # ---------- ⓪ 前提 + 写前捕获 + 入口快照 ----------
        s.cmd("FM1 STATUS")
        if not re.search(r"^FM1 STATUS link=ready .*proto=12 .*need_upgrade=0", s.last, re.MULTILINE):
            raise InjectError(f"step_edit 场景要求 FM-1 已接且协议 12：{s.last.strip()[-200:]!r}")
        s.ok("⓪ FM-1 已接：link=ready proto=12 need_upgrade=0")
        m0 = sync_mode(s)
        st["mode0"] = m0["mode"]
        if m0["mode"] != "local":
            s.ser.note(f"⓪ 入口模式为 {m0['mode']}：先切回 LOCAL 拍入口快照（收尾回入口模式）")
            s.cmd("SYNC MODE local")
        snap0 = sync_wait(lambda: sync_snap(s), lambda x: x.get("valid") == 1 and x.get("stale") == 0, 20.0)
        m0 = sync_mode(s)
        (s.ok if m0["mode"] == "local" and m0["valid"] == 1 and m0["stale"] == 0 else s.fail)(
            f"⓪ 入口 SYNC MODE {m0}（LOCAL 且快照 valid=1 stale=0；已等初载）")
        cap = fm1_capture(s, s.out_dir / f"fm1-orig-{s.stamp}.txt", steps=True)
        st["cap"] = cap
        t0 = cap["dump"][0]
        s.ok(f"⓪ 写前捕获已落盘 {cap['path'].name}（第一条写之前；sel={cap['sel']} T0 非空步 "
             f"{[x['idx'] + 1 for x in t0['steps'] if x['n']]} micro 非零 {fm1_dump_extras(t0)[0]} fill 非零 "
             f"{fm1_dump_extras(t0)[1]} 锁 {len(t0['locks'])} 条）")
        store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "⓪ STORE AUTO OFF（本场景免自动存档）")
        select_track(s, SEQ_TRACK)
        base_hash = live_hash(s)   # 选中轨在 LIVEHASH 里：归一后的基线
        if base_hash != entry_hash:
            s.ser.note(f"⓪ 入口选中轨 {entry_sel} ≠ 0：归一后重拍基线（入口 {entry_hash:08X} → 基线 {base_hash:08X}）")
        s.ser.note(f"⓪ 入口快照：页 {entry_page[0]}、选中轨 {entry_sel}、步窗 {win0}、autosave={auto0}、LIVEHASH={entry_hash:08X}")
        s.cmd("SYNC STATS")
        st["stats0"] = {k: int(re.search(rf"{k}=(\d+)", s.last).group(1)) for k in ("timed_out", "dropped")}
        s.ok(f"⓪ 场景级队列计数基线：{st['stats0']}（⑧ 收口核对）")
        proj_snapshot_open(s, "step_edit.local", 3, "⓪")

        def fit_tap(tag: str, late: bool = False) -> None:
            xy = seq_bar_xy(late, SEQ_FIT)   # Store（Late）下 SEND 芯片占位，其后的按钮右移一格
            seq_tap(s, xy, rf'TAP {xy[0]},{xy[1]} page=20 -> SEQ fit hint="FIT"', f"{tag} TAP FIT")
            time.sleep(UI_TICK_S * 3)

        def roll_fit_expect(notes: list, len_: int, tag: str) -> dict:
            """TAP FIT 之后 `UI ROLL` 的行高 / 滚量 == roll_fit 镜像。镜像的横向目标 = 首音列（不钳位，page_seq_roll_fit 的
            口径）；实际滚量由 lv_obj_scroll_to 钳在 内容宽 − 页宽 = max(0, 键列 + LEN×格宽 − 页宽)。"""
            rh_, sx_, sy_ = roll_fit(notes)
            max_sx = max(0, SEQ_LANE_W + len_ * SEQ_CW - UI_INJECT_W)
            sx_ = min(sx_, max_sx)
            R_ = ui_roll(s)
            (s.ok if (R_["rh"], R_["sx"], R_["sy"]) == (rh_, sx_, sy_) else s.fail)(
                f"{tag}：UI ROLL {R_}（期望 rh={rh_} scroll=({sx_},{sy_})）")
            return R_

        def tools_reset(tag: str) -> None:
            """工具态归一（页内静态、跨重建保留）：SEL 关、无选择、TIE 关、Q 关、♪ 1。"""
            R_ = ui_roll(s)
            if R_["sel_mode"]:
                seq_tool_tap(s, SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", f"{tag}：SEL 关")
            if R_["sel"]:
                seq_tool_tap(s, SEQ_SEL, "SEQ tool sel on", "SEL MODE ON", f"{tag}：SEL 开（清残留选择）")
                roll_tap_echo(s, roll_cell_xy(R_, 15, STEP_EDIT_PITCH), 16, STEP_EDIT_PITCH, "clear", 0, 0,
                              f"{tag}：选择态点空格 ⇒ 清选择")
                seq_tool_tap(s, SEQ_SEL, "SEQ tool sel off", "SEL MODE OFF", f"{tag}：SEL 关")
            if R_["tie"]:
                seq_tool_tap(s, SEQ_TIE, "SEQ tool tie off", "TIE LINES OFF", f"{tag}：TIE 关")
            roll_cycle_tool(s, SEQ_LEN, "new_len", (1, 2, 3, 4, 6, 8, 16), lambda v: f"SEQ tool len {v}", f"{tag}：♪ 循环回 1")
            if ui_roll(s)["quant"]:
                roll_cycle_tool(s, SEQ_QUANT, "quant", (0, 2, 4, 8, 16), lambda v: f"SEQ tool quant {v}", f"{tag}：Q 循环回关")
            R_ = ui_roll(s)
            bad = [f"{k}={R_[k]}" for k, v in (("sel_mode", 0), ("sel", 0), ("new_len", 1), ("quant", 0), ("tie", 0)) if R_[k] != v]
            (s.ok if not bad else s.fail)(f"{tag}：工具态归一（SEL 关 / 选择 0 / ♪ 1 / Q 关 / TIE 关）{R_}" + ("" if not bad else f" 不符 {bad}"))

        # ---------- ① 默认窗口加删（LOCAL）----------
        ensure_stopped(s)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "① UI seq（合成轨 0）")
        pattern_clear(s, SEQ_TRACK, "① 清轨 0（加删段从空轨开始）")
        seq_set_track_param(s, SEQ_TRACK, SEQ_LEN_ID, 16, "① 轨 0 LEN 16（默认窗口）")
        s.cmd("UI presets")
        s.expect(r"UI page=presets \(10\)", "① 离开 SEQ 组")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "① 回 SEQ（页面重建 ⇒ 首拍 FIT）")
        time.sleep(UI_TICK_S * 3)
        seq_notes_is(s, "SEQ NOTES n=0", "① 清轨 0 → 离开 SEQ 组 → 回来")
        fit_tap("①")
        R = roll_fit_expect([], 16, "① 空轨 FIT 几何 == roll_fit 镜像")
        tools_reset("① 归一")
        kx, ky = 32, ROLL_TAB_Y + (127 - STEP_EDIT_PITCH) * R["rh"] + R["rh"] // 2 - R["sy"]
        s.cmd(f"TAP {kx} {ky}")
        s.expect(rf"^TAP {kx},{ky} page=20 -> SEQ keys note={STEP_EDIT_PITCH}( hint=\"[^\"]*\")?\r?$", "① 键列点选 ⇒ 音高光标 C4")
        hdr_tap(2, 3, "① 表头点选 ⇒ 选中步 3")
        R = ui_roll(s)
        (s.ok if R["step"] == 2 and R["pitch"] == STEP_EDIT_PITCH else s.fail)(f"① UI ROLL 光标 = (步 3, C4)：{R}")
        for v in (2, 3, 4):
            seq_tool_tap(s, SEQ_LEN, f"SEQ tool len {v}", f"NEW NOTE LEN {v}", f"① ♪ 循环 ⇒ 新音长 {v}")
        roll_tap_echo(s, roll_cell_xy(R, 2, STEP_EDIT_PITCH), 3, STEP_EDIT_PITCH, "add", 0, 0,
                      "① 点空格 ⇒ 加音（♪ = 4）", hint="STEP 3 C4 ADD")
        roll_expect_len(s, SEQ_TRACK, 2, 4, STEP_EDIT_PITCH, "① 加音")
        seq_notes_is(s, "SEQ NOTES n=1 (2,4,60)", "① SEQ NOTES == (2,4,60)")
        hdr_tap(10, 11, "① 光标挪到步 11（截屏的像素量尺不压光标描边）")
        img = s.capture("roll-add")
        col0 = SEQ_LANE_W - R["sx"]                       # sx = 0：列 c 的左缘 = col0 + c×格宽
        row = ROLL_TAB_Y + (127 - STEP_EDIT_PITCH) * R["rh"] - R["sy"]   # 音高 60 的行顶
        btop, bar_h = row + 2, R["rh"] - 4                # 音符条顶 / 高（page_seq_roll.c：rh − 4，上下各留 2）
        bx = col0 + 2 * SEQ_CW + 1                        # 音符条左缘 = 列左缘 + 1
        s.probe(img, "① 音符条 = 轨色（轨 0 蓝）", bx + 30, btop + 5, C_BLUE)
        s.probe(img, "① 音符条跨 4 步（第 4 步仍是轨色）", bx + 3 * SEQ_CW + 20, btop + 5, C_BLUE)
        s.probe(img, "① 音符条第 5 步回到行底（音长 4：第 5 步没有音）", bx + 4 * SEQ_CW + 20, btop + 5, C_PANEL)
        s.probe(img, "① 键盘光标 = 选中步 11 × 音高 60 的格（2px UI_TEXT，格顶）", col0 + 10 * SEQ_CW + 1, row, C_TEXT)
        run = roll_bar_run(img, bx + 8, btop + bar_h // 2, C_BLUE, col0 + 2 * SEQ_CW, col0 + 6 * SEQ_CW)
        (s.ok if run is not None and run[0] <= bx + 10 and bx + 4 * SEQ_CW - 10 <= run[1] <= bx + 4 * SEQ_CW - 1 else s.fail)(
            f"① 音符条的像素范围（行中线上的连续轨色段）：{run}（左端 {bx} 起留 ≤10px 把手；右端 ≈ {bx + 4 * SEQ_CW - 1}"
            f"= 4 格 = {4 * SEQ_CW} 宽）")
        roll_tap_echo(s, roll_cell_xy(R, 4, STEP_EDIT_PITCH), 3, STEP_EDIT_PITCH, "remove", 0, 0,
                      "① 点音符条第 3 步 ⇒ 删整音（回显起点步 3）", hint="STEP 3 C4 DEL")
        for k in range(4):
            roll_expect_step(s, SEQ_TRACK, 2 + k, 0, 0, 2, f"① 删后（步 {3 + k}）")
        seq_notes_is(s, "SEQ NOTES n=0", "① 删后 SEQ NOTES n=0")
        R = ui_roll(s)
        (s.ok if R["step"] == 2 and R["new_len"] == 4 else s.fail)(f"① 删后光标 = 音符起点步 3、♪ 记住被点中音的长度 4：{R}")
        # 键盘：←/→/↑/↓ 光标 + ENTER 加 / 删（♪ 回 1：每个音 1 步）
        roll_cycle_tool(s, SEQ_LEN, "new_len", (1, 2, 3, 4, 6, 8, 16), lambda v: f"SEQ tool len {v}", "① ♪ 循环回 1")
        key(s, SOUND_KEY_RIGHT, "down", "STEP 4 C4", "① → ⇒ 步 4（提示 STEP 4 C4）")
        key(s, SOUND_KEY_RIGHT, "up")
        key(s, SOUND_KEY_UP, "down", "STEP 4 C#4", "① ↑ ⇒ 音高光标 61（提示 STEP 4 C#4）")
        key(s, SOUND_KEY_UP, "up")
        key(s, SEQ_KEY_ENTER, "down", "STEP 4 C#4 ADD", "① ENTER ⇒ 光标处加音")
        key(s, SEQ_KEY_ENTER, "up")
        roll_expect_step(s, SEQ_TRACK, 3, 1, 61, 0, "① ENTER 加的音")
        roll_expect_step(s, SEQ_TRACK, 4, 0, 0, 2, "① 其后一步休止")
        seq_notes_is(s, "SEQ NOTES n=1 (3,1,61)", "① SEQ NOTES == (3,1,61)")
        R = ui_roll(s)
        (s.ok if R["step"] == 3 and R["pitch"] == 61 else s.fail)(f"① UI ROLL 光标 = (步 4, C#4)：{R}")
        key(s, SOUND_KEY_DOWN, "down", "STEP 4 C4", "① ↓ ⇒ 音高光标 60")
        key(s, SOUND_KEY_DOWN, "up")
        key(s, SEQ_KEY_ENTER, "down", "STEP 4 C4 ADD", "① ENTER ⇒ 同一步再加一个音高")
        key(s, SEQ_KEY_ENTER, "up")
        e = eng_step(s, SEQ_TRACK, 3)
        (s.ok if e["n"] == 2 and {e["note0"], e["note1"]} == {60, 61} else s.fail)(
            f"① 两音步：ENG STEP 0 3 n={e['n']} note={e['note0']},{e['note1']}（期望 n=2 {60, 61}）")
        (s.ok if notes_set() == {(3, 1, 61), (3, 1, 60)} else s.fail)("① SEQ NOTES == {(3,1,61) (3,1,60)}（与 ENG STEP 同源）")
        key(s, SEQ_KEY_ENTER, "down", "STEP 4 C4 DEL", "① 再 ENTER ⇒ 删掉光标音高（C4）")
        key(s, SEQ_KEY_ENTER, "up")
        roll_expect_step(s, SEQ_TRACK, 3, 1, 61, 0, "① 和弦只摘一根（留 C#4）")
        key(s, SOUND_KEY_UP, "down", "STEP 4 C#4", "① ↑ ⇒ 回 C#4")
        key(s, SOUND_KEY_UP, "up")
        key(s, SEQ_KEY_ENTER, "down", "STEP 4 C#4 DEL", "① ENTER ⇒ 删掉最后一根")
        key(s, SEQ_KEY_ENTER, "up")
        roll_expect_step(s, SEQ_TRACK, 3, 0, 0, 2, "① 删后（步 4）")
        key(s, SOUND_KEY_LEFT, "down", "STEP 3 C#4", "① ← ⇒ 步 3")
        key(s, SOUND_KEY_LEFT, "up")
        seq_notes_is(s, "SEQ NOTES n=0", "① 方向键与 ENTER 往返后 SEQ NOTES n=0")
        R = ui_roll(s)
        (s.ok if R["step"] == 2 and R["pitch"] == 61 else s.fail)(f"① UI ROLL 光标 = (步 3, C#4)：{R}")
        hdr_tap(5, 6, "① 表头点选 ⇒ 选中步 6")
        (s.ok if ui_roll(s)["step"] == 5 else s.fail)("① UI ROLL：表头点选落页内光标 = 步 6")
        seq_tool_tap(s, SEQ_STEP_BTN, "SEQ step button step=6", "STEP 6", "① 第二行 `STEP 6` 按钮 ⇒ 打开步编辑对话框")
        time.sleep(UI_TICK_S * 2)
        ui_stepdlg(s, "step_synth", 5, "① UI STEPDLG = step_synth step=6")
        s.cmd("UI STEPDLG close")
        s.expect(r"^UI STEPDLG closed", "① UI STEPDLG close")
        pattern_clear(s, SEQ_TRACK, "① 收尾清轨 0")

        # ---------- ② LEN 8 / 32（LOCAL）----------
        seq_set_track_param(s, SEQ_TRACK, SEQ_LEN_ID, 8, "② 轨 0 LEN 8")
        time.sleep(UI_TICK_S * 3)
        fit_tap("② LEN 8")
        R = roll_fit_expect([], 8, "② LEN 8：空轨 FIT 几何")
        for v in (2, 3, 4):
            seq_tool_tap(s, SEQ_LEN, f"SEQ tool len {v}", f"NEW NOTE LEN {v}", f"② ♪ 循环 ⇒ 新音长 {v}")
        roll_tap_echo(s, roll_cell_xy(R, 7, STEP_EDIT_PITCH), 8, STEP_EDIT_PITCH, "add", 0, 0, "② LEN 8：♪ = 4 在末步（步 8）点空格")
        roll_expect_step(s, SEQ_TRACK, 7, 1, STEP_EDIT_PITCH, 0, "② 末步的音")
        roll_expect_step(s, SEQ_TRACK, 8, 0, 0, 2, "② LEN 之外（步 9）无 TIE：♪ 4 被截断成 1 步")
        seq_notes_is(s, "SEQ NOTES n=1 (7,1,60)", "② SEQ NOTES == (7,1,60)（截断成 1 步）")
        img = s.capture("roll-len8")
        hy = SEQ_TAB_Y + SEQ_BAR_H + 8
        s.probe(img, "② LEN 8：第 8 列表头 = 第 2 组底（UI_PANEL_HI）", SEQ_LANE_W + 7 * SEQ_CW + 6, hy, C_PANEL_HI)
        p8 = img.getpixel((SEQ_LANE_W + 8 * SEQ_CW + 6, hy))
        (s.ok if not any(pixel_is(img, (SEQ_LANE_W + 8 * SEQ_CW + 6, hy), c, 10) for c in (C_PANEL, C_PANEL_HI, C_PANEL_SEL))
             else s.fail)(f"② LEN 8：第 9 列起不画表头（x={SEQ_LANE_W + 8 * SEQ_CW + 6} 实测 {p8}，不是表头底色）")
        c7 = roll_cell_xy(R, 7, STEP_EDIT_PITCH)
        s.probe(img, "② LEN 8：末步的音 = 轨色（1 步长）", c7[0], c7[1], C_BLUE)
        run = roll_bar_run(img, c7[0], c7[1], C_BLUE, SEQ_LANE_W + 7 * SEQ_CW, SEQ_LANE_W + 9 * SEQ_CW)
        (s.ok if run is not None and 40 <= run[1] - run[0] + 1 <= SEQ_CW else s.fail)(f"② LEN 8：末步音符条的像素宽度 {run}（≈ 1 格，不跨列）")
        ui_scroll(s, 4000, R["sy"], "② LEN 8：UI SCROLL 横向到头")
        (s.ok if ui_roll(s)["sx"] == 0 else s.fail)("② LEN 8：8 列放得下一屏 ⇒ 横滚钳在 0")
        pattern_clear(s, SEQ_TRACK, "② 清轨 0（LEN 8 的末步音不进 LEN 32 段）")
        seq_set_track_param(s, SEQ_TRACK, SEQ_LEN_ID, 32, "② 轨 0 LEN 32")
        time.sleep(UI_TICK_S * 3)
        max_sx = SEQ_LANE_W + 32 * SEQ_CW - UI_INJECT_W   # 网格宽 = 键列 + 列数×格宽（> 页宽）；滚量上限 = 网格宽 − 页宽
        ui_scroll(s, 4000, R["sy"], "② LEN 32：UI SCROLL 横向到头")
        R = ui_roll(s)
        (s.ok if R["sx"] == max_sx else s.fail)(f"② LEN 32：横滚上限 {R['sx']}（期望 键列 64 + 32×64 − 页宽 1280 = {max_sx}）")
        hdr_tap(0, max_sx // SEQ_CW + 1, "② LEN 32：滚到头后 x=96 的表头")
        ui_scroll(s, 30 * SEQ_CW, R["sy"], "② LEN 32：UI SCROLL 到步 31（同被钳在上限）")
        roll_tap_echo(s, roll_cell_xy(R, 30, STEP_EDIT_PITCH), 31, STEP_EDIT_PITCH, "add", 0, 0, "② LEN 32：♪ = 4 在步 31 点空格")
        roll_expect_len(s, SEQ_TRACK, 30, 2, STEP_EDIT_PITCH, "② 截断成 2 步（到 LEN）")
        roll_tap_echo(s, roll_cell_xy(R, 30, 62), 31, 62, "add", 0, 0, "② LEN 32：步 31 再加 D4")
        roll_expect_step(s, SEQ_TRACK, 30, 2, 60, 0, "② LEN 32：步 31 = C4 + D4")
        roll_expect_step(s, SEQ_TRACK, 31, 0, 0, 1, "② LEN 32：步 32 = TIE")
        roll_expect_step(s, SEQ_TRACK, 32, 0, 0, 2, "② LEN 32：LEN 之外（步 33）休止")
        s.cmd("SEQ NOTES")
        got = notes_set()
        (s.ok if got == {(30, 2, 60), (30, 2, 62)} else s.fail)(
            f"② SEQ NOTES == 两根都截断成 2 步：{sorted(got)}")
        fit_tap("② LEN 32：改 LEN 后")
        R = roll_fit_expect([(30, 2, 60), (30, 2, 62)], 32, "② LEN 32：FIT 几何 == 镜像（横向目标步 31 钳在滚量上限）")
        img = s.capture("roll-len32")
        s.probe(img, "② LEN 32：滚到步 31 附近的音符条（轨色）", *roll_cell_xy(R, 30, STEP_EDIT_PITCH), C_BLUE)
        s.probe(img, "② LEN 32：同一步的第二个音高 D4（轨色）", *roll_cell_xy(R, 30, 62), C_BLUE)
        ui_scroll(s, 0, R["sy"], "② 横滚归零")
        hdr_tap(0, 1, "② 归零后 x=96 的表头 = 步 1")
        pattern_clear(s, SEQ_TRACK, "② 收尾清轨 0")
        seq_set_track_param(s, SEQ_TRACK, SEQ_LEN_ID, 16, "② 轨 0 LEN 回 16")

        # ---------- ③ 深步态在卷帘上的样子（LOCAL）----------
        fit_tap("③ 清轨后 FIT")
        for line, what in (("0 0 1 60 0 0 0 0 1 96", "重音 NOTE{60} 4 步（NOTE + TIE×2 + 第 4 步）"),
                           ("0 1 0 0 0 0 0 1 0 96", "TIE 2"), ("0 2 0 0 0 0 0 1 0 96", "TIE 3"),
                           ("0 3 0 0 0 0 0 1 0 96", "TIE 4"),
                           ("0 4 2 64 67 0 0 0 0 80", "和弦 NOTE{64,67}"),
                           ("0 8 1 72 0 0 0 0 0 100", "单音 NOTE{72}"),
                           ("0 12 1 55 0 0 0 0 2 100", "滑音 NOTE{55}（flags = SLIDE）"), ("0 13 0 0 0 0 0 1 0 96", "TIE（滑音的第 2 步）")):
            seq_apply(s, f"STEPWRITE {line}", f"③ 种子：{what}")
        for line in ("MICRO 0 12 -3", "FILL 0 12 1"):
            seq_apply(s, line, f"③ 种子：{line}（NUDGE / FILL 不画在卷帘上）")
        time.sleep(UI_TICK_S * 3)
        seed = [(0, 4, 60), (4, 1, 64), (4, 1, 67), (8, 1, 72), (12, 2, 55)]
        s.cmd("SEQ NOTES")
        (s.ok if notes_set() == set(seed) else s.fail)(
            f"③ SEQ NOTES == 种子（TIE 并成长度、和弦逐音）：{sorted(notes_set())}")
        fit_tap("③")
        R = roll_fit_expect(seed, 16, "③ FIT 几何 == roll_fit 镜像")

        def yrow(p: int) -> int:   # 音高 p 的行顶（屏幕 y）
            return ROLL_TAB_Y + (127 - p) * R["rh"] - R["sy"]

        img = s.capture("roll-span")
        col0 = SEQ_LANE_W - R["sx"]
        btop, bar_h = yrow(60) + 2, R["rh"] - 4
        run = roll_bar_run(img, col0 + 8, btop + bar_h // 2, C_BLUE, col0, col0 + 8 * SEQ_CW)
        (s.ok if run is not None and run[0] <= col0 + 10 and col0 + 4 * SEQ_CW - 10 <= run[1] <= col0 + 4 * SEQ_CW - 1 else s.fail)(
            f"③ TIE 链画成一条长条：像素段 {run}（左端 {col0 + 1} 起留 ≤10px 把手、右端 ≈ {col0 + 4 * SEQ_CW - 1}"
            f"= 4 格 = {4 * SEQ_CW} 宽；步界处不断开）")
        s.probe(img, "③ TIE 链：步界（第 1/2 步之间）的中线仍是轨色", col0 + SEQ_CW, btop + bar_h // 2, C_BLUE)
        s.probe(img, "③ TIE 链：第 4 步仍是轨色", col0 + 3 * SEQ_CW + 20, btop + bar_h // 2, C_BLUE)
        s.probe(img, "③ 重音 = 顶部亮条（UI_TEXT）", col0 + 32, btop + 1, C_TEXT)
        s.probe(img, "③ 重音亮条之下是轨色", col0 + 1, btop + 3, C_BLUE)
        x4 = col0 + 4 * SEQ_CW + 40
        s.probe(img, "③ 和弦：同一列的 E4 行 = 轨色", x4, yrow(64) + R["rh"] // 2, C_BLUE)
        s.probe(img, "③ 和弦：同一列的 G4 行 = 轨色", x4, yrow(67) + R["rh"] // 2, C_BLUE)
        s.probe(img, "③ 和弦：两音之间的 F4 白键行仍是行底（UI_PANEL）", x4, yrow(65) + R["rh"] // 2, C_PANEL)
        x12 = col0 + 12 * SEQ_CW + 40
        s.probe(img, "③ 滑音条顶部仍是轨色（SLIDE 不在卷帘上画亮条）", x12, yrow(55) + 3, C_BLUE)
        s.probe(img, "③ 滑音条音身 = 轨色（与普通音一样）", x12, yrow(55) + 2 + (R["rh"] - 4) // 2, C_BLUE)
        d3 = eng_step(s, SEQ_TRACK, 12)
        (s.ok if d3["flags"] == 2 and d3["micro"] == -3 and d3["fill"] == 1 else s.fail)(
            f"③ 滑音步的深步态真值：ENG STEP 0 12 flags={d3['flags']} micro={d3['micro']} fill={d3['fill']}（期望 2 / -3 / 1）")
        # 步对话框的回显读数（芯片 TAP 的回显 = 写后的值 ⇒ 这一跳之前的档位；逐项翻回原值）
        sd_open(s, 12, "step_synth", "③ 步对话框（滑音步）")
        sd_tap(s, sd_rect_xy(SD_SLIDE), r"slide step=13 flags=0", "③ 对话框读数：SLIDE 开着 ⇒ 点一下关（flags 2 → 0）", "SLIDE OFF")
        sd_tap(s, sd_rect_xy(SD_SLIDE), r"slide step=13 flags=2", "③ 对话框：SLIDE 开回", "SLIDE ON")
        sd_tap(s, sd_rect_xy(SD_NUDGE_DN), r"nudge dn step=13 value=-4", "③ 对话框读数：NUDGE = −3 ⇒ −1 格到 −4", "NUDGE -4")
        sd_tap(s, sd_rect_xy(SD_NUDGE_UP), r"nudge up step=13 value=-3", "③ 对话框：NUDGE 回 −3", "NUDGE -3")
        sd_tap(s, sd_rect_xy(SD_FILL[2]), r"fill no fill step=13 value=2", "③ 对话框读数：FILL = FILL ONLY ⇒ 点 NO FILL", "FILL NO FILL")
        sd_tap(s, sd_rect_xy(SD_FILL[1]), r"fill fill step=13 value=1", "③ 对话框：FILL 回 FILL ONLY", "FILL ONLY")
        d3 = eng_step(s, SEQ_TRACK, 12)
        (s.ok if d3["flags"] == 2 and d3["micro"] == -3 and d3["fill"] == 1 else s.fail)(
            f"③ 读数往返后深步态不变：ENG STEP 0 12 flags={d3['flags']} micro={d3['micro']} fill={d3['fill']}")
        time.sleep(UI_TICK_S * 4)
        img = s.capture("stepdlg-slide")
        s.probe(img, "③ 步对话框：SLIDE 芯片选中 = 强调色（下半、避开圆角与字）",
                SEQ_SD_X0 + SD_SLIDE[0] + 44, SEQ_SD_Y0 + SD_SLIDE[1] + 24, C_YELLOW)
        s.probe(img, "③ 步对话框：FILL ONLY 芯片选中 = 强调色",
                SEQ_SD_X0 + SD_FILL[1][0] + 45, SEQ_SD_Y0 + SD_FILL[1][1] + 24, C_YELLOW)
        s.probe(img, "③ 步对话框：ACCENT 芯片未选中 = 次级按钮底（UI_PANEL_HI）",
                SEQ_SD_X0 + SD_ACCENT[0] + 44, SEQ_SD_Y0 + SD_ACCENT[1] + 24, C_PANEL_HI)
        s.probe(img, "③ 步对话框：G3 键有音 = 轨色（轨 0 蓝）", sd_key_xy(55)[0] - 40, sd_key_xy(55)[1] - 16, C_BLUE)
        s.cmd("UI STEPDLG close")
        s.expect(r"^UI STEPDLG closed", "③ UI STEPDLG close")

        # ---------- ④ 播放头（LOCAL）----------
        (s.ok if R["sx"] == 0 else s.fail)(f"④ 播放头探针的前提：横滚 = 0（UI ROLL sx={R['sx']}）")
        roll_playhead_round(s, "④", yrow(62) + R["rh"] // 2)   # D4 白键行、无音符
        pattern_clear(s, SEQ_TRACK, "④ 收尾清轨 0")

        # ---------- ⑤a Aa + a–g 擦除（LOCAL，合成轨 0；真值 ENG STEP）----------
        seq_apply(s, "STEPWRITE 0 4 2 60 65 0 0 0 0 100", "⑤a 种子：步 5 = C4 + F4")
        seq_apply(s, "STEPWRITE 0 6 2 62 74 0 0 0 0 100", "⑤a 种子：步 7 = D4 + D5")
        time.sleep(UI_TICK_S * 3)
        fit_tap("⑤a")
        R = roll_fit_expect([(4, 1, 60), (4, 1, 65), (6, 1, 62), (6, 1, 74)], 16,
                            "⑤a FIT 几何 == 镜像（横向目标步 5：LEN 16 无横滚余量 ⇒ 0）")
        x4 = SEQ_LANE_W + 4 * SEQ_CW + 40 - R["sx"]
        seq_cursor_to(s, 4, "⑤a 光标到步 5（擦音）")
        aa_down("⑤a")
        erase_key("f", "⑤a")                              # 音级 5：只摘 F4
        e = eng_step(s, SEQ_TRACK, 4)
        (s.ok if e["n"] == 1 and e["note0"] == 60 else s.fail)(
            f"⑤a 两音步只摘一根（Aa+f 摘 F4、留 C4）：n={e['n']} note0={e['note0']}")
        seq_notes_is(s, "SEQ NOTES n=3 (4,1,60) (6,1,62) (6,1,74)", "⑤a SEQ NOTES：其余音不变")
        img = s.capture("roll-erase")
        s.probe(img, "⑤a 卷帘：留下的 C4 仍是轨色", x4, yrow(60) + R["rh"] // 2, C_BLUE)
        s.probe(img, "⑤a 卷帘：被摘的 F4 行回到黑键行底（UI_BG）", x4, yrow(65) + R["rh"] // 2, C_BG)
        before = eng_step(s, SEQ_TRACK, 4)
        erase_key("d", "⑤a")                              # 音级 2：步 5 没有 D —— 无匹配
        (s.ok if eng_step(s, SEQ_TRACK, 4) == before else s.fail)("⑤a 无匹配音级 ⇒ 步逐字段不变")
        seq_notes_is(s, "SEQ NOTES n=3 (4,1,60) (6,1,62) (6,1,74)", "⑤a 无匹配后 SEQ NOTES 不变")
        seq_cursor_to(s, 6, "⑤a 光标到步 7（跨八度）")
        erase_key("d", "⑤a")
        roll_expect_step(s, SEQ_TRACK, 6, 0, 0, 2, "⑤a 跨八度：Aa+d 把 D4 与 D5 一起摘掉")
        seq_cursor_to(s, 4, "⑤a 光标回步 5")
        erase_key("c", "⑤a")
        roll_expect_step(s, SEQ_TRACK, 4, 0, 0, 2, "⑤a Aa+c 摘掉剩下的 C4")
        seq_notes_is(s, "SEQ NOTES n=0", "⑤a SEQ NOTES n=0")
        aa_up("⑤a")
        # 鼓轨（本地选中轨 3）：合成轨专用 ⇒ 空操作。对照：合成轨 0 的**光标步**（步 5）播种一个 C4——c 键的音级正对得上，
        # 擦除若错误地落到合成轨，这一步一定会变
        seq_apply(s, "STEPWRITE 0 4 1 60 0 0 0 0 0 100", "⑤a 鼓轨对照：合成轨 0 的步 5 播种 C4")
        select_track(s, SEQ_DRUM_TRACK)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑤a UI seq（本地鼓轨）")
        d0 = seq_dstep(s, 4)
        e0 = eng_step(s, SEQ_TRACK, 4)
        (s.ok if e0["n"] == 1 and e0["note0"] == 60 and e0["time"] == 0 else s.fail)(
            f"⑤a 鼓轨对照的前提：合成轨 0 步 5 = C4（n={e0['n']} note0={e0['note0']}）")
        seq_cursor_to(s, 4, "⑤a 鼓轨光标到步 5")
        aa_down("⑤a 鼓轨")
        erase_key("c", "⑤a 鼓轨")
        aa_up("⑤a 鼓轨")
        (s.ok if seq_dstep(s, 4) == d0 and eng_step(s, SEQ_TRACK, 4) == e0 else s.fail)(
            "⑤a 鼓轨上 Aa+c 是空操作（鼓步与合成轨同步号的光标步都逐字段不变）")
        select_track(s, SEQ_TRACK)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑤a 回合成轨 0")
        tools_reset("⑤a 收尾")

        # ---------- ⑤b Aa + a–g 擦除（COMPANION；FM-1 选中 T0；真值 FM1 TRACKSTEP 直读）----------
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion", "⑤b SYNC MODE companion")
        if sync_draft(s)["late"]:
            seq_apply(s, "MODE 2", "⑤b 入口：丢弃草稿回 Now")
        sync_device_select(s, 0)
        seq_wait_steps(s, 0, "⑤b")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑤b UI seq（FM-1 选中合成轨 0）")
        s.cmd("SYNC LIVE")
        ml = re.search(r"^SYNC LIVE T0 step=\d+ len=(\d+)", s.last, re.M)
        dlen = int(ml.group(1)) if ml else 0
        t0_locked = fm1_dump_locked(cap["dump"][0])

        def settled_c(tag: str) -> None:
            sync_wait_queue(s, timeout=15.0)
            time.sleep(UI_TICK_S * 3)

        def enq() -> int:
            s.cmd("SYNC STATS")
            return int(re.search(r"enqueued=(\d+)", s.last).group(1))

        def dev(idx: int) -> dict:
            return fm1_trackstep(s, 0, idx)

        def draft_step(idx: int) -> dict:
            s.cmd(f"SYNC DRAFT 0 {idx}")
            return step_fields_line(s.last, "SYNC DRAFT ")

        t0_dirty = False
        if t0_locked:
            s.warn(f"⑤b/⑥ COMPANION 段 SKIP：FM-1 T0 的写前捕获里有还原不回的内容（STEPWRITE 写不回的标志：步 "
                   f"{[x['idx'] + 1 for x in cap['dump'][0]['steps'] if x['flags'] & ~3] or '无'}；micro 非零 "
                   f"{fm1_dump_extras(cap['dump'][0])[0]}；fill 非零 {fm1_dump_extras(cap['dump'][0])[1]}；锁 "
                   f"{len(cap['dump'][0]['locks'])} 条）——fail-closed：本轮不写 T0")
        elif dlen < 8:
            s.warn(f"⑤b/⑥ COMPANION 段 SKIP：FM-1 T0 LEN={dlen} < 8（擦音用例需要步 1..8）——本轮不写 T0")
        else:
            t0_dirty = True
            st["fm1"] = True  # 从这一刻起才会写 FM-1（第一条写 = 下面的 CLEAR）；SKIP 分支不触发收口的 FM-1 还原
            seq_apply(s, "PATTERN 0 3 0", "⑤b 经执行端清 FM-1 T0（既有图案没有空步；收尾按捕获还原）")
            sync_wait_queue(s, timeout=30.0)
            time.sleep(0.5)
            d0 = fm1_stepdump(s, 0)
            (s.ok if all(x["n"] == 0 for x in d0["steps"]) else s.fail)(
                f"⑤b CLEAR 后 FM-1 T0 全部休止（非空步 {[x['idx'] + 1 for x in d0['steps'] if x['n']]}）")
            seq_apply(s, "STEPWRITE 0 4 2 60 65 0 0 0 0 100", "⑤b 种子：FM-1 T0 步 5 = C4 + F4")
            settled_c("⑤b")
            d = dev(4)
            (s.ok if d["n"] == 2 and sorted(d["note"][:2]) == [60, 65] else s.fail)(
                f"⑤b FM1 TRACKSTEP 5 == 种子（n={d['n']} note={d['note']}）")
            fit_tap("⑤b")
            R = roll_fit_expect([(4, 1, 60), (4, 1, 65)], dlen, "⑤b 卷帘几何 == 镜像（步数据区 == 设备）")
            x4 = SEQ_LANE_W + 4 * SEQ_CW + 40 - R["sx"]

            def yrow_c(p: int) -> int:
                return ROLL_TAB_Y + (127 - p) * R["rh"] - R["sy"]

            seq_cursor_to(s, 4, "⑤b 光标到步 5（擦音）")
            aa_down("⑤b")
            base, fail_c = enq(), seq_stats(s)["fail"]
            erase_key("f", "⑤b")
            settled_c("⑤b")
            d = dev(4)
            src = sync_step(s, 4)
            (s.ok if d["n"] == 1 and d["note"][0] == 60 else s.fail)(
                f"⑤b 两音步只摘一根（FM1 TRACKSTEP 5：n={d['n']} note={d['note']}）")
            (s.ok if src["n"] == d["n"] and src["note"] == d["note"] and src["time"] == d["time"] and src["flags"] == d["flags"]
             else s.fail)(f"⑤b Tab5 步数据区（SYNC STEPS 4）== 设备：src n={src['n']} note={src['note']}")
            stt = seq_stats(s)
            (s.ok if stt["enqueued"] - base == 1 and stt["fail"] - fail_c == 0 else s.fail)(
                f"⑤b 擦一根音 = 正好 1 条步写入队、无失败回执（enqueued +{stt['enqueued'] - base} results_fail +{stt['fail'] - fail_c}）")
            img = s.capture("roll-erase-fm1")
            s.probe(img, "⑤b 卷帘（设备步）：留下的 C4 = 轨色", x4, yrow_c(60) + R["rh"] // 2, C_BLUE)
            s.probe(img, "⑤b 卷帘（设备步）：被摘的 F4 行回黑键行底", x4, yrow_c(65) + R["rh"] // 2, C_BG)
            before = dev(4)
            base = enq()
            erase_key("d", "⑤b")                          # 无匹配：页内不发
            settled_c("⑤b")
            (s.ok if dev(4) == before else s.fail)("⑤b 无匹配音级 ⇒ FM-1 步逐字段不变（FM1 TRACKSTEP 5）")
            (s.ok if enq() == base else s.fail)(f"⑤b 无匹配音级不入队（enqueued {base} → {enq()}）")
            erase_key("c", "⑤b")
            settled_c("⑤b")
            (s.ok if dev(4)["n"] == 0 else s.fail)("⑤b Aa+c 摘掉剩下的 C4")
            aa_up("⑤b")
            # 设备选中鼓轨：空操作（合成轨专用；鼓步直读不变、不入队）
            sync_device_select(s, SEQ_DRUM_TRACK)
            seq_wait_steps(s, SEQ_DRUM_TRACK, "⑤b")
            s.cmd("UI seq")
            s.expect(r"UI page=seq \(20\)", "⑤b UI seq（FM-1 选中鼓轨）")
            f0 = fm1_drum_step(s, 4)
            base = enq()
            seq_cursor_to(s, 4, "⑤b 鼓轨光标到步 5")
            aa_down("⑤b 鼓轨")
            erase_key("c", "⑤b 鼓轨")
            aa_up("⑤b 鼓轨")
            (s.ok if fm1_drum_step(s, 4) == f0 and enq() == base else s.fail)(
                f"⑤b 设备选中鼓轨时 Aa+c 是空操作（FM1 DRUMSTEP 5 不变、enqueued {base} → {enq()}）")

            # ---------- ⑥ COMPANION 两模式（同一份清空的 T0）----------
            if dlen < 16:
                s.warn(f"⑥ COMPANION 两模式段 SKIP：FM-1 T0 LEN={dlen} < 16（Now / 草稿用例写到步 16）——本轮不做卷帘写")
            else:
                s.ser.note(f"⑥ FM-1 T0 LEN={dlen}：Now / Late / 重载确认在步 1..16、音高 C4 / E4 上做")
                if sync_draft(s)["late"]:
                    seq_apply(s, "MODE 2", "⑥ 入口：丢弃草稿回 Now")
                sync_device_select(s, 0)
                seq_wait_steps(s, 0, "⑥")
                s.cmd("UI seq")
                s.expect(r"UI page=seq \(20\)", "⑥ UI seq（FM-1 选中合成轨 0）")
                p0, p1 = 60, 64
                fit_tap("⑥")
                R = roll_fit_expect([], dlen, "⑥ T0 清空后的 FIT 几何 == 空轨镜像")
                tools_reset("⑥")

                def yc(p: int) -> int:
                    return ROLL_TAB_Y + (127 - p) * R["rh"] + R["rh"] // 2 - R["sy"]

                # ⑥a Now：点加 / 拖音身 ⇒ 一条整步写 ⇒ 立即下发 ⇒ FM-1 直读
                base = enq()
                roll_tap_echo(s, roll_cell_xy(R, 0, p0), 1, p0, "add", 0, 0, "⑥a Now 点空格 ⇒ 加音", hint=f"STEP 1 {note_name(p0)} ADD")
                settled_c("⑥a")
                d = dev(0)
                (s.ok if d["n"] == 1 and d["note"][0] == p0 and d["time"] == 0 else s.fail)(
                    f"⑥a FM1 TRACKSTEP 1 == 加的音（n={d['n']} note={d['note']} time={d['time']}）")
                (s.ok if enq() - base >= 1 else s.fail)(f"⑥a 加音已下发（enqueued +{enq() - base}）")
                ui_drag(s, *roll_cell_xy(R, 0, p0), *roll_cell_xy(R, 3, p1), 6, label="⑥a Now 拖音身 3 格、上 4 行")
                settled_c("⑥a")
                R = ui_roll(s)   # 落点的音高行（64）原先只露出一半 ⇒ 下一拍被滚进视口：探针坐标按新滚量
                d, d0_ = dev(3), dev(0)
                (s.ok if d["n"] == 1 and d["note"][0] == p1 and d0_["n"] == 0 else s.fail)(
                    f"⑥a 拖动已下发：FM1 TRACKSTEP 4 n={d['n']} note={d['note']}（期望 E4）、步 1 n={d0_['n']}")
                seq_notes_is(s, f"SEQ NOTES n=1 (3,1,{p1})", "⑥a SEQ NOTES == 设备")
                # ⑥b Late：点按 / 拖动只进草稿
                chip = seq_bar_xy(False, SEQ_LIVE)
                seq_tap(s, chip, rf'TAP {chip[0]},{chip[1]} page=20 -> SEQ mode store hint="STORE: EDITS WAIT FOR SEND"',
                        "⑥b LIVE 芯片 ⇒ Store（Late）")
                dr = sync_wait(lambda: sync_draft(s), lambda q: q["late"] == 1, 2.0)
                (s.ok if dr["late"] == 1 and dr["mask"] == 0 else s.fail)(f"⑥b Now/Late = Late、尚无草稿 {dr}")
                base = enq()
                roll_tap_echo(s, roll_cell_xy(R, 8, p0), 9, p0, "add", 0, 0, "⑥b Late 点空格 ⇒ 只进草稿",
                              hint=f"STEP 9 {note_name(p0)} ADD")
                time.sleep(UI_TICK_S * 3)
                ds = draft_step(8)
                (s.ok if ds["n"] == 1 and ds["note"][0] == p0 else s.fail)(
                    f"⑥b SYNC DRAFT 0 8 = 草稿里的音（n={ds['n']} note0={ds['note'][0]}）")
                dr = sync_draft(s)
                (s.ok if dr["late"] == 1 and dr["mask"] & 1 else s.fail)(f"⑥b 草稿位图含轨 1（T0）{dr}")
                (s.ok if dev(8)["n"] == 0 and enq() == base else s.fail)(
                    f"⑥b 草稿的音没下发：FM1 TRACKSTEP 9 n={dev(8)['n']}、enqueued {enq()}（期望 {base}）")
                ui_drag(s, *roll_cell_xy(R, 8, p0), *roll_cell_xy(R, 9, p0), 6, label="⑥b Late 拖音身 1 格 ⇒ 只进草稿")
                time.sleep(UI_TICK_S * 3)
                ds, ds0 = draft_step(9), draft_step(8)
                (s.ok if ds["n"] == 1 and ds["note"][0] == p0 and ds0["n"] == 0 else s.fail)(
                    f"⑥b 拖动后草稿的音在步 10（SYNC DRAFT 0 9 n={ds['n']} note0={ds['note'][0]}、步 9 n={ds0['n']}）")
                (s.ok if dev(9)["n"] == 0 and dev(8)["n"] == 0 and enq() == base else s.fail)(
                    f"⑥b 拖动没下发：FM1 TRACKSTEP 9/10 n={dev(9)['n']}/{dev(8)['n']}、enqueued {enq()}（期望 {base}）")
                seq_notes_is(s, f"SEQ NOTES n=2 (3,1,{p1}) (9,1,{p0})", "⑥b SEQ NOTES = 设备的音 + 草稿的音（卷帘画的是草稿）")
                time.sleep(UI_TICK_S * 2)
                img = s.capture("roll-store")
                px = img.getpixel(roll_cell_xy(R, 9, p0))
                (s.ok if not pixel_is(img, roll_cell_xy(R, 9, p0), C_PANEL, 24) and not pixel_is(img, roll_cell_xy(R, 9, p0), C_BG, 24)
                     else s.fail)(f"⑥b 卷帘：草稿的音画在步 10 / C4（实测 {px}，不是行底）")
                s.probe(img, "⑥b 卷帘：设备上的音（步 4 / E4）= 轨色", *roll_cell_xy(R, 3, p1), C_BLUE)
                base, ok0 = enq(), seq_stats(s)["ok"]
                send = seq_bar_xy(True, SEQ_SEND)
                seq_tap(s, send, rf'TAP {send[0]},{send[1]} page=20 -> SEQ send track=0 hint="SEND TRACK 1: SENT"', "⑥b SEND")
                sync_wait_queue(s, timeout=30.0)
                time.sleep(0.5)
                stt = seq_stats(s)
                dr = sync_draft(s)
                (s.ok if stt["enqueued"] - base == 64 and stt["ok"] - ok0 == 64 and stt["fail"] - fail_c == 0
                 and dr["mask"] == 0 and dr["late"] == 1 else s.fail)(
                    f"⑥b SEND ⇒ 正好 64 条、全部成功回执、草稿清空、仍在 Store（enqueued +{stt['enqueued'] - base} "
                    f"results_ok +{stt['ok'] - ok0} results_fail +{stt['fail'] - fail_c} {dr}）")
                d, d3 = dev(9), dev(3)
                (s.ok if d["n"] == 1 and d["note"][0] == p0 and d3["n"] == 1 and d3["note"][0] == p1 else s.fail)(
                    f"⑥b SEND 后设备 == 草稿（FM1 TRACKSTEP 10 n={d['n']} note={d['note']}；步 4 n={d3['n']} note={d3['note']}）")
                seq_notes_is(s, f"SEQ NOTES n=2 (3,1,{p1}) (9,1,{p0})", "⑥b SEND 后 SEQ NOTES == 设备")
                # ⑥c 重载确认：SIMRELOAD（外源 RELOAD 钩子）⇒ 步数据区整轨重读、有草稿的轨置位 ⇒ SEND 要确认
                send_hint = "FM-1 RELOADED: SEND WILL OVERWRITE"

                def loads() -> int:
                    s.cmd("SYNC STEPS")
                    return int(re.search(r" loads=(\d+)", s.last).group(1))

                def redraft(step: int, pitch: int, tag: str) -> None:
                    roll_tap_echo(s, roll_cell_xy(R, step, pitch), step + 1, pitch, "add", 0, 0, f"{tag} Store 点空格 ⇒ 进草稿",
                                  hint=f"STEP {step + 1} {note_name(pitch)} ADD")
                    time.sleep(UI_TICK_S * 3)
                    dr_ = sync_draft(s)
                    (s.ok if dr_["late"] == 1 and dr_["mask"] & 1 and dr_["reload"] == 0 else s.fail)(
                        f"{tag} 草稿在、基底未变（reload 位 0）：{dr_}")

                def simreload(tag: str, want: int = 0x01) -> None:
                    """外源 RELOAD 钩子；want = 期望被置位的轨位图（有草稿的轨全部置位）。"""
                    l0 = loads()
                    s.cmd("SYNC SIMRELOAD 0")
                    s.expect(rf"^SYNC SIMRELOAD track=0 reload=0x{want:02X}", f"{tag} SYNC SIMRELOAD 0")
                    sync_wait(loads, lambda v: v > l0, SYNC_RELOAD_S)
                    (s.ok if loads() > l0 else s.fail)(f"{tag} 步数据区按重载整轨重读一次（loads {l0}→{loads()}）")
                    dr_ = sync_draft(s)
                    (s.ok if dr_["mask"] & 1 and dr_["reload"] & 1 else s.fail)(f"{tag} 重载位图含轨 1（T0 的草稿基底已变）：{dr_}")

                def confirm_open(tag: str) -> None:
                    seq_tap(s, send, rf'TAP {send[0]},{send[1]} page=20 -> SEQ send track=0 confirm hint="{re.escape(send_hint)}"',
                            f"{tag} TAP SEND ⇒ 弹重载确认")

                cxy, dxy, axy = seq_dlg_xy(SEQ_DLG_CANCEL), seq_dlg_xy(SEQ_DLG_DISCARD), seq_dlg_xy(SEQ_DLG_SEND_ALL)
                base = enq()
                redraft(12, p1, "⑥c")
                simreload("⑥c")
                confirm_open("⑥c")
                time.sleep(UI_TICK_S * 3)
                img = s.capture("reload-confirm")
                s.probe(img, "⑥c 重载确认对话框：面板（UI_PANEL）", 400, SEQ_TAB_Y + SEQ_BAR_H + (SEQ_VIEW_H - 150) // 2 + 138, C_PANEL, tol=8)
                n_can = count_region(img, (cxy[0] - 92, cxy[1] - 22, cxy[0] + 92, cxy[1] + 22), C_YELLOW, 16)
                n_snd = count_region(img, (axy[0] - 92, axy[1] - 22, axy[0] + 92, axy[1] + 22), C_PANEL_HI, 16)
                (s.ok if n_can >= 300 and n_snd >= 300 else s.fail)(
                    f"⑥c 重载确认对话框：焦点在 CANCEL（强调色 {n_can} ≥300）、SEND 无焦点（UI_PANEL_HI {n_snd} ≥300）")
                seq_tap(s, cxy, rf'TAP {cxy[0]},{cxy[1]} page=20 -> SEQ dialog cancel hint="STORE: DRAFT KEPT"', "⑥c TAP CANCEL")
                dr = sync_draft(s)
                (s.ok if dr["mask"] & 1 and dr["reload"] & 1 and enq() == base else s.fail)(
                    f"⑥c CANCEL：草稿留着、没发（{dr}；enqueued {enq()} == {base}）")
                (s.ok if dev(12)["n"] == 0 else s.fail)("⑥c CANCEL 后 FM-1 没有草稿的音")
                confirm_open("⑥c 再 TAP SEND")
                seq_tap(s, axy, rf'TAP {axy[0]},{axy[1]} page=20 -> SEQ dialog send hint="SEND TRACK 1: SENT"', "⑥c TAP SEND（确认）")
                sync_wait_queue(s, timeout=30.0)
                time.sleep(0.5)
                stt = seq_stats(s)
                dr = sync_draft(s)
                (s.ok if stt["enqueued"] - base == 64 and dr["mask"] == 0 and dr["reload"] == 0 and dr["late"] == 1 else s.fail)(
                    f"⑥c 确认后 SEND ⇒ 正好 64 条、草稿与重载位一起清掉、仍在 Store（enqueued +{stt['enqueued'] - base} {dr}）")
                (s.ok if dev(12)["n"] == 1 and dev(12)["note"][0] == p1 else s.fail)("⑥c 确认后 SEND：FM-1 == 草稿")
                base = enq()
                redraft(13, p0, "⑥c 发过之后")
                seq_tap(s, send, rf'TAP {send[0]},{send[1]} page=20 -> SEQ send track=0 hint="SEND TRACK 1: SENT"',
                        "⑥c 新草稿 + 没有新的重载 ⇒ SEND 直接发（不再确认）")
                sync_wait_queue(s, timeout=30.0)
                time.sleep(0.5)
                (s.ok if enq() - base == 64 and dev(13)["n"] == 1 and dev(13)["note"][0] == p0 else s.fail)(
                    f"⑥c 直接 SEND ⇒ 64 条、设备 == 草稿（enqueued +{enq() - base}；FM1 TRACKSTEP 14 n={dev(13)['n']}）")
                base = enq()
                # 轨 1 也放一份 Late 草稿：DISCARD 轨 0 之后轨 1 的必须还在——这样才分得清「只丢这一轨」与「丢弃全部」。
                # 草稿第一次写入时从**设备选中轨**的步数据区播种（fm1_draft.c 的 seed()：步数据区不是该轨的 ⇒ 拒绝、
                # 执行端回 applied=0）⇒ 先让轨 1 成为设备选中轨、等步数据区装载，再发 console STEPWRITE（Late 下只进草稿）
                sync_device_select(s, 1)
                seq_wait_steps(s, 1, "⑥c 轨 1 的草稿")
                seq_apply(s, "STEPWRITE 1 0 1 60 0 0 0 0 0 100", "⑥c DISCARD 用例：轨 1 也放一份 Late 草稿（设备选中轨 1）")
                time.sleep(UI_TICK_S * 3)
                dr = sync_draft(s)
                (s.ok if dr["late"] == 1 and dr["mask"] == 0x02 else s.fail)(f"⑥c 轨 1 的草稿在位图里（T0 还没有）：{dr}")
                (s.ok if fm1_trackstep(s, 1, 0) == cap["dump"][1]["steps"][0] else s.fail)(
                    "⑥c 轨 1 的草稿没下发（FM1 TRACKSTEP 1 1 == 写前捕获）")
                sync_device_select(s, 0)
                seq_wait_steps(s, 0, "⑥c 回轨 0")
                base = enq()  # 为轨 1 播种的两次 sync_device_select 各入队一条 TRACK；DISCARD 的零写入从选回轨 0 后起算
                s.cmd("UI seq")
                s.expect(r"UI page=seq \(20\)", "⑥c UI seq（回设备选中轨 0）")
                fit_tap("⑥c 回轨 0", late=True)
                R = roll_fit_expect([(3, 1, p1), (9, 1, p0), (12, 1, p1), (13, 1, p0)], dlen,
                                    "⑥c 回轨 0 后的卷帘几何 == 设备上四个音的 FIT 镜像（轨 0 此刻无草稿）")
                redraft(15, p0, "⑥c DISCARD 用例")
                dr = sync_draft(s)
                (s.ok if dr["mask"] == 0x03 else s.fail)(f"⑥c 两条轨都有草稿：{dr}")
                simreload("⑥c DISCARD 用例", 0x03)   # 两条轨都有草稿 ⇒ 都置位
                confirm_open("⑥c DISCARD 用例")
                discard_loads = loads()
                seq_tap(s, dxy, rf'TAP {dxy[0]},{dxy[1]} page=20 -> SEQ dialog discard hint="DRAFT TRACK 1: DISCARDED"',
                         "⑥c TAP DISCARD")
                dr = sync_wait(lambda: sync_draft(s), lambda q: (q["mask"] & 1) == 0, 2.0)
                sync_wait(loads, lambda v: v > discard_loads, SYNC_RELOAD_S)
                (s.ok if loads() > discard_loads else s.fail)("⑥c 单轨 DISCARD 后置整轨重读（草稿期间忽略的步 push 要对齐）")
                (s.ok if dr["mask"] == 0x02 and dr["reload"] == 0x02 and dr["late"] == 1 and enq() == base else s.fail)(
                    f"⑥c DISCARD：只丢轨 0 的草稿与它的重载位、轨 1 的草稿还在、留在 Store、没发（{dr}；enqueued {enq()} == {base}）")
                (s.ok if dev(15)["n"] == 0 else s.fail)("⑥c DISCARD 后 FM-1 上没有草稿的音")
                seq_notes_is(s, f"SEQ NOTES n=4 (3,1,{p1}) (9,1,{p0}) (12,1,{p1}) (13,1,{p0})",
                             "⑥c DISCARD 后卷帘的音符表 = 设备上的四个音（步 13 的音是上面确认 SEND 发下去的；草稿位步 16 的音不见）")
                time.sleep(UI_TICK_S * 2)
                img = s.capture("roll-reload")
                s.probe(img, "⑥c 卷帘：被丢弃的草稿位（步 16 / C4）回到行底", *roll_cell_xy(R, 15, p0), C_PANEL)
                s.probe(img, "⑥c 卷帘：设备上的音（步 10 / C4）= 轨色", *roll_cell_xy(R, 9, p0), C_BLUE)
                # 清掉轨 1 的草稿：丢弃全部并回 Now（不发请求），再回 Store 继续
                seq_apply(s, "MODE 2", "⑥c 丢弃轨 1 的草稿（丢弃全部并回 Now）")
                sync_wait_queue(s, timeout=10.0)
                dr = sync_wait(lambda: sync_draft(s), lambda q: q["late"] == 0 and q["mask"] == 0, 2.0)
                (s.ok if dr["late"] == 0 and dr["mask"] == 0 and enq() == base else s.fail)(
                    f"⑥c 丢弃全部草稿 ⇒ 回 Now、位图清空、没发（{dr}；enqueued {enq()} == {base}）")
                (s.ok if fm1_trackstep(s, 1, 0) == cap["dump"][1]["steps"][0] else s.fail)(
                    "⑥c 轨 1 自始至终没被写（FM1 TRACKSTEP 1 1 == 写前捕获）")
                chip = seq_bar_xy(False, SEQ_LIVE)
                seq_tap(s, chip, rf'TAP {chip[0]},{chip[1]} page=20 -> SEQ mode store hint="STORE: EDITS WAIT FOR SEND"',
                        "⑥c 再回 Store")
                sync_wait(lambda: sync_draft(s), lambda q: q["late"] == 1, 2.0)
                base = enq()
                redraft(15, p0, "⑥c DISCARD 之后")
                seq_tap(s, send, rf'TAP {send[0]},{send[1]} page=20 -> SEQ send track=0 hint="SEND TRACK 1: SENT"',
                        "⑥c DISCARD 清掉重载位 ⇒ 新草稿的 SEND 不再确认")
                sync_wait_queue(s, timeout=30.0)
                time.sleep(0.5)
                (s.ok if enq() - base == 64 and dev(15)["n"] == 1 and sync_draft(s)["mask"] == 0 else s.fail)(
                    f"⑥c DISCARD 之后的 SEND ⇒ 64 条、设备 == 草稿、草稿清空（enqueued +{enq() - base}）")
                chip = seq_bar_xy(True, SEQ_LIVE)
                seq_tap(s, chip, rf'TAP {chip[0]},{chip[1]} page=20 -> SEQ mode live hint="LIVE: EDITS SENT NOW"', "⑥c 回 Now")
                (s.ok if sync_draft(s)["late"] == 0 else s.fail)("⑥c 出口：Now/Late = Now")
                stt = seq_stats(s)
                (s.ok if stt["fail"] - fail_c == 0 else s.fail)(f"⑥ 全段无失败回执（results_fail +{stt['fail'] - fail_c}）")
            if t0_dirty:
                if sync_live(s)["sel"] != 0:
                    sync_device_select(s, 0)
                    seq_wait_steps(s, 0, "⑤b")
                fm1_restore_all_tracks(s, cap, "⑤b/⑥ 收尾")
        # ---------- ⑦ STEP_CHANGED 刷新（操作员待办）----------
        s.deferred("⑦ STEP_CHANGED 刷新：console 没有绕过执行端直写 FM-1 步的命令，无人值守下造不出设备端的步修改——"
                   "须由操作员在 FM-1 面板上改一步（如 T0 步 3 加音），再核对 `FM1 EVENTS step_changed` +1、"
                   "`SYNC STEPS refresh` +1 且 `SEQ NOTES` / 卷帘出现这一步；本轮未执行")
    except InjectError as e:
        s.fail(f"场景中断：{e}")
    finally:
        try:
            restore()
        except Exception as e:  # noqa: BLE001 — 还原自身出错也要走到 runner 的 LIVEHASH 核对
            s.fail(f"还原异常：{e!r}")


SCENARIOS = {
    "live": run_live,
    "params": run_params,
    "mixer": run_mixer,
    "nav": run_nav,
    "store": run_store,
    "song": run_song,
    "sequence": run_sequence,
    "synth": run_synth,
    "sys": run_sys,
    "sound": run_sound,
    "device": run_device,
    "sync": run_sync,
    "seq": run_seq,
    "step_edit": run_step_edit,
}


def scenario_hash_check(s: Session, entry_hash: int) -> None:
    """公共场景闭括号：入口基线跨重跑不变；store 的 DI-68 漂移单列警告，不混入断言计数。"""
    try:
        exit_hash = live_hash(s)
    except (InjectError, OSError) as e:
        s.fail(f"LIVEHASH 收口读取失败（入口 {entry_hash:08X}）：{e}")
        return
    if exit_hash == entry_hash:
        s.ok(f"LIVEHASH 入口 {entry_hash:08X} == 出口 {exit_hash:08X}")
    elif s.scenario == "store":
        s.warn(f"store: LIVEHASH 残余漂移（DI-68）：入口 {entry_hash:08X} != 出口 {exit_hash:08X}")
    else:
        s.fail(f"LIVEHASH 入口 {entry_hash:08X} != 出口 {exit_hash:08X}（工作工程未逐位还原）")


def scenario_summary(s: Session) -> tuple:
    """成功末行与降级提示分离：WARN 即使为 0 也显式计数；有降级时另起一行，不能藏在 PASS 里。"""
    summary = (f"[PASS] {s.scenario}: 全部断言与像素抽检通过；WARN={s.warnings}"
               + (f"；截屏复位重试 {s.resets} 次" if s.resets else "")
               + (f"；{s.pending} 段操作员待办未执行（WAITING_OPERATOR，不计入 PASS/FAIL，见 [操作员待办] 行）"
                  if s.pending else ""))
    warning = f"[WARN] {s.warnings} 条降级为跳过（见上）——门禁须人工确认" if s.warnings else None
    return summary, warning


def main() -> None:
    ap = argparse.ArgumentParser(description="Tab5 固件串口注入序列（AGENTS.md §5.4）")
    ap.add_argument("--scenario", required=True, choices=sorted(SCENARIOS),
                    help="注入场景（十四条 .sh 各对应一个）")
    ap.add_argument("--port", required=True, help="串口设备，如 /dev/ttyACM0")
    ap.add_argument("--out-dir", default=None,
                    help="产物目录（默认 $SLOOP_TAB5_PROJECT/build/verify/）")
    ap.add_argument("--timeout", type=float, default=3.0, help="单条命令响应超时秒数（默认 3）")
    ap.add_argument("--retry", type=int, default=shot.DEFAULT_RETRIES, metavar="N",
                    help="截屏传输失败时经 esptool 复位后场景重跑的次数（默认 "
                         f"{shot.DEFAULT_RETRIES}；0 = 不重试）")
    args = ap.parse_args()

    require_deps()

    if args.retry < 0:
        ap.error("--retry 不能为负")

    if args.out_dir:
        out_dir = Path(args.out_dir)
    else:
        project = os.environ.get("SLOOP_TAB5_PROJECT") or str(SCRIPTS_DIR.parent / "firmware")
        out_dir = Path(project) / "build" / "verify"
    out_dir.mkdir(parents=True, exist_ok=True)

    stamp = f"{datetime.now():%Y%m%d-%H%M%S}"
    log_path = out_dir / f"inject-{args.scenario}-{stamp}.log"
    s = Session(args.port, log_path, out_dir, stamp, args.scenario,
                timeout=args.timeout, retries=args.retry)

    print(f"== inject {args.scenario} @ {args.port}")
    print(f"   串口原始日志: {log_path}")
    entry_hash = None
    try:
        s.wait_ready()
        entry_hash = live_hash(s)            # 原始入口基线只拍一次，ScenarioRestart 不覆盖
        run = 0
        while True:
            # R23：像素探针假定 MONO。每一轮（含截屏复位后的重跑）入口归一，finally 还原。
            palette_normalise(s)
            retry_note = "" if run == 0 else f"（第 {run + 1} 轮：复位后重跑）"
            s.ser.note(f"场景 {args.scenario} 开始{retry_note}")
            try:
                SCENARIOS[args.scenario](s)
            except ScenarioRestart as e:
                print(f"  [RETRY] {e}（{run + 1}/{args.retry}），场景从头重跑")
                run += 1
                continue
            s.ser.note(f"场景 {args.scenario} 结束 failures={s.failures}")
            break
    except InjectError as e:
        s.ser.note(f"场景 {args.scenario} 异常终止: {e}")
        sys.exit(f"[FAIL] {args.scenario}: {e}")
    finally:
        # R23 闭括号：正常结束 / 断言未过 / 异常终止都还原入口调色板（入口值跨重跑存活；
        # 归一从没发生时不发命令）。还原自身出错也不能漏关串口。
        try:
            palette_restore(s, s.snapshots.get("palette_entry"))
        finally:
            try:
                if entry_hash is not None:
                    scenario_hash_check(s, entry_hash)
            finally:
                s.ser.close()

    if s.failures:
        sys.exit(f"[FAIL] {args.scenario}: {s.failures} 项断言/抽检未通过（见上）")
    summary, warning = scenario_summary(s)
    print(summary)
    if warning:
        print(warning)


if __name__ == "__main__":
    main()
