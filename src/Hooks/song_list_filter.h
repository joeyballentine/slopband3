#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct PPCContext;

// Song list mode (src/Party/song_list.h): Quickplay's song list has only the
// songs put on it from the party pages. Practice, Career's goals and the rest
// have them all.

namespace band3::song_list_filter {

// the songs, by shortname; nullopt for all of them. Any thread. A song list
// that's open follows.
void SetSongs(std::optional<std::vector<std::string>> shortnames);

// game thread
void RunFrame(PPCContext& ctx, uint8_t* base);

}  // namespace band3::song_list_filter
