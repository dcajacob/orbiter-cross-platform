#version 450
layout(location=0) in vec4 starColor;
layout(location=0) out vec4 color;
void main() {
    if (starColor.a <= 0.002) discard;
    color = starColor;
}
