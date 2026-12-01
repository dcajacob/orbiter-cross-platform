#version 330 core
#include Common.inc
#include LogDepth.inc

layout(location = 0) out vec4 color;

in vec2 TexCoord;
in vec3 FragPos;
in vec3 Normal;
in vec3 LocalPos;
in float flogz;

uniform vec3 u_SunDir;
uniform float u_RingAmbient;

void main()
{
	vec4 cTex = texture(colorTexture, TexCoord);
	if (cTex.a < 0.01) discard;
	vec3 sunDir = normalize(u_SunDir);
	float t = dot(LocalPos, sunDir);
	float shadow = 1.0;
	if (t < 0.0) {
		float d2 = max(0.0, dot(LocalPos, LocalPos) - t * t);
		shadow = smoothstep(0.985, 1.015, sqrt(d2));
	}
	float amb = clamp(u_RingAmbient, 0.04, 0.5);
	color = vec4(cTex.rgb * mix(amb, 1.0, shadow), cTex.a);
	gl_FragDepth = FS_LOGZ(flogz);
}
