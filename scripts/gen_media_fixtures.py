#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""gen_media_fixtures.py — sloop_media host 门禁 fixture 生成（5E-1 Task 3）

用上游 third_party/sloop-fm1/tools/sampleio.py 作为 oracle：
  - 生成 WAV（PCM 8/16/24/32、float32、单/双声道、EXTENSIBLE、截断 data、压缩拒绝），
    并用 sampleio.read_any_wav 算出 C 侧 decode_mono 的期望 int16；
  - 生成重采样输入/输出向量（sampleio.resample，浮点域口径）；
  - 生成 3 个 IMA fixture（正弦 / 噪声 / 鼓点）的期望 .adpcm（sampleio.ima_encode）。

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
    (out / "manifest.txt").write_text("\n".join(manifest) + "\n")
    print(f"media fixtures: {len(manifest) - 1} cases -> {out}")


if __name__ == "__main__":
    main()
