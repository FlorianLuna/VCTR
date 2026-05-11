#pragma once

#include "rhi/RhiSwapchain.h"
#include "rhi/vulkan/VulkanDevice.h"

#include <Windows.h>
#include <vulkan/vulkan.h>

#include <DirectXMath.h>

#include <chrono>
#include <cstdint>
#include <vector>

namespace codex::rhi::vulkan
{
class Swapchain final : public ISwapchain
{
public:
	Swapchain(Device& device, const SwapchainDesc& desc);
	~Swapchain() override;

	Swapchain(const Swapchain&) = delete;
	Swapchain& operator=(const Swapchain&) = delete;

	void Resize(std::uint32_t width, std::uint32_t height) override;
	void Render() override;
	void SetDebugUiEnabled(bool enabled) override { m_debugUiEnabled = enabled; }
	bool IsDebugUiEnabled() const override { return m_debugUiEnabled; }

	std::uint32_t GetWidth() const override { return m_width; }
	std::uint32_t GetHeight() const override { return m_height; }

private:
	void CreateSurface(HWND windowHandle);
	void CreateSwapchain();
	void CreateImageViews();
	void CreateRenderPass();
	void CreateFramebuffers();
	void CreateCommandPool();
	void CreateCommandBuffers();
	void CreateSyncObjects();
	void CreateSceneDescriptorResources();
	void CreateTrianglePipeline();
	void CreateTriangleGeometry();
	void CreateCubeGeometry();
	void CreateGltfGeometry();
	void CreateGltfTexture(const std::vector<std::uint8_t>& imageBytes);
	void CreateFallbackTexture();
	void CreateConstantBuffer();
	void CreateDepthResources();
	void InitializeImGui(HWND windowHandle);
	void DestroySwapchainResources();
	void DestroySceneResources();
	void ShutdownImGui();
	void BuildImGuiFrame();
	void RecordCommandBuffer(VkCommandBuffer commandBuffer, std::uint32_t imageIndex);
	void DrawSelectedGeometry(VkCommandBuffer commandBuffer);
	void RenderImGuiDrawData(VkCommandBuffer commandBuffer);
	void RecreateSwapchain();
	void UpdateFrameTiming();
	void UpdateCamera();
	void UpdateSceneConstants();

	Device& m_device;
	HWND m_windowHandle = nullptr;
	bool m_vsync = true;
	std::uint32_t m_width = 0;
	std::uint32_t m_height = 0;
	Backend m_activeBackend = Backend::Vulkan;
	Backend* m_requestedBackend = nullptr;
	bool m_debugUiEnabled = true;
	bool m_imguiInitialized = false;

	VkSurfaceKHR m_surface = VK_NULL_HANDLE;
	VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
	VkFormat m_swapchainFormat = VK_FORMAT_B8G8R8A8_UNORM;
	VkFormat m_depthFormat = VK_FORMAT_D32_SFLOAT;
	VkExtent2D m_extent{};
	VkRenderPass m_renderPass = VK_NULL_HANDLE;
	VkCommandPool m_commandPool = VK_NULL_HANDLE;
	VkDescriptorPool m_imguiDescriptorPool = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_sceneDescriptorSetLayout = VK_NULL_HANDLE;
	VkDescriptorPool m_sceneDescriptorPool = VK_NULL_HANDLE;
	VkDescriptorSet m_sceneDescriptorSet = VK_NULL_HANDLE;
	VkPipelineLayout m_trianglePipelineLayout = VK_NULL_HANDLE;
	VkPipeline m_trianglePipeline = VK_NULL_HANDLE;
	VkImage m_depthImage = VK_NULL_HANDLE;
	VkDeviceMemory m_depthImageMemory = VK_NULL_HANDLE;
	VkImageView m_depthImageView = VK_NULL_HANDLE;
	VkBuffer m_triangleVertexBuffer = VK_NULL_HANDLE;
	VkDeviceMemory m_triangleVertexMemory = VK_NULL_HANDLE;
	VkBuffer m_cubeVertexBuffer = VK_NULL_HANDLE;
	VkDeviceMemory m_cubeVertexMemory = VK_NULL_HANDLE;
	VkBuffer m_cubeIndexBuffer = VK_NULL_HANDLE;
	VkDeviceMemory m_cubeIndexMemory = VK_NULL_HANDLE;
	VkBuffer m_gltfVertexBuffer = VK_NULL_HANDLE;
	VkDeviceMemory m_gltfVertexMemory = VK_NULL_HANDLE;
	VkBuffer m_gltfIndexBuffer = VK_NULL_HANDLE;
	VkDeviceMemory m_gltfIndexMemory = VK_NULL_HANDLE;
	VkBuffer m_sceneConstantBuffer = VK_NULL_HANDLE;
	VkDeviceMemory m_sceneConstantMemory = VK_NULL_HANDLE;
	void* m_mappedSceneConstants = nullptr;
	VkImage m_baseColorImage = VK_NULL_HANDLE;
	VkDeviceMemory m_baseColorImageMemory = VK_NULL_HANDLE;
	VkImageView m_baseColorImageView = VK_NULL_HANDLE;
	VkSampler m_baseColorSampler = VK_NULL_HANDLE;
	std::vector<VkImage> m_images;
	std::vector<VkImageView> m_imageViews;
	std::vector<VkFramebuffer> m_framebuffers;
	std::vector<VkCommandBuffer> m_commandBuffers;
	std::vector<VkSemaphore> m_imageAvailableSemaphores;
	std::vector<VkSemaphore> m_renderFinishedSemaphores;
	std::vector<VkFence> m_inFlightFences;
	std::uint32_t m_frameIndex = 0;
	std::uint32_t m_gltfIndexCount = 0;
	bool m_hasGltfMesh = false;
	bool m_hasGltfBaseColorTexture = false;
	int m_selectedGeometry = 0;
	std::chrono::steady_clock::time_point m_startTime{};
	std::chrono::steady_clock::time_point m_lastFrameTime{};
	float m_deltaSeconds = 0.0f;
	DirectX::XMFLOAT3 m_cameraPosition{0.0f, 0.0f, -4.0f};
	float m_cameraYaw = 0.0f;
	float m_cameraPitch = 0.0f;
	float m_cameraMoveSpeed = 4.0f;
	float m_cameraLookSensitivity = 0.003f;
	bool m_cameraLookActive = false;
	POINT m_lastMousePosition{};
};
}
