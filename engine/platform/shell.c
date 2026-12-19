// Command-string rewrite for child shells; see shell.h. The virtual home
// comes from the translator (platform/path_translate.h), the real root from
// home_real_root(); no path is written here.
#include "platform/shell.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "platform/compat_log.h"
#include "platform/home.h"
#include "platform/path_translate.h"

static int path_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           (c != '\0' && strchr("/._-~+@%", c) != NULL);
}

int morns_shell_rewrite(const char* cmd, char* out, size_t out_size) {
    const char* root = home_real_root();
    const char* home = morns_path_norns_home();
    size_t root_len = root ? strlen(root) : 0, home_len = strlen(home), n = 0;
    for (size_t i = 0; cmd[i];) {
        const char* put = cmd + i;
        size_t put_len = 1, skip = 1;
        int start = i == 0 || !path_char(cmd[i - 1]);
        if (root && start && strncmp(cmd + i, home, home_len) == 0 &&
            (cmd[i + home_len] == '/' || !path_char(cmd[i + home_len]))) {
            put = root, put_len = root_len, skip = home_len;
        } else if (root && start && cmd[i] == '~' && cmd[i + 1] == '/') {
            put = root, put_len = root_len, skip = 1; // keep the '/'
        }
        if (n + put_len >= out_size) {
            errno = ENAMETOOLONG;
            return -1;
        }
        memcpy(out + n, put, put_len);
        n += put_len;
        i += skip;
    }
    if (n >= out_size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    out[n] = '\0';
    return (int)n;
}

char* morns_shell_prepare(const char* cmd) {
    morns_compat_log("shell", cmd);
    // Each match grows by at most strlen(root) - 1 bytes, and matches are
    // at least 2 bytes apart (the shortest is "~/").
    const char* root = home_real_root();
    size_t len = strlen(cmd), size = len + 1 + (root ? (len / 2 + 1) * strlen(root) : 0);
    char* out = malloc(size);
    if (out && morns_shell_rewrite(cmd, out, size) < 0) {
        free(out);
        out = NULL;
    }
    return out;
}
