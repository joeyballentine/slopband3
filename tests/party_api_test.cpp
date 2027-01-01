// Checks what the party pages can ask of band3 (src/Party/party_api.cpp): who
// may do what, the PIN, and that the queue follows the game.

#include <doctest/doctest.h>
#include <string>
#include <vector>
#include "src/Net/json.h"
#include "src/Party/party_api.h"

using namespace band3;
using namespace band3::party_queue;

namespace {

struct Pretend : Party::Control, Autopilot::Game {
    std::vector<uint16_t> pressed;
    std::vector<std::string> banners;
    int tokens = 0, paused = 0, resumed = 0, volume = -1, greens = 0;
    bool Press(int player, uint16_t b) override { return player < 3 && (pressed.push_back(b), true); }
    std::vector<int> left;
    void Leave(int player) override { left.push_back(player); }
    int ended = 0, backed_out = 0;
    void EndSong() override { ended++; }
    void BackOut() override { backed_out++; }
    void Pause() override { paused++; }
    void Resume() override { resumed++; }
    void SetVolume(int p) override { volume = p; }
    void SetMuted(bool) override {}
    bool SetVenue(const std::string& v) override { return v == "Arena"; }
    bool ambient = false, booted = true;
    bool SetAmbient(bool on) override { return booted && (ambient = on, true); }
    bool opt_in = false;
    void SetOptIn(bool on) override { opt_in = on; }
    std::string NewToken() override { return "token" + std::to_string(++tokens); }
    std::vector<std::string> alerts;
    void Alert(const net::web_push::Subscription& to, const std::string& a, const std::string& b) override {
        alerts.push_back(to.endpoint + "|" + a + "|" + b);
    }
    void Announce(const std::string& a, const std::string& b, const std::string& c) override {
        banners.push_back(a + "|" + b + "|" + c);
    }
    Select SelectSong(const std::string&) override { return Select::kHighlighted; }
    int opened = 0;
    void OpenLibrary() override { opened++; }
    bool controller = true;
    bool PressGreen() override { return controller && ++greens; }
};

CatalogSong Make(const std::string& name) {
    CatalogSong s;
    s.song = {name, "The " + name, "Artist", 200000, 0};
    SetParts(s, {{"guitar", 2}, {"bass", 1}, {"drum", 9}, {"vocals", 3}, {"band", 2}}, 2);
    return s;
}

struct Rig {
    Pretend game;
    Party party{game};
    Party::Clock::time_point now{std::chrono::hours(1)};
    GameView view;
    std::string host;
    Rig() {
        party.SetPin("4321");
        party.SetCatalog({Make("one"), Make("two"), Make("three"), Make("four")});
        view.screen = "song_select_screen";
    }
    json::Value Raw(const std::string& body, const std::string& client = "10.0.0.2") {
        const std::string reply = party.Call(body, client, 1000, now);
        auto v = json::Parse(reply);
        REQUIRE_MESSAGE(v, reply);
        return *v;
    }
    std::string Join(const std::string& name) {
        const auto v = Raw("{\"do\":\"join\",\"name\":\"" + name + "\"}");
        CHECK(v["ok"].Bool());
        return v["token"].Text();
    }
    void Login() { host = Raw("{\"do\":\"login\",\"pin\":\"4321\"}")["token"].Text(); }
    json::Value Host(const std::string& what, const std::string& more = "") {
        return Raw("{\"do\":\"host_" + what + "\",\"host\":\"" + host + "\"" + more + "}");
    }
    json::Value Guest(const std::string& me, const std::string& what, const std::string& more = "") {
        return Raw("{\"do\":\"" + what + "\",\"me\":\"" + me + "\"" + more + "}");
    }
    void Tick(int ms = 100) {
        for (int t = 0; t < ms; t += 100) {
            party.Tick(view, game, 1000, now);
            now += std::chrono::milliseconds(100);
        }
    }
    void Play(const std::string& song) {
        view.screen = "game_screen";
        view.in_game = true;
        view.shortname = song;
        Tick();
    }
    void Go(const std::string& screen, bool in_game = false) {
        view.screen = screen;
        view.in_game = in_game;
        if (!in_game) view.shortname.clear();
        Tick();
    }
};

}  // namespace

TEST_CASE("The songs' parts") {
    const CatalogSong s = Make("x");
    CHECK(s.tiers[0] == 2);
    CHECK(s.tiers[2] == 6);  // no more than Impossible
    CHECK(s.tiers[3] == -1);
    CHECK(s.tiers[5] == 3);
    CHECK(s.tiers[6] == -1);  // two vocal parts, no third
    Rig r;
    const auto v = json::Parse(*r.party.CatalogJson());
    REQUIRE(v);
    CHECK((*v)["songs"].Items().size() == 4);
}

TEST_CASE("A guest asks for a song and signs up") {
    Rig r;
    CHECK_FALSE(r.Raw("{\"do\":\"add\",\"song\":\"one\"}")["ok"].Bool());
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo");
    auto v = r.Guest(ann, "add", ",\"song\":\"one\",\"parts\":[\"guitar\"]");
    CHECK(v["ok"].Bool());
    const auto& entry = v["state"]["queue"].Items()[0];
    CHECK(entry["by_name"].Text() == "Ann");
    CHECK(entry["slots"].Items()[0]["name"].Text() == "Ann");
    CHECK_FALSE(r.Guest(ann, "add", ",\"song\":\"nope\"")["ok"].Bool());
    const std::string id = ",\"entry\":" + std::to_string(static_cast<int>(entry["id"].Number(0)));
    CHECK_FALSE(r.Guest(bo, "signup", id + ",\"part\":\"guitar\"")["ok"].Bool());
    CHECK(r.Guest(bo, "signup", id + ",\"part\":\"drums\"")["ok"].Bool());
    CHECK_FALSE(r.Guest(bo, "remove", id)["ok"].Bool());
    CHECK(r.Guest(bo, "leave", id + ",\"part\":\"drums\"")["ok"].Bool());
    // joining again is a new name, not a new guest
    CHECK(r.Guest(bo, "join", ",\"name\":\"Bob\"")["state"]["me"]["name"].Text() == "Bob");
    // another's secrets aren't in the state
    const std::string state = r.party.Call("{\"do\":\"state\",\"me\":\"" + bo + "\"}", "", 0, r.now);
    CHECK(state.find(ann) == std::string::npos);
    CHECK(state.find("settings") == std::string::npos);
    CHECK(state.find("4321") == std::string::npos);
}

TEST_CASE("Only the host does the host's things") {
    Rig r;
    const std::string ann = r.Join("Ann");
    for (const char* what : {"set", "clear", "press", "pause", "start", "guest_block", "volume", "announce"}) {
        CHECK_FALSE(r.Guest(ann, std::string("host_") + what, ",\"host\":\"" + ann + "\"")["ok"].Bool());
    }
    CHECK_FALSE(r.Raw("{\"do\":\"host_clear\",\"host\":\"\"}")["ok"].Bool());
    r.Login();
    CHECK(r.party.Settings().lock.lock);  // host mode
    CHECK(r.Host("set", ",\"lock\":false,\"max_requests\":2,\"parts\":[\"guitar\",\"drums\"]")["ok"].Bool());
    CHECK_FALSE(r.party.Settings().lock.lock);
    CHECK(r.party.TheQueue().rules.max_requests == 2);
    CHECK(r.party.TheQueue().rules.parts == (Bit(Part::kGuitar) | Bit(Part::kDrums)));
    CHECK(r.Host("press", ",\"button\":\"green\"")["ok"].Bool());
    CHECK(r.game.pressed.size() == 1);
    CHECK_FALSE(r.Host("press", ",\"button\":\"green\",\"player\":4")["ok"].Bool());
    CHECK_FALSE(r.Host("press", ",\"button\":\"guide\"")["ok"].Bool());
    CHECK(r.Host("volume", ",\"percent\":500")["ok"].Bool());
    CHECK(r.game.volume == 100);
    CHECK_FALSE(r.Host("venue", ",\"venue\":\"Moon\"")["ok"].Bool());
    CHECK(r.Host("ambient", ",\"on\":true")["state"]["ambient"].Bool());
    CHECK(r.game.ambient);
    CHECK_FALSE(r.Host("ambient", ",\"on\":false")["state"]["ambient"].Bool());
    CHECK_FALSE(r.game.ambient);
    CHECK(r.Host("opt_in", ",\"on\":true")["state"]["opt_in"].Bool());
    CHECK(r.game.opt_in);
    r.game.booted = false;
    CHECK_FALSE(r.Host("ambient", ",\"on\":true")["ok"].Bool());
    // a new PIN signs them out
    r.party.SetPin("9");
    CHECK_FALSE(r.Host("clear")["ok"].Bool());
}

TEST_CASE("Guessing the PIN takes a while") {
    Rig r;
    for (int i = 0; i < 5; i++) CHECK_FALSE(r.Raw("{\"do\":\"login\",\"pin\":\"1\"}", "a")["ok"].Bool());
    CHECK_FALSE(r.Raw("{\"do\":\"login\",\"pin\":\"4321\"}", "a")["ok"].Bool());
    CHECK(r.Raw("{\"do\":\"login\",\"pin\":\"4321\"}", "b")["ok"].Bool());
    r.now += std::chrono::seconds(31);
    CHECK(r.Raw("{\"do\":\"login\",\"pin\":\"4321\"}", "a")["ok"].Bool());
    r.party.SetPin("");
    CHECK_FALSE(r.Raw("{\"do\":\"login\",\"pin\":\"\"}", "c")["ok"].Bool());
}

TEST_CASE("The queue follows the game") {
    Rig r;
    const std::string ann = r.Join("Ann");
    CHECK(r.Guest(ann, "add", ",\"song\":\"one\",\"parts\":[\"guitar\"]")["ok"].Bool());
    CHECK(r.Guest(ann, "add", ",\"song\":\"two\"")["ok"].Bool());
    r.Go("song_select_screen");
    r.Play("two");  // picked by hand
    REQUIRE(r.party.TheQueue().Current());
    CHECK(r.party.TheQueue().Current()->song.shortname == "two");
    CHECK(r.party.TheQueue().Size() == 1);
    r.Go("coop_endgame_screen", true);
    CHECK(r.party.TheQueue().Current());
    CHECK(r.game.banners.back() == "Up next: The one|Artist|Guitar: Ann");
    // a restart from the results is the same song
    r.Play("two");
    CHECK(r.party.TheQueue().Current()->song.shortname == "two");
    r.Go("coop_endgame_screen", true);
    r.Go("song_select_screen");
    CHECK_FALSE(r.party.TheQueue().Current());
    CHECK(r.party.TheQueue().History().size() == 1);
    // a song nobody asked for leaves the queue as it is
    r.Play("four");
    CHECK_FALSE(r.party.TheQueue().Current());
    CHECK(r.party.TheQueue().Size() == 1);
}

TEST_CASE("The host starts the next song, and it can start by itself") {
    Rig r;
    r.Login();
    CHECK_FALSE(r.Host("start")["ok"].Bool());  // nothing to start
    const std::string ann = r.Join("Ann");
    for (const char* s : {"one", "two"}) CHECK(r.Guest(ann, "add", std::string(",\"song\":\"") + s + "\"")["ok"].Bool());
    r.Tick();
    CHECK(r.Host("start")["state"]["pilot"]["busy"].Bool());
    r.Tick(3000);
    CHECK(r.game.greens == 1);
    r.Go("part_difficulty_screen");
    CHECK_FALSE(r.party.ThePilot().Busy());
    r.Play("one");
    CHECK_FALSE(r.Host("start")["ok"].Bool());  // one's playing
    CHECK(r.Host("set", ",\"auto_next\":true,\"auto_delay\":10")["ok"].Bool());
    r.Go("coop_endgame_screen", true);
    r.Tick(5000);
    CHECK_FALSE(r.party.ThePilot().Busy());
    r.Tick(6000);
    CHECK(r.party.ThePilot().Busy());
    // the host's remote takes over
    CHECK(r.Host("press", ",\"button\":\"red\"")["ok"].Bool());
    CHECK_FALSE(r.party.ThePilot().Busy());
    r.Tick(30000);
    CHECK_FALSE(r.party.ThePilot().Busy());
}

TEST_CASE("The first song starts by itself from the song list, with no host") {
    Rig r;
    r.Tick(60000);
    CHECK(r.game.greens == 0);  // nothing asked for
    CHECK(r.Guest(r.Join("Ann"), "add", ",\"song\":\"one\"")["ok"].Bool());
    // time for others to sign up, from when it was asked for
    r.Tick(19000);
    CHECK_FALSE(r.party.ThePilot().Busy());
    r.Tick(5000);
    CHECK(r.game.greens == 1);
    r.Go("part_difficulty_screen");
    r.Tick(60000);
    CHECK(r.game.greens == 1);  // the players are choosing
    r.Play("one");
    REQUIRE(r.party.TheQueue().Current());
    CHECK(r.party.TheQueue().Current()->song.shortname == "one");
}

TEST_CASE("A song starts by itself only between songs, and only when it's on") {
    Rig r;
    r.Login();
    CHECK(r.Guest(r.Join("Ann"), "add", ",\"song\":\"one\"")["ok"].Bool());
    r.Go("main_hub_screen");
    r.Tick(60000);
    CHECK(r.game.greens == 0);
    CHECK(r.game.opened == 0);
    CHECK_FALSE(r.party.ThePilot().Failed());
    CHECK(r.Host("set", ",\"auto_next\":false")["ok"].Bool());
    r.Go("song_select_screen");
    r.Tick(60000);
    CHECK(r.game.greens == 0);
    // the remote on the way there doesn't call it off
    r.Go("main_hub_screen");
    CHECK(r.Host("set", ",\"auto_next\":true")["ok"].Bool());
    CHECK(r.Host("press", ",\"button\":\"green\"")["ok"].Bool());
    r.Tick();
    r.Go("song_select_screen");
    r.Tick(24000);
    CHECK(r.game.greens == 1);
}

TEST_CASE("An automatic start that fails is tried again") {
    Rig r;
    r.game.controller = false;
    CHECK(r.Guest(r.Join("Ann"), "add", ",\"song\":\"one\"")["ok"].Bool());
    r.Tick(24000);
    CHECK(r.party.ThePilot().Failed());
    r.game.controller = true;
    r.Tick(24000);
    CHECK(r.game.greens == 1);
}

TEST_CASE("What the game's own screen shows") {
    Rig r;
    r.Go("song_select_screen");
    const auto kind = [&] { return r.party.Screen(r.now).kind; };
    CHECK(kind() == ScreenKind::kNone);  // nobody's using the queue
    const std::string ann = r.Join("Ann");
    CHECK(r.Guest(ann, "add", ",\"song\":\"one\",\"parts\":[\"guitar\",\"vocals\"]")["ok"].Bool());
    CHECK(kind() == ScreenKind::kBoard);
    r.Login();
    CHECK(kind() == ScreenKind::kBoard);
    const ScreenInfo info = r.party.Screen(r.now);
    REQUIRE(info.next.size() == 1);
    CHECK(info.next[0].players.size() == 2);
    CHECK(info.next[0].players[0].part == "Guitar");
    CHECK(info.next[0].free == "bass, drums");
    // out of the host's way
    CHECK(r.Host("press", ",\"button\":\"down\"")["ok"].Bool());
    CHECK(kind() == ScreenKind::kNone);
    r.Tick(13000);
    CHECK(kind() == ScreenKind::kBoard);
    r.Go("");  // between two screens
    CHECK(kind() == ScreenKind::kBoard);
    r.Go("part_difficulty_screen");
    CHECK(kind() == ScreenKind::kNone);
    r.Play("one");
    CHECK(kind() == ScreenKind::kCorner);
    CHECK(r.Guest(ann, "add", ",\"song\":\"two\"")["ok"].Bool());
    r.Go("coop_endgame_screen", true);
    CHECK(kind() == ScreenKind::kNone);  // the scores first
    r.Tick(13000);
    CHECK(kind() == ScreenKind::kBoard);
    CHECK(r.Host("set", ",\"board\":false,\"spot\":0,\"spot_size\":2")["ok"].Bool());
    CHECK(kind() == ScreenKind::kNone);
    Rig back;
    CHECK(back.party.Load(r.party.Save(), false));
    CHECK_FALSE(back.party.Settings().screen.board);
    CHECK(back.party.Settings().screen.spot == ScreenSpot::kOff);
    CHECK(back.party.Settings().screen.size == 2);
}

TEST_CASE("The song being started taken out of the queue") {
    Rig r;
    r.Login();
    const std::string ann = r.Join("Ann");
    CHECK(r.Guest(ann, "add", ",\"song\":\"one\"")["ok"].Bool());
    r.Tick();
    CHECK(r.Host("start")["ok"].Bool());
    CHECK(r.Host("clear")["ok"].Bool());
    r.Tick(5000);
    CHECK(r.game.greens == 0);
}

TEST_CASE("Kept over a restart") {
    Rig r;
    r.Login();
    const std::string ann = r.Join("Ann");
    CHECK(r.Guest(ann, "add", ",\"song\":\"one\",\"parts\":[\"guitar\"]")["ok"].Bool());
    CHECK(r.Host("set", ",\"auto_next\":false,\"regular_random\":false,\"menu_player\":2,\"max_requests\":5")["ok"].Bool());
    const std::string saved = r.party.Save();

    Rig back;
    CHECK(back.party.Load(saved, true));
    CHECK(back.party.Save() == saved);
    back.host = r.host;
    CHECK(back.Host("unpin")["ok"].Bool());
    CHECK(back.Guest(ann, "state")["state"]["me"]["name"].Text() == "Ann");
    CHECK(back.party.Settings().lock.lock);

    // another night: the settings, not the guests or the lock
    Rig later;
    CHECK(later.party.Load(saved, false));
    CHECK(later.party.TheQueue().Size() == 0);
    CHECK(later.party.TheQueue().rules.max_requests == 5);
    CHECK_FALSE(later.party.Settings().auto_next);
    CHECK_FALSE(later.party.Settings().regular_random);
    CHECK(Rig().party.Settings().regular_random);  // on until it's turned off
    CHECK_FALSE(later.party.Settings().lock.lock);
    CHECK_FALSE(later.party.Load("{}", true));
    CHECK_FALSE(later.party.Load("", true));
}

TEST_CASE("In song list mode, the game's song list has what people added") {
    Rig r;
    r.Login();
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo");
    CHECK_FALSE(r.party.ListedSongs());  // all of them
    CHECK(r.Guest(ann, "add", ",\"song\":\"four\"")["ok"].Bool());
    r.view.url = "http://10.0.0.1:21070/";
    r.Go("main_hub_screen");
    CHECK(r.Host("set", ",\"list_mode\":true")["ok"].Bool());
    REQUIRE(r.party.ListedSongs());
    CHECK(r.party.ListedSongs()->empty());
    r.Go("song_select_screen");
    REQUIRE(r.game.banners.size() == 1);
    CHECK(r.game.banners[0].starts_with("The song list is empty"));

    auto v = r.Guest(ann, "add", ",\"song\":\"one\"");
    CHECK(v["ok"].Bool());
    CHECK(v["state"]["list"].Items().size() == 1);
    CHECK(v["state"]["list"].Items()[0]["by_name"].Text() == "Ann");
    CHECK(v["state"]["queue"].Items().empty());
    CHECK_FALSE(r.Guest(bo, "add", ",\"song\":\"one\"")["ok"].Bool());  // it's there
    CHECK_FALSE(r.Guest(bo, "add", ",\"song\":\"none\"")["ok"].Bool());
    CHECK(r.Guest(bo, "add", ",\"song\":\"two\"")["ok"].Bool());
    CHECK(r.Host("add", ",\"song\":\"three\"")["ok"].Bool());
    CHECK_FALSE(r.Guest(bo, "remove", ",\"song\":\"one\"")["ok"].Bool());
    CHECK(*r.party.ListedSongs() == std::vector<std::string>{"one", "two", "three"});

    // the players have the menus, and nothing starts by itself
    r.Tick(60000);
    CHECK(r.game.greens == 0);
    CHECK_FALSE(r.party.Lock(r.now).lock);
    CHECK(r.party.Screen(r.now).kind == ScreenKind::kNone);
    CHECK_FALSE(r.Host("queue_screen", ",\"on\":true")["ok"].Bool());

    // left early isn't played; to the results is
    r.Play("one");
    r.Go("song_select_screen");
    CHECK_FALSE(r.Guest(ann, "state")["state"]["list"].Items()[0]["played"].Bool());
    r.Play("one");
    r.Go("coop_endgame_screen", true);
    CHECK(r.Guest(ann, "state")["state"]["list"].Items()[0]["played"].Bool());
    CHECK(r.party.ListedSongs()->size() == 3);
    CHECK(r.Host("set", ",\"drop_played\":true")["ok"].Bool());
    // a setlist, one song into the next
    r.Play("two");
    r.Play("three");
    CHECK(*r.party.ListedSongs() == std::vector<std::string>{"one", "three"});

    const std::string saved = r.party.Save();
    Rig back;
    CHECK(back.party.Load(saved, true));
    CHECK(back.party.Save() == saved);
    CHECK(*back.party.ListedSongs() == std::vector<std::string>{"one", "three"});
    Rig later;  // another night, the same mode
    CHECK(later.party.Load(saved, false));
    REQUIRE(later.party.ListedSongs());
    CHECK(later.party.ListedSongs()->empty());

    CHECK(r.Host("set", ",\"open\":false")["ok"].Bool());
    CHECK_FALSE(r.Guest(ann, "add", ",\"song\":\"two\"")["ok"].Bool());
    CHECK(r.Guest(ann, "remove", ",\"song\":\"one\"")["ok"].Bool());
    CHECK(r.Host("clear")["ok"].Bool());
    CHECK(r.party.ListedSongs()->empty());
    // the queue is as it was
    CHECK(r.Host("set", ",\"list_mode\":false")["ok"].Bool());
    CHECK_FALSE(r.party.ListedSongs());
    CHECK(r.party.TheQueue().Size() == 1);
}

TEST_CASE("Blocking a guest takes their songs off the list") {
    Rig r;
    r.Login();
    const std::string ann = r.Join("Ann");
    CHECK(r.Host("set", ",\"list_mode\":true")["ok"].Bool());
    const auto v = r.Guest(ann, "add", ",\"song\":\"one\"");
    CHECK(r.Host("add", ",\"song\":\"two\"")["ok"].Bool());
    const std::string id = std::to_string(static_cast<int>(v["state"]["me"]["id"].Number(0)));
    CHECK(r.Host("guest_block", ",\"guest\":" + id + ",\"on\":true")["ok"].Bool());
    CHECK(*r.party.ListedSongs() == std::vector<std::string>{"two"});
}

TEST_CASE("Nonsense is answered, not believed") {
    Rig r;
    CHECK_FALSE(r.Raw("")["ok"].Bool());
    CHECK_FALSE(r.Raw("[]")["ok"].Bool());
    CHECK_FALSE(r.Raw("{\"do\":5}")["state"]["host"].Bool());
    const std::string ann = r.Join("<b>Ann</b>");
    CHECK_FALSE(r.Guest(ann, "signup", ",\"entry\":1e300,\"part\":\"guitar\"")["ok"].Bool());
    CHECK_FALSE(r.Guest(ann, "launch")["ok"].Bool());
}

TEST_CASE("What a guest plays on goes with their sign-up") {
    Rig r;
    const std::string ann = r.Join("Ann");
    auto v = r.Guest(ann, "add", R"(,"song":"one","parts":["guitar"],"difficulty":{"guitar":"hard"})");
    REQUIRE(v["ok"].Bool());
    CHECK(v["state"]["queue"].Items()[0]["slots"].Items()[0]["difficulty"].Text() == "hard");
    CHECK(v["state"]["me"]["difficulty"]["guitar"].Text() == "hard");
    // remembered for the next song, and not for another instrument
    v = r.Guest(ann, "add", R"(,"song":"two","parts":["guitar"])");
    CHECK(v["state"]["queue"].Items()[1]["slots"].Items()[0]["difficulty"].Text() == "hard");
    v = r.Guest(ann, "add", R"(,"song":"three","parts":["drums"],"difficulty":{"drums":"brutal"})");
    CHECK(v["ok"].Bool());
    CHECK(v["state"]["queue"].Items()[2]["slots"].Items()[2]["difficulty"].IsNull());
    // signing up again changes it on that song
    const std::string id = ",\"entry\":" + std::to_string(static_cast<int>(v["state"]["queue"].Items()[0]["id"].Number(0)));
    v = r.Guest(ann, "signup", id + R"(,"part":"guitar","difficulty":{"guitar":"expert"})");
    CHECK(v["state"]["queue"].Items()[0]["slots"].Items()[0]["difficulty"].Text() == "expert");
    CHECK(v["state"]["queue"].Items()[1]["slots"].Items()[0]["difficulty"].Text() == "hard");
    // and it's kept between runs
    Rig again;
    REQUIRE(again.party.Load(r.party.Save(), true));
    v = again.Guest(ann, "state");
    CHECK(v["state"]["queue"].Items()[0]["slots"].Items()[0]["difficulty"].Text() == "expert");
    CHECK(v["state"]["me"]["difficulty"]["guitar"].Text() == "expert");
}

TEST_CASE("The host's No Fail and joining settings are kept") {
    Rig r;
    r.Login();
    auto s = r.Host("logout")["state"];
    CHECK(r.party.Settings().no_fail);
    r.Login();
    s = r.Host("set", R"(,"no_fail":false,"players_join":false,"keep_playing":false)")["state"]["settings"];
    CHECK_FALSE(s["no_fail"].Bool(true));
    CHECK_FALSE(s["players_join"].Bool(true));
    Rig again;
    REQUIRE(again.party.Load(r.party.Save(), true));
    CHECK_FALSE(again.party.Settings().no_fail);
    CHECK_FALSE(again.party.Settings().lock.players_join);
    CHECK_FALSE(again.party.Settings().keep_playing);
}

TEST_CASE("The host puts players in the band and takes them out") {
    Rig r;
    r.Login();
    r.view.band[0].place = {true, true, false, false};
    r.view.band[1].place = {true, false, false, false};
    r.Tick();
    // never the last one: the menus need someone
    CHECK_FALSE(r.Host("player_leave", ",\"player\":1")["ok"].Bool());
    CHECK_FALSE(r.Host("player_leave", ",\"player\":2")["ok"].Bool());
    CHECK_FALSE(r.Host("player_leave", ",\"player\":9")["ok"].Bool());
    CHECK(r.Host("player_join", ",\"player\":2")["ok"].Bool());
    REQUIRE_FALSE(r.game.pressed.empty());
    CHECK(r.game.pressed.back() == *RemoteButton("start"));
    r.view.band[1].place.joined = true;
    r.Tick();
    CHECK_FALSE(r.Host("player_join", ",\"player\":2")["ok"].Bool());
    CHECK(r.Host("player_leave", ",\"player\":2")["ok"].Bool());
    CHECK(r.game.left == std::vector<int>{2});
    CHECK(r.Host("nothing")["state"]["band"].Items()[1]["joined"].Bool());
}

TEST_CASE("The menus are the players' until a song is queued") {
    Rig r;
    const auto kind = [&] { return r.party.Screen(r.now).kind; };
    const std::string ann = r.Join("Ann");
    r.Login();
    CHECK(r.party.Settings().lock.lock);
    for (const char* screen : {"main_hub_screen", "song_select_screen", "part_difficulty_screen"}) {
        r.Go(screen);
        CHECK_FALSE(r.party.Lock(r.now).lock);
        CHECK(kind() != ScreenKind::kBoard);
    }
    // a song someone picked themselves is theirs, to its results and out of them
    r.Play("three");
    CHECK_FALSE(r.party.Lock(r.now).lock);
    r.Go("coop_endgame_screen", true);
    r.Tick(13000);
    CHECK_FALSE(r.party.Lock(r.now).lock);
    CHECK(kind() == ScreenKind::kNone);
    r.Go("song_select_screen");
    CHECK(r.Guest(ann, "add", ",\"song\":\"one\"")["ok"].Bool());
    CHECK(kind() == ScreenKind::kBoard);
    CHECK(r.party.Lock(r.now).lock);
    CHECK(r.party.Lock(r.now).queue_screen);
    // the last song of the queue: locked while it plays, then the menus are back
    r.Play("one");
    CHECK(r.party.Lock(r.now).lock);
    CHECK_FALSE(r.party.Lock(r.now).queue_screen);
    r.Go("coop_endgame_screen", true);
    CHECK_FALSE(r.party.Lock(r.now).lock);
    r.Go("song_select_screen");
    CHECK_FALSE(r.party.Lock(r.now).lock);
    CHECK(kind() == ScreenKind::kNone);
}

TEST_CASE("The queue screen locks the menus with no host, and while the host uses the remote") {
    Rig r;
    r.Go("song_select_screen");
    CHECK(r.Guest(r.Join("Ann"), "add", ",\"song\":\"one\"")["ok"].Bool());
    CHECK_FALSE(r.party.Settings().lock.lock);  // the host's own switch is as it was
    CHECK(r.party.Lock(r.now).lock);
    r.Login();
    CHECK(r.Host("press", ",\"button\":\"down\"")["ok"].Bool());
    CHECK(r.party.Screen(r.now).kind == ScreenKind::kNone);
    CHECK(r.party.Lock(r.now).lock);
    CHECK(r.Host("clear")["ok"].Bool());
    CHECK_FALSE(r.party.Lock(r.now).lock);
}

TEST_CASE("The host takes the queue screen down and puts it up") {
    Rig r;
    const auto kind = [&] { return r.party.Screen(r.now).kind; };
    r.Login();
    const std::string ann = r.Join("Ann");
    CHECK(r.Guest(ann, "add", ",\"song\":\"one\"")["ok"].Bool());
    CHECK_FALSE(r.Guest(ann, "host_queue_screen", ",\"on\":false")["ok"].Bool());
    r.Tick(15000);
    auto s = r.Host("queue_screen", ",\"on\":false")["state"];
    CHECK_FALSE(s["queue_screen"].Bool(true));
    CHECK_FALSE(s["locked"].Bool(true));
    CHECK(kind() == ScreenKind::kNone);
    CHECK_FALSE(r.party.Lock(r.now).lock);
    // it stays down, and no song starts under whoever is in the menus
    r.Tick(60000);
    CHECK(r.Guest(ann, "add", ",\"song\":\"two\"")["ok"].Bool());
    CHECK(kind() == ScreenKind::kNone);
    CHECK(r.game.greens == 0);
    // back up, the wait is a whole one again
    s = r.Host("queue_screen", ",\"on\":true")["state"];
    CHECK(s["queue_screen"].Bool());
    CHECK(s["locked"].Bool());
    CHECK(kind() == ScreenKind::kBoard);
    r.Tick(19000);
    CHECK(r.game.greens == 0);
    r.Tick(5000);
    CHECK(r.game.greens == 1);
    // only until a song plays
    CHECK(r.Host("queue_screen", ",\"on\":false")["ok"].Bool());
    r.Play("three");
    CHECK_FALSE(r.Host("queue_screen", ",\"on\":true")["ok"].Bool());  // not over a song
    r.Go("song_select_screen");
    CHECK(kind() == ScreenKind::kBoard);
    // up with nothing queued, too, or with the setting off
    CHECK(r.Host("clear")["ok"].Bool());
    CHECK(kind() == ScreenKind::kNone);
    CHECK(r.Host("set", ",\"board\":false")["ok"].Bool());
    CHECK(r.Host("queue_screen", ",\"on\":true")["ok"].Bool());
    CHECK(kind() == ScreenKind::kBoard);
    CHECK(r.party.Lock(r.now).lock);
    // nowhere but the song list and the results
    r.Go("main_hub_screen");
    CHECK(kind() != ScreenKind::kBoard);
    CHECK_FALSE(r.Host("queue_screen", ",\"on\":true")["ok"].Bool());
}

TEST_CASE("A song waits for the menu of the player who'd start it") {
    Rig r;
    r.view.band[0].place = {true, true, false, false, true};
    r.view.band[0].slot = 2;
    r.view.band[0].panel_top = 446;
    CHECK(r.Guest(r.Join("Ann"), "add", ",\"song\":\"one\"")["ok"].Bool());
    r.Tick(60000);
    CHECK(r.game.greens == 0);
    CHECK(r.party.Screen(r.now).waiting_for == "Player 1");
    CHECK(r.party.Screen(r.now).panel_tops == std::array<int, 4>{0, 0, 446, 0});
    r.Login();
    CHECK_FALSE(r.Host("start")["ok"].Bool());
    // another player in the band can start it
    r.view.band[1].place = {true, true, false, false, false};
    r.Tick(3000);
    CHECK(r.game.greens == 1);
    CHECK(r.party.Screen(r.now).waiting_for.empty());
}

TEST_CASE("The board says when the songs start") {
    Rig r;
    const std::string ann = r.Join("Ann");
    r.Guest(ann, "add", ",\"song\":\"one\"");
    r.Guest(ann, "add", ",\"song\":\"two\"");
    r.Guest(ann, "add", ",\"song\":\"three\"");
    r.Tick(5000);
    ScreenInfo info = r.party.Screen(r.now);
    REQUIRE(info.starts_s);
    CHECK(*info.starts_s >= 15);
    CHECK(*info.starts_s <= 16);
    // each song before it (200 s), and the minute between two
    REQUIRE(info.next.size() == 3);
    CHECK(info.next[0].shortname == "one");
    CHECK(info.next[1].wait_s == *info.starts_s + 260);
    CHECK(info.next[2].wait_s == *info.starts_s + 520);
    r.Tick(15500);
    info = r.party.Screen(r.now);
    REQUIRE(info.starts_s);
    CHECK(*info.starts_s == 0);
    // nothing starts by itself: no time to give
    Rig off;
    off.Login();
    off.Host("set", ",\"auto_next\":false");
    off.Guest(off.Join("Bo"), "add", ",\"song\":\"one\"");
    off.Tick();
    CHECK_FALSE(off.party.Screen(off.now).starts_s);
}

TEST_CASE("The band has the names of the guests on the song") {
    Rig r;
    r.Login();
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo");
    r.Guest(ann, "add", ",\"song\":\"one\",\"parts\":[\"guitar\"]");
    r.Guest(bo, "add", ",\"song\":\"two\",\"parts\":[\"vocals\"]");
    const auto entry = [&](size_t i) {
        return std::to_string(int(r.Raw("{\"do\":\"state\"}")["state"]["queue"].Items()[i]["id"].Number()));
    };
    const std::string two = entry(1);
    r.Guest(ann, "signup", ",\"entry\":" + two + ",\"part\":\"harm2\"");
    r.Tick();
    // nobody's on a song that's only waiting
    CHECK(r.party.Names() == BandNames{});
    r.Host("start", ",\"entry\":" + two);
    r.Go("part_difficulty_screen");
    CHECK(r.party.Names() == BandNames{"", "", "", "", "Bo, Ann"});
    // backed out of
    r.Go("song_select_screen");
    r.Host("stop");
    CHECK(r.party.Names() == BandNames{});
    // picked by hand, from the song's start to the end of its results
    r.Play("one");
    CHECK(r.party.Names() == BandNames{"Ann", "", "", "", ""});
    r.Go("coop_endgame_screen");
    CHECK(r.party.Names() == BandNames{"Ann", "", "", "", ""});
    r.Go("song_select_screen");
    CHECK(r.party.Names() == BandNames{});
}

TEST_CASE("The host turns off what isn't working") {
    Rig r;
    r.Login();
    const std::string ann = r.Join("Ann");
    r.party.SetAlertKey("key");
    r.party.SetCharacters({{"duke", "The Duke", ""}, {"dora", "Dora", ""}});
    const std::string alerts = ",\"endpoint\":\"https://fcm.googleapis.com/fcm/send/ann\""
        ",\"p256dh\":\"BCVxsr7N_eNgVRqvHtD0zTZsEc6-VV-JvLexhqUzORcxaOzi6-AYWXvTBHm4bjyPjs7Vd8pZGH6SRpkNtoIAiw4\""
        ",\"auth\":\"BTBZMqHH6r4Tts7J_aSIgg\"";
    CHECK(r.Guest(ann, "alerts", alerts)["ok"].Bool());
    r.game.alerts.clear();
    CHECK(r.Guest(ann, "character", ",\"character\":\"duke\"")["ok"].Bool());
    r.Guest(ann, "add", R"(,"song":"one","parts":["guitar"],"difficulty":{"guitar":"hard"})");
    r.view.band[0].place.known = r.view.band[0].place.joined = true;
    r.view.band[0].controller = 1;

    const std::string names[] = {"phones_sing", "notify", "own_characters", "guest_names", "part_picks"};
    const auto set = [&](const char* value) {
        std::string all;
        for (const auto& name : names) all += ",\"" + name + "\":" + value;
        return r.Host("set", all);
    };
    CHECK_FALSE(r.Guest(ann, "set", ",\"phones_sing\":false")["ok"].Bool());
    CHECK(r.party.Settings().phones_sing);
    const auto off = set("false");
    for (const auto& name : names) CHECK_FALSE(off["state"]["settings"][name].Bool(true));

    // what the guests' page goes by
    const auto seen = r.Guest(ann, "state")["state"];
    CHECK_FALSE(seen["phones_sing"].Bool(true));
    CHECK_FALSE(seen["own_characters"].Bool(true));
    CHECK(seen["alert_key"].Text().empty());
    CHECK_FALSE(r.Guest(ann, "alerts", alerts)["ok"].Bool());
    CHECK_FALSE(r.Guest(ann, "character", ",\"character\":\"dora\"")["ok"].Bool());

    r.Tick();
    r.Host("start", ",\"entry\":0");
    r.Go("part_difficulty_screen");
    CHECK(r.game.alerts.empty());
    CHECK(r.party.Names() == BandNames{});
    CHECK(r.party.Characters() == BandCharacters{});
    CHECK(r.party.Picks() == BandPicks{});

    // on again, with what the guests had chosen
    set("true");
    r.Tick();
    CHECK(r.game.alerts.size() == 1);
    CHECK(r.party.Names()[0] == "Ann");
    CHECK(r.party.Characters()[0] == "duke");
    CHECK(r.party.Picks()[0] == BandPick{Part::kGuitar, false, 2});

    // each is kept apart from the others, also for another party
    for (const auto& name : names) {
        set("true");
        r.Host("set", ",\"" + name + "\":false");
        Rig later;
        CHECK(later.party.Load(r.party.Save(), false));
        later.Login();
        const auto kept = later.Host("set")["state"]["settings"];
        for (const auto& other : names) CHECK(kept[other].Bool(other == name) == (other != name));
    }
}

TEST_CASE("The players of a song started from the queue get what they signed up for") {
    Rig r;
    r.Login();
    const std::string ann = r.Join("Ann");
    r.Guest(ann, "add", R"(,"song":"one","parts":["guitar"],"difficulty":{"guitar":"hard"})");
    r.view.band[0].place.known = r.view.band[0].place.joined = true;
    r.view.band[0].controller = 1;
    r.Tick();
    CHECK(r.party.Picks() == BandPicks{});
    const int starts = r.party.Starts();
    r.Host("start", ",\"entry\":0");
    CHECK(r.party.Starts() == starts + 1);
    CHECK(r.party.Picks() == BandPicks{});
    r.Go("part_difficulty_screen");
    CHECK(r.party.Picks()[0] == BandPick{Part::kGuitar, false, 2});
    r.Play("one");
    CHECK(r.party.Picks() == BandPicks{});
}

TEST_CASE("A song started from the queue says who sings it, before its parts are chosen") {
    Rig r;
    r.Login();
    const std::string ann = r.Join("Ann");
    r.Guest(ann, "add", R"(,"song":"one","parts":["vocals"],"difficulty":{"vocals":"hard"})");
    r.Tick();
    CHECK_FALSE(r.party.Singer());
    r.Host("start", ",\"entry\":0");
    CHECK(r.party.Singer() == 2);
    r.Go("part_difficulty_screen");
    CHECK(r.party.Singer() == 2);
    r.Play("one");
    CHECK_FALSE(r.party.Singer());
}

TEST_CASE("The next players are told as a song ends") {
    Rig r;
    const std::string ann = r.Join("Ann");
    r.Guest(ann, "add", R"(,"song":"two","parts":["guitar"],"difficulty":{"guitar":"easy"})");
    r.view.length_ms = 200000;
    r.view.position_ms = 100000;
    r.Play("one");
    CHECK_FALSE(r.party.Screen(r.now).soon);
    CHECK(r.Guest(ann, "state")["state"]["up"].Number(-1) == 0);
    r.view.position_ms = 170000;
    r.Tick();
    const ScreenInfo info = r.party.Screen(r.now);
    CHECK(info.soon);
    REQUIRE(info.next.size() == 1);
    REQUIRE(info.next[0].players.size() == 1);
    CHECK(info.next[0].players[0].difficulty == "Easy");
    // their phone says so, through the results, until they're playing
    CHECK(r.Guest(ann, "state")["state"]["up"].Number(0) > 0);
    r.view.position_ms = 200000;
    r.Go("coop_endgame_screen", true);
    CHECK(r.Guest(ann, "state")["state"]["up"].Number(0) > 0);
    r.view.position_ms = 0;
    r.Play("two");
    CHECK(r.Guest(ann, "state")["state"]["up"].Number(-1) == 0);
}

TEST_CASE("Guests choose who they are on stage") {
    Rig r;
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo"), cy = r.Join("Cy");
    const auto choose = [&](const std::string& me, const std::string& name) {
        return r.Guest(me, "character", ",\"character\":\"" + name + "\"");
    };
    CHECK_FALSE(choose(ann, "duke")["ok"].Bool());  // the game hasn't said who there is yet
    r.party.SetCharacters({{"duke", "The Duke", ""}, {"dora", "Dora", ""}, {"moose", "Moosejaw", ""}, {"fry", "Fry", ""}});
    const auto list = json::Parse(*r.party.CharactersJson());
    REQUIRE(list);
    REQUIRE(list->Items().size() == 4);
    CHECK(list->Items()[0].Items()[0].Text() == "duke");
    CHECK(list->Items()[0].Items()[1].Text() == "The Duke");

    CHECK(choose(ann, "duke")["state"]["me"]["character"].Text() == "duke");
    CHECK_FALSE(choose(ann, "nobody")["ok"].Bool());
    CHECK(choose(bo, "duke")["ok"].Bool());

    CHECK(r.party.Characters() == BandCharacters{});  // no song
    const auto song = [&](const std::string& name) {
        auto v = r.Guest(ann, "add", ",\"song\":\"" + name + "\",\"parts\":[\"guitar\"]");
        const auto& queue = v["state"]["queue"].Items();
        const std::string id = ",\"entry\":" + std::to_string(static_cast<int>(queue[queue.size() - 1]["id"].Number(0)));
        CHECK(r.Guest(bo, "signup", id + ",\"part\":\"drums\"")["ok"].Bool());
        CHECK(r.Guest(cy, "signup", id + ",\"part\":\"harm2\"")["ok"].Bool());
        r.Play(name);
        return r.party.Characters();
    };
    const BandCharacters first = song("one");
    CHECK(first[0] == "duke");
    CHECK(first[1].empty());  // nobody's
    // Bo's is taken and Cy didn't choose: two others, and not each other's
    CHECK_FALSE(first[2].empty());
    CHECK(first[2] != "duke");
    CHECK_FALSE(first[4].empty());
    CHECK(first[4] != "duke");
    CHECK(first[4] != first[2]);
    CHECK(r.party.Characters() == first);  // for the whole song

    // back to another each song
    CHECK(choose(bo, "")["state"]["me"]["character"].Text().empty());
    // gone from the game since: as if Ann hadn't chosen
    r.Go("song_select_screen");
    r.party.SetCharacters({{"dora", "Dora", ""}, {"moose", "Moosejaw", ""}, {"fry", "Fry", ""}});
    CHECK(song("two")[0] != "duke");
    CHECK_FALSE(r.party.Characters()[0].empty());
}

TEST_CASE("Phones are told when their song is up") {
    Rig r;
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo");
    const std::string keys = ",\"p256dh\":\"BCVxsr7N_eNgVRqvHtD0zTZsEc6-VV-JvLexhqUzORcxaOzi6-AYWXvTBHm4bjyPjs7Vd8pZGH6SRpkNtoIAiw4\""
                             ",\"auth\":\"BTBZMqHH6r4Tts7J_aSIgg\"";
    const auto at = [&](const std::string& url) { return ",\"endpoint\":\"" + url + "\"" + keys; };
    const std::string anns = "https://fcm.googleapis.com/fcm/send/ann", bos = "https://web.push.apple.com/bo";
    r.party.SetAlertKey("key");
    CHECK(r.Guest(ann, "state")["state"]["alert_key"].Text() == "key");
    CHECK_FALSE(r.Guest(ann, "state")["state"]["me"]["alerts"].Bool());
    CHECK_FALSE(r.Raw("{\"do\":\"alerts\"" + at(anns) + "}")["ok"].Bool());  // nobody's
    CHECK_FALSE(r.Guest(ann, "alerts", at("https://192.168.1.1/admin"))["ok"].Bool());
    CHECK(r.game.alerts.empty());
    // turning them on sends one, to show they work
    CHECK(r.Guest(ann, "alerts", at(anns))["state"]["me"]["alerts"].Bool());
    CHECK(r.Guest(bo, "alerts", at(bos))["ok"].Bool());
    CHECK(r.game.alerts.size() == 2);
    r.game.alerts.clear();
    // where to send one is a secret
    CHECK(r.party.Call("{\"do\":\"state\",\"me\":\"" + bo + "\"}", "", 0, r.now).find("googleapis") == std::string::npos);

    const auto v = r.Guest(ann, "add", ",\"song\":\"one\",\"parts\":[\"guitar\",\"vocals\"]");
    const std::string id = ",\"entry\":" + std::to_string(static_cast<int>(v["state"]["queue"].Items()[0]["id"].Number(0)));
    CHECK(r.Guest(bo, "signup", id + ",\"part\":\"harm2\"")["ok"].Bool());
    r.Login();
    r.Tick();
    CHECK(r.game.alerts.empty());  // in the queue, but not up yet
    CHECK(r.Host("start")["ok"].Bool());
    r.Tick(1000);
    CHECK(r.game.alerts == std::vector<std::string>{anns + "|You're up!|Guitar and Vocals on The one",
                                                    bos + "|You're up!|Harmony on The one"});  // once each
    r.game.alerts.clear();

    // a phone someone else takes over tells only them, and off is off
    CHECK(r.Guest(bo, "alerts", at(anns))["ok"].Bool());
    CHECK_FALSE(r.Guest(ann, "state")["state"]["me"]["alerts"].Bool());
    CHECK_FALSE(r.Guest(bo, "alerts")["state"]["me"]["alerts"].Bool());
    CHECK(r.Guest(ann, "alerts", at(anns))["ok"].Bool());
    r.party.ForgetAlerts(anns);
    CHECK_FALSE(r.Guest(ann, "state")["state"]["me"]["alerts"].Bool());
}

namespace {
std::string On(int id) { return ",\"entry\":" + std::to_string(id); }
int Front(Rig& r) { return r.party.TheQueue().Order().front(); }
std::string Next(Rig& r) { return r.party.TheQueue().Get(Front(r))->song.shortname; }
}  // namespace

TEST_CASE("Someone who isn't ready has their song played later") {
    Rig r;
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo"), cy = r.Join("Cy");
    CHECK(r.Guest(ann, "add", ",\"song\":\"one\",\"parts\":[\"guitar\"]")["ok"].Bool());
    const int one = Front(r);
    r.Tick();
    // the only one waits again
    r.Tick(15000);
    CHECK(r.Guest(ann, "not_ready", On(one))["ok"].Bool());
    r.Tick(15000);
    CHECK_FALSE(r.party.ThePilot().Busy());
    CHECK(r.Guest(bo, "add", ",\"song\":\"two\",\"parts\":[\"guitar\"]")["ok"].Bool());
    CHECK_FALSE(r.Guest(cy, "not_ready", On(one))["ok"].Bool());  // not theirs
    r.Tick(8000);
    r.Go("part_difficulty_screen");
    r.Tick();
    CHECK(r.Guest(ann, "not_ready", On(one))["ok"].Bool());
    CHECK(Next(r) == "two");
    r.Tick(3000);
    CHECK(r.game.backed_out == 2);  // asked again while it's still there
    r.Go("song_select_screen");
    r.Tick(15000);
    CHECK_FALSE(r.party.ThePilot().Busy());  // the whole wait for the next players
    r.Tick(6000);
    CHECK(r.party.ThePilot().Busy());
    CHECK(r.game.backed_out == 2);
    // the first isn't next now
    CHECK_FALSE(r.Guest(ann, "not_ready", On(one))["ok"].Bool());
    r.Tick(3000);
    r.Go("part_difficulty_screen");
    r.Go("loading_screen");
    CHECK_FALSE(r.Guest(bo, "not_ready", On(Front(r)))["ok"].Bool());  // too late
    r.Play("two");
    CHECK(Next(r) == "one");
}

TEST_CASE("Half the phones skip the next song, or whoever picked it") {
    Rig r;
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo"), cy = r.Join("Cy");
    std::vector<std::string> more;
    for (const char* name : {"D", "E"}) more.push_back(r.Join(name));
    for (const char* s : {"one", "two", "three"}) CHECK(r.Guest(ann, "add", std::string(",\"song\":\"") + s + "\"")["ok"].Bool());
    int front = Front(r);
    auto v = r.Guest(bo, "skip", On(front) + ",\"on\":true");
    CHECK(v["state"]["skip"]["votes"].Number(0) == 1);
    CHECK(v["state"]["skip"]["needed"].Number(0) == 3);  // of five
    CHECK(v["state"]["skip"]["mine"].Bool());
    CHECK_FALSE(r.Guest(bo, "skip", On(front + 1) + ",\"on\":true")["ok"].Bool());
    r.Guest(bo, "skip", On(front) + ",\"on\":true");  // once each
    r.Guest(cy, "skip", On(front) + ",\"on\":true");
    CHECK(r.Guest(cy, "skip", On(front) + ",\"on\":false")["state"]["skip"]["votes"].Number(0) == 1);
    r.Guest(cy, "skip", On(front) + ",\"on\":true");
    CHECK(Front(r) == front);
    v = r.Guest(more[0], "skip", On(front) + ",\"on\":true");
    CHECK(Next(r) == "two");
    CHECK(v["state"]["skip"]["votes"].Number(0) == 0);
    CHECK(v["state"]["skipped"].Items().empty());  // the picker's to put back
    v = r.Guest(ann, "state");
    REQUIRE(v["state"]["skipped"].Items().size() == 1);
    CHECK(r.Guest(ann, "put_back", On(front))["ok"].Bool());
    CHECK(r.party.TheQueue().Size() == 3);
    // the picker alone
    CHECK(r.Guest(ann, "skip", On(Front(r)) + ",\"on\":true")["ok"].Bool());
    CHECK(Next(r) == "three");
    // phones put away don't count, but one is never enough
    r.now += std::chrono::minutes(10);
    CHECK(r.Guest(bo, "state")["state"]["skip"]["needed"].Number(0) == 2);
    r.Login();
    CHECK(r.Host("skip", On(Front(r)))["ok"].Bool());
    CHECK(Next(r) == "one");
}

TEST_CASE("The players end the song they're playing") {
    Rig r;
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo"), cy = r.Join("Cy");
    CHECK(r.Guest(ann, "add", ",\"song\":\"one\",\"parts\":[\"guitar\"]")["ok"].Bool());
    const int one = Front(r);
    CHECK(r.Guest(bo, "signup", On(one) + ",\"part\":\"drums\"")["ok"].Bool());
    CHECK(r.Guest(cy, "add", ",\"song\":\"two\"")["ok"].Bool());
    r.view.band[0].place = {true, true};
    r.view.band[0].track = 1;
    r.Play("one");
    CHECK_FALSE(r.Guest(cy, "skip", On(one) + ",\"on\":true")["ok"].Bool());  // not playing
    auto v = r.Guest(ann, "skip", On(one) + ",\"on\":true");
    CHECK(v["state"]["skip"]["needed"].Number(0) == 2);
    CHECK(r.game.ended == 0);
    // the same person, from their guitar
    r.party.PadSkip(0, r.now);
    CHECK(r.game.ended == 0);
    r.Guest(bo, "skip", On(one) + ",\"on\":true");
    CHECK(r.game.ended == 1);
    CHECK_FALSE(r.Guest(bo, "skip", ",\"entry\":0,\"on\":true")["ok"].Bool());  // ending already
    CHECK(r.game.ended == 1);
    CHECK(r.party.TheQueue().Skipped().size() == 1);
    CHECK(r.party.TheQueue().History().empty());
    // the next starts from the main menu too, where the game may go
    r.Go("main_hub_screen");
    r.Tick(21000);
    CHECK(r.game.opened == 1);
    r.Play("two");
    r.Login();
    CHECK(r.Host("set", ",\"skip_playing\":false")["ok"].Bool());
    r.party.PadSkip(0, r.now);
    CHECK(r.game.ended == 1);
    CHECK(r.Host("skip", On(r.party.TheQueue().Current()->id))["ok"].Bool());  // the host can always
    CHECK(r.game.ended == 2);
}

TEST_CASE("Ending a song nobody signed up for") {
    Rig r;
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo");
    for (size_t i = 0; i < 3; i++) r.view.band[i].place = {true, true};
    r.Play("four");
    r.party.PadSkip(0, r.now);
    CHECK(r.game.ended == 0);
    r.party.PadSkip(0, r.now);
    CHECK(r.game.ended == 0);
    r.party.PadSkip(2, r.now);
    CHECK(r.game.ended == 1);
    r.Go("song_select_screen");
    r.Play("three");
    r.Guest(ann, "skip", ",\"entry\":0,\"on\":true");
    CHECK(r.game.ended == 1);
    r.Guest(bo, "skip", ",\"entry\":0,\"on\":true");
    CHECK(r.game.ended == 2);
}

TEST_CASE("Not ready, from an instrument") {
    Rig r;
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo");
    r.view.band[1].place = {true, true};
    CHECK(r.Guest(ann, "add", ",\"song\":\"one\",\"parts\":[\"guitar\"]")["ok"].Bool());
    CHECK(r.Guest(bo, "add", ",\"song\":\"two\"")["ok"].Bool());
    r.Tick();
    CHECK(r.party.Screen(r.now).next[0].note == "Not ready? Hold Red for 2 seconds");
    r.party.PadNotReady(1, r.now);
    CHECK(Next(r) == "two");
    CHECK(r.game.banners.back() == "Up next: The two|The one will be later: Player 2 isn't ready|");
}

TEST_CASE("Guests swipe their way to a match") {
    Rig r;
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo"), cy = r.Join("Cy");
    const auto swipe = [&](const std::string& me, const std::string& song, const std::string& vote) {
        return r.Guest(me, "swipe", ",\"song\":\"" + song + "\",\"vote\":" + vote);
    };
    CHECK(r.Guest(ann, "state")["state"]["swipes"]["needed"].Number(0) == 3);
    auto v = r.Guest(ann, "deck", ",\"count\":3,\"have\":[\"two\"]");
    CHECK(v["cards"].Items().size() == 3);
    for (const auto& c : v["cards"].Items()) CHECK(c["song"].Text() != "two");
    CHECK_FALSE(swipe(ann, "one", "\"play\",\"part\":\"keys\"")["ok"].Bool());  // it has none
    CHECK(swipe(ann, "one", "\"play\",\"part\":\"guitar\",\"difficulty\":{\"guitar\":\"hard\"}")["ok"].Bool());
    v = r.Guest(bo, "deck", ",\"count\":4");
    CHECK(v["cards"].Items()[0]["song"].Text() == "one");  // what others like
    CHECK(v["cards"].Items()[0]["covered"].Items().size() == 1);
    CHECK(swipe(bo, "one", "\"yes\"")["ok"].Bool());
    CHECK(r.party.TheQueue().Size() == 0);
    v = swipe(cy, "one", "\"play\",\"part\":\"drums\"");
    CHECK(v["match"].Bool());
    REQUIRE(r.party.TheQueue().Size() == 1);
    const Entry e = *r.party.TheQueue().Get(r.party.TheQueue().Order()[0]);
    CHECK(e.by == kEveryone);
    CHECK(e.At(Part::kGuitar).difficulty == 2);
    CHECK(v["state"]["queue"].Items()[0]["by_name"].Text() == "everyone");
    v = r.Guest(ann, "state");
    CHECK(v["state"]["me"]["notes"].Items()[0].Text() == "It's a match: The one is in the queue. You're on guitar.");
    CHECK(r.Guest(bo, "state")["state"]["me"]["notes"].Items()[0].Text() == "It's a match: The one is in the queue.");
    CHECK_FALSE(r.Guest(bo, "unswipe", ",\"song\":\"one\"")["ok"].Bool());
    // everyone has a turn of their own, beside the requests
    for (const char* s : {"two", "three"}) CHECK(r.Guest(ann, "add", std::string(",\"song\":\"") + s + "\"")["ok"].Bool());
    // kept over a restart, and not for another party
    Rig again;
    REQUIRE(again.party.Load(r.party.Save(), true));
    CHECK(again.party.TheQueue().Get(e.id)->by == kEveryone);
    CHECK(again.party.Save().find("\"swipes\":[[\"one\",1,") != std::string::npos);
    REQUIRE(again.party.Load(r.party.Save(), false));
    CHECK(again.party.Save().find("\"swipes\":[]") != std::string::npos);
    // one that has played isn't shown again
    r.Play("four");
    v = r.Guest(bo, "deck", ",\"count\":9");
    CHECK(v["cards"].Items().empty());
}

TEST_CASE("The host decides how songs are picked") {
    Rig r;
    r.Login();
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo");
    CHECK(r.Host("set", ",\"swipe_only\":true,\"match_yes\":1")["ok"].Bool());
    CHECK_FALSE(r.Guest(ann, "add", ",\"song\":\"one\"")["ok"].Bool());
    CHECK(r.Host("add", ",\"song\":\"two\"")["ok"].Bool());
    // without players, a song list takes the yeses alone
    CHECK(r.Guest(ann, "swipe", ",\"song\":\"one\",\"vote\":\"yes\"")["ok"].Bool());
    CHECK(r.party.TheQueue().Size() == 1);
    CHECK(r.Host("set", ",\"list_mode\":true")["ok"].Bool());
    CHECK(r.Guest(bo, "swipe", ",\"song\":\"one\",\"vote\":\"yes\"")["match"].Bool());
    REQUIRE(r.party.ListedSongs());
    CHECK(r.party.ListedSongs()->size() == 1);
    CHECK(r.Host("state")["state"]["list"].Items()[0]["by_name"].Text() == "everyone");
    CHECK(r.Host("set", ",\"swiping\":false")["ok"].Bool());
    CHECK_FALSE(r.Guest(ann, "swipe", ",\"song\":\"three\",\"vote\":\"yes\"")["ok"].Bool());
    CHECK(r.Guest(ann, "add", ",\"song\":\"three\"")["ok"].Bool());  // the only way left
}

TEST_CASE("A swipe from someone who went home doesn't count") {
    Rig r;
    const std::string ann = r.Join("Ann"), bo = r.Join("Bo"), cy = r.Join("Cy");
    r.Guest(ann, "swipe", ",\"song\":\"one\",\"vote\":\"play\",\"part\":\"guitar\"");
    r.now += std::chrono::hours(1);
    r.Guest(bo, "swipe", ",\"song\":\"one\",\"vote\":\"play\",\"part\":\"drums\"");
    CHECK_FALSE(r.Guest(cy, "swipe", ",\"song\":\"one\",\"vote\":\"yes\"")["match"].Bool());
    r.Guest(ann, "state");
    CHECK(r.Guest(cy, "swipe", ",\"song\":\"one\",\"vote\":\"yes\"")["match"].Bool());
}
