#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <exception>
#include <string>
#include "App.h"

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE hPrevInstance, _In_ PWSTR commandLine, _In_ int nCmdShow)
{
    (void)hPrevInstance;
    (void)commandLine;
    try
    {
        App app;
        if (!app.Initialize(hInstance, nCmdShow))
        {
            MessageBoxW(nullptr, L"Не удалось инициализировать DirectX 12 проект.", L"CG Labs", MB_OK | MB_ICONERROR);
            return -1;
        }
        return app.Run();
    }
    catch (const std::exception& ex)
    {
        const int n = MultiByteToWideChar(CP_UTF8, 0, ex.what(), -1, nullptr, 0);
        std::wstring message(static_cast<size_t>(n > 0 ? n : 1), L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, ex.what(), -1, message.data(), n);
        MessageBoxW(nullptr, message.c_str(), L"CG Labs: исключение", MB_OK | MB_ICONERROR);
        return -2;
    }
}
