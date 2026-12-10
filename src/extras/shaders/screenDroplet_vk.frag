#version 450
#extension GL_GOOGLE_include_directive : require

// The Vulkan twin of screenDroplet.frag: the drop's own texture, and the back
// buffer sampled through it. No v flip on either - textures are stored top-down
// here, and the back buffer is a camera texture the frame was copied into the same
// way up.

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
	vec4 color;
	color = v_color*texture(sampler2D(tex0, samp0), v_tex0);
	color *= texture(sampler2D(tex1, samp0), v_tex1);

	fragColor = color;
}
