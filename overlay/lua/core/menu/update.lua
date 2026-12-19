-- morns overlay for core/menu/update (norns v2.9.4 lua/core/menu/update.lua), ticket #117.
-- Runs the upstream page, then makes it inert: system updates (curl, tar, update.sh) has no
-- meaning on morns. The page says "not on morns", K3 and the encoders do
-- nothing, and K2 still goes back to SYSTEM so the menu never gets stuck here.

local m = require("morns/upstream")("core/menu/update")

m.key = function(n, z)
  if n == 2 and z == 1 then
    _menu.set_page("SYSTEM")
  end
end

m.enc = function(_n, _delta) end

m.redraw = function()
  screen.clear()
  screen.level(15)
  screen.move(64, 32)
  screen.text_center("UPDATE")
  screen.level(4)
  screen.move(64, 44)
  screen.text_center("not on morns")
  screen.update()
end

m.init = function() end
m.deinit = function() end

return m
