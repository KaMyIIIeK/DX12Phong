cbuffer PassCB : register(b0)
{
    float4x4 gViewProj;
    float4x4 gLightViewProj;
    float4 gEyeAndTerrainSize;
    float4 gSunDirection;
    float4 gHeightAndTexel;
};

cbuffer TileCB : register(b1)
{
    float4 gTile;       // x, z, size, quadtree level
    float4 gTileFlags;  // visualize LOD, max level, skirt depth, shadows enabled
};

Texture2D<float> gHeightMap : register(t0);
Texture2D<float> gShadowMap : register(t1);
SamplerState gHeightSampler : register(s0);
SamplerComparisonState gShadowSampler : register(s1);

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

// Render the same displaced surface from the sun into the depth texture.
float4 TerrainShadowVS(VSIn input) : SV_POSITION
{
    const float2 xz = gTile.xy + input.Local * gTile.z;
    const float2 normalized = xz / gEyeAndTerrainSize.w + 0.5f;
    const float2 uv = normalized * (1.0f - gHeightAndTexel.y) + 0.5f * gHeightAndTexel.y;
    const float height = gHeightMap.SampleLevel(gHeightSampler, uv, 0).r * gHeightAndTexel.x;
    return mul(float4(xz.x, height, xz.y, 1.0f), gLightViewProj);
}

float TerrainShadow(float3 worldPosition, float3 normal)
{
    if (gTileFlags.w < 0.5f) return 1.0f;
    const float4 lightClip = mul(float4(worldPosition,1.0f), gLightViewProj);
    const float3 lightNdc = lightClip.xyz / lightClip.w;
    const float2 uv = float2(lightNdc.x * 0.5f + 0.5f, 0.5f - lightNdc.y * 0.5f);
    if (any(uv < 0.0f) || any(uv > 1.0f) || lightNdc.z < 0.0f || lightNdc.z > 1.0f)
        return 1.0f;
    const float facing = saturate(dot(normal, -normalize(gSunDirection.xyz)));
    const float bias = lerp(0.0009f, 0.0004f, facing);
    const float texel = gHeightAndTexel.z;
    float visibility = 0.0f;
    [unroll] for (int y=-1; y<=1; ++y)
        [unroll] for (int x=-1; x<=1; ++x)
            visibility += gShadowMap.SampleCmpLevelZero(gShadowSampler, uv + float2(x,y)*texel, lightNdc.z-bias);
    return visibility / 9.0f;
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
    const float visibility = TerrainShadow(input.World, normal);
    const float diffuse = 0.22f + 0.78f*saturate(dot(normal,-normalize(gSunDirection.xyz)))*visibility;
    const float distanceToEye = distance(input.World,gEyeAndTerrainSize.xyz);
    const float fog = saturate((distanceToEye-260.0f)/430.0f);
    const float3 lit = albedo*diffuse + float3(0.035,0.045,0.055);
    return float4(lerp(lit,float3(0.30,0.43,0.58),fog),1.0f);
}

// The same unit box is reused for ten identical cubes.
struct BoxIn
{
    float3 Position : POSITION;
    float3 Normal : NORMAL;
};

struct BoxOut
{
    float4 Position : SV_POSITION;
    float3 World : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float3 Local : TEXCOORD2;
};

float3 BoxWorld(float3 position)
{
    return position * float3(gTile.w, gTileFlags.x, gTileFlags.y) + gTile.xyz;
}

BoxOut BoxVS(BoxIn input)
{
    BoxOut output;
    output.World = BoxWorld(input.Position);
    output.Position = mul(float4(output.World, 1.0f), gViewProj);
    output.Normal = input.Normal;
    output.Local = input.Position;
    return output;
}

float4 BoxShadowVS(BoxIn input) : SV_POSITION
{
    return mul(float4(BoxWorld(input.Position), 1.0f), gLightViewProj);
}

float4 BoxPS(BoxOut input) : SV_Target
{
    const float3 normal = normalize(input.Normal);
    const float visibility = TerrainShadow(input.World, normal);
    const float diffuse = 0.22f + 0.78f * saturate(dot(normal, -normalize(gSunDirection.xyz))) * visibility;
    float3 albedo = float3(0.88f, 0.43f, 0.10f);
    // Thin dark edges make the individual cubes and their contact lines visible.
    const float3 edge = step(0.46f, abs(input.Local));
    const float border = saturate(edge.x*edge.y + edge.y*edge.z + edge.z*edge.x);
    albedo = lerp(albedo, albedo*0.23f, border);
    const float fog = saturate((distance(input.World, gEyeAndTerrainSize.xyz)-260.0f)/430.0f);
    const float3 lit = albedo*diffuse + float3(0.035,0.045,0.055);
    return float4(lerp(lit, float3(0.30,0.43,0.58), fog), 1.0f);
}
