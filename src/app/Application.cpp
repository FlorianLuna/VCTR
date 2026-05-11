#include "app/Application.h"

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
    // Rendering will begin here in the D3D12 milestone.
}

void Application::OnResize(int, int)
{
    // The swapchain will listen to this once the RHI exists.
}
}
