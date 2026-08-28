#include "modules.h"

#include <dirent.h>
#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr char kSampleName[] = "00-example.sh";
constexpr int kModuleTimeoutSec = 2;  // watchdog: SIGALRM kills the child

// Best-effort home directory: $HOME, then passwd entry, then ".".
std::string home_dir() {
    const char* home = std::getenv("HOME");
    if (home != nullptr && *home != '\0') return home;
    struct passwd* pw = getpwuid(getuid());
    if (pw != nullptr && pw->pw_dir != nullptr) return pw->pw_dir;
    return ".";
}

// Write the commented sample module and mark it executable.
void write_sample_module(const std::string& path) {
    std::ofstream out(path);
    if (!out) return;
    out << R"EOF(#!/usr/bin/env bash
# ============================================================
# zazaki_fetch module - example
# ------------------------------------------------------------
# Convention:
#   * Every regular, executable file in ~/.config/zazaki_fetch/modules/
#     is run on startup; its stdout is shown in the info column.
#   * Prefix names with two digits + a dash for ordering (00-*, 01-*).
#   * Names starting with '_' or '.' are ignored.
#   * Trailing blank lines are trimmed; stderr is discarded.
#   * Exit 0 to keep the output. Any non-zero exit or a 2-second
#     timeout discards the module silently.
# ============================================================

echo "TODO: buy milk"
echo "TODO: water the plants"
echo "TODO: call mom"
)EOF";
    out.close();
    chmod(path.c_str(), 0755);
}

}  // namespace

std::string config_dir() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg != nullptr && *xdg != '\0') return std::string(xdg) + "/zazaki_fetch";
    return home_dir() + "/.config/zazaki_fetch";
}

void ensure_config_dir(const std::string& dir) {
    bool created = false;
    if (mkdir(dir.c_str(), 0755) != 0) {
        if (errno == ENOENT) {
            // Parent (.config) missing: create it once, then retry.
            size_t slash = dir.find_last_of('/');
            if (slash != std::string::npos && slash > 0) {
                mkdir(dir.substr(0, slash).c_str(), 0755);
            }
            created = (mkdir(dir.c_str(), 0755) == 0);
        }
    } else {
        created = true;
    }

    std::string mods = dir + "/modules";
    if (mkdir(mods.c_str(), 0755) != 0 && errno != EEXIST) return;

    // Only scaffold the sample on first run (dir freshly created by us).
    if (created) {
        std::string sample = mods + "/" + kSampleName;
        if (access(sample.c_str(), F_OK) != 0) write_sample_module(sample);
    }
}

std::vector<std::string> scan_modules(const std::string& dir) {
    std::vector<std::string> result;
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return result;

    while (struct dirent* e = readdir(d)) {
        std::string name = e->d_name;
        // Skip dotfiles, "." / "..", and underscore-prefixed names.
        if (name.empty() || name[0] == '_' || name[0] == '.') continue;

        std::string path = dir + "/" + name;
        struct stat st;
        if (stat(path.c_str(), &st) != 0) continue;
        if (!S_ISREG(st.st_mode)) continue;          // regular files only
        if (access(path.c_str(), X_OK) != 0) continue;  // executable only
        result.push_back(name);
    }
    closedir(d);

    std::sort(result.begin(), result.end());
    return result;
}

ModuleResult run_modules(const std::string& dir) {
    ModuleResult result;
    std::string mods_dir = dir + "/modules";
    std::vector<std::string> names = scan_modules(mods_dir);

    for (const std::string& name : names) {
        std::string path = mods_dir + "/" + name;

        int pipefd[2];
        if (pipe(pipefd) != 0) continue;

        pid_t pid = fork();
        if (pid < 0) {
            close(pipefd[0]);
            close(pipefd[1]);
            continue;
        }

        if (pid == 0) {
            // Child: redirect stdout into the pipe, silence stderr,
            // arm the 2s watchdog, and exec directly (shebang handled
            // by the kernel).
            close(pipefd[0]);
            dup2(pipefd[1], STDOUT_FILENO);
            close(pipefd[1]);
            int devnull = open("/dev/null", O_WRONLY);
            if (devnull >= 0) {
                dup2(devnull, STDERR_FILENO);
                close(devnull);
            }
            alarm(kModuleTimeoutSec);
            char* argv[2];
            argv[0] = const_cast<char*>(path.c_str());
            argv[1] = nullptr;
            execv(path.c_str(), argv);
            _exit(127);  // exec failed (e.g. missing interpreter)
        }

        // Parent: wait for the child, then drain its stdout.
        close(pipefd[1]);
        int status = 0;
        bool waited = false;
        while (true) {
            pid_t r = waitpid(pid, &status, 0);
            if (r == pid) {
                waited = true;
                break;
            }
            if (r < 0 && errno != EINTR) break;
        }

        std::string output;
        char buf[4096];
        while (true) {
            ssize_t n = read(pipefd[0], buf, sizeof(buf));
            if (n > 0) {
                output.append(buf, static_cast<size_t>(n));
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        close(pipefd[0]);

        // Skip silently on failure or timeout (SIGALRM -> WIFSIGNALED).
        if (!waited || !WIFEXITED(status) || WEXITSTATUS(status) != 0) continue;

        // Trim trailing newlines; empty output means nothing to show.
        while (!output.empty() &&
               (output.back() == '\n' || output.back() == '\r')) {
            output.pop_back();
        }
        if (output.empty()) continue;

        // Split into lines.
        std::vector<std::string> lines;
        std::string cur;
        for (char c : output) {
            if (c == '\n') {
                lines.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        if (!cur.empty()) lines.push_back(cur);

        result.names.push_back(name);
        result.lines.push_back(std::move(lines));
    }

    return result;
}
