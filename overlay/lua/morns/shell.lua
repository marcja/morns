-- morns: shell commands from Lua (ticket #116, ADR 0023). Child processes are
-- not interposed, so they see real paths: the command string is the only
-- place a virtual-home path can be translated. This wraps io.popen and
-- os.execute with the rewrite engine/platform/shell.c applies to
-- norns.system_cmd (its C side, _norns.system_cmd, calls shell.c, so it is
-- not wrapped here): each occurrence of the virtual home, and each "~/" at a
-- word start, becomes the real root. Nothing else changes. Every command is
-- logged as a compat "shell" record, as written. Installed by morns.lua.

local shell = {}

local home = _morns.norns_home
local root = _morns.real_root

-- Characters that can be part of a path (shell.c's path_char).
local function path_char(c)
  return c ~= "" and c:find("^[%w/%._%-~%+@%%]$") ~= nil
end

--- the command with its home paths rewritten (see shell.h).
function shell.rewrite(cmd)
  if root == nil then
    return cmd
  end
  local out, i, n = {}, 1, #cmd
  while i <= n do
    local start = i == 1 or not path_char(cmd:sub(i - 1, i - 1))
    local after = cmd:sub(i + #home, i + #home)
    if start and cmd:sub(i, i + #home - 1) == home and (after == "/" or not path_char(after)) then
      out[#out + 1] = root
      i = i + #home
    elseif start and cmd:sub(i, i + 1) == "~/" then
      out[#out + 1] = root
      i = i + 1 -- keep the "/"
    else
      out[#out + 1] = cmd:sub(i, i)
      i = i + 1
    end
  end
  return table.concat(out)
end

local function prepare(cmd)
  if type(cmd) ~= "string" then
    return cmd
  end
  _morns.compat_log("shell", cmd)
  return shell.rewrite(cmd)
end

local popen, execute = io.popen, os.execute

io.popen = function(cmd, ...)
  return popen(prepare(cmd), ...)
end

os.execute = function(cmd, ...)
  return execute(prepare(cmd), ...)
end

return shell
