// Checks src/Render/sharp_art.h, the game's textures painted larger: only the
// game's own art is recognised, each painting keeps its original's layout, and
// broken glass is no brighter than the original's. None of the game's art is
// here, so the stand-ins for it are drawn below.

#include <doctest/doctest.h>
#include <algorithm>
#include <cmath>
#include <vector>
#include "src/Render/sharp_art.h"

using namespace band3;
using namespace band3::render;

namespace {

uint32_t Rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a = 255) {
    return r | g << 8 | b << 16 | a << 24;
}

struct Pixel {
    int r, g, b, a;
};
// at x, y of the original, in its pixels
Pixel At(const Texture& t, float x, float y, int scale = 4) {
    const uint32_t p = t.rgba[size_t(y * float(scale)) * t.width + size_t(x * float(scale))];
    return {int(p & 255), int(p >> 8 & 255), int(p >> 16 & 255), int(p >> 24)};
}

double MeanLight(const std::vector<uint32_t>& rgba) {
    double sum = 0;
    for (const uint32_t p : rgba) sum += double((p & 255) + (p >> 8 & 255) + (p >> 16 & 255));
    return sum / double(rgba.size());
}

// two letters: a disc in the first cell and a bar in the second
constexpr int kFontSize = 512;
constexpr float kDiscX = 20.0f, kDiscY = 22.0f, kDiscRadius = 12.0f;
FontSheet DrawnFont() {
    FontSheet sheet;
    sheet.font.cell_w = 40;
    sheet.font.cell_h = 44;
    sheet.font.glyphs = {{'O', 0.0f, 0.0f, 1.0f, 1.0f}, {'I', 40.0f / kFontSize, 0.0f, 1.0f, 1.0f}};
    sheet.image = {kFontSize, kFontSize, std::vector<uint8_t>(kFontSize * kFontSize * 4, 255)};
    for (int y = 0; y < kFontSize; y++)
        for (int x = 0; x < kFontSize; x++) {
            const float cx = float(x) + 0.5f, cy = float(y) + 0.5f;
            const float disc = kDiscRadius - std::hypot(cx - kDiscX, cy - kDiscY);
            const float bar = std::min(4.0f - std::abs(cx - 60.0f), 14.0f - std::abs(cy - 22.0f));
            const float in = std::clamp(std::max(disc, bar) + 0.5f, 0.0f, 1.0f);
            sheet.image.rgba[(size_t(y) * kFontSize + x) * 4 + 3] = uint8_t(in * 255);
        }
    return sheet;
}
std::vector<uint32_t> Pixels(const http::Image& image) {
    std::vector<uint32_t> out(size_t(image.width) * image.height);
    for (size_t i = 0; i < out.size(); i++)
        out[i] = Rgba(image.rgba[i * 4], image.rgba[i * 4 + 1], image.rgba[i * 4 + 2], image.rgba[i * 4 + 3]);
    return out;
}

}  // namespace

TEST_CASE("art of another size or format is ruled out without its pixels") {
    CHECK(MayBeStockArt(256, 256, 18));   // the buttons, DXT1
    CHECK(MayBeStockArt(512, 512, 20));   // the main font, DXT4_5
    CHECK_FALSE(MayBeStockArt(256, 256, 6));
    CHECK_FALSE(MayBeStockArt(1024, 1024, 18));
}

TEST_CASE("a custom texture isn't taken for the game's") {
    CHECK(MatchStockArt(256, 256, std::vector<uint32_t>(256 * 256, Rgba(20, 200, 20))) ==
          SharpArt::kNone);
    // nor is one with pixels missing
    CHECK(MatchStockArt(256, 256, {}) == SharpArt::kNone);
}

TEST_CASE("every art belongs to one setting") {
    CHECK(PartOf(SharpArt::kGuitarButtons) == SharpPart::kStrikeline);
    CHECK(PartOf(SharpArt::kStrikelineBracket) == SharpPart::kStrikeline);
    CHECK(PartOf(SharpArt::kRails) == SharpPart::kRails);
    CHECK(PartOf(SharpArt::kBeatLines) == SharpPart::kRails);
    CHECK(PartOf(SharpArt::kGlassPair) == SharpPart::kHitEffects);
    CHECK(PartOf(SharpArt::kShockwave) == SharpPart::kHitEffects);
    CHECK(PartOf(SharpArt::kFont) == SharpPart::kText);
    CHECK(PartOf(SharpArt::kFontNumbers) == SharpPart::kText);
    CHECK(PartOf(SharpArt::kScoreboardFrame) == SharpPart::kScore);
    CHECK(PartOf(SharpArt::kCrowdLens) == SharpPart::kScore);
}

TEST_CASE("buttons keep each lane's row and colour") {
    const std::vector<uint32_t> stock(256 * 256, Rgba(160, 160, 160));
    const auto guitar = PaintSharpArt(SharpArt::kGuitarButtons, stock);
    const auto drums = PaintSharpArt(SharpArt::kDrumButtons, stock);
    REQUIRE(guitar);
    REQUIRE(drums);
    CHECK(guitar->width == 1024);
    CHECK(guitar->height == 1024);
    CHECK(ButtonRows(*guitar) == 5);
    CHECK(ButtonRows(*drums) == 4);
    // on the frame's left side, halfway up each row
    const auto frame = [](const Texture& t, int row, int rows) {
        return At(t, 14.0f, (float(row) + 0.5f) * 256.0f / float(rows));
    };
    const auto green = [](Pixel p) { return p.g > 2 * p.r && p.g > 2 * p.b; };
    const auto red = [](Pixel p) { return p.r > 2 * p.g && p.r > 2 * p.b; };
    const auto yellow = [](Pixel p) { return p.r > 2 * p.b && p.g > 2 * p.b && std::abs(p.r - p.g) < 40; };
    const auto blue = [](Pixel p) { return p.b > 2 * p.r && p.b > p.g; };
    const auto orange = [](Pixel p) { return p.r > 3 * p.g / 2 && p.g > 2 * p.b; };
    CHECK(green(frame(*guitar, 0, 5)));
    CHECK(red(frame(*guitar, 1, 5)));
    CHECK(yellow(frame(*guitar, 2, 5)));
    CHECK(blue(frame(*guitar, 3, 5)));
    CHECK(orange(frame(*guitar, 4, 5)));
    CHECK(red(frame(*drums, 0, 4)));
    CHECK(yellow(frame(*drums, 1, 4)));
    CHECK(blue(frame(*drums, 2, 4)));
    CHECK(green(frame(*drums, 3, 4)));
    // the bars between buttons stay the original's grey
    const Pixel bar = At(*guitar, 220.0f, 128.0f);
    CHECK(std::abs(bar.r - 160) <= 2);
    CHECK(bar.r == bar.g);
    CHECK(bar.g == bar.b);
}

TEST_CASE("only button sheets have rows of buttons") {
    CHECK(ButtonRows(Texture{}) == 0);
    const auto rails = PaintSharpArt(SharpArt::kRails, std::vector<uint32_t>(64 * 64, Rgba(90, 90, 90)));
    REQUIRE(rails);
    CHECK(ButtonRows(*rails) == 0);
}

TEST_CASE("broken glass throws less light than the original") {
    for (const auto& [art, size] : {std::pair{SharpArt::kGlassPair, 128}, {SharpArt::kGlass, 64}}) {
        const std::vector<uint32_t> stock(size_t(size) * size, Rgba(24, 24, 24));
        const auto glass = PaintSharpArt(art, stock);
        REQUIRE(glass);
        CHECK(MeanLight(glass->rgba) > 0.0);
        CHECK(MeanLight(glass->rgba) < MeanLight(stock) * 0.75);
    }
}

TEST_CASE("paired glass keeps to its two quarters") {
    const auto glass =
        PaintSharpArt(SharpArt::kGlassPair, std::vector<uint32_t>(128 * 128, Rgba(24, 24, 24)));
    REQUIRE(glass);
    for (float y = 0.5f; y < 64; y++)
        for (float x = 0.5f; x < 64; x++) {
            REQUIRE(At(*glass, 64 + x, y).r == 0);
            REQUIRE(At(*glass, x, 64 + y).r == 0);
        }
}

TEST_CASE("beat lines are thin and in the middle of their strip") {
    const auto lines = PaintSharpArt(SharpArt::kBeatLines, std::vector<uint32_t>(64 * 32));
    REQUIRE(lines);
    for (const float x : {8.0f, 40.0f, 56.0f}) {
        CHECK(At(*lines, x, 16.0f).a > 200);
        CHECK(At(*lines, x, 8.0f).a < 60);
        CHECK(At(*lines, x, 0.0f).a < 5);
        CHECK(At(*lines, x, 31.9f).a < 5);
    }
}

TEST_CASE("letters stay in place, with sharper edges") {
    const FontSheet font = DrawnFont();
    const std::vector<uint32_t> stock = Pixels(font.image);
    const auto painted = PaintSharpArt(SharpArt::kFont, stock, &font);
    REQUIRE(painted);
    CHECK(painted->width == 2048);
    CHECK(At(*painted, kDiscX, kDiscY).a == 255);
    CHECK(At(*painted, 60.0f, 22.0f).a == 255);
    CHECK(At(*painted, 40.0f, 22.0f).a == 0);
    CHECK(At(*painted, 200.0f, 200.0f).a == 0);
    // the disc's edge, within half of one of the original's pixels, all round
    for (int i = 0; i < 16; i++) {
        const float turn = float(i) * 0.3927f, x = std::cos(turn), y = std::sin(turn);
        CHECK(At(*painted, kDiscX + x * (kDiscRadius - 0.6f), kDiscY + y * (kDiscRadius - 0.6f)).a > 250);
        CHECK(At(*painted, kDiscX + x * (kDiscRadius + 0.6f), kDiscY + y * (kDiscRadius + 0.6f)).a < 5);
    }
}

TEST_CASE("text isn't painted without its font's glyphs") {
    CHECK(PaintSharpArt(SharpArt::kFont, std::vector<uint32_t>(512 * 512)) == nullptr);
}

TEST_CASE("a painted texture has mips down to one pixel, and a sampler that uses them") {
    const auto cap = PaintSharpArt(SharpArt::kGemCap, std::vector<uint32_t>(64 * 64));
    REQUIRE(cap);
    CHECK(cap->painted == SharpArt::kGemCap);
    REQUIRE(cap->mips.size() == 8);
    CHECK(cap->mips.back().size() == 1);
    TexSampler sampler;
    sampler.clamp_x = 2;
    SampleSharp(sampler);
    CHECK(sampler.clamp_x == 2);
    CHECK(sampler.mip == 1);
    CHECK(sampler.mip_max >= 8);
    CHECK(sampler.min_linear == 1);
}

TEST_CASE("art with the wrong number of pixels isn't painted") {
    CHECK(PaintSharpArt(SharpArt::kGemCap, std::vector<uint32_t>(16)) == nullptr);
    CHECK(PaintSharpArt(SharpArt::kNone, {}) == nullptr);
}
