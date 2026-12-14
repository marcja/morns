// Always fails, on purpose: exercises `just test` failure output (see CMakeLists.txt).
#include <catch2/catch_test_macros.hpp>

TEST_CASE("fixture fails on purpose", "[fixture]") {
    const int answer = 41;
    REQUIRE(answer == 42);
}
