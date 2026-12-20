#pragma once
#include <DirectXMath.h>
#include <array>
#include "AssetPath.h"
#include "DeferredScene.h"

namespace scene_profiles
{
    struct CameraPreset
    {
        DirectX::XMFLOAT3 Position{0.f, 0.f, -6.f};
        float Yaw = 0.f;
        float Pitch = 0.f;
        float MoveSpeed = 5.f;
        float NearClip = 0.05f;
        float FarClip = 1500.f;
    };

    inline DeferredScene::SceneLight Directional(
        DirectX::XMFLOAT3 dir, DirectX::XMFLOAT3 color, float intensity)
    {
        DeferredScene::SceneLight l{};
        l.LightType = DeferredScene::SceneLight::Type::Directional;
        l.Direction = dir; l.Color = color; l.Intensity = intensity;
        return l;
    }

    inline DeferredScene::SceneLight Point(
        DirectX::XMFLOAT3 pos, DirectX::XMFLOAT3 color, float intensity, float range)
    {
        DeferredScene::SceneLight l{};
        l.LightType = DeferredScene::SceneLight::Type::Point;
        l.Position = pos; l.Color = color; l.Intensity = intensity; l.Range = range;
        return l;
    }

    inline DeferredScene::SceneLight Spot(
        DirectX::XMFLOAT3 pos, DirectX::XMFLOAT3 dir, DirectX::XMFLOAT3 color,
        float intensity, float range, float innerDeg, float outerDeg)
    {
        DeferredScene::SceneLight l{};
        l.LightType = DeferredScene::SceneLight::Type::Spot;
        l.Position = pos; l.Direction = dir; l.Color = color; l.Intensity = intensity;
        l.Range = range; l.InnerConeDegrees = innerDeg; l.OuterConeDegrees = outerDeg;
        return l;
    }

    inline DeferredScene::SceneOptions Lab1()
    {
        DeferredScene::SceneOptions o{};
        o.MeshPath = "Models/Lab1/Cottage/Cottage_FREE.obj";
        o.DiffuseOverridePath =
            "Models/Lab1/Cottage/Cottage_Clean_Base_Color.png";
        o.AutoFitSize = 6.f;
        o.AmbientColor = {0.20f, 0.20f, 0.22f};
        o.ClearColor = {0.035f, 0.045f, 0.065f};
        o.SkyTopColor = {0.10f, 0.16f, 0.28f};
        o.UvTiling = { 1.55f, 1.55f };
        o.UvScrollRate = {0.10f, 0.04f};
        o.Lights = {
            Directional({0.35f, -1.f, 0.25f}, {1.f, 1.f, 1.f}, 1.5f)
        };
        return o;
    }

    inline DeferredScene::SceneOptions Lab2Sponza()
    {
        DeferredScene::SceneOptions o{};
        // The compact reference Sponza is bundled for reproducible standalone loading.
        o.MeshPath = "Meshes/sponza/sponza.obj";
        o.SceneScale = 0.008f;
        o.EnableNormalMapping = false; // HW2 demonstrates lighting independently of normal mapping.
        o.AmbientColor = {0.055f, 0.060f, 0.070f};
        o.ClearColor = {0.025f, 0.035f, 0.055f};
        o.SkyTopColor = {0.12f, 0.20f, 0.34f};
        o.Lights = {
            Directional({0.30f, -1.f, 0.22f}, {1.0f, 0.95f, 0.88f}, 0.85f),
            Point({-5.0f, 2.5f, -1.5f}, {1.0f, 0.35f, 0.18f}, 2.0f, 12.0f),
            Spot({4.0f, 7.0f, -5.0f}, {-0.35f, -0.7f, 0.65f},
                 {0.35f, 0.55f, 1.0f}, 2.2f, 20.0f, 12.f, 22.f)
        };
        return o;
    }

    inline DeferredScene::SceneOptions Lab3Tessellation()
    {
        DeferredScene::SceneOptions o{};
        // Geometry is the user's CavePlatform1 OBJ; canonical textures are bundled in Models/Lab3.
        o.MeshPath = "CavePlatform1_Obj.obj";
        o.DiffuseOverridePath = "Models/Lab3/CavePlatform1_Base_BaseColor.png";
        o.NormalOverridePath = "Models/Lab3/CavePlatform1_Base_Normal.png";
        o.DisplacementOverridePath = "Models/Lab3/CavePlatform1_Base_Height.png";
        o.UseTessellation = true;
        o.EnableNormalMapping = true;
        o.EnableDisplacement = true;
        o.AutoFitSize = 5.5f;
        o.SceneScale = 1.f;
        o.DisplacementScale = 0.35f;
        // The supplied Height map occupies roughly 0.02..0.43, so center around its mean instead of 0.5.
        o.DisplacementCenter = 0.29f;
        o.TessNearFactor = 16.f;
        o.TessFarFactor = 1.f;
        o.TessNearDistance = 2.5f;
        o.TessFarDistance = 12.f;
        o.AmbientColor = {0.26f, 0.26f, 0.28f};
        o.ClearColor = {0.028f, 0.032f, 0.045f};
        o.SkyTopColor = {0.10f, 0.14f, 0.23f};
        o.Lights = {
            Directional({0.45f, -0.8f, 0.25f}, {1.f, 0.90f, 0.78f}, 3.2f)
        };
        return o;
    }

    inline constexpr char TwinsMesh[] = "Models/Lab5/TheTwins/the_twins__atomic_heart.obj";

    inline bool Lab5HasTwins()
    {
        std::error_code error;
        return std::filesystem::is_regular_file(asset::Utf8Path(asset::Resolve(TwinsMesh)), error);
    }

    inline DeferredScene::SceneOptions Lab5TheTwins()
    {
        DeferredScene::SceneOptions o{};
        o.MeshPath = TwinsMesh;
        o.AutoFitSize = 6.f;
        o.EnableMeshPipeline = true;
        o.EnableNormalMapping = true;
        o.AmbientColor = {0.24f, 0.24f, 0.26f};
        o.ClearColor = {0.025f, 0.029f, 0.040f};
        o.SkyTopColor = {0.085f, 0.10f, 0.145f};
        o.Lights = {
            Directional({-0.36f, -0.55f, -0.75f}, {1.0f, 0.91f, 0.78f}, 1.65f),
            Directional({0.65f, -0.25f, -0.55f}, {0.74f, 0.84f, 1.0f}, 0.65f),
            Directional({-0.2f, -0.60f, 0.75f}, {1.0f, 0.89f, 0.72f}, 0.95f)
        };
        return o;
    }

    inline constexpr std::array<CameraPreset, 3> CaveEntrances{{
        {{22.f, 13.f, 36.f}, -DirectX::XM_PIDIV2, -0.025f, 6.f, 0.15f, 300.f},
        {{-48.f, 13.7f, -59.f}, 0.f, -0.09f, 6.f, 0.15f, 300.f},
        {{62.f, 11.6f, -9.f}, -DirectX::XM_PIDIV2, -0.075f, 6.f, 0.15f, 300.f},
    }};

    inline CameraPreset CameraForLab(int lab)
    {
        switch (lab)
        {
        case 0: return {{0.f, 1.0f, -11.f}, 0.f, -0.08f, 4.5f, 0.05f, 250.f};
        case 1: return {{-6.5f, 1.7f, -3.5f}, 0.92f, -0.05f, 7.f, 0.05f, 100.f};
        case 2: return {{0.f, 0.5f, -7.5f}, 0.f, -0.03f, 4.5f, 0.05f, 300.f};
        case 4: return {{-6.5f, 1.7f, -3.5f}, 0.92f, -0.05f, 7.f, 0.05f, 100.f};
        case 5: return {{19.1f, 18.f, 40.3f}, -2.70f, -0.20f, 22.f, 0.05f, 180.f};
        case 6: return CameraForLab(4);
        case 3: return {{-520.f, 170.f, -620.f}, 0.70f, -0.17f, 70.f, 0.10f, 5000.f};
        case 7: return {{0.f, 105.f, -205.f}, 0.f, -0.30f, 55.f, 0.20f, 1400.f};
        case 8: return CameraForLab(4);
        case 9: return {{0.f, 105.f, -205.f}, 0.f, 0.03f, 55.f, 0.20f, 1400.f};
        case 10: return {{0.f, 6.2f, -9.0f}, 0.f, -0.46f, 4.f, 0.05f, 100.f};
        case 11:
            if (Lab5HasTwins())
                return {{1.55f, 0.12f, 9.0f}, -2.971f, -0.013f, 3.f, 0.05f, 100.f};
            return {{-7.3f, 1.65f, -0.15f}, DirectX::XM_PIDIV2, 0.015f, 7.f, 0.05f, 100.f};
        case 12: return CaveEntrances.front();
        default: return {};
        }
    }
}
