#include "TemporalAAPass.h"

#include "SceneRenderTarget.h"
#include "Dx12Helpers.h"
#include "AssetPath.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

bool TemporalAAPass::Initialize(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height)
{
    m_device=device; m_format=format; m_width=std::max(1u,width); m_height=std::max(1u,height);
    if(!BuildRootSignature(device)||!BuildShaders()||!BuildPipeline(device,format)||!BuildConstantBuffer(device)) return false;
    D3D12_DESCRIPTOR_HEAP_DESC heap{}; heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap.NumDescriptors=4; heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    dx12::ThrowIfFailed(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&m_srvHeap)),"TAA SRV heap");
    m_srvStride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for(auto& target:m_history)
    {
        target=std::make_unique<SceneRenderTarget>();
        if(!target->Initialize(device,m_width,m_height,format)) return false;
    }
    ResetHistory(); return true;
}

void TemporalAAPass::Shutdown()
{
    if(m_constantBuffer&&m_mappedConstants) m_constantBuffer->Unmap(0,nullptr);
    m_mappedConstants=nullptr;
    for(auto& target:m_history) { if(target) target->Shutdown(); target.reset(); }
    m_constantBuffer.Reset(); m_srvHeap.Reset(); m_pipeline.Reset(); m_rootSignature.Reset(); m_vs.Reset(); m_ps.Reset();
    m_device=nullptr; m_historyValid=false; m_accumulatedFrames=0;
}

void TemporalAAPass::OnResize(ID3D12Device* device,uint32_t width,uint32_t height)
{
    if(!width||!height) return; m_width=width; m_height=height;
    for(auto& target:m_history) target->Resize(device,width,height);
    ResetHistory();
}

void TemporalAAPass::ResetHistory()
{
    m_historyValid=false; m_historyIndex=0; m_accumulatedFrames=0;
    m_previousJitter={0.f,0.f};
}

bool TemporalAAPass::BuildRootSignature(ID3D12Device* device)
{
    const auto range=dx12::DescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV,4,0);
    D3D12_ROOT_PARAMETER params[2]{}; dx12::SetRootCbv(params[0],0,D3D12_SHADER_VISIBILITY_PIXEL);
    dx12::SetRootTable(params[1],range,D3D12_SHADER_VISIBILITY_PIXEL);
    D3D12_STATIC_SAMPLER_DESC samplers[2]={
        dx12::StaticSampler(0,D3D12_FILTER_MIN_MAG_MIP_LINEAR,D3D12_TEXTURE_ADDRESS_MODE_CLAMP,D3D12_SHADER_VISIBILITY_PIXEL),
        dx12::StaticSampler(1,D3D12_FILTER_MIN_MAG_MIP_POINT,D3D12_TEXTURE_ADDRESS_MODE_CLAMP,D3D12_SHADER_VISIBILITY_PIXEL)};
    D3D12_ROOT_SIGNATURE_DESC desc{}; desc.NumParameters=2; desc.pParameters=params;
    desc.NumStaticSamplers=2; desc.pStaticSamplers=samplers;
    desc.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    return dx12::CreateRootSignature(device,desc,m_rootSignature);
}

bool TemporalAAPass::BuildShaders()
{
    UINT flags=0;
#if defined(_DEBUG)
    flags=D3DCOMPILE_DEBUG|D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
    const std::wstring path=ToWide(ResolveAsset("Shaders/TemporalAA.hlsl")); ComPtr<ID3DBlob> errors;
    auto compile=[&](const char* entry,const char* target,ComPtr<ID3DBlob>& result){
        errors.Reset(); const HRESULT hr=D3DCompileFromFile(path.c_str(),nullptr,D3D_COMPILE_STANDARD_FILE_INCLUDE,
            entry,target,flags,0,result.GetAddressOf(),errors.GetAddressOf());
        if(FAILED(hr)){if(errors) throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));dx12::ThrowIfFailed(hr,entry);} return true;};
    return compile("FullscreenVS","vs_5_0",m_vs)&&compile("TemporalResolvePS","ps_5_0",m_ps);
}

bool TemporalAAPass::BuildPipeline(ID3D12Device* device,DXGI_FORMAT format)
{
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{}; pso.pRootSignature=m_rootSignature.Get();
    pso.VS=dx12::ShaderBytecode(m_vs.Get()); pso.PS=dx12::ShaderBytecode(m_ps.Get()); pso.SampleMask=UINT_MAX;
    pso.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID; pso.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
    pso.RasterizerState.DepthClipEnable=TRUE; pso.BlendState.RenderTarget[0].RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
    pso.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; pso.NumRenderTargets=1;
    pso.RTVFormats[0]=format; pso.SampleDesc.Count=1;
    return SUCCEEDED(device->CreateGraphicsPipelineState(&pso,IID_PPV_ARGS(&m_pipeline)));
}

bool TemporalAAPass::BuildConstantBuffer(ID3D12Device* device)
{
    const auto heap=dx12::HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
    const auto desc=dx12::BufferDesc(dx12::AlignConstantBufferSize(sizeof(Constants)));
    dx12::ThrowIfFailed(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
        D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&m_constantBuffer)),"TAA constants");
    D3D12_RANGE range{0,0}; return SUCCEEDED(m_constantBuffer->Map(0,&range,reinterpret_cast<void**>(&m_mappedConstants)));
}

void TemporalAAPass::WriteDescriptors(ID3D12Resource* currentColor,ID3D12Resource* history,ID3D12Resource* depth,ID3D12Resource* velocity)
{
    auto handle=m_srvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC color{}; color.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    color.Format=m_format; color.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D; color.Texture2D.MipLevels=1;
    m_device->CreateShaderResourceView(currentColor,&color,handle); handle.ptr+=m_srvStride;
    m_device->CreateShaderResourceView(history,&color,handle); handle.ptr+=m_srvStride;
    D3D12_SHADER_RESOURCE_VIEW_DESC depthSrv{}; depthSrv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    depthSrv.Format=DXGI_FORMAT_R32_FLOAT; depthSrv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D; depthSrv.Texture2D.MipLevels=1;
    m_device->CreateShaderResourceView(depth,&depthSrv,handle);
    handle.ptr+=m_srvStride; color.Format=DXGI_FORMAT_R16G16_FLOAT;
    m_device->CreateShaderResourceView(velocity,&color,handle);
}

SceneRenderTarget* TemporalAAPass::RecordCommands(ID3D12GraphicsCommandList* cmdList,
    ID3D12Resource* currentColor,ID3D12Resource* currentDepth,ID3D12Resource* velocity,
    XMFLOAT2 jitterPixels,D3D12_VIEWPORT viewport,D3D12_RECT scissor,
    bool enabled,bool showMotion,bool clampHistory,bool reproject)
{
    const uint32_t source=m_historyIndex,destination=1u-source;
    WriteDescriptors(currentColor,m_history[source]->GetResource(),currentDepth,velocity);
    Constants cb{};
    cb.RenderTargetSize={static_cast<float>(m_width),static_cast<float>(m_height),1.f/m_width,1.f/m_height};
    cb.ResolveParams={m_historyValid?1.f:0.f,.90f,jitterPixels.x,jitterPixels.y};
    cb.Options={enabled?1.f:0.f,showMotion?1.f:0.f,clampHistory?1.f:0.f,reproject?1.f:0.f};
    cb.Jitter={jitterPixels.x,jitterPixels.y,m_previousJitter.x,m_previousJitter.y};
    std::memcpy(m_mappedConstants,&cb,sizeof(cb));
    m_history[destination]->TransitionToRenderTarget(cmdList);
    const auto rtv=m_history[destination]->GetRtv();
    cmdList->RSSetViewports(1,&viewport);cmdList->RSSetScissorRects(1,&scissor);cmdList->OMSetRenderTargets(1,&rtv,FALSE,nullptr);
    cmdList->SetGraphicsRootSignature(m_rootSignature.Get());cmdList->SetPipelineState(m_pipeline.Get());
    cmdList->SetGraphicsRootConstantBufferView(0,m_constantBuffer->GetGPUVirtualAddress());
    ID3D12DescriptorHeap* heaps[]={m_srvHeap.Get()};cmdList->SetDescriptorHeaps(1,heaps);
    cmdList->SetGraphicsRootDescriptorTable(1,m_srvHeap->GetGPUDescriptorHandleForHeapStart());
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);cmdList->DrawInstanced(3,1,0,0);
    m_history[destination]->TransitionToPixelShaderResource(cmdList);
    m_previousJitter=jitterPixels; m_historyIndex=destination;
    m_historyValid=enabled && !showMotion; ++m_accumulatedFrames;
    return m_history[destination].get();
}
