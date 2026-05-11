#pragma once

#include "rhi/RhiDevice.h"

#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <memory>
#include <wrl/client.h>

namespace codex::rhi::d3d12
{
class Swapchain;

class CommandQueue final : public ICommandQueue
{
public:
    CommandQueue(ID3D12Device* device, QueueType type);

    QueueType GetType() const override { return m_type; }
    ID3D12CommandQueue* GetNative() const { return m_queue.Get(); }

private:
    QueueType m_type = QueueType::Graphics;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_queue;
};

class Device final : public IDevice
{
public:
    explicit Device(const DeviceDesc& desc);
    ~Device() override;

    Backend GetBackend() const override { return Backend::D3D12; }
    const AdapterInfo& GetAdapterInfo() const override { return m_adapterInfo; }
    ICommandQueue& GetGraphicsQueue() override { return *m_graphicsQueue; }
    std::unique_ptr<ISwapchain> CreateSwapchain(const SwapchainDesc& desc) override;

    IDXGIFactory6* GetFactory() const { return m_factory.Get(); }
    ID3D12Device* GetNative() const { return m_device.Get(); }
    CommandQueue& GetD3D12GraphicsQueue() const { return *m_graphicsQueue; }

private:
    void CreateFactory(bool enableDebugLayer);
    Microsoft::WRL::ComPtr<IDXGIAdapter1> SelectAdapter() const;
    void CreateDevice(const Microsoft::WRL::ComPtr<IDXGIAdapter1>& adapter);
    void FillAdapterInfo(IDXGIAdapter1* adapter);

    Microsoft::WRL::ComPtr<IDXGIFactory6> m_factory;
    Microsoft::WRL::ComPtr<ID3D12Device> m_device;
    AdapterInfo m_adapterInfo{};
    std::unique_ptr<CommandQueue> m_graphicsQueue;
};
}
