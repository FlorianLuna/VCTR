#include "app/Application.h"

#include "backends/imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND handle,
    UINT message,
    WPARAM wParam,
    LPARAM lParam);

namespace codex
{
Application::Application(HINSTANCE instance)
    : m_instance(instance)
{
}

int Application::Run(int showCommand)
{
    m_window.Create({
        .instance = m_instance,
        .title = L"Codex Renderer",
        .width = 1280,
        .height = 720,
        .onResize = [this](int width, int height) { OnResize(width, height); },
    });

    m_window.Show(showCommand);
    m_device = rhi::CreateDevice({
        .backend = rhi::Backend::D3D12,
#if defined(_DEBUG)
        .enableDebugLayer = true,
#else
        .enableDebugLayer = false,
#endif
    });

    m_swapchain = m_device->CreateSwapchain({
        .nativeWindowHandle = m_window.GetHandle(),
        .width = static_cast<std::uint32_t>(m_window.GetWidth()),
        .height = static_cast<std::uint32_t>(m_window.GetHeight()),
        .enableVsync = true,
    });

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
    m_swapchain->Render();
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
