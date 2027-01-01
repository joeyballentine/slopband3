#include "ambient_dialog.h"
#include <imgui.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <vector>
#include "ambient.h"
#include "ambient_model.h"
#include "src/Launcher/launcher_style.h"
#include "src/Launcher/ui/theme.h"
#include "src/Video/visualizer.h"

namespace band3::ambient {

namespace {

// at 1280x720
constexpr float kMargin = 64, kTitleSize = 44, kArtistSize = 26, kHintSize = 20;
constexpr float kCardHeight = 92, kMaxCard = 900;
// how long it says how to leave
constexpr double kHintSeconds = 8;
constexpr float kFadeIn = 1.5f, kFadeOut = 0.4f;

ImU32 Faded(ImU32 color, float alpha) {
    const ImU32 a = ImU32(float(color >> IM_COL32_A_SHIFT) * std::clamp(alpha, 0.0f, 1.0f) + 0.5f);
    return (color & ~IM_COL32_A_MASK) | a << IM_COL32_A_SHIFT;
}

// readable over any picture
void Line(ImDrawList* dl, ImVec2 at, const launcher::ui::TextStyle& style, ImU32 color, float alpha,
          const std::string& text, float width) {
    const float off = std::max(1.0f, launcher::Px(2));
    launcher::ui::PaintText(dl, ImVec2(at.x + off, at.y + off), style, Faded(IM_COL32(0, 0, 0, 200), alpha), text, width);
    launcher::ui::PaintText(dl, at, style, Faded(color, alpha), text, width);
}

}  // namespace

struct AmbientDialog::State {
    float alpha = 0;
    std::chrono::steady_clock::time_point since{}, last{};
    // two take turns, so the one a paint in flight reads isn't freed
    std::array<std::unique_ptr<rex::ui::ImmediateTexture>, 2> textures;
    size_t current = 0;
    std::shared_ptr<const video::RgbFrame> frame;
    std::vector<uint8_t> rgba;
    std::shared_ptr<const Playing> song;
};

AmbientDialog::AmbientDialog(rex::ui::ImGuiDrawer* imgui_drawer, DrawerGetter drawer)
    : rex::ui::ImGuiDialog(imgui_drawer), drawer_(std::move(drawer)), state_(std::make_unique<State>()) {}

AmbientDialog::~AmbientDialog() = default;

void AmbientDialog::OnDraw(ImGuiIO& io) {
    State& s = *state_;
    const bool on = On();
    if (!on && s.alpha <= 0) return;
    if (io.DisplaySize.x < 1 || io.DisplaySize.y < 1) return;
    const auto now = std::chrono::steady_clock::now();
    if (s.alpha <= 0) {
        s.since = s.last = now;
        s.song = nullptr;
    }
    const float passed = std::min(0.1f, std::chrono::duration<float>(now - s.last).count());
    s.last = now;
    s.alpha = std::clamp(s.alpha + (on ? passed / kFadeIn : -passed / kFadeOut), on ? 0.001f : 0.0f, 1.0f);
    if (s.alpha <= 0) {
        // the next time starts from black
        s.textures = {};
        s.frame = nullptr;
        return;
    }

    if (on) {
        if (auto song = Song()) s.song = std::move(song);
        auto frame = visualizer::AmbientFrame(SongTime());
        rex::ui::ImmediateDrawer* drawer = drawer_ ? drawer_() : nullptr;
        if (frame && frame != s.frame && drawer && !frame->pixels.empty()) {
            s.rgba.resize(frame->pixels.size() * 4);
            for (size_t i = 0; i < frame->pixels.size(); i++) {
                const uint32_t p = frame->pixels[i];
                s.rgba[4 * i] = uint8_t(p >> 16);
                s.rgba[4 * i + 1] = uint8_t(p >> 8);
                s.rgba[4 * i + 2] = uint8_t(p);
                s.rgba[4 * i + 3] = 255;
            }
            s.current ^= 1;
            s.textures[s.current] = drawer->CreateTexture(frame->width, frame->height,
                                                          rex::ui::ImmediateTextureFilter::kLinear, false, s.rgba.data());
            s.frame = std::move(frame);
        }
    }

    const ImVec2 window = io.DisplaySize;
    launcher::SetScale(launcher::ScaleFor(window));
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddRectFilled(ImVec2(0, 0), window, Faded(IM_COL32_BLACK, s.alpha));
    if (rex::ui::ImmediateTexture* texture = s.textures[s.current].get()) {
        // 16:9 over all of the window, whatever's past its edges cut off
        const float wide = window.x / window.y / (16.0f / 9.0f);
        const float u = wide < 1 ? (1 - wide) / 2 : 0, v = wide > 1 ? (1 - 1 / wide) / 2 : 0;
        dl->AddImage(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(texture))), ImVec2(0, 0), window,
                     ImVec2(u, v), ImVec2(1 - u, 1 - v), Faded(IM_COL32_WHITE, s.alpha));
    }

    using launcher::Px;
    namespace ui = launcher::ui;
    const double seconds = std::chrono::duration<double>(now - s.since).count();
    const float left = Px(kMargin), top = Px(kMargin);
    if (s.song) {
        const ui::TextStyle title = ui::kPlain(kTitleSize), artist = ui::kPlain(kArtistSize);
        const float room = window.x - 2 * left;
        const float width = std::min({Px(kMaxCard), room, std::max(ui::TextWidth(title, s.song->title),
                                                                   ui::TextWidth(artist, s.song->artist)) + 1});
        const Card card = CardAt(seconds);
        const ImVec2 at(left + card.x * (room - width),
                        top + card.y * std::max(0.0f, window.y - 2 * top - Px(kCardHeight)));
        Line(dl, at, title, ui::color::kText, card.alpha * s.alpha, s.song->title, width);
        Line(dl, ImVec2(at.x, at.y + Px(kTitleSize * 1.25f)), artist, ui::color::kSoft, card.alpha * s.alpha,
             s.song->artist, width);
    }
    if (seconds < kHintSeconds) {
        const ui::TextStyle hint = ui::kPlain(kHintSize);
        const std::string text = "Press any button to return";
        const float alpha = float(std::min(1.0, kHintSeconds - seconds));
        Line(dl, ImVec2((window.x - ui::TextWidth(hint, text)) / 2, window.y - Px(44)), hint, ui::color::kSoft,
             alpha * s.alpha, text, 0);
    }
}

}  // namespace band3::ambient
