// engine/sc_host/sclang_child.h: the sclang child process (ADR 0002, DESIGN
// §5.6): sclang runs out of process and talks to the embedded World over
// localhost OSC, isolated from the user's own SuperCollider.
// Belongs here: writing sclang_conf.yaml, the child's environment, spawning,
// polling, killing and reaping it, its log.
// Not here: the World (-> scsynth_world.h), what the script does (-> the .scd).
// Used by: morns-sc-spike's --sclang mode (ticket #70); later the engine (M2).
#pragma once

#include <memory>
#include <string>
#include <sys/types.h>
#include <vector>

namespace morns::sc_host {

struct SclangOptions {
    std::string script;            // the .scd file sclang runs
    std::vector<std::string> args; // after the script: thisProcess.argv
    std::string sclang;            // the binary; default: default_sclang()
    std::string class_library;     // the only include path; default: default_sclang_class_library()
    // A private dir the child owns: sclang_conf.yaml, HOME, XDG_{DATA,CONFIG,CACHE}_HOME
    // and sclang.log go under it. Created if missing.
    std::string work_dir;
};

// Writes <dir>/sclang_conf.yaml: excludeDefaultPaths true and one include
// path, `class_library`, so no user or system Extensions load. False with
// `error` set if it cannot be written.
bool write_sclang_conf(const std::string& dir, const std::string& class_library,
                       std::string& error);

// One running sclang. Started as
//   sclang -D -l <work_dir>/sclang_conf.yaml <script> <args...>
// with stdin from /dev/null, stdout and stderr to <work_dir>/sclang.log, in
// its own process group, and an environment of only PATH, HOME and the XDG
// dirs (all under work_dir), so neither the user's startup.scd nor their
// Extensions or quarks load. The destructor kills (SIGKILL) and reaps a
// child that is still running.
class SclangChild {
  public:
    // nullptr with `error` set if the config or log cannot be written or the
    // spawn fails.
    static std::unique_ptr<SclangChild> start(const SclangOptions& options, std::string& error);
    ~SclangChild();
    SclangChild(const SclangChild&) = delete;
    SclangChild& operator=(const SclangChild&) = delete;

    // True once the child has exited (reaped; does not block). exit_code()
    // is then its exit status, or 128 + signal if a signal ended it.
    bool poll();
    // SIGKILL to the child's process group, then reap it.
    void kill();
    bool exited() const { return exited_; }
    int exit_code() const { return exit_code_; }
    pid_t pid() const { return pid_; }
    const std::string& log_path() const { return log_path_; }
    std::string read_log() const; // the log so far

  private:
    SclangChild() = default;
    pid_t pid_ = -1;
    bool exited_ = false;
    int exit_code_ = -1;
    std::string log_path_;
};

// The sclang binary and class library compiled in from the dependency cache.
const char* default_sclang();
const char* default_sclang_class_library();

} // namespace morns::sc_host
