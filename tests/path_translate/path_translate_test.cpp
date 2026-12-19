// Path translator and libc interposer (ticket #115, ADR 0023). This test
// links libmorns_interpose.dylib, so the libc calls below go through the
// interposer just as they do in morns-engine.
#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <glob.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "platform/home.h"
#include "platform/path_translate.h"

namespace {

// A fresh canonical temp dir per test, removed afterwards.
struct TempRoot {
    std::string path;
    TempRoot() {
        char tmpl[] = "/tmp/path_translate.XXXXXX";
        REQUIRE(mkdtemp(tmpl) != nullptr);
        char real[PATH_MAX];
        REQUIRE(realpath(tmpl, real) != nullptr);
        path = real;
    }
    ~TempRoot() {
        morns_path_set_root(nullptr);
        std::string cmd = "rm -rf '" + path + "'";
        (void)system(cmd.c_str());
    }
};

std::string tr(const char* in, int* rc = nullptr) {
    char out[PATH_MAX];
    int r = morns_path_translate(in, out, sizeof out);
    if (rc)
        *rc = r;
    return r < 0 ? std::string("<error>") : std::string(out);
}

std::string rev(const char* in) {
    char out[PATH_MAX];
    return morns_path_reverse(in, out, sizeof out) < 0 ? std::string("<error>") : std::string(out);
}

bool exists(const std::string& p) {
    struct stat st;
    // stat of a real path outside the virtual home is passed through unchanged.
    return stat(p.c_str(), &st) == 0;
}

} // namespace

TEST_CASE("the virtual home is the single norns home constant") {
    REQUIRE(std::string(morns_path_norns_home()) == "/home/we");
}

TEST_CASE("without a root, paths pass through unchanged") {
    morns_path_set_root(nullptr);
    int rc = 9;
    REQUIRE(tr("/home/we/dust", &rc) == "/home/we/dust");
    REQUIRE(rc == 0);
    REQUIRE(rev("/tmp/x") == "/tmp/x");
}

TEST_CASE("translate and reverse round trip") {
    TempRoot t;
    REQUIRE(morns_path_set_root(t.path.c_str()) == 0);
    REQUIRE(std::string(morns_path_root()) == t.path);
    int rc = 0;
    REQUIRE(tr("/home/we", &rc) == t.path);
    REQUIRE(rc == 1);
    REQUIRE(tr("/home/we/") == t.path);
    REQUIRE(tr("/home/we/dust/data/x") == t.path + "/dust/data/x");
    REQUIRE(tr("/home/we//dust/./data/../code/a.lua") == t.path + "/dust/code/a.lua");
    // Not the virtual home: unchanged.
    REQUIRE(tr("/home/wex/dust", &rc) == "/home/wex/dust");
    REQUIRE(rc == 0);
    REQUIRE(tr("/tmp/a/../b") == "/tmp/a/../b");
    REQUIRE(tr("dust/data/x") == "dust/data/x");
    REQUIRE(tr("") == "");

    REQUIRE(rev(t.path.c_str()) == "/home/we");
    REQUIRE(rev((t.path + "/dust/code/a.lua").c_str()) == "/home/we/dust/code/a.lua");
    REQUIRE(rev((t.path + "x/y").c_str()) == t.path + "x/y");
    REQUIRE(rev("/usr/lib") == "/usr/lib");
    for (const char* v : {"/home/we", "/home/we/dust", "/home/we/dust/data/s/p.pset"})
        REQUIRE(rev(tr(v).c_str()) == v);
}

TEST_CASE("a root must be absolute") {
    REQUIRE(morns_path_set_root("relative/root") == -1);
    REQUIRE(morns_path_set_root("") == -1);
}

TEST_CASE(".. escapes above the virtual home are rejected") {
    TempRoot t;
    REQUIRE(morns_path_set_root(t.path.c_str()) == 0);
    int rc = 0;
    errno = 0;
    REQUIRE(tr("/home/we/..", &rc) == "<error>");
    REQUIRE(rc == -1);
    REQUIRE(errno == EACCES);
    REQUIRE(tr("/home/we/dust/../../etc/passwd") == "<error>");
    REQUIRE(tr("/home/we/dust/../..") == "<error>");
    // Staying inside is fine.
    REQUIRE(tr("/home/we/dust/..") == t.path);
}

TEST_CASE("a symlink inside the home cannot be used to climb out with ..") {
    TempRoot t;
    TempRoot outside;
    REQUIRE(morns_path_set_root(t.path.c_str()) == 0);
    REQUIRE(mkdir((t.path + "/dust").c_str(), 0755) == 0);
    REQUIRE(mkdir((outside.path + "/deep").c_str(), 0755) == 0);
    REQUIRE(symlink((outside.path + "/deep").c_str(), (t.path + "/dust/esc").c_str()) == 0);
    // .. is resolved in the virtual path, before the kernel sees the link:
    // dust/esc/.. is dust, never the link target's parent.
    REQUIRE(tr("/home/we/dust/esc/../x") == t.path + "/dust/x");
    REQUIRE(tr("/home/we/dust/esc/../../../x") == "<error>");
    errno = 0;
    REQUIRE(open("/home/we/dust/esc/../../../etc/passwd", O_RDONLY) == -1);
    REQUIRE(errno == EACCES);
}

TEST_CASE("long paths fail with ENAMETOOLONG") {
    TempRoot t;
    REQUIRE(morns_path_set_root(t.path.c_str()) == 0);
    char out[16];
    errno = 0;
    REQUIRE(morns_path_translate("/home/we/dust/data/x", out, sizeof out) == -1);
    REQUIRE(errno == ENAMETOOLONG);
}

TEST_CASE("interposed file calls reach the real root") {
    TempRoot t;
    REQUIRE(morns_path_set_root(t.path.c_str()) == 0);
    const std::string r = t.path;

    REQUIRE(mkdir("/home/we/dust", 0755) == 0);
    REQUIRE(exists(r + "/dust"));
    REQUIRE(mkdir("/home/we/dust/data", 0755) == 0);
    REQUIRE(access("/home/we/dust/data", F_OK) == 0);

    FILE* f = fopen("/home/we/dust/data/x", "w");
    REQUIRE(f != nullptr);
    fputs("hello", f);
    REQUIRE(freopen("/home/we/dust/data/y", "w", f) == f);
    fclose(f);
    REQUIRE(exists(r + "/dust/data/x"));
    REQUIRE(exists(r + "/dust/data/y"));

    int fd = open("/home/we/dust/data/z", O_CREAT | O_WRONLY, 0644);
    REQUIRE(fd >= 0);
    close(fd);
    REQUIRE(exists(r + "/dust/data/z"));
    fd = openat(AT_FDCWD, "/home/we/dust/data/w", O_CREAT | O_WRONLY, 0644);
    REQUIRE(fd >= 0);
    close(fd);
    REQUIRE(exists(r + "/dust/data/w"));

    struct stat st;
    REQUIRE(stat("/home/we/dust/data/x", &st) == 0);
    REQUIRE(st.st_size == 5);
    REQUIRE(lstat("/home/we/dust/data/x", &st) == 0);
    REQUIRE(fstatat(AT_FDCWD, "/home/we/dust/data/x", &st, 0) == 0);

    DIR* d = opendir("/home/we/dust/data");
    REQUIRE(d != nullptr);
    int n = 0;
    while (struct dirent* e = readdir(d))
        n += e->d_name[0] != '.';
    closedir(d);
    REQUIRE(n == 4);

    REQUIRE(rename("/home/we/dust/data/x", "/home/we/dust/data/x2") == 0);
    REQUIRE(exists(r + "/dust/data/x2"));
    REQUIRE(unlink("/home/we/dust/data/x2") == 0);
    REQUIRE(!exists(r + "/dust/data/x2"));
    REQUIRE(remove("/home/we/dust/data/y") == 0);
    REQUIRE(!exists(r + "/dust/data/y"));
    REQUIRE(mkdir("/home/we/dust/tmp", 0755) == 0);
    REQUIRE(rmdir("/home/we/dust/tmp") == 0);
    REQUIRE(!exists(r + "/dust/tmp"));

    // A missing library still goes through the translator, and fails.
    REQUIRE(dlopen("/home/we/dust/nope.so", RTLD_NOW) == nullptr);
}

TEST_CASE("realpath and glob results are reverse-translated") {
    TempRoot t;
    REQUIRE(morns_path_set_root(t.path.c_str()) == 0);
    REQUIRE(mkdir("/home/we/dust", 0755) == 0);
    for (const char* p : {"/home/we/dust/a.lua", "/home/we/dust/b.lua"}) {
        FILE* f = fopen(p, "w");
        REQUIRE(f != nullptr);
        fclose(f);
    }

    char buf[PATH_MAX];
    REQUIRE(realpath("/home/we/dust/./a.lua", buf) == buf);
    REQUIRE(std::string(buf) == "/home/we/dust/a.lua");
    char* m = realpath("/home/we/dust", nullptr);
    REQUIRE(m != nullptr);
    REQUIRE(std::string(m) == "/home/we/dust");
    free(m);
    // A real path under the root also comes back virtual.
    REQUIRE(realpath((t.path + "/dust/b.lua").c_str(), buf) == buf);
    REQUIRE(std::string(buf) == "/home/we/dust/b.lua");
    // Outside the root: real.
    REQUIRE(realpath("/usr/bin", buf) == buf);
    REQUIRE(std::string(buf) == "/usr/bin");
    errno = 0;
    REQUIRE(realpath("/home/we/dust/missing", buf) == nullptr);
    REQUIRE(errno == ENOENT);

    glob_t g;
    REQUIRE(glob("/home/we/dust/*.lua", 0, nullptr, &g) == 0);
    REQUIRE(g.gl_pathc == 2);
    REQUIRE(std::string(g.gl_pathv[0]) == "/home/we/dust/a.lua");
    REQUIRE(std::string(g.gl_pathv[1]) == "/home/we/dust/b.lua");
    // GLOB_APPEND and gl_offs keep working with the rewritten entries.
    REQUIRE(glob("/home/we/dust/a*", GLOB_APPEND, nullptr, &g) == 0);
    REQUIRE(g.gl_pathc == 3);
    REQUIRE(std::string(g.gl_pathv[2]) == "/home/we/dust/a.lua");
    globfree(&g);
    glob_t g2;
    g2.gl_offs = 2;
    REQUIRE(glob("/home/we/dust/b*", GLOB_DOOFFS, nullptr, &g2) == 0);
    REQUIRE(g2.gl_pathv[0] == nullptr);
    REQUIRE(std::string(g2.gl_pathv[2]) == "/home/we/dust/b.lua");
    globfree(&g2);
}

TEST_CASE("getenv(HOME) is virtual in-process; the environ keeps the real root") {
    TempRoot t;
    setenv("HOME", t.path.c_str(), 1);
    REQUIRE(morns_path_set_root(t.path.c_str()) == 0);
    REQUIRE(std::string(getenv("HOME")) == "/home/we");
    REQUIRE(getenv("MORNS_SURELY_UNSET_115") == nullptr);
    extern char** environ;
    bool found = false;
    for (char** e = environ; *e; e++)
        if (std::string(*e) == "HOME=" + t.path)
            found = true;
    REQUIRE(found);
    // A child process inherits the real root.
    std::string cmd = "test \"$HOME\" = '" + t.path + "'";
    REQUIRE(system(cmd.c_str()) == 0);
    morns_path_set_root(nullptr);
    REQUIRE(std::string(getenv("HOME")) == t.path);
}

TEST_CASE("home_init fills the root layout and the environment") {
    TempRoot t;
    const std::string r = t.path + "/sub/root";
    // A relative or non-canonical spelling of the root is canonicalized.
    REQUIRE(home_init((t.path + "/sub/../sub/root").c_str()) == 0);
    REQUIRE(std::string(home_real_root()) == r);
    REQUIRE(std::string(morns_path_root()) == r);
    for (const char* d :
         {"/dust/code", "/dust/data", "/dust/audio", "/dust/audio/tape", "/norns"}) {
        struct stat st;
        REQUIRE(stat((r + d).c_str(), &st) == 0);
        REQUIRE(S_ISDIR(st.st_mode));
    }
    struct stat st;
    REQUIRE(lstat((r + "/norns/lua").c_str(), &st) == 0);
    REQUIRE(S_ISLNK(st.st_mode));
    REQUIRE(lstat((r + "/norns/resources").c_str(), &st) == 0);
    REQUIRE(S_ISLNK(st.st_mode));
    REQUIRE(stat((r + "/norns/matronrc.lua").c_str(), &st) == 0);

    FILE* f = fopen("/home/we/version.txt", "r");
    REQUIRE(f != nullptr);
    char line[64] = {0};
    REQUIRE(fgets(line, sizeof line, f) != nullptr);
    fclose(f);
    REQUIRE(std::string(line) == std::string(MORNS_HOME_VERSION_UPDATE) + "\n");
    REQUIRE(std::string(MORNS_HOME_VERSION_UPDATE) == "260102");

    REQUIRE(std::string(getenv("HOME")) == "/home/we");
    extern char** environ;
    std::string env_home, env_path;
    for (char** e = environ; *e; e++) {
        std::string s(*e);
        if (s.rfind("HOME=", 0) == 0)
            env_home = s.substr(5);
        if (s.rfind("PATH=", 0) == 0)
            env_path = s.substr(5);
    }
    REQUIRE(env_home == r);
    REQUIRE(env_path.rfind(std::string(MORNS_REPO_DIR) + "/shims/bin:", 0) == 0);

    // Idempotent: a second call keeps existing entries and adds no PATH copy.
    REQUIRE(home_init(r.c_str()) == 0);
    const char* p2 = nullptr;
    for (char** e = environ; *e; e++)
        if (strncmp(*e, "PATH=", 5) == 0)
            p2 = *e + 5;
    REQUIRE(p2 != nullptr);
    REQUIRE(std::string(p2) == env_path);
}
