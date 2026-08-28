#pragma once

#include <string>
#include <vector>

// Result of running the personal-data modules. `names` and `lines` are
// parallel vectors: `lines[i]` holds the output lines of module `names[i]`.
struct ModuleResult {
    std::vector<std::string> names;               // modules that produced output
    std::vector<std::vector<std::string>> lines;  // output lines per module
};

// Config directory: $XDG_CONFIG_HOME/zazaki_fetch, else $HOME/.config/zazaki_fetch.
std::string config_dir();

// First-run scaffolding: create the config dir with a modules/ subdir and
// write a commented sample executable module (only when the dir was created).
void ensure_config_dir(const std::string& dir);

// List regular, executable module files, sorted lexicographically by name.
// Names starting with '_' or '.' are skipped.
std::vector<std::string> scan_modules(const std::string& dir);

// Run every module in <dir>/modules. Each module gets a 2-second watchdog
// (SIGALRM in the child); non-zero exits and timeouts are skipped silently.
ModuleResult run_modules(const std::string& dir);
