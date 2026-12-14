// tests/deps/run.sh: with the `ugens` set's Extensions on sclang's include
// path and scsynth's plugin path (-U), render one second in non-realtime mode,
// each extension UGen on its own channel, and check that no channel is silent
// (a plugin scsynth can't load makes its synth fail, so its channel stays 0).
// Prints "SC_UGENS: PASS ..." and exits 0, else exits 1.
// The output path and plugin dirs (":"-separated) come from the environment
// (SC_SMOKE_OUT, SC_UGEN_PATH).
(
var out = "SC_SMOKE_OUT".getenv;
var names = [\Decimator, \MoogLadder, \DFM1, \Greyhole, \MiRings, \MiClouds];
var def = SynthDef(\ugens, {
	var saw = Saw.ar(110, 0.3);
	var hit = Decay.ar(Impulse.ar(4), 0.05) * PinkNoise.ar(0.5);
	Out.ar(0, [
		Decimator.ar(saw, 8000, 6),
		MoogLadder.ar(saw, 1200, 0.3),
		DFM1.ar(saw, 1200, 0.5),
		Greyhole.ar([saw, saw], 0.05, feedback: 0.5)[0],
		MiRings.ar(hit, pit: 48)[0],
		MiClouds.ar([saw, saw], drywet: 1)[0]
	]);
});
var score = Score([
	[0.0, ['/d_recv', def.asBytes]],
	[0.0, ['/s_new', \ugens, 1000, 0, 0]],
	[1.0, ['/c_set', 0, 0]]
]);
var opts = ServerOptions.new.numOutputBusChannels_(names.size).verbosity_(-1)
	.ugenPluginsPath_("SC_UGEN_PATH".getenv.split($:));
score.recordNRT(nil, out, nil, 48000, "WAV", "float", opts, action: { |code|
	var f = SoundFile.openRead(out), data, peaks, quiet;
	if(code != 0 or: { f.isNil } or: { f.numFrames == 0 }) {
		"SC_UGENS: FAIL (scsynth exit %, file %)".format(code, f).postln;
		1.exit;
	};
	data = FloatArray.newClear(f.numFrames * f.numChannels);
	f.readData(data);
	f.close;
	peaks = names.collect { |n, c| (c, c + f.numChannels .. data.size - 1).collect { |i| data[i].abs }.maxItem };
	names.do { |n, c| "SC_UGENS: % peak %".format(n, peaks[c].round(0.0001)).postln };
	quiet = names.select { |n, c| (peaks[c] > 0.001).not };
	if(quiet.isEmpty) {
		"SC_UGENS: PASS % UGens non-silent, % frames".format(names.size, f.numFrames).postln;
		0.exit;
	} {
		"SC_UGENS: FAIL (silent: %)".format(quiet).postln;
		1.exit;
	};
});
)
