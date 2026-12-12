#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wrl.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <string>
#include "PostProcessPass.h"

class DeferredScene;
class ScatterScene;
class ParticleScene;
class SceneRenderTarget;
class TerrainScene;
class TemporalAAPass;
class DlssPass;
class RayShadowScene;
class MarchingCubesScene;

class RenderingSystem
{
public:
    enum SceneMode : int { Lab1 = 0, Lab2 = 1, Lab3 = 2, Lab4 = 3, Lab5 = 4, Lab6 = 5,
                           PostFX = 6, Terrain = 7, TemporalAA = 8, Atmosphere = 9, RayShadows = 10,
                           MeshDemoScene = 11, MarchingCubes = 12 };
    static constexpr int SceneModeCount = 13;

    RenderingSystem();
    ~RenderingSystem();

    bool Initialize(HWND hwnd, uint32_t width, uint32_t height);
    void Shutdown();
    void OnResize(uint32_t width, uint32_t height);
    void Draw(float dt);

    void SetCamera(const DirectX::XMFLOAT3& eye, float yaw, float pitch);
    void SetProjectionClipRange(float nearClip, float farClip);

    bool SetSceneMode(int mode, std::string* error = nullptr);
    int GetSceneMode() const { return m_sceneMode; }


    void CyclePostProcessMode();
    void CycleColorMode();
    void CycleShadowMode();
    void ToggleNormalMapping();
    void ToggleDisplacement();
    void ToggleUvEffects();
    void DropCage();
    const wchar_t* PostProcessModeName() const;
    const wchar_t* ColorModeName() const;
    int ShadowMode() const { return m_shadowMode; }
    bool NormalEnabled() const { return m_normalEnabled; }
    bool DisplacementEnabled() const { return m_displacementEnabled; }
    void ToggleFrustumCulling();
    void ToggleOctreeCulling();
    bool FrustumCullingEnabled() const;
    bool OctreeCullingEnabled() const;
    uint32_t ScatterVisibleCount() const;
    void ToggleTerrainLod();
    void ToggleTerrainFrustumCulling();
    void ToggleTerrainLodColors();
    void ToggleTerrainWireframe();
    void ToggleTerrainShadows();
    bool TerrainLodEnabled() const;
    bool TerrainFrustumCullingEnabled() const;
    bool TerrainLodColorsEnabled() const;
    bool TerrainWireframeEnabled() const;
    bool TerrainShadowsEnabled() const;
    uint32_t TerrainVisibleTileCount() const;
    uint32_t TerrainLodLevelMask() const;
    void ToggleTemporalAA();
    void ToggleDlss();
    const wchar_t* DlssStatus() const { return m_dlssStatus.c_str(); }
    bool TemporalAAEnabled() const { return m_taaEnabled; }
    uint32_t TemporalAAFrames() const;
    void ToggleMotionVectors();
    void ToggleHistoryClamp();
    void ToggleReprojection();
    void ToggleAnimatedObject();
    bool MotionVectorsVisible() const { return m_showMotion; }
    bool HistoryClampEnabled() const { return m_clampHistory; }
    bool ReprojectionEnabled() const { return m_reproject; }
    void ToggleAerialPerspective();
    void ToggleAtmospherePreset();
    void AdjustAtmosphere(float rayleigh, float mie);
    void RotateSun(float azimuth, float elevation);
    float SunElevation() const;
    bool AerialPerspectiveEnabled() const;
    bool DirtyAtmosphere() const;
    RayShadowScene* RayShadowsDemo() { return m_rayShadows.get(); }
    DeferredScene* MeshDemo() { return m_meshDemo.get(); }
    void ToggleMeshStorage();
    const wchar_t* MeshStorageStatus() const { return m_meshStorageStatus.c_str(); }
    std::wstring MarchingCubesStatus() const;

private:
    void EnableDlss();
    void DisableDlss();
    bool LoadMeshDemo(bool useDirectStorage, std::string* error);
    bool CreateDevice();
    bool CreateSwapChain();
    bool CreateBackBufferRTVs();
    bool EnsureLab2(std::string* error);
    bool EnsureLab3(std::string* error);
    bool EnsureLab4(std::string* error);
    bool EnsureExtra(int mode, std::string* error);
    void BeginFrame();
    void EndFrame();
    void FlushGpu();
    void TransitionCurrentBackBuffer(D3D12_RESOURCE_STATES state);
    void UpdateProjectionMatrix();
    void SyncDeferredSceneCameras();

    D3D12_CPU_DESCRIPTOR_HANDLE CurrentBackBufferRTV() const;
    Microsoft::WRL::ComPtr<ID3D12Resource>& CurrentBackBuffer();

    static constexpr uint32_t BufferCount = 2;
    static constexpr DXGI_FORMAT BackBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

    bool m_initialized = false;
    HWND m_hwnd = nullptr;
    uint32_t m_width = 0, m_height = 0;
    int m_sceneMode = Lab1;

    Microsoft::WRL::ComPtr<IDXGIFactory4> m_factory;
    Microsoft::WRL::ComPtr<ID3D12Device> m_device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_cmdQueue;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> m_cmdAlloc;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_cmdList;
    Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
    uint64_t m_fenceValue = 0;
    HANDLE m_fenceEvent = nullptr;

    Microsoft::WRL::ComPtr<IDXGISwapChain3> m_swapChain;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_backBuffers[BufferCount];
    D3D12_RESOURCE_STATES m_backBufferStates[BufferCount]{};
    uint32_t m_backBufferIndex = 0;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
    uint32_t m_rtvStride = 0;

    D3D12_VIEWPORT m_viewport{};
    D3D12_RECT m_scissor{};
    float m_nearClip = 0.05f, m_farClip = 1000.f;
    DirectX::XMFLOAT4X4 m_view{};
    DirectX::XMFLOAT4X4 m_proj{};
    DirectX::XMFLOAT3 m_eye{};

    std::unique_ptr<DeferredScene> m_lab1;
    std::unique_ptr<DeferredScene> m_lab2;
    std::unique_ptr<DeferredScene> m_lab3;
    std::unique_ptr<ScatterScene> m_lab4;
    std::unique_ptr<DeferredScene> m_lab5;
    std::unique_ptr<ParticleScene> m_lab6;
    std::unique_ptr<TerrainScene> m_terrain;
    std::unique_ptr<TemporalAAPass> m_temporalAA;
    std::unique_ptr<DlssPass> m_dlss;
    std::unique_ptr<RayShadowScene> m_rayShadows;
    std::unique_ptr<DeferredScene> m_meshDemo;
    std::unique_ptr<MarchingCubesScene> m_marchingCubes;
    std::unique_ptr<SceneRenderTarget> m_sceneColor;
    std::unique_ptr<PostProcessPass> m_postProcess;
    static constexpr DXGI_FORMAT SceneColorFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    PostProcessPass::EffectMode m_effect = PostProcessPass::EffectMode::Nothing;
    PostProcessPass::ColorMode m_color = PostProcessPass::ColorMode::HdrGamma;
    int m_shadowMode = 1;
    bool m_normalEnabled = true, m_displacementEnabled = true;
    bool m_taaEnabled = true;
    bool m_showMotion=false, m_clampHistory=true, m_reproject=true;
    uint32_t m_taaJitterIndex = 0;
    std::wstring m_dlssStatus = L"выкл";
    std::wstring m_meshStorageStatus = L"обычная загрузка";
};
