#pragma once

#include <array>
#include <DirectXMath.h>
#include "AdvancedPipeline.h"
#include "SceneRenderTarget.h"

class RayShadowScene
{
public:
    void Initialize(ID3D12Device* device, DXGI_FORMAT outputFormat, uint32_t width, uint32_t height);
    void OnResize(ID3D12Device* device, uint32_t width, uint32_t height);
    void RecordCommands(ID3D12GraphicsCommandList* cmd, const DirectX::XMFLOAT4X4& view,
        const DirectX::XMFLOAT4X4& projection, D3D12_CPU_DESCRIPTOR_HANDLE output,
        D3D12_VIEWPORT viewport, D3D12_RECT scissor);
    void CycleMode() { m_mode = (m_mode + 1) % 3; }
    void CycleView() { m_view = (m_view + 1) % 3; }
    void ChangeRadius(float delta);
    void ToggleFilter() { m_filter = !m_filter; }
    void MoveBlocker();
    std::wstring Status() const;

private:
    struct Vertex
    {
        DirectX::XMFLOAT3 Position;
        uint32_t Face;
    };

    struct Object
    {
        DirectX::XMFLOAT3 Scale;
        DirectX::XMFLOAT3 Translation;
    };

    struct Constants
    {
        DirectX::XMFLOAT4X4 ViewProjection;
        DirectX::XMFLOAT3 Scale;
        uint32_t ObjectId;
        DirectX::XMFLOAT3 Translation;
        uint32_t Mode;
        float Radius;
        uint32_t View, Filter, Padding;
    };

    static constexpr uint32_t FloorVertices = 6, CubeVertices = 36;
    void CreateGeometry(ID3D12Device* device);
    void CreatePipelines(ID3D12Device* device, DXGI_FORMAT outputFormat);
    void CreateAccelerationStructures(ID3D12Device5* device);
    void BuildAccelerationStructures(ID3D12GraphicsCommandList4* cmd);
    void UpdateTargetViews(ID3D12Device* device);

    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_geometryRoot, m_resolveRoot;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_geometryPso, m_resolvePso;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_vertices, m_instances, m_scratch, m_tlas;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 2> m_blas;
    std::array<D3D12_RAYTRACING_GEOMETRY_DESC, 2> m_rtGeometry{};
    D3D12_VERTEX_BUFFER_VIEW m_vertexView{};
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_resolveSrvs;
    SceneRenderTarget m_positions, m_visibility;
    advanced::DepthTarget m_depth;

    std::array<Object, 4> m_objects{{
        {{1.f, 1.f, 1.f}, {0.f, 0.f, 0.f}},
        {{1.55f, 1.65f, 1.55f}, {-1.0f, .825f, 1.15f}},
        {{1.45f, 1.35f, 1.45f}, {1.8f, 1.95f, .75f}},
        {{1.8f, 1.45f, 1.7f}, {-8.8f, 3.0f, -1.2f}},
    }};
    uint32_t m_mode = 2, m_view = 0;
    float m_radius = 1.3f;
    bool m_filter = true, m_blockerMoved = false, m_tlasDirty = true, m_blasBuilt = false;
};
