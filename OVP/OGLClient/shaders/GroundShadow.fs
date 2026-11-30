#version 330 core
#include LogDepth.inc

layout(location = 0) out vec4 color;

uniform float u_ShadowDepth;
in float flogz;

void main()
{
    color = vec4(0,0,0,u_ShadowDepth);
    gl_FragDepth = FS_LOGZ(flogz);
}
