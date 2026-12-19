// libc interposer for the virtual norns home (ticket #115, ADR 0023).
//
// libmorns_interpose.dylib carries a __DATA,__interpose section, which dyld
// applies to every other image in the process (morns-engine and the libraries
// it loads). The executable links the dylib at build time: dyld only honours
// interposers in loaded dylibs, and DYLD_INSERT_LIBRARIES is stripped by the
// hardened runtime and would leak to children. Calls made inside this dylib
// are not interposed, so the wrappers call the real functions by name.
//
// Paths go through morns_path_translate(); realpath and glob results are
// reverse-translated. getenv("HOME") returns the virtual home in-process only:
// the environ keeps HOME=<real root> for children. popen, system and
// posix_spawn are deliberately not interposed: children see real paths, and
// their command strings are rewritten by the shell layer (#116).
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "platform/path_translate.h"

// Points *path at its translation in buf (PATH_MAX bytes). NULL stays NULL,
// so libc reports it as usual. Returns -1 with errno set on failure.
static int tr(const char** path, char* buf) {
    if (!*path)
        return 0;
    if (morns_path_translate(*path, buf, PATH_MAX) < 0)
        return -1;
    *path = buf;
    return 0;
}

static int m_open(const char* path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return open(path, flags, mode);
}

static int m_openat(int fd, const char* path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return openat(fd, path, flags, mode);
}

static FILE* m_fopen(const char* restrict path, const char* restrict mode) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return NULL;
    return fopen(path, mode);
}

static FILE* m_freopen(const char* restrict path, const char* restrict mode,
                       FILE* restrict stream) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return NULL;
    return freopen(path, mode, stream);
}

static int m_stat(const char* restrict path, struct stat* restrict st) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return stat(path, st);
}

static int m_lstat(const char* restrict path, struct stat* restrict st) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return lstat(path, st);
}

static int m_fstatat(int fd, const char* path, struct stat* st, int flag) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return fstatat(fd, path, st, flag);
}

static int m_access(const char* path, int mode) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return access(path, mode);
}

static DIR* m_opendir(const char* path) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return NULL;
    return opendir(path);
}

static int m_mkdir(const char* path, mode_t mode) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return mkdir(path, mode);
}

static int m_rmdir(const char* path) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return rmdir(path);
}

static int m_rename(const char* from, const char* to) {
    char f[PATH_MAX];
    if (tr(&from, f))
        return -1;
    char t[PATH_MAX];
    if (tr(&to, t))
        return -1;
    return rename(from, to);
}

static int m_unlink(const char* path) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return unlink(path);
}

// Lua's os.remove calls remove(), which libc may resolve without going
// through the interposed unlink/rmdir.
static int m_remove(const char* path) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return remove(path);
}

static char* m_realpath(const char* restrict path, char* restrict resolved) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return NULL;
    char real[PATH_MAX];
    if (!realpath(path, real))
        return NULL;
    char virt[PATH_MAX];
    if (morns_path_reverse(real, virt, sizeof virt) < 0)
        return NULL;
    if (resolved) {
        memcpy(resolved, virt, strlen(virt) + 1); // virt fits PATH_MAX
        return resolved;
    }
    return strdup(virt);
}

static int m_glob(const char* restrict pattern, int flags, int (*errfunc)(const char*, int),
                  glob_t* restrict g) {
    char t[PATH_MAX];
    // A pattern that climbs out of the virtual home stays untranslated: it
    // names nothing on macOS, so glob reports GLOB_NOMATCH and fills g.
    (void)tr(&pattern, t);
    size_t before = (flags & GLOB_APPEND) ? g->gl_pathc : 0;
    int rc = glob(pattern, flags, errfunc, g);
    if (rc != 0 && rc != GLOB_NOMATCH)
        return rc;
    size_t offs = (flags & GLOB_DOOFFS) ? g->gl_offs : 0;
    for (size_t i = offs + before; i < offs + g->gl_pathc; i++) {
        char* e = g->gl_pathv[i];
        char virt[PATH_MAX];
        if (!e || morns_path_reverse(e, virt, sizeof virt) != 1)
            continue;
        char* v = strdup(virt);
        if (!v) // keep the real path rather than fail the whole glob
            continue;
        g->gl_pathv[i] = v; // globfree frees each entry
        free(e);
    }
    return rc;
}

static void* m_dlopen(const char* path, int mode) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return NULL;
    return dlopen(path, mode);
}

static char* m_getenv(const char* name) {
    if (name && strcmp(name, "HOME") == 0 && morns_path_root())
        return (char*)morns_path_norns_home();
    return getenv(name);
}

#define INTERPOSE(replacement, original)                                                           \
    {(const void*)(unsigned long)&replacement, (const void*)(unsigned long)&original}

__attribute__((used)) static const struct {
    const void* replacement;
    const void* original;
} morns_interposers[] __attribute__((section("__DATA,__interpose"))) = {
    INTERPOSE(m_open, open),       INTERPOSE(m_openat, openat), INTERPOSE(m_fopen, fopen),
    INTERPOSE(m_freopen, freopen), INTERPOSE(m_stat, stat),     INTERPOSE(m_lstat, lstat),
    INTERPOSE(m_fstatat, fstatat), INTERPOSE(m_access, access), INTERPOSE(m_opendir, opendir),
    INTERPOSE(m_mkdir, mkdir),     INTERPOSE(m_rmdir, rmdir),   INTERPOSE(m_rename, rename),
    INTERPOSE(m_unlink, unlink),   INTERPOSE(m_remove, remove), INTERPOSE(m_realpath, realpath),
    INTERPOSE(m_glob, glob),       INTERPOSE(m_dlopen, dlopen), INTERPOSE(m_getenv, getenv),
};
