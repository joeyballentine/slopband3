#pragma once
#include <cstdint>
#include <optional>

struct PPCContext;

// The game's singer without a controller (All Instruments Mode, the modifier
// mod_auto_vocals), added to the band for a phone that sings or a party queue
// sign-up for vocals, so that neither needs a player's controller.

namespace band3::auto_singer {

// The party queue's song has vocals signed up for, at this difficulty
// (kNoDifficulty when it isn't said); none when it hasn't. Any thread.
void SetSignUp(std::optional<int> difficulty);

// someone's to sing without a controller: that sign-up, or a phone. Any thread.
bool Wanted();

// game thread
void RunFrame(PPCContext& ctx, uint8_t* base);

// The results screen has come up (NextSongPanel::Poll, in head_to_head.cpp): it
// gets the singer's score and accuracy, if the song had one and anybody sang.
// Game thread.
void ShowResult(PPCContext& ctx, uint8_t* base);

}
