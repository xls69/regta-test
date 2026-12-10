// The Xbox 360's vertex shader for the screen droplets (screendroplets.cpp): librw's im2d_VS with a
// second set of texture coordinates, the frame behind the drop. The PC draws them pretransformed with
// no vertex shader, which the 360 cannot. Its output is screenDroplet_PS's input as declared there,
// field for field: on the 360 a pixel shader reads its vertex shader's interpolators in that order.

struct VS_in
{
	float4 Position		: POSITION;
	float2 TexCoord		: TEXCOORD0;
	float2 TexCoord1	: TEXCOORD1;
	float4 Color		: COLOR0;
};

struct VS_out {
	float4 Position		: POSITION;
	float2 TexCoord0	: TEXCOORD0;
	float2 TexCoord1	: TEXCOORD1;
	float4 Color		: COLOR0;
};

float4 xform : register(c41);	// rw::d3d::im2DSetXform, VSLOC_afterLights

VS_out main(in VS_in input)
{
	VS_out output;

	output.Position = input.Position;
	output.Position.xy = output.Position.xy * xform.xy + xform.zw;
	output.Position.xyz *= output.Position.w;
	output.TexCoord0 = input.TexCoord;
	output.TexCoord1 = input.TexCoord1;
	output.Color = input.Color;

	return output;
}
