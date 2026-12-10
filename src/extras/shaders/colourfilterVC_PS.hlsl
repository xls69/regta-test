// The input is im2d_VS's whole output, not just the texture coordinate: on the 360 a pixel shader
// that declares fewer or different interpolators than its vertex shader reads the wrong ones.
struct PS_INPUT
{
	float4 position		: POSITION;
	float3 texcoord		: TEXCOORD0;
	float4 color		: COLOR0;
};

sampler2D tex : register(s0);
float4 blurcol : register(c10);

//float4 blurcols[10] : register(c15);


float4 main(PS_INPUT In) : COLOR0
{
	float2 texcoord = In.texcoord.xy;
	float a = blurcol.a;

	float4 doublec = saturate(blurcol*2);
	float4 dst = tex2D(tex, texcoord.xy);
	float4 prev = dst;
	for(int i = 0; i < 5; i++){
//		float4 doublec = saturate(blurcol*2);
		float4 tmp = dst*(1-a) + prev*doublec*a;
		tmp += prev*blurcol;
		tmp += prev*blurcol;
		prev = saturate(tmp);
	}
	prev.a = 1.0;
	return prev;
}
