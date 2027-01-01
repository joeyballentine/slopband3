#include "ambient_model.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <numeric>
#include <utility>
#include "src/Audio/mix_recorder.h"

namespace band3::ambient {

namespace {

// what counts as moving a stick, of 32767
constexpr int kStickMoved = 16000;
// fades: in gently, and out of the way of whoever's back
constexpr float kFadeInSeconds = 2.0f, kFadeOutSeconds = 0.5f;
constexpr double kCardSeconds = 20.0, kCardFade = 1.5;

}  // namespace

bool IdleScreen(std::string_view screen) {
    if (screen.find("endgame") != std::string_view::npos) return true;
    if (screen.find("vignette") != std::string_view::npos || screen.find("loading") != std::string_view::npos) {
        return false;
    }
    for (const std::string_view start :
         {"main_hub_screen", "song_select_screen", "part_difficulty_screen", "accomplishment", "campaign_",
          "customize_", "edit_setlist_screen", "hint_goalcomplete", "manage_band_screen", "practice_sel_"}) {
        if (screen.starts_with(start)) return true;
    }
    return false;
}

void Switch::Update(const Now& now, Clock::time_point time) {
    const bool moved = !now.screen.empty() && now.screen != screen_;
    if (moved) screen_ = now.screen;
    in_song_ = now.in_song;
    // the game going somewhere is someone's doing
    if (moved || now.in_song || now.taken || !since_) {
        since_ = time;
        on_ = false;
        return;
    }
    if (now.queue) {
        // the next song's players are wanted; the host may still ask for it
        since_ = time;
        if (!asked_) on_ = false;
        return;
    }
    if (!on_ && now.idle && IdleScreen(now.screen) && time - *since_ >= *now.idle) {
        on_ = true;
        asked_ = false;
    }
}

bool Switch::Wake(Clock::time_point time) {
    since_ = time;
    return std::exchange(on_, false);
}

bool Switch::Start() {
    if (in_song_ || screen_.empty()) return false;
    on_ = asked_ = true;
    return true;
}

bool PadWatch::Used(uint16_t buttons, int16_t x, int16_t y) {
    const bool pressed = known_ && (buttons & ~last_);
    const bool moved = std::abs(x - x_) > kStickMoved || std::abs(y - y_) > kStickMoved;
    last_ = buttons;
    const bool used = pressed || (known_ && moved);
    if (!known_ || moved) {
        x_ = x;
        y_ = y;
    }
    known_ = true;
    return used;
}

uint16_t PadWatch::Shown(uint16_t buttons, bool on) {
    // those down as it goes off stay hidden until they come up
    held_ = on ? buttons : uint16_t(held_ & buttons);
    return uint16_t(buttons & ~held_);
}

std::optional<size_t> Shuffle::Next(const std::vector<std::string>& names) {
    std::vector<size_t> left;
    for (int round = 0; round < 2 && left.empty(); round++) {
        if (round) played_.clear();
        for (size_t i = 0; i < names.size(); i++) {
            if (!played_.contains(names[i]) && !left_out_.contains(names[i])) left.push_back(i);
        }
    }
    if (left.empty()) return std::nullopt;
    // a new round doesn't start with the song just played
    if (left.size() > 1) std::erase_if(left, [&](size_t i) { return names[i] == last_; });
    if (left.empty()) return std::nullopt;
    const size_t pick = left[std::uniform_int_distribution<size_t>(0, left.size() - 1)(random_)];
    last_ = names[pick];
    played_.insert(last_);
    return pick;
}

std::optional<std::vector<Gain>> InstrumentalGains(const SongChannels& song, int channels) {
    if (song.vocal_parts > 0 && song.vocals.empty()) return std::nullopt;
    std::vector<Gain> gains(size_t(std::max(0, channels)));
    for (size_t c = 0; c < gains.size(); c++) {
        const float pan = c < song.pans.size() ? std::clamp(song.pans[c], -1.0f, 1.0f) : 0.0f;
        const float level = c < song.vols.size() ? std::pow(10.0f, song.vols[c] / 20.0f) : 1.0f;
        // as loud in the middle as at a side
        const float angle = (pan + 1.0f) * std::numbers::pi_v<float> / 4.0f;
        gains[c] = {level * std::cos(angle), level * std::sin(angle)};
    }
    for (const auto* out : {&song.vocals, &song.crowd, &song.multi}) {
        for (const int c : *out) {
            if (c >= 0 && c < channels) gains[size_t(c)] = {};
        }
    }
    return gains;
}

Resampler::Resampler(int from, int to) {
    const int64_t common = std::gcd(from, to);
    up_ = to / common;
    down_ = from / common;
    in_.assign(size_t(kTaps / 2 - 1) * 2, 0.0f);
    if (up_ == down_) return;
    // a sinc under a Blackman window, its cutoff a little below the lower rate's half
    const double cutoff = 0.95 * std::min(1.0, double(to) / from);
    taps_.resize(size_t(up_) * kTaps);
    for (int64_t phase = 0; phase < up_; phase++) {
        float* taps = taps_.data() + size_t(phase) * kTaps;
        double sum = 0;
        double exact[kTaps];
        for (int k = 0; k < kTaps; k++) {
            const double x = k - (kTaps / 2 - 1) - double(phase) / double(up_);
            const double angle = std::numbers::pi * x;
            const double window = 0.42 + 0.5 * std::cos(2 * angle / kTaps) + 0.08 * std::cos(4 * angle / kTaps);
            exact[k] = (x == 0 ? cutoff : std::sin(cutoff * angle) / angle) * window;
            sum += exact[k];
        }
        for (int k = 0; k < kTaps; k++) taps[k] = float(exact[k] / sum);
    }
}

void Resampler::Push(const float* stereo, size_t frames, std::vector<float>& out) {
    if (taps_.empty()) {
        out.insert(out.end(), stereo, stereo + frames * 2);
        return;
    }
    in_.insert(in_.end(), stereo, stereo + frames * 2);
    const int64_t have = int64_t(in_.size() / 2);
    for (; at_ / up_ + kTaps <= have; at_ += down_) {
        const float* in = in_.data() + size_t(at_ / up_) * 2;
        const float* taps = taps_.data() + size_t(at_ % up_) * kTaps;
        float left = 0, right = 0;
        for (int k = 0; k < kTaps; k++) {
            left += in[2 * k] * taps[k];
            right += in[2 * k + 1] * taps[k];
        }
        out.push_back(left);
        out.push_back(right);
    }
    const int64_t done = std::min(at_ / up_, have);
    in_.erase(in_.begin(), in_.begin() + done * 2);
    at_ -= done * up_;
}

size_t Ring::Write(const float* stereo, size_t frames) {
    const uint64_t at = written_.load(std::memory_order_relaxed);
    const size_t count = std::min(frames, frames_ - size_t(at - read_.load(std::memory_order_acquire)));
    for (size_t i = 0; i < count; i++) {
        const size_t slot = size_t((at + i) % frames_) * 2;
        data_[slot] = stereo[2 * i];
        data_[slot + 1] = stereo[2 * i + 1];
    }
    written_.store(at + count, std::memory_order_release);
    return count;
}

size_t Ring::Read(float* stereo, size_t frames) {
    const uint64_t at = read_.load(std::memory_order_relaxed);
    const size_t count = std::min(frames, size_t(written_.load(std::memory_order_acquire) - at));
    for (size_t i = 0; i < count; i++) {
        const size_t slot = size_t((at + i) % frames_) * 2;
        stereo[2 * i] = data_[slot];
        stereo[2 * i + 1] = data_[slot + 1];
    }
    read_.store(at + count, std::memory_order_release);
    return count;
}

size_t Mixer::Process(uint8_t* planes, bool on, float volume, Ring& ring) {
    using audio::kMixBlockFrames;
    if (!on && fade_ <= 0) {
        ring.Clear();
        return 0;
    }
    float ours[kMixBlockFrames * 2] = {};
    const size_t played = ring.Read(ours, kMixBlockFrames);
    const float step = on ? 1.0f / (kFadeInSeconds * audio::kMixRate) : -1.0f / (kFadeOutSeconds * audio::kMixRate);
    for (size_t i = 0; i < kMixBlockFrames; i++) {
        fade_ = std::clamp(fade_ + step, 0.0f, 1.0f);
        for (size_t plane = 0; plane < 6; plane++) {
            uint8_t* at = planes + (plane * kMixBlockFrames + i) * 4;
            uint32_t bits;
            std::memcpy(&bits, at, 4);
            float sample = std::bit_cast<float>(std::byteswap(bits)) * (1.0f - fade_);
            // front left and right
            if (plane < 2) sample += std::clamp(ours[2 * i + plane] * volume, -1.0f, 1.0f) * fade_;
            bits = std::byteswap(std::bit_cast<uint32_t>(sample));
            std::memcpy(at, &bits, 4);
        }
    }
    return played;
}

Card CardAt(double seconds) {
    seconds = std::max(0.0, seconds);
    const uint64_t turn = uint64_t(seconds / kCardSeconds);
    const double in = seconds - double(turn) * kCardSeconds;
    // spread evenly, never near the last place (the plastic number's powers)
    const auto part = [&](double k) { return float(std::fmod(0.5 + k * double(turn), 1.0)); };
    const double edge = std::min(in, kCardSeconds - in) / kCardFade;
    return {part(0.7548776662466927), part(0.5698402909980532), float(std::clamp(edge, 0.0, 1.0))};
}

}  // namespace band3::ambient
