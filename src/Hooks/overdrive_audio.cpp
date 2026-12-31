// overdrive_audio: a player's part a little louder, with some reverb, and the
// crowd louder while they're in overdrive.
//
// The game does some of this for guitar alone: a guitar in overdrive gets a
// reverb and, on a controller with a pickup switch, the effect it's set to
// (GuitarFx, sfx/gen/guitar_fx.milo); a bass gets only the switch's effect, and
// a singer's microphone an echo. Drums, keys, pro guitar and the vocals' stem get
// nothing, so those are the ones given a reverb here: the guitar's, a
// FxSendReverb of the game's, turned up and down by its input gain.
//
// The part's boost isn't one of the game's Faders because
// StandardStream::UpdateVolumes holds their sum to 0 dB, where many songs' stems
// already are. It multiplies what that sum comes to, on its way to the voice, so
// the sliders, mutes and fades still count.

#include <rex/hook.h>
#include <rex/types.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <map>
#include <vector>
#include "generated/band3_init.h"
#include "src/Game/Symbol.h"
#include "src/Hooks/overdrive_audio.h"
#include "src/Hooks/overdrive_audio_model.h"
#include "src/settings.h"

extern "C" void __imp__GemPlayer__PostLoad(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__VocalPlayer__PostLoad(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__Player__Poll(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__Player__StopDeployingBandEnergy(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__Game__dt(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__StandardStream__UpdateVolumes(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__StreamReceiver360__SetVolume(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__CrowdAudio__Poll(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__CrowdAudio__UpdateVolume(PPCContext& ctx, uint8_t* base);
REX_EXTERN(SongData__GetAudioTrackNum);
REX_EXTERN(FaderGroup__GetVal);
REX_EXTERN(Fader__SetVal);
REX_EXTERN(FxSendReverb360__NewObject);
REX_EXTERN(FxSend__SetStage);
REX_EXTERN(StandardStream__SetFXSend);

using namespace band3::overdrive_audio;

namespace {

constexpr uint32_t kPlayer_TrackNum = 632;
constexpr uint32_t kPlayer_TrackType = 636;
constexpr uint32_t kPlayer_Deploying = 676;  // byte
constexpr uint32_t kPlayer_BeatMaster = 692;
constexpr uint32_t kBeatMaster_Audio = 28;  // MasterAudio*
constexpr uint32_t kMasterAudio_Stream = 56;
constexpr uint32_t kMasterAudio_SongData = 60;
constexpr uint32_t kMasterAudio_Channels = 124;  // vector<ChannelData*>
constexpr uint32_t kMasterAudio_Tracks = 136;    // vector<TrackData*>
constexpr uint32_t kTrackData_Channels = 80;     // vector<int>
constexpr uint32_t kStream_State = 20;           // 3 playing, 5 paused, less before either
constexpr uint32_t kStreamPlaying = 3;
constexpr uint32_t kStream_Receivers = 32;       // vector<StreamReceiver*>
constexpr uint32_t kStream_Params = 120;         // vector<ChannelParams*>
constexpr uint32_t kChannelParams_Faders = 52;   // FaderGroup
constexpr uint32_t kChannelParams_FxSend = 84;   // FxSend*, the first of a chain
constexpr uint32_t kReceiver_SetVolume = 4;      // in its vtable: (this, float ratio)
// FxSend (FxSend::Load at 0x82716F60) and, in its vtable, SetNextSend(this,
// FxSend*), UpdateMix(), which applies the gains, and FxSendReverb's
// SyncEffectParams(), which applies the environment
constexpr uint32_t kFxSend_Next = 48;
constexpr uint32_t kFxSend_DryGain = 60;
constexpr uint32_t kFxSend_WetGain = 64;
constexpr uint32_t kFxSend_InputGain = 68;
constexpr uint32_t kFxSendReverb_Environment = 84;  // Symbol
constexpr uint32_t kFxSend_SetNextSend = 84;
constexpr uint32_t kFxSend_UpdateMix = 104;
constexpr uint32_t kFxSendReverb_SyncEffectParams = 108;
constexpr uint32_t kCrowdAudio_Fader = 44;
constexpr uint32_t kFader_Val = 40;  // dB

// TrackType
constexpr uint32_t kTrackGuitar = 1;
constexpr uint32_t kTrackBass = 2;
constexpr uint32_t kTrackRealBass = 8;
constexpr uint32_t kTrackRealBass22Fret = 9;

using Clock = std::chrono::steady_clock;

// the seconds since `last`; after a stall, no more than a slow frame's
float Elapsed(Clock::time_point& last) {
    const auto now = Clock::now();
    const float seconds = std::chrono::duration<float>(now - last).count();
    last = now;
    return std::min(seconds, 0.05f);
}

struct Playing {
    uint32_t track;  // the MasterAudio track
    bool deploying;
};

struct Part {
    std::vector<int> channels;
    uint32_t reverb = 0;  // its FxSendReverb*, once it has one
    Ramp ramp;
};

// All on the game's thread. g_players are the song's, by Player*, and g_parts
// its audio tracks with a player, which two can share.
std::map<uint32_t, Playing> g_players;
std::map<uint32_t, Part> g_parts;
uint32_t g_stream = 0;  // the song's
std::map<uint32_t, float> g_gains;  // the boosted channels', by StreamReceiver*
std::vector<uint32_t> g_reverbs;  // the FxSendReverbs made, for each song's parts to reuse
Clock::time_point g_parts_time;
Ramp g_crowd;
Clock::time_point g_crowd_time;
std::atomic<bool> g_boosting{false};

float LoadFloat(uint8_t* base, uint32_t addr) { return std::bit_cast<float>(REX_LOAD_U32(addr)); }
void StoreFloat(uint8_t* base, uint32_t addr, float value) {
    REX_STORE_U32(addr, std::bit_cast<uint32_t>(value));
}

// a guest call from a hook: a stack below the caller's frame, with its r13
PPCContext CallContext(const PPCContext& ctx) {
    PPCContext call{};
    call.r1.u64 = ctx.r1.u32 - 0x200;
    call.r13 = ctx.r13;
    return call;
}

// the virtual at `offset` of r3's object; the macro calls with `ctx`
void CallVirtual(PPCContext& ctx, uint8_t* base, uint32_t offset) {
    REX_CALL_INDIRECT_FUNC(REX_LOAD_U32(REX_LOAD_U32(ctx.r3.u32) + offset));
}

// The channels of a MasterAudio track, all of them: which of a drum kit's play
// for each pad isn't known until the song starts.
std::vector<int> TrackChannels(uint8_t* base, uint32_t track_data) {
    std::vector<int> channels;
    const uint32_t end = REX_LOAD_U32(track_data + kTrackData_Channels + 4);
    for (uint32_t at = REX_LOAD_U32(track_data + kTrackData_Channels); at < end; at += 4) {
        channels.push_back(static_cast<int>(REX_LOAD_U32(at)));
    }
    return channels;
}

std::vector<int> PartChannels(uint8_t* base, uint32_t audio, uint32_t track) {
    std::vector<std::vector<int>> tracks;
    const uint32_t end = REX_LOAD_U32(audio + kMasterAudio_Tracks + 4);
    for (uint32_t at = REX_LOAD_U32(audio + kMasterAudio_Tracks); at < end; at += 4) {
        tracks.push_back(TrackChannels(base, REX_LOAD_U32(at)));
    }
    const uint32_t channel_count = (REX_LOAD_U32(audio + kMasterAudio_Channels + 4) -
                                    REX_LOAD_U32(audio + kMasterAudio_Channels)) / 4;
    return OwnChannels(tracks, channel_count, track);
}

// whether the game leaves a part of this type without a reverb. Bass stays
// dry: a reverb muddies it, and the game gives it none either.
bool WantsReverb(uint32_t track_type) {
    return track_type != kTrackGuitar && track_type != kTrackBass &&
           track_type != kTrackRealBass && track_type != kTrackRealBass22Fret;
}

void SetReverb(PPCContext& ctx, uint8_t* base, uint32_t reverb, float level) {
    StoreFloat(base, reverb + kFxSend_InputGain, RatioToDb(level));
    PPCContext call = CallContext(ctx);
    call.r3.u64 = reverb;
    CallVirtual(call, base, kFxSend_UpdateMix);
}

uint32_t MakeReverb(PPCContext& ctx, uint8_t* base) {
    PPCContext call = CallContext(ctx);
    FxSendReverb360__NewObject(call, base);
    const uint32_t reverb = call.r3.u32;
    // as guitar_fx.milo's reverb.send, less wet
    StoreFloat(base, reverb + kFxSend_DryGain, 0.0f);
    StoreFloat(base, reverb + kFxSend_WetGain, kReverbDb);
    REX_STORE_U32(reverb + kFxSendReverb_Environment,
                  band3::Symbol(ctx, base, "bath_room").value(base));
    // which also makes the voice it plays through. A chain's stages have to
    // rise, and 9 is the last.
    call = CallContext(ctx);
    call.r3.u64 = reverb;
    call.r4.u64 = 9;
    FxSend__SetStage(call, base);
    call = CallContext(ctx);
    call.r3.u64 = reverb;
    CallVirtual(call, base, kFxSendReverb_SyncEffectParams);
    return reverb;
}

// Puts a reverb after whatever effects the part has (keys have a wah). It
// passes the part through unchanged until it's turned up, so it's there from
// before the song starts: changing where a voice goes restarts it, and one
// that's playing comes back out of step with the rest of the song.
void AddReverb(PPCContext& ctx, uint8_t* base, Part& part) {
    const size_t index = std::ranges::count_if(g_parts, [](const auto& p) {
        return p.second.reverb != 0;
    });
    if (index == g_reverbs.size()) g_reverbs.push_back(MakeReverb(ctx, base));
    part.reverb = g_reverbs[index];
    SetReverb(ctx, base, part.reverb, 0.0f);
    const uint32_t params = REX_LOAD_U32(g_stream + kStream_Params);
    for (const int channel : part.channels) {
        uint32_t last = REX_LOAD_U32(REX_LOAD_U32(params + 4 * channel) + kChannelParams_FxSend);
        PPCContext call = CallContext(ctx);
        if (!last) {
            call.r3.u64 = g_stream;
            call.r4.u64 = channel;
            call.r5.u64 = part.reverb;
            StandardStream__SetFXSend(call, base);
            continue;
        }
        while (const uint32_t next = REX_LOAD_U32(last + kFxSend_Next)) last = next;
        if (last == part.reverb) continue;
        call.r3.u64 = last;
        call.r4.u64 = part.reverb;
        CallVirtual(call, base, kFxSend_SetNextSend);
    }
}

// a player whose song has loaded. One joining a song that's playing goes without
// the reverb.
void AddPlayer(PPCContext& ctx, uint8_t* base, uint32_t player) {
    const uint32_t beat_master = REX_LOAD_U32(player + kPlayer_BeatMaster);
    const uint32_t audio = beat_master ? REX_LOAD_U32(beat_master + kBeatMaster_Audio) : 0;
    const uint32_t stream = audio ? REX_LOAD_U32(audio + kMasterAudio_Stream) : 0;
    if (!stream) return;
    if (stream != g_stream) {
        g_stream = stream;
        g_players.clear();
        g_parts.clear();
        g_gains.clear();
    }
    const uint32_t track_num = REX_LOAD_U32(player + kPlayer_TrackNum);
    if (static_cast<int32_t>(track_num) < 0) return;
    PPCContext call = CallContext(ctx);
    const uint32_t result = ctx.r1.u32 - 0x100;
    call.r3.u64 = result;
    call.r4.u64 = REX_LOAD_U32(audio + kMasterAudio_SongData);
    call.r5.u64 = track_num;
    SongData__GetAudioTrackNum(call, base);
    const uint32_t track = REX_LOAD_U32(result);
    g_players[player] = Playing{track, false};
    Part& part = g_parts[track];
    part.channels = PartChannels(base, audio, track);
    if (REXCVAR_GET(overdrive_audio) && !part.reverb && !part.channels.empty() &&
        REX_LOAD_U32(stream + kStream_State) < kStreamPlaying &&
        WantsReverb(REX_LOAD_U32(player + kPlayer_TrackType))) {
        AddReverb(ctx, base, part);
    }
}

bool Deploying(uint32_t track) {
    return REXCVAR_GET(overdrive_audio) &&
           std::ranges::any_of(g_players, [&](const auto& entry) {
               return entry.second.track == track && entry.second.deploying;
           });
}

// sets the part's channels to `level` of the overdrive's sound
void ApplyPart(PPCContext& ctx, uint8_t* base, const Part& part, float level) {
    const uint32_t receivers = REX_LOAD_U32(g_stream + kStream_Receivers);
    const uint32_t count = (REX_LOAD_U32(g_stream + kStream_Receivers + 4) - receivers) / 4;
    const uint32_t params = REX_LOAD_U32(g_stream + kStream_Params);
    for (const int channel : part.channels) {
        // the receivers are made once the stream has loaded
        if (static_cast<uint32_t>(channel) >= count) continue;
        PPCContext call = CallContext(ctx);
        call.r3.u64 = REX_LOAD_U32(params + 4 * channel) + kChannelParams_Faders;
        FaderGroup__GetVal(call, base);
        const float volume = std::min(DbToRatio(static_cast<float>(call.f1.f64)), 1.0f);
        const uint32_t receiver = REX_LOAD_U32(receivers + 4 * channel);
        if (level > 0.0f) {
            g_gains[receiver] = PartGain(level, part.reverb != 0);
        } else {
            g_gains.erase(receiver);
        }
        call = CallContext(ctx);
        call.r3.u64 = receiver;
        call.f1.f64 = volume;
        CallVirtual(call, base, kReceiver_SetVolume);
    }
    if (part.reverb) SetReverb(ctx, base, part.reverb, level);
}

}  // namespace

bool band3::overdrive_audio::Boosting() { return g_boosting.load(std::memory_order_relaxed); }

// where the game gives a guitar and keys their own effects
extern "C" REX_FUNC(GemPlayer__PostLoad) {
    const uint32_t player = ctx.r3.u32;
    __imp__GemPlayer__PostLoad(ctx, base);
    AddPlayer(ctx, base, player);
}

extern "C" REX_FUNC(VocalPlayer__PostLoad) {
    const uint32_t player = ctx.r3.u32;
    __imp__VocalPlayer__PostLoad(ctx, base);
    AddPlayer(ctx, base, player);
}

extern "C" REX_FUNC(Player__Poll) {
    const uint32_t player = ctx.r3.u32;
    __imp__Player__Poll(ctx, base);
    if (const auto it = g_players.find(player); it != g_players.end()) {
        it->second.deploying = REX_LOAD_U8(player + kPlayer_Deploying) != 0;
    }
}

// Player::StopDeployingBandEnergy(bool quiet): also as a player fails out or
// leaves, after which they may not be polled
extern "C" REX_FUNC(Player__StopDeployingBandEnergy) {
    if (const auto it = g_players.find(ctx.r3.u32); it != g_players.end()) {
        it->second.deploying = false;
    }
    __imp__Player__StopDeployingBandEnergy(ctx, base);
}

extern "C" REX_FUNC(Game__dt) {
    g_players.clear();
    g_parts.clear();
    g_gains.clear();
    g_stream = 0;
    g_boosting.store(false, std::memory_order_relaxed);
    __imp__Game__dt(ctx, base);
}

// StandardStream::UpdateVolumes(), each frame: sets the channels whose faders
// have moved, to at most 0 dB
extern "C" REX_FUNC(StandardStream__UpdateVolumes) {
    const uint32_t stream = ctx.r3.u32;
    __imp__StandardStream__UpdateVolumes(ctx, base);
    if (stream != g_stream) return;
    const float seconds = Elapsed(g_parts_time);
    bool boosting = false;
    for (auto& [track, part] : g_parts) {
        const float before = part.ramp.Level();
        const float level = part.ramp.Step(Deploying(track), seconds);
        if (level != before) ApplyPart(ctx, base, part, level);
        boosting |= level > 0.0f;
    }
    g_boosting.store(boosting, std::memory_order_relaxed);
}

// StreamReceiver360::SetVolume(float ratio)
extern "C" REX_FUNC(StreamReceiver360__SetVolume) {
    if (const auto it = g_gains.find(ctx.r3.u32); it != g_gains.end()) {
        ctx.f1.f64 *= it->second;
    }
    __imp__StreamReceiver360__SetVolume(ctx, base);
}

extern "C" REX_FUNC(CrowdAudio__Poll) {
    const uint32_t crowd = ctx.r3.u32;
    const float before = g_crowd.Level();
    const bool on = std::ranges::any_of(g_parts, [](const auto& p) { return Deploying(p.first); });
    if (g_crowd.Step(on, Elapsed(g_crowd_time)) != before) {
        PPCContext call = CallContext(ctx);
        call.r3.u64 = crowd;
        CrowdAudio__UpdateVolume(call, base);
    }
    __imp__CrowdAudio__Poll(ctx, base);
}

// CrowdAudio::UpdateVolume(): sets its fader from the crowd slider and the
// venue's level
extern "C" REX_FUNC(CrowdAudio__UpdateVolume) {
    const uint32_t fader = REX_LOAD_U32(ctx.r3.u32 + kCrowdAudio_Fader);
    __imp__CrowdAudio__UpdateVolume(ctx, base);
    if (g_crowd.Level() == 0.0f) return;
    PPCContext call = CallContext(ctx);
    call.r3.u64 = fader;
    call.f1.f64 = LoadFloat(base, fader + kFader_Val) + kCrowdLiftDb * g_crowd.Level();
    Fader__SetVal(call, base);
}
