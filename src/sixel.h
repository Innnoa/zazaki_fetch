#pragma once

#include "logo.h"

// Terminal capabilities gathered with one raw-mode query session:
//  - sixel:  DA1 (ESC [ c) reply includes capability "4" (Sixel graphics)
//  - cell_w / cell_h: XTWINOPS 16 (ESC [ 16 t) reply, character cell size
//    in pixels (used to size sixel images to exact text columns)
struct TermCaps {
    bool sixel = false;
    int cell_w = 0;  // pixels per character cell, 0 = unknown
    int cell_h = 0;
};

// Probe the terminal (TTY only) for Sixel support and the character cell
// size. Switches stdin to raw mode so replies are neither echoed nor blocked
// by the line discipline; never blocks longer than ~1.5 s total. Safe to
// call only when stdout is a TTY.
TermCaps query_term_caps();

// Query the current cursor row via DSR (ESC [ 6 n); the terminal replies
// ESC [ <row> ; <col> R. Returns 0 when the query fails or times out.
int query_cursor_row();

// Emit `img` as a true-color Sixel image, scaled to `target_px_w` pixels
// wide (height keeps the source aspect ratio). Uses a 216-color palette;
// every pixel is emitted explicitly (no "!N" RLE, whose repeat semantics
// differ between DEC and some decoders). The output is written to stdout
// inside a DCS sequence; the caller is responsible for cursor placement.
void render_sixel(const Logo& img, int target_px_w);
