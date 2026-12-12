#include "DlssPass.h"
#include "AssetPath.h"
#include "Dx12Helpers.h"

#if defined(CG_HAS_DLSS)
#include <nvsdk_ngx_helpers.h>

namespace
{
    bool CheckNgx(NVSDK_NGX_Result result, const wchar_t* operation, std::wstring& status)
    {
        if (NVSDK_NGX_SUCCEED(result)) return true;
        wchar_t message[96]{};
        swprintf_s(message, L"%s (NGX %08X)", operation, static_cast<unsigned>(result));
        status = message;
        OutputDebugStringW((L"DLSS: " + status + L"\n").c_str());
        return false;
    }
}
#endif

DlssPass::~DlssPass()
{
#if defined(CG_HAS_DLSS)
    if (m_feature) NVSDK_NGX_D3D12_ReleaseFeature(m_feature);
    if (m_parameters) NVSDK_NGX_D3D12_DestroyParameters(m_parameters);
    if (m_device) NVSDK_NGX_D3D12_Shutdown1(m_device);
#endif
}

bool DlssPass::Initialize(ID3D12Device* device, ID3D12CommandQueue* queue, DXGI_FORMAT format,
                          uint32_t outputWidth, uint32_t outputHeight, std::wstring& status)
{
#if defined(CG_HAS_DLSS)
    const auto executableDirectory = asset::ExecutableDirectory();
    if (!std::filesystem::is_regular_file(executableDirectory / L"nvngx_dlss.dll"))
    {
        status = L"нет nvngx_dlss.dll";
        return false;
    }
    const auto dataDirectory = std::filesystem::temp_directory_path() / L"CG_Labs_1_4_NGX";
    std::filesystem::create_directories(dataDirectory);
    const wchar_t* featurePath = executableDirectory.c_str();
    NVSDK_NGX_FeatureCommonInfo info{};
    info.PathListInfo.Path = &featurePath;
    info.PathListInfo.Length = 1;
    constexpr char projectId[] = "67a024c3-8dc5-4bc6-8b11-4c31dca0e764";
    if (!CheckNgx(NVSDK_NGX_D3D12_Init_with_ProjectID(projectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM,
        "1.0", dataDirectory.c_str(), device, &info), L"инициализация не удалась", status))
        return false;
    m_device = device;

    if (!CheckNgx(NVSDK_NGX_D3D12_GetCapabilityParameters(&m_parameters), L"проверка поддержки не удалась", status))
        return false;
    int available = 0;
    if (NVSDK_NGX_FAILED(m_parameters->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available)) || !available)
    {
        status = L"нет поддержки на выбранном GPU или драйвере";
        return false;
    }

    constexpr auto quality = NVSDK_NGX_PerfQuality_Value_MaxQuality;
    uint32_t maxWidth = 0, maxHeight = 0, minWidth = 0, minHeight = 0;
    float sharpness = 0.f;
    if (!CheckNgx(NGX_DLSS_GET_OPTIMAL_SETTINGS(m_parameters, outputWidth, outputHeight, quality,
        &m_width, &m_height, &maxWidth, &maxHeight, &minWidth, &minHeight, &sharpness),
        L"разрешение не поддерживается", status))
        return false;
    if (!m_width || !m_height || m_width >= outputWidth || m_height >= outputHeight)
    {
        status = L"окно слишком мало для DLSS Quality";
        return false;
    }

    m_input.Initialize(device, m_width, m_height, format);
    m_output.Initialize(device, outputWidth, outputHeight, format, {0.f, 0.f, 0.f, 1.f}, true);

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
    dx12::ThrowIfFailed(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)),
        "DLSS command allocator");
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cmd;
    dx12::ThrowIfFailed(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
        IID_PPV_ARGS(&cmd)), "DLSS command list");

    NVSDK_NGX_DLSS_Create_Params params{};
    params.Feature = {m_width, m_height, outputWidth, outputHeight, quality};
    params.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
        NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    if (!CheckNgx(NGX_D3D12_CREATE_DLSS_EXT(cmd.Get(), 1, 1, &m_feature, m_parameters, &params),
        L"создание DLSS не удалось", status))
        return false;
    dx12::ExecuteAndWait(device, queue, cmd.Get());

    status = L"Quality " + std::to_wstring(m_width) + L"×" + std::to_wstring(m_height) +
        L" → " + std::to_wstring(outputWidth) + L"×" + std::to_wstring(outputHeight);
    return true;
#else
    status = L"сборка без NVIDIA DLSS SDK";
    return false;
#endif
}

bool DlssPass::Evaluate(ID3D12GraphicsCommandList* cmd, ID3D12Resource* depth, ID3D12Resource* motion,
                        DirectX::XMFLOAT2 jitter, float dt, std::wstring& status)
{
#if defined(CG_HAS_DLSS)
    m_input.TransitionToComputeRead(cmd);
    m_output.TransitionToUnorderedAccess(cmd);
    constexpr auto computeRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    constexpr auto depthRead = D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    constexpr auto motionRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    auto depthState = depthRead;
    auto motionState = motionRead;
    dx12::TransitionResource(cmd, depth, depthState, depthRead | computeRead);
    dx12::TransitionResource(cmd, motion, motionState, motionRead | computeRead);

    NVSDK_NGX_D3D12_DLSS_Eval_Params params{};
    params.Feature.pInColor = m_input.GetResource();
    params.Feature.pInOutput = m_output.GetResource();
    params.pInDepth = depth;
    params.pInMotionVectors = motion;
    params.InJitterOffsetX = jitter.x;
    params.InJitterOffsetY = jitter.y;
    params.InRenderSubrectDimensions = {m_width, m_height};
    params.InReset = m_resetHistory ? 1 : 0;
    // The G-buffer stores current minus previous UV. DLSS expects current-to-previous pixels.
    params.InMVScaleX = -static_cast<float>(m_width);
    params.InMVScaleY = -static_cast<float>(m_height);
    params.InFrameTimeDeltaInMsec = dt * 1000.f;
    const auto result = NGX_D3D12_EVALUATE_DLSS_EXT(cmd, m_feature, m_parameters, &params);

    dx12::TransitionResource(cmd, motion, motionState, motionRead);
    dx12::TransitionResource(cmd, depth, depthState, depthRead);
    m_input.TransitionToPixelShaderResource(cmd);
    m_output.TransitionToPixelShaderResource(cmd);
    m_resetHistory = false;
    return CheckNgx(result, L"ошибка обработки кадра", status);
#else
    status = L"сборка без NVIDIA DLSS SDK";
    return false;
#endif
}
