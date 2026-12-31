#pragma once
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include "src/Audio/phone_mic.h"
#include "src/Audio/usb_mic.h"

// The phones being sung into (web/sing.html): who has which vocal part, which
// of the game's mic slots each feeds, and what they send. One phone sings a
// part, so three at most. Apart from the game and the sockets, so it can be
// unit tested. Not thread safe: phone_mic_server.cpp locks it.

namespace band3::phone_mics {

using Clock = audio::phone_mic::Clock;

enum class Part : uint8_t { kLead, kHarm2, kHarm3 };
inline constexpr size_t kParts = 3;
static_assert(kParts == audio::usb_mic::kSingers);
// "lead", "harm2", "harm3", as the page and /lyrics name them
std::string_view PartName(Part part);
std::optional<Part> PartFromName(std::string_view name);

// what a mic slot has on this PC, a phone aside
enum class SlotUse : uint8_t {
    kFree,
    kDefaultMic,  // the system's default microphone, which nobody picked
    kChosenMic,   // one named in usb_mic_devices
};
using SlotUses = std::array<SlotUse, kParts>;

// The slot for a phone singing `part`: the part's own (the lead's is the
// first, the one the game takes for Solo), else a free one, else one with the
// default microphone. A chosen microphone keeps its slot, as does a phone.
std::optional<int> PickSlot(Part part, const SlotUses& uses, const std::array<bool, kParts>& phones);

class Phones {
public:
    // the game's mic slots (usb_mic_capture.h)
    class Slots {
    public:
        virtual ~Slots() = default;
        virtual SlotUses Uses() = 0;
        virtual void Attach(int slot, std::shared_ptr<audio::phone_mic::Stream> stream) = 0;
        virtual void Detach(int slot) = 0;
    };

    // a phone that sends nothing for this long has gone
    static constexpr std::chrono::seconds kTimeout{5};

    explicit Phones(Slots& slots) : slots_(slots) {}

    enum class JoinResult { kJoined, kPartTaken, kNoSlot, kBadRate, kOff };
    // `token` names the phone from then on. A phone singing a part already
    // (its `token`) changes to this one. `take` takes the part from another phone.
    JoinResult Join(Part part, int rate, const std::string& token, bool take, Clock::time_point now);
    void Leave(std::string_view token);
    // false lets go of every phone, and none can join until it's true again
    void Allow(bool allowed);

    // 16-bit little-endian samples; `at` as Stream::Push has it. `delay_ms`: how
    // long the phone says they took from its microphone to here. False for a
    // phone that isn't singing, or samples that can't be.
    bool Audio(std::string_view token, uint64_t at, std::string_view samples, double delay_ms,
               Clock::time_point now);

    // lets go of the phones that have gone
    void Expire(Clock::time_point now);

    // the slot `token`'s phone feeds
    std::optional<int> SlotOf(std::string_view token) const;
    std::array<bool, kParts> Taken() const;

    // How long a voice takes from each slot's phone to the game, 0 for a slot
    // without one
    std::array<double, kParts> DelaysMs() const;

private:
    struct Phone {
        std::string token;
        int slot = 0;
        std::shared_ptr<audio::phone_mic::Stream> stream;
        double delay_ms = 0;
        Clock::time_point heard{};
    };
    void Drop(size_t part);

    Slots& slots_;
    bool allowed_ = true;
    std::array<std::optional<Phone>, kParts> phones_;  // by Part
};

}
