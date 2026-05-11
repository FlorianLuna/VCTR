#pragma once

#include "assets/StaticMeshAsset.h"

#include <filesystem>

namespace codex::assets
{
StaticMeshAsset LoadGltfStaticMesh(const std::filesystem::path& path);
}
