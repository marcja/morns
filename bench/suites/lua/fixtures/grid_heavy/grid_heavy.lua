-- grid_heavy: bench lua suite fixture (ticket #127). A 60 Hz metro sets all
-- 128 LEDs of a 16x8 grid and refreshes it; each grid key press toggles a
-- cell and redraws the screen (the cells and the press count). The suite
-- sends a press every 50 ms. When the bench probe (lib/bench_probe.lua) is
-- done the metro stops and the screen is redrawn once more.
local probe = include("lib/bench_probe")

local g = grid.connect()
local lit = {}
local presses = 0
local tick = 0
local grid_metro

local function grid_redraw()
  tick = tick + 1
  for x = 1, 16 do
    for y = 1, 8 do
      g:led(x, y, lit[x][y] and 15 or (x + y + tick) % 8)
    end
  end
  g:refresh()
end

function init()
  for x = 1, 16 do
    lit[x] = {}
    for y = 1, 8 do
      lit[x][y] = false
    end
  end
  g.key = function(x, y, z)
    if z == 1 and lit[x] and lit[x][y] ~= nil then
      presses = presses + 1
      lit[x][y] = not lit[x][y]
      redraw()
    end
  end
  grid_metro = metro.init(grid_redraw, 1 / 60)
  grid_metro:start()
  probe.start(function()
    grid_metro:stop()
    redraw()
  end)
  redraw()
end

function redraw()
  screen.clear()
  screen.aa(0)
  for x = 1, 16 do
    for y = 1, 8 do
      screen.level(lit[x][y] and 15 or 2)
      screen.rect((x - 1) * 6, (y - 1) * 6, 5, 5)
      screen.fill()
    end
  end
  screen.level(15)
  screen.font_size(8)
  screen.move(100, 20)
  screen.text(presses)
  screen.update()
end
