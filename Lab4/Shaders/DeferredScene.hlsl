cbuffer PassCB : register(b0)
{
    float4x4 gWorld;
    float4x4 gView;
    float4x4 gViewProj;
    float4x4 gInvViewProj;
    float4 gEyePosW;
    float4 gRTSize;
    float4 gTessParams;       // farFactor, nearFactor, nearDist, farDist
    float4 gDispParams;       // scale, unused, renderMode, heightCenter
    float4 gUvOffsetTiling;   // offset.xy, tiling.zw
};

cbuffer MaterialCB : register(b2)
{
    float4 gBaseColor;
    float4 gSurfaceParams; // specular strength, shininess
};

Texture2D gDiffuseMap : register(t0);
Texture2D gNormalMap : register(t1);
Texture2D gDisplacementMap : register(t2);
SamplerState gSampler : register(s0);
SamplerState gDisplacementSampler : register(s1);

struct VSIn
{
    float3 PosL : POSITION;
    float3 NormalL : NORMAL;
    float2 TexC : TEXCOORD;
    float3 TangentL : TANGENT;
    float DispWeight : TEXCOORD1;
};

struct VsHsOut
{
    float3 PosW : POSITION;
    float3 NormalW : NORMAL;
    float3 TangentW : TANGENT;
    float2 TexC : TEXCOORD;
    float DispWeight : TEXCOORD1;
};

struct GeometryPixelIn
{
    float4 PosH : SV_POSITION;
    float3 PosW : POSITION;
    float3 NormalW : NORMAL;
    float3 TangentW : TANGENT;
    float2 TexC : TEXCOORD;
};

float2 ApplyUv(float2 uv)
{
    return uv * gUvOffsetTiling.zw + gUvOffsetTiling.xy;
}

VsHsOut GeometryVS(VSIn vin)
{
    VsHsOut o;
    float3x3 w3 = (float3x3)gWorld;
    o.PosW = mul(float4(vin.PosL, 1.0), gWorld).xyz;
    o.NormalW = mul(vin.NormalL, w3);
    o.TangentW = mul(vin.TangentL, w3);
    o.TexC = vin.TexC;
    o.DispWeight = vin.DispWeight;
    return o;
}

GeometryPixelIn GeometryFlatVS(VSIn vin)
{
    GeometryPixelIn o;
    float3x3 w3 = (float3x3)gWorld;
    float4 posW = mul(float4(vin.PosL, 1.0), gWorld);
    o.PosH = mul(posW, gViewProj);
    o.PosW = posW.xyz;
    o.NormalW = mul(vin.NormalL, w3);
    o.TangentW = mul(vin.TangentL, w3);
    o.TexC = vin.TexC;
    return o;
}

struct HsConstData
{
    float Edges[3] : SV_TessFactor;
    float Inside : SV_InsideTessFactor;
};

struct HsCpOut
{
    float3 PosW : POSITION;
    float3 NormalW : NORMAL;
    float3 TangentW : TANGENT;
    float2 TexC : TEXCOORD;
    float DispWeight : TEXCOORD1;
};

float CalcEdgeTess(float3 p0, float3 p1)
{
    float d = distance(0.5 * (p0 + p1), gEyePosW.xyz);
    float t = saturate((d - gTessParams.z) / max(gTessParams.w - gTessParams.z, 0.001));
    return lerp(gTessParams.y, gTessParams.x, t);
}

HsConstData HsPatchConst(InputPatch<VsHsOut, 3> p, uint pid : SV_PrimitiveID)
{
    HsConstData o;
    o.Edges[0] = CalcEdgeTess(p[1].PosW, p[2].PosW);
    o.Edges[1] = CalcEdgeTess(p[2].PosW, p[0].PosW);
    o.Edges[2] = CalcEdgeTess(p[0].PosW, p[1].PosW);
    o.Inside = (o.Edges[0] + o.Edges[1] + o.Edges[2]) / 3.0;
    return o;
}

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("HsPatchConst")]
[maxtessfactor(32.0)]
HsCpOut GeometryHS(InputPatch<VsHsOut, 3> p, uint cpId : SV_OutputControlPointID)
{
    HsCpOut o;
    o.PosW = p[cpId].PosW;
    o.NormalW = p[cpId].NormalW;
    o.TangentW = p[cpId].TangentW;
    o.TexC = p[cpId].TexC;
    o.DispWeight = p[cpId].DispWeight;
    return o;
}

[domain("tri")]
GeometryPixelIn GeometryDS(HsConstData hsd, float3 bary : SV_DomainLocation, const OutputPatch<HsCpOut, 3> p)
{
    GeometryPixelIn o;
    float3 posW = bary.x*p[0].PosW + bary.y*p[1].PosW + bary.z*p[2].PosW;
    float3 normalW = normalize(bary.x*p[0].NormalW + bary.y*p[1].NormalW + bary.z*p[2].NormalW);
    float3 tangentW = normalize(bary.x*p[0].TangentW + bary.y*p[1].TangentW + bary.z*p[2].TangentW);
    float2 texC = bary.x*p[0].TexC + bary.y*p[1].TexC + bary.z*p[2].TexC;
    float dispWeight = saturate(
        bary.x*p[0].DispWeight +
        bary.y*p[1].DispWeight +
        bary.z*p[2].DispWeight);

    int mode = (int)gDispParams.z;
    if (mode == 2 || mode == 3)
    {
        float height = gDisplacementMap.SampleLevel(
            gDisplacementSampler, ApplyUv(texC), 0).r;

        posW += normalW
            * ((height - gDispParams.w) * gDispParams.x)
            * dispWeight;
    }

    o.PosH = mul(float4(posW, 1.0), gViewProj);
    o.PosW = posW;
    o.NormalW = normalW;
    o.TangentW = tangentW;
    o.TexC = texC;
    return o;
}

struct GBufferOut
{
    float4 AlbedoSpec : SV_Target0;
    float4 Normal : SV_Target1;
};

GBufferOut GeometryPS(GeometryPixelIn pin)
{
    GBufferOut o;
    float2 uv = ApplyUv(pin.TexC);
    float4 tex = gDiffuseMap.Sample(gSampler, uv);
    o.AlbedoSpec = float4(tex.rgb * gBaseColor.rgb, gSurfaceParams.x);

    int mode = (int)gDispParams.z;
    float3 finalNormal = normalize(pin.NormalW);
    if (mode == 1 || mode == 3)
    {
        float3 N = normalize(pin.NormalW);
        float3 T = normalize(pin.TangentW - dot(pin.TangentW, N) * N);
        float3 B = cross(N, T);
        float3 normalTS = gNormalMap.Sample(gSampler, uv).rgb * 2.0 - 1.0;
        finalNormal = normalize(normalTS.x * T + normalTS.y * B + normalTS.z * N);
    }
    o.Normal = float4(finalNormal, gSurfaceParams.y);
    return o;
}

struct GpuLight
{
    float4 PositionRange;
    float4 DirectionSpot;
    float4 ColorIntensity;
    float4 Params;
};

#define MAX_LIGHTS 8
cbuffer LightCB : register(b1)
{
    float4 gAmbientColor;
    float4 gSkyTopColor;
    float4 gBackgroundColor;
    float4 gLightCount;
    GpuLight gLights[MAX_LIGHTS];
};

Texture2D gAlbedoSpecTex : register(t3);
Texture2D gNormalTex : register(t4);
Texture2D gDepthTex : register(t5);

struct QuadVSOut
{
    float4 PosH : SV_POSITION;
    float2 TexC : TEXCOORD;
};

QuadVSOut LightingVS(uint id : SV_VertexID)
{
    QuadVSOut o;
    o.TexC = float2((id << 1) & 2, id & 2);
    o.PosH = float4(o.TexC * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float3 ReconstructWorldPos(float2 uv, float depth)
{
    float4 clip = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), depth, 1.0);
    float4 world = mul(clip, gInvViewProj);
    return world.xyz / world.w;
}

float4 LightingPS(QuadVSOut pin) : SV_TARGET
{
    int3 coords = int3((int2)pin.PosH.xy, 0);
    float2 uv = pin.PosH.xy * gRTSize.zw;
    float depth = gDepthTex.Load(coords).r;
    if (depth >= 0.999999)
    {
        float gradient = saturate(pow(uv.y, 0.9));
        return float4(lerp(gSkyTopColor.rgb, gBackgroundColor.rgb, gradient), 1.0);
    }

    float4 albedoSpec = gAlbedoSpecTex.Load(coords);
    float4 nShiny = gNormalTex.Load(coords);
    float3 N = normalize(nShiny.xyz);
    float3 posW = ReconstructWorldPos(uv, depth);
    float3 V = normalize(gEyePosW.xyz - posW);
    float3 color = gAmbientColor.rgb * albedoSpec.rgb;

    int count = (int)gLightCount.x;
    [loop]
    for (int i = 0; i < count; ++i)
    {
        GpuLight light = gLights[i];
        float3 L = 0;
        float attenuation = 1.0;
        if (light.Params.x < 0.5)
        {
            L = normalize(-light.DirectionSpot.xyz);
        }
        else
        {
            float3 toLight = light.PositionRange.xyz - posW;
            float dist = length(toLight);
            if (dist >= light.PositionRange.w) continue;
            L = toLight / max(dist, 0.0001);
            float x = dist / light.PositionRange.w;
            attenuation = saturate(1.0 - x*x);
            attenuation *= attenuation;
            if (light.Params.x > 1.5)
            {
                float cosAngle = dot(-L, normalize(light.DirectionSpot.xyz));
                float cosOuter = light.DirectionSpot.w;
                float cosInner = light.Params.y;
                if (cosAngle <= cosOuter) continue;
                attenuation *= saturate((cosAngle - cosOuter) / max(cosInner - cosOuter, 0.0001));
            }
        }

        float ndotl = saturate(dot(N, L));
        float3 H = normalize(L + V);
        float spec = pow(saturate(dot(N, H)), max(nShiny.w, 1.0)) * albedoSpec.a;
        float3 lightValue = light.ColorIntensity.rgb * light.ColorIntensity.a * attenuation;
        color += albedoSpec.rgb * ndotl * lightValue + spec * lightValue;
    }
    return float4(saturate(color), 1.0);
}
