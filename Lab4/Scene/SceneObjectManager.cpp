#include "SceneObjectManager.h"
#include <algorithm>

using namespace DirectX;

bool SceneObjectManager::Initialize(const std::string& meshPath)
{
    if (!LoadObj(meshPath, m_mesh, false)) return false;
    PlaceInstances();
    return true;
}

void SceneObjectManager::PlaceInstances()
{
    m_instances.clear();
    m_worldBounds.clear();
    m_instances.reserve(InstanceCount);
    m_worldBounds.reserve(InstanceCount);

    constexpr uint32_t columns = 50;
    constexpr uint32_t rows = 50;

    const float sizeX = std::max(1.f, m_mesh.BoundsMax.x - m_mesh.BoundsMin.x);
    const float sizeZ = std::max(1.f, m_mesh.BoundsMax.z - m_mesh.BoundsMin.z);
    const float spacing = std::max(sizeX, sizeZ) * 1.5f;

    const float originX = -0.5f * (columns - 1) * spacing;
    const float originZ = -0.5f * (rows - 1) * spacing;
    const float groundY = -m_mesh.BoundsMin.y;

    const AABB local{m_mesh.BoundsMin, m_mesh.BoundsMax};

    for (uint32_t i = 0; i < InstanceCount; ++i)
    {
        const uint32_t column = i % columns;
        const uint32_t row = i / columns;

        const float x = originX + column * spacing;
        const float z = originZ + row * spacing;

        const XMMATRIX world = XMMatrixTranslation(x, groundY, z);

        SceneInstance instance{};
        XMStoreFloat4x4(&instance.World, world);
        instance.WorldBounds = TransformAABB(local, instance.World);

        m_instances.push_back(instance);
        m_worldBounds.push_back(instance.WorldBounds);
    }
}

AABB SceneObjectManager::ComputeSceneBounds() const
{
    AABB scene;
    for (const AABB& b : m_worldBounds)
    {
        scene.Min.x = std::min(scene.Min.x, b.Min.x);
        scene.Min.y = std::min(scene.Min.y, b.Min.y);
        scene.Min.z = std::min(scene.Min.z, b.Min.z);
        scene.Max.x = std::max(scene.Max.x, b.Max.x);
        scene.Max.y = std::max(scene.Max.y, b.Max.y);
        scene.Max.z = std::max(scene.Max.z, b.Max.z);
    }
    return scene;
}

void SceneObjectManager::BuildOctree(int maxDepth, int minPerLeaf)
{
    AABB root = ComputeSceneBounds();
    // The cottages all stand on the same ground plane. If the root Y split were placed
    // through their height, every AABB would straddle that split and remain in the root.
    // Give the octree a tall symmetric Y extent so the first levels can still partition
    // the scene in X/Z while remaining a true 3D octree.
    const float spanX = root.Max.x - root.Min.x;
    const float spanZ = root.Max.z - root.Min.z;
    const float halfY = std::max(16.f, 0.55f * std::max(spanX, spanZ));
    root.Min.y = -halfY;
    root.Max.y = halfY;
    m_octree.Build(m_worldBounds, root, maxDepth, minPerLeaf);
    m_octreeBuilt = true;
}

void SceneObjectManager::GetVisibleIndices(const XMFLOAT4X4& viewProj,
                                           bool useFrustum, bool useOctree,
                                           std::vector<uint32_t>& out) const
{
    out.clear();
    if (!useFrustum)
    {
        out.resize(InstanceCount);
        for (uint32_t i = 0; i < InstanceCount; ++i) out[i] = i;
        return;
    }

    const Frustum frustum = Frustum::FromViewProj(viewProj);
    if (useOctree && m_octreeBuilt)
    {
        m_octree.QueryVisible(frustum, out);
        return;
    }

    for (uint32_t i = 0; i < InstanceCount; ++i)
        if (frustum.Intersects(m_instances[i].WorldBounds)) out.push_back(i);
}
