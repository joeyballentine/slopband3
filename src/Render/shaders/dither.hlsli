// Up to a level of 8 bits added or taken away, triangular (two
// interleaved-gradient noises of the pixel), so a smooth gradient rounds to a
// fine mix of the two levels around it rather than to steps; the same pattern
// every frame
float3 DitherTo8(float2 pos, float3 c) {
    const float a = frac(52.9829189 * frac(dot(pos, float2(0.06711056, 0.00583715))));
    const float b = frac(52.9829189 * frac(dot(pos + float2(113.0, 59.0),
                                                 float2(0.06711056, 0.00583715))));
    return saturate(c + (a + b - 1.0) / 255.0);
}
