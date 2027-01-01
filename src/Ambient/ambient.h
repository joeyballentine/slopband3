#pragma once
#include <cstdint>
#include <memory>
#include <string>

namespace rex::input {
struct X_INPUT_STATE;
}

// Ambient mode: with nobody doing anything in the menus for a while
// (ambient_idle_minutes), or when the party's host asks, random songs play
// without their vocals in place of the menu's music, a little quieter
// (ambient_volume), under a screensaver (ambient_dialog.h). Any button, key or
// the mouse ends it. The game stays where it was, underneath.
//
// The songs are the game's own list, read from their packages or the game's
// archive as the visualizer reads them and decoded as they play; one with no
// vocals of their own to leave out, or that band3 can't read, is passed over.
// ambient_model.h has the rules. Any thread unless it says otherwise.

namespace band3::ambient {

// once the game runs; its threads stay until band3 closes
void Start();

// It's on: the screensaver is up, and the game gets no presses
bool On();
// The host's. False in a song, or before the game has menus to be over.
bool SetOn(bool on);
// Somebody did something at the PC or the controllers, so it ends; whether it
// was on, and what they did was only that
bool Wake();
// the pointer moved to here in the window, which may be by next to nothing
bool PointerMoved(int32_t x, int32_t y);
// the party's queue screen is up, with songs waiting: it doesn't come on by itself
void SetQueueUp(bool up);

// From the game's XInputGetState (src/Hooks/input_lock.cpp), right after the
// read: `state` is a connected player's. Takes out the presses it's to keep.
void OnPadRead(uint32_t user, rex::input::X_INPUT_STATE* state);

// The audio thread's, for each block of the game's mix (XAudio's six planes
// of 256 big-endian floats, mix_recorder.h)
void MixBlock(uint8_t* big_endian_planes);

struct Playing {
    std::string title, artist;
};
// the song playing, for the screensaver; null between two
std::shared_ptr<const Playing> Song();
// where it is, in seconds
double SongTime();

}  // namespace band3::ambient
