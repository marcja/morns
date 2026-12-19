// The softcut paths of matron's oracle (norns v2.9.4 matron/src/oracle.c),
// ticket #120. Upstream sends each to crone over OSC (lo_send(crone_addr,
// path, ...)); here the same path and arguments go straight to the ported
// softcut client (engine/crone/crone_softcut.h): voice commands to its command
// queue, which the audio thread applies at the start of the next block, and
// buffer jobs to the buffer worker thread, as crone's OSC handlers do.
//
// Belongs here: o_cut_enable, o_set_level_cut, o_set_pan_cut,
// o_set_level_cut_cut, o_set_level_input_cut, o_set_cut_param*, buffer
// clear and copy, o_cut_reset.
// Not here: the mixer's softcut levels (cut_master, adc_cut, ext_cut,
// tape_cut, cut_rev: oracle_mixer.c), buffer file read/write, render,
// position queries and the phase poll (stubs.c until #121).
#include <stdbool.h>
#include <stdio.h>

#include "oracle.h"

#include "crone/crone_softcut.h"

void o_cut_enable(int i, float value) {
    crone_softcut_send("/set/enabled/cut", i, 0, value);
}

void o_set_level_cut(int index, float value) {
    crone_softcut_send("/set/level/cut", index, 0, value);
}

void o_set_level_cut_cut(int src, int dest, float value) {
    crone_softcut_send("/set/level/cut_cut", src, dest, value);
}

void o_set_pan_cut(int index, float value) {
    crone_softcut_send("/set/pan/cut", index, 0, value);
}

// An unknown name builds a path crone does not serve, which it drops.
void o_set_cut_param(const char* name, int voice, float value) {
    char buf[128];
    snprintf(buf, sizeof buf, "/set/param/cut/%s", name);
    crone_softcut_send(buf, voice, 0, value);
}

void o_set_cut_param_ii(const char* name, int voice, int value) {
    char buf[128];
    snprintf(buf, sizeof buf, "/set/param/cut/%s", name);
    crone_softcut_send(buf, voice, value, 0.0f);
}

void o_set_cut_param_iif(const char* name, int a, int b, float v) {
    char buf[128];
    snprintf(buf, sizeof buf, "/set/param/cut/%s", name);
    crone_softcut_send(buf, a, b, v);
}

void o_set_level_input_cut(int src, int dst, float level) {
    crone_softcut_send("/set/level/in_cut", src, dst, level);
}

void o_cut_buffer_clear(void) {
    crone_softcut_clear(-1);
}

void o_cut_buffer_clear_channel(int ch) {
    crone_softcut_clear(ch);
}

void o_cut_buffer_clear_region(float start, float dur, float fade_time, float preserve) {
    crone_softcut_clear_fade_region(-1, start, dur, fade_time, preserve);
}

void o_cut_buffer_clear_region_channel(int ch, float start, float dur, float fade_time,
                                       float preserve) {
    crone_softcut_clear_fade_region(ch, start, dur, fade_time, preserve);
}

void o_cut_buffer_copy_mono(int src_ch, int dst_ch, float src_start, float dst_start, float dur,
                            float fade_time, float preserve, int reverse) {
    crone_softcut_copy(src_ch, dst_ch, src_start, dst_start, dur, fade_time, preserve,
                       reverse != 0);
}

void o_cut_buffer_copy_stereo(float src_start, float dst_start, float dur, float fade_time,
                              float preserve, int reverse) {
    crone_softcut_copy(0, 0, src_start, dst_start, dur, fade_time, preserve, reverse != 0);
    crone_softcut_copy(1, 1, src_start, dst_start, dur, fade_time, preserve, reverse != 0);
}

void o_cut_reset(void) {
    crone_softcut_reset();
}
