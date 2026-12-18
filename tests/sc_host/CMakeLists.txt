# Embedded scsynth harness (engine/sc_host/, ticket #69). Needs the
# `supercollider` and `base` dependency sets (engine/CMakeLists.txt skips
# morns_sc_host without them, and this test with it).
if(TARGET morns_sc_host)
  morns_catch2_test(sc_host sc_host_test.cpp)
  target_link_libraries(test_sc_host PRIVATE morns_sc_host morns::sndfile)
  target_compile_definitions(test_sc_host PRIVATE MORNS_SC_HOST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
else()
  morns_deps_skip(test_sc_host)
endif()
