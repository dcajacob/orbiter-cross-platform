// Stock cloud coverage at its configured altitude, in body-fixed kilometres.
layout(set=2,binding=CLOUD_SLOT) uniform sampler2D cloudMap;
layout(set=2,binding=CLOUD_SLOT+1) uniform sampler2D localCloudMap;

float cloudRange(vec3 origin, vec3 ray) {
    if (air.clouds.x <= 0.0) return -1.0;
    float radius = air.eyeRadius.w + air.clouds.x;
    float b = dot(origin,ray);
    float impact = length(cross(origin,ray));
    if (impact >= radius) return -1.0;
    float chord = sqrt((radius-impact)*(radius+impact));
    float t = -b-chord;
    if (t <= 0.0) t = -b+chord;
    // A ray through solid ground cannot see the cloud on the far hemisphere.
    if (b < 0.0 && impact < air.eyeRadius.w && t > -b) return -1.0;
    return t;
}

float cloudDensity(vec3 point) {
    vec3 n = normalize(point);
    float longitude = atan(air.clouds.z*n.x+air.clouds.y*n.z, air.clouds.y*n.x-air.clouds.z*n.z);
    vec2 uv = vec2(0.5+longitude*0.159154943, acos(clamp(n.y,-1.0,1.0))*0.318309886);
    vec2 size = vec2(textureSize(cloudMap,0));
    uv.y = clamp(uv.y,0.5/size.y,1.0-0.5/size.y);
    // Fold longitude derivatives across the atlas seam before mip selection.
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    dx.x -= round(dx.x); dy.x -= round(dy.x);
    vec4 cover = textureGrad(cloudMap,uv,dx,dy);
    float global = cover.r*cover.a;
    if (air.cloudWindow.z == 0.0) return global;
    vec2 offset = uv-air.cloudWindow.xy;
    vec2 local = vec2(fract(offset.x),offset.y)*air.cloudWindow.zw;
    vec2 edge = min(local,1.0-local);
    float weight = smoothstep(0.0,0.04,min(edge.x,edge.y));
    vec4 detail = textureGrad(localCloudMap,local,dx*air.cloudWindow.zw,dy*air.cloudWindow.zw);
    return mix(global,detail.r*detail.a,weight);
}

vec3 cloudView(vec3 ray, float limitKm, vec3 background) {
    float t = cloudRange(air.eyeRadius.xyz,ray);
    if (t <= 0.0 || t > limitKm) return background;
    vec3 point = air.eyeRadius.xyz+t*ray;
    vec3 up = normalize(point);
    float density = cloudDensity(point);
    // The archive stores the layer opacity, as used by the stock cloud pass.
    float light = max(0.0,dot(up,air.sunlight.xyz));
    vec3 cloud = vec3(0.04 + 0.94*sqrt(light));
    return mix(background, aerialColor(ray,t,cloud), density);
}

vec3 orbitalClouds(vec3 ray, float limitKm, vec3 background) {
    float t = cloudRange(air.eyeRadius.xyz,ray);
    if (t <= 0.0 || t > limitKm) return background;
    vec3 p = air.eyeRadius.xyz+t*ray;
    float diffuse = max(0.0,dot(normalize(p),air.sunlight.xyz));
    return mix(background,vec3(diffuse),cloudDensity(p));
}
