#pragma once

#include <string>

// Collected system information. Every field defaults to "N/A" so that any
// individual read failure degrades gracefully without crashing.
struct SystemInfo {
    std::string user_host = "N/A";  // user@host
    std::string os = "N/A";         // PRETTY_NAME from /etc/os-release
    std::string kernel = "N/A";     // uname -r
    std::string uptime = "N/A";     // "X days, Y hours, Z min"
    std::string shell = "N/A";      // basename of login shell
    std::string cpu = "N/A";        // deduplicated "model name"
    std::string cpu_cores = "N/A";  // count of "processor" lines
    std::string memory = "N/A";     // "used MiB / total MiB"
    std::string disk = "N/A";       // "used GiB / total GiB (percent%)"
    std::string terminal = "N/A";   // $TERM
    std::string wm_de = "N/A";      // desktop environment / window manager
    std::string packages = "N/A";   // installed package count
    std::string gpu = "N/A";        // GPU vendor / model
    std::string resolution = "N/A"; // terminal "cols x rows"
};

// Collect all system information. Never throws; each item falls back to "N/A".
SystemInfo collect_system_info();
