#include "App.h"
#include "Window.h"
#include "Input.h"
#include "RenderingSystem.h"
#include "SceneProfiles.h"

#include <algorithm>
#include <cmath>
#include <string>

using namespace DirectX;

namespace
{
    uint64_t Qpc() { LARGE_INTEGER t{}; QueryPerformanceCounter(&t); return static_cast<uint64_t>(t.QuadPart); }
    double Qpf() { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return static_cast<double>(f.QuadPart); }
    bool JustPressed(bool down, bool& previous)
    {
        const bool result = down && !previous;
        previous = down;
        return result;
    }

    std::wstring Utf8Wide(const std::string& s)
    {
        if (s.empty()) return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
        if (n <= 0) return std::wstring(s.begin(), s.end());
        std::wstring w(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
        return w;
    }
}

App::App() = default;
App::~App() = default;

bool App::Initialize(HINSTANCE instance, int showCommand)
{
    m_input = std::make_unique<Input>();
    m_input->Reset();
    m_window = std::make_unique<Window>();
    if (!m_window->Create(this, instance, showCommand, 1280, 720, L"Компьютерная графика — все лабораторные"))
        return false;

    m_secondsPerTick = 1.0 / Qpf();
    m_prevTick = Qpc();

    RECT rc{};
    GetClientRect(m_window->GetHwnd(), &rc);
    m_renderer = std::make_unique<RenderingSystem>();
    if (!m_renderer->Initialize(m_window->GetHwnd(),
        static_cast<uint32_t>(rc.right - rc.left), static_cast<uint32_t>(rc.bottom - rc.top)))
        return false;

    ApplyCameraPreset(RenderingSystem::Lab1);
    UpdateWindowTitle();
    return true;
}

int App::Run()
{
    MSG msg{};
    while (!m_exit)
    {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT) { m_exit = true; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (m_exit) break;

        const uint64_t now = Qpc();
        const double elapsedSeconds = (now - m_prevTick) * m_secondsPerTick;
        m_prevTick = now;
        UpdateFrameRate(elapsedSeconds);
        float dt = static_cast<float>(elapsedSeconds);
        dt = std::min(dt, 0.1f);
        Update(dt);
        if (m_renderer) m_renderer->Draw(dt);
    }
    return static_cast<int>(msg.wParam);
}

void App::UpdateFrameRate(double elapsedSeconds)
{
    m_fpsElapsedSeconds += elapsedSeconds;
    ++m_fpsFrameCount;

    // A half-second window keeps the value readable without making it sluggish.
    if (m_fpsElapsedSeconds >= 0.5)
    {
        m_framesPerSecond = static_cast<float>(
            static_cast<double>(m_fpsFrameCount) / m_fpsElapsedSeconds);
        m_fpsElapsedSeconds = 0.0;
        m_fpsFrameCount = 0;
    }
}

void App::Update(float dt)
{
    if (!m_input || !m_renderer) return;
    if (m_input->IsKeyDown(VK_ESCAPE)) { m_exit = true; return; }
    HandleHotkeys();
    UpdateCamera(dt);
    m_renderer->SetCamera(m_camPos, m_yaw, m_pitch);
    UpdateWindowTitle();
}

void App::HandleHotkeys()
{
    if (JustPressed(m_input->IsKeyDown('1'), m_prev1)) SwitchLab(RenderingSystem::Lab1);
    if (JustPressed(m_input->IsKeyDown('2'), m_prev2)) SwitchLab(RenderingSystem::Lab2);
    if (JustPressed(m_input->IsKeyDown('3'), m_prev3)) SwitchLab(RenderingSystem::Lab3);
    if (JustPressed(m_input->IsKeyDown('4'), m_prev4)) SwitchLab(RenderingSystem::Lab4);

    if (JustPressed(m_input->IsKeyDown('5'), m_extraKeys[0])) SwitchLab(RenderingSystem::Lab5);
    if (JustPressed(m_input->IsKeyDown('6'), m_extraKeys[1])) SwitchLab(RenderingSystem::Lab6);
    if (JustPressed(m_input->IsKeyDown('7'), m_extraKeys[2])) SwitchLab(RenderingSystem::PostFX);
    if (JustPressed(m_input->IsKeyDown('8'), m_extraKeys[10])) SwitchLab(RenderingSystem::Terrain);
    if (JustPressed(m_input->IsKeyDown('9'), m_extraKeys[11])) SwitchLab(RenderingSystem::TemporalAA);
    if (JustPressed(m_input->IsKeyDown('P'), m_extraKeys[3])) m_renderer->CyclePostProcessMode();
    if (JustPressed(m_input->IsKeyDown('G'), m_extraKeys[4])) m_renderer->CycleColorMode();
    if (JustPressed(m_input->IsKeyDown('H'), m_extraKeys[5]))
    {
        if (m_renderer->GetSceneMode() == RenderingSystem::Terrain) m_renderer->ToggleTerrainShadows();
        else m_renderer->CycleShadowMode();
    }
    if (JustPressed(m_input->IsKeyDown('N'), m_extraKeys[6])) m_renderer->ToggleNormalMapping();
    if (JustPressed(m_input->IsKeyDown('M'), m_extraKeys[7])) m_renderer->ToggleDisplacement();
    if (JustPressed(m_input->IsKeyDown('T'), m_extraKeys[8])) m_renderer->ToggleUvEffects();
    if (JustPressed(m_input->IsKeyDown('B'), m_extraKeys[9])) m_renderer->DropCage();
    if (m_renderer->GetSceneMode() == RenderingSystem::Terrain)
    {
        if (JustPressed(m_input->IsKeyDown('L'), m_extraKeys[12])) m_renderer->ToggleTerrainLod();
        if (JustPressed(m_input->IsKeyDown('V'), m_extraKeys[13])) m_renderer->ToggleTerrainLodColors();
    }
    else
    {
        m_extraKeys[12] = m_input->IsKeyDown('L');
        m_extraKeys[13] = m_input->IsKeyDown('V');
    }
    if (m_renderer->GetSceneMode() == RenderingSystem::TemporalAA)
    {
        if (JustPressed(m_input->IsKeyDown('Y'), m_extraKeys[14])) m_renderer->ToggleTemporalAA();
    }
    else m_extraKeys[14] = m_input->IsKeyDown('Y');

    if (m_renderer->GetSceneMode() == RenderingSystem::Lab4 ||
        m_renderer->GetSceneMode() == RenderingSystem::Terrain)
    {
        if (JustPressed(m_input->IsKeyDown('F'), m_prevF))
        {
            if (m_renderer->GetSceneMode() == RenderingSystem::Lab4) m_renderer->ToggleFrustumCulling();
            else m_renderer->ToggleTerrainFrustumCulling();
            UpdateWindowTitle();
        }

        if (m_renderer->GetSceneMode() == RenderingSystem::Lab4 &&
            JustPressed(m_input->IsKeyDown('O'), m_prevO))
        {
            m_renderer->ToggleOctreeCulling();
            UpdateWindowTitle();
        }
        else if (m_renderer->GetSceneMode() != RenderingSystem::Lab4)
            m_prevO = m_input->IsKeyDown('O');
    }
    else
    {
        m_prevF = m_input->IsKeyDown('F');
        m_prevO = m_input->IsKeyDown('O');
    }
}

void App::UpdateCamera(float dt)
{
    HWND hwnd = m_window->GetHwnd();
    if (m_input->IsKeyDown(VK_RBUTTON))
    {
        RECT rc{}; GetClientRect(hwnd, &rc);
        POINT center{(rc.right - rc.left) / 2, (rc.bottom - rc.top) / 2};
        ClientToScreen(hwnd, &center);
        if (!m_mouseLook)
        {
            SetCursorPos(center.x, center.y);
            m_mouseLook = true;
        }
        else
        {
            POINT cur{}; GetCursorPos(&cur);
            m_yaw += static_cast<float>(cur.x - center.x) * 0.0045f;
            m_pitch -= static_cast<float>(cur.y - center.y) * 0.0045f;
            m_pitch = std::clamp(m_pitch, -(XM_PIDIV2 - 0.02f), XM_PIDIV2 - 0.02f);
            SetCursorPos(center.x, center.y);
        }
    }
    else m_mouseLook = false;

    const float speed = m_moveSpeed;
    const XMVECTOR fwd = XMVector3Normalize(XMVectorSet(std::sin(m_yaw), 0.f, std::cos(m_yaw), 0.f));
    const XMVECTOR right = XMVector3Normalize(XMVector3Cross(XMVectorSet(0.f, 1.f, 0.f, 0.f), fwd));
    XMVECTOR move = XMVectorZero();
    if (m_input->IsKeyDown('W')) move = XMVectorAdd(move, fwd);
    if (m_input->IsKeyDown('S')) move = XMVectorSubtract(move, fwd);
    if (m_input->IsKeyDown('A')) move = XMVectorSubtract(move, right);
    if (m_input->IsKeyDown('D')) move = XMVectorAdd(move, right);
    if (m_input->IsKeyDown('E')) move = XMVectorAdd(move, XMVectorSet(0.f, 1.f, 0.f, 0.f));
    if (m_input->IsKeyDown('Q')) move = XMVectorSubtract(move, XMVectorSet(0.f, 1.f, 0.f, 0.f));

    if (XMVectorGetX(XMVector3LengthSq(move)) > 1e-6f)
    {
        XMVECTOR pos = XMLoadFloat3(&m_camPos);
        pos = XMVectorAdd(pos, XMVectorScale(XMVector3Normalize(move), speed * dt));
        XMStoreFloat3(&m_camPos, pos);
    }
}

void App::ApplyCameraPreset(int lab)
{
    const auto p = scene_profiles::CameraForLab(lab);
    m_camPos = p.Position;
    m_yaw = p.Yaw;
    m_pitch = p.Pitch;
    m_moveSpeed = p.MoveSpeed;
    if (m_renderer)
    {
        m_renderer->SetProjectionClipRange(p.NearClip, p.FarClip);
        m_renderer->SetCamera(m_camPos, m_yaw, m_pitch);
    }
}

bool App::SwitchLab(int lab)
{
    std::string error;
    if (!m_renderer->SetSceneMode(lab, &error))
    {
        ShowUtf8Error("Ошибка загрузки лабораторной", error);
        return false;
    }
    ApplyCameraPreset(lab);
    UpdateWindowTitle();
    return true;
}

void App::UpdateWindowTitle()
{
    if (!m_window || !m_renderer) return;

    wchar_t title[512]{};

    switch (m_renderer->GetSceneMode())
    {
    case RenderingSystem::Lab1:
        swprintf_s(title,
            L"ДЗ №1 — OBJ + MTL + texture + UV animation/tiling");
        break;

    case RenderingSystem::Lab2:
        swprintf_s(title,
            L"ДЗ №2 — Deferred Rendering | Sponza | Directional + Point + Spot");
        break;

    case RenderingSystem::Lab3:
        swprintf_s(title,
            L"ДЗ №3 — Normal Map + Displacement + Tessellation by distance");
        break;

    case RenderingSystem::Lab4:
        swprintf_s(title,
            L"ДЗ №4 — 2500 объектов | Frustum %s | Octree %s | Visible %u/2500",
            m_renderer->FrustumCullingEnabled() ? L"ON" : L"OFF",
            m_renderer->OctreeCullingEnabled() ? L"ON" : L"OFF",
            m_renderer->ScatterVisibleCount());
        break;
    }

    if (m_renderer->GetSceneMode() == RenderingSystem::Lab5)
        swprintf_s(title, L"ДЗ 5 — каскадные тени | H: %d (0 off, 1 PCF, 2 cascades, 3 single)", m_renderer->ShadowMode());
    if (m_renderer->GetSceneMode() == RenderingSystem::Lab6)
        swprintf_s(title, L"ДЗ 6 — GPU particles | Append/Consume + CS + GS | B: клетка");
    if (m_renderer->GetSceneMode() == RenderingSystem::PostFX)
        swprintf_s(title, L"HDR, гамма-коррекция и постобработка");
    if (m_renderer->GetSceneMode() == RenderingSystem::Terrain)
        swprintf_s(title, L"Новая лаба 1 — Terrain | LOD %s | Frustum %s | Tiles %u | LOD 0x%X | Colors %s (V) | Shadows %s (H)",
            m_renderer->TerrainLodEnabled()?L"ON":L"OFF",
            m_renderer->TerrainFrustumCullingEnabled()?L"ON":L"OFF",
            m_renderer->TerrainVisibleTileCount(), m_renderer->TerrainLodLevelMask(),
            m_renderer->TerrainLodColorsEnabled()?L"ON":L"OFF",
            m_renderer->TerrainShadowsEnabled()?L"ON":L"OFF");
    if (m_renderer->GetSceneMode() == RenderingSystem::TemporalAA)
        swprintf_s(title, L"Новая лаба 2 — TAA %s | Halton jitter + history reprojection + color clamp | FPS %.1f | Y: toggle",
            m_renderer->TemporalAAEnabled()?L"ON":L"OFF", m_framesPerSecond);
    std::wstring full = title;
    full += L" | 1-9 labs | P: "; full += m_renderer->PostProcessModeName();
    full += L" | G: "; full += m_renderer->ColorModeName();
    if (m_renderer->GetSceneMode() == RenderingSystem::Lab3)
        full += std::wstring(L" | N: ") + (m_renderer->NormalEnabled()?L"ON":L"OFF") + L" | M: " + (m_renderer->DisplacementEnabled()?L"ON":L"OFF");
    m_window->SetTitle(full.c_str());
}

void App::ShowUtf8Error(const char* title, const std::string& text) const
{
    const std::wstring wt = Utf8Wide(title ? title : "Ошибка");
    const std::wstring wm = Utf8Wide(text);
    MessageBoxW(m_window ? m_window->GetHwnd() : nullptr, wm.c_str(), wt.c_str(), MB_OK | MB_ICONERROR);
}

LRESULT App::HandleWindowMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (m_input) m_input->SetKeyDown(wparam, true);
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (m_input) m_input->SetKeyDown(wparam, false);
        return 0;
    case WM_RBUTTONDOWN:
        if (m_input) m_input->SetKeyDown(VK_RBUTTON, true);
        SetCapture(hwnd);
        return 0;
    case WM_RBUTTONUP:
        if (m_input) m_input->SetKeyDown(VK_RBUTTON, false);
        if (GetCapture() == hwnd) ReleaseCapture();
        m_mouseLook = false;
        return 0;
    case WM_CONTEXTMENU:
        // RMB is reserved for camera look; suppress the default context-menu gesture.
        return 0;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lparam) != hwnd)
        {
            if (m_input) m_input->SetKeyDown(VK_RBUTTON, false);
            m_mouseLook = false;
        }
        return 0;
    case WM_KILLFOCUS:
        if (m_input) m_input->Reset();
        if (GetCapture() == hwnd) ReleaseCapture();
        m_mouseLook = false;
        return 0;
    case WM_SIZE:
        if (m_renderer && wparam != SIZE_MINIMIZED)
        {
            const uint32_t w = LOWORD(lparam);
            const uint32_t h = HIWORD(lparam);
            if (w && h) m_renderer->OnResize(w, h);
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        m_exit = true;
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}
