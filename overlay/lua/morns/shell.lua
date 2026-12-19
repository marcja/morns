-- morns: shell commands from Lua (ticket #116, ADR 0023). Child processes are
-- not interposed, so they see real paths: the command string is the only
-- place a virtual-home path can be translated. This wraps io.popen and
-- os.execute with _morns.shell_prepare, the rewrite engine/platform/shell.c
-- also applies to norns.system_cmd (see shell.h): the virtual home, and "~/"
-- at a word start, become the real root; each command is a compat "shell"
-- record (redacted if it may hold a password); a command whose home path
-- leaves the home through ".." is refused and does not run. Installed by
-- morns.lua.

local popen, execute = io.popen, os.execute

io.popen = function(cmd, ...)
  if type(cmd) ~= "string" then
    return popen(cmd, ...)
  end
  local run, err = _morns.shell_prepare(cmd)
  if run == nil then
    return nil, cmd .. ": " .. err
  end
  return popen(run, ...)
end

os.execute = function(cmd, ...)
  if type(cmd) ~= "string" then
    return execute(cmd, ...)
  end
  local run = _morns.shell_prepare(cmd)
  if run == nil then
    -- as a shell reports a command it could not run
    return nil, "exit", 126
  end
  return execute(run, ...)
end

return {}
