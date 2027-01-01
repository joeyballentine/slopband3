#pragma once
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "party_queue.h"

namespace band3::json {
class Value;
}

// Songs guests swipe on, on their phones: no, yes, or that they'd play it, and
// on what. One with enough yeses, and two people to play different parts of
// it, is a match, which party_api.cpp puts in the queue. Apart from the game so
// it can be unit tested. Not thread safe.

namespace band3::party_queue {

struct Swipe {
    int guest = 0;
    bool yes = false;
    std::optional<Part> part;  // they'd play this, which is a yes too
};

class Swipes {
public:
    // whose swipes count now
    using Counts = std::function<bool(int guest)>;

    // replaces the guest's last on this song. False once it has been a match
    bool Set(std::string_view song, const Swipe& swipe);
    // as if they hadn't; false when there's nothing to take back
    bool Undo(std::string_view song, int guest);
    bool Swiped(std::string_view song, int guest) const;

    // those who said yes, in the order they did
    std::vector<Swipe> Yes(std::string_view song, const Counts& counts) const;
    // `players`: how many must play, on different parts
    bool Match(std::string_view song, int needed, int players, const Counts& counts) const;
    // It has had its turn, as a match or some other way: nobody sees it again
    void SetDone(std::string_view song);
    bool Done(std::string_view song) const;

    // songs with a yes from someone else, for `guest` to swipe on: most first
    std::vector<std::string> Liked(int guest, const Counts& counts) const;

    void RemoveBy(int guest);
    void Clear() { songs_.clear(); }

    std::string ToJson() const;
    void Read(const json::Value& list);

private:
    struct Song {
        std::vector<Swipe> swipes;
        bool done = false;
    };
    std::map<std::string, Song, std::less<>> songs_;
};

// Who gets which part, from those who'd play it: first come, first served. The
// second to sing takes a harmony, if the song has one. `parts`: Bit()s there are.
std::vector<Swipe> ShareParts(const std::vector<Swipe>& yes, uint8_t parts);

}  // namespace band3::party_queue
