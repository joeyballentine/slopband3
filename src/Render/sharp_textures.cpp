#include "src/Render/sharp_textures.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

#include "src/Launcher/ui/skin_images.h"
#include "src/Render/deferred_decode.h"
#include "src/Render/sharp_art.h"
#include "src/config.h"
#include "src/settings.h"

namespace band3::render {

struct SharpMatch {
    // a SharpArt once the texture's pixels have been compared
    std::atomic<int> art{-1};
    std::atomic<bool> queued{false};
};

namespace {

bool PartOn(SharpPart part) {
    switch (part) {
        case SharpPart::kStrikeline: return REXCVAR_GET(native_sharp_strikeline);
        case SharpPart::kRails: return REXCVAR_GET(native_sharp_rails);
        case SharpPart::kHitEffects: return REXCVAR_GET(native_sharp_hit_effects);
        case SharpPart::kText: return REXCVAR_GET(native_sharp_text);
        case SharpPart::kScore: return REXCVAR_GET(native_sharp_score);
    }
    return false;
}

bool AnyPartOn() {
    for (int i = 0; i < kNumSharpParts; i++)
        if (PartOn(SharpPart(i))) return true;
    return false;
}

class Painter {
public:
    static Painter& Get() {
        static Painter painter;
        return painter;
    }

    // `art`'s painted version; null if it couldn't be made, nothing if not yet
    std::optional<std::shared_ptr<const Texture>> Find(SharpArt art) {
        const std::lock_guard lock(mutex_);
        return painted_[size_t(art)];
    }

    void Queue(std::shared_ptr<const Texture> texture) {
        {
            const std::lock_guard lock(mutex_);
            waiting_.push_back(std::move(texture));
            if (!thread_.joinable())
                thread_ = std::jthread([this](std::stop_token stop) { Run(stop); });
        }
        wake_.notify_one();
    }

private:
    void Run(const std::stop_token& stop) {
#ifdef _WIN32
        SetThreadDescription(GetCurrentThread(), L"band3 sharp textures");
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
        for (;;) {
            std::shared_ptr<const Texture> texture;
            {
                std::unique_lock lock(mutex_);
                if (!wake_.wait(lock, stop, [&] { return !waiting_.empty(); })) return;
                texture = std::move(waiting_.front());
                waiting_.pop_front();
            }
            SharpMatch& match = *texture->sharp;
            EnsureRgba(*texture);
            if (match.art < 0)
                match.art = int(MatchStockArt(texture->width, texture->height, texture->rgba));
            const SharpArt art = SharpArt(match.art.load());
            if (art != SharpArt::kNone && PartOn(PartOf(art)) && !Find(art)) {
                std::shared_ptr<const Texture> made = Paint(art, texture->rgba);
                const std::lock_guard lock(mutex_);
                painted_[size_t(art)] = std::move(made);
            }
            match.queued = false;
        }
    }

    std::shared_ptr<const Texture> Paint(SharpArt art, const std::vector<uint32_t>& stock) {
        if (PartOf(art) != SharpPart::kText) return PaintSharpArt(art, stock);
        const launcher::ui::GameFiles files(GameDataRoot());
        const auto load = [&](std::string_view path) -> std::optional<FontSheet> {
            const auto file = files.Read(path);
            const auto raw = file ? milo::Decompress(*file) : std::nullopt;
            if (!raw) return std::nullopt;
            auto font = milo::FindFont(*raw);
            auto image = milo::FindBitmap(*raw);
            if (!font || !image) return std::nullopt;
            return FontSheet{std::move(*font), std::move(*image)};
        };
        if (!display_font_) display_font_ = load(kDisplayFontMilo);
        const std::optional<FontSheet> own = load(FontMilo(art));
        return PaintSharpArt(art, stock, own ? &*own : nullptr,
                             display_font_ ? &*display_font_ : nullptr);
    }

    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::deque<std::shared_ptr<const Texture>> waiting_;
    std::array<std::optional<std::shared_ptr<const Texture>>, kNumSharpArts> painted_;
    std::optional<FontSheet> display_font_;
    std::jthread thread_;
};

}  // namespace

void WatchForStockArt(Texture& texture) {
    if (MayBeStockArt(texture.width, texture.height, texture.format))
        texture.sharp = std::make_shared<SharpMatch>();
}

std::shared_ptr<const Texture> SharpVersion(std::shared_ptr<const Texture> texture) {
    if (!texture || !texture->sharp) return texture;
    SharpMatch& match = *texture->sharp;
    const int art = match.art;
    if (art == int(SharpArt::kNone)) return texture;
    if (art < 0 ? !AnyPartOn() : !PartOn(PartOf(SharpArt(art)))) return texture;
    if (art > 0)
        if (auto painted = Painter::Get().Find(SharpArt(art))) return *painted ? *painted : texture;
    if (!match.queued.exchange(true)) Painter::Get().Queue(texture);
    return texture;
}

}  // namespace band3::render
