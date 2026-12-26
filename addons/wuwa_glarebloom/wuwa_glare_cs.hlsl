// ============================================================================
// wuwa_glare_cs.hlsl — Precompiled SM6.0 Compute Shaders for WuWa_GlareBloom
// B11 Candidate A: Pure Bit-Exact Compute Overhaul (0.000000 visual drift)
//   - 16x16 CS_BloomExtract with gated 18x18 groupshared halo & exact below-floor skip
//   - 16x16 CS_BloomDownsample & CS_BloomUpsample (CPU-precomputed PSF weights)
//   - 16x8  CS_CompositeInPlace with bloom-first zero-glow early-out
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
    float UpsampleHiWeight;
    float UpsampleUpWeight;
    float ExtractSkipRawThresh;
};

SamplerState sLinear : register(s0);

// ----------------------------------------------------------------------------
// 1. CS_BloomExtract (16x16 + gated 18x18 LDS halo + exact below-floor skip)
// ----------------------------------------------------------------------------
#ifdef GLARE_STAGE_EXTRACT
Texture2D<float4> tSrc : register(t0);
RWTexture2D<float4> uDst : register(u0);

groupshared float gs_QuadPeak[18][18];
groupshared uint  gs_AnyBright;

float3 LoadRawClamped(int2 px, int2 maxSrc)
{
    int2 c = clamp(px, int2(0, 0), maxSrc);
    return tSrc.Load(int3(c, 0)).rgb;
}

bool QuadBelowExactSkip(float3 r0, float3 r1, float3 r2, float3 r3)
{
    if (ExtractSkipRawThresh <= 0.0)
        return false;
    if (ColorSpaceMode == 1)
    {
        float mx = max(WuWa_PeakChannel(r0), max(WuWa_PeakChannel(r1), max(WuWa_PeakChannel(r2), WuWa_PeakChannel(r3))));
        return (mx <= ExtractSkipRawThresh);
    }
    if (ColorSpaceMode == 2)
    {
        if (WuWa_IsFinite3(r0) && WuWa_IsFinite3(r1) && WuWa_IsFinite3(r2) && WuWa_IsFinite3(r3))
        {
            float mx = max(WuWa_PeakChannel(r0), max(WuWa_PeakChannel(r1), max(WuWa_PeakChannel(r2), WuWa_PeakChannel(r3))));
            return (mx <= ExtractSkipRawThresh);
        }
    }
    return false;
}

float ComputeLinearQuadPeak(
    float3 c0, bool v0, float3 c1, bool v1,
    float3 c2, bool v2, float3 c3, bool v3)
{
    float3 linSum = float3(0.0, 0.0, 0.0);
    float vCnt = 0.0;
    if (v0) { linSum += c0; vCnt += 1.0; }
    if (v1) { linSum += c1; vCnt += 1.0; }
    if (v2) { linSum += c2; vCnt += 1.0; }
    if (v3) { linSum += c3; vCnt += 1.0; }
    float peakVal = 0.0;
    if (vCnt > 0.0)
        peakVal = WuWa_PeakChannel(linSum / vCnt);
    return peakVal;
}

float SampleNeighborQuadPeak(int2 basePx, int2 maxSrc)
{
    float3 r0 = LoadRawClamped(basePx + int2(0, 0), maxSrc);
    float3 r1 = LoadRawClamped(basePx + int2(1, 0), maxSrc);
    float3 r2 = LoadRawClamped(basePx + int2(0, 1), maxSrc);
    float3 r3 = LoadRawClamped(basePx + int2(1, 1), maxSrc);
    if (QuadBelowExactSkip(r0, r1, r2, r3))
        return 0.0;

    bool v0 = false, v1 = false, v2 = false, v3 = false;
    float3 c0 = WuWa_DecodeBloomSample(r0, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v0);
    float3 c1 = WuWa_DecodeBloomSample(r1, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v1);
    float3 c2 = WuWa_DecodeBloomSample(r2, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v2);
    float3 c3 = WuWa_DecodeBloomSample(r3, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v3);
    return ComputeLinearQuadPeak(c0, v0, c1, v1, c2, v2, c3, v3);
}

[numthreads(16, 16, 1)]
void CS_BloomExtract(uint3 tid : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID, uint3 gid : SV_GroupID)
{
    const uint lid = gtid.y * 16u + gtid.x;
    if (lid == 0u)
        gs_AnyBright = 0u;

    const bool inBounds = (tid.x < DstWidth && tid.y < DstHeight);
    const int2 maxSrc = int2(max(int(SrcWidth) - 1, 0), max(int(SrcHeight) - 1, 0));
    const int  maxDstX = max(int(DstWidth) - 1, 0);
    const int  maxDstY = max(int(DstHeight) - 1, 0);
    const float sceneThresh = max(BloomThresholdNits, 1.0);
    const float ffStrength = saturate(FireflySuppression);
    const float ffFloor = WuWa_FireflyFloorNits(ffStrength, sceneThresh, PaperWhiteNits);
    const float3 lumaW = WuWa_BloomLumaWeights(ColorSpaceMode);

    float3 nits = float3(0.0, 0.0, 0.0);
    float myQuadPeak = 0.0;
    bool skipQuad = false;
    bool needFirefly = false;

    if (inBounds)
    {
        int2 basePx = int2(tid.xy) * 2;
        float3 r0 = LoadRawClamped(basePx + int2(0, 0), maxSrc);
        float3 r1 = LoadRawClamped(basePx + int2(1, 0), maxSrc);
        float3 r2 = LoadRawClamped(basePx + int2(0, 1), maxSrc);
        float3 r3 = LoadRawClamped(basePx + int2(1, 1), maxSrc);

        skipQuad = QuadBelowExactSkip(r0, r1, r2, r3);
        if (!skipQuad)
        {
            bool v0 = false, v1 = false, v2 = false, v3 = false;
            float3 c0 = WuWa_DecodeBloomSample(r0, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v0);
            float3 c1 = WuWa_DecodeBloomSample(r1, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v1);
            float3 c2 = WuWa_DecodeBloomSample(r2, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v2);
            float3 c3 = WuWa_DecodeBloomSample(r3, ColorSpaceMode, PaperWhiteNits, UINits, SwapChainGamma, v3);

            nits = WuWa_KarisQuadAverage(c0, v0, c1, v1, c2, v2, c3, v3, lumaW, PaperWhiteNits);
            myQuadPeak = ComputeLinearQuadPeak(c0, v0, c1, v1, c2, v2, c3, v3);
            if (ffStrength > 0.001 && WuWa_PeakChannel(nits) > ffFloor)
                needFirefly = true;
        }
    }

    gs_QuadPeak[gtid.y + 1u][gtid.x + 1u] = myQuadPeak;
    if (WaveActiveAnyTrue(needFirefly) && WaveIsFirstLane())
        InterlockedOr(gs_AnyBright, 1u);
    GroupMemoryBarrierWithGroupSync();

    if (gs_AnyBright != 0u)
    {
        if (lid < 68u)
        {
            int hx = 0;
            int hy = 0;
            if (lid < 18u)
            {
                hx = int(lid);
                hy = 0;
            }
            else if (lid < 36u)
            {
                hx = int(lid - 18u);
                hy = 17;
            }
            else if (lid < 52u)
            {
                hx = 0;
                hy = int(lid - 36u) + 1;
            }
            else
            {
                hx = 17;
                hy = int(lid - 52u) + 1;
            }
            int2 grpOrigin = int2(gid.xy) * 16;
            int2 hDst = clamp(grpOrigin + int2(hx - 1, hy - 1), int2(0, 0), int2(maxDstX, maxDstY));
            gs_QuadPeak[hy][hx] = SampleNeighborQuadPeak(hDst * 2, maxSrc);
        }
        GroupMemoryBarrierWithGroupSync();

        if (needFirefly)
        {
            float max1 = 0.0;
            float max2 = 0.0;
            int2 grpOrigin = int2(gid.xy) * 16;
            int maxGx = min(17, maxDstX - grpOrigin.x + 1);
            int maxGy = min(17, maxDstY - grpOrigin.y + 1);
            int cx = int(gtid.x) + 1;
            int cy = int(gtid.y) + 1;

            [unroll]
            for (int dy = -1; dy <= 1; ++dy)
            {
                int gy = min(cy + dy, maxGy);
                [unroll]
                for (int dx = -1; dx <= 1; ++dx)
                {
                    if (dx == 0 && dy == 0)
                        continue;
                    int gx = min(cx + dx, maxGx);
                    WuWa_AccumulateTop2(gs_QuadPeak[gy][gx], max1, max2);
                }
            }
            nits = WuWa_ApplyFireflySuppression(nits, max2, ffStrength, sceneThresh, PaperWhiteNits);
        }
    }

    if (!inBounds)
        return;

    if (skipQuad)
    {
        uDst[tid.xy] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    uDst[tid.xy] = float4(WuWa_ExtractSoftKneeBloom(nits, sceneThresh, SoftKnee, PeakNits, lumaW, ColorSpaceMode), 1.0);
}
#endif // GLARE_STAGE_EXTRACT

// ----------------------------------------------------------------------------
// 2. CS_BloomDownsample (16x16)
// ----------------------------------------------------------------------------
#ifdef GLARE_STAGE_DOWN
Texture2D<float4> tSrc : register(t0);
RWTexture2D<float4> uDst : register(u0);

[numthreads(16, 16, 1)]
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
// 3. CS_BloomUpsample (16x16 + CPU-precomputed ocular PSF weights)
// ----------------------------------------------------------------------------
#ifdef GLARE_STAGE_UP
Texture2D<float4> tLow  : register(t0);
Texture2D<float4> tHigh : register(t1);
RWTexture2D<float4> uDst : register(u0);

[numthreads(16, 16, 1)]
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

    uDst[tid.xy] = float4(WuWa_CombineTent9Tap(s00, s10, s20, s01, s11, s21, s02, s12, s22, high,
                                               UpsampleHiWeight, UpsampleUpWeight), 1.0);
}
#endif // GLARE_STAGE_UP

// ----------------------------------------------------------------------------
// 4. CS_Composite / CS_CompositeInPlace (16x8, bloom-first zero-glow skip)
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

[numthreads(16, 8, 1)]
#ifdef GLARE_STAGE_COMP_INPLACE
void CS_CompositeInPlace(uint3 tid : SV_DispatchThreadID)
#else
void CS_Composite(uint3 tid : SV_DispatchThreadID)
#endif
{
    if (tid.x >= DstWidth || tid.y >= DstHeight)
        return;

    const float intensity = saturate(BloomIntensity);
    const float bleedStrength = saturate(VFXEmissiveBleed);

    if (intensity <= 0.0001 && bleedStrength <= 0.0001)
    {
#ifndef GLARE_STAGE_COMP_INPLACE
        float4 raw0 = WuWa_ClampFP16Output(tSrc.Load(int3(tid.xy, 0)));
        if (ColorSpaceMode == 1 || ColorSpaceMode == 3)
            raw0.rgb = saturate(raw0.rgb);
        uOut[tid.xy] = raw0;
#else
        if (ColorSpaceMode == 2 || ColorSpaceMode == 4)
        {
            float4 raw0 = uOut[tid.xy];
            if (!WuWa_IsCleanFP16Output(raw0))
                uOut[tid.xy] = WuWa_ClampFP16Output(raw0);
        }
#endif
        return;
    }

    float2 uv = (float2(tid.xy) + 0.5) / float2(DstWidth, DstHeight);
    float3 rawBloom = float3(0.0, 0.0, 0.0);
    if (intensity > 0.0001)
        rawBloom = tBloom.SampleLevel(sLinear, uv, 0).rgb;
    float3 rawWide = float3(0.0, 0.0, 0.0);
    if (bleedStrength > 0.001)
        rawWide = tWideBloom.SampleLevel(sLinear, uv, 0).rgb;

    const bool hasGlow =
        (intensity > 0.0001 && WuWa_PeakChannel(clamp(WuWa_SanitizeColor(rawBloom), float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits))) * intensity > 1e-5) ||
        (bleedStrength > 0.001 && WuWa_PeakChannel(clamp(WuWa_SanitizeColor(rawWide), float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits))) * bleedStrength > 1e-5);

#ifdef GLARE_STAGE_COMP_INPLACE
    if (!hasGlow)
    {
        // UNORM targets (HDR10 PQ / SDR) are guaranteed finite & [0,1]: skip both uOut read and write!
        if (ColorSpaceMode == 1 || ColorSpaceMode == 3)
            return;
        float4 rawChk = uOut[tid.xy];
        if (WuWa_IsCleanFP16Output(rawChk))
            return;
        uOut[tid.xy] = WuWa_ClampFP16Output(rawChk);
        return;
    }
    float4 raw = WuWa_ClampFP16Output(uOut[tid.xy]);
#else
    float4 raw = WuWa_ClampFP16Output(tSrc.Load(int3(tid.xy, 0)));
    if (!hasGlow)
    {
        if (ColorSpaceMode == 1 || ColorSpaceMode == 3)
            raw.rgb = saturate(raw.rgb);
        uOut[tid.xy] = raw;
        return;
    }
#endif

    if (ColorSpaceMode == 1 || ColorSpaceMode == 3)
        raw.rgb = saturate(raw.rgb);

    uOut[tid.xy] = WuWa_ClampFP16Output(WuWa_CompositeGlareAndShoulder(
        raw, rawBloom, rawWide, ColorSpaceMode,
        PeakNits, PaperWhiteNits, UINits, SwapChainGamma,
        PeakShoulderStart, BloomIntensity, BloomSaturation, VFXEmissiveBleed));
}
#endif // GLARE_STAGE_COMP || GLARE_STAGE_COMP_INPLACE
