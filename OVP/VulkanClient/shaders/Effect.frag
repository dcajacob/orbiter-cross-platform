#version 450
layout(set=2,binding=0) uniform sampler2D atlas;
layout(location=0) in vec2 uv;
layout(location=1) in vec3 tint;
layout(location=0) out vec4 color;
void main() {
    color = texture(atlas,uv) * vec4(tint.y, tint.y*(1+tint.z)*0.5, tint.y*tint.z, tint.x);
}
