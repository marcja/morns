// The instance root behind the virtual norns home; see home.h. Replaces
// #110's root_setup.c. MORNS_REPO_DIR (the checkout holding third_party/norns
// and shims/) and MORNS_GNUTOOLS_BIN (the gnutools set's bin/, #116) are
// compiled in, like MORNS_SC_SCLANG.
#include "platform/home.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "platform/path_translate.h"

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

// The script PATH (ADR 0023 X, #116): <repo>/shims/bin, then the bundled GNU
// tools, then the system's. Fixed, so a script sees the same tools whether
// the engine starts from a shell or a DAW. Children also get
// MORNS_GNUTOOLS_BIN, for a shim that needs a GNU tool by path.
static int set_path(void) {
    char path[PATH_MAX * 2];
    int n = snprintf(path, sizeof path, "%s/shims/bin:%s:/usr/bin:/bin", MORNS_REPO_DIR,
                     MORNS_GNUTOOLS_BIN);
    if (n < 0 || (size_t)n >= sizeof path) {
        fprintf(stderr, "PATH: too long\n");
        return -1;
    }
    if (setenv("PATH", path, 1) || setenv("MORNS_GNUTOOLS_BIN", MORNS_GNUTOOLS_BIN, 1)) {
        perror("PATH");
        return -1;
    }
    return 0;
}

#define HOME_ROOT_CHARS "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/._+@%,:-"

int home_init(const char* root) {
    if (ensure_dirs(root))
        return -1;
    // Canonical real root. With a root already mapped, the interposed
    // realpath returns the virtual home, which translates back.
    char c[PATH_MAX], r[PATH_MAX];
    if (!realpath(root, c) || morns_path_translate(c, r, sizeof r) < 0) {
        perror(root);
        return -1;
    }
    // The root goes into shell command strings unquoted (platform/shell.h),
    // so it may hold no character a shell would split or expand.
    for (const char* p = r; *p; p++) {
        if (!strchr(HOME_ROOT_CHARS, *p)) {
            fprintf(stderr,
                    "%s: the instance root holds characters a shell would split or expand "
                    "('%c'); use a path of letters, digits and / . _ + @ %% , : -\n",
                    r, *p);
            return -2;
        }
    }
    const char* active = morns_path_root();
    if (active && strcmp(active, r) != 0) {
        fprintf(stderr, "%s: the virtual home is already mapped to %s\n", r, active);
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
    return 0;
}

const char* home_real_root(void) {
    return morns_path_root();
}

static int ends_with(const char* s, const char* suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && strcmp(s + n - m, suffix) == 0;
}

int home_script_path(const char* arg, const char* resolved, char* out, size_t out_size) {
    char tmp[PATH_MAX];
    int n;
    if (!ends_with(arg, ".lua")) {
        // A bare name (platform/cli.c rejects anything else without .lua).
        n = snprintf(tmp, sizeof tmp, "%s/dust/code/%s/%s.lua", morns_path_norns_home(), arg, arg);
    } else {
        char real[PATH_MAX];
        if (realpath(resolved, real) && morns_path_reverse(real, tmp, sizeof tmp) >= 0)
            n = (int)strlen(tmp);
        else // missing: keep the path, so the load reports it
            n = snprintf(tmp, sizeof tmp, "%s", resolved);
    }
    if (n < 0 || (size_t)n >= out_size || (size_t)n >= sizeof tmp) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(out, tmp, (size_t)n + 1);
    return 0;
}
