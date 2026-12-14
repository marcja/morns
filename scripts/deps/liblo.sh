#!/usr/bin/env bash
# liblo (third_party/liblo) as a static liblo.a. Sourced by deps.sh (see
# common.sh). liblo's CMake always builds the shared library too; it is
# deleted after install, with the CMake export that names it, so nothing can
# link the dylib. Consumers use cmake/deps.cmake (morns::lo) or liblo.pc.
# shellcheck disable=SC2034
DEP_SOURCE=submodule:third_party/liblo

dep_build() {
  deps_cmake "$SRC/cmake" \
    -DWITH_STATIC=ON -DWITH_TOOLS=OFF -DWITH_TESTS=OFF -DWITH_EXAMPLES=OFF \
    -DWITH_CPP_TESTS=OFF -DTHREADING=ON || return 1
  rm -f "$STAGE"/lib/liblo*.dylib
  rm -rf "$STAGE/lib/cmake/liblo"
  [ -f "$STAGE/lib/liblo.a" ] || { echo "liblo.sh:1: error: liblo.a was not installed"; return 1; }
}
