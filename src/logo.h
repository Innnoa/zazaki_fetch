#pragma once

#include <string>
#include <vector>

// A fetched logo: either text lines or a decoded RGB image, never both.
struct Logo {
    bool is_image = false;
    std::vector<std::string> lines;      // text logos (incl. built-in banner)
    int img_w = 0;                        // image logos
    int img_h = 0;
    std::vector<unsigned char> rgb;       // row-major RGB, size = img_w * img_h * 3
};

// Load the text logo for this run. Priority:
//   1. <config_dir>/logo.txt exists: read as text lines.
//   2. Else: the built-in "zazaki" block-letter banner.
Logo load_logo(const std::string& config_dir);

// Pick ONE image file at random from <config_dir>/logos/ (names starting
// with '.' or '_' are skipped; only common raster extensions chafa can
// decode are considered). Returns an empty string when the directory is
// missing or holds no usable image. The caller hands the path to chafa.
std::string pick_logo_image(const std::string& config_dir);
