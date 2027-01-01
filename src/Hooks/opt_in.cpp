#include "opt_in.h"
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/input/input.h>
#include <rex/logging.h>
#include <rex/types.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <utility>
#include "generated/band3_init.h"
#include "src/Audio/usb_mic_capture.h"
#include "src/Game/Modifiers.h"
#include "src/Game/Script.h"
#include "src/Hooks/auto_singer.h"
#include "src/Hooks/head_to_head.h"
#include "src/Hooks/song_pause.h"
#include "src/Input/instruments.h"
#include "src/Party/opt_in_model.h"
#include "src/Party/party_band.h"
#include "src/Party/party_input.h"
#include "src/notices.h"
#include "src/settings.h"

REX_EXTERN(GameMode__InMode);

namespace band3::opt_in {

namespace {

constexpr uint32_t kTheGameMode = 0x82E02530;  // GameMode*
constexpr uint32_t kTrackVocals = 3, kControllerMic = 2;
constexpr uint16_t kGuide = 0x0400;
constexpr char kAllInstruments[] = "mod_auto_vocals";

// the joypads' thread's
std::array<std::atomic<uint16_t>, kPads> g_buttons{};
std::atomic<Pads> g_pressed{0}, g_start{0};

enum class Listen { kNo, kKnocks, kAnything };
std::atomic<Listen> g_listen{Listen::kNo};
struct Ear {
    std::mutex mutex;
    MicEar ear;
};
std::array<Ear, audio::usb_mic::kSlots> g_ears;

// game thread
Roll g_roll;
bool g_holding = false;
bool g_heard = false;      // somebody's at a microphone, for the next song
bool g_sits_out = false;
std::string g_screen;      // the last with a name

bool InQuickplay(PPCContext& ctx, uint8_t* base) {
    const uint32_t mode = REX_LOAD_U32(kTheGameMode);
    const uint32_t name = mode ? modifiers::Intern(ctx, base, "qp_coop") : 0;
    if (!name) return false;
    PPCContext call{};
    call.r1.u64 = ctx.r1.u32 - 0x400;
    call.r13 = ctx.r13;
    call.r3.u64 = mode;
    call.r4.u64 = name;
    GameMode__InMode(call, base);
    return (call.r3.u32 & 0xFF) != 0 && !head_to_head::Active();
}

// a microphone of this PC's feeds a slot
bool AnyMic() {
    if (!audio::UsbMicsRunning()) return false;
    for (int slot = 0; slot < audio::usb_mic::kSlots; slot++) {
        if (audio::UsbMicReady(slot) && !audio::UsbMicIsPhone(slot)) return true;
    }
    return false;
}

// they listen afresh: the room may have got louder since
void ResetEars() {
    for (Ear& e : g_ears) {
        std::lock_guard lock(e.mutex);
        e.ear = {};
    }
}

bool MicsHeard(Listen listen) {
    bool heard = false;
    for (Ear& e : g_ears) {
        std::lock_guard lock(e.mutex);
        if (e.ear.Knocked() || (listen == Listen::kAnything && e.ear.Sang())) heard = true;
        // singing along in the song list doesn't add up to an answer later
        if (listen != Listen::kAnything) e.ear.Forget();
    }
    return heard;
}

// again each second, which keeps the one banner up
void Prompt(const Roll::Result& roll, bool mic_waiting) {
    static Clock::time_point said{};
    static int said_seconds = -1;
    const int seconds = roll.seconds_left.value_or(-1);
    const auto now = Clock::now();
    if (roll.anyone && !roll.seconds_left) return;
    if (seconds == said_seconds && now - said < std::chrono::seconds(2)) return;
    said = now;
    said_seconds = seconds;
    notices::Notice notice;
    notice.key = "opt_in";
    notice.title = "Who's playing?";
    notice.line = "Press any button to play";
    if (roll.seconds_left) notice.line += ". Starting in " + std::to_string(seconds);
    if (mic_waiting) notice.detail = "Vocals: sing or tap the microphone";
    else if (g_heard) notice.detail = "Vocals are in";
    notices::Post(std::move(notice));
}

}  // namespace

bool On() { return REXCVAR_GET(opt_in_players); }

void OnPadRead(uint32_t user, const rex::input::X_INPUT_STATE* state) {
    if (user >= kPads) return;
    // what's held as a controller comes back isn't a press
    const uint16_t buttons = state ? static_cast<uint16_t>(state->gamepad.buttons & ~kGuide) : uint16_t{0xFFFF};
    const uint16_t pressed = static_cast<uint16_t>(buttons & ~g_buttons[user].exchange(buttons));
    if (!state || !pressed) return;
    if (pressed & input::xbox::kStart) g_start.fetch_or(1u << user);
    g_pressed.fetch_or(1u << user);
}

void HearMic(int slot, std::span<const uint8_t> pcm) {
    if (slot < 0 || slot >= audio::usb_mic::kSlots || g_listen.load(std::memory_order_relaxed) == Listen::kNo ||
        audio::UsbMicIsPhone(slot)) {
        return;
    }
    const double level = REXCVAR_GET(opt_in_mic_level);
    std::array<int16_t, 512> samples;
    Ear& e = g_ears[static_cast<size_t>(slot)];
    std::lock_guard lock(e.mutex);
    for (size_t at = 0; at + 1 < pcm.size();) {
        size_t n = 0;
        for (; n < samples.size() && at + 1 < pcm.size(); n++, at += 2) {
            samples[n] = static_cast<int16_t>(pcm[at] << 8 | pcm[at + 1]);
        }
        e.ear.Feed(std::span(samples).first(n), level);
    }
}

void RunFrame(PPCContext& ctx, uint8_t* base) {
    Roll::Now now;
    now.pressed = g_pressed.exchange(0);
    now.start = g_start.exchange(0);
    const bool was_holding = std::exchange(g_holding, false);
    const std::string screen(song_pause::CurrentScreen(base));
    const bool on = On() && InQuickplay(ctx, base);
    if (!on) {
        g_listen = Listen::kNo;
        g_sits_out = false;
        g_roll.Update({}, Clock::now());
        // whatever it was holding goes on
        if (was_holding) RunScriptInMainDir(ctx, base, "{overshell update_all}");
        g_screen = screen;
        return;
    }
    now.choosing = screen == "part_difficulty_screen";
    const bool library = screen == "song_select_screen";
    // a new song to answer for; a setlist's songs go on with who's there
    if ((library && g_screen != screen) || (now.choosing && g_screen != screen && g_screen != "song_select_screen")) {
        g_heard = false;
    }
    if (!screen.empty()) g_screen = screen;

    const auto band = party_queue::Band();
    const auto connected = party_queue::ConnectedPads();
    bool sung = auto_singer::Wanted();  // or by a player in the band
    for (size_t i = 0; i < kPads; i++) {
        const party_queue::BandMember& m = band[i];
        now.pads[i] = {m.place.known, connected[i], m.place.joined, m.picked, m.ready};
        sung = sung || (m.place.joined && (m.controller == kControllerMic || (m.picked && m.track == kTrackVocals)));
    }
    const bool mics = (library || now.choosing) && modifiers::Active(ctx, base, kAllInstruments) && AnyMic();
    const Listen listen = !mics ? Listen::kNo : now.choosing ? Listen::kAnything : Listen::kKnocks;
    if (listen != Listen::kNo && g_listen == Listen::kNo) ResetEars();
    g_listen = listen;
    if (mics && !g_heard && MicsHeard(listen)) {
        g_heard = true;
        REXLOG_INFO("Opt-in: somebody's at a microphone");
    }
    if (library || now.choosing) g_sits_out = mics && !g_heard;
    now.mic_waiting = mics && !g_heard && !sung;
    now.wait = std::chrono::seconds(std::clamp(REXCVAR_GET(opt_in_seconds), 3, 60));

    const Roll::Result roll = g_roll.Update(now, Clock::now());
    g_holding = roll.hold;
    for (size_t i = 0; i < kPads; i++) {
        const Pads bit = 1u << i;
        if (roll.join & bit) party_queue::PressRemote(static_cast<int>(i) + 1, input::xbox::kStart);
        if (roll.leave & bit) party_queue::RequestSitOut(static_cast<int>(i));
    }
    if (!now.choosing) return;
    Prompt(roll, now.mic_waiting);
    // OvershellPanel::UpdateAll looks again at whether everyone's ready
    if (was_holding && !g_holding) RunScriptInMainDir(ctx, base, "{overshell update_all}");
}

bool Holding() { return g_holding; }

bool SingerSitsOut() { return g_sits_out; }

}  // namespace band3::opt_in
