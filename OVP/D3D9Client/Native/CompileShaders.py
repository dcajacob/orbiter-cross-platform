"""Compile the original OVP effect entry points into native DXVK's D3D9 bytecode."""
import argparse
from pathlib import Path
import re
import struct
import subprocess


def definition(source, name):
    # The legacy .fx files combine effects and HLSL. Only send the selected
    # entry points and their declarations to the standalone shader compiler.
    pattern = rf"^(?:struct\s+{name}\b|\w+\s+{name}\s*\()[^{{]*{{"
    match = re.search(pattern, source, re.MULTILINE)
    if not match:
        raise ValueError(f"Cannot find {name}")
    depth = 1
    for brace in re.finditer(r"[{}]", source[match.end():]):
        depth += 1 if brace[0] == "{" else -1
        if not depth:
            end = match.end() + brace.end()
            return source[match.start():end] + (";" if source[match.start():].startswith("struct") else "")
    raise ValueError(f"Unterminated {name}")


def sampler_register(shader, name):
    # SM3 has combined samplers. vkd3d allocates the TextureCube/SamplerState
    # pair a new register, regardless of its separate HLSL t# and s# bindings.
    base = shader.index(b"CTAB") + 4
    count, info = struct.unpack_from("<II", shader, base + 12)
    for i in range(count):
        offset, register_set, index = struct.unpack_from("<IHH", shader, base + info + 20*i)
        if register_set == 3 and shader.startswith(name.encode() + b"\0", base + offset):
            return index
    raise ValueError(f"missing compiled sampler {name}")


def compile_shaders(compiler, output):
    directory = Path(__file__).resolve().parent.parent / "shaders"
    sources = {name: (directory / name).read_text(encoding="latin1") for name in
               ("D3D9Client.fx", "Mesh.fx", "PBR.fx", "Planet.fx", "Common.hlsl")}
    def definitions(file, names):
        return "\n".join(definition(sources[file], name) for name in names.split())

    # Bind the shader constants set by Device.cpp. Row-major members have the
    # same memory layout as the D3D9 world and projection matrices.
    common = """
#define LMODE 0
#define SHDMAP 0
row_major float4x4 gW : register(c0);
row_major float4x4 gVP : register(c4);
""" + definitions("D3D9Client.fx", "NTVERTEX MESH_VERTEX TILEVERTEX POSTEX SimpleVS ShadowTexVS Sun Mtrl Mat") + """
Sun gSun : register(c8);
float gMix : register(c13);
sampler2D SimpleS : register(s0);
"""
    # The community client's default vessel shadow filter uses a 3x3 kernel.
    vessel_shadow = """
#undef SHDMAP
#define SHDMAP 1
#define KERNEL_RADIUS 2.0f
row_major float4x4 gLVP : register(c48);
float4 gSHD : register(c52);
#define gShadowsEnabled (gSHD.y > 0)
sampler2D ShadowS : register(s4);
""" + definitions("Common.hlsl", "SampleShadows SampleShadowsEx ComputeShadow")
    # Only the primary vessel diffuse lookup uses the measured mip transition.
    def vessel_shader(names):
        shader = definitions("PBR.fx", names)
        diffuse = "tex2D(WrapS, frg.tex0.xy)"
        if shader.count(diffuse) != 1:
            raise ValueError(f"Expected one diffuse texture lookup in {names}")
        return shader.replace(diffuse, "SampleVesselDiffuse(frg.tex0.xy)")

    local_lights = (directory.parents[2] / "Src/Orbiter/Production/SceneLocalLights.inc").read_text()
    vessel = local_lights + vessel_shadow + definitions("PBR.fx", "FASTData") + """
Mtrl gMtrl : register(c16);
float gMtrlAlpha : register(c13);
static const bool gTextured = true;
float4 meshFlags : register(c27);
#define gFullyLit (meshFlags.x > 0.5)
#define gNoColor (meshFlags.y > 0.5)
#define gOITEnable (meshFlags.z > 0.5)
static const float3 gAtmColor = 0, gCameraPos = 0;
static const float gGlowConst = 0, gProxySize = 0, gInvProxySize = 0;
struct Features { bool Emis, Norm, Spec, Refl, Rghn; };
static const Features gCfg = {false, false, false, false, false};
sampler2D WrapS : register(s0);
sampler2D EmisS : register(s1);
""" + (Path(__file__).parent / "VesselDiffuse.hlsl").read_text()
    vessel += definitions("Common.hlsl", "LocalLightsEx") + vessel_shader("FAST_VS FAST_PS")
    # The stock reflective material path uses the ordinary interpolated mesh
    # normal. Both donor fragment shaders consume the same position, UV and
    # normal coordinates, so the cloud and direct passes share one vertex shader.
    pbr = vessel_shader("PBRData PBR_PS")
    # The Windows effect omits both diffuse attenuation terms when compiled
    # without _ENVMAP. Native selects that option at run time.
    pbr = pbr.replace("cDiff.rgb *= (1.0f - fRefl);",
                      "if (reflectionOptions.x > 0) cDiff.rgb *= (1.0f - fRefl);")
    pbr = pbr.replace("cDiff.rgb *= (1.0f - iFrsl*iFrsl);",
                      "if (reflectionOptions.x > 0) cDiff.rgb *= (1.0f - iFrsl*iFrsl);")
    vessel += """
#define _GLASS
#define _ENVMAP
float4 reflectionOptions : register(c57); // environment and glass effects enabled
#define gFresnel (reflectionOptions.y > 0 && gMtrl.fresnel.z > 0)
#define gPBRSw (meshFlags.w > 1.5)
static const bool gRghnSw = false;
float4 envX : register(c54), envY : register(c55), envZ : register(c56);
#define gEnvMapEnable (envX.w > 0 && any(gMtrl.reflect))
sampler2D Nrm0S, SpecS, ReflS, RghnS;
TextureCube EnvMapAS : register(t5);
SamplerState envFilter : register(s5);
float4 SampleEnvironment(float4 direction)
{
    float3 axis = direction.x*envX.xyz + direction.y*envY.xyz + direction.z*envZ.xyz;
    return EnvMapAS.SampleLevel(envFilter,axis,min(4.0,direction.w));
}
#define texCUBElod(env, coord) SampleEnvironment(coord)
float cmax(float3 v) { return max(v.x, max(v.y,v.z)); }
""" + definitions("Common.hlsl", "Light_fx") + pbr + """
float4 VesselPS(float4 sc : VPOS, FASTData frg) : COLOR
{
    if (meshFlags.w < -0.5) return gMtrl.diffuse;
    if (meshFlags.w > 2.5) {
        float4 texel = tex2D(WrapS, frg.tex0.xy);
        float alpha = texel.a * gMtrl.diffuse.a;
        if (alpha < 0.01) clip(-1);
        float3 n = normalize(frg.nrmW);
        float3 raw = texel.rgb * gMtrl.diffuse.rgb * (gSun.Ambient + saturate(-dot(gSun.Dir, n)) * saturate(gSun.Color));
        float luma = dot(raw, float3(0.2126, 0.7152, 0.0722));
        return float4(1.3 * raw / (1.0 + luma), alpha);
    }
    if (gFullyLit) return FAST_PS(sc,frg);
    float4 result;
    PBRData p = (PBRData)0;
    p.camW = frg.camW;
    p.tex0 = frg.tex0;
    p.nrmW = frg.nrmW;
#if SHDMAP > 0
    p.shdH = frg.shdH;
#endif
    if (meshFlags.w < 0.5) result = FAST_PS(sc,frg);
    else result = PBR_PS(sc,p);
    if (lampCount.x > 0)
        result.rgb = LitByVessels(result.rgb, frg.camW, frg.nrmW, tex2D(WrapS,frg.tex0.xy).rgb*gMtrl.diffuse.rgb,
                                 gMtrl.specular.rgb, gMtrl.specular.w);
    return result;
}
"""
    surface = """
float4 gTexOff : register(c14);
float4 gColor : register(c15);
Mat gMat : register(c16);
Mat gWater : register(c21);
float4 solar : register(c26);
#define gDispersion solar.x
#define gAmbient0 solar.y
#define gGlobalAmb solar.z
#define gSunAppRad solar.w
static const int gHazeMode = 0, gSpecMode = 0;
static const bool gNight = false;
static const float4 gAttennuate = 1, gInScatter = 0, gFogColor = 0, gRadius = 0;
static const float3 gCameraPos = 0;
static const float gFogDensity = 0, gDistScale = 1;
sampler2D ClampS : register(s0);
sampler2D Tex1S : register(s1);
#define Planet0S ClampS
#define Planet1S Tex1S
""" + definitions("D3D9Client.fx", "AtmosphericHaze LegacySunColor")
    shadow = """
float4 meshFlags : register(c27);
#define gOITEnable (meshFlags.z > 0.5)
static const float4 gInScatter = float4(0,0,0,1);
sampler2D WrapS : register(s0);
""" + definitions("Mesh.fx", "ShadowMeshTechVS ShadowTechPS")
    # FASTData.camW is the fragment-to-eye vector in the mesh's local axes.
    # Measure the eye ray in cloud radii. Blend glass and the two cloud-shell
    # intersections in true back-to-front order, even for a crossing mesh.
    vessel_cloud = vessel + """
float4 cloudEye : register(c29); // eye / shell radius in local axes, squared distance minus one
float4 cloudPass : register(c30); // reciprocal shell radius, requested interval
float4 VesselCloudPS(float4 sc : VPOS, FASTData frg) : COLOR
{
    float distance = length(frg.camW);
    float3 ray = -frg.camW / max(distance, 1e-6);
    float b = dot(cloudEye.xyz, ray);
    float discriminant = b*b - cloudEye.w;
    float interval = 0;
    if (discriminant > 0) {
        // Evaluate the root of smaller magnitude through the product of
        // roots to keep the near boundary precise when flying at cloud height.
        float root = sqrt(discriminant);
        float q = -b + (b < 0 ? root : -root);
        float other = cloudEye.w / q;
        float nearHit = min(q, other);
        float farHit = max(q, other);
        float t = distance * cloudPass.x;
        if (farHit > 0 && farHit < t) interval = 2;
        else if (nearHit > 0 && nearHit < t) interval = 1;
    }
    clip(0.5 - abs(interval - cloudPass.y));
    return VesselPS(sc, frg);
}
"""
    optics = "#define EARTH_HLSL\n" + (directory.parent.parent / "OGLClient/shaders/OrbitalEarth.inc").read_text() + """
float4 orbitEye : register(c100); // body-fixed kilometres, surface radius
float4 orbitSun : register(c101);
float4 orbitHaze : register(c102);
float4 orbitFog : register(c103);
float4 orbitParams : register(c104);
float4 orbitRight : register(c105), orbitUp : register(c106), orbitForward : register(c107);
float3 OnDisc(float3 ray,float3 background) {
    float4 haze = earthDiscHaze(orbitEye,orbitSun.xyz,ray,orbitHaze,orbitParams.y);
    return lerp(background,haze.rgb,haze.a);
}
"""
    orbital_sky = optics + """
struct OrbitSky {float4 pos:POSITION;float2 screen:TEXCOORD0;};
float4 pixelCenter : register(c108);
OrbitSky OrbitSkyVS(NTVERTEX v) {
    OrbitSky result;
    result.screen = v.posL.xy;
    result.pos = float4(result.screen+pixelCenter.xy,0,1);
    return result;
}
float4 dayBase : register(c109), dayHaze : register(c110);
float4 DaySkyPS(OrbitSky f):COLOR {
    float3 ray=normalize(orbitForward.xyz+f.screen.x*orbitRight.xyz+f.screen.y*orbitUp.xyz);
    float3 scatter=earthAir(orbitEye,orbitSun.xyz,ray,1e10,float3(0,0,0)).rgb;
    return float4(earthDaySky(scatter,dayBase,dayHaze),dayBase.a);
}
float4 OrbitSkyPS(OrbitSky f):COLOR {
    float3 ray=normalize(orbitForward.xyz+f.screen.x*orbitRight.xyz+f.screen.y*orbitUp.xyz);
    float altitude=length(cross(orbitEye.xyz,ray))-orbitEye.w;
    if (dot(ray,orbitEye.xyz)>=0 || altitude < -0.5 || altitude>=80) discard;
    float4 sky=earthLimb(orbitEye,orbitSun.xyz,ray,orbitHaze,orbitParams.y);
    return float4(sky.rgb/max(.00001,sky.a),sky.a*orbitParams.x);
}
"""
    cloud = optics + surface + definitions("Planet.fx", "TileVS CloudTechPS") + """
float4 cloudSide : register(c30);
float4 CloudFacePS(TileVS frg) : COLOR
{
    float facing = dot(frg.normalW, frg.toCamW);
    if ((facing >= 0) != (cloudSide.z > 0)) discard;
    float4 cloud = CloudTechPS(frg);
    if (orbitParams.x > 0) {
        float3 ray = normalize(frg.posW);
        float4 tile = tex2D(Planet0S,frg.tex0);
        float3 orbital = OnDisc(ray,tile.rgb*max(0,dot(normalize(frg.normalW),orbitSun.xyz)));
        // A grazing ray may hit a cloud tile beyond the solid horizon.
        // Fade the tile into the atmospheric column above the terrain.
        float h = length(cross(orbitEye.xyz,ray))-orbitEye.w;
        if (h > 0 && orbitHaze.a > 0)
            orbital = lerp(orbital,earthLimb(orbitEye,orbitSun.xyz,ray,orbitHaze,orbitParams.y).rgb,
                           smoothstep(0,max(.01,orbitParams.z),h));
        cloud.rgb = lerp(cloud.rgb,orbital,orbitParams.x);
    }
    return cloud;
}
"""
    ground_shadow = (Path(__file__).parent / "GroundShadow.hlsl").read_text()
    # Preserve the community base-tile lighting, supplying the visible Sun
    # color as a per-fragment input to its diffuse and specular terms.
    base_ps = definition(sources["Mesh.fx"], "BaseTilePS").replace(
        "BaseTilePS(TileMeshVS frg) : COLOR", "LitBaseTile(TileMeshVS frg, Sun gSun)")
    base_receiver = local_lights + surface + ground_shadow + definitions("Mesh.fx", "TileMeshVS BaseTileVS") + base_ps + """
float4 receiverForward : register(c31);
float4 ShadowedBasePS(float4 sc : VPOS, TileMeshVS frg) : COLOR
{
    Sun sun = gSun;
    sun.Color *= ShadowSun(sc.xy, -dot(frg.CamW, receiverForward.xyz));
    float4 result = LitBaseTile(frg, sun);
    if (lampCount.x > 0)
        result.rgb = LitByVessels(result.rgb, frg.CamW, frg.nrmW, tex2D(ClampS,frg.tex0).rgb*gMat.diffuse.rgb,
                                 gMat.specular.rgb, gMat.specPower);
    return result;
}
"""
    planet_ps = definition(sources["Planet.fx"], "PlanetTechPS").replace(
        "PlanetTechPS(TileVS frg) : COLOR", "LitPlanet(TileVS frg, float sunlight)").replace(
        "frg.diffuse", "(frg.diffuse * sunlight)")
    terrain_receiver = local_lights + surface + ground_shadow + definitions("Planet.fx", "TileVS PlanetTechVS") + planet_ps + """
float4 receiverForward : register(c31);
float4 ShadowedPlanetPS(float4 sc : VPOS, TileVS frg) : COLOR
{
    float4 result = LitPlanet(frg, ShadowSun(sc.xy, dot(frg.posW, receiverForward.xyz)));
    if (lampCount.x > 0)
        result.rgb = LitByVessels(result.rgb, -frg.posW, frg.normalW, tex2D(ClampS,frg.tex0).rgb,float3(0,0,0),0);
    return result;
}
"""
    shadow += """
float4 ProjectedDepthPS(ShadowTexVS frg) : COLOR
{
    // The donor performs cutoff and above-ground tests before writing a
    // covered fragment. gMix is one in this pass.
    return ShadowTechPS(frg).a * frg.dstW.y;
}
"""
    vessel_caster = """
row_major float4x4 gLVP : register(c48);
float4 meshFlags : register(c27);
sampler2D WrapS : register(s0);
float4 VesselDepthPS(ShadowTexVS f) : COLOR
{
    if (meshFlags.z > 0.5 && tex2D(WrapS, f.tex0.xy).a < 0.5) discard;
    return 1.0 - f.dstW.x / f.dstW.y;
}
""" + definitions("Mesh.fx", "ShadowMapOIT_VS")
    earth_terrain = optics + local_lights + ground_shadow + (Path(__file__).parent / "EarthTerrain.hlsl").read_text()
    # Both screens store emitted RGB. The HUD pass adds its ink to the glass.
    cockpit = """
float4 CockpitPS(SimpleVS frg) : COLOR
{
    float3 rgb = tex2D(SimpleS, frg.tex0).rgb;
    return float4(rgb, 1);
}
"""
    particles = """
float4 plumeScale : register(c40);
struct PlumeOut { float4 pos:POSITION; float2 uv:TEXCOORD0; float3 paint:TEXCOORD1; };
PlumeOut PlumeVS(float3 pos:POSITION, float3 paint:NORMAL, float2 uv:TEXCOORD0) {
    PlumeOut o;
    o.pos=float4(pos.xy*plumeScale.xy,0.1,pos.z);
    o.uv=uv; o.paint=paint;
    return o;
}
float4 PlumePS(PlumeOut i):COLOR {
    float4 tex = tex2D(SimpleS, i.uv);
    if (i.paint.x < 0.0) {
        return float4(float3(-i.paint.x, i.paint.y, i.paint.z), tex.a);
    }
    return tex * float4(i.paint.y, i.paint.y * (1 + i.paint.z) * 0.5, i.paint.y * i.paint.z, i.paint.x);
}
"""
    stars = """
float4 starOptions : register(c15); // x = skyBrightness, y = pointSize
struct StarOut { float4 pos:POSITION; float4 col:TEXCOORD0; float psize:PSIZE; };
StarOut StarVS(NTVERTEX v) {
    StarOut o;
    float4 c = mul(float4(v.posL, 1.0f), gVP);
    o.pos = float4(c.xy, 0.0f, c.w);
    o.psize = starOptions.y;
    float sky = saturate(starOptions.x);
    float vis = v.tex0.y > 0.5f
        ? max(0.2f, 1.0f - 0.7f * sky)
        : saturate((v.tex0.x - sky * 0.75f) / max(0.15f, 1.0f - sky * 0.5f)) * (1.0f - 0.85f * sky);
    o.col = float4(v.nrmL * vis, vis);
    return o;
}
float4 StarPS(StarOut i):COLOR {
    clip(i.col.a - 0.002f);
    return i.col;
}
"""
    rings = """
float4 ringAmbient : register(c18);
struct RingOut { float4 pos:POSITION; float2 uv:TEXCOORD0; float3 posL:TEXCOORD1; };
RingOut RingVS(NTVERTEX v) {
    RingOut o;
    float3 posW = mul(float4(v.posL, 1.0f), gW).xyz;
    o.pos = mul(float4(posW, 1.0f), gVP);
    o.uv = v.tex0;
    o.posL = v.posL;
    return o;
}
float4 RingPS(RingOut f):COLOR {
    float4 c = tex2D(SimpleS, f.uv);
    clip(c.a - 0.01f);
    float3 sunDir = normalize(-gSun.Dir);
    float t = dot(f.posL, sunDir);
    float shadow = 1.0f;
    if (t < 0.0f) {
        float d2 = max(0.0f, dot(f.posL, f.posL) - t * t);
        shadow = smoothstep(0.985f, 1.015f, sqrt(d2));
    }
    float amb = clamp(ringAmbient.x, 0.04f, 0.5f);
    return float4(c.rgb * lerp(amb, 1.0f, shadow), c.a);
}
"""
    programs = [
        ("OrbitSkyVS", "OrbitSkyPS", orbital_sky),
        (None, "DaySkyPS", orbital_sky),
        ("PlumeVS", "PlumePS", particles),
        ("StarVS", "StarPS", stars),
        ("RingVS", "RingPS", rings),
        ("ShadowMapOIT_VS", "VesselDepthPS", vessel_caster),
        ("EarthTerrainVS", "EarthTerrainPS", earth_terrain),
        ("BasicVS", "PanelTechPS", definitions("D3D9Client.fx", "BasicVS PanelTechPS")),
        (None, "CockpitPS", cockpit),
        ("FAST_VS", "VesselPS", vessel),
        (None, "VesselCloudPS", vessel_cloud),
        ("BaseTileVS", "ShadowedBasePS", base_receiver),
        ("PlanetTechVS", "ShadowedPlanetPS", terrain_receiver),
        (None, "CloudFacePS", cloud),
        ("ShadowMeshTechVS", "ProjectedDepthPS", shadow),
        (None, "ShadowTechPS", shadow),
    ]
    lines = ["// Generated from the community D3D9Client shaders. See CompileShaders.py.",
             "// See the source effects and native .hlsl files for their OVP license notices.", "#pragma once"]
    cube_samplers = set()
    for vs, ps, source in programs:
        for entry, profile in ((vs, "vs_3_0"), (ps, "ps_3_0")):
            if entry is None:
                continue
            raw = subprocess.run([compiler, "-x", "hlsl", "-b", "d3dbc", "-p", profile, "-e", entry],
                                 input=(common + source).encode(), stdout=subprocess.PIPE, check=True).stdout
            if entry in ("VesselPS", "VesselCloudPS"):
                cube_samplers.add(sampler_register(raw, "envFilter+EnvMapAS"))
            words = [f"0x{n[0]:08x}" for n in struct.iter_unpack("<I", raw)]
            lines.append(f"constexpr unsigned {entry}[] = {{")
            lines.extend("    " + ", ".join(words[i:i+8]) + "," for i in range(0, len(words), 8))
            lines.append("};")
    if len(cube_samplers) != 1 or cube_samplers & {0, 3, 4}:
        raise ValueError(f"vessel shaders need one shared, unreserved environment sampler: {cube_samplers}")
    lines.append(f"constexpr unsigned EnvironmentSampler = {cube_samplers.pop()};")
    output.write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", help="vkd3d-compiler with HLSL to d3dbc support (tested with 1.17)")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    compile_shaders(args.compiler, args.output)
