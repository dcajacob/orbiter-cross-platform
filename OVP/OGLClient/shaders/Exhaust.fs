#version 330 core
#include LogDepth.inc

layout(location = 0) out vec4 color;

in vec2 TexCoord;
in vec3 FragPos;
in vec3 Normal;
in float Alpha;
in vec4 texCol;
in float flogz;
uniform sampler2D colorTexture;

void main()
{
    color = texture(colorTexture, TexCoord) * texCol;
    gl_FragDepth = FS_LOGZ(flogz);
}
