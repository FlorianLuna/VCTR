#pragma once

#include "rhi/RhiDevice.h"

#include <vulkan/vulkan.h>

#include <cstdint>

namespace codex::rhi::vulkan
{
class CommandQueue final : public ICommandQueue
{
public:
	explicit CommandQueue(VkQueue queue = VK_NULL_HANDLE);

	QueueType GetType() const override { return QueueType::Graphics; }
	VkQueue GetNative() const { return m_queue; }

private:
	VkQueue m_queue = VK_NULL_HANDLE;
};

class Device final : public IDevice
{
public:
	explicit Device(const DeviceDesc& desc);
	~Device() override;

	Device(const Device&) = delete;
	Device& operator=(const Device&) = delete;

	Backend GetBackend() const override { return Backend::Vulkan; }
	const AdapterInfo& GetAdapterInfo() const override { return m_adapterInfo; }
	ICommandQueue& GetGraphicsQueue() override { return m_graphicsQueue; }
	std::unique_ptr<ISwapchain> CreateSwapchain(const SwapchainDesc& desc) override;

	VkInstance GetInstance() const { return m_instance; }
	VkPhysicalDevice GetPhysicalDevice() const { return m_physicalDevice; }
	VkDevice GetNative() const { return m_device; }
	VkQueue GetGraphicsQueueNative() const { return m_graphicsQueue.GetNative(); }
	std::uint32_t GetGraphicsQueueFamilyIndex() const { return m_graphicsQueueFamilyIndex; }

private:
	void CreateInstance(const DeviceDesc& desc);
	void CreateDebugMessenger();
	void SelectPhysicalDevice();
	void CreateLogicalDevice();
	bool IsPhysicalDeviceSuitable(VkPhysicalDevice physicalDevice, std::uint32_t& graphicsQueueFamilyIndex) const;
	void FillAdapterInfo();

	VkInstance m_instance = VK_NULL_HANDLE;
	VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
	VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
	VkDevice m_device = VK_NULL_HANDLE;
	std::uint32_t m_graphicsQueueFamilyIndex = 0;
	bool m_enableValidationLayer = false;
	AdapterInfo m_adapterInfo{};
	CommandQueue m_graphicsQueue;
};
}
