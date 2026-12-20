-- compat_harness fixture: a Lua error in init().
function init()
  local missing = nil
  print(missing.fixture_boom)
end
