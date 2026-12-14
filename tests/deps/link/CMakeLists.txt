# Standalone project for tests/deps/run.sh: links a tiny program against the
# `base` dependency set through cmake/deps.cmake. Not part of the main build
# (tests/deps has no CMakeLists.txt).
cmake_minimum_required(VERSION 3.25)
set(CMAKE_OSX_ARCHITECTURES arm64 CACHE STRING "" FORCE)
project(morns_deps_link LANGUAGES C)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/deps.cmake)

morns_deps(base)
if(MORNS_DEPS_BASE_FOUND)
  add_executable(deps_link deps_link.c)
  target_link_libraries(deps_link PRIVATE morns::lua morns::lo morns::sndfile)
else()
  morns_deps_skip(deps_link)
endif()
