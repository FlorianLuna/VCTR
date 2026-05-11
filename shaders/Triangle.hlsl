cbuffer SceneConstants : register(b0)
{
	float4x4 worldViewProjection;
	float4 baseColor;
	float4 textureOptions;
};

Texture2D baseColorTexture : register(t0);
SamplerState baseColorSampler : register(s0);

struct VertexInput
{
	float3 position : POSITION;
	float3 color : COLOR;
	float2 texcoord : TEXCOORD;
};

struct PixelInput
{
	float4 position : SV_POSITION;
	float3 color : COLOR;
	float2 texcoord : TEXCOORD;
};

PixelInput VSMain(VertexInput input)
{
	PixelInput output;
	output.position = mul(float4(input.position, 1.0f), worldViewProjection);
	output.color = input.color;
	output.texcoord = input.texcoord;
	return output;
}

float4 PSMain(PixelInput input) : SV_TARGET
{
	float4 vertexColor = float4(input.color, 1.0f) * baseColor;
	if (textureOptions.x > 0.5f)
	{
		return baseColorTexture.Sample(baseColorSampler, input.texcoord) * vertexColor;
	}

	return vertexColor;
}
