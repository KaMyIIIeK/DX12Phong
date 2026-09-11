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

class DeferredScene;
class ScatterScene;

class RenderingSystem
{
public:
    enum SceneMode : int { Lab1 = 0, Lab2 = 1, Lab3 = 2, Lab4 = 3 };
    static constexpr int SceneModeCount = 4;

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


    void ToggleFrustumCulling();
    void ToggleOctreeCulling();
    bool FrustumCullingEnabled() const;
    bool OctreeCullingEnabled() const;
    uint32_t ScatterVisibleCount() const;

private:
    bool CreateDevice();
    bool CreateSwapChain();
    bool CreateBackBufferRTVs();
    bool EnsureLab2(std::string* error);
    bool EnsureLab3(std::string* error);
    bool EnsureLab4(std::string* error);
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
};
