// Checks opt-in players (src/Party/opt_in_model.h): who's on the next song and
// when it may start, and hearing somebody at a microphone over the room.

#include <doctest/doctest.h>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>
#include "src/Party/opt_in_model.h"

using namespace band3::opt_in;
using std::chrono::milliseconds;

namespace {

struct Table {
    Roll roll;
    Roll::Now now;
    Clock::time_point t{};

    // `joined` of the first `connected` controllers are in the band
    Table(size_t connected, size_t joined) {
        now.choosing = true;
        now.wait = std::chrono::seconds(10);
        for (size_t i = 0; i < kPads; i++) now.pads[i] = {true, i < connected, i < joined, false, false};
        After(0);
    }
    Roll::Result After(double seconds, Pads pressed = 0, Pads start = 0) {
        t += milliseconds(static_cast<int>(seconds * 1000));
        now.pressed = pressed;
        now.start = start;
        return roll.Update(now, t);
    }
    void Ready(size_t pad) { now.pads[pad].picked = now.pads[pad].ready = true; }
};

constexpr int kRate = 48000;
constexpr double kLevel = -35;
double Amplitude(double db) { return std::pow(10.0, db / 20); }

void Room(MicEar& ear, double seconds, double db) {
    static std::mt19937 random(1);
    std::normal_distribution<double> noise(0, Amplitude(db) * 32768);
    std::vector<int16_t> pcm(static_cast<size_t>(seconds * kRate));
    for (int16_t& s : pcm) s = static_cast<int16_t>(std::clamp(noise(random), -32768.0, 32767.0));
    ear.Feed(pcm, kLevel);
}
// `db` is its RMS
void Sing(MicEar& ear, double seconds, double db) {
    std::vector<int16_t> pcm(static_cast<size_t>(seconds * kRate));
    for (size_t i = 0; i < pcm.size(); i++) {
        pcm[i] = static_cast<int16_t>(32767 * std::sqrt(2.0) * Amplitude(db) *
                                      std::sin(2 * std::numbers::pi * 220 * double(i) / kRate));
    }
    ear.Feed(pcm, kLevel);
}
void Knock(MicEar& ear, double peak_db) {
    std::vector<int16_t> pcm(2400);
    for (size_t i = 0; i < pcm.size(); i++) {
        pcm[i] = static_cast<int16_t>(32767 * Amplitude(peak_db) * std::exp(-double(i) / 300) *
                                      std::cos(2 * std::numbers::pi * 90 * double(i) / kRate));
    }
    ear.Feed(pcm, kLevel);
}

}  // namespace

TEST_CASE("Whoever does nothing sits the song out") {
    Table table(3, 3);
    // nobody in: nobody leaves, however long it takes
    auto r = table.After(60);
    CHECK_FALSE(r.anyone);
    CHECK(r.leave == 0);
    CHECK_FALSE(r.seconds_left);

    r = table.After(1, 0b010);
    CHECK(r.anyone);
    CHECK(r.seconds_left == 10);
    table.Ready(1);
    r = table.After(9.5);
    CHECK(r.leave == 0);
    CHECK(r.seconds_left == 1);
    r = table.After(0.5);
    CHECK(r.leave == 0b101);
    CHECK_FALSE(r.hold);
}

TEST_CASE("Someone still choosing isn't out, until they walk away") {
    Table table(2, 2);
    table.After(1, 0b01);
    table.Ready(0);
    table.After(8, 0b10);
    CHECK(table.After(5).leave == 0);
    CHECK(table.After(4, 0b10).leave == 0);
    CHECK(table.After(9).leave == 0);
    CHECK(table.After(1).leave == 0b10);
}

TEST_CASE("The only one in who walks away starts it over") {
    Table table(2, 2);
    table.After(1, 0b01);
    auto r = table.After(10);
    CHECK_FALSE(r.anyone);
    CHECK(r.leave == 0);
    // the next one in gives the others the whole wait
    r = table.After(20, 0b10);
    CHECK(r.seconds_left == 10);
    CHECK(r.leave == 0);
}

TEST_CASE("A press on an instrument out of the band joins it") {
    Table table(3, 1);
    auto r = table.After(1, 0b010);
    CHECK(r.join == 0b010);
    CHECK(table.After(0.1).join == 0);
    // the game joins Start itself, unless it was kept from it
    r = table.After(1, 0b100, 0b100);
    CHECK(r.join == 0);
    CHECK(table.After(0.6).join == 0b100);
    r = table.After(1, 0b100, 0b100);
    table.now.pads[2].joined = true;
    CHECK(table.After(0.6).join == 0);
    // joined, they've the whole wait to choose
    CHECK(table.After(9).leave == 0);
}

TEST_CASE("The song waits for instruments that may still join, and no longer") {
    Table table(2, 1);
    table.After(1, 0b01);
    table.Ready(0);
    CHECK(table.After(1).hold);
    SUBCASE("until the time's up") {
        CHECK(table.After(7.9).hold);
        CHECK_FALSE(table.After(1.1).hold);
    }
    SUBCASE("until everyone's in") {
        table.now.pads[1].joined = true;
        table.Ready(1);
        const auto r = table.After(1);
        CHECK_FALSE(r.hold);
        CHECK_FALSE(r.seconds_left);
    }
    SUBCASE("and for the microphone") {
        table.now.pads[1].connected = false;
        CHECK_FALSE(table.After(1).hold);
        table.now.mic_waiting = true;
        CHECK(table.After(1).hold);
    }
    SUBCASE("but not once it's left") {
        table.now.choosing = false;
        CHECK_FALSE(table.After(1).hold);
    }
}

TEST_CASE("A part signed up for is an answer, and the press that picked the song isn't") {
    Roll roll;
    Roll::Now now;
    now.choosing = true;
    now.wait = std::chrono::seconds(10);
    now.pads[0] = {true, true, true, false, false};
    now.pads[1] = {true, true, true, false, false};
    now.pressed = 0b01;
    Clock::time_point t{};
    CHECK_FALSE(roll.Update(now, t).anyone);
    now.pressed = 0;
    now.pads[1].picked = true;
    CHECK(roll.Update(now, t + milliseconds(500)).anyone);
    now.pads[1].ready = true;
    CHECK(roll.Update(now, t + milliseconds(10500)).leave == 0b01);
}

TEST_CASE("Singing into a microphone is heard over the room") {
    MicEar ear;
    Room(ear, 2, -55);
    Sing(ear, 0.3, -20);
    CHECK_FALSE(ear.Sang());  // a word
    Room(ear, 1, -55);
    for (int i = 0; i < 3; i++) {
        Sing(ear, 0.35, -20);
        Room(ear, 0.1, -55);
    }
    CHECK(ear.Sang());
    ear.Forget();
    CHECK_FALSE(ear.Sang());
}

TEST_CASE("The room isn't somebody at a microphone") {
    MicEar loud;
    Room(loud, 20, -25);  // music, all along
    CHECK_FALSE(loud.Sang());
    CHECK_FALSE(loud.Knocked());
    MicEar far;
    Room(far, 2, -65);
    Sing(far, 3, -45);  // across the room
    CHECK_FALSE(far.Sang());
    MicEar silent;
    silent.Feed(std::vector<int16_t>(kRate * 5), kLevel);
    CHECK_FALSE(silent.Sang());
    CHECK_FALSE(silent.Knocked());
}

TEST_CASE("A knock on a microphone is heard at once, and a bump isn't") {
    MicEar ear;
    Room(ear, 1, -50);
    Knock(ear, -25);
    CHECK_FALSE(ear.Knocked());
    Knock(ear, -3);
    CHECK(ear.Knocked());
    CHECK_FALSE(ear.Sang());
    // as its microphone opens, it's a click
    MicEar fresh;
    Knock(fresh, -3);
    CHECK_FALSE(fresh.Knocked());
}
