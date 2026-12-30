#pragma once
#include <array>
#include <cstdint>
#include <string>

struct PPCContext;

// The characters the party queue's guests chose, on stage in place of the ones
// the game would have there: a player's own, or the backup band's. Nothing is
// saved to anyone's profile.

namespace band3::party_queue {

// a character for each instrument on this song, by Part, guitar to vocals, as
// the game names them (prefab_duke); empty leaves the game's
using BandCharacters = std::array<std::string, 5>;
// any thread
void SetBandCharacters(BandCharacters characters);

// game thread
void RunCharactersFrame(PPCContext& ctx, uint8_t* base);

}  // namespace band3::party_queue
