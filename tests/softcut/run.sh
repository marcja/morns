#!/usr/bin/env bash
# `just test softcut` (ticket #120): softcut's 6 voices and 2 buffers run in
# the audio loop (engine/rt/mixer_process.cpp), and softcut.* Lua calls reach
# them directly (engine/platform/oracle_softcut.c). Voice 1 records the
# 1 kHz --in-wav sine into buffer 1; voice 2 plays buffer 1 back.
# Fixtures come from gen_tone.py at test time; nothing is committed.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP softcut (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/softcut/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/softcut.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/softcut/run.sh:1: error: $*"; fail=1; }

mkdir -p "$tmp/root/dust/code" "$tmp/root/dust/data" "$tmp/root/dust/audio" "$tmp/wav"
python3 -I "$here/gen_tone.py" "$tmp/wav" || { err "gen_tone.py failed"; exit 1; }

# --inputs with no events: --duration counts from init() done, which is also
# frame 0 of --in-wav, so the input lands at a known place in audio.wav
# (init frame = WAV frames - duration frames) whatever the boot took.
echo '{"format":"morns-inputs/1","events":[]}' >"$tmp/inputs.json"

# The scripts (fixtures here so stylua and the docs checks never see them).
# Mixer: input monitor off, reverb and compressor off, softcut at unity and
# the ADC sent to softcut. Each voice: no slews, filters bypassed (dry only),
# loop from 0, position 0.
# Voice 1 records input L into buffer 1 once over [0, 1.5] s (loop off, play
# off). Voice 2 plays buffer 1 over [0, 1] s, looping, at rate @RATE@, panned
# @PAN2@; from its second pass (1 s at rate 1) it plays the recording.
cat >"$tmp/play.lua.in" <<'EOF'
local function setup(v)
  softcut.enable(v, 1)
  softcut.buffer(v, 1)
  softcut.level_slew_time(v, 0)
  softcut.pan_slew_time(v, 0)
  softcut.rate_slew_time(v, 0)
  softcut.recpre_slew_time(v, 0)
  softcut.pre_filter_dry(v, 1)
  softcut.pre_filter_lp(v, 0)
  softcut.pre_filter_hp(v, 0)
  softcut.pre_filter_bp(v, 0)
  softcut.pre_filter_br(v, 0)
  softcut.post_filter_dry(v, 1)
  softcut.post_filter_lp(v, 0)
  softcut.post_filter_hp(v, 0)
  softcut.post_filter_bp(v, 0)
  softcut.post_filter_br(v, 0)
  softcut.loop_start(v, 0)
  softcut.position(v, 0)
end

function init()
  audio.level_adc(1)
  audio.level_dac(1)
  audio.level_monitor(0)
  audio.rev_off()
  audio.comp_off()
  audio.level_cut(1)
  audio.level_adc_cut(1)
  audio.level_cut_rev(0)
  for v = 1, 3 do
    setup(v)
  end
  softcut.level_input_cut(1, 1, 1)
  softcut.level_input_cut(2, 1, 0)
  softcut.rec_level(1, 1)
  softcut.pre_level(1, 0)
  softcut.loop_end(1, 1.5)
  softcut.loop(1, 0)
  softcut.level(1, 0)
  softcut.play(1, 0)
  softcut.rec(1, 1)
  softcut.level(2, 1)
  softcut.pan(2, @PAN2@)
  softcut.loop_end(2, 1)
  softcut.loop(2, 1)
  softcut.rate(2, @RATE@)
  softcut.rec(2, 0)
  softcut.play(2, 1)
  @EXTRA@
end
EOF
# mk <name> <rate> <pan2> <extra>: writes $tmp/<name>.lua.
mk() {
  sed -e "s/@RATE@/$2/" -e "s/@PAN2@/$3/" -e "s/@EXTRA@/$4/" "$tmp/play.lua.in" >"$tmp/$1.lua"
}
mk rate1 1 0 ""
mk rate2 2 0 ""
# clear_copy: voice 2 hard left; voice 3 plays buffer 2 over [0, 1] s hard
# right. At 1.2 s buffer 1 is copied to buffer 2, then buffer 1 is cleared.
mk clear_copy 1 -1 "softcut.buffer(3, 2) softcut.level(3, 1) softcut.pan(3, 1) softcut.loop_end(3, 1) softcut.loop(3, 1) softcut.play(3, 1) clock.run(function() clock.sleep(1.2) softcut.buffer_copy_mono(1, 2, 0, 0, 1) softcut.buffer_clear_channel(1) end)"

# copy_end: voice 3 records the input into buffer 2 once over [348.6, 349.5]
# s, near the end of the 349.525 s buffer. At 1.6 s, 100 s of buffer 2 from
# 348.8 s are copied to buffer 1 at 0: only the 0.725 s left in buffer 2 may
# be copied, so buffer 1 keeps its own recording after 0.725 s.
mk copy_end 1 0 "softcut.buffer(3, 2) softcut.level_input_cut(1, 3, 1) softcut.rec_level(3, 1) softcut.pre_level(3, 0) softcut.loop_start(3, 348.6) softcut.loop_end(3, 349.5) softcut.loop(3, 0) softcut.position(3, 348.6) softcut.play(3, 0) softcut.rec(3, 1) clock.run(function() clock.sleep(1.6) softcut.buffer_copy_mono(2, 1, 348.8, 0, 100) end)"

# run <name> <seconds> [more args]: sets rc. The input is $tmp/wav/$inwav.
inwav=tone.wav
run() {
  n=$1 d=$2
  shift 2
  "$bin" --headless --root "$tmp/root" --script "$tmp/$n.lua" --out "$tmp/o-$n" \
    --in-wav "$tmp/wav/$inwav" --inputs "$tmp/inputs.json" --duration "$d" "$@" \
    >"$tmp/$n.out" 2>"$tmp/$n.err" </dev/null
  rc=$?
}

# measure <mode> <out.wav> <in.wav> <duration frames>: key=value stats.
# Times are seconds from the init frame (output frames - duration frames).
measure() {
  python3 -I - "$@" <<'EOF'
import math, struct, sys

def read(path):
    data = open(path, "rb").read()
    pos, fmt = 12, None
    while pos + 8 <= len(data):
        cid, size = data[pos:pos + 4], struct.unpack("<I", data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            tag, ch, rate, _, align, bits = struct.unpack("<HHIIHH", body[:16])
            if tag == 0xFFFE:
                tag = struct.unpack("<H", body[24:26])[0]
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            assert fmt and fmt[0] == 3 and fmt[3] == 32, fmt
            v = struct.unpack("<%df" % (len(body) // 4), body[:len(body) // 4 * 4])
            return [list(v[c::fmt[1]]) for c in range(fmt[1])]
        pos += 8 + size + (size & 1)
    raise SystemExit("no data")

mode = sys.argv[1]
out = read(sys.argv[2])
inp = read(sys.argv[3])[0]
origin = len(out[0]) - int(sys.argv[4])
R = 48000

def db(x):
    return 20 * math.log10(x) if x > 0 else -999.0

def rms(xs):
    return math.sqrt(sum(x * x for x in xs) / len(xs)) if xs else 0.0

def win(ch, t0, t1):
    return out[ch][origin + int(t0 * R):origin + int(t1 * R)]

s = {}
if mode == "null":
    # Output L over [1.25, 1.75) s against the input delayed by D frames:
    # D maximizes |correlation| over the window (every 3rd frame) for D
    # within 1 s +/- 300 frames; the gain is the least-squares fit at that D
    # (its magnitude in dB, and its sign).
    a = origin + int(1.25 * R)
    o = out[0][a:a + int(0.5 * R)]
    best, lag = None, 0
    for d in range(R - 300, R + 301):
        i0 = a - origin - d
        if i0 < 0:
            continue
        c = abs(sum(x * y for x, y in zip(o[::3], inp[i0:i0 + len(o):3])))
        if best is None or c > best:
            best, lag = c, d
    i = inp[a - origin - lag:a - origin - lag + len(o)]
    g = sum(x * y for x, y in zip(o, i)) / sum(y * y for y in i)
    s["offset"] = lag
    s["gain"] = db(abs(g))
    s["sign"] = 1 if g >= 0 else -1
    s["level"] = db(rms(o))
    s["resid"] = db(rms([x - g * y for x, y in zip(o, i)]))
elif mode == "freq":
    # Dominant frequency of output L over [1.05, 1.45) s by zero crossings
    # (linear interpolation between samples).
    o = win(0, 1.05, 1.45)
    t = []
    for n in range(1, len(o)):
        if (o[n - 1] < 0) != (o[n] < 0) and o[n - 1] != o[n]:
            t.append(n - 1 + o[n - 1] / (o[n - 1] - o[n]))
    s["freq"] = (len(t) - 1) / 2.0 / ((t[-1] - t[0]) / R) if len(t) > 2 else 0.0
    s["level"] = db(rms(o))
elif mode == "copy_end":
    # Voice 2's third pass (2-3 s) plays buffer 1 after the copy: the copied
    # part, then buffer 1's own recording.
    s["copied"] = db(rms(win(0, 2.1, 2.6)))
    s["kept"] = db(rms(win(0, 2.78, 2.95)))
else:  # clear_copy
    s["l_before"] = db(rms(win(0, 1.05, 1.15)))
    s["r_before"] = db(max([abs(x) for x in win(1, 0.1, 1.15)] or [0.0]))
    s["l_after"] = db(max([abs(x) for x in win(0, 2.2, 2.9)] or [0.0]))
    s["r_after"] = db(rms(win(1, 2.2, 2.9)))
print(" ".join("%s=%.3f" % (k, v) if isinstance(v, float) else "%s=%d" % (k, v) for k, v in s.items()))
EOF
}
# get <stats> <key>
get() { printf '%s\n' "$1" | tr ' ' '\n' | sed -n "s/^$2=//p"; }
# ok <python expr>
ok() { python3 -I -c "import sys; sys.exit(0 if ($1) else 1)"; }

# analyse <name> <mode> <duration frames>: the run must have exited 0,
# written audio.wav and logged no softcut stub; sets st ("" on failure).
analyse() {
  st=""
  if [ "$rc" != 0 ]; then
    err "$1: exit $rc, want 0; stderr: $(tail -5 "$tmp/$1.err")"
  elif [ ! -s "$tmp/o-$1/audio.wav" ]; then
    err "$1: no audio.wav"
  else
    if /usr/bin/grep -E 'stub: o_(cut_|set_cut|set_level_cut|set_level_input_cut|set_pan_cut)' "$tmp/$1.err" >"$tmp/$1.stubs"; then
      err "$1: softcut calls still stubbed: $(tr '\n' ' ' <"$tmp/$1.stubs")"
    fi
    st=$(measure "$2" "$tmp/o-$1/audio.wav" "$tmp/wav/$inwav" "$3") || { err "$1: measure failed"; st=""; }
    echo "softcut: $1: $st"
  fi
}

# 1. Rate 1: the playback nulls against the input delayed by the measured
# offset (about 1 s, the loop length) to <= -60 dBFS, with signal present.
# The gain is -1.427 dB +/- 0.1: the centre pan's cos(pi/4) (-3.010 dB) times
# the 1.2 gain of softcut's record path (SoftClip, +1.584 dB). Its sign is
# negative, as upstream: the default Raised rec fade curve is -sin
# (softcut-lib FadeCurves.cpp:61-73) and a playing head reads its entry 999,
# about -1 (Interpolate.h tabLinear), so recording inverts polarity.
# The input is a chirp (gen_tone.py), so the lag that best matches is unique
# (#121; a steady sine fixed it only modulo its period). The offset is
# 48058 frames exactly: it pins the alignment of record and playback (rec
# offset, the one-block softcut -> mixer edge and when the voices start),
# and a change to any of them moves it.
inwav=chirp.wav
run rate1 2.5 --fast
analyse rate1 null 120000
inwav=tone.wav
if [ -n "$st" ]; then
  r=$(get "$st" resid)
  l=$(get "$st" level)
  ok "$l > -25" || err "rate 1: playback level $l dBFS, want the recording (> -25)"
  ok "$r <= -60" || err "rate 1: null residual $r dBFS, want <= -60"
  o=$(get "$st" offset)
  ok "$o == 48058" || err "rate 1: offset $o frames, want 48058"
  sg=$(get "$st" sign)
  ok "$sg == -1" || err "rate 1: gain sign $sg, want -1 (softcut's record path inverts)"
  g=$(get "$st" gain)
  ok "abs($g + 1.427) <= 0.1" || err "rate 1: gain $g dB, want -1.427 +/- 0.1"
fi

# 2. Rate 2: the 1 kHz recording plays back at 2 kHz +/- 1%.
run rate2 2.5 --fast
analyse rate2 freq 120000
if [ -n "$st" ]; then
  f=$(get "$st" freq)
  l=$(get "$st" level)
  ok "$l > -25" || err "rate 2: playback level $l dBFS, want the recording (> -25)"
  ok "abs($f - 2000) <= 20" || err "rate 2: dominant frequency $f Hz, want 2000 +/- 1%"
fi

# 3. buffer_copy_mono and buffer_clear_channel (paced: clock.sleep counts
# audio frames, and the copy and clear run on the buffer worker thread).
# Buffer 2 is silent until the copy (softcut.reset() cleared it at script
# load); buffer 1 plays until the clear; afterwards buffer 1 is silent and
# buffer 2 holds the recording.
run clear_copy 3
analyse clear_copy clear_copy 144000
if [ -n "$st" ]; then
  v=$(get "$st" l_before)
  ok "$v > -25" || err "clear/copy: buffer 1 before the clear at $v dBFS, want the recording (> -25)"
  v=$(get "$st" r_before)
  ok "$v <= -100" || err "clear/copy: buffer 2 before the copy peaks at $v dBFS, want silence (<= -100)"
  v=$(get "$st" l_after)
  ok "$v <= -100" || err "clear/copy: buffer 1 after the clear peaks at $v dBFS, want silence (<= -100)"
  v=$(get "$st" r_after)
  ok "$v > -25" || err "clear/copy: buffer 2 after the copy at $v dBFS, want the recording (> -25)"
fi

# 4. A copy that asks for more than the source holds is cut at the source's
# end: the engine survives it and buffer 1 keeps its recording past the
# copied 0.725 s.
run copy_end 3.2
analyse copy_end copy_end 153600
if [ -n "$st" ]; then
  v=$(get "$st" copied)
  ok "$v > -25" || err "copy at the end: copied part at $v dBFS, want the recording (> -25)"
  v=$(get "$st" kept)
  ok "$v > -25" || err "copy at the end: buffer 1 after 0.725 s at $v dBFS, want its recording kept (> -25)"
fi

if [ $fail = 0 ]; then echo "softcut: PASS"; else exit 1; fi
