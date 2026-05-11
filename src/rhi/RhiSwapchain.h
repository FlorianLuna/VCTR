#pragma once

#include "rhi/RhiTypes.h"

#include <cstdint>

namespace codex::rhi
{
class ISwapchain
{
public:
    virtual ~ISwapchain() = default;

    virtual void Resize(std::uint32_t width, std::uint32_t height) = 0;
    virtual void Render() = 0;
    virtual void SetDebugUiEnabled(bool enabled) = 0;
    virtual bool IsDebugUiEnabled() const = 0;

    virtual std::uint32_t GetWidth() const = 0;
    virtual std::uint32_t GetHeight() const = 0;
};
}
