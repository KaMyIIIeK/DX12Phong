#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <wrl.h>
#include <d3d12.h>
#include <DirectXMath.h>

struct MeshData;

class MeshletPipeline
{
public:
    struct Bounds
    {
        DirectX::XMFLOAT3 Center;
        float Radius;
        uint32_t FirstIndex, Triangles;
    };

    static void CheckSupport(ID3D12Device* device);
    void BuildGeometry(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, const MeshData& source,
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& uploads);
    bool BuildRootSignature(ID3D12Device* device, D3D12_ROOT_SIGNATURE_DESC base);
    void BuildPipeline(ID3D12Device* device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& base);
    void Bind(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS vertices) const;
    void Draw(ID3D12GraphicsCommandList6* cmd, size_t material) const;

    bool Enabled() const { return m_enabled; }
    bool Single() const { return m_single; }
    const Bounds& Selected() const { return m_bounds[m_selected]; }
    void TogglePath();
    void ToggleColors();
    void ToggleSingle();
    void Step(int delta);
    std::wstring Status() const;

private:
    struct Meshlet
    {
        uint32_t VertexOffset, VertexCount, TriangleOffset, TriangleCount;
    };

    struct Range
    {
        uint32_t First, Count;
    };

    static constexpr uint32_t MaxVertices = 64, MaxTriangles = 126;
    std::vector<Range> m_materialRanges;
    std::vector<Bounds> m_bounds;
    uint32_t m_verticesCount = 0, m_trianglesCount = 0, m_partialCount = 0;
    uint32_t m_selected = 0, m_extraRootSlot = 0;
    bool m_enabled = true, m_colors = false, m_single = false;

    Microsoft::WRL::ComPtr<ID3D12Resource> m_headers, m_indices, m_triangles;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_root;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
};
