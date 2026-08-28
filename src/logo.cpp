#include "logo.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace {

// Built-in fallback "zazaki" ASCII-art logo (used when <config_dir>/logo.txt
// is missing). Large block letters built from solid "█" glyphs: 7 rows tall,
// every row exactly 46 columns wide (display width, < 48), so it fills the
// left half of the terminal with system info on the right.
const std::vector<std::string> kDefaultLogo = {
    "██████    ██    ██████    ██    █    █   ████ ",
    "    ██   █  █       ██   █  █   █   █     ██  ",
    "   ██   █    █     ██   █    █  █  █      ██  ",
    "  ██    ██████    ██    ██████  █ █       ██  ",
    " ██     █    █   ██     █    █  ██        ██  ",
    "██      █    █  ██      █    █  █  █      ██  ",
    "██████  █    █  ██████  █    █  █   █    ████ ",
};

// Read all lines of a text file; empty vector on any failure.
std::vector<std::string> read_logo_file(const std::string& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) lines.push_back(line);
    return lines;
}

// RNG seeded once per process; falls back to a fixed seed if the platform's
// random_device is unusable.
std::mt19937& rng() {
    static std::mt19937 gen = [] {
        try {
            return std::mt19937(std::random_device{}());
        } catch (...) {
            return std::mt19937(0x5eedu);
        }
    }();
    return gen;
}

// True when the file name ends in an extension chafa can decode.
bool has_image_extension(const std::string& name) {
    static const char* kExts[] = {".png", ".jpg", ".jpeg", ".gif", ".webp",
                                  ".bmp", ".tif", ".tiff", ".svg"};
    std::string lower = name;
    for (char& c : lower) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    for (const char* ext : kExts) {
        const size_t elen = std::strlen(ext);
        if (lower.size() >= elen &&
            lower.compare(lower.size() - elen, elen, ext) == 0) {
            return true;
        }
    }
    return false;
}

}  // namespace

Logo load_logo(const std::string& config_dir) {
    // 1. <config_dir>/logo.txt (user-provided text logo).
    std::vector<std::string> lines = read_logo_file(config_dir + "/logo.txt");
    if (!lines.empty()) {
        Logo text;
        text.lines = std::move(lines);
        return text;
    }

    // 2. Built-in "zazaki" block-letter banner.
    Logo text;
    text.lines = kDefaultLogo;
    return text;
}

std::string pick_logo_image(const std::string& config_dir) {
    const std::string logos_dir = config_dir + "/logos";
    DIR* d = opendir(logos_dir.c_str());
    if (d == nullptr) return {};

    std::vector<std::string> files;
    while (struct dirent* e = readdir(d)) {
        std::string name = e->d_name;
        if (name.empty() || name[0] == '.' || name[0] == '_') continue;
        if (!has_image_extension(name)) continue;
        std::string path = logos_dir + "/" + name;
        struct stat st;
        if (stat(path.c_str(), &st) != 0) continue;
        if (!S_ISREG(st.st_mode)) continue;
        files.push_back(path);
    }
    closedir(d);
    if (files.empty()) return {};

    std::sort(files.begin(), files.end());  // deterministic order
    std::uniform_int_distribution<size_t> dist(0, files.size() - 1);
    return files[dist(rng())];
}
