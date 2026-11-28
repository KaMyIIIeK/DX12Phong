#include "ScatterScene.h"
#include "AssetPath.h"
#include "Dx12Helpers.h"
#include <cstring>
#include <stdexcept>
#include <iterator>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

bool ScatterScene::Initialize(ID3D12Device* device, ID3D12CommandQueue* queue,
                              DXGI_FORMAT format, uint32_t width, uint32_t height,
                              const std::string& meshPath)
{
    if (!m_scene.Initialize(ResolveAsset(meshPath))) return false;
    m_scene.BuildOctree();
    if (!BuildShaders()) return false;
    if (!BuildRootSignature(device)) return false;
    if (!BuildPSO(device, format)) return false;
    if (!BuildGeometry(device, queue)) return false;
    if (!BuildDepth(device, width, height)) return false;
    if (!BuildSceneCB(device)) return false;
    return true;
}

void ScatterScene::Shutdown()
{
    if (m_mappedSceneCB && m_sceneCB) { m_sceneCB->Unmap(0, nullptr); m_mappedSceneCB = nullptr; }
}

void ScatterScene::OnResize(ID3D12Device* device, uint32_t width, uint32_t height)
{
    m_depth.Reset();
    BuildDepth(device, width, height);
}

void ScatterScene::RecordCommands(ID3D12GraphicsCommandList* cmdList,
                                  const XMFLOAT4X4& view, const XMFLOAT4X4& proj,
                                  const XMFLOAT3& eye,
                                  D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv,
                                  D3D12_VIEWPORT viewport, D3D12_RECT scissorRect)
{
    XMFLOAT4X4 viewProj{};
    XMStoreFloat4x4(&viewProj, XMLoadFloat4x4(&view) * XMLoadFloat4x4(&proj));
    m_scene.GetVisibleIndices(viewProj, m_useFrustum, m_useOctree, m_visible);
    m_lastVisible = static_cast<uint32_t>(m_visible.size());

    SceneCB cb{};
    cb.ViewProj = viewProj;
    cb.EyePos = {eye.x, eye.y, eye.z, 1.f};
    std::memcpy(m_mappedSceneCB, &cb, sizeof(cb));

    const auto dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
    cmdList->OMSetRenderTargets(1, &backBufferRtv, FALSE, &dsv);
    const float clear[4] = {0.18f, 0.22f, 0.33f, 1.f};
    cmdList->ClearRenderTargetView(backBufferRtv, clear, 0, nullptr);
    cmdList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.f, 0, 0, nullptr);
    cmdList->RSSetViewports(1, &viewport);
    cmdList->RSSetScissorRects(1, &scissorRect);
    cmdList->SetPipelineState(m_pso.Get());
    cmdList->SetGraphicsRootSignature(m_rootSig.Get());
    cmdList->SetGraphicsRootConstantBufferView(0, m_sceneCB->GetGPUVirtualAddress());
    cmdList->SetGraphicsRoot32BitConstants(2, 4, &m_mesh.BaseColor, 0);
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmdList->IASetVertexBuffers(0, 1, &m_mesh.VBV);
    cmdList->IASetIndexBuffer(&m_mesh.IBV);

    const auto& instances = m_scene.GetInstances();
    for (uint32_t index : m_visible)
    {
        cmdList->SetGraphicsRoot32BitConstants(1, 16, &instances[index].World, 0);
        cmdList->DrawIndexedInstanced(m_mesh.IndexCount, 1, 0, 0, 0);
    }
}

bool ScatterScene::BuildShaders()
{
    UINT flags = 0;
#if defined(_DEBUG)
    flags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
    const std::wstring path = ToWide(ResolveAsset("Shaders/ScatterScene.hlsl"));
    auto compile = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& blob)
    {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
            entry, target, flags, 0, &blob, &errors);
        if (FAILED(hr))
        {
            if (errors) throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));
            dx12::ThrowIfFailed(hr, entry);
        }
        return true;
    };
    return compile("VS", "vs_5_0", m_vs) && compile("PS", "ps_5_0", m_ps);
}

bool ScatterScene::BuildRootSignature(ID3D12Device* device)
{
    D3D12_ROOT_PARAMETER params[3]{};
    dx12::SetRootCbv(params[0], 0, D3D12_SHADER_VISIBILITY_ALL);
    dx12::SetRootConstants(params[1], 1, 16, D3D12_SHADER_VISIBILITY_VERTEX);
    dx12::SetRootConstants(params[2], 2, 4, D3D12_SHADER_VISIBILITY_PIXEL);
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = static_cast<UINT>(std::size(params));
    desc.pParameters = params;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    return dx12::CreateRootSignature(device, desc, m_rootSig);
}

bool ScatterScene::BuildPSO(ID3D12Device* device, DXGI_FORMAT format)
{
    D3D12_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,24,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"TANGENT",0,DXGI_FORMAT_R32G32B32_FLOAT,0,32,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
    };

    D3D12_RASTERIZER_DESC raster{};
    raster.FillMode = D3D12_FILL_MODE_SOLID;
    raster.CullMode = D3D12_CULL_MODE_NONE;
    raster.FrontCounterClockwise = FALSE;
    raster.DepthClipEnable = TRUE;

    D3D12_RENDER_TARGET_BLEND_DESC rt{};
    rt.SrcBlend = D3D12_BLEND_ONE; rt.DestBlend = D3D12_BLEND_ZERO; rt.BlendOp = D3D12_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D12_BLEND_ONE; rt.DestBlendAlpha = D3D12_BLEND_ZERO; rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    D3D12_BLEND_DESC blend{}; blend.RenderTarget[0] = rt;

    D3D12_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    depth.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = m_rootSig.Get();
    pso.VS = dx12::ShaderBytecode(m_vs.Get());
    pso.PS = dx12::ShaderBytecode(m_ps.Get());
    pso.BlendState = blend;
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState = raster;
    pso.DepthStencilState = depth;
    pso.InputLayout = {layout, static_cast<UINT>(std::size(layout))};
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = format;
    pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pso.SampleDesc = {1, 0};
    dx12::ThrowIfFailed(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_pso)), "scatter PSO");
    return true;
}

bool ScatterScene::BuildGeometry(ID3D12Device* device, ID3D12CommandQueue* queue)
{
    const MeshData& mesh = m_scene.GetMesh();
    if (mesh.Vertices.empty() || mesh.Indices.empty()) return false;
    if (!mesh.SubMeshes.empty())
    {
        const auto& mat = mesh.SubMeshes.front().Material;
        m_mesh.BaseColor = {mat.Kd.x, mat.Kd.y, mat.Kd.z, 1.f};
    }
    m_mesh.IndexCount = static_cast<uint32_t>(mesh.Indices.size());

    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    dx12::ThrowIfFailed(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "scatter upload allocator");
    dx12::ThrowIfFailed(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "scatter upload list");

    ComPtr<ID3D12Resource> vbUpload, ibUpload;
    const UINT64 vbSize = static_cast<UINT64>(mesh.Vertices.size()) * sizeof(MeshVertex);
    const UINT64 ibSize = static_cast<UINT64>(mesh.Indices.size()) * sizeof(uint32_t);
    m_mesh.VertexBuffer = dx12::CreateDefaultBuffer(device, list.Get(), mesh.Vertices.data(), vbSize, vbUpload);
    m_mesh.IndexBuffer = dx12::CreateDefaultBuffer(device, list.Get(), mesh.Indices.data(), ibSize, ibUpload);
    m_mesh.VBV = {m_mesh.VertexBuffer->GetGPUVirtualAddress(), static_cast<UINT>(vbSize), sizeof(MeshVertex)};
    m_mesh.IBV = {m_mesh.IndexBuffer->GetGPUVirtualAddress(), static_cast<UINT>(ibSize), DXGI_FORMAT_R32_UINT};
    dx12::ExecuteAndWait(device, queue, list.Get());
    return true;
}

bool ScatterScene::BuildDepth(ID3D12Device* device, uint32_t width, uint32_t height)
{
    if (!m_dsvHeap)
    {
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        heap.NumDescriptors = 1;
        dx12::ThrowIfFailed(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_dsvHeap)), "scatter DSV heap");
    }
    auto hp = dx12::HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
    auto desc = dx12::Texture2DDesc(width, height, DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
    D3D12_CLEAR_VALUE clear{};
    clear.Format = DXGI_FORMAT_D32_FLOAT;
    clear.DepthStencil.Depth = 1.f;
    dx12::ThrowIfFailed(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear, IID_PPV_ARGS(&m_depth)), "scatter depth");
    device->CreateDepthStencilView(m_depth.Get(), nullptr, m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
    return true;
}

bool ScatterScene::BuildSceneCB(ID3D12Device* device)
{
    auto hp = dx12::HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
    auto desc = dx12::BufferDesc(dx12::AlignConstantBufferSize(sizeof(SceneCB)));
    dx12::ThrowIfFailed(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_sceneCB)), "scatter CB");
    D3D12_RANGE range{0,0};
    return SUCCEEDED(m_sceneCB->Map(0, &range, reinterpret_cast<void**>(&m_mappedSceneCB)));
}
