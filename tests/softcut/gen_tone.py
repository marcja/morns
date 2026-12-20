#!/usr/bin/env python3
"""Fixture for tests/softcut (ticket #120), written at test time.

Usage: gen_tone.py <dir>. Writes <dir>/tone.wav: the 1 kHz sine of
tests/crone_mixer (ticket #119): 1 s, mono, 48 kHz, -12 dBFS peak, 32-bit
float (format 3). A mono --in-wav feeds both inputs. Standard library only.
Also <dir>/chirp.wav (#121): the same format, a linear sweep from 100 Hz to
2 kHz over the second, so a lag measured against it is unique (a steady sine
fixes one only modulo its period).
"""
import math
import struct
import sys


def main():
    if len(sys.argv) != 2:
        sys.stderr.write("usage: gen_tone.py <dir>\n")
        return 2
    rate, peak = 48000, 10 ** (-12 / 20)
    frames = [peak * math.sin(2 * math.pi * 1000 * i / rate) for i in range(rate)]
    write(sys.argv[1] + "/tone.wav", frames, rate)
    f0, f1 = 100.0, 2000.0
    frames = [peak * math.sin(2 * math.pi * (f0 * t + (f1 - f0) * t * t / 2))
              for t in (i / rate for i in range(rate))]
    write(sys.argv[1] + "/chirp.wav", frames, rate)
    return 0


def write(path, frames, rate):
    data = struct.pack("<%df" % len(frames), *frames)
    fmt = struct.pack("<HHIIHH", 3, 1, rate, rate * 4, 4, 32)
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt
    body += b"data" + struct.pack("<I", len(data)) + data
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", len(body)) + body)


if __name__ == "__main__":
    sys.exit(main())
