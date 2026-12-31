#include "src/Render/sharp_art.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

#include "src/Render/sample_model.h"

namespace band3::render {

namespace {

constexpr int kScale = 4;
constexpr float kPi = std::numbers::pi_v<float>;

struct StockArt {
    SharpArt art;
    uint32_t width, height;
    uint64_t hash;  // HashPixels
};

// The second of a pair is Rock Band 3 Deluxe's copy, its "rock band 3" skin:
// the same picture compressed again.
constexpr StockArt kStock[] = {
    {SharpArt::kGuitarButtons, 256, 256, 0xd84c98e8201c4ef1},
    {SharpArt::kGuitarButtons, 256, 256, 0xbdd3541e4a0403c8},
    {SharpArt::kDrumButtons, 256, 256, 0x28c92a97dca7d7ef},
    {SharpArt::kDrumButtons, 256, 256, 0x20d3e6eb300e7a60},
    {SharpArt::kStrikelineBracket, 64, 64, 0x3e82cf728f0f8250},
    {SharpArt::kStrikelineBracket, 64, 64, 0xcb68df15c18dc928},
    {SharpArt::kRails, 64, 64, 0xd9f48ce5f24ea2a4},
    {SharpArt::kRails, 64, 64, 0xfe343df2d52eae6c},
    {SharpArt::kBeatLines, 64, 32, 0x951a95557138d2a5},
    {SharpArt::kBeatLines, 64, 32, 0x7120151a262dd935},
    {SharpArt::kGlassPair, 128, 128, 0x813ec4efff1911cf},
    {SharpArt::kGlassPair, 128, 128, 0xf4488c0ceba3bc3e},
    {SharpArt::kGlass, 64, 64, 0x449e78cbe094b47a},
    {SharpArt::kGlass, 64, 64, 0x973fdf94649be7ea},
    {SharpArt::kGemCap, 64, 64, 0x8038fd284a54cf5b},
    {SharpArt::kGemCap, 64, 64, 0xe92485552dbe3b28},
    {SharpArt::kSpark, 64, 64, 0xf6567a3687097b80},
    {SharpArt::kSpark, 64, 64, 0xbdad786f8002c009},
    {SharpArt::kSparksVertical, 128, 128, 0xe7747e7ca77b9ef4},
    {SharpArt::kSparksVertical, 128, 128, 0x09b857687022d3b0},
    {SharpArt::kSmoke, 64, 64, 0x90308be89160069b},
    {SharpArt::kShockwave, 256, 256, 0x8a170bd47e23dd06},
    {SharpArt::kShockwave, 256, 256, 0x10bbd007b47824b5},
    {SharpArt::kFont, 512, 512, 0xf23685efe8a8a718},
    {SharpArt::kFontOutline, 512, 512, 0xd56a77063cee043a},
    {SharpArt::kFontNumbers, 256, 128, 0x058233a300f7bf2d},
    {SharpArt::kScoreboardFrame, 256, 64, 0x3af373469c586fd6},
    {SharpArt::kScoreboardFrame, 256, 64, 0xb41e67578fef8a92},
    {SharpArt::kScoreboardLens, 256, 64, 0xa670e37ae0119c26},
    {SharpArt::kScoreboardLens, 256, 64, 0x5f8869b1768b8fdb},
    {SharpArt::kStarFrame, 64, 64, 0xff3f772022d970d4},
    {SharpArt::kStarGold, 64, 64, 0x59e7bdc61990b5b6},
    {SharpArt::kStarDisc, 128, 128, 0x06cf33e432d105b4},
    {SharpArt::kStreakBack, 128, 64, 0xa971a6261855f44b},
    {SharpArt::kStreakBack, 128, 64, 0x943287c458f43a62},
    {SharpArt::kStreakPlate, 128, 64, 0x54aff6eeeb24a7a2},
    {SharpArt::kStreakPlate, 128, 64, 0x1ab24685ccb0c7c1},
    {SharpArt::kStreakPlateGold, 128, 64, 0x2adcae761ef0cfa8},
    {SharpArt::kStreakLens, 128, 64, 0x3c5fbbc282266cb3},
    {SharpArt::kStreakLens, 128, 64, 0x5760dcb57bb73b49},
    {SharpArt::kStreakBackVocals, 64, 64, 0x0e48cf04a1e5a71f},
    {SharpArt::kStreakBackVocals, 64, 64, 0xdbbf35fd4818771a},
    {SharpArt::kStreakLensVocals, 64, 64, 0x7d3d8e79cb0374c1},
    {SharpArt::kStreakLensVocals, 64, 64, 0xf0aa13ab3e6e6b6d},
    {SharpArt::kCrowdFrame, 64, 512, 0x52ccb52ce6991c59},
    {SharpArt::kCrowdFrame, 64, 512, 0x61fc460b39ad15ee},
    {SharpArt::kCrowdLens, 64, 512, 0xb8c5d48021da0373},
    {SharpArt::kCrowdLens, 64, 512, 0x8b6df8808ffe9b90},
};

// FNV-1a over the RGBA bytes
uint64_t HashPixels(const std::vector<uint32_t>& rgba) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (const uint32_t p : rgba)
        for (int i = 0; i < 4; i++) h = (h ^ (p >> (8 * i) & 255)) * 0x100000001b3ull;
    return h;
}

struct V2 {
    float x = 0, y = 0;
};

struct V3 {
    float x = 0, y = 0, z = 0;
    V3() = default;
    explicit constexpr V3(float all) : x(all), y(all), z(all) {}
    constexpr V3(float a, float b, float c) : x(a), y(b), z(c) {}
    friend constexpr V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend constexpr V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    friend constexpr V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
};

float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Normalize(V3 a) { return a * (1.0f / std::max(std::sqrt(Dot(a, a)), 1e-6f)); }
float Saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }
float Mix(float a, float b, float t) { return a + (b - a) * t; }
V3 Mix(V3 a, V3 b, float t) { return a + (b - a) * t; }
float Smoothstep(float a, float b, float v) {
    const float t = Saturate((v - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}
// a line `width` wide, `d` from its middle
float Bell(float d, float width) { return std::exp(-(d / width) * (d / width)); }

// gem.hlsli's GemNoise
float Noise(V3 p) {
    const auto hash = [](float x, float y, float z) {
        const uint32_t kx = 1597334673u, ky = 3812015801u, kz = 2798796415u;
        const uint32_t n =
            (uint32_t(int32_t(x)) * kx ^ uint32_t(int32_t(y)) * ky ^ uint32_t(int32_t(z)) * kz) *
            kx;
        const auto unit = [](uint32_t v) { return float(v) * (2.0f / 4294967295.0f) - 1.0f; };
        return V3(unit(n * kx), unit(n * ky), unit(n * kz));
    };
    const V3 i(std::floor(p.x), std::floor(p.y), std::floor(p.z));
    const V3 f = p - i;
    const auto ease = [](float v) { return v * v * v * (v * (v * 6.0f - 15.0f) + 10.0f); };
    float c[8];
    for (int k = 0; k < 8; k++) {
        const V3 o(float(k & 1), float(k >> 1 & 1), float(k >> 2));
        c[k] = Dot(hash(i.x + o.x, i.y + o.y, i.z + o.z), f - o);
    }
    const float u = ease(f.x), v = ease(f.y), w = ease(f.z);
    return Mix(Mix(Mix(c[0], c[1], u), Mix(c[2], c[3], u), v),
               Mix(Mix(c[4], c[5], u), Mix(c[6], c[7], u), v), w);
}

// one channel, 0..1
struct Plane {
    int w = 0, h = 0;
    std::vector<float> v;

    Plane() = default;
    Plane(int width, int height, float fill = 0.0f)
        : w(width), h(height), v(size_t(width) * height, fill) {}
    float& At(int x, int y) { return v[size_t(y) * w + x]; }
    float At(int x, int y) const { return v[size_t(y) * w + x]; }
    float Clamped(int x, int y) const {
        return At(std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1));
    }
    float OrZero(int x, int y) const { return x < 0 || y < 0 || x >= w || y >= h ? 0.0f : At(x, y); }
    float Mean() const {
        double sum = 0;
        for (const float p : v) sum += p;
        return v.empty() ? 0.0f : float(sum / double(v.size()));
    }
    // at x, y in pixels, their centres at .5
    float Linear(float x, float y) const {
        x -= 0.5f;
        y -= 0.5f;
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        const float fx = x - float(x0), fy = y - float(y0);
        return Mix(Mix(Clamped(x0, y0), Clamped(x0 + 1, y0), fx),
                   Mix(Clamped(x0, y0 + 1), Clamped(x0 + 1, y0 + 1), fx), fy);
    }
    // Catmull-Rom, 0 outside
    float Cubic(float x, float y) const {
        x -= 0.5f;
        y -= 0.5f;
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        const auto weights = [](float t, float out[4]) {
            out[0] = 0.5f * t * (-1.0f + t * (2.0f - t));
            out[1] = 0.5f * (2.0f + t * t * (-5.0f + 3.0f * t));
            out[2] = 0.5f * t * (1.0f + t * (4.0f - 3.0f * t));
            out[3] = 0.5f * t * t * (t - 1.0f);
        };
        float wx[4], wy[4], sum = 0;
        weights(x - float(x0), wx);
        weights(y - float(y0), wy);
        for (int j = 0; j < 4; j++)
            for (int i = 0; i < 4; i++) sum += wx[i] * wy[j] * OrZero(x0 - 1 + i, y0 - 1 + j);
        return sum;
    }
};

// `wrap_x`: the left and right edges meet
Plane Blur(const Plane& in, float sigma_x, float sigma_y, bool wrap_x = false) {
    const auto kernel = [](float sigma) {
        const int r = int(std::ceil(sigma * 3.0f));
        std::vector<float> k(size_t(r) * 2 + 1);
        float sum = 0;
        for (int i = -r; i <= r; i++) sum += k[size_t(i + r)] = std::exp(-0.5f * float(i * i) / (sigma * sigma));
        for (float& w : k) w /= sum;
        return k;
    };
    Plane mid = in;
    if (sigma_x > 0) {
        const std::vector<float> k = kernel(sigma_x);
        const int r = int(k.size() / 2);
        for (int y = 0; y < in.h; y++)
            for (int x = 0; x < in.w; x++) {
                float sum = 0;
                for (int i = -r; i <= r; i++) {
                    const int at = wrap_x ? ((x + i) % in.w + in.w) % in.w : std::clamp(x + i, 0, in.w - 1);
                    sum += k[size_t(i + r)] * in.At(at, y);
                }
                mid.At(x, y) = sum;
            }
    }
    if (sigma_y <= 0) return mid;
    Plane out(in.w, in.h);
    const std::vector<float> k = kernel(sigma_y);
    const int r = int(k.size() / 2);
    for (int y = 0; y < in.h; y++)
        for (int i = -r; i <= r; i++) {
            const float weight = k[size_t(i + r)];
            const float* from = &mid.v[size_t(std::clamp(y + i, 0, in.h - 1)) * in.w];
            float* to = &out.v[size_t(y) * in.w];
            for (int x = 0; x < in.w; x++) to[x] += weight * from[x];
        }
    return out;
}

// colour (not multiplied by its alpha) and alpha
struct Picture {
    Plane r, g, b, a;

    Picture(int w, int h) : r(w, h), g(w, h), b(w, h), a(w, h) {}
    Picture(int w, int h, const std::vector<uint32_t>& rgba) : Picture(w, h) {
        for (size_t i = 0; i < a.v.size(); i++) {
            r.v[i] = float(rgba[i] & 255) / 255.0f;
            g.v[i] = float(rgba[i] >> 8 & 255) / 255.0f;
            b.v[i] = float(rgba[i] >> 16 & 255) / 255.0f;
            a.v[i] = float(rgba[i] >> 24) / 255.0f;
        }
    }
    int Width() const { return a.w; }
    int Height() const { return a.h; }
    V3 Colour(int x, int y) const { return {r.At(x, y), g.At(x, y), b.At(x, y)}; }
    void Set(int x, int y, V3 c, float alpha) {
        r.At(x, y) = c.x;
        g.At(x, y) = c.y;
        b.At(x, y) = c.z;
        a.At(x, y) = alpha;
    }
    // the light it adds to a picture, on average
    float Light() const {
        double sum = 0;
        for (size_t i = 0; i < a.v.size(); i++) sum += double(r.v[i] + g.v[i] + b.v[i]) * a.v[i];
        return a.v.empty() ? 0.0f : float(sum / double(a.v.size()) / 3.0);
    }
};

// a kScale times larger picture of `f(x, y, set)`'s, x and y in the stock
// texture's pixels
template <typename F>
Picture Paint(int stock_w, int stock_h, F f) {
    Picture out(stock_w * kScale, stock_h * kScale);
    for (int y = 0; y < out.Height(); y++)
        for (int x = 0; x < out.Width(); x++) {
            const auto [c, alpha] =
                f((float(x) + 0.5f) / kScale, (float(y) + 0.5f) / kScale, x, y);
            out.Set(x, y, c, alpha);
        }
    return out;
}

using Texel = std::pair<V3, float>;

// `stock` kScale times larger, smooth: blurred by `sigma` of the new pixels
Picture Enlarge(const Picture& stock, float sigma) {
    Picture weighted = stock;
    for (size_t i = 0; i < stock.a.v.size(); i++) {
        weighted.r.v[i] *= stock.a.v[i];
        weighted.g.v[i] *= stock.a.v[i];
        weighted.b.v[i] *= stock.a.v[i];
    }
    const auto larger = [&](const Plane& p) {
        Plane out(p.w * kScale, p.h * kScale);
        for (int y = 0; y < out.h; y++)
            for (int x = 0; x < out.w; x++)
                out.At(x, y) = p.Linear((float(x) + 0.5f) / kScale, (float(y) + 0.5f) / kScale);
        return Blur(out, sigma, sigma);
    };
    Picture out(stock.Width() * kScale, stock.Height() * kScale);
    out.a = larger(stock.a);
    out.r = larger(weighted.r);
    out.g = larger(weighted.g);
    out.b = larger(weighted.b);
    for (size_t i = 0; i < out.a.v.size(); i++) {
        const float alpha = std::max(out.a.v[i], 1e-3f);
        out.r.v[i] /= alpha;
        out.g.v[i] /= alpha;
        out.b.v[i] /= alpha;
    }
    return out;
}

// from a distance in the stock texture's pixels, inside positive, to coverage
float Cover(float d) { return Saturate(d * kScale + 0.5f); }

// distance to a rounded box, inside negative
float RoundBox(float x, float y, V2 low, V2 high, float r) {
    const float qx = std::abs(x - (low.x + high.x) * 0.5f) - (high.x - low.x) * 0.5f + r;
    const float qy = std::abs(y - (low.y + high.y) * 0.5f) - (high.y - low.y) * 0.5f + r;
    return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

// distance to an ellipse, about, inside positive
float Ellipse(float x, float y, float cx, float cy, float rx, float ry) {
    const float q = std::hypot((x - cx) / rx, (y - cy) / ry);
    const float slope =
        std::hypot((x - cx) / (rx * rx), (y - cy) / (ry * ry)) / std::max(q, 1e-4f);
    return (1.0f - q) / std::max(slope, 1e-4f);
}

// distance to a closed outline, inside positive
float Outline(float x, float y, const V2* points, int n) {
    float nearest = 1e9f;
    bool inside = false;
    for (int i = 0; i < n; i++) {
        const V2 a = points[i], b = points[(i + 1) % n];
        const float ex = b.x - a.x, ey = b.y - a.y, wx = x - a.x, wy = y - a.y;
        const float along = Saturate((wx * ex + wy * ey) / (ex * ex + ey * ey));
        nearest = std::min(nearest, std::hypot(wx - ex * along, wy - ey * along));
        if ((a.y > y) != (b.y > y) && x < ex * wy / ey + a.x) inside = !inside;
    }
    return inside ? nearest : -nearest;
}

float Star(float x, float y, float cx, float cy, float radius, float inner) {
    V2 points[10];
    for (int i = 0; i < 10; i++) {
        const float r = i % 2 ? radius * inner : radius, turn = float(i) * kPi / 5.0f;
        points[i] = {cx + r * std::sin(turn), cy - r * std::cos(turn)};
    }
    return Outline(x, y, points, 10);
}

// ---- the strikeline

struct Lacquer {
    V3 deep, body, hot;
};
constexpr Lacquer kGreen{{.010f, .155f, .004f}, {.14f, .73f, .05f}, {.58f, 1.0f, .34f}};
constexpr Lacquer kRed{{.165f, .002f, .004f}, {.78f, .09f, .14f}, {1.0f, .42f, .54f}};
constexpr Lacquer kYellow{{.215f, .200f, .006f}, {.80f, .73f, .10f}, {1.0f, .90f, .34f}};
constexpr Lacquer kBlue{{.004f, .08f, .16f}, {.03f, .42f, .76f}, {.26f, .66f, 1.0f}};
constexpr Lacquer kOrange{{.205f, .100f, .002f}, {.86f, .38f, .01f}, {1.0f, .66f, .28f}};
constexpr Lacquer kGuitarRows[] = {kGreen, kRed, kYellow, kBlue, kOrange};
constexpr Lacquer kDrumRows[] = {kRed, kYellow, kBlue, kGreen};

// the guitar sheet's row; the drums' has the same button, stretched
constexpr float kButtonRow = 51.2f;
// right of the buttons are the bars between them, each row's the same all down
constexpr float kButtonBarsAt = 198.0f;

float ButtonFrame(float x, float y) { return RoundBox(x, y, {11.5f, 1.8f}, {180.0f, 47.4f}, 4.5f); }
float ButtonGlass(float x, float y) {
    return std::min(RoundBox(x, y, {17.5f, 14.6f}, {174.0f, 28.2f}, 2.2f),
                    RoundBox(x, y, {17.5f, 30.4f}, {174.0f, 43.0f}, 2.2f));
}
float ButtonHeight(float x, float y) {
    return Smoothstep(0.0f, 4.0f, -ButtonFrame(x, y)) * 4.2f -
           Smoothstep(-2.2f, 1.6f, -ButtonGlass(x, y)) * 3.4f;
}

// x and y in kButtonRow's pixels
V3 Button(const Lacquer& palette, float x, float y) {
    constexpr float kEdge = 0.25f, kStep = 0.6f;
    const V3 n = Normalize({ButtonHeight(x - kStep, y) - ButtonHeight(x + kStep, y),
                            ButtonHeight(x, y + kStep) - ButtonHeight(x, y - kStep), 1.5f * kStep});
    const float frame = Saturate(0.5f - ButtonFrame(x, y) / kEdge);
    const float glass_at = ButtonGlass(x, y);
    const float glass = Saturate(0.5f - glass_at / kEdge);
    const V3 housing = V3(0.018f, 0.019f, 0.023f) + V3(0.05f * Bell(y - 49.3f, 0.7f));

    const float slope = Smoothstep(4.0f, 40.0f, y);
    const float key =
        std::pow(Saturate(Dot(n, Normalize({-0.25f, 0.62f, 0.74f}))), 9.0f);
    const float fill = Saturate(Dot(n, Normalize({0.1f, -0.35f, 0.93f})));
    const V3 lacquer = palette.body * (Mix(0.78f, 1.18f, slope) * (0.62f + 0.42f * fill)) +
                       palette.hot * (key * 0.42f) + V3(0.34f * std::pow(key, 5.0f));

    const float across = (x - 95.7f) / 78.0f, down = (y - 29.0f) / 14.0f;
    const float sheen = Smoothstep(0.35f, 1.0f, std::sin(across * 2.2f + down * 0.55f + 0.9f)) *
                        Smoothstep(3.0f, -1.0f, y - 20.0f);
    const V3 inside = palette.deep * (0.8f + 0.4f * Smoothstep(0.0f, 5.0f, -glass_at)) +
                      (palette.hot * 0.5f + V3(0.5f)) * (0.055f * sheen);
    return Mix(Mix(housing, lacquer, frame), inside, glass);
}

Picture PaintButtons(const Picture& stock, const Lacquer* rows, int count) {
    const float row_h = float(stock.Height()) / float(count);
    // the bars' profile across each row, from its middle
    Plane bars(stock.Width(), count);
    for (int row = 0; row < count; row++)
        for (int x = 0; x < stock.Width(); x++) {
            const int from = int((float(row) + 0.3f) * row_h), to = int((float(row) + 0.7f) * row_h);
            float sum = 0;
            for (int y = from; y < to; y++) sum += stock.g.At(x, y);
            bars.At(x, row) = sum / float(to - from);
        }
    return Paint(stock.Width(), stock.Height(), [&](float x, float y, int, int) -> Texel {
        const int row = std::min(int(y / row_h), count - 1);
        if (x >= kButtonBarsAt) return {V3(bars.Cubic(x, float(row) + 0.5f)), 1.0f};
        return {Button(rows[row], x, (y - float(row) * row_h) * kButtonRow / row_h), 1.0f};
    });
}

// The plate under the buttons: a dark cylinder, a chrome band across it, and
// the grey bars at its right. Each of them only changes across, so its rows
// are averaged and the edges between them drawn sharp.
Picture PaintBracket(const Picture& stock) {
    constexpr int kEdges[] = {0, 53, 61, 64};
    Plane profile(stock.Width(), 3);
    for (int band = 0; band < 3; band++)
        for (int x = 0; x < stock.Width(); x++) {
            float sum = 0;
            for (int y = kEdges[band]; y < kEdges[band + 1]; y++) sum += stock.g.At(x, y);
            profile.At(x, band) = sum / float(kEdges[band + 1] - kEdges[band]);
        }
    const Plane smooth = Blur(profile, 0.8f, 0.0f);
    return Paint(stock.Width(), stock.Height(), [&](float x, float y, int, int) -> Texel {
        const Plane& from = x < 55.0f ? smooth : profile;
        const auto at = [&](int band) { return from.Linear(x, float(band) + 0.5f); };
        float c = Mix(at(0), at(1), Cover(y - 53.0f));
        c = Mix(c, at(2), Cover(y - 61.0f));
        // light caught on the band's edges
        const float band = Cover(y - 53.0f) * Cover(61.0f - y) * (x < 49.0f ? 1.0f : 0.0f);
        c += band * (0.22f * Bell(y - 54.2f, 0.7f) - 0.12f * Bell(y - 60.3f, 0.7f));
        return {V3(Saturate(c)), 1.0f};
    });
}

// ---- the rails and the beat lines

V3 Chrome(V3 n, V3 from_eye) {
    const V3 to = Normalize(from_eye);
    const V3 r = to - n * (2.0f * Dot(to, n));
    const float sky = Smoothstep(-0.15f, 0.75f, r.z), horizon = Bell(r.z - 0.30f, 0.2f);
    return Mix(V3(0.045f, 0.048f, 0.056f), V3(0.30f, 0.305f, 0.32f), sky) +
           V3(0.42f, 0.425f, 0.44f) * (horizon * 0.6f);
}

// a lip beside the track, a groove, then a round bar
Picture PaintRails(const Picture& stock) {
    // how the light falls along the rail, 1 at its brightest
    std::vector<float> along(size_t(stock.Height()));
    float most = 0;
    for (int y = 0; y < stock.Height(); y++) {
        for (int x = 4; x < 60; x++) along[size_t(y)] += stock.g.At(x, y);
        most = std::max(most, along[size_t(y)]);
    }
    Plane light(1, stock.Height());
    for (int y = 0; y < stock.Height(); y++) light.At(0, y) = along[size_t(y)] / most;
    light = Blur(light, 0.0f, 1.0f);
    return Paint(stock.Width(), stock.Height(), [&](float x, float y, int, int) -> Texel {
        const float across = 1.0f - x / 64.0f;  // 0 at the track
        const float lip = (across - 0.11f) / 0.10f, bar = (across - 0.68f) / 0.30f;
        const float on_lip = Cover((1.0f - std::abs(lip)) * 6.4f);
        const float on_bar = Cover((1.0f - std::abs(bar)) * 19.2f);
        const float nx = std::clamp(on_bar > 0.5f ? bar : lip, -1.0f, 1.0f) * 0.94f;
        const V3 n(nx, 0.0f, std::sqrt(1.0f - nx * nx));
        const V3 metal = Chrome(n, {0.0f, 0.8f, -0.6f}) * 0.9f + V3(0.30f * Bell(nx + 0.30f, 0.2f));
        const V3 c = Mix(V3(0.010f, 0.011f, 0.014f), metal, std::max(on_lip, on_bar));
        return {c * light.Linear(0.5f, y), 1.0f};
    });
}

// Four cells across, one a line. The meshes that draw them differ in how wide
// a strip each covers, so each cell's line does too.
Picture PaintBeatLines() {
    struct Line {
        float core, line, glow;
    };
    constexpr Line kBeat{0.17f, 0.45f, 0.12f}, kHalf{0.09f, 0.45f, 0.08f}, kBar{0.24f, 0.70f, 0.20f};
    // the material draws them at half strength
    constexpr float kMaterialAlpha = 0.5f;
    return Paint(64, 32, [&](float x, float y, int, int) -> Texel {
        const Line& l = x < 32.0f ? kBeat : x < 48.0f ? kHalf : kBar;
        const float v = std::abs(y / 16.0f - 1.0f), soft = 1.0f / 64.0f;
        const float core = 1.0f - Smoothstep(l.core - soft, l.core + soft, v);
        const float glow = std::exp(-v * 4.0f) * (1.0f - v);
        return {V3(0.80f, 0.83f, 0.88f), Saturate((core * l.line + glow * l.glow) / kMaterialAlpha)};
    });
}

// ---- what a hit throws off

// the outlines of the game's two pieces of broken glass, 0 to 1
constexpr V2 kShardA[] = {
    {0.039f, 0.215f}, {0.156f, 0.188f}, {0.281f, 0.242f}, {0.391f, 0.039f}, {0.527f, 0.023f},
    {0.684f, 0.109f}, {0.703f, 0.203f}, {0.801f, 0.203f}, {0.898f, 0.312f}, {0.965f, 0.352f},
    {0.953f, 0.762f}, {0.879f, 0.750f}, {0.801f, 0.781f}, {0.723f, 0.801f}, {0.703f, 0.918f},
    {0.508f, 0.965f}, {0.273f, 0.918f}, {0.266f, 0.801f}, {0.281f, 0.645f}, {0.176f, 0.566f},
    {0.078f, 0.449f}, {0.055f, 0.312f}};
constexpr V2 kShardB[] = {
    {0.043f, 0.230f}, {0.117f, 0.191f}, {0.215f, 0.230f}, {0.332f, 0.277f}, {0.400f, 0.322f},
    {0.469f, 0.309f}, {0.492f, 0.367f}, {0.566f, 0.422f}, {0.684f, 0.557f}, {0.781f, 0.621f},
    {0.957f, 0.746f}, {0.840f, 0.754f}, {0.746f, 0.781f}, {0.703f, 0.908f}, {0.654f, 0.973f},
    {0.527f, 0.945f}, {0.488f, 0.977f}, {0.352f, 0.977f}, {0.273f, 0.859f}, {0.258f, 0.664f},
    {0.186f, 0.527f}, {0.117f, 0.391f}};

// a piece of the note's glass: clear, with a bright ragged edge and the streaks
// of the curve it broke from. x and y 0 to 1
float Shard(float x, float y, bool second) {
    constexpr float kPixel = 1.0f / (64 * kScale);
    const float seed = second ? 27.0f : 11.0f;
    const float rough = Noise({x * 9.0f, y * 9.0f, seed}), fine = Noise({x * 26.0f, y * 26.0f, seed});
    const float px = x + rough * 0.014f + fine * 0.011f;
    const float py = y + Noise({x * 9.0f + 7.0f, y * 9.0f + 7.0f, seed}) * 0.014f - fine * 0.011f;
    const float d = second ? Outline(px, py, kShardB, int(std::size(kShardB)))
                           : Outline(px, py, kShardA, int(std::size(kShardA)));
    const float inside = Saturate(0.5f + d / kPixel);
    if (inside <= 0.0f) return 0.0f;
    const float edge = Bell(d - 0.012f, std::max(0.013f + 0.012f * rough, kPixel));
    const float inner = Bell(d - 0.050f - 0.02f * rough, 0.008f);
    const float facet = Smoothstep(0.05f, 0.45f, rough) * std::exp(-std::max(d, 0.0f) * 14.0f);
    const float bend = x + (second ? 0.42f : -0.30f) * (1.0f - y) * (1.0f - y);
    float vein = 0;
    for (int i = 0; i < 3; i++)
        vein += Bell(bend - 0.40f - 0.13f * float(i), 0.010f + 0.009f * float(i)) *
                (0.5f + 0.3f * float(i));
    const float lum = edge * std::clamp(0.80f + 1.5f * rough + 0.7f * fine, 0.30f, 1.5f) +
                      0.42f * inner + 0.85f * facet +
                      0.32f * vein * Smoothstep(0.1f, 0.8f, y) + 0.35f * Bell(y - 0.885f, 0.008f);
    return (lum + 0.05f) * inside;
}

// scales `p`'s colour so that it adds `share` of the light `stock` does
void MatchLight(Picture& p, const Picture& stock, float share) {
    const float have = p.Light();
    if (have <= 0.0f) return;
    const float scale = stock.Light() * share / have;
    for (Plane* c : {&p.r, &p.g, &p.b})
        for (float& v : c->v) v = Saturate(v * scale);
}

// Sharper edges stand out more than the game's soft ones for the same light,
// so the glass has less of it.
constexpr float kGlassLight = 0.64f;

Picture PaintGlass(const Picture& stock, bool pair) {
    Picture out = Paint(stock.Width(), stock.Height(), [&](float x, float y, int, int) -> Texel {
        x /= 64.0f;
        y /= 64.0f;
        if (!pair) return {V3(Shard(x, y, true)), 1.0f};
        if (x < 1.0f && y < 1.0f) return {V3(Shard(x, y, false)), 1.0f};
        if (x >= 1.0f && y >= 1.0f) return {V3(Shard(2.0f - x, y - 1.0f, true)), 1.0f};
        return {V3(), 1.0f};
    });
    MatchLight(out, stock, kGlassLight);
    return out;
}

// one of the note's metal ends, seen from above its front
Picture PaintCap() {
    return Paint(64, 64, [](float x, float y, int, int) -> Texel {
        constexpr float kWide = 0.72f, kRound = 0.085f, kPixel = 0.0225f / kScale;
        const float ax = (x - 32.0f) / 31.0f * kWide;
        const float ay = 0.385f - (y - 17.5f) / 32.5f * 0.89f;
        const float top =
            std::hypot(ax / kWide, (ay - 0.30f) / kRound) - 1.0f;
        const float curve = std::sqrt(std::max(1.0f - ax * ax / (kWide * kWide), 0.0f));
        const float body = std::max(std::abs(ax) - kWide,
                                    std::max(ay - 0.30f, -ay - 0.42f - kRound * curve));
        const float on_body = Saturate(0.5f - body / kPixel);
        const float on_top = Saturate(0.5f - top * kRound / kPixel);
        const float nx = ax / kWide, band = 0.5f + 0.5f * std::cos((ay + kRound * curve) * 26.0f);
        const float shine = Bell(nx + 0.38f, 1.0f / 3.0f) + 0.70f * Bell(nx - 0.60f, 1.0f / 5.5f);
        const float side = 0.025f + shine * Mix(0.10f, 1.0f, Smoothstep(0.15f, 0.6f, band));
        const float face = 0.05f + 0.40f * Smoothstep(-0.6f, 0.9f, nx + 0.4f) +
                           0.75f * Smoothstep(0.78f, 0.92f, 1.0f + top);
        return {V3(Saturate(Mix(side, face, on_top))), std::max(on_body, on_top)};
    });
}

// a point of burning metal: a small star in its own glow
Picture PaintSpark(const Picture& stock) {
    Picture out = Paint(64, 64, [](float px, float py, int, int) -> Texel {
        const float x = px / 32.0f - 1.0f, y = py / 32.0f - 1.0f, r = std::hypot(x, y);
        const auto ray = [](float along, float across, float thin, float reach) {
            return std::exp(-std::abs(across) * thin - std::abs(along) * reach);
        };
        const float dx = (x + y) * 0.707f, dy = (x - y) * 0.707f;
        const float star = ray(x, y, 26.0f, 4.2f) + ray(y, x, 26.0f, 4.2f) +
                           0.5f * (ray(dx, dy, 30.0f, 7.0f) + ray(dy, dx, 30.0f, 7.0f));
        const float light = star + 0.62f * std::exp(-r * 3.4f) + 1.75f * std::exp(-r * r * 34.0f);
        return {V3(light * Smoothstep(1.0f, 0.65f, r)), 1.0f};
    });
    MatchLight(out, stock, 1.0f);
    return out;
}

// connected pixels of `p` over `level`: calls f(pixels' indices) for each group
template <typename F>
void Groups(const Plane& p, float level, F f) {
    std::vector<uint8_t> seen(p.v.size());
    std::vector<int> group;
    for (int start = 0; start < int(p.v.size()); start++) {
        if (seen[size_t(start)] || p.v[size_t(start)] <= level) continue;
        group.assign(1, start);
        seen[size_t(start)] = 1;
        for (size_t i = 0; i < group.size(); i++) {
            const int x = group[i] % p.w, y = group[i] / p.w;
            for (const auto& [nx, ny] : {std::pair{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}}) {
                if (nx < 0 || ny < 0 || nx >= p.w || ny >= p.h) continue;
                const int next = ny * p.w + nx;
                if (seen[size_t(next)] || p.v[size_t(next)] <= level) continue;
                seen[size_t(next)] = 1;
                group.push_back(next);
            }
        }
        f(group);
    }
}

// sparks flying up: a sharp streak where the game's has each
Picture PaintSparksVertical(const Picture& stock) {
    struct Streak {
        float x, y, reach;
        V3 colour;
        float peak;
    };
    std::vector<Streak> streaks;
    Groups(stock.r, 0.12f, [&](const std::vector<int>& group) {
        float sum = 0, x = 0, y = 0;
        int top = stock.Height(), bottom = 0;
        V3 colour;
        float peak = 0;
        for (const int i : group) {
            const int px = i % stock.Width(), py = i / stock.Width();
            const V3 c = stock.Colour(px, py);
            sum += c.x;
            x += c.x * (float(px) + 0.5f);
            y += c.x * (float(py) + 0.5f);
            colour = colour + c;
            peak = std::max({peak, c.x, c.y, c.z});
            top = std::min(top, py);
            bottom = std::max(bottom, py + 1);
        }
        const float most = std::max({colour.x, colour.y, colour.z});
        streaks.push_back({x / sum, y / sum, float(bottom - top) * 0.75f, colour * (peak / most), peak});
    });
    Picture out = Paint(stock.Width(), stock.Height(), [&](float x, float y, int, int) -> Texel {
        V3 c;
        for (const Streak& s : streaks) {
            const float along = (y - s.y) / s.reach, across = std::abs(x - s.x);
            if (std::abs(along) > 1.6f || across > 6.0f) continue;
            const float line = std::exp(-along * along * 3.0f);
            const float core = line * Bell(across, 0.55f * (1.0f - 0.3f * std::abs(along)));
            c = c + s.colour * (0.45f * line * std::exp(-across * 0.9f)) +
                Mix(s.colour, V3(s.peak), 0.7f) * core;
        }
        return {c, 1.0f};
    });
    MatchLight(out, stock, 1.0f);
    return out;
}

// the game's own puff with finer wisps in it
Picture PaintSmoke(const Picture& stock) {
    const Picture larger = Enlarge(stock, 3.0f);
    Picture out = Paint(64, 64, [&](float x, float y, int px, int py) -> Texel {
        const V3 p(x / 64.0f * 6.0f, y / 64.0f * 6.0f, 3.0f);
        const float wisps = 1.0f + 0.9f * Noise(p) + 0.6f * Noise(p * 2.3f + V3(4.0f)) +
                            0.35f * Noise(p * 5.0f);
        return {V3(1.0f), Saturate(larger.a.At(px, py) * std::max(wisps, 0.0f))};
    });
    const float scale = stock.a.Mean() / std::max(out.a.Mean(), 1e-4f);
    for (float& a : out.a.v) a = Saturate(a * scale);
    return out;
}

// light running out over the track, at the radius of the game's
Picture PaintShockwave() {
    return Paint(256, 256, [](float px, float py, int, int) -> Texel {
        const float x = px / 128.0f - 1.0f, y = py / 128.0f - 1.0f, r = std::hypot(x, y);
        const float ux = x / std::max(r, 1e-4f), uy = y / std::max(r, 1e-4f);
        constexpr float kFar = 0.80f;
        const float far = kFar + 0.012f * Noise({ux * 3.0f, uy * 3.0f, 1.0f});
        const float wake = Smoothstep(kFar - 0.40f, kFar, r) * (r < far ? 0.20f : 0.0f);
        const float patchy = 0.72f + 0.55f * Noise({ux * 2.2f, uy * 2.2f, 5.0f});
        return {V3(1.0f), Saturate((Bell(r - far, 0.020f) * 0.75f + wake) * patchy)};
    });
}

// ---- text

// squared distances to the nearest pixel where `on` (Felzenszwalb and Huttenlocher)
std::vector<float> DistanceTo(int w, int h, const std::vector<uint8_t>& on) {
    constexpr float kFar = 1e12f;
    std::vector<float> d(on.size());
    for (size_t i = 0; i < on.size(); i++) d[i] = on[i] ? 0.0f : kFar;
    const size_t longest = size_t(std::max(w, h));
    std::vector<float> f(longest), z(longest + 1);
    std::vector<int> v(longest);
    const auto pass = [&](size_t start, size_t step, int n) {
        for (int i = 0; i < n; i++) f[size_t(i)] = d[start + size_t(i) * step];
        int k = 0;
        v[0] = 0;
        z[0] = -kFar;
        z[1] = kFar;
        for (int q = 1; q < n; q++) {
            float s;
            for (;;) {
                const int p = v[size_t(k)];
                s = ((f[size_t(q)] + float(q) * float(q)) - (f[size_t(p)] + float(p) * float(p))) /
                    float(2 * q - 2 * p);
                if (s > z[size_t(k)] || k == 0) break;
                k--;
            }
            if (s > z[size_t(k)]) k++;
            v[size_t(k)] = q;
            z[size_t(k)] = k ? s : -kFar;
            z[size_t(k) + 1] = kFar;
        }
        k = 0;
        for (int q = 0; q < n; q++) {
            while (z[size_t(k) + 1] < float(q)) k++;
            const int p = v[size_t(k)];
            d[start + size_t(q) * step] = float(q - p) * float(q - p) + f[size_t(p)];
        }
    };
    for (int x = 0; x < w; x++) pass(size_t(x), size_t(w), h);
    for (int y = 0; y < h; y++) pass(size_t(y) * w, 1, w);
    return d;
}

// distance in pixels to the edge of what a smooth coverage picture shows,
// inside positive
Plane SignedDistance(const Plane& cover) {
    std::vector<uint8_t> in(cover.v.size()), out(cover.v.size());
    for (size_t i = 0; i < in.size(); i++) {
        in[i] = cover.v[i] > 0.5f;
        out[i] = !in[i];
    }
    const std::vector<float> to_out = DistanceTo(cover.w, cover.h, out);
    const std::vector<float> to_in = DistanceTo(cover.w, cover.h, in);
    Plane d(cover.w, cover.h);
    for (int y = 0; y < cover.h; y++)
        for (int x = 0; x < cover.w; x++) {
            const size_t i = size_t(y) * cover.w + x;
            float at = in[i] ? std::sqrt(to_out[i]) - 0.5f : 0.5f - std::sqrt(to_in[i]);
            // beside the edge, where between two pixels it is
            const float slope =
                0.5f * std::hypot(cover.Clamped(x + 1, y) - cover.Clamped(x - 1, y),
                                  cover.Clamped(x, y + 1) - cover.Clamped(x, y - 1));
            if (std::abs(at) < 1.2f && slope > 0.02f)
                at = std::clamp((cover.v[i] - 0.5f) / slope, -1.5f, 1.5f);
            d.v[i] = at;
        }
    return d;
}

struct Box {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

// w x h of `from`, starting at x, y, drawn nx x ny
Plane Resample(const Plane& from, float x, float y, float w, float h, int nx, int ny) {
    Plane out(nx, ny);
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++)
            out.At(i, j) = Saturate(from.Cubic(x + (float(i) + 0.5f) / float(nx) * w,
                                               y + (float(j) + 0.5f) / float(ny) * h));
    return out;
}

// where in a glyph's cell its letter is
std::optional<Box> LetterBox(const Plane& sheet, const Box& cell) {
    const float w = cell.x1 - cell.x0, h = cell.y1 - cell.y0;
    const Plane s = Resample(sheet, cell.x0, cell.y0, w, h, int(w * 4), int(h * 4));
    int x0 = s.w, y0 = s.h, x1 = -1, y1 = -1;
    for (int y = 0; y < s.h; y++)
        for (int x = 0; x < s.w; x++)
            if (s.At(x, y) > 0.5f) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x + 1);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y + 1);
            }
    if (x1 < 0) return std::nullopt;
    return Box{cell.x0 + float(x0) / 4, cell.y0 + float(y0) / 4, cell.x0 + float(x1) / 4,
               cell.y0 + float(y1) / 4};
}

Box CellOf(const milo::Font& font, const milo::Glyph& glyph, const Plane& sheet) {
    const float x = glyph.u * float(sheet.w), y = glyph.v * float(sheet.h);
    return {x, y, x + glyph.width * font.cell_w, y + font.cell_h};
}

// clears the edges of the letters beside it, which the cells of slanted ones have
void ClearNeighbours(Plane& glyph) {
    struct Group {
        std::vector<int> pixels;
        float sum = 0;
        bool at_side = false;
    };
    std::vector<Group> groups;
    float most = 0;
    Groups(glyph, 0.12f, [&](const std::vector<int>& pixels) {
        Group g{pixels};
        for (const int i : pixels) {
            const int x = i % glyph.w;
            g.sum += glyph.v[size_t(i)];
            g.at_side |= x < 3 || x >= glyph.w - 3;
        }
        most = std::max(most, g.sum);
        groups.push_back(std::move(g));
    });
    for (const Group& g : groups)
        if (g.at_side && g.sum < 0.15f * most)
            for (const int i : g.pixels) glyph.v[size_t(i)] = 0.0f;
}

float MeanDifference(const Plane& a, const Plane& b) {
    double sum = 0;
    for (size_t i = 0; i < a.v.size(); i++) sum += std::abs(a.v[i] - b.v[i]);
    return float(sum / double(std::max<size_t>(a.v.size(), 1)));
}

// Each letter's outline traced, from the display sheet's larger one where that
// has the same shape, and filled again.
Picture PaintFont(const Picture& stock, SharpArt art, const FontSheet& font,
                  const FontSheet* display) {
    const bool outlined = art == SharpArt::kFontOutline;
    const float smooth = art == SharpArt::kFontNumbers ? 1.1f : 1.6f;
    Plane letters = stock.a;
    if (outlined)
        for (size_t i = 0; i < letters.v.size(); i++) letters.v[i] *= stock.r.v[i];
    Plane larger;
    if (display) {
        larger = Plane(display->image.width, display->image.height);
        for (size_t i = 0; i < larger.v.size(); i++)
            larger.v[i] = float(display->image.rgba[i * 4 + 3]) / 255.0f;
    }

    Plane fill(stock.Width() * kScale, stock.Height() * kScale);
    std::vector<float> outline_widths;
    for (const milo::Glyph& glyph : font.font.glyphs) {
        const Box cell = CellOf(font.font, glyph, letters);
        const std::optional<Box> box = LetterBox(letters, cell);
        if (!box) continue;
        const int x0 = int(std::lround(cell.x0 * kScale)), y0 = int(std::lround(cell.y0 * kScale));
        const int nx = std::min(int(std::lround(cell.x1 * kScale)), fill.w) - x0;
        const int ny = std::min(int(std::lround(cell.y1 * kScale)), fill.h) - y0;
        if (nx <= 0 || ny <= 0) continue;
        const float left = float(x0) / kScale, top = float(y0) / kScale;
        const float wide = float(nx) / kScale, tall = float(ny) / kScale;
        const Plane own = Resample(letters, left, top, wide, tall, nx, ny);
        Plane shape = own;
        ClearNeighbours(shape);
        shape = Blur(shape, smooth, smooth);

        const milo::Glyph* same = nullptr;
        if (display)
            for (const milo::Glyph& g : display->font.glyphs)
                if (g.code == glyph.code) same = &g;
        if (const auto big = same ? LetterBox(larger, CellOf(display->font, *same, larger))
                                  : std::nullopt) {
            const float sx = (big->x1 - big->x0) / (box->x1 - box->x0);
            const float sy = (big->y1 - big->y0) / (box->y1 - box->y0);
            constexpr float kLarger = 1.75f;  // the display sheet's letters
            if (std::abs(sx / kLarger - 1) < 0.12f && std::abs(sy / kLarger - 1) < 0.12f) {
                const float from_x = big->x0 + (left - box->x0) * sx;
                const float from_y = big->y0 + (top - box->y0) * sy;
                Plane drawn = Resample(larger, from_x, from_y, wide * sx, tall * sy, nx, ny);
                // not the letters beside it, which are nearer there
                for (int y = 0; y < ny; y++)
                    for (int x = 0; x < nx; x++) {
                        const float gx = from_x + (float(x) + 0.5f) / kScale * sx;
                        const float gy = from_y + (float(y) + 0.5f) / kScale * sy;
                        if (gx < big->x0 - 1.5f || gx > big->x1 + 1.5f || gy < big->y0 - 1.5f ||
                            gy > big->y1 + 1.5f)
                            drawn.At(x, y) = 0.0f;
                    }
                const float off = MeanDifference(Blur(drawn, 2.0f, 2.0f), Blur(own, 2.0f, 2.0f));
                if (off < (outlined ? 0.25f : 0.12f) * std::max(own.Mean(), 0.05f))
                    shape = Blur(drawn, 1.0f, 1.0f);
            }
        }
        const Plane d = SignedDistance(shape);
        for (int y = 0; y < ny; y++)
            for (int x = 0; x < nx; x++) {
                float& to = fill.At(x0 + x, y0 + y);
                to = std::max(to, Saturate(d.At(x, y) + 0.5f));
            }
        // the outline's width, by the few letters it takes to tell
        if (outlined && outline_widths.size() < 24) {
            const Plane around =
                Blur(Resample(stock.a, left, top, wide, tall, nx, ny), 2.0f, 2.0f);
            float best = 1e9f, best_width = 0;
            for (int width = 4; width < 16; width++) {
                Plane grown = d;
                for (float& v : grown.v) v = Saturate(v + float(width) + 0.5f);
                const float off = MeanDifference(Blur(grown, 2.0f, 2.0f), around);
                if (off < best) {
                    best = off;
                    best_width = float(width);
                }
            }
            outline_widths.push_back(best_width);
        }
    }

    Picture out(fill.w, fill.h);
    if (!outlined || outline_widths.empty()) {
        std::fill(out.r.v.begin(), out.r.v.end(), 1.0f);
        out.g = out.b = out.r;
        out.a = std::move(fill);
        return out;
    }
    std::nth_element(outline_widths.begin(), outline_widths.begin() + outline_widths.size() / 2,
                     outline_widths.end());
    const float width = outline_widths[outline_widths.size() / 2];
    const Plane d = SignedDistance(fill);
    for (size_t i = 0; i < fill.v.size(); i++) {
        const float alpha = Saturate(d.v[i] + width + 0.5f);
        out.a.v[i] = alpha;
        out.r.v[i] = out.g.v[i] = out.b.v[i] = Saturate(fill.v[i] / std::max(alpha, 1e-3f));
    }
    return out;
}

// ---- the score displays

// a ring's colours averaged a little way round it, which smooths the pixels'
// steps and leaves its lights where they are
class RingColours {
public:
    RingColours(const Picture& stock, float cx, float cy, float radius, float round, float out)
        : cx_(cx), cy_(cy), radius_(radius) {
        const auto sample = [&](auto value) {
            Plane p(kTurn, kOut);
            for (int y = 0; y < kOut; y++)
                for (int x = 0; x < kTurn; x++) {
                    const float turn = float(x) / kTurn * 2 * kPi, r = float(y) / kOut * kReach * radius;
                    p.At(x, y) = value(cx + std::cos(turn) * r, cy + std::sin(turn) * r);
                }
            return Blur(p, round, out, true);
        };
        const Plane alpha = sample([&](float x, float y) { return stock.a.Linear(x, y); });
        for (auto [to, from] : {std::pair{&r_, &stock.r}, {&g_, &stock.g}, {&b_, &stock.b}}) {
            Plane weighted = *from;
            for (size_t i = 0; i < weighted.v.size(); i++) weighted.v[i] *= stock.a.v[i];
            *to = sample([&](float x, float y) { return weighted.Linear(x, y); });
            for (size_t i = 0; i < to->v.size(); i++) to->v[i] /= std::max(alpha.v[i], 1e-3f);
        }
    }
    float Radius(float x, float y) const { return std::hypot(x - cx_, y - cy_) / radius_; }
    V3 At(float x, float y) const {
        float turn = std::atan2(y - cy_, x - cx_) / (2 * kPi);
        turn = (turn - std::floor(turn)) * kTurn;
        const float out = std::min(Radius(x, y), 1.0f) / kReach * kOut + 0.5f;
        const int from = int(turn) % kTurn;
        const float part = turn - std::floor(turn);
        const auto at = [&](const Plane& p) {
            return Mix(p.Linear(float(from) + 0.5f, out),
                       p.Linear(float((from + 1) % kTurn) + 0.5f, out), part);
        };
        return {at(r_), at(g_), at(b_)};
    }

private:
    static constexpr int kTurn = 720, kOut = 160;
    static constexpr float kReach = 1.12f;
    float cx_, cy_, radius_;
    Plane r_, g_, b_;
};

Picture PaintStar(const Picture& stock, bool gold) {
    constexpr float kRadius = 30.3f;
    const RingColours ring(stock, 32.4f, 32.0f, kRadius, 9.0f, 0.6f);
    return Paint(64, 64, [&](float x, float y, int, int) -> Texel {
        const float r = ring.Radius(x, y), out = (1 - r) * kRadius, in = (r - 0.765f) * kRadius;
        const V3 dark(0.02f, 0.02f, 0.03f);
        const float alpha = Cover(out) * Cover(in);
        V3 c = Mix(ring.At(x, y), dark, Bell(out, 0.45f) * 0.7f);
        c = Mix(c, gold ? V3(0.10f, 0.05f, 0.0f) : dark, Bell(in - 3.1f, 0.5f) * 0.35f);
        c = c * (1 + 0.55f * Bell(in - 1.1f, 0.5f));
        const float star = Star(x, y, 32.3f, 31.9f, 21.3f, 0.40f), on_star = Cover(star);
        V3 fill(1.0f);
        if (gold) {
            constexpr std::pair<float, V3> kGold[] = {{0.08f, {1.0f, 0.95f, 0.60f}},
                                                      {0.26f, {1.0f, 0.88f, 0.32f}},
                                                      {0.48f, {1.0f, 0.78f, 0.06f}},
                                                      {0.62f, {0.86f, 0.54f, 0.0f}},
                                                      {0.85f, {0.96f, 0.72f, 0.06f}}};
            const float t = ((x - 14) + (y - 10) * 1.2f) / 70;
            fill = kGold[0].second;
            for (size_t i = 1; i < std::size(kGold); i++)
                fill = Mix(fill, kGold[i].second,
                           Saturate((t - kGold[i - 1].first) / (kGold[i].first - kGold[i - 1].first)));
            fill = Mix(fill, {1.0f, 0.95f, 0.6f}, Bell(star - 0.6f, 0.6f) * 0.45f);
        }
        const float halo = r > 1 ? std::exp(out / 1.2f) * 0.25f : 0.0f;
        return {r > 1 && on_star <= 0 ? V3() : Mix(c, fill, on_star),
                std::max({alpha, on_star, halo})};
    });
}

// a star cut out of a black disc
Picture PaintStarDisc() {
    return Paint(128, 128, [](float x, float y, int, int) -> Texel {
        const float r = std::hypot(x - 64.0f, y - 64.0f);
        const float star = Cover(Star(x, y, 64.3f, 63.7f, 56.9f, 0.382f));
        return {V3(std::max(star, Cover(r - 56.9f))), Cover(63.6f - r)};
    });
}

// the multiplier's coin, behind its glass: a thick disc seen from the front
enum class Coin { kBack, kPlate, kGoldPlate };
Picture PaintCoin(Coin part) {
    const bool gold = part == Coin::kGoldPlate;
    return Paint(128, 64, [&](float x, float y, int, int) -> Texel {
        const float body = Ellipse(x, y, 64, std::clamp(y, 28.6f, 34.6f), 34.4f, 23.6f);
        const float face = Ellipse(x, y, 64, 28.1f, 31.6f, 23.0f);
        const float in = gold ? Ellipse(x, y, 64, 28.8f, 27.4f, 19.2f)
                              : Ellipse(x, y, 64, 28.1f, 29.4f, 20.9f);
        const float side = Saturate((y - 28) / 28), edge = std::abs(x - 64) / 34.4f;
        V3 c = Mix(V3(0.035f), {0.40f, 0.41f, 0.42f},
                   Bell(body - 1.0f, 0.7f) * Saturate((edge - 0.35f) * 1.6f) * Saturate((y - 24) / 10));
        c = Mix(c, {0.20f, 0.21f, 0.21f}, Saturate(Bell(body - 3.4f, 1.2f) * side * 0.8f));
        c = Mix(c, {0.15f, 0.16f, 0.16f}, Cover(face));
        const float rim = 0.60f + 0.24f * std::cos((x - 50) / 20) * Smoothstep(33, 23, y) +
                          0.12f * Smoothstep(35, 45, y);
        if (gold) {
            // the rim is as wide as the plate
            const float lit = rim * (0.75f + 0.45f * Bell(face - 1.6f, 1.2f) - 0.35f * Bell(in + 0.4f, 0.7f));
            c = Mix(c * 1.4f, V3(lit), Cover(face));
            c = {Saturate(c.x * 1.45f), Saturate(c.y * 1.05f), Saturate(c.z * 0.12f + (c.z - 0.7f) * 0.6f)};
        } else {
            c = Mix(c, V3(rim), Saturate(Bell(face - 1.35f, 0.62f) * 1.1f));
        }
        const float shadow = body < 0 ? std::exp(body / 1.6f) * 0.45f : 0.0f;
        if (body < -0.13f) c = V3();
        if (part != Coin::kBack) return {c, std::max(Cover(body) * Cover(-in), shadow)};
        const float glow = Bell(x - 74, 30);
        const V3 inside = V3(0.01f + 0.12f * side, 0.015f + 0.138f * side, 0.05f + 0.156f * side) * glow +
                          V3(0.004f, 0.006f, 0.03f);
        return {body < -0.13f ? V3() : Mix(c, inside, Cover(in)), std::max(Cover(body), shadow)};
    });
}

Picture PaintStreakBackVocals(const Picture& stock) {
    constexpr float kRadius = 29.9f;
    const RingColours ring(stock, 32.0f, 32.0f, kRadius, 9.0f, 0.8f);
    return Paint(64, 64, [&](float x, float y, int, int) -> Texel {
        return {ring.At(x, y), Cover((1 - ring.Radius(x, y)) * kRadius)};
    });
}

constexpr V2 kScoreLow{10.0f, 16.0f}, kScoreHigh{246.4f, 49.2f};

Picture PaintScoreboardFrame(const Picture& stock) {
    const Picture larger = Enlarge(stock, 2.2f);
    return Paint(256, 64, [&](float x, float y, int px, int py) -> Texel {
        const float out = -RoundBox(x, y, {4.7f, 10.5f}, {250.9f, 54.7f}, 7.5f);
        const float in = -RoundBox(x, y, kScoreLow, kScoreHigh, 3.2f);
        V3 c = Mix(larger.Colour(px, py), {0.10f, 0.09f, 0.10f}, Bell(out, 0.5f) * 0.75f);
        c = Mix(c, {0.05f, 0.05f, 0.06f}, Bell(in, 0.6f) * 0.8f);
        c = Mix(c, {0.93f, 0.88f, 0.90f},
                Bell(out - 2.0f, 0.55f) *
                    (0.55f * Smoothstep(24, 16, y) + 0.18f * Smoothstep(44, 52, y)));
        return {c, Cover(out) * Cover(-in)};
    });
}

Picture PaintScoreboardLens(const Picture& stock) {
    const Picture soft = Enlarge(stock, 3.2f), sharp = Enlarge(stock, 1.6f);
    return Paint(256, 64, [&](float x, float y, int px, int py) -> Texel {
        const float in = -RoundBox(x, y, kScoreLow, kScoreHigh, 3.2f);
        return {soft.Colour(px, py),
                (in > 0 ? soft : sharp).a.At(px, py) * (1 - Bell(in, 0.5f) * 0.6f)};
    });
}

Picture PaintCrowdFrame(const Picture& stock) {
    Picture larger = Enlarge(stock, 0.0f);
    for (Plane* p : {&larger.r, &larger.g, &larger.b}) *p = Blur(*p, 1.0f, 14.0f);
    return Paint(64, 512, [&](float x, float y, int px, int py) -> Texel {
        const float out = -RoundBox(x, y, {21.0f, 54.0f}, {44.0f, 456.0f}, 2.6f);
        float in = -1e9f;
        for (const auto& [top, bottom] : {std::pair{59.2f, 190.7f}, {194.4f, 320.6f}, {324.4f, 450.4f}})
            in = std::max(in, -RoundBox(x, y, {26.4f, top}, {38.8f, bottom}, 0.8f));
        V3 c = Mix(larger.Colour(px, py), V3(0.02f), Bell(in, 0.8f) * 0.9f);
        if (x > 32) c = Mix(c, {0.72f, 0.64f, 0.65f}, Bell(out - 1.6f, 0.6f) * 0.5f);
        if (x > 27 && x < 39)
            c = Mix(c, {0.75f, 0.68f, 0.70f},
                    Bell(std::min(std::abs(y - 192.2f), std::abs(y - 322.2f)), 0.7f) * 0.8f);
        return {c, Cover(out) * Cover(-in)};
    });
}

Picture PaintCrowdLens(const Picture& stock) {
    Picture out = Enlarge(stock, 0.0f);
    for (Plane* p : {&out.r, &out.g, &out.b}) *p = Blur(*p, 1.5f, 8.0f);
    out.a = Blur(out.a, 1.3f, 5.0f);
    return out;
}

std::shared_ptr<const Texture> ToTexture(const Picture& p, SharpArt art) {
    auto tex = std::make_shared<Texture>();
    tex->painted = art;
    tex->width = uint32_t(p.Width());
    tex->height = uint32_t(p.Height());
    tex->format = 6;  // k_8_8_8_8
    tex->rgba.resize(p.a.v.size());
    const auto byte = [](float v) { return uint32_t(Saturate(v) * 255.0f + 0.5f); };
    for (size_t i = 0; i < p.a.v.size(); i++)
        tex->rgba[i] = byte(p.r.v[i]) | byte(p.g.v[i]) << 8 | byte(p.b.v[i]) << 16 | byte(p.a.v[i]) << 24;
    BuildMips(tex->rgba.data(), tex->width, tex->height, FullMipChain(tex->width, tex->height), tex->mips);
    return tex;
}

}  // namespace

SharpPart PartOf(SharpArt art) {
    if (art <= SharpArt::kStrikelineBracket) return SharpPart::kStrikeline;
    if (art <= SharpArt::kBeatLines) return SharpPart::kRails;
    if (art <= SharpArt::kShockwave) return SharpPart::kHitEffects;
    if (art <= SharpArt::kFontNumbers) return SharpPart::kText;
    return SharpPart::kScore;
}

bool MayBeStockArt(uint32_t width, uint32_t height, uint32_t format) {
    // k_DXT1 and k_DXT4_5, as all of it is
    if (format != 18 && format != 20) return false;
    return std::ranges::any_of(
        kStock, [&](const StockArt& s) { return s.width == width && s.height == height; });
}

SharpArt MatchStockArt(uint32_t width, uint32_t height, const std::vector<uint32_t>& rgba) {
    if (rgba.size() != size_t(width) * height) return SharpArt::kNone;
    const uint64_t hash = HashPixels(rgba);
    for (const StockArt& s : kStock)
        if (s.hash == hash && s.width == width && s.height == height) return s.art;
    return SharpArt::kNone;
}

std::string_view FontMilo(SharpArt art) {
    switch (art) {
        case SharpArt::kFont: return "ui/resource/fonts/gen/pentatonic.milo_xbox";
        case SharpArt::kFontOutline: return "ui/resource/fonts/gen/pentatonic_outline.milo_xbox";
        case SharpArt::kFontNumbers:
            return "ui/resource/fonts/gen/pentatonic_mononumerals.milo_xbox";
        default: return {};
    }
}

std::shared_ptr<const Texture> PaintSharpArt(SharpArt art, const std::vector<uint32_t>& stock_rgba,
                                             const FontSheet* font, const FontSheet* display) {
    const auto size = std::ranges::find(kStock, art, &StockArt::art);
    if (size == std::end(kStock) || stock_rgba.size() != size_t(size->width) * size->height)
        return nullptr;
    const Picture stock(int(size->width), int(size->height), stock_rgba);
    const auto paint = [&]() -> Picture {
        switch (art) {
            case SharpArt::kGuitarButtons:
                return PaintButtons(stock, kGuitarRows, int(std::size(kGuitarRows)));
            case SharpArt::kDrumButtons:
                return PaintButtons(stock, kDrumRows, int(std::size(kDrumRows)));
            case SharpArt::kStrikelineBracket: return PaintBracket(stock);
            case SharpArt::kRails: return PaintRails(stock);
            case SharpArt::kBeatLines: return PaintBeatLines();
            case SharpArt::kGlassPair: return PaintGlass(stock, true);
            case SharpArt::kGlass: return PaintGlass(stock, false);
            case SharpArt::kGemCap: return PaintCap();
            case SharpArt::kSpark: return PaintSpark(stock);
            case SharpArt::kSparksVertical: return PaintSparksVertical(stock);
            case SharpArt::kSmoke: return PaintSmoke(stock);
            case SharpArt::kShockwave: return PaintShockwave();
            case SharpArt::kScoreboardFrame: return PaintScoreboardFrame(stock);
            case SharpArt::kScoreboardLens: return PaintScoreboardLens(stock);
            case SharpArt::kStarFrame: return PaintStar(stock, false);
            case SharpArt::kStarGold: return PaintStar(stock, true);
            case SharpArt::kStarDisc: return PaintStarDisc();
            case SharpArt::kStreakBack: return PaintCoin(Coin::kBack);
            case SharpArt::kStreakPlate: return PaintCoin(Coin::kPlate);
            case SharpArt::kStreakPlateGold: return PaintCoin(Coin::kGoldPlate);
            case SharpArt::kStreakBackVocals: return PaintStreakBackVocals(stock);
            case SharpArt::kStreakLens:
            case SharpArt::kStreakLensVocals: return Enlarge(stock, 2.2f);
            case SharpArt::kCrowdFrame: return PaintCrowdFrame(stock);
            case SharpArt::kCrowdLens: return PaintCrowdLens(stock);
            case SharpArt::kFont:
            case SharpArt::kFontOutline:
            case SharpArt::kFontNumbers: return PaintFont(stock, art, *font, display);
            case SharpArt::kNone: break;
        }
        return stock;
    };
    if (PartOf(art) == SharpPart::kText && !font) return nullptr;
    return ToTexture(paint(), art);
}

int ButtonRows(const Texture& texture) {
    switch (texture.painted) {
        case SharpArt::kGuitarButtons: return int(std::size(kGuitarRows));
        case SharpArt::kDrumButtons: return int(std::size(kDrumRows));
        default: return 0;
    }
}

void SampleSharp(TexSampler& sampler) {
    sampler.filtered = 1;
    sampler.mag_linear = sampler.min_linear = 1;
    sampler.mip = 1;
    sampler.mip_min = 0;
    sampler.mip_max = 15;
    sampler.aniso = std::max<uint8_t>(sampler.aniso, 8);
}

}  // namespace band3::render
