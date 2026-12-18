# Standalone project for tests/deps/run.sh: links a small program against the
# `supercollider` set's libscsynth (built with SC_AUDIO_API_MORNS) through
# cmake/deps.cmake and drives a World one 64-frame block at a time with
# World_RunBlock. Not part of the main build (tests/deps has no CMakeLists.txt).
cmake_minimum_required(VERSION 3.25)
set(CMAKE_OSX_ARCHITECTURES arm64 CACHE STRING "" FORCE)
project(morns_deps_sc_driver LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/deps.cmake)

morns_deps(supercollider)
if(MORNS_DEPS_SUPERCOLLIDER_FOUND)
  add_executable(deps_sc_driver sc_driver.cpp)
  target_link_libraries(deps_sc_driver PRIVATE morns::scsynth)
  set_target_properties(deps_sc_driver PROPERTIES BUILD_RPATH "${MORNS_DEPS_SUPERCOLLIDER_DIR}/lib")
else()
  morns_deps_skip(deps_sc_driver)
endif()
