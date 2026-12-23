#!/usr/bin/env python3
# openat3 - the contributors
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Checks a built program, as people will download it.

shipped.py encode PROGRAM DIR   encodes a test signal, with accented file names
shipped.py verify DIR           decodes those files with ffmpeg and checks the SNR
"""
import array, math, os, subprocess, sys, wave

RATES = [(132, 2, 1093, -1), (66, 2, 1093, -1), (64, 2, 2416, 1), (256, 2, 2416, 1), (48, 1, 2416, 1)]
FLOOR = {132: 24, 66: 14, 64: 20, 256: 30, 48: 20}
N = 60000


def signal(ch):
    seed, out = 1, array.array("h")
    for i in range(N):
        for c in range(ch):
            seed = (seed * 1664525 + 1013904223) & 0xFFFFFFFF
            out.append(int(7000 * math.sin(i * 0.05 * (c + 1)) + 3000 * math.sin(i * 0.31)) + (seed >> 24) - 128)
    return out


def encode(program, d):
    os.makedirs(d, exist_ok=True)
    for kbps, ch, _, _ in RATES:
        src = os.path.join(d, "t\u00ebst \u3053 %d.wav" % kbps)
        with wave.open(open(src, "wb"), "wb") as w:
            w.setparams((ch, 2, 44100, 0, "NONE", ""))
            data = signal(ch)
            if sys.byteorder == "big":
                data.byteswap()
            w.writeframes(data.tobytes())
        for tail in ([os.path.join(d, "\u00f6ut-%d.at3" % kbps)],
                     ["-title", "T\u00e9st \u3053", os.path.join(d, "\u00f6ut-%d.oma" % kbps)]):
            subprocess.run([program, "-e", "-br", str(kbps)] + tail[:-1] + [src, tail[-1]], check=True)
        os.remove(src)
    if subprocess.run([program, "-e", os.path.join(d, "none.wav"), os.path.join(d, "none.at3")],
                      stderr=subprocess.DEVNULL).returncode != 1:
        sys.exit("a missing input file was not an error")
    print("encoded", d)


def verify(d):
    bad = 0
    for kbps, ch, delay, sign in RATES:
        src = signal(ch)
        for ext in "at3", "oma":
            path = os.path.join(d, "\u00f6ut-%d.%s" % (kbps, ext))
            pcm = subprocess.run(["ffmpeg", "-v", "fatal", "-i", path, "-f", "s16le", "-"],
                                 check=True, stdout=subprocess.PIPE).stdout
            out = array.array("h", pcm)
            best = -99.0
            for lag in {delay, 0}:   # some ffmpeg versions skip the delay themselves
                m = min(len(src), len(out) - lag * ch)
                if m < len(src) // 2:
                    continue
                s = sum(x * x for x in src[:m])
                e = sum((sign * out[i + lag * ch] - src[i]) ** 2 for i in range(m)) or 1
                best = max(best, 10 * math.log10(s / e))
            ok = best >= FLOOR[kbps]
            bad += not ok
            print("%s %d kbps %s: %.1f dB%s" % (d, kbps, ext, best, "" if ok else "  TOO LOW"))
    sys.exit(bad > 0)


if len(sys.argv) == 4 and sys.argv[1] == "encode":
    encode(sys.argv[2], sys.argv[3])
elif len(sys.argv) == 3 and sys.argv[1] == "verify":
    verify(sys.argv[2])
else:
    sys.exit(__doc__)
