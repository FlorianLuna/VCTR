#include "rhi/d3d12/D3D12Device.h"

#include "rhi/d3d12/D3D12Swapchain.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace codex::rhi::d3d12
{
namespace
{
void ThrowIfFailed(HRESULT result, const char* message)
{
    if (FAILED(result))
    {
        throw std::runtime_error(message);
    }
}

D3D12_COMMAND_LIST_TYPE ToD3D12QueueType(QueueType type)
{
    switch (type)
    {
    case QueueType::Graphics:
        return D3D12_COMMAND_LIST_TYPE_DIRECT;
    case QueueType::Compute:
        return D3D12_COMMAND_LIST_TYPE_COMPUTE;
    case QueueType::Copy:
        return D3D12_COMMAND_LIST_TYPE_COPY;
    }

    return D3D12_COMMAND_LIST_TYPE_DIRECT;
}
}

CommandQueue::CommandQueue(ID3D12Device* device, QueueType type)
    : m_type(type)
{
    D3D12_COMMAND_QUEUE_DESC desc{};
    desc.Type = ToD3D12QueueType(type);
    desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    desc.NodeMask = 0;

    ThrowIfFailed(
        device->CreateCommandQueue(&desc, IID_PPV_ARGS(&m_queue)),
        "Failed to create D3D12 command queue.");
}

Device::Device(const DeviceDesc& desc)
{
    CreateFactory(desc.enableDebugLayer);

    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter = SelectAdapter();
    CreateDevice(adapter);
    FillAdapterInfo(adapter.Get());

    m_graphicsQueue = std::make_unique<CommandQueue>(m_device.Get(), QueueType::Graphics);
}

Device::~Device() = default;

std::unique_ptr<ISwapchain> Device::CreateSwapchain(const SwapchainDesc& desc)
{
    return std::make_unique<Swapchain>(*this, desc);
}

void Device::CreateFactory(bool enableDebugLayer)
{
    UINT factoryFlags = 0;

    if (enableDebugLayer)
    {
        Microsoft::WRL::ComPtr<ID3D12Debug> debugController;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
        {
            debugController->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
        }
    }

    HRESULT result = CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory));
    if (FAILED(result) && factoryFlags != 0)
    {
        factoryFlags = 0;
        result = CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory));
    }

    ThrowIfFailed(result, "Failed to create DXGI factory.");
}

Microsoft::WRL::ComPtr<IDXGIAdapter1> Device::SelectAdapter() const
{
    Microsoft::WRL::ComPtr<IDXGIAdapter1> bestAdapter;
    SIZE_T bestMemory = 0;

    for (UINT index = 0;; ++index)
    {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (m_factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND)
        {
            break;
        }

        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);

        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
        {
            continue;
        }

        if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), nullptr)))
        {
            continue;
        }

        if (bestAdapter == nullptr || desc.DedicatedVideoMemory > bestMemory)
        {
            bestAdapter = adapter;
            bestMemory = desc.DedicatedVideoMemory;
        }
    }

    if (bestAdapter == nullptr)
    {
        ThrowIfFailed(
            m_factory->EnumWarpAdapter(IID_PPV_ARGS(&bestAdapter)),
            "Failed to find a hardware D3D12 adapter or WARP fallback.");
    }

    return bestAdapter;
}

void Device::CreateDevice(const Microsoft::WRL::ComPtr<IDXGIAdapter1>& adapter)
{
    ThrowIfFailed(
        D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&m_device)),
        "Failed to create D3D12 device.");
}

void Device::FillAdapterInfo(IDXGIAdapter1* adapter)
{
    DXGI_ADAPTER_DESC1 desc{};
    adapter->GetDesc1(&desc);

    const int written = std::snprintf(
        m_adapterInfo.name,
        sizeof(m_adapterInfo.name),
        "%ls",
        desc.Description);

    if (written < 0)
    {
        m_adapterInfo.name[0] = '\0';
    }

    m_adapterInfo.dedicatedVideoMemory = static_cast<std::uint64_t>(desc.DedicatedVideoMemory);
}
}
