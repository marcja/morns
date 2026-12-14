# A test that always fails, to check the quiet-output contract:
# `just test _failing_fixture` must fail in <= 10 lines including file:line.
morns_catch2_test(_failing_fixture failing_fixture.cpp)
