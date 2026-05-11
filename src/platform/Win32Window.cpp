#include "platform/Win32Window.h"

#include <stdexcept>
#include <utility>

namespace codex
{
namespace
{
constexpr wchar_t WindowClassName[] = L"CodexRendererWindow";

DWORD MakeWindowStyle()
{
    return WS_OVERLAPPEDWINDOW;
}
}

Win32Window::~Win32Window()
{
    if (m_handle != nullptr)
    {
        DestroyWindow(m_handle);
        m_handle = nullptr;
    }
}

void Win32Window::Create(CreateInfo createInfo)
{
    m_instance = createInfo.instance;
    m_title = std::move(createInfo.title);
    m_width = createInfo.width;
    m_height = createInfo.height;
    m_onResize = std::move(createInfo.onResize);

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = &Win32Window::WindowProc;
    windowClass.hInstance = m_instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = WindowClassName;

    if (RegisterClassExW(&windowClass) == 0)
    {
        const DWORD error = GetLastError();
        if (error != ERROR_CLASS_ALREADY_EXISTS)
        {
            throw std::runtime_error("Failed to register Win32 window class.");
        }
    }

    RECT windowRect{0, 0, m_width, m_height};
    AdjustWindowRect(&windowRect, MakeWindowStyle(), FALSE);

    m_handle = CreateWindowExW(
        0,
        WindowClassName,
        m_title.c_str(),
        MakeWindowStyle(),
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        windowRect.right - windowRect.left,
        windowRect.bottom - windowRect.top,
        nullptr,
        nullptr,
        m_instance,
        this);

    if (m_handle == nullptr)
    {
        throw std::runtime_error("Failed to create Win32 window.");
    }
}

void Win32Window::Show(int showCommand) const
{
    ShowWindow(m_handle, showCommand);
    UpdateWindow(m_handle);
}

void Win32Window::SetMessageHandler(MessageHandler handler)
{
    m_messageHandler = std::move(handler);
}

LRESULT CALLBACK Win32Window::WindowProc(HWND handle, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* window = static_cast<Win32Window*>(createStruct->lpCreateParams);
        SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
        window->m_handle = handle;
    }

    auto* window = reinterpret_cast<Win32Window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (window != nullptr)
    {
        return window->HandleMessage(message, wParam, lParam);
    }

    return DefWindowProcW(handle, message, wParam, lParam);
}

LRESULT Win32Window::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    if (m_messageHandler && m_messageHandler(m_handle, message, wParam, lParam))
    {
        return 1;
    }

    switch (message)
    {
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED)
        {
            m_width = LOWORD(lParam);
            m_height = HIWORD(lParam);

            if (m_onResize)
            {
                m_onResize(m_width, m_height);
            }
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(m_handle, message, wParam, lParam);
}
}
