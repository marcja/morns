-- overlay fixture (ticket #117): a script gated on the norns version, as mlre
-- does, plus the platform values the overlay sets.
if norns.version.update < "250926" then
  error("norns version " .. norns.version.update .. " is too old for this script")
end

function init()
  print("GATED init ran")
  print(
    string.format(
      "PLATFORM %s is_morns=%s is_norns=%s is_shield=%s",
      tostring(norns.platform),
      tostring(norns.is_morns),
      tostring(norns.is_norns),
      tostring(norns.is_shield)
    )
  )
  print("BATTERY " .. tostring(norns.battery_percent))
  print("MIX_OUTPUT " .. tostring(norns.state.mix.output))
  print("TEMPO " .. tostring(norns.state.clock.tempo))
  for i = 1, 2 do
    local v = grid.vports[i]
    print(string.format("GRID_VPORT %d %s %s", i, v.name, v.device and "connected" or "none"))
  end
end
