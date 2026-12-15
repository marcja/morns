#!/usr/bin/env bash
# SuperCollider 3.13.0 (third_party/supercollider): libscsynth (shared),
# scsynth, sclang, the core UGen plugins and the class library, arm64, no Qt,
# IDE, editors, supernova, HID or test suite. Sourced by deps.sh (see
# common.sh). Builds against the `base` set's static libsndfile ("@base" in
# sets.txt), so nothing from `base` is needed at runtime. FFT is Apple vDSP
# (SC's macOS default); no readline (sclang's FindReadline would pick
# Homebrew's), no FFTW, no PortAudio. scsynth (library and executable) uses
# the morns driver (SC_AUDIO_API_MORNS, patches/supercollider/0003): no audio
# device; the host runs each 64-frame block with World_RunBlock. The scsynth
# executable still renders in NRT mode; sclang lists devices through CoreAudio.
#
# Layout of the set's prefix:
#   lib/libscsynth.1.0.0.dylib (+ .1, plain symlinks)  install name @rpath/libscsynth.1.dylib
#   share/SuperCollider/Resources/{sclang,scsynth}  real binaries, rpath
#       @loader_path/../../../lib. SC takes its resource dir from the canonical
#       executable path, and sclang on macOS starts scsynth from
#       <resource dir>/../Resources (the app bundle layout), hence the name.
#       The class library (no GUI classes: SC_QT=OFF) and plugins/*.scx sit
#       next to them.
#   bin/{sclang,scsynth}                  symlinks to the above
#   include/SuperCollider/{common,plugin_interface,server,lang}, SCVersion.txt
# shellcheck disable=SC2034
DEP_SOURCE=submodule:third_party/supercollider

dep_build() {
  local sc_share="$STAGE/share/SuperCollider/Resources" base=${DEPS_PREFIX_BASE:-}
  [ -f "$base/lib/libsndfile.a" ] || { echo "scripts/deps/sets.txt:$(deps_set_line supercollider): error: supercollider needs @base (libsndfile)"; return 1; }
  # On macOS SC installs nothing but README/examples into an app folder, and
  # copies binaries and plugins into an app bundle under CMAKE_INSTALL_PREFIX
  # at *build* time unless scapp*dir are empty; so take the build outputs,
  # linked with their final rpath and install name from the start.
  # libscsynth exports only SC's C API (World_*, World_RunBlock included,
  # SetPrintFunc, scprintf), not the static libsndfile and Boost inside it:
  # embedding it next to other copies of those (M0) can't clash. UGen plugins
  # use the InterfaceTable and import nothing from it; sclang links its own
  # static libsndfile.
  printf '%s\n' '_World_*' _SetPrintFunc _scprintf > "$BUILD/libscsynth.exports"
  # SC's bundled Boost 1.74 uses std::unary_function, which libc++ drops in
  # C++17 unless asked to keep it (a flag, not a patch).
  deps_cmake "$SRC" \
    -DLIBSCSYNTH=ON -DSUPERNOVA=OFF -DSC_AUDIO_API_MORNS=ON \
    -DSC_QT=OFF -DSC_IDE=OFF -DSC_EL=OFF -DSC_VIM=OFF -DSC_ED=OFF \
    -DNO_X11=ON -DNATIVE=OFF -DSC_HIDAPI=OFF -DSC_ABLETON_LINK=ON \
    -DENABLE_TESTSUITE=OFF -DINSTALL_HELP=OFF -DSC_DOC_RENDER=OFF \
    -DSNDFILE_INCLUDE_DIR="$base/include" -DSNDFILE_LIBRARY="$base/lib/libsndfile.a" \
    -DCMAKE_DISABLE_FIND_PACKAGE_Readline=ON -DCMAKE_DISABLE_FIND_PACKAGE_FFTW3f=ON \
    -DCMAKE_DISABLE_FIND_PACKAGE_Portaudio=ON \
    -Dscappauxresourcesdir= -Dscappbindir= \
    -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON -DCMAKE_INSTALL_RPATH="@loader_path/../../../lib" \
    -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-exported_symbols_list,$BUILD/libscsynth.exports" \
    -DCMAKE_CXX_FLAGS="$PREFIX_MAP -D_LIBCPP_ENABLE_CXX17_REMOVED_UNARY_BINARY_FUNCTION" || return 1

  rm -rf "$STAGE/SuperCollider"
  mkdir -p "$STAGE/lib" "$STAGE/bin" "$sc_share/plugins" "$STAGE/include/SuperCollider"
  cp -a "$BUILD"/server/scsynth/libscsynth*.dylib "$STAGE/lib/" || return 1
  cp "$BUILD/server/scsynth/scsynth" "$BUILD/lang/sclang" "$sc_share/" || return 1
  ln -s ../share/SuperCollider/Resources/sclang "$STAGE/bin/sclang"
  ln -s ../share/SuperCollider/Resources/scsynth "$STAGE/bin/scsynth"
  (cd "$SRC" && tar cf - --exclude '*~' --exclude '*#' --exclude GUI SCClassLibrary) | (cd "$sc_share" && tar xf -) || return 1
  find "$BUILD/server/plugins" -name '*.scx' -exec cp {} "$sc_share/plugins/" \; || return 1
  (cd "$SRC/include" && find common plugin_interface server lang \( -name '*.h' -o -name '*.hpp' \) | tar cf - -T -) \
    | (cd "$STAGE/include/SuperCollider" && tar xf -) || return 1
  cp "$SRC/SCVersion.txt" "$SRC/COPYING" "$STAGE/include/SuperCollider/" || return 1

  [ -f "$STAGE/lib/libscsynth.dylib" ] || { echo "supercollider.sh:1: error: libscsynth.dylib was not installed"; return 1; }
  [ -n "$(ls "$sc_share/plugins")" ] || { echo "supercollider.sh:1: error: no UGen plugins were built"; return 1; }
  if otool -L "$STAGE"/lib/libscsynth*.dylib "$sc_share/sclang" "$sc_share/scsynth" "$sc_share"/plugins/*.scx | grep -E '/opt/homebrew|/usr/local'; then
    echo "supercollider.sh:1: error: links outside the system (above)"; return 1
  fi
}
