cbuffer SceneCB : register(b0)
{
    row_major float4x4 gViewProj;
    float4 gEyePos;
    float4 gLightDirection;
};

cbuffer ObjectCB : register(b1)
{
    row_major float4x4 gWorld;
};

cbuffer MaterialCB : register(b2)
{
    float4 gBaseColor;
};

struct VSIn
{
    float3 Pos : POSITION;
    float3 Normal : NORMAL;
    float2 TexC : TEXCOORD;
    float3 Tangent : TANGENT;
};

struct VSOut
{
    float4 PosH : SV_POSITION;
    float3 PosW : POSITION;
    float3 NormalW : NORMAL;
};

VSOut VS(VSIn input)
{
    VSOut o;
    float4 posW = mul(float4(input.Pos, 1.0), gWorld);
    o.PosH = mul(posW, gViewProj);
    o.PosW = posW.xyz;
    o.NormalW = normalize(mul(input.Normal, (float3x3)gWorld));
    return o;
}

float4 PS(VSOut input) : SV_Target
{
    float3 N = normalize(input.NormalW);
    float3 L = normalize(-gLightDirection.xyz);
    float3 V = normalize(gEyePos.xyz - input.PosW);
    float3 H = normalize(L + V);
    float diff = saturate(dot(N, L));
    float spec = pow(saturate(dot(N, H)), 24.0) * 0.12;
    float3 color = gBaseColor.rgb * (0.18 + 0.82 * diff) + spec;
    return float4(color, 1.0);
}
