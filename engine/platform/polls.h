// engine/platform/polls.h: the polls matron reads from the audio side
// (ticket #121). On norns two processes serve them over OSC: crone's Poll
// threads (crone/src/Poll.h) send the VU levels (/poll/vu, every 50 ms) and
// the softcut phases (/poll/softcut/phase, checked every 1 ms), and
// SuperCollider's CroneAudioContext registers the system polls
// (sc/core/CroneAudioContext.sc initPolls) that every engine, None included,
// reports: cpu_peak, cpu_avg, amp_in_l/r, amp_out_l/r, pitch_in_l/r, indices
// 0-7, each sending /poll/value every `time` seconds (0.1 by default) while
// started. oracle.c turns those messages into events. Here one timer thread
// reads the values from the ported mixer and softcut and posts the same
// events (EVENT_POLL_VALUE, EVENT_POLL_IO_LEVELS, EVENT_POLL_SOFTCUT_PHASE)
// to the Lua thread.
//
// Timers run on CLOCK_MONOTONIC (wall time), as crone's and SC's do, not on
// the sample counter: under --fast they do not follow the counter.
// Values: amp_* is the mixer's peak meter (block peak of |x|, then a slew
// that falls over 0.3 s), linear; SC's amp_env lags |x| by 10 ms both ways,
// so a falling level reads higher here. cpu_* reads 0 and pitch_in_* -1
// (no pitch tracker; SC sends -1 when it finds no pitch).
//
// Belongs here: the system poll list, the poll timers and the oracle poll
// calls (o_set_poll_state, o_set_poll_time, o_request_poll_value,
// o_poll_start/stop_vu, o_poll_start/stop_cut_phase).
// Not here: the poll descriptors matron reports to Lua (-> oracle_stub.c,
// which lists the names below), engine polls (M2), the tape poll (later).
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// The system polls, in CroneAudioContext's registration order: a poll's
// index is its position here.
#define MORNS_NUM_SYSTEM_POLLS 8
extern const char* const morns_system_poll_names[MORNS_NUM_SYSTEM_POLLS];

// Stops and joins the timer thread (idempotent); polls stay stopped. The
// thread starts on the first poll started.
void morns_polls_deinit(void);

#ifdef __cplusplus
}
#endif
