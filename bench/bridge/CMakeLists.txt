# `bridge` bench suite (tickets #71-#74): bridge-host spawns bridge-engine and measures the
# cross-process wake round trip. macOS 14.4+ only (os_sync_wait_on_address, ADR 0021).
if(APPLE)
  add_executable(bridge-engine bridge_engine.cpp)
  # AudioToolbox: AudioWorkIntervalCreate, the engine's own work interval (ticket #73).
  target_link_libraries(bridge-engine PRIVATE morns_bridge_wake "-framework AudioToolbox")
  add_executable(bridge-host bridge_host.cpp load.cpp)
  # load.cpp: the CPU-load generator for --load-host-block (ticket #74).
  target_link_libraries(bridge-host PRIVATE morns_bridge_wake)
  # bridge-host finds bridge-engine next to itself.
  add_dependencies(bridge-host bridge-engine)
endif()
