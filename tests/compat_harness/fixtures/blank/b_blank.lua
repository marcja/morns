-- compat_harness fixture: runs cleanly but never lights a pixel. There is no
-- blank/blank.lua, so the SELECT rule picks this file (the first that defines
-- init) over a_helper.lua.
function init()
  screen.clear()
  screen.update()
end

function redraw()
  screen.clear()
  screen.update()
end
