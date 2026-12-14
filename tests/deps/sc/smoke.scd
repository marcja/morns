// tests/deps/run.sh: sclang compiles the class library, builds a SynthDef and
// renders it with scsynth in non-realtime mode (UGen plugins + libsndfile).
// Prints "SC_SMOKE: PASS <frames> frames" and exits 0, else exits 1.
// The output path comes from the environment (SC_SMOKE_OUT).
(
var out = "SC_SMOKE_OUT".getenv;
var def = SynthDef(\smoke, { Out.ar(0, SinOsc.ar(440, 0, 0.1) ! 2) });
var score = Score([
	[0.0, ['/d_recv', def.asBytes]],
	[0.0, ['/s_new', \smoke, 1000, 0, 0]],
	[0.5, ['/c_set', 0, 0]]
]);
var opts = ServerOptions.new.numOutputBusChannels_(2).verbosity_(-1);
"sclang %".format(Main.version).postln;
score.recordNRT(nil, out, nil, 44100, "WAV", "int16", opts, action: { |code|
	var f = SoundFile.openRead(out);
	if(code == 0 and: { f.notNil } and: { f.numFrames > 0 }) {
		"SC_SMOKE: PASS % frames, % channels".format(f.numFrames, f.numChannels).postln;
		f.close;
		0.exit;
	} {
		"SC_SMOKE: FAIL (scsynth exit %, file %)".format(code, f).postln;
		1.exit;
	};
});
)
