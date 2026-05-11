#pragma once

#include "rhi/RhiSwapchain.h"
#include "rhi/d3d12/D3D12Device.h"

#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>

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
    void CreateTrianglePipeline();
    void CreateTriangleGeometry();
    void InitializeImGui(HWND windowHandle);
    void RenderImGui();
    void ShutdownImGui();
    void ReleaseFrameResources();
    void MoveToNextFrame();
    void WaitForGpu();
    D3D12_CPU_DESCRIPTOR_HANDLE GetRtvHandle(std::uint32_t index) const;

    Device& m_device;
    bool m_vsync = true;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    UINT m_rtvDescriptorSize = 0;
    UINT m_frameIndex = 0;
    UINT64 m_nextFenceValue = 1;
    HANDLE m_fenceEvent = nullptr;

    Microsoft::WRL::ComPtr<IDXGISwapChain4> m_swapchain;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_commandList;
    Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_triangleRootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_trianglePipelineState;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_triangleVertexBuffer;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_imguiSrvHeap;
    D3D12_VERTEX_BUFFER_VIEW m_triangleVertexBufferView{};
    UINT m_imguiSrvDescriptorSize = 0;
    bool m_imguiInitialized = false;
    bool m_debugUiEnabled = true;
    std::array<bool, 32> m_imguiSrvDescriptors{};
    std::array<FrameResource, MaxFramesInFlight> m_frames;
};
}
