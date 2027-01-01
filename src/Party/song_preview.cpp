#include "song_preview.h"
#include <rex/logging.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include "song_preview_model.h"
#include "src/Ambient/ambient_game.h"
#include "src/Content/game_song_list.h"
#include "src/Game/SongMgr.h"
#include "src/Net/game_assets.h"
#include "src/Net/http_server.h"
#include "src/Video/song_audio.h"
#include "src/Video/video_decoder.h"

namespace band3::party_queue {

namespace {

using Result = SongPreview::Result;

// about 3 MB each; an empty one is a song without
constexpr size_t kKept = 16;
// Requests making or waiting for a clip. Each holds one of the web server's
// connections, which the pages need too.
constexpr int kMostAsking = 4;

std::string Make(const content::ListedSong& listed, bool& busy) {
    std::optional<ambient::SongChannels> channels;
    std::optional<songs::PreviewTimes> times;
    if (!http::RunOnGameThreadAndWait([&](PPCContext& ctx, uint8_t* base) {
            channels = ambient::ReadSongChannels(ctx, base, listed.song_id);
            times = songs::GetPreviewTimes(ctx, base, listed.song_id);
        })) {
        busy = true;
        return {};
    }
    std::string why;
    if (!channels || !times) {
        why = "the game doesn't have it";
    } else {
        video::SongAudioFile audio;
        std::string error;
        switch (video::PackageSongAudio(listed.shortname, audio, error)) {
            case video::SongAudioResult::kOk: {
                const auto ogg =
                    std::span<const uint8_t>(audio.mogg).subspan(std::min<size_t>(audio.ogg_offset, audio.mogg.size()));
                const PreviewWindow window = WindowOf(times->start_ms, times->end_ms);
                // from the start for a song shorter than its times say
                for (const double from : {window.from, 0.0}) {
                    PreviewClip clip(*channels, window.seconds);
                    video::DecodeOggVorbis(
                        ogg, window.seconds + 1,
                        [&clip](const video::AudioBlock& block) {
                            clip.Add(block.samples, block.channels, block.frames, block.rate);
                        },
                        error, [&clip] { return clip.Full(); }, from);
                    std::string wav = clip.Wav();
                    if (!wav.empty()) return wav;
                    if (window.from == 0) break;
                }
                why = error.empty() ? "it's silent" : error;
                break;
            }
            case video::SongAudioResult::kNotFound: why = "its audio wasn't found"; break;
            case video::SongAudioResult::kEncrypted: why = "it's encrypted"; break;
            case video::SongAudioResult::kFailed: why = error.empty() ? "its audio couldn't be read" : error; break;
        }
    }
    REXLOG_INFO("Party queue: no preview of {}: {}", listed.shortname, why);
    return {};
}

}  // namespace

SongPreview PreviewOf(const std::string& shortname) {
    static http::AssetCache kept{kKept};
    static std::mutex making;
    static std::atomic<int> asking{0};

    const auto known = [&]() -> std::optional<SongPreview> {
        auto asset = kept.Get(shortname);
        if (!asset) return std::nullopt;
        return SongPreview{asset->body.empty() ? Result::kNone : Result::kOk, std::move(asset->body)};
    };
    if (auto preview = known()) return *preview;

    struct Asking {
        const int others = asking.fetch_add(1);
        ~Asking() { asking.fetch_sub(1); }
    } mine;
    if (mine.others >= kMostAsking) return {Result::kBusy, {}};
    std::lock_guard lock(making);
    // somebody else may have asked for the same one
    if (auto preview = known()) return *preview;

    const std::vector<content::ListedSong> listed = content::LastGameSongs();
    const auto song = std::ranges::find(listed, shortname, &content::ListedSong::shortname);
    if (song == listed.end()) return {};
    bool busy = false;
    std::string wav = Make(*song, busy);
    if (busy) return {Result::kBusy, {}};
    kept.Put(shortname, {200, "audio/wav", wav});
    return {wav.empty() ? Result::kNone : Result::kOk, std::move(wav)};
}

}  // namespace band3::party_queue
