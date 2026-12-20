-- compat_harness fixture: a mod with no selectable script (mod-only, N/A).
local mod = require("core/mods")
mod.hook.register("system_post_startup", "compat fixture", function() end)
