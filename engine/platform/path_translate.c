// The norns home path translator; see path_translate.h. Built into
// libmorns_interpose.dylib, so libc calls made here are never interposed.
#include "platform/path_translate.h"

#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <string.h>

// The single constant for the virtual home (ADR 0013).
static const char norns_home[] = "/home/we";
#define NORNS_HOME_LEN (sizeof norns_home - 1)

static char root[PATH_MAX];
static _Atomic size_t root_len; // 0: translation off

const char* morns_path_norns_home(void) {
    return norns_home;
}

int morns_path_set_root(const char* real_root) {
    if (!real_root) {
        atomic_store_explicit(&root_len, 0, memory_order_release);
        return 0;
    }
    size_t n = strlen(real_root);
    if (n == 0 || real_root[0] != '/') {
        errno = EINVAL;
        return -1;
    }
    while (n > 1 && real_root[n - 1] == '/')
        n--;
    if (n == 1) { // "/" would map every path back to the virtual home
        errno = EINVAL;
        return -1;
    }
    if (n >= sizeof root) {
        errno = ENAMETOOLONG;
        return -1;
    }
    atomic_store_explicit(&root_len, 0, memory_order_release);
    memcpy(root, real_root, n);
    root[n] = '\0';
    atomic_store_explicit(&root_len, n, memory_order_release);
    return 0;
}

const char* morns_path_root(void) {
    return atomic_load_explicit(&root_len, memory_order_acquire) ? root : NULL;
}

static int copy_unchanged(const char* path, char* out, size_t out_size) {
    size_t n = strlen(path);
    if (n >= out_size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(out, path, n + 1);
    return 0;
}

// Is path equal to prefix[0..len) or below it ("prefix/...")?
static int has_prefix(const char* path, const char* prefix, size_t len) {
    return strncmp(path, prefix, len) == 0 && (path[len] == '\0' || path[len] == '/');
}

int morns_path_translate(const char* path, char* out, size_t out_size) {
    size_t rlen = atomic_load_explicit(&root_len, memory_order_acquire);
    if (!rlen || !has_prefix(path, norns_home, NORNS_HOME_LEN))
        return copy_unchanged(path, out, out_size);
    if (rlen >= out_size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(out, root, rlen);
    size_t o = rlen; // out[0..rlen) is the root; never pop below it
    const char* p = path + NORNS_HOME_LEN;
    while (*p) {
        while (*p == '/')
            p++;
        const char* s = p;
        while (*p && *p != '/')
            p++;
        size_t n = (size_t)(p - s);
        if (n == 0 || (n == 1 && s[0] == '.'))
            continue;
        if (n == 2 && s[0] == '.' && s[1] == '.') {
            if (o == rlen) {
                errno = EACCES;
                return -1;
            }
            while (out[o - 1] != '/')
                o--;
            o--; // drop the slash
            continue;
        }
        if (o + 1 + n >= out_size) {
            errno = ENAMETOOLONG;
            return -1;
        }
        out[o++] = '/';
        memcpy(out + o, s, n);
        o += n;
    }
    out[o] = '\0';
    return 1;
}

int morns_path_reverse(const char* path, char* out, size_t out_size) {
    size_t rlen = atomic_load_explicit(&root_len, memory_order_acquire);
    if (!rlen || !has_prefix(path, root, rlen))
        return copy_unchanged(path, out, out_size);
    size_t rest = strlen(path + rlen);
    if (NORNS_HOME_LEN + rest >= out_size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(out, norns_home, NORNS_HOME_LEN);
    memcpy(out + NORNS_HOME_LEN, path + rlen, rest + 1);
    return 1;
}
