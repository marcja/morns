# Path translator, libc interposer and virtual home (ticket #115, ADR 0023).
# The interposer is a Mach-O dylib, so the test exists only on macOS. The
# root is write-once, so each Catch2 tag runs in its own process; all of them
# carry the ctest label path_translate.
if(TARGET morns_interpose)
  # A second image: its libc calls are not from the main executable.
  add_library(path_translate_other SHARED other_image.c)
  add_executable(test_path_translate path_translate_test.cpp)
  target_link_libraries(test_path_translate PRIVATE
    Catch2::Catch2WithMain morns_home path_translate_other)
  foreach(tag noroot once root home)
    add_test(NAME path_translate_${tag} COMMAND test_path_translate "[${tag}]")
    set_tests_properties(path_translate_${tag} PROPERTIES LABELS path_translate TIMEOUT 60)
  endforeach()
endif()
