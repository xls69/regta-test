#version 450
#extension GL_GOOGLE_include_directive : require

// The Vulkan twin of neoVehicle.vert - car paint with its own specular lights and
// the environment map on the second stage.
//
// un.params: 1 reflProps (x fresnel, y lightStrength, z shininess, w specularity),
// 2 eye, 7..11 specDir (w = power), 12..16 specColor.

#include "common.glsl"
#include "lighting.glsl"
#include "user.glsl"

#define SPECDIR 7
#define SPECCOLOR 12

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec2 in_tex0;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec4 v_reflcolor;
layout(location = 2) out vec2 v_tex0;
layout(location = 3) out vec2 v_tex1;
layout(location = 4) out float v_fog;

vec3
DoDirLightSpec(vec3 Ldir, vec3 Lcol, vec3 N, vec3 V, float power)
{
	return pow(clamp(dot(N, normalize(V + -Ldir)), 0.0, 1.0), power)*Lcol;
}

void
main(void)
{
	float fresnel = un.params[1].x;
	float lightStrength = un.params[1].y;
	float shininess = un.params[1].z;
	float specularity = un.params[1].w;

	vec4 Vertex = u.world * vec4(in_pos, 1.0);
	gl_Position = u.proj * u.view * Vertex;
	vec3 Normal = mat3(u.world) * in_normal;
	vec3 viewVec = normalize(un.params[2].xyz - Vertex.xyz);

	v_tex0 = in_tex0;

	v_color = in_color;
	v_color.rgb += u.ambLight.rgb*u.surfProps.x;
	v_color.rgb += DoDynamicLight(Vertex.xyz, Normal)*u.surfProps.z*lightStrength;
	v_color = clamp(v_color, 0.0, 1.0);
	v_color *= u.matColor;

	// reflect V along Normal
	vec3 uv2 = Normal*dot(viewVec, Normal)*2.0 - viewVec;
	v_tex1 = uv2.xy*0.5 + 0.5;
	float b = 1.0 - clamp(dot(viewVec, Normal), 0.0, 1.0);
	v_reflcolor = vec4(0.0, 0.0, 0.0, 1.0);
	v_reflcolor.a = mix(b*b*b*b*b, 1.0, fresnel)*shininess;

	for(int i = 0; i < 5; i++)
		v_reflcolor.rgb += DoDirLightSpec(un.params[SPECDIR+i].xyz, un.params[SPECCOLOR+i].rgb,
			Normal, viewVec, un.params[SPECDIR+i].w)*specularity*lightStrength;

	v_fog = DoFog(gl_Position.w);
}
