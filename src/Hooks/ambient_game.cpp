#include <rex/hook.h>
#include <rex/system/xmemory.h>
#include <rex/types.h>
#include <bit>
#include <cstdint>
#include <vector>
#include "generated/band3_init.h"
#include "src/Ambient/ambient_game.h"
#include "src/Game/Symbol.h"
#include "src/Net/http_game.h"

// SongInfo is the (song ...) block of a song's songs.dta entry, which the song
// manager keeps for every song (rb3-xenon utl/SongInfoCopy.h). The one
// SongAudioData gives is a copy, good until it's next asked.

REX_EXTERN(BandSongMgr__SongAudioData);
REX_EXTERN(SongInfoCopy__FindTrackChannel);
REX_EXTERN(SongInfoCopy__GetCrowdChannels);
REX_EXTERN(SongInfoCopy__GetPans);
REX_EXTERN(SongInfoCopy__GetVols);
REX_EXTERN(SymbolToAudioType);

namespace band3::ambient {

namespace {

constexpr uint32_t kTheSongMgr = 0x82DFE7B4;       // BandSongMgr object
constexpr uint32_t kTrackChannels_Channels = 4;  // vector<int>
// more than any song has
constexpr uint32_t kMaxChannels = 64;

// a guest call from a hook: a stack below the caller's frame, with its r13
PPCContext CallContext(const PPCContext& ctx) {
    PPCContext call{};
    call.r1.u64 = ctx.r1.u32 - 0x400;
    call.r13 = ctx.r13;
    return call;
}

// a std::vector of 32-bit values: its begin, then its end
std::vector<uint32_t> Vector(uint8_t* base, uint32_t vector) {
    std::vector<uint32_t> out;
    if (!vector) return out;
    const uint32_t begin = REX_LOAD_U32(vector), end = REX_LOAD_U32(vector + 4);
    for (uint32_t at = begin; at < end && out.size() < kMaxChannels; at += 4) out.push_back(REX_LOAD_U32(at));
    return out;
}

std::vector<int> Channels(uint8_t* base, uint32_t vector) {
    std::vector<int> out;
    for (const uint32_t c : Vector(base, vector)) out.push_back(int32_t(c));
    return out;
}

std::vector<float> Floats(uint8_t* base, uint32_t vector) {
    std::vector<float> out;
    for (const uint32_t bits : Vector(base, vector)) out.push_back(std::bit_cast<float>(bits));
    return out;
}

}  // namespace

std::optional<SongChannels> ReadSongChannels(PPCContext& ctx, uint8_t* base, int32_t song_id) {
    // empty for a song that's gone, which SongAudioData may not be asked for
    const auto details = http::game::Details(ctx, base, {song_id});
    if (details.empty()) return std::nullopt;

    // BandSongMgr::SongAudioData(BandSongMgr*, int songID) -> SongInfo*
    PPCContext call = CallContext(ctx);
    call.r3.u64 = kTheSongMgr;
    call.r4.u64 = static_cast<uint32_t>(song_id);
    BandSongMgr__SongAudioData(call, base);
    const uint32_t info = call.r3.u32;
    if (!info) return std::nullopt;

    const auto track = [&](const char* name) -> std::vector<int> {
        PPCContext sub = CallContext(ctx);
        sub.r3.u64 = band3::Symbol(ctx, base, name).value(base);
        SymbolToAudioType(sub, base);
        const uint32_t type = sub.r3.u32;
        sub = CallContext(ctx);
        sub.r3.u64 = info;
        sub.r4.u64 = type;
        SongInfoCopy__FindTrackChannel(sub, base);
        return sub.r3.u32 ? Channels(base, sub.r3.u32 + kTrackChannels_Channels) : std::vector<int>();
    };
    // each of these returns its vector's address
    const auto member = [&](auto& getter) {
        PPCContext sub = CallContext(ctx);
        sub.r3.u64 = info;
        getter(sub, base);
        return sub.r3.u32;
    };
    SongChannels song;
    song.vocals = track("vocals");
    song.multi = track("multi");
    song.crowd = Channels(base, member(SongInfoCopy__GetCrowdChannels));
    song.pans = Floats(base, member(SongInfoCopy__GetPans));
    song.vols = Floats(base, member(SongInfoCopy__GetVols));
    song.vocal_parts = details.front().vocal_parts;
    return song;
}

}  // namespace band3::ambient
