// The softcut paths of matron's oracle (norns v2.9.4 matron/src/oracle.c),
// ticket #120. Upstream sends each to crone over OSC (lo_send(crone_addr,
// path, ...)); here the same path and arguments go straight to the ported
// softcut client (engine/crone/crone_softcut.h): voice commands to its command
// queue, which the audio thread applies at the start of the next block, and
// buffer jobs to the buffer worker thread, as crone's OSC handlers do.
//
// Belongs here: o_cut_enable, o_set_level_cut, o_set_pan_cut,
// o_set_level_cut_cut, o_set_level_input_cut, o_set_cut_param*, buffer
// clear, copy, file read/write and render, the position query (#121),
// o_cut_reset. Upstream's replies (/softcut/buffer/render_callback,
// /poll/softcut/position) become the events oracle.c posts for them.
// Not here: the mixer's softcut levels (cut_master, adc_cut, ext_cut,
// tape_cut, cut_rev: oracle_mixer.c), the phase poll (polls.c).
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "event_types.h"
#include "events.h"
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

void o_cut_buffer_read_mono(char* file, float start_src, float start_dst, float dur, int ch_src,
                            int ch_dst, float preserve, float mix) {
    crone_softcut_read_mono(file, start_src, start_dst, dur, ch_src, ch_dst, preserve, mix);
}

void o_cut_buffer_read_stereo(char* file, float start_src, float start_dst, float dur,
                              float preserve, float mix) {
    crone_softcut_read_stereo(file, start_src, start_dst, dur, preserve, mix);
}

void o_cut_buffer_write_mono(char* file, float start, float dur, int ch) {
    crone_softcut_write_mono(file, start, dur, ch);
}

void o_cut_buffer_write_stereo(char* file, float start, float dur) {
    crone_softcut_write_stereo(file, start, dur);
}

// oracle.c's handle_softcut_render: the samples copied into the event, which
// events.c frees.
static void render_done(int ch, float sec_per_sample, float start, size_t count,
                        const float* data) {
    float* copy = malloc(count * sizeof(float));
    if (copy == NULL) {
        return;
    }
    memcpy(copy, data, count * sizeof(float));
    union event_data* ev = event_data_new(EVENT_SOFTCUT_RENDER);
    ev->softcut_render.idx = ch;
    ev->softcut_render.sec_per_sample = sec_per_sample;
    ev->softcut_render.start = start;
    ev->softcut_render.size = count;
    ev->softcut_render.data = copy;
    event_post(ev);
}

// crone's handler defaults the sample count to 128 only when the argument
// is missing; weaver always passes it.
void o_cut_buffer_render(int ch, float start, float dur, int samples) {
    crone_softcut_render(ch, start, dur, samples, render_done);
}

// crone replies at once with /poll/softcut/position; oracle.c posts it.
void o_cut_query_position(int i) {
    if (i < 0 || i >= CRONE_SOFTCUT_NUM_VOICES) {
        return;
    }
    union event_data* ev = event_data_new(EVENT_SOFTCUT_POSITION);
    ev->softcut_position.idx = i;
    ev->softcut_position.pos = crone_softcut_position(i);
    event_post(ev);
}

void o_cut_reset(void) {
    crone_softcut_reset();
}
