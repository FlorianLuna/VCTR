#pragma once

#include <cstdint>

namespace codex::rhi
{
enum class Backend
{
    D3D12,
};

enum class QueueType
{
    Graphics,
    Compute,
    Copy,
};

struct DeviceDesc
{
    Backend backend = Backend::D3D12;
    bool enableDebugLayer = false;
};

struct AdapterInfo
{
    char name[128]{};
    std::uint64_t dedicatedVideoMemory = 0;
};
}
