-- morns overlay for core/startup (norns v2.9.4 lua/core/startup.lua), ticket #113.
-- Runs the upstream file unchanged, then replaces the two startup_status
-- handlers. On norns, startup_status.ok resumes the last script
-- (norns.state.resume) and timeout clears it; morns-engine loads --script
-- itself once startup is ready (engine/matron/main.c), so neither may load or
-- clear a script. wifi.init (nmcli) is left out: there is no network manager.

-- The upstream file: the first core/startup on package.path that is not this one.
local self = debug.getinfo(1, "S").source:gsub("^@", "")
local upstream
for template in package.path:gmatch("[^;]+") do
  local f = template:gsub("%?", "core/startup")
  if f ~= self then
    local h = io.open(f, "r")
    if h then
      h:close()
      upstream = f
      break
    end
  end
end
assert(upstream, "morns: upstream core/startup.lua not found on package.path")
dofile(upstream)

_norns.startup_status.ok = function()
  print("norns.startup_status.ok")
  -- turn on VU
  _norns.poll_start_vu()
  -- start tape state polling
  _norns.poll_start_tape()
  -- report engines
  _norns.report_engines()
end

_norns.startup_status.timeout = function()
  print("norns.startup_status.timeout")
end
