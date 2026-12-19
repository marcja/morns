#!/usr/bin/env python3
"""Fixtures for tests/softcut_io (ticket #121), written at test time.

Usage: gen_tone.py <dir>. Writes, all 48 kHz, 16-bit PCM, standard library
only (nothing is committed):
- <dir>/tone.wav: 440 Hz sine, -6 dBFS peak, 1 s, stereo (both channels
  equal).
- <dir>/click.wav: 1 s, stereo, silent but for one sample of 0.5 at frame
  CLICK_L on the left channel and one of -0.5 at frame CLICK_R on the right,
  so a read or write that lands anywhere but the exact frame shows up as an
  offset (a periodic stimulus fixes positions only modulo its period).
"""
import math
import struct
import sys

RATE = 48000
CLICK_L = 12000
CLICK_R = 30000


def write(path, left, right):
    frames = []
    for a, b in zip(left, right):
        frames.append(int(round(a * 32767)))
        frames.append(int(round(b * 32767)))
    data = struct.pack("<%dh" % len(frames), *frames)
    fmt = struct.pack("<HHIIHH", 1, 2, RATE, RATE * 4, 4, 16)
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt
    body += b"data" + struct.pack("<I", len(data)) + data
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", len(body)) + body)


def main():
    if len(sys.argv) != 2:
        sys.stderr.write("usage: gen_tone.py <dir>\n")
        return 2
    peak = 10 ** (-6 / 20)
    tone = [peak * math.sin(2 * math.pi * 440 * i / RATE) for i in range(RATE)]
    write(sys.argv[1] + "/tone.wav", tone, tone)
    left = [0.0] * RATE
    right = [0.0] * RATE
    left[CLICK_L] = 0.5
    right[CLICK_R] = -0.5
    write(sys.argv[1] + "/click.wav", left, right)
    return 0


if __name__ == "__main__":
    sys.exit(main())
