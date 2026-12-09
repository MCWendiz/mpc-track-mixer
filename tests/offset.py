"""Finds the time offset between a WAV written by the harness and a reference WAV (both float/int PCM).
usage: python offset.py test.wav reference.wav"""
import sys
import wave
import numpy as np


def load(path):
    with open(path, "rb") as f:
        data = f.read()
    # minimal RIFF parser (handles WAVE_FORMAT_EXTENSIBLE and float)
    pos, fmt, pcm = 12, None, None
    while pos + 8 <= len(data):
        cid, size = data[pos:pos + 4], int.from_bytes(data[pos + 4:pos + 8], "little")
        body = data[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            tag, ch, rate = int.from_bytes(body[0:2], "little"), int.from_bytes(body[2:4], "little"), int.from_bytes(body[4:8], "little")
            bits = int.from_bytes(body[14:16], "little")
            if tag == 0xFFFE:
                tag = int.from_bytes(body[24:26], "little")
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            pcm = body
        pos += 8 + size + (size & 1)
    tag, ch, rate, bits = fmt
    if tag == 3:
        a = np.frombuffer(pcm, dtype="<f4")
    elif bits == 16:
        a = np.frombuffer(pcm, dtype="<i2") / 32768.0
    else:
        a = np.frombuffer(pcm, dtype="<i4") / 2147483648.0
    return a.reshape(-1, ch)[:, 0].astype(np.float64), rate


x, rx = load(sys.argv[1])
r, rr = load(sys.argv[2])
n = min(len(x), len(r), rx * 4)
seg_x, seg_r = x[rx:rx + n // 2], r[:n]          # 0.5..2.5 s of the test against the reference
best, best_lag = -1, 0
corr = np.correlate(seg_r, seg_x, mode="valid")  # lag = where seg_x starts inside seg_r
lag = int(np.argmax(np.abs(corr)))
sign = np.sign(corr[lag])
offset = lag - rx                                  # samples: test[t] == reference[t + offset]
print(f"offset {offset} samples ({offset / rx * 1000:.2f} ms), sign {int(sign)}, peak {abs(corr[lag]) / (np.linalg.norm(seg_x) * np.linalg.norm(seg_r[lag:lag + len(seg_x)]) + 1e-12):.3f}")
