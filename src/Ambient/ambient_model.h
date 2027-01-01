#pragma once
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <atomic>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// Ambient mode's rules and its sound, apart from the game so they can be unit
// tested: when it comes on and goes off, which song is next, how a song's
// channels become an instrumental, and how that goes over the game's own
// sound. ambient.h runs them.

namespace band3::ambient {

using Clock = std::chrono::steady_clock;

// The screens it comes on by itself over: the main menu, the song list and
// other menus that wait on a player, and a song's results. Not loading
// screens, movies, credits or calibration, which wait on nobody.
bool IdleScreen(std::string_view screen);

// When it's on.
class Switch {
public:
    struct Now {
        std::string_view screen;  // empty between two
        bool in_song = false;     // up to its results
        bool taken = false;       // one of band3's own menus is up
        bool queue = false;       // the party's queue screen is, with songs waiting
        // how long with nobody doing anything; nullopt for never
        std::optional<std::chrono::seconds> idle;
    };
    void Update(const Now& now, Clock::time_point time);
    // somebody did something; whether it was on
    bool Wake(Clock::time_point time);
    // the host's; false in a song, or before the game has a screen up
    bool Start();

    bool On() const { return on_; }
    // it was the host who put it on
    bool Asked() const { return on_ && asked_; }

private:
    bool on_ = false, asked_ = false;
    bool in_song_ = false;
    std::string screen_;  // the last with a name
    std::optional<Clock::time_point> since_;
};

// What a pad's reads say of its player, and what the game sees of them: a
// press that ends ambient mode isn't also one in the menus under it.
class PadWatch {
public:
    // a button going down, or the left stick going a good way. (The right
    // stick is a guitar's whammy and tilt, which never rest.)
    bool Used(uint16_t buttons, int16_t x, int16_t y);
    // the buttons the game may see; `on` as it was before this read
    uint16_t Shown(uint16_t buttons, bool on);

private:
    bool known_ = false;
    uint16_t last_ = 0, held_ = 0;
    int x_ = 0, y_ = 0;
};

// Songs in a random order, each once before any comes again.
class Shuffle {
public:
    explicit Shuffle(uint32_t seed) : random_(seed) {}
    // an index into `names`; nullopt when every one is left out
    std::optional<size_t> Next(const std::vector<std::string>& names);
    // not that one again, as it has no instrumental
    void LeaveOut(const std::string& name) { left_out_.insert(name); }

private:
    std::mt19937 random_;
    std::unordered_set<std::string> played_, left_out_;
    std::string last_;
};

// A song's audio channels as the game mixes them
struct SongChannels {
    std::vector<int> vocals, crowd, multi;
    std::vector<float> pans;  // -1 left to 1 right, a channel each
    std::vector<float> vols;  // decibels
    int vocal_parts = 0;
};

struct Gain {
    float left = 0, right = 0;
};
// What each of `channels` adds to the instrumental: nothing for the vocals,
// the crowd singing along and the game's multi channels (which it leaves out
// of previews too). nullopt when the song is sung and no channel has just the
// vocals.
std::optional<std::vector<Gain>> InstrumentalGains(const SongChannels& song, int channels);

// To the mix's rate, stereo interleaved, a stretch at a time.
class Resampler {
public:
    Resampler(int from, int to);
    void Push(const float* stereo, size_t frames, std::vector<float>& out);

private:
    static constexpr int kTaps = 32;
    int64_t up_, down_;        // to / from, in lowest terms
    int64_t at_ = 0;           // the next frame out, in 1 / up_ frames in, from in_'s first
    std::vector<float> taps_;  // kTaps for each of up_ phases
    std::vector<float> in_;    // stereo, from before what's been pushed
};

// Stereo frames from the player's thread to the audio's: one writer, one reader.
class Ring {
public:
    explicit Ring(size_t frames) : data_(frames * 2), frames_(frames) {}
    // as many as fit; returns how many
    size_t Write(const float* stereo, size_t frames);
    size_t Read(float* stereo, size_t frames);
    // the reader's
    void Clear() { read_.store(written_.load(std::memory_order_acquire), std::memory_order_release); }
    size_t Waiting() const {
        return size_t(written_.load(std::memory_order_acquire) - read_.load(std::memory_order_acquire));
    }

private:
    std::vector<float> data_;
    size_t frames_;
    std::atomic<uint64_t> written_{0}, read_{0};
};

// The instrumental over the game's own sound, which fades out under it and
// back in after. The audio thread's.
class Mixer {
public:
    // One block as XAudio's hook has it (src/Audio/mix_recorder.h), changed in
    // place, or left alone while it's off. Returns the frames of `ring` played.
    size_t Process(uint8_t* big_endian_planes, bool on, float volume, Ring& ring);

private:
    float fade_ = 0;  // 0 the game's sound, 1 the instrumental
};

// Where the song's name is on the screen, and how clear: it moves now and then
// so nothing stays in one place for a screen to burn in. Parts of the room
// there is, 0..1.
struct Card {
    float x = 0, y = 0, alpha = 0;
};
Card CardAt(double seconds);

}  // namespace band3::ambient
