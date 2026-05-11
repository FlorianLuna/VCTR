#pragma once

#include "rhi/RhiTypes.h"

#include <memory>

namespace codex::rhi
{
class ICommandQueue
{
public:
    virtual ~ICommandQueue() = default;

    virtual QueueType GetType() const = 0;
};

class IDevice
{
public:
    virtual ~IDevice() = default;

    virtual Backend GetBackend() const = 0;
    virtual const AdapterInfo& GetAdapterInfo() const = 0;
    virtual ICommandQueue& GetGraphicsQueue() = 0;
};

std::unique_ptr<IDevice> CreateDevice(const DeviceDesc& desc);
}
