// MIT License. Body-fixed positions in kilometres. Shared by GL, Vulkan and SM3.
#ifdef EARTH_HLSL
#define vec3 float3
#define vec4 float4
#define mix lerp
#endif

// Vulkan's eight-sample atmospheric column. The sky and a finite ray use
// the same optical depth; the last component is opacity over the star field.
vec4 earthAir(vec4 eye, vec3 sun, vec3 ray, float distanceKm, vec3 background) {
    float b = dot(eye.xyz,ray);
    float impact = length(cross(eye.xyz,ray));
    float top = eye.w + 80.0;
    if (impact >= top) return vec4(background,0);
    float chord = sqrt((top-impact)*(top+impact));
    float start = max(0.0,-b-chord);
    float finish = min(distanceKm,-b+chord);
    if (finish <= start) return vec4(background,0);
    float stepKm = (finish-start)/8.0;
    vec3 transmission = vec3(1,1,1), scatter = vec3(0,0,0);
#ifdef EARTH_HLSL
    [unroll]
#endif
    for (int i=0; i<8; ++i) {
        vec3 p = eye.xyz + ray*(start+(float(i)+0.5)*stepKm);
        float h = max(0.0,length(p)-eye.w);
        float day = smoothstep(-0.09,0.10,dot(normalize(p),sun)+sqrt(2.0*h/eye.w));
        vec3 depth = vec3(0.0058,0.0135,0.0331)*exp(-h/8.0) + 0.004*exp(-h/1.2);
        vec3 atten = exp(-depth*stepKm);
        scatter += transmission*(1.0-atten)*day;
        transmission *= atten;
    }
    float mu = dot(ray,sun);
    return vec4(background*transmission + scatter*0.77*(0.78+0.22*mu*mu),
                1.0-min(transmission.x,min(transmission.y,transmission.z)));
}

// The Vulkan optical column controls how much of OpenGL's horizon haze is
// visible. Its red channel stays sensitive to the long grazing path after
// the blue channel saturates. These display-space levels fit the stock
// daylight sky ramp; Rayleigh/Mie density and solar angle still come from earthAir.
vec3 earthDaySky(vec3 scatter, vec4 base, vec4 haze) {
    float veil = 0.82*haze.a*smoothstep(0.06,0.65,scatter.r);
    return mix(base.rgb,haze.rgb,veil);
}

// OpenGL's projected inner haze ring (HazeManager). Intersect the eye ray
// with the plane of the tangent circle; Horizon.dds has a quadratic opacity ramp.
vec4 earthDiscHaze(vec4 eye, vec3 sun, vec3 ray, vec4 haze, float extent) {
    float distance = length(eye.xyz);
    vec3 up = eye.xyz / distance;
    float id = eye.w / distance;
    float radius = sqrt(max(0.0,1.0-id*id));
    float inward = -dot(ray,up);
    vec3 lateral = ray + inward*up;
    float rho = (1.0/id-id)*length(lateral)/max(0.00001,inward);
    float inner = (1.0-extent)*radius*radius;
    float u = clamp((rho-inner)/max(0.00001,radius-inner),0.0,1.0);
    vec3 tangent = id*up + radius*lateral/max(0.00001,length(lateral));
    float colsh = 0.5*(dot(ray,sun)+1.0);
    vec3 twilight = clamp((dot(tangent,sun)+vec3(0.18,0.1,0)*colsh)*2.5,0.0,1.0);
    return vec4(twilight*haze.rgb*(0.5+0.5*id),u*u*haze.w);
}

// Match the blue disc rim into the Vulkan sky over the first density
// scale heights above the surface. At larger tangent heights the original
// sky is used directly, including its dependence on the Sun direction.
vec4 earthLimb(vec4 eye, vec3 sun, vec3 ray, vec4 haze, float extent) {
    vec4 sky = earthAir(eye,sun,ray,1e10,vec3(0,0,0));
    float height = length(cross(eye.xyz,ray))-eye.w;
    float transition = smoothstep(0.0,16.0,height);
    vec4 rim = earthDiscHaze(eye,sun,ray,haze,extent);
    return mix(vec4(rim.rgb*rim.a,rim.a),sky,transition);
}

vec3 earthGround(vec3 texel, vec3 normal, vec3 sun, vec4 fog, float forwardKm) {
    vec3 raw = texel*max(0.0,dot(normalize(normal),sun));
    raw = mix(fog.rgb,raw,exp(-fog.w*max(0.0,forwardKm)));
    return 1.3*raw/(1.0+dot(raw,vec3(0.2126,0.7152,0.0722)));
}

vec3 earthGroundLit(vec3 texel, vec3 extra, vec3 normal, vec3 sun, vec4 fog, float forwardKm) {
    vec3 raw = texel*max(0.0,dot(normalize(normal),sun)) + extra;
    raw = mix(fog.rgb,raw,exp(-fog.w*max(0.0,forwardKm)));
    return 1.3*raw/(1.0+dot(raw,vec3(0.2126,0.7152,0.0722)));
}
#ifdef EARTH_HLSL
#undef vec3
#undef vec4
#undef mix
#endif
