// The norns home path translator; see path_translate.h. Built into
// libmorns_interpose.dylib, so libc calls made here are never interposed.
#include "platform/path_translate.h"

#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>

// The single constant for the virtual home (ADR 0013).
static const char norns_home[] = "/home/we";
#define NORNS_HOME_LEN (sizeof norns_home - 1)

// Write-once root: state goes 0 (unset) -> 1 (being written) -> 2 (set).
static char root[PATH_MAX];
static size_t root_len;
static _Atomic int root_state;

const char* morns_path_norns_home(void) {
    return norns_home;
}

int morns_path_set_root(const char* real_root) {
    if (!real_root || real_root[0] != '/') {
        errno = EINVAL;
        return -1;
    }
    size_t n = strlen(real_root);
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
    int expected = 0;
    if (!atomic_compare_exchange_strong(&root_state, &expected, 1)) {
        // Already set (or being set): only the same root is accepted.
        while (atomic_load_explicit(&root_state, memory_order_acquire) != 2) {
        }
        if (root_len == n && memcmp(root, real_root, n) == 0)
            return 0;
        errno = EBUSY;
        return -1;
    }
    memcpy(root, real_root, n);
    root[n] = '\0';
    root_len = n;
    atomic_store_explicit(&root_state, 2, memory_order_release);
    return 0;
}

const char* morns_path_root(void) {
    return atomic_load_explicit(&root_state, memory_order_acquire) == 2 ? root : NULL;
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
static bool has_prefix(const char* path, const char* prefix, size_t len) {
    return strncmp(path, prefix, len) == 0 && (path[len] == '\0' || path[len] == '/');
}

// Next component of *p: sets *s and returns its length (0 at the end).
// Empty and "." components are skipped.
static size_t next_component(const char** p, const char** s) {
    for (;;) {
        while (**p == '/')
            (*p)++;
        *s = *p;
        while (**p && **p != '/')
            (*p)++;
        size_t n = (size_t)(*p - *s);
        if (n != 1 || (*s)[0] != '.')
            return n;
    }
}

static bool is_dotdot(const char* s, size_t n) {
    return n == 2 && s[0] == '.' && s[1] == '.';
}

// Lexical normalization of an absolute path into buf (at least
// strlen(path) + 2 bytes): no empty, "." or ".." components.
static void normalize(const char* path, char* buf) {
    size_t o = 0;
    const char* p = path;
    const char* s;
    size_t n;
    while ((n = next_component(&p, &s)) > 0) {
        if (is_dotdot(s, n)) {
            while (o > 0 && buf[o - 1] != '/')
                o--;
            if (o > 0)
                o--;
            continue;
        }
        buf[o++] = '/';
        memcpy(buf + o, s, n);
        o += n;
    }
    if (o == 0)
        buf[o++] = '/';
    buf[o] = '\0';
}

// Do the path's leading components, before any "..", name the virtual home?
static bool starts_in_home(const char* path) {
    const char* p = path;
    const char* s;
    size_t n = next_component(&p, &s);
    if (n != 4 || memcmp(s, "home", 4) != 0)
        return false;
    n = next_component(&p, &s);
    return n == 2 && memcmp(s, "we", 2) == 0;
}

int morns_path_translate(const char* path, char* out, size_t out_size) {
    if (atomic_load_explicit(&root_state, memory_order_acquire) != 2 || path[0] != '/')
        return copy_unchanged(path, out, out_size);
    size_t len = strlen(path);
    if (len >= PATH_MAX) // too long for the kernel either way
        return copy_unchanged(path, out, out_size);
    char norm[PATH_MAX + 1];
    normalize(path, norm);
    if (!has_prefix(norm, norns_home, NORNS_HOME_LEN)) {
        if (starts_in_home(path)) {
            errno = EACCES; // ".." climbed out of the virtual home
            return -1;
        }
        return copy_unchanged(path, out, out_size);
    }
    const char* rest = norm + NORNS_HOME_LEN;
    size_t rest_len = strlen(rest);
    if (root_len + rest_len >= out_size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(out, root, root_len);
    memcpy(out + root_len, rest, rest_len + 1);
    return 1;
}

int morns_path_reverse(const char* path, char* out, size_t out_size) {
    if (atomic_load_explicit(&root_state, memory_order_acquire) != 2 ||
        !has_prefix(path, root, root_len))
        return copy_unchanged(path, out, out_size);
    size_t rest = strlen(path + root_len);
    if (NORNS_HOME_LEN + rest >= out_size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(out, norns_home, NORNS_HOME_LEN);
    memcpy(out + NORNS_HOME_LEN, path + root_len, rest + 1);
    return 1;
}
