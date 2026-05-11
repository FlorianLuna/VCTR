#pragma once

#include <cstdint>

namespace codex::rhi
{
constexpr std::uint32_t MaxFramesInFlight = 2;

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

struct SwapchainDesc
{
    void* nativeWindowHandle = nullptr;
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    bool enableVsync = true;
};

struct AdapterInfo
{
    char name[128]{};
    std::uint64_t dedicatedVideoMemory = 0;
};
}
