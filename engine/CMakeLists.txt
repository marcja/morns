# morns engine (DESIGN §6): platform, matron, crone, sc_host, bridge, devices.
# morns_engine: an interface target carrying the engine include root.
add_library(morns_engine INTERFACE)
target_include_directories(morns_engine INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

# Embedded scsynth (ADR 0002): rt/sc_block (the per-block call) and sc_host/
# (World lifecycle, UDP port, the morns-sc-spike harness, ticket #69; the
# sclang child, ticket #70). Needs
# the `supercollider` set (libscsynth with the morns driver) and `base`
# (liblo, libsndfile); without them the targets are skipped.
morns_deps(supercollider)
morns_deps(base)
if(MORNS_DEPS_SUPERCOLLIDER_FOUND AND MORNS_DEPS_BASE_FOUND)
  add_library(morns_sc_host STATIC
    rt/sc_block.cpp
    sc_host/scsynth_world.cpp
    sc_host/sc_spike.cpp
    sc_host/sclang_child.cpp)
  target_link_libraries(morns_sc_host PUBLIC morns_engine morns::scsynth PRIVATE morns::lo morns::sndfile)
  target_compile_definitions(morns_sc_host PRIVATE
    MORNS_SC_PLUGIN_DIR="${MORNS_DEPS_SUPERCOLLIDER_DIR}/share/SuperCollider/Resources/plugins"
    MORNS_SC_SCLANG="${MORNS_DEPS_SUPERCOLLIDER_DIR}/bin/sclang"
    MORNS_SC_CLASS_LIBRARY="${MORNS_DEPS_SUPERCOLLIDER_DIR}/share/SuperCollider/Resources/SCClassLibrary")
  # Executables linking morns_sc_host find libscsynth in the dependency cache.
  target_link_options(morns_sc_host INTERFACE "LINKER:-rpath,${MORNS_DEPS_SUPERCOLLIDER_DIR}/lib")

  add_executable(morns-sc-spike sc_host/morns_sc_spike.cpp)
  target_link_libraries(morns-sc-spike PRIVATE morns_sc_host)
else()
  morns_deps_skip(morns-sc-spike)
endif()

# Cross-process wake primitive (engine/bridge/wake.h, ticket #71). macOS 14.4+ only.
if(APPLE)
  add_library(morns_bridge_wake STATIC bridge/wake.cpp)
  target_include_directories(morns_bridge_wake PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# Virtual norns home (ticket #115, ADR 0023): libmorns_interpose.dylib holds the
# path translator and the libc interposers (a __DATA,__interpose section, which
# dyld applies only from a loaded dylib, so morns-engine links it at build
# time). morns_home (home_init) fills the instance root and turns it on, and
# sets the script PATH: shims/bin, then the `gnutools` set's bin/ (GNU
# coreutils, findutils, sed; ADR 0023 X, ticket #116).
morns_deps(gnutools)
if(APPLE)
  add_library(morns_interpose SHARED interpose/interpose.c platform/path_translate.c)
  target_include_directories(morns_interpose PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  add_library(morns_home STATIC platform/home.c)
  target_link_libraries(morns_home PUBLIC morns_interpose)
  target_compile_definitions(morns_home PUBLIC MORNS_REPO_DIR="${PROJECT_SOURCE_DIR}"
    MORNS_GNUTOOLS_BIN="${MORNS_DEPS_GNUTOOLS_DIR}/bin")
endif()

# morns-engine (ticket #110): headless matron (copied from norns v2.9.4
# matron/src, ADR 0006) with stubs for every backend it does not have yet.
# Sources are listed explicitly; tickets that add one list this file.
# The screen (ticket #113) draws with the `cairo` set (cairo, pixman,
# FreeType, libpng); scripts' shell commands need the `gnutools` set.
morns_deps(cairo)
# The crone mixer (ticket #119): copied from norns v2.9.4 crone/src, with its
# Faust-generated effects (plain headers; the Faust architecture headers and
# moodycamel's queue are read from third_party/norns/crone). -ffast-math as
# norns release builds of crone.
add_library(morns_crone STATIC
  crone/Commands.cpp
  crone/MixerClient.cpp
  crone/Taper.cpp
  crone/crone_mixer.cpp)
target_include_directories(morns_crone PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/crone
  ${PROJECT_SOURCE_DIR}/third_party/norns/crone
  ${PROJECT_SOURCE_DIR}/third_party/norns/crone/lib/readerwriterqueue)
target_compile_options(morns_crone PRIVATE -ffast-math)

# softcut-lib (ticket #120): built from the pinned norns v2.9.4 sources in
# third_party/norns/crone/softcut/softcut-lib (never copied or edited), with
# the flags of its wscript and crone's release -ffast-math, without its ARM32
# NEON flags (arm64 has NEON). The SoftcutClient copy, its buffer worker
# (BufDiskWorker, which reads and writes files with libsndfile) and the
# softcut path table join morns_crone.
set(MORNS_SOFTCUT_LIB ${PROJECT_SOURCE_DIR}/third_party/norns/crone/softcut/softcut-lib)
add_library(morns_softcut_lib STATIC
  ${MORNS_SOFTCUT_LIB}/src/FadeCurves.cpp
  ${MORNS_SOFTCUT_LIB}/src/ReadWriteHead.cpp
  ${MORNS_SOFTCUT_LIB}/src/SubHead.cpp
  ${MORNS_SOFTCUT_LIB}/src/Svf.cpp
  ${MORNS_SOFTCUT_LIB}/src/Voice.cpp)
target_include_directories(morns_softcut_lib PUBLIC ${MORNS_SOFTCUT_LIB}/include)
# The wscript's -Wall -Wextra; the one warning upstream code raises is off.
target_compile_options(morns_softcut_lib PRIVATE -O3 -ffast-math -Wall -Wextra -Wno-unused-parameter)
# Commands.cpp includes SoftcutClient.h, so morns_crone always needs it.
target_link_libraries(morns_crone PUBLIC morns_softcut_lib)
if(MORNS_DEPS_BASE_FOUND)
  target_sources(morns_crone PRIVATE
    crone/BufDiskWorker.cpp
    crone/SoftcutClient.cpp
    crone/crone_softcut.cpp)
  target_link_libraries(morns_crone PRIVATE morns::sndfile)
endif()

if(MORNS_DEPS_BASE_FOUND AND MORNS_DEPS_CAIRO_FOUND AND MORNS_DEPS_GNUTOOLS_FOUND)
  add_executable(morns-engine
    matron/main.c
    matron/clock.c
    matron/clocks/clock_internal.c
    matron/clocks/clock_scheduler.c
    matron/metro.c
    matron/weaver.c
    matron/events.c
    matron/lua_eval.c
    matron/args.c
    matron/config.c
    matron/hello.c
    matron/screen_events.c
    matron/screen_results.c
    matron/snd_file.c
    matron/system_cmd.c
    matron/hardware/screen.c
    matron/hardware/io.c
    matron/hardware/input.c
    matron/hardware/platform.c
    matron/device/device.c
    matron/device/device_list.c
    matron/device/device_monome.c
    devices/monome_backend.c
    devices/virtual_grid.c
    platform/device_monitor_stub.c
    platform/bench_rt.cpp
    platform/cancellable_sleep.c
    platform/cli.c
    platform/log.c
    platform/compat_log.c
    platform/inputs.c
    platform/input_morns.c
    platform/oracle_mixer.c
    platform/oracle_softcut.c
    platform/oracle_stub.c
    platform/polls.c
    platform/screen_morns.c
    platform/shell.c
    platform/stubs.c
    platform/time_source.c
    platform/wav_writer.cpp
    rt/audio_loop.cpp
    rt/block_wake.c
    rt/input_hook.c
    rt/mixer_process.cpp)
  target_include_directories(morns-engine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    matron
    matron/hardware
    matron/device
    platform/compat)
  target_compile_definitions(morns-engine PRIVATE
    HAVE_ABLETON_LINK=1 VERSION_MAJOR=2 VERSION_MINOR=9 VERSION_PATCH=4 VERSION_HASH="v2.9.4-morns"
    MORNS_REPO_DIR="${PROJECT_SOURCE_DIR}"
    MORNS_OVERLAY_LUA_DIR="${PROJECT_SOURCE_DIR}/overlay/lua")
  target_link_libraries(morns-engine PRIVATE morns::lua morns::lo morns::sndfile morns::cairo morns_home morns_crone)
  # The audio loop (ticket #111), the input hook (#114), the mixer call
  # (#119) and the block-wait wake (#148) are RT code: clang
  # checks their nonblocking annotations transitively.
  set_source_files_properties(rt/audio_loop.cpp rt/block_wake.c rt/input_hook.c rt/mixer_process.cpp PROPERTIES
    COMPILE_OPTIONS "-Wfunction-effects;-Werror=function-effects")
else()
  morns_deps_skip(morns-engine)
endif()
