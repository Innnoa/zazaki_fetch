#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "logo.h"
#include "modules.h"
#include "sixel.h"
#include "sysinfo.h"

namespace {

// ANSI escapes are emitted only when stdout is a TTY.
const std::string kReset = "\x1b[0m";
const std::string kLabelColor = "\x1b[1;34m";  // bold blue for labels
const std::string kDim = "\x1b[2m";            // dimmed separators

// A literary quote: text | author | work, one line per entry in
// <config_dir>/quotes.txt.
struct Quote {
    std::string text;
    std::string author;
    std::string work;
};

// Pick quotes in ROTATION (not random): the index of the last shown line is
// persisted in <config_dir>/.quote_index so each run advances to the next
// quote, cycling through the file.
bool load_random_quote(const std::string& config_dir, Quote& out) {
    std::ifstream in(config_dir + "/quotes.txt");
    if (!in) return false;
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty()) lines.push_back(line);
    }
    if (lines.empty()) return false;

    size_t idx = 0;
    {
        std::ifstream idx_in(config_dir + "/.quote_index");
        idx_in >> idx;
    }
    const std::string& picked = lines[idx % lines.size()];
    {
        std::ofstream idx_out(config_dir + "/.quote_index");
        idx_out << (idx + 1);
    }

    std::istringstream ss(picked);
    std::string parts[3];
    for (int i = 0; i < 3; ++i) std::getline(ss, parts[i], '|');
    if (parts[0].empty()) return false;
    out.text = parts[0];
    out.author = parts[1];
    out.work = parts[2];
    return true;
}

// Display width of a Unicode code point: 2 columns for CJK/wide glyphs
// (full-width), 1 for everything else.
int char_width(unsigned int cp) {
    if (cp >= 0x1100 && cp <= 0x115F) return 2;  // Hangul Jamo
    if (cp >= 0x2E80 && cp <= 0x303E) return 2;  // CJK radicals/symbols
    if (cp >= 0x3041 && cp <= 0x33FF) return 2;  // kana, CJK compat
    if (cp >= 0x3400 && cp <= 0x4DBF) return 2;  // CJK ext A
    if (cp >= 0x4E00 && cp <= 0x9FFF) return 2;  // CJK unified
    if (cp >= 0xA000 && cp <= 0xA4CF) return 2;  // Yi
    if (cp >= 0xAC00 && cp <= 0xD7A3) return 2;  // Hangul syllables
    if (cp >= 0xF900 && cp <= 0xFAFF) return 2;  // CJK compat
    if (cp >= 0xFE30 && cp <= 0xFE4F) return 2;  // CJK compat forms
    if (cp >= 0xFF00 && cp <= 0xFF60) return 2;  // fullwidth forms
    if (cp >= 0xFFE0 && cp <= 0xFFE6) return 2;
    return 1;
}

// Wrap text into lines of at most max_cols DISPLAY columns (UTF-8 aware,
// CJK = 2 columns), splitting at character boundaries. Used for quotes so
// long ones are shown in full across multiple lines instead of being
// truncated with "…".
std::vector<std::string> wrap_utf8(const std::string& s, size_t max_cols) {
    std::vector<std::string> lines;
    std::string cur;
    size_t cols = 0;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 1;
        unsigned int cp = c;
        if (c >= 0xF0 && i + 3 < s.size()) {
            len = 4;
            cp = (static_cast<unsigned int>(c & 0x07) << 18) |
                 (static_cast<unsigned int>(s[i + 1] & 0x3F) << 12) |
                 (static_cast<unsigned int>(s[i + 2] & 0x3F) << 6) |
                 static_cast<unsigned int>(s[i + 3] & 0x3F);
        } else if (c >= 0xE0 && i + 2 < s.size()) {
            len = 3;
            cp = (static_cast<unsigned int>(c & 0x0F) << 12) |
                 (static_cast<unsigned int>(s[i + 1] & 0x3F) << 6) |
                 static_cast<unsigned int>(s[i + 2] & 0x3F);
        } else if (c >= 0xC0 && i + 1 < s.size()) {
            len = 2;
            cp = (static_cast<unsigned int>(c & 0x1F) << 6) |
                 static_cast<unsigned int>(s[i + 1] & 0x3F);
        }
        const int w = char_width(cp);
        if (cols + w > max_cols && !cur.empty()) {
            lines.push_back(cur);
            cur.clear();
            cols = 0;
        }
        cur.append(s, i, len);
        cols += w;
        i += len;
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

// Right-column label padded to a fixed width (10 chars), e.g. "OS:".
std::string padded_label(const std::string& label) {
    std::string out = label;
    while (out.size() < 10) out.push_back(' ');
    return out;
}

// True when a "chafa" executable is on PATH (used to render pixel images).
bool chafa_available() {
    const char* path = std::getenv("PATH");
    if (path == nullptr) return false;
    std::string p(path);
    size_t start = 0;
    while (true) {
        const size_t colon = p.find(':', start);
        const std::string dir =
            p.substr(start, colon == std::string::npos
                                ? std::string::npos
                                : colon - start);
        if (!dir.empty() && access((dir + "/chafa").c_str(), X_OK) == 0) {
            return true;
        }
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    const bool tty = isatty(STDOUT_FILENO) == 1;

    // Optional layout overrides: --compact / --full force the compact or the
    // full info column regardless of viewport height; --no-clear skips the
    // automatic screen clear.
    bool force_compact = false;
    bool force_full = false;
    bool no_clear = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--compact") force_compact = true;
        if (a == "--full") force_full = true;
        if (a == "--no-clear") no_clear = true;
    }

    // 1. Collect everything.
    SystemInfo si = collect_system_info();
    const std::string dir = config_dir();
    ensure_config_dir(dir);
    ModuleResult mods = run_modules(dir);
    Logo logo = load_logo(dir);               // text logo (logo.txt / built-in)
    std::string img_path = pick_logo_image(dir);  // optional image for chafa

    // 2. Build the right column: grouped system info, modules, palette.
    //    On short viewports the groups and palette are dropped so the whole
    //    block plus the shell prompt stays within the viewport — any scroll
    //    would make Windows Terminal drop the Sixel image (conpty #6566).
    int view_rows = 0;
    if (tty) {
        struct winsize ws;
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0) {
            view_rows = static_cast<int>(ws.ws_row);
        }
    }
    // Default to the compact info column (no group headers / palette) for a
    // tighter output; --full opts back into the complete layout. Group
    // headers and palette take 4 extra rows.
    const bool compact = tty && !force_full;

    std::vector<std::string> right;
    auto info_line = [&](const std::string& label, const std::string& value) {
        std::string line = padded_label(label);
        if (tty) line = kLabelColor + line + kReset;
        right.push_back(line + value);
    };
    auto group_sep = [&](const std::string& name) {
        std::string sep = "\u2500 " + name + " \u2500";  // ─ name ─
        if (tty) sep = kDim + sep + kReset;
        right.push_back(sep);
    };

    if (!compact) group_sep("系统");
    info_line("User:", si.user_host);
    info_line("OS:", si.os);
    info_line("Kernel:", si.kernel);
    info_line("Uptime:", si.uptime);
    info_line("Shell:", si.shell);
    info_line("Term:", si.terminal);
    info_line("WM/DE:", si.wm_de);
    info_line("Pkgs:", si.packages);

    if (!compact) group_sep("硬件");
    info_line("CPU:", si.cpu);
    info_line("GPU:", si.gpu);
    info_line("Cores:", si.cpu_cores);
    info_line("Memory:", si.memory);
    info_line("Disk:", si.disk);
    info_line("Res:", si.resolution);

    // Each module's output is appended under a dimmed "─ name ─" separator.
    for (size_t i = 0; i < mods.names.size(); ++i) {
        std::string sep = "\u2500 " + mods.names[i] + " \u2500";  // ─ name ─
        if (tty) sep = kDim + sep + kReset;
        right.push_back(sep);
        for (const std::string& line : mods.lines[i]) right.push_back(line);
    }

    // Classic neofetch-style palette swatches at the bottom (TTY only).
    if (tty && !compact) {
        auto palette_line = [&](int base) {
            std::string line;
            for (int c = 0; c < 8; ++c) {
                line += "\x1b[" + std::to_string(base + c) + "m  \x1b[0m";
            }
            right.push_back(line);
        };
        palette_line(40);   // black red green yellow blue magenta cyan white
        palette_line(100);  // bright variants
    }

    // Hard safety net: never emit more rows than the viewport can hold
    // (minus two rows for the prompt), so no scroll can ever be triggered.
    if (tty && view_rows > 3 &&
        right.size() > static_cast<size_t>(view_rows - 2)) {
        right.resize(static_cast<size_t>(view_rows - 2));
    }

    // 3. Render. Left column: the text logo. Right column: system info +
    //    modules. Two-column layout when the logo fits the terminal width,
    //    otherwise the logo is printed on top and the info block below it.

    // Start from a clean screen: clear the scrollback and the viewport so
    // every run is a fresh single run. Windows Terminal renders sixel
    // images unreliably inside scrolled history, which previously made the
    // image/text "repeat" or "vanish" on consecutive runs.
    if (tty && !no_clear) {
        std::cout << "\x1b[3J\x1b[2J\x1b[H";
    }

    // Terminal display width of a line: visible columns only. ANSI CSI
    // sequences are skipped; UTF-8 sequences decode to code points whose
    // width is 2 for CJK glyphs and 1 otherwise (matching the terminal).
    auto visible_width = [](const std::string& s) {
        size_t n = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            if (c == 0x1b) {  // ESC: skip the CSI sequence to its final byte
                if (i + 1 < s.size() && s[i + 1] == '[') {
                    i += 2;
                    while (i < s.size() && !(s[i] >= 0x40 && s[i] <= 0x7E)) {
                        ++i;
                    }
                }
                continue;
            }
            unsigned int cp = c;
            size_t len = 1;
            if (c >= 0xF0 && i + 3 < s.size()) {
                len = 4;
                cp = (static_cast<unsigned int>(c & 0x07) << 18) |
                     (static_cast<unsigned int>(s[i + 1] & 0x3F) << 12) |
                     (static_cast<unsigned int>(s[i + 2] & 0x3F) << 6) |
                     static_cast<unsigned int>(s[i + 3] & 0x3F);
            } else if (c >= 0xE0 && i + 2 < s.size()) {
                len = 3;
                cp = (static_cast<unsigned int>(c & 0x0F) << 12) |
                     (static_cast<unsigned int>(s[i + 1] & 0x3F) << 6) |
                     static_cast<unsigned int>(s[i + 2] & 0x3F);
            } else if (c >= 0xC0 && i + 1 < s.size()) {
                len = 2;
                cp = (static_cast<unsigned int>(c & 0x1F) << 6) |
                     static_cast<unsigned int>(s[i + 1] & 0x3F);
            }
            n += char_width(cp);
            i += len - 1;
        }
        return n;
    };

    // Real-bitmap (Sixel) path: only on a TTY with an image and a terminal
    // that reports Sixel support. The image is rendered by chafa (mature
    // encoder, auto-manages cursor), then the info column is placed beside
    // it with absolute cursor positioning. Image and text never overlap:
    // the bitmap is at most the text logo's width.
    TermCaps caps;
    if (tty && !img_path.empty() && chafa_available()) caps = query_term_caps();
    const bool sixel = caps.sixel;
    if (sixel) {
        size_t lw = 0;
        for (const std::string& line : logo.lines) {
            lw = std::max(lw, visible_width(line));
        }

        // Text logo rows.
        for (const std::string& line : logo.lines) std::cout << line << '\n';

        // The quote sits ABOVE the bitmap: Windows Terminal's sixel
        // rectangle covers whatever lies below the image in the left column
        // (its height depends on the terminal's real line height, which
        // chafa can't know), so only the rows above the image are
        // guaranteed to stay visible. Long quotes wrap in full.
        std::vector<std::string> quote_lines;
        std::vector<std::string> src_lines;
        Quote quote;
        if (load_random_quote(dir, quote)) {
            quote_lines = wrap_utf8(quote.text, 38);
            src_lines =
                wrap_utf8(quote.author + "\u300a" + quote.work + "\u300b", 41);
            for (size_t i = 0; i < quote_lines.size(); ++i) {
                std::cout << (i == 0 ? "\u275d " : "   ") << quote_lines[i];
                std::cout << (i + 1 == quote_lines.size() ? " \u275e\n" : "\n");
            }
            for (size_t i = 0; i < src_lines.size(); ++i) {
                if (i == 0) {
                    std::cout << "  \u2014\u2014 " << src_lines[i] << "\n";
                } else {
                    std::cout << "        " << src_lines[i] << "\n";
                }
            }
        }
        std::cout << '\n';

        // chafa renders the image as true-color sixels (real bitmap). The
        // height is capped so letters + blank + image + prompt always fit
        // the viewport: a scroll would drop the sixel image from Windows
        // Terminal's buffer (conpty #6566), which previously made it
        // "disappear".
        const int avail_rows = (view_rows > 0 ? view_rows : 24) - 2;
        int max_rows = std::max(4, static_cast<int>(lw) / 2);
        // Reserve rows for the wrapped quote lines + blank separator above
        // the image.
        const int quote_rows =
            static_cast<int>(quote_lines.size() + src_lines.size());
        const int img_cap =
            avail_rows - static_cast<int>(logo.lines.size()) - quote_rows - 2;
        if (img_cap > 1 && max_rows > img_cap) max_rows = img_cap;
        const std::string size =
            std::to_string(lw) + "x" + std::to_string(max_rows);
        const pid_t pid = fork();
        if (pid == 0) {
            // Child: point stdin at /dev/null so chafa cannot query the
            // terminal (OSC 10/11, XTWINOPS, DA1). Those replies would
            // otherwise linger in the terminal input stream and echo as
            // garbage on screen.
            const int devnull = open("/dev/null", O_RDONLY);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                close(devnull);
            }
            execlp("chafa", "chafa", "-f", "sixels", "--size", size.c_str(),
                   img_path.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        if (pid > 0) waitpid(pid, nullptr, 0);

        // Info column via absolute cursor placement (1-based row/col). The
        // column starts at the terminal MIDLINE (never closer than lw + 4):
        // writing text right next to the image's right edge makes Windows
        // Terminal repaint the image rows and scroll — keep a clear gap.
        size_t info_start = lw + 4;
        if (tty) {
            struct winsize ws;
            if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
                const size_t mid = static_cast<size_t>(ws.ws_col) / 2;
                if (mid > info_start) info_start = mid;
            }
        }
        for (size_t i = 0; i < right.size(); ++i) {
            std::cout << "\x1b[" << (i + 1) << ';' << (info_start + 1) << 'H'
                      << right[i];
        }

        // The cursor is now on the info column's last row. A plain newline
        // moves it to the row below the whole block. NO absolute jump here:
        // jumping to a row at/beyond the viewport bottom would scroll the
        // terminal and shove the info column upward.
        std::cout << '\n';
        return 0;
    }

    // 3a. Build the left column.
    std::vector<std::string> left;
    size_t left_w = 0;
    for (const std::string& line : logo.lines) {
        left.push_back(line);
        left_w = std::max(left_w, visible_width(line));
    }

    // A literary quote below the text logo (left column, wrapped in full).
    Quote quote;
    if (load_random_quote(dir, quote)) {
        const size_t qw = left_w > 6 ? left_w - 6 : 30;
        const auto ql = wrap_utf8(quote.text, qw);
        const auto sl =
            wrap_utf8(quote.author + "\u300a" + quote.work + "\u300b", qw);
        for (size_t i = 0; i < ql.size(); ++i) {
            left.push_back((i == 0 ? "\u275d " : "   ") + ql[i] +
                           (i + 1 == ql.size() ? " \u275e" : ""));
        }
        for (size_t i = 0; i < sl.size(); ++i) {
            left.push_back((i == 0 ? "  \u2014\u2014 " : "        ") + sl[i]);
        }
    }

    // 3b. Layout: two columns when the left column fits, else stacked.
    if (left_w > 48) {
        for (const std::string& line : left) std::cout << line << '\n';
        std::cout << '\n';
        for (const std::string& line : right) std::cout << line << '\n';
    } else {
        // Info column start: terminal midline on a TTY (never closer than
        // left_w + 2 so the columns stay separated), else right after the
        // logo on a pipe.
        size_t info_start = left_w + 2;
        if (tty) {
            struct winsize ws;
            if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
                const size_t mid = static_cast<size_t>(ws.ws_col) / 2;
                if (mid > info_start) info_start = mid;
            }
        }
        size_t rows = std::max(left.size(), right.size());
        for (size_t i = 0; i < rows; ++i) {
            std::string l = i < left.size() ? left[i] : "";
            std::string r = i < right.size() ? right[i] : "";
            std::cout << l;
            for (size_t k = visible_width(l); k < info_start; ++k) {
                std::cout << ' ';
            }
            std::cout << r << '\n';
        }
    }

    return 0;
}
