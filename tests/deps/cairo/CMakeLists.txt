# Standalone project for tests/deps/run.sh: links a tiny program against the
# `cairo` dependency set through cmake/deps.cmake. Not part of the main build
# (tests/deps has no CMakeLists.txt).
cmake_minimum_required(VERSION 3.25)
set(CMAKE_OSX_ARCHITECTURES arm64 CACHE STRING "" FORCE)
project(morns_deps_cairo LANGUAGES C)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/deps.cmake)

morns_deps(cairo)
if(MORNS_DEPS_CAIRO_FOUND)
  add_executable(deps_cairo deps_cairo.c)
  target_link_libraries(deps_cairo PRIVATE morns::cairo)
else()
  morns_deps_skip(deps_cairo)
endif()
