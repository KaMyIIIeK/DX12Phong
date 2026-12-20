#include "TerrainScene.h"

#include "Dx12Helpers.h"
#include "AssetPath.h"
#include "FrustumCuller.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <wincodec.h>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace
{
    // WIC exposes numeric, linear 16-bit grayscale values; no color conversion is used.
    std::vector<uint16_t> LoadHeightTile(IWICImagingFactory* factory, const std::string& name)
    {
        const auto path = ToWide(ResolveAsset(name));
        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                WICDecodeMetadataCacheOnLoad, &decoder)))
            throw std::runtime_error("Terrain: missing or unreadable height tile: " + name);
        ComPtr<IWICBitmapFrameDecode> frame;
        dx12::ThrowIfFailed(decoder->GetFrame(0, &frame), "Terrain height tile frame");
        UINT width=0, height=0;
        WICPixelFormatGUID format{};
        dx12::ThrowIfFailed(frame->GetSize(&width, &height), "Terrain height tile size");
        dx12::ThrowIfFailed(frame->GetPixelFormat(&format), "Terrain height tile format");
        constexpr UINT tileSize=1024;
        if (width != tileSize || height != tileSize || !IsEqualGUID(format, GUID_WICPixelFormat16bppGray))
            throw std::runtime_error("Terrain: expected a 1024x1024 16-bit grayscale PNG: " + name);
        std::vector<uint16_t> samples(tileSize*tileSize);
        dx12::ThrowIfFailed(frame->CopyPixels(nullptr, tileSize*sizeof(uint16_t),
            static_cast<UINT>(samples.size()*sizeof(uint16_t)), reinterpret_cast<BYTE*>(samples.data())),
            "Terrain height tile pixels");
        return samples;
    }
}

bool TerrainScene::Initialize(ID3D12Device* device, ID3D12CommandQueue* queue,
                              DXGI_FORMAT outputFormat, uint32_t width, uint32_t height)
{
    m_width = std::max(1u, width);
    m_height = std::max(1u, height);
    if (!BuildRootSignature(device) || !BuildShaders() || !BuildPipeline(device, outputFormat) ||
        !BuildConstantBuffer(device))
        return false;

    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    dx12::ThrowIfFailed(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
        IID_PPV_ARGS(&allocator)), "Terrain upload allocator");
    dx12::ThrowIfFailed(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
        allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "Terrain upload list");
    std::vector<ComPtr<ID3D12Resource>> uploads;
    if (!BuildGrid(device, list.Get(), uploads) || !BuildBox(device, list.Get(), uploads) ||
        !BuildHeightMap(device, list.Get(), uploads))
        return false;
    BuildBanana(device, list.Get(), uploads);
    dx12::ExecuteAndWait(device, queue, list.Get());
    BuildDepth(device);
    BuildShadowMap(device);
    return true;
}

void TerrainScene::Shutdown()
{
    if (m_passBuffer && m_mappedPass) m_passBuffer->Unmap(0, nullptr);
    m_mappedPass = nullptr;
    m_depth.Reset(); m_dsvHeap.Reset(); m_passBuffer.Reset();
    m_heightMap.Reset(); m_srvHeap.Reset();
    m_shadowMap.Reset(); m_shadowDsvHeap.Reset(); m_shadowPipeline.Reset(); m_shadowVS.Reset();
    m_vertexBuffer.Reset(); m_indexBuffer.Reset();
    m_boxVertexBuffer.Reset(); m_boxIndexBuffer.Reset();
    m_boxPipeline.Reset(); m_boxShadowPipeline.Reset();
    m_boxVS.Reset(); m_boxPS.Reset(); m_boxShadowVS.Reset();
    m_bananaVertexBuffer.Reset(); m_bananaIndexBuffer.Reset();
    m_bananaPipeline.Reset(); m_bananaPS.Reset();
    m_bananaPhase = 0.f;
    m_skyPipeline.Reset(); m_skyVS.Reset(); m_skyPS.Reset();
    m_pipeline.Reset(); m_wireframePipeline.Reset(); m_rootSignature.Reset(); m_vs.Reset(); m_ps.Reset();
    m_tiles.clear();
}

void TerrainScene::OnResize(ID3D12Device* device, uint32_t width, uint32_t height)
{
    if (!width || !height) return;
    m_width = width; m_height = height;
    m_depth.Reset(); m_dsvHeap.Reset();
    BuildDepth(device);
}

bool TerrainScene::BuildRootSignature(ID3D12Device* device)
{
    const auto range = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);
    const auto shadowRange = dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1);
    D3D12_ROOT_PARAMETER params[4]{};
    dx12::SetRootCbv(params[0], 0, D3D12_SHADER_VISIBILITY_ALL);
    dx12::SetRootConstants(params[1], 1, 8, D3D12_SHADER_VISIBILITY_ALL);
    dx12::SetRootTable(params[2], range, D3D12_SHADER_VISIBILITY_ALL);
    dx12::SetRootTable(params[3], shadowRange, D3D12_SHADER_VISIBILITY_PIXEL);
    const D3D12_STATIC_SAMPLER_DESC samplers[] = {
        dx12::StaticSampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_SHADER_VISIBILITY_ALL),
        dx12::ShadowComparisonSampler(1)};
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = static_cast<UINT>(_countof(params)); desc.pParameters = params;
    desc.NumStaticSamplers = static_cast<UINT>(_countof(samplers)); desc.pStaticSamplers = samplers;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    return dx12::CreateRootSignature(device, desc, m_rootSignature);
}

bool TerrainScene::BuildShaders()
{
    UINT flags = 0;
#if defined(_DEBUG)
    flags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
    const std::wstring path = ToWide(ResolveAsset("Shaders/TerrainScene.hlsl"));
    ComPtr<ID3DBlob> errors;
    auto compile = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& result) {
        errors.Reset();
        const HRESULT hr = D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
            entry, target, flags, 0, result.GetAddressOf(), errors.GetAddressOf());
        if (FAILED(hr))
        {
            if (errors) throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));
            dx12::ThrowIfFailed(hr, entry);
        }
        return true;
    };
    return compile("TerrainVS", "vs_5_0", m_vs) && compile("TerrainPS", "ps_5_0", m_ps)
        && compile("TerrainShadowVS", "vs_5_0", m_shadowVS)
        && compile("BoxVS", "vs_5_0", m_boxVS) && compile("BoxPS", "ps_5_0", m_boxPS)
        && compile("BoxShadowVS", "vs_5_0", m_boxShadowVS)
        && compile("BananaPS", "ps_5_0", m_bananaPS)
        && compile("SkyVS", "vs_5_0", m_skyVS) && compile("SkyPS", "ps_5_0", m_skyPS);
}

bool TerrainScene::BuildPipeline(ID3D12Device* device, DXGI_FORMAT outputFormat)
{
    D3D12_INPUT_ELEMENT_DESC layout[2] = {
        {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32_FLOAT,0,8,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = m_rootSignature.Get();
    pso.VS = dx12::ShaderBytecode(m_vs.Get()); pso.PS = dx12::ShaderBytecode(m_ps.Get());
    pso.InputLayout = {layout, static_cast<UINT>(_countof(layout))};
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    // Skirts are visible from either side and hide T-junction cracks between LOD levels.
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.RasterizerState.FrontCounterClockwise = FALSE;
    pso.RasterizerState.DepthClipEnable = TRUE;
    pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso.DepthStencilState.DepthEnable = TRUE;
    pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1; pso.RTVFormats[0] = outputFormat; pso.SampleDesc.Count = 1;
    if (FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_pipeline)))) return false;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_WIREFRAME;
    if (FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_wireframePipeline)))) return false;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;

    // A second pipeline writes only depth from the light's point of view.
    pso.VS = dx12::ShaderBytecode(m_shadowVS.Get());
    pso.PS = {};
    pso.NumRenderTargets = 0; pso.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
    pso.RasterizerState.DepthBias = 128;
    pso.RasterizerState.SlopeScaledDepthBias = 1.5f;
    if (FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_shadowPipeline)))) return false;

    D3D12_INPUT_ELEMENT_DESC boxLayout[2] = {
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
    };
    pso.InputLayout = {boxLayout, static_cast<UINT>(_countof(boxLayout))};
    pso.VS = dx12::ShaderBytecode(m_boxVS.Get()); pso.PS = dx12::ShaderBytecode(m_boxPS.Get());
    pso.NumRenderTargets = 1; pso.RTVFormats[0] = outputFormat;
    pso.RasterizerState.DepthBias = 0; pso.RasterizerState.SlopeScaledDepthBias = 0.f;
    if (FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_boxPipeline)))) return false;
    pso.PS = dx12::ShaderBytecode(m_bananaPS.Get());
    if (FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_bananaPipeline)))) return false;
    pso.VS = dx12::ShaderBytecode(m_boxShadowVS.Get()); pso.PS = {};
    pso.NumRenderTargets = 0; pso.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
    pso.RasterizerState.DepthBias = 128; pso.RasterizerState.SlopeScaledDepthBias = 1.5f;
    if (FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_boxShadowPipeline)))) return false;
    pso.InputLayout = {}; pso.VS = dx12::ShaderBytecode(m_skyVS.Get());
    pso.PS = dx12::ShaderBytecode(m_skyPS.Get());
    pso.NumRenderTargets=1; pso.RTVFormats[0]=outputFormat;
    pso.RasterizerState.DepthBias=0; pso.RasterizerState.SlopeScaledDepthBias=0.f;
    pso.DepthStencilState.DepthEnable=FALSE; pso.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
    pso.DSVFormat=DXGI_FORMAT_D32_FLOAT;
    return SUCCEEDED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_skyPipeline)));
}

void TerrainScene::AdjustAtmosphere(float rayleigh, float mie)
{
    m_rayleigh=std::clamp(m_rayleigh+rayleigh,0.05f,5.f);
    m_mie=std::clamp(m_mie+mie,0.05f,12.f);
}

void TerrainScene::RotateSun(float azimuth, float elevation)
{
    m_sunAzimuth = std::remainder(m_sunAzimuth + azimuth, XM_2PI);
    // Keep daylight above the horizon and the shadow camera away from its vertical singularity.
    m_sunElevation = std::clamp(m_sunElevation + elevation, XMConvertToRadians(1.f), XMConvertToRadians(85.f));
}

bool TerrainScene::BuildBox(ID3D12Device* device, ID3D12GraphicsCommandList* list,
                            std::vector<ComPtr<ID3D12Resource>>& uploads)
{
    // Each face has its own normal; the same unit box is reused for all ten cubes.
    const BoxVertex vertices[] = {
        {{-.5f,-.5f,-.5f},{0,0,-1}}, {{-.5f,.5f,-.5f},{0,0,-1}}, {{.5f,.5f,-.5f},{0,0,-1}}, {{.5f,-.5f,-.5f},{0,0,-1}},
        {{.5f,-.5f,.5f},{0,0,1}}, {{.5f,.5f,.5f},{0,0,1}}, {{-.5f,.5f,.5f},{0,0,1}}, {{-.5f,-.5f,.5f},{0,0,1}},
        {{-.5f,-.5f,.5f},{-1,0,0}}, {{-.5f,.5f,.5f},{-1,0,0}}, {{-.5f,.5f,-.5f},{-1,0,0}}, {{-.5f,-.5f,-.5f},{-1,0,0}},
        {{.5f,-.5f,-.5f},{1,0,0}}, {{.5f,.5f,-.5f},{1,0,0}}, {{.5f,.5f,.5f},{1,0,0}}, {{.5f,-.5f,.5f},{1,0,0}},
        {{-.5f,.5f,-.5f},{0,1,0}}, {{-.5f,.5f,.5f},{0,1,0}}, {{.5f,.5f,.5f},{0,1,0}}, {{.5f,.5f,-.5f},{0,1,0}},
        {{-.5f,-.5f,.5f},{0,-1,0}}, {{-.5f,-.5f,-.5f},{0,-1,0}}, {{.5f,-.5f,-.5f},{0,-1,0}}, {{.5f,-.5f,.5f},{0,-1,0}},
    };
    uint32_t indices[36]{};
    for (uint32_t face=0; face<6; ++face)
    {
        const uint32_t v=face*4, i=face*6;
        indices[i]=v; indices[i+1]=v+1; indices[i+2]=v+2;
        indices[i+3]=v; indices[i+4]=v+2; indices[i+5]=v+3;
    }
    ComPtr<ID3D12Resource> vbUpload, ibUpload;
    m_boxVertexBuffer=dx12::CreateDefaultBuffer(device,list,vertices,sizeof(vertices),vbUpload);
    m_boxIndexBuffer=dx12::CreateDefaultBuffer(device,list,indices,sizeof(indices),ibUpload);
    uploads.push_back(vbUpload); uploads.push_back(ibUpload);
    m_boxVbv={m_boxVertexBuffer->GetGPUVirtualAddress(),sizeof(vertices),sizeof(BoxVertex)};
    m_boxIbv={m_boxIndexBuffer->GetGPUVirtualAddress(),sizeof(indices),DXGI_FORMAT_R32_UINT};
    return true;
}

void TerrainScene::BuildBanana(ID3D12Device* device, ID3D12GraphicsCommandList* list,
                               std::vector<ComPtr<ID3D12Resource>>& uploads)
{
    constexpr uint32_t rings = 41;
    constexpr uint32_t sides = 20;
    // Sweep a tapered, slightly ridged cross-section along a curved centerline.
    const auto surface = [](float t, float around) {
        const float arc = -1.16f + 2.20f * t;
        const float body = std::pow(std::max(0.f, std::sin(t * XM_PI)), 0.68f);
        const float radius = (0.023f + 0.148f * body) * (1.f + 0.07f * std::cos(5.f * around));
        const float radial = 1.f + radius * std::cos(around);
        return XMVectorSet(radial * std::sin(arc), 0.68f - radial * std::cos(arc),
                           radius * std::sin(around), 0.f);
    };

    std::vector<BoxVertex> vertices;
    std::vector<uint32_t> indices;
    vertices.reserve(rings * sides + 2);
    indices.reserve((rings - 1) * sides * 6 + sides * 6);
    for (uint32_t ring = 0; ring < rings; ++ring)
    {
        const float t = static_cast<float>(ring) / (rings - 1);
        for (uint32_t side = 0; side < sides; ++side)
        {
            const float angle = XM_2PI * side / sides;
            const auto tangent = surface(std::min(1.f, t + 0.002f), angle)
                               - surface(std::max(0.f, t - 0.002f), angle);
            const auto around = surface(t, angle + 0.002f) - surface(t, angle - 0.002f);
            BoxVertex vertex{};
            XMStoreFloat3(&vertex.Position, surface(t, angle));
            XMStoreFloat3(&vertex.Normal, XMVector3Normalize(XMVector3Cross(tangent, around)));
            vertices.push_back(vertex);
            if (ring + 1 < rings)
            {
                const uint32_t a = ring * sides + side;
                const uint32_t b = a + sides;
                const uint32_t d = ring * sides + (side + 1) % sides;
                indices.insert(indices.end(), {a, b, d, b, d + sides, d});
            }
        }
    }

    const auto addCap = [&](float arc, uint32_t first, float sign) {
        const uint32_t center = static_cast<uint32_t>(vertices.size());
        vertices.push_back({{std::sin(arc), 0.68f - std::cos(arc), 0.f},
                            {sign * std::cos(arc), sign * std::sin(arc), 0.f}});
        for (uint32_t side = 0; side < sides; ++side)
        {
            const uint32_t a = first + side, b = first + (side + 1) % sides;
            if (sign < 0.f) indices.insert(indices.end(), {center, a, b});
            else indices.insert(indices.end(), {center, b, a});
        }
    };
    addCap(-1.16f, 0, -1.f);
    addCap(1.04f, (rings - 1) * sides, 1.f);

    const auto vbSize = static_cast<UINT>(vertices.size() * sizeof(BoxVertex));
    const auto ibSize = static_cast<UINT>(indices.size() * sizeof(uint32_t));
    ComPtr<ID3D12Resource> vbUpload, ibUpload;
    m_bananaVertexBuffer = dx12::CreateDefaultBuffer(device, list, vertices.data(), vbSize, vbUpload);
    m_bananaIndexBuffer = dx12::CreateDefaultBuffer(device, list, indices.data(), ibSize, ibUpload);
    uploads.push_back(vbUpload);
    uploads.push_back(ibUpload);
    m_bananaVbv = {m_bananaVertexBuffer->GetGPUVirtualAddress(), vbSize, sizeof(BoxVertex)};
    m_bananaIbv = {m_bananaIndexBuffer->GetGPUVirtualAddress(), ibSize, DXGI_FORMAT_R32_UINT};
}

bool TerrainScene::BuildGrid(ID3D12Device* device, ID3D12GraphicsCommandList* list,
                             std::vector<ComPtr<ID3D12Resource>>& uploads)
{
    std::vector<Vertex> vertices;
    vertices.reserve(GridResolution * GridResolution + GridResolution * 4);
    for (uint32_t z = 0; z < GridResolution; ++z)
        for (uint32_t x = 0; x < GridResolution; ++x)
            vertices.push_back({{static_cast<float>(x)/(GridResolution-1),
                                 static_cast<float>(z)/(GridResolution-1)},0.f,0.f});
    std::vector<uint32_t> indices;
    for (uint32_t z = 0; z + 1 < GridResolution; ++z)
        for (uint32_t x = 0; x + 1 < GridResolution; ++x)
        {
            const uint32_t a=z*GridResolution+x, b=a+1, c=a+GridResolution, d=c+1;
            indices.insert(indices.end(), {a,c,b,b,c,d});
        }
    // Duplicate each edge and connect it to the original edge with triangles.
    auto skirt = [&](const std::vector<uint32_t>& edge) {
        const uint32_t firstSkirt = static_cast<uint32_t>(vertices.size());
        for (uint32_t original : edge)
        {
            Vertex v=vertices[original]; v.Skirt=1.f;
            vertices.push_back(v);
        }
        for (uint32_t i=0;i+1<edge.size();++i)
            indices.insert(indices.end(), {edge[i],firstSkirt+i,edge[i+1],edge[i+1],firstSkirt+i,firstSkirt+i+1});
    };
    std::vector<uint32_t> edge;
    for(uint32_t i=0;i<GridResolution;++i) edge.push_back(i); skirt(edge); edge.clear();
    for(uint32_t i=0;i<GridResolution;++i) edge.push_back(i*GridResolution+GridResolution-1); skirt(edge); edge.clear();
    for(uint32_t i=GridResolution;i-- >0;) edge.push_back((GridResolution-1)*GridResolution+i); skirt(edge); edge.clear();
    for(uint32_t i=GridResolution;i-- >0;) edge.push_back(i*GridResolution); skirt(edge);

    ComPtr<ID3D12Resource> vbUpload, ibUpload;
    m_vertexBuffer = dx12::CreateDefaultBuffer(device,list,vertices.data(),vertices.size()*sizeof(Vertex),vbUpload);
    m_indexBuffer = dx12::CreateDefaultBuffer(device,list,indices.data(),indices.size()*sizeof(uint32_t),ibUpload);
    uploads.push_back(vbUpload); uploads.push_back(ibUpload);
    m_vbv={m_vertexBuffer->GetGPUVirtualAddress(),static_cast<UINT>(vertices.size()*sizeof(Vertex)),sizeof(Vertex)};
    m_ibv={m_indexBuffer->GetGPUVirtualAddress(),static_cast<UINT>(indices.size()*sizeof(uint32_t)),DXGI_FORMAT_R32_UINT};
    m_indexCount=static_cast<uint32_t>(indices.size());
    return true;
}

bool TerrainScene::BuildHeightMap(ID3D12Device* device, ID3D12GraphicsCommandList* list,
                                  std::vector<ComPtr<ID3D12Resource>>& uploads)
{
    const HRESULT comResult=CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
        dx12::ThrowIfFailed(comResult, "Terrain COM initialization");
    struct ComGuard { bool initialized; ~ComGuard() { if(initialized) CoUninitialize(); } } guard{SUCCEEDED(comResult)};
    ComPtr<IWICImagingFactory> factory;
    dx12::ThrowIfFailed(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory)), "Terrain WIC factory");
    constexpr uint32_t tileSize=1024;
    std::vector<float> heights(static_cast<size_t>(HeightMapSize)*HeightMapSize);
    // Adjacent image tiles share their last/first row or column of samples.
    for(uint32_t tz=0;tz<2;++tz)
        for(uint32_t tx=0;tx<2;++tx)
        {
            const std::string name="Terrain/Heightmaps/wgen_x"+std::to_string(tx)+"_y"+std::to_string(tz)+".png";
            const auto tile=LoadHeightTile(factory.Get(),name);
            for(uint32_t z=0;z<tileSize;++z)
                for(uint32_t x=0;x<tileSize;++x)
                {
                    const size_t dst=static_cast<size_t>(tz*(tileSize-1)+z)*HeightMapSize+tx*(tileSize-1)+x;
                    const float height=static_cast<float>(tile[static_cast<size_t>(z)*tileSize+x])/65535.f;
                    if (((tx && x==0) || (tz && z==0)) && heights[dst]!=height)
                        throw std::runtime_error("Terrain: mismatched shared height tile border: "+name);
                    heights[dst]=height;
                }
        }
    // Level a small patch of the heightmap under the cube and blend it into the terrain.
    // This lets the lowest cube sit directly on the ground across its whole footprint.
    auto sampleIndex=[](float world) {
        return static_cast<int>((world/TerrainSize+0.5f)*(HeightMapSize-1));
    };
    constexpr float flatRadius=CubeSize*.5f+1.f;
    constexpr float blendWidth=5.f;
    constexpr float outerRadius=flatRadius+blendWidth;
    const int x0=std::max(0,sampleIndex(TowerX-outerRadius)-1);
    const int x1=std::min(static_cast<int>(HeightMapSize)-1,sampleIndex(TowerX+outerRadius)+1);
    const int z0=std::max(0,sampleIndex(TowerZ-outerRadius)-1);
    const int z1=std::min(static_cast<int>(HeightMapSize)-1,sampleIndex(TowerZ+outerRadius)+1);
    const float flatHeight=heights[static_cast<size_t>(sampleIndex(TowerZ))*HeightMapSize+sampleIndex(TowerX)];
    m_towerBase=flatHeight*MaxHeight-0.02f;
    for (int z=z0; z<=z1; ++z)
        for (int x=x0; x<=x1; ++x)
        {
            const float wx=(static_cast<float>(x)/(HeightMapSize-1)-.5f)*TerrainSize;
            const float wz=(static_cast<float>(z)/(HeightMapSize-1)-.5f)*TerrainSize;
            const float distance=std::max(std::abs(wx-TowerX),std::abs(wz-TowerZ));
            const float t=std::clamp((distance-flatRadius)/blendWidth,0.f,1.f);
            const float smooth=t*t*(3.f-2.f*t);
            float& h=heights[static_cast<size_t>(z)*HeightMapSize+x];
            h=flatHeight+(h-flatHeight)*smooth;
        }
    m_heightMap=dx12::CreateTexture2D(device,HeightMapSize,HeightMapSize,DXGI_FORMAT_R32_FLOAT,D3D12_RESOURCE_STATE_COPY_DEST);
    const auto desc=m_heightMap->GetDesc(); D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{}; UINT64 bytes=0;
    device->GetCopyableFootprints(&desc,0,1,0,&fp,nullptr,nullptr,&bytes);
    const auto uploadHeap=dx12::HeapProperties(D3D12_HEAP_TYPE_UPLOAD); const auto uploadDesc=dx12::BufferDesc(bytes);
    ComPtr<ID3D12Resource> upload;
    dx12::ThrowIfFailed(device->CreateCommittedResource(&uploadHeap,D3D12_HEAP_FLAG_NONE,&uploadDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&upload)),"Terrain height upload");
    void* mapped=nullptr; D3D12_RANGE noRead{0,0}; upload->Map(0,&noRead,&mapped);
    for(uint32_t y=0;y<HeightMapSize;++y)
        std::memcpy(static_cast<uint8_t*>(mapped)+fp.Offset+y*fp.Footprint.RowPitch,
                    heights.data()+static_cast<size_t>(y)*HeightMapSize,HeightMapSize*sizeof(float));
    upload->Unmap(0,nullptr);
    D3D12_TEXTURE_COPY_LOCATION dst{},src{}; dst.pResource=m_heightMap.Get(); dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource=upload.Get(); src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint=fp;
    list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
    D3D12_RESOURCE_BARRIER barrier{}; barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource=m_heightMap.Get(); barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; list->ResourceBarrier(1,&barrier);
    uploads.push_back(upload);
    D3D12_DESCRIPTOR_HEAP_DESC heap{}; heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap.NumDescriptors=2;
    heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    dx12::ThrowIfFailed(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&m_srvHeap)),"Terrain SRV heap");
    m_srvStride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{}; srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Format=DXGI_FORMAT_R32_FLOAT; srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D; srv.Texture2D.MipLevels=1;
    device->CreateShaderResourceView(m_heightMap.Get(),&srv,m_srvHeap->GetCPUDescriptorHandleForHeapStart());
    return true;
}

bool TerrainScene::BuildConstantBuffer(ID3D12Device* device)
{
    const auto heap=dx12::HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
    const auto desc=dx12::BufferDesc(dx12::AlignConstantBufferSize(sizeof(PassConstants)));
    dx12::ThrowIfFailed(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
        D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&m_passBuffer)),"Terrain constants");
    D3D12_RANGE range{0,0};
    return SUCCEEDED(m_passBuffer->Map(0,&range,reinterpret_cast<void**>(&m_mappedPass)));
}

void TerrainScene::BuildDepth(ID3D12Device* device)
{
    D3D12_DESCRIPTOR_HEAP_DESC heap{}; heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV; heap.NumDescriptors=1;
    dx12::ThrowIfFailed(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&m_dsvHeap)),"Terrain DSV heap");
    D3D12_CLEAR_VALUE clear{}; clear.Format=DXGI_FORMAT_D32_FLOAT; clear.DepthStencil.Depth=1.f;
    m_depth=dx12::CreateTexture2D(device,m_width,m_height,DXGI_FORMAT_D32_FLOAT,D3D12_RESOURCE_STATE_DEPTH_WRITE,
        D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,&clear);
    device->CreateDepthStencilView(m_depth.Get(),nullptr,m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
}

void TerrainScene::BuildShadowMap(ID3D12Device* device)
{
    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; heap.NumDescriptors = 1;
    dx12::ThrowIfFailed(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&m_shadowDsvHeap)),"Terrain shadow DSV heap");
    D3D12_CLEAR_VALUE clear{};
    clear.Format = DXGI_FORMAT_D32_FLOAT; clear.DepthStencil.Depth = 1.f;
    m_shadowState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    m_shadowMap = dx12::CreateTexture2D(device,ShadowMapSize,ShadowMapSize,DXGI_FORMAT_R32_TYPELESS,
        m_shadowState,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,&clear);
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format = DXGI_FORMAT_D32_FLOAT; dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device->CreateDepthStencilView(m_shadowMap.Get(),&dsv,m_shadowDsvHeap->GetCPUDescriptorHandleForHeapStart());
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R32_FLOAT; srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv.Texture2D.MipLevels = 1;
    auto handle = m_srvHeap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += m_srvStride;
    device->CreateShaderResourceView(m_shadowMap.Get(),&srv,handle);
}

void TerrainScene::DrawShadowMap(ID3D12GraphicsCommandList* cmdList)
{
    dx12::TransitionResource(cmdList,m_shadowMap.Get(),m_shadowState,D3D12_RESOURCE_STATE_DEPTH_WRITE);
    const D3D12_VIEWPORT viewport{0.f,0.f,static_cast<float>(ShadowMapSize),static_cast<float>(ShadowMapSize),0.f,1.f};
    const D3D12_RECT scissor{0,0,static_cast<LONG>(ShadowMapSize),static_cast<LONG>(ShadowMapSize)};
    const auto dsv=m_shadowDsvHeap->GetCPUDescriptorHandleForHeapStart();
    cmdList->RSSetViewports(1,&viewport); cmdList->RSSetScissorRects(1,&scissor);
    cmdList->OMSetRenderTargets(0,nullptr,FALSE,&dsv);
    cmdList->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,1.f,0,0,nullptr);
    cmdList->SetGraphicsRootSignature(m_rootSignature.Get()); cmdList->SetPipelineState(m_shadowPipeline.Get());
    cmdList->SetGraphicsRootConstantBufferView(0,m_passBuffer->GetGPUVirtualAddress());
    ID3D12DescriptorHeap* heaps[]={m_srvHeap.Get()}; cmdList->SetDescriptorHeaps(1,heaps);
    cmdList->SetGraphicsRootDescriptorTable(2,m_srvHeap->GetGPUDescriptorHandleForHeapStart());
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmdList->IASetVertexBuffers(0,1,&m_vbv); cmdList->IASetIndexBuffer(&m_ibv);
    // Use the same LOD geometry as the camera, including off-camera casters.
    constexpr uint32_t surfaceIndices = (GridResolution-1)*(GridResolution-1)*6;
    for(const Tile& selected:m_tiles)
    {
        const float tile[8]={selected.X,selected.Z,selected.Size,static_cast<float>(selected.Level),
            0.f,0.f,SkirtDepth,0.f};
        cmdList->SetGraphicsRoot32BitConstants(1,8,tile,0);
        // Skirts hide LOD seams but should not cast artificial walls of shadow.
        cmdList->DrawIndexedInstanced(surfaceIndices,1,0,0,0);
    }
    DrawTower(cmdList,true);
    DrawBanana(cmdList, true);
    dx12::TransitionResource(cmdList,m_shadowMap.Get(),m_shadowState,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

void TerrainScene::DrawTower(ID3D12GraphicsCommandList* cmdList, bool shadowPass)
{
    cmdList->SetPipelineState(shadowPass ? m_boxShadowPipeline.Get() : m_boxPipeline.Get());
    cmdList->IASetVertexBuffers(0,1,&m_boxVbv); cmdList->IASetIndexBuffer(&m_boxIbv);
    auto drawBox=[&](float centerY) {
        // For object draws gTile = position and width; gTileFlags = height, depth, yaw, shadows.
        const float constants[8]={TowerX,centerY,TowerZ,CubeSize,CubeSize,CubeSize,0.f,m_shadowsEnabled?1.f:0.f};
        cmdList->SetGraphicsRoot32BitConstants(1,8,constants,0);
        cmdList->DrawIndexedInstanced(36,1,0,0,0);
    };
    for (uint32_t i=0; i<TowerCubeCount; ++i)
        drawBox(m_towerBase+(static_cast<float>(i)+.5f)*CubeSize);
}

void TerrainScene::DrawBanana(ID3D12GraphicsCommandList* cmdList, bool shadowPass)
{
    if (m_atmosphereMode) return;
    constexpr float size = 15.f;
    const float constants[8] = {
        19.f + 13.f * std::sin(m_bananaPhase), 87.f + 4.f * std::sin(2.f * m_bananaPhase),
        -133.f + 7.f * std::cos(m_bananaPhase), size, size, size,
        -.22f + .46f * std::sin(m_bananaPhase), m_shadowsEnabled ? 1.f : 0.f
    };
    cmdList->SetPipelineState(shadowPass ? m_boxShadowPipeline.Get() : m_bananaPipeline.Get());
    cmdList->IASetVertexBuffers(0, 1, &m_bananaVbv);
    cmdList->IASetIndexBuffer(&m_bananaIbv);
    cmdList->SetGraphicsRoot32BitConstants(1, 8, constants, 0);
    cmdList->DrawIndexedInstanced(m_bananaIbv.SizeInBytes / sizeof(uint32_t), 1, 0, 0, 0);
}

void TerrainScene::SelectTiles(const XMFLOAT4X4& viewProj, const XMFLOAT3& eye, bool cull)
{
    m_tiles.clear(); m_lodLevelMask=0;
    const Frustum frustum=Frustum::FromViewProj(viewProj);
    SelectNode(-TerrainSize*.5f,-TerrainSize*.5f,TerrainSize,0,frustum,eye,cull);
}

void TerrainScene::SelectNode(float x,float z,float size,uint32_t level,const Frustum& frustum,const XMFLOAT3& eye,bool cull)
{
    const AABB bounds{{x,-SkirtDepth,z},{x+size,MaxHeight,z+size}};
    if(cull && !frustum.Intersects(bounds)) return;
    const float cx=x+size*.5f,cz=z+size*.5f;
    const float dx=eye.x-cx,dz=eye.z-cz;
    const float distance=std::sqrt(dx*dx+dz*dz);
    const uint32_t uniformLevel=5;
    const bool split=m_adaptiveLod ? (level<MaxLevel && distance<size*2.15f) : (level<uniformLevel);
    if(split)
    {
        const float half=size*.5f;
        SelectNode(x,z,half,level+1,frustum,eye,cull); SelectNode(x+half,z,half,level+1,frustum,eye,cull);
        SelectNode(x,z+half,half,level+1,frustum,eye,cull); SelectNode(x+half,z+half,half,level+1,frustum,eye,cull);
        return;
    }
    m_tiles.push_back({x,z,size,level}); m_lodLevelMask|=(1u<<level);
}

void TerrainScene::RecordCommands(ID3D12GraphicsCommandList* cmdList,const XMFLOAT4X4& view,
                                  const XMFLOAT4X4& proj,const XMFLOAT3& eye,
                                  D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,D3D12_VIEWPORT viewport,D3D12_RECT scissor,
                                  float dt)
{
    if (!m_atmosphereMode)
        m_bananaPhase = std::fmod(m_bananaPhase + std::max(dt, 0.f) * 0.65f, XM_2PI);

    const XMMATRIX projection = XMLoadFloat4x4(&proj);
    XMMATRIX viewRotation = XMLoadFloat4x4(&view);
    const XMMATRIX vp = viewRotation * projection;
    XMFLOAT4X4 viewProj{};
    XMStoreFloat4x4(&viewProj, vp);

    // Reconstruct sky rays using camera rotation and projection only.
    viewRotation.r[3] = XMVectorSet(0.f, 0.f, 0.f, 1.f);
    const XMMATRIX clipToWorldDirection = XMMatrixInverse(nullptr, viewRotation * projection);

    // Use the same azimuth convention as the camera: positive turns from +Z toward +X.
    const float horizontal = std::cos(m_sunElevation);
    const XMVECTOR directionToSun = XMVector3Normalize(m_atmosphereMode
        ? XMVectorSet(horizontal * std::sin(m_sunAzimuth), std::sin(m_sunElevation),
                      horizontal * std::cos(m_sunAzimuth), 0.f)
        : XMVectorSet(-.80f, .35f, -.45f, 0.f));
    const XMVECTOR center=XMVectorSet(0.f,MaxHeight*.5f,0.f,1.f);
    const XMVECTOR lightEye = XMVectorAdd(center, XMVectorScale(directionToSun, 600.f));
    const XMMATRIX lightView=XMMatrixLookAtLH(lightEye,center,XMVectorSet(0.f,1.f,0.f,0.f));
    const XMMATRIX lightProj=XMMatrixOrthographicLH(800.f,800.f,1.f,1200.f);
    PassConstants cb{}; XMStoreFloat4x4(&cb.ViewProj,XMMatrixTranspose(vp));
    XMStoreFloat4x4(&cb.LightViewProj,XMMatrixTranspose(lightView*lightProj));
    XMStoreFloat4x4(&cb.ClipToWorldDirection, XMMatrixTranspose(clipToWorldDirection));
    cb.EyeAndTerrainSize = {eye.x, eye.y, eye.z, TerrainSize};
    XMStoreFloat4(&cb.DirectionToSun, directionToSun);
    cb.HeightAndTexel={MaxHeight,1.f/HeightMapSize,1.f/ShadowMapSize,0.f};
    cb.Atmosphere={m_atmosphereMode?1.f:0.f,m_aerialPerspective?1.f:0.f,m_rayleigh,m_mie*(m_dirtyAtmosphere?5.f:1.f)};
    std::memcpy(m_mappedPass,&cb,sizeof(cb));
    if (m_shadowsEnabled)
    {
        SelectTiles(viewProj,eye,false);
        DrawShadowMap(cmdList);
    }
    SelectTiles(viewProj,eye,m_frustumCulling);
    const float clear[4]={.18f,.22f,.33f,1.f}; const auto dsv=m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
    cmdList->RSSetViewports(1,&viewport); cmdList->RSSetScissorRects(1,&scissor);
    cmdList->OMSetRenderTargets(1,&outputRtv,FALSE,&dsv);
    cmdList->ClearRenderTargetView(outputRtv,clear,0,nullptr); cmdList->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,1.f,0,0,nullptr);
    cmdList->SetGraphicsRootSignature(m_rootSignature.Get());
    cmdList->SetGraphicsRootConstantBufferView(0,m_passBuffer->GetGPUVirtualAddress());
    ID3D12DescriptorHeap* heaps[]={m_srvHeap.Get()}; cmdList->SetDescriptorHeaps(1,heaps);
    cmdList->SetGraphicsRootDescriptorTable(2,m_srvHeap->GetGPUDescriptorHandleForHeapStart());
    auto shadowSrv=m_srvHeap->GetGPUDescriptorHandleForHeapStart(); shadowSrv.ptr+=m_srvStride;
    cmdList->SetGraphicsRootDescriptorTable(3,shadowSrv);
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (m_atmosphereMode)
    {
        cmdList->SetPipelineState(m_skyPipeline.Get());
        cmdList->DrawInstanced(3,1,0,0);
    }
    cmdList->SetPipelineState(!m_atmosphereMode && m_wireframe
        ? m_wireframePipeline.Get() : m_pipeline.Get());
    cmdList->IASetVertexBuffers(0,1,&m_vbv); cmdList->IASetIndexBuffer(&m_ibv);
    for(const Tile& tile:m_tiles)
    {
        const float constants[8]={tile.X,tile.Z,tile.Size,static_cast<float>(tile.Level),m_lodColors?1.f:0.f,
                                  static_cast<float>(MaxLevel),SkirtDepth,m_shadowsEnabled?1.f:0.f};
        cmdList->SetGraphicsRoot32BitConstants(1,8,constants,0);
        cmdList->DrawIndexedInstanced(m_indexCount,1,0,0,0);
    }
    DrawTower(cmdList,false);
    DrawBanana(cmdList, false);
}
