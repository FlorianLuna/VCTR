#version 450

layout(set = 0, binding = 0) uniform SceneConstants
{
	mat4 worldViewProjection;
	vec4 baseColor;
	vec4 textureOptions;
} scene;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inColor;
layout(location = 2) in vec2 inTexcoord;

layout(location = 0) out vec3 outColor;
layout(location = 1) out vec2 outTexcoord;

void main()
{
	gl_Position = vec4(inPosition, 1.0) * scene.worldViewProjection;
	outColor = inColor;
	outTexcoord = inTexcoord;
}
