// ============================================================================
// GlareBloom.fx — Standalone 5-Mip HDR Ocular Glare Bloom for ReShade 6.x
// GENERATED FILE — Do not edit directly; edit shader/src/GlareBloom.template.fx
// or addon/src/wuwa_glare_core.hlsli, then run addon\build.bat.
// Zero external #include dependencies (self-contained).
// Math/technical notes:
//   - 5-mip pyramid (1/2..1/32) using 4-tap Karis extract + 13-tap Jimenez
//     downsample + 9-tap tent upsample blended with Stiles-Holladay / CIE
//     ocular PSF 10 / (theta^2 + 0.25) and wide 1/16+1/32 emissive bounce spill.
//   - Supports HDR10 PQ (Rec.2020), scRGB (FP16 80-nit), SDR (sRGB), and
//     RenoDX Pre-UI (signed FP16 BT.709 intermediate scaled by UINits & Gamma).
//   - Non-destructive hyperbolic Peak Safety Shoulder in display primaries.
// Recommended load order: BEFORE EOTF_Boost_FO32U2P_F06_v3 (or before HUD if
// using ReShade Effect Shader Toggler in RenoDX Pre-UI mode).
// ============================================================================

#ifndef BUFFER_COLOR_SPACE
    #define BUFFER_COLOR_SPACE 1
#endif
#ifndef BUFFER_COLOR_BIT_DEPTH
    #define BUFFER_COLOR_BIT_DEPTH 8
#endif

// ============================================================================
// UI Uniforms (Plain-English Labels & Tooltips)
// ============================================================================

uniform int ColorSpaceMode <
    ui_category = "Display & HDR Setup";
    ui_label = "HDR Signal Format";
    ui_type = "combo";
    ui_items = "Automatic (Detect from ReShade)\0HDR10\0Windows Linear HDR\0Standard Display (SDR)\0Before Game HUD (Pre-UI Buffer)\0";
    ui_tooltip = "Automatic picks up your display mode from ReShade.\n"
                 "Choose 'HDR10' if this effect runs after the game HUD.\n"
                 "Choose 'Before Game HUD (Pre-UI Buffer)' only if you inject it before the HUD with Shader Toggler.";
> = 0;

uniform float PeakNits <
    ui_category = "Display & HDR Setup";
    ui_label = "Peak Brightness Limit (Nits)";
    ui_type = "slider";
    ui_min = 200.0; ui_max = 4000.0; ui_step = 10.0;
    ui_tooltip = "Your display or HDR tone-mapper peak brightness limit in nits (default: 1000).";
> = 1000.0;

uniform float PaperWhiteNits <
    ui_category = "Display & HDR Setup";
    ui_label = "Game Brightness / Paper White (Nits)";
    ui_type = "slider";
    ui_min = 80.0; ui_max = 1000.0; ui_step = 1.0;
    ui_tooltip = "Your diffuse HDR game brightness / paper white in nits (default: 203 nits, standard HDR reference white).";
> = 203.0;

uniform float BloomIntensity <
    ui_category = "Eye-Glare & Glow";
    ui_label = "Extra Glow Strength";
    ui_type = "slider";
    ui_min = 0.00; ui_max = 1.00; ui_step = 0.01;
    ui_tooltip = "How strong the added HDR glow appears around bright lights and emissive effects.";
> = 0.30;

uniform float BloomSaturation <
    ui_category = "Eye-Glare & Glow";
    ui_label = "Glow Color Richness";
    ui_type = "slider";
    ui_min = 0.00; ui_max = 2.00; ui_step = 0.01;
    ui_tooltip = "Controls how colorful the glow is. Lower values give a cleaner white glare; higher values give richer neon color.";
> = 1.00;

uniform float GlareBlend <
    ui_category = "Eye-Glare & Glow";
    ui_label = "Tight Halo vs. Wide Glow";
    ui_type = "slider";
    ui_min = 0.00; ui_max = 1.00; ui_step = 0.01;
    ui_tooltip = "0.00 keeps glow tight around bright lights; 1.00 spreads a wider, softer atmospheric haze.";
> = 0.60;

uniform float GlareScatterRadius <
    ui_category = "Eye-Glare & Glow";
    ui_label = "Glow Spread Width";
    ui_type = "slider";
    ui_min = 0.50; ui_max = 3.00; ui_step = 0.05;
    ui_tooltip = "Adjusts how far out the glow halo reaches across the screen.";
> = 1.25;

uniform float VFXEmissiveBleed <
    ui_category = "Eye-Glare & Glow";
    ui_label = "Combat & Neon Color Spill";
    ui_type = "slider";
    ui_min = 0.00; ui_max = 1.00; ui_step = 0.01;
    ui_tooltip = "Lets glowing skills, attacks, and neon lights cast subtle soft colored light onto nearby surfaces without raising pure blacks.\n"
                 "0.00 = Off, 0.15 = Subtle glow spill.";
> = 0.15;

uniform bool AutoScaleThreshold <
    ui_category = "Advanced Glow Controls";
    ui_category_closed = true;
    ui_label = "Match Glow Cutoff to Game Brightness (85%)";
    ui_tooltip = "Automatically sets the minimum brightness needed to glow to 85% of your Game Brightness.";
> = true;

uniform float ManualThresholdNits <
    ui_category = "Advanced Glow Controls";
    ui_category_closed = true;
    ui_label = "Glow Brightness Cutoff (Nits)";
    ui_type = "slider";
    ui_min = 50.0; ui_max = 2000.0; ui_step = 5.0;
    ui_tooltip = "Minimum brightness (in nits) a pixel needs before it starts glowing when Match Glow Cutoff is turned off.";
> = 173.0;

uniform float SoftKnee <
    ui_category = "Advanced Glow Controls";
    ui_category_closed = true;
    ui_label = "Glow Fade-In Smoothness";
    ui_type = "slider";
    ui_min = 0.00; ui_max = 1.00; ui_step = 0.01;
    ui_tooltip = "Softens the transition where pixels begin to glow so bright edges stay smooth.";
> = 0.50;

uniform float OcularPSFCurve <
    ui_category = "Advanced Glow Controls";
    ui_category_closed = true;
    ui_label = "Natural Eye-Glare Falloff";
    ui_type = "slider";
    ui_min = 0.00; ui_max = 1.00; ui_step = 0.01;
    ui_tooltip = "0.00 uses a classic uniform bloom fade; 1.00 shapes the glow falloff to mimic how the human eye scatters bright light.";
> = 0.75;

uniform float FireflySuppression <
    ui_category = "Advanced Glow Controls";
    ui_category_closed = true;
    ui_label = "Ray-Tracing Sparkle Filter";
    ui_type = "slider";
    ui_min = 0.00; ui_max = 1.00; ui_step = 0.01;
    ui_tooltip = "Tames single-pixel ray-tracing sparkles so they do not flash in the glow while keeping stars and tiny lights intact.\n"
                 "0.00 = Off, 0.65 = Recommended.";
> = 0.65;

uniform float PeakShoulderStart <
    ui_category = "Advanced Glow Controls";
    ui_category_closed = true;
    ui_label = "Highlight Clipping Protection";
    ui_type = "slider";
    ui_min = 0.70; ui_max = 1.00; ui_step = 0.01;
    ui_tooltip = "Gently softens added glow near your Peak Brightness so bright lights do not blow out.\n"
                 "Leaves original bright highlights untouched. Set to 1.00 to turn off.";
> = 0.92;

uniform bool ProtectUIFromBloom <
    ui_category = "Advanced Signal & HUD Options";
    ui_category_closed = true;
    ui_label = "Protect Screen-Edge HUD from Glow";
    ui_tooltip = "Reduces glow on bright HUD icons near screen edges when running after the game HUD. Automatically skipped in Before Game HUD mode.";
> = true;

uniform float UINits <
    ui_category = "Advanced Signal & HUD Options";
    ui_category_closed = true;
    ui_label = "Pre-UI Calibration Scale (Nits)";
    ui_type = "slider";
    ui_min = 48.0; ui_max = 1000.0; ui_step = 1.0;
    ui_tooltip = "Calibration reference only (does NOT change your HUD brightness).\n"
                 "Used to decode Before Game HUD buffers and tune screen-edge HUD glow protection (default: 203 nits).";
> = 203.0;

uniform int PreUIGamma <
    ui_category = "Advanced Signal & HUD Options";
    ui_category_closed = true;
    ui_label = "Before-HUD Brightness Curve";
    ui_type = "combo";
    ui_items = "sRGB\0Gamma 2.2 (Standard)\0Gamma 2.4\0";
    ui_tooltip = "Gamma curve used to decode the Before Game HUD buffer when HDR Signal Format is set to Before Game HUD.";
> = 1;

// ============================================================================
// Shared Glare Math Core (Spliced at Build Time — Zero #include)
// ============================================================================
// @@WUWA_GLARE_SHARED_CORE_BEGIN@@
// @@WUWA_GLARE_SHARED_CORE_END@@

// ============================================================================
// Textures & Samplers
// ============================================================================

texture2D texBackBuffer : COLOR;
sampler sBackBuffer
{
    Texture = texBackBuffer;
    MagFilter = POINT; MinFilter = POINT; MipFilter = POINT;
    AddressU = CLAMP; AddressV = CLAMP;
};

texture2D texBloomDown0 { Width = WUWA_MIP_DIM(BUFFER_WIDTH, 2);  Height = WUWA_MIP_DIM(BUFFER_HEIGHT, 2);  Format = RGBA16F; };
texture2D texBloomDown1 { Width = WUWA_MIP_DIM(BUFFER_WIDTH, 4);  Height = WUWA_MIP_DIM(BUFFER_HEIGHT, 4);  Format = RGBA16F; };
texture2D texBloomDown2 { Width = WUWA_MIP_DIM(BUFFER_WIDTH, 8);  Height = WUWA_MIP_DIM(BUFFER_HEIGHT, 8);  Format = RGBA16F; };
texture2D texBloomDown3 { Width = WUWA_MIP_DIM(BUFFER_WIDTH, 16); Height = WUWA_MIP_DIM(BUFFER_HEIGHT, 16); Format = RGBA16F; };
texture2D texBloomDown4 { Width = WUWA_MIP_DIM(BUFFER_WIDTH, 32); Height = WUWA_MIP_DIM(BUFFER_HEIGHT, 32); Format = RGBA16F; };

texture2D texBloomUp3   { Width = WUWA_MIP_DIM(BUFFER_WIDTH, 16); Height = WUWA_MIP_DIM(BUFFER_HEIGHT, 16); Format = RGBA16F; };
texture2D texBloomUp2   { Width = WUWA_MIP_DIM(BUFFER_WIDTH, 8);  Height = WUWA_MIP_DIM(BUFFER_HEIGHT, 8);  Format = RGBA16F; };
texture2D texBloomUp1   { Width = WUWA_MIP_DIM(BUFFER_WIDTH, 4);  Height = WUWA_MIP_DIM(BUFFER_HEIGHT, 4);  Format = RGBA16F; };
texture2D texBloomUp0   { Width = WUWA_MIP_DIM(BUFFER_WIDTH, 2);  Height = WUWA_MIP_DIM(BUFFER_HEIGHT, 2);  Format = RGBA16F; };

sampler sDown0 { Texture = texBloomDown0; MagFilter = LINEAR; MinFilter = LINEAR; MipFilter = LINEAR; AddressU = CLAMP; AddressV = CLAMP; };
sampler sDown1 { Texture = texBloomDown1; MagFilter = LINEAR; MinFilter = LINEAR; MipFilter = LINEAR; AddressU = CLAMP; AddressV = CLAMP; };
sampler sDown2 { Texture = texBloomDown2; MagFilter = LINEAR; MinFilter = LINEAR; MipFilter = LINEAR; AddressU = CLAMP; AddressV = CLAMP; };
sampler sDown3 { Texture = texBloomDown3; MagFilter = LINEAR; MinFilter = LINEAR; MipFilter = LINEAR; AddressU = CLAMP; AddressV = CLAMP; };
sampler sDown4 { Texture = texBloomDown4; MagFilter = LINEAR; MinFilter = LINEAR; MipFilter = LINEAR; AddressU = CLAMP; AddressV = CLAMP; };

sampler sUp3   { Texture = texBloomUp3;   MagFilter = LINEAR; MinFilter = LINEAR; MipFilter = LINEAR; AddressU = CLAMP; AddressV = CLAMP; };
sampler sUp2   { Texture = texBloomUp2;   MagFilter = LINEAR; MinFilter = LINEAR; MipFilter = LINEAR; AddressU = CLAMP; AddressV = CLAMP; };
sampler sUp1   { Texture = texBloomUp1;   MagFilter = LINEAR; MinFilter = LINEAR; MipFilter = LINEAR; AddressU = CLAMP; AddressV = CLAMP; };
sampler sUp0   { Texture = texBloomUp0;   MagFilter = LINEAR; MinFilter = LINEAR; MipFilter = LINEAR; AddressU = CLAMP; AddressV = CLAMP; };

int ResolvedColorSpace()
{
    int cs = 3; // SDR sRGB
    if (ColorSpaceMode != 0)
    {
        cs = ColorSpaceMode; // 1 = HDR10 PQ, 2 = scRGB, 3 = SDR, 4 = RenoDX Pre-UI
    }
    else
    {
#if BUFFER_COLOR_SPACE == 3
        cs = 1; // HDR10 PQ
#elif BUFFER_COLOR_SPACE == 2
        cs = 2; // scRGB
#elif BUFFER_COLOR_SPACE == 0
        // Some RenoDX + Frame Generation hooks report BUFFER_COLOR_SPACE == 0 (unknown)
        // even on 10-bit PQ or 16-bit scRGB HDR swapchains; infer from backbuffer bit depth.
    #if BUFFER_COLOR_BIT_DEPTH == 16
        cs = 2; // scRGB
    #elif BUFFER_COLOR_BIT_DEPTH == 10
        cs = 1; // HDR10 PQ
    #else
        cs = 3; // SDR sRGB
    #endif
#else
        cs = 3; // SDR sRGB
#endif
    }
    return cs;
}

void VS_PostProcess(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2(0.0, 0.0);
    position = float4(0.0, 0.0, 0.0, 1.0);
    texcoord.x = (id == 2) ? 2.0 : 0.0;
    texcoord.y = (id == 1) ? 2.0 : 0.0;
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float SampleNeighborQuadPeakFX(float2 basePx, float2 texel, int cs)
{
    bool v0 = false;
    bool v1 = false;
    bool v2 = false;
    bool v3 = false;
    float3 c0 = WuWa_DecodeBloomSample(tex2Dlod(sBackBuffer, float4((basePx + float2(0.5, 0.5)) * texel, 0.0, 0.0)).rgb, cs, PaperWhiteNits, UINits, PreUIGamma, v0);
    float3 c1 = WuWa_DecodeBloomSample(tex2Dlod(sBackBuffer, float4((basePx + float2(1.5, 0.5)) * texel, 0.0, 0.0)).rgb, cs, PaperWhiteNits, UINits, PreUIGamma, v1);
    float3 c2 = WuWa_DecodeBloomSample(tex2Dlod(sBackBuffer, float4((basePx + float2(0.5, 1.5)) * texel, 0.0, 0.0)).rgb, cs, PaperWhiteNits, UINits, PreUIGamma, v2);
    float3 c3 = WuWa_DecodeBloomSample(tex2Dlod(sBackBuffer, float4((basePx + float2(1.5, 1.5)) * texel, 0.0, 0.0)).rgb, cs, PaperWhiteNits, UINits, PreUIGamma, v3);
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

#define WUWA_JIMENEZ_DOWN(sSrc, uv, t) \
    WuWa_CombineJimenez13Tap( \
        tex2Dlod(sSrc, float4((uv) + (t) * float2(-2.0, -2.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2( 0.0, -2.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2( 2.0, -2.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2(-1.0, -1.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2( 1.0, -1.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2(-2.0,  0.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv),                             0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2( 2.0,  0.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2(-1.0,  1.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2( 1.0,  1.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2(-2.0,  2.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2( 0.0,  2.0), 0.0, 0.0)).rgb, \
        tex2Dlod(sSrc, float4((uv) + (t) * float2( 2.0,  2.0), 0.0, 0.0)).rgb)

#define WUWA_TENT_UP(sLow, sHigh, uv, invLowSize, level, outColor) \
    { \
        float2 _r = (invLowSize) * max(GlareScatterRadius, 0.25); \
        float _hw = 1.0; \
        float _uw = 1.0; \
        WuWa_ComputeUpsampleWeights((level), BUFFER_WIDTH, GlareBlend, OcularPSFCurve, _hw, _uw); \
        (outColor) = WuWa_CombineTent9Tap( \
            tex2Dlod(sLow, float4((uv) + float2(-_r.x, -_r.y), 0.0, 0.0)).rgb, \
            tex2Dlod(sLow, float4((uv) + float2(  0.0, -_r.y), 0.0, 0.0)).rgb, \
            tex2Dlod(sLow, float4((uv) + float2( _r.x, -_r.y), 0.0, 0.0)).rgb, \
            tex2Dlod(sLow, float4((uv) + float2(-_r.x,   0.0), 0.0, 0.0)).rgb, \
            tex2Dlod(sLow, float4((uv),                        0.0, 0.0)).rgb, \
            tex2Dlod(sLow, float4((uv) + float2( _r.x,   0.0), 0.0, 0.0)).rgb, \
            tex2Dlod(sLow, float4((uv) + float2(-_r.x,  _r.y), 0.0, 0.0)).rgb, \
            tex2Dlod(sLow, float4((uv) + float2(  0.0,  _r.y), 0.0, 0.0)).rgb, \
            tex2Dlod(sLow, float4((uv) + float2( _r.x,  _r.y), 0.0, 0.0)).rgb, \
            tex2Dlod(sHigh, float4((uv), 0.0, 0.0)).rgb, _hw, _uw); \
    }

float4 PS_BloomExtract(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    float4 outColor = float4(0.0, 0.0, 0.0, 1.0);
    if (BloomIntensity > 0.0001 || VFXEmissiveBleed > 0.0001)
    {
        int cs = ResolvedColorSpace();
        float2 texel = float2(1.0 / BUFFER_WIDTH, 1.0 / BUFFER_HEIGHT);
        float3 lumaW = WuWa_BloomLumaWeights(cs);

        // Point-sample exact 2x2 source texels and decode BEFORE averaging so non-linear
        // HDR10 PQ / SDR / Pre-UI contours match linear scRGB identically (including odd widths).
        float2 basePx = floor(pos.xy) * 2.0;
        bool v0 = false;
        bool v1 = false;
        bool v2 = false;
        bool v3 = false;
        float3 c0 = WuWa_DecodeBloomSample(tex2Dlod(sBackBuffer, float4((basePx + float2(0.5, 0.5)) * texel, 0.0, 0.0)).rgb, cs, PaperWhiteNits, UINits, PreUIGamma, v0);
        float3 c1 = WuWa_DecodeBloomSample(tex2Dlod(sBackBuffer, float4((basePx + float2(1.5, 0.5)) * texel, 0.0, 0.0)).rgb, cs, PaperWhiteNits, UINits, PreUIGamma, v1);
        float3 c2 = WuWa_DecodeBloomSample(tex2Dlod(sBackBuffer, float4((basePx + float2(0.5, 1.5)) * texel, 0.0, 0.0)).rgb, cs, PaperWhiteNits, UINits, PreUIGamma, v2);
        float3 c3 = WuWa_DecodeBloomSample(tex2Dlod(sBackBuffer, float4((basePx + float2(1.5, 1.5)) * texel, 0.0, 0.0)).rgb, cs, PaperWhiteNits, UINits, PreUIGamma, v3);

        float3 nits = WuWa_KarisQuadAverage(c0, v0, c1, v1, c2, v2, c3, v3, lumaW, PaperWhiteNits);
        float sceneThresh = AutoScaleThreshold ? max(PaperWhiteNits * 0.85, 1.0) : max(ManualThresholdNits, 1.0);
        float thresh = sceneThresh;

        float ffStrength = saturate(FireflySuppression);
        if (ffStrength > 0.001)
        {
            float brCenter = WuWa_PeakChannel(nits);
            float ffFloor = WuWa_FireflyFloorNits(ffStrength, sceneThresh, PaperWhiteNits);
            if (brCenter > ffFloor)
            {
                float max1 = 0.0;
                float max2 = 0.0;
                WuWa_AccumulateTop2(SampleNeighborQuadPeakFX(basePx + float2(-2.0, -2.0), texel, cs), max1, max2);
                WuWa_AccumulateTop2(SampleNeighborQuadPeakFX(basePx + float2( 0.0, -2.0), texel, cs), max1, max2);
                WuWa_AccumulateTop2(SampleNeighborQuadPeakFX(basePx + float2( 2.0, -2.0), texel, cs), max1, max2);
                WuWa_AccumulateTop2(SampleNeighborQuadPeakFX(basePx + float2(-2.0,  0.0), texel, cs), max1, max2);
                WuWa_AccumulateTop2(SampleNeighborQuadPeakFX(basePx + float2( 2.0,  0.0), texel, cs), max1, max2);
                WuWa_AccumulateTop2(SampleNeighborQuadPeakFX(basePx + float2(-2.0,  2.0), texel, cs), max1, max2);
                WuWa_AccumulateTop2(SampleNeighborQuadPeakFX(basePx + float2( 0.0,  2.0), texel, cs), max1, max2);
                WuWa_AccumulateTop2(SampleNeighborQuadPeakFX(basePx + float2( 2.0,  2.0), texel, cs), max1, max2);

                nits = WuWa_ApplyFireflySuppression(nits, max2, ffStrength, sceneThresh, PaperWhiteNits);
            }
        }

        if (ProtectUIFromBloom && cs != 4)
            thresh = WuWa_ApplyOuterHudThreshold(uv, thresh, SoftKnee, UINits);

        outColor = float4(WuWa_ExtractSoftKneeBloom(nits, thresh, SoftKnee, PeakNits, lumaW, cs), 1.0);
    }
    return outColor;
}

float4 PS_Down1(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return float4(WUWA_JIMENEZ_DOWN(sDown0, uv, float2(1.0 / WUWA_MIP_DIM(BUFFER_WIDTH, 2), 1.0 / WUWA_MIP_DIM(BUFFER_HEIGHT, 2))), 1.0);
}

float4 PS_Down2(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return float4(WUWA_JIMENEZ_DOWN(sDown1, uv, float2(1.0 / WUWA_MIP_DIM(BUFFER_WIDTH, 4), 1.0 / WUWA_MIP_DIM(BUFFER_HEIGHT, 4))), 1.0);
}

float4 PS_Down3(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return float4(WUWA_JIMENEZ_DOWN(sDown2, uv, float2(1.0 / WUWA_MIP_DIM(BUFFER_WIDTH, 8), 1.0 / WUWA_MIP_DIM(BUFFER_HEIGHT, 8))), 1.0);
}

float4 PS_Down4(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return float4(WUWA_JIMENEZ_DOWN(sDown3, uv, float2(1.0 / WUWA_MIP_DIM(BUFFER_WIDTH, 16), 1.0 / WUWA_MIP_DIM(BUFFER_HEIGHT, 16))), 1.0);
}

float4 PS_Up3(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    float3 c = float3(0.0, 0.0, 0.0);
    WUWA_TENT_UP(sDown4, sDown3, uv, float2(1.0 / WUWA_MIP_DIM(BUFFER_WIDTH, 32), 1.0 / WUWA_MIP_DIM(BUFFER_HEIGHT, 32)), 3, c);
    return float4(c, 1.0);
}

float4 PS_Up2(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    float3 c = float3(0.0, 0.0, 0.0);
    WUWA_TENT_UP(sUp3, sDown2, uv, float2(1.0 / WUWA_MIP_DIM(BUFFER_WIDTH, 16), 1.0 / WUWA_MIP_DIM(BUFFER_HEIGHT, 16)), 2, c);
    return float4(c, 1.0);
}

float4 PS_Up1(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    float3 c = float3(0.0, 0.0, 0.0);
    WUWA_TENT_UP(sUp2, sDown1, uv, float2(1.0 / WUWA_MIP_DIM(BUFFER_WIDTH, 8), 1.0 / WUWA_MIP_DIM(BUFFER_HEIGHT, 8)), 1, c);
    return float4(c, 1.0);
}

float4 PS_Up0(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    float3 c = float3(0.0, 0.0, 0.0);
    WUWA_TENT_UP(sUp1, sDown0, uv, float2(1.0 / WUWA_MIP_DIM(BUFFER_WIDTH, 4), 1.0 / WUWA_MIP_DIM(BUFFER_HEIGHT, 4)), 0, c);
    return float4(c, 1.0);
}

float4 PS_Composite(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    int cs = ResolvedColorSpace();
    float4 raw = WuWa_ClampFP16Output(tex2Dlod(sBackBuffer, float4(uv, 0.0, 0.0)));
    if (cs == 1 || cs == 3)
        raw.rgb = saturate(raw.rgb);
    float4 outColor = raw;
    if (BloomIntensity > 0.0001 || VFXEmissiveBleed > 0.0001)
    {
        float3 rawBloom = float3(0.0, 0.0, 0.0);
        if (BloomIntensity > 0.0001)
            rawBloom = tex2Dlod(sUp0, float4(uv, 0.0, 0.0)).rgb;
        float3 rawWide = float3(0.0, 0.0, 0.0);
        if (VFXEmissiveBleed > 0.001)
            rawWide = tex2Dlod(sUp3, float4(uv, 0.0, 0.0)).rgb;

        outColor = WuWa_ClampFP16Output(WuWa_CompositeGlareAndShoulder(
            raw, rawBloom, rawWide, cs,
            PeakNits, PaperWhiteNits, UINits, PreUIGamma,
            PeakShoulderStart, BloomIntensity, BloomSaturation, VFXEmissiveBleed));
    }
    return outColor;
}

// ============================================================================
// Technique
// ============================================================================

technique GlareBloom <
    ui_label = "HDR Ocular Glare Bloom (.fx)";
    ui_tooltip = "Game-agnostic 5-mip HDR ocular glare bloom (HDR10, scRGB, SDR, or optional Pre-UI via Shader Toggler).\nPlace BEFORE EOTF_Boost_FO32U2P_F06_v3 in your ReShade load order.";
>
{
    pass BloomExtract { VertexShader = VS_PostProcess; PixelShader = PS_BloomExtract; RenderTarget = texBloomDown0; }
    pass Down1        { VertexShader = VS_PostProcess; PixelShader = PS_Down1;        RenderTarget = texBloomDown1; }
    pass Down2        { VertexShader = VS_PostProcess; PixelShader = PS_Down2;        RenderTarget = texBloomDown2; }
    pass Down3        { VertexShader = VS_PostProcess; PixelShader = PS_Down3;        RenderTarget = texBloomDown3; }
    pass Down4        { VertexShader = VS_PostProcess; PixelShader = PS_Down4;        RenderTarget = texBloomDown4; }
    pass Up3          { VertexShader = VS_PostProcess; PixelShader = PS_Up3;          RenderTarget = texBloomUp3;   }
    pass Up2          { VertexShader = VS_PostProcess; PixelShader = PS_Up2;          RenderTarget = texBloomUp2;   }
    pass Up1          { VertexShader = VS_PostProcess; PixelShader = PS_Up1;          RenderTarget = texBloomUp1;   }
    pass Up0          { VertexShader = VS_PostProcess; PixelShader = PS_Up0;          RenderTarget = texBloomUp0;   }
    pass Composite    { VertexShader = VS_PostProcess; PixelShader = PS_Composite; }
}
