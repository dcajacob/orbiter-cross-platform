#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec3 paint;
layout(location=2) in vec2 texcoord;
layout(set=1,binding=0,std140) uniform Projection { vec2 scale; };
layout(location=0) out vec2 uv;
layout(location=1) out vec3 tint;
void main() {
    gl_Position = vec4(position.xy*scale, 0.1, position.z);
    uv = texcoord;
    tint = paint;
}
