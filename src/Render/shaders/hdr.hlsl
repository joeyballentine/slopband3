// native_hdr's passes, Direct3D 12 only. Each stage is compiled with one of the
// HDR_* defines below (tools/shaders/build_shaders.py), into hdr_shaders.gen.h;
// rerun it after changing this file or one it includes.
//
// - PSDownsampleHdr, PSResolveHdr, PSCompositeHdr, PSCompositeHistoryHdr,
//   PSOverlayStartHdr: post.hlsl's, for a floating point scene and picture.
//   The picture's colour is as in SDR; its alpha is how far past white the
//   venue went there, which the overlay's draws cover as they do the colour
// - PSGammaHdr: gamma.hlsl's pass, that and the overlay's own light past white
//   into the 8-bit picture's alpha (hdr_model.hlsli)
// - PSFsrEasuHdr, PSFsrRcasHdr: fsr.hlsl's with alpha carried along
// - PSHdrOutput: the finished window, scRGB (hdr_present.cpp)
//
// All but the last run on SDL_gpu with post.hlsl's VSFullscreen, the last on
// hdr_present.cpp's own command list with present.hlsl's VSPresent.

#include "hdr_model.hlsli"

float Brightest(float3 c) { return max(c.r, max(c.g, c.b)); }

#if defined(HDR_POST)

#define POST_HDR
// past white, and clipped by RB3's 8-bit targets
static float3 post_over = 0.0;
#include "post.hlsl"

float OverAlpha(float3 rgb) {
    return min(Brightest(post_over + max(rgb - 1.0, 0.0)), kHdrMaxOver);
}

// the bloom's and the DOF's levels are of the picture SDR has
float4 PSDownsampleHdr(PostIn i) : SV_Target0 {
    const float2 uv = PixelUv(i);
    float4 t[4];
    [unroll] for (int k = 0; k < 4; k++)
        t[k] = saturate(color_tex.SampleLevel(color_sampler, QuadTap(uv, params.half_pixel, k), 0));
    return Quad(t[0], t[1], t[2], t[3], params.mode.y != 0u);
}

float4 PSResolveHdr(PostIn i) : SV_Target0 {
    const float3 c = color_tex.Load(int3(int2(i.pos.xy), 0)).rgb;
    return float4(saturate(c), OverAlpha(c));
}

float4 PSCompositeHdr(PostIn i) : SV_Target0 {
    float alpha;
    const float3 rgb = CompositeAt(i, alpha);
    return float4(saturate(rgb), OverAlpha(rgb));
}

CompositeOut PSCompositeHistoryHdr(PostIn i) {
    float alpha;
    const float3 rgb = CompositeAt(i, alpha);
    CompositeOut o;
    o.color = float4(saturate(rgb), OverAlpha(rgb));
    o.history = float4(o.color.rgb, alpha);
    if ((params.flags.x & kPostTrails) != 0u) {
        o.history = Trails(params, rgb, prev_tex.Load(int3(int2(i.pos.xy), 0)));
        o.color.rgb = o.history.rgb;
        // the last frame's picture in this one's place
        if (o.history.a == 1.0) o.color.a = 0.0;
    }
    return o;
}

OverlayStartOut PSOverlayStartHdr(PostIn i) {
    OverlayStartOut o = PSOverlayStart(i);
    o.color = color_tex.Load(int3(int2(i.pos.xy), 0));
    return o;
}

#elif defined(HDR_GAMMA)

#include "dither.hlsli"
#include "gamma.hlsl"

float4 PSGammaHdr(GammaIn i) : SV_Target0 {
    const float4 c = color_tex.Load(int3(int2(i.pos.xy), 0));
    return float4(Graded(DitherTo8(i.pos.xy, c.rgb)),
                  HdrAlpha(c.a + max(Brightest(c.rgb) - 1.0, 0.0)));
}

#elif defined(HDR_FSR)

#include "fsr.hlsl"

float4 PSFsrEasuHdr(FsrIn i) : SV_Target0 {
    float2 size;
    color_tex.GetDimensions(size.x, size.y);
    // con0.xy: output pixels to input ones
    const float2 uv = i.pos.xy * asfloat(con0.xy) / size;
    return float4(PSFsrEasu(i).rgb, color_tex.SampleLevel(color_sampler, uv, 0.0).a);
}

float4 PSFsrRcasHdr(FsrIn i) : SV_Target0 {
    return float4(PSFsrRcas(i).rgb, color_tex.Load(int3(int2(i.pos.xy), 0)).a);
}

#elif defined(HDR_OUTPUT)

cbuffer HdrOutputConstants : register(b0) {
    float paper;  // nits
    float peak;
    // the display is in HDR; otherwise Windows encodes this as sRGB again, and
    // the SDR picture must come back out as it was
    uint hdr;
};

Texture2D<float4> window_tex : register(t0);

float SrgbToLinear(float c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }

float4 PSHdrOutput(float4 pos : SV_Position) : SV_Target0 {
    const float4 c = window_tex.Load(int3(int2(pos.xy), 0));
    if (hdr == 0u) return float4(SrgbToLinear(c.r), SrgbToLinear(c.g), SrgbToLinear(c.b), 1.0);
    const float nits = paper * HdrGain(HdrOverOf(c.a), paper, peak);
    return float4(pow(c.rgb, kHdrGamma) * nits / 80.0, 1.0);
}

#endif
