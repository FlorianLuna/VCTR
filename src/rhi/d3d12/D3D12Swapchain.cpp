#include "rhi/d3d12/D3D12Swapchain.h"

#include "assets/GltfLoader.h"
#include "backends/imgui_impl_dx12.h"
#include "backends/imgui_impl_win32.h"
#include "imgui.h"

#include <DirectXMath.h>
#include <d3dcompiler.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <vector>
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

constexpr DXGI_FORMAT BackBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT DepthBufferFormat = DXGI_FORMAT_D32_FLOAT;
constexpr DXGI_FORMAT BaseColorTextureFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
constexpr float Pi = 3.1415926535f;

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

D3D12_HEAP_PROPERTIES DefaultHeapProperties()
{
	D3D12_HEAP_PROPERTIES properties{};
	properties.Type = D3D12_HEAP_TYPE_DEFAULT;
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

D3D12_RESOURCE_DESC DepthResourceDesc(std::uint32_t width, std::uint32_t height)
{
	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	desc.Alignment = 0;
	desc.Width = width;
	desc.Height = height;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.Format = DepthBufferFormat;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
	return desc;
}

D3D12_RESOURCE_DESC Texture2DResourceDesc(std::uint32_t width, std::uint32_t height, DXGI_FORMAT format)
{
	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	desc.Alignment = 0;
	desc.Width = width;
	desc.Height = height;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.Format = format;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	desc.Flags = D3D12_RESOURCE_FLAG_NONE;
	return desc;
}

std::uint64_t AlignConstantBufferSize(std::uint64_t size)
{
	return (size + 255u) & ~255u;
}

bool IsKeyDown(int virtualKey)
{
	return (GetAsyncKeyState(virtualKey) & 0x8000) != 0;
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
		converter->CopyPixels(
			nullptr,
			width * 4u,
			static_cast<UINT>(image.pixels.size()),
			image.pixels.data()),
		"Failed to copy WIC pixels.");

	return image;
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
	, m_activeBackend(desc.activeBackend)
	, m_requestedBackend(desc.requestedBackend)
{
	auto* windowHandle = static_cast<HWND>(desc.nativeWindowHandle);
	if (windowHandle == nullptr)
	{
		throw std::runtime_error("D3D12 swapchain requires a native window handle.");
	}
	m_windowHandle = windowHandle;

	CreateSwapchain(windowHandle);

	D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{};
	rtvHeapDesc.NumDescriptors = MaxFramesInFlight;
	rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
	ThrowIfFailed(
		m_device.GetNative()->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&m_rtvHeap)),
		"Failed to create RTV descriptor heap.");

	m_rtvDescriptorSize = m_device.GetNative()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

	D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc{};
	dsvHeapDesc.NumDescriptors = 1;
	dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
	dsvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
	ThrowIfFailed(
		m_device.GetNative()->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&m_dsvHeap)),
		"Failed to create DSV descriptor heap.");

	m_dsvDescriptorSize = m_device.GetNative()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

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
	CreateSceneSrvHeap();
	CreateTrianglePipeline();
	CreateTriangleGeometry();
	CreateCubeGeometry();
	CreateGltfGeometry();
	CreateConstantBuffer();
	m_startTime = std::chrono::steady_clock::now();
	m_lastFrameTime = m_startTime;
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

	if (m_sceneConstantBuffer != nullptr)
	{
		m_sceneConstantBuffer->Unmap(0, nullptr);
		m_mappedSceneConstants = nullptr;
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
			BackBufferFormat,
			0),
		"Failed to resize swapchain buffers.");

	m_frameIndex = m_swapchain->GetCurrentBackBufferIndex();
	CreateFrameResources();
}

void Swapchain::Render()
{
	UpdateFrameTiming();
	UpdateCamera();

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
	const D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
	constexpr float ClearColor[] = {0.08f, 0.10f, 0.14f, 1.0f};
	m_commandList->ClearRenderTargetView(rtvHandle, ClearColor, 0, nullptr);
	m_commandList->ClearDepthStencilView(dsvHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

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
	m_commandList->OMSetRenderTargets(1, &rtvHandle, FALSE, &dsvHandle);
	DrawSelectedGeometry();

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

	CreateDepthResources();
}

void Swapchain::ReleaseFrameResources()
{
	for (FrameResource& frame : m_frames)
	{
		frame.backBuffer.Reset();
	}

	m_depthBuffer.Reset();
}

void Swapchain::CreateDepthResources()
{
	const D3D12_HEAP_PROPERTIES heapProperties = DefaultHeapProperties();
	const D3D12_RESOURCE_DESC resourceDesc = DepthResourceDesc(m_width, m_height);

	D3D12_CLEAR_VALUE clearValue{};
	clearValue.Format = DepthBufferFormat;
	clearValue.DepthStencil.Depth = 1.0f;
	clearValue.DepthStencil.Stencil = 0;

	ThrowIfFailed(
		m_device.GetNative()->CreateCommittedResource(
			&heapProperties,
			D3D12_HEAP_FLAG_NONE,
			&resourceDesc,
			D3D12_RESOURCE_STATE_DEPTH_WRITE,
			&clearValue,
			IID_PPV_ARGS(&m_depthBuffer)),
		"Failed to create depth buffer.");

	D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
	dsvDesc.Format = DepthBufferFormat;
	dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
	dsvDesc.Flags = D3D12_DSV_FLAG_NONE;
	dsvDesc.Texture2D.MipSlice = 0;

	m_device.GetNative()->CreateDepthStencilView(
		m_depthBuffer.Get(),
		&dsvDesc,
		m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
}

void Swapchain::CreateSceneSrvHeap()
{
	D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
	heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	heapDesc.NumDescriptors = static_cast<UINT>(m_imguiSrvDescriptors.size());
	heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
	ThrowIfFailed(
		m_device.GetNative()->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_imguiSrvHeap)),
		"Failed to create scene SRV descriptor heap.");

	m_imguiSrvDescriptorSize = m_device.GetNative()->GetDescriptorHandleIncrementSize(
		D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
}

void Swapchain::CreateTrianglePipeline()
{
	Microsoft::WRL::ComPtr<ID3DBlob> signature;
	Microsoft::WRL::ComPtr<ID3DBlob> errors;

	D3D12_DESCRIPTOR_RANGE srvRange{};
	srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
	srvRange.NumDescriptors = 1;
	srvRange.BaseShaderRegister = 0;
	srvRange.RegisterSpace = 0;
	srvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

	D3D12_ROOT_PARAMETER rootParameters[2]{};
	rootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
	rootParameters[0].Descriptor.ShaderRegister = 0;
	rootParameters[0].Descriptor.RegisterSpace = 0;
	rootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	rootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	rootParameters[1].DescriptorTable.NumDescriptorRanges = 1;
	rootParameters[1].DescriptorTable.pDescriptorRanges = &srvRange;
	rootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

	D3D12_STATIC_SAMPLER_DESC sampler{};
	sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
	sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	sampler.MipLODBias = 0.0f;
	sampler.MaxAnisotropy = 1;
	sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
	sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
	sampler.MinLOD = 0.0f;
	sampler.MaxLOD = D3D12_FLOAT32_MAX;
	sampler.ShaderRegister = 0;
	sampler.RegisterSpace = 0;
	sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

	D3D12_ROOT_SIGNATURE_DESC rootSignatureDesc{};
	rootSignatureDesc.NumParameters = static_cast<UINT>(std::size(rootParameters));
	rootSignatureDesc.pParameters = rootParameters;
	rootSignatureDesc.NumStaticSamplers = 1;
	rootSignatureDesc.pStaticSamplers = &sampler;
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
		{"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(TriangleVertex, texcoord), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
	};

	D3D12_GRAPHICS_PIPELINE_STATE_DESC pipelineDesc{};
	pipelineDesc.pRootSignature = m_triangleRootSignature.Get();
	pipelineDesc.VS = {vertexShader->GetBufferPointer(), vertexShader->GetBufferSize()};
	pipelineDesc.PS = {pixelShader->GetBufferPointer(), pixelShader->GetBufferSize()};
	pipelineDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
	pipelineDesc.SampleMask = UINT_MAX;
	pipelineDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
	pipelineDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
	pipelineDesc.RasterizerState.FrontCounterClockwise = FALSE;
	pipelineDesc.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
	pipelineDesc.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
	pipelineDesc.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
	pipelineDesc.RasterizerState.DepthClipEnable = TRUE;
	pipelineDesc.RasterizerState.MultisampleEnable = FALSE;
	pipelineDesc.RasterizerState.AntialiasedLineEnable = FALSE;
	pipelineDesc.RasterizerState.ForcedSampleCount = 0;
	pipelineDesc.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
	pipelineDesc.DepthStencilState.DepthEnable = TRUE;
	pipelineDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
	pipelineDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
	pipelineDesc.DepthStencilState.StencilEnable = FALSE;
	pipelineDesc.InputLayout = {inputElements, static_cast<UINT>(std::size(inputElements))};
	pipelineDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	pipelineDesc.NumRenderTargets = 1;
	pipelineDesc.RTVFormats[0] = BackBufferFormat;
	pipelineDesc.DSVFormat = DepthBufferFormat;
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

void Swapchain::CreateCubeGeometry()
{
	constexpr TriangleVertex Vertices[] = {
		{{-0.7f, -0.7f, -0.7f}, {1.0f, 0.2f, 0.2f}},
		{{-0.7f, 0.7f, -0.7f}, {1.0f, 0.8f, 0.2f}},
		{{0.7f, 0.7f, -0.7f}, {0.2f, 1.0f, 0.3f}},
		{{0.7f, -0.7f, -0.7f}, {0.2f, 0.7f, 1.0f}},
		{{-0.7f, -0.7f, 0.7f}, {0.8f, 0.2f, 1.0f}},
		{{-0.7f, 0.7f, 0.7f}, {1.0f, 0.3f, 0.7f}},
		{{0.7f, 0.7f, 0.7f}, {0.4f, 1.0f, 1.0f}},
		{{0.7f, -0.7f, 0.7f}, {0.9f, 0.9f, 0.9f}},
	};

	constexpr std::uint16_t Indices[] = {
		0, 1, 2, 0, 2, 3,
		3, 2, 6, 3, 6, 7,
		7, 6, 5, 7, 5, 4,
		4, 5, 1, 4, 1, 0,
		1, 5, 6, 1, 6, 2,
		4, 0, 3, 4, 3, 7,
	};

	const auto vertexBufferSize = static_cast<std::uint64_t>(sizeof(Vertices));
	const D3D12_HEAP_PROPERTIES heapProperties = UploadHeapProperties();
	const D3D12_RESOURCE_DESC vertexResourceDesc = BufferResourceDesc(vertexBufferSize);

	ThrowIfFailed(
		m_device.GetNative()->CreateCommittedResource(
			&heapProperties,
			D3D12_HEAP_FLAG_NONE,
			&vertexResourceDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(&m_cubeVertexBuffer)),
		"Failed to create cube vertex buffer.");

	void* mappedData = nullptr;
	D3D12_RANGE readRange{0, 0};
	ThrowIfFailed(
		m_cubeVertexBuffer->Map(0, &readRange, &mappedData),
		"Failed to map cube vertex buffer.");
	std::memcpy(mappedData, Vertices, sizeof(Vertices));
	m_cubeVertexBuffer->Unmap(0, nullptr);

	m_cubeVertexBufferView.BufferLocation = m_cubeVertexBuffer->GetGPUVirtualAddress();
	m_cubeVertexBufferView.SizeInBytes = static_cast<UINT>(vertexBufferSize);
	m_cubeVertexBufferView.StrideInBytes = sizeof(TriangleVertex);

	const auto indexBufferSize = static_cast<std::uint64_t>(sizeof(Indices));
	const D3D12_RESOURCE_DESC indexResourceDesc = BufferResourceDesc(indexBufferSize);
	ThrowIfFailed(
		m_device.GetNative()->CreateCommittedResource(
			&heapProperties,
			D3D12_HEAP_FLAG_NONE,
			&indexResourceDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(&m_cubeIndexBuffer)),
		"Failed to create cube index buffer.");

	mappedData = nullptr;
	ThrowIfFailed(
		m_cubeIndexBuffer->Map(0, &readRange, &mappedData),
		"Failed to map cube index buffer.");
	std::memcpy(mappedData, Indices, sizeof(Indices));
	m_cubeIndexBuffer->Unmap(0, nullptr);

	m_cubeIndexBufferView.BufferLocation = m_cubeIndexBuffer->GetGPUVirtualAddress();
	m_cubeIndexBufferView.SizeInBytes = static_cast<UINT>(indexBufferSize);
	m_cubeIndexBufferView.Format = DXGI_FORMAT_R16_UINT;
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

	const auto vertexBufferSize = static_cast<std::uint64_t>(vertices.size() * sizeof(TriangleVertex));
	const D3D12_HEAP_PROPERTIES heapProperties = UploadHeapProperties();
	const D3D12_RESOURCE_DESC vertexResourceDesc = BufferResourceDesc(vertexBufferSize);

	ThrowIfFailed(
		m_device.GetNative()->CreateCommittedResource(
			&heapProperties,
			D3D12_HEAP_FLAG_NONE,
			&vertexResourceDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(&m_gltfVertexBuffer)),
		"Failed to create glTF vertex buffer.");

	void* mappedData = nullptr;
	D3D12_RANGE readRange{0, 0};
	ThrowIfFailed(
		m_gltfVertexBuffer->Map(0, &readRange, &mappedData),
		"Failed to map glTF vertex buffer.");
	std::memcpy(mappedData, vertices.data(), static_cast<std::size_t>(vertexBufferSize));
	m_gltfVertexBuffer->Unmap(0, nullptr);

	m_gltfVertexBufferView.BufferLocation = m_gltfVertexBuffer->GetGPUVirtualAddress();
	m_gltfVertexBufferView.SizeInBytes = static_cast<UINT>(vertexBufferSize);
	m_gltfVertexBufferView.StrideInBytes = sizeof(TriangleVertex);

	const auto indexBufferSize = static_cast<std::uint64_t>(primitive.indices.size() * sizeof(std::uint32_t));
	const D3D12_RESOURCE_DESC indexResourceDesc = BufferResourceDesc(indexBufferSize);
	ThrowIfFailed(
		m_device.GetNative()->CreateCommittedResource(
			&heapProperties,
			D3D12_HEAP_FLAG_NONE,
			&indexResourceDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(&m_gltfIndexBuffer)),
		"Failed to create glTF index buffer.");

	mappedData = nullptr;
	ThrowIfFailed(
		m_gltfIndexBuffer->Map(0, &readRange, &mappedData),
		"Failed to map glTF index buffer.");
	std::memcpy(mappedData, primitive.indices.data(), static_cast<std::size_t>(indexBufferSize));
	m_gltfIndexBuffer->Unmap(0, nullptr);

	m_gltfIndexBufferView.BufferLocation = m_gltfIndexBuffer->GetGPUVirtualAddress();
	m_gltfIndexBufferView.SizeInBytes = static_cast<UINT>(indexBufferSize);
	m_gltfIndexBufferView.Format = DXGI_FORMAT_R32_UINT;
	m_gltfIndexCount = static_cast<UINT>(primitive.indices.size());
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

	const D3D12_HEAP_PROPERTIES defaultHeap = DefaultHeapProperties();
	const D3D12_RESOURCE_DESC textureDesc = Texture2DResourceDesc(image.width, image.height, BaseColorTextureFormat);

	ThrowIfFailed(
		m_device.GetNative()->CreateCommittedResource(
			&defaultHeap,
			D3D12_HEAP_FLAG_NONE,
			&textureDesc,
			D3D12_RESOURCE_STATE_COPY_DEST,
			nullptr,
			IID_PPV_ARGS(&m_gltfBaseColorTexture)),
		"Failed to create glTF base-color texture.");

	D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
	UINT rows = 0;
	UINT64 rowSizeInBytes = 0;
	UINT64 uploadSize = 0;
	m_device.GetNative()->GetCopyableFootprints(
		&textureDesc,
		0,
		1,
		0,
		&layout,
		&rows,
		&rowSizeInBytes,
		&uploadSize);

	const D3D12_HEAP_PROPERTIES uploadHeap = UploadHeapProperties();
	const D3D12_RESOURCE_DESC uploadDesc = BufferResourceDesc(uploadSize);
	ThrowIfFailed(
		m_device.GetNative()->CreateCommittedResource(
			&uploadHeap,
			D3D12_HEAP_FLAG_NONE,
			&uploadDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(&m_gltfBaseColorTextureUpload)),
		"Failed to create glTF texture upload buffer.");

	std::uint8_t* mappedData = nullptr;
	D3D12_RANGE readRange{0, 0};
	ThrowIfFailed(
		m_gltfBaseColorTextureUpload->Map(0, &readRange, reinterpret_cast<void**>(&mappedData)),
		"Failed to map glTF texture upload buffer.");

	const std::uint8_t* source = image.pixels.data();
	const std::uint64_t sourceRowPitch = static_cast<std::uint64_t>(image.width) * 4u;
	for (UINT row = 0; row < rows; ++row)
	{
		std::memcpy(
			mappedData + layout.Offset + static_cast<std::uint64_t>(row) * layout.Footprint.RowPitch,
			source + static_cast<std::uint64_t>(row) * sourceRowPitch,
			static_cast<std::size_t>(sourceRowPitch));
	}
	m_gltfBaseColorTextureUpload->Unmap(0, nullptr);

	ThrowIfFailed(
		m_frames[0].commandAllocator->Reset(),
		"Failed to reset command allocator for glTF texture upload.");
	ThrowIfFailed(
		m_commandList->Reset(m_frames[0].commandAllocator.Get(), nullptr),
		"Failed to reset command list for glTF texture upload.");

	D3D12_TEXTURE_COPY_LOCATION destination{};
	destination.pResource = m_gltfBaseColorTexture.Get();
	destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	destination.SubresourceIndex = 0;

	D3D12_TEXTURE_COPY_LOCATION sourceLocation{};
	sourceLocation.pResource = m_gltfBaseColorTextureUpload.Get();
	sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
	sourceLocation.PlacedFootprint = layout;

	m_commandList->CopyTextureRegion(&destination, 0, 0, 0, &sourceLocation, nullptr);

	auto textureReady = TransitionBarrier(
		m_gltfBaseColorTexture.Get(),
		D3D12_RESOURCE_STATE_COPY_DEST,
		D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_commandList->ResourceBarrier(1, &textureReady);

	ThrowIfFailed(m_commandList->Close(), "Failed to close glTF texture upload command list.");
	ID3D12CommandList* commandLists[] = {m_commandList.Get()};
	m_device.GetD3D12GraphicsQueue().GetNative()->ExecuteCommandLists(1, commandLists);
	WaitForGpu();

	m_gltfBaseColorSrvIndex = AllocateImGuiSrvDescriptor();

	D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
	srvDesc.Format = BaseColorTextureFormat;
	srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srvDesc.Texture2D.MostDetailedMip = 0;
	srvDesc.Texture2D.MipLevels = 1;
	srvDesc.Texture2D.PlaneSlice = 0;
	srvDesc.Texture2D.ResourceMinLODClamp = 0.0f;

	m_device.GetNative()->CreateShaderResourceView(
		m_gltfBaseColorTexture.Get(),
		&srvDesc,
		GetImGuiSrvCpuHandle(m_gltfBaseColorSrvIndex));

	m_hasGltfBaseColorTexture = true;
}

void Swapchain::CreateConstantBuffer()
{
	const D3D12_HEAP_PROPERTIES heapProperties = UploadHeapProperties();
	const D3D12_RESOURCE_DESC resourceDesc = BufferResourceDesc(AlignConstantBufferSize(sizeof(SceneConstants)));

	ThrowIfFailed(
		m_device.GetNative()->CreateCommittedResource(
			&heapProperties,
			D3D12_HEAP_FLAG_NONE,
			&resourceDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(&m_sceneConstantBuffer)),
		"Failed to create scene constant buffer.");

	D3D12_RANGE readRange{0, 0};
	ThrowIfFailed(
		m_sceneConstantBuffer->Map(0, &readRange, &m_mappedSceneConstants),
		"Failed to map scene constant buffer.");
}

void Swapchain::DrawSelectedGeometry()
{
	UpdateSceneConstants();

	m_commandList->SetGraphicsRootSignature(m_triangleRootSignature.Get());
	m_commandList->SetPipelineState(m_trianglePipelineState.Get());
	m_commandList->SetGraphicsRootConstantBufferView(0, m_sceneConstantBuffer->GetGPUVirtualAddress());
	if (m_hasGltfBaseColorTexture)
	{
		ID3D12DescriptorHeap* heaps[] = {m_imguiSrvHeap.Get()};
		m_commandList->SetDescriptorHeaps(1, heaps);
		m_commandList->SetGraphicsRootDescriptorTable(1, GetImGuiSrvGpuHandle(m_gltfBaseColorSrvIndex));
	}
	m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	if (m_selectedGeometry == 1)
	{
		m_commandList->IASetVertexBuffers(0, 1, &m_cubeVertexBufferView);
		m_commandList->IASetIndexBuffer(&m_cubeIndexBufferView);
		m_commandList->DrawIndexedInstanced(36, 1, 0, 0, 0);
		return;
	}

	if (m_selectedGeometry == 2 && m_hasGltfMesh)
	{
		m_commandList->IASetVertexBuffers(0, 1, &m_gltfVertexBufferView);
		m_commandList->IASetIndexBuffer(&m_gltfIndexBufferView);
		m_commandList->DrawIndexedInstanced(m_gltfIndexCount, 1, 0, 0, 0);
		return;
	}

	m_commandList->IASetVertexBuffers(0, 1, &m_triangleVertexBufferView);
	m_commandList->IASetIndexBuffer(nullptr);
	m_commandList->DrawInstanced(3, 1, 0, 0);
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
	const XMMATRIX view = XMMatrixLookToLH(
		cameraPosition,
		cameraForward,
		XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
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

	const XMMATRIX worldViewProjection = XMMatrixTranspose(world * view * projection);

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

void Swapchain::InitializeImGui(HWND windowHandle)
{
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
	ImGui::TextDisabled("Alt+I to show/hide");
	ImGui::Text("Backend: D3D12");
	constexpr const char* ApiItems[] = {"D3D12", "Vulkan"};
	int selectedApi = 0;
	if (m_requestedBackend != nullptr && *m_requestedBackend == Backend::Vulkan)
	{
		selectedApi = 1;
	}

	if (ImGui::Combo("API", &selectedApi, ApiItems, static_cast<int>(std::size(ApiItems))) && m_requestedBackend != nullptr)
	{
		*m_requestedBackend = selectedApi == 0 ? Backend::D3D12 : Backend::Vulkan;
	}

	if (m_requestedBackend != nullptr && *m_requestedBackend != m_activeBackend)
	{
		ImGui::TextDisabled("Switching will recreate the renderer with the selected API.");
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
