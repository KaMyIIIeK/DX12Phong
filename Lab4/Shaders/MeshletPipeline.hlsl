#include "DeferredScene.hlsl"

struct Meshlet
{
    uint vertexOffset;
    uint vertexCount;
    uint triangleOffset;
    uint triangleCount;
};

StructuredBuffer<VSIn> vertices : register(t8);
StructuredBuffer<Meshlet> meshlets : register(t9);
StructuredBuffer<uint> uniqueIndices : register(t10);
StructuredBuffer<uint> packedTriangles : register(t11);

cbuffer MeshletDraw : register(b4)
{
    uint firstMeshlet;
    uint showMeshletColors;
};

struct MeshVertexOut
{
    GeometryPixelIn surface;
    nointerpolation uint meshletId : TEXCOORD4;
};

[outputtopology("triangle")]
[numthreads(64, 1, 1)]
void GeometryMS(uint3 groupId : SV_GroupID, uint threadId : SV_GroupIndex,
    out vertices MeshVertexOut outputVertices[64], out indices uint3 outputTriangles[126])
{
    uint id = firstMeshlet + groupId.x;
    Meshlet meshlet = meshlets[id];
    SetMeshOutputCounts(meshlet.vertexCount, meshlet.triangleCount);

    if (threadId < meshlet.vertexCount)
    {
        uint index = uniqueIndices[meshlet.vertexOffset + threadId];
        MeshVertexOut output;
        output.surface = GeometryFlatVS(vertices[index]);
        output.meshletId = id;
        outputVertices[threadId] = output;
    }

    for (uint primitive = threadId; primitive < meshlet.triangleCount; primitive += 64)
    {
        uint packed = packedTriangles[meshlet.triangleOffset + primitive];
        outputTriangles[primitive] = uint3(packed, packed >> 8, packed >> 16) & 0xff;
    }
}

float3 MeshletColor(uint id)
{
    uint hash = (id + 1) * 0x9e3779b9u;
    hash ^= hash >> 16;
    float3 rgb = float3(hash & 0xff, (hash >> 8) & 0xff, (hash >> 16) & 0xff) / 255.0;
    return 0.08 + 0.92 * rgb * rgb;
}

GBufferOut MeshGeometryPS(MeshVertexOut input)
{
    GBufferOut output = GeometryPS(input.surface);
    if (showMeshletColors != 0)
        output.AlbedoSpec.rgb = MeshletColor(input.meshletId);
    return output;
}
