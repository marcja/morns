#!/usr/bin/env python3
"""Fixtures for tests/crone_mixer (ticket #119), written at test time.

Usage: gen_tone.py <dir>. Writes 32-bit float WAVs (format 3) into <dir>:
  tone.wav      1 kHz sine, 2 s, stereo, 48 kHz, -12 dBFS peak
  burst.wav     1 kHz sine, 1 s, stereo, 48 kHz, 0 dBFS peak (compressor test)
  mono.wav      1 kHz sine, 1 s, mono, 48 kHz, -12 dBFS peak
  tone44k.wav   1 kHz sine, 1 s, stereo, 44.1 kHz (--in-wav must refuse it)
Standard library only.
"""
import math
import struct
import sys


def write_wav(path, rate, channels, frames):
    """frames: list of per-frame tuples of floats."""
    data = b"".join(struct.pack("<%df" % channels, *f) for f in frames)
    fmt = struct.pack("<HHIIHH", 3, channels, rate, rate * channels * 4, channels * 4, 32)
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt
    body += b"data" + struct.pack("<I", len(data)) + data
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", len(body)) + body)


def sine(rate, seconds, peak, channels):
    n = int(round(rate * seconds))
    out = []
    for i in range(n):
        v = peak * math.sin(2 * math.pi * 1000 * i / rate)
        out.append((v,) * channels)
    return out


def main():
    if len(sys.argv) != 2:
        sys.stderr.write("usage: gen_tone.py <dir>\n")
        return 2
    d = sys.argv[1]
    m12 = 10 ** (-12 / 20)
    write_wav(d + "/tone.wav", 48000, 2, sine(48000, 2.0, m12, 2))
    write_wav(d + "/burst.wav", 48000, 2, sine(48000, 1.0, 1.0, 2))
    write_wav(d + "/mono.wav", 48000, 1, sine(48000, 1.0, m12, 1))
    write_wav(d + "/tone44k.wav", 44100, 2, sine(44100, 1.0, m12, 2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
