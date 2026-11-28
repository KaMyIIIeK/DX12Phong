#pragma once

#include <wrl.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <cstdint>
#include <vector>

class TerrainScene
{
public:
    bool Initialize(ID3D12Device* device, ID3D12CommandQueue* queue,
                    DXGI_FORMAT outputFormat, uint32_t width, uint32_t height);
    void Shutdown();
    void OnResize(ID3D12Device* device, uint32_t width, uint32_t height);
    void RecordCommands(ID3D12GraphicsCommandList* cmdList,
                        const DirectX::XMFLOAT4X4& view,
                        const DirectX::XMFLOAT4X4& proj,
                        const DirectX::XMFLOAT3& eye,
                        D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
                        D3D12_VIEWPORT viewport,
                        D3D12_RECT scissor);

    void ToggleAdaptiveLod() { m_adaptiveLod = !m_adaptiveLod; }
    void ToggleFrustumCulling() { m_frustumCulling = !m_frustumCulling; }
    void ToggleLodColors() { m_lodColors = !m_lodColors; }
    bool AdaptiveLodEnabled() const { return m_adaptiveLod; }
    bool FrustumCullingEnabled() const { return m_frustumCulling; }
    bool LodColorsEnabled() const { return m_lodColors; }
    uint32_t VisibleTileCount() const { return static_cast<uint32_t>(m_tiles.size()); }
    uint32_t LodLevelMask() const { return m_lodLevelMask; }

private:
    struct Vertex
    {
        DirectX::XMFLOAT2 Local;
        float Skirt = 0.f;
        float Padding = 0.f;
    };

    struct Tile
    {
        float X = 0.f;
        float Z = 0.f;
        float Size = 1.f;
        uint32_t Level = 0;
    };

    struct alignas(16) PassConstants
    {
        DirectX::XMFLOAT4X4 ViewProj{};
        DirectX::XMFLOAT4 EyeAndTerrainSize{};
        DirectX::XMFLOAT4 SunDirection{};
        DirectX::XMFLOAT4 HeightAndTexel{};
    };

    bool BuildRootSignature(ID3D12Device* device);
    bool BuildShaders();
    bool BuildPipeline(ID3D12Device* device, DXGI_FORMAT outputFormat);
    bool BuildGrid(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                   std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& uploads);
    bool BuildHeightMap(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& uploads);
    bool BuildConstantBuffer(ID3D12Device* device);
    void BuildDepth(ID3D12Device* device);
    void SelectTiles(const DirectX::XMFLOAT4X4& viewProj, const DirectX::XMFLOAT3& eye);
    void SelectNode(float x, float z, float size, uint32_t level,
                    const struct Frustum& frustum, const DirectX::XMFLOAT3& eye);

    static constexpr uint32_t GridResolution = 17;
    static constexpr uint32_t HeightMapSize = 2047; // 2 * (1024 - 1) + 1 shared-border samples
    static constexpr uint32_t MaxLevel = 6;
    static constexpr float TerrainSize = 512.f;
    static constexpr float MaxHeight = 72.f;
    static constexpr float SkirtDepth = 6.f;

    uint32_t m_width = 1, m_height = 1;
    bool m_adaptiveLod = true;
    bool m_frustumCulling = true;
    bool m_lodColors = false;
    uint32_t m_lodLevelMask = 0;
    std::vector<Tile> m_tiles;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pipeline;
    Microsoft::WRL::ComPtr<ID3DBlob> m_vs, m_ps;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_vertexBuffer, m_indexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_vbv{};
    D3D12_INDEX_BUFFER_VIEW m_ibv{};
    uint32_t m_indexCount = 0;

    Microsoft::WRL::ComPtr<ID3D12Resource> m_heightMap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_passBuffer;
    uint8_t* m_mappedPass = nullptr;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_depth;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
};
