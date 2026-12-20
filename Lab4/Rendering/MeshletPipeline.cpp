#include "MeshletPipeline.h"
#include "AdvancedPipeline.h"
#include "ObjLoader.h"

#include <algorithm>
#include <array>
#include <unordered_map>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace
{
    template<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE Type, typename T>
    struct alignas(void*) Subobject
    {
        D3D12_PIPELINE_STATE_SUBOBJECT_TYPE Kind = Type;
        T Value;
    };

    uint32_t PackTriangle(const std::array<uint32_t, 3>& local)
    {
        return local[0] | (local[1] << 8) | (local[2] << 16);
    }

    MeshletPipeline::Bounds MeshletBounds(const MeshData& mesh, const std::vector<uint32_t>& uniqueVertices,
        uint32_t first, uint32_t count, uint32_t firstIndex, uint32_t triangles)
    {
        XMVECTOR minimum = XMLoadFloat3(&mesh.Vertices[uniqueVertices[first]].Pos);
        XMVECTOR maximum = minimum;
        for (uint32_t i = 1; i < count; ++i)
        {
            const XMVECTOR position = XMLoadFloat3(&mesh.Vertices[uniqueVertices[first + i]].Pos);
            minimum = XMVectorMin(minimum, position);
            maximum = XMVectorMax(maximum, position);
        }
        MeshletPipeline::Bounds bounds{};
        XMStoreFloat3(&bounds.Center, (minimum + maximum) * 0.5f);
        bounds.Radius = 0.5f * XMVectorGetX(XMVector3Length(maximum - minimum));
        bounds.FirstIndex = firstIndex;
        bounds.Triangles = triangles;
        return bounds;
    }
}

void MeshletPipeline::CheckSupport(ID3D12Device* device)
{
    D3D12_FEATURE_DATA_D3D12_OPTIONS7 options{};
    D3D12_FEATURE_DATA_SHADER_MODEL shaders{D3D_SHADER_MODEL_6_5};
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options, sizeof(options))) ||
        options.MeshShaderTier < D3D12_MESH_SHADER_TIER_1 ||
        FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaders, sizeof(shaders))) ||
        shaders.HighestShaderModel < D3D_SHADER_MODEL_6_5)
        throw std::runtime_error("ЛР №5 требует Mesh Shader Tier 1 и Shader Model 6.5.");
}

void MeshletPipeline::BuildGeometry(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, const MeshData& source,
    std::vector<ComPtr<ID3D12Resource>>& uploads)
{
    static_assert(sizeof(Meshlet) == 16);
    static_assert(sizeof(MeshVertex) == 48);
    if (source.Indices.empty() || source.Indices.size() % 3 ||
        source.Indices.size() > UINT32_MAX || source.Vertices.size() > UINT32_MAX)
        throw std::runtime_error("Meshlets: invalid triangle list");

    std::vector<Meshlet> meshlets;
    std::vector<uint32_t> uniqueVertices, triangles;
    triangles.reserve(source.Indices.size() / 3);
    std::unordered_map<uint32_t, uint32_t> remap;
    remap.reserve(MaxVertices);
    const auto offset = [&]() {
        return Meshlet{static_cast<uint32_t>(uniqueVertices.size()), 0,
                       static_cast<uint32_t>(triangles.size()), 0};
    };
    Meshlet current = offset();
    const auto flush = [&]() {
        if (current.TriangleCount == 0) return;
        meshlets.push_back(current);
        m_bounds.push_back(MeshletBounds(source, uniqueVertices,
            current.VertexOffset, current.VertexCount, current.TriangleOffset * 3, current.TriangleCount));
        if (current.VertexCount < MaxVertices && current.TriangleCount < MaxTriangles) ++m_partialCount;
        current = offset();
        remap.clear();
    };

    size_t indexCursor = 0;
    for (const auto& submesh : source.SubMeshes)
    {
        if (!submesh.IndexCount) continue;
        if (submesh.IndexStart != indexCursor || submesh.IndexCount % 3 ||
            submesh.IndexCount > source.Indices.size() - indexCursor)
            throw std::runtime_error("Meshlets: material ranges must cover the original indices in order");
        const auto firstMeshlet = static_cast<uint32_t>(meshlets.size());
        const size_t end = indexCursor + submesh.IndexCount;
        for (; indexCursor < end; indexCursor += 3)
        {
            const std::array<uint32_t, 3> global{
                source.Indices[indexCursor], source.Indices[indexCursor + 1], source.Indices[indexCursor + 2]};
            uint32_t newVertices = 0;
            for (size_t corner = 0; corner < global.size(); ++corner)
            {
                if (global[corner] >= source.Vertices.size())
                    throw std::runtime_error("Meshlets: original vertex index out of bounds");
                auto previous = global.begin() + corner;
                if (remap.find(global[corner]) == remap.end() &&
                    std::find(global.begin(), previous, global[corner]) == previous)
                    ++newVertices;
            }

            if (current.TriangleCount == MaxTriangles || current.VertexCount + newVertices > MaxVertices)
                flush();

            std::array<uint32_t, 3> local{};
            for (size_t corner = 0; corner < local.size(); ++corner)
            {
                const auto [it, inserted] = remap.try_emplace(global[corner], current.VertexCount);
                if (inserted)
                {
                    uniqueVertices.push_back(global[corner]);
                    ++current.VertexCount;
                }
                local[corner] = it->second;
            }
            triangles.push_back(PackTriangle(local));
            ++current.TriangleCount;
        }
        flush();
        m_materialRanges.push_back({firstMeshlet, static_cast<uint32_t>(meshlets.size()) - firstMeshlet});
    }

    if (indexCursor != source.Indices.size() || triangles.size() != source.Indices.size() / 3)
        throw std::runtime_error("Meshlets: input triangles were lost");

    // Reconstruct every triangle in order, preserving both its vertices and winding.
    indexCursor = 0;
    for (const Meshlet& meshlet : meshlets)
    {
        for (uint32_t i = 0; i < meshlet.TriangleCount; ++i)
        {
            const uint32_t packed = triangles[meshlet.TriangleOffset + i];
            for (uint32_t corner = 0; corner < 3; ++corner)
            {
                const uint32_t local = (packed >> (corner * 8)) & 0xffu;
                if (local >= meshlet.VertexCount ||
                    uniqueVertices[meshlet.VertexOffset + local] != source.Indices[indexCursor++])
                    throw std::runtime_error("Meshlets: encoded triangle differs from the original");
            }
        }
    }

    const auto upload = [&](const auto& values) {
        ComPtr<ID3D12Resource> staging;
        auto gpu = dx12::CreateDefaultBuffer(device, cmd, values.data(), values.size() * sizeof(values.front()),
            staging, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        uploads.push_back(std::move(staging));
        return gpu;
    };
    m_headers = upload(meshlets);
    m_indices = upload(uniqueVertices);
    m_triangles = upload(triangles);
    m_verticesCount = static_cast<uint32_t>(source.Vertices.size());
    m_trianglesCount = static_cast<uint32_t>(triangles.size());
    m_selected = static_cast<uint32_t>(m_bounds.size() / 2);
}

bool MeshletPipeline::BuildRootSignature(ID3D12Device* device, D3D12_ROOT_SIGNATURE_DESC base)
{
    std::vector<D3D12_ROOT_PARAMETER> params(base.pParameters, base.pParameters + base.NumParameters);
    m_extraRootSlot = base.NumParameters;
    for (uint32_t reg = 8; reg < 12; ++reg)
    {
        D3D12_ROOT_PARAMETER srv{};
        srv.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        srv.Descriptor.ShaderRegister = reg;
        srv.ShaderVisibility = D3D12_SHADER_VISIBILITY_MESH;
        params.push_back(srv);
    }
    D3D12_ROOT_PARAMETER draw{};
    dx12::SetRootConstants(draw, 4, 2);
    params.push_back(draw);
    base.NumParameters = static_cast<UINT>(params.size());
    base.pParameters = params.data();
    base.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
    return dx12::CreateRootSignature(device, base, m_root);
}

void MeshletPipeline::BuildPipeline(ID3D12Device* device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& base)
{
    ComPtr<ID3D12Device2> streamDevice;
    dx12::ThrowIfFailed(device->QueryInterface(IID_PPV_ARGS(&streamDevice)), "Mesh shader stream device");
    const auto ms = advanced::LoadShader(L"GeometryMS.cso");
    const auto ps = advanced::LoadShader(L"MeshGeometryPS.cso");

    struct PipelineStream
    {
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, ID3D12RootSignature*> Root;
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS, D3D12_SHADER_BYTECODE> Mesh;
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE> Pixel;
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND, D3D12_BLEND_DESC> Blend;
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK, UINT> SampleMask;
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER, D3D12_RASTERIZER_DESC> Rasterizer;
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL, D3D12_DEPTH_STENCIL_DESC> Depth;
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY, D3D12_PRIMITIVE_TOPOLOGY_TYPE> Topology;
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, D3D12_RT_FORMAT_ARRAY> Targets;
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT, DXGI_FORMAT> DepthFormat;
        Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC, DXGI_SAMPLE_DESC> Samples;
    } stream{};
    stream.Root.Value = m_root.Get();
    stream.Mesh.Value = dx12::ShaderBytecode(ms.Get());
    stream.Pixel.Value = dx12::ShaderBytecode(ps.Get());
    stream.Blend.Value = base.BlendState;
    stream.SampleMask.Value = base.SampleMask;
    stream.Rasterizer.Value = base.RasterizerState;
    stream.Depth.Value = base.DepthStencilState;
    stream.Topology.Value = base.PrimitiveTopologyType;
    stream.Targets.Value.NumRenderTargets = base.NumRenderTargets;
    std::copy_n(base.RTVFormats, base.NumRenderTargets, stream.Targets.Value.RTFormats);
    stream.DepthFormat.Value = base.DSVFormat;
    stream.Samples.Value = base.SampleDesc;

    const D3D12_PIPELINE_STATE_STREAM_DESC desc{sizeof(stream), &stream};
    dx12::ThrowIfFailed(streamDevice->CreatePipelineState(&desc, IID_PPV_ARGS(&m_pso)), "Mesh shader PSO");
}

void MeshletPipeline::Bind(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS vertices) const
{
    cmd->SetGraphicsRootSignature(m_root.Get());
    cmd->SetPipelineState(m_pso.Get());
    cmd->SetGraphicsRootShaderResourceView(m_extraRootSlot, vertices);
    cmd->SetGraphicsRootShaderResourceView(m_extraRootSlot + 1, m_headers->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(m_extraRootSlot + 2, m_indices->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(m_extraRootSlot + 3, m_triangles->GetGPUVirtualAddress());
}

void MeshletPipeline::Draw(ID3D12GraphicsCommandList6* cmd, size_t material) const
{
    auto range = m_materialRanges.at(material);
    if (m_single)
    {
        if (m_selected < range.First || m_selected - range.First >= range.Count) return;
        range = {m_selected, 1};
    }

    constexpr uint32_t MaxGroupsX = 65535;
    for (uint32_t drawn = 0; drawn < range.Count;)
    {
        const uint32_t groups = std::min(MaxGroupsX, range.Count - drawn);
        const uint32_t constants[]{range.First + drawn, m_colors ? 1u : 0u};
        cmd->SetGraphicsRoot32BitConstants(m_extraRootSlot + 4, _countof(constants), constants, 0);
        cmd->DispatchMesh(groups, 1, 1);
        drawn += groups;
    }
}

void MeshletPipeline::TogglePath()
{
    m_enabled = !m_enabled;
}

void MeshletPipeline::ToggleColors()
{
    m_colors = !m_colors;
    m_enabled = true;
}

void MeshletPipeline::ToggleSingle()
{
    m_single = !m_single;
}

void MeshletPipeline::Step(int delta)
{
    const int count = static_cast<int>(m_bounds.size());
    m_selected = static_cast<uint32_t>((static_cast<int>(m_selected) + delta + count) % count);
}

std::wstring MeshletPipeline::Status() const
{
    wchar_t result[350]{};
    swprintf_s(result,
        L"ЛР 5 — Mesh Pipeline | Z: %s | V: цвет %s | B: %s | J/K: блок | R: поворот | Vtx %u, Tri %u, Meshlets %zu (%u неполных)",
        m_enabled ? L"Mesh" : L"VS", m_enabled && m_colors ? L"блоков" : L"материала", m_single ? L"один" : L"все",
        m_verticesCount, m_trianglesCount, m_bounds.size(), m_partialCount);
    std::wstring title = result;
    if (m_single)
    {
        swprintf_s(result, L" | блок %u: %u треуг.", m_selected + 1, Selected().Triangles);
        title += result;
    }
    return title;
}
