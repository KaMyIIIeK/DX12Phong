#pragma once

#include "SceneRenderTarget.h"

#include <DirectXMath.h>
#include <string>

struct NVSDK_NGX_Handle;
struct NVSDK_NGX_Parameter;

class DlssPass
{
public:
    DlssPass() = default;
    ~DlssPass();
    DlssPass(const DlssPass&) = delete;
    DlssPass& operator=(const DlssPass&) = delete;

    bool Initialize(ID3D12Device* device, ID3D12CommandQueue* queue, DXGI_FORMAT format,
                    uint32_t outputWidth, uint32_t outputHeight, std::wstring& status);
    bool Evaluate(ID3D12GraphicsCommandList* cmd, ID3D12Resource* depth, ID3D12Resource* motion,
                  DirectX::XMFLOAT2 jitter, float dt, std::wstring& status);
    void ResetHistory() { m_resetHistory = true; }
    SceneRenderTarget& Input() { return m_input; }
    SceneRenderTarget& Output() { return m_output; }
    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }

private:
    ID3D12Device* m_device = nullptr;
    NVSDK_NGX_Parameter* m_parameters = nullptr;
    NVSDK_NGX_Handle* m_feature = nullptr;
    SceneRenderTarget m_input, m_output;
    uint32_t m_width = 0, m_height = 0;
    bool m_resetHistory = true;
};
