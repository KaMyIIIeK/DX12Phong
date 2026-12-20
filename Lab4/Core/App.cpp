#include "App.h"
#include "Window.h"
#include "Input.h"
#include "RenderingSystem.h"
#include "SceneProfiles.h"
#include "RayShadowScene.h"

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

    return SwitchLab(RenderingSystem::Terrain);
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
    if (JustPressed(m_input->IsKeyDown('1'), m_prev1)) SwitchLab(RenderingSystem::Terrain);
    if (JustPressed(m_input->IsKeyDown('2'), m_prev2)) SwitchLab(RenderingSystem::TemporalAA);
    if (JustPressed(m_input->IsKeyDown('3'), m_prev3)) SwitchLab(RenderingSystem::Atmosphere);
    if (JustPressed(m_input->IsKeyDown('4'), m_prev4)) SwitchLab(RenderingSystem::RayShadows);
    if (JustPressed(m_input->IsKeyDown('5'), m_extraKeys[0])) SwitchLab(RenderingSystem::MeshDemoScene);
    if (JustPressed(m_input->IsKeyDown('8'), m_extraKeys[10])) SwitchLab(RenderingSystem::Terrain);
    if (JustPressed(m_input->IsKeyDown('9'), m_extraKeys[11])) SwitchLab(RenderingSystem::TemporalAA);
    if (JustPressed(m_input->IsKeyDown('0'), m_extraKeys[15])) SwitchLab(RenderingSystem::Atmosphere);
    if (JustPressed(m_input->IsKeyDown(VK_F4), m_extraKeys[1])) SwitchLab(RenderingSystem::RayShadows);
    if (JustPressed(m_input->IsKeyDown(VK_F5), m_extraKeys[2])) SwitchLab(RenderingSystem::MeshDemoScene);

    const bool shadowMode = JustPressed(m_input->IsKeyDown('H'), m_rayKeys[0]);
    const bool shadowView = JustPressed(m_input->IsKeyDown('V'), m_rayKeys[1]);
    const bool smallerLight = JustPressed(m_input->IsKeyDown('J'), m_rayKeys[2]);
    const bool largerLight = JustPressed(m_input->IsKeyDown('K'), m_rayKeys[3]);
    const bool filterShadow = JustPressed(m_input->IsKeyDown('F'), m_rayKeys[4]);
    const bool moveBlocker = JustPressed(m_input->IsKeyDown('X'), m_rayKeys[5]);
    if (m_renderer->GetSceneMode() == RenderingSystem::RayShadows)
    {
        auto* demo = m_renderer->RayShadowsDemo();
        if (shadowMode) demo->CycleMode();
        if (shadowView) demo->CycleView();
        if (smallerLight) demo->ChangeRadius(-0.4f);
        if (largerLight) demo->ChangeRadius(0.4f);
        if (filterShadow) demo->ToggleFilter();
        if (moveBlocker) demo->MoveBlocker();
        return;
    }

    const bool geometryMode = JustPressed(m_input->IsKeyDown('Z'), m_meshKeys[0]);
    const bool meshColors = JustPressed(m_input->IsKeyDown('V'), m_meshKeys[1]);
    const bool meshSingle = JustPressed(m_input->IsKeyDown('B'), m_meshKeys[2]);
    const bool previousMeshlet = JustPressed(m_input->IsKeyDown('J'), m_meshKeys[3]);
    const bool nextMeshlet = JustPressed(m_input->IsKeyDown('K'), m_meshKeys[4]);
    const bool rotateMesh = JustPressed(m_input->IsKeyDown('R'), m_meshKeys[5]);
    if (m_renderer->GetSceneMode() == RenderingSystem::MeshDemoScene)
    {
        auto* demo = m_renderer->MeshDemo();
        auto& meshlets = demo->Meshlets();
        if (geometryMode) meshlets.TogglePath();
        if (meshColors) meshlets.ToggleColors();
        if (meshSingle)
        {
            meshlets.ToggleSingle();
            if (meshlets.Single()) FocusSelectedMeshlet();
            else ApplyCameraPreset(RenderingSystem::MeshDemoScene);
        }
        if (meshlets.Single() && (previousMeshlet || nextMeshlet))
        {
            meshlets.Step(nextMeshlet ? 1 : -1);
            FocusSelectedMeshlet();
        }
        if (rotateMesh)
        {
            demo->RotateMeshModel();
            if (meshlets.Single()) FocusSelectedMeshlet();
        }
        return;
    }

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
        if (geometryMode) m_renderer->ToggleTerrainWireframe();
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
        if (JustPressed(m_input->IsKeyDown('V'), m_extraKeys[24])) m_renderer->ToggleMotionVectors();
        if (JustPressed(m_input->IsKeyDown('C'), m_extraKeys[25])) m_renderer->ToggleHistoryClamp();
        if (JustPressed(m_input->IsKeyDown('R'), m_extraKeys[26])) m_renderer->ToggleReprojection();
        if (JustPressed(m_input->IsKeyDown('X'), m_extraKeys[27])) m_renderer->ToggleAnimatedObject();
    }
    else m_extraKeys[14] = m_input->IsKeyDown('Y');

    if (m_renderer->GetSceneMode() == RenderingSystem::Atmosphere)
    {
        if (JustPressed(m_input->IsKeyDown('C'), m_extraKeys[16])) m_renderer->ToggleAtmospherePreset();
        if (JustPressed(m_input->IsKeyDown('V'), m_extraKeys[17])) m_renderer->ToggleAerialPerspective();
        if (JustPressed(m_input->IsKeyDown('J'), m_extraKeys[18])) m_renderer->AdjustAtmosphere(-.2f, 0.f);
        if (JustPressed(m_input->IsKeyDown('K'), m_extraKeys[19])) m_renderer->AdjustAtmosphere(.2f, 0.f);
        if (JustPressed(m_input->IsKeyDown('U'), m_extraKeys[20])) m_renderer->AdjustAtmosphere(0.f, -.2f);
        if (JustPressed(m_input->IsKeyDown('I'), m_extraKeys[21])) m_renderer->AdjustAtmosphere(0.f, .2f);
    }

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
    const auto p = lab == RenderingSystem::MarchingCubes ? scene_profiles::CaveEntrances[m_caveEntrance]
                                                        : scene_profiles::CameraForLab(lab);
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

void App::FocusSelectedMeshlet()
{
    const auto bounds = m_renderer->MeshDemo()->SelectedMeshletWorldBounds();
    m_yaw = 0.60f;
    m_pitch = -0.48f;
    const float distance = std::max(0.18f, bounds.Radius * 3.2f);
    m_camPos = {
        bounds.Center.x - distance * std::sin(m_yaw) * std::cos(m_pitch),
        bounds.Center.y - distance * std::sin(m_pitch),
        bounds.Center.z - distance * std::cos(m_yaw) * std::cos(m_pitch)
    };
    m_moveSpeed = std::max(0.08f, bounds.Radius);
    m_renderer->SetProjectionClipRange(std::max(0.005f, bounds.Radius * 0.015f), 100.f);
}

bool App::SwitchLab(int lab)
{
    std::string error;
    if (!m_renderer->SetSceneMode(lab, &error))
    {
        ShowUtf8Error("Ошибка загрузки лабораторной", error);
        return false;
    }
    if (lab == RenderingSystem::MarchingCubes) m_caveEntrance = 0;
    ApplyCameraPreset(lab);
    if (lab == RenderingSystem::MeshDemoScene && m_renderer->MeshDemo()->Meshlets().Single())
        FocusSelectedMeshlet();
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
            L"ДЗ 1 — текстуры | T: UV-анимация и тайлинг");
        break;

    case RenderingSystem::Lab2:
        swprintf_s(title,
            L"ДЗ 2 — deferred rendering: Sponza и освещение");
        break;

    case RenderingSystem::Lab3:
        swprintf_s(title,
            L"ДЗ 3 — рельеф | N: normal map %s | M: displacement %s",
            m_renderer->NormalEnabled() ? L"ВКЛ" : L"ВЫКЛ",
            m_renderer->DisplacementEnabled() ? L"ВКЛ" : L"ВЫКЛ");
        break;

    case RenderingSystem::Lab4:
        swprintf_s(title,
            L"ДЗ 4 — объекты | F: отсев %s | O: octree %s | видно %u/2500",
            m_renderer->FrustumCullingEnabled() ? L"ВКЛ" : L"ВЫКЛ",
            m_renderer->OctreeCullingEnabled() ? L"ВКЛ" : L"ВЫКЛ",
            m_renderer->ScatterVisibleCount());
        break;
    }

    if (m_renderer->GetSceneMode() == RenderingSystem::Lab5)
        swprintf_s(title, L"ДЗ 5 — тени | H: режим теней %d (0 выкл, 1 PCF, 2 каскады, 3 без PCF)", m_renderer->ShadowMode());
    if (m_renderer->GetSceneMode() == RenderingSystem::Lab6)
        swprintf_s(title, L"ДЗ 6 — частицы | B: опустить клетку");
    if (m_renderer->GetSceneMode() == RenderingSystem::PostFX)
        swprintf_s(title, L"Постобработка | P: эффект %s | G: цвет %s",
            m_renderer->PostProcessModeName(), m_renderer->ColorModeName());
    if (m_renderer->GetSceneMode() == RenderingSystem::Terrain)
        swprintf_s(title, L"Лаба 1 — ландшафт | L: детализация %s | F: отсев %s | V: цвета LOD %s | H: тени %s | Z: сетка %s | тайлов %u",
            m_renderer->TerrainLodEnabled()?L"ВКЛ":L"ВЫКЛ",
            m_renderer->TerrainFrustumCullingEnabled()?L"ВКЛ":L"ВЫКЛ",
            m_renderer->TerrainLodColorsEnabled()?L"ВКЛ":L"ВЫКЛ",
            m_renderer->TerrainShadowsEnabled()?L"ВКЛ":L"ВЫКЛ",
            m_renderer->TerrainWireframeEnabled()?L"ВКЛ":L"ВЫКЛ",
            m_renderer->TerrainVisibleTileCount());
    if (m_renderer->GetSceneMode() == RenderingSystem::TemporalAA)
        swprintf_s(title, L"Лаба 2 — TAA | F6: DLSS %s | Y: TAA %s | V: векторы %s | C: защита истории %s | R: перепроекция %s | X: движение куба | FPS %.1f",
            m_renderer->DlssStatus(),
            m_renderer->TemporalAAEnabled()?L"ВКЛ":L"ВЫКЛ",m_renderer->MotionVectorsVisible()?L"ВКЛ":L"ВЫКЛ",
            m_renderer->HistoryClampEnabled()?L"ВКЛ":L"ВЫКЛ",m_renderer->ReprojectionEnabled()?L"ВКЛ":L"ВЫКЛ",m_framesPerSecond);
    if (m_renderer->GetSceneMode() == RenderingSystem::Atmosphere)
        swprintf_s(title,L"Лаба 3 — атмосфера | ←/→: азимут | ↑/↓: высота %.1f° | C: воздух %s | V: дымка %s | J/K: Рэлея -/+ | U/I: Ми -/+",
            XMConvertToDegrees(m_renderer->SunElevation()),
            m_renderer->DirtyAtmosphere()?L"грязный":L"чистый",m_renderer->AerialPerspectiveEnabled()?L"ВКЛ":L"ВЫКЛ");
    if (m_renderer->GetSceneMode() == RenderingSystem::RayShadows)
    {
        m_window->SetTitle(m_renderer->RayShadowsDemo()->Status().c_str());
        return;
    }
    if (m_renderer->GetSceneMode() == RenderingSystem::MeshDemoScene)
    {
        const auto meshTitle = m_renderer->MeshDemo()->Meshlets().Status() + L" | F7: " + m_renderer->MeshStorageStatus();
        m_window->SetTitle(meshTitle.c_str());
        return;
    }
    if (m_renderer->GetSceneMode() == RenderingSystem::MarchingCubes)
    {
        const auto title = m_renderer->MarchingCubesStatus() + L" | V: вход " +
            std::to_wstring(m_caveEntrance + 1) + L"/" + std::to_wstring(scene_profiles::CaveEntrances.size());
        m_window->SetTitle(title.c_str());
        return;
    }
    m_window->SetTitle(title);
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
    {
        constexpr LPARAM previousKeyStateBit = 1L << 30;
        if (wparam == '6' && m_renderer)
        {
            if ((lparam & previousKeyStateBit) == 0) SwitchLab(RenderingSystem::MarchingCubes);
            return 0;
        }
        if (wparam == 'V' && m_renderer && m_renderer->GetSceneMode() == RenderingSystem::MarchingCubes)
        {
            if ((lparam & previousKeyStateBit) == 0)
            {
                m_caveEntrance = (m_caveEntrance + 1) % static_cast<unsigned>(scene_profiles::CaveEntrances.size());
                ApplyCameraPreset(RenderingSystem::MarchingCubes);
                UpdateWindowTitle();
            }
            return 0;
        }
        if (wparam == VK_F7 && m_renderer && m_renderer->GetSceneMode() == RenderingSystem::MeshDemoScene)
        {
            if ((lparam & previousKeyStateBit) == 0) m_renderer->ToggleMeshStorage();
            return 0;
        }
        if (wparam == VK_F6 && m_renderer && m_renderer->GetSceneMode() == RenderingSystem::TemporalAA)
        {
            if ((lparam & previousKeyStateBit) == 0) m_renderer->ToggleDlss();
            return 0;
        }
        const bool horizontalArrow = wparam == VK_LEFT || wparam == VK_RIGHT;
        const bool verticalArrow = wparam == VK_UP || wparam == VK_DOWN;
        if ((horizontalArrow || verticalArrow) &&
            m_renderer && m_renderer->GetSceneMode() == RenderingSystem::Atmosphere)
        {
            // Consume a key-down even when key-up arrives before the next frame.
            if ((lparam & previousKeyStateBit) == 0)
            {
                constexpr float azimuthStep = .15f;
                constexpr float elevationStep = XMConvertToRadians(4.f);
                if (horizontalArrow)
                    m_renderer->RotateSun(wparam == VK_LEFT ? -azimuthStep : azimuthStep, 0.f);
                else
                    m_renderer->RotateSun(0.f, wparam == VK_UP ? elevationStep : -elevationStep);
            }
            return 0;
        }
    }
        [[fallthrough]];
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
