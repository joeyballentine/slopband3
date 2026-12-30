#pragma once
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <vector>

// A phone's voice on its way to a mic slot (usb_mic_capture.h's AttachPhone):
// packets of 16-bit samples arrive over Wi-Fi unevenly, and leave as the
// steady 48 kHz the game takes from a USB microphone.
//
// Time is passed in rather than read, so this is testable. Any thread.

namespace band3::audio::phone_mic {

using Clock = std::chrono::steady_clock;

// the rates a browser's microphone can run at
constexpr int kMinRate = 8000;
constexpr int kMaxRate = 96000;

class Stream {
public:
    // The audio held back to cover uneven arrivals follows what the last few
    // seconds needed, within these. Audio later than the most is dropped.
    static constexpr std::chrono::milliseconds kMinDelay{5};
    static constexpr std::chrono::milliseconds kMaxDelay{80};
    // the most one packet can hold
    static constexpr std::chrono::milliseconds kMaxPacket{250};

    // `rate` within kMinRate and kMaxRate
    explicit Stream(int rate);

    int rate() const { return rate_; }
    size_t MaxPacketSamples() const;

    // `at`: how many samples the phone had recorded before this packet's
    // first. Packets may come out of order or leave gaps; false, taking
    // nothing, for an empty or oversized one.
    bool Push(uint64_t at, std::span<const int16_t> samples, Clock::time_point now);

    // Writes the 48 kHz big-endian samples owed at `now` since the last call,
    // silence where the phone's are missing, and returns the bytes written.
    size_t Read(std::span<uint8_t> out, Clock::time_point now);

    // how long samples now wait here, on average, before they're read
    double DelayMs() const;

private:
    // what arrivals looked like in a stretch of kBucket
    struct Arrivals {
        int64_t bucket = -1;
        double newest = 0;  // least samples a packet's end took to get here
        double oldest = 0;  // most its start took
    };
    static constexpr std::chrono::milliseconds kBucket{500};

    void Restart();
    // samples the phone would have recorded by `now`, had it started with this
    double Elapsed(Clock::time_point now) const;
    double Delay(double worst_after_base) const;
    // the arrivals of the last few seconds; false before any
    bool Window(double& base, double& worst) const;
    int16_t At(int64_t index) const;

    const int rate_;
    const Clock::time_point epoch_{};
    mutable std::mutex mutex_;
    std::vector<int16_t> ring_;  // by position, modulo its size
    int64_t end_ = -1;           // past the newest sample; -1 before any
    std::array<Arrivals, 8> arrivals_{};
    int64_t newest_bucket_ = 0;
    bool reading_ = false;
    double play_ = 0;            // the next sample to read
    Clock::time_point read_at_{};
};

}
