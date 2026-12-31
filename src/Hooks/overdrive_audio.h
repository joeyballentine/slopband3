#pragma once

namespace band3::overdrive_audio {

// Whether a part is louder now than the game would play it, so the mix may
// need its peaks rounded off. From any thread.
bool Boosting();

}  // namespace band3::overdrive_audio
