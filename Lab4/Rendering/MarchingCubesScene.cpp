#include "MarchingCubesScene.h"
#include "MarchingCubesTable.h"
#include "ImageLoader.h"
#include "SceneRenderTarget.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <vector>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace
{
    struct Vertex { XMFLOAT3 Position, Normal; float Underground; };
    struct Offset { int x, y, z; };
    constexpr Offset Corners[] = {{0,0,0}, {1,0,0}, {1,1,0}, {0,1,0},
                                  {0,0,1}, {1,0,1}, {1,1,1}, {0,1,1}};
    // Orient every edge along the increasing axis to interpolate shared points identically.
    constexpr unsigned Edges[][2] = {{0,1}, {1,2}, {3,2}, {0,3}, {4,5}, {5,6},
                                     {7,6}, {4,7}, {0,4}, {1,5}, {2,6}, {3,7}};
    constexpr int ChunkSize = 32, VerticalCells = 46, BaseY = -7;
    constexpr float CellSize = 1.5f;

    float Mix(float a, float b, float t) { return a + (b - a) * t; }
    float Smooth(float x) { return x * x * (3.f - 2.f * x); }

    float LatticeNoise(int x, int y, int z)
    {
        uint32_t h = static_cast<uint32_t>(x) * 0x9e3779b1u ^
                     static_cast<uint32_t>(y) * 0x85ebca77u ^
                     static_cast<uint32_t>(z) * 0xc2b2ae3du;
        h = (h ^ (h >> 16)) * 0x7feb352du;
        h = (h ^ (h >> 15)) * 0x846ca68bu;
        return static_cast<float>((h ^ (h >> 16)) & 0x00ffffff) / 8388608.f - 1.f;
    }

    float Noise(float x, float y, float z)
    {
        const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y)),
                  iz = static_cast<int>(std::floor(z));
        const float u = Smooth(x - ix), v = Smooth(y - iy), w = Smooth(z - iz);
        const float nearSlice = Mix(Mix(LatticeNoise(ix, iy, iz), LatticeNoise(ix + 1, iy, iz), u),
                                    Mix(LatticeNoise(ix, iy + 1, iz), LatticeNoise(ix + 1, iy + 1, iz), u), v);
        const float farSlice = Mix(Mix(LatticeNoise(ix, iy, iz + 1), LatticeNoise(ix + 1, iy, iz + 1), u),
                                   Mix(LatticeNoise(ix, iy + 1, iz + 1), LatticeNoise(ix + 1, iy + 1, iz + 1), u), v);
        return Mix(nearSlice, farSlice, w);
    }

    float TerrainDensity(float x, float y, float z)
    {
        // Positive values are air. World coordinates give adjacent chunks identical boundary samples.
        const float broad = Noise(x * .033f + 2.8f, 4.f, z * .033f - 6.f);
        const float ridge = 1.f - std::abs(Noise(x * .068f - 4.1f, 9.f, z * .068f + 3.4f));
        const float hills = 4.f + 14.f * (broad + 1.f) * (.2f + .8f * ridge * ridge);
        const float relief = 5.f * Noise(x * .125f, y * .155f + 9.f, z * .125f) +
                             1.6f * Noise(x * .265f + 4.f, y * .24f, z * .265f - 8.f);
        return y - hills + relief;
    }

    struct CaveVolume
    {
        XMFLOAT3 Start, End;
        float Radius;
    };

    constexpr CaveVolume Chamber(XMFLOAT3 center, float radius) { return {center, center, radius}; }
    constexpr float CaveVerticalScale = 1.35f;
    constexpr float CaveBlendWidth = 2.5f;

    struct Cave
    {
        const CaveVolume* Begin;
        const CaveVolume* End;
        XMFLOAT3 Min, Max;
    };

    template<size_t Count>
    constexpr Cave MakeCave(const CaveVolume (&volumes)[Count])
    {
        Cave cave{volumes, volumes + Count, volumes[0].Start, volumes[0].Start};
        for (const auto& volume : volumes)
        {
            // Pad the bounds for blending and the maximum rock noise amplitude.
            const float padding = volume.Radius + CaveBlendWidth + 1.6f;
            const float verticalPadding = padding / CaveVerticalScale;
            cave.Min.x = std::min(cave.Min.x, std::min(volume.Start.x, volume.End.x) - padding);
            cave.Min.y = std::min(cave.Min.y, std::min(volume.Start.y, volume.End.y) - verticalPadding);
            cave.Min.z = std::min(cave.Min.z, std::min(volume.Start.z, volume.End.z) - padding);
            cave.Max.x = std::max(cave.Max.x, std::max(volume.Start.x, volume.End.x) + padding);
            cave.Max.y = std::max(cave.Max.y, std::max(volume.Start.y, volume.End.y) + verticalPadding);
            cave.Max.z = std::max(cave.Max.z, std::max(volume.Start.z, volume.End.z) + padding);
        }
        return cave;
    }

    constexpr XMFLOAT3 NorthHall{-1.f, 11.f, 40.f}, NorthLowerHall{-2.f, 7.5f, 26.f};
    constexpr CaveVolume NorthCave[] = {
        {{21.f, 12.5f, 36.f}, {8.f, 12.5f, 36.f}, 4.1f},
        {{8.f, 12.5f, 36.f}, NorthHall, 3.9f},
        {NorthHall, {-10.f, 11.5f, 39.f}, 4.f},
        {{-10.f, 11.5f, 39.f}, {-16.f, 14.f, 40.f}, 3.8f},
        {{-16.f, 14.f, 40.f}, {-25.f, 20.f, 42.f}, 4.1f},
        {NorthHall, {-2.f, 9.f, 32.f}, 3.5f},
        {{-2.f, 9.f, 32.f}, NorthLowerHall, 3.3f},
        Chamber(NorthHall, 7.15f), Chamber(NorthLowerHall, 5.6f),
    };
    constexpr XMFLOAT3 WestFork{-46.f, 10.5f, -42.f};
    constexpr XMFLOAT3 WestLeftHall{-53.f, 9.f, -35.f}, WestRightHall{-40.f, 9.f, -34.f};
    constexpr CaveVolume WestCave[] = {
        {{-48.f, 13.f, -56.f}, {-48.f, 12.f, -49.f}, 4.25f},
        {{-48.f, 12.f, -49.f}, WestFork, 3.75f},
        {WestFork, {-50.f, 9.5f, -38.f}, 3.4f},
        {{-50.f, 9.5f, -38.f}, WestLeftHall, 3.45f},
        {WestFork, {-42.f, 9.f, -39.f}, 3.3f},
        {{-42.f, 9.f, -39.f}, WestRightHall, 3.65f},
        Chamber(WestFork, 5.9f), Chamber(WestLeftHall, 5.9f), Chamber(WestRightHall, 6.4f),
    };
    constexpr XMFLOAT3 EastHall{42.f, 8.5f, -16.f}, EastAlcove{44.f, 7.f, -23.5f};
    constexpr CaveVolume EastCave[] = {
        {{59.f, 10.5f, -9.f}, {52.f, 10.f, -9.f}, 4.1f},
        {{52.f, 10.f, -9.f}, {47.f, 9.f, -11.5f}, 3.6f},
        {{47.f, 9.f, -11.5f}, EastHall, 3.55f},
        {EastHall, {37.f, 9.5f, -17.5f}, 3.45f},
        {{37.f, 9.5f, -17.5f}, {32.f, 12.f, -18.f}, 3.75f},
        {EastHall, EastAlcove, 3.05f},
        Chamber(EastHall, 6.3f), Chamber(EastAlcove, 4.5f),
    };
    constexpr Cave Caves[] = {MakeCave(NorthCave), MakeCave(WestCave), MakeCave(EastCave)};

    float CaveDensity(float x, float y, float z)
    {
        constexpr float outside = -32.f;
        const XMVECTOR p = XMVectorSet(x, y * CaveVerticalScale, z, 0.f);
        const auto scaled = [](const XMFLOAT3& point) {
            return XMVectorSet(point.x, point.y * CaveVerticalScale, point.z, 0.f);
        };
        float interior = outside;
        for (const auto& cave : Caves)
        {
            if (x < cave.Min.x || x > cave.Max.x || y < cave.Min.y || y > cave.Max.y ||
                z < cave.Min.z || z > cave.Max.z)
                continue;

            float field = outside;
            for (const auto* volume = cave.Begin; volume != cave.End; ++volume)
            {
                const XMVECTOR start = scaled(volume->Start);
                const XMVECTOR axis = XMVectorSubtract(scaled(volume->End), start);
                const XMVECTOR offset = XMVectorSubtract(p, start);
                const float lengthSquared = XMVectorGetX(XMVector3LengthSq(axis));
                const float t = lengthSquared > 0.f
                    ? std::clamp(XMVectorGetX(XMVector3Dot(offset, axis)) / lengthSquared, 0.f, 1.f)
                    : 0.f;
                const XMVECTOR radial = XMVectorSubtract(offset, XMVectorScale(axis, t));
                const float density = volume->Radius - XMVectorGetX(XMVector3Length(radial));
                // Smooth the join between passages and chambers.
                const float overlap = std::max(CaveBlendWidth - std::abs(field - density), 0.f);
                field = std::max(field, density) + overlap * overlap / (4.f * CaveBlendWidth);
            }
            interior = std::max(interior, field);
        }
        if (interior == outside) return outside;

        const float rockNoise = 1.25f * Noise(x * .22f - 15.f, y * .21f + 2.f, z * .22f)
                              + .35f * Noise(x * .47f, y * .43f, z * .47f + 17.f);
        return interior + rockNoise;
    }

    float Density(float x, float y, float z)
    {
        // Union of outdoor air and cave air. Marching Cubes extracts the boundary of the remaining rock.
        return std::max(TerrainDensity(x, y, z), CaveDensity(x, y, z));
    }

    XMFLOAT3 Gradient(const XMFLOAT3& p)
    {
        constexpr float step = .35f;
        const XMVECTOR gradient = XMVectorSet(
            Density(p.x + step, p.y, p.z) - Density(p.x - step, p.y, p.z),
            Density(p.x, p.y + step, p.z) - Density(p.x, p.y - step, p.z),
            Density(p.x, p.y, p.z + step) - Density(p.x, p.y, p.z - step), 0.f);
        XMFLOAT3 normal{};
        XMStoreFloat3(&normal, XMVector3Normalize(gradient));
        return normal;
    }

    void BuildChunk(int startX, int startZ, std::vector<Vertex>& mesh)
    {
        constexpr int edge = ChunkSize + 1;
        std::vector<float> field(edge * edge * (VerticalCells + 1));
        auto index = [](int x, int y, int z) { return (y * edge + z) * edge + x; };
        auto position = [&](int x, int y, int z) {
            return XMFLOAT3{(startX + x) * CellSize, (BaseY + y) * CellSize, (startZ + z) * CellSize};
        };
        for (int y = 0; y <= VerticalCells; ++y)
            for (int z = 0; z < edge; ++z)
                for (int x = 0; x < edge; ++x)
                {
                    const auto p = position(x, y, z);
                    field[index(x, y, z)] = Density(p.x, p.y, p.z);
                }

        for (int y = 0; y < VerticalCells; ++y)
            for (int z = 0; z < ChunkSize; ++z)
                for (int x = 0; x < ChunkSize; ++x)
                {
                    float values[8]{};
                    unsigned mask = 0;
                    for (unsigned i = 0; i < 8; ++i)
                    {
                        const auto c = Corners[i];
                        values[i] = field[index(x + c.x, y + c.y, z + c.z)];
                        if (values[i] < 0.f) mask |= 1u << i;
                    }
                    const auto& triangles = marching_cubes::TriangleEdges[mask];
                    if (triangles[0] < 0) continue;

                    std::array<Vertex, 12> vertices{};
                    std::array<bool, 12> ready{};
                    auto vertexAt = [&](unsigned edgeId) -> const Vertex& {
                        auto& vertex = vertices[edgeId];
                        if (!ready[edgeId])
                        {
                            const auto a = Edges[edgeId][0], b = Edges[edgeId][1];
                            const auto p = Corners[a], q = Corners[b];
                            const auto p0 = position(x + p.x, y + p.y, z + p.z);
                            const auto p1 = position(x + q.x, y + q.y, z + q.z);
                            const float t = values[a] / (values[a] - values[b]);
                            vertex.Position = {Mix(p0.x, p1.x, t), Mix(p0.y, p1.y, t), Mix(p0.z, p1.z, t)};
                            vertex.Normal = Gradient(vertex.Position);
                            const auto& v = vertex.Position;
                            const float rockDepth = -TerrainDensity(v.x, v.y, v.z);
                            vertex.Underground = CaveDensity(v.x, v.y, v.z) > -1.f
                                ? Smooth(std::clamp((rockDepth - .65f) / 5.f, 0.f, 1.f)) : 0.f;
                            ready[edgeId] = true;
                        }
                        return vertex;
                    };
                    for (int i = 0; triangles[i] >= 0; i += 3)
                    {
                        // The case table uses the opposite winding to the outward density gradient.
                        mesh.push_back(vertexAt(triangles[i]));
                        mesh.push_back(vertexAt(triangles[i + 2]));
                        mesh.push_back(vertexAt(triangles[i + 1]));
                    }
                }
    }

    float TileNoise(float u, float v, int period, int layer)
    {
        const float x = u * period, y = v * period;
        const int ix = static_cast<int>(x), iy = static_cast<int>(y);
        const auto sample = [&](int dx, int dy) {
            return LatticeNoise((ix + dx) % period, layer, (iy + dy) % period);
        };
        const float tx = Smooth(x - ix), ty = Smooth(y - iy);
        return Mix(Mix(sample(0, 0), sample(1, 0), tx), Mix(sample(0, 1), sample(1, 1), tx), ty);
    }

    Image MakeSurfaceTexture()
    {
        constexpr uint32_t size = 128;
        Image image{size, size, std::vector<uint8_t>(size * size * 4)};
        for (uint32_t y = 0; y < size; ++y)
            for (uint32_t x = 0; x < size; ++x)
            {
                const float u = static_cast<float>(x) / size, v = static_cast<float>(y) / size;
                const float grain = .70f + .16f * TileNoise(u, v, 4, 1) + .13f * TileNoise(u, v, 11, 2)
                    + .11f * TileNoise(u, v, 29, 3) + .05f * TileNoise(u, v, 57, 4);
                const uint8_t level = static_cast<uint8_t>(255.f * std::clamp(grain, 0.f, 1.f));
                const auto i = (y * size + x) * 4;
                image.BGRA[i] = image.BGRA[i + 1] = image.BGRA[i + 2] = level;
                image.BGRA[i + 3] = 255;
            }
        return image;
    }
}

void MarchingCubesScene::Initialize(ID3D12Device* device, ID3D12CommandQueue* queue, DXGI_FORMAT format,
                                    uint32_t width, uint32_t height)
{
    BuildPipeline(device, format);
    m_depth.Resize(device, width, height);
    std::vector<Vertex> mesh;
    for (int z = -1; z <= 1; ++z)
        for (int x = -1; x <= 1; ++x)
        {
            BuildChunk(x * ChunkSize - ChunkSize / 2, z * ChunkSize - ChunkSize / 2, mesh);
            ++m_chunkCount;
        }
    if (mesh.empty()) throw std::runtime_error("Marching Cubes: empty isosurface");

    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    dx12::ThrowIfFailed(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)),
        "Marching Cubes allocator");
    dx12::ThrowIfFailed(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
        IID_PPV_ARGS(&cmd)), "Marching Cubes upload commands");

    ComPtr<ID3D12Resource> vertexUpload;
    const auto bytes = static_cast<uint32_t>(mesh.size() * sizeof(Vertex));
    m_vertices = dx12::CreateDefaultBuffer(device, cmd.Get(), mesh.data(), bytes, vertexUpload,
        D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    m_vertexCount = static_cast<uint32_t>(mesh.size());
    m_vertexView = {m_vertices->GetGPUVirtualAddress(), bytes, sizeof(Vertex)};

    const auto image = MakeSurfaceTexture();
    m_surface = dx12::CreateTexture2D(device, image.Width, image.Height, DXGI_FORMAT_B8G8R8A8_UNORM,
        D3D12_RESOURCE_STATE_COPY_DEST);
    std::vector<ComPtr<ID3D12Resource>> uploads;
    dx12::UploadTexture2D(device, cmd.Get(), m_surface.Get(), image, uploads);
    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    heap.NumDescriptors = 1;
    dx12::ThrowIfFailed(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_surfaceSrv)), "Marching Cubes SRV");
    device->CreateShaderResourceView(m_surface.Get(), nullptr, m_surfaceSrv->GetCPUDescriptorHandleForHeapStart());
    dx12::ExecuteAndWait(device, queue, cmd.Get());
}

void MarchingCubesScene::BuildPipeline(ID3D12Device* device, DXGI_FORMAT format)
{
    D3D12_ROOT_PARAMETER params[2]{};
    dx12::SetRootConstants(params[0], 0, 24);
    const auto range = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);
    dx12::SetRootTable(params[1], range, D3D12_SHADER_VISIBILITY_PIXEL);
    const auto sampler = dx12::StaticSampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR,
        D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_SHADER_VISIBILITY_PIXEL);
    D3D12_ROOT_SIGNATURE_DESC root{};
    root.pParameters = params;
    root.NumParameters = 2;
    root.pStaticSamplers = &sampler;
    root.NumStaticSamplers = 1;
    root.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    if (!dx12::CreateRootSignature(device, root, m_root)) throw std::runtime_error("Marching Cubes root signature");

    const D3D12_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    const auto vs = advanced::LoadShader(L"MarchingCubesVS.cso");
    const auto ps = advanced::LoadShader(L"MarchingCubesPS.cso");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = m_root.Get();
    pso.VS = dx12::ShaderBytecode(vs.Get());
    pso.PS = dx12::ShaderBytecode(ps.Get());
    pso.InputLayout = {layout, _countof(layout)};
    pso.RasterizerState = advanced::Rasterizer();
    pso.BlendState = advanced::OpaqueBlend();
    pso.DepthStencilState = advanced::DepthWrite();
    pso.SampleMask = UINT_MAX;
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = format;
    pso.DSVFormat = advanced::DepthTarget::Format;
    pso.SampleDesc.Count = 1;
    dx12::ThrowIfFailed(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_pipeline)), "Marching Cubes PSO");
}

void MarchingCubesScene::RecordCommands(ID3D12GraphicsCommandList* cmd, const XMFLOAT4X4& view,
    const XMFLOAT4X4& projection, const XMFLOAT3& eye, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
    D3D12_VIEWPORT viewport, D3D12_RECT scissor)
{
    struct { XMFLOAT4X4 ViewProjection; XMFLOAT4 Eye; XMFLOAT4 Fog; } constants{};
    static_assert(sizeof(constants) == 96);
    XMStoreFloat4x4(&constants.ViewProjection, XMLoadFloat4x4(&view) * XMLoadFloat4x4(&projection));
    constants.Eye = {eye.x, eye.y, eye.z, 1.f};
    const auto dsv = m_depth.Dsv();
    constexpr auto sky = SceneRenderTarget::DefaultClearColor;
    constants.Fog = {sky[0], sky[1], sky[2], sky[3]};
    cmd->RSSetViewports(1, &viewport);
    cmd->RSSetScissorRects(1, &scissor);
    cmd->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    cmd->ClearRenderTargetView(rtv, sky.data(), 0, nullptr);
    cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.f, 0, 0, nullptr);
    cmd->SetGraphicsRootSignature(m_root.Get());
    cmd->SetPipelineState(m_pipeline.Get());
    ID3D12DescriptorHeap* heaps[] = {m_surfaceSrv.Get()};
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
    cmd->SetGraphicsRootDescriptorTable(1, m_surfaceSrv->GetGPUDescriptorHandleForHeapStart());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &m_vertexView);
    cmd->DrawInstanced(m_vertexCount, 1, 0, 0);
}
