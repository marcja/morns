-- shims fixture (ticket #116): the script PATH (GNU tools first), the child
-- HOME, and the home-path rewrite of shell command strings, through
-- io.popen/os.execute (util.*) and norns.system_cmd (SELECT, a capture).
-- Paths are built from _morns.norns_home, never written literally.
local select_menu = require("core/menu/select")

local function line(s)
  return (s:gsub("%s+$", ""))
end

function init()
  local home = _morns.norns_home
  print("VIRTUAL_HOME " .. home)
  print("SCANDIR " .. table.concat(util.scandir(home .. "/dust/audio/"), "|"))
  util.make_dir(home .. "/dust/data/x/y")
  print("OS_CAPTURE " .. util.os_capture("ls " .. home .. "/dust"))
  print("SED " .. line(util.os_capture("sed --version | head -n 1", true)))
  print("FIND " .. line(util.os_capture("find --version | head -n 1", true)))
  print("LS " .. line(util.os_capture("ls --version | head -n 1", true)))
  local ok, how, code = os.execute("sed --version | grep -q 'GNU sed'")
  print("SED_EXECUTE " .. tostring(ok) .. " " .. tostring(how) .. " " .. tostring(code))
  print("CHILD_HOME " .. util.os_capture("printf '%s' \"$HOME\""))
  print("CHILD_GNU " .. util.os_capture("printf '%s' \"$MORNS_GNUTOOLS_BIN\""))
  -- The rewrite: the virtual home and ~/ at a word start; nothing else.
  local probe = "echo ~/a x~/b "
    .. home
    .. "/c '"
    .. home
    .. "/d' "
    .. home
    .. "x /z"
    .. home
    .. "/e"
  print("POPEN_REWRITE " .. util.os_capture(probe))
  norns.system_cmd(probe, function(cap)
    print("SYSTEM_CMD_REWRITE " .. line(cap))
  end)
  -- sudo is a logging no-op (norns.shutdown runs "sudo shutdown now").
  print("SUDO " .. util.os_capture("command -v sudo; sudo echo ran 2>/dev/null"))

  -- SELECT lists dust/code through norns.system_cmd('find ~/dust/code/ ... -printf').
  select_menu.init()
  clock.run(function()
    for _ = 1, 20 do
      if type(select_menu.len) == "number" then
        break
      end
      clock.sleep(0.1)
    end
    local names = {}
    for _, e in ipairs(select_menu.list or {}) do
      table.insert(names, tostring(e.name))
    end
    print("SELECT " .. tostring(select_menu.len) .. " " .. table.concat(names, "|"))

    -- SETTINGS > RESET removes the instance's system.state (<root>/system.state).
    local state = require("core/state")
    norns.state.save()
    local before = util.file_exists(state.file)
    _menu.set_page("RESET")
    _menu.key(3, 1)
    print(
      "RESET state_before="
        .. tostring(before)
        .. " state_after="
        .. tostring(util.file_exists(state.file))
    )
  end)
  print("SHIMS init ran")
end
