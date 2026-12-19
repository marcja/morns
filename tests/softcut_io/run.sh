#!/usr/bin/env bash
# `just test softcut_io` (ticket #121): softcut buffer file I/O through the
# buffer worker and the path translator, buffer_render, audio.file_info and
# the polls (system polls amp_*, the softcut phase poll) delivered to Lua.
# Fixtures come from gen_tone.py at test time; nothing is committed.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP softcut_io (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/softcut_io/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/softcut_io.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/softcut_io/run.sh:1: error: $*"; fail=1; }

root="$tmp/root"
mkdir -p "$root/dust/code" "$root/dust/data" "$root/dust/audio"
python3 -I "$here/gen_tone.py" "$root/dust/audio" || { err "gen_tone.py failed"; exit 1; }

# --inputs with no events: --duration counts from init() done.
echo '{"format":"morns-inputs/1","events":[]}' >"$tmp/inputs.json"

# The script (a fixture here so stylua and the docs checks never see it). No
# engine.name: engine None, so the polls are the system polls alone.
# Paths are norns paths (_path.audio); the engine translates them.
# - init(): audio.file_info, poll.set('amp_in_l') with no engine, then the
#   reads: tone.wav L into buffer 1 at 0; click.wav (both channels) into both
#   buffers at 2 s; click.wav R from 0.1 s, 1 s of it (the 0.9 s left), into
#   buffer 2 at 5 s.
# - Voice 1 plays buffer 1 over [0, 1] s, looping, at rate 1, with
#   phase_quant 0.25 and the phase poll on: 4 quantized phases a second.
# - amp_out_l at 0.1 s.
# - At 0.5 s (the reads are done): render 64 samples of buffer 1 over
#   [0, 1] s, and write the buffers back to dust/audio.
# - Callbacks are counted over [1, 3] s.
cat >"$tmp/io.lua" <<'EOF'
local A = _path.audio
local n_phase, n_amp, last_amp, n_huge = 0, 0, -1, 0

function init()
  print('FILEINFO', audio.file_info(A .. 'tone.wav'))
  print('FILEINFO-MISSING', audio.file_info(A .. 'nope.wav'))
  print('AMPIN', poll.set('amp_in_l') ~= nil, poll.set('no_such_poll') == nil)

  softcut.buffer_read_mono(A .. 'tone.wav', 0, 0, -1, 1, 1)
  softcut.buffer_read_stereo(A .. 'click.wav', 0, 2, -1)
  softcut.buffer_read_mono(A .. 'click.wav', 0.1, 5, 1, 2, 2)

  audio.level_dac(1)
  audio.level_monitor(0)
  audio.rev_off()
  audio.comp_off()
  audio.level_cut(1)
  softcut.enable(1, 1)
  softcut.buffer(1, 1)
  softcut.level(1, 1)
  softcut.level_slew_time(1, 0)
  softcut.rate_slew_time(1, 0)
  softcut.loop_start(1, 0)
  softcut.loop_end(1, 1)
  softcut.loop(1, 1)
  softcut.position(1, 0)
  softcut.rate(1, 1)
  softcut.rec(1, 0)
  softcut.play(1, 1)
  softcut.phase_quant(1, 0.25)
  softcut.event_phase(function(v, _)
    if v == 1 then
      n_phase = n_phase + 1
    end
  end)
  softcut.poll_start_phase()

  local p = poll.set('amp_out_l', function(v)
    n_amp = n_amp + 1
    last_amp = v
  end)
  p.time = 0.1
  p:start()

  -- A period of math.huge is capped (1 day): one callback at the start, then
  -- none, rather than a wrapped deadline spinning the poll thread.
  local h = poll.set('amp_in_r', function(_)
    n_huge = n_huge + 1
  end)
  h.time = math.huge
  h:start()

  softcut.event_render(function(ch, start, spp, s)
    print('RENDER', ch, start, string.format('%.6f', spp), #s)
  end)

  clock.run(function()
    clock.sleep(0.5)
    -- Bad channels and counts are dropped; a huge count is cut to the
    -- frames in the range (48000).
    softcut.render_buffer(3, 0, 1, 64)
    softcut.render_buffer(0, 0, 1, 64)
    softcut.render_buffer(1, 0, 1, -5)
    softcut.render_buffer(1, 0, 1, 64)
    softcut.render_buffer(1, 0, 1, 2147483647)
    softcut.buffer_write_mono(A .. 'out.wav', 0, 1, 1)
    softcut.buffer_write_stereo(A .. 'out_click.wav', 2, 1)
    softcut.buffer_write_mono(A .. 'out_click_r.wav', 5, 0.6, 2)
    clock.sleep(0.5)
    local np, na = n_phase, n_amp
    clock.sleep(2)
    print('PHASE', n_phase - np)
    print('AMP', n_amp - na, string.format('%.4f', last_amp))
    print('HUGE', n_huge)
  end)
end
EOF

"$bin" --headless --root "$root" --script "$tmp/io.lua" --out "$tmp/o" \
  --inputs "$tmp/inputs.json" --duration 3.5 >"$tmp/io.out" 2>"$tmp/io.err" </dev/null
rc=$?
[ "$rc" = 0 ] || err "exit $rc, want 0; stderr: $(tail -5 "$tmp/io.err")"
if /usr/bin/grep -E 'stub: (snd_file|o_cut_buffer_(read|write|render)|o_cut_query|o_poll_(start|stop)_(vu|cut_phase)|o_set_poll|o_request_poll)' "$tmp/io.err" >"$tmp/stubs"; then
  err "still stubbed: $(tr '\n' ' ' <"$tmp/stubs")"
fi
line() { /usr/bin/grep "^$1	" "$tmp/io.out" | head -1; }
# ok <python expr>
ok() { python3 -I -c "import sys; sys.exit(0 if ($1) else 1)"; }

# audio.file_info: 2 ch, 48000 frames, 48000 Hz; a missing file is 0 0 0.
l=$(line FILEINFO)
[ "$l" = "$(printf 'FILEINFO\t2\t48000\t48000')" ] || err "audio.file_info(tone.wav): '$l', want 2 48000 48000"
l=$(line FILEINFO-MISSING)
[ "$l" = "$(printf 'FILEINFO-MISSING\t0\t0\t0')" ] || err "audio.file_info(missing): '$l', want 0 0 0"

# poll.set('amp_in_l') returns a poll with no engine (the system polls).
l=$(line AMPIN)
[ "$l" = "$(printf 'AMPIN\ttrue\ttrue')" ] || err "poll.set('amp_in_l') under engine None: '$l', want a poll (true true)"

# buffer_render: the callback gets channel 1, start 0, 1/64 s per sample and
# the 64 samples asked for.
# Only the two valid requests call back (the bad channels 3 and 0 and the
# count -5 are dropped), in order; the huge count is cut to 48000 samples.
r=$(/usr/bin/grep '^RENDER	' "$tmp/io.out" | cut -f2,5 | tr '\t\n' ', ')
[ "$r" = "1,64 1,48000 " ] || err "render callbacks (ch,count): '$r', want '1,64 1,48000 '"
l=$(line RENDER)
[ "$l" = "$(printf 'RENDER\t1\t0.0\t0.015625\t64')" ] || [ "$l" = "$(printf 'RENDER\t1\t0\t0.015625\t64')" ] ||
  err "render callback: '$l', want RENDER 1 0 0.015625 64"

# p.time = math.huge: one callback at the start, then none.
l=$(line HUGE)
[ "$l" = "$(printf 'HUGE\t1')" ] || err "poll with time math.huge: '$l', want HUGE 1 (capped period, no spin)"

# Phase poll: 4 +/- 1 callbacks a second over 2 s.
l=$(line PHASE)
n=$(printf '%s\n' "$l" | cut -f2)
ok "'$n'.isdigit() and abs(int('$n') - 8) <= 2" || err "phase poll: '$l' over 2 s, want 8 +/- 2 (4 +/- 1 per second)"
echo "softcut_io: phase callbacks in 2 s: $n"

# amp_out_l at 0.1 s: 10 +/- 2 callbacks a second over 2 s, and the value
# sees voice 1 playing the tone.
l=$(line AMP)
n=$(printf '%s\n' "$l" | cut -f2)
v=$(printf '%s\n' "$l" | cut -f3)
ok "'$n'.isdigit() and abs(int('$n') - 20) <= 4" || err "amp_out_l poll: '$l' over 2 s, want 20 +/- 4 (10 +/- 2 per second)"
ok "0.05 < float('${v:-0}') < 1.0" || err "amp_out_l value $v, want the playing tone (0.05..1)"
echo "softcut_io: amp_out_l callbacks in 2 s: $n, last $v"

# The written files against the sources.
res=$(python3 -I - "$root/dust/audio" "$tmp/o/audio.wav" <<'EOF'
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
            tag, ch, rate, bits = fmt
            n = len(body) // (bits // 8)
            if tag == 3 and bits == 32:
                v = struct.unpack("<%df" % n, body[:n * 4])
            elif tag == 1 and bits == 16:
                v = [x / 32768.0 for x in struct.unpack("<%dh" % n, body[:n * 2])]
            elif tag == 1 and bits == 24:
                v = [int.from_bytes(body[i:i + 3], "little", signed=True) / 8388608.0
                     for i in range(0, n * 3, 3)]
            else:
                raise SystemExit("format %r" % (fmt,))
            return rate, [list(v[c::ch]) for c in range(ch)]
        pos += 8 + size + (size & 1)
    raise SystemExit("no data in " + path)

def db(x):
    return 20 * math.log10(x) if x > 0 else -999.0

def rms(xs):
    return math.sqrt(sum(x * x for x in xs) / len(xs)) if xs else 0.0

def clicks(xs):
    return [(i, round(x, 3)) for i, x in enumerate(xs) if abs(x) > 1e-3]

d = sys.argv[1]
errs = []
try:
    _, src = read(d + "/tone.wav")
    rate, out = read(d + "/out.wav")
    if rate != 48000 or len(out) != 1 or len(out[0]) != 48000:
        errs.append("out.wav: %d Hz, %d ch, %d frames, want 48000 Hz mono 48000 frames"
                    % (rate, len(out), len(out[0])))
    resid = db(rms([a - b for a, b in zip(out[0], src[0])]))
    print("null %.1f dBFS" % resid)
    if not resid <= -90:
        errs.append("out.wav nulls against tone.wav to %.1f dBFS, want <= -90" % resid)
except (OSError, SystemExit) as e:
    errs.append("out.wav: %s" % e)
try:
    _, oc = read(d + "/out_click.wav")
    if len(oc) != 2 or clicks(oc[0]) != [(12000, 0.5)] or clicks(oc[1]) != [(30000, -0.5)]:
        errs.append("out_click.wav clicks L %s R %s, want L [(12000, 0.5)] R [(30000, -0.5)]"
                    % (clicks(oc[0])[:4], clicks(oc[1])[:4] if len(oc) > 1 else None))
except (OSError, SystemExit) as e:
    errs.append("out_click.wav: %s" % e)
try:
    _, ocr = read(d + "/out_click_r.wav")
    # 0.6 s from 5 s holds click.wav R from 0.1 s: its click at 30000 - 4800.
    if len(ocr) != 1 or len(ocr[0]) != 28800 or clicks(ocr[0]) != [(25200, -0.5)]:
        errs.append("out_click_r.wav: %d ch, %d frames, clicks %s; want mono, 28800, [(25200, -0.5)]"
                    % (len(ocr), len(ocr[0]), clicks(ocr[0])[:4]))
except (OSError, SystemExit) as e:
    errs.append("out_click_r.wav: %s" % e)
try:
    _, a = read(sys.argv[2])
    level = db(rms(a[0][-48000:]))
    print("play %.1f dBFS" % level)
    if not level > -25:
        errs.append("audio.wav: voice 1 plays at %.1f dBFS, want the tone (> -25)" % level)
except (OSError, SystemExit) as e:
    errs.append("audio.wav: %s" % e)
print("ERR " + "; ".join(errs) if errs else "OK")
EOF
) || err "file check failed"
printf '%s\n' "$res" | sed 's/^/softcut_io: /'
case "$res" in *ERR*) err "$(printf '%s\n' "$res" | /usr/bin/grep '^ERR')" ;; esac

if [ $fail = 0 ]; then echo "softcut_io: PASS"; else exit 1; fi
