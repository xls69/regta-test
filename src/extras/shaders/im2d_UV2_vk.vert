#version 450
#extension GL_GOOGLE_include_directive : require

// The Vulkan twin of im2d_UV2.vert - im2d with a second texture coordinate, which
// is what the screen droplets draw with. The screen Z passes through untouched, as
// it does on GL3: the game gets it from rw::im2d::GetNearZ(), which is this
// device's own 0..1 rather than OpenGL's -1..1.

#include "common.glsl"

layout(location = 0) in vec4 in_pos;
layout(location = 1) in vec4 in_color;
layout(location = 2) in vec2 in_tex0;
layout(location = 3) in vec2 in_tex1;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_tex0;
layout(location = 2) out float v_fog;
layout(location = 3) out vec2 v_tex1;

void
main(void)
{
	gl_Position = in_pos;
	gl_Position.w = 1.0;
	gl_Position.xy = gl_Position.xy * u.xform.xy + u.xform.zw;
	v_fog = DoFog(gl_Position.z);
	gl_Position.xyz *= gl_Position.w;
	v_color = in_color;
	v_tex0 = in_tex0;
	v_tex1 = in_tex1;
}
