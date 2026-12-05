cbuffer TemporalCB : register(b0)
{
    float4 gRenderTargetSize; // width, height, inv width, inv height
    float4 gResolveParams;    // history valid, history weight, jitter x/y in pixels
    float4 gOptions;          // enabled, motion visualization, clamp, reprojection
    float4 gJitter;           // current xy, previous xy, in pixels
};

Texture2D<float4> gCurrentColor : register(t0);
Texture2D<float4> gHistoryColor : register(t1);
Texture2D<float> gCurrentDepth : register(t2);
Texture2D<float2> gVelocity : register(t3);
SamplerState gLinearClamp : register(s0);
SamplerState gPointClamp : register(s1);

struct FullscreenOut
{
    float4 Position : SV_POSITION;
    float2 Uv : TEXCOORD0;
};

FullscreenOut FullscreenVS(uint id : SV_VertexID)
{
    FullscreenOut output;
    output.Uv=float2((id<<1)&2,id&2);
    output.Position=float4(output.Uv*float2(2,-2)+float2(-1,1),0,1);
    return output;
}

float3 NeighborhoodMin(float2 uv)
{
    float3 value=1e20;
    [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x)
        value=min(value,gCurrentColor.SampleLevel(gPointClamp,uv+float2(x,y)*gRenderTargetSize.zw,0).rgb);
    return value;
}

float3 NeighborhoodMax(float2 uv)
{
    float3 value=-1e20;
    [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x)
        value=max(value,gCurrentColor.SampleLevel(gPointClamp,uv+float2(x,y)*gRenderTargetSize.zw,0).rgb);
    return value;
}

float4 TemporalResolvePS(FullscreenOut input) : SV_Target
{
    const float2 uv=input.Uv;
    const float3 current=gCurrentColor.SampleLevel(gPointClamp,uv,0).rgb;
    const float depth=gCurrentDepth.SampleLevel(gPointClamp,uv,0);
    const float2 velocity=gVelocity.SampleLevel(gPointClamp,uv,0);
    if(gOptions.y>0.5f) return float4(saturate(float3(velocity.x*128.0f,-velocity.x*128.0f,abs(velocity.y)*128.0f)),1);
    if(gOptions.x<0.5f || gResolveParams.x<0.5f || depth>=0.999999f) return float4(current,1);

    const float2 jitterDelta=(gJitter.zw-gJitter.xy)*gRenderTargetSize.zw;
    const float2 previousUv=gOptions.w>0.5f ? uv-velocity+jitterDelta : uv;
    if(any(previousUv<0.0f)||any(previousUv>1.0f)) return float4(current,1);

    float3 history=gHistoryColor.SampleLevel(gLinearClamp,previousUv,0).rgb;
    const float3 minColor=NeighborhoodMin(uv),maxColor=NeighborhoodMax(uv);
    if(gOptions.z>0.5f) history=clamp(history,minColor,maxColor);
    const float speed=length(velocity);
    const float motionConfidence=saturate(1.0f-speed*18.0f);
    const float currentLuma=dot(current,float3(.2126,.7152,.0722));
    const float historyLuma=dot(history,float3(.2126,.7152,.0722));
    const float lumaConfidence=1.0f-saturate(abs(currentLuma-historyLuma)/(max(currentLuma,historyLuma)+.08f));
    const float historyWeight=gResolveParams.y*motionConfidence*lerp(.35f,1.0f,lumaConfidence);
    return float4(lerp(current,history,historyWeight),1);
}
