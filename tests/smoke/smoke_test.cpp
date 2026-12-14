// Smoke test: proves the build, Catch2 and the CLAP include path are wired up.
#include <catch2/catch_test_macros.hpp>
#include <clap/clap.h>

TEST_CASE("CLAP headers are the pinned 1.2.x", "[smoke]") {
    REQUIRE(CLAP_VERSION_MAJOR == 2);
    REQUIRE(CLAP_VERSION_MINOR == 2);
    REQUIRE(clap_version_is_compatible(CLAP_VERSION));
}

TEST_CASE("arm64 build", "[smoke]") {
#if defined(__APPLE__)
    REQUIRE(sizeof(void*) == 8);
#if !defined(__aarch64__)
    FAIL("macOS builds are arm64 only (ADR 0015)");
#endif
#endif
}
