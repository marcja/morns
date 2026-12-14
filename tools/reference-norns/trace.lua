-- Reference-norns event trace (ticket #27), loaded into matron by drive.py after
-- the script's init. Wraps the input handlers and appends one JSON line per event
-- seen to /tmp/out/trace.jsonl, with `frame` from /proc/uptime relative to the
-- t0 drive.py wrote. Adds virtual midi and grid devices (vport 1) so scripts
-- without hardware receive those events. Lives here, never in third_party/.
local RATE = 48000
local function uptime()
  local f = io.open("/proc/uptime")
  local s = f:read("*n")
  f:close()
  return s
end
local t0 = (function()
  local f = io.open("/tmp/trace.t0")
  local s = f:read("*n")
  f:close()
  return s
end)()
local out = io.open("/tmp/out/trace.jsonl", "a")
local function emit(kind, fields)
  out:write(
    string.format(
      '{"frame":%d,"src":"lua","type":"%s"%s}\n',
      math.floor((uptime() - t0) * RATE),
      kind,
      fields
    )
  )
  out:flush()
end

local enc, key = _norns.enc, _norns.key
_norns.enc = function(n, d)
  emit("enc", string.format(',"n":%d,"d":%d', n, d))
  return enc(n, d)
end
_norns.key = function(n, z)
  emit("key", string.format(',"n":%d,"z":%d', n, z))
  return key(n, z)
end

local mev, gkey = _norns.midi.event, _norns.grid.key
_norns.midi.event = function(id, data)
  emit("midi", ',"data":[' .. table.concat(data, ",") .. "]")
  return mev(id, data)
end
_norns.grid.key = function(id, x, y, z)
  emit("grid", string.format(',"x":%d,"y":%d,"z":%d', x, y, z))
  return gkey(id, x, y, z)
end

_norns.midi.add(1, "morns-virtual", "virtual")
-- The C device calls want a device userdata; the virtual devices have a string,
-- so those calls become no-ops (grid size 8x16 for rows/cols).
for _, name in ipairs({
  "grid_set_led",
  "grid_all_led",
  "grid_tilt_enable",
  "grid_tilt_disable",
  "grid_set_rotation",
  "grid_rows",
  "grid_cols",
  "monome_intensity",
  "monome_refresh",
  "midi_clock_receive",
  "midi_send",
}) do
  local c = _norns[name]
  if c then
    _norns[name] = function(dev, ...)
      if type(dev) == "string" then
        if name == "grid_rows" then
          return 8
        elseif name == "grid_cols" then
          return 16
        end
        return
      end
      return c(dev, ...)
    end
  end
end
_norns.grid.add(1, "morns-0", "virtual grid", "virtual")

function _trace_midi(data)
  _norns.midi.event(1, data)
end
function _trace_grid(x, y, z)
  _norns.grid.key(1, x, y, z)
end
