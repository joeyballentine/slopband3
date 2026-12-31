// Checks overdrive_audio's levels and which channels it changes
// (src/Hooks/overdrive_audio_model.h).

#include <doctest/doctest.h>
#include <cmath>
#include "src/Hooks/overdrive_audio_model.h"

using namespace band3::overdrive_audio;

TEST_CASE("the effect comes in over 150 ms and goes over 500") {
    Ramp ramp;
    CHECK(ramp.Level() == 0.0f);
    CHECK(ramp.Step(true, 0.075f) == doctest::Approx(0.5f));
    CHECK(ramp.Step(true, 0.075f) == doctest::Approx(1.0f));
    CHECK(ramp.Step(true, 1.0f) == 1.0f);
    CHECK(ramp.Step(false, 0.25f) == doctest::Approx(0.5f));
    CHECK(ramp.Step(false, 0.25f) == doctest::Approx(0.0f));
    CHECK(ramp.Step(false, 1.0f) == 0.0f);
}

TEST_CASE("deploying again on the way out carries on from there") {
    Ramp ramp;
    ramp.Step(true, 1.0f);
    ramp.Step(false, 0.25f);
    CHECK(ramp.Step(true, 0.015f) == doctest::Approx(0.6f));
}

TEST_CASE("a 60 fps ramp has no step over half a decibel") {
    Ramp ramp;
    float before = 1.0f;
    for (int frame = 0; frame < 60; frame++) {
        const float gain = PartGain(ramp.Step(frame < 30, 1.0f / 60), false);
        CHECK(std::abs(20 * std::log10(gain / before)) < 0.5f);
        before = gain;
    }
}

TEST_CASE("a part is 2 to 3 dB louder at full, and untouched without overdrive") {
    CHECK(PartGain(0.0f, false) == 1.0f);
    CHECK(PartGain(0.0f, true) == 1.0f);
    const float db = 20 * std::log10(PartGain(1.0f, false));
    CHECK(db >= 2.0f);
    CHECK(db <= 3.0f);
    // its reverb makes up the difference
    const float with_reverb = 20 * std::log10(PartGain(1.0f, true));
    CHECK(with_reverb > 0.0f);
    CHECK(with_reverb < db);
}

TEST_CASE("ratios to decibels and back") {
    CHECK(RatioToDb(1.0f) == doctest::Approx(0.0f));
    CHECK(RatioToDb(0.5f) == doctest::Approx(-6.02f).epsilon(0.001));
    CHECK(RatioToDb(0.0f) == kSilentDb);
    CHECK(DbToRatio(kSilentDb) == 0.0f);  // silent, not just quiet
}

TEST_CASE("the channels only one part plays") {
    using Channels = std::vector<int>;
    // drums 0-3, bass 4, guitar 5-6; 7-8 are the backing track
    const std::vector<Channels> tracks = {{0, 1, 2, 3}, {4}, {5, 6}};
    CHECK(OwnChannels(tracks, 9, 0) == Channels{0, 1, 2, 3});
    CHECK(OwnChannels(tracks, 9, 1) == Channels{4});
    CHECK(OwnChannels(tracks, 9, 2) == Channels{5, 6});
    CHECK(OwnChannels(tracks, 9, 3).empty());
    // keys without a stem
    CHECK(OwnChannels({{0}, {}}, 2, 1).empty());
}

TEST_CASE("a shared stem and a single mixed track stay as they are") {
    using Channels = std::vector<int>;
    // guitar and keys on 2-3
    CHECK(OwnChannels({{0, 1}, {2, 3}, {2, 3}}, 6, 1).empty());
    // only the part of a stem that's shared
    CHECK(OwnChannels({{0, 1}, {1, 2}}, 6, 0) == Channels{0});
    // the whole song on the guitar's track
    CHECK(OwnChannels({{}, {0, 1}}, 2, 1).empty());
}
