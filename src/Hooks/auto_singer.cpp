#include "auto_singer.h"
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include <atomic>
#include <chrono>
#include <string>
#include "generated/band3_init.h"
#include "src/Game/Modifiers.h"
#include "src/Game/Script.h"
#include "src/Game/guest_layout.h"
#include "src/Hooks/auto_singer_model.h"
#include "src/Hooks/head_to_head.h"
#include "src/Hooks/opt_in.h"
#include "src/Net/phone_mic_server.h"
#include "src/Party/party_queue.h"
#include "src/Test/game_state.h"

// GameConfig::AssignTracks adds the singer to a song's tracks when the modifier
// is on, the song has vocals and no player sings, always on Medium. Offsets are
// TU5's, from rb3-xenon (game/BandUser.h).
//
// The singer is a VocalPlayer like any other, so the game scores what they sing,
// but it keeps them quarantined: out of the band's score, and with no slot, off
// the results screen, which shows the four slots' players. ShowResult adds them.

REX_EXTERN(BandUserMgr__GetUserFromSlot);
REX_EXTERN(Performer__GetScore);
REX_EXTERN(VocalPlayer__GetNotesHitFraction);
extern "C" void __imp__GameConfig__AssignTracks(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__PlayerTrackConfigList__SetAutoVocals(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__PlayerTrackConfigList__SetUseVocalHarmony(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__BandUser__SetDifficulty_8268BA18(PPCContext& ctx, uint8_t* base);

namespace band3::auto_singer {

namespace {

constexpr uint32_t kTheBandUserMgr = 0x82E023B8;  // BandUserMgr*
constexpr uint32_t kSlots = 4;
constexpr uint32_t kBandUser_TrackType = 16;
constexpr uint32_t kBandUser_ControllerType = 20;
constexpr uint32_t kBandUser_OvershellState = 32;
constexpr uint32_t kTrackVocals = 3;
constexpr uint32_t kControllerMic = 2;
constexpr uint32_t kState_ChoosePart = 10;

constexpr int kNoSignUp = -2;
std::atomic<int> g_sign_up{kNoSignUp};

// game thread
int g_difficulty = party_queue::kNoDifficulty;
bool g_assigning = false, g_harmonies = false;  // in AssignTracks
bool g_added = false;         // the song has the singer, until the next one's AssignTracks
bool g_label_made = false;    // the results screen may have the singer's label

// The label with the singer's result, in the results panel's units (Deluxe puts
// its next song's difficulty icons at x 220 to 380, z 149 and 200, in the same
// group): the top right, above those.
constexpr const char* kResultLabel = "band3_singer.lbl";
constexpr const char* kResultPos = "300 0 232";
constexpr int kAlignMiddleCenter = 0x22;  // RndText::Alignment

// the band has players, and none is there to sing
bool NobodySings(const PPCContext& ctx, uint8_t* base) {
    const uint32_t mgr = REX_LOAD_U32(kTheBandUserMgr);
    if (!mgr) return false;
    bool anyone = false;
    for (uint32_t slot = 0; slot < kSlots; slot++) {
        PPCContext call{};
        call.r1.u64 = ctx.r1.u32 - 0x400;
        call.r13 = ctx.r13;
        call.r3.u64 = mgr;
        call.r4.u64 = slot;
        BandUserMgr__GetUserFromSlot(call, base);
        const uint32_t user = call.r3.u32;
        if (!user) continue;
        anyone = true;
        if (REX_LOAD_U32(user + kBandUser_ControllerType) == kControllerMic) return false;
        // it's the last song's while they choose
        if (REX_LOAD_U32(user + kBandUser_TrackType) == kTrackVocals &&
            REX_LOAD_U32(user + kBandUser_OvershellState) != kState_ChoosePart) {
            return false;
        }
    }
    return anyone;
}

}  // namespace

void SetSignUp(std::optional<int> difficulty) { g_sign_up = difficulty.value_or(kNoSignUp); }

bool Wanted() { return g_sign_up != kNoSignUp || phone_mics::Singing(); }

void RunFrame(PPCContext& ctx, uint8_t* base) {
    using Clock = std::chrono::steady_clock;
    constexpr auto kEvery = std::chrono::milliseconds(250);
    // a phone that locks its screen is back within this
    constexpr auto kKeepFor = std::chrono::seconds(10);
    static Clock::time_point checked{}, wanted_at{};
    static bool wanted = false;
    const auto now = Clock::now();
    if (now - checked < kEvery || test::GameState::Get().InGame()) return;
    checked = now;

    const int sign_up = g_sign_up;
    g_difficulty = sign_up == kNoSignUp ? party_queue::kNoDifficulty : sign_up;
    const bool want = Wanted() && NobodySings(ctx, base);
    if (want) wanted_at = now;
    // only as it changes, so that the mode's own switch in the menus still works
    if (want == wanted || (!want && now - wanted_at < kKeepFor)) return;
    wanted = want;
    // $band3_added_singer: the mode was off before
    RunScriptInMainDir(ctx, base, want
        ? "{if {&& {session_mgr is_local} {! {modifier_mgr is_modifier_active mod_auto_vocals}}}"
          " {overshell enable_auto_vocals} {set $band3_added_singer TRUE}}"
        : "{do {if {&& $band3_added_singer {modifier_mgr is_modifier_active mod_auto_vocals}}"
          " {modifier_mgr toggle_modifier_enabled mod_auto_vocals} {overshell update_all}}"
          " {set $band3_added_singer FALSE}}");
    REXLOG_INFO("Vocals: {}", want ? "a singer without a controller joins the band" : "the singer without a controller leaves");
}

void ShowResult(PPCContext& ctx, uint8_t* base) {
    std::string text;
    if (g_added) {
        guest::ForEachBandPlayer(base, [&](uint32_t player) {
            const uint32_t user = REX_LOAD_U32(player + guest::kPlayerUser);
            if (!user || REX_LOAD_U32(user + guest::kBandUserTrackType) != guest::kTrackVocals) return;
            PPCContext call{};
            call.r1.u64 = ctx.r1.u32 - 0x400;
            call.r13 = ctx.r13;
            call.r3.u64 = player;
            Performer__GetScore(call, base);
            const int score = call.r3.s32;
            // VocalPlayer::GetNotesHitFraction(bool* = null) -> float
            call = PPCContext{};
            call.r1.u64 = ctx.r1.u32 - 0x400;
            call.r13 = ctx.r13;
            call.r3.u64 = player;
            VocalPlayer__GetNotesHitFraction(call, base);
            text = ResultText(score, call.f1.f64);
        });
        REXLOG_INFO("Vocals: the singer without a controller: {}", text.empty() ? "nothing sung" : text);
    }
    const std::string l = kResultLabel;
    if (text.empty()) {
        // the panel can stay loaded from one song of a setlist to the next
        if (g_label_made) {
            RunScriptInMainDir(ctx, base, "{with coop_endgame_panel {if {exists " + l + "} {" + l + " set_showing 0}}}");
        }
        return;
    }
    g_label_made = true;
    RunScriptInMainDir(ctx, base,
        "{with coop_endgame_panel {if {! {exists " + l + "}} {new BandLabel " + l + "} {" + l +
        " set resource_name \"pentatonic_outline\"} {" + l + " set width 400} {" + l + " set height 40} {" + l +
        " set text_size 24} {" + l + " set alignment " + std::to_string(kAlignMiddleCenter) + "} {" + l +
        " set_local_scale 1 1 1} {" + l + " set_local_pos " + kResultPos + "} {universal.grp add_object " + l +
        "}} {" + l + " set_showing 1} {" + l + " set_token_fmt " + std::string(head_to_head::kTextToken) + " \"" +
        text + "\"}}");
}

}  // namespace band3::auto_singer

extern "C" REX_FUNC(GameConfig__AssignTracks) {
    using namespace band3::auto_singer;
    using band3::test::AutoSinger;
    g_added = g_harmonies = false;
    g_assigning = true;
    // with opt-in players, the mode stays on without its singer while nobody's
    // at a microphone
    const bool without = band3::opt_in::SingerSitsOut() && !Wanted() &&
                         band3::modifiers::SetActive(ctx, base, "mod_auto_vocals", false);
    __imp__GameConfig__AssignTracks(ctx, base);
    if (without) {
        band3::modifiers::SetActive(ctx, base, "mod_auto_vocals", true);
        REXLOG_INFO("Vocals: nobody opted in, so the song goes without");
    }
    g_assigning = false;
    band3::test::GameState::Get().SetAutoSinger(!g_added      ? AutoSinger::kNone
                                                : g_harmonies ? AutoSinger::kHarmonies
                                                              : AutoSinger::kLead);
}

// PlayerTrackConfigList::SetAutoVocals(bool): only called with no player singing
extern "C" REX_FUNC(PlayerTrackConfigList__SetAutoVocals) {
    band3::auto_singer::g_added = (ctx.r4.u32 & 0xFF) != 0;
    __imp__PlayerTrackConfigList__SetAutoVocals(ctx, base);
}

extern "C" REX_FUNC(PlayerTrackConfigList__SetUseVocalHarmony) {
    band3::auto_singer::g_harmonies = (ctx.r4.u32 & 0xFF) != 0;
    __imp__PlayerTrackConfigList__SetUseVocalHarmony(ctx, base);
}

// BandUser::SetDifficulty(Difficulty): once the singer is in, the next is theirs
extern "C" REX_FUNC(BandUser__SetDifficulty_8268BA18) {
    using namespace band3::auto_singer;
    if (g_assigning && g_added) {
        g_assigning = false;
        if (g_difficulty != band3::party_queue::kNoDifficulty) ctx.r4.u64 = static_cast<uint32_t>(g_difficulty);
        REXLOG_INFO("Vocals: the singer without a controller is on difficulty {}", ctx.r4.u32);
    }
    __imp__BandUser__SetDifficulty_8268BA18(ctx, base);
}
