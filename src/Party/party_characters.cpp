#include "party_characters.h"
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include <algorithm>
#include <mutex>
#include <optional>
#include "band_picks.h"
#include "generated/band3_init.h"
#include "src/Game/DataNode.h"
#include "src/Game/Symbol.h"
#include "src/Test/game_state.h"

// CharSync::UpdateCharCache works out who stands in each of the band's four
// slots, and has CharCache::Request load them: a player's slot has their
// BandUser's character, and an empty one the primary profile's stand-in or a
// session musician of PrefabMgr's. It does nothing during a song. The guests'
// characters take their place in the requests: BandUser::SetChar would also make
// them the profile's.
//
// BandWardrobe::LoadMainCharacters then gives out the instruments. It asks for
// each slot's player's, and gives the empty slots what's left: the microphone to
// a character of the singer's gender, the rest in order. A guest's character in
// an empty slot is given the part the guest has.
//
// Offsets are TU5's.

extern "C" void __imp__CharSync__UpdateCharCache(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__CharCache__Request(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__BandWardrobe__GetUserTrack(PPCContext& ctx, uint8_t* base);
REX_EXTERN(BandUserMgr__GetUserFromSlot);
REX_EXTERN(PrefabMgr__GetPrefabMgr);
REX_EXTERN(PrefabMgr__GetPrefab);

namespace band3::party_queue {

namespace {

constexpr uint32_t kTheBandUserMgr = 0x82E023B8;  // BandUserMgr*
constexpr uint32_t kTheCharSync = 0x82DFDE20;     // CharSync*
constexpr size_t kSlots = 4;
constexpr uint32_t kBandUser_TrackType = 16;
constexpr uint32_t kBandUser_OvershellState = 32;
constexpr uint32_t kState_ChoosePart = 10;
constexpr uint32_t kState_ChoosePartWait = 11;
constexpr uint32_t kPrefabMgr_Slots = 88;  // vector<PrefabChar*>

// the game's names for them, by Part
constexpr std::array<const char*, 5> kInstrumentNames{"guitar", "bass", "drum", "keyboard", "mic"};

using SlotCharacters = std::array<PlacedCharacter, kSlots>;

std::mutex g_mutex;
BandCharacters g_characters;

// game thread
SlotCharacters g_shown;
// what UpdateCharCache is to ask for in each slot, while it runs; 0 for its own
std::array<uint32_t, kSlots> g_requests;
// the slots whose own musicians have gone to another, meanwhile
std::array<bool, kSlots> g_spares_used;
bool g_updating = false;

PPCContext CallContext(const PPCContext& ctx) {
    PPCContext call{};
    call.r1.u64 = ctx.r1.u32 - 0x400;
    call.r13 = ctx.r13;
    return call;
}

uint32_t UserInSlot(const PPCContext& ctx, uint8_t* base, size_t slot) {
    const uint32_t mgr = REX_LOAD_U32(kTheBandUserMgr);
    if (!mgr) return 0;
    PPCContext call = CallContext(ctx);
    call.r3.u64 = mgr;
    call.r4.u64 = slot;
    BandUserMgr__GetUserFromSlot(call, base);
    return call.r3.u32;
}

uint32_t PrefabMgr(const PPCContext& ctx, uint8_t* base) {
    PPCContext call = CallContext(ctx);
    PrefabMgr__GetPrefabMgr(call, base);
    return call.r3.u32;
}

uint32_t FindPrefab(const PPCContext& ctx, uint8_t* base, const std::string& name) {
    PPCContext call = CallContext(ctx);
    const uint32_t symbol = Symbol(call, base, name.c_str()).value(base);
    const uint32_t mgr = PrefabMgr(ctx, base);
    call = CallContext(ctx);
    call.r3.u64 = mgr;
    call.r4.u64 = symbol;
    PrefabMgr__GetPrefab(call, base);
    return call.r3.u32;
}

// what CharCache takes for a character, its CharData's second virtual; the macro
// calls with `ctx`
uint32_t Desc(PPCContext ctx, uint8_t* base, uint32_t character) {
    ctx = CallContext(ctx);
    ctx.r3.u64 = character;
    REX_CALL_INDIRECT_FUNC(REX_LOAD_U32(REX_LOAD_U32(character) + 4));
    return ctx.r3.u32;
}

// none while anyone's still choosing: until then they have the last song's
// instrument
SlotCharacters Wanted(const PPCContext& ctx, uint8_t* base) {
    BandCharacters characters;
    {
        std::lock_guard lock(g_mutex);
        characters = g_characters;
    }
    if (std::ranges::all_of(characters, &std::string::empty)) return {};
    std::array<SlotPart, kSlots> players;
    for (size_t slot = 0; slot < kSlots; slot++) {
        const uint32_t user = UserInSlot(ctx, base, slot);
        if (!user) continue;
        const uint32_t state = REX_LOAD_U32(user + kBandUser_OvershellState);
        if (state == kState_ChoosePart || state == kState_ChoosePartWait) return {};
        players[slot] = {true, PartOfTrack(static_cast<int>(REX_LOAD_U32(user + kBandUser_TrackType)))};
    }
    return PlaceCharacters(characters, players);
}

// Another session musician for a slot whose own character a guest chose: that of
// a slot a guest is in, as they aren't on stage.
uint32_t SpareMusician(const PPCContext& ctx, uint8_t* base) {
    const uint32_t musicians = REX_LOAD_U32(PrefabMgr(ctx, base) + kPrefabMgr_Slots);
    for (uint32_t slot = 0; slot < kSlots; slot++) {
        if (!g_requests[slot] || g_spares_used[slot]) continue;
        const uint32_t desc = Desc(ctx, base, REX_LOAD_U32(musicians + slot * 4));
        if (std::ranges::find(g_requests, desc) != g_requests.end()) continue;
        g_spares_used[slot] = true;
        return desc;
    }
    return 0;
}

}  // namespace

void SetBandCharacters(BandCharacters characters) {
    std::lock_guard lock(g_mutex);
    g_characters = std::move(characters);
}

void RunCharactersFrame(PPCContext& ctx, uint8_t* base) {
    if (test::GameState::Get().InGame()) return;
    const uint32_t sync = REX_LOAD_U32(kTheCharSync);
    if (!sync || Wanted(ctx, base) == g_shown) return;
    PPCContext call = CallContext(ctx);
    call.r3.u64 = sync;
    CharSync__UpdateCharCache(call, base);
}

}  // namespace band3::party_queue

extern "C" REX_FUNC(CharSync__UpdateCharCache) {
    using namespace band3::party_queue;
    g_shown = Wanted(ctx, base);
    g_requests = {};
    g_spares_used = {};
    for (size_t slot = 0; slot < kSlots; slot++) {
        const std::string& character = g_shown[slot].character;
        if (character.empty()) continue;
        if (const uint32_t prefab = FindPrefab(ctx, base, character)) {
            g_requests[slot] = Desc(ctx, base, prefab);
        } else {
            REXLOG_WARN("Party queue: the game has no character {}", character);
        }
    }
    g_updating = true;
    __imp__CharSync__UpdateCharCache(ctx, base);
    g_updating = false;
}

// (CharCache*, int slot, const vector<BandCharDesc*>&, bool, bool)
extern "C" REX_FUNC(CharCache__Request) {
    using namespace band3::party_queue;
    const uint32_t slot = ctx.r4.u32;
    if (g_updating && slot < kSlots) {
        const uint32_t first = REX_LOAD_U32(ctx.r5.u32);
        uint32_t desc = g_requests[slot];
        if (!desc && std::ranges::find(g_requests, REX_LOAD_U32(first)) != g_requests.end()) {
            desc = SpareMusician(ctx, base);
        }
        if (desc) REX_STORE_U32(first, desc);
    }
    __imp__CharCache__Request(ctx, base);
}

// (DataNode* result, BandWardrobe*, int slot): unhandled for a slot nobody has
extern "C" REX_FUNC(BandWardrobe__GetUserTrack) {
    using namespace band3::party_queue;
    const uint32_t result = ctx.r3.u32;
    const uint32_t slot = ctx.r5.u32;
    __imp__BandWardrobe__GetUserTrack(ctx, base);
    if (slot >= kSlots || g_shown[slot].character.empty()) return;
    auto* node = reinterpret_cast<band3::DataNode*>(REX_RAW_ADDR(result));
    if (node->type != band3::kDataUnhandled) return;
    PPCContext call = CallContext(ctx);
    node->value = band3::Symbol(call, base, kInstrumentNames[static_cast<size_t>(g_shown[slot].part)]).value(base);
    node->type = band3::kDataSymbol;
}
