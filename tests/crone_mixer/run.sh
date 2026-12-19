#!/usr/bin/env bash
# `just test crone_mixer` (ticket #119): the ported crone mixer runs in the
# audio loop, audio.* calls reach it directly (engine/platform/oracle_mixer.c),
# its output is audio.wav, and --in-wav <path> feeds the ADC input.
# Fixtures come from gen_tone.py at test time; nothing is committed.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP crone_mixer (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/crone_mixer/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/crone_mixer.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/crone_mixer/run.sh:1: error: $*"; fail=1; }

mkdir -p "$tmp/root/dust/code" "$tmp/root/dust/data" "$tmp/root/dust/audio" "$tmp/wav"
python3 -I "$here/gen_tone.py" "$tmp/wav" || { err "gen_tone.py failed"; exit 1; }

# --inputs with no events: --duration counts from init() done, which is also
# frame 0 of --in-wav, so the input lands at a known place in audio.wav
# (init frame = WAV frames - duration frames) whatever the boot took.
echo '{"format":"morns-inputs/1","events":[]}' >"$tmp/inputs.json"

# Mixer states (fixtures here so stylua and the docs checks never see them).
# gain: the state the ticket names; reverb and compressor off.
# monitor_stereo: the 2x2 monitor matrix is the identity (L->L, R->R), so
# each output channel nulls against its own input channel x 0.5.
cat >"$tmp/gain.lua" <<'EOF'
function init()
  audio.monitor_stereo()
  audio.level_adc(1)
  audio.level_dac(1)
  audio.level_monitor(0.5)
  audio.rev_off()
  audio.comp_off()
end
EOF
# rev: as gain, plus the reverb on with its defaults, the monitor sent to it
# and its return at unity (rev_return_level's 0 dB default in norns params).
cat >"$tmp/rev.lua" <<'EOF'
function init()
  audio.monitor_stereo()
  audio.level_adc(1)
  audio.level_dac(1)
  audio.level_monitor(0.5)
  audio.comp_off()
  audio.rev_on()
  audio.level_monitor_rev(1)
  audio.level_rev_dac(1)
end
EOF
# comp_off / comp_on: the 0 dBFS burst at unity monitor level.
cat >"$tmp/comp_off.lua" <<'EOF'
function init()
  audio.monitor_stereo()
  audio.level_monitor(1)
  audio.rev_off()
  audio.comp_off()
end
EOF
cat >"$tmp/comp_on.lua" <<'EOF'
function init()
  audio.monitor_stereo()
  audio.level_monitor(1)
  audio.rev_off()
  audio.comp_on()
  audio.comp_mix(1)
end
EOF

dur=2.5
dur_frames=120000

# run <name> <script> <in-wav> [more args]: a --fast run; sets rc.
run() {
  n=$1 s=$2 w=$3
  shift 3
  "$bin" --headless --root "$tmp/root" --script "$tmp/$s.lua" --out "$tmp/o-$n" \
    --in-wav "$w" --inputs "$tmp/inputs.json" --duration "$dur" --fast "$@" \
    >"$tmp/$n.out" 2>"$tmp/$n.err" </dev/null
  rc=$?
}

# measure <out.wav> <in.wav>: prints key=value stats of the output, with the
# input placed at the init frame (output frames - duration frames). Levels
# in dB; windows in seconds from that frame.
measure() {
  python3 -I - "$1" "$2" "$dur_frames" <<'EOF'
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
            ch = fmt[1]
            return [list(v[c::ch]) for c in range(ch)], fmt[2]
        pos += 8 + size + (size & 1)
    raise SystemExit("no data")

out, _ = read(sys.argv[1])
inp, rate = read(sys.argv[2])
if len(inp) == 1:
    inp = [inp[0], inp[0]]
inp = inp[:2]  # --in-wav uses the first two channels
n_out = len(out[0])
origin = n_out - int(sys.argv[3])
n_in = len(inp[0])

def db(x):
    return 20 * math.log10(x) if x > 0 else -999.0

def rms(xs):
    return math.sqrt(sum(x * x for x in xs) / len(xs)) if xs else 0.0

def win(ch, t0, t1):
    return out[ch][origin + int(t0 * 48000):origin + int(t1 * 48000)]

def iwin(ch, t0, t1):
    return inp[ch][int(t0 * 48000):int(t1 * 48000)]

s = {"origin": origin, "frames": n_out}
for c, name in ((0, "l"), (1, "r")):
    o, i = win(c, 0.5, 1.5), iwin(c, 0.5, 1.5)
    s["gain_" + name] = db(rms(o)) - db(rms(i))
    s["resid_" + name] = db(rms([a - 0.5 * b for a, b in zip(o, i)]))
s["rms12"] = db(rms(win(0, 1.0, 2.0) + win(1, 1.0, 2.0)))
s["peak"] = db(max(abs(x) for c in (0, 1) for x in out[c][origin:]))
s["peak_steady"] = db(max(abs(x) for c in (0, 1) for x in win(c, 0.1, n_in / 48000.0)))
s["pre"] = db(max([abs(x) for c in (0, 1) for x in out[c][:origin]] or [0.0]))
tail0 = origin + n_in + 4800
s["tail"] = db(max([abs(x) for c in (0, 1) for x in out[c][tail0:]] or [0.0]))
s["lr_diff"] = db(max(abs(a - b) for a, b in zip(out[0][origin:], out[1][origin:])))
s["level"] = db(rms(win(0, 0.25, 0.75)))
print(" ".join("%s=%.3f" % (k, v) if isinstance(v, float) else "%s=%d" % (k, v) for k, v in s.items()))
EOF
}
# get <stats> <key>
get() { printf '%s\n' "$1" | tr ' ' '\n' | sed -n "s/^$2=//p"; }
# ok <python expr>
ok() { python3 -I -c "import sys; sys.exit(0 if ($1) else 1)"; }

# analyse <name> <in.wav>: run must have exited 0 and written audio.wav;
# sets st (the measure line) or "" on failure.
analyse() {
  st=""
  if [ "$rc" != 0 ]; then
    err "$1: exit $rc, want 0; stderr: $(tail -5 "$tmp/$1.err")"
  elif [ ! -s "$tmp/o-$1/audio.wav" ]; then
    err "$1: no audio.wav"
  else
    st=$(measure "$tmp/o-$1/audio.wav" "$2") || { err "$1: measure failed"; st=""; }
    echo "crone_mixer: $1: $st"
  fi
}

# 1. Gain: level_monitor(0.5) gives -6.02 dB +/- 0.1 on each channel, and
# each channel nulls against its own input channel x 0.5 to <= -90 dBFS (L
# and R differ, so a swap fails). Silence (<= -300 dBFS) before frame 0 of
# --in-wav and after its end (no looping).
run gain gain "$tmp/wav/tone.wav"
analyse gain "$tmp/wav/tone.wav"
if [ -n "$st" ]; then
  for c in l r; do
    g=$(get "$st" gain_$c)
    ok "abs($g + 6.0206) <= 0.1" || err "gain $c: $g dB, want -6.02 +/- 0.1"
    r=$(get "$st" resid_$c)
    ok "$r <= -90" || err "null $c: residual $r dBFS, want <= -90"
  done
  p=$(get "$st" pre)
  ok "$p <= -300" || err "before frame 0 of --in-wav: peak $p dBFS, want silence (<= -300)"
  t=$(get "$st" tail)
  ok "$t <= -300" || err "after --in-wav ends: peak $t dBFS, want silence (<= -300, no looping)"
  rms_off=$(get "$st" rms12)
fi

# 2. Reverb on (defaults, monitor -> reverb at 1) changes the 1-2 s RMS by
# more than 1 dB against reverb off.
run rev rev "$tmp/wav/tone.wav"
analyse rev "$tmp/wav/tone.wav"
if [ -n "$st" ] && [ -n "${rms_off:-}" ]; then
  r=$(get "$st" rms12)
  ok "abs($r - $rms_off) > 1" || err "reverb: RMS 1-2 s $r dB vs $rms_off dB off, want > 1 dB apart"
fi

# 3. Compressor on (defaults, mix 1) against off, on the 0 dBFS burst:
# - steady state: after the first 100 ms (the 5 ms attack has settled) the
#   peak is at least 3 dB lower with it on (ticket #119's criterion);
# - onset: over the whole burst the peak with it on stays <= +4 dBFS. Before
#   the attack engages the onset passes with the 4 dB makeup gain
#   (gain_post), as on norns: about +3.4 dBFS measured. The bound catches a
#   broken detector, which would leave the whole burst at about +4 dBFS.
run comp_off comp_off "$tmp/wav/burst.wav"
analyse comp_off "$tmp/wav/burst.wav"
poff=$(get "$st" peak_steady)
run comp_on comp_on "$tmp/wav/burst.wav"
analyse comp_on "$tmp/wav/burst.wav"
pon=$(get "$st" peak_steady)
pon_all=$(get "$st" peak)
if [ -n "$poff" ] && [ -n "$pon" ]; then
  ok "$pon <= $poff - 3" || err "compressor: peak after 100 ms $pon dBFS on vs $poff off, want >= 3 dB lower"
  ok "$pon_all <= 4" || err "compressor: onset peak $pon_all dBFS, want <= +4 dBFS"
fi

# 4. A mono --in-wav goes to both inputs.
run mono gain "$tmp/wav/mono.wav"
analyse mono "$tmp/wav/mono.wav"
if [ -n "$st" ]; then
  d=$(get "$st" lr_diff)
  l=$(get "$st" level)
  ok "$d <= -120 and $l > -30" || err "mono --in-wav: L-R diff $d dB, level $l dB; want equal channels with signal"
fi

# 5. A 3-channel --in-wav: the first two channels are L and R.
run three gain "$tmp/wav/three.wav"
analyse three "$tmp/wav/three.wav"
if [ -n "$st" ]; then
  for c in l r; do
    r=$(get "$st" resid_$c)
    ok "$r <= -90" || err "3-channel --in-wav $c: residual $r dBFS against channel $c x 0.5, want <= -90"
  done
fi

# 6. --in-wav must be 48 kHz (exit 2); a missing file is a usage error too.
run r44 gain "$tmp/wav/tone44k.wav"
[ "$rc" = 2 ] || err "--in-wav at 44.1 kHz: exit $rc, want 2"
run missing gain "$tmp/wav/nope.wav"
[ "$rc" = 2 ] || err "--in-wav missing file: exit $rc, want 2"

if [ $fail = 0 ]; then echo "crone_mixer: PASS"; else exit 1; fi
