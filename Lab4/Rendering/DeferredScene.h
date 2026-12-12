#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <wrl.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "GBuffer.h"
#include "ShadowedScene.h"
#include "MeshletPipeline.h"

class DeferredScene : private ShadowedScene
{
public:
    enum RenderFeature : int
    {
        RenderFeatureNone = 0,
        RenderFeatureNormalMapping = 1 << 0,
        RenderFeatureDisplacement = 1 << 1,
    };

    struct SceneLight
    {
        enum class Type
        {
            Directional,
            Point,
            Spot,
        };

        Type LightType = Type::Directional;
        DirectX::XMFLOAT3 Position{0.f, 0.f, 0.f};
        float Range = 1.f;
        DirectX::XMFLOAT3 Direction{0.f, -1.f, 0.f};
        float InnerConeDegrees = 15.f;
        DirectX::XMFLOAT3 Color{1.f, 1.f, 1.f};
        float Intensity = 1.f;
        float OuterConeDegrees = 25.f;
    };

    struct SceneOptions
    {
        std::string MeshPath;
        bool EnableWater = false;
        bool EnableShadows = false;
        bool EnableMeshPipeline = false;
        bool UseDirectStorage = false;
        std::string DiffuseOverridePath;
        std::string NormalOverridePath;
        std::string DisplacementOverridePath;
        bool UseTessellation = false;
        bool EnableNormalMapping = false;
        bool EnableDisplacement = false;
        float SceneScale = 1.f;
        float AutoFitSize = 0.f; // 0 = keep authored scale; >0 = fit longest OBJ extent to this size.
        DirectX::XMFLOAT3 SceneOffset{0.f, 0.f, 0.f};
        DirectX::XMFLOAT3 AmbientColor{0.08f, 0.08f, 0.08f};
        DirectX::XMFLOAT3 SkyTopColor{0.15f, 0.2f, 0.3f};
        DirectX::XMFLOAT3 ClearColor{0.02f, 0.02f, 0.03f};
        DirectX::XMFLOAT2 UvTiling{1.f, 1.f};
        DirectX::XMFLOAT2 UvScrollRate{0.f, 0.f};
        float DisplacementScale = 0.30f;
        float DisplacementCenter = 0.50f;
        float TessNearFactor = 8.f;
        float TessFarFactor = 1.f;
        float TessNearDistance = 2.f;
        float TessFarDistance = 25.f;
        std::vector<SceneLight> Lights;
    };

    bool Initialize(ID3D12Device* device, ID3D12CommandQueue* cmdQueue,
                    DXGI_FORMAT backBufferFmt, uint32_t width, uint32_t height,
                    const SceneOptions& options);

    void Shutdown();
    void OnResize(ID3D12Device* device, uint32_t width, uint32_t height);

    void SetCamera(const DirectX::XMFLOAT4X4& view,
                   const DirectX::XMFLOAT4X4& proj,
                   const DirectX::XMFLOAT3& eye);

    void SetLightMask(unsigned mask) { m_lightMask = mask; }
    void SetShadowMode(int mode) { m_shadowMode = mode; }
    void SetRenderMode(int mode) { m_renderMode = mode; }
    void SetUvEffectsEnabled(bool enabled) { m_uvEffectsEnabled = enabled; }
    bool UvEffectsEnabled() const { return m_uvEffectsEnabled; }
    ID3D12Resource* GetDepthResource() const { return m_gBuffer ? m_gBuffer->GetDepthResource() : nullptr; }
    ID3D12Resource* GetVelocityResource() const { return m_gBuffer ? m_gBuffer->GetVelocityResource() : nullptr; }
    void SetTemporalMode(bool enabled) { m_temporalMode = enabled; }
    void SetUnjitteredProjection(const DirectX::XMFLOAT4X4& projection) { m_unjitteredProjection=projection; }
    void ToggleAnimatedObject() { m_animateObject=!m_animateObject; }
    MeshletPipeline& Meshlets() { return *m_meshlets; }
    bool UsesDirectStorage() const { return m_options.UseDirectStorage; }
    uint32_t StorageFileCount() const { return m_storageFiles; }
    uint64_t StorageByteCount() const { return m_storageBytes; }
    void RotateMeshModel();
    MeshletPipeline::Bounds SelectedMeshletWorldBounds() const;
    void PrepareDepthForSampling(ID3D12GraphicsCommandList* cmdList)
    {
        if (m_gBuffer) m_gBuffer->TransitionDepthToRead(cmdList);
    }

    void RecordCommands(ID3D12GraphicsCommandList* cmdList,
                        D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv,
                        D3D12_VIEWPORT viewport,
                        D3D12_RECT scissorRect,
                        float dt);

private:
    struct alignas(16) PassConstants
    {
        DirectX::XMFLOAT4X4 World{};
        DirectX::XMFLOAT4X4 View{};
        DirectX::XMFLOAT4X4 ViewProj{};
        DirectX::XMFLOAT4X4 InvViewProj{};
        DirectX::XMFLOAT4X4 MotionViewProj{};
        DirectX::XMFLOAT4X4 PreviousMotionViewProj{};
        DirectX::XMFLOAT4X4 LightViewProj[ShadowCascadeCount]{};
        DirectX::XMFLOAT4 CascadeFar{};
        DirectX::XMFLOAT4 ShadowParams{};
        DirectX::XMFLOAT4 EyePosW{0.f, 0.f, 0.f, 1.f};
        DirectX::XMFLOAT4 RenderTargetSize{1.f, 1.f, 1.f, 1.f};
        DirectX::XMFLOAT4 TessParams{1.f, 6.f, 0.5f, 15.f};
        DirectX::XMFLOAT4 DispParams{0.02f, -0.01f, 0.f, 0.f};
        DirectX::XMFLOAT4 UvOffsetTiling{0.f, 0.f, 1.f, 1.f};
        DirectX::XMFLOAT4 ObjectMotion{};
    };

    struct alignas(16) GpuLight
    {
        DirectX::XMFLOAT4 PositionRange{};
        DirectX::XMFLOAT4 DirectionSpot{};
        DirectX::XMFLOAT4 ColorIntensity{};
        DirectX::XMFLOAT4 Params{};
    };

    static constexpr uint32_t MaxLights = 128;

    struct alignas(16) LightConstants
    {
        DirectX::XMFLOAT4 AmbientColor{0.05f, 0.05f, 0.06f, 1.f};
        DirectX::XMFLOAT4 SkyTopColor{0.08f, 0.16f, 0.34f, 1.f};
        DirectX::XMFLOAT4 BackgroundColor{0.f, 0.f, 0.f, 1.f};
        DirectX::XMFLOAT4 LightCount{0.f, 0.f, 0.f, 0.f};
        GpuLight Lights[MaxLights]{};
    };

    struct MaterialConstants
    {
        DirectX::XMFLOAT4 BaseColor{1.f, 1.f, 1.f, 1.f};
        DirectX::XMFLOAT4 SurfaceParams{0.18f, 32.f, 0.f, 0.f};
    };

    struct DrawItem
    {
        uint32_t IndexCount = 0;
        uint32_t StartIndexLocation = 0;
        uint32_t TextureIndex = 0;
        uint32_t NormalTextureIndex = 0;
        uint32_t DisplacementTextureIndex = 0;
        bool TemporalDemo = false;
        MaterialConstants Material;
    };

    bool BuildShaders(ID3D12Device* device);
    bool BuildRootSignature(ID3D12Device* device);
    bool BuildPSOs(ID3D12Device* device, DXGI_FORMAT backBufferFmt);
    bool BuildLightingSrvHeap(ID3D12Device* device);
    bool BuildSceneGeometry(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                            std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& uploads);
    bool BuildWaterGeometry(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                            std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& uploads);
    bool BuildConstantBuffers(ID3D12Device* device);

    void UpdatePassConstants(uint32_t width, uint32_t height);
    void UpdateLightConstants(float dt);
    int EffectiveRenderMode() const;
    void RenderShadowMaps(ID3D12GraphicsCommandList* cmdList);
    void DrawSceneGeometryDepthOnly(ID3D12GraphicsCommandList* cmdList, uint32_t cascadeIndex);

    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_shadowRootSig;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_geometryPSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_lightingPSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_waterPSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_shadowPSO;

    Microsoft::WRL::ComPtr<ID3DBlob> m_geometryVS, m_geometryFlatVS, m_geometryPS;
    Microsoft::WRL::ComPtr<ID3DBlob> m_shadowVS;
    Microsoft::WRL::ComPtr<ID3DBlob> m_hullShader, m_domainShader;
    Microsoft::WRL::ComPtr<ID3DBlob> m_lightingVS, m_lightingPS;
    Microsoft::WRL::ComPtr<ID3DBlob> m_waterVS, m_waterHS, m_waterDS, m_waterPS;

    D3D12_INPUT_ELEMENT_DESC m_inputLayout[5]{};

    Microsoft::WRL::ComPtr<ID3D12Resource> m_vertexBuffer, m_indexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_vbv{};
    D3D12_INDEX_BUFFER_VIEW m_ibv{};

    Microsoft::WRL::ComPtr<ID3D12Resource> m_waterVertexBuffer, m_waterIndexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_waterVBV{};
    D3D12_INDEX_BUFFER_VIEW m_waterIBV{};
    uint32_t m_waterIndexCount = 0;

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_textureHeap;
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_textures;
    uint32_t m_srvStride = 0;

    std::vector<DrawItem> m_drawItems;
    std::unique_ptr<MeshletPipeline> m_meshlets;
    float m_meshYaw = 0.f;

    Microsoft::WRL::ComPtr<ID3D12Resource> m_passCB, m_lightCB;
    uint8_t* m_mappedPassCB = nullptr;
    uint8_t* m_mappedLightCB = nullptr;

    std::unique_ptr<GBuffer> m_gBuffer;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_lightingSrvHeap;
    uint32_t m_lightingSrvStride = 0;
    D3D12_GPU_DESCRIPTOR_HANDLE m_shadowMapSrvGpu{};

    DirectX::XMFLOAT4X4 m_view{};
    DirectX::XMFLOAT4X4 m_proj{};
    DirectX::XMFLOAT4X4 m_unjitteredProjection{}, m_previousMotionViewProj{};
    DirectX::XMFLOAT3 m_eye{};
    SceneOptions m_options;
    float m_time = 0.f;
    float m_objectTime=0.f, m_previousObjectOffset=0.f;
    bool m_temporalMode=false, m_animateObject=true, m_motionValid=false;
    uint32_t m_storageFiles = 0;
    uint64_t m_storageBytes = 0;
    int m_renderMode = RenderFeatureNormalMapping | RenderFeatureDisplacement;
    unsigned m_lightMask = 7;
    int m_shadowMode = 1; // 0 off, 1 PCF, 2 cascade colors, 3 single comparison
    bool m_uvEffectsEnabled = false;
};
