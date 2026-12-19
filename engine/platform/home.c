// The instance root behind the virtual norns home; see home.h. Replaces
// #110's root_setup.c. MORNS_REPO_DIR (the checkout holding third_party/norns
// and shims/) is compiled in, like MORNS_SC_SCLANG.
#include "platform/home.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "platform/path_translate.h"

static char real_root[PATH_MAX];

static int ensure_dir(const char* path) {
    if (mkdir(path, 0755) == 0 || errno == EEXIST)
        return 0;
    perror(path);
    return -1;
}

static int ensure_link(const char* target, const char* link) {
    struct stat st;
    if (lstat(link, &st) == 0)
        return 0;
    if (symlink(target, link) == 0)
        return 0;
    perror(link);
    return -1;
}

static int ensure_copy(const char* src, const char* dst) {
    if (access(dst, F_OK) == 0)
        return 0;
    FILE* in = fopen(src, "rb");
    if (!in) {
        perror(src);
        return -1;
    }
    FILE* out = fopen(dst, "wb");
    if (!out) {
        perror(dst);
        fclose(in);
        return -1;
    }
    char buf[4096];
    size_t n;
    int rc = 0;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n)
            rc = -1;
    }
    fclose(in);
    if (fclose(out) != 0)
        rc = -1;
    if (rc)
        perror(dst);
    return rc;
}

static int ensure_text(const char* path, const char* text) {
    if (access(path, F_OK) == 0)
        return 0;
    FILE* f = fopen(path, "w");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0) {
        perror(path);
        return -1;
    }
    return 0;
}

// mkdir -p for the root itself (it may be several levels deep).
static int ensure_dirs(const char* path) {
    char p[PATH_MAX];
    if (snprintf(p, sizeof p, "%s", path) >= (int)sizeof p) {
        fprintf(stderr, "%s: path too long\n", path);
        return -1;
    }
    for (char* s = p + 1; *s; s++) {
        if (*s != '/')
            continue;
        *s = '\0';
        int rc = ensure_dir(p);
        *s = '/';
        if (rc)
            return -1;
    }
    return ensure_dir(p);
}

// <repo>/shims/bin goes first on PATH, once.
static int set_path(void) {
    char shims[PATH_MAX];
    snprintf(shims, sizeof shims, "%s/shims/bin", MORNS_REPO_DIR);
    const char* old = getenv("PATH");
    if (!old || !*old)
        old = "/usr/bin:/bin:/usr/sbin:/sbin";
    size_t n = strlen(shims);
    if (strncmp(old, shims, n) == 0 && (old[n] == ':' || old[n] == '\0'))
        return 0;
    size_t len = n + 1 + strlen(old) + 1;
    char* path = malloc(len);
    if (!path) {
        perror("PATH");
        return -1;
    }
    snprintf(path, len, "%s:%s", shims, old);
    int rc = setenv("PATH", path, 1);
    free(path);
    if (rc)
        perror("PATH");
    return rc;
}

int home_init(const char* root) {
    // The calls below take real paths; with a root already mapped, the
    // interposed realpath would reverse-translate it.
    morns_path_set_root(NULL);
    real_root[0] = '\0';
    if (ensure_dirs(root))
        return -1;
    char r[PATH_MAX];
    if (!realpath(root, r)) {
        perror(root);
        return -1;
    }
    struct {
        const char* rel;
        const char* repo_rel; // NULL: a directory; else link or copy source
        enum { DIR_, LINK, COPY } kind;
    } entries[] = {
        {"dust", NULL, DIR_},
        {"dust/code", NULL, DIR_},
        {"dust/data", NULL, DIR_},
        {"dust/audio", NULL, DIR_},
        {"dust/audio/tape", NULL, DIR_},
        {"norns", NULL, DIR_},
        {"norns/lua", "third_party/norns/lua", LINK},
        {"norns/resources", "third_party/norns/resources", LINK},
        {"norns/matronrc.lua", "third_party/norns/matronrc.lua", COPY},
    };
    char a[PATH_MAX], b[PATH_MAX];
    for (size_t i = 0; i < sizeof entries / sizeof entries[0]; i++) {
        snprintf(a, sizeof a, "%s/%s", r, entries[i].rel);
        if (entries[i].repo_rel)
            snprintf(b, sizeof b, "%s/%s", MORNS_REPO_DIR, entries[i].repo_rel);
        int rc = entries[i].kind == DIR_   ? ensure_dir(a)
                 : entries[i].kind == LINK ? ensure_link(b, a)
                                           : ensure_copy(b, a);
        if (rc)
            return -1;
    }
    snprintf(a, sizeof a, "%s/version.txt", r);
    if (ensure_text(a, MORNS_HOME_VERSION_UPDATE "\n"))
        return -1;

    if (setenv("HOME", r, 1)) {
        perror("HOME");
        return -1;
    }
    if (set_path())
        return -1;
    if (morns_path_set_root(r)) {
        perror(r);
        return -1;
    }
    memcpy(real_root, r, sizeof real_root);
    return 0;
}

const char* home_real_root(void) {
    return real_root[0] ? real_root : NULL;
}
