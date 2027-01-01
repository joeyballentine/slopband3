#include "song_preview_model.h"
#include <algorithm>
#include <cmath>

namespace band3::party_queue {

namespace {

constexpr double kLongest = 30, kShortest = 5;
constexpr double kFadeIn = 0.3, kFadeOut = 1.5;
constexpr float kPeak = 0.9f;
// a quiet song isn't made louder than this
constexpr float kMostGain = 4;
// less than this is nothing to hear
constexpr float kSilence = 0.0005f;

void Little(std::string& out, uint32_t value, int bytes) {
    for (int i = 0; i < bytes; i++) out += char(value >> (8 * i) & 0xFF);
}

}  // namespace

PreviewWindow WindowOf(float start_ms, float end_ms) {
    PreviewWindow window{0, kLongest};
    if (std::isfinite(start_ms) && start_ms > 0) window.from = start_ms / 1000.0;
    const double seconds = end_ms / 1000.0 - window.from;
    if (std::isfinite(seconds) && seconds >= kShortest) window.seconds = std::min(seconds, kLongest);
    return window;
}

void PreviewClip::Add(const float* samples, int channels, int frames, int rate) {
    if (channels <= 0 || frames <= 0 || rate <= 0 || Full()) return;
    if (!rate_) {
        rate_ = rate;
        ambient::SongChannels all = song_;
        all.vocals.clear();
        all.vocal_parts = 0;
        const auto gains = ambient::InstrumentalGains(all, channels);
        for (const ambient::Gain& gain : *gains) gains_.push_back((gain.left + gain.right) / 2);
    }
    const size_t at = mono_.size();
    mono_.resize(at + size_t(frames));
    for (size_t c = 0; c < std::min(size_t(channels), gains_.size()); c++) {
        if (gains_[c] == 0) continue;
        const float* in = samples + c * size_t(frames);
        for (size_t i = 0; i < size_t(frames); i++) mono_[at + i] += in[i] * gains_[c];
    }
}

std::string PreviewClip::Wav() const {
    const size_t count = std::min(mono_.size(), size_t(seconds_ * rate_));
    float peak = 0;
    for (size_t i = 0; i < count; i++) peak = std::max(peak, std::abs(mono_[i]));
    if (!(peak > kSilence)) return {};
    const float level = std::min(kPeak / peak, kMostGain);

    std::string out;
    const uint32_t bytes = uint32_t(count * 2);
    out.reserve(44 + bytes);
    out += "RIFF";
    Little(out, 36 + bytes, 4);
    out += "WAVEfmt ";
    Little(out, 16, 4);
    Little(out, 1, 2);  // PCM
    Little(out, 1, 2);  // channels
    Little(out, uint32_t(rate_), 4);
    Little(out, uint32_t(rate_) * 2, 4);
    Little(out, 2, 2);
    Little(out, 16, 2);
    out += "data";
    Little(out, bytes, 4);
    for (size_t i = 0; i < count; i++) {
        const double in = double(i) / rate_ / kFadeIn, left = double(count - i) / rate_ / kFadeOut;
        const float fade = float(std::min({1.0, in, left}));
        const float value = std::clamp(mono_[i] * level * fade, -1.0f, 1.0f);
        Little(out, uint32_t(int32_t(std::lround(value * 32767))), 2);
    }
    return out;
}

}  // namespace band3::party_queue
