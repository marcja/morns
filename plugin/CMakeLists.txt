# morns CLAP plugin shell (ADR 0003): clap + clap-helpers, AppKit GUI.
# Empty for now: an interface target carrying the pinned CLAP headers.
# The plugin module and bundle assembly come with later tickets.
add_library(morns_plugin INTERFACE)
target_include_directories(morns_plugin INTERFACE
  ${PROJECT_SOURCE_DIR}/third_party/clap/include
  ${PROJECT_SOURCE_DIR}/third_party/clap-helpers/include)
target_link_libraries(morns_plugin INTERFACE morns_engine)
