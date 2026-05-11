#pragma once

#include <Windows.h>

#include <functional>
#include <string>

namespace codex
{
class Win32Window final
{
public:
    struct CreateInfo
    {
        HINSTANCE instance = nullptr;
        std::wstring title;
        int width = 1280;
        int height = 720;
        std::function<void(int width, int height)> onResize;
    };

    using MessageHandler = std::function<bool(HWND handle, UINT message, WPARAM wParam, LPARAM lParam)>;

    Win32Window() = default;
    ~Win32Window();

    Win32Window(const Win32Window&) = delete;
    Win32Window& operator=(const Win32Window&) = delete;

    void Create(CreateInfo createInfo);
    void Show(int showCommand) const;
    void SetMessageHandler(MessageHandler handler);

    HWND GetHandle() const { return m_handle; }
    int GetWidth() const { return m_width; }
    int GetHeight() const { return m_height; }

private:
    static LRESULT CALLBACK WindowProc(HWND handle, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    HINSTANCE m_instance = nullptr;
    HWND m_handle = nullptr;
    std::wstring m_title;
    int m_width = 0;
    int m_height = 0;
    std::function<void(int width, int height)> m_onResize;
    MessageHandler m_messageHandler;
};
}
