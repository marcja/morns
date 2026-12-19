-- engine_boot fixture (e): writes one compat-log line.
function init()
  _morns.compat_log("x", "y")
end
