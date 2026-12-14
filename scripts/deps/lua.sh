#!/usr/bin/env bash
# Lua 5.3 (third_party/lua, the lua/lua git tree at v5.3.6) as a static
# liblua.a plus the `lua` interpreter. Sourced by deps.sh (see common.sh).
# The git tree has no release makefile, so compile directly with the flags of
# the 5.3 release `make macosx`: LUA_USE_MACOSX, LUA_COMPAT_5_2. Consumers must
# also define LUA_COMPAT_5_2 (cmake/deps.cmake does). ltests.c is left out.
# The interpreter links -lreadline, which is macOS libedit (a system library).
# shellcheck disable=SC2034
DEP_SOURCE=submodule:third_party/lua

dep_build() {
  local cflags o objs=""
  cflags="-arch $DEPS_ARCH -mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET -std=gnu99 $DEPS_LUA_CFLAGS $PREFIX_MAP -w -DLUA_COMPAT_5_2 -DLUA_USE_MACOSX"
  for c in "$SRC"/l*.c; do
    case ${c##*/} in lua.c|luac.c|ltests.c) continue ;; esac
    o="$BUILD/$(basename "$c" .c).o"
    # shellcheck disable=SC2086
    xcrun clang $cflags -c "$c" -o "$o" || return 1
    objs="$objs $o"
  done
  # shellcheck disable=SC2086
  xcrun libtool -static -o "$BUILD/liblua.a" $objs || return 1
  # shellcheck disable=SC2086
  xcrun clang $cflags "$SRC/lua.c" "$BUILD/liblua.a" -lreadline -o "$BUILD/lua" || return 1
  mkdir -p "$STAGE/include" "$STAGE/lib/pkgconfig" "$STAGE/bin"
  cp "$SRC/lua.h" "$SRC/luaconf.h" "$SRC/lualib.h" "$SRC/lauxlib.h" "$STAGE/include/"
  printf 'extern "C" {\n#include "lua.h"\n#include "lualib.h"\n#include "lauxlib.h"\n}\n' > "$STAGE/include/lua.hpp"
  cp "$BUILD/liblua.a" "$STAGE/lib/"
  cp "$BUILD/lua" "$STAGE/bin/"
  cat > "$STAGE/lib/pkgconfig/lua.pc" <<EOF
prefix=$PREFIX
Name: Lua
Description: Lua 5.3 (static, morns dependency cache)
Version: 5.3.6
Cflags: -I\${prefix}/include -DLUA_COMPAT_5_2
Libs: \${prefix}/lib/liblua.a
EOF
}
