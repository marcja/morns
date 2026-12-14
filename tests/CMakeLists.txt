# C++ tests. Each tests/<name>/CMakeLists.txt calls morns_catch2_test(<name> ...),
# which registers one ctest test labelled <name>, so `just test <name>` runs it.
# Labels starting with "_" (fixtures) are excluded from `just test` and `just check`.
morns_source(catch2 CATCH2_SOURCE_DIR)
set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(CATCH_INSTALL_EXTRAS OFF CACHE BOOL "" FORCE)
add_subdirectory(${CATCH2_SOURCE_DIR} ${CMAKE_BINARY_DIR}/_deps/catch2 EXCLUDE_FROM_ALL SYSTEM)

function(morns_catch2_test name)
  add_executable(test_${name} ${ARGN})
  target_link_libraries(test_${name} PRIVATE Catch2::Catch2WithMain)
  add_test(NAME ${name} COMMAND test_${name})
  set_tests_properties(${name} PROPERTIES LABELS ${name})
endfunction()

file(GLOB children LIST_DIRECTORIES true RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/*)
list(SORT children)
foreach(child IN LISTS children)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${child}/CMakeLists.txt)
    add_subdirectory(${child})
  endif()
endforeach()
