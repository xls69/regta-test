#version 450
#extension GL_GOOGLE_include_directive : require

// The Vulkan twin of neoVehicle.frag. No v flip on either stage: textures are
// stored top-down here, and so is the environment map's camera texture.

#include "common.glsl"
#include "user.glsl"

layout(set = 0, binding = 0) uniform texture2D tex0;
layout(set = 1, binding = 0) uniform sampler samp0;

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec4 v_reflcolor;
layout(location = 2) in vec2 v_tex0;
layout(location = 3) in vec2 v_tex1;
layout(location = 4) in float v_fog;

layout(location = 0) out vec4 fragColor;

void
main(void)
{
	vec4 pass1 = v_color*texture(sampler2D(tex0, samp0), v_tex0);
	vec3 envmap = texture(sampler2D(tex1, samp0), v_tex1).rgb;
	pass1.rgb = mix(pass1.rgb, envmap, v_reflcolor.a);
	pass1.rgb = mix(u.fogColor.rgb, pass1.rgb, v_fog);

	vec3 pass2 = v_reflcolor.rgb * v_fog;

	vec4 color;
	color.rgb = pass1.rgb*pass1.a + pass2;
	color.a = pass1.a;

	if(color.a < pc.alphaBounds.x || color.a >= pc.alphaBounds.y)
		discard;

	fragColor = color;
}
