#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>

// Opt-in players (src/Hooks/opt_in.h): who's on the next song, and whether
// someone is at the microphone. Apart from the game so it can be unit tested.

namespace band3::opt_in {

using Clock = std::chrono::steady_clock;
inline constexpr size_t kPads = 4;
using Pads = uint32_t;  // a bit for each

// The choosing of parts before a song. Whoever presses a button is in, whether
// they were in the band or not. The first one in starts the wait, and whoever
// is in the band and hasn't done anything by its end is out of it, so the song
// starts without them. With nobody in, nobody leaves: the menus need someone.
class Roll {
public:
    struct Pad {
        bool known = false;      // the game has said where it is
        bool connected = false;
        bool joined = false;     // in the band
        bool picked = false;     // has a part for this song, chosen or signed up for
        bool ready = false;      // done choosing
    };
    struct Now {
        bool choosing = false;   // the part select is up
        std::array<Pad, kPads> pads{};
        Pads pressed = 0;        // since the last time
        Pads start = 0;          // those of them that pressed Start, which the game joins for itself
        bool mic_waiting = false;  // vocals are free, and nobody's been heard yet
        Clock::duration wait{};
    };
    struct Result {
        Pads leave = 0, join = 0;
        // the song isn't to start yet: someone who isn't in the band still may
        bool hold = false;
        bool anyone = false;      // somebody's in
        // until the rest are out; none with nobody in, or nobody to wait for
        std::optional<int> seconds_left;
    };
    Result Update(const Now& now, Clock::time_point time);

private:
    struct Player {
        std::optional<Clock::time_point> last;     // their last sign of life
        std::optional<Clock::time_point> join_at;  // when to press Start for them
        bool picked = false;
    };
    bool open_ = false;
    std::array<Player, kPads> players_{};
    std::optional<Clock::time_point> since_;  // somebody's been in
};

// Hears somebody at a microphone over the room: a knock on it, or singing for
// long enough. What's been going on all along, music in the room among it, is
// taken for the room. 48 kHz mono.
class MicEar {
public:
    // `level`: how loud singing is at least, in dBFS
    void Feed(std::span<const int16_t> samples, double level);
    bool Knocked() const { return knocked_; }
    bool Sang() const { return sang_; }
    // what it's heard is dealt with, or too old to count
    void Forget() { knocked_ = sang_ = false, voiced_ms_ = 0; }

private:
    static constexpr int kBlock = 480;  // 10 ms
    void Block(double level);

    double sum_ = 0, peak_ = 0;
    int count_ = 0;
    int blocks_ = 0;
    double room_ = 0;  // dBFS
    double voiced_ms_ = 0;
    bool knocked_ = false, sang_ = false;
};

}  // namespace band3::opt_in
