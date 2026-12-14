# Dependency cache (scripts/deps/, ticket #6) for CMake consumers.
#
# morns_deps(<set>)
#   Asks `scripts/deps/deps.sh --prefix <set>` for the set's cache dir. Never
#   builds (that is `just deps`, which is slow). Sets MORNS_DEPS_<SET>_DIR and
#   MORNS_DEPS_<SET>_FOUND (SET upper-cased) in the caller's scope and, for
#   set `base`, defines the static imported targets
#     morns::lua      liblua.a (Lua 5.3, LUA_COMPAT_5_2)
#     morns::lo       liblo.a
#     morns::sndfile  libsndfile.a (FLAC, Ogg/Vorbis, Opus, MPEG codecs merged in)
#   and, for set `supercollider`, the shared imported target
#     morns::scsynth  libscsynth.dylib (install name @rpath/libscsynth.1.dylib)
#                     with SC's common, plugin_interface and server headers;
#   its prefix also has bin/sclang, bin/scsynth and share/SuperCollider/
#   Resources/ (the binaries, class library, plugins/*.scx).
#   For set `ugens` (sc3-plugins, mi-UGens; built against `supercollider`)
#   it also sets MORNS_DEPS_UGENS_EXTENSIONS, the Extensions folder to pass
#   to scsynth (-U, with Resources/plugins) and sclang (includePaths):
#     SC3plugins/[<group>/]*.scx, mi-UGens/Mi*.scx, and their class files;
#   and, for set `cairo`, the static imported targets
#     morns::cairo     libcairo.a (image surfaces, PNG, FreeType backend)
#     morns::freetype  libfreetype.a
#     morns::pixman    libpixman-1.a
#     morns::png       libpng16.a (+ the SDK's zlib)
#   where morns::cairo brings in the other three.
#   Reconfigures when the key inputs change or a new key lands in the cache.
#
# morns_deps_skip(<target>)
#   For a dependency-linked target whose set is missing: prints
#   "SKIP <target> (dependency cache missing: run just deps)".
#
# Typical use:
#   morns_deps(base)
#   if(MORNS_DEPS_BASE_FOUND)
#     add_executable(foo foo.c)
#     target_link_libraries(foo PRIVATE morns::lua)
#   else()
#     morns_deps_skip(foo)
#   endif()
set(MORNS_DEPS_REPO "${CMAKE_CURRENT_LIST_DIR}/.." CACHE INTERNAL "")

function(morns_deps set)
  string(TOUPPER "${set}" SET)
  execute_process(
    COMMAND bash "${MORNS_DEPS_REPO}/scripts/deps/deps.sh" --prefix "${set}"
    OUTPUT_VARIABLE dir RESULT_VARIABLE rc ERROR_VARIABLE err
    OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(rc GREATER 1)
    message(FATAL_ERROR "scripts/deps/deps.sh --prefix ${set} failed: ${err}")
  endif()

  # Re-run configure when the key could change or the cache gains a key.
  file(GLOB_RECURSE inputs "${MORNS_DEPS_REPO}/scripts/deps/*" "${MORNS_DEPS_REPO}/patches/*")
  get_filename_component(cache_root "${dir}" DIRECTORY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${inputs} "${MORNS_DEPS_REPO}/cmake/sources.lock" "${cache_root}")

  set(MORNS_DEPS_${SET}_DIR "${dir}" PARENT_SCOPE)
  if(NOT rc EQUAL 0)
    set(MORNS_DEPS_${SET}_FOUND FALSE PARENT_SCOPE)
    return()
  endif()
  set(MORNS_DEPS_${SET}_FOUND TRUE PARENT_SCOPE)

  if(set STREQUAL "base")
    foreach(spec "lua;liblua.a;LUA_COMPAT_5_2" "lo;liblo.a;" "sndfile;libsndfile.a;")
      list(GET spec 0 name)
      list(GET spec 1 lib)
      list(GET spec 2 defs)
      if(NOT TARGET morns::${name})
        add_library(morns::${name} STATIC IMPORTED GLOBAL)
        set_target_properties(morns::${name} PROPERTIES
          IMPORTED_LOCATION "${dir}/lib/${lib}"
          INTERFACE_INCLUDE_DIRECTORIES "${dir}/include"
          INTERFACE_COMPILE_DEFINITIONS "${defs}")
      endif()
    endforeach()
  elseif(set STREQUAL "ugens")
    set(MORNS_DEPS_UGENS_EXTENSIONS "${dir}/share/SuperCollider/Extensions" PARENT_SCOPE)
  elseif(set STREQUAL "supercollider" AND NOT TARGET morns::scsynth)
    set(inc "${dir}/include/SuperCollider")
    add_library(morns::scsynth SHARED IMPORTED GLOBAL)
    set_target_properties(morns::scsynth PROPERTIES
      IMPORTED_LOCATION "${dir}/lib/libscsynth.1.dylib"
      IMPORTED_SONAME "@rpath/libscsynth.1.dylib"
      INTERFACE_INCLUDE_DIRECTORIES "${inc}/common;${inc}/plugin_interface;${inc}/server")
  elseif(set STREQUAL "cairo" AND NOT TARGET morns::cairo)
    foreach(spec "png;libpng16.a;libpng16;z" "freetype;libfreetype.a;freetype2;"
                 "pixman;libpixman-1.a;pixman-1;" "cairo;libcairo.a;cairo;morns::png,morns::freetype,morns::pixman")
      list(GET spec 0 name)
      list(GET spec 1 lib)
      list(GET spec 2 inc)
      list(GET spec 3 links)
      string(REPLACE "," ";" links "${links}")
      add_library(morns::${name} STATIC IMPORTED GLOBAL)
      set_target_properties(morns::${name} PROPERTIES
        IMPORTED_LOCATION "${dir}/lib/${lib}"
        INTERFACE_INCLUDE_DIRECTORIES "${dir}/include/${inc}"
        INTERFACE_LINK_LIBRARIES "${links}")
    endforeach()
  endif()
endfunction()

function(morns_deps_skip target)
  message(STATUS "SKIP ${target} (dependency cache missing: run just deps)")
endfunction()
