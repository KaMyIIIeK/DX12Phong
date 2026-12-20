#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <string>

class Window;
class Input;
class RenderingSystem;

class App
{
public:
    App();
    ~App();

    bool Initialize(HINSTANCE instance, int showCommand);
    int Run();
    LRESULT HandleWindowMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

private:
    void Update(float dt);
    void UpdateFrameRate(double elapsedSeconds);
    void UpdateCamera(float dt);
    void HandleHotkeys();
    void ApplyCameraPreset(int lab);
    void FocusSelectedMeshlet();
    void UpdateWindowTitle();
    bool SwitchLab(int lab);
    void ShowUtf8Error(const char* title, const std::string& text) const;

    std::unique_ptr<Window> m_window;
    std::unique_ptr<Input> m_input;
    std::unique_ptr<RenderingSystem> m_renderer;

    bool m_exit = false;
    uint64_t m_prevTick = 0;
    double m_secondsPerTick = 0.0;
    double m_fpsElapsedSeconds = 0.0;
    uint32_t m_fpsFrameCount = 0;
    float m_framesPerSecond = 0.0f;
    DirectX::XMFLOAT3 m_camPos{0.f, 0.f, -6.f};
    float m_yaw = 0.f;
    float m_pitch = 0.f;
    float m_moveSpeed = 5.f;
    bool m_mouseLook = false;
    unsigned m_caveEntrance = 0;

    bool m_prev1 = false, m_prev2 = false, m_prev3 = false, m_prev4 = false;
    bool m_extraKeys[28]{};
    bool m_prevF = false, m_prevO = false;
    bool m_rayKeys[6]{}, m_meshKeys[6]{};
};
