// Checks ambient mode's rules and sound (src/Ambient/ambient_model.h): when it
// comes on and goes off, what the game sees of the press that ends it, the
// songs' order, the instrumental's channels, its resampling, and its fade with
// the game's own sound.

#include <doctest/doctest.h>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>
#include <set>
#include <string>
#include <vector>
#include "src/Ambient/ambient_model.h"
#include "src/Audio/mix_recorder.h"

using namespace band3::ambient;
using std::chrono::seconds;

namespace {

Switch::Now Menu(std::string_view screen = "main_hub_screen") {
    Switch::Now now;
    now.screen = screen;
    now.idle = seconds(60);
    return now;
}

using Block = std::vector<uint8_t>;
constexpr size_t kFrames = band3::audio::kMixBlockFrames;

Block Filled(float value) {
    Block block(6 * kFrames * 4);
    const uint32_t bits = std::byteswap(std::bit_cast<uint32_t>(value));
    for (size_t i = 0; i < 6 * kFrames; i++) std::memcpy(block.data() + i * 4, &bits, 4);
    return block;
}
float At(const Block& block, size_t plane, size_t frame) {
    uint32_t bits;
    std::memcpy(&bits, block.data() + (plane * kFrames + frame) * 4, 4);
    return std::bit_cast<float>(std::byteswap(bits));
}

}  // namespace

TEST_CASE("Ambient mode comes on once nobody has done anything for a while") {
    Switch s;
    Clock::time_point t{};
    s.Update(Menu(), t);
    s.Update(Menu(), t + seconds(59));
    CHECK_FALSE(s.On());
    s.Wake(t + seconds(59));
    s.Update(Menu(), t + seconds(100));
    CHECK_FALSE(s.On());
    s.Update(Menu(), t + seconds(119));
    CHECK(s.On());
    CHECK_FALSE(s.Asked());
    // and off with the first press, which starts the wait again
    CHECK(s.Wake(t + seconds(200)));
    CHECK_FALSE(s.Wake(t + seconds(200)));
    s.Update(Menu(), t + seconds(201));
    CHECK_FALSE(s.On());
}

TEST_CASE("Ambient mode stays away from songs, loading and band3's menus") {
    Clock::time_point t{};
    const auto after = [&](Switch::Now now) {
        Switch s;
        s.Update(now, t);
        s.Update(now, t + seconds(600));
        return s.On();
    };
    CHECK(after(Menu()));
    CHECK(after(Menu("song_select_screen")));
    CHECK(after(Menu("coop_endgame_screen")));
    for (const char* screen : {"", "game_screen", "credits_movie_screen", "meta_loading_main_screen", "splash_screen",
                               "cal_audio_screen", "campaign_rewardvignette_win_screen"}) {
        CAPTURE(screen);
        CHECK_FALSE(after(Menu(screen)));
    }
    Switch::Now now = Menu();
    now.in_song = true;
    CHECK_FALSE(after(now));
    now = Menu();
    now.taken = true;
    CHECK_FALSE(after(now));
    now = Menu();
    now.queue = true;
    CHECK_FALSE(after(now));
    now = Menu();
    now.idle.reset();
    CHECK_FALSE(after(now));
}

TEST_CASE("The host starts ambient mode anywhere but in a song") {
    Clock::time_point t{};
    Switch s;
    CHECK_FALSE(s.Start());  // still starting
    Switch::Now now = Menu("options_screen");
    now.idle.reset();
    s.Update(now, t);
    CHECK(s.Start());
    CHECK(s.Asked());
    // through a request coming in, but not the game moving on
    now.queue = true;
    s.Update(now, t + seconds(1));
    CHECK(s.On());
    now.screen = "";
    s.Update(now, t + seconds(2));
    CHECK(s.On());
    now.screen = "part_difficulty_screen";
    s.Update(now, t + seconds(3));
    CHECK_FALSE(s.On());
    now.in_song = true;
    s.Update(now, t + seconds(4));
    CHECK_FALSE(s.Start());
}

TEST_CASE("A request ends ambient mode that came on by itself") {
    Clock::time_point t{};
    Switch s;
    s.Update(Menu(), t);
    s.Update(Menu(), t + seconds(60));
    REQUIRE(s.On());
    Switch::Now now = Menu();
    now.queue = true;
    s.Update(now, t + seconds(61));
    CHECK_FALSE(s.On());
}

TEST_CASE("The press that ends ambient mode isn't the game's") {
    PadWatch pad;
    CHECK_FALSE(pad.Used(0x10, 0, 0));  // down since before it looked
    CHECK(pad.Shown(0x10, false) == 0x10);
    CHECK_FALSE(pad.Used(0, 200, -300));  // a stick at rest
    CHECK(pad.Shown(0, true) == 0);
    CHECK(pad.Used(0x1000, 0, 0));
    CHECK(pad.Shown(0x1000, true) == 0);
    // it's off now, and the button is still down, with another
    CHECK(pad.Shown(0x1000, false) == 0);
    CHECK(pad.Shown(0x1001, false) == 0x1);
    CHECK(pad.Shown(0, false) == 0);
    CHECK(pad.Shown(0x1000, false) == 0x1000);
    CHECK(pad.Used(0, 30000, 0));
    CHECK_FALSE(pad.Used(0, 30000, 0));
}

TEST_CASE("Every song plays once before any plays again") {
    const std::vector<std::string> names = {"a", "b", "c", "d", "e"};
    Shuffle shuffle(7);
    std::string last;
    for (int round = 0; round < 20; round++) {
        std::set<std::string> seen;
        for (size_t i = 0; i < names.size(); i++) {
            const auto next = shuffle.Next(names);
            REQUIRE(next);
            CHECK(names[*next] != last);
            last = names[*next];
            seen.insert(last);
        }
        CHECK(seen.size() == names.size());
    }
    for (const char* name : {"a", "b", "c", "d"}) shuffle.LeaveOut(name);
    shuffle.Next(names);
    const auto only = shuffle.Next(names);
    REQUIRE(only);
    CHECK(names[*only] == "e");
    shuffle.LeaveOut("e");
    CHECK_FALSE(shuffle.Next(names));
    CHECK_FALSE(shuffle.Next({}));
}

TEST_CASE("An instrumental is everything but the vocals and the crowd") {
    SongChannels song;
    song.vocals = {2};
    song.crowd = {3, 9};
    song.pans = {-1, 1, 0, 0, 0};
    song.vols = {0, 0, 0, 0, -6};
    song.vocal_parts = 1;
    const auto gains = InstrumentalGains(song, 6);
    REQUIRE(gains);
    REQUIRE(gains->size() == 6);
    CHECK((*gains)[0].left == doctest::Approx(1));
    CHECK((*gains)[0].right == doctest::Approx(0).epsilon(1e-5));
    CHECK((*gains)[1].right == doctest::Approx(1));
    for (const size_t silent : {2, 3}) {
        CHECK((*gains)[silent].left == 0);
        CHECK((*gains)[silent].right == 0);
    }
    CHECK((*gains)[4].left == doctest::Approx(0.7071 * 0.5012).epsilon(0.001));
    CHECK((*gains)[5].left == doctest::Approx(0.7071).epsilon(0.001));  // past the pans given

    song.vocals.clear();
    CHECK_FALSE(InstrumentalGains(song, 6));
    song.vocal_parts = 0;
    CHECK(InstrumentalGains(song, 6));
}

TEST_CASE("Resampling keeps a tone's pitch, level and length") {
    for (const int rate : {44100, 48000, 32000, 96000}) {
        CAPTURE(rate);
        constexpr double kHz = 1000;
        std::vector<float> in(size_t(rate) * 2);
        for (size_t i = 0; i < size_t(rate); i++) {
            in[2 * i] = float(0.5 * std::sin(2 * std::numbers::pi * kHz * double(i) / rate));
            in[2 * i + 1] = 0.25f;
        }
        Resampler resampler(rate, 48000);
        std::vector<float> out;
        // in uneven stretches, as a decoder's blocks are
        for (size_t at = 0, n = 1; at < size_t(rate); at += n, n = n % 1024 + 77) {
            n = std::min(n, size_t(rate) - at);
            resampler.Push(in.data() + at * 2, n, out);
        }
        const size_t frames = out.size() / 2;
        CHECK(frames <= 48000);
        CHECK(frames > 48000 - 40);
        double worst = 0, worst_level = 0;
        for (size_t i = 100; i < frames - 100; i++) {
            const double want = 0.5 * std::sin(2 * std::numbers::pi * kHz * double(i) / 48000);
            worst = std::max(worst, std::abs(out[2 * i] - want));
            worst_level = std::max(worst_level, std::abs(out[2 * i + 1] - 0.25));
        }
        CHECK(worst < 0.002);
        CHECK(worst_level < 0.0001);
    }
}

TEST_CASE("The ring gives back what went in, in order, and no more than it holds") {
    Ring ring(100);
    float next_in = 0, next_out = 0;
    for (int turn = 0; turn < 50; turn++) {
        std::vector<float> in(70 * 2);
        for (size_t i = 0; i < 70; i++) in[2 * i] = in[2 * i + 1] = next_in + float(i);
        const size_t wrote = ring.Write(in.data(), 70);
        next_in += float(wrote);
        CHECK(ring.Waiting() <= 100);
        std::vector<float> out(60 * 2);
        const size_t read = ring.Read(out.data(), 60);
        for (size_t i = 0; i < read; i++) {
            REQUIRE(out[2 * i] == next_out);
            REQUIRE(out[2 * i + 1] == next_out++);
        }
    }
    CHECK(next_out > 2000);
    ring.Clear();
    CHECK(ring.Waiting() == 0);
}

TEST_CASE("The instrumental takes the place of the game's sound, and gives it back") {
    Ring ring(48000);
    Mixer mixer;
    Block block = Filled(0.5f);
    CHECK(mixer.Process(block.data(), false, 0.5f, ring) == 0);
    CHECK(block == Filled(0.5f));

    std::vector<float> song(size_t(kFrames) * 2);
    for (size_t i = 0; i < kFrames; i++) song[2 * i] = 0.8f, song[2 * i + 1] = -0.4f;
    const auto play = [&](bool on) {
        ring.Write(song.data(), kFrames);
        block = Filled(0.5f);
        return mixer.Process(block.data(), on, 0.5f, ring);
    };
    CHECK(play(true) == kFrames);
    CHECK(At(block, 0, 0) == doctest::Approx(0.5).epsilon(0.01));  // no jump
    for (int i = 0; i < 400; i++) play(true);
    CHECK(At(block, 0, 10) == doctest::Approx(0.4));
    CHECK(At(block, 1, 10) == doctest::Approx(-0.2));
    for (size_t plane = 2; plane < 6; plane++) CHECK(At(block, plane, 10) == 0);
    // a song that isn't decoded in time is silence, not the menu again
    block = Filled(0.5f);
    CHECK(mixer.Process(block.data(), true, 0.5f, ring) == 0);
    CHECK(At(block, 0, 10) == 0);

    for (int i = 0; i < 100; i++) play(false);
    CHECK(block == Filled(0.5f));
    CHECK(ring.Waiting() == 0);
}

TEST_CASE("The song's name moves about, out of sight as it does") {
    CHECK(CardAt(0).alpha == 0);
    CHECK(CardAt(10).alpha == 1);
    Card last = CardAt(10);
    for (int i = 1; i < 200; i++) {
        const Card card = CardAt(10 + 20.0 * i);
        CHECK(card.x >= 0);
        CHECK(card.x <= 1);
        CHECK(card.y >= 0);
        CHECK(card.y <= 1);
        CHECK(std::hypot(card.x - last.x, card.y - last.y) > 0.3);
        CHECK(CardAt(20.0 * i).alpha < 0.01f);
        last = card;
    }
}
