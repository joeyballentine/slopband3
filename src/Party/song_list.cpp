#include "song_list.h"
#include <algorithm>
#include "src/Net/http_request.h"
#include "src/Net/json.h"

namespace band3::party_queue {

namespace {

auto Named(std::string_view shortname) {
    return [shortname](const ListedSong& s) { return s.song.shortname == shortname; };
}

}  // namespace

std::string SongList::Add(int by, const Song& song) {
    if (std::ranges::any_of(songs_, Named(song.shortname))) return "That song is already on the list";
    if (songs_.size() >= kMax) return "The song list is full";
    songs_.push_back({song, by, false});
    return {};
}

std::string SongList::Remove(std::string_view shortname, int guest, bool host) {
    const auto it = std::ranges::find_if(songs_, Named(shortname));
    if (it == songs_.end()) return "That song isn't on the list any more";
    if (!host && it->by != guest) return "Someone else added that song";
    songs_.erase(it);
    return {};
}

void SongList::RemoveBy(int guest) {
    std::erase_if(songs_, [guest](const ListedSong& s) { return s.by == guest; });
}

bool SongList::Played(std::string_view shortname, bool drop) {
    const auto it = std::ranges::find_if(songs_, Named(shortname));
    if (it == songs_.end()) return false;
    it->played = true;
    if (drop) songs_.erase(it);
    return true;
}

std::string SongList::ToJson() const {
    std::string out = "[";
    for (const ListedSong& s : songs_) {
        if (out.size() > 1) out += ',';
        out += "{\"song\":" + http::JsonString(s.song.shortname) + ",\"title\":" + http::JsonString(s.song.title) +
               ",\"artist\":" + http::JsonString(s.song.artist) + ",\"length_ms\":" + std::to_string(s.song.length_ms) +
               ",\"parts\":" + std::to_string(s.song.parts) + ",\"by\":" + std::to_string(s.by) +
               ",\"played\":" + (s.played ? "true" : "false") + "}";
    }
    return out + "]";
}

void SongList::Read(const json::Value& list) {
    songs_.clear();
    for (const json::Value& v : list.Items()) {
        ListedSong s;
        s.song.shortname = v["song"].Text();
        s.song.title = v["title"].Text();
        s.song.artist = v["artist"].Text();
        s.song.length_ms = static_cast<int32_t>(std::clamp(v["length_ms"].Number(0), 0.0, 1e9));
        s.song.parts = static_cast<uint8_t>(static_cast<int>(std::clamp(v["parts"].Number(0), 0.0, 127.0)));
        if (s.song.shortname.empty() || !Add(static_cast<int>(std::clamp(v["by"].Number(0), -1.0, 1e9)), s.song).empty()) continue;
        songs_.back().played = v["played"].Bool();
    }
}

}  // namespace band3::party_queue
