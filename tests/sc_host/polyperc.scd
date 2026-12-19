// tests/sc_host/polyperc.scd: M0 exit (a), ticket #70. Run by test_sc_host
// [polyperc] through morns-sc-spike's --sclang mode as
//   sclang -D -l <tmp>/sclang_conf.yaml polyperc.scd <World UDP port>
// Treats the embedded World as a remote server (never `boot`, which would
// start a separate scsynth: DESIGN §5.6), sends it norns' PolyPerc SynthDef,
// plays four notes 0.5 s apart the way Engine_PolyPerc's `hz` command does,
// waits for them to ring out and exits 0. Exit 3: the World never answered.
(
var port = thisProcess.argv[0].asInteger;
var s = Server.remote(\morns, NetAddr("127.0.0.1", port));
var notes = [220, 330, 440, 660];
// Engine_PolyPerc's instance variables (Engine_PolyPerc.sc:4-10), which its
// SynthDef's argument defaults and its `hz` command read.
var amp = 0.3, release = 0.5, pw = 0.5, cutoff = 1000, gain = 2, pan = 0;

// Synth(...) without a target plays on Server.default, as on norns (Crone.sc
// makes its server the default).
Server.default = s;
// Notes go out as timestamped bundles (s.bind) this far ahead of their onset.
s.latency = 1.0;

SystemClock.sched(20, {
	"SC_POLYPERC: FAIL no answer from the World on 127.0.0.1:%".format(port).postln;
	3.exit;
});

s.doWhenBooted({
	// Copied from third_party/norns/sc/engines/Engine_PolyPerc.sc:18-24 (norns v2.9.4).
	SynthDef("PolyPerc", {
		arg out, freq = 440, pw=pw, amp=amp, cutoff=cutoff, gain=gain, release=release, pan=pan;
		var snd = Pulse.ar(freq, pw);
		var filt = MoogFF.ar(snd,cutoff,gain);
		var env = Env.perc(level: amp, releaseTime: release).kr(2);
		Out.ar(out, Pan2.ar((filt*env), pan));
	}).add;
	s.sync;
	"SC_POLYPERC: PolyPerc loaded on 127.0.0.1:%".format(port).postln;

	Routine {
		notes.do { |hz|
			// As the `hz` command (Engine_PolyPerc.sc:26-29), with out bus 0
			// for context.out_b and the default group for pg.
			// s.bind stamps the bundle `s.latency` ahead (norns' own server
			// uses 0.2 s), so the World places the note by its OSC time and
			// sclang's wait() jitter under machine load does not move the onset.
			s.bind {
				Synth("PolyPerc", [\out, 0, \freq, hz, \pw, pw, \amp, amp, \cutoff, cutoff,
					\gain, gain, \release, release, \pan, pan]);
			};
			"SC_POLYPERC: note % Hz at %".format(hz, Main.elapsedTime.round(0.001)).postln;
			0.5.wait;
		};
		// The last note starts s.latency after its send, then its 0.5 s release, with margin.
		(1.0 + s.latency).wait;
		"SC_POLYPERC: done".postln;
		0.exit;
	}.play(SystemClock);
});
)
