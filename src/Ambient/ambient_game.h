#pragma once
#include <cstdint>
#include <optional>
#include "ambient_model.h"

struct PPCContext;

namespace band3::ambient {

// How the game mixes a song's channels (src/Hooks/ambient_game.cpp), for the
// disc's songs and packages' alike; nullopt when it doesn't have the song. The
// game thread, and not in a song.
std::optional<SongChannels> ReadSongChannels(PPCContext& ctx, uint8_t* base, int32_t song_id);

}  // namespace band3::ambient
