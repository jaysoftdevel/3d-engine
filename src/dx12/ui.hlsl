#include "shaders/hdr10.hlsli"
cbuffer UiViewport : register(b0) {
    float2 logicalSize;
    uint shellMode;
    uint hdrEnabled;
};

Texture2D<float4> uiTexture : register(t0);
Texture2D<float4> splashTexture : register(t1);
SamplerState uiSampler : register(s0);

struct UiVertexInput {
    float2 position : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

struct UiImageInput {
    float4 rectangle : POSITION;
    float4 region : TEXCOORD0;
    float4 color : COLOR0;
};

struct UiInterpolants {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

UiInterpolants uiVertex(float2 position, float2 uv, float4 color) {
    UiInterpolants result;
    result.position=float4(position/logicalSize*float2(2,-2)+float2(-1,1),0,1);
    result.uv=uv;
    result.color=color;
    return result;
}

UiInterpolants uiVs(UiVertexInput input) {
    return uiVertex(input.position,input.uv,input.color);
}

UiInterpolants uiImageVs(UiImageInput input,uint vertex : SV_VertexID) {
    static const float2 corners[6]={
        float2(0,0),float2(1,0),float2(1,1),float2(0,0),float2(1,1),float2(0,1)
    };
    const float2 p=corners[vertex];
    return uiVertex(input.rectangle.xy+p*input.rectangle.zw,lerp(input.region.xy,input.region.zw,p),input.color);
}

float4 uiPaint(UiInterpolants input) {
    if (input.uv.x<0)
        return input.color;
    if (shellMode==0)
        return uiTexture.SampleLevel(uiSampler,input.uv,0)*input.color;
    if (input.uv.y>=2)
        return splashTexture.SampleLevel(uiSampler,float2(input.uv.x,input.uv.y-2),0)*input.color;
    const float distance=uiTexture.SampleLevel(uiSampler,input.uv,0).r;
    const float edge=clamp(fwidth(distance)*.55,.017,.28);
    return float4(input.color.rgb,input.color.a*smoothstep(.49-edge,.49+edge,distance));
}

float4 uiPs(UiInterpolants input) : SV_Target {
    float4 color = uiPaint(input);
    if (hdrEnabled != 0) {
        float3 c = saturate(color.rgb);
        float3 linearRgb = lerp(c / 12.92, pow((c + .055) / 1.055, 2.4), step(.04045, c));
        color.rgb = jsdPQ(203.0 * linearRgb);
    }
    return color;
}
