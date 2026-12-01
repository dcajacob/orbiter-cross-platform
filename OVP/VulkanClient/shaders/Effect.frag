#version 450
layout(set=2,binding=0) uniform sampler2D atlas;
layout(location=0) in vec2 uv;
layout(location=1) in vec3 tint;
layout(location=0) out vec4 color;
void main() {
    vec4 tex = texture(atlas, uv);
    if (tint.x < 0.0) {
        color = vec4(vec3(-tint.x, tint.y, tint.z), tex.a);
    } else {
        color = tex * vec4(tint.y, tint.y * (1.0 + tint.z) * 0.5, tint.y * tint.z, tint.x);
    }
}
