#include "phone_mic_server.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <charconv>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <fmt/format.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include "src/Audio/usb_mic_capture.h"
#include "src/Test/game_state.h"
#include "http_request.h"
#include "json.h"
#include "live_events.h"
#include "local_address.h"
#include "phone_mics.h"

namespace band3::phone_mics {

namespace {

constexpr char kCertificateFile[] = "web_server_certificate.bin";
// the song's clock is read every frame; past this the game has stopped drawing
constexpr double kMaxFrameMs = 100;

class GameSlots final : public Phones::Slots {
public:
    SlotUses Uses() override {
        SlotUses uses{};
        for (size_t i = 0; i < kParts; i++) {
            switch (audio::UsbMicSource(static_cast<int>(i))) {
                case audio::MicSource::kNone: uses[i] = SlotUse::kFree; break;
                case audio::MicSource::kDefaultDevice: uses[i] = SlotUse::kDefaultMic; break;
                case audio::MicSource::kChosenDevice: uses[i] = SlotUse::kChosenMic; break;
            }
        }
        return uses;
    }
    void Attach(int slot, std::shared_ptr<audio::phone_mic::Stream> stream) override {
        audio::AttachPhone(slot, std::move(stream));
    }
    void Detach(int slot) override { audio::DetachPhone(slot); }
};

std::mutex g_mutex;
GameSlots g_slots;
Phones g_phones{g_slots};
std::shared_ptr<net::tls::Server> g_tls;
std::string g_unavailable = "The web server is off";
std::atomic<double> g_lateness_ms{0};
std::atomic<double> g_sync_offset_ms{0};

std::string NewToken() {
    std::random_device random;
    std::string token;
    for (int i = 0; i < 4; i++) token += fmt::format("{:08x}", random());
    return token;
}

// with g_mutex held
void UpdateLateness() {
    const auto delays = g_phones.DelaysMs();
    const SlotUses uses = g_slots.Uses();
    std::optional<double> least;
    for (size_t i = 0; i < kParts; i++) {
        if (delays[i] > 0) {
            least = std::min(least.value_or(delays[i]), delays[i]);
        } else if (uses[i] == SlotUse::kChosenMic) {
            least = 0;
        }
    }
    g_lateness_ms = least.value_or(0);
}

// {"ok":..., "error":..., "token":..., "taken":[...], "song":{...} or null,
// "ms":..., "paused":..., "vocals":...}
std::string StateJson(std::string_view error, std::string_view token) {
    const test::GameStateSnapshot game = test::GameState::Get().Snapshot();
    const http::live::LiveState live = http::live::FromSnapshot(game);
    std::string taken;
    bool sings = false;
    {
        std::lock_guard lock(g_mutex);
        const auto parts = g_phones.Taken();
        for (size_t i = 0; i < kParts; i++) {
            if (!parts[i]) continue;
            if (!taken.empty()) taken += ',';
            taken += http::JsonString(PartName(static_cast<Part>(i)));
        }
        sings = g_phones.SlotOf(token).has_value();
    }
    std::string out = "{\"ok\":";
    out += error.empty() ? "true" : "false,\"error\":" + http::JsonString(error);
    if (sings) out += ",\"token\":" + http::JsonString(token);
    out += ",\"taken\":[" + taken + "],\"song\":";
    if (!live.in_game) return out + "null}";
    out += "{\"id\":" + http::JsonString(live.shortname) + ",\"title\":" + http::JsonString(live.title) +
           ",\"artist\":" + http::JsonString(live.artist) + "}";
    if (game.song_ms >= 0) {
        // where the song is as the singer hears it, which the calibration says
        double ms = game.song_ms + g_sync_offset_ms;
        if (!live.paused) {
            const std::chrono::duration<double, std::milli> since = std::chrono::steady_clock::now() - game.song_at;
            ms += std::clamp(since.count(), 0.0, kMaxFrameMs);
        }
        out += fmt::format(",\"ms\":{:.1f}", ms);
    }
    out += ",\"paused\":";
    out += live.paused ? "true" : "false";
    out += ",\"vocals\":" + http::JsonString(live.vocals) + "}";
    return out;
}

const char* ErrorCode(Phones::JoinResult result) {
    switch (result) {
        case Phones::JoinResult::kJoined: return "";
        case Phones::JoinResult::kPartTaken: return "taken";
        case Phones::JoinResult::kNoSlot: return "full";
        case Phones::JoinResult::kBadRate: return "rate";
        case Phones::JoinResult::kOff: return "off";
    }
    return "";
}

}

void Start(const std::string& address) {
    std::lock_guard lock(g_mutex);
    if (!audio::UsbMicsRunning()) {
        g_unavailable = "PC microphones are off (usb_mics)";
        return;
    }
    const auto* runtime = rex::Runtime::instance();
    if (!runtime) return;
    const std::string reached = address == "0.0.0.0" ? net::LocalAddress() : address;
    g_tls = net::tls::Open(runtime->user_data_root() / kCertificateFile, reached, g_unavailable);
    if (g_tls) {
        REXLOG_INFO("Phone microphones: on, at /sing");
    } else {
        REXLOG_WARN("Phone microphones: off: {}", g_unavailable);
    }
}

void Stop() {
    std::lock_guard lock(g_mutex);
    g_tls.reset();
    g_unavailable = "The web server is off";
}

std::string Unavailable() {
    std::lock_guard lock(g_mutex);
    return g_unavailable;
}

std::shared_ptr<net::tls::Server> Tls() {
    std::lock_guard lock(g_mutex);
    return g_tls;
}

std::string Api(std::string_view body) {
    const auto request = json::Parse(body);
    const std::string what = request ? (*request)["do"].Text() : std::string();
    std::string token = request ? (*request)["token"].Text() : std::string();
    if (what == "state") return StateJson("", token);
    if (what == "leave") {
        std::lock_guard lock(g_mutex);
        g_phones.Leave(token);
        UpdateLateness();
    } else if (what == "join") {
        const auto part = PartFromName((*request)["part"].Text());
        if (!part) return StateJson("part", token);
        const double rate = (*request)["rate"].Number();
        Phones::JoinResult result = Phones::JoinResult::kBadRate;
        if (rate >= audio::phone_mic::kMinRate && rate <= audio::phone_mic::kMaxRate) {
            std::lock_guard lock(g_mutex);
            // only the server names phones
            if (!g_phones.SlotOf(token)) token = NewToken();
            result = g_phones.Join(*part, static_cast<int>(rate), token, (*request)["take"].Bool(), Clock::now());
            UpdateLateness();
        }
        if (result == Phones::JoinResult::kJoined) {
            REXLOG_INFO("Phone microphones: a phone sings {}", PartName(*part));
        }
        return StateJson(ErrorCode(result), token);
    } else {
        return StateJson("request", token);
    }
    return StateJson("", token);
}

std::string Audio(std::string_view target, std::string_view samples) {
    const std::string token = http::QueryParam(target, "token").value_or("");
    const std::string at = http::QueryParam(target, "at").value_or("");
    uint64_t position = 0;
    const auto [end, problem] = std::from_chars(at.data(), at.data() + at.size(), position);
    if (at.empty() || problem != std::errc() || end != at.data() + at.size()) return StateJson("request", token);
    const double delay = std::atof(http::QueryParam(target, "delay").value_or("0").c_str());
    bool taken = false;
    {
        std::lock_guard lock(g_mutex);
        taken = g_phones.Audio(token, position, samples, delay, Clock::now());
        UpdateLateness();
    }
    return StateJson(taken ? "" : "gone", token);
}

bool Singing() {
    std::lock_guard lock(g_mutex);
    return std::ranges::contains(g_phones.Taken(), true);
}

void Allow(bool allowed) {
    std::lock_guard lock(g_mutex);
    g_phones.Allow(allowed);
    UpdateLateness();
}

void Tick() {
    std::lock_guard lock(g_mutex);
    g_phones.Expire(Clock::now());
    UpdateLateness();
}

double LatenessMs() { return g_lateness_ms; }

void NoteSyncOffset(double ms) { g_sync_offset_ms = ms; }

}
