#pragma once

#include <wrl.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <cstdint>
#include <memory>

class SceneRenderTarget;

class TemporalAAPass
{
public:
    bool Initialize(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height);
    void Shutdown();
    void OnResize(ID3D12Device* device, uint32_t width, uint32_t height);
    void ResetHistory();

    SceneRenderTarget* RecordCommands(ID3D12GraphicsCommandList* cmdList,
                                      ID3D12Resource* currentColor,
                                      ID3D12Resource* currentDepth,
                                      const DirectX::XMFLOAT4X4& currentViewProj,
                                      const DirectX::XMFLOAT4X4& invCurrentViewProj,
                                      DirectX::XMFLOAT2 jitterPixels,
                                      D3D12_VIEWPORT viewport,
                                      D3D12_RECT scissor);

    uint32_t AccumulatedFrames() const { return m_accumulatedFrames; }

private:
    struct alignas(16) Constants
    {
        DirectX::XMFLOAT4X4 InvCurrentViewProj{};
        DirectX::XMFLOAT4X4 PreviousViewProj{};
        DirectX::XMFLOAT4 RenderTargetSize{};
        DirectX::XMFLOAT4 ResolveParams{};
    };

    bool BuildRootSignature(ID3D12Device* device);
    bool BuildShaders();
    bool BuildPipeline(ID3D12Device* device, DXGI_FORMAT format);
    bool BuildConstantBuffer(ID3D12Device* device);
    void WriteDescriptors(ID3D12Resource* currentColor, ID3D12Resource* history, ID3D12Resource* depth);

    ID3D12Device* m_device = nullptr;
    uint32_t m_width = 1, m_height = 1;
    DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
    bool m_historyValid = false;
    uint32_t m_historyIndex = 0;
    uint32_t m_accumulatedFrames = 0;
    DirectX::XMFLOAT4X4 m_previousViewProj{};

    std::unique_ptr<SceneRenderTarget> m_history[2];
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
    uint32_t m_srvStride = 0;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pipeline;
    Microsoft::WRL::ComPtr<ID3DBlob> m_vs, m_ps;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_constantBuffer;
    uint8_t* m_mappedConstants = nullptr;
};
