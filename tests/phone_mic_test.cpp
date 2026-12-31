// Checks how a phone's voice gets to a mic slot (src/Audio/phone_mic.cpp) and
// which phone gets which slot (src/Net/phone_mics.cpp).

#include <doctest/doctest.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "src/Audio/phone_mic.h"
#include "src/Net/phone_mics.h"

using namespace band3;
using namespace std::chrono_literals;
using audio::phone_mic::Clock;
using audio::phone_mic::Stream;

namespace {

constexpr int kPacket = 10;  // ms

// A phone and the game's 5 ms polls of its slot, on a made-up clock. The phone
// "sings" its own sample count, slowly enough to fit 16 bits, so what comes out
// tells which moment of the recording it is.
struct Call {
    explicit Call(int rate = 48000) : stream(rate), rate(rate) {}

    int16_t Sung(double seconds) const { return static_cast<int16_t>(1000 + seconds * 1000); }

    // `trip(ms)`: how long the packet that ends at `ms` takes, negative for a lost one
    void Run(int ms, const std::function<double(int)>& trip, double phone_speed = 1.0) {
        for (const int until = now_ms + ms; now_ms < until; now_ms++) {
            if (now_ms > 0 && now_ms % kPacket == 0) {
                const double takes = trip(now_ms);
                const auto from = static_cast<uint64_t>(sent);
                sent += rate * kPacket / 1000.0 * phone_speed;
                std::vector<int16_t> samples;
                for (uint64_t i = from; i < static_cast<uint64_t>(sent); i++) {
                    samples.push_back(Sung(static_cast<double>(i) / rate));
                }
                if (takes >= 0) flying.push_back({now_ms + takes, from, std::move(samples)});
            }
            std::erase_if(flying, [&](const Packet& p) {
                if (p.lands > now_ms) return false;
                stream.Push(p.at, p.samples, Now());
                return true;
            });
            if (now_ms % 5 == 0) Read();
        }
    }
    void Read() {
        std::array<uint8_t, 2048> out{};
        const size_t bytes = stream.Read(out, Now());
        read += bytes / 2;
        silent = 0;
        for (size_t i = 0; i + 1 < bytes; i += 2) {
            last = static_cast<int16_t>(out[i] << 8 | out[i + 1]);
            if (last == 0) silent++;
        }
        silences += silent;
        if (last != 0) worst_ms = std::max(worst_ms, LateMs());
    }
    // how long ago what was last read was sung; the made-up voice has 1 ms steps
    double LateMs() const { return now_ms - (last - 1000); }
    void Forget() { silences = 0, worst_ms = 0, read = 0; }
    Clock::time_point Now() const { return Clock::time_point{} + 1h + std::chrono::milliseconds(now_ms); }

    struct Packet {
        double lands;
        uint64_t at;
        std::vector<int16_t> samples;
    };
    Stream stream;
    int rate;
    int now_ms = 0;
    double sent = 0;
    std::vector<Packet> flying;
    int16_t last = 0;
    size_t silent = 0, silences = 0, read = 0;
    double worst_ms = 0;
};

double Steady(int) { return 4; }

}

TEST_CASE("a phone on a steady network is heard whole, tens of milliseconds late at most") {
    Call call;
    call.Run(1000, Steady);
    call.Forget();
    call.Run(5000, Steady);
    CHECK(call.silences == 0);
    // 10 ms packets that take 4 ms: 14 at the least
    CHECK(call.worst_ms >= 14);
    CHECK(call.worst_ms <= 25);
    // 48 kHz for 5 s
    CHECK(call.read == doctest::Approx(240000).epsilon(0.001));
}

TEST_CASE("44.1 kHz comes out as 48 kHz, at the same pitch") {
    Call call(44100);
    call.Run(1000, Steady);
    call.Forget();
    call.Run(5000, Steady);
    CHECK(call.silences == 0);
    CHECK(call.read == doctest::Approx(240000).epsilon(0.001));
    CHECK(call.worst_ms <= 25);
}

TEST_CASE("an uneven network costs delay, not gaps, and only while it lasts") {
    Call call;
    // every fifth packet takes 40 ms more, and lands after later ones
    const auto uneven = [](int ms) { return ms % 50 == 0 ? 44.0 : 4.0; };
    call.Run(3000, uneven);
    call.Forget();
    call.Run(3000, uneven);
    CHECK(call.silences == 0);
    CHECK(call.worst_ms >= 54);
    CHECK(call.worst_ms <= 65);
    call.Run(12000, Steady);
    call.Forget();
    call.Run(1000, Steady);
    CHECK(call.silences == 0);
    CHECK(call.worst_ms <= 25);
}

TEST_CASE("audio later than the most allowed is dropped rather than waited for") {
    Call call;
    const auto late = [](int ms) { return ms % 100 == 0 ? 400.0 : 4.0; };
    call.Run(3000, late);
    call.Forget();
    call.Run(3000, late);
    CHECK(call.worst_ms <= Stream::kMaxDelay.count() + 10);
    // the tenth that came too late, and no more
    CHECK(call.silences > 0);
    CHECK(call.silences <= call.read / 8);
}

TEST_CASE("a lost packet is a gap of its own length") {
    Call call;
    call.Run(1000, Steady);
    call.Forget();
    call.Run(1000, [](int ms) { return ms == 1500 ? -1.0 : 4.0; });
    CHECK(call.silences > 400);
    CHECK(call.silences <= 480);
    CHECK(call.worst_ms <= 25);
}

TEST_CASE("a phone's clock running fast or slow doesn't build up delay or gaps") {
    for (const double speed : {1.0003, 0.9997}) {
        CAPTURE(speed);
        Call call;
        call.Run(3000, Steady, speed);
        call.Forget();
        // 0.3 ms a second: 6 ms in 20 s, as the voice itself runs that far off
        call.Run(20000, Steady, speed);
        CHECK(call.silences == 0);
        CHECK(call.worst_ms <= 34);
        CHECK(call.stream.DelayMs() <= 20);
    }
}

TEST_CASE("a phone that stopped recording for a while is heard on time again") {
    for (const int gap : {300, 5000}) {
        CAPTURE(gap);
        Call call;
        call.Run(2000, Steady);
        // its count stops too
        for (const int until = call.now_ms + gap; call.now_ms < until; call.now_ms++) {
            if (call.now_ms % 5 == 0) call.Read();
        }
        call.Run(2000, Steady);
        call.Forget();
        call.Run(1000, Steady);
        CHECK(call.silences == 0);
        CHECK(call.worst_ms - gap <= 25);
    }
}

TEST_CASE("nothing sent is silence, and a stalled reader isn't owed the past") {
    Stream stream(48000);
    std::array<uint8_t, 65536> out{};
    const auto start = Clock::time_point{} + 1h;
    CHECK(stream.Read(out, start) == 0);
    CHECK(stream.Push(0, std::vector<int16_t>(480, 1000), start));
    stream.Read(out, start + 10ms);
    const size_t bytes = stream.Read(out, start + 10s);
    CHECK(bytes <= 48000 / 10 * 2);
    CHECK(std::ranges::all_of(out, [](uint8_t b) { return b == 0; }));
}

TEST_CASE("made-up packets are refused or harmless") {
    Stream stream(48000);
    const auto now = Clock::time_point{} + 1h;
    std::array<uint8_t, 2048> out{};
    CHECK_FALSE(stream.Push(0, {}, now));
    CHECK_FALSE(stream.Push(0, std::vector<int16_t>(stream.MaxPacketSamples() + 1), now));
    CHECK_FALSE(stream.Push(std::numeric_limits<uint64_t>::max(), std::vector<int16_t>(480), now));
    for (const uint64_t at : {uint64_t{0}, uint64_t{1} << 40, uint64_t{5}, uint64_t{1} << 39, uint64_t{480}}) {
        CHECK(stream.Push(at, std::vector<int16_t>(480, 32767), now));
        CHECK(stream.Read(out, now + 5ms) <= out.size());
        CHECK(stream.DelayMs() <= Stream::kMaxDelay.count());
    }
}

// ---- which phone gets which slot

namespace {

using namespace band3::phone_mics;
using enum SlotUse;

struct FakeSlots final : Phones::Slots {
    SlotUses uses{kFree, kFree, kFree};
    std::array<std::shared_ptr<Stream>, kParts> attached;
    SlotUses Uses() override { return uses; }
    void Attach(int slot, std::shared_ptr<Stream> stream) override {
        CHECK(!attached.at(static_cast<size_t>(slot)));
        attached.at(static_cast<size_t>(slot)) = std::move(stream);
    }
    void Detach(int slot) override { attached.at(static_cast<size_t>(slot)).reset(); }
};

const auto kStart = Clock::time_point{} + 1h;
const std::string kSamples(960, '\1');
using Join = Phones::JoinResult;

}

TEST_CASE("a part's phone gets the part's own slot, and a chosen microphone keeps its own") {
    const std::array<bool, kParts> none{};
    CHECK(PickSlot(Part::kLead, {kFree, kFree, kFree}, none) == 0);
    CHECK(PickSlot(Part::kHarm2, {kFree, kFree, kFree}, none) == 1);
    CHECK(PickSlot(Part::kHarm3, {kFree, kFree, kFree}, none) == 2);
    // the default microphone, which nobody picked, gives way
    CHECK(PickSlot(Part::kLead, {kDefaultMic, kFree, kFree}, none) == 0);
    CHECK(PickSlot(Part::kLead, {kChosenMic, kFree, kFree}, none) == 1);
    CHECK(PickSlot(Part::kHarm2, {kFree, kChosenMic, kFree}, none) == 0);
    // but only when nothing is free
    CHECK(PickSlot(Part::kHarm3, {kDefaultMic, kFree, kChosenMic}, none) == 1);
    CHECK(PickSlot(Part::kHarm3, {kDefaultMic, kChosenMic, kChosenMic}, none) == 0);
    CHECK(PickSlot(Part::kLead, {kFree, kFree, kFree}, {true, false, false}) == 1);
    CHECK_FALSE(PickSlot(Part::kLead, {kChosenMic, kChosenMic, kChosenMic}, none));
    CHECK_FALSE(PickSlot(Part::kLead, {kChosenMic, kFree, kFree}, {false, true, true}));
}

TEST_CASE("the parts are named as the page names them") {
    CHECK(PartFromName("lead") == Part::kLead);
    CHECK(PartFromName("harm2") == Part::kHarm2);
    CHECK(PartFromName("harm3") == Part::kHarm3);
    for (const char* name : {"", "harm1", "harm4", "LEAD", "guitar"}) CHECK_FALSE(PartFromName(name));
}

TEST_CASE("one phone sings a part until it leaves or another takes it over") {
    FakeSlots slots;
    Phones phones(slots);
    CHECK(phones.Join(Part::kHarm2, 48000, "a", false, kStart) == Join::kJoined);
    CHECK(phones.SlotOf("a") == 1);
    CHECK(slots.attached[1]);
    CHECK(phones.Join(Part::kHarm2, 48000, "b", false, kStart) == Join::kPartTaken);
    CHECK(phones.SlotOf("b") == std::nullopt);
    CHECK(phones.Join(Part::kHarm2, 48000, "b", true, kStart) == Join::kJoined);
    CHECK(phones.SlotOf("a") == std::nullopt);
    CHECK(phones.SlotOf("b") == 1);
    CHECK_FALSE(phones.Audio("a", 0, kSamples, 0, kStart));
    phones.Leave("b");
    CHECK_FALSE(slots.attached[1]);
    CHECK(phones.Taken() == std::array<bool, kParts>{});
}

TEST_CASE("a phone that changes part leaves the one it had") {
    FakeSlots slots;
    Phones phones(slots);
    CHECK(phones.Join(Part::kLead, 48000, "a", false, kStart) == Join::kJoined);
    CHECK(phones.Join(Part::kHarm3, 48000, "a", false, kStart) == Join::kJoined);
    CHECK(phones.Taken() == std::array<bool, kParts>{false, false, true});
    CHECK_FALSE(slots.attached[0]);
    CHECK(slots.attached[2]);
    // one that's refused keeps singing
    CHECK(phones.Join(Part::kHarm2, 48000, "b", false, kStart) == Join::kJoined);
    CHECK(phones.Join(Part::kHarm2, 48000, "a", false, kStart) == Join::kPartTaken);
    CHECK(phones.SlotOf("a") == 2);
}

TEST_CASE("phones share the slots chosen microphones leave") {
    FakeSlots slots;
    slots.uses = {kChosenMic, kChosenMic, kFree};
    Phones phones(slots);
    CHECK(phones.Join(Part::kLead, 48000, "a", false, kStart) == Join::kJoined);
    CHECK(phones.SlotOf("a") == 2);
    CHECK(phones.Join(Part::kHarm2, 48000, "b", false, kStart) == Join::kNoSlot);
}

TEST_CASE("a phone that goes quiet is let go, and one still sending isn't") {
    FakeSlots slots;
    Phones phones(slots);
    phones.Join(Part::kLead, 48000, "a", false, kStart);
    phones.Join(Part::kHarm2, 48000, "b", false, kStart);
    CHECK(phones.Audio("b", 0, kSamples, 0, kStart + 4s));
    phones.Expire(kStart + 6s);
    CHECK(phones.Taken() == std::array<bool, kParts>{false, true, false});
    CHECK_FALSE(slots.attached[0]);
    CHECK_FALSE(phones.Audio("a", 0, kSamples, 0, kStart + 6s));
}

TEST_CASE("audio reaches its phone's slot as it was sent, low byte first") {
    FakeSlots slots;
    Phones phones(slots);
    phones.Join(Part::kLead, 48000, "a", false, kStart);
    std::string samples;
    for (int i = 0; i < 480; i++) samples += {'\x34', '\x12'};
    for (int i = 0; i < 10; i++) {
        CHECK(phones.Audio("a", static_cast<uint64_t>(i) * 480, samples, 0, kStart + i * 10ms));
    }
    std::array<uint8_t, 192> out{};
    slots.attached[0]->Read(out, kStart + 50ms);
    CHECK(slots.attached[0]->Read(out, kStart + 60ms) == out.size());
    // the game's are high byte first
    CHECK(out[100] == 0x12);
    CHECK(out[101] == 0x34);
}

TEST_CASE("samples and rates that can't be are refused") {
    FakeSlots slots;
    Phones phones(slots);
    CHECK(phones.Join(Part::kLead, 0, "a", false, kStart) == Join::kBadRate);
    CHECK(phones.Join(Part::kLead, 7999, "a", false, kStart) == Join::kBadRate);
    CHECK(phones.Join(Part::kLead, 2000000000, "a", false, kStart) == Join::kBadRate);
    CHECK(phones.Taken() == std::array<bool, kParts>{});
    REQUIRE(phones.Join(Part::kLead, 48000, "a", false, kStart) == Join::kJoined);
    CHECK_FALSE(phones.Audio("a", 0, "", 0, kStart));
    CHECK_FALSE(phones.Audio("a", 0, "odd", 0, kStart));
    CHECK_FALSE(phones.Audio("a", 0, std::string(48000, ' '), 0, kStart));
    CHECK_FALSE(phones.Audio("", 0, kSamples, 0, kStart));
}

TEST_CASE("a phone's delay is what it says plus the wait here, whatever it says") {
    FakeSlots slots;
    Phones phones(slots);
    phones.Join(Part::kHarm2, 48000, "a", false, kStart);
    CHECK(phones.DelaysMs()[0] == 0);
    phones.Audio("a", 0, kSamples, 20, kStart);
    const double waits = slots.attached[1]->DelayMs();
    CHECK(waits >= 10);
    CHECK(phones.DelaysMs()[1] == doctest::Approx(20 + waits));
    for (const double wrong : {-50.0, std::nan(""), -std::numeric_limits<double>::infinity()}) {
        phones.Audio("a", 0, kSamples, wrong, kStart);
        CHECK(phones.DelaysMs()[1] == doctest::Approx(waits));
    }
    phones.Audio("a", 0, kSamples, 1e300, kStart);
    CHECK(phones.DelaysMs()[1] <= 250);
}

TEST_CASE("with phones turned off, those singing are let go and none can join") {
    FakeSlots slots;
    Phones phones(slots);
    REQUIRE(phones.Join(Part::kLead, 48000, "a", false, kStart) == Join::kJoined);
    REQUIRE(phones.Join(Part::kHarm3, 48000, "b", false, kStart) == Join::kJoined);
    phones.Allow(true);  // as it was
    CHECK(phones.SlotOf("a") == 0);

    phones.Allow(false);
    CHECK(phones.Taken() == std::array<bool, kParts>{});
    for (const auto& slot : slots.attached) CHECK(!slot);
    CHECK_FALSE(phones.Audio("a", 0, kSamples, 0, kStart));
    CHECK(phones.Join(Part::kLead, 48000, "a", true, kStart) == Join::kOff);

    phones.Allow(true);
    CHECK(phones.Join(Part::kLead, 48000, "a", false, kStart) == Join::kJoined);
}
