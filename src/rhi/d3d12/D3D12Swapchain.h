#pragma once

#include "rhi/RhiSwapchain.h"
#include "rhi/d3d12/D3D12Device.h"

#include <Windows.h>
#include <DirectXMath.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

namespace codex::rhi::d3d12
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

	D3D12_CPU_DESCRIPTOR_HANDLE GetImGuiSrvCpuHandle(std::uint32_t index) const;
	D3D12_GPU_DESCRIPTOR_HANDLE GetImGuiSrvGpuHandle(std::uint32_t index) const;
	std::uint32_t AllocateImGuiSrvDescriptor();
	void FreeImGuiSrvDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle);

private:
	struct FrameResource
	{
		Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
		Microsoft::WRL::ComPtr<ID3D12Resource> backBuffer;
		UINT64 fenceValue = 0;
	};

	void CreateSwapchain(HWND windowHandle);
	void CreateFrameResources();
	void CreateDepthResources();
	void CreateSceneSrvHeap();
	void CreateTrianglePipeline();
	void CreateTriangleGeometry();
	void CreateCubeGeometry();
	void CreateGltfGeometry();
	void CreateGltfTexture(const std::vector<std::uint8_t>& imageBytes);
	void CreateConstantBuffer();
	void DrawSelectedGeometry();
	void UpdateFrameTiming();
	void UpdateCamera();
	void UpdateSceneConstants();
	void InitializeImGui(HWND windowHandle);
	void RenderImGui();
	void ShutdownImGui();
	void ReleaseFrameResources();
	void MoveToNextFrame();
	void WaitForGpu();
	D3D12_CPU_DESCRIPTOR_HANDLE GetRtvHandle(std::uint32_t index) const;

	Device& m_device;
	HWND m_windowHandle = nullptr;
	bool m_vsync = true;
	std::uint32_t m_width = 0;
	std::uint32_t m_height = 0;
	UINT m_rtvDescriptorSize = 0;
	UINT m_dsvDescriptorSize = 0;
	UINT m_frameIndex = 0;
	UINT64 m_nextFenceValue = 1;
	HANDLE m_fenceEvent = nullptr;

	Microsoft::WRL::ComPtr<IDXGISwapChain4> m_swapchain;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_commandList;
	Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_triangleRootSignature;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_trianglePipelineState;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_triangleVertexBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_cubeVertexBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_cubeIndexBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_gltfVertexBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_gltfIndexBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_gltfBaseColorTexture;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_gltfBaseColorTextureUpload;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_sceneConstantBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_depthBuffer;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_imguiSrvHeap;
	D3D12_VERTEX_BUFFER_VIEW m_triangleVertexBufferView{};
	D3D12_VERTEX_BUFFER_VIEW m_cubeVertexBufferView{};
	D3D12_INDEX_BUFFER_VIEW m_cubeIndexBufferView{};
	D3D12_VERTEX_BUFFER_VIEW m_gltfVertexBufferView{};
	D3D12_INDEX_BUFFER_VIEW m_gltfIndexBufferView{};
	void* m_mappedSceneConstants = nullptr;
	UINT m_gltfIndexCount = 0;
	std::uint32_t m_gltfBaseColorSrvIndex = 0;
	UINT m_imguiSrvDescriptorSize = 0;
	bool m_imguiInitialized = false;
	bool m_debugUiEnabled = true;
	bool m_hasGltfMesh = false;
	bool m_hasGltfBaseColorTexture = false;
	bool m_cameraLookActive = false;
	int m_selectedGeometry = 0;
	Backend m_activeBackend = Backend::D3D12;
	Backend* m_requestedBackend = nullptr;
	float m_deltaSeconds = 0.0f;
	float m_cameraYaw = 0.0f;
	float m_cameraPitch = 0.0f;
	float m_cameraMoveSpeed = 5.0f;
	float m_cameraLookSensitivity = 0.0025f;
	POINT m_lastMousePosition{};
	DirectX::XMFLOAT3 m_cameraPosition{0.0f, 1.2f, -5.0f};
	std::chrono::steady_clock::time_point m_startTime{};
	std::chrono::steady_clock::time_point m_lastFrameTime{};
	std::array<bool, 32> m_imguiSrvDescriptors{};
	std::array<FrameResource, MaxFramesInFlight> m_frames;
};
}
