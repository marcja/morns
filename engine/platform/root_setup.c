// Instance root setup; see root_setup.h. Idempotent: existing entries stay.
#include "platform/root_setup.h"

#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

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
    return rc;
}

int morns_root_setup(const char* root, const char* repo) {
    char a[1024], b[1024];
    snprintf(a, sizeof a, "%s/norns", root);
    if (ensure_dir(root) || ensure_dir(a))
        return -1;
    snprintf(a, sizeof a, "%s/third_party/norns/lua", repo);
    snprintf(b, sizeof b, "%s/norns/lua", root);
    if (ensure_link(a, b))
        return -1;
    snprintf(a, sizeof a, "%s/third_party/norns/resources", repo);
    snprintf(b, sizeof b, "%s/norns/resources", root);
    if (ensure_link(a, b))
        return -1;
    snprintf(a, sizeof a, "%s/third_party/norns/matronrc.lua", repo);
    snprintf(b, sizeof b, "%s/norns/matronrc.lua", root);
    return ensure_copy(a, b);
}
