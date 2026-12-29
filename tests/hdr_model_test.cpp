// Checks src/Render/hdr_model.h: native_hdr's light past white as it travels in
// the picture's alpha, the brightness it's shown at, and the levels chosen.

#include <doctest/doctest.h>
#include <cmath>
#include "src/Render/hdr_model.h"

using namespace band3::render::hdr;
using namespace band3::render::hdr::model;

namespace {

// through the 8-bit picture it's kept in
float Stored(float v) { return std::round(v * 255.0f) / 255.0f; }

}  // namespace

TEST_CASE("a picture with no light past white is SDR's") {
    CHECK(HdrAlpha(0.0f) == 1.0f);
    CHECK(HdrAlpha(-0.5f) == 1.0f);
    CHECK(HdrOverOf(1.0f) == 0.0f);
    CHECK(HdrGain(0.0f, 200.0f, 1000.0f) == 1.0f);
}

TEST_CASE("light past white survives the 8-bit picture") {
    for (float over : {0.02f, 0.1f, 0.5f, 1.0f, 2.0f}) {
        CAPTURE(over);
        CHECK(HdrOverOf(Stored(HdrAlpha(over))) == doctest::Approx(over).epsilon(0.05));
    }
    // clipped, not wrapped
    CHECK(HdrOverOf(HdrAlpha(9.0f)) == doctest::Approx(kHdrMaxOver));
}

TEST_CASE("a menu drawn over a light by ImGui hides it") {
    // the immediate drawer adds its alpha to the picture's (ONE, ONE)
    const float alpha = HdrAlpha(1.0f);
    CHECK(HdrOverOf(alpha + 1.0f) == 0.0f);
    CHECK(HdrOverOf(alpha + 0.3f) < HdrOverOf(alpha));
}

TEST_CASE("highlights brighten steadily and never pass the display's peak") {
    float last = 1.0f;
    for (float over = 0.05f; over <= 2.0f; over += 0.05f) {
        const float gain = HdrGain(over, 200.0f, 1000.0f);
        CHECK(gain > last);
        CHECK(gain * 200.0f <= 1000.0f);
        last = gain;
    }
    // a little past white is shown as it would be unclipped
    CHECK(HdrGain(0.01f, 200.0f, 10000.0f) == doctest::Approx(std::pow(1.01f, 2.2f)).epsilon(0.001));
    // a display with nothing brighter than white
    CHECK(HdrGain(2.0f, 300.0f, 300.0f) == 1.0f);
    CHECK(HdrGain(2.0f, 300.0f, 250.0f) == 1.0f);
}

TEST_CASE("the levels are the display's unless set") {
    const Display display{.hdr = true, .sdr_white = 240, .peak = 1400};
    CHECK(LevelsFor(display, 0, 0).paper == 240.0f);
    CHECK(LevelsFor(display, 0, 0).peak == 1400.0f);
    CHECK(LevelsFor(display, 180, 0).paper == 180.0f);
    CHECK(LevelsFor(display, 0, 800).peak == 800.0f);
    // white above the peak: no highlights rather than dimmer ones
    CHECK(LevelsFor(display, 500, 400).peak == 500.0f);
    // a display that reports nothing
    const Levels unknown = LevelsFor({.hdr = true}, 0, 0);
    CHECK(unknown.paper > 0.0f);
    CHECK(unknown.peak > unknown.paper);
}

TEST_CASE("a display that isn't in HDR gets plain SDR whatever is set") {
    const Levels l = LevelsFor({.hdr = false, .sdr_white = 240, .peak = 1400}, 300, 1000);
    CHECK(l.paper == kScRgbNits);
    CHECK(HdrGain(2.0f, l.paper, l.peak) == 1.0f);
}
