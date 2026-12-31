#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "src/Net/milo.h"
#include "src/Render/scene_capture.h"

// The game's highway, hit effect, text and score textures painted again at
// four times their size (native_sharp_strikeline and the others). Each keeps
// its original's layout, so the game's meshes, colours and animations go on as
// they were. Only the game's own art is replaced: a texture is recognised by
// its pixels, and a custom one stays as it is. Nothing here needs the game.

namespace band3::render {

// one for each setting
enum class SharpPart : uint8_t { kStrikeline, kRails, kHitEffects, kText, kScore };
inline constexpr int kNumSharpParts = 5;

enum class SharpArt : uint8_t {
    kNone,
    // kStrikeline
    kGuitarButtons,
    kDrumButtons,
    kStrikelineBracket,
    // kRails
    kRails,
    kBeatLines,
    // kHitEffects
    kGlassPair,
    kGlass,
    kGemCap,
    kSpark,
    kSparksVertical,
    kSmoke,
    kShockwave,
    // kText
    kFont,
    kFontOutline,
    kFontNumbers,
    // kScore
    kScoreboardFrame,
    kScoreboardLens,
    kStarFrame,
    kStarGold,
    kStarDisc,
    kStreakBack,
    kStreakPlate,
    kStreakPlateGold,
    kStreakLens,
    kStreakBackVocals,
    kStreakLensVocals,
    kCrowdFrame,
    kCrowdLens,
};
inline constexpr int kNumSharpArts = int(SharpArt::kCrowdLens) + 1;

SharpPart PartOf(SharpArt art);

// whether any of the game's art has this size and Xenos format; if not, a
// texture needn't be decoded to know that it isn't
bool MayBeStockArt(uint32_t width, uint32_t height, uint32_t format);

// which of the game's art these pixels are (level 0, R in the low byte)
SharpArt MatchStockArt(uint32_t width, uint32_t height, const std::vector<uint32_t>& rgba);

// a font's glyphs and its sheet
struct FontSheet {
    milo::Font font;
    http::Image image;
};

// the milo which a kText sheet is from, in the game's files; empty for others
std::string_view FontMilo(SharpArt art);
// the same typeface in larger letters
inline constexpr std::string_view kDisplayFontMilo =
    "ui/resource/fonts/gen/pentatonic_display.milo_xbox";

// `art` again from its own pixels, with mips. A kText sheet needs `font`, its
// glyphs, and takes the shapes of `display`'s letters where it has them.
std::shared_ptr<const Texture> PaintSharpArt(SharpArt art, const std::vector<uint32_t>& stock,
                                             const FontSheet* font = nullptr,
                                             const FontSheet* display = nullptr);

// how many rows of strikeline buttons, a lane each, a painted texture has; 0 if
// it isn't of them
int ButtonRows(const Texture& texture);

// the sampler for a painted texture: the game's own may have no mips
void SampleSharp(TexSampler& sampler);

}  // namespace band3::render
