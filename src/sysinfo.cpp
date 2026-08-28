#include "sysinfo.h"

#include <dirent.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

// Read an entire file into a string; empty string on any failure.
std::string read_file(const std::string& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Strip leading/trailing whitespace.
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Last path component ("/bin/zsh" -> "zsh").
std::string file_basename(const std::string& path) {
    size_t pos = path.find_last_of('/');
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

// Value of "KEY=..." in a KEY=value style file (os-release). Unquotes values.
std::string key_value(const std::string& text, const std::string& key) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind(key + "=", 0) == 0) {
            std::string value = line.substr(key.size() + 1);
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
                value = value.substr(1, value.size() - 2);
            }
            return value;
        }
    }
    return {};
}

}  // namespace

SystemInfo collect_system_info() {
    SystemInfo si;

    // user@host: passwd entry + gethostname.
    {
        struct passwd* pw = getpwuid(getuid());
        if (pw != nullptr && pw->pw_name != nullptr) {
            char hostname[256] = {0};
            if (gethostname(hostname, sizeof(hostname) - 1) == 0) {
                si.user_host = std::string(pw->pw_name) + "@" + hostname;
            }
        }
    }

    // OS: PRETTY_NAME from /etc/os-release, fallback to uname -s.
    {
        std::string pretty = key_value(read_file("/etc/os-release"), "PRETTY_NAME");
        if (!pretty.empty()) {
            si.os = pretty;
        } else {
            struct utsname un;
            if (uname(&un) == 0) si.os = un.sysname;
        }
    }

    // Kernel: uname -r.
    {
        struct utsname un;
        if (uname(&un) == 0) si.kernel = un.release;
    }

    // Uptime: /proc/uptime (seconds); format "X days, Y hours, Z min",
    // omitting units that are zero.
    {
        std::string text = read_file("/proc/uptime");
        double seconds = 0.0;
        std::istringstream(text) >> seconds;
        if (seconds > 0) {
            long long s = static_cast<long long>(seconds);
            long long days = s / 86400;
            long long hours = (s % 86400) / 3600;
            long long mins = (s % 3600) / 60;
            std::string out;
            if (days > 0) out += std::to_string(days) + " days, ";
            if (hours > 0) out += std::to_string(hours) + " hours, ";
            out += std::to_string(mins) + " min";
            si.uptime = out;
        }
    }

    // Shell: basename of pw_shell.
    {
        struct passwd* pw = getpwuid(getuid());
        if (pw != nullptr && pw->pw_shell != nullptr && *pw->pw_shell != '\0') {
            si.shell = file_basename(pw->pw_shell);
        }
    }

    // CPU: first "model name" (dedup) + count of "processor" lines.
    {
        std::string text = read_file("/proc/cpuinfo");
        if (!text.empty()) {
            std::istringstream in(text);
            std::string line;
            bool model_found = false;
            int cores = 0;
            while (std::getline(in, line)) {
                if (!model_found && line.rfind("model name", 0) == 0) {
                    size_t colon = line.find(':');
                    if (colon != std::string::npos) {
                        si.cpu = trim(line.substr(colon + 1));
                        model_found = true;
                    }
                }
                if (line.rfind("processor", 0) == 0) ++cores;
            }
            if (cores > 0) si.cpu_cores = std::to_string(cores);
        }
    }

    // Memory: MemTotal / MemAvailable in kB from /proc/meminfo.
    {
        std::string text = read_file("/proc/meminfo");
        long long total_kb = -1, avail_kb = -1;
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("MemTotal:", 0) == 0) {
                std::istringstream(line.substr(9)) >> total_kb;
            } else if (line.rfind("MemAvailable:", 0) == 0) {
                std::istringstream(line.substr(14)) >> avail_kb;
            }
        }
        if (total_kb > 0 && avail_kb >= 0) {
            long long used_kb = total_kb - avail_kb;
            si.memory = std::to_string(used_kb / 1024) + " MiB / " +
                        std::to_string(total_kb / 1024) + " MiB";
        }
    }

    // Disk: statvfs("/"), used/total in GiB (1 decimal) plus percent.
    {
        struct statvfs sv;
        if (statvfs("/", &sv) == 0 && sv.f_blocks > 0) {
            long double total = static_cast<long double>(sv.f_blocks) * sv.f_frsize;
            long double avail = static_cast<long double>(sv.f_bavail) * sv.f_frsize;
            long double used = total - avail;
            long double gib = 1024.0L * 1024 * 1024;
            int percent = static_cast<int>(std::llround((used * 100.0L) / total));
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%.1Lf GiB / %.1Lf GiB (%d%%)",
                          used / gib, total / gib, percent);
            si.disk = buf;
        }
    }

    // Terminal: $TERM, fallback "unknown".
    {
        const char* term = std::getenv("TERM");
        si.terminal = (term != nullptr && *term != '\0') ? term : "unknown";
    }

    // WM/DE: XDG_CURRENT_DESKTOP, else DESKTOP_SESSION, else "None".
    {
        const char* xdg = std::getenv("XDG_CURRENT_DESKTOP");
        const char* ds = std::getenv("DESKTOP_SESSION");
        if (xdg != nullptr && *xdg != '\0') {
            si.wm_de = xdg;
        } else if (ds != nullptr && *ds != '\0') {
            si.wm_de = ds;
        } else {
            si.wm_de = "None";
        }
    }

    // Packages: Arch counts installed packages as entries under
    // /var/lib/pacman/local (fast; no pacman subprocess).
    {
        int count = 0;
        DIR* d = opendir("/var/lib/pacman/local");
        if (d != nullptr) {
            while (struct dirent* e = readdir(d)) {
                if (e->d_name[0] != '.') ++count;
            }
            closedir(d);
        }
        if (count > 0) si.packages = std::to_string(count) + " (pacman)";
    }

    // GPU: first DRM card's vendor id (WSL2 typically shows Microsoft Basic).
    {
        DIR* d = opendir("/sys/class/drm");
        if (d != nullptr) {
            while (struct dirent* e = readdir(d)) {
                if (std::string(e->d_name).rfind("card", 0) != 0) continue;
                const std::string vendor =
                    trim(read_file("/sys/class/drm/" + std::string(e->d_name) +
                                   "/device/vendor"));
                if (vendor.empty()) continue;
                unsigned long vid = 0;
                try {
                    vid = std::stoul(vendor, nullptr, 0);
                } catch (...) {
                    vid = 0;
                }
                switch (vid) {
                    case 0x8086: si.gpu = "Intel"; break;
                    case 0x10de: si.gpu = "NVIDIA"; break;
                    case 0x1002: si.gpu = "AMD/ATI"; break;
                    case 0x1414: si.gpu = "Microsoft Basic Render Driver"; break;
                    default: {
                        std::ostringstream ss;
                        ss << "0x" << std::hex << vid;
                        si.gpu = ss.str();
                    }
                }
                break;  // first card only
            }
            closedir(d);
        }
        if (si.gpu == "N/A") si.gpu = "None";
    }

    // Resolution: terminal size in characters (cols x rows).
    {
        struct winsize ws;
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
            si.resolution = std::to_string(ws.ws_col) + "x" +
                            std::to_string(ws.ws_row);
        }
    }

    return si;
}
