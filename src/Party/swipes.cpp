#include "swipes.h"
#include <algorithm>
#include <functional>
#include <iterator>
#include <utility>
#include "src/Net/http_request.h"
#include "src/Net/json.h"

namespace band3::party_queue {

bool Swipes::Set(std::string_view song, const Swipe& swipe) {
    auto it = songs_.find(song);
    if (it == songs_.end()) it = songs_.emplace(std::string(song), Song{}).first;
    std::erase_if(it->second.swipes, [&](const Swipe& s) { return s.guest == swipe.guest; });
    it->second.swipes.push_back(swipe);
    it->second.swipes.back().yes = swipe.yes || swipe.part;
    return !it->second.done;
}

bool Swipes::Undo(std::string_view song, int guest) {
    const auto it = songs_.find(song);
    if (it == songs_.end() || it->second.done) return false;
    return std::erase_if(it->second.swipes, [&](const Swipe& s) { return s.guest == guest; }) > 0;
}

bool Swipes::Swiped(std::string_view song, int guest) const {
    const auto it = songs_.find(song);
    return it != songs_.end() &&
           std::ranges::any_of(it->second.swipes, [&](const Swipe& s) { return s.guest == guest; });
}

std::vector<Swipe> Swipes::Yes(std::string_view song, const Counts& counts) const {
    std::vector<Swipe> out;
    const auto it = songs_.find(song);
    if (it == songs_.end()) return out;
    std::ranges::copy_if(it->second.swipes, std::back_inserter(out),
                         [&](const Swipe& s) { return s.yes && counts(s.guest); });
    return out;
}

bool Swipes::Match(std::string_view song, int needed, int players, const Counts& counts) const {
    if (Done(song)) return false;
    const std::vector<Swipe> yes = Yes(song, counts);
    return static_cast<int>(yes.size()) >= needed &&
           static_cast<int>(ShareParts(yes, kAllParts & ~Bit(Part::kHarm2) & ~Bit(Part::kHarm3)).size()) >= players;
}

void Swipes::SetDone(std::string_view song) { songs_[std::string(song)].done = true; }

bool Swipes::Done(std::string_view song) const {
    const auto it = songs_.find(song);
    return it != songs_.end() && it->second.done;
}

std::vector<std::string> Swipes::Liked(int guest, const Counts& counts) const {
    std::vector<std::pair<size_t, std::string>> found;
    for (const auto& [name, song] : songs_) {
        if (song.done || Swiped(name, guest)) continue;
        if (const size_t yes = Yes(name, counts).size()) found.emplace_back(yes, name);
    }
    std::ranges::stable_sort(found, std::greater{}, &std::pair<size_t, std::string>::first);
    std::vector<std::string> out;
    for (auto& [yes, name] : found) out.push_back(std::move(name));
    return out;
}

void Swipes::RemoveBy(int guest) {
    for (auto& [name, song] : songs_) std::erase_if(song.swipes, [&](const Swipe& s) { return s.guest == guest; });
}

// ["song",done,[[guest,yes,part or -1],...]]
std::string Swipes::ToJson() const {
    std::string out = "[";
    for (const auto& [name, song] : songs_) {
        if (song.swipes.empty() && !song.done) continue;
        out += (out.size() > 1 ? ",[" : "[") + http::JsonString(name) + (song.done ? ",1,[" : ",0,[");
        for (size_t i = 0; i < song.swipes.size(); i++) {
            const Swipe& s = song.swipes[i];
            out += (i ? ",[" : "[") + std::to_string(s.guest) + (s.yes ? ",1," : ",0,") +
                   std::to_string(s.part ? static_cast<int>(*s.part) : -1) + "]";
        }
        out += "]]";
    }
    return out + "]";
}

void Swipes::Read(const json::Value& list) {
    songs_.clear();
    for (const json::Value& v : list.Items()) {
        const auto& row = v.Items();
        if (row.size() != 3 || row[0].Text().empty()) continue;
        Song song;
        song.done = row[1].Number(0) != 0;
        for (const json::Value& s : row[2].Items()) {
            const auto& swipe = s.Items();
            if (swipe.size() != 3) continue;
            Swipe one;
            one.guest = static_cast<int>(std::clamp(swipe[0].Number(0), 0.0, 1e9));
            one.yes = swipe[1].Number(0) != 0;
            const double part = swipe[2].Number(-1);
            if (part >= 0 && part < static_cast<double>(kParts)) one.part = static_cast<Part>(static_cast<int>(part));
            if (one.guest) song.swipes.push_back(one);
        }
        songs_[row[0].Text()] = std::move(song);
    }
}

std::vector<Swipe> ShareParts(const std::vector<Swipe>& yes, uint8_t parts) {
    std::vector<Swipe> out;
    for (Swipe s : yes) {
        if (!s.part) continue;
        for (;;) {
            if (parts & Bit(*s.part)) {
                parts &= static_cast<uint8_t>(~Bit(*s.part));
                out.push_back(s);
                break;
            }
            if (s.part == Part::kVocals) s.part = Part::kHarm2;
            else if (s.part == Part::kHarm2) s.part = Part::kHarm3;
            else break;
        }
    }
    return out;
}

}  // namespace band3::party_queue
