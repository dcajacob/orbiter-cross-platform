// Earth land lighting from NewPlanet.hlsl and Scatter.hlsl, OVP.
// Copyright (C) 2022-2026 Jarmo Nikkanen. Licensed under LGPL v2.
// Register values are populated from the active Earth scattering profile.
float4 rayWave : register(c32);      // RGB wavelength weights; inverse scale height
float4 mieWave : register(c33);
float4 extinction : register(c34);   // Ray/Mie extinction, Ray/Mie in-scattering
float4 airShell : register(c35);     // minimum planet radius, outer radius, Sun intensity, terrain slope
float4 terrainTone : register(c36);  // inverse gamma, terrain exposure, HDR exposure, global ambient
float4 twilight : register(c37);    // twilight distance and brightness, HG and phase bias
float4 skyAmbient : register(c38);
float4 tileCenter : register(c39);   // geocentric tile origin, metres
float4 landGrid : register(c40);     // minimum elevation, elevation span, slice width, slice count
float4 landAxisU : register(c41);    // camera tangent ZeroAz, geocentric camera radius
float4 landAxisV : register(c42);    // camera tangent SunAz, sine of horizon angle (AngCtr)
sampler2D landDiffuse : register(s0);
sampler2D landMask : register(s1);
float4 maskUv : register(c43);
float4 surfaceFlags : register(c44);

float OuterDistance(float r, float outward)
{
    float a = r * outward;
    float d = (airShell.y-r)*(airShell.y+r);
    float root = sqrt(max(0, a*a+d));
    return max(0, outward > 0 ? d/max(1, root+a) : root-a);
}

// Scatter.hlsl Gauss7 evaluates both exponential density columns together.
float2 OpticalDepth(float r, float outward, float distance)
{
    const float4 n0 = float4(.0714,.21428,.35714,.5);
    const float4 n1 = float4(.64285,.78571,.92857,0);
    const float4 w0 = float4(.1295,.27971,.38183,.41796);
    const float4 w1 = float4(.38183,.27971,.1295,0);
    float4 d0 = distance*n0, d1 = distance*n1;
    float4 a0 = sqrt(r*r+d0*(d0+2*r*outward)) - airShell.x;
    float4 a1 = sqrt(r*r+d1*(d1+2*r*outward)) - airShell.x;
    return .5*distance*float2(
        dot(w0,exp(clamp(-a0*rayWave.w,-20,20)))+dot(w1,exp(clamp(-a1*rayWave.w,-20,20))),
        dot(w0,exp(clamp(-a0*mieWave.w,-20,20)))+dot(w1,exp(clamp(-a1*mieWave.w,-20,20))));
}

float3 Transmission(float2 depth)
{
    return exp(-(rayWave.rgb*extinction.x*depth.x + mieWave.rgb*extinction.y*depth.y));
}

float3 SunAt(float r, float elevation)
{
    // GetSunColor addresses the donor's SunColor table over [-.33,.25].
    float a = clamp(elevation,-.33,.25);
    return Transmission(OpticalDepth(r,a,OuterDistance(r,a)));
}

// Lengths to the four angular texel centers of a LandView slice are bilinearly
// filtered before integrating the two density columns along the representative chord.
// This preserves the finite footprint at the camera and the spherical limb geometry.
float2 LandSliceColumn(float r, float4 chordFactor, float4 weights)
{
    float cr = landAxisU.w;
    float height = cr-r;
    float distance = dot(weights, sqrt(height*height + r*cr*chordFactor));
    float outward = clamp((height*(cr+r)-distance*distance) / max(1,2*r*distance), -1, 1);
    return OpticalDepth(r,outward,min(distance,OuterDistance(r,outward)));
}

float2 LandViewColumn(float3 toSurface, float r)
{
    float width = landGrid.z;
    float span = landAxisV.w;
    // NrmToUV in the camera tangent frame. Subtracting the eye before taking
    // these dots retains metre-scale offsets when Earth coordinates are large.
    float2 tangent = float2(dot(toSurface,landAxisU.xyz),dot(toSurface,landAxisV.xyz));
    float2 uv = saturate(.5 + .5*tangent/max(.001,r*span));
    float2 texel = uv*width-.5;
    float2 f = frac(texel);
    float4 weights = float4((1-f.x)*(1-f.y), f.x*(1-f.y), (1-f.x)*f.y, f.x*f.y);
    float2 lo = (clamp(floor(texel),0,width-1)+.5)*(2/width)-1;
    float2 hi = (clamp(floor(texel)+1,0,width-1)+.5)*(2/width)-1;
    float4 qx = float4(lo.x,hi.x,lo.x,hi.x);
    float4 qy = float4(lo.y,lo.y,hi.y,hi.y);
    float4 sinSq = min(1,qx*qx+qy*qy)*span*span; // uvToLoc clamps to the unit disk
    float4 chordFactor = 2*sinSq/(1+sqrt(max(0,1-sinSq)));

    // GetLandView samples with Nc-1 intervals, while LandView generated each
    // radial slice at j/Nc. Both offsets are relative to the minimum planet radius.
    float slice = saturate((r-airShell.x-landGrid.x)/max(1,landGrid.y))*(landGrid.w-1);
    float step = landGrid.y/landGrid.w;
    float r0 = airShell.x+landGrid.x+floor(slice)*step;
    float2 a = LandSliceColumn(r0,chordFactor,weights);
    float2 b = LandSliceColumn(r0+step,chordFactor,weights);
    return lerp(a,b,frac(slice));
}

struct EarthLand {
    float4 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 direct : TEXCOORD1;
    float3 ambient : TEXCOORD2;
    float3 haze : TEXCOORD3;
    float3 toEye : TEXCOORD4;
    float3 normal : TEXCOORD5;
};

EarthLand EarthTerrainVS(TILEVERTEX v)
{
    EarthLand outVS;
    float3 toSurface = mul(float4(v.posL,1),gW).xyz;
    outVS.pos = mul(float4(toSurface,1),gVP);
    outVS.uv = v.tex0;
    outVS.toEye = -toSurface;
    outVS.normal = v.normalL;
    float3 surface = tileCenter.xyz + v.posL;
    float r = length(surface);
    float3 up = surface/r;
    float3 n = normalize(v.normalL);
    float3 sun = -gSun.Dir;
    float elevation = dot(up,sun);
    float3 beam = SunAt(r,elevation);
    float3 solar = beam * airShell.z;
    solar /= max(1, max(solar.r,max(solar.g,solar.b)));

    float slope = clamp(dot(n-up,sun)*airShell.w,-.3*airShell.w,.3*airShell.w);
    slope = slope > 0 ? 2*slope : slope;
    float diffuse = 1-pow(1-saturate(elevation),2);
    float twilightFactor = 1-smoothstep(0,twilight.x,-elevation);
    float3 ambient = normalize(skyAmbient.rgb + 4*solar) * twilightFactor * skyAmbient.g * .5;
    ambient *= exp(-(r-airShell.x)*rayWave.w)*extinction.z*6e5*twilight.y;

    float toEyeDistance = length(toSurface);
    float3 toEye = -toSurface / max(toEyeDistance,.01);
    float2 column = LandViewColumn(toSurface,r);
    float3 atten = Transmission(column);
    outVS.direct = float4(atten*2*solar*diffuse*(1+slope), outVS.pos.w);
    outVS.ambient = atten*(ambient+terrainTone.w*skyAmbient.rgb)*saturate(1+slope);

    // Integrate single scattering along the surface-to-camera segment. The
    // same columns attenuate the surface, sunlight supplies the source term.
    float cosPhase = dot(-toEye,sun);
    float rayPhase = .25*(4+cosPhase*cosPhase);
    float g = twilight.z;
    float miePhase = 8*pow(1-g*g,.75)/(1-g*cosPhase)+twilight.w;
    float3 tau = rayWave.rgb*extinction.x*column.x+mieWave.rgb*extinction.y*column.y;
    float3 averageTransmission = (1-atten)/max(tau,1e-5);
    outVS.haze = beam*airShell.z*averageTransmission*(rayWave.rgb*extinction.z*column.x*rayPhase +
        mieWave.rgb*extinction.w*column.y*miePhase);
    return outVS;
}

float4 EarthTerrainPS(float4 sc : VPOS, EarthLand f) : COLOR
{
    float3 albedo = tex2D(landDiffuse,f.uv).rgb;
    float4 m = tex2D(landMask, f.uv * maskUv.xy + maskUv.zw);
    float3 up = normalize(f.normal);
    float3 sunDir = -gSun.Dir;
    float nDotL = max(0.0f, dot(up, sunDir));
    float water = 1.0f - m.a;
    float3 rawGlint = 0.0f;
    float3 glint = 0.0f;
    if (surfaceFlags.y > 0.5f && water > 0.0f && nDotL > 0.0f) {
        float3 view = normalize(f.toEye);
        float nDotV = dot(up, view);
        if (nDotV > 0.0f) {
            float3 halfVec = normalize(view + sunDir);
            float nDotH = dot(up, halfVec);
            if (nDotH >= 0.7f) {
                float variance = surfaceFlags.z > 0.0f ? surfaceFlags.z : 0.030f;
                float cos2 = nDotH * nDotH;
                float tan2 = max(0.0f, 1.0f / cos2 - 1.0f);
                float dist = exp(-tan2 / variance) / (3.14159265f * variance * cos2 * cos2);
                float fresnel = 0.0204f + 0.9796f * pow(saturate(1.0f - dot(view, halfVec)), 5.0f);
                float lMask = nDotL + sqrt(variance + (1.0f - variance) * nDotL * nDotL);
                float vMask = nDotV + sqrt(variance + (1.0f - variance) * nDotV * nDotV);
                float refl = dist * fresnel * nDotL / (lMask * vMask);
                float3 sunTint = exp(-float3(0.026f, 0.055f, 0.105f) / (nDotL + 0.055f));
                rawGlint = water * refl * smoothstep(0.0f, 0.012f, nDotL) * sunTint;
                glint = 1.3f * rawGlint / (1.0f + dot(rawGlint, float3(0.2126f, 0.7152f, 0.0722f)));
            }
        }
    }
    float3 cityLights = 0.0f;
    if (surfaceFlags.x > 0.0f) {
        float night = smoothstep(0.10f, -0.05f, dot(up, sunDir));
        cityLights = m.rgb * night * surfaceFlags.x;
    }
    float shadow = ShadowSun(sc.xy, f.direct.w);
    float3 tex = pow(saturate(albedo),terrainTone.x)*terrainTone.y;
    float3 lit = tex*(f.direct.rgb*shadow+f.ambient)+f.haze;
    float3 color = 1-exp(-terrainTone.z*max(0,lit)) + glint*shadow + cityLights;
    if (orbitParams.x > 0) {
        float3 ray = -normalize(f.toEye);
        float3 ground = earthGroundLit(albedo, rawGlint + cityLights, f.normal, orbitSun.xyz, orbitFog,
                                       f.direct.w*.001);
        color = lerp(color,OnDisc(ray,ground),orbitParams.x);
    }
    if (lampCount.x > 0)
        color = LitByVessels(color, f.toEye, f.normal, albedo, float3(0,0,0), 0);
    return float4(color,1);
}
