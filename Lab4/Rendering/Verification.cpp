#include "RenderingSystem.h"
#include "SceneProfiles.h"
#include "DeferredScene.h"
#include "ParticleScene.h"
#include "ScatterScene.h"
#include "SceneObjectManager.h"
#include "AssetPath.h"
#include "Dx12Helpers.h"
#include <d3d12sdklayers.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>
#include <set>

using namespace DirectX;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

// Capture the actual render target before Present; no desktop screenshots or mocks.
void RenderingSystem::CaptureFrame(const std::wstring& path)
{
    auto desc = CurrentBackBuffer()->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT64 bytes = 0;
    m_device->GetCopyableFootprints(&desc, 0, 1, 0, &fp, nullptr, nullptr, &bytes);
    auto heap = dx12::HeapProperties(D3D12_HEAP_TYPE_READBACK);
    auto bufferDesc = dx12::BufferDesc(bytes);
    ComPtr<ID3D12Resource> readback;
    dx12::ThrowIfFailed(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)), "capture buffer");
    TransitionCurrentBackBuffer(D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
    src.pResource = CurrentBackBuffer().Get(); src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.pResource = readback.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = fp;
    m_cmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    dx12::ThrowIfFailed(m_cmdList->Close(), "capture close");
    ID3D12CommandList* lists[] = {m_cmdList.Get()};
    m_cmdQueue->ExecuteCommandLists(1, lists); FlushGpu();
    void* data = nullptr;
    D3D12_RANGE range{0, static_cast<SIZE_T>(bytes)};
    dx12::ThrowIfFailed(readback->Map(0, &range, &data), "capture map");
    std::ofstream out(fs::path(path), std::ios::binary);
    out << "P6\n" << m_width << " " << m_height << "\n255\n";
    for (uint32_t y=0; y<m_height; ++y)
        for (uint32_t x=0; x<m_width; ++x)
            out.write(reinterpret_cast<char*>(data)+fp.Offset+y*fp.Footprint.RowPitch+x*4, 3);
    readback->Unmap(0, nullptr);
    if (!out) throw std::runtime_error("Cannot save GPU capture");
    dx12::ThrowIfFailed(m_cmdAlloc->Reset(), "capture allocator reset");
    dx12::ThrowIfFailed(m_cmdList->Reset(m_cmdAlloc.Get(), nullptr), "capture list reset");
}

uint32_t RenderingSystem::CheckDebugMessages(const std::wstring& path)
{
    std::ofstream out(fs::path(path), std::ios::app);
    ComPtr<ID3D12InfoQueue> queue;
    if (!m_debugAvailable || FAILED(m_device.As(&queue))) { out << "DEBUG_LAYER_UNAVAILABLE\n"; return 0; }
    uint32_t errors=0;
    for (UINT64 i=0; i<queue->GetNumStoredMessages(); ++i)
    {
        SIZE_T size=0; queue->GetMessage(i,nullptr,&size);
        std::vector<uint8_t> storage(size);
        auto* msg=reinterpret_cast<D3D12_MESSAGE*>(storage.data());
        queue->GetMessage(i,msg,&size);
        out << "severity=" << msg->Severity << " id=" << msg->ID << " " << msg->pDescription << "\n";
        if (msg->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++errors;
    }
    queue->ClearStoredMessages();
    return errors;
}

void RenderingSystem::Verify(const std::wstring& directory)
{
    fs::path dir(directory); fs::create_directories(dir);
    std::ofstream log(dir/L"checks.txt");
    std::ofstream(dir/L"d3d12.txt");
    std::ofstream(dir/L"failure.txt");
    std::ofstream(dir/L"d3d12_shutdown.txt");
    auto require=[&](bool ok,const std::string& name) { log << (ok?"PASS ":"FAIL ") << name << std::endl; if(!ok) throw std::runtime_error(name); };
    ComPtr<ID3D12InfoQueue> verificationInfoQueue;
    const bool debugChecked = m_debugAvailable && SUCCEEDED(m_device.As(&verificationInfoQueue));
    log << "D3D12 debug layer and info queue: " << (debugChecked?"available":"unavailable") << std::endl;
    ComPtr<IDXGIAdapter1> adapter;
    if(SUCCEEDED(m_factory->EnumAdapterByLuid(m_device->GetAdapterLuid(),IID_PPV_ARGS(&adapter))))
    { DXGI_ADAPTER_DESC1 info{}; adapter->GetDesc1(&info); log << "Adapter: " << asset::ToUtf8(fs::path(info.Description)) << std::endl; }
    D3D12_QUERY_HEAP_DESC queryDesc{}; queryDesc.Type=D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS; queryDesc.Count=1;
    dx12::ThrowIfFailed(m_device->CreateQueryHeap(&queryDesc,IID_PPV_ARGS(&m_verifyQueries)),"statistics query");
    auto statsHeap=dx12::HeapProperties(D3D12_HEAP_TYPE_READBACK); auto statsDesc=dx12::BufferDesc(sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS));
    dx12::ThrowIfFailed(m_device->CreateCommittedResource(&statsHeap,D3D12_HEAP_FLAG_NONE,&statsDesc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&m_verifyStats)),"statistics readback");
    auto stats=[&]() { void* data=nullptr; D3D12_RANGE r{0,sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS)}; m_verifyStats->Map(0,&r,&data); auto value=*static_cast<D3D12_QUERY_DATA_PIPELINE_STATISTICS*>(data); m_verifyStats->Unmap(0,nullptr); return value; };
    OnResize(960,540);
    uint32_t debugErrors=0;
    auto shot=[&](const wchar_t* name,float dt=0.f) {
        m_capturePath=(dir/(std::wstring(name)+L".ppm")).wstring(); Draw(dt);
        debugErrors+=CheckDebugMessages((dir/L"d3d12.txt").wstring());
        log << "CAPTURE " << asset::ToUtf8(fs::path(name)) << " scene=" << m_sceneMode
            << " size=" << m_width << "x" << m_height << " eye=" << m_eye.x << "," << m_eye.y << "," << m_eye.z
            << " near=" << m_nearClip << " far=" << m_farClip << std::endl;
    };
    auto select=[&](int mode) {
        std::string error; require(SetSceneMode(mode,&error),"load scene "+std::to_string(mode+1)+" "+error);
        auto c=scene_profiles::CameraForLab(mode); SetProjectionClipRange(c.NearClip,c.FarClip); SetCamera(c.Position,c.Yaw,c.Pitch);
        m_effect=PostProcessPass::EffectMode::Nothing; m_color=PostProcessPass::ColorMode::HdrGamma;
    };
    if (m_terrainOnly)
    {
        select(Terrain);
        auto terrainShot=[&](const wchar_t* name) {
            require(m_sceneMode==Terrain,"terrain capture scene");
            shot(name);
            log << "Terrain tiles=" << TerrainVisibleTileCount() << " lod_mask=0x" << std::hex << TerrainLodLevelMask() << std::dec
                << " lod=" << TerrainLodEnabled() << " culling=" << TerrainFrustumCullingEnabled() << " colors=" << TerrainLodColorsEnabled()
                << " triangles=" << (static_cast<uint64_t>(TerrainVisibleTileCount())*640u) << std::endl;
        };
        terrainShot(L"08_terrain_adaptive");
        const auto adaptiveCulled=TerrainVisibleTileCount();
        ToggleTerrainFrustumCulling(); terrainShot(L"08_terrain_unculled");
        require(TerrainVisibleTileCount()>=adaptiveCulled,"adaptive culling does not increase tile count");
        ToggleTerrainLod(); terrainShot(L"08_uniform_unculled");
        const auto uniformUnculled=TerrainVisibleTileCount();
        ToggleTerrainFrustumCulling(); terrainShot(L"08_terrain_uniform");
        require(TerrainVisibleTileCount()<=uniformUnculled,"uniform culling does not increase tile count");
        ToggleTerrainLod(); ToggleTerrainLodColors(); terrainShot(L"08_terrain_lod_colors"); ToggleTerrainLodColors();
        const auto preset=scene_profiles::CameraForLab(Terrain);
        SetCamera({0.f, 40.f, 0.f},preset.Yaw,preset.Pitch); terrainShot(L"08_camera_near");
        SetCamera({0.f, 40.f, -900.f},preset.Yaw,preset.Pitch); terrainShot(L"08_camera_far");
        SetCamera({0.f, 400.f, -205.f},preset.Yaw,-0.7f); terrainShot(L"08_camera_high");
        SetCamera(preset.Position,preset.Yaw+3.14159265f,preset.Pitch); terrainShot(L"08_camera_away");
        SetCamera(preset.Position,preset.Yaw,preset.Pitch);
        OnResize(800,600); terrainShot(L"08_resize_800x600");
        OnResize(1280,720); terrainShot(L"08_resize_1280x720");
        OnResize(1600,900); terrainShot(L"08_resize_1600x900");
        if (debugChecked) require(debugErrors==0,"D3D12 errors/corruption = 0");
        else log << "BLOCKED D3D12 debug-layer verification: unavailable" << std::endl;
        require(SUCCEEDED(m_device->GetDeviceRemovedReason()),"device not removed");
        log << "VERIFICATION_COMPLETE\n";
        return;
    }
    select(Lab1); shot(L"01_texture_t0"); shot(L"01_texture_t1",1.f);
    ToggleUvEffects(); shot(L"01_uv_disabled"); ToggleUvEffects();
    select(Lab2); shot(L"02_deferred_sponza");
    for(unsigned light=0;light<3;++light) { m_lab2->SetLightMask(1u<<light); shot((L"02_light_"+std::to_wstring(light)).c_str()); }
    m_lab2->SetLightMask(7);
    select(Lab3); shot(L"03_normal_displacement");
    ToggleNormalMapping(); shot(L"03_normal_off"); ToggleNormalMapping();
    ToggleDisplacement(); shot(L"03_displacement_off"); ToggleDisplacement();
    SetCamera({0.f,.5f,-3.5f},0.f,-.03f); shot(L"03_near");
    auto nearStats=stats();
    SetCamera({0.f,.5f,-16.f},0.f,-.03f); shot(L"03_far");
    auto farStats=stats();
    log << "Tessellation DS invocations near=" << nearStats.DSInvocations << " far=" << farStats.DSInvocations << std::endl;
    require(nearStats.DSInvocations>farStats.DSInvocations && farStats.DSInvocations>0,"GPU tessellation increases toward camera");
    select(Lab4); shot(L"04_octree"); const auto visible=ScatterVisibleCount();
    ToggleOctreeCulling(); shot(L"04_linear"); require(ScatterVisibleCount()==visible,"linear and octree visible counts match");
    ToggleFrustumCulling(); shot(L"04_unculled"); require(ScatterVisibleCount()==2500,"culling off draws 2500 objects");
    ToggleFrustumCulling(); ToggleOctreeCulling();
    SceneObjectManager scene;
    require(scene.Initialize(ResolveAsset("Models/Lab4/Cottage_FREE.obj")),"CPU test scene loaded"); scene.BuildOctree();
    std::mt19937 rng(20261009); std::uniform_real_distribution<float> xy(-800,800),angle(-XM_PI,XM_PI);
    for(int i=0;i<128;++i)
    {
        float a=angle(rng); XMFLOAT4X4 vp;
        XMStoreFloat4x4(&vp,XMMatrixLookToLH(XMVectorSet(xy(rng),80.f,xy(rng),1),XMVectorSet(sinf(a),-.15f,cosf(a),0),XMVectorSet(0,1,0,0))*XMMatrixPerspectiveFovLH(XM_PIDIV4,16.f/9.f,.1f,2000.f));
        std::vector<uint32_t> linear,tree;
        scene.GetVisibleIndices(vp,true,false,linear); scene.GetVisibleIndices(vp,true,true,tree);
        std::sort(tree.begin(),tree.end());
        if(tree!=linear) require(false,"octree equality at camera "+std::to_string(i));
    }
    require(true,"octree identical to linear: 128 seeded camera poses, exact index sets");
    select(Lab5); m_lab5->SetShadowMode(0); shot(L"05_shadows_off");
    m_lab5->SetShadowMode(1); shot(L"05_pcf");
    m_lab5->SetShadowMode(2); shot(L"05_cascades");
    m_lab5->SetShadowMode(3); shot(L"05_no_pcf"); m_lab5->SetShadowMode(1);
    CascadedShadowMap csm; csm.Update(m_view,m_proj,{.3f,-1.f,.22f,0.f});
    const auto splits=csm.GetConstants().CascadeFar;
    log << "Cascade splits: " << splits.x << ", " << splits.y << ", " << splits.z << ", " << splits.w << std::endl;
    require(splits.x>m_nearClip && splits.x<splits.y && splits.y<splits.z && splits.z<splits.w,"cascade splits increasing");
    require(std::abs((splits.y-splits.x)-(splits.z-splits.y))>.1f,"cascade distribution nonlinear");
    select(Lab6); shot(L"06_empty");
    for(int i=0;i<120;++i) Draw(1.f/60.f);
    shot(L"06_particles");
    auto particleStats=stats();
    log << "GPU particle GS primitives=" << particleStats.GSPrimitives << " compute invocations=" << particleStats.CSInvocations << std::endl;
    require(particleStats.GSPrimitives>0 && particleStats.CSInvocations>0,"GPU compute and geometry shaders executed");
    // Read the GPU counter AND particle data after compute has completed.
    auto& particles=m_lab6->m_particleBuffers[m_lab6->m_currentBufferIndex];
    const UINT64 capacity=sizeof(ParticleScene::ParticleData)*ParticleScene::MaxParticles;
    auto heap=dx12::HeapProperties(D3D12_HEAP_TYPE_READBACK); auto desc=dx12::BufferDesc(capacity+256);
    ComPtr<ID3D12Resource> readback;
    dx12::ThrowIfFailed(m_device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback)),"particle readback");
    m_cmdAlloc->Reset(); m_cmdList->Reset(m_cmdAlloc.Get(),nullptr);
    auto old=particles.BufferState,oldCounter=particles.CounterState;
    dx12::TransitionResource(m_cmdList.Get(),particles.Buffer.Get(),particles.BufferState,D3D12_RESOURCE_STATE_COPY_SOURCE);
    dx12::TransitionResource(m_cmdList.Get(),particles.Counter.Get(),particles.CounterState,D3D12_RESOURCE_STATE_COPY_SOURCE);
    m_cmdList->CopyBufferRegion(readback.Get(),0,particles.Counter.Get(),0,4);
    m_cmdList->CopyBufferRegion(readback.Get(),256,particles.Buffer.Get(),0,capacity);
    dx12::TransitionResource(m_cmdList.Get(),particles.Buffer.Get(),particles.BufferState,old);
    dx12::TransitionResource(m_cmdList.Get(),particles.Counter.Get(),particles.CounterState,oldCounter);
    dx12::ExecuteAndWait(m_device.Get(),m_cmdQueue.Get(),m_cmdList.Get());
    void* data=nullptr; D3D12_RANGE range{0,static_cast<SIZE_T>(capacity+256)}; readback->Map(0,&range,&data);
    uint32_t count=*static_cast<uint32_t*>(data); log << "GPU live count: " << count << std::endl;
    require(count>0 && count<=ParticleScene::MaxParticles,"GPU Append/Consume count in bounds");
    auto* values=reinterpret_cast<ParticleScene::ParticleData*>(static_cast<uint8_t*>(data)+256);
    bool valid=true,moved=false;
    std::ofstream csv(dir/L"gpu_particles.csv"); csv << "x,y,z,age,life,vx,vy,vz\n";
    for(uint32_t i=0;i<count;++i) { const auto& v=values[i]; valid &= std::isfinite(v.Position.x)&&std::isfinite(v.Position.y)&&std::isfinite(v.Position.z)&&v.Age>=0&&v.Age<v.Life; moved |= v.Age>.1f; csv<<v.Position.x<<","<<v.Position.y<<","<<v.Position.z<<","<<v.Age<<","<<v.Life<<","<<v.Velocity.x<<","<<v.Velocity.y<<","<<v.Velocity.z<<"\n"; }
    readback->Unmap(0,nullptr); require(valid&&moved,"GPU particles finite, alive and advanced by compute");
    DropCage(); for(int i=0;i<90;++i) Draw(1.f/60.f); shot(L"06_cage");
    select(PostFX);
    for(int e=0;e<4;++e) { m_effect=static_cast<PostProcessPass::EffectMode>(e); shot((L"07_effect_"+std::to_wstring(e)).c_str()); }
    m_effect=PostProcessPass::EffectMode::Nothing;
    for(int c=0;c<4;++c) { m_color=static_cast<PostProcessPass::ColorMode>(c); shot((L"07_color_"+std::to_wstring(c)).c_str()); }
    select(Terrain); shot(L"08_terrain_adaptive");
    const uint32_t adaptiveTiles=TerrainVisibleTileCount();
    const uint32_t lodMask=TerrainLodLevelMask();
    log << "Terrain adaptive tiles=" << adaptiveTiles << " LOD mask=0x" << std::hex << lodMask << std::dec << std::endl;
    require(adaptiveTiles>0,"terrain quadtree selected visible tiles");
    require((lodMask&(lodMask-1u))!=0,"terrain quadtree selected multiple LOD levels");
    ToggleTerrainLodColors(); shot(L"08_terrain_lod_colors"); ToggleTerrainLodColors();
    ToggleTerrainLod(); shot(L"08_terrain_uniform");
    log << "Terrain uniform tiles=" << TerrainVisibleTileCount() << std::endl;
    require(TerrainVisibleTileCount()>0,"terrain uniform grid rendered");
    ToggleTerrainLod();
    Draw(0.f);
    const uint32_t culledTiles=TerrainVisibleTileCount();
    ToggleTerrainFrustumCulling(); shot(L"08_terrain_unculled");
    log << "Terrain unculled tiles=" << TerrainVisibleTileCount() << " culled tiles=" << culledTiles << std::endl;
    require(TerrainVisibleTileCount()>=culledTiles,"terrain frustum culling reduces or preserves tile count");
    ToggleTerrainFrustumCulling();
    select(TemporalAA);
    ToggleTemporalAA(); shot(L"09_taa_off");
    ToggleTemporalAA();
    for(int i=0;i<24;++i) Draw(1.f/60.f);
    shot(L"09_taa_on");
    log << "TAA accumulated frames=" << TemporalAAFrames() << std::endl;
    require(TemporalAAFrames()>=25,"TAA accumulated jittered history frames");
    select(Terrain);
    require(m_sceneMode==Terrain,"resize captures use terrain scene");
    OnResize(800,600); shot(L"08_resize_800x600");
    OnResize(1280,720); shot(L"08_resize_1280x720");
    for(int mode=8;mode>=0;--mode) {select(mode); Draw(0.f);}
    debugErrors+=CheckDebugMessages((dir/L"d3d12.txt").wstring());
    if (debugChecked) require(debugErrors==0,"D3D12 errors/corruption = 0");
    else log << "BLOCKED D3D12 debug-layer verification: unavailable" << std::endl;
    require(SUCCEEDED(m_device->GetDeviceRemovedReason()),"device not removed after all scene switches/resizes");
    log << "VERIFICATION_COMPLETE\n";
}
