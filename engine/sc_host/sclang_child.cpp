// engine/sc_host/sclang_child.cpp: see sclang_child.h.
#include "sc_host/sclang_child.h"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace morns::sc_host {

const char* default_sclang() {
    return MORNS_SC_SCLANG;
}

const char* default_sclang_class_library() {
    return MORNS_SC_CLASS_LIBRARY;
}

bool write_sclang_conf(const std::string& dir, const std::string& class_library,
                       std::string& error) {
    const std::string path = dir + "/sclang_conf.yaml";
    std::ofstream f(path);
    // Quoted: the path may hold spaces; YAML double quotes escape \ and ".
    std::string quoted;
    for (char c : class_library) {
        if (c == '"' || c == '\\')
            quoted += '\\';
        quoted += c;
    }
    f << "includePaths:\n  - \"" << quoted << "\"\nexcludePaths: []\n"
      << "postInlineWarnings: false\nexcludeDefaultPaths: true\n";
    f.close();
    if (!f) {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

std::unique_ptr<SclangChild> SclangChild::start(const SclangOptions& o, std::string& error) {
    namespace fs = std::filesystem;
    const std::string sclang = o.sclang.empty() ? default_sclang() : o.sclang;
    const std::string classlib =
        o.class_library.empty() ? default_sclang_class_library() : o.class_library;
    if (o.work_dir.empty()) {
        error = "sclang: no work dir";
        return nullptr;
    }
    std::error_code ec;
    const std::string home = o.work_dir + "/home";
    for (const char* sub : {"/home", "/xdg/data", "/xdg/config", "/xdg/cache"})
        fs::create_directories(o.work_dir + sub, ec);
    if (ec) {
        error = "cannot create " + o.work_dir + ": " + ec.message();
        return nullptr;
    }
    if (!write_sclang_conf(o.work_dir, classlib, error))
        return nullptr;

    std::unique_ptr<SclangChild> child(new SclangChild());
    child->log_path_ = o.work_dir + "/sclang.log";

    std::vector<std::string> args = {sclang, "-D", "-l", o.work_dir + "/sclang_conf.yaml",
                                     o.script};
    args.insert(args.end(), o.args.begin(), o.args.end());
    std::vector<std::string> env = {
        "PATH=/usr/bin:/bin",
        "HOME=" + home,
        "XDG_DATA_HOME=" + o.work_dir + "/xdg/data",
        "XDG_CONFIG_HOME=" + o.work_dir + "/xdg/config",
        "XDG_CACHE_HOME=" + o.work_dir + "/xdg/cache",
    };
    if (const char* tmp = getenv("TMPDIR"))
        env.push_back(std::string("TMPDIR=") + tmp);
    std::vector<char*> argv, envp;
    for (auto& a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);
    for (auto& e : env)
        envp.push_back(e.data());
    envp.push_back(nullptr);

    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&fa);
    posix_spawnattr_init(&attr);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, child->log_path_.c_str(), O_WRONLY | O_CREAT | O_TRUNC,
                                     0644);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    // Its own process group, so kill() reaches anything sclang starts.
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attr, 0);
    pid_t pid = -1;
    int rc = posix_spawn(&pid, sclang.c_str(), &fa, &attr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&attr);
    if (rc != 0) {
        error = "cannot start " + sclang + ": " + std::strerror(rc);
        return nullptr;
    }
    child->pid_ = pid;
    return child;
}

SclangChild::~SclangChild() {
    if (pid_ > 0 && !exited_)
        kill();
}

bool SclangChild::poll() {
    if (exited_ || pid_ <= 0)
        return exited_;
    int status = 0;
    pid_t r = waitpid(pid_, &status, WNOHANG);
    if (r == pid_) {
        exited_ = true;
        exit_code_ = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    } else if (r < 0 && errno == ECHILD) {
        exited_ = true; // reaped elsewhere; status unknown
    }
    return exited_;
}

void SclangChild::kill() {
    if (pid_ <= 0 || exited_)
        return;
    ::kill(-pid_, SIGKILL);
    ::kill(pid_, SIGKILL);
    int status = 0;
    while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
    }
    exited_ = true;
    exit_code_ = 128 + SIGKILL;
}

std::string SclangChild::read_log() const {
    std::ifstream f(log_path_, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

} // namespace morns::sc_host
