#pragma once

#include "platform/Win32Window.h"
#include "rhi/RhiDevice.h"
#include "rhi/RhiSwapchain.h"

#include <Windows.h>

#include <memory>

namespace codex
{
struct ApplicationOptions
{
	bool enableD3D12DebugLayer = false;
	bool enableVulkanValidationLayer = false;
	rhi::Backend initialBackend = rhi::Backend::D3D12;
};

class Application final
{
public:
	Application(HINSTANCE instance, ApplicationOptions options = {});

	int Run(int showCommand);

private:
	void Tick();
	void CreateRenderer(rhi::Backend backend);
	void OnResize(int width, int height);
	bool HandleWindowMessage(HWND handle, UINT message, WPARAM wParam, LPARAM lParam);

	HINSTANCE m_instance = nullptr;
	Win32Window m_window;
	std::unique_ptr<rhi::IDevice> m_device;
	std::unique_ptr<rhi::ISwapchain> m_swapchain;
	rhi::Backend m_requestedBackend = rhi::Backend::D3D12;
	ApplicationOptions m_options;
	bool m_debugUiEnabled = true;
	bool m_running = false;
};
}
