# Bridge tests (ticket #71): the cross-process wake primitive (engine/bridge/wake.h),
# plus short runs of the bridge bench programs that check function, not timing.
# The bench runs use a 26.7 ms block (128 frames at --rate 4800) so a loaded CI
# runner does not make them late; lateness would only count xruns anyway.
if(APPLE)
  morns_catch2_test(bridge wake_test.cpp)
  target_link_libraries(test_bridge PRIVATE morns_bridge_wake)

  add_test(NAME bridge_bench_smoke COMMAND bridge-host --blocks 100 --warmup 10 --rate 4800)
  set_tests_properties(bridge_bench_smoke PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "\"correctness\": true"
    TIMEOUT 60)

  # A 100 ms engine stall (several periods at 48 kHz) must show up as xruns,
  # not as a correctness failure.
  add_test(NAME bridge_bench_stall
    COMMAND bridge-host --blocks 200 --warmup 10 --stall-at 50 --stall-ms 100)
  set_tests_properties(bridge_bench_stall PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "\"correctness\": true"
    FAIL_REGULAR_EXPRESSION "\"correctness\": false;xruns_per_10k\", \"value\": 0\\.000"
    TIMEOUT 60)

  # An engine that dies mid-run must end the run within seconds (not 1 s per
  # remaining block) with correctness false and the engine's exit status.
  add_test(NAME bridge_bench_crash COMMAND bridge-host --blocks 300 --warmup 10 --crash-at 50)
  set_tests_properties(bridge_bench_crash PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "\"correctness\": false.*engine crashed, exit 3"
    TIMEOUT 5)
endif()
