// native_hdr's maths, shared as post_model.hlsli's is: hdr.hlsl compiles it as
// HLSL, hdr_model.h as C++. Floats and what both languages have only.
//
// The finished picture stays RB3's 8-bit one. How far each pixel's light went
// past white before it was clipped travels beside it, in the alpha nothing else
// uses: 1 is none, so whatever ImGui draws over it opaque, and the presenter's
// own clear, take it away.

// past white, in the picture's own (gamma) units; more is clipped
static const float kHdrMaxOver = 2.0f;
// the curve SDR displays show the game with
static const float kHdrGamma = 2.2f;

// square root: finer steps where the light is faint
float HdrAlpha(float over) {
    return 1.0f - sqrt(min(max(over, 0.0f), kHdrMaxOver) / kHdrMaxOver);
}

float HdrOverOf(float alpha) {
    const float code = min(max(1.0f - alpha, 0.0f), 1.0f);
    return code * code * kHdrMaxOver;
}

// How many times brighter than SDR to show a pixel `over` past white, with
// white at `paper` nits: as the light would be unclipped, easing into `peak`.
float HdrGain(float over, float paper, float peak) {
    const float room = peak - paper;
    if (room <= 0.0f) return 1.0f;
    const float light = paper * (pow(1.0f + over, kHdrGamma) - 1.0f);
    return 1.0f + room * (1.0f - exp(-light / room)) / paper;
}
