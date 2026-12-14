#!/usr/bin/env bash
# mi-UGens v0.0.9 (third_party/mi-UGens): Mutable Instruments UGen plugins
# (.scx) and their class files, arm64. Sourced by deps.sh (see common.sh).
# Part of the `ugens` set, which builds against "@supercollider"; headers come
# from third_party/supercollider like sc3-plugins (deps_sc_path, defined in
# sc3-plugins.sh). MiBraids links mi-UGens' nested libsamplerate statically.
#
# Layout of the set's prefix (mi-UGens appends its own name to the prefix):
#   share/SuperCollider/Extensions/mi-UGens/Mi*.scx
#   share/SuperCollider/Extensions/mi-UGens/{Classes,HelpSource}/...
# shellcheck disable=SC2034
DEP_SOURCE=submodule:third_party/mi-UGens

dep_build() {
  local sc ext="$STAGE/share/SuperCollider/Extensions/mi-UGens" n
  # shellcheck source=sc3-plugins.sh
  sc=$(. "$DEPS_ROOT/scripts/deps/sc3-plugins.sh" && deps_sc_path) || return 1
  deps_cmake "$SRC" \
    -DCMAKE_INSTALL_PREFIX="$PREFIX/share/SuperCollider/Extensions" \
    -DSC_PATH="$sc" || return 1

  for n in MiRings MiClouds MiPlaits MiElements MiVerb; do
    [ -f "$ext/$n.scx" ] || { echo "mi-ugens.sh:1: error: $n.scx was not installed"; return 1; }
  done
  n=$(/usr/bin/find "$ext" -name '*.scx' | wc -l | tr -d ' ')
  if /usr/bin/find "$ext" -name '*.scx' -exec otool -L {} + | /usr/bin/grep -E '/opt/homebrew|/usr/local'; then
    echo "mi-ugens.sh:1: error: links outside the system (above)"; return 1
  fi
  echo "mi-UGens: $n plugins"
}
