// ============================================================================
// fo32u2p_f06_eotf_core.hlsli — Canonical FO32U2P (Firmware F06) Shared Core
// Single source of truth shared between:
//   - shaders/EOTF_Boost_FO32U2P_F06_v3.fx (spliced at build time, zero #include)
//   - addon/src/addon_shaders.hlsl          (DX11 cs_5_0 + DX12 cs_6_0 Pre-FG add-on)
// Strict DX11 (SM 5.0) & DX12 (SM 6.0 HLSL 2021) compliance:
//   - Zero vector ternaries, unsigned bit-shift operands, zero PII.
// ============================================================================

// ============================================================================
// MONITOR PROFILE BLOCK (Single Place to Edit for Other OLED Displays)
// ============================================================================
// Tuned for Gigabyte AORUS FO32U2P (Peak 1000, Firmware F06).
// To adapt this shader/add-on to another OLED panel, update only this block
// (plus matching C++ defaults at the top of fo32u2p_eotf_runtime.hpp).
#define MONITOR_DEFAULT_REF_WHITE_NITS  1000.0
#define MONITOR_REF_WHITE_SLIDER_MAX    4000.0
#define MONITOR_DEFAULT_ROLLOFF_NITS    1000.0
#define MONITOR_ROLLOFF_SLIDER_MAX      4000.0
#define MONITOR_DEFAULT_FREEZE_APL      0.0
#define MONITOR_DEFAULT_GRAPH_AXIS_NITS 1000.0

// Default per-APL strength profile (3%..100% screen brightness).
#define MONITOR_DEFAULT_PER_APL_03      0.40
#define MONITOR_DEFAULT_PER_APL_05      0.80
#define MONITOR_DEFAULT_PER_APL_07      0.90
#define MONITOR_DEFAULT_PER_APL_10      0.80
#define MONITOR_DEFAULT_PER_APL_14      0.65
#define MONITOR_DEFAULT_PER_APL_18      0.54
#define MONITOR_DEFAULT_PER_APL_22      0.50
#define MONITOR_DEFAULT_PER_APL_25      0.50
#define MONITOR_DEFAULT_PER_APL_35      0.50
#define MONITOR_DEFAULT_PER_APL_50      0.50
#define MONITOR_DEFAULT_PER_APL_75      0.50
#define MONITOR_DEFAULT_PER_APL_100     0.50

// Dense 20-point 1D APL compensation table (3%..100% APL) for FO32U2P (F06) Peak 1000.
static const int COMP_APL_COUNT = 20;

static const float COMP_APL_POINTS[COMP_APL_COUNT] =
{
    3.000000,
    5.000000,
    7.000000,
    10.000000,
    12.000000,
    14.000000,
    16.000000,
    18.000000,
    20.000000,
    22.000000,
    25.000000,
    30.000000,
    35.000000,
    40.000000,
    50.000000,
    60.000000,
    70.000000,
    80.000000,
    90.000000,
    100.000000
};

static const float COMP_APL_1D[COMP_APL_COUNT] =
{
    1.000000, //   3% anchor
    1.357455, //   5% anchor
    1.685938, //   7% anchor
    2.178649, //  10% anchor
    2.343376, //  12% (monotone PCHIP fit)
    2.457069, //  14% anchor
    2.542217, //  16% (monotone PCHIP fit)
    2.606690, //  18% anchor
    2.655786, //  20% (monotone PCHIP fit)
    2.696116, //  22% anchor
    2.747253, //  25% anchor
    2.857639, //  30% (monotone PCHIP fit)
    2.972496, //  35% anchor
    3.074206, //  40% (monotone PCHIP fit)
    3.257329, //  50% anchor
    3.417829, //  60% (monotone PCHIP extension -> 100% full-field)
    3.569716, //  70% (monotone PCHIP extension -> 100% full-field)
    3.709656, //  80% (monotone PCHIP extension -> 100% full-field)
    3.834313, //  90% (monotone PCHIP extension -> 100% full-field)
    3.940351  // 100% full-field anchor
};

// 12-point per-APL boost strength axis covering 3% through 100%.
static const int PER_APL_STRENGTH_COUNT = 12;
static const float PER_APL_STRENGTH_POINTS[PER_APL_STRENGTH_COUNT] =
{
    3.000000, 5.000000, 7.000000, 10.000000, 14.000000, 18.000000, 22.000000, 25.000000, 35.000000, 50.000000, 75.000000, 100.000000
};
// ============================================================================

// Histogram layout constants (32x32 tiles per 16x16 thread group).
#define APL_FFH_TILE_SIZE             32
#define APL_FFH_THREADS_X             16
#define APL_FFH_THREADS_Y             16
#define APL_FFH_PIXELS_X               2
#define APL_FFH_PIXELS_Y               2
#define APL_FFH_LUMA_BINS              64
#define APL_FFH_COLOR_LUMA_BINS        64
#define APL_FFH_COLOR_RATIO_BINS        4
#define APL_FFH_MAX_BINS              256
#define APL_FFH_BLOCK_W                16
#define APL_FFH_BLOCK_H                16
#define APL_FFH_AUX_X                  APL_FFH_BLOCK_W
#define APL_FFH_REDUCE_THREADS         64
#define APL_FFH_PACK_COUNT_SHIFT       20
#define APL_FFH_PACK_OFFSET_MASK       ((1 << APL_FFH_PACK_COUNT_SHIFT) - 1)
#define APL_FFH_PACK_OFFSET_SCALE      1023
#define APL_FFH_PACK_ONE_COUNT         (1 << APL_FFH_PACK_COUNT_SHIFT)
#define APL_FFH_ROW_META_COUNT_BITS    20
#define APL_FFH_ROW_META_COUNT_MASK    ((1 << APL_FFH_ROW_META_COUNT_BITS) - 1)

// Highlight bilateral geometry constants & motion sharpening decay.
#define APL_HL_HALO 24
static const float HIGHLIGHT_DETAIL_RADIUS          = 2.0;   // Half-res bilateral stride (0.5 - 4.0)
static const float HIGHLIGHT_DETAIL_EDGE_SIGMA      = 0.065; // PQ edge range sigma (0.02 - 0.15)
static const float NEURAL_SHARPEN_MOTION_SENSITIVITY = 1.0;
static const float NEURAL_SHARPEN_MOTION_DECAY_MS    = 140.0;

// Color space / input modes.
static const int APL_MODE_SCRGB        = 0;
static const int APL_MODE_PQ           = 1;
static const int APL_MODE_SDR          = 2;
static const int APL_MODE_UNKNOWN      = 3;
static const int APL_MODE_RENODX_PREUI = 4; // RenoDX Post-Tonemap Pre-UI signed BT.709 FP16 (gamma-encoded relative to UINits)

bool IsHdrInputModeCore(int mode)
{
    return (mode == APL_MODE_SCRGB) || (mode == APL_MODE_PQ) || (mode == APL_MODE_RENODX_PREUI);
}

float PreUISignedPow1Core(float v, float expVal)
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

float PreUISRGBDecode1Core(float c)
{
    float ac = abs(c);
    float lin = (ac <= 0.04045) ? (ac / 12.92) : pow((ac + 0.055) / 1.055, 2.4);
    return (c < 0.0) ? -lin : lin;
}

float PreUISRGBEncode1Core(float c)
{
    float ac = abs(c);
    float enc = (ac <= 0.0031308) ? (ac * 12.92) : (1.055 * pow(max(ac, 1e-7), 1.0 / 2.4) - 0.055);
    return (c < 0.0) ? -enc : enc;
}

// Convert RenoDX Pre-UI FP16 buffer (signed BT.709 gamma-encoded relative to PreUIWhiteNits)
// to linear scRGB BT.709 (1.0 = 80 nits) with 0.000-nit pure-black preservation.
float3 PreUIToScRGB709Core(float3 raw, float uiWhiteNits, int preUIGamma)
{
    float scale = max(uiWhiteNits, 48.0) * (1.0 / 80.0);
    float3 lin = float3(0.0, 0.0, 0.0);
    if (preUIGamma == 1)
    {
        lin = float3(
            PreUISignedPow1Core(raw.r, 2.2),
            PreUISignedPow1Core(raw.g, 2.2),
            PreUISignedPow1Core(raw.b, 2.2));
    }
    else if (preUIGamma == 2)
    {
        lin = float3(
            PreUISignedPow1Core(raw.r, 2.4),
            PreUISignedPow1Core(raw.g, 2.4),
            PreUISignedPow1Core(raw.b, 2.4));
    }
    else
    {
        lin = float3(
            PreUISRGBDecode1Core(raw.r),
            PreUISRGBDecode1Core(raw.g),
            PreUISRGBDecode1Core(raw.b));
    }
    return lin * scale;
}

// Inverse of PreUIToScRGB709Core: linear scRGB BT.709 (1.0 = 80 nits) -> RenoDX Pre-UI FP16 buffer.
float3 ScRGB709ToPreUICore(float3 linScRGB, float uiWhiteNits, int preUIGamma)
{
    float invScale = 80.0 / max(uiWhiteNits, 48.0);
    float3 u = linScRGB * invScale;
    float3 enc = float3(0.0, 0.0, 0.0);
    if (preUIGamma == 1)
    {
        enc = float3(
            PreUISignedPow1Core(u.r, 1.0 / 2.2),
            PreUISignedPow1Core(u.g, 1.0 / 2.2),
            PreUISignedPow1Core(u.b, 1.0 / 2.2));
    }
    else if (preUIGamma == 2)
    {
        enc = float3(
            PreUISignedPow1Core(u.r, 1.0 / 2.4),
            PreUISignedPow1Core(u.g, 1.0 / 2.4),
            PreUISignedPow1Core(u.b, 1.0 / 2.4));
    }
    else
    {
        enc = float3(
            PreUISRGBEncode1Core(u.r),
            PreUISRGBEncode1Core(u.g),
            PreUISRGBEncode1Core(u.b));
    }
    return enc;
}

static const float PQ_BLACK = 7.309559025783966e-07;
static const float LOW_APL_LIFT_HOLD_RATIO = 0.33;

float GetLuma709(float3 color)
{
    return dot(color, float3(0.2126, 0.7152, 0.0722));
}

float GetLuma2020(float3 color)
{
    return dot(color, float3(0.2627, 0.6780, 0.0593));
}

float Max3(float3 v)
{
    return max(max(v.r, v.g), v.b);
}

float Min3(float3 v)
{
    return min(min(v.r, v.g), v.b);
}

float3 ConvertScRGBRec709ToRec2020(float3 color)
{
    // D65 Rec.709 -> D65 Rec.2020. Centering on green maps equal RGB exactly
    // and keeps signed scRGB values until after the primaries conversion.
    return color.ggg + (color.r - color.g) * float3(0.62740390, 0.06909729, 0.01639144)
                     + (color.b - color.g) * float3(0.04331307, 0.01136232, 0.89559525);
}

float3 ConvertScRGBRec2020ToRec709(float3 c2020)
{
    // Exact inverse D65 Rec.2020 -> D65 Rec.709 (centered on green so neutral grays map 1:1).
    return c2020.ggg + (c2020.r - c2020.g) * float3( 1.66049100, -0.12455047, -0.01815076)
                     + (c2020.b - c2020.g) * float3(-0.07284986, -0.00834943,  1.11872967);
}

// Safe finite FP16 bounds for HDR linear / scRGB signals (FP16 max = 65504.0).
static const float FO32_MAX_SAFE_FINITE = 65504.0;
static const float FO32_MIN_SAFE_FINITE = -65504.0;
static const float FO32_MIN_SAFE_SCRGB_OUT = -16.0;

// Bit-exact IEEE-754 non-finite sanitizer (immune to fxc /O3 and dxc -O3 fast-math assumptions):
//   - NaN (exp == 0xFF, mantissa != 0) -> 0.0
//   - +Inf (exp == 0xFF, mantissa == 0, sign == 0) -> +65504.0
//   - -Inf (exp == 0xFF, mantissa == 0, sign == 1) -> -65504.0
float SanitizeFiniteScalar(float x)
{
    uint bits = asuint(x);
    float result = 0.0;
    if ((bits & 0x7F800000u) == 0x7F800000u)
    {
        if ((bits & 0x007FFFFFu) == 0u)
            result = ((bits & 0x80000000u) != 0u) ? FO32_MIN_SAFE_FINITE : FO32_MAX_SAFE_FINITE;
    }
    else
    {
        result = clamp(asfloat(bits), FO32_MIN_SAFE_FINITE, FO32_MAX_SAFE_FINITE);
    }
    return result;
}

float SanitizeFiniteAlpha(float a)
{
    uint bits = asuint(a);
    float result = 1.0;
    if ((bits & 0x7F800000u) == 0x7F800000u)
    {
        if ((bits & 0x007FFFFFu) == 0u)
            result = ((bits & 0x80000000u) != 0u) ? 0.0 : 1.0;
    }
    else
    {
        result = clamp(asfloat(bits), FO32_MIN_SAFE_SCRGB_OUT, FO32_MAX_SAFE_FINITE);
    }
    return result;
}

float3 SanitizeFiniteRGB(float3 c)
{
    return float3(
        SanitizeFiniteScalar(c.r),
        SanitizeFiniteScalar(c.g),
        SanitizeFiniteScalar(c.b)
    );
}

float3 ClampScRGBFP16Safe(float3 c)
{
    float3 s = SanitizeFiniteRGB(c);
    return clamp(
        s,
        float3(FO32_MIN_SAFE_SCRGB_OUT, FO32_MIN_SAFE_SCRGB_OUT, FO32_MIN_SAFE_SCRGB_OUT),
        float3(FO32_MAX_SAFE_FINITE, FO32_MAX_SAFE_FINITE, FO32_MAX_SAFE_FINITE)
    );
}

// Guards deep-negative sub-Rec.2020 scRGB channels (Min3(rec2020Color) < 0 from upscaler/Lanczos ringing)
// so highlight boost + sharpener ratio (> 1.0) never amplify negative imaginary ringing lobes 15x
// or drive negative scRGB ringing lobes deeper negative via Rec.2020->Rec.709 cross-terms,
// while leaving all valid wide-gamut Rec.2020 colors (where Min3(rec2020Color) >= 0) untouched.
float GetSafeScRGBLuma709(float3 scrgbColor)
{
    float3 safeColor = SanitizeFiniteRGB(scrgbColor);
    float3 rec2020Color = ConvertScRGBRec709ToRec2020(safeColor);
    float result = max(GetLuma709(safeColor), 0.0);
    if (Min3(rec2020Color) < -1e-5)
        result = GetLuma2020(max(rec2020Color, float3(0.0, 0.0, 0.0)));
    return result;
}

float3 ScaleScRGBSubRec2020Safe(float3 scrgbColor, float scale)
{
    float3 safeColor = SanitizeFiniteRGB(scrgbColor);
    float safeScale = max(SanitizeFiniteScalar(scale), 0.0);
    float3 result = safeColor * safeScale;
    if (safeScale > 1.0)
    {
        float3 rec2020Color = ConvertScRGBRec709ToRec2020(safeColor);
        if (Min3(rec2020Color) < -1e-5)
        {
            float3 pos2020 = max(rec2020Color, float3(0.0, 0.0, 0.0));
            float3 neg2020 = min(rec2020Color, float3(0.0, 0.0, 0.0));
            float3 boosted709 = ConvertScRGBRec2020ToRec709(pos2020 * safeScale + neg2020);
            result = max(boosted709, min(safeColor, float3(0.0, 0.0, 0.0)));
        }
    }
    return result;
}

// ST.2084 transfer functions.
float3 PQToLinearBT2100(float3 v)
{
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;

    float3 vp = pow(saturate(v), 1.0 / m2);
    float3 num = max(vp - c1, 0.0);
    float3 den = c2 - c3 * vp;
    return pow(num / max(den, 1e-6), 1.0 / m1);
}

float LinearToPQBT2100(float linearValue)
{
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;

    float L = saturate(linearValue);
    float Lm1 = pow(L, m1);
    float num = c1 + c2 * Lm1;
    float den = 1.0 + c3 * Lm1;
    return pow(num / max(den, 1e-6), m2);
}

float3 LinearToPQBT2100(float3 v)
{
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;

    float3 Lm1 = pow(saturate(v), m1);
    float3 num = c1 + c2 * Lm1;
    float3 den = 1.0 + c3 * Lm1;
    return pow(num / max(den, 1e-6), m2);
}

float PQToLinearScalar(float v)
{
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;

    float vp = pow(saturate(v), 1.0 / m2);
    float num = max(vp - c1, 0.0);
    float den = c2 - c3 * vp;
    return pow(num / max(den, 1e-6), 1.0 / m1); // Relative to 10000 nits.
}

float NitsToPQ(float nits)
{
    return LinearToPQBT2100(saturate(nits / 10000.0));
}

// 0-pow ST.2084 Linear [0, 1] -> PQ [0, 1] rational fit on u = L^0.25 (used in scRGB mode).
float NeuralFastLinearToPQ(float linearVal)
{
    float u = sqrt(sqrt(saturate(linearVal)));
    float num = u * (-0.937040 + u * (60.908867 + u * 3.589653));
    float den = 1.0 + u * (20.243761 + u * 42.309906);
    return saturate(num / den);
}

float3 NeuralFastLinearToPQ3(float3 linearVal)
{
    float3 u = sqrt(sqrt(saturate(linearVal)));
    float3 num = u * (-0.937040 + u * (60.908867 + u * 3.589653));
    float3 den = 1.0 + u * (20.243761 + u * 42.309906);
    return saturate(num / den);
}

// 0-pow, 0-sqrt ST.2084 PQ [0, 1] -> Linear [0, 1] rational fit via u^4 (used in scRGB mode).
float NeuralFastPQToLinear(float pq)
{
    float v = saturate(pq);
    float u = max(0.0, (v * (1.811813 + v * (8.965278 + v * 1.185166))) / (1.0 + v * (27.571310 - v * 16.625550)));
    float u2 = u * u;
    return u2 * u2;
}

float3 NeuralFastPQToLinear3(float3 pq)
{
    float3 v = saturate(pq);
    float3 u = max(
        float3(0.0, 0.0, 0.0),
        (v * (1.811813 + v * (8.965278 + v * 1.185166))) /
        (1.0 + v * (27.571310 - v * 16.625550)));
    float3 u2 = u * u;
    return u2 * u2;
}

float Remap01(float x, float a, float b)
{
    return saturate((x - a) / max(b - a, 1e-6));
}

float SegmentLerp(float x, float x0, float y0, float x1, float y1)
{
    return lerp(y0, y1, Remap01(x, x0, x1));
}

int FindCompAPLIndex(float aplPct)
{
    int idx = 0;
    [unroll]
    for (int i = 0; i < COMP_APL_COUNT - 1; ++i)
        idx += int(step(COMP_APL_POINTS[i + 1], aplPct));
    return min(idx, COMP_APL_COUNT - 2);
}

int FindPerAPLStrengthIndex(float aplPct)
{
    int idx = 0;
    [unroll]
    for (int i = 0; i < PER_APL_STRENGTH_COUNT - 1; ++i)
        idx += int(step(PER_APL_STRENGTH_POINTS[i + 1], aplPct));
    return min(idx, PER_APL_STRENGTH_COUNT - 2);
}

float LookupMeasuredComp1DCore(float aplPct, float freezeAPLPct)
{
    float lookupAPL = (freezeAPLPct > 0.0) ? min(aplPct, freezeAPLPct) : aplPct;
    float clampedAPL = clamp(lookupAPL, COMP_APL_POINTS[0], COMP_APL_POINTS[COMP_APL_COUNT - 1]);
    int a0 = FindCompAPLIndex(clampedAPL);
    int a1 = min(a0 + 1, COMP_APL_COUNT - 1);

    return SegmentLerp(
        clampedAPL,
        COMP_APL_POINTS[a0], COMP_APL_1D[a0],
        COMP_APL_POINTS[a1], COMP_APL_1D[a1]
    );
}

float GetPerAPLBoostStrengthCore(int idx, float4 s03_10, float4 s14_25, float4 s35_100)
{
    float val = s35_100.w;
    if (idx == 0) val = s03_10.x;
    else if (idx == 1) val = s03_10.y;
    else if (idx == 2) val = s03_10.z;
    else if (idx == 3) val = s03_10.w;
    else if (idx == 4) val = s14_25.x;
    else if (idx == 5) val = s14_25.y;
    else if (idx == 6) val = s14_25.z;
    else if (idx == 7) val = s14_25.w;
    else if (idx == 8) val = s35_100.x;
    else if (idx == 9) val = s35_100.y;
    else if (idx == 10) val = s35_100.z;
    return val;
}

float LookupPerAPLBoostStrengthCore(
    float aplPct,
    float maxMasterStrength,
    bool enablePerAPL,
    float4 s03_10,
    float4 s14_25,
    float4 s35_100)
{
    float masterScale = max(maxMasterStrength, 0.0);
    float result = masterScale;
    if (enablePerAPL)
    {
        float clampedAPL = clamp(aplPct, PER_APL_STRENGTH_POINTS[0], PER_APL_STRENGTH_POINTS[PER_APL_STRENGTH_COUNT - 1]);
        int a0 = FindPerAPLStrengthIndex(clampedAPL);
        int a1 = min(a0 + 1, PER_APL_STRENGTH_COUNT - 1);

        float curveStrength = SegmentLerp(
            clampedAPL,
            PER_APL_STRENGTH_POINTS[a0], GetPerAPLBoostStrengthCore(a0, s03_10, s14_25, s35_100),
            PER_APL_STRENGTH_POINTS[a1], GetPerAPLBoostStrengthCore(a1, s03_10, s14_25, s35_100)
        );
        result = max(curveStrength, 0.0) * masterScale;
    }
    return result;
}

float ComputeTemporalBlendFactor(float smoothingSeconds, float elapsedMs)
{
    float result = 1.0;
    if (smoothingSeconds > 1e-6)
    {
        float dtSeconds = max(elapsedMs, 0.0) * 0.001;
        result = saturate(1.0 - exp(-dtSeconds / max(smoothingSeconds, 1e-6)));
    }
    return result;
}

// Bake-Off B7 Candidate 02: Hard scene-cut velocity-zeroing reset + exact closed-form
// critically-damped 2nd-order ODE tracker (zeta = 1.0, C1-smooth pans, -40 dB/dec flash rejection).
static const float B7_SCENECUT_LOGGAIN_THRESH = 0.28;
static const float B7_SCENECUT_RAWAPL_THRESH  = 0.14;

bool DetectHardSceneCutCore(
    float freshLogGain,
    float prevLogGain,
    float freshRawAPL,
    float prevRawAPL,
    float masterCutScale,
    bool hasHistory,
    bool hasFreshSample)
{
    bool cut = false;
    if (hasHistory && hasFreshSample)
    {
        float dGain = abs(freshLogGain - prevLogGain);
        float dApl  = abs(freshRawAPL - prevRawAPL);
        float gainThresh = B7_SCENECUT_LOGGAIN_THRESH * max(masterCutScale, 1.0);
        cut = (dGain >= gainThresh) && (dApl >= B7_SCENECUT_RAWAPL_THRESH);
    }
    return cut;
}

float ComputeCriticallyDampedAlphaBetaGainCore(
    float targetLogGain,
    float prevLogGain,
    float prevVel,
    float freshLogGain,
    float freshRawAPL,
    float prevRawAPL,
    float transitionSpeed,
    float transitionFallScale,
    float elapsedMs,
    float masterCutScale,
    bool hasHistory,
    bool hasFreshSample,
    out float outNewVel,
    out bool outCutDetected)
{
    outCutDetected = DetectHardSceneCutCore(
        freshLogGain, prevLogGain, freshRawAPL, prevRawAPL, masterCutScale, hasHistory, hasFreshSample);

    float smoothedLogGain = targetLogGain;
    outNewVel = 0.0;

    if (outCutDetected)
    {
        smoothedLogGain = freshLogGain;
        outNewVel = 0.0;
    }
    else if (hasHistory && transitionSpeed > 1e-6)
    {
        float baseTau = transitionSpeed;
        if (targetLogGain < prevLogGain)
            baseTau *= max(transitionFallScale, 0.0);

        if (baseTau > 1e-6)
        {
            // Exact analytical step of x'' + 2*w*x' + w^2*(x - u) = 0 with w = 1.689 / tau
            // (matches 1st-order t90 settling while providing -40 dB/dec flash attenuation & 0% overshoot).
            float dt = clamp(max(elapsedMs, 0.0) * 0.001, 0.0, 2.0);
            float omega = 1.689 / max(baseTau, 1e-4);
            float safeVel = clamp(SanitizeFiniteScalar(prevVel), -20.0, 20.0);
            float e = exp(-omega * dt);
            float d = prevLogGain - targetLogGain;
            float c = safeVel + omega * d;

            smoothedLogGain = max(targetLogGain + (d + c * dt) * e, 0.0);
            outNewVel = clamp((safeVel - c * omega * dt) * e, -20.0, 20.0);

            if (abs(targetLogGain - smoothedLogGain) < 1e-5 && abs(outNewVel) < 1e-4)
            {
                smoothedLogGain = targetLogGain;
                outNewVel = 0.0;
            }
        }
    }

    return smoothedLogGain;
}

float ComputeSceneBoostStrengthCore(
    float currentAPL,
    float maxMasterStrength,
    bool enablePerAPL,
    float4 s03_10,
    float4 s14_25,
    float4 s35_100)
{
    float aplPct = saturate(currentAPL) * 100.0;
    float boostStrength = LookupPerAPLBoostStrengthCore(aplPct, maxMasterStrength, enablePerAPL, s03_10, s14_25, s35_100);
    return max(boostStrength, 0.0);
}

float ComputeLowAPLLiftLog2Core(float currentAPL, float lowAPLLift, float lowAPLLiftCutoffPercent)
{
    float result = 0.0;
    if (lowAPLLift > 1.0001)
    {
        float aplPct = saturate(currentAPL) * 100.0;
        float cutoff = max(lowAPLLiftCutoffPercent, 0.5);
        if (aplPct < cutoff)
        {
            float holdAPL = cutoff * LOW_APL_LIFT_HOLD_RATIO;
            float t = saturate((aplPct - holdAPL) / max(cutoff - holdAPL, 1e-4));
            float fade = 1.0 - t * t * (3.0 - 2.0 * t);
            result = log2(1.0 + (lowAPLLift - 1.0) * fade);
        }
    }
    return result;
}

// Bounded <= 1.0 physical equilibrium strength so closed-loop APL feedback never exceeds slope 1.0
// (eliminates positive-feedback light-switch cliff jumps when Master or Per-APL sliders exceed 1.0).
float ComputeStableClosedLoopStrengthCore(
    float currentAPL,
    float maxMasterStrength,
    bool enablePerAPL,
    float4 s03_10,
    float4 s14_25,
    float4 s35_100)
{
    float loopMaster = clamp(maxMasterStrength, 0.0, 1.0);
    float curveStrength = 1.0;
    if (enablePerAPL)
    {
        float aplPct = saturate(currentAPL) * 100.0;
        curveStrength = clamp(
            LookupPerAPLBoostStrengthCore(aplPct, 1.0, true, s03_10, s14_25, s35_100),
            0.0, 1.0);
    }
    return curveStrength * loopMaster;
}

float ComputeStableClosedLoopLogGainCore(
    float currentAPL,
    float freezeAPLPct,
    float maxMasterStrength,
    bool enablePerAPL,
    float4 s03_10,
    float4 s14_25,
    float4 s35_100,
    float lowAPLLift,
    float lowAPLLiftCutoffPercent)
{
    float aplPct = saturate(currentAPL) * 100.0;
    float measuredComp = max(LookupMeasuredComp1DCore(aplPct, freezeAPLPct), 1.0);
    float loopStrength = ComputeStableClosedLoopStrengthCore(
        currentAPL, maxMasterStrength, enablePerAPL, s03_10, s14_25, s35_100);
    return log2(measuredComp) * loopStrength + ComputeLowAPLLiftLog2Core(currentAPL, lowAPLLift, lowAPLLiftCutoffPercent);
}

// Smooth, bifurcation-free final boost gain:
//   - At strength <= loopStrength (including default Master = 1.0), bit-identical to log2(measuredComp) * strength.
//   - Above 1.0 (e.g. Master = 1.0..2.0 or Per-APL > 1.0), scales added boost linearly on top of the
//     stable physical equilibrium gain so brightness glides smoothly without squaring or cliff snaps.
float ComputeSceneLogGainFromAPLCore(
    float currentAPL,
    float freezeAPLPct,
    float maxMasterStrength,
    bool enablePerAPL,
    float4 s03_10,
    float4 s14_25,
    float4 s35_100,
    float lowAPLLift,
    float lowAPLLiftCutoffPercent)
{
    float aplPct = saturate(currentAPL) * 100.0;
    float measuredComp = max(LookupMeasuredComp1DCore(aplPct, freezeAPLPct), 1.0);
    float rawStrength = ComputeSceneBoostStrengthCore(currentAPL, maxMasterStrength, enablePerAPL, s03_10, s14_25, s35_100);
    float loopStrength = ComputeStableClosedLoopStrengthCore(currentAPL, maxMasterStrength, enablePerAPL, s03_10, s14_25, s35_100);
    float liftLog2 = ComputeLowAPLLiftLog2Core(currentAPL, lowAPLLift, lowAPLLiftCutoffPercent);

    float result = log2(measuredComp) * rawStrength + liftLog2;
    if (rawStrength > loopStrength + 1e-6 && loopStrength > 1e-6)
    {
        float baseGain = exp2(log2(measuredComp) * loopStrength);
        float overScale = rawStrength / loopStrength;
        float finalGain = 1.0 + (baseGain - 1.0) * overScale;
        result = log2(max(finalGain, 1.0)) + liftLog2;
    }
    return result;
}

float ComputeCandidateMaxLogGainCore(
    float freezeAPLPct,
    float maxMasterStrength,
    bool enablePerAPL,
    float4 s03_10,
    float4 s14_25,
    float4 s35_100,
    float lowAPLLift)
{
    float maxComp = max(LookupMeasuredComp1DCore(COMP_APL_POINTS[COMP_APL_COUNT - 1], freezeAPLPct), 1.0);
    float loopMaster = clamp(maxMasterStrength, 0.0, 1.0);
    float maxStrength = loopMaster;

    if (enablePerAPL)
    {
        float maxCurve = 0.0;
        [unroll]
        for (int j = 0; j < PER_APL_STRENGTH_COUNT; ++j)
            maxCurve = max(maxCurve, clamp(GetPerAPLBoostStrengthCore(j, s03_10, s14_25, s35_100), 0.0, 1.0));
        maxStrength = maxCurve * loopMaster;
    }

    float liftLog2 = log2(max(lowAPLLift, 1.0));
    return max(log2(maxComp) * maxStrength + liftLog2, 0.0);
}

float ComputeBT2390ShapedKneeStart(float maxLum, float shapeControl)
{
    float standardKneeStart = saturate(1.5 * maxLum - 0.5);
    float result = standardKneeStart;

    if (abs(shapeControl - 1.0) > 1e-4)
    {
        float safeShapeControl = max(shapeControl, 1e-4);
        float shapeBias = log2(safeShapeControl);

        if (shapeBias > 0.0)
        {
            float hardT = saturate(shapeBias * 0.5);
            float aggressiveKneeStart = standardKneeStart * 0.15;
            result = saturate(lerp(standardKneeStart, aggressiveKneeStart, hardT));
        }
        else if (shapeBias < 0.0)
        {
            float softT = saturate(-shapeBias * 0.5);
            float softerKneeStart = standardKneeStart + (maxLum - standardKneeStart) * 0.85;
            result = min(lerp(standardKneeStart, softerKneeStart, softT), maxLum - 1e-6);
        }
    }

    return result;
}

float4 ComputeBoostRolloffParamsCore(float sceneLogGain, float boostRollOffNits, float boostRollOffShape)
{
    float4 result = float4(1.0, 0.0, 1.0, 0.0);

    if (sceneLogGain > 1e-6)
    {
        float sceneGain = exp2(sceneLogGain);
        float rollOffEndNits = max(boostRollOffNits, 0.0);
        result = float4(sceneGain, 0.0, 1.0, 0.0);

        if (rollOffEndNits > 0.0)
        {
            float anchorBoostedNits = max(rollOffEndNits, 1e-4) * sceneGain;
            float sourcePeakNits = max(anchorBoostedNits, rollOffEndNits + 1e-4);
            float sourceWhitePQ = max(NitsToPQ(sourcePeakNits), PQ_BLACK + 1e-6);
            float targetWhitePQ = min(NitsToPQ(rollOffEndNits), sourceWhitePQ - 1e-6);

            float pqRange = max(sourceWhitePQ - PQ_BLACK, 1e-6);
            float maxLum = saturate((targetWhitePQ - PQ_BLACK) / pqRange);

            if (maxLum < 1.0 - 1e-6)
            {
                float kneeStart = ComputeBT2390ShapedKneeStart(maxLum, boostRollOffShape);
                float compressionSpan = max(maxLum - kneeStart, 1e-6);
                result = float4(sceneGain, pqRange, kneeStart, compressionSpan);
            }
        }
    }

    return result;
}

// Apply roll-off only to added boost; source luminance is preserved.
float ApplyBT2390EETFToNitsWithPrecomputedParams(float inputNits, float4 boostParams)
{
    float safeInputNits = max(inputNits, 0.0);
    float result = safeInputNits;
    float pqRange = boostParams.g;

    if (pqRange > 0.0)
    {
        float inputPQ = NitsToPQ(safeInputNits);
        float kneeStart = saturate(boostParams.b);
        float e1 = saturate((inputPQ - PQ_BLACK) / pqRange);

        if (e1 >= kneeStart)
        {
            float shoulderSpan = max(1.0 - kneeStart, 1e-6);
            float compressionSpan = max(boostParams.a, 1e-6);
            float u = saturate((e1 - kneeStart) / shoulderSpan);
            float shoulderPower = max(shoulderSpan / compressionSpan, 1.0);
            float e2 = kneeStart + compressionSpan * (1.0 - pow(1.0 - u, shoulderPower));
            float outputPQ = saturate(e2 * pqRange + PQ_BLACK);
            result = max(PQToLinearScalar(outputPQ) * 10000.0, 0.0);
        }
    }

    return result;
}

float ComputeBoostedLumaNitsFromPrecomputedParams(float inputLumaNits, float4 boostParams)
{
    float safeInputLumaNits = max(inputLumaNits, 0.0);
    float fullyBoostedNits = safeInputLumaNits * max(boostParams.r, 0.0);
    float result = fullyBoostedNits;
    if (boostParams.g > 0.0)
        result = max(ApplyBT2390EETFToNitsWithPrecomputedParams(fullyBoostedNits, boostParams), safeInputLumaNits);
    return result;
}

float ComputeHighlightDetailSourceKneePQ(float4 boostParams)
{
    float boostedKneePQ = saturate(boostParams.b) * boostParams.g + PQ_BLACK;
    float sourceKneeNits = (PQToLinearScalar(boostedKneePQ) * 10000.0) / max(boostParams.r, 1.0);
    return NitsToPQ(sourceKneeNits);
}

float4 ComputeRolloffMetaFromBoostParams(float4 boostParams)
{
    float kneeStart = saturate(boostParams.b);
    float shoulderSpan = max(1.0 - kneeStart, 1e-6);
    float compressionSpan = max(boostParams.a, 1e-6);
    float shoulderPower = max(shoulderSpan / compressionSpan, 1.0);
    return float4(kneeStart, shoulderSpan, compressionSpan, shoulderPower);
}

// Exact upper channel nit ceiling below which SoftLimitBoostScaleFull is guaranteed identity
// (desiredScale <= lerp(1.0, outputLimitNits / maxChannelNits, kneeFraction)).
float ComputeColorPreserveIdentityMaxNitsCore(float frameGain, float outputLimitNits, float kneeFraction)
{
    float result = 10000.0;
    if (frameGain > 1.000001)
    {
        float kf = saturate(kneeFraction);
        if (kf <= 1e-4)
        {
            result = 0.0;
        }
        else
        {
            float requiredMaxScale = 1.0 + (frameGain - 1.0) / kf;
            result = clamp(outputLimitNits / max(requiredMaxScale, 1.0), 0.0, 10000.0);
        }
    }
    return result;
}

float ComputeShadowFullChannelPQCore(float shadowFullNits)
{
    return (shadowFullNits > 0.0) ? NitsToPQ(shadowFullNits) : 0.0;
}

float ComputeMaxHuePreservingScale(float3 rgb, float channelLimit)
{
    float maxChannel = Max3(rgb);
    return (maxChannel <= 1e-6) ? 1.0 : max(channelLimit / maxChannel, 0.0);
}

float SoftLimitBoostScaleFull(float desiredScale, float maxScale, float kneeFraction)
{
    float safeDesired = max(desiredScale, 1.0);
    float safeMax = max(maxScale, 1.0);
    float result = 1.0;

    if (safeDesired > 1.0 && safeMax > 1.0 + 1e-6)
    {
        float kneeStart = lerp(1.0, safeMax, saturate(kneeFraction));
        if (safeDesired <= kneeStart)
        {
            result = safeDesired;
        }
        else
        {
            float span = max(safeMax - kneeStart, 1e-6);
            float x = (safeDesired - kneeStart) / span;
            result = min(kneeStart + span * (x / (1.0 + x)), safeMax);
        }
    }
    return result;
}

float SoftLimitBoostScaleCore(float desiredScale, float maxScale, float kneeFraction, float colorPreservingBoostPercent)
{
    float limited = SoftLimitBoostScaleFull(desiredScale, maxScale, kneeFraction);
    return lerp(max(desiredScale, 1.0), limited, saturate(colorPreservingBoostPercent * 0.01));
}

// Exact ITU-R BT.2100-2 Rec.2020 linear (nits) <-> ICtCp transforms for constant-hue highlight mapping.
float3 Rec2020NitsToICtCpCore(float3 rgbNits)
{
    float3 c = max(rgbNits, float3(0.0, 0.0, 0.0));
    float L = dot(c, float3(1688.0 / 4096.0, 2146.0 / 4096.0,  262.0 / 4096.0));
    float M = dot(c, float3( 683.0 / 4096.0, 2951.0 / 4096.0,  462.0 / 4096.0));
    float S = dot(c, float3(  99.0 / 4096.0,  309.0 / 4096.0, 3688.0 / 4096.0));
    float3 lmsP = LinearToPQBT2100(saturate(float3(L, M, S) * 0.0001));
    float I  = 0.5 * (lmsP.x + lmsP.y);
    float Ct = dot(lmsP, float3( 6610.0 / 4096.0, -13613.0 / 4096.0,  7003.0 / 4096.0));
    float Cp = dot(lmsP, float3(17933.0 / 4096.0, -17390.0 / 4096.0,  -543.0 / 4096.0));
    return float3(I, Ct, Cp);
}

bool TryICtCpToRec2020NitsInBoxCore(float I, float dL, float dS, float s, float boxLimitNits, out float3 outRgbNits)
{
    float3 lmsP = float3(I + s * dL, I - s * dL, I + s * dS);
    outRgbNits = float3(0.0, 0.0, 0.0);
    bool valid = false;
    if (Min3(lmsP) >= 0.0 && Max3(lmsP) <= 1.0)
    {
        float3 lms = PQToLinearBT2100(lmsP) * 10000.0;
        float3 rgb = float3(
            dot(lms, float3( 3.4366066943, -2.5064521187,  0.0698454243)),
            dot(lms, float3(-0.7913295556,  1.9836004518, -0.1922708962)),
            dot(lms, float3(-0.0259498997, -0.0989137147,  1.1248636144))
        );
        outRgbNits = rgb;
        valid = (Min3(rgb) >= -1e-4) && (Max3(rgb) <= boxLimitNits + 1e-3);
    }
    return valid;
}

float ComputeChromaAwarePanelLimitNitsCore(float3 rgbNits, float outputLimitNits, float refWhiteNits)
{
    float maxCh = Max3(rgbNits);
    float minCh = Min3(max(rgbNits, float3(0.0, 0.0, 0.0)));
    float sat = (maxCh > 1e-6) ? saturate((maxCh - minCh) / maxCh) : 0.0;
    float satWeight = smoothstep(0.10, 0.60, sat);
    float panelSafePeak = min(outputLimitNits, max(refWhiteNits, 1.0));
    return lerp(outputLimitNits, panelSafePeak, satWeight);
}

// Bake-Off B8 Winner (01_ictcp_constant_hue_chroma_lock): Exact ITU-R BT.2100 ICtCp Constant-Hue
// Chroma-Lock Roll-Off. Anchors saturated primaries smoothly to min(BoostRollOff, APLReferenceWhiteNits)
// while keeping neutral white on full BoostRollOff, holds perceptual intensity I_hold, and solves exact
// constant-hue Rec.2020 gamut membership along (I_hold, s*Ct0, s*Cp0) with zero Bezold-Brucke or clip twist.
float3 ApplyHighlightColorPreserveRec2020Core(
    float3 linear2020Nits,
    float desiredScale,
    float outputLimitNits,
    float refWhiteNits,
    float kneeFraction,
    float colorPreservingBoostPercent)
{
    float3 src = max(linear2020Nits, float3(0.0, 0.0, 0.0));
    float safeScale = max(desiredScale, 1.0);
    float3 cDes = src * safeScale;
    float3 result = cDes;
    float pct01 = saturate(colorPreservingBoostPercent * 0.01);
    float maxCh = Max3(src);

    if (pct01 > 1e-6 && maxCh > 1e-6 && safeScale > 1.000001)
    {
        float effLimit = ComputeChromaAwarePanelLimitNitsCore(src, outputLimitNits, refWhiteNits);
        if (maxCh >= effLimit)
        {
            result = lerp(cDes, src, pct01);
        }
        else
        {
            float maxScale = max(effLimit / maxCh, 1.0);
            float kneeStart = lerp(1.0, maxScale, saturate(kneeFraction));
            if (safeScale > kneeStart)
            {
                float holdScale = SoftLimitBoostScaleFull(safeScale, maxScale, kneeFraction);
                float3 cHold = src * holdScale;
                float3 ictcp0 = Rec2020NitsToICtCpCore(src);
                float cMag0 = length(ictcp0.yz);
                float3 cProtected = cHold;

                if (cMag0 > 1e-5)
                {
                    float I_hold = Rec2020NitsToICtCpCore(cHold).x;
                    float softCeil = min(Max3(cHold), effLimit);
                    float dL = 0.0086090370 * ictcp0.y + 0.1110296250 * ictcp0.z;
                    float dS = 0.5600313357 * ictcp0.y - 0.3206271750 * ictcp0.z;

                    float3 cICtCp = cHold;
                    float3 tryRgb = float3(0.0, 0.0, 0.0);
                    if (TryICtCpToRec2020NitsInBoxCore(I_hold, dL, dS, 1.0, softCeil, tryRgb))
                    {
                        cICtCp = max(tryRgb, float3(0.0, 0.0, 0.0));
                    }
                    else
                    {
                        float lo = 0.0;
                        float hi = 1.0;
                        [loop]
                        for (int iter = 0; iter < 7; ++iter)
                        {
                            float mid = 0.5 * (lo + hi);
                            float3 probeRgb = float3(0.0, 0.0, 0.0);
                            if (TryICtCpToRec2020NitsInBoxCore(I_hold, dL, dS, mid, softCeil, probeRgb))
                                lo = mid;
                            else
                                hi = mid;
                        }
                        float3 bestRgb = float3(0.0, 0.0, 0.0);
                        if (TryICtCpToRec2020NitsInBoxCore(I_hold, dL, dS, lo, softCeil, bestRgb))
                            cICtCp = max(bestRgb, float3(0.0, 0.0, 0.0));
                    }

                    float engage = smoothstep(0.0, 1.0, saturate((safeScale - kneeStart) / max(maxScale - kneeStart, 0.05)));
                    cProtected = lerp(cHold, cICtCp, engage);
                }
                result = lerp(cDes, cProtected, pct01);
            }
        }
    }
    return result;
}

float EffectiveNearBlackLiftRangeNitsCore(float nearBlackLiftRangeNits, float nearBlackLiftNits)
{
    return max(nearBlackLiftRangeNits, max(nearBlackLiftNits * 2.0, 0.5));
}

// C1-smooth near-black toe & taper multiplier starting cleanly from scale=1.0 at luma=0.0
// (zero step jump at 1e-6, guarantees 0.000-nit QD-OLED black pixels remain strictly 0.000).
float ComputeNearBlackLiftScaleCore(float lumaNits, bool nearBlackLiftActive, float nearBlackLiftNits, float nearBlackLiftRangeNits)
{
    float result = 1.0;
    if (nearBlackLiftActive && lumaNits > 0.0)
    {
        float rangeNits = EffectiveNearBlackLiftRangeNitsCore(nearBlackLiftRangeNits, nearBlackLiftNits);
        if (lumaNits < rangeNits)
        {
            float t = saturate(lumaNits / rangeNits);
            float taper = (1.0 - t) * (1.0 - t);
            float toeRange = max(min(rangeNits * 0.15, 0.5), 0.05);
            if (lumaNits < toeRange)
            {
                float s = lumaNits / toeRange;
                float toeOverLuma = (s * (3.0 - 2.0 * s)) / toeRange;
                result = 1.0 + nearBlackLiftNits * taper * toeOverLuma;
            }
            else
            {
                result = 1.0 + (nearBlackLiftNits * taper) / lumaNits;
            }
        }
    }
    return result;
}

float ApplyNearBlackLiftToLumaNitsCore(float lumaNits, bool nearBlackLiftActive, float nearBlackLiftNits, float nearBlackLiftRangeNits)
{
    float safeLuma = max(lumaNits, 0.0);
    return safeLuma * ComputeNearBlackLiftScaleCore(safeLuma, nearBlackLiftActive, nearBlackLiftNits, nearBlackLiftRangeNits);
}

float ComputePostBoostNitsCore(
    float lumaNits,
    float maxChannelNits,
    float4 boostParams,
    bool eotfBoostActive,
    bool enableShadowProtection,
    float shadowProtectNits,
    bool colorPreserveActive,
    float boostRollOffNits,
    float aplReferenceWhiteNits,
    float colorPreservingBoostPercent,
    float colorPreservingBoostKnee,
    bool nearBlackLiftActive,
    float nearBlackLiftNits,
    float nearBlackLiftRangeNits)
{
    float result = 0.0;
    if (lumaNits > 0.0)
    {
        if (!eotfBoostActive)
        {
            result = lumaNits;
        }
        else
        {
            float boostedLumaNits = lumaNits;
            bool shadowProtectActive = enableShadowProtection && (shadowProtectNits > 0.0);
            if (lumaNits > 1e-6 && !(shadowProtectActive && lumaNits <= shadowProtectNits))
            {
                boostedLumaNits = ComputeBoostedLumaNitsFromPrecomputedParams(lumaNits, boostParams);
                if (shadowProtectActive)
                {
                    float shadowMask = smoothstep(shadowProtectNits, shadowProtectNits * 4.0, lumaNits);
                    boostedLumaNits = lerp(lumaNits, boostedLumaNits, shadowMask);
                }

                if (colorPreserveActive && maxChannelNits > 1e-6)
                {
                    float outputChannelLimitNits = (boostRollOffNits > 0.0) ? clamp(boostRollOffNits, 1.0, 10000.0) : 10000.0;
                    // Match B8 ComputeChromaAwarePanelLimitNitsCore saturation anchor so closed-loop APL
                    // tracks vivid highlights anchored at min(BoostRollOff, APLReferenceWhiteNits).
                    float satEst = saturate((maxChannelNits - lumaNits) / max(maxChannelNits * 0.322, 1e-6));
                    float satWeight = smoothstep(0.10, 0.60, satEst);
                    float panelSafePeak = min(outputChannelLimitNits, max(aplReferenceWhiteNits, 1.0));
                    float effChannelLimitNits = lerp(outputChannelLimitNits, panelSafePeak, satWeight);
                    float maxHuePreservingScale = max(effChannelLimitNits / maxChannelNits, 0.0);
                    float colorScale = SoftLimitBoostScaleCore(
                        boostedLumaNits / lumaNits, maxHuePreservingScale, colorPreservingBoostKnee, colorPreservingBoostPercent);
                    boostedLumaNits = lumaNits * colorScale;
                }
            }
            result = ApplyNearBlackLiftToLumaNitsCore(boostedLumaNits, nearBlackLiftActive, nearBlackLiftNits, nearBlackLiftRangeNits);
        }
    }
    return result;
}

float3 ApplyForwardBoostRec2020NitsCore(
    float3 srcRec2020Nits,
    float4 boostParams,
    bool shadowProtect,
    float shadowProtectNits,
    bool colorPreserve,
    float boostRollOffNits,
    float aplReferenceWhiteNits,
    float colorPreservingBoostPercent,
    float colorPreservingBoostKnee,
    bool nearBlackActive,
    float nearBlackLiftNits,
    float nearBlackLiftRangeNits)
{
    float3 src = max(srcRec2020Nits, float3(0.0, 0.0, 0.0));
    float l = GetLuma2020(src);
    float3 boosted = src;
    if (l > 1e-6)
    {
        float colorScale = 1.0;
        if (!(shadowProtect && l <= shadowProtectNits))
        {
            float bl = ComputeBoostedLumaNitsFromPrecomputedParams(l, boostParams);
            colorScale = bl / l;
            if (shadowProtect)
                colorScale = lerp(1.0, colorScale, smoothstep(shadowProtectNits, shadowProtectNits * 4.0, l));
        }

        if (colorPreserve && colorScale > 1.000001)
        {
            float outputLimitNits = (boostRollOffNits > 0.0) ? clamp(boostRollOffNits, 1.0, 10000.0) : 10000.0;
            boosted = ApplyHighlightColorPreserveRec2020Core(
                src, colorScale, outputLimitNits, max(aplReferenceWhiteNits, 1.0),
                colorPreservingBoostKnee, colorPreservingBoostPercent);
        }
        else
        {
            boosted = src * colorScale;
        }

        if (nearBlackActive)
        {
            float nbScale = ComputeNearBlackLiftScaleCore(GetLuma2020(boosted), true, nearBlackLiftNits, nearBlackLiftRangeNits);
            boosted *= nbScale;
        }
    }
    return boosted;
}

// Exact B8-aware inverse scale for generated-frame clean screenshot restoration.
// Returns s in [0, 1] such that ApplyForwardBoostRec2020NitsCore(outRec2020Nits * s) matches Max3(outRec2020Nits).
float InverseBoostScaleRec2020NitsCore(
    float3 outRec2020Nits,
    float4 boostParams,
    bool shadowProtect,
    float shadowProtectNits,
    bool colorPreserve,
    float boostRollOffNits,
    float aplReferenceWhiteNits,
    float colorPreservingBoostPercent,
    float colorPreservingBoostKnee,
    bool nearBlackActive,
    float nearBlackLiftNits,
    float nearBlackLiftRangeNits)
{
    float3 safeOut = max(outRec2020Nits, float3(0.0, 0.0, 0.0));
    float maxOut = Max3(safeOut);
    float lOut = GetLuma2020(safeOut);
    float result = 1.0;

    if (maxOut > 1e-6 && lOut > 1e-6)
    {
        bool identityAtCeiling = false;
        if (colorPreserve && saturate(colorPreservingBoostPercent * 0.01) >= 0.999)
        {
            float outputLimitNits = (boostRollOffNits > 0.0) ? clamp(boostRollOffNits, 1.0, 10000.0) : 10000.0;
            float effLimit = ComputeChromaAwarePanelLimitNitsCore(safeOut, outputLimitNits, max(aplReferenceWhiteNits, 1.0));
            if (maxOut >= effLimit - 1e-3)
                identityAtCeiling = true;
        }

        if (!identityAtCeiling)
        {
            float lo = 0.0;
            float hi = 1.0;
            [loop]
            for (int iter = 0; iter < 16; ++iter)
            {
                float mid = 0.5 * (lo + hi);
                float3 pred = ApplyForwardBoostRec2020NitsCore(
                    safeOut * mid, boostParams,
                    shadowProtect, shadowProtectNits,
                    colorPreserve, boostRollOffNits, aplReferenceWhiteNits,
                    colorPreservingBoostPercent, colorPreservingBoostKnee,
                    nearBlackActive, nearBlackLiftNits, nearBlackLiftRangeNits);
                if (Max3(pred) < maxOut)
                    lo = mid;
                else
                    hi = mid;
            }
            result = saturate(0.5 * (lo + hi));
        }
    }
    return result;
}

float EvaluateDisplayAPLResponseFromLogNodes(float4 logA, float logGain, float gainToNodeScale)
{
    float t = clamp(logGain * gainToNodeScale, 0.0, 3.0);
    float logEst;

    if (t <= 1.0)
        logEst = lerp(logA.x, logA.y, t);
    else if (t <= 2.0)
        logEst = lerp(logA.y, logA.z, t - 1.0);
    else
        logEst = lerp(logA.z, logA.w, t - 2.0);

    return saturate(exp2(logEst));
}

// Solve gain = compensation(APL response) with ten bisection steps.
// hudAplDelta: optional signed Post-UI HUD APL contribution (postUI_APL - preUI_postBoost_APL)
// used in Before-HUD (3D World Only) mode so the solver sees total screen ABL without 3D cut lag.
float SolveClosedLoopDisplayAPLCore(
    float rawAPL,
    float3 responseNodes,
    float gMax,
    float freezeAPLPct,
    float maxMasterStrength,
    bool enablePerAPL,
    float4 s03_10,
    float4 s14_25,
    float4 s35_100,
    float lowAPLLift,
    float lowAPLLiftCutoffPercent,
    float hudAplDelta)
{
    float safeRawAPL = saturate(rawAPL);
    float safeHudDelta = clamp(SanitizeFiniteScalar(hudAplDelta), -0.95, 0.95);
    float result = saturate(safeRawAPL + safeHudDelta);

    if (safeRawAPL <= 1e-6)
    {
        result = saturate(safeHudDelta);
    }
    else if (gMax > 1e-6)
    {
        float4 logA = log2(max(float4(safeRawAPL, responseNodes), 1e-6));
        float gainToNodeScale = 3.0 / gMax;

        float lo = 0.0;
        float hi = gMax;

        float aplLo = saturate(safeRawAPL + safeHudDelta);
        float fLo = clamp(
            ComputeStableClosedLoopLogGainCore(aplLo, freezeAPLPct, maxMasterStrength, enablePerAPL, s03_10, s14_25, s35_100, lowAPLLift, lowAPLLiftCutoffPercent),
            0.0, gMax);

        if (fLo <= 1e-6)
        {
            result = aplLo;
        }
        else
        {
            float aplHi = saturate(saturate(responseNodes.z) + safeHudDelta);
            float fHi = clamp(
                ComputeStableClosedLoopLogGainCore(aplHi, freezeAPLPct, maxMasterStrength, enablePerAPL, s03_10, s14_25, s35_100, lowAPLLift, lowAPLLiftCutoffPercent),
                0.0, gMax) - gMax;

            if (fHi >= -1e-6)
            {
                result = aplHi;
            }
            else
            {
                [loop]
                for (int i = 0; i < 10; ++i)
                {
                    float mid = 0.5 * (lo + hi);
                    float aplMid = saturate(EvaluateDisplayAPLResponseFromLogNodes(logA, mid, gainToNodeScale) + safeHudDelta);
                    float fMid = clamp(
                        ComputeStableClosedLoopLogGainCore(aplMid, freezeAPLPct, maxMasterStrength, enablePerAPL, s03_10, s14_25, s35_100, lowAPLLift, lowAPLLiftCutoffPercent),
                        0.0, gMax) - mid;

                    if (fMid > 0.0)
                        lo = mid;
                    else
                        hi = mid;
                }

                float solvedGain = 0.5 * (lo + hi);
                result = saturate(EvaluateDisplayAPLResponseFromLogNodes(logA, solvedGain, gainToNodeScale) + safeHudDelta);
            }
        }
    }

    return result;
}

// Histogram quantization helpers (64-bin log2 luma + 4-bin color headroom + 10-bit offset).
// Clamp float nits to [0.0, 10000.0] before ftoi so +Inf or extreme floats never overflow int to INT_MIN -> 0.
int APL_QuantizeNitsQ4(float nits)
{
    float safeNits = clamp(SanitizeFiniteScalar(nits), 0.0, 10000.0);
    return clamp((int)floor(safeNits * 4.0 + 0.5), 0, 40000);
}

int APL_QuantizeMaxNits2(float nits)
{
    float safeNits = clamp(SanitizeFiniteScalar(nits), 0.0, 10000.0);
    return clamp((int)floor(safeNits * 0.5 + 0.5), 0, 5000);
}

int APL_HistogramLumaBin64(int lumaQ4)
{
    int bin = 0;
    if (lumaQ4 > 0)
    {
        int exponent = int(firstbithigh(uint(lumaQ4)));
        int subBin = (exponent >= 2) ? int((uint(lumaQ4) >> uint(exponent - 2)) & 3u) : 0;
        bin = min(exponent * 4 + subBin, APL_FFH_LUMA_BINS - 1);
    }
    return bin;
}

int APL_HistogramColorRatioBin(int lumaQ4, int maxQ4)
{
    int safeLumaQ4 = max(lumaQ4, 1);
    int ratioBin = 0;
    ratioBin += (maxQ4 >= safeLumaQ4 * 2) ? 1 : 0;
    ratioBin += (maxQ4 >= safeLumaQ4 * 4) ? 1 : 0;
    ratioBin += (maxQ4 >= safeLumaQ4 * 8) ? 1 : 0;
    return min(ratioBin, APL_FFH_COLOR_RATIO_BINS - 1);
}

void APL_HistogramLumaBinBoundsQ4(int lumaBin, out int lowerQ4, out int upperQ4)
{
    lowerQ4 = 0;
    upperQ4 = 0;

    int exponent = lumaBin >> 2;
    int subBin = lumaBin & 3;

    if (exponent < 2)
    {
        lowerQ4 = (exponent == 0) ? 0 : int(1u << uint(exponent));
        upperQ4 = int(1u << uint(exponent + 1)) - 1;
    }
    else
    {
        int stepQ4 = int(1u << uint(exponent - 2));
        lowerQ4 = int(1u << uint(exponent)) + subBin * stepQ4;
        upperQ4 = lowerQ4 + stepQ4 - 1;
    }

    upperQ4 = min(upperQ4, 40000);
    lowerQ4 = min(lowerQ4, upperQ4);
}

int APL_EncodeWithinBinOffset10(int lumaQ4, int lumaBin)
{
    int lowerQ4 = 0;
    int upperQ4 = 0;
    APL_HistogramLumaBinBoundsQ4(lumaBin, lowerQ4, upperQ4);

    int result = 0;
    uint rangeQ4 = uint(upperQ4 - lowerQ4);
    if (rangeQ4 != 0u)
    {
        uint positionQ4 = uint(clamp(lumaQ4, lowerQ4, upperQ4) - lowerQ4);
        uint numerator = positionQ4 * uint(APL_FFH_PACK_OFFSET_SCALE);
        uint offset10 = (numerator + (rangeQ4 >> 1)) / rangeQ4;
        result = int(min(offset10, uint(APL_FFH_PACK_OFFSET_SCALE)));
    }
    return result;
}

float APL_ReconstructMeanLumaQ4(int binIndex, bool colorHistogram, float pixelCount, float offsetSum10)
{
    int lumaBin = colorHistogram ? int(uint(binIndex) / uint(APL_FFH_COLOR_RATIO_BINS)) : binIndex;
    int lowerQ4 = 0;
    int upperQ4 = 0;
    APL_HistogramLumaBinBoundsQ4(lumaBin, lowerQ4, upperQ4);
    float rangeQ4 = float(upperQ4 - lowerQ4);
    float result = float(lowerQ4);

    if (pixelCount > 0.0 && rangeQ4 > 0.0)
    {
        float meanOffset10 = offsetSum10 / pixelCount;
        result = float(lowerQ4) + rangeQ4 * (meanOffset10 / float(APL_FFH_PACK_OFFSET_SCALE));
    }
    return result;
}

void ComputePQFrameLUTEntryCore(int idx, float frameGain, bool buildFusedBoost, out float outNits, out float outBoostPQ)
{
    float pqCode = float(idx) * (1.0 / 1023.0);
    outNits = PQToLinearScalar(pqCode) * 10000.0;
    outBoostPQ = (buildFusedBoost && outNits > 0.0)
        ? LinearToPQBT2100(saturate((outNits * frameGain) / 10000.0))
        : pqCode;
}

// Exact inline scRGB fast-path boost scale (below BT.2390 / ColorPreserve shoulder):
// replaces the old 1024-entry scRGB LUT texture lookup with 3 exact ALU ops and zero quantization.
float ComputeScRGBFastScaleCore(
    float lumaNits,
    float frameGain,
    bool enableShadowProtection,
    float shadowProtectNits)
{
    float result = frameGain;
    if (enableShadowProtection && shadowProtectNits > 0.0 && lumaNits < shadowProtectNits * 4.0)
        result = lerp(1.0, frameGain, smoothstep(shadowProtectNits, shadowProtectNits * 4.0, lumaNits));
    return result;
}

// 0.000-nit-safe spatial Interleaved Gradient Noise (IGN) TPDF dither for 10-bit PQ shadows.
// Eliminates shadow-ramp quantization steps (0.05-30 nits) under 2.5x boost while fading
// cleanly to 0.0 above ~45 nits (PQ 0.44) so bright flats stay sparkle-free and pure
// 0.000-nit QD-OLED black pixels, zero channels, and unmodified pixels stay strictly untouched.
float3 ApplyPQ10BitTPDFDitherCore(float3 pqOut, float3 pqOrig, int2 pixelCoord)
{
    float3 result = pqOut;
    float maxOut = Max3(pqOut);
    if (Max3(pqOrig) > PQ_BLACK && maxOut > PQ_BLACK && maxOut < 0.44 && Max3(abs(pqOut - pqOrig)) > 1e-6)
    {
        float shadowWeight = 1.0 - smoothstep(0.32, 0.44, maxOut);
        float2 p = float2(pixelCoord);
        float n1 = frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
        // Exact Vlachos single-IGN triangular (TPDF) remap on [-1, +1] (zero DC bias,
        // full blue-noise spectrum, and 1 IGN instead of 2 correlated taps).
        float u = n1 * 2.0 - 1.0;
        float tri = sign(u) * (1.0 - sqrt(saturate(1.0 - abs(u))));
        float tpdf = tri * (1.0 / 1023.0) * shadowWeight;
        float3 nzMask = step(float3(PQ_BLACK + 1e-7, PQ_BLACK + 1e-7, PQ_BLACK + 1e-7), pqOut);
        result = saturate(pqOut + tpdf * nzMask);
    }
    return result;
}

// ITU-R BT.2100 ICtCp perceptual cone-response intensity I = 0.5 * (L' + M'):
//   Rec.2020 LMS weights: ((1688+683), (2146+2951), (262+462)) / 8192 = (0.28942871, 0.62219238, 0.08837891)
//   Pre-multiplied Rec.709 -> Rec.2020 -> LMS cone luminance: (0.22602917, 0.67521351, 0.09875732)
// Decodes PQ to linear light first (0-pow vectorized rational fit) so PQ and scRGB sharpening match
// within <0.0003 across saturated Rec.2020 primaries instead of diverging by up to 0.40 PQ units.
float GetPerceptualICtCpIntensityPQ(float3 pqColor)
{
    float3 safePQ = SanitizeFiniteRGB(pqColor);
    float result = 0.0;
    if (Max3(safePQ) > 0.0)
    {
        float3 lin2020 = NeuralFastPQToLinear3(safePQ);
        float yCone = dot(lin2020, float3(0.28942871, 0.62219238, 0.08837891));
        result = NeuralFastLinearToPQ(yCone);
    }
    return result;
}

float GetPerceptualICtCpIntensityScRGB(float3 lin709Color, float scrgbScale)
{
    float3 safeLin = SanitizeFiniteRGB(lin709Color);
    float result = 0.0;
    if (safeLin.r != 0.0 || safeLin.g != 0.0 || safeLin.b != 0.0)
    {
        float3 rec2020 = ConvertScRGBRec709ToRec2020(safeLin);
        float yCone = max(dot(safeLin, float3(0.22602917, 0.67521351, 0.09875732)), 0.0);
        if (Min3(rec2020) < -1e-5)
        {
            float3 pos2020 = max(rec2020, float3(0.0, 0.0, 0.0));
            yCone = dot(pos2020, float3(0.28942871, 0.62219238, 0.08837891));
        }
        result = NeuralFastLinearToPQ(yCone * scrgbScale);
    }
    return result;
}

// Evaluates identical Rec.2020 PQ saturation across PQ, scRGB, and Pre-UI modes so
// wide-gamut Rec.2020 colors (negative BT.709 channels) never diverge in HDR-CAS chroma protection.
float NeuralPerceptualPQSat(float3 origColor, int inputMode, float scrgbScale)
{
    float3 safeOrig = SanitizeFiniteRGB(origColor);
    float3 c = saturate(safeOrig);
    if (inputMode != APL_MODE_PQ)
    {
        float3 lin2020 = max(ConvertScRGBRec709ToRec2020(safeOrig), float3(0.0, 0.0, 0.0));
        c = NeuralFastLinearToPQ3(lin2020 * scrgbScale);
    }
    float cMax = max(c.r, max(c.g, c.b));
    float cMin = min(c.r, min(c.g, c.b));
    return (cMax - cMin) / max(cMax, 1e-4);
}

// Perceptual PQ / ICtCp Contrast-Adaptive Anti-Ringing HDR Sharpener (HDR-CAS):
//   - Evaluates isotropic D4 9-tap contrast-adaptive kernel in perceptual ICtCp I space
//   - Soft cross+box headroom envelope automatically attenuates 1,000-nit specular step edges to 0 overshoot
//   - Strict neighborhood [minCross, maxCross] anti-ringing clamp guarantees zero bright halo / dark trench
//   - Ct/Cp chroma headroom protection prevents wide-gamut Rec.2020 hue shifts while preserving 0.000-nit blacks
float3 ApplyNeuralSharpenFromTapsCore(
    float3 origColor,
    float p0, float p1, float p2, float p3, float p4, float p5, float p6, float p7, float p8,
    int inputMode,
    float scrgbScale,
    float sharpenIntensity,
    out float appliedDeltaPQ)
{
    appliedDeltaPQ = 0.0;
    float3 outColor = origColor;

    float nMaxCross = max(max(p1, p7), max(p3, p5));
    float nMinCross = min(min(p1, p7), min(p3, p5));
    float maxCross  = max(nMaxCross, p4);
    float minCross  = min(nMinCross, p4);
    float maxBox    = max(maxCross, max(max(p0, p2), max(p6, p8)));
    float minBox    = min(minCross, min(min(p0, p2), min(p6, p8)));

    float mn = minCross + minBox;
    float mx = maxCross + maxBox;
    float range3x3 = maxBox - minBox;
    // Exact zero-cost exit for pure-black pixels (blackGuard==0) and flat patches (flatMask==0)
    if (p4 > 0.0 && range3x3 > 0.00045)
    {
        // Flat-patch QD-OLED near-black/sky noise gate + 1-px path-traced firefly impulse gate
        float flatMask = saturate((range3x3 - 0.00045) * (1.0 / (0.00220 - 0.00045)));
        float spike = max(max(0.0, p4 - nMaxCross), max(0.0, nMinCross - p4));
        float fireflyGate = 1.0 - saturate((spike - 0.070) * 8.0);

        // Perceptual HDR contrast headroom (vanishes at extreme 1,000-nit specular edges mn->0 or mx->2)
        float headroom = min(mn, 2.0 - mx);
        float amp = sqrt(saturate(headroom / max(mx, 1e-4)));

        float safeSharp = clamp(sharpenIntensity, 0.0, 2.0);
        float strength01 = safeSharp * 0.5;
        float gainScale = (safeSharp <= 1.0) ? safeSharp : (1.0 + (safeSharp - 1.0) * 0.5);
        float peakLobe = -(1.0 / lerp(8.0, 5.0, strength01)) * saturate(gainScale * 0.85);
        float w = amp * peakLobe * flatMask * fireflyGate;

        // D4-isotropic 9-tap CAS response (cross = w, diag = 0.5 * w; 1 + 6w >= 0.4 > 0)
        float sumCross = (p1 + p7) + (p3 + p5);
        float sumDiag  = (p0 + p8) + (p2 + p6);
        float casI     = (p4 + w * sumCross + (0.5 * w) * sumDiag) / max(1.0 + 6.0 * w, 0.25);

        // Strict neighborhood anti-ringing clamp + wide-gamut ICtCp Ct/Cp chroma protection
        casI = clamp(casI, minCross, maxCross);
        float rawDelta = casI - p4;
        if (abs(rawDelta) > 1e-6)
        {
            float chromaKeep = 1.0 - 0.40 * smoothstep(0.25, 0.80, NeuralPerceptualPQSat(origColor, inputMode, scrgbScale));
            float delta = rawDelta * chromaKeep;

            float blackGuard = saturate(p4 * 50.0);
            appliedDeltaPQ = delta * blackGuard;
            if (abs(appliedDeltaPQ) > 1e-6)
            {
                float yOld = PQToLinearScalar(p4);
                float yNew = PQToLinearScalar(saturate(p4 + appliedDeltaPQ));
                float ratio = (yOld > 1e-7) ? clamp(yNew / yOld, 0.0, 4.0) : 1.0;
                [branch]
                if (inputMode == APL_MODE_PQ)
                {
                    // Scale linear Rec.2020 channels uniformly so HDR10 PQ sharpening preserves exact chromaticity
                    // (eliminates warm-orange/red PQ channel slope skew) while keeping 0.000-nit black strictly 0.000.
                    if (Max3(origColor) > PQ_BLACK && abs(ratio - 1.0) > 1e-6)
                        outColor = LinearToPQBT2100(saturate(PQToLinearBT2100(saturate(origColor)) * ratio));
                }
                else
                {
                    outColor = ScaleScRGBSubRec2020Safe(origColor, ratio);
                }
            }
        }
    }
    return outColor;
}

// OSD bitmap glyphs & layout (4x16 monospace grid).
#define OSD_G_DOT 10
#define OSD_G_PCT 11
#define OSD_G_SP  12
#define OSD_G_A   13
#define OSD_G_B   14
#define OSD_G_C   15
#define OSD_G_D   16
#define OSD_G_E   17
#define OSD_G_G   18
#define OSD_G_I   19
#define OSD_G_K   20
#define OSD_G_L   21
#define OSD_G_M   22
#define OSD_G_N   23
#define OSD_G_O   24
#define OSD_G_P   25
#define OSD_G_Q   26
#define OSD_G_R   27
#define OSD_G_S   28
#define OSD_G_T   29
#define OSD_G_U   30
#define OSD_G_W   31
#define OSD_G_H   32

static const uint OSD_GLYPHS[33] =
{
    31599u,  9362u, 31183u, 31143u, 23524u, 29671u, 29679u, 31012u, 31727u, 31719u,
        2u,  6284u,     0u,
    11245u, 15083u, 25166u, 15211u, 29391u, 25454u, 29847u, 23277u,  4687u, 24557u,
    24573u, 31599u, 15049u, 31612u, 15085u, 29671u, 29842u, 23407u, 23421u, 23533u
};

static const int OSD_LABELS[40] =
{
    OSD_G_I, OSD_G_N, OSD_G_SP, OSD_G_B, OSD_G_R, OSD_G_T, OSD_G_SP, OSD_G_SP,
    OSD_G_O, OSD_G_U, OSD_G_T,  OSD_G_SP, OSD_G_B, OSD_G_R, OSD_G_T, OSD_G_SP,
    OSD_G_P, OSD_G_E, OSD_G_A,  OSD_G_K, OSD_G_SP, OSD_G_N, OSD_G_I, OSD_G_T,
    OSD_G_H, OSD_G_D, OSD_G_R,  OSD_G_SP, OSD_G_M, OSD_G_O, OSD_G_D, OSD_G_E,
    OSD_G_M, OSD_G_E, OSD_G_A,  OSD_G_S, OSD_G_U, OSD_G_R, OSD_G_E, OSD_G_SP
};

static const int OSD_METRICS[15] =
{
    OSD_G_SP, OSD_G_L, OSD_G_U, OSD_G_M, OSD_G_A,
    OSD_G_SP, OSD_G_M, OSD_G_E, OSD_G_A, OSD_G_N,
    OSD_G_B,  OSD_G_L, OSD_G_E, OSD_G_N, OSD_G_D
};

static const int OSD_MODES[20] =
{
    OSD_G_W,  OSD_G_I,  OSD_G_N,  OSD_G_H, OSD_G_D,
    OSD_G_H,  OSD_G_D,  OSD_G_R,  1,       0,
    OSD_G_SP, OSD_G_SP, OSD_G_S,  OSD_G_D, OSD_G_R,
    OSD_G_O,  OSD_G_T,  OSD_G_H,  OSD_G_E, OSD_G_R
};

static const uint OSD_POW10[5] = { 10000u, 1000u, 100u, 10u, 1u };

int OSD_FormatPercentCell(uint pctX100, int col)
{
    int ch = OSD_G_SP;
    uint integerPart = pctX100 / 100u;
    uint fracPart = pctX100 % 100u;

    if (col == 9)       ch = (integerPart >= 100u) ? int((integerPart / 100u) % 10u) : OSD_G_SP;
    else if (col == 10) ch = (integerPart >= 10u)  ? int((integerPart / 10u) % 10u)  : OSD_G_SP;
    else if (col == 11) ch = int(integerPart % 10u);
    else if (col == 12) ch = OSD_G_DOT;
    else if (col == 13) ch = int((fracPart / 10u) % 10u);
    else if (col == 14) ch = int(fracPart % 10u);
    else if (col == 15) ch = OSD_G_PCT;

    return ch;
}

int OSD_FormatUint5Cell(uint value, int col)
{
    int ch = OSD_G_SP;
    if (col >= 11 && col <= 15)
    {
        int idx = col - 11;
        uint divisor = OSD_POW10[idx];
        if (idx == 4 || value >= divisor)
            ch = int((value / divisor) % 10u);
    }
    return ch;
}

int OSD_GetCellCharCore(int row, int col, float rawInputAPL, float outputAPL, float maxSceneNits, int inputMode, int aplMetricMode)
{
    int ch = OSD_G_SP;

    if (col < 8)
    {
        ch = OSD_LABELS[row * 8 + col];
    }
    else if (row == 0 && col >= 9)
    {
        uint rawPctX100 = uint(clamp(int(floor(saturate(rawInputAPL) * 10000.0 + 0.5)), 0, 10000));
        ch = OSD_FormatPercentCell(rawPctX100, col);
    }
    else if (row == 1 && col >= 9)
    {
        uint outPctX100 = uint(clamp(int(floor(saturate(outputAPL) * 10000.0 + 0.5)), 0, 10000));
        ch = OSD_FormatPercentCell(outPctX100, col);
    }
    else if (row == 2 && col >= 11)
    {
        float safeMaxNits = clamp(SanitizeFiniteScalar(maxSceneNits), 0.0, 99999.0);
        uint nitDisplay = uint(clamp(int(floor(safeMaxNits + 0.5)), 0, 99999));
        ch = OSD_FormatUint5Cell(nitDisplay, col);
    }
    else if (row == 3 && col >= 11)
    {
        int modeIdx = (inputMode == APL_MODE_RENODX_PREUI) ? APL_MODE_SCRGB : clamp(inputMode, 0, 3);
        ch = OSD_MODES[modeIdx * 5 + (col - 11)];
    }
    else if (row == 4 && col >= 11)
    {
        int metricIdx = clamp(aplMetricMode, 0, 2);
        ch = OSD_METRICS[metricIdx * 5 + (col - 11)];
    }

    return ch;
}

float4 ComputeStatsOverlayBlendCore(
    float2 texcoord,
    float aspect,
    float rawInputAPL,
    float outputAPL,
    float maxSceneNits,
    int inputMode,
    float osdBrightness,
    int aplMetricMode)
{
    float4 result = float4(0.0, 0.0, 0.0, 0.0);

    float invAspect = 1.0 / max(aspect, 1e-6);

    float glyphH = 0.022;
    float glyphW = glyphH * 0.72 * invAspect;
    float cellStepX = glyphW * 1.28;
    float cellStepY = glyphH * 1.32;

    float totalW = cellStepX * 15.0 + glyphW;
    int osdRows = (aplMetricMode != 0) ? 5 : 4;
    float totalH = cellStepY * float(osdRows - 1) + glyphH;

    float right = 1.0 - 0.016;
    float left = right - totalW;
    float top = 0.034;
    float bottom = top + totalH;

    float padX = glyphW * 0.65;
    float padY = glyphH * 0.28;

    if (texcoord.x >= left - padX && texcoord.x <= right + padX && texcoord.y >= top - padY && texcoord.y <= bottom + padY)
    {
        float safeOsdBrt = clamp(osdBrightness, 0.01, 1.0);
        float bgAlpha = 0.18 * safeOsdBrt;
        result = float4(0.0, 0.0, 0.0, bgAlpha);

        float2 local = texcoord - float2(left, top);
        int row = int(floor(local.y / cellStepY));
        int col = int(floor(local.x / cellStepX));
        float2 cellUV = float2(
            (local.x - float(col) * cellStepX) / glyphW,
            (local.y - float(row) * cellStepY) / glyphH
        );

        if (row >= 0 && row < osdRows && col >= 0 && col < 16 &&
            cellUV.x >= 0.0 && cellUV.x < 1.0 && cellUV.y >= 0.0 && cellUV.y < 1.0)
        {
            int displayMode = (inputMode == APL_MODE_RENODX_PREUI) ? APL_MODE_SCRGB : clamp(inputMode, 0, 3);
            int ch = OSD_GetCellCharCore(row, col, rawInputAPL, outputAPL, maxSceneNits, displayMode, aplMetricMode);
            int gx = clamp(int(cellUV.x * 3.0), 0, 2);
            int gy = clamp(int((1.0 - cellUV.y) * 5.0), 0, 4);
            float glyphMask = float((OSD_GLYPHS[ch] >> uint(gx + gy * 3)) & 1u);

            float3 rowColor = float3(0.85, 0.85, 0.85);
            if (row == 0) rowColor = float3(0.30, 1.00, 0.30);
            else if (row == 1) rowColor = float3(1.00, 0.90, 0.18);
            else if (row == 2) rowColor = float3(0.60, 0.85, 1.00);
            else if (row == 4) rowColor = float3(1.00, 0.70, 0.95);
            else if (displayMode >= APL_MODE_SDR) rowColor = float3(1.00, 0.45, 0.35);

            // Calibrate physical OSD luminance identically across PQ and scRGB (200 nits at default 0.50,
            // 400 nits cap at 1.00 — never burning 10,000 nits in PQ) while keeping SDR in [0, 1].
            float targetNits = clamp(osdBrightness, 0.05, 1.0) * 400.0;
            float3 encodedColor = saturate(rowColor * safeOsdBrt);
            if (displayMode == APL_MODE_PQ)
                encodedColor = LinearToPQBT2100(saturate((rowColor * targetNits) * 0.0001));
            else if (displayMode == APL_MODE_SCRGB)
                encodedColor = rowColor * (targetNits * (1.0 / 80.0));

            result = float4(encodedColor * glyphMask, lerp(bgAlpha, 1.0, glyphMask));
        }
    }

    return result;
}
