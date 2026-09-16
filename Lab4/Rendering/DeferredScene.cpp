#include "DeferredScene.h"
#include "GBuffer.h"
#include "ObjLoader.h"
#include "ImageLoader.h"
#include "AssetPath.h"
#include "Dx12Helpers.h"

#include <cstring>
#include <cmath>
#include <algorithm>
#include <stdexcept>
#include <iterator>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace
{
    constexpr int kMaterialConstantCount = 8;

    XMMATRIX BuildWorld(const DeferredScene::SceneOptions& o)
    {
        return XMMatrixScaling(o.SceneScale, o.SceneScale, o.SceneScale)
             * XMMatrixTranslation(o.SceneOffset.x, o.SceneOffset.y, o.SceneOffset.z);
    }

    XMFLOAT3 NormalizeOrFallback(const XMFLOAT3& v, const XMFLOAT3& fallback)
    {
        XMVECTOR x = XMLoadFloat3(&v);
        if (XMVectorGetX(XMVector3LengthSq(x)) < 1e-8f) return fallback;
        XMFLOAT3 out{};
        XMStoreFloat3(&out, XMVector3Normalize(x));
        return out;
    }
}

bool DeferredScene::Initialize(ID3D12Device* device, ID3D12CommandQueue* cmdQueue,
                               DXGI_FORMAT backBufferFmt, uint32_t width, uint32_t height,
                               const SceneOptions& options)
{
    m_options = options;
    m_options.MeshPath = ResolveAsset(options.MeshPath);
    if (m_options.MeshPath.empty()) return false;
    if (m_options.Lights.empty())
    {
        SceneLight light{};
        light.Direction = {0.4f, -1.f, 0.3f};
        light.Intensity = 1.8f;
        m_options.Lights.push_back(light);
    }


    XMStoreFloat4x4(&m_view, XMMatrixIdentity());
    XMStoreFloat4x4(&m_proj, XMMatrixIdentity());

    ComPtr<ID3D12CommandAllocator> uploadAlloc;
    ComPtr<ID3D12GraphicsCommandList> uploadList;
    dx12::ThrowIfFailed(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&uploadAlloc)), "scene upload allocator");
    dx12::ThrowIfFailed(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, uploadAlloc.Get(), nullptr, IID_PPV_ARGS(&uploadList)), "scene upload list");
    std::vector<ComPtr<ID3D12Resource>> uploads;

    if (!BuildShaders()) return false;
    if (!BuildRootSignature(device)) return false;
    if (!BuildSceneGeometry(device, uploadList.Get(), uploads)) return false;
    if (!BuildConstantBuffers(device)) return false;

    m_gBuffer = std::make_unique<GBuffer>();
    if (!m_gBuffer->Initialize(device, width, height)) return false;
    if (!BuildPSOs(device, backBufferFmt)) return false;

    dx12::ExecuteAndWait(device, cmdQueue, uploadList.Get());
    return true;
}

void DeferredScene::Shutdown()
{
    if (m_mappedPassCB && m_passCB) { m_passCB->Unmap(0, nullptr); m_mappedPassCB = nullptr; }
    if (m_mappedLightCB && m_lightCB) { m_lightCB->Unmap(0, nullptr); m_mappedLightCB = nullptr; }
    if (m_gBuffer) { m_gBuffer->Shutdown(); m_gBuffer.reset(); }
    m_textureHeap.Reset();
    m_textures.clear();
    m_vertexBuffer.Reset();
    m_indexBuffer.Reset();
    m_geometryPSO.Reset();
    m_lightingPSO.Reset();
    m_rootSig.Reset();
}

void DeferredScene::OnResize(ID3D12Device* device, uint32_t width, uint32_t height)
{
    if (m_gBuffer)
    {
        m_gBuffer->Resize(device, width, height);
    }
}

void DeferredScene::SetCamera(const XMFLOAT4X4& view, const XMFLOAT4X4& proj, const XMFLOAT3& eye)
{
    m_view = view;
    m_proj = proj;
    m_eye = eye;
}

void DeferredScene::RecordCommands(ID3D12GraphicsCommandList* cmdList,
                                   D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv,
                                   D3D12_VIEWPORT viewport, D3D12_RECT scissorRect, float dt)
{
    UpdateLightConstants(dt);
    UpdatePassConstants(static_cast<uint32_t>(viewport.Width), static_cast<uint32_t>(viewport.Height));

    cmdList->RSSetViewports(1, &viewport);
    cmdList->RSSetScissorRects(1, &scissorRect);

    m_gBuffer->TransitionToWrite(cmdList);
    m_gBuffer->BindForGeometryPass(cmdList);

    cmdList->SetGraphicsRootSignature(m_rootSig.Get());
    cmdList->SetPipelineState(m_geometryPSO.Get());
    cmdList->SetGraphicsRootConstantBufferView(0, m_passCB->GetGPUVirtualAddress());

    ID3D12DescriptorHeap* textureHeaps[] = {m_textureHeap.Get()};
    cmdList->SetDescriptorHeaps(1, textureHeaps);
    cmdList->IASetPrimitiveTopology(m_options.UseTessellation
        ? D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST
        : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmdList->IASetVertexBuffers(0, 1, &m_vbv);
    cmdList->IASetIndexBuffer(&m_ibv);

    const auto heapBase = m_textureHeap->GetGPUDescriptorHandleForHeapStart();
    auto srvAt = [&](uint32_t slot) { return dx12::OffsetGpuHandle(heapBase, m_srvStride, slot); };

    for (const DrawItem& item : m_drawItems)
    {
        cmdList->SetGraphicsRootDescriptorTable(1, srvAt(item.TextureIndex));
        cmdList->SetGraphicsRootDescriptorTable(4, srvAt(item.NormalTextureIndex));
        cmdList->SetGraphicsRootDescriptorTable(5, srvAt(item.DisplacementTextureIndex));
        cmdList->SetGraphicsRoot32BitConstants(2, kMaterialConstantCount, &item.Material, 0);
        cmdList->DrawIndexedInstanced(item.IndexCount, 1, item.StartIndexLocation, 0, 0);
    }

    m_gBuffer->TransitionToRead(cmdList);
    m_gBuffer->TransitionDepthToRead(cmdList);

    const float clearColor[4] = {m_options.ClearColor.x, m_options.ClearColor.y, m_options.ClearColor.z, 1.f};
    cmdList->OMSetRenderTargets(1, &backBufferRtv, TRUE, nullptr);
    cmdList->ClearRenderTargetView(backBufferRtv, clearColor, 0, nullptr);
    cmdList->SetPipelineState(m_lightingPSO.Get());
    cmdList->SetGraphicsRootSignature(m_rootSig.Get());
    cmdList->SetGraphicsRootConstantBufferView(0, m_passCB->GetGPUVirtualAddress());
    cmdList->SetGraphicsRootConstantBufferView(3, m_lightCB->GetGPUVirtualAddress());

    ID3D12DescriptorHeap* gbufferHeaps[] = {m_gBuffer->GetSrvHeap()};
    cmdList->SetDescriptorHeaps(1, gbufferHeaps);
    cmdList->SetGraphicsRootDescriptorTable(6, m_gBuffer->GetSrvTable());
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmdList->DrawInstanced(3, 1, 0, 0);

    m_gBuffer->TransitionDepthToWrite(cmdList);
}

bool DeferredScene::BuildShaders()
{
    UINT flags = 0;
#if defined(_DEBUG)
    flags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
    const std::wstring shaderPath = ToWide(ResolveAsset("Shaders/DeferredScene.hlsl"));
    auto compile = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& blob) -> bool
    {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = D3DCompileFromFile(shaderPath.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
            entry, target, flags, 0, &blob, &errors);
        if (FAILED(hr))
        {
            if (errors) throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));
            dx12::ThrowIfFailed(hr, entry);
        }
        return true;
    };

    if (!compile("GeometryVS", "vs_5_0", m_geometryVS)) return false;
    if (!compile("GeometryFlatVS", "vs_5_0", m_geometryFlatVS)) return false;
    if (!compile("GeometryHS", "hs_5_0", m_hullShader)) return false;
    if (!compile("GeometryDS", "ds_5_0", m_domainShader)) return false;
    if (!compile("GeometryPS", "ps_5_0", m_geometryPS)) return false;
    if (!compile("LightingVS", "vs_5_0", m_lightingVS)) return false;
    if (!compile("LightingPS", "ps_5_0", m_lightingPS)) return false;

    m_inputLayout[0] = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    m_inputLayout[1] = {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    m_inputLayout[2] = {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    m_inputLayout[3] = {"TANGENT", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    m_inputLayout[4] = {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 44, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    return true;
}

bool DeferredScene::BuildRootSignature(ID3D12Device* device)
{
    D3D12_DESCRIPTOR_RANGE diffuseRange = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);
    D3D12_DESCRIPTOR_RANGE normalRange = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1);
    D3D12_DESCRIPTOR_RANGE displacementRange = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2);
    D3D12_DESCRIPTOR_RANGE gbufferRange = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, GBuffer::SrvCount, 3);

    D3D12_ROOT_PARAMETER params[7]{};
    dx12::SetRootCbv(params[0], 0);
    dx12::SetRootTable(params[1], diffuseRange, D3D12_SHADER_VISIBILITY_PIXEL);
    dx12::SetRootConstants(params[2], 2, 8, D3D12_SHADER_VISIBILITY_PIXEL);
    dx12::SetRootCbv(params[3], 1, D3D12_SHADER_VISIBILITY_PIXEL);
    dx12::SetRootTable(params[4], normalRange, D3D12_SHADER_VISIBILITY_PIXEL);
    dx12::SetRootTable(params[5], displacementRange, D3D12_SHADER_VISIBILITY_ALL);
    dx12::SetRootTable(params[6], gbufferRange, D3D12_SHADER_VISIBILITY_PIXEL);

    D3D12_STATIC_SAMPLER_DESC samplers[2] = {
        dx12::StaticSampler(
            0, D3D12_FILTER_MIN_MAG_MIP_LINEAR,
            D3D12_TEXTURE_ADDRESS_MODE_WRAP,
            D3D12_SHADER_VISIBILITY_ALL),
        dx12::StaticSampler(
            1, D3D12_FILTER_MIN_MAG_MIP_LINEAR,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
            D3D12_SHADER_VISIBILITY_ALL)
    };

    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = static_cast<UINT>(std::size(params));
    desc.pParameters = params;
    desc.NumStaticSamplers = static_cast<UINT>(std::size(samplers));
    desc.pStaticSamplers = samplers;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    return dx12::CreateRootSignature(device, desc, m_rootSig);
}

bool DeferredScene::BuildPSOs(ID3D12Device* device, DXGI_FORMAT backBufferFmt)
{
    D3D12_RASTERIZER_DESC raster{};
    raster.FillMode = D3D12_FILL_MODE_SOLID;
    raster.CullMode = D3D12_CULL_MODE_NONE;
    raster.FrontCounterClockwise = FALSE;
    raster.DepthClipEnable = TRUE;

    D3D12_RENDER_TARGET_BLEND_DESC rtBlend{};
    rtBlend.BlendEnable = FALSE;
    rtBlend.LogicOpEnable = FALSE;
    rtBlend.SrcBlend = D3D12_BLEND_ONE;
    rtBlend.DestBlend = D3D12_BLEND_ZERO;
    rtBlend.BlendOp = D3D12_BLEND_OP_ADD;
    rtBlend.SrcBlendAlpha = D3D12_BLEND_ONE;
    rtBlend.DestBlendAlpha = D3D12_BLEND_ZERO;
    rtBlend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    rtBlend.LogicOp = D3D12_LOGIC_OP_NOOP;
    rtBlend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    D3D12_BLEND_DESC blend{};
    for (auto& rt : blend.RenderTarget) rt = rtBlend;

    D3D12_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    depth.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC geometry{};
    geometry.pRootSignature = m_rootSig.Get();
    geometry.VS = m_options.UseTessellation ? dx12::ShaderBytecode(m_geometryVS.Get()) : dx12::ShaderBytecode(m_geometryFlatVS.Get());
    if (m_options.UseTessellation)
    {
        geometry.HS = dx12::ShaderBytecode(m_hullShader.Get());
        geometry.DS = dx12::ShaderBytecode(m_domainShader.Get());
    }
    geometry.PS = dx12::ShaderBytecode(m_geometryPS.Get());
    geometry.BlendState = blend;
    geometry.SampleMask = UINT_MAX;
    geometry.RasterizerState = raster;
    geometry.DepthStencilState = depth;
    geometry.InputLayout = {m_inputLayout, 5};
    geometry.PrimitiveTopologyType = m_options.UseTessellation ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    geometry.NumRenderTargets = GBuffer::TargetCount;
    geometry.RTVFormats[0] = m_gBuffer->GetAlbedoSpecFormat();
    geometry.RTVFormats[1] = m_gBuffer->GetNormalFormat();
    geometry.DSVFormat = m_gBuffer->GetDepthStencilFormat();
    geometry.SampleDesc = {1, 0};
    dx12::ThrowIfFailed(device->CreateGraphicsPipelineState(&geometry, IID_PPV_ARGS(&m_geometryPSO)), "geometry PSO");


    D3D12_DEPTH_STENCIL_DESC noDepth{};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC lighting{};
    lighting.pRootSignature = m_rootSig.Get();
    lighting.VS = dx12::ShaderBytecode(m_lightingVS.Get());
    lighting.PS = dx12::ShaderBytecode(m_lightingPS.Get());
    lighting.BlendState = blend;
    lighting.SampleMask = UINT_MAX;
    lighting.RasterizerState = raster;
    lighting.DepthStencilState = noDepth;
    lighting.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    lighting.NumRenderTargets = 1;
    lighting.RTVFormats[0] = backBufferFmt;
    lighting.SampleDesc = {1, 0};
    dx12::ThrowIfFailed(device->CreateGraphicsPipelineState(&lighting, IID_PPV_ARGS(&m_lightingPSO)), "lighting PSO");
    return true;
}

bool DeferredScene::BuildSceneGeometry(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                                       std::vector<ComPtr<ID3D12Resource>>& uploads)
{
    MeshData model;
    if (!LoadObj(m_options.MeshPath, model, m_options.EnableNormalMapping))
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
            DXGI_FORMAT_B8G8R8A8_UNORM, D3D12_RESOURCE_STATE_COPY_DEST);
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
        if (LoadImage(model.DiffusePaths[i], image)) createTexture(slot, image);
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
            if (LoadImage(model.NormalPaths[i], image)) createTexture(slot, image);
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
            if (LoadImage(model.DisplacementPaths[i], image)) createTexture(slot, image);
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

    const UINT64 vbSize = static_cast<UINT64>(model.Vertices.size()) * sizeof(MeshVertex);
    const UINT64 ibSize = static_cast<UINT64>(model.Indices.size()) * sizeof(uint32_t);
    ComPtr<ID3D12Resource> vbUpload, ibUpload;
    m_vertexBuffer = dx12::CreateDefaultBuffer(device, cmdList, model.Vertices.data(), vbSize, vbUpload);
    m_indexBuffer = dx12::CreateDefaultBuffer(device, cmdList, model.Indices.data(), ibSize, ibUpload);
    uploads.push_back(vbUpload);
    uploads.push_back(ibUpload);
    m_vbv = {m_vertexBuffer->GetGPUVirtualAddress(), static_cast<UINT>(vbSize), sizeof(MeshVertex)};
    m_ibv = {m_indexBuffer->GetGPUVirtualAddress(), static_cast<UINT>(ibSize), DXGI_FORMAT_R32_UINT};
    return true;
}

bool DeferredScene::BuildConstantBuffers(ID3D12Device* device)
{
    auto heap = dx12::HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
    D3D12_RANGE range{0, 0};
    auto make = [&](uint32_t size, ComPtr<ID3D12Resource>& buffer, uint8_t*& mapped)
    {
        auto desc = dx12::BufferDesc(dx12::AlignConstantBufferSize(size));
        dx12::ThrowIfFailed(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&buffer)), "constant buffer");
        return SUCCEEDED(buffer->Map(0, &range, reinterpret_cast<void**>(&mapped)));
    };
    return make(sizeof(PassConstants), m_passCB, m_mappedPassCB)
        && make(sizeof(LightConstants), m_lightCB, m_mappedLightCB);
}

void DeferredScene::UpdatePassConstants(uint32_t width, uint32_t height)
{
    if (!m_mappedPassCB) return;

    const XMMATRIX view = XMLoadFloat4x4(&m_view);
    const XMMATRIX proj = XMLoadFloat4x4(&m_proj);

    const XMMATRIX model = BuildWorld(m_options);
    const XMMATRIX modelView = model * view;

    const XMMATRIX invProj =
        XMMatrixInverse(nullptr, proj);

    PassConstants cb{};

    XMStoreFloat4x4(
        &cb.ModelView,
        XMMatrixTranspose(modelView));

    XMStoreFloat4x4(
        &cb.Proj,
        XMMatrixTranspose(proj));

    XMStoreFloat4x4(
        &cb.InvProj,
        XMMatrixTranspose(invProj));

    cb.RenderTargetSize = {
        static_cast<float>(width),
        static_cast<float>(height),
        1.f / width,
        1.f / height
    };

    cb.TessParams = {
        m_options.TessFarFactor,
        m_options.TessNearFactor,
        m_options.TessNearDistance,
        m_options.TessFarDistance
    };

    cb.DispParams = {
        m_options.DisplacementScale,
        0.f,
        static_cast<float>(EffectiveRenderMode()),
        m_options.DisplacementCenter
    };

    cb.UvOffsetTiling = {
        std::fmod(m_time * m_options.UvScrollRate.x, 1.f),
        std::fmod(m_time * m_options.UvScrollRate.y, 1.f),
        m_options.UvTiling.x,
        m_options.UvTiling.y
    };

    std::memcpy(
        m_mappedPassCB,
        &cb,
        sizeof(cb));
}

void DeferredScene::UpdateLightConstants(float dt)
{
    if (!m_mappedLightCB) return;

    m_time += dt;

    const XMMATRIX view =
        XMLoadFloat4x4(&m_view);

    LightConstants cb{};

    cb.AmbientColor = {
        m_options.AmbientColor.x,
        m_options.AmbientColor.y,
        m_options.AmbientColor.z,
        1.f
    };

    cb.SkyTopColor = {
        m_options.SkyTopColor.x,
        m_options.SkyTopColor.y,
        m_options.SkyTopColor.z,
        1.f
    };

    cb.BackgroundColor = {
        m_options.ClearColor.x,
        m_options.ClearColor.y,
        m_options.ClearColor.z,
        1.f
    };

    uint32_t count = 0;

    for (const SceneLight& light : m_options.Lights)
    {
        if (count >= MaxLights)
            break;

        GpuLight& gpu = cb.Lights[count++];

        gpu.ColorIntensity = {
            light.Color.x,
            light.Color.y,
            light.Color.z,
            light.Intensity
        };

        if (light.LightType == SceneLight::Type::Directional)
        {
            const auto dir =
                NormalizeOrFallback(
                    light.Direction,
                    { 0.f, -1.f, 0.f });

            XMVECTOR dirV =
                XMLoadFloat3(&dir);

            dirV =
                XMVector3TransformNormal(
                    dirV,
                    view);

            dirV = XMVector3Normalize(dirV);

            XMFLOAT3 result{};
            XMStoreFloat3(&result, dirV);

            gpu.DirectionSpot = {
                result.x,
                result.y,
                result.z,
                0.f
            };

            gpu.Params = {
                0.f, 0.f, 0.f, 0.f
            };
        }
        else if (light.LightType == SceneLight::Type::Point)
        {
            XMVECTOR posV =
                XMLoadFloat3(&light.Position);

            posV =
                XMVector3TransformCoord(
                    posV,
                    view);

            XMFLOAT3 result{};
            XMStoreFloat3(&result, posV);

            gpu.PositionRange = {
                result.x,
                result.y,
                result.z,
                light.Range
            };

            gpu.Params = {
                1.f, 0.f, 0.f, 0.f
            };
        }
        else
        {
            XMVECTOR posV =
                XMLoadFloat3(&light.Position);

            posV =
                XMVector3TransformCoord(
                    posV,
                    view);

            XMFLOAT3 position{};
            XMStoreFloat3(&position, posV);

            const auto dir =
                NormalizeOrFallback(
                    light.Direction,
                    { 0.f, -1.f, 0.f });

            XMVECTOR dirV =
                XMLoadFloat3(&dir);

            dirV =
                XMVector3TransformNormal(
                    dirV,
                    view);

            dirV = XMVector3Normalize(dirV);

            XMFLOAT3 direction{};
            XMStoreFloat3(&direction, dirV);

            gpu.PositionRange = {
                position.x,
                position.y,
                position.z,
                light.Range
            };

            gpu.DirectionSpot = {
                direction.x,
                direction.y,
                direction.z,
                std::cos(
                    XMConvertToRadians(
                        light.OuterConeDegrees))
            };

            gpu.Params = {
                2.f,
                std::cos(
                    XMConvertToRadians(
                        light.InnerConeDegrees)),
                0.f,
                0.f
            };
        }
    }

    cb.LightCount = {
        static_cast<float>(count),
        0.f,
        0.f,
        0.f
    };

    std::memcpy(
        m_mappedLightCB,
        &cb,
        sizeof(cb));
}

int DeferredScene::EffectiveRenderMode() const
{
    int mode = 0;
    if (m_options.EnableNormalMapping) mode |= 1;
    if (m_options.EnableDisplacement && m_options.UseTessellation) mode |= 2;
    return mode;
}
    