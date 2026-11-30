uniform bool u_HasWaterMask;
uniform bool u_WaterRipples;
uniform sampler2D u_WaterMask;
uniform vec3 u_WaterCentre;
uniform vec4 u_WaterWaves[4];

vec3 oceanGlint(vec3 position, vec3 view, vec3 sun, vec3 dx, vec3 dy)
{
    vec3 up = normalize(position - u_WaterCentre);
    float sunUp = dot(up, sun);
    if (sunUp <= 0.0 || dot(up, view) <= 0.0) return vec3(0.0);

    // Move unresolved ripple slopes into the reflection lobe rather than
    // sampling waves smaller than a pixel at altitude or grazing angles.
    float variance = 0.030;
    vec3 slope = vec3(0.0);
    if (u_WaterRipples) {
        for (int i = 0; i < 4; ++i) {
            vec4 wave = u_WaterWaves[i];
            float footprint = max(abs(dot(wave.xyz, dx)), abs(dot(wave.xyz, dy)));
            float detail = 1.0 - smoothstep(0.65, 2.5, footprint);
            float amplitude = 0.042 - 0.006 * float(i);
            if (detail > 0.0) {
                float phase = dot(wave.xyz, position) + wave.w;
                slope += normalize(wave.xyz) * (amplitude * detail * cos(phase));
            }
            variance += 0.5 * amplitude * amplitude * (1.0 - detail * detail);
        }
    }
    vec3 normal = normalize(up - (slope - up * dot(up, slope)));
    float nDotL = dot(normal, sun);
    float nDotV = dot(normal, view);
    if (min(nDotL, nDotV) <= 0.0) return vec3(0.0);
    vec3 halfVector = normalize(view + sun);
    float nDotH = dot(normal, halfVector);
    if (nDotH < 0.7) return vec3(0.0);

    // Beckmann distribution for the wave slopes, with Smith masking and
    // Schlick Fresnel for the air-water interface.
    float cosine2 = nDotH * nDotH;
    float tangent2 = max(0.0, 1.0 / cosine2 - 1.0);
    float distribution = exp(-tangent2 / variance) / (3.14159265 * variance * cosine2 * cosine2);
    float fresnel = 0.0204 + 0.9796 * pow(clamp(1.0 - dot(view, halfVector), 0.0, 1.0), 5.0);
    float lightMask = nDotL + sqrt(variance + (1.0 - variance) * nDotL * nDotL);
    float viewMask = nDotV + sqrt(variance + (1.0 - variance) * nDotV * nDotV);
    float reflected = distribution * fresnel * nDotL / (lightMask * viewMask);
    vec3 sunTint = exp(-vec3(0.026, 0.055, 0.105) / (sunUp + 0.055));
    return sunTint * (reflected * smoothstep(0.0, 0.012, sunUp));
}
