#include "phone_mics.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace band3::phone_mics {

namespace {

constexpr std::array<std::string_view, kParts> kNames{"lead", "harm2", "harm3"};
// more than this from a phone is a slow network or a made-up number
constexpr double kMaxPhoneDelayMs = 150;

}

std::string_view PartName(Part part) { return kNames[static_cast<size_t>(part)]; }

std::optional<Part> PartFromName(std::string_view name) {
    for (size_t i = 0; i < kParts; i++) {
        if (kNames[i] == name) return static_cast<Part>(i);
    }
    return std::nullopt;
}

std::optional<int> PickSlot(Part part, const SlotUses& uses, const std::array<bool, kParts>& phones) {
    const auto own = static_cast<size_t>(part);
    if (!phones[own] && uses[own] != SlotUse::kChosenMic) return static_cast<int>(own);
    for (const SlotUse wanted : {SlotUse::kFree, SlotUse::kDefaultMic}) {
        for (size_t i = 0; i < kParts; i++) {
            if (!phones[i] && uses[i] == wanted) return static_cast<int>(i);
        }
    }
    return std::nullopt;
}

Phones::JoinResult Phones::Join(Part part, int rate, const std::string& token, bool take,
                                Clock::time_point now) {
    if (!allowed_) return JoinResult::kOff;
    if (rate < audio::phone_mic::kMinRate || rate > audio::phone_mic::kMaxRate) return JoinResult::kBadRate;
    Expire(now);
    const auto wanted = static_cast<size_t>(part);
    if (phones_[wanted] && phones_[wanted]->token != token) {
        if (!take) return JoinResult::kPartTaken;
        Drop(wanted);
    }
    Leave(token);
    std::array<bool, kParts> used{};
    for (const auto& phone : phones_) {
        if (phone) used[static_cast<size_t>(phone->slot)] = true;
    }
    const auto slot = PickSlot(part, slots_.Uses(), used);
    if (!slot) return JoinResult::kNoSlot;
    auto stream = std::make_shared<audio::phone_mic::Stream>(rate);
    slots_.Attach(*slot, stream);
    phones_[wanted] = Phone{token, *slot, std::move(stream), 0, now};
    return JoinResult::kJoined;
}

void Phones::Drop(size_t part) {
    if (!phones_[part]) return;
    slots_.Detach(phones_[part]->slot);
    phones_[part].reset();
}

void Phones::Leave(std::string_view token) {
    for (size_t i = 0; i < kParts; i++) {
        if (phones_[i] && phones_[i]->token == token) Drop(i);
    }
}

void Phones::Allow(bool allowed) {
    allowed_ = allowed;
    if (allowed) return;
    for (size_t i = 0; i < kParts; i++) Drop(i);
}

bool Phones::Audio(std::string_view token, uint64_t at, std::string_view samples, double delay_ms,
                   Clock::time_point now) {
    for (auto& phone : phones_) {
        if (!phone || phone->token != token) continue;
        const size_t count = samples.size() / 2;
        if (samples.size() % 2 != 0 || count > phone->stream->MaxPacketSamples()) return false;
        std::vector<int16_t> pcm(count);
        for (size_t i = 0; i < count; i++) {
            pcm[i] = static_cast<int16_t>(static_cast<uint16_t>(
                static_cast<uint8_t>(samples[i * 2]) | static_cast<uint8_t>(samples[i * 2 + 1]) << 8));
        }
        if (!phone->stream->Push(at, pcm, now)) return false;
        // NaN too comes out as 0
        phone->delay_ms = delay_ms > 0 ? std::min(delay_ms, kMaxPhoneDelayMs) : 0;
        phone->heard = now;
        return true;
    }
    return false;
}

void Phones::Expire(Clock::time_point now) {
    for (size_t i = 0; i < kParts; i++) {
        if (phones_[i] && now - phones_[i]->heard > kTimeout) Drop(i);
    }
}

std::optional<int> Phones::SlotOf(std::string_view token) const {
    for (const auto& phone : phones_) {
        if (phone && phone->token == token) return phone->slot;
    }
    return std::nullopt;
}

std::array<bool, kParts> Phones::Taken() const {
    std::array<bool, kParts> taken{};
    for (size_t i = 0; i < kParts; i++) taken[i] = phones_[i].has_value();
    return taken;
}

std::array<double, kParts> Phones::DelaysMs() const {
    std::array<double, kParts> delays{};
    for (const auto& phone : phones_) {
        if (phone) delays[static_cast<size_t>(phone->slot)] = phone->delay_ms + phone->stream->DelayMs();
    }
    return delays;
}

}
