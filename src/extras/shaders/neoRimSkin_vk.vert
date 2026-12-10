#version 450
#extension GL_GOOGLE_include_directive : require

// The Vulkan twin of neoRimSkin.vert: the rim light on a skinned ped. Its fragment
// half is librw's own simple.frag.
//
// The fog takes 2*z - w, not z: GL3's clip space runs -1..1 in Z and this one runs
// 0..1, and DoFog is written for the GL one. librw's own skin.vert does the same.
//
// un.params: 3 viewVec, 4 rimData, 5 rampStart, 6 rampEnd.

#include "common.glsl"
#include "lighting.glsl"
#include "user.glsl"

layout(set = 3, binding = 0) uniform Bones {
	mat4 boneMatrices[64];
} b;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec2 in_tex0;
layout(location = 4) in vec4 in_weights;
layout(location = 5) in uvec4 in_indices;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_tex0;
layout(location = 2) out float v_fog;

void
main(void)
{
	vec3 SkinVertex = vec3(0.0, 0.0, 0.0);
	vec3 SkinNormal = vec3(0.0, 0.0, 0.0);
	for(int i = 0; i < 4; i++){
		SkinVertex += (b.boneMatrices[in_indices[i]] * vec4(in_pos, 1.0)).xyz * in_weights[i];
		SkinNormal += (mat3(b.boneMatrices[in_indices[i]]) * in_normal) * in_weights[i];
	}

	vec4 Vertex = u.world * vec4(SkinVertex, 1.0);
	gl_Position = u.proj * u.view * Vertex;
	vec3 Normal = mat3(u.world) * SkinNormal;

	v_tex0 = in_tex0;

	v_color = in_color;
	v_color.rgb += u.ambLight.rgb*u.surfProps.x;
	v_color.rgb += DoDynamicLight(Vertex.xyz, Normal)*u.surfProps.z;

	// rim light
	float f = un.params[4].x - un.params[4].y*dot(Normal, un.params[3].xyz);
	vec4 rimlight = clamp(mix(un.params[6], un.params[5], f)*un.params[4].z, 0.0, 1.0);
	v_color.rgb += rimlight.rgb;

	v_color = clamp(v_color, 0.0, 1.0);
	v_color *= u.matColor;

	v_fog = DoFog(2.0*gl_Position.z - gl_Position.w);
}
