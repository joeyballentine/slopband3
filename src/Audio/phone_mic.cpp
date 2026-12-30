#include "phone_mic.h"
#include <algorithm>
#include <cmath>
#include "usb_mic.h"

namespace band3::audio::phone_mic {

namespace {

// further than this from where it should be, reading jumps; nearer, it runs
// slightly fast or slow, which also follows a phone's clock that isn't quite
// at its rate
constexpr double kJumpMs = 30;
// 0.6% is a tenth of a semitone: too little to change what the game hears
constexpr double kMaxSpeedup = 0.006;
// a packet this far from where the last ones put it starts the stream over
constexpr double kRestartMs = 1000;
// the most owed at once: after a stall, the rest is skipped
constexpr double kMaxOwedMs = 100;

double Seconds(Clock::duration d) { return std::chrono::duration<double>(d).count(); }

}

Stream::Stream(int rate) : rate_(rate), ring_(static_cast<size_t>(rate) * 2) {}

size_t Stream::MaxPacketSamples() const {
    return static_cast<size_t>(rate_) * kMaxPacket.count() / 1000;
}

double Stream::Elapsed(Clock::time_point now) const { return Seconds(now - epoch_) * rate_; }

void Stream::Restart() {
    end_ = -1;
    arrivals_ = {};
    newest_bucket_ = 0;
    reading_ = false;
}

bool Stream::Window(double& base, double& worst) const {
    bool any = false;
    for (const Arrivals& a : arrivals_) {
        if (a.bucket < 0 || a.bucket <= newest_bucket_ - static_cast<int64_t>(arrivals_.size())) continue;
        base = any ? std::min(base, a.newest) : a.newest;
        worst = any ? std::max(worst, a.oldest) : a.oldest;
        any = true;
    }
    return any;
}

double Stream::Delay(double worst_after_base) const {
    const double low = static_cast<double>(kMinDelay.count()) * rate_ / 1000;
    const double high = static_cast<double>(kMaxDelay.count()) * rate_ / 1000;
    // 2 ms over what was needed, for the reader's own timing
    return std::clamp(worst_after_base + rate_ * 0.002, low, high);
}

bool Stream::Push(uint64_t at, std::span<const int16_t> samples, Clock::time_point now) {
    // a phone records for hours at most; past this the arithmetic could overflow
    constexpr uint64_t kMaxPosition = uint64_t{1} << 40;
    if (samples.empty() || samples.size() > MaxPacketSamples() || at > kMaxPosition) return false;
    std::lock_guard lock(mutex_);
    const auto start = static_cast<int64_t>(at);
    const auto end = start + static_cast<int64_t>(samples.size());
    const double newest = Elapsed(now) - static_cast<double>(end);
    double base = 0, worst = 0;
    if (Window(base, worst) && std::abs(newest - base) > kRestartMs * rate_ / 1000) Restart();

    const int64_t bucket = std::chrono::duration_cast<std::chrono::milliseconds>(now - epoch_) / kBucket;
    if (bucket != newest_bucket_) {
        // a phone that stopped recording for a moment (a call, a notification)
        // sends everything late from then on, by its count: not one packet of
        // the last bucket was on time
        const Arrivals& last = arrivals_[static_cast<size_t>(newest_bucket_) % arrivals_.size()];
        if (end_ >= 0 && last.newest - base > static_cast<double>(kMaxDelay.count()) * rate_ / 1000) Restart();
        newest_bucket_ = bucket;
    }
    Arrivals& arrivals = arrivals_[static_cast<size_t>(bucket) % arrivals_.size()];
    const double oldest = newest + static_cast<double>(samples.size());
    if (arrivals.bucket != bucket) {
        arrivals = {bucket, newest, oldest};
    } else {
        arrivals.newest = std::min(arrivals.newest, newest);
        arrivals.oldest = std::max(arrivals.oldest, oldest);
    }

    const auto size = static_cast<int64_t>(ring_.size());
    if (end_ < 0) {
        std::ranges::fill(ring_, int16_t{0});
        end_ = start;
    }
    // silence until the missing ones come
    for (int64_t i = std::max(end_, start - size); i < start; i++) ring_[static_cast<size_t>(i % size)] = 0;
    for (size_t i = 0; i < samples.size(); i++) {
        const int64_t position = start + static_cast<int64_t>(i);
        if (position < end_ - size) continue;
        ring_[static_cast<size_t>(position % size)] = samples[i];
    }
    end_ = std::max(end_, end);
    return true;
}

int16_t Stream::At(int64_t index) const {
    const auto size = static_cast<int64_t>(ring_.size());
    if (index < 0 || index >= end_ || index < end_ - size) return 0;
    return ring_[static_cast<size_t>(index % size)];
}

size_t Stream::Read(std::span<uint8_t> out, Clock::time_point now) {
    std::lock_guard lock(mutex_);
    double base = 0, worst = 0;
    if (!Window(base, worst)) return 0;
    const double target = Elapsed(now) - base - Delay(worst - base);
    if (!reading_) {
        reading_ = true;
        play_ = target;
        read_at_ = now;
        return 0;
    }
    if (Seconds(now - read_at_) * 1000 > kMaxOwedMs) {
        read_at_ = now - std::chrono::milliseconds(static_cast<int>(kMaxOwedMs));
    }
    const auto owed = static_cast<int64_t>(Seconds(now - read_at_) * usb_mic::kSampleRate);
    const auto count = std::min<int64_t>(owed, static_cast<int64_t>(out.size() / 2));
    if (count <= 0) return 0;
    // by what's written, so a fraction of a sample isn't lost each time
    read_at_ += std::chrono::nanoseconds(count * 1'000'000'000 / usb_mic::kSampleRate);

    const double step = static_cast<double>(rate_) / usb_mic::kSampleRate;
    // where reading should be after this, against where it would be
    double error = target - Seconds(now - read_at_) * rate_ - (play_ + static_cast<double>(count) * step);
    if (std::abs(error) > kJumpMs * rate_ / 1000) {
        play_ += error;
        error = 0;
    }
    // made up over a quarter of a second
    const double speedup = std::clamp(error / (rate_ * 0.25), -kMaxSpeedup, kMaxSpeedup);
    for (int64_t i = 0; i < count; i++) {
        const double floor = std::floor(play_);
        const auto index = static_cast<int64_t>(floor);
        const double t = play_ - floor;
        // Catmull-Rom through the four samples around it
        const double a = At(index - 1), b = At(index), c = At(index + 1), d = At(index + 2);
        const double sample =
            b + 0.5 * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
        const auto bits = static_cast<uint16_t>(
            static_cast<int16_t>(std::clamp(std::lround(sample), -32768L, 32767L)));
        out[static_cast<size_t>(i) * 2] = static_cast<uint8_t>(bits >> 8);
        out[static_cast<size_t>(i) * 2 + 1] = static_cast<uint8_t>(bits);
        play_ += step * (1 + speedup);
    }
    return static_cast<size_t>(count) * 2;
}

double Stream::DelayMs() const {
    std::lock_guard lock(mutex_);
    double base = 0, worst = 0;
    if (!Window(base, worst)) return 0;
    return Delay(worst - base) * 1000 / rate_;
}

}
