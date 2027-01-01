#include "song_list_filter.h"
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <unordered_set>
#include <utility>
#include "generated/band3_init.h"
#include "src/Game/Script.h"
#include "src/Game/SongMgr.h"
#include "src/Game/Symbol.h"
#include "src/Hooks/song_pause.h"

// The Music Library keeps the songs it shows in SongSortMgr, which
// BuildFilteredSongList fills with those DoesSongMatchFilter lets through. Here
// it lets through those on the list too, along with the player's own filters.
// A list with no songs is one the game knows, from filters nothing matches: it
// has Random Song and the setlists left.
//
// The same two functions serve random setlists and Career's goals, each with a
// filter of its own, and a random setlist without enough songs stops the game.
// So only a list built with the library's filter in Quickplay is held to it.

extern "C" void __imp__SongSortMgr__BuildFilteredSongList(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__SongSortMgr__DoesSongMatchFilter(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__SongSortMgr__DoesOfferMatchFilter(PPCContext& ctx, uint8_t* base);
REX_EXTERN(DataVariable);
REX_EXTERN(GameMode__InMode);
REX_EXTERN(MusicLibrary__GetFilter);
REX_EXTERN(MusicLibrary__PushFilterToScreen);
REX_EXTERN(MusicLibrary__PushSonglistToScreen);
REX_EXTERN(MusicLibrary__RefreshSongLists);
REX_EXTERN(UIManager__InTransition);

namespace band3::song_list_filter {

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kTheMusicLibraryPtr = 0x82DFD3A8;  // MusicLibrary*
constexpr uint32_t kTheGameMode = 0x82E02530;         // GameMode*
constexpr uint32_t kTheBandUI = 0x82DFD2B0;           // BandUI (UIManager) object

// a few songs added at once are one rebuild
constexpr auto kTryEvery = std::chrono::milliseconds(300);

std::mutex g_mutex;
std::optional<std::vector<std::string>> g_songs;
std::atomic<uint32_t> g_revision{0};

// game thread
uint32_t g_shown = 0;  // the revision the library was last built with
bool g_holding = false;  // the list being built is to have only g_ids
std::unordered_set<int32_t> g_ids;

// a stack below the caller's frame, with its r13
PPCContext CallContext(const PPCContext& ctx) {
    PPCContext call{};
    call.r1.u64 = ctx.r1.u32 - 0x400;
    call.r13 = ctx.r13;
    return call;
}

bool InMode(PPCContext& ctx, uint8_t* base, const char* name) {
    const uint32_t mode = REX_LOAD_U32(kTheGameMode);
    const uint32_t symbol = mode ? band3::Symbol(ctx, base, name).value(base) : 0;
    if (!symbol) return false;
    PPCContext call = CallContext(ctx);
    call.r3.u64 = mode;
    call.r4.u64 = symbol;
    GameMode__InMode(call, base);
    return (call.r3.u32 & 0xFF) != 0;
}

// Quickplay's own list, not one of a goal's songs, which is a mode of it
bool InQuickplay(PPCContext& ctx, uint8_t* base) {
    return InMode(ctx, base, "qp_coop") && !InMode(ctx, base, "qp_career_songinfo");
}

bool LibrarysFilter(PPCContext& ctx, uint8_t* base, uint32_t filter) {
    const uint32_t library = REX_LOAD_U32(kTheMusicLibraryPtr);
    if (!library || !filter) return false;
    PPCContext call = CallContext(ctx);
    call.r3.u64 = library;
    MusicLibrary__GetFilter(call, base);
    return call.r3.u32 == filter;
}

// the list of letters to jump to is over the songs, with a place in each
bool Jumping(PPCContext& ctx, uint8_t* base) {
    RunScriptInMainDir(ctx, base,
                       "{set $band3_list_jump {!= {song_select_shortcut_panel get shortcut_mode} none}}");
    PPCContext call = CallContext(ctx);
    call.r3.u64 = band3::Symbol(ctx, base, "band3_list_jump").value(base);
    if (!call.r3.u32) return false;
    DataVariable(call, base);  // -> DataNode&
    return call.r3.u32 && REX_LOAD_U32(call.r3.u32) != 0;
}

}  // namespace

void SetSongs(std::optional<std::vector<std::string>> shortnames) {
    std::lock_guard lock(g_mutex);
    if (shortnames == g_songs) return;
    g_songs = std::move(shortnames);
    g_revision.fetch_add(1);
}

// the library's list is about to be built: whether it's held to ours
void Begin(PPCContext& ctx, uint8_t* base, uint32_t filter) {
    g_holding = false;
    if (!LibrarysFilter(ctx, base, filter)) return;
    std::optional<std::vector<std::string>> songs;
    {
        std::lock_guard lock(g_mutex);
        songs = g_songs;
        g_shown = g_revision.load();
    }
    if (!songs || !InQuickplay(ctx, base)) return;
    g_ids.clear();
    for (const std::string& name : *songs) {
        if (name.empty() || name.size() > 255) continue;
        const uint32_t symbol = band3::Symbol(ctx, base, name.c_str()).value(base);
        if (const int32_t id = symbol ? songs::IdFromShortname(ctx, base, symbol) : 0) g_ids.insert(id);
    }
    g_holding = true;
}

void End() { g_holding = false; }

bool Holding() { return g_holding; }
bool Listed(int32_t id) { return g_ids.contains(id); }

void RunFrame(PPCContext& ctx, uint8_t* base) {
    if (g_shown == g_revision.load()) return;
    static Clock::time_point tried{};
    const auto now = Clock::now();
    if (now - tried < kTryEvery) return;
    tried = now;
    // anywhere else, it's built anew on the way in
    if (song_pause::CurrentScreen(base) != "song_select_screen" || !InQuickplay(ctx, base)) return;
    const uint32_t library = REX_LOAD_U32(kTheMusicLibraryPtr);
    if (!library) return;
    PPCContext call = CallContext(ctx);
    call.r3.u64 = kTheBandUI;
    UIManager__InTransition(call, base);
    if ((call.r3.u32 & 0xFF) || Jumping(ctx, base)) return;
    g_shown = g_revision.load();
    // as MusicLibrary::ContentDone does for songs just installed; the
    // highlight stays on its song, if that's still there
    for (const auto function : {&MusicLibrary__RefreshSongLists, &MusicLibrary__PushSonglistToScreen,
                                &MusicLibrary__PushFilterToScreen}) {
        call = CallContext(ctx);
        call.r3.u64 = library;
        function(call, base);
    }
}

}  // namespace band3::song_list_filter

// SongSortMgr::BuildFilteredSongList(SongSortMgr*, SongFilter*, Symbol part)
extern "C" REX_FUNC(SongSortMgr__BuildFilteredSongList) {
    band3::song_list_filter::Begin(ctx, base, ctx.r4.u32);
    __imp__SongSortMgr__BuildFilteredSongList(ctx, base);
    band3::song_list_filter::End();
}

// SongSortMgr::DoesSongMatchFilter(SongSortMgr*, int song_id, const SongFilter*, Symbol part)
extern "C" REX_FUNC(SongSortMgr__DoesSongMatchFilter) {
    if (band3::song_list_filter::Holding() && !band3::song_list_filter::Listed(ctx.r4.s32)) {
        ctx.r3.u64 = 0;
        return;
    }
    __imp__SongSortMgr__DoesSongMatchFilter(ctx, base);
}

// the store's songs, when the list shows those: nobody put them on it
extern "C" REX_FUNC(SongSortMgr__DoesOfferMatchFilter) {
    if (band3::song_list_filter::Holding()) {
        ctx.r3.u64 = 0;
        return;
    }
    __imp__SongSortMgr__DoesOfferMatchFilter(ctx, base);
}
