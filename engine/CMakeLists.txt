# morns engine (DESIGN §6): platform, matron, crone, sc_host, bridge, devices.
# Empty for now: an interface target that later tickets fill with sources.
add_library(morns_engine INTERFACE)
target_include_directories(morns_engine INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

# Cross-process wake primitive (engine/bridge/wake.h, ticket #71). macOS 14.4+ only.
if(APPLE)
  add_library(morns_bridge_wake STATIC bridge/wake.cpp)
  target_include_directories(morns_bridge_wake PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
endif()
