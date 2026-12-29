// shaders/hdr_model.hlsli as C++, and the levels HdrPresent shows the picture at.
#pragma once

#include <algorithm>
#include <cmath>

namespace band3::render::hdr {

namespace model {
using std::exp;
using std::max;
using std::min;
using std::pow;
using std::sqrt;
#include "src/Render/shaders/hdr_model.hlsli"
}  // namespace model

// scRGB's 1.0
inline constexpr float kScRgbNits = 80.0f;

// What Windows says of the display the window is on. Nits; 0: not known.
struct Display {
    bool hdr = false;
    float sdr_white = 0;  // Windows' SDR content brightness
    float peak = 0;
};

struct Levels {
    float paper = kScRgbNits;
    float peak = kScRgbNits;
};

// `white` and `peak`: native_hdr_white and native_hdr_peak, 0 for the
// display's. A display that isn't in HDR gets white at scRGB's 1.0 and
// nothing brighter, which Windows shows as SDR.
inline Levels LevelsFor(const Display& display, int white, int peak) {
    if (!display.hdr) return {};
    Levels l;
    l.paper = white > 0 ? float(white) : display.sdr_white > 0 ? display.sdr_white : 200.0f;
    l.peak = peak > 0 ? float(peak) : display.peak > 0 ? display.peak : 1000.0f;
    l.peak = std::max(l.peak, l.paper);
    return l;
}

}  // namespace band3::render::hdr
