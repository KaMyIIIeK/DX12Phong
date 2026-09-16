#pragma once
#include <DirectXMath.h>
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
        o.SceneScale = 1.35f;
        o.AmbientColor = {0.20f, 0.20f, 0.22f};
        o.ClearColor = {0.035f, 0.045f, 0.065f};
        o.SkyTopColor = {0.10f, 0.16f, 0.28f};
        o.UvTiling = { 1.0f, 1.0f };
        o.UvScrollRate = {0.10f, 0.04f};
        o.Lights = {
            Directional({0.35f, -1.f, 0.25f}, {1.f, 1.f, 1.f}, 1.5f)
        };
        return o;
    }

    inline DeferredScene::SceneOptions Lab2Sponza()
    {
        DeferredScene::SceneOptions o{};
        // Sponza is loaded from the directory specified by CG_ASSET_ROOT.
        o.MeshPath = "Sponza.obj";
        o.AutoFitSize = 28.f;
        o.EnableNormalMapping = false; // HW2 does not require it; saves several GB of VRAM with the 4K pack.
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
        o.AmbientColor = {0.14f, 0.14f, 0.15f};
        o.ClearColor = {0.028f, 0.032f, 0.045f};
        o.SkyTopColor = {0.10f, 0.14f, 0.23f};
        o.Lights = {
            Directional({0.45f, -0.8f, 0.25f}, {1.f, 0.90f, 0.78f}, 2.0f)
        };
        return o;
    }

    inline CameraPreset CameraForLab(int lab)
    {
        switch (lab)
        {
        case 0: return {{0.f, 0.2f, -6.5f}, 0.f, 0.f, 4.5f, 0.05f, 250.f};
        case 1: return {{0.f, 2.0f, -22.f}, 0.f, -0.02f, 9.0f, 0.05f, 800.f};
        case 2: return {{0.f, 0.5f, -7.5f}, 0.f, -0.03f, 4.5f, 0.05f, 300.f};
        case 3: return {{-520.f, 170.f, -620.f}, 0.70f, -0.17f, 70.f, 0.10f, 5000.f};
        default: return {};
        }
    }
}
