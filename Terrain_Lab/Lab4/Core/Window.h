#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

class App;

class Window
{
public:
    bool Create(App* app, HINSTANCE instance, int showCommand,
                int clientWidth, int clientHeight, const wchar_t* title);
    HWND GetHwnd() const { return m_hwnd; }
    void SetTitle(const wchar_t* title) const;

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    HWND m_hwnd = nullptr;
};
