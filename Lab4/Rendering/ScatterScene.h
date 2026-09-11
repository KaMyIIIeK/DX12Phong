#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <wrl.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <cstdint>
#include <string>
#include <vector>

#include "SceneObjectManager.h"

class ScatterScene
{
public:
    bool Initialize(ID3D12Device* device, ID3D12CommandQueue* queue,
                    DXGI_FORMAT backBufferFormat, uint32_t width, uint32_t height,
                    const std::string& meshPath);
    void Shutdown();
    void OnResize(ID3D12Device* device, uint32_t width, uint32_t height);
    void RecordCommands(ID3D12GraphicsCommandList* cmdList,
                        const DirectX::XMFLOAT4X4& view,
                        const DirectX::XMFLOAT4X4& proj,
                        const DirectX::XMFLOAT3& eye,
                        D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv,
                        D3D12_VIEWPORT viewport,
                        D3D12_RECT scissorRect);

    void SetFrustumCulling(bool enabled) { m_useFrustum = enabled; }
    void SetOctreeCulling(bool enabled) { m_useOctree = enabled; }
    bool FrustumCullingEnabled() const { return m_useFrustum; }
    bool OctreeCullingEnabled() const { return m_useOctree; }
    uint32_t LastVisibleCount() const { return m_lastVisible; }

private:
    struct alignas(256) SceneCB
    {
        DirectX::XMFLOAT4X4 ViewProj{};
        DirectX::XMFLOAT4 EyePos{};
        DirectX::XMFLOAT4 LightDirection{-0.5f, -1.f, -0.4f, 0.f};
    };

    struct MeshGpu
    {
        Microsoft::WRL::ComPtr<ID3D12Resource> VertexBuffer;
        Microsoft::WRL::ComPtr<ID3D12Resource> IndexBuffer;
        D3D12_VERTEX_BUFFER_VIEW VBV{};
        D3D12_INDEX_BUFFER_VIEW IBV{};
        uint32_t IndexCount = 0;
        DirectX::XMFLOAT4 BaseColor{0.72f, 0.62f, 0.42f, 1.f};
    };

    bool BuildShaders();
    bool BuildRootSignature(ID3D12Device* device);
    bool BuildPSO(ID3D12Device* device, DXGI_FORMAT format);
    bool BuildGeometry(ID3D12Device* device, ID3D12CommandQueue* queue);
    bool BuildDepth(ID3D12Device* device, uint32_t width, uint32_t height);
    bool BuildSceneCB(ID3D12Device* device);

    SceneObjectManager m_scene;
    MeshGpu m_mesh;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
    Microsoft::WRL::ComPtr<ID3DBlob> m_vs, m_ps;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_sceneCB;
    uint8_t* m_mappedSceneCB = nullptr;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_depth;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
    std::vector<uint32_t> m_visible;
    bool m_useFrustum = true;
    bool m_useOctree = true;
    uint32_t m_lastVisible = 0;
};
