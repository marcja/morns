# Bridge tests (tickets #71, #72): the cross-process wake primitive (engine/bridge/wake.h),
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
    FAIL_REGULAR_EXPRESSION "\"correctness\": false;xruns_per_10k[^\"]*\", \"value\": 0\\.000"
    TIMEOUT 60)

  # An engine that dies mid-run must end the run within seconds (not 1 s per
  # remaining block) with correctness false and the engine's exit status.
  add_test(NAME bridge_bench_crash COMMAND bridge-host --blocks 300 --warmup 10 --crash-at 50)
  set_tests_properties(bridge_bench_crash PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "\"correctness\": false.*engine crashed, exit 3"
    TIMEOUT 5)

  # Ticket #72: the same smoke, stall and crash checks for the Mach semaphore
  # (ports handed to the engine at spawn) and the bounded spin; ticket #130: and
  # the predictive pre-wake spin (option E).
  foreach(mech mach_sem spin prewake)
    add_test(NAME bridge_bench_smoke_${mech}
      COMMAND bridge-host --mechanism ${mech} --blocks 100 --warmup 10 --rate 4800)
    set_tests_properties(bridge_bench_smoke_${mech} PROPERTIES
      LABELS bridge
      PASS_REGULAR_EXPRESSION "\"correctness\": true"
      TIMEOUT 60)
    add_test(NAME bridge_bench_stall_${mech}
      COMMAND bridge-host --mechanism ${mech} --blocks 200 --warmup 10 --stall-at 50 --stall-ms 100)
    set_tests_properties(bridge_bench_stall_${mech} PROPERTIES
      LABELS bridge
      PASS_REGULAR_EXPRESSION "\"correctness\": true"
      FAIL_REGULAR_EXPRESSION "\"correctness\": false;xruns_per_10k[^\"]*\", \"value\": 0\\.000"
      TIMEOUT 60)
    add_test(NAME bridge_bench_crash_${mech}
      COMMAND bridge-host --mechanism ${mech} --blocks 300 --warmup 10 --crash-at 50)
    set_tests_properties(bridge_bench_crash_${mech} PROPERTIES
      LABELS bridge
      PASS_REGULAR_EXPRESSION "\"correctness\": false.*engine crashed, exit 3"
      TIMEOUT 5)
  endforeach()

  # One run over all three mechanisms: metrics for each, the spin fallback rate,
  # and a single correctness line that ANDs them.
  add_test(NAME bridge_bench_all
    COMMAND bridge-host --mechanism os_sync,mach_sem,spin --blocks 100 --warmup 10 --rate 4800)
  set_tests_properties(bridge_bench_all PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "wake\\.os_sync\\.h128\\.wi\\.p99_us.*wake\\.mach_sem\\.h128\\.wi\\.p99_us.*wake\\.spin\\.h128\\.wi\\.fallback_pct.*\"correctness\": true"
    FAIL_REGULAR_EXPRESSION "\"correctness\": false"
    TIMEOUT 60)

  # A spin bound over a quarter of the block period is rejected (128 frames at
  # 48 kHz is 2666 us; the limit is 666 us).
  add_test(NAME bridge_bench_spin_too_long
    COMMAND bridge-host --mechanism spin --spin-us 700 --blocks 10)
  set_tests_properties(bridge_bench_spin_too_long PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "more than a quarter"
    TIMEOUT 10)

  # Ticket #130 (option E): one prewake scenario per L, each with its phase
  # counts, spin time, host reply fallbacks and cause metrics, then the best-of-L p99 and worst-of-L xruns lines
  # that bench/targets/bridge-m1.json gates on. Function only: lateness is
  # not checked (a loaded runner may be late), correctness is.
  add_test(NAME bridge_bench_prewake
    COMMAND bridge-host --mechanism prewake --prewake-us 25,100 --prewake-spin-us 200
            --host-block 128 --work-interval join --load-host-block 128 --blocks 60 --warmup 4)
  set_tests_properties(bridge_bench_prewake PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "wake\\.prewake\\.h128\\.join\\.l25\\.p99_us.*wake\\.prewake\\.h128\\.join\\.l25\\.hit_pct.*wake\\.prewake\\.h128\\.join\\.l25\\.spin_pct.*wake\\.prewake\\.h128\\.join\\.l25\\.fallback_pct.*wake\\.prewake\\.h128\\.join\\.l25\\.overslept_pct.*wake\\.prewake\\.h128\\.join\\.l25\\.pred_err_p99_us.*wake\\.prewake\\.h128\\.join\\.l100\\.load\\.p99_us.*\"wake\\.prewake\\.h128\\.join\\.p99_us.*\"xruns_per_10k\\.prewake\\.h128\\.join\\.load\".*\"correctness\": true, \"detail\": \"4 of 4 scenarios correct"
    FAIL_REGULAR_EXPRESSION "\"correctness\": false"
    TIMEOUT 60)

  # L or S over a quarter of the engine's wake period is rejected (128 frames at
  # 48 kHz is 2666 us; the limit is 666 us).
  add_test(NAME bridge_bench_prewake_too_long
    COMMAND bridge-host --mechanism prewake --prewake-us 700 --blocks 10)
  set_tests_properties(bridge_bench_prewake_too_long PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "more than a quarter of the 2666 us engine wake period"
    TIMEOUT 10)

  # Unknown mechanisms (e.g. POSIX named semaphores, ruled out in DESIGN 5.2) are rejected.
  add_test(NAME bridge_bench_bad_mechanism COMMAND bridge-host --mechanism posix_sem)
  set_tests_properties(bridge_bench_bad_mechanism PROPERTIES
    LABELS bridge
    WILL_FAIL TRUE
    TIMEOUT 10)

  # Ticket #73: host blocks and the engine's own work interval.
  # The full matrix in one run: a metric set per (block, work interval,
  # mechanism) scenario and one correctness line for all of them.
  add_test(NAME bridge_bench_matrix
    COMMAND bridge-host --mechanism os_sync,mach_sem,spin --host-block 32,512
            --work-interval on,off --blocks 40 --warmup 4)
  set_tests_properties(bridge_bench_matrix PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "wake\\.spin\\.h32\\.wi\\.p99_us.*wake\\.spin\\.h32\\.nowi\\.p99_us.*wake\\.os_sync\\.h512\\.wi\\.p99_us.*wake\\.mach_sem\\.h512\\.nowi\\.p99_us.*\"correctness\": true"
    FAIL_REGULAR_EXPRESSION "\"correctness\": false"
    TIMEOUT 60)

  # At 32 frames the engine still works in 64-frame blocks (ADR 0005), so the
  # host wakes it on every other call; every wake runs inside a work interval.
  add_test(NAME bridge_bench_h32_wakes_every_other
    COMMAND bridge-host --host-block 32 --blocks 40 --warmup 4)
  set_tests_properties(bridge_bench_h32_wakes_every_other PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "\"correctness\": true.*wake\\.os_sync\\.h32\\.wi: 40 host calls, 20 wakes, .*work interval 20/20"
    TIMEOUT 60)

  # Without the work interval the engine never starts one.
  add_test(NAME bridge_bench_no_work_interval
    COMMAND bridge-host --host-block 64 --work-interval off --blocks 40 --warmup 4)
  set_tests_properties(bridge_bench_no_work_interval PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "\"correctness\": true.*wake\\.os_sync\\.h64\\.nowi: 40 host calls, 40 wakes, .*work interval off"
    TIMEOUT 60)

  # Join mode (ADR 0028, #90 option B): the engine joins its work interval but
  # never starts or finishes it, so the run reports the interval joined and 0
  # intervals started. Metrics carry the label "join".
  add_test(NAME bridge_bench_join
    COMMAND bridge-host --host-block 64 --work-interval join --blocks 40 --warmup 4)
  set_tests_properties(bridge_bench_join PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "wake\\.os_sync\\.h64\\.join\\.p99_us.*xruns_per_10k\\.os_sync\\.h64\\.join\\.idle.*\"correctness\": true.*wake\\.os_sync\\.h64\\.join: 40 host calls, 40 wakes, .*work interval joined, 0 started"
    TIMEOUT 60)

  # All three settings in one list: one scenario each.
  add_test(NAME bridge_bench_wi_join_nowi
    COMMAND bridge-host --host-block 64 --work-interval on,join,off --blocks 40 --warmup 4)
  set_tests_properties(bridge_bench_wi_join_nowi PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "wake\\.os_sync\\.h64\\.wi\\.p99_us.*wake\\.os_sync\\.h64\\.join\\.p99_us.*wake\\.os_sync\\.h64\\.nowi\\.p99_us.*\"correctness\": true, \"detail\": \"3 of 3 scenarios correct"
    TIMEOUT 60)

  # --seconds sizes each scenario by time: 0.2 s of 64-frame blocks is 150 calls.
  add_test(NAME bridge_bench_seconds
    COMMAND bridge-host --host-block 64 --seconds 0.2 --warmup 4)
  set_tests_properties(bridge_bench_seconds PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "\"correctness\": true.*wake\\.os_sync\\.h64\\.wi: 150 host calls, 150 wakes"
    TIMEOUT 60)

  # --min-timed lengthens a short scenario to warmup + T wakes: 0.01 s of
  # 512-frame blocks is 0 calls, raised to 4 + 20.
  add_test(NAME bridge_bench_min_timed
    COMMAND bridge-host --host-block 512 --seconds 0.01 --warmup 4 --min-timed 20)
  set_tests_properties(bridge_bench_min_timed PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "\"correctness\": true.*wake\\.os_sync\\.h512\\.wi: 24 host calls, 24 wakes"
    TIMEOUT 60)

  # Ticket #74: --load-host-block reruns each (mechanism, work interval) at
  # those host blocks under CPU load (one busy thread per performance core plus
  # a memory-bandwidth thread). Idle and load scenarios each report xruns as
  # xruns_per_10k.<mechanism>.h<F>.<wi|nowi>.<idle|load>; load latency goes to
  # wake.<...>.load.*. Correctness needs every load thread to have run.
  add_test(NAME bridge_bench_load
    COMMAND bridge-host --host-block 128 --load-host-block 128 --blocks 40 --warmup 4 --rate 4800)
  set_tests_properties(bridge_bench_load PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "xruns_per_10k\\.os_sync\\.h128\\.wi\\.idle\".*wake\\.os_sync\\.h128\\.wi\\.load\\.p99_us.*xruns_per_10k\\.os_sync\\.h128\\.wi\\.load\".*\"correctness\": true, \"detail\": \"2 of 2 scenarios correct.*; load: [0-9]+ busy threads \\+ 1 memory thread"
    FAIL_REGULAR_EXPRESSION "\"correctness\": false;xruns_per_10k[^\"]*\", \"value\": [1-9]"
    TIMEOUT 60)

  # A load host block that is not in --host-block is rejected.
  add_test(NAME bridge_bench_bad_load_host_block
    COMMAND bridge-host --host-block 128 --load-host-block 64)
  set_tests_properties(bridge_bench_bad_load_host_block PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "--load-host-block 64 is not one of the --host-block sizes"
    TIMEOUT 10)

  # --min-timed is capped (warmup + min-timed must not overflow; PR #89 review).
  add_test(NAME bridge_bench_min_timed_too_big
    COMMAND bridge-host --min-timed 9223372036854775807)
  set_tests_properties(bridge_bench_min_timed_too_big PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "--blocks, --min-timed or --budget-pct out of range"
    TIMEOUT 10)

  # Host blocks the 64-frame engine block cannot tile, and unknown work
  # interval settings, are rejected.
  add_test(NAME bridge_bench_bad_host_block COMMAND bridge-host --host-block 96)
  add_test(NAME bridge_bench_bad_work_interval COMMAND bridge-host --work-interval maybe)
  set_tests_properties(bridge_bench_bad_host_block bridge_bench_bad_work_interval PROPERTIES
    LABELS bridge
    WILL_FAIL TRUE
    TIMEOUT 10)
endif()

# Ticket #130: the E-vs-B verdict (bench/suites/bridge/verdict.py) on fixture
# results files: E wins on p99, gain and spin; B stays when E's spin costs over
# 5% of the block or its p99 is less than 20% lower.
foreach(case "e-wins;BRIDGE E-vs-B: E \\(h128 join load: E best L=50 vs B best spin: p99 15.0 vs 25.2 us, 40% lower"
              "b-spin-cost;BRIDGE E-vs-B: B \\(.*spin 7.50% of the block, over 5%\\)"
              "b-not-faster;BRIDGE E-vs-B: B \\(.*p99 24.0 vs 25.2 us, 5% lower, needs >= 20% lower\\)")
  list(GET case 0 name)
  list(GET case 1 expect)
  add_test(NAME bridge_verdict_${name}
    COMMAND python3 -B ${CMAKE_SOURCE_DIR}/bench/suites/bridge/verdict.py
            ${CMAKE_CURRENT_SOURCE_DIR}/verdict/${name}.json)
  set_tests_properties(bridge_verdict_${name} PROPERTIES
    LABELS bridge
    PASS_REGULAR_EXPRESSION "${expect}"
    TIMEOUT 10)
endforeach()
