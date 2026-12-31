// native_animated_gems: the glass of a note and its tail drawn as moving
// plasma, reflections on its metal and the light of a hit, over what the game
// draws; and native_sharp_strikeline's light in the buttons. Included by
// mesh.hlsl.
//
// Every gem texture is an atlas of 2 x 4 cells, a colour each, with the glass,
// the metal caps and the base at the same place in every cell. So the uv says
// where on the glass a pixel is, and the cell's own colour picks the plasma's:
// gem skins and colour-blind colours keep theirs.

// scene_capture.h's GemKind
static const uint kGemKick = 2;
static const uint kGemCymbal = 3;
static const uint kGemKey = 4;
static const uint kGemHopo = 5;
static const uint kGemGlow = 6;
static const uint kGemTail = 7;
static const uint kGemTailHeld = 8;
static const uint kGemHitLight = 9;
static const uint kGemTailDropped = 10;
static const uint kGemTailHeldInner = 11;
static const uint kGemButtonLight = 12;

// where a cell keeps things, in 0..1 of the cell
static const float2 kGemGlassMin = float2(0.18, -0.02);
static const float2 kGemGlassMax = float2(0.82, 0.88);
static const float2 kGemColourAt = float2(0.5, 0.75);
static const float2 kGemConeCentre = float2(0.5, 0.363);
static const float kGemConeRadius = 0.17;

float3 GemHash(float3 p) {
    const uint3 k = uint3(1597334673u, 3812015801u, 2798796415u);
    const uint3 q = uint3(int3(p)) * k;
    const uint n = (q.x ^ q.y ^ q.z) * k.x;
    return float3(n * k) * (2.0 / 4294967295.0) - 1.0;
}

// gradient noise, about -0.7 to 0.7
float GemNoise(float3 p) {
    // not frac(), which for a tiny negative p may round to 0 while floor() is -1
    const float3 i = floor(p);
    const float3 f = p - i;
    const float3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float c[8];
    [unroll] for (int k = 0; k < 8; k++) {
        const float3 o = float3(k & 1, (k >> 1) & 1, k >> 2);
        c[k] = dot(GemHash(i + o), f - o);
    }
    const float near = lerp(lerp(c[0], c[1], u.x), lerp(c[2], c[3], u.x), u.y);
    const float far = lerp(lerp(c[4], c[5], u.x), lerp(c[6], c[7], u.x), u.y);
    return lerp(near, far, u.z);
}

// A bright thread where the noise crosses zero, `width` in noise units. `blur`
// is a pixel's size in p: the thread spreads and dims with it, so that it
// doesn't shimmer far down the track.
float GemThread(float2 p, float t, float width, float blur) {
    const float wide = width + 0.8 * blur;
    const float n = GemNoise(float3(p, t)) / wide;
    return width / wide / (1.0 + n * n);
}

// about 0 in the dark gaps, 1 along a thread, above 1 where threads cross
float GemPlasma(float2 p, float t, float blur) {
    const float2 warp = float2(GemNoise(float3(p * 1.3, t * 0.35)),
                               GemNoise(float3(p * 1.3 + 17.0, t * 0.35)));
    float2 q = p + warp * 0.70;
    q += 0.16 * float2(GemNoise(float3(q * 3.1, t * 0.6)),
                       GemNoise(float3(q * 3.1 + 31.0, t * 0.6)));
    // sheared so that the threads lean along the glass
    const float2 s = float2(q.x * 1.45 - q.y * 1.05, q.y * 0.62 + q.x * 0.38);
    const float cloud = smoothstep(
        -0.55, 0.36, GemNoise(float3(q * 0.80 - float2(t * 0.12, 0.0), t * 0.28)));
    const float broad = GemThread(s * 1.25, t * 0.30, 0.085, blur * 1.25);
    const float thin = GemThread(s * 2.3 + 9.0, t * 0.42, 0.045, blur * 2.3);
    const float wisps = GemThread(s * 4.3 + 23.0, t * 0.55, 0.07, blur * 4.3);
    return cloud * (0.26 + 1.25 * broad + 0.85 * thin + 0.30 * wisps) + 0.16 * broad +
           0.07 * thin;
}

// a colour's gaps, glow and threads
struct GemPalette {
    float3 deep, body, hot;
};

// one yellow from 43 to 57, as the tails' is more golden than the gems', and one
// blue from 195 to 245: the gems' texture has a lighter one than the tails' and
// the strikeline's
static const int kGemHues = 9;
static const float kGemHue[kGemHues] = {0.0, 25.0, 43.0, 57.0, 130.0, 195.0, 245.0, 290.0, 360.0};
static const float3 kGemDeep[kGemHues] = {
    float3(0.085, 0.004, 0.004), float3(0.070, 0.022, 0.002), float3(0.075, 0.062, 0.002),
    float3(0.075, 0.062, 0.002),
    float3(0.010, 0.050, 0.004), float3(0.004, 0.030, 0.060), float3(0.004, 0.030, 0.060),
    float3(0.045, 0.004, 0.060),
    float3(0.085, 0.004, 0.004)};
static const float3 kGemBody[kGemHues] = {
    float3(0.82, 0.07, 0.02), float3(0.80, 0.32, 0.02), float3(0.66, 0.56, 0.03),
    float3(0.66, 0.56, 0.03),
    float3(0.20, 0.62, 0.02), float3(0.03, 0.42, 0.68), float3(0.03, 0.42, 0.68),
    float3(0.50, 0.07, 0.72),
    float3(0.82, 0.07, 0.02)};
static const float3 kGemHot[kGemHues] = {
    float3(1.00, 0.30, 0.14), float3(1.00, 0.68, 0.16), float3(1.00, 0.97, 0.26),
    float3(1.00, 0.97, 0.26),
    float3(0.70, 1.00, 0.12), float3(0.28, 0.92, 1.00), float3(0.28, 0.92, 1.00),
    float3(0.92, 0.42, 1.00),
    float3(1.00, 0.30, 0.14)};

GemPalette GemPaletteOf(float3 c) {
    const float high = max(c.r, max(c.g, c.b));
    const float range = high - min(c.r, min(c.g, c.b));
    // white and overdrive gems; Pro Keys' black ones are the dark end of it
    const float grey = saturate(high * 3.0);
    GemPalette p;
    p.deep = float3(0.050, 0.055, 0.065) * grey;
    p.body = float3(0.56, 0.60, 0.66) * grey;
    p.hot = grey;
    if (range <= 0.0) return p;
    float hue = high == c.r   ? (c.g - c.b) / range
                : high == c.g ? 2.0 + (c.b - c.r) / range
                              : 4.0 + (c.r - c.g) / range;
    hue = 60.0 * (hue < 0.0 ? hue + 6.0 : hue);
    int i = 0;
    [unroll] for (int k = 1; k < kGemHues - 1; k++)
        if (hue >= kGemHue[k]) i = k;
    const float at = (hue - kGemHue[i]) / (kGemHue[i + 1] - kGemHue[i]);
    const float coloured = smoothstep(0.15, 0.40, range / high);
    p.deep = lerp(p.deep, lerp(kGemDeep[i], kGemDeep[i + 1], at), coloured);
    p.body = lerp(p.body, lerp(kGemBody[i], kGemBody[i + 1], at), coloured);
    p.hot = lerp(p.hot, lerp(kGemHot[i], kGemHot[i + 1], at), coloured);
    return p;
}

// `c` dimmed to what the target can show. Clipping each channel by itself would
// turn a bright yellow white
float3 GemClip(float3 c) {
#ifdef HDR_TARGET
    return c;
#else
    return c / max(1.0, max(c.r, max(c.g, c.b)));
#endif
}

float3 GemRamp(GemPalette p, float heat) {
    // the gaps keep some of the glow, so that a note is its colour however far
    // they have spread
    float3 c = lerp(p.deep, p.body, lerp(0.16, 1.0, smoothstep(0.18, 0.80, heat)));
    c = lerp(c, p.hot, smoothstep(0.62, 1.50, heat));
    return GemClip(c + p.hot * 0.85 * smoothstep(1.20, 2.10, heat));
}

// how fast a note's plasma moves
static const float kGemSpeed = 2.5;

// The tube of a gem or the kick's bar. `at`: 0..1 of the cell; n and v in the
// track's space (x across, y away, z up); `place`: where in the plasma this
// note is, so that each has a pattern of its own
float3 GemGlass(uint kind, GemPalette palette, float2 at, float2 pixel, float3 n, float3 v,
                float3 place, float t) {
    const bool kick = kind == kGemKick;
    // from the middle, in widths of a guitar gem
    const float x = (at.x - 0.5) * 1.2;
    // the angle round the tube, 0 at the front edge; the kick's bar is flat
    // and has only a slice of the cell
    const float2 turn = kick ? float2(0.77, 14.0) : float2(0.98, 2.34);
    const float around = (turn.x - at.y) * turn.y;
    // the same cell is stretched over the whole track, or over a narrow key or
    // hammer-on
    const float wide = kick ? 5.9 : kind == kGemKey ? 0.4 : kind == kGemHopo ? 0.6 : 1.0;
    const float2 p = float2(x * 3.4 * wide, around * 1.05) + place.xy;
    t += place.z;
    const float blur = length(pixel * float2(1.2 * 3.4 * wide, turn.y * 1.05));
    // a second layer deeper in the glass, which slides against the first as
    // the view changes
    const float2 deeper = p * 0.8 - float2(v.x * 0.5, -v.z * 0.35) + 5.0;
    float heat = GemPlasma(p, t, blur) + 0.22 * GemPlasma(deeper, t * 0.8, blur * 0.8);

    const float ends = smoothstep(0.375, kick ? 0.36 : 0.30, abs(x));
    // the bar's normals point down
    const float facing = kick ? 1.0 : saturate(dot(n, v));
    // the plasma gathers in the middle of the glass, darker towards the metal
    const float middle = kick ? ends : 1.0 - smoothstep(0.08, 0.37, abs(x));
    heat *= lerp(0.45, 1.32, middle) * lerp(0.55, 1.0, smoothstep(0.0, 0.5, facing));

    const float line_width = max(0.028, pixel.y * turn.y);
    const float line_at = (around - 1.17) / line_width;
    const float streak = 0.028 / line_width * exp(-line_at * line_at) * lerp(0.35, 1.0, ends);
    const float sheen = smoothstep(1.25, 2.0, around) * 0.09;
    const float rim = pow(1.0 - facing, 4.0) * 0.25;
    return GemRamp(palette, heat) * lerp(0.45, 1.0, middle) + 0.62 * streak +
           float3(0.8, 0.9, 1.0) * (sheen + rim) * palette.hot;
}

// A cymbal's faceted cone. `d`: from its tip, in 0..1 of the cell
float3 GemCone(GemPalette palette, float2 d, float2 pixel, float3 n, float3 v, float3 place,
               float t) {
    t += place.z;
    const float kFacets = 14.0;
    const float kTurn = 6.2831853;
    const float r = length(d) * 2.0;
    const float2 dir = d / max(length(d), 1e-4);
    const float mid = (floor(atan2(d.y, d.x) / kTurn * kFacets) + 0.5) / kFacets * kTurn;
    const float3 facet = normalize(float3(cos(mid) * 0.62, -sin(mid) * 0.62, 0.78));
    n = normalize(lerp(n, facet, 0.55));
    const float blur = 1.5 * length(pixel) / max(length(d), 1e-2);
    const float heat = 0.16 + 0.42 * GemPlasma(dir * 1.5 + r * 1.2 + place.xy, t * 0.8, blur) +
                       0.14 * GemNoise(float3(dir * 9.0, r * 1.5 + t * 0.2));
    const float light = saturate(dot(n, normalize(float3(-0.35, -0.55, 0.75))));
    const float glint =
        pow(saturate(dot(reflect(-v, n), normalize(float3(-0.30, -0.42, 0.86)))), 22.0);
    return GemRamp(palette, heat * lerp(0.60, 2.2, light * light)) + palette.hot * 0.75 * glint;
}

// `c`, a note's metal and base, with lights in it that keep their place over
// the player's end of the track, so that they pass over the note as it comes
// nearer, and the glass's own light beside it. `from_eye`: from the eye to here
float3 GemMetal(GemPalette palette, float3 c, float2 at, float3 n, float3 from_eye) {
    const float3 r = reflect(normalize(from_eye), n);
    const float2 above = from_eye.xy + r.xy / max(r.z, 0.08) * 14.0;
    const float bar = pow(0.5 + 0.5 * cos(above.y * 0.24), 10.0) *
                      (0.55 + 0.45 * cos(above.x * 0.35)) * smoothstep(0.0, 0.25, r.z);
    const float beside = 1.0 - smoothstep(0.32, 0.41, abs(at.x - 0.5));
    return c * (0.85 + 1.1 * bar) + c * palette.body * 1.2 * beside;
}

// `c`, what the game draws at uv, with the glass over it. `colour`: the
// texture's at GemColourUv; `pixel`: a pixel's size in uv; `light_only`: just
// the glass's light, for native_track_bloom
float3 AnimatedGem(uint kind, float3 c, float3 colour, float2 uv, float2 pixel, float3 n,
                   float3 from_eye, float3 place, float t, bool light_only) {
    t *= kGemSpeed;
    const float3 v = -normalize(from_eye);
    const float2 at = frac(uv * float2(2.0, 4.0));
    pixel = max(pixel * float2(2.0, 4.0), 1e-4);
    const GemPalette palette = GemPaletteOf(colour);
    if (kind == kGemCymbal) {
        const float2 d = at - kGemConeCentre;
        const float inside = saturate((kGemConeRadius - length(d)) / max(pixel.x, pixel.y) + 0.5);
        if (light_only) c = 0.0;
        if (inside <= 0.0) return c;
        return lerp(c, GemCone(palette, d, pixel, n, v, place, t), inside);
    }
    const float2 edge = saturate(min(at - kGemGlassMin, kGemGlassMax - at) / pixel + 0.5);
    const float inside = edge.x * edge.y;
    c = light_only ? 0.0 : GemMetal(palette, c, at, n, from_eye);
    if (inside <= 0.0) return c;
    return lerp(c, GemGlass(kind, palette, at, pixel, n, v, place, t), inside);
}

// the light on the track round a note, on scene_capture.h's GemGlow sheet
float3 GemGlow(float3 colour, float2 uv) {
    const float2 past = (frac(uv * float2(2.0, 4.0)) - 0.5) / 0.1;  // kGemGlowUv
    const float fade = saturate(1.0 - length(past));
    return GemPaletteOf(colour).body * 0.12 * fade * fade;
}

// A tail's texture has a column a colour, kTailCell wide: across the tail is v,
// brightest in the middle, and its ends fade with u.
static const float kTailCell = 14.0 / 128.0;

// A tail being played: one of two strands that wind round each other. The game
// draws a held tail twice, the second mirrored, so the same wave in each crosses
// itself. `inner`: the second, which is dimmer and swings less far. `whammy`: 0
// to 1, which spreads them. `ahead`: the seconds the whammy has moved the bends
// on by. `taper`: 0 at the tail's end to 1, which draws the strands together
float3 GemStrand(GemPalette palette, float across, float along, float whammy, float ahead,
                 float taper, float2 pixel, bool inner, float t) {
    // the bends run to the player, and their unevenness with them. Both strands
    // share where they cross, but not how far each swings
    const float bend = along * 0.20 + (t + ahead) * 5.1;
    const float turn = bend + 0.45 * GemNoise(float3(bend * 0.45, 21.0, t * 0.3));
    const float vary = 1.0 + 0.28 * GemNoise(float3(bend * 0.60, inner ? 7.0 : 0.0, t * 0.4));
    const float swing = (inner ? 0.66 : 1.0) * lerp(0.24, 0.62, whammy) * vary *
                        lerp(0.25, 1.0, taper);
    const float from = abs(across - swing * sin(turn));
    const float width = 0.055 * lerp(0.35, 1.0, taper);
    const float soft = max(pixel.x, 0.04);
    const float core = 1.0 - smoothstep(width - soft, width + soft, from);
    // energy running along it to the player
    const float run = 0.90 + 0.35 * GemNoise(float3(along * 0.55 + (t + ahead) * 14.0, 3.0, t * 1.3));
    const float glow = 1.00 * exp(-from * 9.0) + 0.50 * exp(-from * 3.2);
    const float edge = smoothstep(0.0, 0.6, 1.0 - abs(across));
    return (palette.hot * 0.95 * core * run + palette.body * glow) * edge * taper *
           (inner ? 0.62 : 1.0);
}

// `along`: the track's distance here, which the plasma keeps to. Added to the
// track, so black is clear. `light`: DrawItem's
float3 GemTail(uint kind, float3 colour, float2 uv, float along, float2 pixel, float3 light,
               float t) {
    const GemPalette palette = GemPaletteOf(colour);
    const float across = (0.5 - uv.y) / 0.45;
    pixel.x /= 0.45;
    const float at = frac(uv.x / kTailCell);
    if (kind == kGemTailHeld || kind == kGemTailHeldInner)
        return GemStrand(palette, across, along, light.y, light.z,
                         smoothstep(0.0, 10.0, light.x - along), pixel,
                         kind == kGemTailHeldInner, t);
    const float end = 1.0 - smoothstep(0.2, 0.95, at);
    const float2 p = float2(across * 1.5, along * 0.20 + t * 0.3);
    const float blur = length(float2(pixel.x * 1.5, pixel.y * 0.20));
    const float heat = 0.40 + 0.85 * GemPlasma(p, t, blur);
    const float kCore = 0.11;
    const float soft = max(pixel.x, 0.05);
    const float core = 1.0 - smoothstep(kCore - soft, kCore + soft, abs(across));
    const float round = sqrt(saturate(1.0 - across * across / (kCore * kCore)));
    const float past = saturate(1.0 - abs(across) / 0.5);
    return (GemRamp(palette, heat) * lerp(0.45, 1.0, round) * core +
            palette.body * 0.40 * past * past) * end * (kind == kGemTailDropped ? 0.22 : 1.0);
}

// A hit's light on the track, which spreads as it fades. `light`: DrawItem's
float3 GemHitLight(float3 colour, float2 at, float3 light) {
    const GemPalette palette = GemPaletteOf(colour);
    const float2 d = (at - light.xy) * float2(1.0, 0.5);
    const float reach = lerp(7.0, 2.6, sqrt(light.z));
    const float near = exp(-dot(d, d) / (reach * reach));
    return (palette.body * 0.15 + palette.hot * 0.07 * near * near * near) * near * light.z;
}

float ButtonBox(float2 p, float2 low, float2 high, float r) {
    const float2 q = abs(p - (low + high) * 0.5) - (high - low) * 0.5 + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

// native_sharp_strikeline: the light under a strikeline button's glass, or its
// grey after a miss. `c`: the button as the game draws it; `light`: DrawItem's.
// Places are sharp_art.cpp's, in the guitar sheet's pixels
float4 GemButtonLight(float3 c, float3 colour, float2 uv, float2 pixel, float3 light, float t,
                      bool light_only) {
    const float rows = abs(light.z);
    const float2 p = float2(uv.x * 256.0, frac(uv.y * rows) * 51.2);
    const float aa = max(0.6 * length(pixel * float2(256.0, rows * 51.2)), 0.1);
    const float frame =
        saturate(0.5 - ButtonBox(p, float2(11.5, 1.8), float2(180.0, 47.4), 4.5) / aa);
    if (light.x < 0.0) {
        const float grey = dot(c, float3(0.3, 0.5, 0.2)) * 0.55;
        return light_only ? 0.0 : float4(grey + c * 0.12, frame * -light.x);
    }
    GemPalette palette = GemPaletteOf(colour);
    const float hit = light.x;
    const float held = light.y;
    const float lit = max(hit, held * 0.90);
    if (light.z < 0.0) {
        palette.body = lerp(palette.body, float3(1.00, 0.70, 0.05), 0.6 * lit);
        palette.hot = lerp(palette.hot, float3(1.00, 0.88, 0.34), 0.6 * lit);
    }
    const float x = (p.x - 95.7) / 78.0;
    const float y = (p.y - 29.0) / 14.0;
    // a bar along each pane, in a flood of the lane's colour
    const float2 pane = (p.y - float2(21.4, 36.7)) / 5.2;
    const float bars = dot(exp(-pane * pane), 1.0) / (1.0 + pow(abs(x) / 0.84, 6.0));
    const float flood = exp(-0.55 * x * x - 0.35 * y * y);
    // it breaks up into plasma as it cools, and while a note is held
    const float loose = max(held > 0.0 ? 0.0 : smoothstep(0.75, 0.15, hit), held * (1.0 - hit) * 0.75);
    const float plasma = GemPlasma(float2(x * 2.4, y * 0.9 - t * 1.1) + floor(uv.y * rows) * 7.0,
                                   t * 1.6, pixel.x * 256.0 * 0.03);
    const float broken = lerp(1.0, 0.62 + 0.75 * plasma, loose);
    float3 glow = (palette.body * flood * 0.72 + palette.hot * bars * 0.85) * lit;
    // too bright in the middle of a bar to have a colour
    glow += lerp(1.0, palette.hot, 0.12) * pow(bars, 1.3) * 1.05 * pow(lit, 1.4);
    return float4(glow * broken * frame, 1.0);
}

// where a texture has the colour of the note, tail or button at uv
float2 GemColourUv(uint kind, float2 uv, float3 light) {
    // the button's frame, at its left
    if (kind == kGemButtonLight)
        return float2(0.055, (floor(uv.y * abs(light.z)) + 0.5) / abs(light.z));
    if (kind == kGemHitLight) return uv;
    if (kind >= kGemTail) return float2((floor(uv.x / kTailCell) + 0.15) * kTailCell, 0.42);
    return (floor(uv * float2(2.0, 4.0)) + kGemColourAt) / float2(2.0, 4.0);
}
