cbuffer PassCB : register(b0)
{
    float4x4 gViewProj;
    float4 gEyeAndTerrainSize;
    float4 gSunDirection;
    float4 gHeightAndTexel;
};

cbuffer TileCB : register(b1)
{
    float4 gTile;       // x, z, size, quadtree level
    float4 gTileFlags;  // visualize LOD, max level, skirt depth, padding
};

Texture2D<float> gHeightMap : register(t0);
SamplerState gHeightSampler : register(s0);

struct VSIn
{
    float2 Local : POSITION;
    float Skirt : TEXCOORD0;
};

struct VSOut
{
    float4 Position : SV_POSITION;
    float3 World : TEXCOORD0;
    float2 HeightUv : TEXCOORD1;
};

VSOut TerrainVS(VSIn input)
{
    VSOut output;
    const float2 xz = gTile.xy + input.Local * gTile.z;
    const float2 normalized = xz / gEyeAndTerrainSize.w + 0.5f;
    const float2 uv = normalized * (1.0f - gHeightAndTexel.y) + 0.5f * gHeightAndTexel.y;
    float height = gHeightMap.SampleLevel(gHeightSampler, uv, 0).r * gHeightAndTexel.x;
    height -= input.Skirt * gTileFlags.z;
    output.World = float3(xz.x, height, xz.y);
    output.HeightUv = uv;
    output.Position = mul(float4(output.World, 1.0f), gViewProj);
    return output;
}

float3 LevelColor(float level)
{
    const float3 colors[7] = {
        float3(0.90,0.20,0.16), float3(1.00,0.53,0.12), float3(0.95,0.85,0.16),
        float3(0.35,0.82,0.24), float3(0.12,0.66,0.82), float3(0.28,0.35,0.95),
        float3(0.70,0.25,0.90)};
    return colors[min((uint)level, 6u)];
}

float4 TerrainPS(VSOut input) : SV_Target
{
    const float texel = gHeightAndTexel.y;
    const float2 lo = max(input.HeightUv - texel, 0.5f * texel);
    const float2 hi = min(input.HeightUv + texel, 1.0f - 0.5f * texel);
    const float hL = gHeightMap.SampleLevel(gHeightSampler, float2(lo.x,input.HeightUv.y),0).r*gHeightAndTexel.x;
    const float hR = gHeightMap.SampleLevel(gHeightSampler, float2(hi.x,input.HeightUv.y),0).r*gHeightAndTexel.x;
    const float hD = gHeightMap.SampleLevel(gHeightSampler, float2(input.HeightUv.x,lo.y),0).r*gHeightAndTexel.x;
    const float hU = gHeightMap.SampleLevel(gHeightSampler, float2(input.HeightUv.x,hi.y),0).r*gHeightAndTexel.x;
    // At the outer terrain boundary use a one-sided difference, not half a slope.
    const float2 span = (hi-lo) * gEyeAndTerrainSize.w / (1.0f-texel);
    const float3 normal = normalize(float3((hL-hR)/span.x, 1.0f, (hD-hU)/span.y));
    const float slope = 1.0f-saturate(normal.y);
    const float normalizedHeight = saturate(input.World.y/gHeightAndTexel.x);
    float3 grass = lerp(float3(0.08,0.19,0.045), float3(0.25,0.43,0.10), normalizedHeight);
    float3 rock = float3(0.25,0.23,0.20);
    float3 snow = float3(0.80,0.84,0.86);
    float3 albedo = lerp(grass, rock, smoothstep(0.20,0.55,slope));
    albedo = lerp(albedo, snow, smoothstep(0.72,0.91,normalizedHeight)*(1.0-slope*0.55));
    // gTile.w is a per-draw constant; avoid interpolating and truncating it per pixel.
    if (gTileFlags.x > 0.5f) albedo = lerp(albedo, LevelColor(gTile.w), 0.55f);
    const float diffuse = 0.22f + 0.78f*saturate(dot(normal,-normalize(gSunDirection.xyz)));
    const float distanceToEye = distance(input.World,gEyeAndTerrainSize.xyz);
    const float fog = saturate((distanceToEye-260.0f)/430.0f);
    const float3 lit = albedo*diffuse + float3(0.035,0.045,0.055);
    return float4(lerp(lit,float3(0.30,0.43,0.58),fog),1.0f);
}
