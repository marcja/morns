// libc interposer for the virtual norns home (ticket #115, ADR 0023).
//
// libmorns_interpose.dylib carries a __DATA,__interpose section, which dyld
// applies to every other image in the process (morns-engine and the libraries
// it loads). The executable links the dylib at build time: dyld only honours
// interposers in loaded dylibs, and DYLD_INSERT_LIBRARIES is stripped by the
// hardened runtime and would leak to children. Calls made inside this dylib
// are not interposed, so the wrappers call the real functions by name.
//
// Paths go through morns_path_translate(). Results (realpath, readlink, glob)
// are reverse-translated, and getenv("HOME") returns the virtual home, only
// when the caller is in the main executable (Lua and matron): other images
// keep seeing real paths. The environ keeps HOME=<real root> for children.
// The full list of covered and uncovered calls is in path_translate.h.
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "platform/path_translate.h"

// The other libc symbols for the same functions: arm64 code built with
// _DARWIN_C_SOURCE-style flags imports fopen$DARWIN_EXTSN (libsndfile does),
// and older code imports the plain realpath (the header picks the EXTSN one).
FILE* fopen_extsn(const char* restrict, const char* restrict) __asm("_fopen$DARWIN_EXTSN");
char* realpath_plain(const char* restrict, char* restrict) __asm("_realpath");

// --- caller check

// The main executable's address range, from its segments (computed once).
// A range check instead of dladdr() keeps getenv free of dyld's locks.
static _Atomic uintptr_t main_lo, main_hi;

static void main_range(uintptr_t* lo, uintptr_t* hi) {
    *hi = atomic_load_explicit(&main_hi, memory_order_acquire);
    if (*hi) {
        *lo = atomic_load_explicit(&main_lo, memory_order_relaxed);
        return;
    }
    const struct mach_header_64* h = (const struct mach_header_64*)_dyld_get_image_header(0);
    intptr_t slide = _dyld_get_image_vmaddr_slide(0);
    uintptr_t l = UINTPTR_MAX, u = 0;
    const struct load_command* lc = (const struct load_command*)(h + 1);
    for (uint32_t i = 0; i < h->ncmds; i++) {
        if (lc->cmd == LC_SEGMENT_64) {
            const struct segment_command_64* sg = (const struct segment_command_64*)lc;
            if (sg->initprot != 0) { // skip __PAGEZERO
                uintptr_t a = (uintptr_t)(sg->vmaddr + slide);
                if (a < l)
                    l = a;
                if (a + sg->vmsize > u)
                    u = a + sg->vmsize;
            }
        }
        lc = (const struct load_command*)((const char*)lc + lc->cmdsize);
    }
    atomic_store_explicit(&main_lo, l, memory_order_relaxed);
    atomic_store_explicit(&main_hi, u, memory_order_release);
    *lo = l;
    *hi = u;
}

static bool in_main(const void* return_address) {
    uintptr_t lo, hi, a = (uintptr_t)return_address;
    main_range(&lo, &hi);
    return a >= lo && a < hi;
}

// Evaluated in each wrapper, so it names the wrapper's caller.
#define CALLER_IS_MAIN() in_main(__builtin_return_address(0))

// --- helpers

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

// realpath's result, reverse-translated for the main executable.
static char* finish_realpath(char* real, char* resolved, bool from_main) {
    char virt[PATH_MAX];
    if (from_main) {
        if (morns_path_reverse(real, virt, sizeof virt) < 0)
            return NULL;
    } else {
        memcpy(virt, real, strlen(real) + 1);
    }
    if (resolved) {
        memcpy(resolved, virt, strlen(virt) + 1); // virt fits PATH_MAX
        return resolved;
    }
    return strdup(virt);
}

static mode_t va_mode(int flags, va_list ap) {
    return (flags & O_CREAT) ? (mode_t)va_arg(ap, int) : 0;
}

// --- wrappers

static int m_open(const char* path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    mode_t mode = va_mode(flags, ap);
    va_end(ap);
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return open(path, flags, mode);
}

static int m_openat(int fd, const char* path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    mode_t mode = va_mode(flags, ap);
    va_end(ap);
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

static FILE* m_fopen_extsn(const char* restrict path, const char* restrict mode) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return NULL;
    return fopen_extsn(path, mode);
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

static int m_faccessat(int fd, const char* path, int mode, int flag) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return faccessat(fd, path, mode, flag);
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

static int m_mkdirat(int fd, const char* path, mode_t mode) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return mkdirat(fd, path, mode);
}

static int m_rmdir(const char* path) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return rmdir(path);
}

static int m_rename(const char* from, const char* to) {
    char f[PATH_MAX], t[PATH_MAX];
    if (tr(&from, f) || tr(&to, t))
        return -1;
    return rename(from, to);
}

static int m_renameat(int fromfd, const char* from, int tofd, const char* to) {
    char f[PATH_MAX], t[PATH_MAX];
    if (tr(&from, f) || tr(&to, t))
        return -1;
    return renameat(fromfd, from, tofd, to);
}

static int m_unlink(const char* path) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return unlink(path);
}

static int m_unlinkat(int fd, const char* path, int flag) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return unlinkat(fd, path, flag);
}

// Lua's os.remove calls remove(), which libc may resolve without going
// through the interposed unlink/rmdir.
static int m_remove(const char* path) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return remove(path);
}

static int m_chdir(const char* path) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return chdir(path);
}

static int m_truncate(const char* path, off_t length) {
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    return truncate(path, length);
}

// Both the link and a virtual target are translated, so the kernel can
// resolve the link; readlink turns the target back for the main executable.
static int m_symlink(const char* target, const char* link) {
    char a[PATH_MAX], b[PATH_MAX];
    if (tr(&target, a) || tr(&link, b))
        return -1;
    return symlink(target, link);
}

static ssize_t m_readlink(const char* restrict path, char* restrict buf, size_t size) {
    bool from_main = CALLER_IS_MAIN();
    char t[PATH_MAX];
    if (tr(&path, t))
        return -1;
    char real[PATH_MAX];
    ssize_t n = readlink(path, real, sizeof real - 1);
    if (n < 0)
        return -1;
    real[n] = '\0';
    char virt[PATH_MAX];
    const char* res = real;
    if (from_main && morns_path_reverse(real, virt, sizeof virt) == 1)
        res = virt;
    size_t m = strlen(res);
    if (m > size)
        m = size; // readlink truncates silently
    memcpy(buf, res, m);
    return (ssize_t)m;
}

static char* m_realpath(const char* restrict path, char* restrict resolved) {
    bool from_main = CALLER_IS_MAIN();
    char t[PATH_MAX], real[PATH_MAX];
    if (tr(&path, t) || !realpath(path, real))
        return NULL;
    return finish_realpath(real, resolved, from_main);
}

static char* m_realpath_plain(const char* restrict path, char* restrict resolved) {
    bool from_main = CALLER_IS_MAIN();
    char t[PATH_MAX], real[PATH_MAX];
    if (tr(&path, t) || !realpath_plain(path, real))
        return NULL;
    return finish_realpath(real, resolved, from_main);
}

// glob's errfunc has no context argument: the caller's errfunc waits here
// for the trampoline, which hands it the reverse-translated path.
static _Thread_local int (*glob_errfunc)(const char*, int);

static int glob_err_trampoline(const char* path, int err) {
    char virt[PATH_MAX];
    if (morns_path_reverse(path, virt, sizeof virt) >= 0)
        path = virt;
    return glob_errfunc(path, err);
}

static int m_glob(const char* restrict pattern, int flags, int (*errfunc)(const char*, int),
                  glob_t* restrict g) {
    bool from_main = CALLER_IS_MAIN();
    char t[PATH_MAX];
    // A pattern that climbs out of the virtual home stays untranslated: it
    // names nothing on macOS, so glob reports GLOB_NOMATCH and fills g.
    (void)tr(&pattern, t);
    if (!from_main)
        return glob(pattern, flags, errfunc, g);
    size_t before = (flags & GLOB_APPEND) ? g->gl_pathc : 0;
    int (*saved)(const char*, int) = glob_errfunc;
    glob_errfunc = errfunc;
    int rc = glob(pattern, flags, errfunc ? glob_err_trampoline : NULL, g);
    glob_errfunc = saved;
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
    // On a failed translation dlopen gets the path as given: the virtual
    // home does not exist on macOS, so it fails and leaves a dlerror message.
    (void)tr(&path, t);
    return dlopen(path, mode);
}

static char* m_getenv(const char* name) {
    if (name && strcmp(name, "HOME") == 0 && morns_path_root() && CALLER_IS_MAIN())
        return (char*)morns_path_norns_home();
    return getenv(name);
}

#define INTERPOSE(replacement, original)                                                           \
    {(const void*)(unsigned long)&replacement, (const void*)(unsigned long)&original}

__attribute__((used)) static const struct {
    const void* replacement;
    const void* original;
} morns_interposers[] __attribute__((section("__DATA,__interpose"))) = {
    INTERPOSE(m_open, open),
    INTERPOSE(m_openat, openat),
    INTERPOSE(m_fopen, fopen),
    INTERPOSE(m_fopen_extsn, fopen_extsn),
    INTERPOSE(m_freopen, freopen),
    INTERPOSE(m_stat, stat),
    INTERPOSE(m_lstat, lstat),
    INTERPOSE(m_fstatat, fstatat),
    INTERPOSE(m_access, access),
    INTERPOSE(m_faccessat, faccessat),
    INTERPOSE(m_opendir, opendir),
    INTERPOSE(m_mkdir, mkdir),
    INTERPOSE(m_mkdirat, mkdirat),
    INTERPOSE(m_rmdir, rmdir),
    INTERPOSE(m_rename, rename),
    INTERPOSE(m_renameat, renameat),
    INTERPOSE(m_unlink, unlink),
    INTERPOSE(m_unlinkat, unlinkat),
    INTERPOSE(m_remove, remove),
    INTERPOSE(m_chdir, chdir),
    INTERPOSE(m_truncate, truncate),
    INTERPOSE(m_symlink, symlink),
    INTERPOSE(m_readlink, readlink),
    INTERPOSE(m_realpath, realpath),
    INTERPOSE(m_realpath_plain, realpath_plain),
    INTERPOSE(m_glob, glob),
    INTERPOSE(m_dlopen, dlopen),
    INTERPOSE(m_getenv, getenv),
};
