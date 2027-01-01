#include "party_api.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>
#include "src/Net/http_request.h"
#include "src/Net/json.h"

namespace band3::party_queue {

using http::JsonString;

struct CallArgs {
    const json::Value& v;

    std::string Text(std::string_view key) const { return v[key].Text(); }
    int Int(std::string_view key, int fallback = 0) const {
        const double d = v[key].Number(fallback);
        return d >= -1e9 && d <= 1e9 ? static_cast<int>(d) : fallback;
    }
    bool Has(std::string_view key) const { return !v[key].IsNull(); }
    bool Bool(std::string_view key) const { return v[key].Bool(); }
    std::optional<Part> GetPart() const { return PartFromName(Text("part")); }
    std::vector<Part> Parts() const {
        std::vector<Part> out;
        for (const json::Value& p : v["parts"].Items()) {
            const auto part = PartFromName(p.Text());
            if (part && std::ranges::find(out, *part) == out.end()) out.push_back(*part);
        }
        return out;
    }
};

namespace {

constexpr int kMaxMisses = 5;
constexpr auto kMissPause = std::chrono::seconds(30);
constexpr size_t kMaxHosts = 8;
// a phone in a pocket doesn't count towards a vote
constexpr auto kActive = std::chrono::minutes(3);
// nor is a song one for someone who has gone home
constexpr auto kStillHere = std::chrono::minutes(30);
constexpr int kMatchPlayers = 2;
constexpr size_t kMaxDeck = 20;
// how long the game may take to leave a song, or the part select
constexpr auto kEndSong = std::chrono::seconds(25);
constexpr auto kBackOut = std::chrono::seconds(10);
constexpr size_t kMaxMissAddresses = 256;

const char* Bool(bool b) { return b ? "true" : "false"; }

// as long for a wrong PIN as for a nearly right one
bool Same(std::string_view a, std::string_view b) {
    unsigned diff = a.size() == b.size() ? 0 : 1;
    for (size_t i = 0; i < a.size(); i++) {
        diff |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b.empty() ? 0 : b[i % b.size()]);
    }
    return diff == 0;
}

std::string PartsJson(uint8_t parts) {
    std::string out = "[";
    for (size_t i = 0; i < kParts; i++) {
        const Part p = static_cast<Part>(i);
        if (!(parts & Bit(p))) continue;
        if (out.size() > 1) out += ',';
        out += JsonString(PartName(p));
    }
    return out + "]";
}

std::string ScreenJson(const ScreenRules& r) {
    return std::string("\"board\":") + Bool(r.board) + ",\"spot\":" + std::to_string(static_cast<int>(r.spot)) +
           ",\"spot_size\":" + std::to_string(r.size);
}

// those the host page only switches on and off
std::string SwitchesJson(const HostSettings& s) {
    return std::string("\"phones_sing\":") + Bool(s.phones_sing) + ",\"notify\":" + Bool(s.notify) +
           ",\"own_characters\":" + Bool(s.own_characters) + ",\"guest_names\":" + Bool(s.guest_names) +
           ",\"part_picks\":" + Bool(s.part_picks) + ",\"list_mode\":" + Bool(s.list_mode) +
           ",\"drop_played\":" + Bool(s.drop_played) + ",\"skip_playing\":" + Bool(s.skip_playing) +
           ",\"swiping\":" + Bool(s.swiping) + ",\"swipe_only\":" + Bool(s.swipe_only) +
           ",\"match_yes\":" + std::to_string(s.match_yes);
}

std::string Capitalized(std::string_view text) {
    std::string out(text);
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') out[0] = static_cast<char>(out[0] - 'a' + 'A');
    return out;
}

// as the game's screen and notifications have it
std::string PartTitle(Part part) {
    return IsVocals(part) && part != Part::kVocals ? "Harmony" : Capitalized(PartName(part));
}

}  // namespace

void SetParts(CatalogSong& song, const std::vector<std::pair<std::string, int32_t>>& tiers, int32_t vocal_parts) {
    song.song.parts = 0;
    song.tiers.fill(-1);
    const auto set = [&](Part part, int32_t tier) {
        song.song.parts |= Bit(part);
        song.tiers[static_cast<size_t>(part)] = static_cast<int8_t>(std::clamp(tier, 0, 6));
    };
    for (const auto& [name, tier] : tiers) {
        if (name == "guitar") set(Part::kGuitar, tier);
        else if (name == "bass") set(Part::kBass, tier);
        else if (name == "drum") set(Part::kDrums, tier);
        else if (name == "keys") set(Part::kKeys, tier);
        else if (name == "vocals") {
            set(Part::kVocals, tier);
            if (vocal_parts >= 2) set(Part::kHarm2, tier);
            if (vocal_parts >= 3) set(Part::kHarm3, tier);
        }
    }
}

void Party::SetPin(std::string pin) {
    if (pin == pin_) return;
    pin_ = std::move(pin);
    if (!hosts_.empty()) {
        hosts_.clear();
        Touch();
    }
    misses_.clear();
}

void Party::SetCatalog(std::vector<CatalogSong> songs) {
    catalog_ = std::move(songs);
    by_shortname_.clear();
    catalog_version_++;
    // short rows, not objects: thousands of songs go to every phone
    std::string out = "{\"version\":" + std::to_string(catalog_version_) + ",\"parts\":" + PartsJson(kAllParts) +
                      ",\"songs\":[";
    for (size_t i = 0; i < catalog_.size(); i++) {
        const CatalogSong& s = catalog_[i];
        by_shortname_.emplace(s.song.shortname, i);
        if (i) out += ',';
        out += '[' + JsonString(s.song.shortname) + ',' + JsonString(s.song.title) + ',' +
               JsonString(s.song.artist) + ',' + JsonString(s.genre) + ',' + std::to_string(s.year) + ',' +
               std::to_string(s.song.length_ms / 1000) + ",[";
        for (size_t p = 0; p < kParts; p++) out += (p ? "," : "") + std::to_string(s.tiers[p]);
        out += "]]";
    }
    catalog_json_ = std::make_shared<const std::string>(out + "]}");
}

void Party::SetCharacters(std::vector<content::ListedCharacter> characters) {
    characters_ = std::move(characters);
    std::string out = "[";
    for (size_t i = 0; i < characters_.size(); i++) {
        out += (i ? ",[" : "[") + JsonString(characters_[i].name) + ',' + JsonString(characters_[i].title) + ']';
    }
    characters_json_ = std::make_shared<const std::string>(out + "]");
}

bool Party::HasCharacter(std::string_view name) const {
    return std::ranges::find(characters_, name, &content::ListedCharacter::name) != characters_.end();
}

std::string Party::Login(std::string_view pin, const std::string& client, Clock::time_point now, std::string& token) {
    if (pin_.empty()) return "Set a host PIN first in the game's settings, under Other Apps > Party queue";
    if (misses_.size() > kMaxMissAddresses) misses_.clear();
    Misses& m = misses_[client];
    if (m.count >= kMaxMisses) {
        if (now - m.last < kMissPause) return "Too many wrong PINs. Try again in 30 seconds";
        m.count = 0;
    }
    if (!Same(pin, pin_)) {
        m.count++;
        m.last = now;
        return "Wrong PIN";
    }
    misses_.erase(client);
    token = control_.NewToken();
    hosts_.push_back(token);
    if (hosts_.size() > kMaxHosts) hosts_.erase(hosts_.begin());
    // host mode: the menus are the host's from here on
    settings_.lock.lock = true;
    Touch();
    return {};
}

std::vector<int> Party::Waiting() const {
    return settings_.list_mode ? std::vector<int>() : queue_.Order();
}

std::optional<std::vector<std::string>> Party::ListedSongs() const {
    if (!settings_.list_mode) return std::nullopt;
    std::vector<std::string> out;
    out.reserve(list_.Songs().size());
    for (const ListedSong& s : list_.Songs()) out.push_back(s.song.shortname);
    return out;
}

void Party::SetListMode(bool on) {
    if (on == settings_.list_mode) return;
    settings_.list_mode = on;
    // the queue was starting a song, or is to wait its time again
    pilot_.Cancel();
    starting_ = 0;
    queue_screen_.reset();
    auto_since_.reset();
    auto_done_ = auto_running_ = false;
}

std::string Party::StartEntry(int entry, Clock::time_point now) {
    const Entry* e = queue_.Get(entry);
    if (!e) return "That song isn't in the queue any more";
    if (BetweenSongs()) {
        if (const std::string who = PanelsInTheWay(); !who.empty()) return who + " has their menu open. Close it first";
    }
    queue_screen_.reset();
    backing_out_.reset();
    starting_ = entry;
    starts_++;
    auto_done_ = true;
    auto_running_ = false;
    pilot_.Start(e->song.shortname, now);
    return {};
}

std::string Party::Call(std::string_view body, const std::string& client, int64_t unix_now, Clock::time_point now) {
    const auto parsed = json::Parse(body);
    if (!parsed || !parsed->IsObject()) return "{\"ok\":false,\"error\":\"Send the request as JSON\"}";
    const CallArgs args{*parsed};
    const std::string what = args.Text("do");

    Caller caller;
    const std::string host_token = args.Text("host");
    caller.host = !host_token.empty() && std::ranges::any_of(hosts_, [&](const std::string& t) {
        return Same(host_token, t);
    });
    const Guest* me = queue_.ByToken(args.Text("me"));
    if (me) {
        caller.guest = me->id;
        seen_[me->id] = now;
    }
    const bool blocked = me && me->blocked;

    std::string error, extra;
    if (what == "state" || what.empty()) {
        // the state is the answer
    } else if (what == "login") {
        std::string token;
        error = Login(args.Text("pin"), client, now, token);
        if (error.empty()) {
            caller.host = true;
            extra = ",\"token\":" + JsonString(token);
        }
    } else if (what.starts_with("host_")) {
        if (!caller.host) error = "Sign in as the host first";
        else error = HostCall(std::string_view(what).substr(5), args, now, unix_now);
        if (error.empty()) {
            // the game as it's been asked to be, before it next says
            if (what == "host_logout") {
                std::erase(hosts_, host_token);
                caller.host = false;
                Touch();
            }
        }
    } else if (blocked) {
        error = "The host removed you from the queue";
    } else if (what == "join") {
        if (caller.guest) {
            error = queue_.Rename(caller.guest, args.Text("name"));
        } else {
            int id = 0;
            const std::string token = control_.NewToken();
            error = queue_.Join(args.Text("name"), token, client, id);
            if (error.empty()) {
                caller.guest = id;
                seen_[id] = now;
                extra = ",\"token\":" + JsonString(token);
            }
        }
    } else if (!caller.guest) {
        error = "Enter your name first";
    } else {
        if (!shuffled_) {
            shuffled_ = true;
            random_.seed(static_cast<unsigned>(unix_now));
        }
        error = GuestCall(what, args, caller.guest, now, extra);
    }
    return std::string("{\"ok\":") + (error.empty() ? "true" : "false,\"error\":" + JsonString(error)) + extra +
           ",\"state\":" + StateJson(caller, now) + "}";
}

// {"difficulty":{"guitar":"hard"}}, as they'd have it from now on
void Party::SetDifficulties(const CallArgs& args, int guest) {
    const json::Value& chosen = args.v["difficulty"];
    for (size_t i = 0; i < kParts; i++) {
        const Part part = static_cast<Part>(i);
        queue_.SetDifficulty(guest, part, DifficultyFromName(chosen[PartName(part)].Text()));
    }
}

std::string Party::GuestCall(std::string_view what, const CallArgs& args, int guest, Clock::time_point now,
                             std::string& extra) {
    if (what == "deck") {
        extra = DeckJson(args, guest, now);
        return {};
    }
    if (what == "swipe") return SwipeOn(args, guest, now, extra);
    if (what == "unswipe") {
        if (!swipes_.Undo(args.Text("song"), guest)) return "It's too late to undo that one";
        Touch();
        return {};
    }
    if (what == "add" && settings_.swiping && settings_.swipe_only) return "Songs are picked by swiping tonight";
    if (what == "add") {
        const auto it = by_shortname_.find(args.Text("song"));
        if (it == by_shortname_.end()) return "The game doesn't have that song";
        if (settings_.list_mode) {
            if (!queue_.rules.open) return "The host has closed the song list";
            const std::string error = list_.Add(guest, catalog_[it->second].song);
            if (error.empty()) Touch();
            return error;
        }
        SetDifficulties(args, guest);
        return queue_.Add(guest, catalog_[it->second].song, args.Parts(), false);
    }
    if (what == "remove" && settings_.list_mode) {
        const std::string error = list_.Remove(args.Text("song"), guest, false);
        if (error.empty()) Touch();
        return error;
    }
    if (what == "remove") return queue_.Remove(args.Int("entry"), guest, false);
    if (what == "signup" || what == "leave") {
        const auto part = args.GetPart();
        if (!part) return "No such part";
        if (what == "signup") SetDifficulties(args, guest);
        return what == "signup" ? queue_.SignUp(args.Int("entry"), *part, guest, false)
                                : queue_.Leave(args.Int("entry"), *part, guest, false);
    }
    if (what == "character") {
        if (!settings_.own_characters) return "The host turned off choosing characters";
        // empty for another each song
        const std::string name = args.Text("character");
        if (!name.empty() && !HasCharacter(name)) return "The game doesn't have that character";
        queue_.SetCharacter(guest, name);
        return {};
    }
    if (what == "alerts") {
        // empty to turn them off
        net::web_push::Subscription alerts{args.Text("endpoint"), args.Text("p256dh"), args.Text("auth")};
        if (alerts.endpoint.empty()) return queue_.SetAlerts(guest, {}), std::string();
        if (!settings_.notify) return "The host turned off notifications";
        if (!net::web_push::Valid(alerts)) return "This browser's notifications aren't supported";
        queue_.SetAlerts(guest, alerts);
        control_.Alert(alerts, "Notifications are on", "You'll get one like this when your song is up.");
        return {};
    }
    if (what == "not_ready") {
        const int entry = args.Int("entry");
        const Entry* e = queue_.Get(entry);
        if (!e) return "That song is no longer in the queue";
        const Guest* me = queue_.Find(guest);
        if (e->by != guest && std::ranges::none_of(e->slots, [&](const Slot& s) { return s.guest == guest; })) {
            return "Only those playing it or whoever picked it can do that";
        }
        return NotReady(entry, guest, me->name, now);
    }
    if (what == "skip") {
        // the song on their screen, in case it has just changed
        if (args.Int("entry") != Skipping(now).entry) return "That song has gone";
        return VoteToSkip(guest, args.Bool("on"), now);
    }
    if (what == "put_back") return queue_.PutBack(args.Int("entry"), guest, false);
    if (what == "forget_skipped") return queue_.ForgetSkipped(args.Int("entry"), guest, false);
    if (what == "seen_notes") {
        queue_.ClearNotes(guest);
        return {};
    }
    return "Unknown action";
}

std::string Party::HostCall(std::string_view what, const CallArgs& args, Clock::time_point now, int64_t unix_now) {
    const int entry = args.Int("entry");
    if (what == "logout") return {};

    // the song list, in its mode
    if (settings_.list_mode && (what == "add" || what == "remove" || what == "clear")) {
        std::string error;
        if (what == "add") {
            const auto it = by_shortname_.find(args.Text("song"));
            if (it == by_shortname_.end()) return "The game doesn't have that song";
            error = list_.Add(0, catalog_[it->second].song);
        } else if (what == "remove") {
            error = list_.Remove(args.Text("song"), 0, true);
        } else {
            list_.Clear();
        }
        if (error.empty()) Touch();
        return error;
    }

    // the queue
    if (what == "add") {
        const auto it = by_shortname_.find(args.Text("song"));
        if (it == by_shortname_.end()) return "The game doesn't have that song";
        SetDifficulties(args, args.Int("guest"));
        return queue_.Add(args.Int("guest"), catalog_[it->second].song, args.Parts(), true);
    }
    if (what == "move") return queue_.Move(entry, args.Int("to"));
    if (what == "unpin") return queue_.Unpin(entry), std::string();
    if (what == "remove") return queue_.Remove(entry, 0, true);
    if (what == "assign") {
        const auto part = args.GetPart();
        if (!part) return "No such part";
        const int guest = args.Int("guest");
        if (guest) SetDifficulties(args, guest);
        return guest ? queue_.SignUp(entry, *part, guest, true) : queue_.Leave(entry, *part, 0, true);
    }
    if (what == "clear") return queue_.Clear(), std::string();
    if (what == "clear_history") return queue_.ClearHistory(), std::string();
    if (what == "new_party") return list_.Clear(), swipes_.Clear(), queue_.StartOver(), std::string();
    if (what == "play_again") return queue_.PlayAgain(entry);
    if (what == "not_ready") return NotReady(entry, 0, "The host", now);
    if (what == "skip") {
        if (entry != Skipping(now).entry) return "That song has gone";
        return SkipNow(now);
    }
    if (what == "put_back") return queue_.PutBack(entry, 0, true);
    if (what == "forget_skipped") return queue_.ForgetSkipped(entry, 0, true);
    // the host played it without band3 noticing which song it was
    if (what == "mark_played") {
        const std::string error = queue_.Begin(entry, unix_now);
        if (error.empty() && !was_in_song_) queue_.Finish();
        return error;
    }

    // guests
    if (what == "guest_add") {
        int id = 0;
        return queue_.Join(args.Text("name"), {}, {}, id);
    }
    if (what == "guest_rename") return queue_.Rename(args.Int("guest"), args.Text("name"));
    if (what == "guest_block") {
        if (args.Bool("on")) list_.RemoveBy(args.Int("guest")), swipes_.RemoveBy(args.Int("guest"));
        queue_.SetBlocked(args.Int("guest"), args.Bool("on"));
        return {};
    }

    // the rules and the lock, whichever were sent
    if (what == "set") {
        Rules& r = queue_.rules;
        const auto flag = [&](std::string_view key, bool& value) {
            if (args.Has(key)) value = args.Bool(key);
        };
        const auto number = [&](std::string_view key, int& value, int low, int high) {
            if (args.Has(key)) value = std::clamp(args.Int(key, value), low, high);
        };
        flag("open", r.open);
        flag("fair", r.fair);
        flag("repeats", r.repeats);
        number("max_requests", r.max_requests, 0, 99);
        number("max_signups", r.max_signups, 1, 99);
        number("max_players", r.max_players, 1, 4);
        if (args.v["parts"].IsArray()) {
            r.parts = 0;
            for (const Part p : args.Parts()) r.parts |= Bit(p);
        }
        flag("lock", settings_.lock.lock);
        flag("players_pick", settings_.lock.players_pick);
        flag("players_pause", settings_.lock.players_pause);
        flag("players_join", settings_.lock.players_join);
        flag("no_fail", settings_.no_fail);
        flag("keep_playing", settings_.keep_playing);
        flag("auto_next", settings_.auto_next);
        flag("regular_random", settings_.regular_random);
        flag("phones_sing", settings_.phones_sing);
        flag("notify", settings_.notify);
        flag("own_characters", settings_.own_characters);
        flag("guest_names", settings_.guest_names);
        flag("part_picks", settings_.part_picks);
        if (args.Has("list_mode")) SetListMode(args.Bool("list_mode"));
        flag("drop_played", settings_.drop_played);
        flag("skip_playing", settings_.skip_playing);
        flag("swiping", settings_.swiping);
        flag("swipe_only", settings_.swipe_only);
        number("match_yes", settings_.match_yes, 0, 99);
        number("auto_delay", settings_.auto_delay_s, 5, 300);
        number("menu_player", settings_.menu_player, 0, 4);
        flag("board", settings_.screen.board);
        int spot = static_cast<int>(settings_.screen.spot);
        number("spot", spot, 0, kScreenSpots - 1);
        settings_.screen.spot = static_cast<ScreenSpot>(spot);
        number("spot_size", settings_.screen.size, 0, 2);
        queue_.Touch();
        return {};
    }

    // the game
    if (what == "start") {
        int which = entry;
        if (!which) {
            const std::vector<int> order = Waiting();
            if (order.empty()) return "The queue is empty";
            which = order.front();
        } else if (Waiting().empty() || Waiting().front() != which) {
            const std::string error = queue_.Move(which, 0);
            if (!error.empty()) return error;
        }
        if (was_in_song_) return "A song is still playing. This one is up next";
        return StartEntry(which, now);
    }
    if (what == "library") {
        if (was_in_song_) return "A song is still playing";
        auto_done_ = true;
        pilot_.Start({}, now);
        return {};
    }
    if (what == "queue_screen") {
        if (settings_.list_mode) return "There's no queue in song list mode";
        if (!BetweenSongs()) return "Open the song list first";
        queue_screen_ = args.Bool("on");
        menus_used_.reset();
        // the next song starts by itself again, after the whole wait
        if (*queue_screen_) auto_done_ = false;
        auto_since_.reset();
        return {};
    }
    if (what == "stop") {
        auto_done_ = true;
        pilot_.Cancel();
        return {};
    }
    if (what == "press") {
        const auto button = RemoteButton(args.Text("button"));
        if (!button) return "No such button";
        // the host has taken over, and needs to see the menus
        menus_used_ = now;
        auto_done_ = true;
        backing_out_.reset();
        pilot_.Cancel();
        return control_.Press(args.Int("player", settings_.menu_player), *button) ? std::string() : "That player's controller isn't connected";
    }
    // a player's place in the band, wherever the game is
    if (what == "player_join" || what == "player_leave") {
        const int player = args.Int("player");
        if (player < 1 || player > static_cast<int>(Remote::kPlayers)) return "No such player";
        const BandPlace& place = game_.band[static_cast<size_t>(player - 1)].place;
        if (what == "player_leave") {
            if (!place.joined) return "They aren't in the band";
            if (std::ranges::count_if(game_.band, [](const BandMember& m) { return m.place.joined; }) <= 1) {
                return "They're the only one in the band. Have someone else join first";
            }
            control_.Leave(player);
            return {};
        }
        if (place.joined) return "They're already in the band";
        return control_.Press(player, *RemoteButton("start")) ? std::string() : "That player's controller isn't connected";
    }
    if (what == "pause") {
        if (!was_in_song_) return "No song is playing";
        control_.Pause();
        game_.paused = true;  // it will be, once Start has been pressed
        return {};
    }
    if (what == "resume") {
        if (!was_in_song_) return "No song is playing";
        control_.Resume();
        game_.paused = false;
        return {};
    }
    if (what == "volume") {
        game_.volume = std::clamp(args.Int("percent", 100), 0, 100);
        control_.SetVolume(game_.volume);
        return {};
    }
    if (what == "mute") {
        game_.muted = args.Bool("on");
        control_.SetMuted(game_.muted);
        return {};
    }
    if (what == "venue") {
        if (!control_.SetVenue(args.Text("venue"))) return "No such venue";
        game_.venue = args.Text("venue");
        return {};
    }
    if (what == "ambient") {
        const bool on = args.Bool("on");
        if (on && was_in_song_) return "A song is still playing";
        if (!control_.SetAmbient(on)) return "The game is still starting";
        game_.ambient = on;
        return {};
    }
    if (what == "opt_in") {
        game_.opt_in = args.Bool("on");
        control_.SetOptIn(game_.opt_in);
        return {};
    }
    if (what == "announce") {
        const std::string text = Queue::CleanName(args.Text("text"), 160);
        if (text.empty()) return "Enter a message first";
        control_.Announce("From the host", text, {});
        return {};
    }
    return "Unknown action";
}

// ---- putting songs off and skipping them

int Party::ActivePhones(Clock::time_point now) const {
    return static_cast<int>(std::ranges::count_if(queue_.Guests(), [&](const Guest& g) {
        const auto seen = seen_.find(g.id);
        return !g.blocked && seen != seen_.end() && now - seen->second < kActive;
    }));
}

int Party::VoterOnPad(int pad) const {
    const int guest = pad_guests_[static_cast<size_t>(pad)];
    const auto& current = queue_.Current();
    const bool theirs = guest && current &&
                        std::ranges::any_of(current->slots, [&](const Slot& s) { return s.guest == guest; });
    return theirs ? guest : -pad - 1;
}

std::string Party::VoterName(int voter) const {
    const Guest* g = queue_.Find(voter);
    return g ? g->name : "Player " + std::to_string(-voter);
}

std::set<int> Party::Players() const {
    std::set<int> out;
    for (size_t pad = 0; pad < game_.band.size(); pad++) {
        if (game_.band[pad].place.joined) out.insert(VoterOnPad(static_cast<int>(pad)));
    }
    if (queue_.Current()) {
        // such as one singing on their phone
        for (const Slot& s : queue_.Current()->slots) {
            const Guest* g = queue_.Find(s.guest);
            if (g && !g->blocked && !g->token.empty()) out.insert(g->id);
        }
    }
    return out;
}

Party::SkipVote Party::Skipping(Clock::time_point now) const {
    SkipVote out;
    const auto count = [&](const auto& counts) {
        return static_cast<int>(std::ranges::count_if(skip_votes_, counts));
    };
    const auto guest = [](int voter) { return voter > 0; };
    std::string of;
    const std::set<int> players = was_in_song_ ? Players() : std::set<int>();
    if (was_in_song_) {
        out.playing = true;
        out.open = settings_.skip_playing && !ending_;
        if (queue_.Current()) out.entry = queue_.Current()->id;
        out.crowd = std::ranges::none_of(players, guest);
        of = "playing " + game_.shortname;
    } else {
        const std::vector<int> order = Waiting();
        if (order.empty()) return out;
        out.open = out.crowd = true;
        out.entry = order.front();
        of = "next " + std::to_string(out.entry);
    }
    if (out.crowd) out.needed = std::max(2, (ActivePhones(now) + 1) / 2);
    else out.needed = static_cast<int>(players.size()) / 2 + 1;
    if (of != skip_of_) return out;
    if (out.crowd) out.votes = count(guest);
    else out.votes = count([&](int voter) { return players.contains(voter); });
    return out;
}

bool Party::MaySkipSong(const SkipVote& vote, int voter) const {
    return vote.open && (vote.crowd || Players().contains(voter));
}

std::string Party::VoteToSkip(int voter, bool on, Clock::time_point now) {
    SkipVote vote = Skipping(now);
    if (!vote.playing && !vote.entry) return "The queue is empty";
    if (!vote.open) return ending_ ? "The song is already ending" : "The host turned off ending songs";
    if (voter > 0 && !MaySkipSong(vote, voter)) return "Only the people playing can end this song";
    if (!vote.playing && on && queue_.Get(vote.entry)->by == voter) return SkipNow(now);
    const std::string of = vote.playing ? "playing " + game_.shortname : "next " + std::to_string(vote.entry);
    if (of != skip_of_) {
        skip_of_ = of;
        skip_votes_.clear();
    }
    if (on) skip_votes_.insert(voter);
    else skip_votes_.erase(voter);
    Touch();
    vote = Skipping(now);
    bool enough = vote.votes >= vote.needed;
    if (vote.playing && vote.crowd) {
        // the band's own controllers, with no guests on the song
        const auto held = std::ranges::count_if(skip_votes_, [](int v) { return v < 0; });
        const auto band = static_cast<std::ptrdiff_t>(Players().size());
        if (held > band / 2) enough = true;
        else if (voter < 0) vote.votes = static_cast<int>(held), vote.needed = static_cast<int>(band / 2 + 1);
    }
    if (enough) return SkipNow(now);
    if (on && vote.playing) {
        control_.Announce(VoterName(voter) + " wants to end this song",
                          std::to_string(vote.votes) + " of " + std::to_string(vote.needed) +
                              " votes" + (Lock(now).lock ? ". Hold Back for 2 seconds to agree" : ""), {});
    }
    return {};
}

std::string Party::SkipNow(Clock::time_point now) {
    skip_votes_.clear();
    skip_of_.clear();
    Touch();
    if (was_in_song_) {
        if (ending_) return "The song is already ending";
        control_.Announce("Skipped " + game_.title, "Back to the songs", {});
        if (queue_.Current()) queue_.Skip(queue_.Current()->id);
        ending_ = now;
        control_.EndSong();
        return {};
    }
    const std::vector<int> order = Waiting();
    if (order.empty()) return "The queue is empty";
    const std::string title = queue_.Get(order.front())->song.title;
    if (std::string why = CallOff(order.front(), now); !why.empty()) return why;
    queue_.Skip(order.front());
    const Entry* next = order.size() > 1 ? queue_.Get(Waiting().front()) : nullptr;
    control_.Announce("Skipped " + title, next ? "Up next: " + next->song.title : "The queue is empty",
                      next ? Lineup(*next) : std::string());
    return {};
}

std::string Party::CallOff(int entry, Clock::time_point now) {
    if (starting_ == entry && !was_in_song_) {
        const bool choosing = named_screen_ == "part_difficulty_screen";
        if (!pilot_.Busy() && !choosing && named_screen_ != "song_select_screen" &&
            !named_screen_.starts_with("main_hub") && !Autopilot::AfterSong(named_screen_)) {
            return "It's too late: the song is starting";
        }
        // the pilot may have just picked it
        if (pilot_.Busy() || choosing) backing_out_ = now;
        backed_out_.reset();
        pilot_.Cancel();
        starting_ = 0;
    }
    // what's next then starts after the whole wait
    auto_done_ = auto_running_ = false;
    auto_since_.reset();
    return {};
}

std::string Party::NotReady(int entry, int guest, const std::string& who, Clock::time_point now) {
    const std::vector<int> order = Waiting();
    if (order.empty() || order.front() != entry) return "That song isn't next";
    if (std::string why = CallOff(entry, now); !why.empty()) return why;
    if (order.size() < 2) {
        // nothing to play meanwhile: it waits again
        Touch();
        control_.Announce(who + " isn't ready", "Waiting a little longer", {});
        return {};
    }
    const std::string title = queue_.Get(entry)->song.title;
    queue_.Postpone(entry, guest, who);
    const Entry& next = *queue_.Get(Waiting().front());
    control_.Announce("Up next: " + next.song.title, title + " will be later: " + who + " isn't ready", Lineup(next));
    return {};
}

void Party::PadNotReady(int pad, Clock::time_point now) {
    const std::vector<int> order = Waiting();
    if (was_in_song_ || order.empty()) return;
    const Entry& e = *queue_.Get(order.front());
    const int guest = pad_guests_[static_cast<size_t>(pad)];
    const bool theirs = guest && std::ranges::any_of(e.slots, [&](const Slot& s) { return s.guest == guest; });
    NotReady(e.id, theirs ? guest : 0, VoterName(theirs ? guest : -pad - 1), now);
}

void Party::PadSkip(int pad, Clock::time_point now) {
    if (was_in_song_) VoteToSkip(VoterOnPad(pad), true, now);
}

std::string Party::SkipJson(const Caller& caller, Clock::time_point now) const {
    const SkipVote vote = Skipping(now);
    if (!vote.playing && !vote.entry) return "null";
    const Entry* e = queue_.Get(vote.entry);
    return "{\"entry\":" + std::to_string(vote.entry) + ",\"playing\":" + Bool(vote.playing) +
           ",\"votes\":" + std::to_string(vote.votes) + ",\"needed\":" + std::to_string(vote.needed) +
           ",\"mine\":" + Bool(vote.votes && skip_votes_.contains(caller.guest)) +
           ",\"allowed\":" + Bool(caller.guest && MaySkipSong(vote, caller.guest)) +
           ",\"alone\":" + Bool(!vote.playing && caller.guest && e && e->by == caller.guest) +
           ",\"ending\":" + Bool(vote.playing && ending_) + "}";
}

// ---- swiping

std::string Party::ByName(int by) const {
    const Guest* g = queue_.Find(by);
    return g ? g->name : by == kEveryone ? "everyone" : "Host";
}

int Party::YesesNeeded(Clock::time_point now) const {
    if (settings_.match_yes) return settings_.match_yes;
    const int phones = ActivePhones(now);
    return phones <= 2 ? 2 : std::max(3, (phones + 2) / 3);
}

Swipes::Counts Party::StillHere(Clock::time_point now) const {
    return [this, now](int guest) {
        const auto seen = seen_.find(guest);
        const Guest* g = queue_.Find(guest);
        return g && !g->blocked && seen != seen_.end() && now - seen->second < kStillHere;
    };
}

bool Party::Asked(std::string_view shortname) const {
    if (!settings_.list_mode) return queue_.FindSong(shortname) != 0;
    return std::ranges::any_of(list_.Songs(), [&](const ListedSong& s) { return s.song.shortname == shortname; });
}

std::string Party::SwipeOn(const CallArgs& args, int guest, Clock::time_point now, std::string& extra) {
    if (!settings_.swiping) return "The host turned off swiping";
    if (!queue_.rules.open) return settings_.list_mode ? "The host has closed the song list" : "The host has closed the queue";
    const auto it = by_shortname_.find(args.Text("song"));
    if (it == by_shortname_.end()) return "The game doesn't have that song";
    const CatalogSong& song = catalog_[it->second];
    Swipe swipe{guest, args.Text("vote") != "no", std::nullopt};
    if (args.Text("vote") == "play") {
        swipe.part = args.GetPart();
        if (!swipe.part) return "No such part";
        if (!(song.song.parts & queue_.rules.parts & Bit(*swipe.part))) return "That song has no part for you";
        SetDifficulties(args, guest);
    }
    const bool open = swipes_.Set(song.song.shortname, swipe);
    Touch();
    if (!open || Asked(song.song.shortname)) return {};
    // in song list mode, the players are whoever picks it in the game
    if (!swipes_.Match(song.song.shortname, YesesNeeded(now), settings_.list_mode ? 0 : kMatchPlayers, StillHere(now))) return {};
    MakeMatch(song, guest, now);
    if (Asked(song.song.shortname)) extra = ",\"match\":true";
    return {};
}

void Party::MakeMatch(const CatalogSong& song, int last, Clock::time_point now) {
    const std::vector<Swipe> yes = swipes_.Yes(song.song.shortname, StillHere(now));
    int entry = 0;
    const std::string error = settings_.list_mode ? list_.Add(kEveryone, song.song)
                                                  : queue_.Add(kEveryone, song.song, {}, true, &entry);
    // full: the next yes tries again
    if (!error.empty()) return;
    swipes_.SetDone(song.song.shortname);
    std::string lineup;
    if (entry) {
        for (const Swipe& s : ShareParts(yes, song.song.parts & queue_.rules.parts)) {
            // the band may be full
            queue_.SignUp(entry, *s.part, s.guest, false);
        }
        lineup = Lineup(*queue_.Get(entry));
    }
    for (const Swipe& s : yes) {
        if (s.guest == last) continue;
        std::string on;
        for (size_t i = 0; entry && i < kParts; i++) {
            if (queue_.Get(entry)->slots[i].guest == s.guest) on = " You're on " + std::string(PartName(static_cast<Part>(i))) + ".";
        }
        queue_.Tell(s.guest, "It's a match: " + song.song.title + " is " +
                                 (entry ? "in the queue." : "on the song list.") + on);
    }
    control_.Announce("It's a match: " + song.song.title, song.song.artist, lineup);
}

std::string Party::DeckJson(const CallArgs& args, int guest, Clock::time_point now) {
    const size_t count = static_cast<size_t>(std::clamp(args.Int("count", 8), 1, static_cast<int>(kMaxDeck)));
    const auto part = args.GetPart();
    const Swipes::Counts here = StillHere(now);
    std::set<std::string> used;
    for (const json::Value& s : args.v["have"].Items()) used.insert(s.Text());
    for (const int id : Waiting()) used.insert(queue_.Get(id)->song.shortname);
    if (settings_.list_mode) {
        for (const ListedSong& s : list_.Songs()) used.insert(s.song.shortname);
    }
    const auto fits = [&](const std::string& name) {
        return !used.contains(name) && !swipes_.Done(name) && !swipes_.Swiped(name, guest);
    };
    std::vector<std::string> liked, fresh;
    for (std::string& name : swipes_.Liked(guest, here)) {
        if (fits(name) && by_shortname_.contains(name) && liked.size() < count) liked.push_back(std::move(name));
    }
    used.insert(liked.begin(), liked.end());
    // new ones, those with something for them to play first
    const auto add = [&](bool playable) {
        if (catalog_.empty()) return;
        for (size_t tries = 0; tries < 200 && fresh.size() < count; tries++) {
            const CatalogSong& s = catalog_[random_() % catalog_.size()];
            if (playable && part && !(s.song.parts & Bit(*part))) continue;
            if (fits(s.song.shortname)) used.insert(fresh.emplace_back(s.song.shortname));
        }
        // few are left: whichever there are
        const size_t from = random_() % catalog_.size();
        for (size_t i = 0; i < catalog_.size() && fresh.size() < count; i++) {
            const CatalogSong& s = catalog_[(from + i) % catalog_.size()];
            if (playable && part && !(s.song.parts & Bit(*part))) continue;
            if (fits(s.song.shortname)) used.insert(fresh.emplace_back(s.song.shortname));
        }
    };
    add(true);
    add(false);
    // what others like first, and after every two of those a new one
    std::string out = ",\"cards\":[";
    size_t given = 0, l = 0, f = 0;
    while (given < count && (l < liked.size() || f < fresh.size())) {
        const bool is_new = l == liked.size() || (given % 3 == 2 && f < fresh.size());
        const std::string& name = is_new ? fresh[f++] : liked[l++];
        uint8_t covered = 0;
        const std::vector<Swipe> yes = swipes_.Yes(name, here);
        for (const Swipe& s : yes) covered |= s.part ? Bit(*s.part) : 0;
        out += std::string(given++ ? "," : "") + "{\"song\":" + JsonString(name) + ",\"yes\":" + std::to_string(yes.size()) +
               ",\"covered\":" + PartsJson(covered) + "}";
    }
    return out + "]";
}

// ---- following the game

std::string Party::Lineup(const Entry& entry) const {
    std::string out;
    for (size_t i = 0; i < kParts; i++) {
        const Guest* g = queue_.Find(entry.slots[i].guest);
        if (!g) continue;
        if (!out.empty()) out += "   ";
        const Part p = static_cast<Part>(i);
        out += PartTitle(p) + ": " + g->name;
        if (const auto d = DifficultyName(entry.slots[i].difficulty); !d.empty()) out += " (" + Capitalized(d) + ")";
    }
    return out;
}

bool Party::Soon() const {
    constexpr int32_t kSoonMs = 40000;
    // not for a song too short to have a before
    return was_in_song_ && game_.position_ms > kSoonMs / 2 && game_.length_ms > 0 &&
           game_.length_ms - game_.position_ms < kSoonMs;
}

int Party::Up() const {
    if (starting_ && !was_in_song_ && (pilot_.Busy() || game_.screen == "part_difficulty_screen")) {
        return queue_.Get(starting_) ? starting_ : 0;
    }
    if (!Soon() && (was_in_song_ || !results_since_ || !Autopilot::AfterSong(named_screen_))) return 0;
    const std::vector<int> order = Waiting();
    return order.empty() ? 0 : order.front();
}

const Entry* Party::OnStage() const {
    if (queue_.Current()) return &*queue_.Current();
    // back at the song list with it not being started, it was called off
    return pilot_.Busy() || named_screen_ != "song_select_screen" ? queue_.Get(starting_) : nullptr;
}

BandCharacters Party::Characters() const {
    BandCharacters out;
    const Entry* entry = OnStage();
    if (!entry || characters_.empty() || !settings_.own_characters) return out;
    // the lead and the harmonies are one singer on stage: the first of them
    std::array<const Guest*, std::tuple_size_v<BandCharacters>> guests{};
    for (size_t i = 0; i < kParts; i++) {
        const Guest*& guest = guests[std::min(i, guests.size() - 1)];
        if (!guest) guest = queue_.Find(entry->slots[i].guest);
    }
    const auto taken = [&](const std::string& name) { return std::ranges::find(out, name) != out.end(); };
    for (size_t i = 0; i < guests.size(); i++) {
        if (guests[i] && HasCharacter(guests[i]->character) && !taken(guests[i]->character)) {
            out[i] = guests[i]->character;
        }
    }
    // the rest get one of the song's own, the same each time this is asked
    for (size_t i = 0; i < guests.size(); i++) {
        if (!guests[i] || !out[i].empty()) continue;
        const std::string seed = std::to_string(entry->id) + ":" + std::to_string(guests[i]->id);
        size_t at = content::StandInIndex(seed, characters_.size());
        for (size_t tries = 0; tries < characters_.size() && taken(characters_[at].name); tries++) {
            at = (at + 1) % characters_.size();
        }
        if (!taken(characters_[at].name)) out[i] = characters_[at].name;
    }
    return out;
}

BandNames Party::Names() const {
    BandNames names;
    const Entry* entry = OnStage();
    if (!entry || !settings_.guest_names) return names;
    for (size_t i = 0; i < kParts; i++) {
        const Guest* g = queue_.Find(entry->slots[i].guest);
        if (!g) continue;
        // the lead and the harmonies are one player to the game
        std::string& name = names[std::min(i, names.size() - 1)];
        name += (name.empty() ? "" : ", ") + g->name;
    }
    return names;
}

BandPicks Party::Picks() const {
    const Entry* entry = queue_.Get(starting_);
    if (!entry || !settings_.part_picks || was_in_song_ || game_.screen != "part_difficulty_screen") return {};
    return PickParts(*entry, game_.band, pad_guests_);
}

std::optional<int> Party::Singer() const {
    const Entry* entry = queue_.Get(starting_);
    return entry && !was_in_song_ ? VocalsSignUp(*entry) : std::nullopt;
}

void Party::Follow(int64_t unix_now, Clock::time_point now) {
    const bool results = Autopilot::AfterSong(game_.screen);
    if (!game_.screen.empty()) named_screen_ = game_.screen;
    const bool in_song = game_.in_game && !results && game_.screen != "song_select_screen" && !game_.shortname.empty();

    if (in_song && !was_in_song_) {
        const auto& current = queue_.Current();
        // a restart is the same song again; else the one the host started, or
        // the first in the queue with this song, however it was picked
        if (!current || current->song.shortname != game_.shortname) {
            const Entry* started = queue_.Get(starting_);
            const int entry = settings_.list_mode ? 0
                              : started && started->song.shortname == game_.shortname ? starting_
                                                                                       : queue_.FindSong(game_.shortname);
            if (entry) queue_.Begin(entry, unix_now);
            else queue_.Finish();
        }
        // whoever asked for it, it's had its turn
        swipes_.SetDone(game_.shortname);
        starting_ = 0;
        queue_screen_.reset();
        backing_out_.reset();
        ending_.reset();
        pilot_.Cancel();
    }
    // over once the game is back at its song list or the main menu: until
    // then it could be a restart
    if (!in_song && queue_.Current() &&
        (game_.screen == "song_select_screen" || game_.screen.starts_with("main_hub"))) {
        queue_.Finish();
    }

    if (game_.screen != last_screen_) {
        const std::vector<int> order = Waiting();
        const Entry* next = order.empty() ? nullptr : queue_.Get(order.front());
        if (next && game_.screen == "coop_endgame_screen") {
            control_.Announce("Up next: " + next->song.title, next->song.artist, Lineup(*next));
        }
        const Entry* started = queue_.Get(starting_);
        if (started && game_.screen == "part_difficulty_screen") {
            const std::string lineup = Lineup(*started);
            control_.Announce(started->song.title, lineup.empty() ? "Grab an instrument" : lineup,
                              Lock(now).lock ? "Not ready? Hold Red for 2 seconds" : "");
        }
        if (settings_.list_mode && list_.Songs().empty() && game_.screen == "song_select_screen" && !game_.url.empty()) {
            control_.Announce("The song list is empty", "Scan the QR code to add songs", {});
        }
        last_screen_ = game_.screen;
    }
    FollowList(in_song, results);

    if (in_song && queue_.Current()) NotePadGuests(*queue_.Current(), game_.band, pad_guests_);
    if (in_song) results_since_.reset();
    else if (results && !results_since_) results_since_ = now;
    // the game didn't leave it: it can be asked again
    if (ending_ && (game_.screen == "song_select_screen" || (in_song && now - *ending_ > kEndSong))) ending_.reset();
    AutoStart(in_song, results || game_.screen == "song_select_screen" || (ending_ && game_.screen == "main_hub_screen"), now);
    was_in_song_ = in_song;
    if (!Soon()) {
        said_soon_ = false;
    } else if (!said_soon_) {
        said_soon_ = true;
        const std::vector<int> order = Waiting();
        const Entry* next = order.empty() ? nullptr : queue_.Get(order.front());
        const std::string lineup = next ? Lineup(*next) : std::string();
        // while the corner's off: it says the same
        if (!lineup.empty() && settings_.screen.spot == ScreenSpot::kOff) {
            control_.Announce("Get ready: " + next->song.title, lineup, {});
        }
    }
}

void Party::FollowList(bool in_song, bool results) {
    const auto played = [&] {
        if (settings_.list_mode && list_.Played(list_song_, settings_.drop_played)) Touch();
        list_song_.clear();
    };
    if (in_song) {
        // a setlist goes from one to the next
        if (!list_song_.empty() && list_song_ != game_.shortname) played();
        list_song_ = game_.shortname;
    } else if (results) {
        played();
    } else if (game_.screen == "song_select_screen" || game_.screen.starts_with("main_hub")) {
        list_song_.clear();  // left before its end
    }
}

void Party::AutoStart(bool in_song, bool between_songs, Clock::time_point now) {
    if (auto_running_ && !pilot_.Busy()) {
        auto_running_ = false;
        // such as with no controller on yet: again after another wait
        if (pilot_.Failed()) {
            auto_done_ = false;
            auto_since_ = now;
        }
    }
    // a screen has no name on the way to the next
    if (in_song || (!between_songs && !game_.screen.empty())) {
        auto_since_.reset();
        auto_done_ = false;
        return;
    }
    const std::vector<int> order = Waiting();
    // with the queue screen taken down, the menus are being used
    if (order.empty() || queue_screen_ == false) {
        auto_since_.reset();
        return;
    }
    if (!auto_since_) auto_since_ = now;
    if (!settings_.auto_next || auto_done_ || pilot_.Busy() ||
        now - *auto_since_ < std::chrono::seconds(settings_.auto_delay_s) || !PanelsInTheWay().empty()) {
        return;
    }
    StartEntry(order.front(), now);
    auto_running_ = true;
}

void Party::Tick(const GameView& game, Autopilot::Game& pilot, int64_t unix_now, Clock::time_point now) {
    game_ = game;
    Follow(unix_now, now);
    // the song it was starting has gone from the queue
    if (pilot_.Busy() && !pilot_.Song().empty() && !queue_.Get(starting_)) {
        pilot_.Cancel("The song was removed from the queue");
    }
    pilot_.Tick({game_.screen, game_.in_game}, pilot, now);
    if (backing_out_ && now - *backing_out_ > kBackOut) backing_out_.reset();
    if (backing_out_ && !starting_ && game_.screen == "part_difficulty_screen" &&
        (!backed_out_ || now - *backed_out_ > std::chrono::seconds(2))) {
        backed_out_ = now;
        control_.BackOut();
    }
    AlertUp();
}

void Party::AlertUp() {
    if (!settings_.notify) return;
    const Entry* entry = queue_.Get(Up());
    if (!entry || entry->id == alerted_) return;
    alerted_ = entry->id;
    std::vector<int> told;  // someone may be on two parts
    for (const Slot& slot : entry->slots) {
        const Guest* guest = queue_.Find(slot.guest);
        if (!guest || guest->alerts.endpoint.empty() || std::ranges::find(told, guest->id) != told.end()) continue;
        told.push_back(guest->id);
        std::string parts;
        for (size_t i = 0; i < kParts; i++) {
            if (entry->slots[i].guest != guest->id) continue;
            parts += (parts.empty() ? "" : " and ") + PartTitle(static_cast<Part>(i));
        }
        control_.Alert(guest->alerts, "You're up!", parts + " on " + entry->song.title);
    }
}

bool Party::BetweenSongs() const {
    return !was_in_song_ && (named_screen_ == "song_select_screen" || (results_since_ && Autopilot::AfterSong(named_screen_)));
}

std::string Party::PanelsInTheWay() const {
    std::string out;
    for (size_t i = 0; i < game_.band.size(); i++) {
        const BandPlace& place = game_.band[i].place;
        if (!place.known || !place.joined || (settings_.menu_player && settings_.menu_player != static_cast<int>(i) + 1)) continue;
        // someone else can press it (party_band.h's PressingPads)
        if (!place.menu) return {};
        out += (out.empty() ? "Player " : ", player ") + std::to_string(i + 1);
    }
    return out;
}

ScreenKind Party::Showing(Clock::time_point now, bool aside) const {
    const auto seconds = [&](Clock::time_point from) { return std::chrono::duration<double>(now - from).count(); };
    ScreenNow s;
    s.screen = named_screen_;
    s.in_song = was_in_song_;
    s.results = !was_in_song_ && results_since_ && Autopilot::AfterSong(named_screen_);
    s.locked = settings_.lock.lock;
    s.queued = !Waiting().empty();
    s.forced = queue_screen_;
    s.failed = pilot_.Failed();
    if (results_since_) s.results_s = seconds(*results_since_);
    if (aside && menus_used_) s.since_menus_s = seconds(*menus_used_);
    return WhatToShow(s, settings_.screen);
}

LockRules Party::Lock(Clock::time_point now) const {
    LockRules rules = settings_.lock;
    if (Showing(now, false) == ScreenKind::kBoard) {
        rules.lock = rules.queue_screen = true;
    } else if (queue_screen_ == false || (Waiting().empty() && !(was_in_song_ && queue_.Current()))) {
        rules.lock = false;
    }
    return rules;
}

ScreenInfo Party::Screen(Clock::time_point now) const {
    ScreenInfo out;
    out.kind = Showing(now);
    out.spot = settings_.screen.spot;
    out.size = settings_.screen.size;
    if (out.kind == ScreenKind::kNone) return out;
    out.soon = Soon();
    const LockRules lock = Lock(now);
    out.can_join = lock.lock && lock.players_join;
    out.over_scene = named_screen_ == "song_select_screen";
    for (const BandMember& m : game_.band) {
        if (m.slot >= 0 && m.slot < static_cast<int>(out.panel_tops.size())) out.panel_tops[static_cast<size_t>(m.slot)] = m.panel_top;
    }
    constexpr size_t kShown = 6;
    const std::vector<int> order = Waiting();
    if (!order.empty() && !was_in_song_) {
        if (pilot_.Busy() && !pilot_.Song().empty()) {
            out.starts_s = 0;
        } else if (settings_.auto_next && !auto_done_ && auto_since_) {
            const std::chrono::duration<double> left = *auto_since_ + std::chrono::seconds(settings_.auto_delay_s) - now;
            out.starts_s = std::max(0, static_cast<int>(std::ceil(left.count())));
            if (*out.starts_s == 0) out.waiting_for = PanelsInTheWay();
        }
    }
    // as the phones' waits() has it (web/party.js)
    constexpr int kBetweenS = 60, kUnknownS = 210;
    int wait_s = out.starts_s.value_or(0);
    for (size_t n = 0; n < order.size() && n < kShown; n++) {
        const Entry& e = *queue_.Get(order[n]);
        ScreenSong song{e.song.title, e.song.artist, {}, {}};
        for (size_t i = 0; i < kParts; i++) {
            const Part p = static_cast<Part>(i);
            if (const Guest* g = queue_.Find(e.slots[i].guest)) {
                song.players.push_back({PartTitle(p), g->name,
                                        Capitalized(DifficultyName(e.slots[i].difficulty))});
            } else if (p <= Part::kVocals && (e.song.parts & queue_.rules.parts & Bit(p))) {
                song.free += (song.free.empty() ? "" : ", ") + std::string(PartName(p));
            }
        }
        // no room for anyone on what's left
        const auto band = std::ranges::count_if(e.slots.begin(), e.slots.begin() + 4, [](const Slot& x) { return x.guest != 0; }) +
                          (e.slots[4].guest || e.slots[5].guest || e.slots[6].guest ? 1 : 0);
        if (band >= queue_.rules.max_players) song.free.clear();
        song.wait_s = wait_s;
        song.shortname = e.song.shortname;
        if (n == 0 && !was_in_song_) {
            const SkipVote skip = Skipping(now);
            if (skip.votes) {
                song.note = std::to_string(skip.votes) + " of " + std::to_string(skip.needed) + " votes to skip";
            } else if (lock.lock && std::ranges::any_of(game_.band, [](const BandMember& m) { return m.place.joined; })) {
                song.note = "Not ready? Hold Red for 2 seconds";
            }
        }
        wait_s += (e.song.length_ms > 0 ? e.song.length_ms / 1000 : kUnknownS) + kBetweenS;
        out.next.push_back(std::move(song));
    }
    out.more = static_cast<int>(order.size() - out.next.size());
    return out;
}

// ---- the state the pages draw

std::string Party::EntryState(const Entry& e, const Caller& caller, bool playing) const {
    const auto name = [&](int guest) { return ByName(guest); };
    std::string out = "{\"id\":" + std::to_string(e.id) + ",\"song\":" + JsonString(e.song.shortname) +
                      ",\"title\":" + JsonString(e.song.title) + ",\"artist\":" + JsonString(e.song.artist) +
                      ",\"length_ms\":" + std::to_string(e.song.length_ms) + ",\"by\":" + std::to_string(e.by) +
                      ",\"by_name\":" + JsonString(name(e.by)) + ",\"pinned\":" + Bool(queue_.Pinned(e.id)) +
                      ",\"played_at\":" + std::to_string(e.played_at) + ",\"postponed\":" + std::to_string(e.postponed) +
                      ",\"slots\":[";
    bool first = true;
    for (size_t i = 0; i < kParts; i++) {
        const Part p = static_cast<Part>(i);
        const Slot& s = e.slots[i];
        // an instrument there isn't tonight only shows with someone on it
        if (!(e.song.parts & Bit(p)) || (!(queue_.rules.parts & Bit(p)) && !s.guest)) continue;
        if (!first) out += ',';
        first = false;
        out += "{\"part\":" + JsonString(PartName(p));
        if (s.guest) {
            out += ",\"guest\":" + std::to_string(s.guest) + ",\"name\":" + JsonString(name(s.guest));
            if (s.difficulty != kNoDifficulty) out += ",\"difficulty\":" + JsonString(DifficultyName(s.difficulty));
            if (!playing && caller.guest && queue_.Yields(e.id, p, caller.guest)) out += ",\"yields\":true";
        }
        out += "}";
    }
    return out + "]}";
}

std::string Party::StateJson(const Caller& caller, Clock::time_point now) const {
    const Rules& r = queue_.rules;
    std::string out = std::string("{\"host\":") + Bool(caller.host) + ",\"catalog\":" + std::to_string(catalog_version_);
    if (const Guest* me = queue_.Find(caller.guest)) {
        out += ",\"me\":{\"id\":" + std::to_string(me->id) + ",\"name\":" + JsonString(me->name) +
               ",\"character\":" + JsonString(me->character) + ",\"alerts\":" + Bool(!me->alerts.endpoint.empty()) + ",\"blocked\":" + Bool(me->blocked) + ",\"played\":" + std::to_string(me->played) + ",\"notes\":[";
        for (size_t i = 0; i < me->notes.size(); i++) out += (i ? "," : "") + JsonString(me->notes[i]);
        out += "],\"difficulty\":{";
        bool first = true;
        for (size_t i = 0; i < kParts; i++) {
            if (me->difficulty[i] == kNoDifficulty) continue;
            out += (first ? "" : ",") + JsonString(PartName(static_cast<Part>(i))) + ":" +
                   JsonString(DifficultyName(me->difficulty[i]));
            first = false;
        }
        out += "}}";
    } else {
        out += ",\"me\":null";
    }
    out += std::string(",\"rules\":{\"open\":") + Bool(r.open) + ",\"fair\":" + Bool(r.fair) +
           ",\"max_requests\":" + std::to_string(r.max_requests) + ",\"max_signups\":" + std::to_string(r.max_signups) +
           ",\"repeats\":" + Bool(r.repeats) + ",\"max_players\":" + std::to_string(r.max_players) +
           ",\"parts\":" + PartsJson(r.parts) + "}";

    out += ",\"game\":{\"screen\":" + JsonString(game_.screen) + ",\"in_song\":" + Bool(was_in_song_) +
           ",\"paused\":" + Bool(game_.paused) + ",\"song\":" + JsonString(was_in_song_ ? game_.shortname : "") +
           ",\"title\":" + JsonString(was_in_song_ ? game_.title : "") +
           ",\"artist\":" + JsonString(was_in_song_ ? game_.artist : "") +
           ",\"position_ms\":" + std::to_string(was_in_song_ ? game_.position_ms : -1) +
           ",\"length_ms\":" + std::to_string(was_in_song_ ? game_.length_ms : 0) +
           ",\"score\":" + std::to_string(game_.score) + ",\"url\":" + JsonString(game_.url) + "}";

    // without the key, the guests' page doesn't offer notifications
    out += ",\"alert_key\":" + JsonString(settings_.notify ? alert_key_ : "") +
           ",\"phones_sing\":" + Bool(settings_.phones_sing) + ",\"own_characters\":" + Bool(settings_.own_characters) + ",\"up\":" + std::to_string(Up()) + ",\"can_join\":" + Bool(settings_.lock.lock && settings_.lock.players_join);
    out += std::string(",\"swipes\":{\"on\":") + Bool(settings_.swiping) + ",\"only\":" + Bool(settings_.swiping && settings_.swipe_only) +
           ",\"needed\":" + std::to_string(YesesNeeded(now)) + "}";
    out += ",\"current\":" + (queue_.Current() ? EntryState(*queue_.Current(), caller, true) : std::string("null"));
    out += std::string(",\"list_mode\":") + Bool(settings_.list_mode) + ",\"list\":[";
    if (settings_.list_mode) {
        for (const ListedSong& s : list_.Songs()) {
            out += std::string(out.back() == '[' ? "" : ",") + "{\"song\":" + JsonString(s.song.shortname) +
                   ",\"title\":" + JsonString(s.song.title) + ",\"artist\":" + JsonString(s.song.artist) +
                   ",\"by\":" + std::to_string(s.by) + ",\"by_name\":" + JsonString(ByName(s.by)) +
                   ",\"played\":" + Bool(s.played) + "}";
        }
    }
    out += "],\"queue\":[";
    bool first = true;
    for (const int id : Waiting()) {
        if (!first) out += ',';
        first = false;
        out += EntryState(*queue_.Get(id), caller, false);
    }
    out += "],\"skip\":" + SkipJson(caller, now) + ",\"skipped\":[";
    first = true;
    for (const Entry& e : queue_.Skipped()) {
        if (settings_.list_mode || (!caller.host && (!caller.guest || e.by != caller.guest))) continue;
        if (!first) out += ',';
        first = false;
        out += EntryState(e, caller, true);
    }
    out += "],\"history\":[";
    const auto& history = queue_.History();
    const size_t shown = std::min<size_t>(history.size(), caller.host ? Queue::kMaxHistory : 20);
    for (size_t i = 0; i < shown; i++) out += (i ? "," : "") + EntryState(history[i], caller, true);
    out += "]";

    if (caller.host) {
        out += std::string(",\"queue_screen\":") + Bool(Showing(now, false) == ScreenKind::kBoard) + ",\"between_songs\":" + Bool(BetweenSongs()) +
               ",\"locked\":" + Bool(Lock(now).lock) + ",\"ambient\":" + Bool(game_.ambient) +
               ",\"opt_in\":" + Bool(game_.opt_in);
        out += std::string(",\"settings\":{\"lock\":") + Bool(settings_.lock.lock) +
               ",\"players_pick\":" + Bool(settings_.lock.players_pick) +
               ",\"players_pause\":" + Bool(settings_.lock.players_pause) +
               ",\"players_join\":" + Bool(settings_.lock.players_join) + ",\"no_fail\":" + Bool(settings_.no_fail) +
               ",\"keep_playing\":" + Bool(settings_.keep_playing) + ",\"regular_random\":" + Bool(settings_.regular_random) + ",\"auto_next\":" + Bool(settings_.auto_next) +
               ",\"auto_delay\":" + std::to_string(settings_.auto_delay_s) +
               ",\"menu_player\":" + std::to_string(settings_.menu_player) + "," + ScreenJson(settings_.screen) +
               "," + SwitchesJson(settings_) +
               ",\"volume\":" + std::to_string(game_.volume) + ",\"muted\":" + Bool(game_.muted) +
               ",\"venue\":" + JsonString(game_.venue) + ",\"venues\":[";
        for (size_t i = 0; i < game_.venues.size(); i++) out += (i ? "," : "") + JsonString(game_.venues[i]);
        out += "]}";
        out += std::string(",\"pilot\":{\"busy\":") + Bool(pilot_.Busy()) + ",\"failed\":" + Bool(pilot_.Failed()) +
               ",\"entry\":" + std::to_string(pilot_.Busy() ? starting_ : 0) +
               ",\"message\":" + JsonString(pilot_.Message()) + "}";
        out += ",\"controllers\":[";
        for (size_t i = 0; i < game_.controllers.size(); i++) out += std::string(i ? "," : "") + Bool(game_.controllers[i]);
        out += "],\"band\":[";
        for (size_t i = 0; i < game_.band.size(); i++) {
            const BandMember& m = game_.band[i];
            static constexpr std::string_view kControllers[] = {"drums", "guitar", "vocals", "keys", "pro guitar"};
            static constexpr std::string_view kTracks[] = {"drums", "guitar", "bass", "vocals", "keys",
                                                           "pro keys", "pro guitar", "pro guitar", "pro bass", "pro bass"};
            const auto named = [](auto& names, int at) {
                return at >= 0 && at < static_cast<int>(std::size(names)) ? names[at] : std::string_view();
            };
            out += std::string(i ? "," : "") + "{\"connected\":" + Bool(game_.controllers[i]) +
                   ",\"joined\":" + Bool(m.place.joined) + ",\"choosing\":" + Bool(m.place.choosing) +
                   ",\"instrument\":" + JsonString(named(kControllers, m.controller)) +
                   ",\"part\":" + JsonString(named(kTracks, m.track)) + "}";
        }
        out += "],\"guests\":[";
        const auto& guests = queue_.Guests();
        for (size_t i = 0; i < guests.size(); i++) {
            const Guest& g = guests[i];
            // two names from one phone may be one person with two places
            std::string shares;
            for (const Guest& other : guests) {
                if (shares.empty() && other.id != g.id && !g.client.empty() && other.client == g.client) shares = other.name;
            }
            if (i) out += ',';
            out += "{\"id\":" + std::to_string(g.id) + ",\"name\":" + JsonString(g.name) +
                   ",\"played\":" + std::to_string(g.played) + ",\"blocked\":" + Bool(g.blocked) +
                   ",\"phone\":" + Bool(!g.token.empty()) + ",\"shares\":" + JsonString(shares) + "}";
        }
        out += "]";
    }
    return out + "}";
}

// ---- saved between runs

std::string Party::Save() const {
    std::string out = "{\"queue\":" + queue_.ToJson() + ",\"settings\":{\"lock\":" + Bool(settings_.lock.lock) +
                      ",\"players_pick\":" + Bool(settings_.lock.players_pick) +
                      ",\"players_pause\":" + Bool(settings_.lock.players_pause) +
               ",\"players_join\":" + Bool(settings_.lock.players_join) + ",\"no_fail\":" + Bool(settings_.no_fail) +
               ",\"keep_playing\":" + Bool(settings_.keep_playing) + ",\"regular_random\":" + Bool(settings_.regular_random) +
                      ",\"auto_next\":" + Bool(settings_.auto_next) +
                      ",\"auto_delay\":" + std::to_string(settings_.auto_delay_s) +
                      ",\"menu_player\":" + std::to_string(settings_.menu_player) + "," + ScreenJson(settings_.screen) + "," + SwitchesJson(settings_) +
                      "},\"list\":" + list_.ToJson() + ",\"swipes\":" + swipes_.ToJson() + ",\"pin\":" + JsonString(pin_) +
                      ",\"hosts\":[";
    for (size_t i = 0; i < hosts_.size(); i++) out += (i ? "," : "") + JsonString(hosts_[i]);
    return out + "]}";
}

bool Party::Load(std::string_view text, bool same_party) {
    const auto v = json::Parse(text);
    if (!v) return false;
    // the queue's own reader takes text: cut its object out of ours, where
    // Save put it, between the first key and the second
    constexpr std::string_view kFrom = "{\"queue\":";
    const size_t to = text.rfind(",\"settings\":{\"lock\":");
    if (!text.starts_with(kFrom) || to == std::string_view::npos) return false;
    if (!queue_.FromJson(text.substr(kFrom.size(), to - kFrom.size()))) return false;
    const json::Value& s = (*v)["settings"];
    settings_.lock.lock = same_party && s["lock"].Bool();
    settings_.lock.players_pick = s["players_pick"].Bool(true);
    settings_.lock.players_pause = s["players_pause"].Bool();
    settings_.lock.players_join = s["players_join"].Bool(true);
    settings_.no_fail = s["no_fail"].Bool(true);
    settings_.keep_playing = s["keep_playing"].Bool(true);
    settings_.auto_next = s["auto_next"].Bool(true);
    settings_.regular_random = s["regular_random"].Bool(true);
    settings_.phones_sing = s["phones_sing"].Bool(true);
    settings_.notify = s["notify"].Bool(true);
    settings_.own_characters = s["own_characters"].Bool(true);
    settings_.guest_names = s["guest_names"].Bool(true);
    settings_.part_picks = s["part_picks"].Bool(true);
    settings_.list_mode = s["list_mode"].Bool();
    settings_.drop_played = s["drop_played"].Bool();
    settings_.skip_playing = s["skip_playing"].Bool(true);
    settings_.swiping = s["swiping"].Bool(true);
    settings_.swipe_only = s["swipe_only"].Bool();
    settings_.match_yes = std::clamp(static_cast<int>(s["match_yes"].Number(0)), 0, 99);
    settings_.auto_delay_s = std::clamp(static_cast<int>(s["auto_delay"].Number(20)), 5, 300);
    settings_.menu_player = std::clamp(static_cast<int>(s["menu_player"].Number(0)), 0, 4);
    settings_.screen.board = s["board"].Bool(true);
    settings_.screen.spot = static_cast<ScreenSpot>(
        std::clamp(static_cast<int>(s["spot"].Number(1)), 0, kScreenSpots - 1));
    settings_.screen.size = std::clamp(static_cast<int>(s["spot_size"].Number(1)), 0, 2);
    list_.Read((*v)["list"]);
    swipes_.Read((*v)["swipes"]);
    if (!same_party) {
        queue_.StartOver();
        list_.Clear();
        swipes_.Clear();
    }
    pin_ = (*v)["pin"].Text();
    hosts_.clear();
    for (const json::Value& h : (*v)["hosts"].Items()) {
        if (!h.Text().empty() && hosts_.size() < kMaxHosts) hosts_.push_back(h.Text());
    }
    return true;
}

}  // namespace band3::party_queue
