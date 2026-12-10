#version 450
#extension GL_GOOGLE_include_directive : require

// The Vulkan twin of neoWorldIII.frag: the world with its lightmap, the second
// texture stage carrying the dual texture. Same arithmetic as the GL3 one; it does
// NOT flip v, because textures are stored top-down on this backend.
//
// un.params[0] is u_lightMap - see NEOSLOT_LIGHTMAP in custompipes_vk.cpp.

#include "common.glsl"
#include "user.glsl"

layout(set = 0, binding = 0) uniform texture2D tex0;
layout(set = 1, binding = 0) uniform sampler samp0;

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_tex0;
layout(location = 2) in float v_fog;
layout(location = 3) in vec2 v_tex1;

layout(location = 0) out vec4 fragColor;

void
main(void)
{
	vec4 t0 = texture(sampler2D(tex0, samp0), v_tex0);
	vec4 t1 = texture(sampler2D(tex1, samp0), v_tex1);

	vec4 color;
	color = t0*v_color*(1.0 + un.params[0]*(2.0*t1-1.0));
	color.a = v_color.a*t0.a*un.params[0].a;

	color.rgb = mix(u.fogColor.rgb, color.rgb, v_fog);
	if(color.a < pc.alphaBounds.x || color.a >= pc.alphaBounds.y)
		discard;

	fragColor = color;
}
