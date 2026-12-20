-- compat_harness fixture: a runtime Tier 3 installer. Like scinstaller-based
-- scripts, it downloads a Linux UGen bundle before it would set engine.name,
-- and shows an install screen meanwhile. The harness marks it N/A
-- tier3-installer from the download command, not from wget being missing.
function init()
  os.execute(
    "wget -q -O /tmp/morns-compat-installer.zip "
      .. "https://example.invalid/releases/download/v1/PortedPlugins-RaspberryPi.zip"
  )
  redraw()
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(10, 30)
  screen.text("installing ugens...")
  screen.update()
end
