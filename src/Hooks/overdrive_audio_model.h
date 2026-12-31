#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

// The levels of overdrive_audio, apart from the hooks (src/Hooks/overdrive_audio.cpp)
// so they can be tested.

namespace band3::overdrive_audio {

constexpr float kPartBoostDb = 2.5f;
// for a part given the reverb, which adds about 2 dB of its own (measured on drums)
constexpr float kReverbPartBoostDb = 1.0f;
constexpr float kReverbDb = -9.0f;  // the game's guitar has -6
constexpr float kCrowdLiftDb = 6.0f;
constexpr float kRampInSeconds = 0.15f;
constexpr float kRampOutSeconds = 0.5f;

// The game's silence (DbToRatio gives 0 at or below it)
constexpr float kSilentDb = -96.0f;

inline float DbToRatio(float db) { return db <= kSilentDb ? 0.0f : std::pow(10.0f, db / 20.0f); }
inline float RatioToDb(float ratio) {
    return ratio <= 0.0f ? kSilentDb : std::max(20.0f * std::log10(ratio), kSilentDb);
}

// How far an overdrive's effect has come in: 0 off, 1 full
class Ramp {
public:
    // `seconds` later, with overdrive on or off
    float Step(bool on, float seconds) {
        level_ = on ? std::min(level_ + seconds / kRampInSeconds, 1.0f)
                    : std::max(level_ - seconds / kRampOutSeconds, 0.0f);
        return level_;
    }
    float Level() const { return level_; }

private:
    float level_ = 0.0f;
};

// What to multiply the part's own volume by
inline float PartGain(float level, bool with_reverb) {
    return DbToRatio((with_reverb ? kReverbPartBoostDb : kPartBoostDb) * level);
}

// The channels of the song's audio that only `track` plays, of the `tracks`'
// channels. None when they're the whole song (a single mixed track): boosting
// those would raise everyone's part.
inline std::vector<int> OwnChannels(const std::vector<std::vector<int>>& tracks,
                                    size_t channel_count, size_t track) {
    std::vector<int> own;
    if (track >= tracks.size()) return own;
    for (const int channel : tracks[track]) {
        const bool shared = std::ranges::any_of(tracks, [&](const std::vector<int>& other) {
            return &other != &tracks[track] && std::ranges::find(other, channel) != other.end();
        });
        if (!shared) own.push_back(channel);
    }
    if (own.size() >= channel_count) own.clear();
    return own;
}

}  // namespace band3::overdrive_audio
