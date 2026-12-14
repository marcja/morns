/* Links against the cached Lua, liblo and libsndfile and exercises each:
 * runs a Lua chunk, round-trips an OSC message and a WAV file. Prints one
 * "ok" line per library; exits non-zero on any failure. */
#include <lauxlib.h>
#include <lo/lo.h>
#include <lua.h>
#include <lualib.h>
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

int main(int argc, char** argv) {
    const char* wav = argc > 1 ? argv[1] : "deps_link.wav";
    return check_lua() | check_liblo() | check_sndfile(wav);
}
