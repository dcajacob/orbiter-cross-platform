// Part of the Orbiter Visualisation Project D3D9 client.
// Dual licensed under GPL v3 and LGPL v3. See ../GPL.txt and ../LGPL.txt.

// Level-zero dimensions for the stock 4x anisotropic vessel sampler.
// A zero width selects the ordinary community sampler for this draw.
float4 vesselDiffuseFilter : register(c59);

// The xps15 texel impulse resolves a central lookup, a symmetric pair,
// then an outer pair at three times the inner distance.
float4 SampleVesselLevel(float2 uv, float level, float ratio, float2 texelStep)
{
    const float threshold = 1.475;
    if (ratio <= threshold) return tex2Dlod(WrapS, float4(uv, 0, level));
    const float maxInner = 47.0 / 64.0;
    float inner = min(maxInner, 2 * maxInner * (1 - threshold / ratio));
    float2 delta = inner * texelStep;
    float4 pair = tex2Dlod(WrapS, float4(uv - delta, 0, level))
                + tex2Dlod(WrapS, float4(uv + delta, 0, level));
    if (ratio <= 2 * threshold) return 0.5 * pair;
    float4 outer = tex2Dlod(WrapS, float4(uv - 3*delta, 0, level))
                 + tex2Dlod(WrapS, float4(uv + 3*delta, 0, level));
    return 0.5 * lerp(pair, outer, 1 - 2 * threshold / ratio);
}

// Approximation to the xps15 sampler's length in texture space. Rotating
// a level-coloured texture distinguishes this from Euclidean length.
float VesselTexelSpan(float2 gradient)
{
    float2 a = abs(gradient);
    return max(a.x, a.y) + (11.0 / 32.0) * min(a.x, a.y);
}

float4 SampleVesselDiffuse(float2 uv)
{
    if (vesselDiffuseFilter.x == 0) return tex2D(WrapS, uv);

    float2 dx = ddx(uv);
    float2 dy = ddy(uv);
    float2 size = vesselDiffuseFilter.xy;
    float2 x = dx * size;
    float2 y = dy * size;

    // Choose among the screen axes and diagonals. Keep the selected vector
    // for tap placement and use its measured span to select the mip levels.
    float2 axial = VesselTexelSpan(x) >= VesselTexelSpan(y) ? x : y;
    float2 diagonal = VesselTexelSpan(x+y) >= VesselTexelSpan(x-y) ? x+y : x-y;
    diagonal *= 11.0 / 16.0;
    float2 direction = VesselTexelSpan(axial) >= VesselTexelSpan(diagonal) ? axial : diagonal;
    float major = VesselTexelSpan(direction);
    if (major <= 1.0) return tex2Dgrad(WrapS, uv, dx, dy);
    float minor = min(major, abs(x.x*y.y - x.y*y.x) / major);

    // Level-coloured and striped textures measured on xps15. The reference
    // holds integer mips and narrows the linear transition between them.
    float width = max(1.0, max(minor, major * 0.25));
    float lod = log2(width);
    float blend = saturate((frac(lod) - 0.5) * 1.75 + 0.5);
    float level = floor(lod) + floor(blend);
    blend = frac(blend);
    float ratio = major / width;
    float stretch = exp2(blend);
    // A one-texel displacement at the lower level in normalized UVs.
    // The impulse broadens on the finer mip during a transition. On the
    // coarser mip the same footprint can already fit within one lookup.
    float2 mipAxis = normalize(direction) * exp2(level) / size;
    float4 lower = SampleVesselLevel(uv, level, ratio, mipAxis * stretch);
    if (blend == 0) return lower;
    float4 upper = SampleVesselLevel(uv, level + 1, ratio * stretch * 0.5, mipAxis * 2);
    return lerp(lower, upper, blend);
}
