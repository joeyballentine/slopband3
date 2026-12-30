#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include "party_band.h"
#include "party_queue.h"

// Which of a queued song's sign-ups each controller is for, so that nobody has
// to choose again in the game. Apart from the game so it can be unit tested.

namespace band3::party_queue {

// the instrument a TrackType is on, as the queue has it: the pro parts are
// their instrument's, and the harmonies are the vocals. None for no track.
std::optional<Part> PartOfTrack(int track);

// the guest last known to be on each controller, 0 for nobody
using PadGuests = std::array<int, Remote::kPlayers>;

// Each player who has yet to choose gets a part signed up for that their
// controller plays and nobody has: their own guest's when that's known, else
// the first left, guitar before bass. A player without one chooses. Vocals only
// go to a microphone's controller: without one, auto_singer.h adds a singer.
BandPicks PickParts(const Entry& entry, const std::array<BandMember, Remote::kPlayers>& band,
                    const PadGuests& guests);

// the difficulty vocals are signed up for at, kNoDifficulty when it isn't said;
// none when nobody signed up to sing
std::optional<int> VocalsSignUp(const Entry& entry);

// `guests` as the band has it on this song
void NotePadGuests(const Entry& entry, const std::array<BandMember, Remote::kPlayers>& band, PadGuests& guests);

// a slot of the band: whether someone has it, and what they play
struct SlotPart {
    bool taken = false;
    std::optional<Part> part;
};

// The characters, by Part, in the slots the game has play each. The slots nobody
// has get the instruments left, in the order BandWardrobe::LoadMainCharacters
// gives them: guitar, bass, vocals, drums. A phone's singer has no slot, so
// that's how theirs is found.
std::array<std::string, 4> PlaceCharacters(std::array<std::string, 5> characters, const std::array<SlotPart, 4>& slots);

}  // namespace band3::party_queue
