#include "rhi/vulkan/VulkanDevice.h"

#include "rhi/vulkan/VulkanSwapchain.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace codex::rhi::vulkan
{
namespace
{
void ThrowIfFailed(VkResult result, const char* message)
{
	if (result != VK_SUCCESS)
	{
		throw std::runtime_error(message);
	}
}

constexpr const char* ValidationLayerName = "VK_LAYER_KHRONOS_validation";

bool IsValidationLayerAvailable()
{
	std::uint32_t layerCount = 0;
	vkEnumerateInstanceLayerProperties(&layerCount, nullptr);

	std::vector<VkLayerProperties> layers(layerCount);
	vkEnumerateInstanceLayerProperties(&layerCount, layers.data());

	for (const VkLayerProperties& layer : layers)
	{
		if (std::strcmp(layer.layerName, ValidationLayerName) == 0)
		{
			return true;
		}
	}

	return false;
}

VKAPI_ATTR VkBool32 VKAPI_CALL VulkanDebugCallback(
	VkDebugUtilsMessageSeverityFlagBitsEXT severity,
	VkDebugUtilsMessageTypeFlagsEXT,
	const VkDebugUtilsMessengerCallbackDataEXT* callbackData,
	void*)
{
	const char* prefix = severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT
		? "Vulkan validation error: "
		: "Vulkan validation: ";
	std::string message = prefix;
	if (callbackData != nullptr && callbackData->pMessage != nullptr)
	{
		message += callbackData->pMessage;
	}
	message += "\n";
	OutputDebugStringA(message.c_str());

	std::ofstream log("vulkan-validation.log", std::ios::app);
	if (log)
	{
		log << message;
	}
	return VK_FALSE;
}

VkDebugUtilsMessengerCreateInfoEXT DebugMessengerCreateInfo()
{
	VkDebugUtilsMessengerCreateInfoEXT createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
	createInfo.messageSeverity =
		VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
		VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
	createInfo.messageType =
		VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
		VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
		VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
	createInfo.pfnUserCallback = VulkanDebugCallback;
	return createInfo;
}
}

CommandQueue::CommandQueue(VkQueue queue)
	: m_queue(queue)
{
}

Device::Device(const DeviceDesc& desc)
{
	CreateInstance(desc);
	SelectPhysicalDevice();
	CreateLogicalDevice();
	FillAdapterInfo();
}

Device::~Device()
{
	if (m_device != VK_NULL_HANDLE)
	{
		vkDeviceWaitIdle(m_device);
		vkDestroyDevice(m_device, nullptr);
		m_device = VK_NULL_HANDLE;
	}

	if (m_instance != VK_NULL_HANDLE)
	{
		if (m_debugMessenger != VK_NULL_HANDLE)
		{
			auto destroyDebugMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
				vkGetInstanceProcAddr(m_instance, "vkDestroyDebugUtilsMessengerEXT"));
			if (destroyDebugMessenger != nullptr)
			{
				destroyDebugMessenger(m_instance, m_debugMessenger, nullptr);
			}
			m_debugMessenger = VK_NULL_HANDLE;
		}

		vkDestroyInstance(m_instance, nullptr);
		m_instance = VK_NULL_HANDLE;
	}
}

std::unique_ptr<ISwapchain> Device::CreateSwapchain(const SwapchainDesc& desc)
{
	return std::make_unique<Swapchain>(*this, desc);
}

void Device::CreateInstance(const DeviceDesc& desc)
{
	m_enableValidationLayer = desc.enableValidationLayer && IsValidationLayerAvailable();
	if (desc.enableValidationLayer && !m_enableValidationLayer)
	{
		OutputDebugStringA("Vulkan validation requested, but VK_LAYER_KHRONOS_validation is not available.\n");
	}

	VkApplicationInfo appInfo{};
	appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pApplicationName = "VCTR";
	appInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
	appInfo.pEngineName = "VCTR";
	appInfo.engineVersion = VK_MAKE_VERSION(0, 1, 0);
	appInfo.apiVersion = VK_API_VERSION_1_2;

	VkInstanceCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	createInfo.pApplicationInfo = &appInfo;
	const char* instanceExtensions[] = {
		VK_KHR_SURFACE_EXTENSION_NAME,
		VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
		VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
	};
	createInfo.enabledExtensionCount = static_cast<std::uint32_t>(
		m_enableValidationLayer ? std::size(instanceExtensions) : std::size(instanceExtensions) - 1);
	createInfo.ppEnabledExtensionNames = instanceExtensions;

	const char* validationLayers[] = {ValidationLayerName};
	VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo = DebugMessengerCreateInfo();
	if (m_enableValidationLayer)
	{
		createInfo.enabledLayerCount = 1;
		createInfo.ppEnabledLayerNames = validationLayers;
		createInfo.pNext = &debugCreateInfo;
	}

	ThrowIfFailed(
		vkCreateInstance(&createInfo, nullptr, &m_instance),
		"Failed to create Vulkan instance.");

	CreateDebugMessenger();
}

void Device::CreateDebugMessenger()
{
	if (!m_enableValidationLayer)
	{
		return;
	}

	VkDebugUtilsMessengerCreateInfoEXT createInfo = DebugMessengerCreateInfo();
	auto createDebugMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
		vkGetInstanceProcAddr(m_instance, "vkCreateDebugUtilsMessengerEXT"));
	if (createDebugMessenger == nullptr)
	{
		OutputDebugStringA("Vulkan validation enabled, but vkCreateDebugUtilsMessengerEXT is unavailable.\n");
		return;
	}

	ThrowIfFailed(
		createDebugMessenger(m_instance, &createInfo, nullptr, &m_debugMessenger),
		"Failed to create Vulkan debug messenger.");
}

void Device::SelectPhysicalDevice()
{
	std::uint32_t physicalDeviceCount = 0;
	ThrowIfFailed(
		vkEnumeratePhysicalDevices(m_instance, &physicalDeviceCount, nullptr),
		"Failed to enumerate Vulkan physical devices.");

	if (physicalDeviceCount == 0)
	{
		throw std::runtime_error("No Vulkan physical devices are available.");
	}

	std::vector<VkPhysicalDevice> physicalDevices(physicalDeviceCount);
	ThrowIfFailed(
		vkEnumeratePhysicalDevices(m_instance, &physicalDeviceCount, physicalDevices.data()),
		"Failed to get Vulkan physical devices.");

	for (VkPhysicalDevice physicalDevice : physicalDevices)
	{
		std::uint32_t graphicsQueueFamilyIndex = 0;
		if (IsPhysicalDeviceSuitable(physicalDevice, graphicsQueueFamilyIndex))
		{
			m_physicalDevice = physicalDevice;
			m_graphicsQueueFamilyIndex = graphicsQueueFamilyIndex;
			return;
		}
	}

	throw std::runtime_error("Failed to find a Vulkan physical device with a graphics queue.");
}

void Device::CreateLogicalDevice()
{
	constexpr float QueuePriority = 1.0f;

	VkDeviceQueueCreateInfo queueCreateInfo{};
	queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	queueCreateInfo.queueFamilyIndex = m_graphicsQueueFamilyIndex;
	queueCreateInfo.queueCount = 1;
	queueCreateInfo.pQueuePriorities = &QueuePriority;

	VkPhysicalDeviceFeatures features{};

	VkDeviceCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	createInfo.queueCreateInfoCount = 1;
	createInfo.pQueueCreateInfos = &queueCreateInfo;
	createInfo.pEnabledFeatures = &features;
	const char* deviceExtensions[] = {
		VK_KHR_SWAPCHAIN_EXTENSION_NAME,
	};
	createInfo.enabledExtensionCount = static_cast<std::uint32_t>(std::size(deviceExtensions));
	createInfo.ppEnabledExtensionNames = deviceExtensions;

	ThrowIfFailed(
		vkCreateDevice(m_physicalDevice, &createInfo, nullptr, &m_device),
		"Failed to create Vulkan logical device.");

	VkQueue graphicsQueue = VK_NULL_HANDLE;
	vkGetDeviceQueue(m_device, m_graphicsQueueFamilyIndex, 0, &graphicsQueue);
	m_graphicsQueue = CommandQueue(graphicsQueue);
}

bool Device::IsPhysicalDeviceSuitable(VkPhysicalDevice physicalDevice, std::uint32_t& graphicsQueueFamilyIndex) const
{
	std::uint32_t queueFamilyCount = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &queueFamilyCount, nullptr);

	std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
	vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &queueFamilyCount, queueFamilies.data());

	for (std::uint32_t index = 0; index < queueFamilyCount; ++index)
	{
		if ((queueFamilies[index].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0)
		{
			graphicsQueueFamilyIndex = index;
			return true;
		}
	}

	return false;
}

void Device::FillAdapterInfo()
{
	VkPhysicalDeviceProperties properties{};
	vkGetPhysicalDeviceProperties(m_physicalDevice, &properties);

	const std::size_t copySize = std::min(
		sizeof(m_adapterInfo.name) - 1,
		std::strlen(properties.deviceName));
	std::memcpy(m_adapterInfo.name, properties.deviceName, copySize);
	m_adapterInfo.name[copySize] = '\0';
	m_adapterInfo.dedicatedVideoMemory = 0;
}
}
