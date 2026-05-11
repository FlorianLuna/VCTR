#version 450

layout(set = 0, binding = 0) uniform SceneConstants
{
	mat4 worldViewProjection;
	vec4 baseColor;
	vec4 textureOptions;
} scene;

layout(set = 0, binding = 1) uniform sampler2D baseColorTexture;

layout(location = 0) in vec3 inColor;
layout(location = 1) in vec2 inTexcoord;

layout(location = 0) out vec4 outColor;

void main()
{
	vec4 vertexColor = vec4(inColor, 1.0) * scene.baseColor;
	if (scene.textureOptions.x > 0.5)
	{
		outColor = texture(baseColorTexture, inTexcoord) * vertexColor;
		return;
	}

	outColor = vertexColor;
}
