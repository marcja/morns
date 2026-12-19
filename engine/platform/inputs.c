// engine/platform/inputs.c: the morns-inputs/1 parser and validator; see
// inputs.h. The rules and their order are drive.py's load() one for one
// (tools/reference-norns/drive.py), plus the M1 rule that sample_rate is
// 48000, so a file frame is a sample-counter frame. A small JSON reader
// (RFC 8259) builds a tree that the validator walks.
#include "platform/inputs.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FORMAT "morns-inputs/1"
// Frames and durations above 2^53 are refused (exit 2): they would overflow
// init_frame + frame in the int64 counter arithmetic (drive.py has no limit).
#define MAX_FRAME ((int64_t)1 << 53)

// --- JSON tree

enum jtype { J_NULL, J_BOOL, J_INT, J_FLOAT, J_STR, J_ARR, J_OBJ };

struct jv {
    enum jtype t;
    int64_t i; // J_BOOL (0/1), J_INT (saturated when big)
    bool big;  // J_INT outside int64
    char* s;   // J_STR
    size_t n;  // J_ARR, J_OBJ: item count
    struct jv* items;
    char** keys; // J_OBJ
};

static void jv_free(struct jv* v) {
    if (!v)
        return;
    free(v->s);
    for (size_t k = 0; k < v->n; k++) {
        jv_free(&v->items[k]);
        if (v->keys)
            free(v->keys[k]);
    }
    free(v->items);
    free(v->keys);
}

struct reader {
    const char* p;
    const char* end;
    int depth;
    const char* fail; // first syntax error, or NULL
};

static void skip_ws(struct reader* r) {
    while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r'))
        r->p++;
}

static bool syntax(struct reader* r, const char* what) {
    if (!r->fail)
        r->fail = what;
    return false;
}

static bool put_byte(char** buf, size_t* len, size_t* cap, unsigned char ch) {
    if (*len + 2 > *cap) {
        size_t ncap = *cap ? *cap * 2 : 32;
        char* nb = realloc(*buf, ncap);
        if (!nb)
            return false;
        *buf = nb;
        *cap = ncap;
    }
    (*buf)[(*len)++] = (char)ch;
    (*buf)[*len] = '\0';
    return true;
}

static bool put_utf8(char** buf, size_t* len, size_t* cap, uint32_t c) {
    if (c < 0x80)
        return put_byte(buf, len, cap, (unsigned char)c);
    if (c < 0x800)
        return put_byte(buf, len, cap, (unsigned char)(0xC0 | (c >> 6))) &&
               put_byte(buf, len, cap, (unsigned char)(0x80 | (c & 0x3F)));
    if (c < 0x10000)
        return put_byte(buf, len, cap, (unsigned char)(0xE0 | (c >> 12))) &&
               put_byte(buf, len, cap, (unsigned char)(0x80 | ((c >> 6) & 0x3F))) &&
               put_byte(buf, len, cap, (unsigned char)(0x80 | (c & 0x3F)));
    return put_byte(buf, len, cap, (unsigned char)(0xF0 | (c >> 18))) &&
           put_byte(buf, len, cap, (unsigned char)(0x80 | ((c >> 12) & 0x3F))) &&
           put_byte(buf, len, cap, (unsigned char)(0x80 | ((c >> 6) & 0x3F))) &&
           put_byte(buf, len, cap, (unsigned char)(0x80 | (c & 0x3F)));
}

static bool hex4(struct reader* r, uint32_t* out) {
    if (r->end - r->p < 4)
        return false;
    uint32_t c = 0;
    for (int k = 0; k < 4; k++) {
        char h = *r->p++;
        c <<= 4;
        if (h >= '0' && h <= '9')
            c |= (uint32_t)(h - '0');
        else if (h >= 'a' && h <= 'f')
            c |= (uint32_t)(h - 'a' + 10);
        else if (h >= 'A' && h <= 'F')
            c |= (uint32_t)(h - 'A' + 10);
        else
            return false;
    }
    *out = c;
    return true;
}

// At the opening quote. Bytes >= 0x80 are copied as they are.
static bool read_string(struct reader* r, char** out) {
    char* buf = NULL;
    size_t len = 0, cap = 0;
    r->p++;
    if (!put_byte(&buf, &len, &cap, 'x')) // an empty string still gets a buffer
        return syntax(r, "out of memory");
    len = 0;
    buf[0] = '\0';
    for (;;) {
        if (r->p >= r->end) {
            free(buf);
            return syntax(r, "unterminated string");
        }
        unsigned char ch = (unsigned char)*r->p++;
        uint32_t c = ch;
        if (ch == '"')
            break;
        if (ch < 0x20) {
            free(buf);
            return syntax(r, "control character in string");
        }
        if (ch == '\\') {
            if (r->p >= r->end) {
                free(buf);
                return syntax(r, "unterminated string");
            }
            char e = *r->p++;
            switch (e) {
            case '"':
            case '\\':
            case '/':
                c = (uint32_t)e;
                break;
            case 'b':
                c = '\b';
                break;
            case 'f':
                c = '\f';
                break;
            case 'n':
                c = '\n';
                break;
            case 'r':
                c = '\r';
                break;
            case 't':
                c = '\t';
                break;
            case 'u': {
                uint32_t lo;
                if (!hex4(r, &c)) {
                    free(buf);
                    return syntax(r, "bad \\u escape");
                }
                if (c >= 0xD800 && c < 0xDC00 && r->end - r->p >= 6 && r->p[0] == '\\' &&
                    r->p[1] == 'u') {
                    const char* save = r->p;
                    r->p += 2;
                    if (hex4(r, &lo) && lo >= 0xDC00 && lo < 0xE000)
                        c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                    else
                        r->p = save;
                }
                // Strings are NUL-terminated here; drive.py never accepts a
                // NUL in a key, type or format either.
                if (c == 0) {
                    free(buf);
                    return syntax(r, "\\u0000 in a string");
                }
                break;
            }
            default:
                free(buf);
                return syntax(r, "bad escape in string");
            }
            if (!put_utf8(&buf, &len, &cap, c)) {
                free(buf);
                return syntax(r, "out of memory");
            }
            continue;
        }
        if (!put_byte(&buf, &len, &cap, ch)) {
            free(buf);
            return syntax(r, "out of memory");
        }
    }
    *out = buf;
    return true;
}

static bool read_number(struct reader* r, struct jv* v) {
    const char* s = r->p;
    bool neg = false, frac = false;
    if (r->p < r->end && *r->p == '-') {
        neg = true;
        r->p++;
    }
    if (r->p >= r->end || *r->p < '0' || *r->p > '9')
        return syntax(r, neg ? "bad number" : "unexpected character");
    if (*r->p == '0')
        r->p++;
    else
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9')
            r->p++;
    const char* int_end = r->p;
    if (r->p < r->end && *r->p == '.') {
        frac = true;
        r->p++;
        if (r->p >= r->end || *r->p < '0' || *r->p > '9')
            return syntax(r, "bad number");
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9')
            r->p++;
    }
    if (r->p < r->end && (*r->p == 'e' || *r->p == 'E')) {
        frac = true;
        r->p++;
        if (r->p < r->end && (*r->p == '+' || *r->p == '-'))
            r->p++;
        if (r->p >= r->end || *r->p < '0' || *r->p > '9')
            return syntax(r, "bad number");
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9')
            r->p++;
    }
    if (frac) {
        v->t = J_FLOAT;
        return true;
    }
    v->t = J_INT;
    uint64_t mag = 0;
    for (const char* d = s + neg; d < int_end; d++) {
        if (mag > (UINT64_MAX - 9) / 10) {
            v->big = true;
            break;
        }
        mag = mag * 10 + (uint64_t)(*d - '0');
    }
    if (!v->big && mag > (uint64_t)INT64_MAX + (neg ? 1u : 0u))
        v->big = true;
    if (v->big)
        v->i = neg ? INT64_MIN : INT64_MAX;
    else
        v->i = neg ? (int64_t)(0 - mag) : (int64_t)mag;
    return true;
}

static bool lit(struct reader* r, const char* word) {
    size_t n = strlen(word);
    if ((size_t)(r->end - r->p) < n || memcmp(r->p, word, n) != 0)
        return syntax(r, "unexpected character");
    r->p += n;
    return true;
}

static bool read_value(struct reader* r, struct jv* v);

static bool grow(struct jv* v, size_t* cap, bool keys) {
    if (v->n < *cap)
        return true;
    size_t ncap = *cap ? *cap * 2 : 8;
    struct jv* ni = realloc(v->items, ncap * sizeof *ni);
    if (!ni)
        return false;
    v->items = ni;
    if (keys) {
        char** nk = realloc(v->keys, ncap * sizeof *nk);
        if (!nk)
            return false;
        v->keys = nk;
    }
    *cap = ncap;
    return true;
}

static bool read_container(struct reader* r, struct jv* v, bool obj) {
    if (++r->depth > 64)
        return syntax(r, "nested too deeply");
    v->t = obj ? J_OBJ : J_ARR;
    size_t cap = 0;
    r->p++;
    skip_ws(r);
    if (r->p < r->end && *r->p == (obj ? '}' : ']')) {
        r->p++;
        r->depth--;
        return true;
    }
    for (;;) {
        skip_ws(r);
        if (!grow(v, &cap, obj))
            return syntax(r, "out of memory");
        struct jv* item = &v->items[v->n];
        memset(item, 0, sizeof *item);
        if (obj) {
            v->keys[v->n] = NULL;
            if (r->p >= r->end || *r->p != '"')
                return syntax(r, "expected a string key");
            if (!read_string(r, &v->keys[v->n]))
                return false;
            v->n++;
            skip_ws(r);
            if (r->p >= r->end || *r->p != ':')
                return syntax(r, "expected ':'");
            r->p++;
            skip_ws(r);
            if (!read_value(r, item))
                return false;
        } else {
            v->n++;
            if (!read_value(r, item))
                return false;
        }
        skip_ws(r);
        if (r->p < r->end && *r->p == ',') {
            r->p++;
            continue;
        }
        if (r->p < r->end && *r->p == (obj ? '}' : ']')) {
            r->p++;
            r->depth--;
            return true;
        }
        return syntax(r, obj ? "expected ',' or '}'" : "expected ',' or ']'");
    }
}

static bool read_value(struct reader* r, struct jv* v) {
    skip_ws(r);
    if (r->p >= r->end)
        return syntax(r, "unexpected end of input");
    switch (*r->p) {
    case '{':
        return read_container(r, v, true);
    case '[':
        return read_container(r, v, false);
    case '"':
        v->t = J_STR;
        return read_string(r, &v->s);
    case 't':
        v->t = J_BOOL;
        v->i = 1;
        return lit(r, "true");
    case 'f':
        v->t = J_BOOL;
        return lit(r, "false");
    case 'n':
        v->t = J_NULL;
        return lit(r, "null");
    default:
        return read_number(r, v);
    }
}

// The value for key in an object (the last one, as Python's json keeps), or NULL.
static const struct jv* get(const struct jv* obj, const char* key) {
    for (size_t k = obj->n; k-- > 0;)
        if (strcmp(obj->keys[k], key) == 0)
            return &obj->items[k];
    return NULL;
}

// --- validation (drive.py load())

static int fail(char* err, size_t errlen, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = snprintf(err, errlen, "input: ");
    if (n > 0 && (size_t)n < errlen)
        vsnprintf(err + n, errlen - (size_t)n, fmt, ap);
    va_end(ap);
    return -1;
}

static int cmp_str(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

// Keys of obj not in allowed (NULL-terminated), sorted and quoted, as
// "'a', 'b'" into buf. Returns how many there were.
static int unknown_keys(const struct jv* obj, const char* const* allowed, char* buf, size_t len) {
    const char** odd = calloc(obj->n ? obj->n : 1, sizeof *odd);
    size_t m = 0;
    if (!odd)
        return 0;
    for (size_t k = 0; k < obj->n; k++) {
        bool ok = false, dup = false;
        for (const char* const* a = allowed; *a; a++)
            ok = ok || strcmp(*a, obj->keys[k]) == 0;
        for (size_t j = 0; j < m; j++)
            dup = dup || strcmp(odd[j], obj->keys[k]) == 0;
        if (!ok && !dup)
            odd[m++] = obj->keys[k];
    }
    qsort(odd, m, sizeof *odd, cmp_str);
    buf[0] = '\0';
    size_t used = 0;
    for (size_t j = 0; j < m && used < len; j++) {
        int n = snprintf(buf + used, len - used, "%s'%s'", j ? ", " : "", odd[j]);
        if (n < 0)
            break;
        used += (size_t)n;
    }
    free(odd);
    return (int)m;
}

// drive.py _int(): an integer (not a bool) in [lo, hi].
static bool int_in(const struct jv* v, int64_t lo, int64_t hi, int64_t* out) {
    if (!v || v->t != J_INT || v->big || v->i < lo || v->i > hi)
        return false;
    if (out)
        *out = v->i;
    return true;
}

static bool small(const struct jv* v, int lo, int hi, int* out) {
    int64_t x;
    if (!int_in(v, lo, hi, &x))
        return false;
    *out = (int)x;
    return true;
}

static int validate(const struct jv* doc, struct morns_inputs* in, char* err, size_t errlen) {
    static const char* const top_keys[] = {"format", "sample_rate", "duration_frames", "events",
                                           NULL};
    static const char* const enc_keys[] = {"frame", "type", "n", "d", NULL};
    static const char* const key_keys[] = {"frame", "type", "n", "z", NULL};
    static const char* const midi_keys[] = {"frame", "type", "data", NULL};
    static const char* const grid_keys[] = {"frame", "type", "x", "y", "z", NULL};
    static const char* const screen_keys[] = {"frame", "type", NULL};
    char names[512];

    const struct jv* format = doc->t == J_OBJ ? get(doc, "format") : NULL;
    if (!format || format->t != J_STR || strcmp(format->s, FORMAT) != 0)
        return fail(err, errlen, "'format' must be '%s'", FORMAT);
    if (unknown_keys(doc, top_keys, names, sizeof names))
        return fail(err, errlen, "unknown top-level key(s): %s", names);
    // Python's isinstance(True, int) holds, so drive.py takes a bool here.
    const struct jv* rate = get(doc, "sample_rate");
    int64_t sample_rate = 48000;
    if (rate) {
        if ((rate->t != J_INT && rate->t != J_BOOL) || rate->big || rate->i <= 0)
            return fail(err, errlen, "bad sample_rate");
        sample_rate = rate->i;
    }
    if (sample_rate != 48000)
        return fail(err, errlen, "sample_rate must be 48000 in M1 (got %lld)",
                    (long long)sample_rate);
    const struct jv* events = get(doc, "events");
    if (!events || events->t != J_ARR)
        return fail(err, errlen, "'events' must be an array");

    in->sample_rate = (int)sample_rate;
    in->count = events->n;
    in->events = calloc(events->n ? events->n : 1, sizeof *in->events);
    if (!in->events)
        return fail(err, errlen, "out of memory");
    int64_t last = 0;
    for (size_t k = 0; k < events->n; k++) {
        const struct jv* e = &events->items[k];
        struct morns_input_event* out = &in->events[k];
        if (e->t != J_OBJ)
            return fail(err, errlen, "events[%zu] is not an object", k);
        int64_t fr;
        if (!int_in(get(e, "frame"), 0, INT64_MAX, &fr))
            return fail(err, errlen, "events[%zu].frame must be an integer >= 0", k);
        if (fr > MAX_FRAME)
            return fail(err, errlen, "events[%zu].frame must be <= 2^53", k);
        if (fr < last)
            return fail(err, errlen, "events[%zu].frame goes backwards", k);
        last = fr;
        out->frame = fr;
        const struct jv* type = get(e, "type");
        const char* t = type && type->t == J_STR ? type->s : NULL;
        const char* const* allowed = NULL;
        if (t && strcmp(t, "enc") == 0)
            allowed = enc_keys, out->type = MORNS_INPUT_ENC;
        else if (t && strcmp(t, "key") == 0)
            allowed = key_keys, out->type = MORNS_INPUT_KEY;
        else if (t && strcmp(t, "midi") == 0)
            allowed = midi_keys, out->type = MORNS_INPUT_MIDI;
        else if (t && strcmp(t, "grid") == 0)
            allowed = grid_keys, out->type = MORNS_INPUT_GRID;
        else if (t && strcmp(t, "screen") == 0)
            allowed = screen_keys, out->type = MORNS_INPUT_SCREEN;
        else if (t)
            return fail(err, errlen, "events[%zu] has unknown type '%s'", k, t);
        else
            return fail(err, errlen, "events[%zu] has unknown type (not a string)", k);
        if (unknown_keys(e, allowed, names, sizeof names))
            return fail(err, errlen, "events[%zu] (%s) has unknown field(s): %s", k, t, names);
        bool ok = true;
        switch (out->type) {
        case MORNS_INPUT_ENC:
            ok = small(get(e, "n"), 1, 3, &out->n) &&
                 small(get(e, "d"), -(1 << 20), 1 << 20, &out->v);
            break;
        case MORNS_INPUT_KEY:
            ok = small(get(e, "n"), 1, 3, &out->n) && small(get(e, "z"), 0, 1, &out->v);
            break;
        case MORNS_INPUT_MIDI: {
            const struct jv* d = get(e, "data");
            ok = d && d->t == J_ARR && d->n >= 1 && d->n <= 3;
            for (size_t b = 0; ok && b < d->n; b++) {
                int byte;
                ok = small(&d->items[b], 0, 255, &byte);
                out->data[b] = (uint8_t)byte;
            }
            if (ok)
                out->nbytes = (int)d->n;
            break;
        }
        case MORNS_INPUT_GRID:
            ok = small(get(e, "x"), 1, 256, &out->x) && small(get(e, "y"), 1, 256, &out->y) &&
                 small(get(e, "z"), 0, 1, &out->z);
            break;
        case MORNS_INPUT_SCREEN:
            break;
        }
        if (!ok)
            return fail(err, errlen, "events[%zu] (%s) has bad fields", k, t);
    }
    const struct jv* dur = get(doc, "duration_frames");
    in->duration_frames = last + sample_rate;
    if (dur) {
        if ((dur->t != J_INT && dur->t != J_BOOL) || dur->big || dur->i < last)
            return fail(err, errlen, "duration_frames must be an integer >= the last event frame");
        if (dur->i > MAX_FRAME)
            return fail(err, errlen, "duration_frames must be <= 2^53");
        in->duration_frames = dur->i;
    }
    return 0;
}

int morns_inputs_parse(const char* text, size_t len, struct morns_inputs* in, char* err,
                       size_t errlen) {
    memset(in, 0, sizeof *in);
    struct reader r = {text, text + len, 0, NULL};
    struct jv doc;
    memset(&doc, 0, sizeof doc);
    bool ok = read_value(&r, &doc);
    if (ok) {
        skip_ws(&r);
        if (r.p != r.end)
            ok = syntax(&r, "extra data after the document");
    }
    int rc;
    if (!ok)
        rc = fail(err, errlen, "not valid JSON: %s at byte %zu", r.fail ? r.fail : "error",
                  (size_t)(r.p - text));
    else
        rc = validate(&doc, in, err, errlen);
    jv_free(&doc);
    if (rc)
        morns_inputs_free(in);
    return rc;
}

int morns_inputs_load(const char* path, struct morns_inputs* in, char* err, size_t errlen) {
    memset(in, 0, sizeof *in);
    FILE* f = fopen(path, "rb");
    if (!f)
        return fail(err, errlen, "cannot read %s: %s", path, strerror(errno));
    char* buf = NULL;
    size_t len = 0, cap = 0, n;
    do {
        if (len + 4096 > cap) {
            cap = cap ? cap * 2 : 8192;
            char* nb = realloc(buf, cap);
            if (!nb) {
                free(buf);
                fclose(f);
                return fail(err, errlen, "out of memory reading %s", path);
            }
            buf = nb;
        }
        n = fread(buf + len, 1, cap - len, f);
        len += n;
    } while (n > 0);
    bool read_err = ferror(f);
    fclose(f);
    if (read_err) {
        free(buf);
        return fail(err, errlen, "cannot read %s", path);
    }
    int rc = morns_inputs_parse(buf, len, in, err, errlen);
    free(buf);
    return rc;
}

void morns_inputs_free(struct morns_inputs* in) {
    free(in->events);
    in->events = NULL;
    in->count = 0;
}
