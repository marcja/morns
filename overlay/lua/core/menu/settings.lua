-- morns overlay for core/menu/settings (norns v2.9.4 lua/core/menu/settings.lua), ticket #116.
-- Runs the upstream page; SETTINGS > PASSWORD is inert. Upstream passes the
-- new password to sudo chpasswd and smbpasswd on a command line and writes it
-- to a hotspot file; on morns there is no system account to change, and the
-- password must not reach the compat log. A compat record notes the request
-- (without the password) and the page returns to SETTINGS.

local m = require("morns/upstream")("core/menu/settings")

m.passdone = function(_txt)
  print("morns: password change requested (not on morns)")
  _morns.compat_log("password-change-requested", "")
  _menu.set_page("SETTINGS")
end

return m
