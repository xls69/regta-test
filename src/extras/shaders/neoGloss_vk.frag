#version 450
#extension GL_GOOGLE_include_directive : require

// The Vulkan twin of neoGloss.frag. No v flip: textures are stored top-down here.

#include "common.glsl"
#include "user.glsl"

layout(set = 0, binding = 0) uniform texture2D tex0;
layout(set = 1, binding = 0) uniform sampler samp0;

layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec3 v_light;
layout(location = 2) in vec2 v_tex0;
layout(location = 3) in float v_fog;

layout(location = 0) out vec4 fragColor;

void
main(void)
{
	vec4 color = texture(sampler2D(tex0, samp0), v_tex0);
	vec3 n = 2.0*v_normal-1.0;	// unpack
	vec3 v = 2.0*v_light-1.0;	//

	float s = dot(n, v);
	color = s*s*s*s*s*s*s*s*color*v_fog*un.params[1].x;

	if(color.a < pc.alphaBounds.x || color.a >= pc.alphaBounds.y)
		discard;

	fragColor = color;
}
