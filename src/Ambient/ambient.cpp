#include "ambient.h"
#include <rex/cvar.h>
#include <rex/input/input.h>
#include <rex/logging.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <thread>
#include <utility>
#include <vector>
#include "ambient_game.h"
#include "ambient_model.h"
#include "src/Audio/mix_recorder.h"
#include "src/Content/game_song_list.h"
#include "src/Input/input_system.h"
#include "src/Input/xinput_state.h"
#include "src/Net/http_request.h"
#include "src/Net/http_server.h"
#include "src/Party/autopilot.h"
#include "src/Party/party_band.h"
#include "src/Test/game_state.h"
#include "src/Video/song_audio.h"
#include "src/Video/video_decoder.h"
#include "src/Video/visualizer.h"
#include "src/settings.h"

namespace band3::ambient {

namespace {

constexpr auto kTick = std::chrono::milliseconds(100);
// how far ahead of the sound a song is decoded
constexpr size_t kAheadFrames = audio::kMixRate * 2;
constexpr auto kFull = std::chrono::milliseconds(20);
// songs that couldn't be played in a row before it gives up on any, until it's
// next on: a library on a drive that's gone, say
constexpr int kMaxMisses = 25;
// louder than this, the vocals' channels have something on them (-40 dB)
constexpr float kHeard = 0.01f;
// pixels; a desk knocked moves the mouse a little
constexpr int kPointerMoved = 12;
// no fault of the song's
constexpr char kBusy[] = "the game was busy";

struct State {
    std::mutex mutex;  // rules, pointer
    Switch rules;
    std::optional<std::pair<int32_t, int32_t>> pointer;
    std::atomic<bool> on{false};
    std::atomic<bool> queue_up{false};

    std::array<PadWatch, 4> pads;  // the game's joypad thread

    // the player's thread fills it for the audio thread
    Ring ring{kAheadFrames};
    std::atomic<bool> music{false};  // a song has started since it came on
    std::atomic<uint64_t> played{0};  // frames of the song
    std::mutex song_mutex;
    std::shared_ptr<const Playing> song;
};

// never destroyed: its threads run until the process ends
State& Get() {
    static State* state = new State;
    return *state;
}

// with the mutex held
void Publish(State& s, const char* why) {
    const bool on = s.rules.On();
    if (s.on.exchange(on) == on) return;
    s.pointer.reset();
    if (!on) s.music = false;
    REXLOG_INFO("Ambient mode: {} ({})", on ? "on" : "off", why);
}

// `game` is to outlive it
Switch::Now Look(const State& s, const test::GameStateSnapshot& game) {
    Switch::Now now;
    now.screen = game.screen;
    now.in_song = game.in_game && !game.screen.empty() && !party_queue::Autopilot::AfterSong(game.screen) &&
                  game.screen != "song_select_screen";
    now.taken = input::GameInputBlocked();
    now.queue = s.queue_up;
    const int minutes = REXCVAR_GET(ambient_idle_minutes);
    // the test harness waits at menus too, and expects to find them
    if (minutes > 0 && REXCVAR_GET(test_port) == 0) now.idle = std::chrono::minutes(minutes);
    return now;
}

void Watch() {
    State& s = Get();
    while (true) {
        std::this_thread::sleep_for(kTick);
        const test::GameStateSnapshot game = test::GameState::Get().Snapshot();
        const Switch::Now now = Look(s, game);
        std::lock_guard lock(s.mutex);
        s.rules.Update(now, Clock::now());
        Publish(s, now.in_song ? "a song started" : "the menus");
    }
}

void Show(std::shared_ptr<const Playing> song) {
    State& s = Get();
    std::lock_guard lock(s.song_mutex);
    s.song = std::move(song);
}

// Whether there's anything on `channels`: many custom songs have an empty
// vocals track, and the singing in with everything else
bool Heard(std::span<const uint8_t> ogg, const std::vector<int>& channels, const std::function<bool()>& stop,
           std::string& error) {
    bool heard = false;
    video::DecodeOggVorbis(
        ogg, video::kPackageSongSeconds,
        [&](const video::AudioBlock& block) {
            for (const int c : channels) {
                if (c < 0 || c >= block.channels) continue;
                const float* at = block.samples + size_t(c) * size_t(block.frames);
                heard = heard || std::any_of(at, at + block.frames, [](float x) { return std::abs(x) > kHeard; });
            }
        },
        error, [&] { return heard || stop(); });
    return heard;
}

// Plays a song through, or until it's off; why not, for one that can't be
std::string Play(const content::ListedSong& listed) {
    State& s = Get();
    const auto off = [&s] { return !s.on; };

    std::optional<SongChannels> channels;
    if (!http::RunOnGameThreadAndWait([&](PPCContext& ctx, uint8_t* base) {
            if (s.on) channels = ReadSongChannels(ctx, base, listed.song_id);
        })) {
        return off() ? "" : kBusy;
    }
    if (off()) return {};
    if (!channels) return "the game doesn't have it";
    if (channels->vocal_parts > 0 && channels->vocals.empty()) return "its vocals aren't on their own";

    video::SongAudioFile audio;
    std::string error;
    switch (video::PackageSongAudio(listed.shortname, audio, error)) {
        case video::SongAudioResult::kOk: break;
        case video::SongAudioResult::kNotFound: return "its audio wasn't found";
        case video::SongAudioResult::kEncrypted: return "it's encrypted";
        case video::SongAudioResult::kFailed: return error.empty() ? "its audio couldn't be read" : error;
    }
    const auto ogg = std::span<const uint8_t>(audio.mogg).subspan(std::min<size_t>(audio.ogg_offset, audio.mogg.size()));
    if (channels->vocal_parts > 0 && !Heard(ogg, channels->vocals, off, error)) {
        if (off()) return {};
        return error.empty() ? "its vocals aren't on their own" : error;
    }

    // the last one's end
    while (s.ring.Waiting() > 0 && !off()) std::this_thread::sleep_for(kFull);
    if (off()) return {};
    s.played = 0;
    visualizer::SetSong(listed.shortname, listed.song_id);
    Show(std::make_shared<const Playing>(Playing{http::ToUtf8(listed.title), http::ToUtf8(listed.artist)}));
    REXLOG_INFO("Ambient mode: playing {}", listed.shortname);

    std::optional<Resampler> resampler;
    std::vector<Gain> gains;
    std::vector<float> mixed, out;
    const bool decoded = video::DecodeOggVorbis(
        ogg, video::kPackageSongSeconds,
        [&](const video::AudioBlock& block) {
            if (block.rate <= 0 || block.frames <= 0) return;
            if (!resampler) {
                resampler.emplace(block.rate, audio::kMixRate);
                gains = InstrumentalGains(*channels, block.channels).value_or(std::vector<Gain>());
            }
            mixed.assign(size_t(block.frames) * 2, 0.0f);
            for (int c = 0; c < std::min(block.channels, int(gains.size())); c++) {
                const Gain gain = gains[size_t(c)];
                if (gain.left == 0 && gain.right == 0) continue;
                const float* in = block.samples + size_t(c) * size_t(block.frames);
                for (size_t i = 0; i < size_t(block.frames); i++) {
                    mixed[2 * i] += in[i] * gain.left;
                    mixed[2 * i + 1] += in[i] * gain.right;
                }
            }
            out.clear();
            resampler->Push(mixed.data(), size_t(block.frames), out);
            for (size_t at = 0; at < out.size() / 2 && !off();) {
                const size_t wrote = s.ring.Write(out.data() + at * 2, out.size() / 2 - at);
                at += wrote;
                if (!wrote) std::this_thread::sleep_for(kFull);
                // under the same lock as it going off, which ends the music
                std::lock_guard lock(s.mutex);
                if (s.on) s.music = true;
            }
        },
        error, off);
    while (decoded && s.ring.Waiting() > 0 && !off()) std::this_thread::sleep_for(kFull);
    Show(nullptr);
    visualizer::DropSong(listed.shortname);
    return decoded ? std::string() : error.empty() ? "its audio couldn't be decoded" : error;
}

void PlaySongs() {
    State& s = Get();
    Shuffle shuffle(std::random_device{}());
    int misses = 0;
    while (true) {
        if (!s.on) misses = 0;
        if (!s.on || misses >= kMaxMisses) {
            std::this_thread::sleep_for(kTick);
            continue;
        }
        const std::vector<content::ListedSong> songs = content::LastGameSongs();
        std::vector<std::string> names;
        names.reserve(songs.size());
        for (const content::ListedSong& song : songs) names.push_back(song.shortname);
        const std::optional<size_t> next = shuffle.Next(names);
        if (!next) {
            // none listed yet: band3 lists them a little after the game starts
            std::this_thread::sleep_for(std::chrono::seconds(1));
            continue;
        }
        const std::string why = Play(songs[*next]);
        if (why.empty()) {
            misses = 0;
            continue;
        }
        REXLOG_INFO("Ambient mode: passing over {}: {}", songs[*next].shortname, why);
        if (why != kBusy) shuffle.LeaveOut(songs[*next].shortname);
        if (++misses == kMaxMisses) {
            REXLOG_WARN("Ambient mode: none of the last {} songs could be played, so the menu's own music goes on",
                        kMaxMisses);
            s.music = false;
        }
    }
}

}  // namespace

void Start() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread(Watch).detach();
        std::thread(PlaySongs).detach();
    });
}

bool On() { return Get().on.load(std::memory_order_relaxed); }

bool SetOn(bool on) {
    State& s = Get();
    std::lock_guard lock(s.mutex);
    const bool ok = on ? s.rules.Start() : (s.rules.Wake(Clock::now()), true);
    Publish(s, "the host");
    return ok;
}

bool Wake() {
    State& s = Get();
    std::lock_guard lock(s.mutex);
    const bool was = s.rules.Wake(Clock::now());
    Publish(s, "somebody's here");
    return was;
}

bool PointerMoved(int32_t x, int32_t y) {
    State& s = Get();
    {
        std::lock_guard lock(s.mutex);
        if (!s.pointer) s.pointer = {x, y};
        if (std::abs(x - s.pointer->first) + std::abs(y - s.pointer->second) < kPointerMoved) return s.on;
        s.pointer = {x, y};
    }
    return Wake();
}

void SetQueueUp(bool up) { Get().queue_up = up; }

void OnPadRead(uint32_t user, rex::input::X_INPUT_STATE* state) {
    State& s = Get();
    if (user >= s.pads.size() || !state) return;
    PadWatch& pad = s.pads[user];
    input::Gamepad360 read = input::LoadGamepad(state->gamepad);
    const bool on = s.on;
    if (pad.Used(read.buttons, read.thumb_lx, read.thumb_ly)) {
        // while the host has the menus, it's theirs to end if they started it
        bool hosts = false;
        if (on && party_queue::Locked()) {
            std::lock_guard lock(s.mutex);
            hosts = s.rules.Asked();
        }
        if (!hosts) Wake();
    }
    const uint16_t shown = pad.Shown(read.buttons, on);
    if (!on && shown == read.buttons) return;
    read.buttons = shown;
    if (on) read.thumb_lx = read.thumb_ly = 0;
    input::StoreGamepad(read, state->gamepad);
}

void MixBlock(uint8_t* big_endian_planes) {
    State& s = Get();
    static Mixer mixer;
    const float volume = float(std::clamp(REXCVAR_GET(ambient_volume), 0, 100)) / 100.0f;
    s.played += mixer.Process(big_endian_planes, s.music, volume, s.ring);
}

std::shared_ptr<const Playing> Song() {
    State& s = Get();
    std::lock_guard lock(s.song_mutex);
    return s.song;
}

double SongTime() { return double(Get().played.load()) / audio::kMixRate; }

}  // namespace band3::ambient
