#pragma once

#include <d3dcompiler.h>
#include "Dx12Helpers.h"
#include "AssetPath.h"

namespace advanced
{
    inline Microsoft::WRL::ComPtr<ID3DBlob> LoadShader(const wchar_t* name)
    {
        const auto path = asset::ExecutableDirectory() / name;
        Microsoft::WRL::ComPtr<ID3DBlob> bytecode;
        dx12::ThrowIfFailed(D3DReadFileToBlob(path.c_str(), &bytecode), asset::ToUtf8(path).c_str());
        return bytecode;
    }

    struct DepthTarget
    {
        static constexpr DXGI_FORMAT Format = DXGI_FORMAT_D32_FLOAT;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> Heap;
        Microsoft::WRL::ComPtr<ID3D12Resource> Texture;

        void Resize(ID3D12Device* device, uint32_t width, uint32_t height)
        {
            if (!Heap)
            {
                D3D12_DESCRIPTOR_HEAP_DESC desc{};
                desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
                desc.NumDescriptors = 1;
                dx12::ThrowIfFailed(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&Heap)), "Demo DSV heap");
            }

            D3D12_CLEAR_VALUE clear{};
            clear.Format = Format;
            clear.DepthStencil.Depth = 1.f;
            Texture = dx12::CreateTexture2D(device, width, height, Format, D3D12_RESOURCE_STATE_DEPTH_WRITE,
                D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, &clear);
            device->CreateDepthStencilView(Texture.Get(), nullptr, Dsv());
        }

        D3D12_CPU_DESCRIPTOR_HANDLE Dsv() const { return Heap->GetCPUDescriptorHandleForHeapStart(); }
    };

    inline D3D12_RASTERIZER_DESC Rasterizer()
    {
        D3D12_RASTERIZER_DESC desc{};
        desc.FillMode = D3D12_FILL_MODE_SOLID;
        desc.CullMode = D3D12_CULL_MODE_NONE;
        desc.DepthClipEnable = TRUE;
        return desc;
    }

    inline D3D12_BLEND_DESC OpaqueBlend()
    {
        D3D12_BLEND_DESC desc{};
        auto& target = desc.RenderTarget[0];
        target.SrcBlend = target.SrcBlendAlpha = D3D12_BLEND_ONE;
        target.DestBlend = target.DestBlendAlpha = D3D12_BLEND_ZERO;
        target.BlendOp = target.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        target.LogicOp = D3D12_LOGIC_OP_NOOP;
        target.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        return desc;
    }

    inline D3D12_DEPTH_STENCIL_DESC DepthWrite()
    {
        D3D12_DEPTH_STENCIL_DESC desc{};
        desc.DepthEnable = TRUE;
        desc.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        desc.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        return desc;
    }
}
