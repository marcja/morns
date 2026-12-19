// Stubs for every matron symbol morns-engine links against but does not
// implement yet (ticket #110). Each logs "stub: <function>" once to stderr and
// returns a zero value. A ticket that replaces a backend removes its stubs here
// and lists this file. Grouped by the upstream header that declares them.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

#include "battery.h"
#include "clock.h"
#include "clocks/clock_crow.h"
#include "clocks/clock_internal.h"
#include "clocks/clock_link.h"
#include "clocks/clock_midi.h"
#include "clocks/clock_scheduler.h"
#include "device.h"
#include "device_list.h"
#include "device_monitor.h"
#include "event_types.h"
#include "events.h"
#include "hardware/input/inputs.h"
#include "hardware/screen.h"
#include "hardware/screen/ssd1322.h"
#include "i2c.h"
#include "input.h"
#include "jack_client.h"
#include "metro.h"
#include "oracle.h"
#include "osc.h"
#include "platform.h"
#include "screen_events.h"
#include "screen_results.h"
#include "snd_file.h"
#include "stat.h"
#include "system_cmd.h"
#include "time_since.h"

#include "platform/log.h"

#define STUB(name) morns_stub_once(name)

// --- hardware/platform.h
// ADR 0022: morns reports a new platform id, the next free one after CM4S.
#define PLATFORM_MORNS ((platform_t)(PLATFORM_CM4S + 1))

void init_platform(void) {}
platform_t platform(void) {
    return PLATFORM_MORNS;
}
const char* platform_name(void) {
    return "morns";
}
bool platform_factory(void) {
    return false;
}
bool platform_shield(void) {
    return false;
}

// --- hardware/input/inputs.h
// matronrc.lua adds the norns keys and encoders; on morns they are no-ops
// (input arrives through the bridge later).
static int io_noop_config(matron_io_t* io, lua_State* l) {
    (void)io;
    (void)l;
    return 0;
}
static int io_noop_setup(matron_io_t* io) {
    (void)io;
    return 0;
}
static void io_noop_destroy(matron_io_t* io) {
    (void)io;
}
input_ops_t key_gpio_ops = {
    .io_ops.name = "keys:gpio",
    .io_ops.type = IO_INPUT,
    .io_ops.data_size = 1,
    .io_ops.config = io_noop_config,
    .io_ops.setup = io_noop_setup,
    .io_ops.destroy = io_noop_destroy,
    .poll = NULL,
};
input_ops_t enc_gpio_ops = {
    .io_ops.name = "enc:gpio",
    .io_ops.type = IO_INPUT,
    .io_ops.data_size = 1,
    .io_ops.config = io_noop_config,
    .io_ops.setup = io_noop_setup,
    .io_ops.destroy = io_noop_destroy,
    .poll = NULL,
};

// --- oracle.h (special cases)
// No audio engine yet: loading any engine succeeds at once with no commands
// or polls, as crone would report for the "None" engine.
void o_load_engine(const char* name) {
    (void)name;
    STUB("o_load_engine");
    event_post(event_data_new(EVENT_ENGINE_LOADED));
}

// --- screen_results.h (special case): callers dereference the result.
static union screen_results_data g_screen_results;
union screen_results_data* screen_results_get(void) {
    STUB("screen_results_get");
    memset(&g_screen_results, 0, sizeof g_screen_results);
    return &g_screen_results;
}

// --- snd_file.h
struct snd_file_desc snd_file_inspect(const char* path) {
    (void)path;
    STUB("snd_file_inspect");
    struct snd_file_desc d = {0, 0, 0};
    return d;
}

// --- clock.h
double clock_get_beats(void) {
    STUB("clock_get_beats");
    return 0;
}
double clock_get_tempo(void) {
    STUB("clock_get_tempo");
    return 0;
}
void clock_init(void) {
    STUB("clock_init");
}
void clock_set_source(clock_source_t source) {
    STUB("clock_set_source");
}

// --- clocks/clock_crow.h
void clock_crow_in_div(int div) {
    STUB("clock_crow_in_div");
}
void clock_crow_init(void) {
    STUB("clock_crow_init");
}

// --- clocks/clock_internal.h
void clock_internal_init(void) {
    STUB("clock_internal_init");
}
void clock_internal_restart(void) {
    STUB("clock_internal_restart");
}
void clock_internal_set_tempo(double bpm) {
    STUB("clock_internal_set_tempo");
}
void clock_internal_stop(void) {
    STUB("clock_internal_stop");
}

// --- clocks/clock_midi.h
void clock_midi_init(void) {
    STUB("clock_midi_init");
}

// --- clocks/clock_scheduler.h
void clock_scheduler_clear(int thread_id) {
    STUB("clock_scheduler_clear");
}
void clock_scheduler_init(void) {
    STUB("clock_scheduler_init");
}
bool clock_scheduler_schedule_sleep(int thread_id, double seconds) {
    STUB("clock_scheduler_schedule_sleep");
    return 0;
}
bool clock_scheduler_schedule_sync(int thread_id, double sync_beat, double sync_beat_offset) {
    STUB("clock_scheduler_schedule_sync");
    return 0;
}

// --- device/device_crow.h
void dev_crow_send(struct dev_crow* d, const char* line) {
    STUB("dev_crow_send");
}

// --- device/device_list.h
void dev_list_add(device_t type, const char* node, const char* name, lua_State* l) {
    STUB("dev_list_add");
}
void dev_list_init(void) {
    STUB("dev_list_init");
}

// --- device/device_midi.h
ssize_t dev_midi_send(void* self, uint8_t* data, size_t n) {
    STUB("dev_midi_send");
    return 0;
}

// --- device/device_monitor.h
void dev_monitor_deinit(void) {
    STUB("dev_monitor_deinit");
}
void dev_monitor_init(void) {
    STUB("dev_monitor_init");
}
void dev_monitor_scan(void) {
    STUB("dev_monitor_scan");
}

// --- device/device_monome.h
void dev_monome_all_led(struct dev_monome* md, int8_t val, bool rel) {
    STUB("dev_monome_all_led");
}
void dev_monome_arc_set_led(struct dev_monome* md, uint8_t n, uint8_t x, int8_t val, bool rel) {
    STUB("dev_monome_arc_set_led");
}
int dev_monome_grid_cols(struct dev_monome* md) {
    STUB("dev_monome_grid_cols");
    return 0;
}
int dev_monome_grid_rows(struct dev_monome* md) {
    STUB("dev_monome_grid_rows");
    return 0;
}
void dev_monome_grid_set_led(struct dev_monome* md, uint8_t x, uint8_t y, int8_t val, bool rel) {
    STUB("dev_monome_grid_set_led");
}
void dev_monome_intensity(struct dev_monome* md, uint8_t i) {
    STUB("dev_monome_intensity");
}
void dev_monome_refresh(struct dev_monome* md) {
    STUB("dev_monome_refresh");
}
void dev_monome_set_rotation(struct dev_monome* md, uint8_t val) {
    STUB("dev_monome_set_rotation");
}
void dev_monome_tilt_disable(struct dev_monome* md, uint8_t val) {
    STUB("dev_monome_tilt_disable");
}
void dev_monome_tilt_enable(struct dev_monome* md, uint8_t val) {
    STUB("dev_monome_tilt_enable");
}

// --- device/device_serial.h
void dev_serial_send(struct dev_serial* d, const char* line, size_t len) {
    STUB("dev_serial_send");
}

// --- hardware/battery.h
void battery_deinit(void) {
    STUB("battery_deinit");
}
void battery_init(void) {
    STUB("battery_init");
}

// --- hardware/i2c.h
int adc_rev(void) {
    STUB("adc_rev");
    return 0;
}
void i2c_deinit(void) {
    STUB("i2c_deinit");
}
void i2c_hp(int level) {
    STUB("i2c_hp");
}
void i2c_init(void) {
    STUB("i2c_init");
}

// --- hardware/screen.h
void screen_aa(int s) {
    STUB("screen_aa");
}
void screen_clear(void) {
    STUB("screen_clear");
}
void screen_export_screenshot(const char* s) {
    STUB("screen_export_screenshot");
}
void screen_init(void) {
    STUB("screen_init");
}
void screen_level(int z) {
    STUB("screen_level");
}
void screen_line_width(double w) {
    STUB("screen_line_width");
}
void screen_rect(double x, double y, double w, double h) {
    STUB("screen_rect");
}
void screen_stroke(void) {
    STUB("screen_stroke");
}
void screen_surface_free(screen_surface_t* s) {
    STUB("screen_surface_free");
}
screen_surface_t* screen_surface_load_png(const char* filename) {
    STUB("screen_surface_load_png");
    return NULL;
}
screen_surface_t* screen_surface_new(double width, double height) {
    STUB("screen_surface_new");
    return NULL;
}
void screen_update(void) {
    STUB("screen_update");
}

// --- hardware/screen/ssd1322.h
void ssd1322_deinit(void) {
    STUB("ssd1322_deinit");
}
void ssd1322_init(void) {
    STUB("ssd1322_init");
}

// --- hardware/stat.h
void stat_deinit(void) {
    STUB("stat_deinit");
}
void stat_init(void) {
    STUB("stat_init");
}

// --- input.h
void input_init(void) {
    STUB("input_init");
}

// --- jack_client.h
bool jack_client_connect(const char* source_name, const char* destination_name) {
    STUB("jack_client_connect");
    return 0;
}
void jack_client_deinit(void) {
    STUB("jack_client_deinit");
}
bool jack_client_disconnect(const char* source_name, const char* destination_name) {
    STUB("jack_client_disconnect");
    return 0;
}
void jack_client_free_port_list(const char** list) {
    STUB("jack_client_free_port_list");
}
float jack_client_get_cpu_load(void) {
    STUB("jack_client_get_cpu_load");
    return 0;
}
const char** jack_client_get_input_ports(void) {
    STUB("jack_client_get_input_ports");
    return NULL;
}
const char** jack_client_get_output_ports(void) {
    STUB("jack_client_get_output_ports");
    return NULL;
}
const char** jack_client_get_port_connections(const char* port_name) {
    STUB("jack_client_get_port_connections");
    return NULL;
}
uint32_t jack_client_get_xrun_count(void) {
    STUB("jack_client_get_xrun_count");
    return 0;
}
int jack_client_init(void) {
    STUB("jack_client_init");
    return 0;
}

// --- metro.h
void metro_set_time(int idx, float sec) {
    STUB("metro_set_time");
}
void metro_start(int idx, double seconds, int count, int stage) {
    STUB("metro_start");
}
void metro_stop(int idx) {
    STUB("metro_stop");
}
void metros_init(void) {
    STUB("metros_init");
}

// --- oracle.h
void o_cut_buffer_clear(void) {
    STUB("o_cut_buffer_clear");
}
void o_cut_buffer_clear_channel(int ch) {
    STUB("o_cut_buffer_clear_channel");
}
void o_cut_buffer_clear_region(float start, float dur, float fade_time, float preserve) {
    STUB("o_cut_buffer_clear_region");
}
void o_cut_buffer_clear_region_channel(int ch, float start, float dur, float fade_time,
                                       float preserve) {
    STUB("o_cut_buffer_clear_region_channel");
}
void o_cut_buffer_copy_mono(int src_ch, int dst_ch, float src_start, float dst_start, float dur,
                            float fade_time, float preserve, int reverse) {
    STUB("o_cut_buffer_copy_mono");
}
void o_cut_buffer_copy_stereo(float src_start, float dst_start, float dur, float fade_time,
                              float preserve, int reverse) {
    STUB("o_cut_buffer_copy_stereo");
}
void o_cut_buffer_read_mono(char* file, float start_src, float start_dst, float dur, int ch_src,
                            int ch_dst, float preserve, float mix) {
    STUB("o_cut_buffer_read_mono");
}
void o_cut_buffer_read_stereo(char* file, float start_src, float start_dst, float dur,
                              float preserve, float mix) {
    STUB("o_cut_buffer_read_stereo");
}
void o_cut_buffer_render(int ch, float start, float dur, int samples) {
    STUB("o_cut_buffer_render");
}
void o_cut_buffer_write_mono(char* file, float start, float dur, int ch) {
    STUB("o_cut_buffer_write_mono");
}
void o_cut_buffer_write_stereo(char* file, float start, float dur) {
    STUB("o_cut_buffer_write_stereo");
}
void o_cut_enable(int i, float value) {
    STUB("o_cut_enable");
}
void o_cut_query_position(int i) {
    STUB("o_cut_query_position");
}
void o_cut_reset(void) {
    STUB("o_cut_reset");
}
void o_deinit(void) {
    STUB("o_deinit");
}
void o_free_engine(void) {
    STUB("o_free_engine");
}
const struct engine_command* o_get_commands(void) {
    STUB("o_get_commands");
    return NULL;
}
const char** o_get_engine_names(void) {
    STUB("o_get_engine_names");
    return NULL;
}
int o_get_num_commands(void) {
    STUB("o_get_num_commands");
    return 0;
}
int o_get_num_engines(void) {
    STUB("o_get_num_engines");
    return 0;
}
int o_get_num_polls(void) {
    STUB("o_get_num_polls");
    return 0;
}
const struct engine_poll* o_get_polls(void) {
    STUB("o_get_polls");
    return NULL;
}
void o_init(void) {
    STUB("o_init");
}
void o_lock_descriptors(void) {
    STUB("o_lock_descriptors");
}
void o_poll_start_cut_phase(void) {
    STUB("o_poll_start_cut_phase");
}
void o_poll_start_tape(void) {
    STUB("o_poll_start_tape");
}
void o_poll_start_vu(void) {
    STUB("o_poll_start_vu");
}
void o_poll_stop_cut_phase(void) {
    STUB("o_poll_stop_cut_phase");
}
void o_poll_stop_tape(void) {
    STUB("o_poll_stop_tape");
}
void o_poll_stop_vu(void) {
    STUB("o_poll_stop_vu");
}
void o_query_startup(void) {
    STUB("o_query_startup");
}
void o_request_engine_report(void) {
    STUB("o_request_engine_report");
}
void o_request_poll_value(int idx) {
    STUB("o_request_poll_value");
}
void o_restart_audio(void) {
    STUB("o_restart_audio");
}
void o_send_command(const char* name, lo_message msg) {
    STUB("o_send_command");
}
void o_set_audio_pitch_off(void) {
    STUB("o_set_audio_pitch_off");
}
void o_set_audio_pitch_on(void) {
    STUB("o_set_audio_pitch_on");
}
void o_set_comp_mix(float level) {
    STUB("o_set_comp_mix");
}
void o_set_comp_off(void) {
    STUB("o_set_comp_off");
}
void o_set_comp_on(void) {
    STUB("o_set_comp_on");
}
void o_set_comp_param(const char* name, float value) {
    STUB("o_set_comp_param");
}
void o_set_cut_param(const char* name, int voice, float value) {
    STUB("o_set_cut_param");
}
void o_set_cut_param_ii(const char* name, int voice, int value) {
    STUB("o_set_cut_param_ii");
}
void o_set_cut_param_iif(const char* name, int a, int b, float v) {
    STUB("o_set_cut_param_iif");
}
void o_set_level_adc(float level) {
    STUB("o_set_level_adc");
}
void o_set_level_adc_cut(float value) {
    STUB("o_set_level_adc_cut");
}
void o_set_level_cut(int index, float value) {
    STUB("o_set_level_cut");
}
void o_set_level_cut_cut(int src, int dest, float value) {
    STUB("o_set_level_cut_cut");
}
void o_set_level_cut_master(float value) {
    STUB("o_set_level_cut_master");
}
void o_set_level_cut_rev(float value) {
    STUB("o_set_level_cut_rev");
}
void o_set_level_dac(float level) {
    STUB("o_set_level_dac");
}
void o_set_level_ext(float level) {
    STUB("o_set_level_ext");
}
void o_set_level_ext_cut(float value) {
    STUB("o_set_level_ext_cut");
}
void o_set_level_ext_rev(float value) {
    STUB("o_set_level_ext_rev");
}
void o_set_level_input_cut(int src, int dst, float level) {
    STUB("o_set_level_input_cut");
}
void o_set_level_monitor(float level) {
    STUB("o_set_level_monitor");
}
void o_set_level_monitor_rev(float value) {
    STUB("o_set_level_monitor_rev");
}
void o_set_level_rev_dac(float value) {
    STUB("o_set_level_rev_dac");
}
void o_set_level_tape(float level) {
    STUB("o_set_level_tape");
}
void o_set_level_tape_cut(float value) {
    STUB("o_set_level_tape_cut");
}
void o_set_level_tape_rev(float value) {
    STUB("o_set_level_tape_rev");
}
void o_set_monitor_mix_mono(void) {
    STUB("o_set_monitor_mix_mono");
}
void o_set_monitor_mix_stereo(void) {
    STUB("o_set_monitor_mix_stereo");
}
void o_set_pan_cut(int index, float value) {
    STUB("o_set_pan_cut");
}
void o_set_poll_state(int idx, bool state) {
    STUB("o_set_poll_state");
}
void o_set_poll_time(int idx, float dt) {
    STUB("o_set_poll_time");
}
void o_set_rev_off(void) {
    STUB("o_set_rev_off");
}
void o_set_rev_on(void) {
    STUB("o_set_rev_on");
}
void o_set_rev_param(const char* name, float value) {
    STUB("o_set_rev_param");
}
void o_tape_play_loop(int enabled) {
    STUB("o_tape_play_loop");
}
void o_tape_play_open(char* file) {
    STUB("o_tape_play_open");
}
void o_tape_play_pause(int paused) {
    STUB("o_tape_play_pause");
}
void o_tape_play_start(void) {
    STUB("o_tape_play_start");
}
void o_tape_play_stop(void) {
    STUB("o_tape_play_stop");
}
void o_tape_rec_open(char* file) {
    STUB("o_tape_rec_open");
}
void o_tape_rec_pause(int paused) {
    STUB("o_tape_rec_pause");
}
void o_tape_rec_start(void) {
    STUB("o_tape_rec_start");
}
void o_tape_rec_stop(void) {
    STUB("o_tape_rec_stop");
}
void o_unlock_descriptors(void) {
    STUB("o_unlock_descriptors");
}

// --- osc.h
void osc_deinit(void) {
    STUB("osc_deinit");
}
void osc_init(void) {
    STUB("osc_init");
}
void osc_send(const char* host, const char* port, const char* path, lo_message msg) {
    STUB("osc_send");
}
void osc_send_crone(const char* path, lo_message msg) {
    STUB("osc_send_crone");
}

// --- screen_events.h
void screen_event_aa(int s) {
    STUB("screen_event_aa");
}
void screen_event_arc(double x, double y, double r, double a1, double a2) {
    STUB("screen_event_arc");
}
void screen_event_brightness(int b) {
    STUB("screen_event_brightness");
}
void screen_event_clear(void) {
    STUB("screen_event_clear");
}
void screen_event_close_path(void) {
    STUB("screen_event_close_path");
}
void screen_event_context_free(void* context) {
    STUB("screen_event_context_free");
}
void screen_event_context_get_current(void) {
    STUB("screen_event_context_get_current");
}
void screen_event_context_new(void* target) {
    STUB("screen_event_context_new");
}
void screen_event_context_set(void* context) {
    STUB("screen_event_context_set");
}
void screen_event_context_set_primary(void) {
    STUB("screen_event_context_set_primary");
}
void screen_event_contrast(int c) {
    STUB("screen_event_contrast");
}
void screen_event_current_point(void) {
    STUB("screen_event_current_point");
}
void screen_event_curve(double x1, double y1, double x2, double y2, double x3, double y3) {
    STUB("screen_event_curve");
}
void screen_event_curve_rel(double dx1, double dy1, double dx2, double dy2, double dx3,
                            double dy3) {
    STUB("screen_event_curve_rel");
}
void screen_event_display_png(const char* filename, double x, double y) {
    STUB("screen_event_display_png");
}
void screen_event_display_surface(void* surface, double x, double y) {
    STUB("screen_event_display_surface");
}
void screen_event_display_surface_region(void* surface, double left, double top, double width,
                                         double height, double x, double y) {
    STUB("screen_event_display_surface_region");
}
void screen_event_export_png(const char* s) {
    STUB("screen_event_export_png");
}
void screen_event_fill(void) {
    STUB("screen_event_fill");
}
void screen_event_font_face(int i) {
    STUB("screen_event_font_face");
}
void screen_event_font_size(double z) {
    STUB("screen_event_font_size");
}
void screen_event_gamma(double g) {
    STUB("screen_event_gamma");
}
void screen_event_invert(int i) {
    STUB("screen_event_invert");
}
void screen_event_level(int z) {
    STUB("screen_event_level");
}
void screen_event_line(double x, double y) {
    STUB("screen_event_line");
}
void screen_event_line_cap(const char* style) {
    STUB("screen_event_line_cap");
}
void screen_event_line_join(const char* style) {
    STUB("screen_event_line_join");
}
void screen_event_line_rel(double x, double y) {
    STUB("screen_event_line_rel");
}
void screen_event_line_width(double w) {
    STUB("screen_event_line_width");
}
void screen_event_miter_limit(double limit) {
    STUB("screen_event_miter_limit");
}
void screen_event_move(double x, double y) {
    STUB("screen_event_move");
}
void screen_event_move_rel(double x, double y) {
    STUB("screen_event_move_rel");
}
void screen_event_peek(int x, int y, int w, int h) {
    STUB("screen_event_peek");
}
void screen_event_poke(int x, int y, int w, int h, unsigned char* buf) {
    STUB("screen_event_poke");
}
void screen_event_rect(double x, double y, double w, double h) {
    STUB("screen_event_rect");
}
void screen_event_restore(void) {
    STUB("screen_event_restore");
}
void screen_event_rotate(double r) {
    STUB("screen_event_rotate");
}
void screen_event_save(void) {
    STUB("screen_event_save");
}
void screen_event_set_operator(int i) {
    STUB("screen_event_set_operator");
}
void screen_event_stroke(void) {
    STUB("screen_event_stroke");
}
void screen_event_surface_get_extents(void* surface) {
    STUB("screen_event_surface_get_extents");
}
void screen_event_text(const char* s) {
    STUB("screen_event_text");
}
void screen_event_text_center(const char* s) {
    STUB("screen_event_text_center");
}
void screen_event_text_extents(const char* s) {
    STUB("screen_event_text_extents");
}
void screen_event_text_right(const char* s) {
    STUB("screen_event_text_right");
}
void screen_event_text_trim(const char* s, double w) {
    STUB("screen_event_text_trim");
}
void screen_event_translate(double x, double y) {
    STUB("screen_event_translate");
}
void screen_event_update(void) {
    STUB("screen_event_update");
}
void screen_events_init(void) {
    STUB("screen_events_init");
}

// --- screen_results.h
void screen_results_deinit(void) {
    STUB("screen_results_deinit");
}
void screen_results_free(void) {
    STUB("screen_results_free");
}
void screen_results_init(void) {
    STUB("screen_results_init");
}
void screen_results_wait(void) {
    STUB("screen_results_wait");
}

// --- system_cmd.h
void system_cmd(char* cmd) {
    STUB("system_cmd");
}

// --- time_since.h
unsigned long int cpu_time_get_delta_ns(void) {
    STUB("cpu_time_get_delta_ns");
    return 0;
}
void cpu_time_start(void) {
    STUB("cpu_time_start");
}
unsigned long int wall_time_get_delta_ns(void) {
    STUB("wall_time_get_delta_ns");
    return 0;
}
void wall_time_start(void) {
    STUB("wall_time_start");
}

// --- clocks/clock_link.h
void clock_link_init(void) {
    STUB("clock_link_init");
}
uint64_t clock_link_number_of_peers(void) {
    STUB("clock_link_number_of_peers");
    return 0;
}
void clock_link_set_quantum(double quantum) {
    STUB("clock_link_set_quantum");
}
void clock_link_set_start_stop_sync(bool sync_enabled) {
    STUB("clock_link_set_start_stop_sync");
}
void clock_link_set_tempo(double tempo) {
    STUB("clock_link_set_tempo");
}
void clock_link_set_transport_start(void) {
    STUB("clock_link_set_transport_start");
}
void clock_link_set_transport_stop(void) {
    STUB("clock_link_set_transport_stop");
}
void clock_link_start(void) {
    STUB("clock_link_start");
}
