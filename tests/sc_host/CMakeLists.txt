# Embedded scsynth harness (engine/sc_host/, tickets #69 and #70). Needs the
# `supercollider` and `base` dependency sets (engine/CMakeLists.txt skips
# morns_sc_host without them, and this test with it).
if(TARGET morns_sc_host)
  morns_catch2_test(sc_host sc_host_test.cpp)
  target_link_libraries(test_sc_host PRIVATE morns_sc_host morns::sndfile)
  target_compile_definitions(test_sc_host PRIVATE
    MORNS_SC_HOST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    MORNS_SC_HOST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  # [polyperc] needs its own process (one World with a UDP port per process)
  # and is hidden from the plain run above; it starts an sclang child and
  # renders in real time, so it gets a timeout above the harness's own 60 s (and
  # 3 attempts, below).
  # run_retry.cmake gives it 3 attempts: a starved machine can stall sclang or
  # the World for a second, which no onset tolerance can absorb (#142).
  add_test(NAME sc_host_polyperc
    COMMAND ${CMAKE_COMMAND} -DATTEMPTS=3 "-DCMD=$<TARGET_FILE:test_sc_host>;[polyperc]"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/run_retry.cmake)
  set_tests_properties(sc_host_polyperc PROPERTIES LABELS sc_host TIMEOUT 300)
else()
  morns_deps_skip(test_sc_host)
endif()
