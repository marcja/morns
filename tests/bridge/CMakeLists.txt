# Bridge tests (ticket #71): the cross-process wake primitive (engine/bridge/wake.h),
# plus a short run of the bridge bench programs that checks function, not timing.
if(APPLE)
  morns_catch2_test(bridge wake_test.cpp)
  target_link_libraries(test_bridge PRIVATE morns_bridge_wake)

  add_test(NAME bridge_bench_smoke COMMAND bridge-host --blocks 200)
  set_tests_properties(bridge_bench_smoke PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "\"correctness\": true"
    TIMEOUT 60)
endif()
