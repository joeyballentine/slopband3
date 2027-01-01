#pragma once
#include <string>
#include <string_view>
#include <vector>
#include "party_queue.h"

namespace band3::json {
class Value;
}

// Song list mode: in place of the queue, guests put songs on the game's own
// song list, which has nothing else on it, and the players pick from there.
// This is what's on it; src/Hooks/song_list_filter.h has the game show it.
// Apart from the game so it can be unit tested. Not thread safe.

namespace band3::party_queue {

struct ListedSong {
    Song song;
    int by = 0;  // the guest who added it; 0 the host, kEveryone for a match
    bool played = false;
};

class SongList {
public:
    static constexpr size_t kMax = 500;

    // These return why not, or empty when done
    std::string Add(int by, const Song& song);
    std::string Remove(std::string_view shortname, int guest, bool host);
    void RemoveBy(int guest);
    void Clear() { songs_.clear(); }
    // it's been played to its end; `drop` takes it off. False for one that isn't on it
    bool Played(std::string_view shortname, bool drop);

    // in the order they were added
    const std::vector<ListedSong>& Songs() const { return songs_; }

    std::string ToJson() const;
    void Read(const json::Value& list);

private:
    std::vector<ListedSong> songs_;
};

}  // namespace band3::party_queue
