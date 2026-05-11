#include "rhi/RhiDevice.h"

#include "rhi/d3d12/D3D12Device.h"
#include "rhi/vulkan/VulkanDevice.h"

#include <stdexcept>

namespace codex::rhi
{
std::unique_ptr<IDevice> CreateDevice(const DeviceDesc& desc)
{
	switch (desc.backend)
	{
	case Backend::D3D12:
		return std::make_unique<d3d12::Device>(desc);
	case Backend::Vulkan:
		return std::make_unique<vulkan::Device>(desc);
	}

	throw std::runtime_error("Unsupported RHI backend.");
}
}
