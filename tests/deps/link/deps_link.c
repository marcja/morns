/* Links against the cached Lua, liblo and libsndfile and exercises each:
 * runs a Lua chunk, round-trips an OSC message and a WAV file, reads the
 * .flac and .ogg fixtures (libsndfile's external codecs: FLAC, Ogg/Vorbis)
 * and round-trips Opus and MP3 written at run time. Prints one "ok" line per
 * check; exits non-zero on any failure. */
#include <lauxlib.h>
#include <lo/lo.h>
#include <lua.h>
#include <lualib.h>
#include <math.h>
#include <sndfile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int check_lua(void) {
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    if (luaL_dostring(L, "return string.format('%d', 6 * 7)") != LUA_OK)
        return 1;
    int ok = strcmp(lua_tostring(L, -1), "42") == 0;
    lua_close(L);
    printf("ok lua %s\n", LUA_RELEASE);
    return !ok;
}

static int check_liblo(void) {
    lo_message m = lo_message_new();
    lo_message_add_int32(m, 42);
    size_t n = 0;
    void* buf = lo_message_serialise(m, "/morns/test", NULL, &n);
    int ok = buf != NULL && n > 0;
    if (ok) {
        int res = 0;
        lo_message d = lo_message_deserialise(buf, n, &res);
        ok = d != NULL && lo_message_get_argc(d) == 1 && lo_message_get_argv(d)[0]->i == 42;
        if (d)
            lo_message_free(d);
    }
    free(buf);
    lo_message_free(m);
    char ver[32];
    lo_version(ver, sizeof ver, NULL, NULL, NULL, 0, NULL, NULL, NULL);
    printf("ok liblo %s\n", ver);
    return !ok;
}

static int check_sndfile(const char* path) {
    SF_INFO info = {.samplerate = 48000, .channels = 1, .format = SF_FORMAT_WAV | SF_FORMAT_PCM_16};
    SNDFILE* f = sf_open(path, SFM_WRITE, &info);
    if (!f)
        return 1;
    short out[64] = {0, 1000, -1000, 32767};
    sf_write_short(f, out, 64);
    sf_close(f);
    SF_INFO rinfo = {0};
    f = sf_open(path, SFM_READ, &rinfo);
    if (!f)
        return 1;
    short in[64];
    sf_count_t got = sf_read_short(f, in, 64);
    sf_close(f);
    int ok = got == 64 && rinfo.samplerate == 48000 && in[2] == -1000;
    printf("ok %s\n", sf_version_string());
    return !ok;
}

/* Opens <dir>/<name>, a 48000 Hz mono file of FIXTURE_FRAMES frames of a
 * 440 Hz sine at half scale, and reads every frame back. */
#define FIXTURE_FRAMES 4800
static int check_fixture(const char* dir, const char* name, int major) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    SF_INFO info = {0};
    SNDFILE* f = sf_open(path, SFM_READ, &info);
    if (!f) {
        fprintf(stderr, "deps_link.c:1: error: %s: %s\n", path, sf_strerror(NULL));
        return 1;
    }
    static float buf[FIXTURE_FRAMES + 64];
    sf_count_t got = sf_readf_float(f, buf, FIXTURE_FRAMES + 64);
    sf_close(f);
    float peak = 0;
    for (sf_count_t i = 0; i < got; i++)
        if (buf[i] > peak)
            peak = buf[i];
    int ok = (info.format & SF_FORMAT_TYPEMASK) == major && info.channels == 1 &&
             info.samplerate == 48000 && got == FIXTURE_FRAMES && peak > 0.4f && peak < 0.6f;
    if (!ok)
        fprintf(stderr,
                "deps_link.c:1: error: %s: format 0x%x, %d ch, %d Hz, %ld frames, peak %f\n", name,
                info.format, info.channels, info.samplerate, (long)got, peak);
    else
        printf("ok %s: %ld frames, peak %.2f\n", name, (long)got, peak);
    return !ok;
}

/* Write and read back a 1 s tone in the given format. */
static int check_roundtrip(const char* path, int format, const char* label) {
    SF_INFO info = {.samplerate = 48000, .channels = 1, .format = format};
    SNDFILE* f = sf_open(path, SFM_WRITE, &info);
    if (!f) {
        fprintf(stderr, "deps_link.c:1: error: %s write: %s\n", label, sf_strerror(NULL));
        return 1;
    }
    static float out[48000];
    for (int i = 0; i < 48000; i++)
        out[i] = 0.5f * sinf(6.2831853f * 440.0f * (float)i / 48000.0f);
    sf_writef_float(f, out, 48000);
    sf_close(f);
    SF_INFO rinfo = {0};
    f = sf_open(path, SFM_READ, &rinfo);
    if (!f) {
        fprintf(stderr, "deps_link.c:1: error: %s read: %s\n", label, sf_strerror(NULL));
        return 1;
    }
    static float in[48000];
    sf_count_t got = sf_readf_float(f, in, 48000);
    sf_close(f);
    float peak = 0;
    for (sf_count_t i = 0; i < got; i++)
        if (in[i] > peak)
            peak = in[i];
    int ok = got >= 40000 && peak > 0.3f;
    if (!ok)
        fprintf(stderr, "deps_link.c:1: error: %s: %ld frames, peak %f\n", label, (long)got, peak);
    else
        printf("ok %s round trip: %ld frames\n", label, (long)got);
    return !ok;
}

int main(int argc, char** argv) {
    const char* wav = argc > 1 ? argv[1] : "deps_link.wav";
    const char* fixtures = argc > 2 ? argv[2] : ".";
    char opus[1024], mp3[1024];
    snprintf(opus, sizeof opus, "%s.opus", wav);
    snprintf(mp3, sizeof mp3, "%s.mp3", wav);
    return check_lua() | check_liblo() | check_sndfile(wav) |
           check_fixture(fixtures, "tone.flac", SF_FORMAT_FLAC) |
           check_fixture(fixtures, "tone.ogg", SF_FORMAT_OGG) |
           check_roundtrip(opus, SF_FORMAT_OGG | SF_FORMAT_OPUS, "ogg/opus") |
           check_roundtrip(mp3, SF_FORMAT_MPEG | SF_FORMAT_MPEG_LAYER_III, "mp3");
}
