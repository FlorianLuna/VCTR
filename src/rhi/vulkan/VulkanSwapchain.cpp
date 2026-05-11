#include "rhi/vulkan/VulkanSwapchain.h"

#include "assets/GltfLoader.h"
#include "backends/imgui_impl_vulkan.h"
#include "backends/imgui_impl_win32.h"
#include "imgui.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace codex::rhi::vulkan
{
namespace
{
struct TriangleVertex
{
	float position[3];
	float color[3];
	float texcoord[2];
};

struct SceneConstants
{
	DirectX::XMFLOAT4X4 worldViewProjection;
	DirectX::XMFLOAT4 baseColor;
	DirectX::XMFLOAT4 textureOptions;
};

struct DecodedImage
{
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::vector<std::uint8_t> pixels;
};

constexpr float Pi = 3.1415926535f;

void ThrowIfFailed(VkResult result, const char* message)
{
	if (result != VK_SUCCESS)
	{
		throw std::runtime_error(message);
	}
}

void ThrowIfFailed(HRESULT result, const char* message)
{
	if (FAILED(result))
	{
		throw std::runtime_error(message);
	}
}

bool IsKeyDown(int virtualKey)
{
	return (GetAsyncKeyState(virtualKey) & 0x8000) != 0;
}

std::vector<std::uint32_t> ReadSpirvFile(const char* path)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if (!file)
	{
		throw std::runtime_error(std::string("Failed to open Vulkan shader: ") + path);
	}

	const std::streamsize size = file.tellg();
	if (size <= 0 || (size % 4) != 0)
	{
		throw std::runtime_error(std::string("Invalid Vulkan shader bytecode: ") + path);
	}

	std::vector<std::uint32_t> bytecode(static_cast<std::size_t>(size) / sizeof(std::uint32_t));
	file.seekg(0, std::ios::beg);
	file.read(reinterpret_cast<char*>(bytecode.data()), size);
	return bytecode;
}

DecodedImage DecodeImageToRgba8(const std::vector<std::uint8_t>& imageBytes)
{
	if (imageBytes.empty())
	{
		return {};
	}

	const HRESULT coInitResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	if (FAILED(coInitResult) && coInitResult != RPC_E_CHANGED_MODE)
	{
		throw std::runtime_error("Failed to initialize COM for WIC image decoding.");
	}

	Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
	ThrowIfFailed(
		CoCreateInstance(
			CLSID_WICImagingFactory,
			nullptr,
			CLSCTX_INPROC_SERVER,
			IID_PPV_ARGS(&factory)),
		"Failed to create WIC imaging factory.");

	Microsoft::WRL::ComPtr<IWICStream> stream;
	ThrowIfFailed(factory->CreateStream(&stream), "Failed to create WIC stream.");
	ThrowIfFailed(
		stream->InitializeFromMemory(
			const_cast<BYTE*>(imageBytes.data()),
			static_cast<DWORD>(imageBytes.size())),
		"Failed to initialize WIC stream from memory.");

	Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
	ThrowIfFailed(
		factory->CreateDecoderFromStream(
			stream.Get(),
			nullptr,
			WICDecodeMetadataCacheOnLoad,
			&decoder),
		"Failed to create WIC decoder.");

	Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
	ThrowIfFailed(decoder->GetFrame(0, &frame), "Failed to get WIC frame.");

	UINT width = 0;
	UINT height = 0;
	ThrowIfFailed(frame->GetSize(&width, &height), "Failed to get WIC frame size.");

	Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
	ThrowIfFailed(factory->CreateFormatConverter(&converter), "Failed to create WIC format converter.");
	ThrowIfFailed(
		converter->Initialize(
			frame.Get(),
			GUID_WICPixelFormat32bppRGBA,
			WICBitmapDitherTypeNone,
			nullptr,
			0.0,
			WICBitmapPaletteTypeCustom),
		"Failed to convert image to RGBA8.");

	DecodedImage image;
	image.width = width;
	image.height = height;
	image.pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u);
	ThrowIfFailed(
		converter->CopyPixels(nullptr, width * 4u, static_cast<UINT>(image.pixels.size()), image.pixels.data()),
		"Failed to copy WIC pixels.");

	return image;
}

VkSurfaceFormatKHR ChooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& formats)
{
	for (const VkSurfaceFormatKHR& format : formats)
	{
		if (format.format == VK_FORMAT_B8G8R8A8_UNORM && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
		{
			return format;
		}
	}

	return formats.front();
}

VkPresentModeKHR ChoosePresentMode(const std::vector<VkPresentModeKHR>& modes, bool vsync)
{
	if (!vsync)
	{
		for (VkPresentModeKHR mode : modes)
		{
			if (mode == VK_PRESENT_MODE_MAILBOX_KHR)
			{
				return mode;
			}
		}
	}

	return VK_PRESENT_MODE_FIFO_KHR;
}

VkShaderModule CreateShaderModule(VkDevice device, const std::vector<std::uint32_t>& bytecode)
{
	VkShaderModuleCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	createInfo.codeSize = bytecode.size() * sizeof(std::uint32_t);
	createInfo.pCode = bytecode.data();

	VkShaderModule shaderModule = VK_NULL_HANDLE;
	ThrowIfFailed(vkCreateShaderModule(device, &createInfo, nullptr, &shaderModule), "Failed to create Vulkan shader module.");
	return shaderModule;
}

std::uint32_t FindMemoryType(
	VkPhysicalDevice physicalDevice,
	std::uint32_t typeFilter,
	VkMemoryPropertyFlags properties)
{
	VkPhysicalDeviceMemoryProperties memoryProperties{};
	vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memoryProperties);

	for (std::uint32_t index = 0; index < memoryProperties.memoryTypeCount; ++index)
	{
		if ((typeFilter & (1u << index)) != 0 &&
			(memoryProperties.memoryTypes[index].propertyFlags & properties) == properties)
		{
			return index;
		}
	}

	throw std::runtime_error("Failed to find a suitable Vulkan memory type.");
}

void CreateBuffer(
	VkDevice device,
	VkPhysicalDevice physicalDevice,
	VkDeviceSize size,
	VkBufferUsageFlags usage,
	VkMemoryPropertyFlags properties,
	VkBuffer* outBuffer,
	VkDeviceMemory* outMemory)
{
	VkBufferCreateInfo bufferInfo{};
	bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufferInfo.size = size;
	bufferInfo.usage = usage;
	bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	ThrowIfFailed(vkCreateBuffer(device, &bufferInfo, nullptr, outBuffer), "Failed to create Vulkan buffer.");

	VkMemoryRequirements requirements{};
	vkGetBufferMemoryRequirements(device, *outBuffer, &requirements);

	VkMemoryAllocateInfo allocateInfo{};
	allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	allocateInfo.allocationSize = requirements.size;
	allocateInfo.memoryTypeIndex = FindMemoryType(physicalDevice, requirements.memoryTypeBits, properties);

	ThrowIfFailed(vkAllocateMemory(device, &allocateInfo, nullptr, outMemory), "Failed to allocate Vulkan buffer memory.");
	ThrowIfFailed(vkBindBufferMemory(device, *outBuffer, *outMemory, 0), "Failed to bind Vulkan buffer memory.");
}

void UploadBufferData(VkDevice device, VkDeviceMemory memory, const void* source, std::size_t byteSize)
{
	void* mappedData = nullptr;
	ThrowIfFailed(vkMapMemory(device, memory, 0, static_cast<VkDeviceSize>(byteSize), 0, &mappedData), "Failed to map Vulkan buffer memory.");
	std::memcpy(mappedData, source, byteSize);
	vkUnmapMemory(device, memory);
}

void CreateImage(
	VkDevice device,
	VkPhysicalDevice physicalDevice,
	std::uint32_t width,
	std::uint32_t height,
	VkFormat format,
	VkImageTiling tiling,
	VkImageUsageFlags usage,
	VkMemoryPropertyFlags properties,
	VkImage* outImage,
	VkDeviceMemory* outMemory)
{
	VkImageCreateInfo imageInfo{};
	imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imageInfo.imageType = VK_IMAGE_TYPE_2D;
	imageInfo.extent.width = width;
	imageInfo.extent.height = height;
	imageInfo.extent.depth = 1;
	imageInfo.mipLevels = 1;
	imageInfo.arrayLayers = 1;
	imageInfo.format = format;
	imageInfo.tiling = tiling;
	imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	imageInfo.usage = usage;
	imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	ThrowIfFailed(vkCreateImage(device, &imageInfo, nullptr, outImage), "Failed to create Vulkan image.");

	VkMemoryRequirements requirements{};
	vkGetImageMemoryRequirements(device, *outImage, &requirements);

	VkMemoryAllocateInfo allocateInfo{};
	allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	allocateInfo.allocationSize = requirements.size;
	allocateInfo.memoryTypeIndex = FindMemoryType(physicalDevice, requirements.memoryTypeBits, properties);

	ThrowIfFailed(vkAllocateMemory(device, &allocateInfo, nullptr, outMemory), "Failed to allocate Vulkan image memory.");
	ThrowIfFailed(vkBindImageMemory(device, *outImage, *outMemory, 0), "Failed to bind Vulkan image memory.");
}

VkImageView CreateImageView(
	VkDevice device,
	VkImage image,
	VkFormat format,
	VkImageAspectFlags aspectMask)
{
	VkImageViewCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	createInfo.image = image;
	createInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
	createInfo.format = format;
	createInfo.subresourceRange.aspectMask = aspectMask;
	createInfo.subresourceRange.levelCount = 1;
	createInfo.subresourceRange.layerCount = 1;

	VkImageView imageView = VK_NULL_HANDLE;
	ThrowIfFailed(vkCreateImageView(device, &createInfo, nullptr, &imageView), "Failed to create Vulkan image view.");
	return imageView;
}

VkCommandBuffer BeginSingleTimeCommands(VkDevice device, VkCommandPool commandPool)
{
	VkCommandBufferAllocateInfo allocateInfo{};
	allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	allocateInfo.commandPool = commandPool;
	allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	allocateInfo.commandBufferCount = 1;

	VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
	ThrowIfFailed(vkAllocateCommandBuffers(device, &allocateInfo, &commandBuffer), "Failed to allocate Vulkan upload command buffer.");

	VkCommandBufferBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	ThrowIfFailed(vkBeginCommandBuffer(commandBuffer, &beginInfo), "Failed to begin Vulkan upload command buffer.");
	return commandBuffer;
}

void EndSingleTimeCommands(VkDevice device, VkQueue queue, VkCommandPool commandPool, VkCommandBuffer commandBuffer)
{
	ThrowIfFailed(vkEndCommandBuffer(commandBuffer), "Failed to end Vulkan upload command buffer.");

	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.commandBufferCount = 1;
	submitInfo.pCommandBuffers = &commandBuffer;
	ThrowIfFailed(vkQueueSubmit(queue, 1, &submitInfo, VK_NULL_HANDLE), "Failed to submit Vulkan upload command buffer.");
	ThrowIfFailed(vkQueueWaitIdle(queue), "Failed to wait for Vulkan upload queue.");
	vkFreeCommandBuffers(device, commandPool, 1, &commandBuffer);
}

void TransitionImageLayout(
	VkCommandBuffer commandBuffer,
	VkImage image,
	VkFormat,
	VkImageLayout oldLayout,
	VkImageLayout newLayout)
{
	VkImageMemoryBarrier barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.oldLayout = oldLayout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	barrier.subresourceRange.levelCount = 1;
	barrier.subresourceRange.layerCount = 1;

	VkPipelineStageFlags sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
	VkPipelineStageFlags destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
	{
		barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		sourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	}
	else
	{
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	}

	vkCmdPipelineBarrier(
		commandBuffer,
		sourceStage,
		destinationStage,
		0,
		0,
		nullptr,
		0,
		nullptr,
		1,
		&barrier);
}

void CopyBufferToImage(
	VkCommandBuffer commandBuffer,
	VkBuffer buffer,
	VkImage image,
	std::uint32_t width,
	std::uint32_t height)
{
	VkBufferImageCopy region{};
	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.layerCount = 1;
	region.imageExtent = {width, height, 1};
	vkCmdCopyBufferToImage(commandBuffer, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}
}

Swapchain::Swapchain(Device& device, const SwapchainDesc& desc)
	: m_device(device)
	, m_windowHandle(static_cast<HWND>(desc.nativeWindowHandle))
	, m_vsync(desc.enableVsync)
	, m_width(desc.width)
	, m_height(desc.height)
	, m_activeBackend(desc.activeBackend)
	, m_requestedBackend(desc.requestedBackend)
{
	if (m_windowHandle == nullptr)
	{
		throw std::runtime_error("Vulkan swapchain requires a native window handle.");
	}

	CreateSurface(m_windowHandle);
	CreateSwapchain();
	CreateImageViews();
	CreateRenderPass();
	CreateCommandPool();
	CreateSceneDescriptorResources();
	CreateTrianglePipeline();
	CreateDepthResources();
	CreateFramebuffers();
	CreateCommandBuffers();
	CreateSyncObjects();
	CreateTriangleGeometry();
	CreateCubeGeometry();
	CreateGltfGeometry();
	CreateFallbackTexture();
	CreateConstantBuffer();
	m_startTime = std::chrono::steady_clock::now();
	m_lastFrameTime = m_startTime;
	InitializeImGui(m_windowHandle);
}

Swapchain::~Swapchain()
{
	vkDeviceWaitIdle(m_device.GetNative());
	ShutdownImGui();

	for (VkFence fence : m_inFlightFences)
	{
		vkDestroyFence(m_device.GetNative(), fence, nullptr);
	}
	for (VkSemaphore semaphore : m_renderFinishedSemaphores)
	{
		vkDestroySemaphore(m_device.GetNative(), semaphore, nullptr);
	}
	for (VkSemaphore semaphore : m_imageAvailableSemaphores)
	{
		vkDestroySemaphore(m_device.GetNative(), semaphore, nullptr);
	}

	DestroySwapchainResources();
	DestroySceneResources();

	if (m_commandPool != VK_NULL_HANDLE)
	{
		vkDestroyCommandPool(m_device.GetNative(), m_commandPool, nullptr);
	}
	if (m_surface != VK_NULL_HANDLE)
	{
		vkDestroySurfaceKHR(m_device.GetInstance(), m_surface, nullptr);
	}
}

void Swapchain::Resize(std::uint32_t width, std::uint32_t height)
{
	if (width == 0 || height == 0 || (width == m_width && height == m_height))
	{
		return;
	}

	m_width = width;
	m_height = height;
	RecreateSwapchain();
}

void Swapchain::Render()
{
	UpdateFrameTiming();
	UpdateCamera();

	vkWaitForFences(m_device.GetNative(), 1, &m_inFlightFences[m_frameIndex], VK_TRUE, UINT64_MAX);

	std::uint32_t imageIndex = 0;
	VkResult acquireResult = vkAcquireNextImageKHR(
		m_device.GetNative(),
		m_swapchain,
		UINT64_MAX,
		m_imageAvailableSemaphores[m_frameIndex],
		VK_NULL_HANDLE,
		&imageIndex);

	if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR)
	{
		RecreateSwapchain();
		return;
	}
	ThrowIfFailed(acquireResult, "Failed to acquire Vulkan swapchain image.");

	vkResetFences(m_device.GetNative(), 1, &m_inFlightFences[m_frameIndex]);
	vkResetCommandBuffer(m_commandBuffers[m_frameIndex], 0);
	BuildImGuiFrame();
	RecordCommandBuffer(m_commandBuffers[m_frameIndex], imageIndex);

	VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.waitSemaphoreCount = 1;
	submitInfo.pWaitSemaphores = &m_imageAvailableSemaphores[m_frameIndex];
	submitInfo.pWaitDstStageMask = &waitStage;
	submitInfo.commandBufferCount = 1;
	submitInfo.pCommandBuffers = &m_commandBuffers[m_frameIndex];
	submitInfo.signalSemaphoreCount = 1;
	submitInfo.pSignalSemaphores = &m_renderFinishedSemaphores[m_frameIndex];

	ThrowIfFailed(
		vkQueueSubmit(m_device.GetGraphicsQueueNative(), 1, &submitInfo, m_inFlightFences[m_frameIndex]),
		"Failed to submit Vulkan command buffer.");

	VkPresentInfoKHR presentInfo{};
	presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	presentInfo.waitSemaphoreCount = 1;
	presentInfo.pWaitSemaphores = &m_renderFinishedSemaphores[m_frameIndex];
	presentInfo.swapchainCount = 1;
	presentInfo.pSwapchains = &m_swapchain;
	presentInfo.pImageIndices = &imageIndex;

	const VkResult presentResult = vkQueuePresentKHR(m_device.GetGraphicsQueueNative(), &presentInfo);
	if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR)
	{
		RecreateSwapchain();
	}
	else
	{
		ThrowIfFailed(presentResult, "Failed to present Vulkan swapchain image.");
	}

	m_frameIndex = (m_frameIndex + 1) % MaxFramesInFlight;
}

void Swapchain::CreateSurface(HWND windowHandle)
{
	VkWin32SurfaceCreateInfoKHR createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
	createInfo.hinstance = GetModuleHandleW(nullptr);
	createInfo.hwnd = windowHandle;

	ThrowIfFailed(
		vkCreateWin32SurfaceKHR(m_device.GetInstance(), &createInfo, nullptr, &m_surface),
		"Failed to create Vulkan Win32 surface.");

	VkBool32 presentSupported = VK_FALSE;
	ThrowIfFailed(
		vkGetPhysicalDeviceSurfaceSupportKHR(
			m_device.GetPhysicalDevice(),
			m_device.GetGraphicsQueueFamilyIndex(),
			m_surface,
			&presentSupported),
		"Failed to query Vulkan present support.");

	if (!presentSupported)
	{
		throw std::runtime_error("Selected Vulkan graphics queue does not support presenting to this surface.");
	}
}

void Swapchain::CreateSwapchain()
{
	VkSurfaceCapabilitiesKHR capabilities{};
	ThrowIfFailed(
		vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_device.GetPhysicalDevice(), m_surface, &capabilities),
		"Failed to query Vulkan surface capabilities.");

	std::uint32_t formatCount = 0;
	vkGetPhysicalDeviceSurfaceFormatsKHR(m_device.GetPhysicalDevice(), m_surface, &formatCount, nullptr);
	std::vector<VkSurfaceFormatKHR> formats(formatCount);
	vkGetPhysicalDeviceSurfaceFormatsKHR(m_device.GetPhysicalDevice(), m_surface, &formatCount, formats.data());

	std::uint32_t presentModeCount = 0;
	vkGetPhysicalDeviceSurfacePresentModesKHR(m_device.GetPhysicalDevice(), m_surface, &presentModeCount, nullptr);
	std::vector<VkPresentModeKHR> presentModes(presentModeCount);
	vkGetPhysicalDeviceSurfacePresentModesKHR(m_device.GetPhysicalDevice(), m_surface, &presentModeCount, presentModes.data());

	const VkSurfaceFormatKHR surfaceFormat = ChooseSurfaceFormat(formats);
	const VkPresentModeKHR presentMode = ChoosePresentMode(presentModes, m_vsync);

	m_extent = capabilities.currentExtent;
	if (m_extent.width == UINT32_MAX)
	{
		m_extent.width = std::clamp(m_width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
		m_extent.height = std::clamp(m_height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
	}

	std::uint32_t imageCount = capabilities.minImageCount + 1;
	if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount)
	{
		imageCount = capabilities.maxImageCount;
	}
	if (capabilities.maxImageCount == 0 || MaxFramesInFlight <= capabilities.maxImageCount)
	{
		imageCount = std::max(imageCount, MaxFramesInFlight);
	}

	VkSwapchainCreateInfoKHR createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	createInfo.surface = m_surface;
	createInfo.minImageCount = imageCount;
	createInfo.imageFormat = surfaceFormat.format;
	createInfo.imageColorSpace = surfaceFormat.colorSpace;
	createInfo.imageExtent = m_extent;
	createInfo.imageArrayLayers = 1;
	createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	createInfo.preTransform = capabilities.currentTransform;
	createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	createInfo.presentMode = presentMode;
	createInfo.clipped = VK_TRUE;
	createInfo.oldSwapchain = VK_NULL_HANDLE;

	ThrowIfFailed(
		vkCreateSwapchainKHR(m_device.GetNative(), &createInfo, nullptr, &m_swapchain),
		"Failed to create Vulkan swapchain.");

	m_swapchainFormat = surfaceFormat.format;

	std::uint32_t swapchainImageCount = 0;
	vkGetSwapchainImagesKHR(m_device.GetNative(), m_swapchain, &swapchainImageCount, nullptr);
	m_images.resize(swapchainImageCount);
	vkGetSwapchainImagesKHR(m_device.GetNative(), m_swapchain, &swapchainImageCount, m_images.data());
}

void Swapchain::CreateImageViews()
{
	m_imageViews.resize(m_images.size());
	for (std::size_t index = 0; index < m_images.size(); ++index)
	{
		VkImageViewCreateInfo createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		createInfo.image = m_images[index];
		createInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		createInfo.format = m_swapchainFormat;
		createInfo.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
		createInfo.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
		createInfo.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
		createInfo.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
		createInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		createInfo.subresourceRange.levelCount = 1;
		createInfo.subresourceRange.layerCount = 1;

		ThrowIfFailed(
			vkCreateImageView(m_device.GetNative(), &createInfo, nullptr, &m_imageViews[index]),
			"Failed to create Vulkan swapchain image view.");
	}
}

void Swapchain::CreateRenderPass()
{
	std::array<VkAttachmentDescription, 2> attachments{};
	VkAttachmentDescription& colorAttachment = attachments[0];
	colorAttachment.format = m_swapchainFormat;
	colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
	colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

	VkAttachmentReference colorAttachmentReference{};
	colorAttachmentReference.attachment = 0;
	colorAttachmentReference.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	VkAttachmentDescription& depthAttachment = attachments[1];
	depthAttachment.format = m_depthFormat;
	depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
	depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	VkAttachmentReference depthAttachmentReference{};
	depthAttachmentReference.attachment = 1;
	depthAttachmentReference.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	VkSubpassDescription subpass{};
	subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.colorAttachmentCount = 1;
	subpass.pColorAttachments = &colorAttachmentReference;
	subpass.pDepthStencilAttachment = &depthAttachmentReference;

	VkSubpassDependency dependency{};
	dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
	dependency.dstSubpass = 0;
	dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

	VkRenderPassCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	createInfo.attachmentCount = static_cast<std::uint32_t>(attachments.size());
	createInfo.pAttachments = attachments.data();
	createInfo.subpassCount = 1;
	createInfo.pSubpasses = &subpass;
	createInfo.dependencyCount = 1;
	createInfo.pDependencies = &dependency;

	ThrowIfFailed(
		vkCreateRenderPass(m_device.GetNative(), &createInfo, nullptr, &m_renderPass),
		"Failed to create Vulkan render pass.");
}

void Swapchain::CreateFramebuffers()
{
	m_framebuffers.resize(m_imageViews.size());
	for (std::size_t index = 0; index < m_imageViews.size(); ++index)
	{
		VkImageView attachments[] = {m_imageViews[index], m_depthImageView};
		VkFramebufferCreateInfo createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		createInfo.renderPass = m_renderPass;
		createInfo.attachmentCount = static_cast<std::uint32_t>(std::size(attachments));
		createInfo.pAttachments = attachments;
		createInfo.width = m_extent.width;
		createInfo.height = m_extent.height;
		createInfo.layers = 1;

		ThrowIfFailed(
			vkCreateFramebuffer(m_device.GetNative(), &createInfo, nullptr, &m_framebuffers[index]),
			"Failed to create Vulkan framebuffer.");
	}
}

void Swapchain::CreateCommandPool()
{
	VkCommandPoolCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	createInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	createInfo.queueFamilyIndex = m_device.GetGraphicsQueueFamilyIndex();

	ThrowIfFailed(
		vkCreateCommandPool(m_device.GetNative(), &createInfo, nullptr, &m_commandPool),
		"Failed to create Vulkan command pool.");
}

void Swapchain::CreateCommandBuffers()
{
	m_commandBuffers.resize(MaxFramesInFlight);
	VkCommandBufferAllocateInfo allocateInfo{};
	allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	allocateInfo.commandPool = m_commandPool;
	allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	allocateInfo.commandBufferCount = static_cast<std::uint32_t>(m_commandBuffers.size());

	ThrowIfFailed(
		vkAllocateCommandBuffers(m_device.GetNative(), &allocateInfo, m_commandBuffers.data()),
		"Failed to allocate Vulkan command buffers.");
}

void Swapchain::CreateSyncObjects()
{
	m_imageAvailableSemaphores.resize(MaxFramesInFlight);
	m_renderFinishedSemaphores.resize(MaxFramesInFlight);
	m_inFlightFences.resize(MaxFramesInFlight);

	VkSemaphoreCreateInfo semaphoreInfo{};
	semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

	VkFenceCreateInfo fenceInfo{};
	fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

	for (std::uint32_t index = 0; index < MaxFramesInFlight; ++index)
	{
		ThrowIfFailed(vkCreateSemaphore(m_device.GetNative(), &semaphoreInfo, nullptr, &m_imageAvailableSemaphores[index]), "Failed to create Vulkan image semaphore.");
		ThrowIfFailed(vkCreateSemaphore(m_device.GetNative(), &semaphoreInfo, nullptr, &m_renderFinishedSemaphores[index]), "Failed to create Vulkan render semaphore.");
		ThrowIfFailed(vkCreateFence(m_device.GetNative(), &fenceInfo, nullptr, &m_inFlightFences[index]), "Failed to create Vulkan fence.");
	}
}

void Swapchain::CreateSceneDescriptorResources()
{
	VkDescriptorSetLayoutBinding constantBinding{};
	constantBinding.binding = 0;
	constantBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	constantBinding.descriptorCount = 1;
	constantBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

	VkDescriptorSetLayoutBinding textureBinding{};
	textureBinding.binding = 1;
	textureBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	textureBinding.descriptorCount = 1;
	textureBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

	std::array<VkDescriptorSetLayoutBinding, 2> bindings{constantBinding, textureBinding};
	VkDescriptorSetLayoutCreateInfo layoutInfo{};
	layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	layoutInfo.bindingCount = static_cast<std::uint32_t>(bindings.size());
	layoutInfo.pBindings = bindings.data();

	ThrowIfFailed(
		vkCreateDescriptorSetLayout(m_device.GetNative(), &layoutInfo, nullptr, &m_sceneDescriptorSetLayout),
		"Failed to create Vulkan scene descriptor set layout.");

	std::array<VkDescriptorPoolSize, 2> poolSizes{};
	poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	poolSizes[0].descriptorCount = 1;
	poolSizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	poolSizes[1].descriptorCount = 1;

	VkDescriptorPoolCreateInfo poolInfo{};
	poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	poolInfo.maxSets = 1;
	poolInfo.poolSizeCount = static_cast<std::uint32_t>(poolSizes.size());
	poolInfo.pPoolSizes = poolSizes.data();
	ThrowIfFailed(
		vkCreateDescriptorPool(m_device.GetNative(), &poolInfo, nullptr, &m_sceneDescriptorPool),
		"Failed to create Vulkan scene descriptor pool.");

	VkDescriptorSetAllocateInfo allocateInfo{};
	allocateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	allocateInfo.descriptorPool = m_sceneDescriptorPool;
	allocateInfo.descriptorSetCount = 1;
	allocateInfo.pSetLayouts = &m_sceneDescriptorSetLayout;
	ThrowIfFailed(
		vkAllocateDescriptorSets(m_device.GetNative(), &allocateInfo, &m_sceneDescriptorSet),
		"Failed to allocate Vulkan scene descriptor set.");
}

void Swapchain::CreateTrianglePipeline()
{
	const std::vector<std::uint32_t> vertexShaderBytecode = ReadSpirvFile(VCTR_SHADER_DIR "/Triangle.vert.spv");
	const std::vector<std::uint32_t> pixelShaderBytecode = ReadSpirvFile(VCTR_SHADER_DIR "/Triangle.frag.spv");
	VkShaderModule vertexShader = CreateShaderModule(m_device.GetNative(), vertexShaderBytecode);
	VkShaderModule pixelShader = CreateShaderModule(m_device.GetNative(), pixelShaderBytecode);

	VkPipelineShaderStageCreateInfo shaderStages[2]{};
	shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	shaderStages[0].module = vertexShader;
	shaderStages[0].pName = "main";
	shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	shaderStages[1].module = pixelShader;
	shaderStages[1].pName = "main";

	VkVertexInputBindingDescription bindingDescription{};
	bindingDescription.binding = 0;
	bindingDescription.stride = sizeof(TriangleVertex);
	bindingDescription.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	std::array<VkVertexInputAttributeDescription, 3> attributes{};
	attributes[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(TriangleVertex, position)};
	attributes[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(TriangleVertex, color)};
	attributes[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(TriangleVertex, texcoord)};

	VkPipelineVertexInputStateCreateInfo vertexInput{};
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = 1;
	vertexInput.pVertexBindingDescriptions = &bindingDescription;
	vertexInput.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size());
	vertexInput.pVertexAttributeDescriptions = attributes.data();

	VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
	inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	VkPipelineViewportStateCreateInfo viewportState{};
	viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	viewportState.viewportCount = 1;
	viewportState.scissorCount = 1;

	VkPipelineRasterizationStateCreateInfo rasterizer{};
	rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
	rasterizer.cullMode = VK_CULL_MODE_NONE;
	rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rasterizer.lineWidth = 1.0f;

	VkPipelineMultisampleStateCreateInfo multisampling{};
	multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

	VkPipelineDepthStencilStateCreateInfo depthStencil{};
	depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	depthStencil.depthTestEnable = VK_TRUE;
	depthStencil.depthWriteEnable = VK_TRUE;
	depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;

	VkPipelineColorBlendAttachmentState colorBlendAttachment{};
	colorBlendAttachment.colorWriteMask =
		VK_COLOR_COMPONENT_R_BIT |
		VK_COLOR_COMPONENT_G_BIT |
		VK_COLOR_COMPONENT_B_BIT |
		VK_COLOR_COMPONENT_A_BIT;

	VkPipelineColorBlendStateCreateInfo colorBlending{};
	colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	colorBlending.attachmentCount = 1;
	colorBlending.pAttachments = &colorBlendAttachment;

	VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo dynamicState{};
	dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dynamicState.dynamicStateCount = static_cast<std::uint32_t>(std::size(dynamicStates));
	dynamicState.pDynamicStates = dynamicStates;

	VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
	pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	pipelineLayoutInfo.setLayoutCount = 1;
	pipelineLayoutInfo.pSetLayouts = &m_sceneDescriptorSetLayout;
	ThrowIfFailed(
		vkCreatePipelineLayout(m_device.GetNative(), &pipelineLayoutInfo, nullptr, &m_trianglePipelineLayout),
		"Failed to create Vulkan pipeline layout.");

	VkGraphicsPipelineCreateInfo pipelineInfo{};
	pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	pipelineInfo.stageCount = static_cast<std::uint32_t>(std::size(shaderStages));
	pipelineInfo.pStages = shaderStages;
	pipelineInfo.pVertexInputState = &vertexInput;
	pipelineInfo.pInputAssemblyState = &inputAssembly;
	pipelineInfo.pViewportState = &viewportState;
	pipelineInfo.pRasterizationState = &rasterizer;
	pipelineInfo.pMultisampleState = &multisampling;
	pipelineInfo.pDepthStencilState = &depthStencil;
	pipelineInfo.pColorBlendState = &colorBlending;
	pipelineInfo.pDynamicState = &dynamicState;
	pipelineInfo.layout = m_trianglePipelineLayout;
	pipelineInfo.renderPass = m_renderPass;
	pipelineInfo.subpass = 0;

	ThrowIfFailed(
		vkCreateGraphicsPipelines(m_device.GetNative(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_trianglePipeline),
		"Failed to create Vulkan graphics pipeline.");

	vkDestroyShaderModule(m_device.GetNative(), pixelShader, nullptr);
	vkDestroyShaderModule(m_device.GetNative(), vertexShader, nullptr);
}

void Swapchain::CreateTriangleGeometry()
{
	constexpr TriangleVertex Vertices[] = {
		{{0.0f, 0.5f, 0.0f}, {1.0f, 0.2f, 0.2f}, {0.5f, 0.0f}},
		{{0.5f, -0.5f, 0.0f}, {0.2f, 1.0f, 0.3f}, {1.0f, 1.0f}},
		{{-0.5f, -0.5f, 0.0f}, {0.2f, 0.5f, 1.0f}, {0.0f, 1.0f}},
	};

	CreateBuffer(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		sizeof(Vertices),
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		&m_triangleVertexBuffer,
		&m_triangleVertexMemory);
	UploadBufferData(m_device.GetNative(), m_triangleVertexMemory, Vertices, sizeof(Vertices));
}

void Swapchain::CreateCubeGeometry()
{
	constexpr TriangleVertex Vertices[] = {
		{{-0.7f, -0.7f, -0.7f}, {1.0f, 0.2f, 0.2f}, {0.0f, 1.0f}},
		{{-0.7f, 0.7f, -0.7f}, {1.0f, 0.8f, 0.2f}, {0.0f, 0.0f}},
		{{0.7f, 0.7f, -0.7f}, {0.2f, 1.0f, 0.3f}, {1.0f, 0.0f}},
		{{0.7f, -0.7f, -0.7f}, {0.2f, 0.7f, 1.0f}, {1.0f, 1.0f}},
		{{-0.7f, -0.7f, 0.7f}, {0.8f, 0.2f, 1.0f}, {0.0f, 1.0f}},
		{{-0.7f, 0.7f, 0.7f}, {1.0f, 0.3f, 0.7f}, {0.0f, 0.0f}},
		{{0.7f, 0.7f, 0.7f}, {0.4f, 1.0f, 1.0f}, {1.0f, 0.0f}},
		{{0.7f, -0.7f, 0.7f}, {0.9f, 0.9f, 0.9f}, {1.0f, 1.0f}},
	};

	constexpr std::uint16_t Indices[] = {
		0, 1, 2, 0, 2, 3,
		3, 2, 6, 3, 6, 7,
		7, 6, 5, 7, 5, 4,
		4, 5, 1, 4, 1, 0,
		1, 5, 6, 1, 6, 2,
		4, 0, 3, 4, 3, 7,
	};

	CreateBuffer(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		sizeof(Vertices),
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		&m_cubeVertexBuffer,
		&m_cubeVertexMemory);
	UploadBufferData(m_device.GetNative(), m_cubeVertexMemory, Vertices, sizeof(Vertices));

	CreateBuffer(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		sizeof(Indices),
		VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		&m_cubeIndexBuffer,
		&m_cubeIndexMemory);
	UploadBufferData(m_device.GetNative(), m_cubeIndexMemory, Indices, sizeof(Indices));
}

void Swapchain::CreateGltfGeometry()
{
	assets::StaticMeshAsset asset;
	try
	{
		asset = assets::LoadGltfStaticMesh("assets/Duck/Duck.glb");
	}
	catch (const std::exception&)
	{
		m_hasGltfMesh = false;
		return;
	}

	if (asset.meshes.empty() || asset.meshes[0].primitives.empty())
	{
		m_hasGltfMesh = false;
		return;
	}

	const assets::StaticMeshPrimitive& primitive = asset.meshes[0].primitives[0];
	if (primitive.vertices.empty() || primitive.indices.empty())
	{
		m_hasGltfMesh = false;
		return;
	}

	std::vector<TriangleVertex> vertices;
	vertices.reserve(primitive.vertices.size());
	for (const assets::StaticMeshVertex& sourceVertex : primitive.vertices)
	{
		TriangleVertex vertex{};
		vertex.position[0] = sourceVertex.position[0] * 0.018f;
		vertex.position[1] = sourceVertex.position[1] * 0.018f;
		vertex.position[2] = sourceVertex.position[2] * 0.018f;
		vertex.color[0] = 1.0f;
		vertex.color[1] = 1.0f;
		vertex.color[2] = 1.0f;
		vertex.texcoord[0] = sourceVertex.texcoord0[0];
		vertex.texcoord[1] = sourceVertex.texcoord0[1];
		vertices.push_back(vertex);
	}

	const VkDeviceSize vertexBufferSize = static_cast<VkDeviceSize>(vertices.size() * sizeof(TriangleVertex));
	CreateBuffer(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		vertexBufferSize,
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		&m_gltfVertexBuffer,
		&m_gltfVertexMemory);
	UploadBufferData(m_device.GetNative(), m_gltfVertexMemory, vertices.data(), static_cast<std::size_t>(vertexBufferSize));

	const VkDeviceSize indexBufferSize = static_cast<VkDeviceSize>(primitive.indices.size() * sizeof(std::uint32_t));
	CreateBuffer(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		indexBufferSize,
		VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		&m_gltfIndexBuffer,
		&m_gltfIndexMemory);
	UploadBufferData(m_device.GetNative(), m_gltfIndexMemory, primitive.indices.data(), static_cast<std::size_t>(indexBufferSize));

	m_gltfIndexCount = static_cast<std::uint32_t>(primitive.indices.size());
	m_hasGltfMesh = true;

	if (!primitive.baseColorImageBytes.empty())
	{
		CreateGltfTexture(primitive.baseColorImageBytes);
	}
}

void Swapchain::CreateGltfTexture(const std::vector<std::uint8_t>& imageBytes)
{
	const DecodedImage image = DecodeImageToRgba8(imageBytes);
	if (image.pixels.empty())
	{
		return;
	}

	const VkDeviceSize imageSize = static_cast<VkDeviceSize>(image.pixels.size());
	VkBuffer stagingBuffer = VK_NULL_HANDLE;
	VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
	CreateBuffer(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		imageSize,
		VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		&stagingBuffer,
		&stagingMemory);
	UploadBufferData(m_device.GetNative(), stagingMemory, image.pixels.data(), image.pixels.size());

	CreateImage(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		image.width,
		image.height,
		VK_FORMAT_R8G8B8A8_SRGB,
		VK_IMAGE_TILING_OPTIMAL,
		VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
		&m_baseColorImage,
		&m_baseColorImageMemory);

	VkCommandBuffer commandBuffer = BeginSingleTimeCommands(m_device.GetNative(), m_commandPool);
	TransitionImageLayout(commandBuffer, m_baseColorImage, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	CopyBufferToImage(commandBuffer, stagingBuffer, m_baseColorImage, image.width, image.height);
	TransitionImageLayout(commandBuffer, m_baseColorImage, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	EndSingleTimeCommands(m_device.GetNative(), m_device.GetGraphicsQueueNative(), m_commandPool, commandBuffer);

	vkDestroyBuffer(m_device.GetNative(), stagingBuffer, nullptr);
	vkFreeMemory(m_device.GetNative(), stagingMemory, nullptr);

	m_baseColorImageView = CreateImageView(m_device.GetNative(), m_baseColorImage, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_ASPECT_COLOR_BIT);
	m_hasGltfBaseColorTexture = true;
}

void Swapchain::CreateFallbackTexture()
{
	if (m_baseColorImage != VK_NULL_HANDLE)
	{
		return;
	}

	const std::uint8_t whitePixel[] = {255, 255, 255, 255};
	VkBuffer stagingBuffer = VK_NULL_HANDLE;
	VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
	CreateBuffer(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		sizeof(whitePixel),
		VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		&stagingBuffer,
		&stagingMemory);
	UploadBufferData(m_device.GetNative(), stagingMemory, whitePixel, sizeof(whitePixel));

	CreateImage(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		1,
		1,
		VK_FORMAT_R8G8B8A8_SRGB,
		VK_IMAGE_TILING_OPTIMAL,
		VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
		&m_baseColorImage,
		&m_baseColorImageMemory);

	VkCommandBuffer commandBuffer = BeginSingleTimeCommands(m_device.GetNative(), m_commandPool);
	TransitionImageLayout(commandBuffer, m_baseColorImage, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	CopyBufferToImage(commandBuffer, stagingBuffer, m_baseColorImage, 1, 1);
	TransitionImageLayout(commandBuffer, m_baseColorImage, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	EndSingleTimeCommands(m_device.GetNative(), m_device.GetGraphicsQueueNative(), m_commandPool, commandBuffer);

	vkDestroyBuffer(m_device.GetNative(), stagingBuffer, nullptr);
	vkFreeMemory(m_device.GetNative(), stagingMemory, nullptr);

	m_baseColorImageView = CreateImageView(m_device.GetNative(), m_baseColorImage, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_ASPECT_COLOR_BIT);
}

void Swapchain::CreateConstantBuffer()
{
	CreateBuffer(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		sizeof(SceneConstants),
		VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		&m_sceneConstantBuffer,
		&m_sceneConstantMemory);

	ThrowIfFailed(
		vkMapMemory(m_device.GetNative(), m_sceneConstantMemory, 0, sizeof(SceneConstants), 0, &m_mappedSceneConstants),
		"Failed to map Vulkan scene constants.");

	VkSamplerCreateInfo samplerInfo{};
	samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	samplerInfo.magFilter = VK_FILTER_LINEAR;
	samplerInfo.minFilter = VK_FILTER_LINEAR;
	samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	samplerInfo.maxLod = 1.0f;
	ThrowIfFailed(vkCreateSampler(m_device.GetNative(), &samplerInfo, nullptr, &m_baseColorSampler), "Failed to create Vulkan sampler.");

	VkDescriptorBufferInfo bufferInfo{};
	bufferInfo.buffer = m_sceneConstantBuffer;
	bufferInfo.range = sizeof(SceneConstants);

	VkDescriptorImageInfo imageInfo{};
	imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	imageInfo.imageView = m_baseColorImageView;
	imageInfo.sampler = m_baseColorSampler;

	std::array<VkWriteDescriptorSet, 2> writes{};
	writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	writes[0].dstSet = m_sceneDescriptorSet;
	writes[0].dstBinding = 0;
	writes[0].descriptorCount = 1;
	writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	writes[0].pBufferInfo = &bufferInfo;
	writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	writes[1].dstSet = m_sceneDescriptorSet;
	writes[1].dstBinding = 1;
	writes[1].descriptorCount = 1;
	writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	writes[1].pImageInfo = &imageInfo;

	vkUpdateDescriptorSets(m_device.GetNative(), static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
}

void Swapchain::CreateDepthResources()
{
	CreateImage(
		m_device.GetNative(),
		m_device.GetPhysicalDevice(),
		m_extent.width,
		m_extent.height,
		m_depthFormat,
		VK_IMAGE_TILING_OPTIMAL,
		VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
		&m_depthImage,
		&m_depthImageMemory);
	m_depthImageView = CreateImageView(m_device.GetNative(), m_depthImage, m_depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);
}

void Swapchain::InitializeImGui(HWND windowHandle)
{
	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
	ImGui::StyleColorsDark();

	if (!ImGui_ImplWin32_Init(windowHandle))
	{
		throw std::runtime_error("Failed to initialize ImGui Win32 backend for Vulkan.");
	}

	std::array<VkDescriptorPoolSize, 2> poolSizes{};
	poolSizes[0].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
	poolSizes[0].descriptorCount = 64;
	poolSizes[1].type = VK_DESCRIPTOR_TYPE_SAMPLER;
	poolSizes[1].descriptorCount = 16;

	VkDescriptorPoolCreateInfo poolInfo{};
	poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
	poolInfo.maxSets = 80;
	poolInfo.poolSizeCount = static_cast<std::uint32_t>(poolSizes.size());
	poolInfo.pPoolSizes = poolSizes.data();
	ThrowIfFailed(
		vkCreateDescriptorPool(m_device.GetNative(), &poolInfo, nullptr, &m_imguiDescriptorPool),
		"Failed to create ImGui Vulkan descriptor pool.");

	ImGui_ImplVulkan_InitInfo initInfo{};
	initInfo.ApiVersion = VK_API_VERSION_1_2;
	initInfo.Instance = m_device.GetInstance();
	initInfo.PhysicalDevice = m_device.GetPhysicalDevice();
	initInfo.Device = m_device.GetNative();
	initInfo.QueueFamily = m_device.GetGraphicsQueueFamilyIndex();
	initInfo.Queue = m_device.GetGraphicsQueueNative();
	initInfo.DescriptorPool = m_imguiDescriptorPool;
	initInfo.MinImageCount = MaxFramesInFlight;
	initInfo.ImageCount = static_cast<std::uint32_t>(m_images.size());
	initInfo.PipelineInfoMain.RenderPass = m_renderPass;
	initInfo.PipelineInfoMain.Subpass = 0;
	initInfo.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;

	if (!ImGui_ImplVulkan_Init(&initInfo))
	{
		throw std::runtime_error("Failed to initialize ImGui Vulkan backend.");
	}

	m_imguiInitialized = true;
}

void Swapchain::DestroySwapchainResources()
{
	for (VkFramebuffer framebuffer : m_framebuffers)
	{
		vkDestroyFramebuffer(m_device.GetNative(), framebuffer, nullptr);
	}
	m_framebuffers.clear();

	if (m_depthImageView != VK_NULL_HANDLE)
	{
		vkDestroyImageView(m_device.GetNative(), m_depthImageView, nullptr);
		m_depthImageView = VK_NULL_HANDLE;
	}
	if (m_depthImage != VK_NULL_HANDLE)
	{
		vkDestroyImage(m_device.GetNative(), m_depthImage, nullptr);
		m_depthImage = VK_NULL_HANDLE;
	}
	if (m_depthImageMemory != VK_NULL_HANDLE)
	{
		vkFreeMemory(m_device.GetNative(), m_depthImageMemory, nullptr);
		m_depthImageMemory = VK_NULL_HANDLE;
	}

	if (m_trianglePipeline != VK_NULL_HANDLE)
	{
		vkDestroyPipeline(m_device.GetNative(), m_trianglePipeline, nullptr);
		m_trianglePipeline = VK_NULL_HANDLE;
	}
	if (m_trianglePipelineLayout != VK_NULL_HANDLE)
	{
		vkDestroyPipelineLayout(m_device.GetNative(), m_trianglePipelineLayout, nullptr);
		m_trianglePipelineLayout = VK_NULL_HANDLE;
	}

	if (m_renderPass != VK_NULL_HANDLE)
	{
		vkDestroyRenderPass(m_device.GetNative(), m_renderPass, nullptr);
		m_renderPass = VK_NULL_HANDLE;
	}

	for (VkImageView imageView : m_imageViews)
	{
		vkDestroyImageView(m_device.GetNative(), imageView, nullptr);
	}
	m_imageViews.clear();
	m_images.clear();

	if (m_swapchain != VK_NULL_HANDLE)
	{
		vkDestroySwapchainKHR(m_device.GetNative(), m_swapchain, nullptr);
		m_swapchain = VK_NULL_HANDLE;
	}
}

void Swapchain::DestroySceneResources()
{
	if (m_baseColorSampler != VK_NULL_HANDLE)
	{
		vkDestroySampler(m_device.GetNative(), m_baseColorSampler, nullptr);
		m_baseColorSampler = VK_NULL_HANDLE;
	}
	if (m_baseColorImageView != VK_NULL_HANDLE)
	{
		vkDestroyImageView(m_device.GetNative(), m_baseColorImageView, nullptr);
		m_baseColorImageView = VK_NULL_HANDLE;
	}
	if (m_baseColorImage != VK_NULL_HANDLE)
	{
		vkDestroyImage(m_device.GetNative(), m_baseColorImage, nullptr);
		m_baseColorImage = VK_NULL_HANDLE;
	}
	if (m_baseColorImageMemory != VK_NULL_HANDLE)
	{
		vkFreeMemory(m_device.GetNative(), m_baseColorImageMemory, nullptr);
		m_baseColorImageMemory = VK_NULL_HANDLE;
	}

	if (m_mappedSceneConstants != nullptr)
	{
		vkUnmapMemory(m_device.GetNative(), m_sceneConstantMemory);
		m_mappedSceneConstants = nullptr;
	}
	if (m_sceneConstantBuffer != VK_NULL_HANDLE)
	{
		vkDestroyBuffer(m_device.GetNative(), m_sceneConstantBuffer, nullptr);
		m_sceneConstantBuffer = VK_NULL_HANDLE;
	}
	if (m_sceneConstantMemory != VK_NULL_HANDLE)
	{
		vkFreeMemory(m_device.GetNative(), m_sceneConstantMemory, nullptr);
		m_sceneConstantMemory = VK_NULL_HANDLE;
	}

	if (m_gltfIndexBuffer != VK_NULL_HANDLE)
	{
		vkDestroyBuffer(m_device.GetNative(), m_gltfIndexBuffer, nullptr);
		m_gltfIndexBuffer = VK_NULL_HANDLE;
	}
	if (m_gltfIndexMemory != VK_NULL_HANDLE)
	{
		vkFreeMemory(m_device.GetNative(), m_gltfIndexMemory, nullptr);
		m_gltfIndexMemory = VK_NULL_HANDLE;
	}
	if (m_gltfVertexBuffer != VK_NULL_HANDLE)
	{
		vkDestroyBuffer(m_device.GetNative(), m_gltfVertexBuffer, nullptr);
		m_gltfVertexBuffer = VK_NULL_HANDLE;
	}
	if (m_gltfVertexMemory != VK_NULL_HANDLE)
	{
		vkFreeMemory(m_device.GetNative(), m_gltfVertexMemory, nullptr);
		m_gltfVertexMemory = VK_NULL_HANDLE;
	}
	if (m_cubeIndexBuffer != VK_NULL_HANDLE)
	{
		vkDestroyBuffer(m_device.GetNative(), m_cubeIndexBuffer, nullptr);
		m_cubeIndexBuffer = VK_NULL_HANDLE;
	}
	if (m_cubeIndexMemory != VK_NULL_HANDLE)
	{
		vkFreeMemory(m_device.GetNative(), m_cubeIndexMemory, nullptr);
		m_cubeIndexMemory = VK_NULL_HANDLE;
	}
	if (m_cubeVertexBuffer != VK_NULL_HANDLE)
	{
		vkDestroyBuffer(m_device.GetNative(), m_cubeVertexBuffer, nullptr);
		m_cubeVertexBuffer = VK_NULL_HANDLE;
	}
	if (m_cubeVertexMemory != VK_NULL_HANDLE)
	{
		vkFreeMemory(m_device.GetNative(), m_cubeVertexMemory, nullptr);
		m_cubeVertexMemory = VK_NULL_HANDLE;
	}
	if (m_triangleVertexBuffer != VK_NULL_HANDLE)
	{
		vkDestroyBuffer(m_device.GetNative(), m_triangleVertexBuffer, nullptr);
		m_triangleVertexBuffer = VK_NULL_HANDLE;
	}
	if (m_triangleVertexMemory != VK_NULL_HANDLE)
	{
		vkFreeMemory(m_device.GetNative(), m_triangleVertexMemory, nullptr);
		m_triangleVertexMemory = VK_NULL_HANDLE;
	}

	if (m_sceneDescriptorPool != VK_NULL_HANDLE)
	{
		vkDestroyDescriptorPool(m_device.GetNative(), m_sceneDescriptorPool, nullptr);
		m_sceneDescriptorPool = VK_NULL_HANDLE;
		m_sceneDescriptorSet = VK_NULL_HANDLE;
	}
	if (m_sceneDescriptorSetLayout != VK_NULL_HANDLE)
	{
		vkDestroyDescriptorSetLayout(m_device.GetNative(), m_sceneDescriptorSetLayout, nullptr);
		m_sceneDescriptorSetLayout = VK_NULL_HANDLE;
	}
}

void Swapchain::ShutdownImGui()
{
	if (m_imguiInitialized)
	{
		ImGui_ImplVulkan_Shutdown();
		ImGui_ImplWin32_Shutdown();
		ImGui::DestroyContext();
		m_imguiInitialized = false;
	}

	if (m_imguiDescriptorPool != VK_NULL_HANDLE)
	{
		vkDestroyDescriptorPool(m_device.GetNative(), m_imguiDescriptorPool, nullptr);
		m_imguiDescriptorPool = VK_NULL_HANDLE;
	}
}

void Swapchain::RecordCommandBuffer(VkCommandBuffer commandBuffer, std::uint32_t imageIndex)
{
	VkCommandBufferBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	ThrowIfFailed(vkBeginCommandBuffer(commandBuffer, &beginInfo), "Failed to begin Vulkan command buffer.");

	VkClearValue clearColor{};
	clearColor.color = {{0.08f, 0.10f, 0.14f, 1.0f}};

	VkRenderPassBeginInfo renderPassInfo{};
	renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	renderPassInfo.renderPass = m_renderPass;
	renderPassInfo.framebuffer = m_framebuffers[imageIndex];
	renderPassInfo.renderArea.extent = m_extent;
	VkClearValue clearValues[2]{};
	clearValues[0] = clearColor;
	clearValues[1].depthStencil = {1.0f, 0};
	renderPassInfo.clearValueCount = static_cast<std::uint32_t>(std::size(clearValues));
	renderPassInfo.pClearValues = clearValues;

	vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
	DrawSelectedGeometry(commandBuffer);
	RenderImGuiDrawData(commandBuffer);
	vkCmdEndRenderPass(commandBuffer);

	ThrowIfFailed(vkEndCommandBuffer(commandBuffer), "Failed to end Vulkan command buffer.");
}

void Swapchain::DrawSelectedGeometry(VkCommandBuffer commandBuffer)
{
	UpdateSceneConstants();

	VkViewport viewport{};
	viewport.x = 0.0f;
	viewport.y = 0.0f;
	viewport.width = static_cast<float>(m_extent.width);
	viewport.height = static_cast<float>(m_extent.height);
	viewport.minDepth = 0.0f;
	viewport.maxDepth = 1.0f;
	vkCmdSetViewport(commandBuffer, 0, 1, &viewport);

	VkRect2D scissor{};
	scissor.extent = m_extent;
	vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

	vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_trianglePipeline);
	vkCmdBindDescriptorSets(
		commandBuffer,
		VK_PIPELINE_BIND_POINT_GRAPHICS,
		m_trianglePipelineLayout,
		0,
		1,
		&m_sceneDescriptorSet,
		0,
		nullptr);

	const VkDeviceSize offset = 0;
	if (m_selectedGeometry == 1)
	{
		vkCmdBindVertexBuffers(commandBuffer, 0, 1, &m_cubeVertexBuffer, &offset);
		vkCmdBindIndexBuffer(commandBuffer, m_cubeIndexBuffer, 0, VK_INDEX_TYPE_UINT16);
		vkCmdDrawIndexed(commandBuffer, 36, 1, 0, 0, 0);
		return;
	}

	if (m_selectedGeometry == 2 && m_hasGltfMesh)
	{
		vkCmdBindVertexBuffers(commandBuffer, 0, 1, &m_gltfVertexBuffer, &offset);
		vkCmdBindIndexBuffer(commandBuffer, m_gltfIndexBuffer, 0, VK_INDEX_TYPE_UINT32);
		vkCmdDrawIndexed(commandBuffer, m_gltfIndexCount, 1, 0, 0, 0);
		return;
	}

	vkCmdBindVertexBuffers(commandBuffer, 0, 1, &m_triangleVertexBuffer, &offset);
	vkCmdDraw(commandBuffer, 3, 1, 0, 0);
}

void Swapchain::BuildImGuiFrame()
{
	if (!m_imguiInitialized || !m_debugUiEnabled)
	{
		return;
	}

	ImGui_ImplVulkan_NewFrame();
	ImGui_ImplWin32_NewFrame();
	ImGui::NewFrame();

	ImGui::Begin("Renderer");
	ImGui::TextDisabled("Alt+I to show/hide");
	ImGui::Text("Backend: Vulkan");
	constexpr const char* ApiItems[] = {"D3D12", "Vulkan"};
	int selectedApi = (m_requestedBackend != nullptr && *m_requestedBackend == Backend::Vulkan) ? 1 : 0;
	if (ImGui::Combo("API", &selectedApi, ApiItems, static_cast<int>(std::size(ApiItems))) && m_requestedBackend != nullptr)
	{
		*m_requestedBackend = selectedApi == 0 ? Backend::D3D12 : Backend::Vulkan;
	}
	ImGui::Text("Resolution: %u x %u", m_width, m_height);
	ImGui::Text("Frame time: %.3f ms", 1000.0f / ImGui::GetIO().Framerate);
	ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);
	ImGui::Separator();
	ImGui::TextDisabled("Hold RMB: look");
	ImGui::TextDisabled("WASD: move, Q/E: down/up, Shift: fast");
	ImGui::SliderFloat("Camera speed", &m_cameraMoveSpeed, 0.5f, 25.0f, "%.1f");
	ImGui::SliderFloat("Look sensitivity", &m_cameraLookSensitivity, 0.0005f, 0.01f, "%.4f");
	ImGui::Text(
		"Camera: %.2f, %.2f, %.2f",
		m_cameraPosition.x,
		m_cameraPosition.y,
		m_cameraPosition.z);
	ImGui::Separator();
	constexpr const char* GeometryItems[] = {"Triangle", "Rotating Cube", "glTF Duck"};
	const int itemCount = m_hasGltfMesh ? static_cast<int>(std::size(GeometryItems)) : 2;
	if (m_selectedGeometry >= itemCount)
	{
		m_selectedGeometry = 0;
	}
	ImGui::Combo("Geometry", &m_selectedGeometry, GeometryItems, itemCount);
	if (!m_hasGltfMesh)
	{
		ImGui::TextDisabled("glTF sample not loaded");
	}
	ImGui::End();

	ImGui::Render();
}

void Swapchain::RenderImGuiDrawData(VkCommandBuffer commandBuffer)
{
	if (!m_imguiInitialized || !m_debugUiEnabled)
	{
		return;
	}

	ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commandBuffer);
}

void Swapchain::RecreateSwapchain()
{
	vkDeviceWaitIdle(m_device.GetNative());
	ShutdownImGui();
	DestroySwapchainResources();
	CreateSwapchain();
	CreateImageViews();
	CreateRenderPass();
	CreateTrianglePipeline();
	CreateDepthResources();
	CreateFramebuffers();
	InitializeImGui(m_windowHandle);
}

void Swapchain::UpdateFrameTiming()
{
	const auto now = std::chrono::steady_clock::now();
	m_deltaSeconds = std::chrono::duration<float>(now - m_lastFrameTime).count();
	m_deltaSeconds = std::clamp(m_deltaSeconds, 0.0f, 0.1f);
	m_lastFrameTime = now;
}

void Swapchain::UpdateCamera()
{
	using namespace DirectX;

	const bool wantsLook = IsKeyDown(VK_RBUTTON);
	if (wantsLook)
	{
		POINT mousePosition{};
		GetCursorPos(&mousePosition);

		if (!m_cameraLookActive)
		{
			m_cameraLookActive = true;
			m_lastMousePosition = mousePosition;
			SetCapture(m_windowHandle);
			ShowCursor(FALSE);
		}
		else
		{
			const LONG deltaX = mousePosition.x - m_lastMousePosition.x;
			const LONG deltaY = mousePosition.y - m_lastMousePosition.y;
			m_lastMousePosition = mousePosition;

			m_cameraYaw += static_cast<float>(deltaX) * m_cameraLookSensitivity;
			m_cameraPitch += static_cast<float>(deltaY) * m_cameraLookSensitivity;
			m_cameraPitch = std::clamp(m_cameraPitch, -Pi * 0.49f, Pi * 0.49f);
		}
	}
	else if (m_cameraLookActive)
	{
		m_cameraLookActive = false;
		ReleaseCapture();
		ShowCursor(TRUE);
	}

	if (!m_cameraLookActive)
	{
		return;
	}

	const XMMATRIX rotation = XMMatrixRotationRollPitchYaw(m_cameraPitch, m_cameraYaw, 0.0f);
	const XMVECTOR forward = XMVector3Normalize(XMVector3TransformNormal(XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), rotation));
	const XMVECTOR right = XMVector3Normalize(XMVector3TransformNormal(XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f), rotation));
	const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);

	XMVECTOR movement = XMVectorZero();
	if (IsKeyDown('W'))
	{
		movement += forward;
	}
	if (IsKeyDown('S'))
	{
		movement -= forward;
	}
	if (IsKeyDown('D'))
	{
		movement += right;
	}
	if (IsKeyDown('A'))
	{
		movement -= right;
	}
	if (IsKeyDown('E'))
	{
		movement += up;
	}
	if (IsKeyDown('Q'))
	{
		movement -= up;
	}

	if (XMVectorGetX(XMVector3LengthSq(movement)) <= 0.0f)
	{
		return;
	}

	float speed = m_cameraMoveSpeed;
	if (IsKeyDown(VK_SHIFT))
	{
		speed *= 4.0f;
	}

	XMVECTOR position = XMLoadFloat3(&m_cameraPosition);
	position += XMVector3Normalize(movement) * speed * m_deltaSeconds;
	XMStoreFloat3(&m_cameraPosition, position);
}

void Swapchain::UpdateSceneConstants()
{
	using namespace DirectX;

	XMMATRIX world = XMMatrixIdentity();
	const float aspectRatio = static_cast<float>(m_width) / static_cast<float>(std::max<std::uint32_t>(m_height, 1));
	const XMMATRIX cameraRotation = XMMatrixRotationRollPitchYaw(m_cameraPitch, m_cameraYaw, 0.0f);
	const XMVECTOR cameraPosition = XMLoadFloat3(&m_cameraPosition);
	const XMVECTOR cameraForward = XMVector3TransformNormal(XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), cameraRotation);
	const XMMATRIX view = XMMatrixLookToLH(cameraPosition, cameraForward, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
	const XMMATRIX projection = XMMatrixPerspectiveFovLH(XMConvertToRadians(60.0f), aspectRatio, 0.1f, 100.0f);

	if (m_selectedGeometry == 1)
	{
		const auto now = std::chrono::steady_clock::now();
		const float elapsedSeconds = std::chrono::duration<float>(now - m_startTime).count();
		world = XMMatrixRotationRollPitchYaw(elapsedSeconds * 0.45f, elapsedSeconds * 0.85f, 0.0f);
	}
	else if (m_selectedGeometry == 2 && m_hasGltfMesh)
	{
		world =
			XMMatrixRotationX(XMConvertToRadians(-90.0f)) *
			XMMatrixTranslation(0.0f, -0.8f, 0.0f);
	}

	XMMATRIX clipCorrection = XMMatrixIdentity();
	clipCorrection.r[1] = XMVectorSet(0.0f, -1.0f, 0.0f, 0.0f);
	const XMMATRIX worldViewProjection = XMMatrixTranspose(world * view * projection * clipCorrection);

	SceneConstants constants{};
	XMStoreFloat4x4(&constants.worldViewProjection, worldViewProjection);
	constants.baseColor = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
	constants.textureOptions = XMFLOAT4(
		(m_selectedGeometry == 2 && m_hasGltfBaseColorTexture) ? 1.0f : 0.0f,
		0.0f,
		0.0f,
		0.0f);
	std::memcpy(m_mappedSceneConstants, &constants, sizeof(constants));
}
}
