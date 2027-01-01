#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "src/Ambient/ambient_model.h"

// The clip of a song a guest hears on their phone (song_preview.h), apart from
// the game and the decoder so it can be unit tested.

namespace band3::party_queue {

struct PreviewWindow {
    double from = 0, seconds = 0;
};
// Where the clip is, from the song's own preview times: those the game plays
// over its song list. At most 30 seconds, which is also the length for a song
// whose times make no sense.
PreviewWindow WindowOf(float start_ms, float end_ms);

// Takes the song a block at a time and mixes it down to one channel, as a
// phone's speaker is, at the rate the song has. Everything is in it that the
// game has in its own previews: the vocals too, but not the crowd singing
// along or the multi channels.
class PreviewClip {
public:
    PreviewClip(ambient::SongChannels song, double seconds) : song_(std::move(song)), seconds_(seconds) {}
    // channel c's i-th sample at samples[c * frames + i]
    void Add(const float* samples, int channels, int frames, int rate);
    bool Full() const { return rate_ > 0 && mono_.size() >= size_t(seconds_ * rate_); }
    // A 16-bit WAV, faded in and out, and brought to the same peak for every
    // song; empty when there was no sound
    std::string Wav() const;

private:
    ambient::SongChannels song_;
    double seconds_;
    int rate_ = 0;
    std::vector<float> gains_, mono_;
};

}  // namespace band3::party_queue
