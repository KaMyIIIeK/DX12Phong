cbuffer TerrainCB : register(b0)
{
    row_major float4x4 ViewProjection;
    float4 Eye;
    float4 FogColor;
};

Texture2D<float4> SurfaceTexture : register(t0);
SamplerState SurfaceSampler : register(s0);

struct TerrainOut
{
    float4 Clip : SV_Position;
    float3 Position : TEXCOORD0;
    float3 Normal : TEXCOORD1;
};

TerrainOut MarchingCubesVS(float3 position : POSITION, float3 normal : NORMAL)
{
    TerrainOut output;
    output.Clip = mul(float4(position, 1), ViewProjection);
    output.Position = position;
    output.Normal = normal;
    return output;
}

float Triplanar(float3 position, float3 normal, float scale)
{
    float3 weight = pow(abs(normal), 4.0);
    weight /= dot(weight, float3(1, 1, 1));
    const float x = SurfaceTexture.Sample(SurfaceSampler, position.zy * scale).r;
    const float y = SurfaceTexture.Sample(SurfaceSampler, position.xz * scale).r;
    const float z = SurfaceTexture.Sample(SurfaceSampler, position.xy * scale).r;
    return dot(float3(x, y, z), weight);
}

float4 MarchingCubesPS(TerrainOut input) : SV_Target
{
    const float3 normal = normalize(input.Normal);
    const float coarse = Triplanar(input.Position, normal, .11);
    const float fine = Triplanar(input.Position, normal, .45);
    const float rock = smoothstep(.20, .58, 1.0 - normal.y + (coarse - .7) * .5);
    const float3 grass = lerp(float3(.063, .142, .046), float3(.19, .29, .095), saturate((coarse - .45) * 2.1));
    const float3 stone = float3(.29, .235, .179) * (.55 + fine);
    const float snow = smoothstep(25.0, 35.0, input.Position.y + (coarse - .7) * 9.0) * smoothstep(.35, .9, normal.y);
    const float3 albedo = lerp(lerp(grass, stone, rock), float3(.82, .88, .95), snow);
    const float sun = saturate(dot(normal, normalize(float3(-.55, .74, -.33))));
    const float3 lit = albedo * (float3(.27, .33, .42) + sun * float3(.98, .87, .70));
    const float fog = smoothstep(35.0, 160.0, distance(Eye.xyz, input.Position));
    return float4(lerp(lit, FogColor.rgb, fog), 1);
}
