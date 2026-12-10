#version 450
#extension GL_GOOGLE_include_directive : require

// The Vulkan twin of contrast.frag - the mobile-style post effect. fxparams carries
// the multiplier, colorClamp the offset; see colourfilterVC_vk.frag for why v is
// not flipped here.

#include "common.glsl"

layout(set = 0, binding = 0) uniform texture2D tex0;
layout(set = 1, binding = 0) uniform sampler samp0;

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_tex0;
layout(location = 2) in float v_fog;

layout(location = 0) out vec4 fragColor;

void
main(void)
{
	vec4 dst = texture(sampler2D(tex0, samp0), v_tex0);
	fragColor = vec4(dst.rgb*u.fxparams.rgb + u.colorClamp.rgb, 1.0);
}
