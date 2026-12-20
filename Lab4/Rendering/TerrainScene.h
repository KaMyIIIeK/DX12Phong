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
                        D3D12_RECT scissor, float dt);

    void ToggleAdaptiveLod() { m_adaptiveLod = !m_adaptiveLod; }
    void ToggleFrustumCulling() { m_frustumCulling = !m_frustumCulling; }
    void ToggleLodColors() { m_lodColors = !m_lodColors; }
    void ToggleWireframe() { m_wireframe = !m_wireframe; }
    void ToggleShadows() { m_shadowsEnabled = !m_shadowsEnabled; }
    bool AdaptiveLodEnabled() const { return m_adaptiveLod; }
    bool FrustumCullingEnabled() const { return m_frustumCulling; }
    bool LodColorsEnabled() const { return m_lodColors; }
    bool WireframeEnabled() const { return m_wireframe; }
    bool ShadowsEnabled() const { return m_shadowsEnabled; }
    void SetAtmosphereMode(bool enabled) { m_atmosphereMode = enabled; }
    void ToggleAerialPerspective() { m_aerialPerspective = !m_aerialPerspective; }
    void ToggleAtmospherePreset() { m_dirtyAtmosphere = !m_dirtyAtmosphere; }
    void AdjustAtmosphere(float rayleigh, float mie);
    void RotateSun(float azimuth, float elevation);
    float SunElevation() const { return m_sunElevation; }
    bool AerialPerspectiveEnabled() const { return m_aerialPerspective; }
    bool DirtyAtmosphere() const { return m_dirtyAtmosphere; }
    uint32_t VisibleTileCount() const { return static_cast<uint32_t>(m_tiles.size()); }
    uint32_t LodLevelMask() const { return m_lodLevelMask; }

private:
    struct Vertex
    {
        DirectX::XMFLOAT2 Local;
        float Skirt = 0.f;
        float Padding = 0.f;
    };

    struct BoxVertex
    {
        DirectX::XMFLOAT3 Position;
        DirectX::XMFLOAT3 Normal;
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
        DirectX::XMFLOAT4X4 LightViewProj{};
        DirectX::XMFLOAT4X4 ClipToWorldDirection{};
        DirectX::XMFLOAT4 EyeAndTerrainSize{};
        DirectX::XMFLOAT4 DirectionToSun{};
        DirectX::XMFLOAT4 HeightAndTexel{};
        DirectX::XMFLOAT4 Atmosphere{}; // enabled, aerial perspective, Rayleigh, Mie
    };

    bool BuildRootSignature(ID3D12Device* device);
    bool BuildShaders();
    bool BuildPipeline(ID3D12Device* device, DXGI_FORMAT outputFormat);
    bool BuildGrid(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                   std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& uploads);
    bool BuildBox(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                  std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& uploads);
    void BuildBanana(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                     std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& uploads);
    bool BuildHeightMap(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& uploads);
    bool BuildConstantBuffer(ID3D12Device* device);
    void BuildDepth(ID3D12Device* device);
    void BuildShadowMap(ID3D12Device* device);
    void DrawShadowMap(ID3D12GraphicsCommandList* cmdList);
    void DrawTower(ID3D12GraphicsCommandList* cmdList, bool shadowPass);
    void DrawBanana(ID3D12GraphicsCommandList* cmdList, bool shadowPass);
    void SelectTiles(const DirectX::XMFLOAT4X4& viewProj, const DirectX::XMFLOAT3& eye, bool cull);
    void SelectNode(float x, float z, float size, uint32_t level,
                    const struct Frustum& frustum, const DirectX::XMFLOAT3& eye, bool cull);

    static constexpr uint32_t GridResolution = 17;
    static constexpr uint32_t HeightMapSize = 2047; // 2 * (1024 - 1) + 1 shared-border samples
    static constexpr uint32_t MaxLevel = 6;
    static constexpr uint32_t ShadowMapSize = 2048;
    static constexpr float TerrainSize = 512.f;
    static constexpr float MaxHeight = 72.f;
    static constexpr float SkirtDepth = 6.f;
    static constexpr uint32_t TowerCubeCount = 12;
    static constexpr float CubeSize = 5.f;
    static constexpr float TowerX = 0.f, TowerZ = -70.f;

    uint32_t m_width = 1, m_height = 1;
    bool m_adaptiveLod = true;
    bool m_frustumCulling = true;
    bool m_lodColors = false, m_wireframe = false;
    bool m_shadowsEnabled = true;
    bool m_atmosphereMode = false, m_aerialPerspective = true, m_dirtyAtmosphere = false;
    float m_rayleigh = 1.f, m_mie = 1.f;
    float m_sunAzimuth = 0.f, m_sunElevation = DirectX::XMConvertToRadians(17.5f);
    uint32_t m_lodLevelMask = 0;
    float m_towerBase = 0.f;
    float m_bananaPhase = 0.f;
    std::vector<Tile> m_tiles;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pipeline, m_wireframePipeline;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_shadowPipeline;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_boxPipeline, m_boxShadowPipeline;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_bananaPipeline;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_skyPipeline;
    Microsoft::WRL::ComPtr<ID3DBlob> m_vs, m_ps, m_shadowVS;
    Microsoft::WRL::ComPtr<ID3DBlob> m_boxVS, m_boxPS, m_boxShadowVS;
    Microsoft::WRL::ComPtr<ID3DBlob> m_bananaPS;
    Microsoft::WRL::ComPtr<ID3DBlob> m_skyVS, m_skyPS;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_vertexBuffer, m_indexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_vbv{};
    D3D12_INDEX_BUFFER_VIEW m_ibv{};
    uint32_t m_indexCount = 0;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_boxVertexBuffer, m_boxIndexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_boxVbv{};
    D3D12_INDEX_BUFFER_VIEW m_boxIbv{};
    Microsoft::WRL::ComPtr<ID3D12Resource> m_bananaVertexBuffer, m_bananaIndexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_bananaVbv{};
    D3D12_INDEX_BUFFER_VIEW m_bananaIbv{};

    Microsoft::WRL::ComPtr<ID3D12Resource> m_heightMap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_passBuffer;
    uint8_t* m_mappedPass = nullptr;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_depth;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_shadowMap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_shadowDsvHeap;
    D3D12_RESOURCE_STATES m_shadowState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    uint32_t m_srvStride = 0;
};
