// The mixer paths of matron's oracle (norns v2.9.4 matron/src/oracle.c),
// ticket #119. Upstream sends each to crone over OSC (lo_send(crone_addr,
// path, ...)); here the same path and arguments go straight to the ported
// mixer's command queue (engine/crone/crone_mixer.h), which the audio thread
// applies at the start of the next block, as crone's process callback does.
//
// Belongs here: o_set_* calls that crone's MixerClient serves (levels,
// monitor mix, reverb, compressor, the mixer's softcut and tape send levels).
// Not here: softcut voice paths (o_set_level_cut, o_set_pan_cut,
// o_set_cut_param*, o_cut_*: #120), tape transport and polls (stubs.c),
// engine paths (oracle_stub.c), SuperCollider's /audio/pitch and /recompile
// (stubs.c until M2).
#include <stdio.h>

#include "oracle.h"

#include "crone/crone_mixer.h"

static void send_f(const char* path, float v) {
    crone_mixer_send(path, -1, v);
}

static void send_if(const char* path, int i, float v) {
    crone_mixer_send(path, i, v);
}

void o_set_level_adc(float level) {
    send_f("/set/level/adc", level);
}

void o_set_level_dac(float level) {
    send_f("/set/level/dac", level);
}

void o_set_level_ext(float level) {
    send_f("/set/level/ext", level);
}

void o_set_level_monitor(float level) {
    send_f("/set/level/monitor", level);
}

void o_set_monitor_mix_mono(void) {
    send_if("/set/level/monitor_mix", 0, 0.5f);
    send_if("/set/level/monitor_mix", 1, 0.5f);
    send_if("/set/level/monitor_mix", 2, 0.5f);
    send_if("/set/level/monitor_mix", 3, 0.5f);
}

void o_set_monitor_mix_stereo(void) {
    send_if("/set/level/monitor_mix", 0, 1.0f);
    send_if("/set/level/monitor_mix", 1, 0.0f);
    send_if("/set/level/monitor_mix", 2, 0.0f);
    send_if("/set/level/monitor_mix", 3, 1.0f);
}

void o_set_level_tape(float level) {
    send_f("/set/level/tape", level);
}

void o_set_level_tape_rev(float level) {
    send_f("/set/level/tape_rev", level);
}

void o_set_level_adc_cut(float value) {
    send_f("/set/level/adc_cut", value);
}

void o_set_level_ext_cut(float value) {
    send_f("/set/level/ext_cut", value);
}

void o_set_level_tape_cut(float value) {
    send_f("/set/level/tape_cut", value);
}

void o_set_level_cut_rev(float value) {
    send_f("/set/level/cut_rev", value);
}

void o_set_level_cut_master(float value) {
    send_f("/set/level/cut_master", value);
}

//--- effects

void o_set_rev_on(void) {
    send_f("/set/enabled/reverb", 1.0f);
}

void o_set_rev_off(void) {
    send_f("/set/enabled/reverb", 0.0f);
}

void o_set_comp_on(void) {
    send_f("/set/enabled/compressor", 1.0f);
}

void o_set_comp_off(void) {
    send_f("/set/enabled/compressor", 0.0f);
}

void o_set_comp_mix(float value) {
    send_f("/set/level/compressor_mix", value);
}

void o_set_level_ext_rev(float value) {
    send_f("/set/level/ext_rev", value);
}

void o_set_level_rev_dac(float value) {
    send_f("/set/level/rev_dac", value);
}

void o_set_level_monitor_rev(float value) {
    send_f("/set/level/monitor_rev", value);
}

// An unknown name builds a path crone does not serve, which it drops.
void o_set_rev_param(const char* name, float value) {
    char buf[128];
    snprintf(buf, sizeof buf, "/set/param/reverb/%s", name);
    send_f(buf, value);
}

void o_set_comp_param(const char* name, float value) {
    char buf[128];
    snprintf(buf, sizeof buf, "/set/param/compressor/%s", name);
    send_f(buf, value);
}
