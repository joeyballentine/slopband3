#include "opt_in_model.h"
#include <algorithm>
#include <cmath>

namespace band3::opt_in {

namespace {

// the game joins whoever presses Start, when it's let through to it
constexpr auto kOwnJoin = std::chrono::milliseconds(500);

// a knock: this much over the level singing needs, and over the room
constexpr double kKnockOverLevel = 20, kKnockOverRoom = 24;
constexpr double kVoiceOverRoom = 10;
constexpr double kVoiceMs = 600;
// The room's level follows quiet quickly, and sound slowly, in dB a block
constexpr double kRoomFalls = 0.2, kRoomRises = 0.06;
// a microphone just opened may click
constexpr int kSettleBlocks = 30;
constexpr double kSilence = -100;

double Db(double x) { return x > 1e-5 ? 20 * std::log10(x) : kSilence; }

}  // namespace

Roll::Result Roll::Update(const Now& now, Clock::time_point time) {
    Result out;
    if (!now.choosing) {
        open_ = false;
        since_.reset();
        return out;
    }
    const bool opening = !open_;
    if (opening) {
        open_ = true;
        players_ = {};
    }
    bool rest = now.mic_waiting;  // someone who may yet be in
    bool outside = now.mic_waiting;  // whom the game itself doesn't wait for
    for (size_t i = 0; i < kPads; i++) {
        const Pad& pad = now.pads[i];
        Player& player = players_[i];
        const Pads bit = 1u << i;
        if (!pad.known) continue;
        // the press that brought the part select up isn't an answer to it
        if (!opening && (now.pressed & bit)) {
            player.last = time;
            if (!pad.joined && !player.join_at) player.join_at = now.start & bit ? time + kOwnJoin : time;
        }
        if (pad.joined && pad.picked && !player.picked) player.last = time;
        player.picked = pad.joined && pad.picked;
        if (pad.joined) {
            player.join_at.reset();
        } else if (player.join_at && time >= *player.join_at) {
            out.join |= bit;
            player.join_at.reset();
        }
        const bool in = pad.joined && (pad.ready || (player.last && time - *player.last < now.wait));
        out.anyone = out.anyone || in;
        if (pad.joined && !in) rest = true;
        if (!pad.joined && pad.connected) rest = outside = true;
    }
    if (!out.anyone) {
        since_.reset();
        return out;
    }
    if (!since_) since_ = time;
    const auto left = *since_ + now.wait - time;
    if (left > Clock::duration::zero()) {
        out.hold = outside;
        if (rest) out.seconds_left = static_cast<int>(std::chrono::ceil<std::chrono::seconds>(left).count());
        return out;
    }
    for (size_t i = 0; i < kPads; i++) {
        const Pad& pad = now.pads[i];
        const Player& player = players_[i];
        if (!pad.known || !pad.joined || pad.ready) continue;
        if (!player.last || time - *player.last >= now.wait) out.leave |= 1u << i;
    }
    return out;
}

void MicEar::Feed(std::span<const int16_t> samples, double level) {
    for (const int16_t sample : samples) {
        const double x = sample / 32768.0;
        sum_ += x * x;
        peak_ = std::max(peak_, std::abs(x));
        if (++count_ == kBlock) Block(level);
    }
}

void MicEar::Block(double level) {
    const double loud = Db(std::sqrt(sum_ / kBlock)), peak = Db(peak_);
    sum_ = peak_ = 0;
    count_ = 0;
    if (blocks_ == 0) room_ = loud;
    if (blocks_ < kSettleBlocks) {
        blocks_++;
        room_ = std::min(room_, loud);
        return;
    }
    if (peak >= level + kKnockOverLevel && peak >= room_ + kKnockOverRoom) knocked_ = true;
    if (loud >= level && loud >= room_ + kVoiceOverRoom) voiced_ms_ += 10;
    else voiced_ms_ = std::max(0.0, voiced_ms_ - 5);  // breaths between words
    if (voiced_ms_ >= kVoiceMs) sang_ = true;
    room_ += loud < room_ ? (loud - room_) * kRoomFalls : std::min(kRoomRises, loud - room_);
}

}  // namespace band3::opt_in
