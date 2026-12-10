#version 450
#extension GL_GOOGLE_include_directive : require

// The Vulkan twin of default_UV2.vert: librw's own object vertex shader plus the
// second texture coordinate the Neo world pipe's lightmap reads. The object vertex
// carries it at location 4 on this backend (see ObjVertex).

#include "common.glsl"
#include "lighting.glsl"

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec2 in_tex0;
layout(location = 4) in vec2 in_tex1;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_tex0;
layout(location = 2) out float v_fog;
layout(location = 3) out vec2 v_tex1;

void
main(void)
{
	vec4 Vertex = u.world * vec4(in_pos, 1.0);
	gl_Position = u.proj * u.view * Vertex;
	vec3 Normal = mat3(u.world) * in_normal;

	v_tex0 = in_tex0;
	v_tex1 = in_tex1;

	v_color = in_color;
	v_color.rgb += u.ambLight.rgb*u.surfProps.x;
	v_color.rgb += DoDynamicLight(Vertex.xyz, Normal)*u.surfProps.z;
	v_color = clamp(v_color, 0.0, 1.0);
	v_color *= u.matColor;

	v_fog = DoFog(gl_Position.w);
}
