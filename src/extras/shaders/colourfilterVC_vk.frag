#version 450
#extension GL_GOOGLE_include_directive : require

// The Vulkan twin of colourfilterVC.frag: the same arithmetic, driven through the
// uniform block librw's im2d shader already binds (fxparams stands in for
// u_blurcolor). It does NOT flip v - the frame is copied into the camera texture
// top-left on this backend, where OpenGL's copy lands it bottom-up.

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
	vec4 blurcolor = u.fxparams;
	float a = blurcolor.a;
	vec4 doublec = clamp(blurcolor*2.0, 0.0, 1.0);
	vec4 dst = texture(sampler2D(tex0, samp0), v_tex0);
	vec4 prev = dst;
	for(int i = 0; i < 5; i++){
		vec4 tmp = dst*(1.0-a) + prev*doublec*a;
		tmp += prev*blurcolor;
		tmp += prev*blurcolor;
		prev = clamp(tmp, 0.0, 1.0);
	}
	fragColor = vec4(prev.rgb, 1.0);
}
