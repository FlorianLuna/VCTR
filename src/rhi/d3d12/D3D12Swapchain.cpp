#include "rhi/d3d12/D3D12Swapchain.h"

#include "backends/imgui_impl_dx12.h"
#include "backends/imgui_impl_win32.h"
#include "imgui.h"

#include <d3dcompiler.h>

#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>

namespace codex::rhi::d3d12
{
namespace
{
struct TriangleVertex
{
    float position[3];
    float color[3];
};

void ThrowIfFailed(HRESULT result, const char* message)
{
    if (FAILED(result))
    {
        throw std::runtime_error(message);
    }
}

void ThrowIfFailed(HRESULT result, const char* message, ID3DBlob* errorBlob)
{
    if (SUCCEEDED(result))
    {
        return;
    }

    if (errorBlob != nullptr && errorBlob->GetBufferSize() > 0)
    {
        const auto* text = static_cast<const char*>(errorBlob->GetBufferPointer());
        throw std::runtime_error(std::string(message) + "\n" + text);
    }

    throw std::runtime_error(message);
}

Microsoft::WRL::ComPtr<ID3DBlob> CompileShader(
    const wchar_t* path,
    const char* entryPoint,
    const char* target)
{
    UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG)
    flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif

    Microsoft::WRL::ComPtr<ID3DBlob> bytecode;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    const HRESULT result = D3DCompileFromFile(
        path,
        nullptr,
        D3D_COMPILE_STANDARD_FILE_INCLUDE,
        entryPoint,
        target,
        flags,
        0,
        &bytecode,
        &errors);

    ThrowIfFailed(result, "Failed to compile shader.", errors.Get());
    return bytecode;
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

D3D12_HEAP_PROPERTIES UploadHeapProperties()
{
    D3D12_HEAP_PROPERTIES properties{};
    properties.Type = D3D12_HEAP_TYPE_UPLOAD;
    properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    properties.CreationNodeMask = 1;
    properties.VisibleNodeMask = 1;
    return properties;
}

D3D12_RESOURCE_DESC BufferResourceDesc(std::uint64_t size)
{
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Alignment = 0;
    desc.Width = size;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;
    return desc;
}

void ImGuiSrvDescriptorAlloc(
    ImGui_ImplDX12_InitInfo* info,
    D3D12_CPU_DESCRIPTOR_HANDLE* outCpuHandle,
    D3D12_GPU_DESCRIPTOR_HANDLE* outGpuHandle)
{
    auto* swapchain = static_cast<Swapchain*>(info->UserData);
    const std::uint32_t index = swapchain->AllocateImGuiSrvDescriptor();
    *outCpuHandle = swapchain->GetImGuiSrvCpuHandle(index);
    *outGpuHandle = swapchain->GetImGuiSrvGpuHandle(index);
}

void ImGuiSrvDescriptorFree(
    ImGui_ImplDX12_InitInfo* info,
    D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle,
    D3D12_GPU_DESCRIPTOR_HANDLE)
{
    auto* swapchain = static_cast<Swapchain*>(info->UserData);
    swapchain->FreeImGuiSrvDescriptor(cpuHandle);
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
    CreateTrianglePipeline();
    CreateTriangleGeometry();
    InitializeImGui(windowHandle);
}

Swapchain::~Swapchain()
{
    WaitForGpu();
    ShutdownImGui();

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

    D3D12_VIEWPORT viewport{};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = static_cast<float>(m_width);
    viewport.Height = static_cast<float>(m_height);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;

    D3D12_RECT scissorRect{};
    scissorRect.left = 0;
    scissorRect.top = 0;
    scissorRect.right = static_cast<LONG>(m_width);
    scissorRect.bottom = static_cast<LONG>(m_height);

    m_commandList->RSSetViewports(1, &viewport);
    m_commandList->RSSetScissorRects(1, &scissorRect);
    m_commandList->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);
    m_commandList->SetGraphicsRootSignature(m_triangleRootSignature.Get());
    m_commandList->SetPipelineState(m_trianglePipelineState.Get());
    m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_commandList->IASetVertexBuffers(0, 1, &m_triangleVertexBufferView);
    m_commandList->DrawInstanced(3, 1, 0, 0);

    RenderImGui();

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

void Swapchain::CreateTrianglePipeline()
{
    Microsoft::WRL::ComPtr<ID3DBlob> signature;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;

    D3D12_ROOT_SIGNATURE_DESC rootSignatureDesc{};
    rootSignatureDesc.NumParameters = 0;
    rootSignatureDesc.pParameters = nullptr;
    rootSignatureDesc.NumStaticSamplers = 0;
    rootSignatureDesc.pStaticSamplers = nullptr;
    rootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ThrowIfFailed(
        D3D12SerializeRootSignature(
            &rootSignatureDesc,
            D3D_ROOT_SIGNATURE_VERSION_1,
            &signature,
            &errors),
        "Failed to serialize D3D12 root signature.",
        errors.Get());

    ThrowIfFailed(
        m_device.GetNative()->CreateRootSignature(
            0,
            signature->GetBufferPointer(),
            signature->GetBufferSize(),
            IID_PPV_ARGS(&m_triangleRootSignature)),
        "Failed to create D3D12 root signature.");

    Microsoft::WRL::ComPtr<ID3DBlob> vertexShader = CompileShader(L"shaders/Triangle.hlsl", "VSMain", "vs_5_0");
    Microsoft::WRL::ComPtr<ID3DBlob> pixelShader = CompileShader(L"shaders/Triangle.hlsl", "PSMain", "ps_5_0");

    D3D12_INPUT_ELEMENT_DESC inputElements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(TriangleVertex, position), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(TriangleVertex, color), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipelineDesc{};
    pipelineDesc.pRootSignature = m_triangleRootSignature.Get();
    pipelineDesc.VS = {vertexShader->GetBufferPointer(), vertexShader->GetBufferSize()};
    pipelineDesc.PS = {pixelShader->GetBufferPointer(), pixelShader->GetBufferSize()};
    pipelineDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pipelineDesc.SampleMask = UINT_MAX;
    pipelineDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pipelineDesc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    pipelineDesc.RasterizerState.FrontCounterClockwise = FALSE;
    pipelineDesc.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
    pipelineDesc.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
    pipelineDesc.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
    pipelineDesc.RasterizerState.DepthClipEnable = TRUE;
    pipelineDesc.RasterizerState.MultisampleEnable = FALSE;
    pipelineDesc.RasterizerState.AntialiasedLineEnable = FALSE;
    pipelineDesc.RasterizerState.ForcedSampleCount = 0;
    pipelineDesc.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
    pipelineDesc.DepthStencilState.DepthEnable = FALSE;
    pipelineDesc.DepthStencilState.StencilEnable = FALSE;
    pipelineDesc.InputLayout = {inputElements, static_cast<UINT>(std::size(inputElements))};
    pipelineDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipelineDesc.NumRenderTargets = 1;
    pipelineDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pipelineDesc.SampleDesc.Count = 1;
    pipelineDesc.SampleDesc.Quality = 0;

    ThrowIfFailed(
        m_device.GetNative()->CreateGraphicsPipelineState(
            &pipelineDesc,
            IID_PPV_ARGS(&m_trianglePipelineState)),
        "Failed to create D3D12 graphics pipeline state.");
}

void Swapchain::CreateTriangleGeometry()
{
    constexpr TriangleVertex Vertices[] = {
        {{0.0f, 0.55f, 0.0f}, {1.0f, 0.20f, 0.20f}},
        {{0.55f, -0.45f, 0.0f}, {0.20f, 1.0f, 0.35f}},
        {{-0.55f, -0.45f, 0.0f}, {0.25f, 0.45f, 1.0f}},
    };

    const auto vertexBufferSize = static_cast<std::uint64_t>(sizeof(Vertices));
    const D3D12_HEAP_PROPERTIES heapProperties = UploadHeapProperties();
    const D3D12_RESOURCE_DESC resourceDesc = BufferResourceDesc(vertexBufferSize);

    ThrowIfFailed(
        m_device.GetNative()->CreateCommittedResource(
            &heapProperties,
            D3D12_HEAP_FLAG_NONE,
            &resourceDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ,
            nullptr,
            IID_PPV_ARGS(&m_triangleVertexBuffer)),
        "Failed to create triangle vertex buffer.");

    void* mappedData = nullptr;
    D3D12_RANGE readRange{0, 0};
    ThrowIfFailed(
        m_triangleVertexBuffer->Map(0, &readRange, &mappedData),
        "Failed to map triangle vertex buffer.");
    std::memcpy(mappedData, Vertices, sizeof(Vertices));
    m_triangleVertexBuffer->Unmap(0, nullptr);

    m_triangleVertexBufferView.BufferLocation = m_triangleVertexBuffer->GetGPUVirtualAddress();
    m_triangleVertexBufferView.SizeInBytes = static_cast<UINT>(vertexBufferSize);
    m_triangleVertexBufferView.StrideInBytes = sizeof(TriangleVertex);
}

void Swapchain::InitializeImGui(HWND windowHandle)
{
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.NumDescriptors = static_cast<UINT>(m_imguiSrvDescriptors.size());
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ThrowIfFailed(
        m_device.GetNative()->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_imguiSrvHeap)),
        "Failed to create ImGui SRV descriptor heap.");

    m_imguiSrvDescriptorSize = m_device.GetNative()->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImGui::StyleColorsDark();

    if (!ImGui_ImplWin32_Init(windowHandle))
    {
        throw std::runtime_error("Failed to initialize ImGui Win32 backend.");
    }

    ImGui_ImplDX12_InitInfo initInfo{};
    initInfo.Device = m_device.GetNative();
    initInfo.CommandQueue = m_device.GetD3D12GraphicsQueue().GetNative();
    initInfo.NumFramesInFlight = MaxFramesInFlight;
    initInfo.RTVFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    initInfo.DSVFormat = DXGI_FORMAT_UNKNOWN;
    initInfo.UserData = this;
    initInfo.SrvDescriptorHeap = m_imguiSrvHeap.Get();
    initInfo.SrvDescriptorAllocFn = ImGuiSrvDescriptorAlloc;
    initInfo.SrvDescriptorFreeFn = ImGuiSrvDescriptorFree;

    if (!ImGui_ImplDX12_Init(&initInfo))
    {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        throw std::runtime_error("Failed to initialize ImGui D3D12 backend.");
    }

    m_imguiInitialized = true;
}

void Swapchain::RenderImGui()
{
    if (!m_imguiInitialized || !m_debugUiEnabled)
    {
        return;
    }

    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    ImGui::Begin("Renderer");
    ImGui::Text("Backend: D3D12");
    ImGui::Text("Resolution: %u x %u", m_width, m_height);
    ImGui::Text("Frame time: %.3f ms", 1000.0f / ImGui::GetIO().Framerate);
    ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);
    ImGui::End();

    ImGui::Render();

    ID3D12DescriptorHeap* heaps[] = {m_imguiSrvHeap.Get()};
    m_commandList->SetDescriptorHeaps(1, heaps);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), m_commandList.Get());
}

void Swapchain::ShutdownImGui()
{
    if (!m_imguiInitialized)
    {
        return;
    }

    ImGui_ImplDX12_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    m_imguiInitialized = false;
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

D3D12_CPU_DESCRIPTOR_HANDLE Swapchain::GetImGuiSrvCpuHandle(std::uint32_t index) const
{
    D3D12_CPU_DESCRIPTOR_HANDLE handle = m_imguiSrvHeap->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<SIZE_T>(index) * m_imguiSrvDescriptorSize;
    return handle;
}

D3D12_GPU_DESCRIPTOR_HANDLE Swapchain::GetImGuiSrvGpuHandle(std::uint32_t index) const
{
    D3D12_GPU_DESCRIPTOR_HANDLE handle = m_imguiSrvHeap->GetGPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<UINT64>(index) * m_imguiSrvDescriptorSize;
    return handle;
}

std::uint32_t Swapchain::AllocateImGuiSrvDescriptor()
{
    for (std::uint32_t index = 0; index < m_imguiSrvDescriptors.size(); ++index)
    {
        if (!m_imguiSrvDescriptors[index])
        {
            m_imguiSrvDescriptors[index] = true;
            return index;
        }
    }

    throw std::runtime_error("ImGui SRV descriptor heap is full.");
}

void Swapchain::FreeImGuiSrvDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle)
{
    const D3D12_CPU_DESCRIPTOR_HANDLE start = m_imguiSrvHeap->GetCPUDescriptorHandleForHeapStart();
    if (cpuHandle.ptr < start.ptr)
    {
        return;
    }

    const auto offset = static_cast<std::uint64_t>(cpuHandle.ptr - start.ptr);
    if ((offset % m_imguiSrvDescriptorSize) != 0)
    {
        return;
    }

    const auto index = static_cast<std::uint32_t>(offset / m_imguiSrvDescriptorSize);
    if (index < m_imguiSrvDescriptors.size())
    {
        m_imguiSrvDescriptors[index] = false;
    }
}
}
