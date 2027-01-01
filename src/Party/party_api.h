#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "autopilot.h"
#include "band_picks.h"
#include "party_band.h"
#include "party_characters.h"
#include "menu_lock.h"
#include "party_queue.h"
#include "party_screen.h"
#include "song_list.h"
#include "swipes.h"
#include "src/Content/character_list.h"

// What the party pages (web/party.html, host.html, board.html) say to band3
// and hear back: JSON in, JSON out. It holds the queue, who the host's phones
// are, and what the host set, and asks the game for things through Control.
// Apart from the game and the sockets, so it can be unit tested and run
// without the game (tools/party_sim). Not thread safe: party.cpp locks it.

namespace band3::party_queue {

struct CallArgs;  // a call's JSON, party_api.cpp's own

// a song the game has, for the pages' search
struct CatalogSong {
    Song song;
    std::string genre;
    int32_t year = 0;
    // each part's difficulty, 0 (Warmup) to 6 (Impossible), -1 without the part;
    // the harmonies have the vocals'
    std::array<int8_t, kParts> tiers{-1, -1, -1, -1, -1, -1, -1};
};
// The parts of `tiers` (as /song_details names them) and vocal_parts
void SetParts(CatalogSong& song, const std::vector<std::pair<std::string, int32_t>>& tiers,
              int32_t vocal_parts);

// what the host set for the game, beside the queue's Rules
struct HostSettings {
    LockRules lock;
    // the next song starts by itself, after this long at the results or the
    // song list with one waiting
    bool auto_next = true;
    int auto_delay_s = 20;
    // whose controller the menus' buttons are pressed as: 1-4, 0 the first connected
    int menu_player = 0;
    ScreenRules screen;
    bool no_fail = true;
    bool keep_playing = true;  // the song goes on while someone joining it chooses
    bool regular_random = true;  // characters nobody chose are regular ones
    bool phones_sing = true;     // guests' phones can be microphones
    bool notify = true;          // and be sent notifications
    bool own_characters = true;  // guests choose who they are on stage
    bool guest_names = true;     // the game shows them in place of the players' own
    bool part_picks = true;      // players get the part and difficulty they signed up for
    // Song list mode (song_list.h). The queue waits, as it was, until it's off
    bool list_mode = false;
    bool drop_played = false;  // songs come off the list once they're played
    bool skip_playing = true;  // the players can end the song playing
    bool swiping = true;       // guests can swipe on songs
    bool swipe_only = false;   // and that's the only way to ask for one
    int match_yes = 0;         // yeses a match takes; 0 goes by how many phones there are
};

// the game as the pages show it
struct GameView {
    std::string screen;
    bool in_game = false;
    bool paused = false;
    std::string shortname, title, artist;  // of the song playing
    int32_t position_ms = -1;
    int32_t length_ms = 0;
    int64_t score = 0;
    std::array<bool, Remote::kPlayers> controllers{};
    std::array<BandMember, Remote::kPlayers> band{};
    int volume = 100;
    bool muted = false;
    std::string venue;
    std::vector<std::string> venues;  // the choices
    std::string url;  // where a phone opens the guests' page; empty when none can
    bool ambient = false;  // src/Ambient/ambient.h's
    bool opt_in = false;   // src/Hooks/opt_in.h's
};

class Party {
public:
    using Clock = std::chrono::steady_clock;

    // What the host asks of the game. All return at once.
    class Control {
    public:
        virtual ~Control() = default;
        // `player` 1-4 or 0 for the first connected; false without one
        virtual bool Press(int player, uint16_t buttons) = 0;
        // takes a player (1-4) out of the game's band
        virtual void Leave(int player) = 0;
        // ends the song playing, and back to the song list
        virtual void EndSong() = 0;
        // from choosing parts to the song list; nothing anywhere else
        virtual void BackOut() = 0;
        virtual void Pause() = 0;
        virtual void Resume() = 0;
        virtual void SetVolume(int percent) = 0;
        virtual void SetMuted(bool muted) = 0;
        // false for a venue that isn't one of the choices
        virtual bool SetVenue(const std::string& venue) = 0;
        // ambient mode; false when it can't come on here
        virtual bool SetAmbient(bool on) = 0;
        // opt-in players, which is a setting of band3's
        virtual void SetOptIn(bool on) = 0;
        // 128 random bits as hex
        virtual std::string NewToken() = 0;
        // a banner on the game's screen
        // a notification on a guest's phone, sent while the queue goes on
        virtual void Alert(const net::web_push::Subscription& to, const std::string& title, const std::string& body) = 0;
        virtual void Announce(const std::string& title, const std::string& line, const std::string& detail) = 0;
    };

    explicit Party(Control& control) : control_(control) {}

    // The host's PIN (party_host_pin). A changed one signs every host out.
    // Empty, nobody can be the host.
    void SetPin(std::string pin);
    void SetCatalog(std::vector<CatalogSong> songs);
    bool HasCatalog() const { return !catalog_.empty(); }
    // GET /party/songs, made once for each catalog
    std::shared_ptr<const std::string> CatalogJson() const { return catalog_json_; }
    // The public key phones' browsers are given to take notifications from
    // (web_push.h), base64url; empty, none can be sent.
    void SetAlertKey(std::string key) { alert_key_ = std::move(key); }
    void ForgetAlerts(std::string_view endpoint) { queue_.ForgetAlerts(endpoint); }
    // the characters guests can be
    void SetCharacters(std::vector<content::ListedCharacter> characters);
    // GET /party/characters, made once for each list
    std::shared_ptr<const std::string> CharactersJson() const { return characters_json_; }
    // the guests on the song playing, or the one being started
    BandNames Names() const;
    // and who they are on stage
    BandCharacters Characters() const;
    // what the players choosing parts for the song being started signed up for
    BandPicks Picks() const;
    // VocalsSignUp for the song being started
    std::optional<int> Singer() const;
    // the only songs for the game's song list, by shortname; nullopt for all
    std::optional<std::vector<std::string>> ListedSongs() const;
    // how many songs have been started from the queue
    int Starts() const { return starts_; }

    // POST /party/api: `body` as sent, from the address `client`. Always JSON:
    // {"ok":true,...} or {"ok":false,"error":"..."}, and the state either way.
    std::string Call(std::string_view body, const std::string& client, int64_t unix_now, Clock::time_point now);

    // Often, with the game as it is: follows which song plays, runs the
    // autopilot, starts the next song when it's set to
    void Tick(const GameView& game, Autopilot::Game& pilot, int64_t unix_now, Clock::time_point now);

    // A player held the button on controller `pad` (0-3) that says they aren't
    // ready for the next song, or that they'd end the one playing
    void PadNotReady(int pad, Clock::time_point now);
    void PadSkip(int pad, Clock::time_point now);

    // what the game's screen shows of it (the address and Wi-Fi are the caller's)
    ScreenInfo Screen(Clock::time_point now) const;

    // What the instruments may press. The queue screen locks the menus, also
    // while it's aside for the host's remote. The host's own lock holds while
    // the queue has a song, or is playing one: with none, the menus are how
    // anyone plays. Neither does with the queue screen taken down by the host.
    LockRules Lock(Clock::time_point now) const;

    const HostSettings& Settings() const { return settings_; }
    const Queue& TheQueue() const { return queue_; }
    const Autopilot& ThePilot() const { return pilot_; }

    // changes whenever something to save has
    uint64_t Revision() const { return queue_.Revision() + revision_; }
    std::string Save() const;
    // `same_party` false keeps what the host set, and starts over otherwise
    bool Load(std::string_view text, bool same_party);

private:
    struct Caller {
        int guest = 0;
        bool host = false;
    };
    std::string HostCall(std::string_view what, const CallArgs& args, Clock::time_point now, int64_t unix_now);
    // `extra`: more of the reply's JSON
    std::string GuestCall(std::string_view what, const CallArgs& args, int guest, Clock::time_point now, std::string& extra);
    std::string Login(std::string_view pin, const std::string& client, Clock::time_point now, std::string& token);
    std::string StateJson(const Caller& caller, Clock::time_point now) const;
    std::string EntryState(const Entry& entry, const Caller& caller, bool playing) const;
    std::string StartEntry(int entry, Clock::time_point now);
    // ---- putting songs off and skipping them

    // The vote to skip: the song playing, by its players, or the next before it
    // starts, by half the phones. With no guest on the song playing, the phones
    // can end it too.
    struct SkipVote {
        bool open = false;
        bool playing = false;
        bool crowd = false;  // it's the phones'
        int entry = 0;       // 0 for a song that isn't the queue's
        int votes = 0, needed = 0;
    };
    SkipVote Skipping(Clock::time_point now) const;
    bool MaySkipSong(const SkipVote& vote, int voter) const;
    // who plays this song: guests by id, and controllers without one as -1 to -4
    std::set<int> Players() const;
    int VoterOnPad(int pad) const;
    std::string VoterName(int voter) const;
    // guests whose phone has had the page open these last minutes
    int ActivePhones(Clock::time_point now) const;
    std::string VoteToSkip(int voter, bool on, Clock::time_point now);
    std::string SkipNow(Clock::time_point now);
    std::string NotReady(int entry, int guest, const std::string& who, Clock::time_point now);
    // an entry the game is on its way to, but not yet loading, doesn't start
    std::string CallOff(int entry, Clock::time_point now);
    std::string SkipJson(const Caller& caller, Clock::time_point now) const;

    // ---- swiping (swipes.h)
    std::string SwipeOn(const CallArgs& args, int guest, Clock::time_point now, std::string& extra);
    // songs for a guest to swipe on next, without those in `have`
    std::string DeckJson(const CallArgs& args, int guest, Clock::time_point now);
    int YesesNeeded(Clock::time_point now) const;
    // a guest who's still at the party, by their phone
    Swipes::Counts StillHere(Clock::time_point now) const;
    void MakeMatch(const CatalogSong& song, int last, Clock::time_point now);
    // it's waiting, or on the list
    bool Asked(std::string_view shortname) const;
    std::string ByName(int by) const;

    // the song playing or being started; null for none
    const Entry* OnStage() const;
    // tells the phones of those on it that their song is up, once
    void AlertUp();
    bool HasCharacter(std::string_view name) const;
    void SetDifficulties(const CallArgs& args, int guest);
    // `aside` false: as if the host weren't using the remote
    ScreenKind Showing(Clock::time_point now, bool aside = true) const;
    // where the queue screen can be: the song list and the results
    bool BetweenSongs() const;
    // the players whose open panels would take the button that starts a song
    std::string PanelsInTheWay() const;
    // the song playing is nearly over
    bool Soon() const;
    // the queue's entries in the order they'll play; none in song list mode
    std::vector<int> Waiting() const;
    void SetListMode(bool on);
    // marks the list's songs as they're played
    void FollowList(bool in_song, bool results);
    // the entry whose players should be at their instruments; 0 for none
    int Up() const;
    void Follow(int64_t unix_now, Clock::time_point now);
    // starts the next song by itself; `between_songs` at the results or the song list
    void AutoStart(bool in_song, bool between_songs, Clock::time_point now);
    std::string Lineup(const Entry& entry) const;
    void Touch() { revision_++; }

    Control& control_;
    Queue queue_;
    SongList list_;
    Swipes swipes_;
    std::minstd_rand random_;
    bool shuffled_ = false;  // random_ has been seeded
    std::string list_song_;  // the one playing, whoever's it is
    HostSettings settings_;
    Autopilot pilot_;
    GameView game_;
    std::string pin_;
    std::vector<std::string> hosts_;  // tokens of the phones signed in as the host
    std::vector<CatalogSong> catalog_;
    std::unordered_map<std::string, size_t> by_shortname_;
    std::shared_ptr<const std::string> catalog_json_ = std::make_shared<const std::string>("{\"version\":0,\"songs\":[]}");
    int catalog_version_ = 0;
    std::string alert_key_;
    int alerted_ = 0;  // the entry whose guests have been told it's up
    std::vector<content::ListedCharacter> characters_;
    std::shared_ptr<const std::string> characters_json_ = std::make_shared<const std::string>("[]");
    uint64_t revision_ = 1;

    struct Misses {
        int count = 0;
        Clock::time_point last{};
    };
    std::map<std::string, Misses> misses_;  // wrong PINs by address

    int starting_ = 0;  // the entry the autopilot is starting, or last did
    int starts_ = 0;
    PadGuests pad_guests_{};
    bool was_in_song_ = false;
    std::string last_screen_;
    std::string named_screen_;  // the last with a name: there's none between two
    std::optional<Clock::time_point> menus_used_;  // by the host's remote
    std::optional<bool> queue_screen_;  // the host put it up or took it down, until the next song
    std::optional<Clock::time_point> results_since_;
    bool said_soon_ = false;  // the next players have been told, this song
    std::optional<Clock::time_point> auto_since_;  // a song has been waiting to start
    bool auto_done_ = false;     // its automatic start was made or called off
    bool auto_running_ = false;  // the autopilot is on one
    std::unordered_map<int, Clock::time_point> seen_;  // guests' phones
    std::set<int> skip_votes_;  // voters, as Players() has them
    std::string skip_of_;       // the song they're about
    // the song was ended, and the game is leaving it: the next can start from
    // the main menu, where that may lead
    std::optional<Clock::time_point> ending_;
    // the song being started was called off: back out of choosing its parts
    std::optional<Clock::time_point> backing_out_, backed_out_;
};

}  // namespace band3::party_queue
