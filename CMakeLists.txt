# morns: top-level build. Configured by `just build` into build/ (Ninja, Debug).
# Bundle assembly (morns.clap) is not part of this build.
cmake_minimum_required(VERSION 3.25)

# arm64 only in v1 (ADR 0015). Must be set before project().
if(APPLE)
  set(CMAKE_OSX_ARCHITECTURES arm64 CACHE STRING "" FORCE)
endif()

project(morns LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ccache shared by all worktrees: same cache dir, paths hashed relative to the
# worktree root, no build-dir hashing, and debug info with relative paths.
find_program(CCACHE ccache)
if(CCACHE)
  if(DEFINED ENV{XDG_CACHE_HOME})
    set(MORNS_CCACHE_DIR "$ENV{XDG_CACHE_HOME}/morns/ccache")
  else()
    set(MORNS_CCACHE_DIR "$ENV{HOME}/.cache/morns/ccache")
  endif()
  set(launcher ${CMAKE_COMMAND} -E env
      CCACHE_DIR=${MORNS_CCACHE_DIR}
      CCACHE_BASEDIR=${PROJECT_SOURCE_DIR}
      CCACHE_NOHASHDIR=1
      ${CCACHE})
  set(CMAKE_C_COMPILER_LAUNCHER ${launcher})
  set(CMAKE_CXX_COMPILER_LAUNCHER ${launcher})
endif()
add_compile_options("-fdebug-prefix-map=${PROJECT_SOURCE_DIR}=.")

include(cmake/sources.cmake)
include(cmake/deps.cmake)

enable_testing()
add_subdirectory(engine)
add_subdirectory(plugin)
add_subdirectory(bench)
add_subdirectory(tests)
