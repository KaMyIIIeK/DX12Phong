#pragma once
#include "FrustumCuller.h"
#include "Octree.h"
#include "ObjLoader.h"
#include <vector>
#include <string>
#include <cstdint>

struct SceneInstance
{
    DirectX::XMFLOAT4X4 World{};
    AABB WorldBounds{};
};

class SceneObjectManager
{
public:
    static constexpr uint32_t InstanceCount = 2500;

    bool Initialize(const std::string& meshPath);
    void BuildOctree(int maxDepth = 6, int minPerLeaf = 12);
    void GetVisibleIndices(const DirectX::XMFLOAT4X4& viewProj,
                           bool useFrustum, bool useOctree,
                           std::vector<uint32_t>& out) const;

    const MeshData& GetMesh() const { return m_mesh; }
    const std::vector<SceneInstance>& GetInstances() const { return m_instances; }

private:
    void PlaceInstances();
    AABB ComputeSceneBounds() const;

    MeshData m_mesh;
    std::vector<SceneInstance> m_instances;
    std::vector<AABB> m_worldBounds;
    Octree m_octree;
    bool m_octreeBuilt = false;
};
