// Part of the Orbiter Visualisation Project D3D9 client.
// Dual licensed under GPL v3 and LGPL v3. See ../GPL.txt and ../LGPL.txt.
sampler2D projectedGroundDepth : register(s3);
float4 shadowViewport : register(c28);

// The footprint is draped onto the currently rendered terrain. A closer
// ridge must remain lit if it hides that footprint. Empty texels are zero.
float ShadowSun(float2 vpos, float viewZ)
{
    float2 uv = (vpos + 0.5) * shadowViewport.xy;
    float projectedZ = tex2D(projectedGroundDepth, uv).r;
    return projectedZ > 0 && projectedZ <= viewZ + 0.025f ? shadowViewport.w : 1.0f;
}
