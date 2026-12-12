#include "RayShadowScene.h"

#include <algorithm>
#include <vector>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace
{
    constexpr auto PositionFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;
    constexpr auto VisibilityFormat = DXGI_FORMAT_R16G16_FLOAT;
    constexpr auto BuildFlags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;

    ComPtr<ID3D12Resource> Buffer(ID3D12Device* device, uint64_t size, D3D12_HEAP_TYPE type,
        D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
    {
        auto desc = dx12::BufferDesc(size);
        desc.Flags = flags;
        const auto heap = dx12::HeapProperties(type);
        ComPtr<ID3D12Resource> resource;
        dx12::ThrowIfFailed(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            state, nullptr, IID_PPV_ARGS(&resource)), "DXR buffer");
        return resource;
    }

    void Upload(ID3D12Resource* resource, const void* src, size_t size)
    {
        void* mapped = nullptr;
        const D3D12_RANGE noRead{0, 0};
        dx12::ThrowIfFailed(resource->Map(0, &noRead, &mapped), "DXR upload");
        std::memcpy(mapped, src, size);
        const D3D12_RANGE written{0, size};
        resource->Unmap(0, &written);
    }

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS BottomLevel(
        const D3D12_RAYTRACING_GEOMETRY_DESC& geometry)
    {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
        inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        inputs.Flags = BuildFlags;
        inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        inputs.NumDescs = 1;
        inputs.pGeometryDescs = &geometry;
        return inputs;
    }

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS TopLevel(
        UINT instanceCount, D3D12_GPU_VIRTUAL_ADDRESS instances)
    {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
        inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        inputs.Flags = BuildFlags;
        inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        inputs.NumDescs = instanceCount;
        inputs.InstanceDescs = instances;
        return inputs;
    }
}

void RayShadowScene::Initialize(ID3D12Device* device, DXGI_FORMAT outputFormat, uint32_t width, uint32_t height)
{
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
    D3D12_FEATURE_DATA_SHADER_MODEL shaders{D3D_SHADER_MODEL_6_5};
    ComPtr<ID3D12Device5> rayDevice;
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) ||
        options.RaytracingTier < D3D12_RAYTRACING_TIER_1_1 ||
        FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaders, sizeof(shaders))) ||
        shaders.HighestShaderModel < D3D_SHADER_MODEL_6_5 ||
        FAILED(device->QueryInterface(IID_PPV_ARGS(&rayDevice))))
        throw std::runtime_error("ЛР №4 требует DXR Tier 1.1 и Shader Model 6.5.");

    CreateGeometry(device);
    CreateAccelerationStructures(rayDevice.Get());
    CreatePipelines(device, outputFormat);
    m_positions.Initialize(device, width, height, PositionFormat, {0, 0, 0, 0});
    m_visibility.Initialize(device, width, height, VisibilityFormat, {1, 0, 0, 0});
    m_depth.Resize(device, width, height);

    D3D12_DESCRIPTOR_HEAP_DESC srv{};
    srv.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srv.NumDescriptors = 2;
    srv.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    dx12::ThrowIfFailed(device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&m_resolveSrvs)), "DXR resolve SRVs");
    UpdateTargetViews(device);
}

void RayShadowScene::CreateGeometry(ID3D12Device* device)
{
    std::vector<Vertex> vertices;
    vertices.reserve(FloorVertices + CubeVertices);
    const auto face = [&](uint32_t normal, XMFLOAT3 a, XMFLOAT3 b, XMFLOAT3 c, XMFLOAT3 d)
    {
        vertices.insert(vertices.end(), {{a, normal}, {b, normal}, {c, normal},
                                         {a, normal}, {c, normal}, {d, normal}});
    };
    face(0, {-20, 0, -9}, {-20, 0, 22}, {20, 0, 22}, {20, 0, -9});
    constexpr float lo = -.5f, hi = .5f;
    face(0, {lo, hi, lo}, {lo, hi, hi}, {hi, hi, hi}, {hi, hi, lo});
    face(1, {lo, lo, lo}, {hi, lo, lo}, {hi, lo, hi}, {lo, lo, hi});
    face(2, {hi, lo, lo}, {hi, hi, lo}, {hi, hi, hi}, {hi, lo, hi});
    face(3, {lo, lo, lo}, {lo, lo, hi}, {lo, hi, hi}, {lo, hi, lo});
    face(4, {lo, lo, hi}, {hi, lo, hi}, {hi, hi, hi}, {lo, hi, hi});
    face(5, {lo, lo, lo}, {lo, hi, lo}, {hi, hi, lo}, {hi, lo, lo});
    const auto size = static_cast<UINT>(vertices.size() * sizeof(Vertex));
    m_vertices = Buffer(device, size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    Upload(m_vertices.Get(), vertices.data(), size);
    m_vertexView = {m_vertices->GetGPUVirtualAddress(), size, sizeof(Vertex)};
}

void RayShadowScene::CreateAccelerationStructures(ID3D12Device5* device)
{
    uint64_t scratchSize = 0;
    const auto allocate = [&](const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs)
    {
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
        device->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
        if (!info.ResultDataMaxSizeInBytes || !info.ScratchDataSizeInBytes)
            throw std::runtime_error("Invalid DXR prebuild size");
        scratchSize = std::max(scratchSize, info.ScratchDataSizeInBytes);
        return Buffer(device, info.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    };

    for (size_t mesh = 0; mesh < m_rtGeometry.size(); ++mesh)
    {
        auto& geometry = m_rtGeometry[mesh];
        geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geometry.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        geometry.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        geometry.Triangles.VertexCount = mesh == 0 ? FloorVertices : CubeVertices;
        geometry.Triangles.VertexBuffer.StartAddress = m_vertexView.BufferLocation +
            (mesh == 0 ? 0 : FloorVertices * sizeof(Vertex));
        geometry.Triangles.VertexBuffer.StrideInBytes = sizeof(Vertex);
        m_blas[mesh] = allocate(BottomLevel(geometry));
    }
    m_instances = Buffer(device, m_objects.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
        D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    m_tlas = allocate(TopLevel(static_cast<UINT>(m_objects.size()), m_instances->GetGPUVirtualAddress()));
    m_scratch = Buffer(device, scratchSize, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
}

void RayShadowScene::BuildAccelerationStructures(ID3D12GraphicsCommandList4* cmd)
{
    auto scratchState = D3D12_RESOURCE_STATE_COMMON;
    dx12::TransitionResource(cmd, m_scratch.Get(), scratchState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
    build.ScratchAccelerationStructureData = m_scratch->GetGPUVirtualAddress();
    if (!m_blasBuilt)
    {
        for (size_t mesh = 0; mesh < m_blas.size(); ++mesh)
        {
            build.Inputs = BottomLevel(m_rtGeometry[mesh]);
            build.DestAccelerationStructureData = m_blas[mesh]->GetGPUVirtualAddress();
            cmd->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
            // Order the shared scratch writes and make the BLAS ready for TLAS.
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            cmd->ResourceBarrier(1, &barrier);
        }
        m_blasBuilt = true;
    }

    std::array<D3D12_RAYTRACING_INSTANCE_DESC, 4> instances{};
    for (size_t i = 0; i < instances.size(); ++i)
    {
        const auto& object = m_objects[i];
        auto& instance = instances[i];
        instance.Transform[0][0] = object.Scale.x;
        instance.Transform[1][1] = object.Scale.y;
        instance.Transform[2][2] = object.Scale.z;
        instance.Transform[0][3] = object.Translation.x;
        instance.Transform[1][3] = object.Translation.y;
        instance.Transform[2][3] = object.Translation.z;
        instance.InstanceID = static_cast<UINT>(i);
        instance.InstanceMask = 0xff;
        instance.AccelerationStructure = m_blas[i == 0 ? 0 : 1]->GetGPUVirtualAddress();
    }

    // RenderingSystem waits on its frame fence before reusing this upload buffer.
    Upload(m_instances.Get(), instances.data(), sizeof(instances));
    build.Inputs = TopLevel(static_cast<UINT>(instances.size()), m_instances->GetGPUVirtualAddress());
    build.DestAccelerationStructureData = m_tlas->GetGPUVirtualAddress();
    cmd->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
    dx12::UavBarrier(cmd, m_tlas.Get());
    dx12::TransitionResource(cmd, m_scratch.Get(), scratchState, D3D12_RESOURCE_STATE_COMMON);
    m_tlasDirty = false;
}

void RayShadowScene::CreatePipelines(ID3D12Device* device, DXGI_FORMAT outputFormat)
{
    static_assert(sizeof(Constants) == 112);
    D3D12_ROOT_PARAMETER params[2]{};
    dx12::SetRootConstants(params[0], 0, sizeof(Constants) / 4);
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[1].Descriptor.ShaderRegister = 0;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC root{};
    root.NumParameters = 2;
    root.pParameters = params;
    root.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    if (!dx12::CreateRootSignature(device, root, m_geometryRoot))
        throw std::runtime_error("DXR geometry root signature");

    const auto range = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 1);
    dx12::SetRootTable(params[1], range, D3D12_SHADER_VISIBILITY_PIXEL);
    root.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
    if (!dx12::CreateRootSignature(device, root, m_resolveRoot))
        throw std::runtime_error("DXR resolve root signature");

    const D3D12_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"FACE", 0, DXGI_FORMAT_R32_UINT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    const auto vs = advanced::LoadShader(L"ShadowVS.cso");
    const auto ps = advanced::LoadShader(L"ShadowPS.cso");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = m_geometryRoot.Get();
    pso.VS = dx12::ShaderBytecode(vs.Get());
    pso.PS = dx12::ShaderBytecode(ps.Get());
    pso.InputLayout = {layout, _countof(layout)};
    pso.RasterizerState = advanced::Rasterizer();
    pso.BlendState = advanced::OpaqueBlend();
    pso.DepthStencilState = advanced::DepthWrite();
    pso.SampleMask = UINT_MAX;
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 2;
    pso.RTVFormats[0] = PositionFormat;
    pso.RTVFormats[1] = VisibilityFormat;
    pso.DSVFormat = advanced::DepthTarget::Format;
    pso.SampleDesc.Count = 1;
    dx12::ThrowIfFailed(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_geometryPso)), "DXR raster PSO");

    const auto resolveVS = advanced::LoadShader(L"ShadowResolveVS.cso");
    const auto resolvePS = advanced::LoadShader(L"ShadowResolvePS.cso");
    pso.pRootSignature = m_resolveRoot.Get();
    pso.VS = dx12::ShaderBytecode(resolveVS.Get());
    pso.PS = dx12::ShaderBytecode(resolvePS.Get());
    pso.InputLayout = {};
    pso.DepthStencilState.DepthEnable = FALSE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = outputFormat;
    pso.RTVFormats[1] = DXGI_FORMAT_UNKNOWN;
    pso.DSVFormat = DXGI_FORMAT_UNKNOWN;
    dx12::ThrowIfFailed(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_resolvePso)), "DXR resolve PSO");
}

void RayShadowScene::OnResize(ID3D12Device* device, uint32_t width, uint32_t height)
{
    m_positions.Resize(device, width, height);
    m_visibility.Resize(device, width, height);
    m_depth.Resize(device, width, height);
    UpdateTargetViews(device);
}

void RayShadowScene::UpdateTargetViews(ID3D12Device* device)
{
    const auto base = m_resolveSrvs->GetCPUDescriptorHandleForHeapStart();
    const auto stride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    device->CreateShaderResourceView(m_positions.GetResource(), nullptr, base);
    device->CreateShaderResourceView(m_visibility.GetResource(), nullptr, dx12::OffsetCpuHandle(base, stride, 1));
}

void RayShadowScene::RecordCommands(ID3D12GraphicsCommandList* cmd, const XMFLOAT4X4& view,
    const XMFLOAT4X4& projection, D3D12_CPU_DESCRIPTOR_HANDLE output, D3D12_VIEWPORT viewport, D3D12_RECT scissor)
{
    if (m_tlasDirty)
    {
        ComPtr<ID3D12GraphicsCommandList4> rayCommands;
        dx12::ThrowIfFailed(cmd->QueryInterface(IID_PPV_ARGS(&rayCommands)), "DXR command list");
        BuildAccelerationStructures(rayCommands.Get());
    }

    m_positions.TransitionToRenderTarget(cmd);
    m_visibility.TransitionToRenderTarget(cmd);
    const D3D12_CPU_DESCRIPTOR_HANDLE targets[]{m_positions.GetRtv(), m_visibility.GetRtv()};
    const auto dsv = m_depth.Dsv();
    constexpr float empty[4]{};
    constexpr float lit[4]{1.f, 0.f, 0.f, 0.f};
    cmd->RSSetViewports(1, &viewport);
    cmd->RSSetScissorRects(1, &scissor);
    cmd->OMSetRenderTargets(2, targets, FALSE, &dsv);
    cmd->ClearRenderTargetView(targets[0], empty, 0, nullptr);
    cmd->ClearRenderTargetView(targets[1], lit, 0, nullptr);
    cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.f, 0, 0, nullptr);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &m_vertexView);
    cmd->SetPipelineState(m_geometryPso.Get());
    cmd->SetGraphicsRootSignature(m_geometryRoot.Get());
    cmd->SetGraphicsRootShaderResourceView(1, m_tlas->GetGPUVirtualAddress());

    Constants constants{};
    XMStoreFloat4x4(&constants.ViewProjection, XMLoadFloat4x4(&view) * XMLoadFloat4x4(&projection));
    constants.Mode = m_mode;
    constants.Radius = m_radius;
    constants.View = m_view;
    constants.Filter = m_filter;
    for (uint32_t i = 0; i < m_objects.size(); ++i)
    {
        constants.ObjectId = i;
        constants.Scale = m_objects[i].Scale;
        constants.Translation = m_objects[i].Translation;
        cmd->SetGraphicsRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
        cmd->DrawInstanced(i == 0 ? FloorVertices : CubeVertices, 1, i == 0 ? 0 : FloorVertices, 0);
    }

    cmd->OMSetRenderTargets(1, &output, TRUE, nullptr);
    m_positions.TransitionToPixelShaderResource(cmd);
    m_visibility.TransitionToPixelShaderResource(cmd);
    ID3D12DescriptorHeap* heaps[]{m_resolveSrvs.Get()};
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetPipelineState(m_resolvePso.Get());
    cmd->SetGraphicsRootSignature(m_resolveRoot.Get());
    cmd->SetGraphicsRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
    cmd->SetGraphicsRootDescriptorTable(1, m_resolveSrvs->GetGPUDescriptorHandleForHeapStart());
    cmd->DrawInstanced(3, 1, 0, 0);
}

void RayShadowScene::ChangeRadius(float delta)
{
    m_radius = std::clamp(m_radius + delta, 0.f, 2.6f);
}

void RayShadowScene::MoveBlocker()
{
    m_blockerMoved = !m_blockerMoved;
    m_objects.back().Translation = m_blockerMoved ? XMFLOAT3{-9.45f, 3.0f, .8f} : XMFLOAT3{-8.8f, 3.0f, -1.2f};
    m_tlasDirty = true;
}

std::wstring RayShadowScene::Status() const
{
    const wchar_t* modes[] = {L"выкл", L"жёсткие", L"мягкие"};
    const wchar_t* views[] = {L"свет", L"маска", L"полутень"};
    wchar_t result[350]{};
    swprintf_s(result, L"ЛР 4 — RT-тени | H: %s | V: %s | J/K: радиус %.1f | F: фильтр %s | X: объект %u",
        modes[m_mode], views[m_view], m_radius, m_filter ? L"вкл" : L"выкл", m_blockerMoved ? 2 : 1);
    return result;
}
