# Smoke test: the toolchain, Catch2 and the pinned CLAP headers work together.
morns_catch2_test(smoke smoke_test.cpp)
target_link_libraries(test_smoke PRIVATE morns_plugin)
