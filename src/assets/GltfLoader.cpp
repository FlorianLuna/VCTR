#include "assets/GltfLoader.h"

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <stdexcept>
#include <string>
#include <vector>

namespace codex::assets
{
namespace
{
void ThrowIfCgltfFailed(cgltf_result result, const char* message)
{
	if (result != cgltf_result_success)
	{
		throw std::runtime_error(message);
	}
}

const cgltf_accessor* FindAttributeAccessor(const cgltf_primitive& primitive, cgltf_attribute_type type)
{
	for (cgltf_size index = 0; index < primitive.attributes_count; ++index)
	{
		const cgltf_attribute& attribute = primitive.attributes[index];
		if (attribute.type == type && attribute.index == 0)
		{
			return attribute.data;
		}
	}

	return nullptr;
}

std::string SafeName(const char* name, const char* fallback)
{
	if (name != nullptr && name[0] != '\0')
	{
		return name;
	}

	return fallback;
}

std::vector<std::uint8_t> CopyImageBytes(const cgltf_image& image)
{
	if (image.buffer_view == nullptr || image.buffer_view->buffer == nullptr || image.buffer_view->buffer->data == nullptr)
	{
		return {};
	}

	const auto* source = static_cast<const std::uint8_t*>(image.buffer_view->buffer->data);
	source += image.buffer_view->offset;
	return std::vector<std::uint8_t>(source, source + image.buffer_view->size);
}

void ReadFloatAccessor(
	const cgltf_accessor* accessor,
	cgltf_size elementIndex,
	float* values,
	cgltf_size valueCount)
{
	if (accessor == nullptr)
	{
		return;
	}

	if (!cgltf_accessor_read_float(accessor, elementIndex, values, valueCount))
	{
		throw std::runtime_error("Failed to read glTF floating-point accessor.");
	}
}

StaticMeshPrimitive LoadPrimitive(const cgltf_primitive& primitive)
{
	if (primitive.type != cgltf_primitive_type_triangles)
	{
		throw std::runtime_error("Only triangle glTF primitives are supported.");
	}

	const cgltf_accessor* positions = FindAttributeAccessor(primitive, cgltf_attribute_type_position);
	if (positions == nullptr)
	{
		throw std::runtime_error("glTF primitive is missing POSITION data.");
	}

	const cgltf_accessor* normals = FindAttributeAccessor(primitive, cgltf_attribute_type_normal);
	const cgltf_accessor* tangents = FindAttributeAccessor(primitive, cgltf_attribute_type_tangent);
	const cgltf_accessor* texcoords = FindAttributeAccessor(primitive, cgltf_attribute_type_texcoord);

	StaticMeshPrimitive meshPrimitive;
	meshPrimitive.vertices.resize(positions->count);

	for (cgltf_size index = 0; index < positions->count; ++index)
	{
		StaticMeshVertex& vertex = meshPrimitive.vertices[index];
		ReadFloatAccessor(positions, index, vertex.position, 3);
		ReadFloatAccessor(normals, index, vertex.normal, 3);
		ReadFloatAccessor(tangents, index, vertex.tangent, 4);
		ReadFloatAccessor(texcoords, index, vertex.texcoord0, 2);
	}

	if (primitive.indices != nullptr)
	{
		meshPrimitive.indices.resize(primitive.indices->count);
		for (cgltf_size index = 0; index < primitive.indices->count; ++index)
		{
			meshPrimitive.indices[index] = static_cast<std::uint32_t>(
				cgltf_accessor_read_index(primitive.indices, index));
		}
	}
	else
	{
		meshPrimitive.indices.resize(positions->count);
		for (cgltf_size index = 0; index < positions->count; ++index)
		{
			meshPrimitive.indices[index] = static_cast<std::uint32_t>(index);
		}
	}

	if (primitive.material != nullptr)
	{
		meshPrimitive.materialName = SafeName(primitive.material->name, "Material");

		const cgltf_texture_view& baseColorTexture = primitive.material->pbr_metallic_roughness.base_color_texture;
		if (baseColorTexture.texture != nullptr && baseColorTexture.texture->image != nullptr)
		{
			meshPrimitive.baseColorImageBytes = CopyImageBytes(*baseColorTexture.texture->image);
		}
	}

	return meshPrimitive;
}
}

StaticMeshAsset LoadGltfStaticMesh(const std::filesystem::path& path)
{
	cgltf_options options{};
	cgltf_data* data = nullptr;

	const std::string pathString = path.string();
	ThrowIfCgltfFailed(
		cgltf_parse_file(&options, pathString.c_str(), &data),
		"Failed to parse glTF file.");

	struct DataGuard
	{
		cgltf_data* value = nullptr;
		~DataGuard() { cgltf_free(value); }
	} dataGuard{data};

	ThrowIfCgltfFailed(
		cgltf_load_buffers(&options, data, pathString.c_str()),
		"Failed to load glTF buffers.");

	ThrowIfCgltfFailed(
		cgltf_validate(data),
		"glTF validation failed.");

	StaticMeshAsset asset;
	asset.sourcePath = path;
	asset.meshes.reserve(data->meshes_count);

	for (cgltf_size meshIndex = 0; meshIndex < data->meshes_count; ++meshIndex)
	{
		const cgltf_mesh& gltfMesh = data->meshes[meshIndex];

		StaticMesh mesh;
		mesh.name = SafeName(gltfMesh.name, "Mesh");
		mesh.primitives.reserve(gltfMesh.primitives_count);

		for (cgltf_size primitiveIndex = 0; primitiveIndex < gltfMesh.primitives_count; ++primitiveIndex)
		{
			mesh.primitives.push_back(LoadPrimitive(gltfMesh.primitives[primitiveIndex]));
		}

		asset.meshes.push_back(std::move(mesh));
	}

	return asset;
}
}
