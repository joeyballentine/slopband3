#pragma once
#include <string>

// Songs' previews on guests' phones (/party/preview).

namespace band3::party_queue {

struct SongPreview {
    enum class Result {
        kOk,
        kBusy,  // the game or others' previews; worth asking again
        kNone,  // the song has none band3 can play
    };
    Result result = Result::kNone;
    std::string wav;
};

// The song's clip, kept a while once made. Making one reads the song's audio
// and decodes the clip's part of it, so one is made at a time. Not on a thread
// that mustn't wait.
SongPreview PreviewOf(const std::string& shortname);

}  // namespace band3::party_queue
