#version 450
layout(location=0) in vec3 dir;
layout(location=1) in vec3 col;
layout(location=2) in vec2 meta; // meta.x = brightness, meta.y = 0 (star) or 1 (planet dot)
layout(set=1,binding=0,std140) uniform Scene {
    mat4 viewProj;
    vec4 light; // light.w = skyFade
    vec4 eye;   // eye.w = pointSize
    mat4 unused;
    vec4 lighting;
} scene;
layout(location=0) out vec4 starColor;
void main() {
    gl_Position = scene.viewProj * vec4(dir, 1.0);
    gl_Position.z = 0.0;
    gl_PointSize = scene.eye.w;
    float sky = clamp(scene.light.w, 0.0, 1.0);
    float vis = meta.y > 0.5
        ? max(0.2, 1.0 - 0.7 * sky)
        : clamp((meta.x - sky * 0.75) / max(0.15, 1.0 - sky * 0.5), 0.0, 1.0) * (1.0 - 0.85 * sky);
    starColor = vec4(col * vis, vis);
}
