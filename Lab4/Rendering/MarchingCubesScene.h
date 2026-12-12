#pragma once

#include "AdvancedPipeline.h"
#include <DirectXMath.h>

class MarchingCubesScene
{
public:
    void Initialize(ID3D12Device* device, ID3D12CommandQueue* queue, DXGI_FORMAT format,
                    uint32_t width, uint32_t height);
    void OnResize(ID3D12Device* device, uint32_t width, uint32_t height) { m_depth.Resize(device, width, height); }
    void RecordCommands(ID3D12GraphicsCommandList* cmd, const DirectX::XMFLOAT4X4& view,
                        const DirectX::XMFLOAT4X4& projection, const DirectX::XMFLOAT3& eye,
                        D3D12_CPU_DESCRIPTOR_HANDLE rtv, D3D12_VIEWPORT viewport, D3D12_RECT scissor);
    uint32_t TriangleCount() const { return m_vertexCount / 3; }
    uint32_t ChunkCount() const { return m_chunkCount; }

private:
    void BuildPipeline(ID3D12Device* device, DXGI_FORMAT format);

    advanced::DepthTarget m_depth;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_root;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pipeline;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_surfaceSrv;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_vertices, m_surface;
    D3D12_VERTEX_BUFFER_VIEW m_vertexView{};
    uint32_t m_vertexCount = 0, m_chunkCount = 0;
};
