cbuffer PassCB : register(b0)
{
    float4x4 gViewProj;
    float4x4 gLightViewProj;
    float4x4 gClipToWorldDirection;
    float4 gEyeAndTerrainSize;
    float4 gDirectionToSun; // normalized world-space vector from the scene toward the sun
    float4 gHeightAndTexel;
    float4 gAtmosphere;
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
    const float facing = saturate(dot(normal, gDirectionToSun.xyz));
    const float bias = lerp(0.0009f, 0.0004f, facing);
    const float texel = gHeightAndTexel.z;
    float visibility = 0.0f;
    [unroll] for (int y=-1; y<=1; ++y)
        [unroll] for (int x=-1; x<=1; ++x)
            visibility += gShadowMap.SampleCmpLevelZero(gShadowSampler, uv + float2(x,y)*texel, lightNdc.z-bias);
    return visibility / 9.0f;
}

// Simple single-scattering ray march. One world unit corresponds to 20 metres.
float3 ScatteredLight(float3 direction, float distanceMeters, bool sky, out float3 transmittance)
{
    const float pi=3.14159265f;
    const float3 betaR=float3(5.8e-6f,13.5e-6f,33.1e-6f)*gAtmosphere.z;
    const float3 betaM=float3(3.0e-6f,3.0e-6f,3.0e-6f)*gAtmosphere.w;
    const float3 sun = gDirectionToSun.xyz;
    const float c=dot(direction,sun);
    const float phaseR=3.0f/(16.0f*pi)*(1.0f+c*c);
    const float g=0.76f, g2=g*g;
    const float d=max(1.0f+g2-2.0f*g*c,1e-4f);
    const float phaseM=(1.0f-g2)/(4.0f*pi*d*sqrt(d));
    const float planetRadius=6360000.0f, atmosphereRadius=6440000.0f;
    const float3 origin=float3(0,planetRadius+max(gEyeAndTerrainSize.y*20.0f,1.0f),0);
    const float b=dot(origin,direction);
    const float atmoExit=-b+sqrt(max(b*b+atmosphereRadius*atmosphereRadius-dot(origin,origin),0.0f));
    const float groundDisc=b*b+planetRadius*planetRadius-dot(origin,origin);
    const float groundHit=-b-sqrt(max(groundDisc,0.0f));
    float rayLength=sky ? atmoExit : min(distanceMeters,atmoExit);
    if (groundDisc>0.0f && groundHit>0.0f) rayLength=min(rayLength,groundHit);
    rayLength=max(rayLength,0.0f);
    float opticalR=0.0f,opticalM=0.0f;
    float3 sumR=0.0f,sumM=0.0f;
    [loop] for (int i=0;i<8;++i)
    {
        const float t0=i/8.0f, t1=(i+1.0f)/8.0f;
        const float start=t0*t0*rayLength, end=t1*t1*rayLength;
        const float stepLength=end-start;
        const float3 samplePos=origin+direction*((start+end)*.5f);
        const float altitude=max(length(samplePos)-planetRadius,0.0f);
        const float densityR=exp(-altitude/8000.0f), densityM=exp(-altitude/1200.0f);
        const float bSun=dot(samplePos,sun);
        const float sunLength=-bSun+sqrt(max(bSun*bSun+atmosphereRadius*atmosphereRadius-dot(samplePos,samplePos),0.0f));
        const float sunStep=sunLength/4.0f;
        float sunR=0.0f,sunM=0.0f;
        [unroll] for (int j=0;j<4;++j)
        {
            const float altitudeSun=max(length(samplePos+sun*((j+.5f)*sunStep))-planetRadius,0.0f);
            sunR+=exp(-altitudeSun/8000.0f)*sunStep;
            sunM+=exp(-altitudeSun/1200.0f)*sunStep;
        }
        const float3 attenuation=exp(-(betaR*(opticalR+.5f*densityR*stepLength+sunR)
                                      +betaM*(opticalM+.5f*densityM*stepLength+sunM)));
        sumR+=attenuation*densityR*stepLength;
        sumM+=attenuation*densityM*stepLength;
        opticalR+=densityR*stepLength; opticalM+=densityM*stepLength;
    }
    transmittance=exp(-(betaR*opticalR+betaM*opticalM));
    return 20.0f*(sumR*betaR*phaseR+sumM*betaM*phaseM);
}

float3 AerialPerspective(float3 color,float3 world)
{
    if (gAtmosphere.x<0.5f || gAtmosphere.y<0.5f) return color;
    const float3 delta=world-gEyeAndTerrainSize.xyz;
    float3 transmittance;
    const float3 scatter=ScatteredLight(normalize(delta),length(delta)*20.0f,false,transmittance);
    return color*transmittance+scatter;
}

struct SkyOut { float4 Position:SV_POSITION; float2 Uv:TEXCOORD0; };
SkyOut SkyVS(uint id:SV_VertexID)
{
    SkyOut o; o.Uv=float2((id<<1)&2,id&2);
    o.Position=float4(o.Uv*float2(2,-2)+float2(-1,1),0,1); return o;
}
float4 SkyPS(SkyOut input):SV_Target
{
    const float2 ndc = input.Uv * float2(2, -2) + float2(-1, 1);
    const float3 direction = normalize(mul(float4(ndc, 1, 1), gClipToWorldDirection).xyz);
    float3 transmittance;
    float3 color=ScatteredLight(direction,0,true,transmittance);
    const float sunDisk=smoothstep(0.9997f,0.9999f,dot(direction, gDirectionToSun.xyz));
    color+=sunDisk*4.0f*transmittance;
    return float4(color,1);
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
    const float diffuse = 0.22f + 0.78f*saturate(dot(normal, gDirectionToSun.xyz))*visibility;
    const float distanceToEye = distance(input.World,gEyeAndTerrainSize.xyz);
    const float fog = saturate((distanceToEye-260.0f)/430.0f);
    const float3 lit = albedo*diffuse + float3(0.035,0.045,0.055);
    return float4(gAtmosphere.x>0.5f ? AerialPerspective(lit,input.World) : lerp(lit,float3(0.30,0.43,0.58),fog),1.0f);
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

float3 RotateObject(float3 v)
{
    float s, c;
    sincos(gTileFlags.z, s, c);
    return float3(c*v.x + s*v.z, v.y, -s*v.x + c*v.z);
}

float3 BoxWorld(float3 position)
{
    return RotateObject(position * float3(gTile.w, gTileFlags.x, gTileFlags.y)) + gTile.xyz;
}

BoxOut BoxVS(BoxIn input)
{
    BoxOut output;
    output.World = BoxWorld(input.Position);
    output.Position = mul(float4(output.World, 1.0f), gViewProj);
    output.Normal = RotateObject(input.Normal);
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
    const float diffuse = 0.22f + 0.78f * saturate(dot(normal, gDirectionToSun.xyz)) * visibility;
    float3 albedo = float3(0.88f, 0.43f, 0.10f);
    // Thin dark edges make the individual cubes and their contact lines visible.
    const float3 edge = step(0.46f, abs(input.Local));
    const float border = saturate(edge.x*edge.y + edge.y*edge.z + edge.z*edge.x);
    albedo = lerp(albedo, albedo*0.23f, border);
    const float fog = saturate((distance(input.World, gEyeAndTerrainSize.xyz)-260.0f)/430.0f);
    const float3 lit = albedo*diffuse + float3(0.035,0.045,0.055);
    return float4(gAtmosphere.x>0.5f ? AerialPerspective(lit,input.World) : lerp(lit,float3(0.30,0.43,0.58),fog),1.0f);
}

float4 BananaPS(BoxOut input) : SV_Target
{
    const float3 normal = normalize(input.Normal);
    const float3 light = gDirectionToSun.xyz;
    const float visibility = TerrainShadow(input.World, normal);
    const float stem = 1.f - smoothstep(-0.88f, -0.75f, input.Local.x);
    const float tip = smoothstep(0.82f, 0.87f, input.Local.x);
    const float3 peel = lerp(float3(0.82f, 0.37f, 0.015f), float3(1.f, 0.82f, 0.065f),
                            smoothstep(-0.5f, 0.08f, input.Local.y));
    const float3 albedo = lerp(lerp(peel, float3(0.19f, 0.25f, 0.035f), stem),
                               float3(0.12f, 0.055f, 0.012f), tip);
    const float3 view = normalize(gEyeAndTerrainSize.xyz - input.World);
    const float facing = saturate(dot(normal, light));
    const float sheen = pow(saturate(dot(normal, normalize(light + view))), 24.f);
    const float3 lit = albedo * (0.30f + 0.95f * facing * visibility) + 0.18f * sheen * facing * visibility;
    const float fog = saturate((distance(input.World, gEyeAndTerrainSize.xyz) - 260.f) / 430.f);
    return float4(lerp(lit, float3(0.30f, 0.43f, 0.58f), fog), 1.f);
}
