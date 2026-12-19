#!/usr/bin/env python3
"""Compare norns screen PNGs by level (ticket #113). Standard library only.

  compare_png.py A.png B.png [--max-diff 1] [--max-frac 0.005]
      Exit 0 when every pixel's level differs by at most --max-diff and at
      most --max-frac of the pixels differ by more; prints a summary line.
  compare_png.py A.png --level X Y [--level X Y ...]
      Prints the level at each pixel, one per line.
  compare_png.py A.png --ascii
      Prints the screen as hex levels, one row per line (for eyeballing).

A level is 0..15: the pixel composited on black (reference PNGs are
transparent), its gray value scaled to 16 levels.
"""
import argparse
import struct
import sys
import zlib


def read_png(path):
    """Returns (width, height, levels), levels a list of rows of ints 0..15."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("%s: not a PNG" % path)
    pos, idat, ihdr = 8, b"", None
    while pos < len(data):
        (n,) = struct.unpack(">I", data[pos : pos + 4])
        kind = data[pos + 4 : pos + 8]
        body = data[pos + 8 : pos + 8 + n]
        pos += 12 + n
        if kind == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    if ihdr is None:
        raise ValueError("%s: no IHDR" % path)
    w, h, depth, ctype, _, _, interlace = ihdr
    channels = {0: 1, 2: 3, 4: 2, 6: 4}.get(ctype)
    if depth != 8 or channels is None or interlace != 0:
        raise ValueError("%s: unsupported PNG (depth %d, color type %d)" % (path, depth, ctype))
    raw = zlib.decompress(idat)
    stride = w * channels
    prev = bytearray(stride)
    levels = []
    for y in range(h):
        ftype = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1 : (y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - channels] if i >= channels else 0
            b = prev[i]
            c = prev[i - channels] if i >= channels else 0
            if ftype == 1:
                line[i] = (line[i] + a) & 0xFF
            elif ftype == 2:
                line[i] = (line[i] + b) & 0xFF
            elif ftype == 3:
                line[i] = (line[i] + (a + b) // 2) & 0xFF
            elif ftype == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[i] = (line[i] + pred) & 0xFF
        prev = line
        row = []
        for x in range(w):
            px = line[x * channels : (x + 1) * channels]
            if channels in (1, 2):
                gray = px[0]
            else:
                gray = (px[0] + px[1] + px[2]) / 3.0
            alpha = px[-1] if channels in (2, 4) else 255
            row.append(int(round(gray * alpha / 255.0 * 15 / 255.0)))
        levels.append(row)
    return w, h, levels


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("a")
    ap.add_argument("b", nargs="?")
    ap.add_argument("--max-diff", type=int, default=1)
    ap.add_argument("--max-frac", type=float, default=0.005)
    ap.add_argument("--level", nargs=2, type=int, action="append", metavar=("X", "Y"))
    ap.add_argument("--ascii", action="store_true")
    args = ap.parse_args()
    try:
        wa, ha, la = read_png(args.a)
        if args.level or args.ascii:
            for x, y in args.level or []:
                print(la[y][x])
            if args.ascii:
                for row in la:
                    print("".join("%x" % v if v else "." for v in row))
            return 0
        if args.b is None:
            ap.error("need a second PNG, --level or --ascii")
        wb, hb, lb = read_png(args.b)
    except (OSError, ValueError, zlib.error) as e:
        print("compare_png: %s" % e)
        return 2
    if (wa, ha) != (wb, hb):
        print("compare_png: FAIL size %dx%d vs %dx%d" % (wa, ha, wb, hb))
        return 1
    worst, over = 0, 0
    for ra, rb in zip(la, lb):
        for va, vb in zip(ra, rb):
            d = abs(va - vb)
            worst = max(worst, d)
            if d > args.max_diff:
                over += 1
    frac = over / float(wa * ha)
    ok = frac <= args.max_frac
    print(
        "compare_png: %s max level diff %d, %d px (%.3f%%) over %d (limit %.3f%%)"
        % ("PASS" if ok else "FAIL", worst, over, frac * 100, args.max_diff, args.max_frac * 100)
    )
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
