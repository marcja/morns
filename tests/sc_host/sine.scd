// Writes tests/sc_host/fixtures/sine.scsyndef: a 440 Hz SinOsc at amplitude
// 0.1 on both output channels (RMS 0.0707, -23.0 dBFS). Generated once and
// committed; test_sc_host [sine] renders it through the embedded scsynth.
// Regenerate (from the repo root, with the `supercollider` dependency set):
//   sc=$(bash scripts/deps/deps.sh --prefix supercollider)
//   printf 'includePaths:\n  - %s\nexcludeDefaultPaths: true\n' \
//     "$sc/share/SuperCollider/Resources/SCClassLibrary" > /tmp/sclang.yaml
//   HOME=$(mktemp -d) "$sc/bin/sclang" -D -l /tmp/sclang.yaml tests/sc_host/sine.scd
(
var dir = thisProcess.nowExecutingPath.dirname +/+ "fixtures";
SynthDef(\sine, { Out.ar(0, SinOsc.ar(440, 0, 0.1) ! 2) }).writeDefFile(dir);
"SC_SINE: wrote %/sine.scsyndef".format(dir).postln;
0.exit;
)
