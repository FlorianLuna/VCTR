#include "rhi/d3d12/D3D12Swapchain.h"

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

D3D12_RESOURCE_BARRIER TransitionBarrier(
    ID3D12Resource* resource,
    D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}
}

Swapchain::Swapchain(Device& device, const SwapchainDesc& desc)
    : m_device(device)
    , m_vsync(desc.enableVsync)
    , m_width(desc.width)
    , m_height(desc.height)
{
    auto* windowHandle = static_cast<HWND>(desc.nativeWindowHandle);
    if (windowHandle == nullptr)
    {
        throw std::runtime_error("D3D12 swapchain requires a native window handle.");
    }

    CreateSwapchain(windowHandle);

    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{};
    rtvHeapDesc.NumDescriptors = MaxFramesInFlight;
    rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    ThrowIfFailed(
        m_device.GetNative()->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&m_rtvHeap)),
        "Failed to create RTV descriptor heap.");

    m_rtvDescriptorSize = m_device.GetNative()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    for (FrameResource& frame : m_frames)
    {
        ThrowIfFailed(
            m_device.GetNative()->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(&frame.commandAllocator)),
            "Failed to create D3D12 command allocator.");
    }

    ThrowIfFailed(
        m_device.GetNative()->CreateCommandList(
            0,
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            m_frames[0].commandAllocator.Get(),
            nullptr,
            IID_PPV_ARGS(&m_commandList)),
        "Failed to create D3D12 command list.");

    ThrowIfFailed(m_commandList->Close(), "Failed to close initial D3D12 command list.");

    ThrowIfFailed(
        m_device.GetNative()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)),
        "Failed to create D3D12 fence.");

    m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (m_fenceEvent == nullptr)
    {
        throw std::runtime_error("Failed to create D3D12 fence event.");
    }

    CreateFrameResources();
}

Swapchain::~Swapchain()
{
    WaitForGpu();

    if (m_fenceEvent != nullptr)
    {
        CloseHandle(m_fenceEvent);
        m_fenceEvent = nullptr;
    }
}

void Swapchain::Resize(std::uint32_t width, std::uint32_t height)
{
    if (width == 0 || height == 0 || (width == m_width && height == m_height))
    {
        return;
    }

    WaitForGpu();
    ReleaseFrameResources();

    m_width = width;
    m_height = height;

    ThrowIfFailed(
        m_swapchain->ResizeBuffers(
            MaxFramesInFlight,
            m_width,
            m_height,
            DXGI_FORMAT_R8G8B8A8_UNORM,
            0),
        "Failed to resize swapchain buffers.");

    m_frameIndex = m_swapchain->GetCurrentBackBufferIndex();
    CreateFrameResources();
}

void Swapchain::Render()
{
    FrameResource& frame = m_frames[m_frameIndex];
    ThrowIfFailed(frame.commandAllocator->Reset(), "Failed to reset D3D12 command allocator.");
    ThrowIfFailed(
        m_commandList->Reset(frame.commandAllocator.Get(), nullptr),
        "Failed to reset D3D12 command list.");

    auto toRenderTarget = TransitionBarrier(
        frame.backBuffer.Get(),
        D3D12_RESOURCE_STATE_PRESENT,
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    m_commandList->ResourceBarrier(1, &toRenderTarget);

    const D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = GetRtvHandle(m_frameIndex);
    constexpr float ClearColor[] = {0.08f, 0.10f, 0.14f, 1.0f};
    m_commandList->ClearRenderTargetView(rtvHandle, ClearColor, 0, nullptr);

    auto toPresent = TransitionBarrier(
        frame.backBuffer.Get(),
        D3D12_RESOURCE_STATE_RENDER_TARGET,
        D3D12_RESOURCE_STATE_PRESENT);
    m_commandList->ResourceBarrier(1, &toPresent);

    ThrowIfFailed(m_commandList->Close(), "Failed to close D3D12 command list.");

    ID3D12CommandList* commandLists[] = {m_commandList.Get()};
    m_device.GetD3D12GraphicsQueue().GetNative()->ExecuteCommandLists(1, commandLists);

    ThrowIfFailed(
        m_swapchain->Present(m_vsync ? 1 : 0, 0),
        "Failed to present D3D12 swapchain.");

    MoveToNextFrame();
}

void Swapchain::CreateSwapchain(HWND windowHandle)
{
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = m_width;
    desc.Height = m_height;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = MaxFramesInFlight;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    desc.Flags = 0;

    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapchain;
    ThrowIfFailed(
        m_device.GetFactory()->CreateSwapChainForHwnd(
            m_device.GetD3D12GraphicsQueue().GetNative(),
            windowHandle,
            &desc,
            nullptr,
            nullptr,
            &swapchain),
        "Failed to create D3D12 swapchain.");

    ThrowIfFailed(
        m_device.GetFactory()->MakeWindowAssociation(windowHandle, DXGI_MWA_NO_ALT_ENTER),
        "Failed to configure DXGI window association.");

    ThrowIfFailed(
        swapchain.As(&m_swapchain),
        "Failed to query IDXGISwapChain4.");

    m_frameIndex = m_swapchain->GetCurrentBackBufferIndex();
}

void Swapchain::CreateFrameResources()
{
    for (std::uint32_t index = 0; index < MaxFramesInFlight; ++index)
    {
        ThrowIfFailed(
            m_swapchain->GetBuffer(index, IID_PPV_ARGS(&m_frames[index].backBuffer)),
            "Failed to get swapchain backbuffer.");

        m_device.GetNative()->CreateRenderTargetView(
            m_frames[index].backBuffer.Get(),
            nullptr,
            GetRtvHandle(index));
    }
}

void Swapchain::ReleaseFrameResources()
{
    for (FrameResource& frame : m_frames)
    {
        frame.backBuffer.Reset();
    }
}

void Swapchain::MoveToNextFrame()
{
    FrameResource& currentFrame = m_frames[m_frameIndex];
    const UINT64 fenceValue = m_nextFenceValue++;

    ThrowIfFailed(
        m_device.GetD3D12GraphicsQueue().GetNative()->Signal(m_fence.Get(), fenceValue),
        "Failed to signal D3D12 fence.");

    currentFrame.fenceValue = fenceValue;
    m_frameIndex = m_swapchain->GetCurrentBackBufferIndex();

    FrameResource& nextFrame = m_frames[m_frameIndex];
    if (nextFrame.fenceValue != 0 && m_fence->GetCompletedValue() < nextFrame.fenceValue)
    {
        ThrowIfFailed(
            m_fence->SetEventOnCompletion(nextFrame.fenceValue, m_fenceEvent),
            "Failed to set D3D12 fence completion event.");
        WaitForSingleObject(m_fenceEvent, INFINITE);
    }
}

void Swapchain::WaitForGpu()
{
    if (m_fence == nullptr || m_fenceEvent == nullptr)
    {
        return;
    }

    const UINT64 fenceValue = m_nextFenceValue++;
    ThrowIfFailed(
        m_device.GetD3D12GraphicsQueue().GetNative()->Signal(m_fence.Get(), fenceValue),
        "Failed to signal D3D12 fence.");

    ThrowIfFailed(
        m_fence->SetEventOnCompletion(fenceValue, m_fenceEvent),
        "Failed to set D3D12 fence completion event.");
    WaitForSingleObject(m_fenceEvent, INFINITE);
}

D3D12_CPU_DESCRIPTOR_HANDLE Swapchain::GetRtvHandle(std::uint32_t index) const
{
    D3D12_CPU_DESCRIPTOR_HANDLE handle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<SIZE_T>(index) * m_rtvDescriptorSize;
    return handle;
}
}
