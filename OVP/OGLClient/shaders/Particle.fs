#version 330 core
#include Common.inc
#include LogDepth.inc

layout(location = 0) out vec4 color;

in vec2 TexCoord;
in vec3 Smoke;
in float Alpha;
in vec4 texCol;
in float flogz;
float smokeNoise(vec2 p)
{
    vec2 cell = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    vec4 corners = fract((dot(cell, vec2(1.0, 57.0)) + vec4(0.0, 1.0, 57.0, 58.0)) * 0.1031);
    corners *= corners + 33.33;
    corners = fract(corners * (2.0 * corners));
    return mix(mix(corners.x, corners.y, f.x), mix(corners.z, corners.w, f.x), f.y);
}

void main()
{
    vec4 tex = texture(colorTexture, TexCoord);
    // Fade the detail before its features become smaller than a pixel.
    vec2 footprint = fwidth(Smoke.xy);
    float strength = Smoke.z * (1.0 - smoothstep(0.3, 0.9, max(footprint.x, footprint.y)));
    if (strength > 0.0) {
        float coarse = smokeNoise(Smoke.xy);
        float detail = smokeNoise(Smoke.xy * 2.17 + vec2(0.75, -1.2) * coarse);
        float density = mix(coarse, detail, 0.32);
        // Modulate the existing puff envelope so transparent texels stay transparent.
        float rim = min(1.0, 5.0 * tex.a) * (1.0 - 0.75 * tex.a);
        tex.a = clamp(tex.a + 0.62 * strength * (density - 0.59) * rim, 0.0, 1.0);
        tex.rgb *= 1.0 + 0.24 * strength * (density - 0.5);
    }
    vec4 c = texCol;
    c.a = Alpha;

    color = tex * c;
	gl_FragDepth = FS_LOGZ(flogz);
}
