#include "app/Application.h"

#include "backends/imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
	HWND handle,
	UINT message,
	WPARAM wParam,
	LPARAM lParam);

namespace codex
{
Application::Application(HINSTANCE instance, ApplicationOptions options)
	: m_instance(instance)
	, m_options(options)
{
	m_requestedBackend = m_options.initialBackend;
}

int Application::Run(int showCommand)
{
	m_window.Create({
		.instance = m_instance,
		.title = L"VCTR",
		.width = 1280,
		.height = 720,
		.onResize = [this](int width, int height) { OnResize(width, height); },
	});

	m_window.Show(showCommand);
	CreateRenderer(m_requestedBackend);

	m_window.SetMessageHandler(
		[this](HWND handle, UINT message, WPARAM wParam, LPARAM lParam)
		{
			return HandleWindowMessage(handle, message, wParam, lParam);
		});

	m_running = true;

	MSG message{};
	while (m_running)
	{
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		{
			if (message.message == WM_QUIT)
			{
				m_running = false;
				break;
			}

			TranslateMessage(&message);
			DispatchMessageW(&message);
		}

		if (m_running)
		{
			Tick();
		}
	}

	return static_cast<int>(message.wParam);
}

void Application::Tick()
{
	if (m_device && m_requestedBackend != m_device->GetBackend())
	{
		CreateRenderer(m_requestedBackend);
	}

	m_swapchain->Render();
}

void Application::CreateRenderer(rhi::Backend backend)
{
	m_swapchain.reset();
	m_device.reset();

	m_device = rhi::CreateDevice({
		.backend = backend,
		.enableDebugLayer = backend == rhi::Backend::D3D12 && m_options.enableD3D12DebugLayer,
		.enableValidationLayer = backend == rhi::Backend::Vulkan && m_options.enableVulkanValidationLayer,
	});

	m_swapchain = m_device->CreateSwapchain({
		.nativeWindowHandle = m_window.GetHandle(),
		.width = static_cast<std::uint32_t>(m_window.GetWidth()),
		.height = static_cast<std::uint32_t>(m_window.GetHeight()),
		.enableVsync = true,
		.activeBackend = m_device->GetBackend(),
		.requestedBackend = &m_requestedBackend,
	});
	m_swapchain->SetDebugUiEnabled(m_debugUiEnabled);
}

void Application::OnResize(int width, int height)
{
	if (m_swapchain)
	{
		m_swapchain->Resize(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
	}
}

bool Application::HandleWindowMessage(HWND handle, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (message == WM_SYSKEYDOWN && wParam == 'I')
	{
		const bool wasKeyDown = (lParam & (1 << 30)) != 0;
		if (!wasKeyDown)
		{
			m_debugUiEnabled = !m_debugUiEnabled;
			if (m_swapchain)
			{
				m_swapchain->SetDebugUiEnabled(m_debugUiEnabled);
			}
		}

		return true;
	}

	if (m_debugUiEnabled)
	{
		return ImGui_ImplWin32_WndProcHandler(handle, message, wParam, lParam) != 0;
	}

	return false;
}
}
