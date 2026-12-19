// Path translator and libc interposer (ticket #115, ADR 0023). This test
// links libmorns_interpose.dylib, so the libc calls below go through the
// interposer just as they do in morns-engine. The root is write-once, so
// each tag runs in its own process (tests/path_translate/CMakeLists.txt):
// [noroot] never sets one, [once] checks write-once, [root] shares one root
// set by R(), and [home] goes through home_init.
#include <catch2/catch_test_macros.hpp>

#include <atomic>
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
#include <thread>
#include <unistd.h>
#include <vector>

#include "platform/home.h"
#include "platform/path_translate.h"

extern "C" {
// The other libc symbols the interposer also covers.
FILE* fopen_extsn(const char* __restrict, const char* __restrict) __asm("_fopen$DARWIN_EXTSN");
char* realpath_plain(const char* __restrict, char* __restrict) __asm("_realpath");
// tests/path_translate/other_image.c, a separate dylib.
const char* other_image_getenv_home(void);
char* other_image_realpath(const char* path, char* resolved);
ssize_t other_image_readlink(const char* path, char* buf, size_t size);
}

extern char** environ;

namespace {

std::string make_temp_dir() {
    char tmpl[] = "/tmp/path_translate.XXXXXX";
    REQUIRE(mkdtemp(tmpl) != nullptr);
    char real[PATH_MAX];
    REQUIRE(realpath(tmpl, real) != nullptr);
    return real;
}

void remove_tree(const std::string& path) {
    std::string cmd = "chmod -R u+rwx '" + path + "' 2>/dev/null; rm -rf '" + path + "'";
    (void)system(cmd.c_str());
}

// The process root for [root] tests, set once and removed at exit. HOME in
// the environ is the real root, as home_init leaves it.
const std::string& R() {
    static std::string root;
    if (root.empty()) {
        root = make_temp_dir();
        REQUIRE(morns_path_set_root(root.c_str()) == 0);
        setenv("HOME", root.c_str(), 1);
        atexit([] { remove_tree(root); });
    }
    return root;
}

// A fresh directory dust/<name> in the virtual home, for one test case.
std::string fresh(const std::string& name) {
    R();
    mkdir("/home/we/dust", 0755);
    std::string v = "/home/we/dust/" + name;
    REQUIRE(mkdir(v.c_str(), 0755) == 0);
    return v;
}

std::string tr(const std::string& in, int* rc = nullptr) {
    char out[PATH_MAX];
    int r = morns_path_translate(in.c_str(), out, sizeof out);
    if (rc)
        *rc = r;
    return r < 0 ? std::string("<error>") : std::string(out);
}

std::string rev(const std::string& in) {
    char out[PATH_MAX];
    return morns_path_reverse(in.c_str(), out, sizeof out) < 0 ? std::string("<error>")
                                                               : std::string(out);
}

bool exists(const std::string& p) {
    struct stat st;
    // A real path outside the virtual home passes through unchanged.
    return lstat(p.c_str(), &st) == 0;
}

void touch(const std::string& p) {
    FILE* f = fopen(p.c_str(), "w");
    REQUIRE(f != nullptr);
    fclose(f);
}

std::string env_value(const char* name) {
    size_t n = strlen(name);
    for (char** e = environ; *e; e++)
        if (strncmp(*e, name, n) == 0 && (*e)[n] == '=')
            return *e + n + 1;
    return "<unset>";
}

} // namespace

// --- [noroot]

TEST_CASE("without a root, paths pass through unchanged", "[noroot]") {
    REQUIRE(morns_path_root() == nullptr);
    REQUIRE(std::string(morns_path_norns_home()) == "/home/we");
    int rc = 9;
    REQUIRE(tr("/home/we/dust", &rc) == "/home/we/dust");
    REQUIRE(rc == 0);
    REQUIRE(rev("/tmp/x") == "/tmp/x");
    setenv("HOME", "/tmp", 1);
    REQUIRE(std::string(getenv("HOME")) == "/tmp");
}

TEST_CASE("a root must be absolute and not /", "[noroot]") {
    errno = 0;
    REQUIRE(morns_path_set_root("relative/root") == -1);
    REQUIRE(errno == EINVAL);
    REQUIRE(morns_path_set_root("") == -1);
    REQUIRE(morns_path_set_root("/") == -1);
    REQUIRE(morns_path_set_root("//") == -1);
    REQUIRE(morns_path_set_root(nullptr) == -1);
    std::string big(PATH_MAX, 'a');
    big[0] = '/';
    errno = 0;
    REQUIRE(morns_path_set_root(big.c_str()) == -1);
    REQUIRE(errno == ENAMETOOLONG);
    REQUIRE(morns_path_root() == nullptr);
}

// --- [once]

TEST_CASE("the root is write-once and its pointer stable", "[once]") {
    REQUIRE(morns_path_set_root("/tmp/morns-a/") == 0);
    const char* p = morns_path_root();
    REQUIRE(std::string(p) == "/tmp/morns-a");
    REQUIRE(morns_path_set_root("/tmp/morns-a") == 0); // same root: fine
    errno = 0;
    REQUIRE(morns_path_set_root("/tmp/morns-b") == -1);
    REQUIRE(errno == EBUSY);
    REQUIRE(morns_path_set_root(nullptr) == -1);
    REQUIRE(morns_path_root() == p);
    REQUIRE(std::string(p) == "/tmp/morns-a");
}

TEST_CASE("concurrent set_root calls agree on one root", "[once]") {
    // The root is already set by the case above when run in order; either
    // way every thread sees the same stable pointer afterwards.
    std::vector<std::thread> ts;
    std::atomic<int> ok{0};
    for (int i = 0; i < 8; i++)
        ts.emplace_back([&] { ok += morns_path_set_root("/tmp/morns-a") == 0; });
    for (auto& t : ts)
        t.join();
    REQUIRE(ok == 8);
    REQUIRE(std::string(morns_path_root()) == "/tmp/morns-a");
}

// --- [root]

TEST_CASE("translate and reverse round trip", "[root]") {
    const std::string& r = R();
    int rc = 0;
    REQUIRE(tr("/home/we", &rc) == r);
    REQUIRE(rc == 1);
    REQUIRE(tr("/home/we/") == r);
    REQUIRE(tr("/home/we/dust/data/x") == r + "/dust/data/x");
    REQUIRE(tr("/home/we//dust/./data/../code/a.lua") == r + "/dust/code/a.lua");
    // Leading "//", "/home//we" and ".." that re-enters the home.
    REQUIRE(tr("//home/we/dust") == r + "/dust");
    REQUIRE(tr("/home//we/dust") == r + "/dust");
    REQUIRE(tr("/home/./we/dust") == r + "/dust");
    REQUIRE(tr("/home/we/../we/dust") == r + "/dust");
    REQUIRE(tr("/home/../home/we/x") == r + "/x");
    REQUIRE(tr("/tmp/../home/we/x") == r + "/x");
    // Not the virtual home: unchanged.
    REQUIRE(tr("/home/wex/dust", &rc) == "/home/wex/dust");
    REQUIRE(rc == 0);
    REQUIRE(tr("/home/w") == "/home/w");
    REQUIRE(tr("/home") == "/home");
    REQUIRE(tr("/tmp/a/../b") == "/tmp/a/../b");
    REQUIRE(tr("dust/data/x") == "dust/data/x");
    REQUIRE(tr("home/we/x") == "home/we/x");
    REQUIRE(tr("") == "");

    REQUIRE(rev(r) == "/home/we");
    REQUIRE(rev(r + "/dust/code/a.lua") == "/home/we/dust/code/a.lua");
    REQUIRE(rev(r + "x/y") == r + "x/y");
    REQUIRE(rev("/usr/lib") == "/usr/lib");
    for (const char* v : {"/home/we", "/home/we/dust", "/home/we/dust/data/s/p.pset"})
        REQUIRE(rev(tr(v)) == v);
}

TEST_CASE(".. escapes above the virtual home are rejected", "[root]") {
    const std::string& r = R();
    int rc = 0;
    errno = 0;
    REQUIRE(tr("/home/we/..", &rc) == "<error>");
    REQUIRE(rc == -1);
    REQUIRE(errno == EACCES);
    REQUIRE(tr("/home/we/dust/../../etc/passwd") == "<error>");
    REQUIRE(tr("/home/we/dust/../..") == "<error>");
    REQUIRE(tr("/home/we/../../..") == "<error>");
    REQUIRE(tr("/home/we/dust/..") == r);
    errno = 0;
    REQUIRE(access("/home/we/../../etc/passwd", F_OK) == -1);
    REQUIRE(errno == EACCES);
}

TEST_CASE("a symlink inside the home cannot be used to climb out with ..", "[root]") {
    const std::string& r = R();
    std::string v = fresh("symesc");
    std::string outside = make_temp_dir();
    REQUIRE(mkdir((outside + "/deep").c_str(), 0755) == 0);
    REQUIRE(symlink((outside + "/deep").c_str(), (v + "/esc").c_str()) == 0);
    // .. is resolved in the virtual path, before the kernel sees the link.
    REQUIRE(tr(v + "/esc/../x") == r + "/dust/symesc/x");
    REQUIRE(tr(v + "/esc/../../../../x") == "<error>");
    errno = 0;
    REQUIRE(open((v + "/esc/../../../../etc/passwd").c_str(), O_RDONLY) == -1);
    REQUIRE(errno == EACCES);
    // Following the link itself is allowed: this is not a sandbox.
    touch(outside + "/deep/f");
    REQUIRE(exists(v + "/esc/f"));
    remove_tree(outside);
}

TEST_CASE("lengths near PATH_MAX", "[root]") {
    const std::string& r = R();
    char out[PATH_MAX];
    // A virtual path whose translation is exactly PATH_MAX - 1 bytes fits.
    size_t rest = PATH_MAX - 1 - r.size() - 1; // minus the slash after the root
    std::string v = "/home/we/" + std::string(rest, 'a');
    REQUIRE(morns_path_translate(v.c_str(), out, sizeof out) == 1);
    REQUIRE(strlen(out) == PATH_MAX - 1);
    v += "a";
    errno = 0;
    REQUIRE(morns_path_translate(v.c_str(), out, sizeof out) == -1);
    REQUIRE(errno == ENAMETOOLONG);
    // An input of PATH_MAX bytes or more is too long for the kernel anyway.
    std::string huge = "/home/we/" + std::string(PATH_MAX, 'b');
    errno = 0;
    REQUIRE(morns_path_translate(huge.c_str(), out, sizeof out) == -1);
    REQUIRE(errno == ENAMETOOLONG);
    errno = 0;
    REQUIRE(open(huge.c_str(), O_RDONLY) == -1);
    REQUIRE(errno == ENAMETOOLONG);
    // Small output buffers.
    char small[16];
    errno = 0;
    REQUIRE(morns_path_translate("/home/we/dust/data/x", small, sizeof small) == -1);
    REQUIRE(errno == ENAMETOOLONG);
    REQUIRE(morns_path_reverse((r + "/" + std::string(PATH_MAX, 'c')).c_str(), out, sizeof out) ==
            -1);
}

TEST_CASE("interposed file calls reach the real root", "[root]") {
    const std::string& r = R();
    std::string v = fresh("calls");
    std::string real = r + "/dust/calls";

    REQUIRE(mkdir((v + "/data").c_str(), 0755) == 0);
    REQUIRE(exists(real + "/data"));
    REQUIRE(access((v + "/data").c_str(), F_OK) == 0);
    REQUIRE(faccessat(AT_FDCWD, (v + "/data").c_str(), F_OK, 0) == 0);
    REQUIRE(mkdirat(AT_FDCWD, (v + "/data2").c_str(), 0755) == 0);
    REQUIRE(exists(real + "/data2"));

    FILE* f = fopen((v + "/x").c_str(), "w");
    REQUIRE(f != nullptr);
    fputs("hello", f);
    REQUIRE(freopen((v + "/y").c_str(), "w", f) == f);
    fclose(f);
    REQUIRE(exists(real + "/x"));
    REQUIRE(exists(real + "/y"));
    f = fopen_extsn((v + "/e").c_str(), "w");
    REQUIRE(f != nullptr);
    fclose(f);
    REQUIRE(exists(real + "/e"));

    int fd = open((v + "/z").c_str(), O_CREAT | O_WRONLY, 0644);
    REQUIRE(fd >= 0);
    close(fd);
    REQUIRE(exists(real + "/z"));
    fd = openat(AT_FDCWD, (v + "/w").c_str(), O_CREAT | O_WRONLY, 0644);
    REQUIRE(fd >= 0);
    close(fd);
    REQUIRE(exists(real + "/w"));

    struct stat st;
    REQUIRE(stat((v + "/x").c_str(), &st) == 0);
    REQUIRE(st.st_size == 5);
    REQUIRE(lstat((v + "/x").c_str(), &st) == 0);
    REQUIRE(fstatat(AT_FDCWD, (v + "/x").c_str(), &st, 0) == 0);
    REQUIRE(truncate((v + "/x").c_str(), 2) == 0);
    REQUIRE(stat((real + "/x").c_str(), &st) == 0);
    REQUIRE(st.st_size == 2);

    DIR* d = opendir(v.c_str());
    REQUIRE(d != nullptr);
    int n = 0;
    while (struct dirent* e = readdir(d))
        n += e->d_name[0] != '.';
    closedir(d);
    REQUIRE(n == 7); // data data2 x y e z w

    REQUIRE(rename((v + "/x").c_str(), (v + "/x2").c_str()) == 0);
    REQUIRE(exists(real + "/x2"));
    REQUIRE(renameat(AT_FDCWD, (v + "/x2").c_str(), AT_FDCWD, (v + "/x3").c_str()) == 0);
    REQUIRE(exists(real + "/x3"));
    REQUIRE(unlink((v + "/x3").c_str()) == 0);
    REQUIRE(!exists(real + "/x3"));
    REQUIRE(unlinkat(AT_FDCWD, (v + "/w").c_str(), 0) == 0);
    REQUIRE(!exists(real + "/w"));
    REQUIRE(unlinkat(AT_FDCWD, (v + "/data2").c_str(), AT_REMOVEDIR) == 0);
    REQUIRE(!exists(real + "/data2"));
    REQUIRE(remove((v + "/y").c_str()) == 0);
    REQUIRE(!exists(real + "/y"));
    REQUIRE(mkdir((v + "/tmp").c_str(), 0755) == 0);
    REQUIRE(rmdir((v + "/tmp").c_str()) == 0);
    REQUIRE(!exists(real + "/tmp"));

    // chdir into the virtual home; relative paths then work in the real dir.
    char cwd[PATH_MAX];
    REQUIRE(getcwd(cwd, sizeof cwd) != nullptr);
    REQUIRE(chdir((v + "/data").c_str()) == 0);
    touch("rel");
    REQUIRE(exists(real + "/data/rel"));
    REQUIRE(chdir(cwd) == 0);
}

TEST_CASE("symlink and readlink use virtual targets", "[root]") {
    const std::string& r = R();
    std::string v = fresh("links");
    touch(v + "/target");
    REQUIRE(symlink((v + "/target").c_str(), (v + "/link").c_str()) == 0);
    // The kernel sees the real target, so the link resolves.
    char buf[PATH_MAX];
    ssize_t n = readlink((r + "/dust/links/link").c_str(), buf, sizeof buf);
    REQUIRE(n > 0);
    // From the main executable the target reads back virtual...
    REQUIRE(std::string(buf, (size_t)n) == v + "/target");
    // ...from another image it is the real target the kernel stores.
    n = other_image_readlink((v + "/link").c_str(), buf, sizeof buf);
    REQUIRE(n > 0);
    REQUIRE(std::string(buf, (size_t)n) == r + "/dust/links/target");
    REQUIRE(exists(v + "/link"));
    struct stat st;
    REQUIRE(stat((v + "/link").c_str(), &st) == 0); // follows to the real target
    // readlink truncates to the buffer, as libc does.
    char small[4];
    REQUIRE(readlink((v + "/link").c_str(), small, sizeof small) == 4);
    REQUIRE(std::string(small, 4) == "/hom");
}

TEST_CASE("realpath and glob results are reverse-translated", "[root]") {
    const std::string& r = R();
    std::string v = fresh("globs");
    touch(v + "/a.lua");
    touch(v + "/b.lua");

    char buf[PATH_MAX];
    REQUIRE(realpath((v + "/./a.lua").c_str(), buf) == buf);
    REQUIRE(std::string(buf) == v + "/a.lua");
    REQUIRE(realpath_plain((v + "/./a.lua").c_str(), buf) == buf);
    REQUIRE(std::string(buf) == v + "/a.lua");
    char* m = realpath(v.c_str(), nullptr);
    REQUIRE(m != nullptr);
    REQUIRE(std::string(m) == v);
    free(m);
    // A real path under the root also comes back virtual.
    REQUIRE(realpath((r + "/dust/globs/b.lua").c_str(), buf) == buf);
    REQUIRE(std::string(buf) == v + "/b.lua");
    // Outside the root: real.
    REQUIRE(realpath("/usr/bin", buf) == buf);
    REQUIRE(std::string(buf) == "/usr/bin");
    errno = 0;
    REQUIRE(realpath((v + "/missing").c_str(), buf) == nullptr);
    REQUIRE(errno == ENOENT);

    glob_t g;
    REQUIRE(glob((v + "/*.lua").c_str(), 0, nullptr, &g) == 0);
    REQUIRE(g.gl_pathc == 2);
    REQUIRE(std::string(g.gl_pathv[0]) == v + "/a.lua");
    REQUIRE(std::string(g.gl_pathv[1]) == v + "/b.lua");
    // GLOB_APPEND and gl_offs keep working with the rewritten entries.
    REQUIRE(glob((v + "/a*").c_str(), GLOB_APPEND, nullptr, &g) == 0);
    REQUIRE(g.gl_pathc == 3);
    REQUIRE(std::string(g.gl_pathv[2]) == v + "/a.lua");
    globfree(&g);
    glob_t g2;
    g2.gl_offs = 2;
    REQUIRE(glob((v + "/b*").c_str(), GLOB_DOOFFS, nullptr, &g2) == 0);
    REQUIRE(g2.gl_pathv[0] == nullptr);
    REQUIRE(std::string(g2.gl_pathv[2]) == v + "/b.lua");
    globfree(&g2);
    // A pattern that climbs out matches nothing.
    glob_t g3;
    REQUIRE(glob("/home/we/../../*", 0, nullptr, &g3) == GLOB_NOMATCH);
    globfree(&g3);
}

namespace {
std::string glob_err_path;
int glob_err(const char* path, int) {
    glob_err_path = path;
    return 0;
}
} // namespace

TEST_CASE("glob's errfunc gets the virtual path", "[root]") {
    std::string v = fresh("globerr");
    REQUIRE(mkdir((v + "/locked").c_str(), 0000) == 0);
    glob_t g;
    glob((v + "/locked/*").c_str(), 0, glob_err, &g);
    globfree(&g);
    chmod((R() + "/dust/globerr/locked").c_str(), 0755);
    REQUIRE(glob_err_path == v + "/locked/"); // libc passes the dir with a slash
}

TEST_CASE("dlopen goes through the translator and leaves a dlerror", "[root]") {
    (void)dlerror();
    REQUIRE(dlopen("/home/we/dust/nope.so", RTLD_NOW) == nullptr);
    const char* e = dlerror();
    REQUIRE(e != nullptr);
    REQUIRE(std::string(e).find("nope.so") != std::string::npos);
    REQUIRE(dlopen("/home/we/../../nope2.so", RTLD_NOW) == nullptr);
    e = dlerror();
    REQUIRE(e != nullptr);
    REQUIRE(std::string(e).find("nope2.so") != std::string::npos);
}

TEST_CASE("getenv(HOME) is virtual for the main executable only", "[root]") {
    const std::string& r = R();
    REQUIRE(std::string(getenv("HOME")) == "/home/we");
    REQUIRE(getenv("MORNS_SURELY_UNSET_115") == nullptr);
    // The environ keeps the real root, and so do other images and children.
    REQUIRE(env_value("HOME") == r);
    REQUIRE(std::string(other_image_getenv_home()) == r);
    char buf[PATH_MAX];
    REQUIRE(other_image_realpath(r.c_str(), buf) == buf);
    REQUIRE(std::string(buf) == r);
    std::string cmd = "test \"$HOME\" = '" + r + "'";
    REQUIRE(system(cmd.c_str()) == 0);
}

TEST_CASE("translation is thread-safe", "[root]") {
    const std::string& r = R();
    std::string v = fresh("threads");
    std::atomic<int> bad{0};
    std::vector<std::thread> ts;
    for (int i = 0; i < 8; i++) {
        ts.emplace_back([&, i] {
            for (int k = 0; k < 200; k++) {
                std::string p = v + "/t" + std::to_string(i) + "_" + std::to_string(k);
                char out[PATH_MAX];
                if (morns_path_translate(p.c_str(), out, sizeof out) != 1 ||
                    std::string(out) != r + p.substr(8))
                    bad++;
                FILE* f = fopen(p.c_str(), "w");
                if (!f) {
                    bad++;
                    continue;
                }
                fclose(f);
                char rp[PATH_MAX];
                if (!realpath(p.c_str(), rp) || std::string(rp) != p)
                    bad++;
                if (strcmp(getenv("HOME"), "/home/we") != 0)
                    bad++;
            }
        });
    }
    for (auto& t : ts)
        t.join();
    REQUIRE(bad == 0);
    glob_t g;
    REQUIRE(glob((v + "/t*").c_str(), 0, nullptr, &g) == 0);
    REQUIRE(g.gl_pathc == 8 * 200);
    globfree(&g);
}

// --- [home]

TEST_CASE("home_init fills the root layout and the environment", "[home]") {
    std::string tmp = make_temp_dir();
    const std::string r = tmp + "/sub/root";
    // A non-canonical spelling of the root is canonicalized.
    REQUIRE(home_init((tmp + "/sub/../sub/root").c_str()) == 0);
    REQUIRE(std::string(home_real_root()) == r);
    REQUIRE(home_real_root() == morns_path_root());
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
    REQUIRE(env_value("HOME") == r);
    std::string path = env_value("PATH");
    REQUIRE(path.rfind(std::string(MORNS_REPO_DIR) + "/shims/bin:", 0) == 0);

    // Idempotent: the same root again keeps everything and adds no PATH copy,
    // also when spelled as the virtual home.
    REQUIRE(home_init(r.c_str()) == 0);
    REQUIRE(home_init("/home/we") == 0);
    REQUIRE(env_value("PATH") == path);
    REQUIRE(std::string(home_real_root()) == r);
    // Another root is refused: the root is write-once.
    REQUIRE(home_init((tmp + "/other").c_str()) == -1);
    REQUIRE(std::string(home_real_root()) == r);

    // Script paths as Lua should see them.
    char out[PATH_MAX];
    REQUIRE(home_script_path("foo", "ignored", out, sizeof out) == 0);
    REQUIRE(std::string(out) == "/home/we/dust/code/foo/foo.lua");
    REQUIRE(mkdir((r + "/dust/code/bar").c_str(), 0755) == 0);
    touch(r + "/dust/code/bar/bar.lua");
    std::string spelled = tmp + "/sub/../sub/root/dust/code/bar/bar.lua";
    REQUIRE(home_script_path(spelled.c_str(), spelled.c_str(), out, sizeof out) == 0);
    REQUIRE(std::string(out) == "/home/we/dust/code/bar/bar.lua");
    REQUIRE(home_script_path("/nope/x.lua", "/nope/x.lua", out, sizeof out) == 0);
    REQUIRE(std::string(out) == "/nope/x.lua");
    char tiny[8];
    REQUIRE(home_script_path("foo", "foo", tiny, sizeof tiny) == -1);
    remove_tree(tmp);
}
