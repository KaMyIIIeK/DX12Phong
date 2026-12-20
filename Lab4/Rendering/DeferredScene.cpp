#include "DeferredScene.h"
#include "DirectStorageReader.h"
#include "GBuffer.h"
#include "ObjLoader.h"
#include "ImageLoader.h"
#include "AssetPath.h"
#include "Dx12Helpers.h"
#include <cstring>
#include <cmath>
#include <algorithm>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace
{
    constexpr int kMaterialConstantCount = 8;

    XMMATRIX BuildSceneWorldMatrix(const DeferredScene::SceneOptions& options)
    {
        return XMMatrixScaling(options.SceneScale, options.SceneScale, options.SceneScale)
             * XMMatrixTranslation(options.SceneOffset.x, options.SceneOffset.y, options.SceneOffset.z);
    }

    bool HasUvEffectsConfigured(const DeferredScene::SceneOptions& options)
    {
        return options.UvTiling.x != 1.f
            || options.UvTiling.y != 1.f
            || options.UvScrollRate.x != 0.f
            || options.UvScrollRate.y != 0.f;
    }

    XMFLOAT4 BuildUvTransform(const DeferredScene::SceneOptions& options, float time, bool uvEffectsEnabled)
    {
        if (!uvEffectsEnabled)
            return {0.f, 0.f, 1.f, 1.f};

        const float uvOffsetX = std::fmod(time * options.UvScrollRate.x, 1.f);
        const float uvOffsetY = std::fmod(time * options.UvScrollRate.y, 1.f);
        return {uvOffsetX, uvOffsetY, options.UvTiling.x, options.UvTiling.y};
    }

    XMFLOAT4 BuildTessellationParams(bool useTessellation)
    {
        return useTessellation
            ? XMFLOAT4{1.f, 6.f, 0.5f, 15.f}
            : XMFLOAT4{1.f, 1.f, 1.f, 1.f};
    }

    XMFLOAT3 NormalizeOrFallback(const XMFLOAT3& v, const XMFLOAT3& fallback)
    {
        const XMVECTOR vec = XMLoadFloat3(&v);
        if (XMVectorGetX(XMVector3LengthSq(vec)) < 1e-6f)
            return fallback;

        XMFLOAT3 out{};
        XMStoreFloat3(&out, XMVector3Normalize(vec));
        return out;
    }
}

bool DeferredScene::Initialize(ID3D12Device* device, ID3D12CommandQueue* cmdQueue,
                                DXGI_FORMAT backBufferFmt, uint32_t width, uint32_t height,
                                const SceneOptions& options)
{
    m_options = options;
    m_options.MeshPath = ResolveAsset(m_options.MeshPath);
    m_uvEffectsEnabled = HasUvEffectsConfigured(m_options);
    if (m_options.MeshPath.empty())
        return false;
    if (m_options.EnableMeshPipeline)
    {
        MeshletPipeline::CheckSupport(device);
        m_meshlets = std::make_unique<MeshletPipeline>();
    }
    if (m_options.Lights.empty())
    {
        SceneLight fallbackLight{};
        fallbackLight.Direction = {0.4f, -1.f, 0.3f};
        fallbackLight.Intensity = 1.8f;
        m_options.Lights.push_back(fallbackLight);
    }

    XMStoreFloat4x4(&m_view, XMMatrixIdentity());
    XMStoreFloat4x4(&m_proj, XMMatrixIdentity());

    ComPtr<ID3D12CommandAllocator> uploadAlloc;
    ComPtr<ID3D12GraphicsCommandList> uploadList;
    dx12::ThrowIfFailed(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&uploadAlloc)), "deferred upload alloc");
    dx12::ThrowIfFailed(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, uploadAlloc.Get(), nullptr, IID_PPV_ARGS(&uploadList)), "deferred upload list");

    std::vector<ComPtr<ID3D12Resource>> uploads;

    if (!BuildShaders(device)) return false;
    if (!BuildRootSignature(device)) return false;
    if (!BuildSceneGeometry(device, uploadList.Get(), uploads)) return false;
    if (m_options.EnableWater && !BuildWaterGeometry(device, uploadList.Get(), uploads)) return false;
    if (!BuildConstantBuffers(device)) return false;

    m_gBuffer = std::make_unique<GBuffer>();
    m_gBuffer->Initialize(device, width, height);
    if (!InitializeShadows(device)) return false;
    if (!BuildLightingSrvHeap(device)) return false;

    if (!BuildPSOs(device, backBufferFmt)) return false;

    dx12::ExecuteAndWait(device, cmdQueue, uploadList.Get());
    return true;
}

void DeferredScene::Shutdown()
{
    if (m_mappedPassCB) { m_passCB->Unmap(0, nullptr); m_mappedPassCB = nullptr; }
    if (m_mappedLightCB) { m_lightCB->Unmap(0, nullptr); m_mappedLightCB = nullptr; }
    ShutdownShadows();
    m_lightingSrvHeap.Reset();
    if (m_gBuffer) { m_gBuffer->Shutdown(); m_gBuffer.reset(); }
}

void DeferredScene::OnResize(ID3D12Device* device, uint32_t width, uint32_t height)
{
    if (m_gBuffer)
    {
        m_gBuffer->Resize(device, width, height);
        BuildLightingSrvHeap(device);
    }
}

void DeferredScene::SetCamera(const XMFLOAT4X4& view, const XMFLOAT4X4& proj, const XMFLOAT3& eye)
{
    m_view = view; m_proj = proj; m_eye = eye;
}

void DeferredScene::RecordCommands(ID3D12GraphicsCommandList* cmdList,
                                    D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv,
                                    D3D12_VIEWPORT vp, D3D12_RECT sr, float dt)
{
    UpdateLightConstants(dt);
    UpdatePassConstants((uint32_t)vp.Width, (uint32_t)vp.Height);
    if (m_options.EnableShadows && m_shadowMode != 0) RenderShadowMaps(cmdList);

    cmdList->RSSetViewports(1, &vp);
    cmdList->RSSetScissorRects(1, &sr);

    // Geometry pass (GBuffer)
    m_gBuffer->TransitionToWrite(cmdList);
    m_gBuffer->TransitionDepthToWrite(cmdList);
    m_gBuffer->BindForGeometryPass(cmdList);

    ComPtr<ID3D12GraphicsCommandList6> meshCommands;
    if (m_meshlets && m_meshlets->Enabled())
    {
        dx12::ThrowIfFailed(cmdList->QueryInterface(IID_PPV_ARGS(&meshCommands)), "Mesh shader command list");
        m_meshlets->Bind(cmdList, m_vbv.BufferLocation);
    }
    else
    {
        cmdList->SetGraphicsRootSignature(m_rootSig.Get());
        cmdList->SetPipelineState(m_geometryPSO.Get());
        cmdList->IASetPrimitiveTopology(m_options.UseTessellation
            ? D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->IASetVertexBuffers(0, 1, &m_vbv);
        cmdList->IASetIndexBuffer(&m_ibv);
    }

    cmdList->SetGraphicsRootConstantBufferView(0, m_passCB->GetGPUVirtualAddress());
    ID3D12DescriptorHeap* texHeaps[] = {m_textureHeap.Get()};
    cmdList->SetDescriptorHeaps(1, texHeaps);

    auto heapBase = m_textureHeap->GetGPUDescriptorHandleForHeapStart();
    auto srvAt = [&](uint32_t slot) {
        D3D12_GPU_DESCRIPTOR_HANDLE h = heapBase;
        h.ptr += (UINT64)slot * m_srvStride;
        return h;
    };

    const auto* selected = m_meshlets && m_meshlets->Single() ? &m_meshlets->Selected() : nullptr;
    for (size_t itemIndex=0; itemIndex<m_drawItems.size(); ++itemIndex)
    {
        const DrawItem& item=m_drawItems[itemIndex];
        if (item.TemporalDemo && !m_temporalMode) continue;
        if (selected && (selected->FirstIndex < item.StartIndexLocation ||
            selected->FirstIndex - item.StartIndexLocation >= item.IndexCount))
            continue;
        cmdList->SetGraphicsRootDescriptorTable(1, srvAt(item.TextureIndex));
        cmdList->SetGraphicsRootDescriptorTable(5, srvAt(item.NormalTextureIndex));
        cmdList->SetGraphicsRootDescriptorTable(6, srvAt(item.DisplacementTextureIndex));
        MaterialConstants material=item.Material;
        material.SurfaceParams.z=item.TemporalDemo ? 1.f : 0.f;
        cmdList->SetGraphicsRoot32BitConstants(2, kMaterialConstantCount, &material, 0);
        if (meshCommands)
            m_meshlets->Draw(meshCommands.Get(), itemIndex);
        else
            cmdList->DrawIndexedInstanced(selected ? selected->Triangles * 3 : item.IndexCount, 1,
                selected ? selected->FirstIndex : item.StartIndexLocation, 0, 0);
    }

    // Lighting pass (back buffer)
    m_gBuffer->TransitionToRead(cmdList);
    m_gBuffer->TransitionDepthToRead(cmdList);

    const float clearColor[4] = {
        m_options.ClearColor.x,
        m_options.ClearColor.y,
        m_options.ClearColor.z,
        1.f
    };
    cmdList->OMSetRenderTargets(1, &backBufferRtv, TRUE, nullptr);
    // Fullscreen lighting writes every pixel, including the background.

    cmdList->SetGraphicsRootSignature(nullptr); // Invalidate tables belonging to the geometry heap.
    cmdList->SetPipelineState(m_lightingPSO.Get());
    cmdList->SetGraphicsRootSignature(m_rootSig.Get());
    cmdList->SetGraphicsRootConstantBufferView(0, m_passCB->GetGPUVirtualAddress());
    cmdList->SetGraphicsRootConstantBufferView(3, m_lightCB->GetGPUVirtualAddress());

    ID3D12DescriptorHeap* gbHeaps[] = {m_lightingSrvHeap.Get()};
    cmdList->SetDescriptorHeaps(1, gbHeaps);
    cmdList->SetGraphicsRootDescriptorTable(4, m_lightingSrvHeap->GetGPUDescriptorHandleForHeapStart());
    cmdList->SetGraphicsRootDescriptorTable(7, m_shadowMapSrvGpu);
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmdList->DrawInstanced(3, 1, 0, 0);

    if (m_options.EnableWater && m_waterIndexCount > 0)
    {
        D3D12_CPU_DESCRIPTOR_HANDLE dsvRO = m_gBuffer->GetDsvReadOnly();
        cmdList->OMSetRenderTargets(1, &backBufferRtv, FALSE, &dsvRO);
        cmdList->SetPipelineState(m_waterPSO.Get());
        cmdList->SetGraphicsRootSignature(m_rootSig.Get());
        cmdList->SetGraphicsRootConstantBufferView(0, m_passCB->GetGPUVirtualAddress());

        ID3D12DescriptorHeap* wHeaps[] = {m_textureHeap.Get()};
        cmdList->SetDescriptorHeaps(1, wHeaps);
        auto base = m_textureHeap->GetGPUDescriptorHandleForHeapStart();
        cmdList->SetGraphicsRootDescriptorTable(1, base);
        cmdList->SetGraphicsRootDescriptorTable(5, base);
        cmdList->SetGraphicsRootDescriptorTable(6, base);

        const float dummyMat[8] = {1.f, 1.f, 1.f, 1.f, 0.18f, 32.f, 0.f, 0.f};
        cmdList->SetGraphicsRoot32BitConstants(2, kMaterialConstantCount, dummyMat, 0);
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
        cmdList->IASetVertexBuffers(0, 1, &m_waterVBV);
        cmdList->IASetIndexBuffer(&m_waterIBV);
        cmdList->DrawIndexedInstanced(m_waterIndexCount, 1, 0, 0, 0);
    }

    m_gBuffer->TransitionDepthToWrite(cmdList);
}

bool DeferredScene::BuildShaders(ID3D12Device*)
{
    UINT flags = 0;
#if defined(_DEBUG)
    flags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
    ComPtr<ID3DBlob> errors;
    std::wstring sp = ToWide(ResolveAsset("Shaders/DeferredScene.hlsl"));

    auto compile = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& blob) -> bool {
        errors.Reset();
        HRESULT hr = D3DCompileFromFile(sp.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                        entry, target, flags, 0, &blob, &errors);
        if (FAILED(hr)) { if (errors) throw std::runtime_error((const char*)errors->GetBufferPointer()); dx12::ThrowIfFailed(hr, entry); }
        return true;
    };

    return compile("GeometryVS", "vs_5_0", m_geometryVS)
        && compile("GeometryFlatVS", "vs_5_0", m_geometryFlatVS)
        && compile("ShadowVS", "vs_5_0", m_shadowVS)
        && compile("GeometryHS", "hs_5_0", m_hullShader)
        && compile("GeometryDS", "ds_5_0", m_domainShader)
        && compile("GeometryPS", "ps_5_0", m_geometryPS)
        && compile("LightingVS", "vs_5_0", m_lightingVS)
        && compile("LightingPS", "ps_5_0", m_lightingPS)
        && compile("WaterVS", "vs_5_0", m_waterVS)
        && compile("WaterHS", "hs_5_0", m_waterHS)
        && compile("WaterDS", "ds_5_0", m_waterDS)
        && compile("WaterPS", "ps_5_0", m_waterPS)
        && [&]() {
            m_inputLayout[0] = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
            m_inputLayout[1] = {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
            m_inputLayout[2] = {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
            m_inputLayout[3] = {"TANGENT", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
            m_inputLayout[4] = {"DISPWEIGHT", 0, DXGI_FORMAT_R32_FLOAT, 0, 44, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
            return true;
        }();
}

bool DeferredScene::BuildRootSignature(ID3D12Device* device)
{
    D3D12_DESCRIPTOR_RANGE texRange = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);
    D3D12_DESCRIPTOR_RANGE gbRange = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, GBuffer::SrvCount, 3);
    D3D12_DESCRIPTOR_RANGE normRange = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1);
    D3D12_DESCRIPTOR_RANGE dispRange = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2);
    D3D12_DESCRIPTOR_RANGE shadowRange = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 6);

    D3D12_ROOT_PARAMETER params[8]{};
    dx12::SetRootCbv(params[0], 0);
    dx12::SetRootTable(params[1], texRange, D3D12_SHADER_VISIBILITY_PIXEL);
    dx12::SetRootConstants(params[2], 2, 8, D3D12_SHADER_VISIBILITY_ALL);
    dx12::SetRootCbv(params[3], 1, D3D12_SHADER_VISIBILITY_PIXEL);
    dx12::SetRootTable(params[4], gbRange, D3D12_SHADER_VISIBILITY_PIXEL);
    dx12::SetRootTable(params[5], normRange, D3D12_SHADER_VISIBILITY_PIXEL);
    dx12::SetRootTable(params[6], dispRange, D3D12_SHADER_VISIBILITY_ALL);
    dx12::SetRootTable(params[7], shadowRange, D3D12_SHADER_VISIBILITY_PIXEL);

    D3D12_STATIC_SAMPLER_DESC samplers[2]{
        dx12::StaticSampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_SHADER_VISIBILITY_ALL),
        dx12::ShadowComparisonSampler(1),
    };

    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = static_cast<UINT>(_countof(params)); desc.pParameters = params;
    desc.NumStaticSamplers = static_cast<UINT>(_countof(samplers)); desc.pStaticSamplers = samplers;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    if (!dx12::CreateRootSignature(device, desc, m_rootSig))
        return false;
    if (m_meshlets && !m_meshlets->BuildRootSignature(device, desc))
        return false;

    D3D12_ROOT_PARAMETER shadowParams[2]{};
    dx12::SetRootCbv(shadowParams[0], 0, D3D12_SHADER_VISIBILITY_VERTEX);
    dx12::SetRootConstants(shadowParams[1], 3, 1, D3D12_SHADER_VISIBILITY_VERTEX);

    D3D12_ROOT_SIGNATURE_DESC shadowDesc{};
    shadowDesc.NumParameters = static_cast<UINT>(_countof(shadowParams));
    shadowDesc.pParameters = shadowParams;
    shadowDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    return dx12::CreateRootSignature(device, shadowDesc, m_shadowRootSig);
}

bool DeferredScene::BuildPSOs(ID3D12Device* device, DXGI_FORMAT backBufferFmt)
{
    D3D12_RASTERIZER_DESC raster{};
    raster.FillMode = D3D12_FILL_MODE_SOLID; raster.CullMode = D3D12_CULL_MODE_NONE;
    raster.FrontCounterClockwise = TRUE; raster.DepthClipEnable = TRUE;

    const D3D12_RENDER_TARGET_BLEND_DESC noBlend = {
        FALSE, FALSE,
        D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD,
        D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD,
        D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL
    };
    D3D12_BLEND_DESC blendOff{};
    for (auto& rt : blendOff.RenderTarget) rt = noBlend;

    D3D12_DEPTH_STENCIL_DESC geoDepth{};
    geoDepth.DepthEnable = TRUE; geoDepth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    geoDepth.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC geoPso{};
    geoPso.pRootSignature = m_rootSig.Get();
    geoPso.VS = m_options.UseTessellation
        ? D3D12_SHADER_BYTECODE{m_geometryVS->GetBufferPointer(), m_geometryVS->GetBufferSize()}
        : D3D12_SHADER_BYTECODE{m_geometryFlatVS->GetBufferPointer(), m_geometryFlatVS->GetBufferSize()};
    if (m_options.UseTessellation)
    {
        geoPso.HS = {m_hullShader->GetBufferPointer(), m_hullShader->GetBufferSize()};
        geoPso.DS = {m_domainShader->GetBufferPointer(), m_domainShader->GetBufferSize()};
    }
    geoPso.PS = {m_geometryPS->GetBufferPointer(), m_geometryPS->GetBufferSize()};
    geoPso.BlendState = blendOff; geoPso.SampleMask = UINT_MAX;
    geoPso.RasterizerState = raster; geoPso.DepthStencilState = geoDepth;
    geoPso.InputLayout = {m_inputLayout, 5};
    geoPso.PrimitiveTopologyType = m_options.UseTessellation
        ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH
        : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    geoPso.NumRenderTargets = GBuffer::TargetCount;
    geoPso.RTVFormats[0] = m_gBuffer->GetAlbedoSpecFormat();
    geoPso.RTVFormats[1] = m_gBuffer->GetNormalFormat();
    geoPso.RTVFormats[2] = m_gBuffer->GetVelocityFormat();
    geoPso.DSVFormat = m_gBuffer->GetDepthStencilFormat();
    geoPso.SampleDesc = {1, 0};
    dx12::ThrowIfFailed(device->CreateGraphicsPipelineState(&geoPso, IID_PPV_ARGS(&m_geometryPSO)), "Geometry PSO");
    if (m_meshlets) m_meshlets->BuildPipeline(device, geoPso);

    D3D12_RASTERIZER_DESC shadowRaster = raster;
    shadowRaster.DepthBias = 2500;
    shadowRaster.SlopeScaledDepthBias = 2.f;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC shadowPso{};
    shadowPso.pRootSignature = m_shadowRootSig.Get();
    shadowPso.VS = {m_shadowVS->GetBufferPointer(), m_shadowVS->GetBufferSize()};
    shadowPso.BlendState = blendOff;
    shadowPso.SampleMask = UINT_MAX;
    shadowPso.RasterizerState = shadowRaster;
    shadowPso.DepthStencilState = geoDepth;
    shadowPso.InputLayout = {m_inputLayout, 5};
    shadowPso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    shadowPso.NumRenderTargets = 0;
    shadowPso.DSVFormat = GetShadowDsvFormat();
    shadowPso.SampleDesc = {1, 0};
    dx12::ThrowIfFailed(device->CreateGraphicsPipelineState(&shadowPso, IID_PPV_ARGS(&m_shadowPSO)), "Shadow PSO");

    D3D12_DEPTH_STENCIL_DESC noDepth{};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC litPso{};
    litPso.pRootSignature = m_rootSig.Get();
    litPso.VS = {m_lightingVS->GetBufferPointer(), m_lightingVS->GetBufferSize()};
    litPso.PS = {m_lightingPS->GetBufferPointer(), m_lightingPS->GetBufferSize()};
    litPso.BlendState = blendOff; litPso.SampleMask = UINT_MAX;
    litPso.RasterizerState = raster; litPso.DepthStencilState = noDepth;
    litPso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    litPso.NumRenderTargets = 1; litPso.RTVFormats[0] = backBufferFmt;
    litPso.DSVFormat = DXGI_FORMAT_UNKNOWN; litPso.SampleDesc = {1, 0};
    dx12::ThrowIfFailed(device->CreateGraphicsPipelineState(&litPso, IID_PPV_ARGS(&m_lightingPSO)), "Lighting PSO");

    D3D12_RENDER_TARGET_BLEND_DESC waterBlend{};
    waterBlend.BlendEnable = TRUE;
    waterBlend.SrcBlend = D3D12_BLEND_SRC_ALPHA; waterBlend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; waterBlend.BlendOp = D3D12_BLEND_OP_ADD;
    waterBlend.SrcBlendAlpha = D3D12_BLEND_ONE; waterBlend.DestBlendAlpha = D3D12_BLEND_ZERO; waterBlend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    waterBlend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    D3D12_BLEND_DESC wBlend{}; wBlend.RenderTarget[0] = waterBlend;

    D3D12_DEPTH_STENCIL_DESC wDepth{};
    wDepth.DepthEnable = TRUE; wDepth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    wDepth.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC waterPso{};
    waterPso.pRootSignature = m_rootSig.Get();
    waterPso.VS = {m_waterVS->GetBufferPointer(), m_waterVS->GetBufferSize()};
    waterPso.HS = {m_waterHS->GetBufferPointer(), m_waterHS->GetBufferSize()};
    waterPso.DS = {m_waterDS->GetBufferPointer(), m_waterDS->GetBufferSize()};
    waterPso.PS = {m_waterPS->GetBufferPointer(), m_waterPS->GetBufferSize()};
    waterPso.BlendState = wBlend; waterPso.SampleMask = UINT_MAX;
    waterPso.RasterizerState = raster; waterPso.DepthStencilState = wDepth;
    waterPso.InputLayout = {m_inputLayout, 5};
    waterPso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
    waterPso.NumRenderTargets = 1; waterPso.RTVFormats[0] = backBufferFmt;
    waterPso.DSVFormat = m_gBuffer->GetDepthStencilFormat(); waterPso.SampleDesc = {1, 0};
    dx12::ThrowIfFailed(device->CreateGraphicsPipelineState(&waterPso, IID_PPV_ARGS(&m_waterPSO)), "Water PSO");
    return true;
}

bool DeferredScene::BuildLightingSrvHeap(ID3D12Device* device)
{
    if (!m_gBuffer)
        return false;

    m_lightingSrvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.NumDescriptors = GBuffer::SrvCount + 1u;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    dx12::ThrowIfFailed(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_lightingSrvHeap)), "Deferred lighting SRV heap");

    D3D12_CPU_DESCRIPTOR_HANDLE dst = m_lightingSrvHeap->GetCPUDescriptorHandleForHeapStart();
    m_gBuffer->WriteSrvs(device, dst);

    m_shadowMapSrvGpu = CreateShadowSrvInHeap(
        device,
        m_lightingSrvHeap.Get(),
        m_lightingSrvStride,
        GBuffer::SrvCount);
    return true;
}

bool DeferredScene::BuildSceneGeometry(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                                       std::vector<ComPtr<ID3D12Resource>>& uploads)
{
    auto storage = m_options.UseDirectStorage ? std::make_unique<DirectStorageReader>() : nullptr;
    MeshData model;
    if (!LoadObj(m_options.MeshPath, model, m_options.EnableNormalMapping, storage.get(),
                 m_options.EnableDisplacement))
        throw std::runtime_error("Failed to load OBJ: " + m_options.MeshPath);

    auto applyTextureOverride = [&](const std::string& requested, std::vector<std::string>& paths, int kind)
    {
        if (requested.empty()) return;
        const std::string resolved = ResolveAsset(requested);
        if (resolved.empty()) return;
        paths = {"", resolved};
        for (SubMesh& sm : model.SubMeshes)
        {
            if (kind == 0) sm.DiffuseTexIndex = 1;
            else if (kind == 1) sm.NormalTexIndex = 1;
            else sm.DisplacementTexIndex = 1;
        }
    };
    applyTextureOverride(m_options.DiffuseOverridePath, model.DiffusePaths, 0);
    applyTextureOverride(m_options.NormalOverridePath, model.NormalPaths, 1);
    applyTextureOverride(m_options.DisplacementOverridePath, model.DisplacementPaths, 2);

    if (m_options.AutoFitSize > 0.f)
    {
        const float sx = model.BoundsMax.x - model.BoundsMin.x;
        const float sy = model.BoundsMax.y - model.BoundsMin.y;
        const float sz = model.BoundsMax.z - model.BoundsMin.z;
        const float extent = std::max(sx, std::max(sy, sz));
        if (extent > 1e-5f)
        {
            m_options.SceneScale = m_options.AutoFitSize / extent;
            const XMFLOAT3 center{
                0.5f * (model.BoundsMin.x + model.BoundsMax.x),
                0.5f * (model.BoundsMin.y + model.BoundsMax.y),
                0.5f * (model.BoundsMin.z + model.BoundsMax.z)};
            m_options.SceneOffset = {
                -center.x * m_options.SceneScale,
                -center.y * m_options.SceneScale,
                -center.z * m_options.SceneScale};
        }
    }

    const uint32_t diffuseCount = static_cast<uint32_t>(model.DiffusePaths.size());
    const uint32_t normalCount = m_options.EnableNormalMapping ? static_cast<uint32_t>(model.NormalPaths.size()) : 1u;
    const uint32_t displacementCount = m_options.EnableDisplacement ? static_cast<uint32_t>(model.DisplacementPaths.size()) : 1u;
    const uint32_t total = std::max(1u, diffuseCount) + normalCount + displacementCount;

    m_srvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.NumDescriptors = total;
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    dx12::ThrowIfFailed(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_textureHeap)), "texture SRV heap");
    m_textures.resize(total);

    auto createTexture = [&](uint32_t slot, const Image& image)
    {
        m_textures[slot] = dx12::CreateTexture2D(device, image.Width, image.Height,
            DXGI_FORMAT_B8G8R8A8_TYPELESS, D3D12_RESOURCE_STATE_COPY_DEST);
        dx12::UploadTexture2D(device, cmdList, m_textures[slot].Get(), image, uploads);
    };

    const Image white{1, 1, {255, 255, 255, 255}};
    const Image flatNormal{1, 1, {255, 128, 128, 255}}; // BGRA => RGB=(128,128,255)
    const Image flatHeight{1, 1, {128, 128, 128, 255}};

    uint32_t slot = 0;
    std::vector<uint32_t> diffuseMap(std::max<size_t>(1, model.DiffusePaths.size()), 0);
    createTexture(slot, white);
    diffuseMap[0] = slot++;
    for (size_t i = 1; i < model.DiffusePaths.size(); ++i)
    {
        Image image;
        if (LoadImage(model.DiffusePaths[i], image, storage.get())) createTexture(slot, image);
        else { m_textures[slot] = m_textures[diffuseMap[0]]; }
        diffuseMap[i] = slot++;
    }

    const uint32_t normalFallback = slot;
    createTexture(slot++, flatNormal);
    std::vector<uint32_t> normalMap(std::max<size_t>(1, model.NormalPaths.size()), normalFallback);
    if (m_options.EnableNormalMapping)
    {
        for (size_t i = 1; i < model.NormalPaths.size(); ++i)
        {
            Image image;
            if (LoadImage(model.NormalPaths[i], image, storage.get())) createTexture(slot, image);
            else m_textures[slot] = m_textures[normalFallback];
            normalMap[i] = slot++;
        }
    }

    const uint32_t displacementFallback = slot;
    createTexture(slot++, flatHeight);
    std::vector<uint32_t> displacementMap(std::max<size_t>(1, model.DisplacementPaths.size()), displacementFallback);
    if (m_options.EnableDisplacement)
    {
        for (size_t i = 1; i < model.DisplacementPaths.size(); ++i)
        {
            Image image;
            if (LoadImage(model.DisplacementPaths[i], image, storage.get())) createTexture(slot, image);
            else m_textures[slot] = m_textures[displacementFallback];
            displacementMap[i] = slot++;
        }
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Texture2D.MipLevels = 1;
    auto handle = m_textureHeap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < slot; ++i)
    {
        srv.Format = i < normalFallback ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
        device->CreateShaderResourceView(m_textures[i].Get(), &srv, handle);
        handle.ptr += m_srvStride;
    }

    m_drawItems.clear();
    for (const SubMesh& sm : model.SubMeshes)
    {
        if (sm.IndexCount == 0) continue;
        DrawItem item{};
        item.IndexCount = sm.IndexCount;
        item.StartIndexLocation = sm.IndexStart;
        item.TextureIndex = sm.DiffuseTexIndex < diffuseMap.size() ? diffuseMap[sm.DiffuseTexIndex] : diffuseMap[0];
        item.NormalTextureIndex = (m_options.EnableNormalMapping && sm.NormalTexIndex < normalMap.size()) ? normalMap[sm.NormalTexIndex] : normalFallback;
        item.DisplacementTextureIndex = (m_options.EnableDisplacement && sm.DisplacementTexIndex < displacementMap.size()) ? displacementMap[sm.DisplacementTexIndex] : displacementFallback;
        const float ks = (sm.Material.Ks.x + sm.Material.Ks.y + sm.Material.Ks.z) / 3.f;
        item.Material.BaseColor = {sm.Material.Kd.x, sm.Material.Kd.y, sm.Material.Kd.z, 1.f};
        item.Material.SurfaceParams = {std::max(0.04f, ks), std::clamp(sm.Material.Ns, 8.f, 128.f), 0.f, 0.f};
        m_drawItems.push_back(item);
    }

    // One small independent cube demonstrates object motion in the TAA scene.
    if (m_options.EnableShadows && !m_options.UseTessellation)
    {
        const XMFLOAT3 center{-5.2f,1.7f,-2.5f};
        const float h=.25f;
        const XMFLOAT3 normals[6]={{0,0,-1},{0,0,1},{-1,0,0},{1,0,0},{0,1,0},{0,-1,0}};
        const XMFLOAT3 corners[6][4]={
            {{-h,-h,-h},{-h,h,-h},{h,h,-h},{h,-h,-h}},
            {{h,-h,h},{h,h,h},{-h,h,h},{-h,-h,h}},
            {{-h,-h,h},{-h,h,h},{-h,h,-h},{-h,-h,-h}},
            {{h,-h,-h},{h,h,-h},{h,h,h},{h,-h,h}},
            {{-h,h,-h},{-h,h,h},{h,h,h},{h,h,-h}},
            {{-h,-h,h},{-h,-h,-h},{h,-h,-h},{h,-h,h}}};
        DrawItem demo{}; demo.IndexCount=36; demo.StartIndexLocation=static_cast<uint32_t>(model.Indices.size());
        demo.TextureIndex=0; demo.NormalTextureIndex=normalFallback; demo.DisplacementTextureIndex=displacementFallback;
        demo.TemporalDemo=true; demo.Material.BaseColor={.10f,.65f,.95f,1.f}; demo.Material.SurfaceParams={.1f,32.f,0.f,0.f};
        for(uint32_t f=0;f<6;++f)
        {
            const uint32_t first=static_cast<uint32_t>(model.Vertices.size());
            for(uint32_t j=0;j<4;++j)
            {
                const auto p=corners[f][j];
                MeshVertex v{};
                v.Pos={(center.x+p.x-m_options.SceneOffset.x)/m_options.SceneScale,
                       (center.y+p.y-m_options.SceneOffset.y)/m_options.SceneScale,
                       (center.z+p.z-m_options.SceneOffset.z)/m_options.SceneScale};
                v.Normal=normals[f]; v.TexC={j==2 || j==3?1.f:0.f,j==1 || j==2?1.f:0.f};
                model.Vertices.push_back(v);
            }
            model.Indices.insert(model.Indices.end(),{first,first+1,first+2,first,first+2,first+3});
        }
        m_drawItems.push_back(demo);
    }
    const UINT64 vbSize = static_cast<UINT64>(model.Vertices.size()) * sizeof(MeshVertex);
    const UINT64 ibSize = static_cast<UINT64>(model.Indices.size()) * sizeof(uint32_t);
    ComPtr<ID3D12Resource> vbUpload, ibUpload;
    auto vertexState = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER;
    if (m_meshlets)
    {
        m_meshlets->BuildGeometry(device, cmdList, model, uploads);
        vertexState |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    }
    m_vertexBuffer = dx12::CreateDefaultBuffer(device, cmdList, model.Vertices.data(), vbSize, vbUpload, vertexState);
    m_indexBuffer = dx12::CreateDefaultBuffer(device, cmdList, model.Indices.data(), ibSize, ibUpload);
    uploads.push_back(vbUpload);
    uploads.push_back(ibUpload);
    m_vbv = {m_vertexBuffer->GetGPUVirtualAddress(), static_cast<UINT>(vbSize), sizeof(MeshVertex)};
    m_ibv = {m_indexBuffer->GetGPUVirtualAddress(), static_cast<UINT>(ibSize), DXGI_FORMAT_R32_UINT};
    m_storageFiles = storage ? storage->FileCount() : 0;
    m_storageBytes = storage ? storage->ByteCount() : 0;
    return true;
}

bool DeferredScene::BuildWaterGeometry(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                                        std::vector<ComPtr<ID3D12Resource>>& uploads)
{
    const float half = 30.f, y = 1.5f;
    const MeshVertex verts[4] = {
        {{-half, y, -half}, {0,1,0}, {0,0}, {1,0,0}},
        {{ half, y, -half}, {0,1,0}, {1,0}, {1,0,0}},
        {{-half, y,  half}, {0,1,0}, {0,1}, {1,0,0}},
        {{ half, y,  half}, {0,1,0}, {1,1}, {1,0,0}},
    };
    const uint32_t indices[6] = {0,1,2, 1,3,2};
    m_waterIndexCount = 6;

    ComPtr<ID3D12Resource> vbUp, ibUp;
    m_waterVertexBuffer = dx12::CreateDefaultBuffer(device, cmdList, verts, sizeof(verts), vbUp);
    m_waterIndexBuffer = dx12::CreateDefaultBuffer(device, cmdList, indices, sizeof(indices), ibUp);
    uploads.push_back(vbUp); uploads.push_back(ibUp);

    m_waterVBV = {m_waterVertexBuffer->GetGPUVirtualAddress(), sizeof(verts), sizeof(MeshVertex)};
    m_waterIBV = {m_waterIndexBuffer->GetGPUVirtualAddress(), sizeof(indices), DXGI_FORMAT_R32_UINT};
    return true;
}

bool DeferredScene::BuildConstantBuffers(ID3D12Device* device)
{
    auto upHP = dx12::HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
    D3D12_RANGE rr{0, 0};

    auto mkCB = [&](uint32_t sz, ComPtr<ID3D12Resource>& buf, uint8_t*& ptr) -> bool {
        auto d = dx12::BufferDesc(dx12::AlignConstantBufferSize(sz));
        dx12::ThrowIfFailed(device->CreateCommittedResource(&upHP, D3D12_HEAP_FLAG_NONE, &d,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&buf)), "CB");
        return SUCCEEDED(buf->Map(0, &rr, reinterpret_cast<void**>(&ptr)));
    };

    return mkCB(sizeof(PassConstants), m_passCB, m_mappedPassCB)
        && mkCB(sizeof(LightConstants), m_lightCB, m_mappedLightCB);
}

void DeferredScene::RenderShadowMaps(ID3D12GraphicsCommandList* cmdList)
{
    RecordShadowPass(
        cmdList,
        [&]() {
            cmdList->SetGraphicsRootSignature(m_shadowRootSig.Get());
            cmdList->SetGraphicsRootConstantBufferView(0, m_passCB->GetGPUVirtualAddress());
            cmdList->SetPipelineState(m_shadowPSO.Get());
            cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        },
        [&](uint32_t cascade) {
            DrawSceneGeometryDepthOnly(cmdList, cascade);
        });
}

void DeferredScene::DrawSceneGeometryDepthOnly(ID3D12GraphicsCommandList* cmdList, uint32_t cascadeIndex)
{
    cmdList->SetGraphicsRoot32BitConstants(1, 1, &cascadeIndex, 0);
    cmdList->IASetVertexBuffers(0, 1, &m_vbv);
    cmdList->IASetIndexBuffer(&m_ibv);

    for (const DrawItem& item : m_drawItems)
        if (!item.TemporalDemo) cmdList->DrawIndexedInstanced(item.IndexCount, 1, item.StartIndexLocation, 0, 0);
}

void DeferredScene::RotateMeshModel()
{
    m_meshYaw = std::fmod(m_meshYaw + XM_PI / 12.f, XM_2PI);
}

MeshletPipeline::Bounds DeferredScene::SelectedMeshletWorldBounds() const
{
    auto bounds = m_meshlets->Selected();
    const auto world = BuildSceneWorldMatrix(m_options) * XMMatrixRotationY(m_meshYaw);
    XMStoreFloat3(&bounds.Center, XMVector3TransformCoord(XMLoadFloat3(&bounds.Center), world));
    bounds.Radius *= m_options.SceneScale;
    return bounds;
}

void DeferredScene::UpdatePassConstants(uint32_t width, uint32_t height)
{
    if (!m_mappedPassCB) return;

    const XMMATRIX view = XMLoadFloat4x4(&m_view);
    XMMATRIX vp = view * XMLoadFloat4x4(&m_proj);
    XMMATRIX ivp = XMMatrixInverse(nullptr, vp);
    XMMATRIX world = BuildSceneWorldMatrix(m_options);
    if (m_meshlets) world *= XMMatrixRotationY(m_meshYaw);

    XMFLOAT4 lightDirection{0.4f, -1.f, 0.3f, 0.f};
    for (const SceneLight& light : m_options.Lights)
    {
        if (light.LightType != SceneLight::Type::Directional)
            continue;
        const XMFLOAT3 dir = NormalizeOrFallback(light.Direction, XMFLOAT3{0.f, -1.f, 0.f});
        lightDirection = {dir.x, dir.y, dir.z, 0.f};
        break;
    }
    UpdateShadows(m_view, m_proj, lightDirection);

    PassConstants cb{};
    XMStoreFloat4x4(&cb.World, XMMatrixTranspose(world));
    XMStoreFloat4x4(&cb.View, XMMatrixTranspose(view));
    XMStoreFloat4x4(&cb.ViewProj, XMMatrixTranspose(vp));
    XMStoreFloat4x4(&cb.InvViewProj, XMMatrixTranspose(ivp));
    const XMMATRIX motionVp=view*XMLoadFloat4x4(m_temporalMode?&m_unjitteredProjection:&m_proj);
    XMStoreFloat4x4(&cb.MotionViewProj,XMMatrixTranspose(motionVp));
    XMStoreFloat4x4(&cb.PreviousMotionViewProj,XMMatrixTranspose(m_motionValid?XMLoadFloat4x4(&m_previousMotionViewProj):motionVp));
    CopyTransposedShadowConstants(cb);
    cb.EyePosW = {m_eye.x, m_eye.y, m_eye.z, 1.f};
    cb.RenderTargetSize = {(float)width, (float)height, 1.f / width, 1.f / height};
    cb.TessParams = {m_options.TessFarFactor, m_options.TessNearFactor, m_options.TessNearDistance, m_options.TessFarDistance};
    cb.DispParams = {m_options.DisplacementScale, -m_options.DisplacementCenter * m_options.DisplacementScale, (float)EffectiveRenderMode(), m_time};
    cb.ShadowParams.w = m_options.EnableShadows ? static_cast<float>(m_shadowMode) : 0.f;
    cb.UvOffsetTiling = BuildUvTransform(m_options, m_time, m_uvEffectsEnabled);
    const float objectOffset=m_temporalMode ? std::sin(m_objectTime)*0.35f : 0.f;
    cb.ObjectMotion={objectOffset,m_motionValid?m_previousObjectOffset:objectOffset,0.f,0.f};
    XMStoreFloat4x4(&m_previousMotionViewProj,motionVp);
    m_previousObjectOffset=objectOffset; m_motionValid=m_temporalMode;
    std::memcpy(m_mappedPassCB, &cb, sizeof(cb));
}

void DeferredScene::UpdateLightConstants(float dt)
{
    if (!m_mappedLightCB) return;
    m_time += dt;
    if (m_temporalMode && m_animateObject) m_objectTime+=dt;

    LightConstants cb{};
    cb.AmbientColor = {m_options.AmbientColor.x, m_options.AmbientColor.y, m_options.AmbientColor.z, 1.f};
    cb.SkyTopColor = {m_options.SkyTopColor.x, m_options.SkyTopColor.y, m_options.SkyTopColor.z, 1.f};
    cb.BackgroundColor = {m_options.ClearColor.x, m_options.ClearColor.y, m_options.ClearColor.z, 1.f};

    uint32_t lightCount = 0;
    for (const SceneLight& light : m_options.Lights)
    {
        if ((m_lightMask & (1u << static_cast<unsigned>(light.LightType))) == 0) continue;
        if (lightCount >= MaxLights) break;

        GpuLight& gpu = cb.Lights[lightCount++];
        gpu.ColorIntensity = {light.Color.x, light.Color.y, light.Color.z, light.Intensity};

        switch (light.LightType)
        {
        case SceneLight::Type::Directional:
        {
            const XMFLOAT3 dir = NormalizeOrFallback(light.Direction, XMFLOAT3{0.f, -1.f, 0.f});
            gpu.DirectionSpot = {dir.x, dir.y, dir.z, 0.f};
            gpu.Params = {0.f, 0.f, 0.f, 0.f};
            break;
        }
        case SceneLight::Type::Point:
            gpu.PositionRange = {light.Position.x, light.Position.y, light.Position.z, light.Range};
            gpu.Params = {1.f, 0.f, 0.f, 0.f};
            break;
        case SceneLight::Type::Spot:
        {
            const XMFLOAT3 dir = NormalizeOrFallback(light.Direction, XMFLOAT3{0.f, -1.f, 0.f});
            const float innerAngle = XMConvertToRadians(light.InnerConeDegrees);
            const float outerAngle = XMConvertToRadians(light.OuterConeDegrees);
            gpu.PositionRange = {light.Position.x, light.Position.y, light.Position.z, light.Range};
            gpu.DirectionSpot = {dir.x, dir.y, dir.z, std::cos(outerAngle)};
            gpu.Params = {2.f, std::cos(innerAngle), 0.f, 0.f};
            break;
        }
        }
    }

    cb.LightCount = {(float)lightCount, 0.f, 0.f, 0.f};
    std::memcpy(m_mappedLightCB, &cb, sizeof(cb));
}

int DeferredScene::EffectiveRenderMode() const
{
    int mode = m_renderMode;
    if (!m_options.EnableNormalMapping) mode &= ~RenderFeatureNormalMapping;
    if (!m_options.EnableDisplacement || !m_options.UseTessellation) mode &= ~RenderFeatureDisplacement;
    return mode;
}
