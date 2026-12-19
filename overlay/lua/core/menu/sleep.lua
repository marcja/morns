-- morns overlay for core/menu/sleep (norns v2.9.4 lua/core/menu/sleep.lua), ticket #117.
-- Runs the upstream page, then makes it inert: sleep (sudo shutdown) has no
-- meaning on morns. The page says "not on morns", K3 and the encoders do
-- nothing, and K2 still goes back to HOME so the menu never gets stuck here.

-- The upstream file: the first core/menu/sleep on package.path that is not this one.
local self = debug.getinfo(1, "S").source:gsub("^@", "")
local upstream
for template in package.path:gmatch("[^;]+") do
  local f = template:gsub("%?", "core/menu/sleep")
  if f ~= self then
    local h = io.open(f, "r")
    if h then
      h:close()
      upstream = f
      break
    end
  end
end
assert(upstream, "morns: upstream core/menu/sleep.lua not found on package.path")
local m = dofile(upstream)

m.key = function(n, z)
  if n == 2 and z == 1 then
    _menu.set_page("HOME")
  end
end

m.enc = function(_n, _delta) end

m.redraw = function()
  screen.clear()
  screen.level(15)
  screen.move(64, 32)
  screen.text_center("SLEEP")
  screen.level(4)
  screen.move(64, 44)
  screen.text_center("not on morns")
  screen.update()
end

m.init = function() end
m.deinit = function() end

return m
