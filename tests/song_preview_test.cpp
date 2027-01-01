// Checks the clip of a song guests hear on their phones
// (src/Party/song_preview_model.cpp).

#include <doctest/doctest.h>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>
#include "src/Party/song_preview_model.h"

using namespace band3;
using namespace band3::party_queue;

namespace {

uint32_t Read(const std::string& wav, size_t at, int bytes) {
    uint32_t value = 0;
    for (int i = 0; i < bytes; i++) value |= uint32_t(uint8_t(wav[at + size_t(i)])) << (8 * i);
    return value;
}
int Sample(const std::string& wav, size_t i) { return int16_t(Read(wav, 44 + i * 2, 2)); }

// one second a call at 1000 Hz, each channel at its own steady level
void Add(PreviewClip& clip, const std::vector<float>& levels) {
    std::vector<float> samples;
    for (const float level : levels) samples.insert(samples.end(), 1000, level);
    clip.Add(samples.data(), int(levels.size()), 1000, 1000);
}

}  // namespace

TEST_CASE("A preview is the part of the song the game previews, 30 seconds at most") {
    CHECK(WindowOf(45000, 65000).from == 45);
    CHECK(WindowOf(45000, 65000).seconds == 20);
    CHECK(WindowOf(45000, 105000).seconds == 30);
    // times that make no sense
    CHECK(WindowOf(45000, 45000).seconds == 30);
    CHECK(WindowOf(45000, 0).seconds == 30);
    CHECK(WindowOf(-5, 20000).from == 0);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(WindowOf(nan, nan).from == 0);
    CHECK(WindowOf(nan, nan).seconds == 30);
}

TEST_CASE("A preview has the vocals, but not the crowd") {
    ambient::SongChannels song;
    song.vocals = {1};
    song.crowd = {2};
    song.vocal_parts = 1;
    PreviewClip clip(song, 6);
    // the vocals come in halfway, the crowd near the end
    for (const int second : {0, 1, 2, 3, 4, 5, 6, 7}) {
        CHECK(clip.Full() == (second >= 6));
        Add(clip, {0.2f, second >= 3 ? 0.2f : 0.0f, second == 4 ? 0.9f : 0.0f});
    }
    const std::string wav = clip.Wav();
    REQUIRE(wav.size() == 44 + 6000 * 2);
    CHECK(wav.substr(0, 4) == "RIFF");
    CHECK(Read(wav, 4, 4) == wav.size() - 8);
    CHECK(wav.substr(8, 8) == "WAVEfmt ");
    CHECK(Read(wav, 24, 4) == 1000);
    CHECK(Read(wav, 40, 4) == 12000);

    const int loud = Sample(wav, 3500);
    CHECK(loud > 29000);
    CHECK(std::abs(Sample(wav, 2000) - loud / 2) < 10);
    CHECK(Sample(wav, 4200) == loud);  // the crowd's
    // faded at both ends
    CHECK(Sample(wav, 0) == 0);
    CHECK(std::abs(Sample(wav, 5999)) < 100);
}

TEST_CASE("A song with nothing to hear has no preview, and a quiet one stays a little quiet") {
    PreviewClip none({}, 5);
    CHECK(none.Wav().empty());
    PreviewClip silent({}, 5);
    Add(silent, {0, 0});
    CHECK(silent.Wav().empty());
    PreviewClip quiet({}, 5);
    for (int i = 0; i < 5; i++) Add(quiet, {0.02f});
    const std::string wav = quiet.Wav();
    REQUIRE(!wav.empty());
    CHECK(Sample(wav, 2000) > 1000);
    CHECK(Sample(wav, 2000) < 3000);
}
