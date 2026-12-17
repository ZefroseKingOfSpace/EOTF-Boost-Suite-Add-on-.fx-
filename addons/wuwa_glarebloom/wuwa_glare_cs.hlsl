// ============================================================================
// wuwa_glare_cs.hlsl — Precompiled SM6.0 Compute Shaders for WuWa_GlareBloom
// Shares 100% of math with shader/WuWa_GlareBloom.fx via wuwa_glare_core.hlsli.
// Compiled offline via Windows SDK dxc.exe (-T cs_6_0 -WX) -> wuwa_glare_dxil.hpp.
// ============================================================================

#include "wuwa_glare_core.hlsli"

cbuffer WuWaGlareCB : register(b0)
{
    float PeakNits;
    float PaperWhiteNits;
    float BloomThresholdNits;
    float SoftKnee;

    float BloomIntensity;
    float GlareBlend;
    float GlareScatterRadius;
    float BloomSaturation;

    float UINits;
    int   SwapChainGamma;
    float PeakShoulderStart;
    int   ColorSpaceMode; // 1 = HDR10 PQ, 2 = scRGB, 4 = RenoDX Pre-UI

    uint  SrcWidth;
    uint  SrcHeight;
    uint  DstWidth;
    uint  DstHeight;

    float FireflySuppression;
    float VFXEmissiveBleed;
    float OcularPSFCurve;
    int   UpsampleLevel;

    uint  BaseWidth;
    uint  Pad0;
    uint  Pad1;
    uint  Pad2;
};

SamplerState sLinear : register(s0);

// ----------------------------------------------------------------------------
// 1. CS_BloomExtract
// ----------------------------------------------------------------------------
#ifdef GLARE_STAGE_EXTRACT
Texture2D<float4> tSrc : register(t0);
RWTexture2D<float4> uDst : register(u0);

float SampleNeighborPeak(float2 sampleUV)
{
    bool vn = false;
    float3 cn = WuWa_DecodeBloomSample(
        tSrc.SampleLevel(sLinear, sampleUV, 0).rgb,
        ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, vn);
    return vn ? WuWa_PeakChannel(cn) : 0.0;
}

[numthreads(8, 8, 1)]
void CS_BloomExtract(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= DstWidth || tid.y >= DstHeight)
        return;

    float2 uv = (float2(tid.xy) + 0.5) / float2(DstWidth, DstHeight);
    float2 texel = float2(1.0 / max((float)SrcWidth, 1.0), 1.0 / max((float)SrcHeight, 1.0));
    float3 lumaW = WuWa_BloomLumaWeights(ColorSpaceMode);

    bool v0 = false;
    bool v1 = false;
    bool v2 = false;
    bool v3 = false;
    float3 c0 = WuWa_DecodeBloomSample(tSrc.SampleLevel(sLinear, uv + texel * float2(-0.5, -0.5), 0).rgb, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v0);
    float3 c1 = WuWa_DecodeBloomSample(tSrc.SampleLevel(sLinear, uv + texel * float2( 0.5, -0.5), 0).rgb, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v1);
    float3 c2 = WuWa_DecodeBloomSample(tSrc.SampleLevel(sLinear, uv + texel * float2(-0.5,  0.5), 0).rgb, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v2);
    float3 c3 = WuWa_DecodeBloomSample(tSrc.SampleLevel(sLinear, uv + texel * float2( 0.5,  0.5), 0).rgb, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v3);

    float3 nits = WuWa_KarisQuadAverage(c0, v0, c1, v1, c2, v2, c3, v3, lumaW, PaperWhiteNits);
    float sceneThresh = max(BloomThresholdNits, 1.0);

    float ffStrength = saturate(FireflySuppression);
    if (ffStrength > 0.001)
    {
        float brCenter = WuWa_PeakChannel(nits);
        float ffFloor = WuWa_FireflyFloorNits(ffStrength, sceneThresh, PaperWhiteNits);
        if (brCenter > ffFloor)
        {
            float2 step2 = texel * 2.0;
            float max1 = 0.0;
            float max2 = 0.0;
            WuWa_AccumulateTop2(SampleNeighborPeak(uv + step2 * float2(-1.0, -1.0)), max1, max2);
            WuWa_AccumulateTop2(SampleNeighborPeak(uv + step2 * float2( 0.0, -1.0)), max1, max2);
            WuWa_AccumulateTop2(SampleNeighborPeak(uv + step2 * float2( 1.0, -1.0)), max1, max2);
            WuWa_AccumulateTop2(SampleNeighborPeak(uv + step2 * float2(-1.0,  0.0)), max1, max2);
            WuWa_AccumulateTop2(SampleNeighborPeak(uv + step2 * float2( 1.0,  0.0)), max1, max2);
            WuWa_AccumulateTop2(SampleNeighborPeak(uv + step2 * float2(-1.0,  1.0)), max1, max2);
            WuWa_AccumulateTop2(SampleNeighborPeak(uv + step2 * float2( 0.0,  1.0)), max1, max2);
            WuWa_AccumulateTop2(SampleNeighborPeak(uv + step2 * float2( 1.0,  1.0)), max1, max2);

            nits = WuWa_ApplyFireflySuppression(nits, max2, ffStrength, sceneThresh, PaperWhiteNits);
        }
    }

    uDst[tid.xy] = float4(WuWa_ExtractSoftKneeBloom(nits, sceneThresh, SoftKnee, PeakNits, lumaW), 1.0);
}
#endif // GLARE_STAGE_EXTRACT

// ----------------------------------------------------------------------------
// 2. CS_BloomDownsample
// ----------------------------------------------------------------------------
#ifdef GLARE_STAGE_DOWN
Texture2D<float4> tSrc : register(t0);
RWTexture2D<float4> uDst : register(u0);

[numthreads(8, 8, 1)]
void CS_BloomDownsample(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= DstWidth || tid.y >= DstHeight)
        return;

    float2 uv = (float2(tid.xy) + 0.5) / float2(DstWidth, DstHeight);
    float2 t = float2(1.0 / max((float)SrcWidth, 1.0), 1.0 / max((float)SrcHeight, 1.0));

    float3 a  = tSrc.SampleLevel(sLinear, uv + t * float2(-2.0, -2.0), 0).rgb;
    float3 b  = tSrc.SampleLevel(sLinear, uv + t * float2( 0.0, -2.0), 0).rgb;
    float3 c  = tSrc.SampleLevel(sLinear, uv + t * float2( 2.0, -2.0), 0).rgb;
    float3 d  = tSrc.SampleLevel(sLinear, uv + t * float2(-1.0, -1.0), 0).rgb;
    float3 e  = tSrc.SampleLevel(sLinear, uv + t * float2( 1.0, -1.0), 0).rgb;
    float3 f  = tSrc.SampleLevel(sLinear, uv + t * float2(-2.0,  0.0), 0).rgb;
    float3 g  = tSrc.SampleLevel(sLinear, uv, 0).rgb;
    float3 h0 = tSrc.SampleLevel(sLinear, uv + t * float2( 2.0,  0.0), 0).rgb;
    float3 i  = tSrc.SampleLevel(sLinear, uv + t * float2(-1.0,  1.0), 0).rgb;
    float3 j  = tSrc.SampleLevel(sLinear, uv + t * float2( 1.0,  1.0), 0).rgb;
    float3 k  = tSrc.SampleLevel(sLinear, uv + t * float2(-2.0,  2.0), 0).rgb;
    float3 l  = tSrc.SampleLevel(sLinear, uv + t * float2( 0.0,  2.0), 0).rgb;
    float3 m  = tSrc.SampleLevel(sLinear, uv + t * float2( 2.0,  2.0), 0).rgb;

    uDst[tid.xy] = float4(WuWa_CombineJimenez13Tap(a, b, c, d, e, f, g, h0, i, j, k, l, m), 1.0);
}
#endif // GLARE_STAGE_DOWN

// ----------------------------------------------------------------------------
// 3. CS_BloomUpsample
// ----------------------------------------------------------------------------
#ifdef GLARE_STAGE_UP
Texture2D<float4> tLow  : register(t0);
Texture2D<float4> tHigh : register(t1);
RWTexture2D<float4> uDst : register(u0);

[numthreads(8, 8, 1)]
void CS_BloomUpsample(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= DstWidth || tid.y >= DstHeight)
        return;

    float2 uv = (float2(tid.xy) + 0.5) / float2(DstWidth, DstHeight);
    float2 r = float2(1.0 / max((float)SrcWidth, 1.0), 1.0 / max((float)SrcHeight, 1.0)) * max(GlareScatterRadius, 0.25);

    float3 s00 = tLow.SampleLevel(sLinear, uv + float2(-r.x, -r.y), 0).rgb;
    float3 s10 = tLow.SampleLevel(sLinear, uv + float2( 0.0, -r.y), 0).rgb;
    float3 s20 = tLow.SampleLevel(sLinear, uv + float2( r.x, -r.y), 0).rgb;
    float3 s01 = tLow.SampleLevel(sLinear, uv + float2(-r.x,  0.0), 0).rgb;
    float3 s11 = tLow.SampleLevel(sLinear, uv, 0).rgb;
    float3 s21 = tLow.SampleLevel(sLinear, uv + float2( r.x,  0.0), 0).rgb;
    float3 s02 = tLow.SampleLevel(sLinear, uv + float2(-r.x,  r.y), 0).rgb;
    float3 s12 = tLow.SampleLevel(sLinear, uv + float2( 0.0,  r.y), 0).rgb;
    float3 s22 = tLow.SampleLevel(sLinear, uv + float2( r.x,  r.y), 0).rgb;

    float3 high = tHigh.Load(int3(tid.xy, 0)).rgb;

    float hw = 1.0;
    float uw = 1.0;
    WuWa_ComputeUpsampleWeights(UpsampleLevel, BaseWidth, GlareBlend, OcularPSFCurve, hw, uw);

    uDst[tid.xy] = float4(WuWa_CombineTent9Tap(s00, s10, s20, s01, s11, s21, s02, s12, s22, high, hw, uw), 1.0);
}
#endif // GLARE_STAGE_UP

// ----------------------------------------------------------------------------
// 4. CS_Composite / CS_CompositeInPlace (D3D12 Typed UAV Load/Store, 0 copy)
// ----------------------------------------------------------------------------
#if defined(GLARE_STAGE_COMP) || defined(GLARE_STAGE_COMP_INPLACE)
#ifdef GLARE_STAGE_COMP_INPLACE
Texture2D<float4> tBloom     : register(t0);
Texture2D<float4> tWideBloom : register(t1);
#else
Texture2D<float4> tSrc       : register(t0);
Texture2D<float4> tBloom     : register(t1);
Texture2D<float4> tWideBloom : register(t2);
#endif
RWTexture2D<float4> uOut     : register(u0);

[numthreads(8, 8, 1)]
#ifdef GLARE_STAGE_COMP_INPLACE
void CS_CompositeInPlace(uint3 tid : SV_DispatchThreadID)
#else
void CS_Composite(uint3 tid : SV_DispatchThreadID)
#endif
{
    if (tid.x >= DstWidth || tid.y >= DstHeight)
        return;

#ifdef GLARE_STAGE_COMP_INPLACE
    float4 raw = WuWa_ClampFP16Output(uOut[tid.xy]);
#else
    float4 raw = WuWa_ClampFP16Output(tSrc.Load(int3(tid.xy, 0)));
#endif
    if (ColorSpaceMode == 1 || ColorSpaceMode == 3)
        raw.rgb = saturate(raw.rgb);
    if (BloomIntensity <= 0.0001 && VFXEmissiveBleed <= 0.0001)
    {
#ifndef GLARE_STAGE_COMP_INPLACE
        uOut[tid.xy] = raw;
#endif
        return;
    }

    float2 uv = (float2(tid.xy) + 0.5) / float2(DstWidth, DstHeight);
    float3 rawBloom = float3(0.0, 0.0, 0.0);
    if (BloomIntensity > 0.0001)
        rawBloom = tBloom.SampleLevel(sLinear, uv, 0).rgb;
    float3 rawWide = float3(0.0, 0.0, 0.0);
    if (VFXEmissiveBleed > 0.001)
        rawWide = tWideBloom.SampleLevel(sLinear, uv, 0).rgb;

    uOut[tid.xy] = WuWa_ClampFP16Output(WuWa_CompositeGlareAndShoulder(
        raw, rawBloom, rawWide, ColorSpaceMode,
        PeakNits, PaperWhiteNits, UINits, SwapChainGamma,
        PeakShoulderStart, BloomIntensity, BloomSaturation, VFXEmissiveBleed));
}
#endif // GLARE_STAGE_COMP || GLARE_STAGE_COMP_INPLACE
