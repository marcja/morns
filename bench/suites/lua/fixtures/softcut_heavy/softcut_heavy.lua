-- softcut_heavy: bench lua suite fixture (ticket #127). Six softcut voices
-- loop (three also overdub), phase polls at 0.05 s, and a 30 fps metro
-- redraws one bar per voice at its phase. When the bench probe
-- (lib/bench_probe.lua) is done the voices stop and the bars park at fixed
-- positions, so the final screen does not depend on wall-time polls.
local probe = include("lib/bench_probe")

local VOICES = 6
local LOOP = 8 -- seconds
local phase = {}
local parked = false
local redraw_metro

local function loop_start(i)
  return 1 + (i - 1) * 10
end

local function park()
  parked = true
  redraw_metro:stop()
  for i = 1, VOICES do
    softcut.rec(i, 0)
    softcut.play(i, 0)
    phase[i] = loop_start(i) + i * LOOP / 8
  end
  redraw()
end

function init()
  softcut.buffer_clear()
  for i = 1, VOICES do
    softcut.enable(i, 1)
    softcut.buffer(i, (i - 1) % 2 + 1)
    softcut.level(i, 0.5)
    softcut.pan(i, (i - 3.5) / 3)
    softcut.rate(i, 0.5 + i * 0.25)
    softcut.loop(i, 1)
    softcut.loop_start(i, loop_start(i))
    softcut.loop_end(i, loop_start(i) + LOOP)
    softcut.position(i, loop_start(i))
    softcut.fade_time(i, 0.01)
    softcut.rec_level(i, 0.5)
    softcut.pre_level(i, 0.5)
    softcut.rec(i, i % 2)
    softcut.play(i, 1)
    softcut.phase_quant(i, 0.05)
    phase[i] = loop_start(i)
  end
  softcut.event_phase(function(i, pos)
    if not parked and phase[i] then
      phase[i] = pos
    end
  end)
  softcut.poll_start_phase()
  redraw_metro = metro.init(function()
    redraw()
  end, 1 / 30)
  redraw_metro:start()
  probe.start(park)
end

function redraw()
  screen.clear()
  screen.aa(0)
  screen.line_width(1)
  screen.font_size(8)
  for i = 1, VOICES do
    local y = i * 10
    local x = 16 + math.floor((phase[i] - loop_start(i)) / LOOP * 104)
    screen.level(2)
    screen.move(16, y)
    screen.line(120, y)
    screen.stroke()
    screen.level(15)
    screen.rect(x, y - 3, 3, 6)
    screen.fill()
    screen.level(6)
    screen.move(0, y + 3)
    screen.text("v" .. i)
  end
  screen.update()
end
