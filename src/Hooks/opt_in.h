#pragma once
#include <cstdint>
#include <span>

struct PPCContext;
namespace rex::input {
struct X_INPUT_STATE;
}

// Opt-in players (opt_in_players): each Quickplay song is played by whoever
// answers for it, so that people can come and go between songs without
// dropping out. On the part select, any button opts in, and whoever hasn't
// done anything after opt_in_seconds sits the song out. With All Instruments
// Mode on, knocking on a microphone or singing opts the vocals in. Someone can
// still join during a song with Start, which doesn't pause it.
// opt_in_model.h has the rules, src/Party/party_band.h who's in the band.

namespace band3::opt_in {

bool On();

// From the game's XInputGetState (input_lock.cpp), before the party queue takes
// anything out of it. Null: no controller.
void OnPadRead(uint32_t user, const rex::input::X_INPUT_STATE* state);
// What a mic slot records, big-endian (usb_mic.cpp), on the slot's thread
void HearMic(int slot, std::span<const uint8_t> pcm);

// Game thread, before the band's own frame
void RunFrame(PPCContext& ctx, uint8_t* base);
// the part select isn't to start the song yet
bool Holding();
// All Instruments Mode's singer isn't wanted on this song: nobody was heard
bool SingerSitsOut();

}  // namespace band3::opt_in
