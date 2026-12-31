#pragma once

#include <memory>

#include "src/Render/scene_capture.h"

// Paints the game's textures larger (sharp_art.h) on a thread of its own and
// keeps them, for the native_sharp settings.

namespace band3::render {

// Call on a texture just captured, if its size and format may be stock art's
void WatchForStockArt(Texture& texture);

// What to draw for a captured texture: its painted version, or itself while
// that isn't made, for its setting off, and for anything but the game's own
// art. Never waits, nor reads the texture's pixels.
std::shared_ptr<const Texture> SharpVersion(std::shared_ptr<const Texture> texture);

}  // namespace band3::render
