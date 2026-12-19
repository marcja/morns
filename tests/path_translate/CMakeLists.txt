# Path translator, libc interposer and virtual home (ticket #115, ADR 0023).
# The interposer is a Mach-O dylib, so the test exists only on macOS.
if(TARGET morns_interpose)
  morns_catch2_test(path_translate path_translate_test.cpp)
  target_link_libraries(test_path_translate PRIVATE morns_home)
endif()
