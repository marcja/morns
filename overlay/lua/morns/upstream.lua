-- morns: load the vendored norns module an overlay module replaces (ticket #117).
-- `require("morns/upstream")("core/state")` runs the first core/state.lua on
-- package.path that is not under overlay/lua/ and returns what it returns.
-- Used by the overlay wrappers in core/, so each can run the upstream file
-- and then change a few functions.

local this = debug.getinfo(1, "S").source:gsub("^@", "")
local overlay = this:gsub("morns/upstream%.lua$", "")

return function(name)
  for template in package.path:gmatch("[^;]+") do
    local f = template:gsub("%?", name)
    if f:sub(1, #overlay) ~= overlay then
      local h = io.open(f, "r")
      if h then
        h:close()
        return dofile(f)
      end
    end
  end
  error("morns: upstream " .. name .. ".lua not found on package.path", 2)
end
