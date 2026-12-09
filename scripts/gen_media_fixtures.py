#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""gen_media_fixtures.py — sloop_media host 门禁 fixture 生成（5E-1 Task 3）

用上游 third_party/sloop-fm1/tools/sampleio.py 作为 oracle：
  - 生成 WAV（PCM 8/16/24/32、float32、单/双声道、EXTENSIBLE、截断 data、压缩拒绝），
    并用 sampleio.read_any_wav 算出 C 侧 decode_mono 的期望 int16；
  - 生成重采样输入/输出向量（sampleio.resample，浮点域口径）；
  - 生成 3 个 IMA fixture（正弦 / 噪声 / 鼓点）的期望 .adpcm（sampleio.ima_encode）；
  - 生成 Chop 合成鼓点 chop_drum.raw（期望值在 media_test.c 里，按 Smp.kt 口径）；
  - 生成 2 个采样槽期望 slot_*.bin（sampleio.user_slot；loop+tail 的循环字段补丁）；
  - 生成设备导入用的 tone22050.wav（5E-2 Task 8；不进 manifest）；
  - 生成 Samples 页端到端夹具 tone.wav / piano_C4.wav / pad_G5.wav（5E-2 Task 11；不进
    manifest）：三份短单声道 22 050 Hz WAV，`tone.wav` 三个鼓点式拨弦（Chop hits/grid
    有起音可找、总长 3 s 让默认 1 bar 网格切出 2 个标记），另两份各 1 s。

默认输出 firmware/build/verify/media-fixtures/（不入库；脚本可重复）。manifest.txt 是
media_test.c 的用例清单，脚本每次覆盖生成。
"""
import argparse
import math
import struct
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "third_party" / "sloop-fm1" / "tools"))
import sampleio  # noqa: E402


def clamp16(v):
    return max(-32768, min(32767, int(v)))


def pack_pcm24(values):
    out = bytearray()
    for v in values:
        v &= 0xFFFFFF
        out += bytes((v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF))
    return bytes(out)


def pack_values(bits, values, tag=1):
    if tag == 3 and bits == 32:
        return struct.pack("<%df" % len(values), *values)
    if bits == 8:
        return bytes(v & 0xFF for v in values)
    if bits == 16:
        return struct.pack("<%dh" % len(values), *values)
    if bits == 24:
        return pack_pcm24(values)
    if bits == 32:
        return struct.pack("<%di" % len(values), *values)
    raise ValueError(bits)


def wav_bytes(tag, channels, rate, bits, payload, declared=None):
    bps = bits // 8
    block = channels * bps
    fmt = struct.pack("<HHIIHH", tag, channels, rate, rate * block, block, bits)
    data_len = len(payload) if declared is None else declared
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt
    body += b"data" + struct.pack("<I", data_len) + payload
    if len(payload) & 1:
        body += b"\0"
    return b"RIFF" + struct.pack("<I", len(body)) + body


def wav_ext16_mono(rate, values):
    payload = pack_values(16, values)
    # WAVEFORMATEXTENSIBLE：wBitsPerSample=16，SubFormat 前 2 字节 = 1（PCM）
    fmt = struct.pack("<HHIIHH", 0xFFFE, 1, rate, rate * 2, 2, 16)
    fmt += struct.pack("<HHI", 22, 16, 0)
    fmt += bytes.fromhex("0100000000001000800000aa00389b71")
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt
    body += b"data" + struct.pack("<I", len(payload)) + payload
    return b"RIFF" + struct.pack("<I", len(body)) + body


def write_format_case(out, manifest, name, tag, bits, rate, left, right=None):
    values = []
    if right is None:
        values = list(left)
    else:
        for a, b in zip(left, right):
            values.extend((a, b))
    payload = pack_values(bits, values, tag)
    (out / (name + ".wav")).write_bytes(wav_bytes(tag, 2 if right is not None else 1, rate, bits, payload))
    _record_decode(out, manifest, name + ".wav", 2 if right is not None else 1, bits, rate, len(left))


def _record_decode(out, manifest, wav_name, channels, bits, rate, frames):
    wav_path = out / wav_name
    # oracle：sampleio 解码成归一化浮点，再按 round-half-even 回到 int16
    _sr, floats = sampleio.read_any_wav(wav_path)
    pcm = [clamp16(round(v * 32768.0)) for v in floats]
    pcm_name = wav_name[:-4] + ".pcm"
    (out / pcm_name).write_bytes(struct.pack("<%dh" % len(pcm), *pcm))
    manifest.append(f"wav {wav_name} {rate} {channels} {bits} {frames}")
    manifest.append(f"decode {wav_name} {pcm_name} {len(pcm)}")


def gen_decode_cases(out, manifest):
    p16 = [0, 1000, -1000, 32767, -32768, 12345, -23456, 7, -7, 30000,
           -30000, 1, -1, 256, -256, 512, -512, 4096, -4096, 10000]
    p8 = [0, 1, 64, 127, 128, 129, 192, 200, 254, 255, 10, 20, 30, 40, 50, 60, 70, 80]
    p24 = [0, 1, -1, 0x7FFFFF, -0x800000, 0x123456, -0x123456, 0x010000,
           -0x010000, 32767, -32768]
    p32 = [0, 1, -1, 2147483647, -2147483648, 0x12345678, -0x12345678,
           0x01000000, -0x01000000, 65536, -65536]
    pf = [-1.0, 1.0, 0.0, 0.5, -0.5, 0.999969, -0.999969, 0.25, -0.25, 0.125]

    write_format_case(out, manifest, "pcm8_mono", 1, 8, 22050, p8)
    write_format_case(out, manifest, "pcm16_mono", 1, 16, 44100, p16)
    write_format_case(out, manifest, "pcm24_mono", 1, 24, 48000, p24)
    write_format_case(out, manifest, "pcm32_mono", 1, 32, 44100, p32)
    write_format_case(out, manifest, "float32_mono", 3, 32, 48000, pf)

    for name, tag, bits, rate, src in (
        ("pcm8_stereo", 1, 8, 22050, p8),
        ("pcm16_stereo", 1, 16, 44100, p16),
        ("pcm24_stereo", 1, 24, 48000, p24),
        ("pcm32_stereo", 1, 32, 44100, p32),
        ("float32_stereo", 3, 32, 48000, pf),
    ):
        right = list(reversed(src))
        if bits == 8:
            right = [v ^ 0x7F for v in right]
        write_format_case(out, manifest, name, tag, bits, rate, src, right)

    # WAVE_FORMAT_EXTENSIBLE（tag 0xFFFE → 子格式 1 = PCM）
    frames = len(p16)
    (out / "pcm16_ext_mono.wav").write_bytes(wav_ext16_mono(44100, p16))
    _record_decode(out, manifest, "pcm16_ext_mono.wav", 1, 16, 44100, frames)

    # data chunk 声明长度大于文件实际长度：frames 按可读字节取整
    trunc_vals = p16[:12]
    payload = pack_values(16, trunc_vals)
    (out / "pcm16_trunc.wav").write_bytes(wav_bytes(1, 1, 44100, 16, payload, declared=len(payload) + 5))
    _record_decode(out, manifest, "pcm16_trunc.wav", 1, 16, 44100, len(trunc_vals))

    # 压缩格式（MS ADPCM tag=2）必须被拒绝
    fmt = struct.pack("<HHIIHH", 2, 1, 22050, 22050, 256, 4)
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt
    body += b"data" + struct.pack("<I", 8) + b"\x00" * 8
    (out / "compr_adpcm.wav").write_bytes(b"RIFF" + struct.pack("<I", len(body)) + body)
    manifest.append("reject compr_adpcm.wav")


def gen_resample_cases(out, manifest):
    cases = [
        ("res44100_22050", 44100, 22050, 100),
        ("res48000_44100", 48000, 44100, 101),
    ]
    for name, src_rate, dst_rate, n in cases:
        x = [clamp16(round(14000 * math.sin(2 * math.pi * 440 * i / src_rate)
                          + 3000 * math.sin(2 * math.pi * 97 * i / src_rate)))
             for i in range(n)]
        floats = [v / 32768.0 for v in x]
        y = sampleio.resample(floats, src_rate, dst_rate)
        res = [clamp16(round(v * 32768.0)) for v in y]
        (out / (name + ".in")).write_bytes(struct.pack("<%dh" % len(x), *x))
        (out / (name + ".out")).write_bytes(struct.pack("<%dh" % len(res), *res))
        manifest.append(f"resample {name}.in {name}.out {src_rate} {dst_rate} {len(x)} {len(res)}")


def gen_ima_cases(out, manifest):
    n = 1024
    sine = [clamp16(round(20000 * math.sin(2 * math.pi * 441 * i / 22050))) for i in range(n)]

    seed = 0x12345678
    noise = []
    for _ in range(n):
        seed = (1103515245 * seed + 12345) & 0xFFFFFFFF
        noise.append(((seed >> 8) & 0xFFFF) * 48000 // 65535 - 24000)

    drum = []
    seed = 0x0BADF00D
    for i in range(n):
        env = math.exp(-i / 260.0)
        v = 24000 * env * math.sin(2 * math.pi * 126 * i / 22050)
        if i < 48:
            seed = (1103515245 * seed + 12345) & 0xFFFFFFFF
            v += ((seed >> 16) & 0x7FFF) - 16384
        drum.append(clamp16(round(v)))

    for name, samples in (("sine", sine), ("noise", noise), ("drum", drum)):
        (out / (name + ".wav")).write_bytes(wav_bytes(1, 1, 22050, 16, pack_values(16, samples)))
        adpcm, _state = sampleio.ima_encode(samples, 0)
        (out / (name + ".adpcm")).write_bytes(adpcm)
        manifest.append(f"ima {name}.wav {name}.adpcm {len(samples)} {len(adpcm)}")


def gen_tone_case(out, manifest):
    """5E-2 Task 8：设备导入用的短单声道 22 050 Hz WAV（2000 帧 440 Hz 正弦）。
    期望：SMP INFO zones=1；ADPCM 数据 1000B（data_kb=0）；SMP SRC frames=2000。"""
    n = 2000
    samples = [clamp16(round(20000 * math.sin(2 * math.pi * 440 * i / 22050))) for i in range(n)]
    (out / "tone22050.wav").write_bytes(wav_bytes(1, 1, 22050, 16, pack_values(16, samples)))
    # 不是 media_test.c 的用例（设备导入用），不进 manifest。


DEVICE_WAVS = ("tone.wav", "piano_C4.wav", "pad_G5.wav")


def device_wav(name):
    """Samples 页端到端夹具（5E-2 Task 11）：返回单声道 22 050 Hz / 16-bit WAV 字节。

    文件名决定样本根音（固件 `root_from_name`）：`piano_C4.wav` = 60、`pad_G5.wav` = 79；
    `tone.wav` 没有音名 ⇒ 默认 60（与 piano_C4 同根音，Files 的中点半分仍可逐行核对）。
    三份总帧数 110 250 < `SAMPLE_SRC_MAX_FRAMES`（162 816）。
    """
    if name == "tone.wav":
        n = 3 * 22050
        x = [0.0] * n
        for onset in (0, 22050, 44100):     # 三个拨弦：novelty 有起音，1 bar 网格 = 2 标记
            for j in range(8000):
                x[onset + j] += 20000.0 * math.exp(-j / 1200.0) * \
                    math.sin(2 * math.pi * 440.0 * j / 22050.0)
    elif name == "piano_C4.wav":
        n = 22050
        x = [0.0] * n
        for j in range(n):
            t = j / 22050.0
            x[j] = 22000.0 * math.exp(-t * 3.2) * (
                math.sin(2 * math.pi * 261.63 * t) +
                0.35 * math.sin(2 * math.pi * 523.25 * t) +
                0.12 * math.sin(2 * math.pi * 784.88 * t))
    elif name == "pad_G5.wav":
        n = 22050
        x = [0.0] * n
        for j in range(n):
            t = j / 22050.0
            env = min(1.0, t / 0.25) * (1.0 - 0.25 * t)
            x[j] = 16000.0 * env * math.sin(2 * math.pi * 783.99 * t)
    else:
        raise ValueError(f"unknown device fixture {name!r}")
    return wav_bytes(1, 1, 22050, 16, pack_values(16, [clamp16(round(v)) for v in x]))


def device_wavs():
    """`{名字: WAV 字节}`（顺序 = 生成顺序；不进 manifest，不属于 media_test 用例）。"""
    return {name: device_wav(name) for name in DEVICE_WAVS}


def gen_device_cases(out):
    for name, data in device_wavs().items():
        (out / name).write_bytes(data)


def gen_chop_drum(out):
    """Chop 用例的合成鼓点（C 侧只读这份 .raw，期望值由 Smp.kt 口径的 Python 移植得出）。

    改这里会改变 media_test.c 里写死的 novelty 峰值帧（195）与 hits 条数（3/6/6）；
    改信号时须同步更新那些期望值。
    """
    n = 44100
    x = [0.0] * n
    amps = [30000, 22000, 14000, 8000, 4000, 2000]
    onsets = [1500, 7000, 13000, 19000, 25000, 31000]
    seed = 0x0BADF00D
    for o, a in zip(onsets, amps):
        for j in range(4000):
            v = a * math.exp(-j / 300.0) * math.sin(2 * math.pi * 126 * j / 22050)
            if j < 48:
                seed = (1103515245 * seed + 12345) & 0xFFFFFFFF
                v += ((seed >> 16) & 0x7FFF) - 16384
            x[o + j] += v
    pcm = [clamp16(round(v)) for v in x]
    (out / "chop_drum.raw").write_bytes(struct.pack("<%dh" % n, *pcm))


def _slot_expected(name, zones):
    """user_slot 的字节，再把 loop+tail zone 的循环字段按 Smp.loopRange/imaEncode 补上。

    sampleio.user_slot 只写 one shot（ls=0, le=n-1, looped=0）；loop+tail 的
    predictor/index 取循环点的 ADPCM 状态，数据本身不变。
    """
    base = [(z["s"], z["root"], z["lo"], z["hi"]) for z in zones]
    hdr, data = sampleio.user_slot(name, base)
    hdr = bytearray(hdr)
    order = sorted(range(len(zones)), key=lambda i: zones[i]["root"])
    for rank, i in enumerate(order):
        z = zones[i]
        if z["loop"] != 2:
            continue
        n = len(z["s"])
        assert n >= 128, "loop+tail needs at least 128 samples"
        a = max(0, min(n - 65, int(z["ls"] * n)))
        b = max(a + 63, min(n - 1, int(z["le"] * n)))
        _pred, idx = sampleio.ima_encode(z["s"], a)[1]
        off = 32 + rank * 28
        struct.pack_into("<II", hdr, off + 8, a, b)
        struct.pack_into("<h", hdr, off + 22, _pred)
        hdr[off + 24] = idx
        hdr[off + 27] = 2
    return bytes(hdr), bytes(data)


def gen_slot_cases(out, manifest):
    def sine(n, amp, hz):
        return [clamp16(round(amp * math.sin(2 * math.pi * hz * i / 22050)))
                for i in range(n)]

    def decay(n, amp, hz):
        return [clamp16(round(amp * math.exp(-i / 500.0)
                              * math.sin(2 * math.pi * hz * i / 22050)))
                for i in range(n)]

    one = [dict(s=sine(1024, 20000, 441), root=60, lo=48, hi=72, loop=0, ls=0.0, le=1.0)]
    # 输入顺序故意不按 root 排：数据顺序按输入、zone 头按 root 排序
    three = [
        dict(s=decay(1400, 18000, 261.6), root=72, lo=65, hi=127, loop=2, ls=0.25, le=0.75),
        dict(s=sine(800, 12000, 130.8), root=48, lo=0, hi=54, loop=0, ls=0.0, le=1.0),
        dict(s=sine(1000, 15000, 196.0), root=60, lo=55, hi=64, loop=0, ls=0.0, le=1.0),
    ]
    for tag, name, zones in (("sine", "sine", one), ("keys", "keys", three)):
        fields = []
        for j, z in enumerate(zones):
            raw = f"slot_{tag}_{j}.raw"
            (out / raw).write_bytes(struct.pack("<%dh" % len(z["s"]), *z["s"]))
            fields += [raw, str(z["root"]), str(z["lo"]), str(z["hi"]),
                       str(z["loop"]), str(z["ls"]), str(z["le"])]
        hdr, data = _slot_expected(name, zones)
        (out / f"slot_{tag}.bin").write_bytes(hdr + data)
        manifest.append(f"slot slot_{tag}.bin {name} {len(zones)} " + " ".join(fields))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", type=Path,
                    default=REPO_ROOT / "firmware" / "build" / "verify" / "media-fixtures")
    args = ap.parse_args()
    out = args.out
    out.mkdir(parents=True, exist_ok=True)

    manifest = ["# generated by scripts/gen_media_fixtures.py"]
    gen_decode_cases(out, manifest)
    gen_resample_cases(out, manifest)
    gen_ima_cases(out, manifest)
    gen_tone_case(out, manifest)
    gen_device_cases(out)
    gen_chop_drum(out)
    gen_slot_cases(out, manifest)
    (out / "manifest.txt").write_text("\n".join(manifest) + "\n")
    print(f"media fixtures: {len(manifest) - 1} cases -> {out}")


if __name__ == "__main__":
    main()
