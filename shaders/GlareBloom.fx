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
// ============================================================================
// wuwa_glare_core.hlsli — Canonical 5-Mip HDR Ocular Glare Math Core
// Single source of truth shared between:
//   - shader/WuWa_GlareBloom.fx  (spliced at build time, zero #include)
//   - addon/src/wuwa_glare_cs.hlsl (DX12 cs_6_0 signed DXIL compute shaders)
// Strict FXC SM5.0 (/WX) & DXC SM6.0 HLSL 2021 (-WX) compliance:
//   - Zero vector ternaries, unsigned IEEE-754 bit checks, zero PII.
// ============================================================================

#define WUWA_MIP_DIM(dim, div) (((dim) + (div) - 1) / (div))

static const float3 kWuWaLumaRec2020 = float3(0.2627002120, 0.6779980715, 0.0593017165);
static const float3 kWuWaLumaRec709  = float3(0.2126390059, 0.7151686788, 0.0721923154);
static const float  kWuWaMaxSafeBloomNits = 60000.0; // Safely below FP16 max (65504)
static const float  kWuWaMinSafeFP16 = -16.0;
static const float  kWuWaMaxSafeFP16 = 65504.0;

float WuWa_PeakChannel(float3 c)
{
    return max(c.r, max(c.g, c.b));
}

bool WuWa_IsFinite1(float x)
{
    return (asuint(x) & 0x7F800000u) != 0x7F800000u;
}

bool WuWa_IsFinite3(float3 c)
{
    return WuWa_IsFinite1(c.r) && WuWa_IsFinite1(c.g) && WuWa_IsFinite1(c.b);
}

// Per-channel IEEE-754 non-finite sanitizer & FP16 range clamp:
//   - NaN (exp == 0xFF, mantissa != 0) -> 0.0
//   - +Inf (exp == 0xFF, mantissa == 0, sign == 0) -> maxVal
//   - -Inf (exp == 0xFF, mantissa == 0, sign == 1) -> minVal
float WuWa_SanitizeClamped1(float x, float minVal, float maxVal)
{
    uint bits = asuint(x);
    float res = 0.0;
    if ((bits & 0x7F800000u) == 0x7F800000u)
    {
        if ((bits & 0x007FFFFFu) == 0u)
            res = ((bits & 0x80000000u) != 0u) ? minVal : maxVal;
    }
    else
    {
        res = clamp(asfloat(bits), minVal, maxVal);
    }
    return res;
}

float WuWa_SanitizeAlpha1(float a)
{
    uint bits = asuint(a);
    float res = 1.0;
    if ((bits & 0x7F800000u) == 0x7F800000u)
    {
        if ((bits & 0x007FFFFFu) == 0u)
            res = ((bits & 0x80000000u) != 0u) ? 0.0 : 1.0;
    }
    else
    {
        res = clamp(asfloat(bits), kWuWaMinSafeFP16, kWuWaMaxSafeFP16);
    }
    return res;
}

float3 WuWa_SanitizeColor(float3 c)
{
    return float3(
        WuWa_SanitizeClamped1(c.r, -kWuWaMaxSafeFP16, kWuWaMaxSafeFP16),
        WuWa_SanitizeClamped1(c.g, -kWuWaMaxSafeFP16, kWuWaMaxSafeFP16),
        WuWa_SanitizeClamped1(c.b, -kWuWaMaxSafeFP16, kWuWaMaxSafeFP16)
    );
}

bool WuWa_IsCleanFP16Output(float4 rgba)
{
    return WuWa_IsFinite3(rgba.rgb) && WuWa_IsFinite1(rgba.a) &&
           rgba.r >= kWuWaMinSafeFP16 && rgba.r <= kWuWaMaxSafeFP16 &&
           rgba.g >= kWuWaMinSafeFP16 && rgba.g <= kWuWaMaxSafeFP16 &&
           rgba.b >= kWuWaMinSafeFP16 && rgba.b <= kWuWaMaxSafeFP16 &&
           rgba.a >= kWuWaMinSafeFP16 && rgba.a <= kWuWaMaxSafeFP16;
}

float4 WuWa_ClampFP16Output(float4 rgba)
{
    return float4(
        WuWa_SanitizeClamped1(rgba.r, kWuWaMinSafeFP16, kWuWaMaxSafeFP16),
        WuWa_SanitizeClamped1(rgba.g, kWuWaMinSafeFP16, kWuWaMaxSafeFP16),
        WuWa_SanitizeClamped1(rgba.b, kWuWaMinSafeFP16, kWuWaMaxSafeFP16),
        WuWa_SanitizeAlpha1(rgba.a)
    );
}

void WuWa_AccumulateTop2(float v, inout float max1, inout float max2)
{
    if (v > max1)
    {
        max2 = max1;
        max1 = v;
    }
    else
    {
        max2 = max(max2, v);
    }
}

// Color space IDs:
// 1 = HDR10 PQ (Rec.2020)
// 2 = Windows Linear HDR scRGB (signed BT.709, 1.0 = 80 nits)
// 3 = SDR (sRGB BT.709)
// 4 = RenoDX Pre-UI (signed BT.709 intermediate scaled by UINits + PreUIGamma)
bool WuWa_IsSignedWideGamutBT709(int cs)
{
    return (cs == 2 || cs == 4);
}

float3 WuWa_SceneLumaWeights(int cs)
{
    float3 res = kWuWaLumaRec709;
    if (cs == 1)
        res = kWuWaLumaRec2020;
    return res;
}

float3 WuWa_BloomLumaWeights(int cs)
{
    float3 res = kWuWaLumaRec2020;
    if (cs == 3)
        res = kWuWaLumaRec709;
    return res;
}

// Exact CIE 1931 D65 ITU-R BT.709 <-> BT.2020 linear primaries matrices (row sums = 1.0000000)
float3 WuWa_BT709ToBT2020(float3 c)
{
    return float3(
        0.62740390 * c.r + 0.32928304 * c.g + 0.04331306 * c.b,
        0.06909729 * c.r + 0.91954040 * c.g + 0.01136231 * c.b,
        0.01639144 * c.r + 0.08801331 * c.g + 0.89559525 * c.b);
}

float3 WuWa_BT2020ToBT709(float3 c)
{
    return float3(
         1.66049100 * c.r - 0.58764114 * c.g - 0.07284986 * c.b,
        -0.12455047 * c.r + 1.13289990 * c.g - 0.00834943 * c.b,
        -0.01815076 * c.r - 0.10057891 * c.g + 1.11872967 * c.b);
}

float WuWa_SafeSignedPow1(float v, float expVal)
{
    float res = 0.0;
    float av = abs(v);
    if (av > 1e-12)
    {
        float p = pow(av, expVal);
        res = (v < 0.0) ? -p : p;
    }
    return res;
}

float3 WuWa_SafeSignedPow(float3 v, float expVal)
{
    return float3(
        WuWa_SafeSignedPow1(v.r, expVal),
        WuWa_SafeSignedPow1(v.g, expVal),
        WuWa_SafeSignedPow1(v.b, expVal));
}

float WuWa_SRGBDecodeSafe1(float c)
{
    float ac = abs(c);
    float lin = (ac <= 0.04045) ? (ac / 12.92) : pow((ac + 0.055) / 1.055, 2.4);
    return (c < 0.0) ? -lin : lin;
}

float3 WuWa_SRGBDecodeSafe(float3 c)
{
    return float3(
        WuWa_SRGBDecodeSafe1(c.r),
        WuWa_SRGBDecodeSafe1(c.g),
        WuWa_SRGBDecodeSafe1(c.b));
}

float WuWa_SRGBEncodeSafe1(float c)
{
    float ac = abs(c);
    float enc = (ac <= 0.0031308) ? (ac * 12.92) : (1.055 * pow(max(ac, 1e-7), 1.0 / 2.4) - 0.055);
    return (c < 0.0) ? -enc : enc;
}

float3 WuWa_SRGBEncodeSafe(float3 c)
{
    return float3(
        WuWa_SRGBEncodeSafe1(c.r),
        WuWa_SRGBEncodeSafe1(c.g),
        WuWa_SRGBEncodeSafe1(c.b));
}

// ST.2084 PQ EOTF -> linear nits (0..10000)
float3 WuWa_PQToNits(float3 pq)
{
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 32.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 128.0;
    const float c3 = 2392.0 / 128.0;
    float3 p = pow(saturate(pq), 1.0 / m2);
    float3 num = max(p - c1, float3(0.0, 0.0, 0.0));
    float3 den = max(c2 - c3 * p, float3(1e-6, 1e-6, 1e-6));
    return pow(num / den, 1.0 / m1) * 10000.0;
}

// Linear nits (0..10000) -> ST.2084 PQ
float3 WuWa_NitsToPQ(float3 nits)
{
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 32.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 128.0;
    const float c3 = 2392.0 / 128.0;
    float3 y = pow(saturate(nits / 10000.0), m1);
    return pow((c1 + c2 * y) / (1.0 + c3 * y), m2);
}

float WuWa_SRGBToLinear1(float c)
{
    float ac = saturate(c);
    return (ac <= 0.04045) ? (ac / 12.92) : pow((ac + 0.055) / 1.055, 2.4);
}

float3 WuWa_SRGBToLinear(float3 c)
{
    return float3(
        WuWa_SRGBToLinear1(c.r),
        WuWa_SRGBToLinear1(c.g),
        WuWa_SRGBToLinear1(c.b));
}

float WuWa_LinearToSRGB1(float c)
{
    float ac = saturate(c);
    return (ac <= 0.0031308) ? (ac * 12.92) : (1.055 * pow(max(ac, 1e-7), 1.0 / 2.4) - 0.055);
}

float3 WuWa_LinearToSRGB(float3 c)
{
    return float3(
        WuWa_LinearToSRGB1(c.r),
        WuWa_LinearToSRGB1(c.g),
        WuWa_LinearToSRGB1(c.b));
}

float3 WuWa_DecodeToNits(float3 raw, int cs, float paperWhiteNits, float uiNits, int preUIGamma)
{
    float3 res = float3(0.0, 0.0, 0.0);
    if (cs == 1)
    {
        res = WuWa_PQToNits(raw);
    }
    else if (cs == 2)
    {
        res = raw * 80.0;
    }
    else if (cs == 4)
    {
        float safeUI = max(uiNits, 48.0);
        if (preUIGamma == 1)
            res = WuWa_SafeSignedPow(raw, 2.2) * safeUI;
        else if (preUIGamma == 2)
            res = WuWa_SafeSignedPow(raw, 2.4) * safeUI;
        else
            res = WuWa_SRGBDecodeSafe(raw) * safeUI;
    }
    else
    {
        res = WuWa_SRGBToLinear(raw) * max(paperWhiteNits, 80.0);
    }
    return res;
}

float3 WuWa_EncodeFromNits(float3 nits, int cs, float paperWhiteNits, float uiNits, int preUIGamma)
{
    float3 res = float3(0.0, 0.0, 0.0);
    if (cs == 1)
    {
        res = WuWa_NitsToPQ(nits);
    }
    else if (cs == 2)
    {
        res = nits / 80.0;
    }
    else if (cs == 4)
    {
        float3 scaled = nits / max(uiNits, 48.0);
        if (preUIGamma == 1)
            res = WuWa_SafeSignedPow(scaled, 1.0 / 2.2);
        else if (preUIGamma == 2)
            res = WuWa_SafeSignedPow(scaled, 1.0 / 2.4);
        else
            res = WuWa_SRGBEncodeSafe(scaled);
    }
    else
    {
        res = WuWa_LinearToSRGB(nits / max(paperWhiteNits, 80.0));
    }
    return res;
}

float3 WuWa_DecodeBloomSample(float3 raw, int cs, float paperWhiteNits, float uiNits, int preUIGamma, out bool valid)
{
    valid = false;
    float3 res = float3(0.0, 0.0, 0.0);
    if (WuWa_IsFinite3(raw))
    {
        float3 nits = WuWa_DecodeToNits(raw, cs, paperWhiteNits, uiNits, preUIGamma);
        if (WuWa_IsFinite3(nits))
        {
            // Transform signed wide-gamut BT.709 (scRGB / RenoDX Pre-UI) to Rec.2020 BEFORE clamping >= 0
            // so negative BT.709 channels representing P3/Rec.2020 wide-gamut colors bloom without clipping to BT.709.
            if (WuWa_IsSignedWideGamutBT709(cs))
                nits = WuWa_BT709ToBT2020(nits);
            valid = true;
            res = clamp(nits, float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits));
        }
    }
    return res;
}

float3 WuWa_KarisQuadAverage(
    float3 c0, bool v0,
    float3 c1, bool v1,
    float3 c2, bool v2,
    float3 c3, bool v3,
    float3 lumaW,
    float paperWhiteNits)
{
    float3 res = float3(0.0, 0.0, 0.0);
    float invPW = 1.0 / max(paperWhiteNits, 80.0);
    float m0 = max(dot(c0, lumaW), WuWa_PeakChannel(c0) * 0.5);
    float m1 = max(dot(c1, lumaW), WuWa_PeakChannel(c1) * 0.5);
    float m2 = max(dot(c2, lumaW), WuWa_PeakChannel(c2) * 0.5);
    float m3 = max(dot(c3, lumaW), WuWa_PeakChannel(c3) * 0.5);

    float w0 = v0 ? (1.0 / (1.0 + m0 * invPW)) : 0.0;
    float w1 = v1 ? (1.0 / (1.0 + m1 * invPW)) : 0.0;
    float w2 = v2 ? (1.0 / (1.0 + m2 * invPW)) : 0.0;
    float w3 = v3 ? (1.0 / (1.0 + m3 * invPW)) : 0.0;
    float wSum = w0 + w1 + w2 + w3;
    if (wSum > 1e-5)
        res = (c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3) / wSum;
    return res;
}

// Unclamped-ceiling ST.2084 PQ helpers (0..60,000 nits) for lossless ICtCp cone-space roundtrip
float3 WuWa_LMSToPQ(float3 lmsNits)
{
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 32.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 128.0;
    const float c3 = 2392.0 / 128.0;
    float3 y = pow(clamp(lmsNits * 0.0001, float3(0.0, 0.0, 0.0), float3(6.0, 6.0, 6.0)), m1);
    return pow((c1 + c2 * y) / (1.0 + c3 * y), m2);
}

float3 WuWa_PQToLMS(float3 lmsPQ)
{
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 32.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 128.0;
    const float c3 = 2392.0 / 128.0;
    // Upper bound 1.185 spans the full 0..60,000-nit LMSToPQ range (PQ(60000) ~= 1.1682) losslessly.
    float3 p = pow(clamp(lmsPQ, float3(0.0, 0.0, 0.0), float3(1.185, 1.185, 1.185)), 1.0 / m2);
    float3 num = max(p - c1, float3(0.0, 0.0, 0.0));
    float3 den = max(c2 - c3 * p, float3(1e-6, 1e-6, 1e-6));
    return pow(num / den, 1.0 / m1) * 10000.0;
}

// ITU-R BT.2100 Table 7: Linear Rec.2020 Nits -> ICtCp (exact rational row sums)
float3 WuWa_Rec2020NitsToICtCp(float3 rec2020Nits)
{
    float3 c = clamp(rec2020Nits, float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits));
    float3 lms = float3(
        (1688.0 / 4096.0) * c.r + (2146.0 / 4096.0) * c.g + ( 262.0 / 4096.0) * c.b,
        ( 683.0 / 4096.0) * c.r + (2951.0 / 4096.0) * c.g + ( 462.0 / 4096.0) * c.b,
        (  99.0 / 4096.0) * c.r + ( 309.0 / 4096.0) * c.g + (3688.0 / 4096.0) * c.b);
    float3 pq = WuWa_LMSToPQ(lms);
    return float3(
        0.5 * pq.x + 0.5 * pq.y,
        ( 6610.0 / 4096.0) * pq.x - (13613.0 / 4096.0) * pq.y + (7003.0 / 4096.0) * pq.z,
        (17933.0 / 4096.0) * pq.x - (17390.0 / 4096.0) * pq.y - ( 543.0 / 4096.0) * pq.z);
}

// Exact algebraic inverse of ITU-R BT.2100 Table 7: ICtCp -> Linear Rec.2020 Nits
float3 WuWa_ICtCpToRec2020Nits(float3 ictcp)
{
    float iVal = max(ictcp.x, 0.0);
    float dL = (2224128.0 / 258348058.0) * ictcp.y + (28684288.0 / 258348058.0) * ictcp.z;
    float lPQ = iVal + dL;
    float mPQ = 2.0 * iVal - lPQ;
    float sPQ = iVal + (4096.0 / 7003.0) * ictcp.y - (20223.0 / 7003.0) * dL;

    float3 lms = WuWa_PQToLMS(max(float3(lPQ, mPQ, sPQ), float3(0.0, 0.0, 0.0)));
    float3 rgb = float3(
        (10740530.0 / 3125330.0) * lms.x - (7833490.0 / 3125330.0) * lms.y + ( 218290.0 / 3125330.0) * lms.z,
        (-2473166.0 / 3125330.0) * lms.x + (6199406.0 / 3125330.0) * lms.y - ( 600910.0 / 3125330.0) * lms.z,
        (  -81102.0 / 3125330.0) * lms.x - ( 309138.0 / 3125330.0) * lms.y + (3515570.0 / 3125330.0) * lms.z);
    return clamp(rgb, float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits));
}

// Constant-luminance, CIE-xy hue-exact, C^inf-smooth linear Rec.2020 chroma scaler
// (function name/signature retained for call-site parity). Preserves exact 0.000-nit black,
// satScale == 1.0 identity, exact 1.000x Rec.2020 luminance across all satScale, 0.000-deg
// CIE xy dominant-wavelength hue, and C^inf-smooth L4 rolloff strictly inside [0, kWuWaMaxSafeBloomNits]^3
// (zero C0 boundary crease, zero Blue->Purple/Magenta shift, zero pow()/3x3 matrix overhead).
float3 WuWa_ScaleChromaICtCp(float3 rec2020Nits, float satScale)
{
    float3 src = clamp(rec2020Nits, float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits));
    float3 res = src;
    float Y = dot(src, kWuWaLumaRec2020);

    if (Y > 1e-6 && abs(satScale - 1.0) > 1e-4)
    {
        float sTarget = max(satScale, 0.0);
        if (sTarget < 1.0)
        {
            res = lerp(float3(Y, Y, Y), src, sTarget);
        }
        else
        {
            float minCh = min(src.r, min(src.g, src.b));
            float maxCh = WuWa_PeakChannel(src);
            if (minCh > maxCh * 1e-5 && (maxCh - minCh) > Y * 1e-5)
            {
                float sNeg = Y / max(Y - minCh, 1e-6);
                float sPos = (kWuWaMaxSafeBloomNits - Y) / max(maxCh - Y, 1e-6);
                float sMax = max(1.0, min(sNeg, sPos));
                float head = sMax - 1.0;
                if (head > 1e-6)
                {
                    float x = min((sTarget - 1.0) / head, 100.0);
                    float x2 = x * x;
                    // rsqrt(sqrt(1 + x^4)) == (1 + x^4)^(-1/4) -> sEff strictly < sMax (C^inf smooth, zero crease)
                    float sEff = 1.0 + head * (x * rsqrt(sqrt(1.0 + x2 * x2)));
                    res = lerp(float3(Y, Y, Y), src, sEff);
                }
            }
        }
        res = clamp(res, float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits));
    }
    return res;
}

float WuWa_FireflyFloorNits(float ffStrength, float sceneThresh, float paperWhiteNits)
{
    return max(sceneThresh, max(paperWhiteNits, 80.0) * 0.85) * lerp(3.0, 1.35, saturate(ffStrength));
}

float3 WuWa_ApplyFireflySuppression(
    float3 nits,
    float max2NeighborPeak,
    float ffStrength,
    float sceneThresh,
    float paperWhiteNits)
{
    float brCenter = WuWa_PeakChannel(nits);
    float mult = lerp(4.0, 1.5, ffStrength);
    // Anchor floor strictly above sceneThresh so isolated <=2x2 stars & point lights never crush below threshold
    float floorNits = WuWa_FireflyFloorNits(ffStrength, sceneThresh, paperWhiteNits);
    float brCap = max(max2NeighborPeak * mult, floorNits);

    if (brCenter > brCap)
    {
        float head = max(brCap * 0.25, 1.0);
        float excess = brCenter - brCap;
        float brClamped = brCap + head * (excess / (head + excess));
        nits *= (brClamped / max(brCenter, 1e-5));
    }
    return nits;
}

float WuWa_ApplyOuterHudThreshold(float2 uv, float baseThresh, float softKnee, float uiNits)
{
    float2 edgeDist = min(uv, float2(1.0, 1.0) - uv);
    float hudZone = 1.0 - smoothstep(0.02, 0.18, edgeDist.x) * smoothstep(0.02, 0.18, edgeDist.y);
    float uiThresh = max((uiNits * 1.15) / max(1.0 - saturate(softKnee), 0.25), baseThresh);
    return lerp(baseThresh, uiThresh, hudZone);
}

float3 WuWa_ExtractSoftKneeBloom(
    float3 nits,
    float thresh,
    float softKnee,
    float peakNits,
    float3 lumaW,
    int colorSpaceMode)
{
    float safeThresh = max(thresh, 1.0);
    float knee = max(safeThresh * saturate(softKnee), 1e-4);
    float br = WuWa_PeakChannel(nits);
    float soft = clamp(br - safeThresh + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contrib = max(soft, br - safeThresh) / max(br, 1e-5);

    float3 bloom = max(nits, float3(0.0, 0.0, 0.0)) * max(contrib, 0.0);

    // Wide-gamut linear Rec.2020 high-luminance chroma reinforcement: prevents >600-nit VFX cores
    // from extracting bleached pastel glow while leaving neutral/warm-white lamps untouched
    // (zero pow()/LMSToPQ/PQToLMS overhead; exact CIE-xy hue & Rec.2020 luminance conservation).
    float bMaxCh = WuWa_PeakChannel(bloom);
    float bMinCh = min(bloom.r, min(bloom.g, bloom.b));
    if (bMaxCh > safeThresh * 0.5 && (bMaxCh - bMinCh) > bMaxCh * 0.12)
    {
        float3 bloom2020 = bloom;
        if (colorSpaceMode == 3)
            bloom2020 = max(WuWa_BT709ToBT2020(bloom), float3(0.0, 0.0, 0.0));
        float b2020Max = WuWa_PeakChannel(bloom2020);
        float b2020Min = min(bloom2020.r, min(bloom2020.g, bloom2020.b));
        if (b2020Min > b2020Max * 1e-5)
        {
            float bLuma = dot(bloom2020, kWuWaLumaRec2020);
            float linSat = (b2020Max - b2020Min) / max(b2020Max, 1e-5);
            // sqrt(sqrt(bLuma)) maps [160..1550] nits -> [3.56..6.28] (matches PQ [0.55..0.78] with 0 pow())
            float satMask = smoothstep(0.20, 0.65, linSat) * smoothstep(3.56, 6.28, sqrt(sqrt(max(bLuma, 0.0))));
            if (satMask > 0.001)
            {
                float3 reinforced2020 = WuWa_ScaleChromaICtCp(bloom2020, 1.0 + 0.16 * satMask);
                float3 reinforced = reinforced2020;
                if (colorSpaceMode == 3)
                    reinforced = max(WuWa_BT2020ToBT709(reinforced2020), float3(0.0, 0.0, 0.0));
                float rePeak = WuWa_PeakChannel(reinforced);
                if (rePeak > bMaxCh && rePeak > 1e-5)
                    reinforced *= (bMaxCh / rePeak);
                bloom = reinforced;
            }
        }
    }

    float maxCap = min(max(peakNits * 4.0, 2000.0), kWuWaMaxSafeBloomNits);
    float bPeak = max(dot(bloom, lumaW), WuWa_PeakChannel(bloom) * 0.5);
    if (bPeak > maxCap)
        bloom *= (maxCap / bPeak);

    return clamp(bloom, float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits));
}

// 13-tap Jimenez downsample combination
float3 WuWa_CombineJimenez13Tap(
    float3 a, float3 b, float3 c,
    float3 d, float3 e,
    float3 f, float3 g, float3 h0,
    float3 i, float3 j,
    float3 k, float3 l, float3 m)
{
    float3 sum = g * 0.125;
    sum += (a + c + k + m) * 0.03125;
    sum += (b + f + h0 + l) * 0.0625;
    sum += (d + e + i + j) * 0.125;
    return max(sum, float3(0.0, 0.0, 0.0));
}

// Computes classic Jimenez/tent vs dual-lobe CIE 146:2002 ocular PSF (tight corneal Gaussian peak +
// wide Stiles-Holladay lenticular veiling skirt). GlareBlend orthogonally mixes corneal core vs. wide
// skirt while OcularPSFCurve mixes Jimenez vs. dual-lobe, normalized to sum(wC) for exact brightness invariance.
void WuWa_ComputeUpsampleWeights(
    int level,
    uint baseWidth,
    float glareBlend,
    float ocularPSFCurve,
    out float hiWeight,
    out float upWeight)
{
    hiWeight = 1.0;
    upWeight = 1.0;
    float gm = saturate(glareBlend);
    float h = lerp(0.90, 0.58, gm);
    float u = lerp(0.55, 0.92, gm);

    float wC0 = h;
    float wC1 = u * h;
    float wC2 = u * u * h;
    float wC3 = u * u * u * h;
    float wC4 = u * u * u * u;
    float sumC = wC0 + wC1 + wC2 + wC3 + wC4;

    // Exact 2x octave boundaries [0.00..1.28] deg (60-degree ref FOV, 100% resolution-invariant across 1080p/1440p/4K).
    // Calibrated directly to published CIE 146:2002 (Vos & van den Berg 1999, age=25, p=0.5):
    // Lobe 1: Tight corneal diffraction peak (2D Gaussian radial integral, sigma_c = 0.065 deg;
    // at >= 0.64 deg (> 9.8 sigma), Gaussian tail is < 1e-21 -> exact 0.0, avoiding FXC X4122 constant-fold precision warnings).
    const float inv2ScSq = 1.0 / (2.0 * 0.065 * 0.065);
    float e1 = exp(-0.08 * 0.08 * inv2ScSq);
    float e2 = exp(-0.16 * 0.16 * inv2ScSq);
    float e3 = exp(-0.32 * 0.32 * inv2ScSq);
    float c0 = max(1.0 - e1, 0.0);
    float c1 = max(e1 - e2, 0.0);
    float c2 = max(e2 - e3, 0.0);
    float c3 = max(e3, 0.0);
    float c4 = 0.0;

    // Lobe 2: Wide lenticular CIE 146:2002 veiling skirt (exact 2D annular integral of 2*pi*theta/(theta^2+tv^2)^1.5)
    const float tvSq = 0.18 * 0.18;
    float q0 = rsqrt(tvSq);
    float q1 = rsqrt(0.08 * 0.08 + tvSq);
    float q2 = rsqrt(0.16 * 0.16 + tvSq);
    float q3 = rsqrt(0.32 * 0.32 + tvSq);
    float q4 = rsqrt(0.64 * 0.64 + tvSq);
    float q5 = rsqrt(1.28 * 1.28 + tvSq);
    float v0 = max(q0 - q1, 0.0);
    float v1 = max(q1 - q2, 0.0);
    float v2 = max(q2 - q3, 0.0);
    float v3 = max(q3 - q4, 0.0);
    float v4 = max(q4 - q5, 0.0);
    float invSumVeil = 1.0 / max(q0 - q5, 1e-6);

    float veilFrac = lerp(0.12, 0.72, gm);
    float g0 = lerp(c0, v0 * invSumVeil, veilFrac) * sumC;
    float g1 = lerp(c1, v1 * invSumVeil, veilFrac) * sumC;
    float g2 = lerp(c2, v2 * invSumVeil, veilFrac) * sumC;
    float g3 = lerp(c3, v3 * invSumVeil, veilFrac) * sumC;
    float g4 = lerp(c4, v4 * invSumVeil, veilFrac) * sumC;

    float psfBlend = saturate(ocularPSFCurve);
    float w0 = lerp(wC0, g0, psfBlend);
    float w1 = lerp(wC1, g1, psfBlend);
    float w2 = lerp(wC2, g2, psfBlend);
    float w3 = lerp(wC3, g3, psfBlend);
    float w4 = lerp(wC4, g4, psfBlend);

    float r3w = max(w3 + w4, 1e-6);
    float s3 = max(h + u, 1e-6);
    if (baseWidth == 0u)
        s3 = max(s3, 1e-6);

    if (level == 3)
    {
        hiWeight = (w3 / r3w) * s3;
        upWeight = (w4 / r3w) * s3;
    }
    else if (level == 2)
    {
        hiWeight = w2;
        upWeight = r3w / s3;
    }
    else if (level == 1)
    {
        hiWeight = w1;
        upWeight = 1.0;
    }
    else
    {
        hiWeight = w0;
        upWeight = 1.0;
    }
}

float3 WuWa_CombineTent9Tap(
    float3 s00, float3 s10, float3 s20,
    float3 s01, float3 s11, float3 s21,
    float3 s02, float3 s12, float3 s22,
    float3 highSample,
    float hiWeight,
    float upWeight)
{
    float3 up = s00 + s20 + s02 + s22
              + (s10 + s01 + s21 + s12) * 2.0
              + s11 * 4.0;
    up *= (1.0 / 16.0);
    return max(highSample * hiWeight + up * upWeight, float3(0.0, 0.0, 0.0));
}

float WuWa_AvailRatio1(float avail, float add)
{
    return (add > 1e-5) ? (avail / add) : 1.0;
}

float4 WuWa_CompositeGlareAndShoulder(
    float4 rawRgba,
    float3 rawBloom,
    float3 rawWide,
    int cs,
    float peakNits,
    float paperWhiteNits,
    float uiNits,
    int preUIGamma,
    float peakShoulderStart,
    float bloomIntensity,
    float bloomSaturation,
    float vfxEmissiveBleed)
{
    float4 safeRaw = WuWa_ClampFP16Output(rawRgba);
    if (cs == 1 || cs == 3)
        safeRaw.rgb = saturate(safeRaw.rgb);
    float4 finalRgba = safeRaw;

    float intensity = saturate(bloomIntensity);
    float bleedStrength = saturate(vfxEmissiveBleed);

    float3 cleanBloom = float3(0.0, 0.0, 0.0);
    if (intensity > 0.0001)
        cleanBloom = clamp(WuWa_SanitizeColor(rawBloom), float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits));

    float3 cleanWide = float3(0.0, 0.0, 0.0);
    if (bleedStrength > 0.001)
        cleanWide = clamp(WuWa_SanitizeColor(rawWide), float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits));

    bool hasGlow = (WuWa_PeakChannel(cleanBloom) * intensity > 1e-5) ||
                   (WuWa_PeakChannel(cleanWide) * bleedStrength > 1e-5);

    if (hasGlow)
    {
        bool signedBT709 = WuWa_IsSignedWideGamutBT709(cs);
        float3 nits = WuWa_SanitizeColor(WuWa_DecodeToNits(safeRaw.rgb, cs, paperWhiteNits, uiNits, preUIGamma));
        float3 sceneLumaW = WuWa_SceneLumaWeights(cs);

        float3 scene2020 = nits;
        if (cs != 1)
            scene2020 = WuWa_BT709ToBT2020(nits);
        float3 scenePos = clamp(scene2020, float3(0.0, 0.0, 0.0), float3(kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits, kWuWaMaxSafeBloomNits));

        if (cs == 3)
        {
            cleanBloom = max(WuWa_BT709ToBT2020(cleanBloom), float3(0.0, 0.0, 0.0));
            cleanWide  = max(WuWa_BT709ToBT2020(cleanWide),  float3(0.0, 0.0, 0.0));
        }

        float3 bloomAdd2020 = float3(0.0, 0.0, 0.0);
        if (WuWa_PeakChannel(cleanBloom) * intensity > 1e-5)
        {
            float3 bSat = WuWa_ScaleChromaICtCp(cleanBloom, bloomSaturation);
            bloomAdd2020 += bSat * (intensity * 0.85);
        }

        if (WuWa_PeakChannel(cleanWide) * bleedStrength > 1e-5)
        {
            float sceneLuma = max(dot(nits, sceneLumaW), 0.0);
            float safePW = max(paperWhiteNits, 80.0);
            float surfaceMask = 1.0 / (1.0 + (sceneLuma / safePW) * 1.5);
            // Strictly gate on sceneLuma alone so 0.000-nit QD-OLED black space stays bit-exact 0.000.
            float blackGuard = smoothstep(0.35, 2.5, sceneLuma);
            if (blackGuard > 1e-5)
            {
                float bleedSat = clamp(bloomSaturation * 1.15, 0.0, 2.2);
                float3 wSat = WuWa_ScaleChromaICtCp(cleanWide, bleedSat);
                bloomAdd2020 += wSat * (bleedStrength * 0.16 * surfaceMask * blackGuard);
            }
        }

        if (WuWa_PeakChannel(bloomAdd2020) > 1e-5)
        {
            float3 effectiveAdd2020 = bloomAdd2020;
            float sPeak = WuWa_PeakChannel(scenePos);
            float bPeakAdd = WuWa_PeakChannel(bloomAdd2020);
            float sMin = min(scenePos.r, min(scenePos.g, scenePos.b));
            float bMin = min(bloomAdd2020.r, min(bloomAdd2020.g, bloomAdd2020.b));
            bool hasChroma = ((sPeak - sMin) > sPeak * 0.12) || ((bPeakAdd - bMin) > bPeakAdd * 0.12);

            // Only run ICtCp anti-bleach fusion where chromatic glow overlaps a non-black surface/highlight.
            // Exact zero-drift early-outs: PQ(12 nits) ~= 0.3177 < 0.32 so smoothstep(0.32, 0.65, ictSum.x) == 0,
            // and cancelGuard = smoothstep(0.025, 0.075, cSum) == 0 whenever cSum <= 0.025.
            float3 sum2020 = scenePos + bloomAdd2020;
            if (sPeak > 1.5 && bPeakAdd > 0.25 && hasChroma && bloomSaturation > 0.001 && WuWa_PeakChannel(sum2020) > 12.0)
            {
                float3 ictSum = WuWa_Rec2020NitsToICtCp(sum2020);
                float cSum    = length(ictSum.yz);
                if (ictSum.x > 0.32 && cSum > 0.025)
                {
                    float3 ictScene = WuWa_Rec2020NitsToICtCp(scenePos);
                    float3 ictBloom = WuWa_Rec2020NitsToICtCp(bloomAdd2020);

                    float cScene = length(ictScene.yz);
                    float cBloom = length(ictBloom.yz);

                    float wBloom = saturate(ictBloom.x / max(ictScene.x + ictBloom.x, 1e-5));
                    float cIdeal = lerp(cScene, max(cScene, cBloom), wBloom);
                    // Guard complementary-color cancellation (e.g. magenta wall + green neon bloom):
                    // additive opposing hues physically desaturate toward neutral; attenuating anti-bleach
                    // when hues oppose or cSum collapses near 0 prevents unbounded cTarget/cSum spikes.
                    float cosAlign = (cScene > 1e-4 && cBloom > 1e-4)
                        ? (dot(ictScene.yz, ictBloom.yz) / (cScene * cBloom))
                        : 1.0;
                    float opposeGuard = lerp(1.0, smoothstep(-0.50, 0.20, cosAlign),
                                             smoothstep(0.015, 0.050, min(cScene, cBloom)));
                    float cancelGuard = smoothstep(0.025, 0.075, cSum);
                    float antiBleachMask = saturate(bloomSaturation)
                                         * smoothstep(0.06, 0.18, max(cScene, cBloom))
                                         * smoothstep(0.32, 0.65, ictSum.x)
                                         * opposeGuard
                                         * cancelGuard;
                    if (cSum > 1e-4 && antiBleachMask > 0.001)
                    {
                        float cTarget = lerp(cSum, max(cSum, cIdeal), antiBleachMask);
                        float chromaScale = min(cTarget / max(cSum, 1e-4), 1.85);
                        ictSum.yz *= chromaScale;
                        float3 cand2020 = WuWa_ICtCpToRec2020Nits(ictSum);
                        effectiveAdd2020 = max(cand2020 - scenePos, float3(0.0, 0.0, 0.0));
                        // Energy-conserving clamp: max(cand - scene, 0) drops negative chroma compensation
                        // components; cap total added luminance to physical bloomAdd2020 luminance so
                        // chromatic bloom over neutral highlights cannot inflate brightness 3x-4x.
                        float physBloomLuma = dot(bloomAdd2020, kWuWaLumaRec2020);
                        float candAddLuma   = dot(effectiveAdd2020, kWuWaLumaRec2020);
                        if (candAddLuma > physBloomLuma && candAddLuma > 1e-5)
                            effectiveAdd2020 *= (physBloomLuma / candAddLuma);
                    }
                }
            }

            // Non-destructive constant-hue Peak Safety Shoulder in display primaries
            float shoulderFrac = clamp(peakShoulderStart, 0.50, 1.0);
            if (cs == 3)
            {
                // SDR (BT.709): anchor shoulder to PaperWhiteNits in BT.709 post-conversion so bright SDR
                // glare rolls off smoothly before hard-saturating at 1.0 instead of clipping at PeakNits (1000).
                float3 add709 = WuWa_BT2020ToBT709(effectiveAdd2020);
                if (shoulderFrac < 0.999)
                {
                    float safePeak = max(paperWhiteNits, 80.0);
                    float shoulderStart = safePeak * shoulderFrac;
                    float3 scene709Pos = max(nits, float3(0.0, 0.0, 0.0));
                    float origPeak = WuWa_PeakChannel(scene709Pos);
                    float finalPeak = WuWa_PeakChannel(max(scene709Pos + add709, float3(0.0, 0.0, 0.0)));
                    if (finalPeak > shoulderStart && finalPeak > origPeak + 1e-4)
                    {
                        float anchor = clamp(origPeak, shoulderStart, safePeak);
                        float span = max(safePeak - anchor, 0.0);
                        float over = max(finalPeak - anchor, 0.0);
                        float targetPeak = (span > 1e-3)
                            ? (anchor + span * (over / (span + over)))
                            : anchor;

                        float3 avail = max(float3(targetPeak, targetPeak, targetPeak) - scene709Pos, float3(0.0, 0.0, 0.0));
                        float rScale = WuWa_AvailRatio1(avail.r, add709.r);
                        float gScale = WuWa_AvailRatio1(avail.g, add709.g);
                        float bScale = WuWa_AvailRatio1(avail.b, add709.b);
                        float bloomScale = saturate(min(rScale, min(gScale, bScale)));
                        add709 *= bloomScale;
                    }
                }
                nits = max(nits + add709, float3(0.0, 0.0, 0.0));
            }
            else
            {
                if (shoulderFrac < 0.999)
                {
                    float safePeak = max(peakNits, 100.0);
                    float shoulderStart = safePeak * shoulderFrac;
                    float origPeak = sPeak;
                    float finalPeak = WuWa_PeakChannel(scenePos + effectiveAdd2020);
                    if (finalPeak > shoulderStart && finalPeak > origPeak + 1e-4)
                    {
                        float anchor = clamp(origPeak, shoulderStart, safePeak);
                        float span = max(safePeak - anchor, 0.0);
                        float over = max(finalPeak - anchor, 0.0);
                        float targetPeak = (span > 1e-3)
                            ? (anchor + span * (over / (span + over)))
                            : anchor;

                        float3 avail = max(float3(targetPeak, targetPeak, targetPeak) - scenePos, float3(0.0, 0.0, 0.0));
                        float rScale = WuWa_AvailRatio1(avail.r, effectiveAdd2020.r);
                        float gScale = WuWa_AvailRatio1(avail.g, effectiveAdd2020.g);
                        float bScale = WuWa_AvailRatio1(avail.b, effectiveAdd2020.b);
                        float bloomScale = saturate(min(rScale, min(gScale, bScale)));
                        effectiveAdd2020 *= bloomScale;
                    }
                }

                if (signedBT709)
                {
                    nits += WuWa_BT2020ToBT709(effectiveAdd2020);
                }
                else
                {
                    nits += effectiveAdd2020;
                }
            }

            finalRgba = float4(WuWa_EncodeFromNits(nits, cs, paperWhiteNits, uiNits, preUIGamma), safeRaw.a);
        }
    }

    finalRgba = WuWa_ClampFP16Output(finalRgba);
    if (cs == 1 || cs == 3)
        finalRgba.rgb = saturate(finalRgba.rgb);
    return finalRgba;
}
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
