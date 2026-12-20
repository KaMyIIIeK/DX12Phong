cbuffer Scene : register(b0)
{
    row_major float4x4 viewProjection;
    float3 objectScale;
    uint objectId;
    float3 objectTranslation;
    uint shadowMode;
    float lightRadius;
    uint viewMode;
    uint filterEnabled;
    uint padding;
};

static const float3 LightPosition = float3(-10.0, 7.5, 1.5);
static const float Pi = 3.14159265;
static const float3 FaceNormal[6] = {
    float3(0, 1, 0), float3(0, -1, 0), float3(1, 0, 0),
    float3(-1, 0, 0), float3(0, 0, 1), float3(0, 0, -1)
};

struct Surface
{
    float4 clip : SV_Position;
    float3 world : TEXCOORD0;
    nointerpolation uint face : TEXCOORD1;
};

Surface ShadowVS(float3 position : POSITION, uint face : FACE)
{
    Surface output;
    output.world = position * objectScale + objectTranslation;
    output.clip = mul(float4(output.world, 1), viewProjection);
    output.face = face;
    return output;
}

// Visual Studio's HLSL editor cannot parse the DXR inline ray query types.
#ifndef __INTELLISENSE__
RaytracingAccelerationStructure scene : register(t0);

float BlockerDistance(float3 position, float3 normal, float3 lightSample, bool closest)
{
    RayDesc ray;
    ray.Origin = position + 0.003 * normal;
    float3 segment = lightSample - ray.Origin;
    float len = length(segment);
    ray.Direction = segment / max(len, 0.001);
    ray.TMin = 0.001;
    ray.TMax = max(ray.TMin, len - 0.003);

    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    uint flags = closest ? RAY_FLAG_NONE : RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH;
    query.TraceRayInline(scene, flags, 0xff, ray);
    while (query.Proceed()) { }
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? query.CommittedRayT() : 0;
}
#else
float BlockerDistance(float3 position, float3 normal, float3 lightSample, bool closest)
{
    return 0.0f;
}
#endif

float PixelRotation(uint2 pixel)
{
    uint hash = pixel.x * 1597334677u ^ pixel.y * 3812015801u;
    hash = (hash ^ (hash >> 16)) * 0x7feb352du;
    return (hash & 0xffffu) * (2 * Pi / 65536.0);
}

float2 SoftVisibility(float3 position, float3 normal, uint2 pixel)
{
    float3 toLight = LightPosition - position;
    float lightDistance = length(toLight);
    float3 direction = toLight / lightDistance;
    float3 reference = abs(direction.y) < 0.99 ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 u = normalize(cross(reference, direction));
    float3 v = cross(direction, u);
    float rotation = PixelRotation(pixel);

    // Probe the central ray for the nearest blocker. In the penumbra the center
    // can miss the caster, so also consider nearest hits on the sampled rays.
    float centerHit = BlockerDistance(position, normal, LightPosition, true);
    float nearest = centerHit > 0 ? centerHit : lightDistance;
    uint lit = 0;
    static const uint SampleCount = 16;
    [loop]
    for (uint i = 0; i < SampleCount; ++i)
    {
        float angle = rotation + i * 2.39996323;
        float s, c;
        sincos(angle, s, c);
        float radius = lightRadius * sqrt((i + 0.5) / SampleCount);
        float3 target = LightPosition + radius * (c * u + s * v);
        float hit = BlockerDistance(position, normal, target, true);
        lit += hit == 0 ? 1 : 0;
        if (hit > 0) nearest = min(nearest, hit);
    }
    // Similar triangles, in world units. The sampling itself integrates the
    // apparent disk, while this estimate controls the small denoising kernel.
    float penumbra = lightRadius * nearest / max(lightDistance - nearest, 0.1);
    return float2(lit / float(SampleCount), lit == SampleCount ? 0 : penumbra);
}

struct ShadowOutput
{
    float4 surface : SV_Target0;
    float2 visibility : SV_Target1;
};

ShadowOutput ShadowPS(Surface input)
{
    ShadowOutput output;
    output.surface = float4(input.world, 1 + 6 * objectId + input.face);
    float3 normal = FaceNormal[input.face];
    output.visibility = float2(1, 0);
    if (shadowMode != 0 && dot(normal, LightPosition - input.world) > 0)
    {
        if (shadowMode == 1 || lightRadius < 0.001)
            output.visibility.x = BlockerDistance(input.world, normal, LightPosition, false) == 0 ? 1 : 0;
        else
            output.visibility = SoftVisibility(input.world, normal, uint2(input.clip.xy));
    }
    return output;
}

Texture2D<float4> surfaces : register(t1);
Texture2D<float2> visibility : register(t2);

float4 ShadowResolveVS(uint vertex : SV_VertexID) : SV_Position
{
    float2 uv = float2((vertex << 1) & 2, vertex & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

float FilterVisibility(int2 pixel, float4 surface, float3 normal, float2 center)
{
    uint width, height;
    surfaces.GetDimensions(width, height);
    float3 dx = surfaces.Load(int3(min(pixel + int2(1, 0), int2(width, height) - 1), 0)).xyz - surface.xyz;
    float3 dy = surfaces.Load(int3(min(pixel + int2(0, 1), int2(width, height) - 1), 0)).xyz - surface.xyz;
    float worldPerPixel = max(0.005, min(length(dx), length(dy)));
    int stride = center.y > worldPerPixel * 3 ? 2 : 1;
    float sum = 0;
    float weightSum = 0;
    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            int2 at = clamp(pixel + int2(x, y) * stride, 0, int2(width, height) - 1);
            float4 sampleSurface = surfaces.Load(int3(at, 0));
            float3 offset = sampleSurface.xyz - surface.xyz;
            if (sampleSurface.w == surface.w && abs(dot(offset, normal)) < 0.02 && dot(offset, offset) < 0.36)
            {
                float weight = 1.0 / (1.0 + x * x + y * y);
                sum += weight * visibility.Load(int3(at, 0)).x;
                weightSum += weight;
            }
        }
    }
    return sum / max(weightSum, 0.0001);
}

float4 ShadowResolvePS(float4 clip : SV_Position) : SV_Target
{
    int2 pixel = int2(clip.xy);
    float4 surface = surfaces.Load(int3(pixel, 0));
    if (surface.w == 0)
        return float4(viewMode == 0 ? float3(.035, .06, .105) : float3(.035, .035, .035), 1);

    uint surfaceId = uint(surface.w) - 1;
    uint object = surfaceId / 6;
    float3 normal = FaceNormal[surfaceId % 6];
    float2 shadow = visibility.Load(int3(pixel, 0));
    float vis = shadowMode == 2 && filterEnabled && lightRadius > 0.001
        ? FilterVisibility(pixel, surface, normal, shadow) : shadow.x;

    if (viewMode == 1) return float4(vis.xxx, 1);
    if (viewMode == 2)
    {
        float p = saturate(shadow.y * 0.4) * saturate(4 * vis * (1 - vis));
        return float4(float3(p, 0.42 * p, .08 * p), 1);
    }

    float3 albedo;
    if (object == 0)
    {
        int2 tile = int2(floor(surface.xz * 0.75));
        float checker = ((tile.x ^ tile.y) & 1) ? 0.91 : 1;
        albedo = checker * float3(.69, .73, .78);
    }
    else
        albedo = object == 1 ? float3(.78, .22, .10) : float3(.14, .44, .68);

    float3 toLight = LightPosition - surface.xyz;
    float distanceSquared = dot(toLight, toLight);
    float cosine = saturate(dot(normal, toLight * rsqrt(distanceSquared)));
    float3 direct = float3(1, .91, .78) * (155.0 * cosine / max(distanceSquared, 1.0));
    float3 ambient = float3(.105, .13, .17);
    float3 emission = object == 2 ? float3(.008, .016, .025) : 0;
    return float4(albedo * (ambient + vis * direct) + emission, 1);
}
