#!/usr/bin/env bash
# sc3-plugins Version-3.13.0 (third_party/sc3-plugins): UGen plugins (.scx)
# and their class files, arm64, for scsynth only (no supernova). Sourced by
# deps.sh (see common.sh). Part of the `ugens` set, which builds against
# "@supercollider". The plugin API headers (plugin_interface, common,
# server/plugins for FFT_UGens.h) come from third_party/supercollider, the
# same pin the supercollider set was built from (its gitlink is in that
# set's key, so a new SC pin rebuilds this set). LADSPA is off: it is a host
# for system LADSPA plugins, which morns doesn't load. STK and nova-simd are
# sc3-plugins' own nested submodules.
#
# Layout of the set's prefix (scsynth and sclang take it with -U and an
# includePaths entry; a bundle step copies it):
#   share/SuperCollider/Extensions/SC3plugins/<group>/*.scx
#   share/SuperCollider/Extensions/SC3plugins/<group>/{Classes,HelpSource}/...
# shellcheck disable=SC2034
DEP_SOURCE=submodule:third_party/sc3-plugins

# SC source tree for the plugin headers; checked against its pin.
deps_sc_path() {
  local sc="$DEPS_ROOT/third_party/supercollider" pin head
  pin=$(git -C "$DEPS_ROOT" ls-files -s -- third_party/supercollider | awk '{print $2}')
  head=$(git -C "$sc" rev-parse HEAD 2>/dev/null)
  [ -n "$pin" ] && [ "$head" = "$pin" ] \
    || { echo "third_party/supercollider:1: error: checked out at '${head:-nothing}', pinned $pin: run just worktree-init" >&2; return 1; }
  [ -f "$sc/include/plugin_interface/SC_PlugIn.h" ] || { echo "third_party/supercollider:1: error: no plugin headers" >&2; return 1; }
  echo "$sc"
}

dep_build() {
  local sc ext="$STAGE/share/SuperCollider/Extensions/SC3plugins" n
  sc=$(deps_sc_path) || return 1
  [ -d "${DEPS_PREFIX_SUPERCOLLIDER:-}/share/SuperCollider/Resources" ] \
    || { echo "scripts/deps/sets.txt:$(deps_set_line ugens): error: sc3-plugins needs @supercollider"; return 1; }
  # IN_PLACE_BUILD=OFF so the install prefix is ours; on macOS everything
  # lands in <prefix>/SC3plugins/<group>.
  # clang 21 makes chained comparisons an error by default (-Wparentheses);
  # NCAnalysisUGens/SMS.cpp has `0<=bufnum<= world->mNumSndBufs`. Demote it
  # to a warning (a flag, not a patch), keeping upstream's behavior as is.
  deps_cmake "$SRC" \
    -DCMAKE_CXX_FLAGS="$PREFIX_MAP -Wno-error=parentheses" \
    -DCMAKE_INSTALL_PREFIX="$PREFIX/share/SuperCollider/Extensions" \
    -DSC_PATH="$sc" -DIN_PLACE_BUILD=OFF -DSUPERNOVA=OFF -DLADSPA=OFF \
    -DQUARKS=OFF -DOSX_PACKAGE=OFF -DNATIVE=OFF -DSYSTEM_STK=OFF || return 1

  # The plugins that hold the UGens norns engines use most (DESIGN.md, engine survey):
  # Decimator (DistortionUGens), MoogLadder (BhobFilt), DFM1 (TJUGens), Greyhole.
  for n in DistortionUGens BhobFilt TJUGens Greyhole; do
    [ -n "$(/usr/bin/find "$ext" -name "$n.scx")" ] || { echo "sc3-plugins.sh:1: error: $n.scx was not installed"; return 1; }
  done
  n=$(/usr/bin/find "$ext" -name '*.scx' | wc -l | tr -d ' ')
  if /usr/bin/find "$ext" -name '*.scx' -exec otool -L {} + | /usr/bin/grep -E '/opt/homebrew|/usr/local'; then
    echo "sc3-plugins.sh:1: error: links outside the system (above)"; return 1
  fi
  echo "sc3-plugins: $n plugins"
}
