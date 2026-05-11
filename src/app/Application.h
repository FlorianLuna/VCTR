#pragma once

#include "platform/Win32Window.h"
#include "rhi/RhiDevice.h"
#include "rhi/RhiSwapchain.h"

#include <Windows.h>

#include <memory>

namespace codex
{
class Application final
{
public:
    explicit Application(HINSTANCE instance);

    int Run(int showCommand);

private:
    void Tick();
    void OnResize(int width, int height);
    bool HandleWindowMessage(HWND handle, UINT message, WPARAM wParam, LPARAM lParam);

    HINSTANCE m_instance = nullptr;
    Win32Window m_window;
    std::unique_ptr<rhi::IDevice> m_device;
    std::unique_ptr<rhi::ISwapchain> m_swapchain;
    bool m_debugUiEnabled = true;
    bool m_running = false;
};
}
