#include "sixel.h"

#include <sys/select.h>
#include <sys/time.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>

namespace {

// Switch stdin to raw mode for a query window so terminal replies are not
// echoed and reads are not newline-blocked. Returns true when active; the
// caller must restore (TCSAFLUSH, discarding unconsumed reply bytes).
bool enter_raw_mode(struct termios& saved) {
    if (tcgetattr(STDIN_FILENO, &saved) != 0) return false;
    struct termios t = saved;
    cfmakeraw(&t);
    return tcsetattr(STDIN_FILENO, TCSANOW, &t) == 0;
}

void leave_raw_mode(bool raw, const struct termios& saved) {
    if (raw) tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
}

// Read whatever the terminal replies for up to ~1.5 s (250 ms x 6 rounds).
// Stops only when both expected answers are COMPLETE: the DA1 reply ends
// with 'c', the XTWINOPS 16 reply ends with 't'. Waiting for the terminator
// (not just a prefix like "6;") avoids leaving reply bytes in the input
// stream, which would echo as garbage and pollute later queries.
std::string read_terminal_replies(bool want_da1, bool want_cell) {
    std::string resp;
    char buf[64];
    for (int round = 0; round < 6; ++round) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(STDIN_FILENO, &rfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 250000;
        const int r = select(STDIN_FILENO + 1, &rfds, nullptr, nullptr, &tv);
        if (r <= 0) break;  // timeout or error
        const ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
        if (n <= 0) break;
        resp.append(buf, static_cast<size_t>(n));
        bool done = true;
        if (want_da1 && !(resp.find("c") != std::string::npos &&
                          resp.find("\x1b[") != std::string::npos)) {
            done = false;
        }
        if (want_cell && resp.find("t") == std::string::npos) {
            done = false;
        }
        if (done) break;
    }
    return resp;
}

bool parse_sixel_from_da1(const std::string& resp) {
    // DA1 reply: ESC [ ? <params> c ("4" = Sixel). Tolerate a missing ESC.
    size_t p = resp.find("\x1b[");
    if (p == std::string::npos) p = resp.find("[?");
    if (p == std::string::npos) return false;
    size_t q = p + 2;
    if (q < resp.size() && resp[q] == '?') ++q;
    const size_t end = resp.find('c', q);
    const std::string params =
        resp.substr(q, end == std::string::npos ? std::string::npos : end - q);
    std::istringstream ss(params);
    std::string tok;
    while (std::getline(ss, tok, ';')) {
        if (tok == "4") return true;
    }
    return false;
}

// XTWINOPS 16 reply: ESC [ 6 ; rows ; cols ; height ; width t.
bool parse_cell_size(const std::string& resp, int& cell_w, int& cell_h) {
    size_t p = resp.find("[6;");
    if (p == std::string::npos) return false;
    size_t q = p + 3;
    int params[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; ++i) {
        const size_t e = resp.find(';', q);
        const std::string tok =
            resp.substr(q, e == std::string::npos ? std::string::npos : e - q);
        params[i] = std::atoi(tok.c_str());
        if (e == std::string::npos) break;
        q = e + 1;
    }
    if (params[2] > 0 && params[3] > 0) {
        cell_h = params[2];
        cell_w = params[3];
        return true;
    }
    return false;
}

}  // namespace

TermCaps query_term_caps() {
    TermCaps caps;

    struct termios saved;
    const bool raw = enter_raw_mode(saved);
    tcflush(STDIN_FILENO, TCIFLUSH);  // drop stale buffered input

    // DA1 (Sixel support) + XTWINOPS 16 (character cell size in pixels).
    if (write(STDOUT_FILENO, "\x1b[c", 3) == 3 &&
        write(STDOUT_FILENO, "\x1b[16t", 5) == 5) {
        const std::string resp = read_terminal_replies(true, true);
        caps.sixel = parse_sixel_from_da1(resp);
        parse_cell_size(resp, caps.cell_w, caps.cell_h);
    }

    leave_raw_mode(raw, saved);
    return caps;
}

int query_cursor_row() {
    struct termios saved;
    const bool raw = enter_raw_mode(saved);
    tcflush(STDIN_FILENO, TCIFLUSH);

    // DSR: ESC [ 6 n  ->  ESC [ <row> ; <col> R
    if (write(STDOUT_FILENO, "\x1b[6n", 4) != 4) {
        leave_raw_mode(raw, saved);
        return 0;
    }

    std::string resp;
    char buf[32];
    for (int round = 0; round < 4; ++round) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(STDIN_FILENO, &rfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 250000;
        const int r = select(STDIN_FILENO + 1, &rfds, nullptr, nullptr, &tv);
        if (r <= 0) break;
        const ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
        if (n <= 0) break;
        resp.append(buf, static_cast<size_t>(n));
        if (resp.find('R') != std::string::npos) break;
    }
    leave_raw_mode(raw, saved);

    size_t p = resp.find("\x1b[");
    if (p == std::string::npos) p = resp.find("[");
    if (p == std::string::npos) return 0;
    const size_t q = p + 2;
    const size_t semi = resp.find(';', q);
    if (semi == std::string::npos) return 0;
    return std::atoi(resp.substr(q, semi - q).c_str());
}

void render_sixel(const Logo& img, int target_px_w) {
    const int w = std::max(1, target_px_w);
    const int h = std::max(1, (w * img.img_h + img.img_w / 2) / img.img_w);

    // DCS q ... ST: start the Sixel graphics pass.
    std::cout << "\x1bPq";

    // 216-color cube palette: 6 levels per channel, center-biased so the
    // representative level lands near the true channel value. Standard DEC
    // syntax "2" = RGB with 0-100 ranges (universally supported; the "3"
    // 0-255 variant is rejected by some decoders).
    for (int r = 0; r < 6; ++r) {
        for (int g = 0; g < 6; ++g) {
            for (int b = 0; b < 6; ++b) {
                const int idx = r * 36 + g * 6 + b;
                const int R = std::min(255, r * 51 + 25);
                const int G = std::min(255, g * 51 + 25);
                const int B = std::min(255, b * 51 + 25);
                std::cout << '#' << idx << ";2;" << (R * 100 + 127) / 255 << ';'
                          << (G * 100 + 127) / 255 << ';' << (B * 100 + 127) / 255;
            }
        }
    }

    // Bilinear resampler in source space, edges clamped.
    auto sample = [&](int px, int py) {
        std::array<int, 3> out{};
        const float sx =
            (w > 1) ? static_cast<float>(px) * (img.img_w - 1) / (w - 1) : 0.0f;
        const float sy =
            (h > 1) ? static_cast<float>(py) * (img.img_h - 1) / (h - 1) : 0.0f;
        const int x0 = std::min(static_cast<int>(sx), img.img_w - 1);
        const int y0 = std::min(static_cast<int>(sy), img.img_h - 1);
        const int x1 = std::min(x0 + 1, img.img_w - 1);
        const int y1 = std::min(y0 + 1, img.img_h - 1);
        const float fx = sx - x0;
        const float fy = sy - y0;
        const std::size_t sw = static_cast<std::size_t>(img.img_w);
        for (int c = 0; c < 3; ++c) {
            const float top =
                img.rgb[(static_cast<std::size_t>(y0) * sw + x0) * 3 + c] * (1.0f - fx) +
                img.rgb[(static_cast<std::size_t>(y0) * sw + x1) * 3 + c] * fx;
            const float bot =
                img.rgb[(static_cast<std::size_t>(y1) * sw + x0) * 3 + c] * (1.0f - fx) +
                img.rgb[(static_cast<std::size_t>(y1) * sw + x1) * 3 + c] * fx;
            const float v = top * (1.0f - fy) + bot * fy;
            out[c] = std::min(255, std::max(0, static_cast<int>(std::lround(v))));
        }
        return out;
    };

    // Pixel data, band by band (6 rows each). Every pixel is emitted
    // explicitly ("#<palette><bit-char>") — no "!N" run-length encoding, so
    // the output decodes identically on any Sixel implementation.
    std::string data;
    for (int band = 0; band < h; band += 6) {
        for (int y = 0; y < 6 && band + y < h; ++y) {
            const char bitval = static_cast<char>(63 + (1 << y));
            for (int x = 0; x < w; ++x) {
                const auto rgb = sample(x, band + y);
                const int idx =
                    (rgb[0] / 51) * 36 + (rgb[1] / 51) * 6 + (rgb[2] / 51);
                data += '#';
                data += std::to_string(idx);
                data += bitval;
            }
            data += '$';  // carriage return to the band's row start
        }
        if (band + 6 < h) data += '-';  // next 6-row band
    }

    std::cout << data << "\x1b\\";  // ST: end of Sixel pass
}
