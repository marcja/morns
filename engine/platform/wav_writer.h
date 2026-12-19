// engine/platform/wav_writer.h: writes the engine's output to <out>/audio.wav
// (ticket #111). A non-RT thread drains the audio loop's output ring
// (engine/rt/audio_loop.h) into libsndfile: stereo, 48 kHz, 32-bit float.
// Belongs here: the WAV file and its writer thread.
// Not here: producing the audio (-> rt/audio_loop.cpp, platform/time_source.c).
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Opens path, turns the output ring on and starts the writer. Call after
// morns_audio_loop_reset() and before morns_time_source_start(), so the
// first block reaches the file. Returns 0, or -1 (logged).
int morns_wav_writer_start(const char* path);

// Drains what is left in the ring and closes the file (idempotent). Call
// after morns_time_source_stop().
void morns_wav_writer_stop(void);

#ifdef __cplusplus
}
#endif
