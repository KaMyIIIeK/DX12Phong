#include "RenderingSystem.h"
#include "DeferredScene.h"
#include "ScatterScene.h"
#include "ParticleScene.h"
#include "SceneRenderTarget.h"
#include "TerrainScene.h"
#include "TemporalAAPass.h"
#include "SceneProfiles.h"
#include "Dx12Helpers.h"
#include "AssetPath.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
    constexpr D3D_FEATURE_LEVEL MinFeatureLevel = D3D_FEATURE_LEVEL_12_0;

    bool IsHardwareAdapter(IDXGIAdapter1* adapter)
    {
        DXGI_ADAPTER_DESC1 d{};
        return SUCCEEDED(adapter->GetDesc1(&d)) && (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0;
    }

    bool SupportsD3D12(IDXGIAdapter1* adapter)
    {
        return SUCCEEDED(D3D12CreateDevice(adapter, MinFeatureLevel, __uuidof(ID3D12Device), nullptr));
    }

    ComPtr<IDXGIAdapter1> PickAdapter(IDXGIFactory4* factory)
    {
        ComPtr<IDXGIFactory6> f6;
        if (SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&f6))))
        {
            for (UINT i = 0;; ++i)
            {
                ComPtr<IDXGIAdapter1> a;
                HRESULT hr = f6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&a));
                if (hr == DXGI_ERROR_NOT_FOUND) break;
                if (SUCCEEDED(hr) && IsHardwareAdapter(a.Get()) && SupportsD3D12(a.Get())) return a;
            }
        }
        for (UINT i = 0;; ++i)
        {
            ComPtr<IDXGIAdapter1> a;
            HRESULT hr = factory->EnumAdapters1(i, a.GetAddressOf());
            if (hr == DXGI_ERROR_NOT_FOUND) break;
            if (SUCCEEDED(hr) && IsHardwareAdapter(a.Get()) && SupportsD3D12(a.Get())) return a;
        }
        return {};
    }

    bool InitDeferred(ID3D12Device* d, ID3D12CommandQueue* q, DXGI_FORMAT fmt,
                      uint32_t w, uint32_t h, std::unique_ptr<DeferredScene>& scene,
                      const DeferredScene::SceneOptions& options)
    {
        scene = std::make_unique<DeferredScene>();
        if (!scene->Initialize(d, q, fmt, w, h, options))
        {
            scene.reset();
            return false;
        }
        return true;
    }

    float Halton(uint32_t index, uint32_t base)
    {
        float result = 0.f, fraction = 1.f;
        while (index > 0)
        {
            fraction /= static_cast<float>(base);
            result += fraction * static_cast<float>(index % base);
            index /= base;
        }
        return result;
    }
}

RenderingSystem::RenderingSystem() = default;
RenderingSystem::~RenderingSystem()
{
    Shutdown();
}

bool RenderingSystem::Initialize(HWND hwnd, uint32_t width, uint32_t height)
{
    m_hwnd = hwnd;
    m_width = std::max(1u, width);
    m_height = std::max(1u, height);

#if defined(_DEBUG)
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
#endif

    dx12::ThrowIfFailed(CreateDXGIFactory1(IID_PPV_ARGS(&m_factory)), "CreateDXGIFactory1");
    if (!CreateDevice() || !CreateSwapChain() || !CreateBackBufferRTVs()) return false;

    dx12::ThrowIfFailed(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)), "CreateFence");
    m_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (!m_fenceEvent) throw std::runtime_error("CreateEvent failed");

    m_viewport = {0.f, 0.f, static_cast<float>(m_width), static_cast<float>(m_height), 0.f, 1.f};
    m_scissor = {0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height)};
    SetCamera({0.f, 0.f, -6.f}, 0.f, 0.f);
    UpdateProjectionMatrix();

    m_sceneColor = std::make_unique<SceneRenderTarget>();
    if (!m_sceneColor->Initialize(m_device.Get(), m_width, m_height, SceneColorFormat)) return false;
    m_postProcess = std::make_unique<PostProcessPass>();
    if (!m_postProcess->Initialize(m_device.Get(), BackBufferFormat, m_width, m_height)) return false;

    if (!InitDeferred(m_device.Get(), m_cmdQueue.Get(), SceneColorFormat, m_width, m_height, m_lab1, scene_profiles::Lab1()))
        return false;
    m_sceneMode = Lab1;
    SyncDeferredSceneCameras();
    m_initialized = true;
    return true;
}

void RenderingSystem::Shutdown()
{
    if (!m_device && !m_factory) return;
    if (m_initialized && m_cmdQueue && m_fence) FlushGpu();

    if (m_lab1) { m_lab1->Shutdown(); m_lab1.reset(); }
    if (m_lab2) { m_lab2->Shutdown(); m_lab2.reset(); }
    if (m_lab3) { m_lab3->Shutdown(); m_lab3.reset(); }
    if (m_lab4) { m_lab4->Shutdown(); m_lab4.reset(); }

    if (m_lab5) { m_lab5->Shutdown(); m_lab5.reset(); }
    if (m_lab6) { m_lab6->Shutdown(); m_lab6.reset(); }
    if (m_terrain) { m_terrain->Shutdown(); m_terrain.reset(); }
    if (m_temporalAA) { m_temporalAA->Shutdown(); m_temporalAA.reset(); }
    if (m_postProcess) { m_postProcess->Shutdown(); m_postProcess.reset(); }
    if (m_sceneColor) { m_sceneColor->Shutdown(); m_sceneColor.reset(); }
    for (auto& b : m_backBuffers) b.Reset();
    m_rtvHeap.Reset();
    m_swapChain.Reset();
    m_cmdList.Reset();
    m_cmdAlloc.Reset();
    m_cmdQueue.Reset();
    m_fence.Reset();
    m_device.Reset();
    m_factory.Reset();

    if (m_fenceEvent) { CloseHandle(m_fenceEvent); m_fenceEvent = nullptr; }
    m_initialized = false;
}

void RenderingSystem::Draw(float dt)
{
    if (!m_initialized || !m_width || !m_height) return;
    XMFLOAT4X4 renderProj = m_proj;
    XMFLOAT2 jitterPixels{0.f, 0.f};
    if (m_sceneMode == TemporalAA && m_taaEnabled)
    {
        const uint32_t sample = (m_taaJitterIndex++ % 8u) + 1u;
        jitterPixels = {Halton(sample, 2u) - .5f, Halton(sample, 3u) - .5f};
        renderProj._31 += jitterPixels.x * 2.f / static_cast<float>(m_width);
        renderProj._32 -= jitterPixels.y * 2.f / static_cast<float>(m_height);
    }
    BeginFrame();
    m_sceneColor->TransitionToRenderTarget(m_cmdList.Get());
    const auto rtv = m_sceneColor->GetRtv();

    if (m_sceneMode == Terrain || m_sceneMode == Atmosphere)
    {
        m_terrain->SetAtmosphereMode(m_sceneMode == Atmosphere);
        m_terrain->RecordCommands(m_cmdList.Get(), m_view, renderProj, m_eye, rtv, m_viewport, m_scissor);
    }
    else if (m_sceneMode == Lab6)
    {
        m_lab6->RecordCommands(m_cmdList.Get(), m_view, m_proj, rtv, m_viewport, m_scissor, dt);
    }
    else if (m_sceneMode == Lab4)
    {
        m_lab4->RecordCommands(m_cmdList.Get(), m_view, m_proj, m_eye, rtv, m_viewport, m_scissor);
    }
    else
    {
        DeferredScene* scene = nullptr;
        if (m_sceneMode == Lab1) scene = m_lab1.get();
        else if (m_sceneMode == Lab2) scene = m_lab2.get();
        else if (m_sceneMode == Lab3) scene = m_lab3.get();
        else if (m_sceneMode == Lab5 || m_sceneMode == PostFX || m_sceneMode == TemporalAA) scene = m_lab5.get();

        if (scene)
        {
            scene->SetTemporalMode(m_sceneMode == TemporalAA);
            scene->SetUnjitteredProjection(m_proj);
            scene->SetCamera(m_view, renderProj, m_eye);
            scene->RecordCommands(m_cmdList.Get(), rtv, m_viewport, m_scissor, dt);
        }
        else
        {
            const float clear[4] = {0.08f, 0.02f, 0.02f, 1.f};
            m_cmdList->OMSetRenderTargets(1, &rtv, TRUE, nullptr);
            m_cmdList->ClearRenderTargetView(rtv, clear, 0, nullptr);
        }
    }

    m_sceneColor->TransitionToPixelShaderResource(m_cmdList.Get());
    SceneRenderTarget* displayTarget = m_sceneColor.get();
    if (m_sceneMode == TemporalAA && m_temporalAA && m_lab5)
    {
        m_lab5->PrepareDepthForSampling(m_cmdList.Get());
        displayTarget = m_temporalAA->RecordCommands(m_cmdList.Get(), m_sceneColor->GetResource(),
            m_lab5->GetDepthResource(), m_lab5->GetVelocityResource(),
            jitterPixels, m_viewport, m_scissor, m_taaEnabled, m_showMotion, m_clampHistory, m_reproject);
    }
    m_postProcess->RecordCommands(m_cmdList.Get(), CurrentBackBufferRTV(), m_viewport, m_scissor,
        displayTarget->GetSrvHeap(), displayTarget->GetSrv(), {m_effect, m_color});
    EndFrame();
}

void RenderingSystem::OnResize(uint32_t width, uint32_t height)
{
    if (!m_initialized || !width || !height) return;
    FlushGpu();
    m_width = width; m_height = height;

    for (auto& b : m_backBuffers) b.Reset();
    DXGI_SWAP_CHAIN_DESC desc{};
    dx12::ThrowIfFailed(m_swapChain->GetDesc(&desc), "Get swap chain desc");
    dx12::ThrowIfFailed(m_swapChain->ResizeBuffers(BufferCount, width, height, BackBufferFormat, desc.Flags), "ResizeBuffers");
    CreateBackBufferRTVs();

    m_viewport = {0.f, 0.f, static_cast<float>(width), static_cast<float>(height), 0.f, 1.f};
    m_scissor = {0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    UpdateProjectionMatrix();
    if (m_lab1) m_lab1->OnResize(m_device.Get(), width, height);
    if (m_lab2) m_lab2->OnResize(m_device.Get(), width, height);
    if (m_lab3) m_lab3->OnResize(m_device.Get(), width, height);
    if (m_lab4) m_lab4->OnResize(m_device.Get(), width, height);
    if (m_lab5) m_lab5->OnResize(m_device.Get(), width, height);
    if (m_lab6) m_lab6->OnResize(m_device.Get(), width, height);
    if (m_terrain) m_terrain->OnResize(m_device.Get(), width, height);
    if (m_temporalAA) m_temporalAA->OnResize(m_device.Get(), width, height);
    m_sceneColor->Resize(m_device.Get(), width, height);
    m_postProcess->OnResize(width, height);
}

void RenderingSystem::SetCamera(const XMFLOAT3& eye, float yaw, float pitch)
{
    const XMFLOAT3 oldEye=m_eye;
    const XMFLOAT4X4 oldView=m_view;
    m_eye = eye;
    const float sy = std::sin(yaw), cy = std::cos(yaw);
    const float sp = std::sin(pitch), cp = std::cos(pitch);
    const XMVECTOR forward = XMVector3Normalize(XMVectorSet(sy * cp, sp, cy * cp, 0.f));
    XMStoreFloat4x4(&m_view, XMMatrixLookToLH(XMLoadFloat3(&eye), forward, XMVectorSet(0.f, 1.f, 0.f, 0.f)));
    const float dx=eye.x-oldEye.x,dy=eye.y-oldEye.y,dz=eye.z-oldEye.z;
    const float directionDot=oldView._13*m_view._13+oldView._23*m_view._23+oldView._33*m_view._33;
    if (m_temporalAA && m_sceneMode==TemporalAA && (dx*dx+dy*dy+dz*dz>9.f || directionDot<.8f))
        m_temporalAA->ResetHistory();
    SyncDeferredSceneCameras();
}

void RenderingSystem::SetProjectionClipRange(float nearClip, float farClip)
{
    if (nearClip <= 0.f || farClip <= nearClip) return;
    m_nearClip = nearClip; m_farClip = farClip;
    UpdateProjectionMatrix();
    SyncDeferredSceneCameras();
}

bool RenderingSystem::SetSceneMode(int mode, std::string* error)
{
    mode = std::clamp(mode, 0, SceneModeCount - 1);
    if (mode == Lab2 && !EnsureLab2(error)) return false;
    if (mode == Lab3 && !EnsureLab3(error)) return false;
    if (mode == Lab4 && !EnsureLab4(error)) return false;
    if (mode >= Lab5 && !EnsureExtra(mode, error)) return false;
    if (m_temporalAA && mode != m_sceneMode) m_temporalAA->ResetHistory();
    m_sceneMode = mode;
    if (mode == TemporalAA) m_taaJitterIndex = 0;
    SyncDeferredSceneCameras();
    return true;
}

bool RenderingSystem::EnsureLab2(std::string* error)
{
    if (m_lab2) return true;
    if (m_hwnd)
    {
        SetWindowTextW(m_hwnd, L"ДЗ №2 — загрузка Sponza… Первый запуск создаёт быстрый mesh-cache");
        SetCursor(LoadCursor(nullptr, IDC_WAIT));
        UpdateWindow(m_hwnd);
    }
    try
    {
        if (!InitDeferred(m_device.Get(), m_cmdQueue.Get(), SceneColorFormat, m_width, m_height,
                          m_lab2, scene_profiles::Lab2Sponza()))
        {
            if (error) *error = "Не удалось загрузить Sponza.obj / Sponza.mtl.";
            SetCursor(LoadCursor(nullptr, IDC_ARROW));
            return false;
        }
        m_lab2->SetCamera(m_view, m_proj, m_eye);
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
        return true;
    }
    catch (const std::exception& ex)
    {
        if (error) *error = ex.what();
        if (m_lab2) { m_lab2->Shutdown(); m_lab2.reset(); }
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
        return false;
    }
}

bool RenderingSystem::EnsureLab3(std::string* error)
{
    if (m_lab3) return true;
    try
    {
        auto options = scene_profiles::Lab3Tessellation();
        const std::string mesh = asset::ResolveAny({
            "CavePlatform1_Obj.obj",
            "CavePlatform1_Obj(1).obj",
            "Models/Lab3/CavePlatform1_Obj.obj"
        });
        if (mesh.empty() || mesh == "CavePlatform1_Obj.obj")
        {
            if (error) *error = "Не найдена модель CavePlatform1_Obj.obj в папке Models/Lab3.";
            return false;
        }
        options.MeshPath = mesh;
        if (!InitDeferred(m_device.Get(), m_cmdQueue.Get(), SceneColorFormat, m_width, m_height, m_lab3, options))
        {
            if (error) *error = "Не удалось инициализировать ДЗ №3 (CavePlatform1).";
            return false;
        }
        m_lab3->SetCamera(m_view, m_proj, m_eye);
        m_lab3->SetRenderMode((m_normalEnabled?1:0)|(m_displacementEnabled?2:0));
        return true;
    }
    catch (const std::exception& ex)
    {
        if (error) *error = ex.what();
        if (m_lab3) { m_lab3->Shutdown(); m_lab3.reset(); }
        return false;
    }
}

bool RenderingSystem::EnsureLab4(std::string* error)
{
    if (m_lab4) return true;
    const std::string mesh = asset::ResolveAny({
        "Cottage_FREE.obj",
        "Cottage_FREE(1).obj",
        "Models/Lab4/Cottage_FREE.obj"
    });
    if (mesh.empty() || mesh == "Cottage_FREE.obj")
    {
        if (error) *error = "Не найдена модель Cottage_FREE.obj в папке Models/Lab4.";
        return false;
    }
    try
    {
        m_lab4 = std::make_unique<ScatterScene>();
        if (!m_lab4->Initialize(m_device.Get(), m_cmdQueue.Get(), SceneColorFormat, m_width, m_height, mesh))
        {
            if (error) *error = "Не удалось инициализировать ДЗ №4 (Cottage_FREE).";
            m_lab4.reset();
            return false;
        }
        return true;
    }
    catch (const std::exception& ex)
    {
        if (error) *error = ex.what();
        if (m_lab4) { m_lab4->Shutdown(); m_lab4.reset(); }
        return false;
    }
}


void RenderingSystem::ToggleFrustumCulling()
{
    if (m_lab4) m_lab4->SetFrustumCulling(!m_lab4->FrustumCullingEnabled());
}
void RenderingSystem::ToggleOctreeCulling()
{
    if (m_lab4) m_lab4->SetOctreeCulling(!m_lab4->OctreeCullingEnabled());
}
bool RenderingSystem::FrustumCullingEnabled() const { return m_lab4 && m_lab4->FrustumCullingEnabled(); }
bool RenderingSystem::OctreeCullingEnabled() const { return m_lab4 && m_lab4->OctreeCullingEnabled(); }
uint32_t RenderingSystem::ScatterVisibleCount() const { return m_lab4 ? m_lab4->LastVisibleCount() : 0u; }

void RenderingSystem::BeginFrame()
{
    m_backBufferIndex = m_swapChain->GetCurrentBackBufferIndex();
    dx12::ThrowIfFailed(m_cmdAlloc->Reset(), "Reset command allocator");
    dx12::ThrowIfFailed(m_cmdList->Reset(m_cmdAlloc.Get(), nullptr), "Reset command list");
    TransitionCurrentBackBuffer(D3D12_RESOURCE_STATE_RENDER_TARGET);
}

void RenderingSystem::EndFrame()
{
    TransitionCurrentBackBuffer(D3D12_RESOURCE_STATE_PRESENT);
    dx12::ThrowIfFailed(m_cmdList->Close(), "Close command list");
    ID3D12CommandList* lists[] = {m_cmdList.Get()};
    m_cmdQueue->ExecuteCommandLists(1, lists);
    dx12::ThrowIfFailed(m_swapChain->Present(0, 0), "Present");
    FlushGpu();
}

void RenderingSystem::FlushGpu()
{
    if (!m_cmdQueue || !m_fence) return;
    const uint64_t value = ++m_fenceValue;
    dx12::ThrowIfFailed(m_cmdQueue->Signal(m_fence.Get(), value), "Signal fence");
    if (m_fence->GetCompletedValue() < value)
    {
        dx12::ThrowIfFailed(m_fence->SetEventOnCompletion(value, m_fenceEvent), "Fence event");
        WaitForSingleObject(m_fenceEvent, INFINITE);
    }
}

void RenderingSystem::TransitionCurrentBackBuffer(D3D12_RESOURCE_STATES state)
{
    auto& current = m_backBufferStates[m_backBufferIndex];
    if (current == state) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = CurrentBackBuffer().Get();
    b.Transition.StateBefore = current;
    b.Transition.StateAfter = state;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    m_cmdList->ResourceBarrier(1, &b);
    current = state;
}

void RenderingSystem::UpdateProjectionMatrix()
{
    if (!m_width || !m_height) return;
    XMStoreFloat4x4(&m_proj, XMMatrixPerspectiveFovLH(XM_PIDIV4,
        static_cast<float>(m_width) / static_cast<float>(m_height), m_nearClip, m_farClip));
}

void RenderingSystem::SyncDeferredSceneCameras()
{
    if (m_lab1) m_lab1->SetCamera(m_view, m_proj, m_eye);
    if (m_lab2) m_lab2->SetCamera(m_view, m_proj, m_eye);
    if (m_lab3) m_lab3->SetCamera(m_view, m_proj, m_eye);
    if (m_lab5) m_lab5->SetCamera(m_view, m_proj, m_eye);
}

bool RenderingSystem::CreateDevice()
{
    ComPtr<IDXGIAdapter1> adapter = PickAdapter(m_factory.Get());
    HRESULT hr = adapter
        ? D3D12CreateDevice(adapter.Get(), MinFeatureLevel, IID_PPV_ARGS(&m_device))
        : D3D12CreateDevice(nullptr, MinFeatureLevel, IID_PPV_ARGS(&m_device));
    if (FAILED(hr))
    {
        ComPtr<IDXGIAdapter> warp;
        dx12::ThrowIfFailed(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)), "EnumWarpAdapter");
        dx12::ThrowIfFailed(D3D12CreateDevice(warp.Get(), MinFeatureLevel, IID_PPV_ARGS(&m_device)), "D3D12CreateDevice WARP");
    }

    D3D12_COMMAND_QUEUE_DESC q{};
    q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    dx12::ThrowIfFailed(m_device->CreateCommandQueue(&q, IID_PPV_ARGS(&m_cmdQueue)), "CreateCommandQueue");
    dx12::ThrowIfFailed(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_cmdAlloc)), "CreateCommandAllocator");
    dx12::ThrowIfFailed(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_cmdAlloc.Get(), nullptr, IID_PPV_ARGS(&m_cmdList)), "CreateCommandList");
    dx12::ThrowIfFailed(m_cmdList->Close(), "Initial command list close");
    return true;
}

bool RenderingSystem::CreateSwapChain()
{
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = m_width; d.Height = m_height; d.Format = BackBufferFormat;
    d.SampleDesc.Count = 1; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = BufferCount; d.Scaling = DXGI_SCALING_STRETCH;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    ComPtr<IDXGISwapChain1> sc;
    dx12::ThrowIfFailed(m_factory->CreateSwapChainForHwnd(m_cmdQueue.Get(), m_hwnd, &d, nullptr, nullptr, &sc), "CreateSwapChainForHwnd");
    m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER);
    dx12::ThrowIfFailed(sc.As(&m_swapChain), "IDXGISwapChain3");
    m_backBufferIndex = m_swapChain->GetCurrentBackBufferIndex();
    return true;
}

bool RenderingSystem::CreateBackBufferRTVs()
{
    m_rtvStride = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    if (!m_rtvHeap)
    {
        D3D12_DESCRIPTOR_HEAP_DESC h{};
        h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; h.NumDescriptors = BufferCount;
        dx12::ThrowIfFailed(m_device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&m_rtvHeap)), "Back buffer RTV heap");
    }
    auto handle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < BufferCount; ++i)
    {
        dx12::ThrowIfFailed(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_backBuffers[i])), "Swapchain GetBuffer");
        m_device->CreateRenderTargetView(m_backBuffers[i].Get(), nullptr, handle);
        handle.ptr += m_rtvStride;
        m_backBufferStates[i] = D3D12_RESOURCE_STATE_PRESENT;
    }
    m_backBufferIndex = m_swapChain->GetCurrentBackBufferIndex();
    return true;
}

D3D12_CPU_DESCRIPTOR_HANDLE RenderingSystem::CurrentBackBufferRTV() const
{
    auto h = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(m_backBufferIndex) * m_rtvStride;
    return h;
}

ComPtr<ID3D12Resource>& RenderingSystem::CurrentBackBuffer()
{
    return m_backBuffers[m_backBufferIndex];
}

bool RenderingSystem::EnsureExtra(int mode, std::string* error)
{
    try
    {
        if ((mode == Terrain || mode == Atmosphere) && !m_terrain)
        {
            auto scene = std::make_unique<TerrainScene>();
            if (!scene->Initialize(m_device.Get(), m_cmdQueue.Get(), SceneColorFormat, m_width, m_height))
                throw std::runtime_error("Terrain scene initialization failed");
            m_terrain = std::move(scene);
        }
        if (mode == Lab6 && !m_lab6)
        {
            auto scene = std::make_unique<ParticleScene>();
            if (!scene->Initialize(m_device.Get(), m_cmdQueue.Get(), SceneColorFormat, m_width, m_height))
                throw std::runtime_error("Particle scene initialization failed");
            m_lab6 = std::move(scene);
        }
        if ((mode == Lab5 || mode == PostFX || mode == TemporalAA) && !m_lab5)
        {
            auto options = scene_profiles::Lab2Sponza();
            options.AutoFitSize = 0.f;
            options.SceneScale = 0.008f;
            options.EnableShadows = true;
            options.AmbientColor = {0.10f, 0.10f, 0.12f};
            if (!InitDeferred(m_device.Get(), m_cmdQueue.Get(), SceneColorFormat, m_width, m_height, m_lab5, options))
                throw std::runtime_error("Shadow scene initialization failed");
            m_lab5->SetShadowMode(m_shadowMode);
        }
        if (mode == TemporalAA && !m_temporalAA)
        {
            auto pass = std::make_unique<TemporalAAPass>();
            if (!pass->Initialize(m_device.Get(), SceneColorFormat, m_width, m_height))
                throw std::runtime_error("Temporal AA initialization failed");
            m_temporalAA = std::move(pass);
        }
        return true;
    }
    catch (const std::exception& ex) { if (error) *error = ex.what(); return false; }
}
void RenderingSystem::CyclePostProcessMode() { m_effect = static_cast<PostProcessPass::EffectMode>((static_cast<int>(m_effect)+1)%4); }
void RenderingSystem::CycleColorMode() { m_color = static_cast<PostProcessPass::ColorMode>((static_cast<int>(m_color)+1)%4); }
const wchar_t* RenderingSystem::PostProcessModeName() const { return PostProcessPass::EffectModeName(m_effect); }
const wchar_t* RenderingSystem::ColorModeName() const { return PostProcessPass::ColorModeName(m_color); }
void RenderingSystem::CycleShadowMode() { m_shadowMode = (m_shadowMode + 1)%4; if (m_lab5) m_lab5->SetShadowMode(m_shadowMode); }
void RenderingSystem::ToggleNormalMapping() { m_normalEnabled = !m_normalEnabled; if (m_lab3) m_lab3->SetRenderMode((m_normalEnabled?1:0)|(m_displacementEnabled?2:0)); }
void RenderingSystem::ToggleDisplacement() { m_displacementEnabled = !m_displacementEnabled; if (m_lab3) m_lab3->SetRenderMode((m_normalEnabled?1:0)|(m_displacementEnabled?2:0)); }
void RenderingSystem::ToggleUvEffects() { if (m_lab1) m_lab1->SetUvEffectsEnabled(!m_lab1->UvEffectsEnabled()); }
void RenderingSystem::DropCage() { if (m_lab6) m_lab6->DropPrisonCage(); }
void RenderingSystem::ToggleTerrainLod() { if (m_terrain) m_terrain->ToggleAdaptiveLod(); }
void RenderingSystem::ToggleTerrainFrustumCulling() { if (m_terrain) m_terrain->ToggleFrustumCulling(); }
void RenderingSystem::ToggleTerrainLodColors() { if (m_terrain) m_terrain->ToggleLodColors(); }
void RenderingSystem::ToggleTerrainShadows() { if (m_terrain) m_terrain->ToggleShadows(); }
bool RenderingSystem::TerrainLodEnabled() const { return m_terrain && m_terrain->AdaptiveLodEnabled(); }
bool RenderingSystem::TerrainFrustumCullingEnabled() const { return m_terrain && m_terrain->FrustumCullingEnabled(); }
bool RenderingSystem::TerrainLodColorsEnabled() const { return m_terrain && m_terrain->LodColorsEnabled(); }
bool RenderingSystem::TerrainShadowsEnabled() const { return m_terrain && m_terrain->ShadowsEnabled(); }
uint32_t RenderingSystem::TerrainVisibleTileCount() const { return m_terrain ? m_terrain->VisibleTileCount() : 0u; }
uint32_t RenderingSystem::TerrainLodLevelMask() const { return m_terrain ? m_terrain->LodLevelMask() : 0u; }
void RenderingSystem::ToggleTemporalAA()
{
    m_taaEnabled = !m_taaEnabled; m_taaJitterIndex = 0;
    if (m_temporalAA) m_temporalAA->ResetHistory();
}
uint32_t RenderingSystem::TemporalAAFrames() const { return m_temporalAA ? m_temporalAA->AccumulatedFrames() : 0u; }
void RenderingSystem::ToggleMotionVectors() { m_showMotion=!m_showMotion; if(m_temporalAA) m_temporalAA->ResetHistory(); }
void RenderingSystem::ToggleHistoryClamp() { m_clampHistory=!m_clampHistory; if(m_temporalAA) m_temporalAA->ResetHistory(); }
void RenderingSystem::ToggleReprojection() { m_reproject=!m_reproject; if(m_temporalAA) m_temporalAA->ResetHistory(); }
void RenderingSystem::ToggleAnimatedObject() { if(m_lab5) m_lab5->ToggleAnimatedObject(); }
void RenderingSystem::ToggleAerialPerspective() { if (m_terrain) m_terrain->ToggleAerialPerspective(); }
void RenderingSystem::ToggleAtmospherePreset() { if (m_terrain) m_terrain->ToggleAtmospherePreset(); }
void RenderingSystem::AdjustAtmosphere(float r,float m,float yaw) { if (m_terrain) m_terrain->AdjustAtmosphere(r,m,yaw); }
bool RenderingSystem::AerialPerspectiveEnabled() const { return m_terrain && m_terrain->AerialPerspectiveEnabled(); }
bool RenderingSystem::DirtyAtmosphere() const { return m_terrain && m_terrain->DirtyAtmosphere(); }
