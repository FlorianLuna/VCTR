#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace codex::assets
{
struct StaticMeshVertex
{
	float position[3]{};
	float normal[3]{};
	float tangent[4]{};
	float texcoord0[2]{};
};

struct StaticMeshPrimitive
{
	std::vector<StaticMeshVertex> vertices;
	std::vector<std::uint32_t> indices;
	std::string materialName;
	std::vector<std::uint8_t> baseColorImageBytes;
};

struct StaticMesh
{
	std::string name;
	std::vector<StaticMeshPrimitive> primitives;
};

struct StaticMeshAsset
{
	std::filesystem::path sourcePath;
	std::vector<StaticMesh> meshes;
};
}
