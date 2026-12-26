/*
    ===========================================================================
    EOTF_Boost_FO32U2P_F06_v3.fx — Gigabyte AORUS FO32U2P (Firmware F06) v3.2
    Self-Contained Edition (Zero #include) | Fast/Full Modes | Wall-Clock Timing
    ===========================================================================
    Calibrated specifically for Gigabyte AORUS FO32U2P (Peak 1000, Firmware F06)
    running with HDR10 PQ or Windows scRGB (1000-nit Peak 1000 defaults, RenoDX / DLSS):
      - Zero #include dependencies (self-contained ReShade helpers, no depth bind)
      - Single canonical technique EOTF_Boost_FO32U2P_F06_v3 with a top-of-menu
        Boost Quality Mode selector (Fast skips highlight contrast passes with
        zero memory traffic; Full keeps extra local highlight detail) and visible
        Hide Boost in ReShade Screenshots toggle (source = "screenshot")
      - Auto color-space detection with BUFFER_COLOR_BIT_DEPTH fallback (10->PQ,
        16->scRGB) when BUFFER_COLOR_SPACE is Unknown (0) under RenoDX + FG
      - 20-anchor (3%-100% APL) monotone PCHIP FO32U2P F06 RTINGS TB 2.1.2 table,
        unlocked 3%-100% (CompensationFreezeAPLPercent = 0.0 default)
      - Master strength multiplier (MaxAPLBoostStrength = 1.00 default scales
        3%-100% per-APL fine tuning)
      - 1024-entry per-frame 1D PQ LUTs + chromaticity-exact Shadow Protection
        (1.5 nits, QD-OLED 0.000-nit black-floor preservation)
      - FPS-independent wall-clock rolling histogram scanning (default 120 phase
        updates/sec across 45-240 FPS), unclamped log-gain temporal smoothing,
        and wall-clock neural pan-motion decay
      - Plain-English uncluttered UI (Per-Brightness-Level Fine Tuning, Optional
        HDR Sharpening, Compare & Stats Tools, and Advanced collapsed by default)
      - Strict DX11 (SM 5.0) & DX12 (SM 6.0 HLSL 2021) compliance (zero vector
        ternaries, unsigned shift operands)
    NOTE: Compile-verified offline via ReShade FX codegen + Windows SDK fxc.exe
          (SM 5.0) and dxc.exe (SM 6.0 -WX); profile live 4K/240 Hz GPU
          frametime in ReShade 6.x in-game.
*/
/*
    File layout:
      1. Compile-Time Feature Switches
      2. Monitor Calibration & Measured Data (FO32U2P F06 RTINGS Peak 1000)
      3. UI Controls (Plain-English Main + Collapsed Categories)
      4. Internal Pipeline Layout & GPU Resources
      5. Color Science, PQ/EOTF, LUT & Roll-Off Math
      6. Optional Debug Graph Simulation & Rendering
      7. Live APL Measurement & Solver Passes
      8. OSD Rendering
      9. Highlight Detail Recovery Passes (Full Mode Only)
     10. Optional HDR Sharpening & Single Canonical Output Technique
*/

// Zero-#include self-contained ReShade FX helpers (no DepthBuffer binding).
#ifndef BUFFER_WIDTH
    #define BUFFER_WIDTH 3840
#endif
#ifndef BUFFER_HEIGHT
    #define BUFFER_HEIGHT 2160
#endif
#ifndef BUFFER_RCP_WIDTH
    #define BUFFER_RCP_WIDTH (1.0 / BUFFER_WIDTH)
#endif
#ifndef BUFFER_RCP_HEIGHT
    #define BUFFER_RCP_HEIGHT (1.0 / BUFFER_HEIGHT)
#endif
#ifndef BUFFER_COLOR_BIT_DEPTH
    #define BUFFER_COLOR_BIT_DEPTH 8
#endif

namespace ReShade
{
    float2 GetScreenSize() { return float2(BUFFER_WIDTH, BUFFER_HEIGHT); }
    #define ScreenSize GetScreenSize()

    texture BackBufferTex : COLOR;
    sampler BackBuffer { Texture = BackBufferTex; };
}

// Isolate all owned textures by effect filename under ReShade 6.0+, while keeping
// a distinct FO32_v3_ prefix fallback for older ReShade builds or offline compilers.
#ifdef __FILE_NAME_HASH__
    #define FO32_V3_TEX_JOIN_IMPL(name, suffix) name ## suffix
    #define FO32_V3_TEX_JOIN(name, suffix) FO32_V3_TEX_JOIN_IMPL(name, suffix)
    #define TexAPL FO32_V3_TEX_JOIN(FO32_v3_TexAPL_, __FILE_NAME_HASH__)
    #define TexCandidateBoostParams FO32_V3_TEX_JOIN(FO32_v3_TexCandidateBoostParams_, __FILE_NAME_HASH__)
    #define TexBoostParams FO32_V3_TEX_JOIN(FO32_v3_TexBoostParams_, __FILE_NAME_HASH__)
    #define TexAPLInstant FO32_V3_TEX_JOIN(FO32_v3_TexAPLInstant_, __FILE_NAME_HASH__)
    #define TexAPLMeasurementClock FO32_V3_TEX_JOIN(FO32_v3_TexAPLMeasurementClock_, __FILE_NAME_HASH__)
    #define TexAPLPrev FO32_V3_TEX_JOIN(FO32_v3_TexAPLPrev_, __FILE_NAME_HASH__)
    #define TexAPLFastPQNits FO32_V3_TEX_JOIN(FO32_v3_TexAPLFastPQNits_, __FILE_NAME_HASH__)
    #define TexPQFrameNits FO32_V3_TEX_JOIN(FO32_v3_TexPQFrameNits_, __FILE_NAME_HASH__)
    #define TexPQFrameBoost FO32_V3_TEX_JOIN(FO32_v3_TexPQFrameBoost_, __FILE_NAME_HASH__)
    #define TexAPLRowHistCount FO32_V3_TEX_JOIN(FO32_v3_TexAPLRowHistCount_, __FILE_NAME_HASH__)
    #define TexAPLRowHistOffset10 FO32_V3_TEX_JOIN(FO32_v3_TexAPLRowHistOffset10_, __FILE_NAME_HASH__)
    #define TexAPLRowHistMaxNits FO32_V3_TEX_JOIN(FO32_v3_TexAPLRowHistMaxNits_, __FILE_NAME_HASH__)
    #define TexAPLRowMeta FO32_V3_TEX_JOIN(FO32_v3_TexAPLRowMeta_, __FILE_NAME_HASH__)
    #define TexHLPQ_A FO32_V3_TEX_JOIN(FO32_v3_TexHLPQ_A_, __FILE_NAME_HASH__)
    #define TexHLPQ_B FO32_V3_TEX_JOIN(FO32_v3_TexHLPQ_B_, __FILE_NAME_HASH__)
    #define TexNeuralMotionPrev FO32_V3_TEX_JOIN(FO32_v3_TexNeuralMotionPrev_, __FILE_NAME_HASH__)
    #define TexNeuralMotionClock FO32_V3_TEX_JOIN(FO32_v3_TexNeuralMotionClock_, __FILE_NAME_HASH__)
    #define TexNeuralMotionState FO32_V3_TEX_JOIN(FO32_v3_TexNeuralMotionState_, __FILE_NAME_HASH__)
    #define TexGraphParams FO32_V3_TEX_JOIN(FO32_v3_TexGraphParams_, __FILE_NAME_HASH__)
    #define TexGraphProjection FO32_V3_TEX_JOIN(FO32_v3_TexGraphProjection_, __FILE_NAME_HASH__)
    #define TexGraphCurves FO32_V3_TEX_JOIN(FO32_v3_TexGraphCurves_, __FILE_NAME_HASH__)
    #define TexGraphLines FO32_V3_TEX_JOIN(FO32_v3_TexGraphLines_, __FILE_NAME_HASH__)
#else
    #define TexAPL FO32_v3_TexAPL
    #define TexCandidateBoostParams FO32_v3_TexCandidateBoostParams
    #define TexBoostParams FO32_v3_TexBoostParams
    #define TexAPLInstant FO32_v3_TexAPLInstant
    #define TexAPLMeasurementClock FO32_v3_TexAPLMeasurementClock
    #define TexAPLPrev FO32_v3_TexAPLPrev
    #define TexAPLFastPQNits FO32_v3_TexAPLFastPQNits
    #define TexPQFrameNits FO32_v3_TexPQFrameNits
    #define TexPQFrameBoost FO32_v3_TexPQFrameBoost
    #define TexAPLRowHistCount FO32_v3_TexAPLRowHistCount
    #define TexAPLRowHistOffset10 FO32_v3_TexAPLRowHistOffset10
    #define TexAPLRowHistMaxNits FO32_v3_TexAPLRowHistMaxNits
    #define TexAPLRowMeta FO32_v3_TexAPLRowMeta
    #define TexHLPQ_A FO32_v3_TexHLPQ_A
    #define TexHLPQ_B FO32_v3_TexHLPQ_B
    #define TexNeuralMotionPrev FO32_v3_TexNeuralMotionPrev
    #define TexNeuralMotionClock FO32_v3_TexNeuralMotionClock
    #define TexNeuralMotionState FO32_v3_TexNeuralMotionState
    #define TexGraphParams FO32_v3_TexGraphParams
    #define TexGraphProjection FO32_v3_TexGraphProjection
    #define TexGraphCurves FO32_v3_TexGraphCurves
    #define TexGraphLines FO32_v3_TexGraphLines
#endif


// ============================================================================
// 1. COMPILE-TIME FEATURE SWITCHES & PREPROCESSOR OPTIONS
// ============================================================================

#ifndef BUFFER_COLOR_SPACE
    #define BUFFER_COLOR_SPACE 0
#endif

// Experimental features, compiled out by default. Set to 1 in Preprocessor definitions to enable.
// Experimental APL metric: 0 = Luma (calibrated default), 1 = RGB Mean, 2 = Blend of MaxRGB and RGB Mean.
#ifndef APL_METRIC_MODE
    #define APL_METRIC_MODE 0
#endif
#if APL_METRIC_MODE < 0 || APL_METRIC_MODE > 2
    #error "APL_METRIC_MODE must be 0, 1 or 2"
#endif
#ifndef ENABLE_LOW_APL_LIFT
    #define ENABLE_LOW_APL_LIFT 0
#endif
#ifndef ENABLE_NEAR_BLACK_LIFT
    #define ENABLE_NEAR_BLACK_LIFT 1
#endif

#ifndef PER_APL_BOOST_STRENGTH_ENABLE
    #define PER_APL_BOOST_STRENGTH_ENABLE 1
#endif

#ifndef ENABLE_APL_GRAPH
    #define ENABLE_APL_GRAPH 0
#endif

#ifndef STRIP_HIGHLIGHT_PASSES
    #define STRIP_HIGHLIGHT_PASSES 0
#endif

#if ENABLE_APL_GRAPH
void PostProcessVS(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD0)
{
    texcoord.x = (id == 2) ? 2.0 : 0.0;
    texcoord.y = (id == 1) ? 2.0 : 0.0;
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
#endif

#ifndef ENABLE_UI_TOOLTIPS
    #define ENABLE_UI_TOOLTIPS 1
#endif

// 0 strips the HDR pipeline at compile time in confirmed SDR (BUFFER_COLOR_SPACE == 1) for minimal runtime cost,
// while keeping the full pipeline compiled for HDR and Unknown (0, e.g. add-on custom render targets).
// 1 keeps the full pipeline compiled in confirmed SDR as well for manual PQ/scRGB override.
#ifndef ALLOW_SDR_MANUAL_OVERRIDE
    #define ALLOW_SDR_MANUAL_OVERRIDE 0
#endif

#if (BUFFER_COLOR_SPACE != 1) || (ALLOW_SDR_MANUAL_OVERRIDE != 0)
    #define HDR_PIPELINE_COMPILED 1
#else
    #define HDR_PIPELINE_COMPILED 0
#endif

// 0 refreshes all rows each frame. N refreshes one of N interleaved row phases.
#ifndef APL_FULLFRAME_ROLLING_PHASES
    #define APL_FULLFRAME_ROLLING_PHASES 6
#endif

// UI tooltips can be removed at compile time.
#if ENABLE_UI_TOOLTIPS
    #define UI_TOOLTIP(text) ui_tooltip = text;
#else
    #define UI_TOOLTIP(text)
#endif


// ============================================================================
// 2. MONITOR CALIBRATION & MEASURED DATA
//    Edit this section to port the shader to a different OLED monitor.
// ============================================================================

// @@FO32U2P_SHARED_CORE_BEGIN@@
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
// @@FO32U2P_SHARED_CORE_END@@

// Measured APL data used by the optional debug graph.
static const int GRAPH_APL_COUNT = 10;
static const int NIT_COUNT = 24;

static const float GRAPH_APL_POINTS[GRAPH_APL_COUNT] =
{
    3.000000, 5.000000, 7.000000, 10.000000, 14.000000, 18.000000, 22.000000, 25.000000, 35.000000, 50.000000
};

static const float NIT_POINTS[NIT_COUNT] =
{
    10.302358, 13.132379, 16.611621, 20.870708, 26.064850, 32.378420, 40.030390, 49.280814, 60.438551, 73.870492, 90.012580, 109.383004, 130.598006, 157.390856, 190.634650, 230.369755, 282.836899, 334.517130, 400.180165, 480.942985, 580.341000, 702.414628, 840.814884, 1000.932391
};


#if ENABLE_APL_GRAPH
// Measured 2D APL x Nit compensation table anchored to FO32U2P (F06) COMP_APL_1D endpoints (used only by the optional debug graph).
static const float GRAPH_COMP_TABLE_2D[GRAPH_APL_COUNT * NIT_COUNT] =
{

    1.000000, 1.000000, 1.000000, 1.000000, 1.000000, 1.000000, 1.000000, 1.000000,
    1.000000, 1.000000, 1.000000, 1.000000, 1.000000, 1.000000, 1.000000, 1.000000,
    1.000000, 1.000000, 1.000000, 1.000000, 1.000000, 1.000000, 1.000000, 1.000000,

    1.233395, 1.236888, 1.255275, 1.267991, 1.276666, 1.263508, 1.292266, 1.276580,
    1.292887, 1.293473, 1.309588, 1.307922, 1.302702, 1.308747, 1.310281, 1.312918,
    1.315517, 1.333837, 1.329807, 1.331974, 1.334584, 1.332813, 1.348872, 1.357455,

    1.583267, 1.534633, 1.547829, 1.578677, 1.592686, 1.601911, 1.599581, 1.594592,
    1.605376, 1.585300, 1.621621, 1.619005, 1.612572, 1.617666, 1.623802, 1.627085,
    1.629664, 1.633169, 1.627387, 1.649640, 1.652894, 1.665824, 1.676017, 1.685938,

    2.174787, 2.093334, 2.085641, 2.058206, 2.074070, 2.093729, 2.099024, 2.074471,
    2.107910, 2.098754, 2.134843, 2.105313, 2.093668, 2.104853, 2.107489, 2.094858,
    2.115994, 2.143500, 2.134599, 2.123909, 2.147954, 2.148460, 2.160846, 2.178649,

    2.512264, 2.406545, 2.417942, 2.381625, 2.380107, 2.393715, 2.398009, 2.378679,
    2.400385, 2.407232, 2.414936, 2.395944, 2.387126, 2.394404, 2.395161, 2.407291,
    2.407836, 2.405944, 2.406344, 2.406726, 2.416403, 2.424094, 2.435879, 2.457069,

    2.677630, 2.584944, 2.588671, 2.562856, 2.528502, 2.549563, 2.556750, 2.537299,
    2.554019, 2.556268, 2.571855, 2.568438, 2.537334, 2.549395, 2.547966, 2.544648,
    2.549537, 2.553349, 2.556791, 2.559064, 2.572096, 2.565533, 2.596659, 2.606690,

    2.794079, 2.699703, 2.669306, 2.660890, 2.632718, 2.632461, 2.648341, 2.638058,
    2.650999, 2.648098, 2.659678, 2.644222, 2.619636, 2.627355, 2.624937, 2.629911,
    2.637665, 2.641061, 2.634527, 2.642438, 2.653914, 2.655938, 2.672850, 2.696116,

    2.847137, 2.758205, 2.740163, 2.723835, 2.675207, 2.683548, 2.706167, 2.684925,
    2.703221, 2.693406, 2.713009, 2.689288, 2.667626, 2.678556, 2.676795, 2.690273,
    2.692529, 2.694578, 2.686010, 2.689534, 2.708262, 2.706428, 2.724688, 2.747253,

    3.070730, 2.986862, 2.935951, 2.950562, 2.904934, 2.902158, 2.914910, 2.887290,
    2.924465, 2.907533, 2.932223, 2.915210, 2.885453, 2.890465, 2.890047, 2.903041,
    2.909111, 2.910486, 2.894720, 2.914848, 2.918670, 2.927198, 2.947309, 2.972496,

    3.446413, 3.316300, 3.271633, 3.247289, 3.230305, 3.202866, 3.184749, 3.186952,
    3.236489, 3.199042, 3.231756, 3.198358, 3.178629, 3.162532, 3.171263, 3.182771,
    3.191422, 3.184646, 3.175659, 3.183907, 3.195146, 3.200485, 3.228076, 3.257329
};


// Measured 2D data used only by graph projection.
static const int FULLFIELD_100_COUNT = 33;

static const float FULLFIELD_100_INPUT_NITS[FULLFIELD_100_COUNT] =
{
    0.000000, 0.011931, 0.054452, 0.138304, 0.282443, 0.521309, 0.865680, 1.384067,
    2.082348, 3.035066, 4.374848, 6.086059, 8.324707, 11.363916, 15.134164, 19.949442,
    26.352272, 34.156536, 43.978027, 56.870362, 72.413132, 92.698470, 117.036078, 147.265282,
    186.502536, 233.369755, 291.383762, 366.488542, 456.037005, 566.771366, 710.083776, 881.023134,
    1000.932000
};

static const float FULLFIELD_100_MEASURED_NITS[FULLFIELD_100_COUNT] =
{
    0.000000, 0.000000, 0.025553, 0.118012, 0.288831, 0.591004, 0.975432, 1.522651,
    2.381936, 3.378590, 5.068168, 6.945428, 9.627818, 12.967435, 16.961642, 20.195403,
    23.503979, 30.959431, 35.582524, 38.937325, 42.492201, 45.812047, 49.682839, 59.134684,
    70.803150, 84.266779, 100.396451, 118.819227, 140.396332, 166.118513, 196.873554, 230.232825,
    254.021011
};


static const int FULLFIELD_50_COUNT = 33;

static const float FULLFIELD_50_MEASURED_NITS[FULLFIELD_50_COUNT] =
{
    0.000000, 0.000000, 0.020035, 0.099945, 0.255349, 0.537473, 0.908462, 1.442173,
    2.275852, 3.236919, 4.906381, 6.700455, 9.383888, 12.693432, 16.578217, 19.788083,
    24.374614, 32.115595, 41.004850, 54.346717, 66.805672, 76.157978, 81.858385, 87.367474,
    94.612243, 102.925309, 122.030464, 143.784764, 171.173302, 199.628889, 239.078666, 277.995707,
    307.000000
};

static const int FULLFIELD_25_COUNT = 33;

static const float FULLFIELD_25_MEASURED_NITS[FULLFIELD_25_COUNT] =
{
    0.000000, 0.000000, 0.020449, 0.100211, 0.256559, 0.536784, 0.905367, 1.435603,
    2.264487, 3.215430, 4.875050, 6.662226, 9.326824, 12.611633, 16.439258, 19.605977,
    24.632779, 32.065863, 41.177835, 54.118394, 68.863775, 89.309793, 113.019475, 137.012925,
    151.151848, 163.121733, 173.136219, 187.482825, 203.682888, 237.917678, 284.500376, 329.747929,
    364.000000
};

static const int FULLFIELD_15_COUNT = 33;

static const float FULLFIELD_15_MEASURED_NITS[FULLFIELD_15_COUNT] =
{
    0.000000, 0.000000, 0.024520, 0.114708, 0.280640, 0.581359, 0.958295, 1.494907,
    2.323773, 3.286472, 4.984005, 6.824739, 9.518044, 12.823650, 16.687334, 19.874191,
    24.870417, 32.192746, 41.126911, 53.811406, 68.639696, 88.228024, 111.933290, 142.016629,
    178.322722, 218.856152, 244.621474, 264.975028, 281.601565, 303.076471, 321.154317, 374.958739,
    410.885700
};

static const int FULLFIELD_10_COUNT = 33;

static const float FULLFIELD_10_MEASURED_NITS[FULLFIELD_10_COUNT] =
{
    0.000000, 0.000000, 0.022860, 0.109238, 0.271472, 0.560955, 0.931545, 1.461194,
    2.269076, 3.236481, 4.885582, 6.722130, 9.359971, 12.604850, 16.399729, 19.913070,
    25.623345, 33.014840, 41.812124, 54.140819, 68.581255, 87.938988, 110.560930, 139.250486,
    176.785751, 223.472460, 282.045614, 334.595498, 366.071869, 393.257872, 419.554096, 450.336353,
    459.000000
};


#endif


// ============================================================================
// 3. UI CONTROLS & RELATED TUNING CONSTANTS
// ============================================================================

uniform bool EnableEOTFBoost <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_label = "Enable HDR Brightness Boost";
    UI_TOOLTIP("Turns automatic HDR scene-brightness recovery on or off.")
> = true;

uniform int BoostMode <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_type = "combo";
    ui_items = "Fast - Best FPS (Skips Highlight Contrast)\0Full - Extra Highlight Contrast\0";
    ui_label = "Boost Quality Mode";
    UI_TOOLTIP("Full keeps extra local contrast inside bright clouds, fire, and reflections. Fast skips those extra passes for maximum frame rate.")
> = 1;

uniform bool ExcludeFromScreenshots <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_label = "Hide Boost in ReShade Screenshots";
    UI_TOOLTIP("Leaves brightness boost, sharpening, and overlays out of ReShade screenshots so After captures show clean un-boosted game output.")
> = true;

uniform float MaxAPLBoostStrength <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_label = "Overall Boost Strength (Master)";
    UI_TOOLTIP("Master brightness boost multiplier (1.00 = recommended balance). Scales the curve below when Fine Tuning is enabled, or acts as a single flat level when Fine Tuning is off.")
> = 1.00;

uniform float BoostRollOff <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_type = "slider";
    ui_min = 0.0; ui_max = MONITOR_ROLLOFF_SLIDER_MAX; ui_step = 1.0;
    ui_label = "Peak Brightness Limit (Nits)";
    UI_TOOLTIP("Sets the top brightness (in nits) where added boost gently fades out so bright highlights keep their detail (1000 default).")
> = MONITOR_DEFAULT_ROLLOFF_NITS;

uniform float HighlightContrastStrength <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 150.0; ui_step = 1.0;
    ui_label = "Highlight Contrast Strength (%)";
    UI_TOOLTIP("Controls how much fine detail is brought back inside bright highlights when Boost Quality Mode is set to Full.")
> = 75.0;

// HIGHLIGHT_DETAIL_RADIUS & HIGHLIGHT_DETAIL_EDGE_SIGMA live in shared core.

uniform bool EnableShadowProtection <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_label = "Protect Deep Shadows";
    UI_TOOLTIP("Leaves near-black details untouched so pure black stays at 0.000 nits and dark scenes do not look washed out.")
> = true;

uniform float ShadowProtectNits <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 15.0; ui_step = 0.25;
    ui_label = "Shadow Protection Cutoff (Nits)";
    UI_TOOLTIP("Shadows darker than this brightness level skip brightness boosting and smoothly blend into boost up to 4x this level.")
> = 1.5;

#if ENABLE_NEAR_BLACK_LIFT
uniform bool EnableNearBlackLift <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_label = "Lift Very Dark Shadows";
    UI_TOOLTIP("Gently brightens barely-visible shadow detail in overly dark games without raising pure 0.000-nit black.")
> = false;

uniform float NearBlackLiftNits <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 5.0; ui_step = 0.01;
    ui_label = "Dark Shadow Lift Amount";
    UI_TOOLTIP("How much gentle brightness lift to add to very faint shadows just above pure black.")
> = 0.20;
#else
static const bool  EnableNearBlackLift = false;
static const float NearBlackLiftNits   = 0.0;
#endif

uniform bool EnableColorPreserve <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_label = "Protect Rich Colors in Highlights";
    UI_TOOLTIP("Holds back boost on deeply saturated colors near maximum brightness so reds, oranges, and blues stay vivid instead of washing out.")
> = true;

uniform float ColorPreservingBoostPercent <
    ui_category = "Main Brightness Boost";
    ui_category_closed = false;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 100.0; ui_step = 1.0;
    ui_label = "Highlight Color Protection Strength (%)";
    UI_TOOLTIP("How strongly vivid highlight colors are protected from washing out (100% = full protection).")
> = 100.0;

bool IsColorPreserveEnabled()
{
    return EnableColorPreserve && (ColorPreservingBoostPercent > 0.0);
}


#if PER_APL_BOOST_STRENGTH_ENABLE
uniform bool EnablePerAPLBoostStrength <
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Use Per-Level Brightness Curve";
    UI_TOOLTIP("Uses separate strength levels from dark scenes to bright full-screen scenes. Turn off to apply Overall Boost Strength uniformly everywhere.")
> = true;

uniform float APLBoostStrength03 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Very Dark Scenes Boost (3% Bright)";
    UI_TOOLTIP("Boost level for 3% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_03;

uniform float APLBoostStrength05 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Dim Scenes Boost (5% Bright)";
    UI_TOOLTIP("Boost level for 5% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_05;

uniform float APLBoostStrength07 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Indoor / Night Scenes Boost (7% Bright)";
    UI_TOOLTIP("Boost level for 7% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_07;

uniform float APLBoostStrength10 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Low-Mid Scenes Boost (10% Bright)";
    UI_TOOLTIP("Boost level for 10% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_10;

uniform float APLBoostStrength14 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Shaded Scenes Boost (14% Bright)";
    UI_TOOLTIP("Boost level for 14% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_14;

uniform float APLBoostStrength18 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Balanced Scenes Boost (18% Bright)";
    UI_TOOLTIP("Boost level for 18% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_18;

uniform float APLBoostStrength22 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Daylight Shadowed Scenes Boost (22% Bright)";
    UI_TOOLTIP("Boost level for 22% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_22;

uniform float APLBoostStrength25 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Normal Daylight Scenes Boost (25% Bright)";
    UI_TOOLTIP("Boost level for 25% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_25;

uniform float APLBoostStrength35 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Bright Outdoor Scenes Boost (35% Bright)";
    UI_TOOLTIP("Boost level for 35% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_35;

uniform float APLBoostStrength50 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Very Bright Scenes Boost (50% Bright)";
    UI_TOOLTIP("Boost level for 50% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_50;

uniform float APLBoostStrength75 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Bright Sky / Snow Scenes Boost (75% Bright)";
    UI_TOOLTIP("Boost level for 75% overall screen brightness scenes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_75;

uniform float APLBoostStrength100 <
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_category = "Per-Brightness-Level Fine Tuning";
    ui_category_closed = true;
    ui_label = "Full-White Screen Boost (100% Bright)";
    UI_TOOLTIP("Boost level for 100% bright full-screen flashes, multiplied by Overall Boost Strength.")
> = MONITOR_DEFAULT_PER_APL_100;
#endif


uniform bool EnableNeuralSharpen <
    ui_category = "Optional HDR Sharpening";
    ui_category_closed = true;
    ui_label = "Enable HDR Image Sharpening";
    UI_TOOLTIP("Adds subtle HDR texture crispness before brightness boosting. Turning this off disables both stationary and camera-motion sharpening.")
> = false;

uniform float NeuralSharpenIntensity <
    ui_category = "Optional HDR Sharpening";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.05;
    ui_label = "Stationary Sharpening Amount";
    UI_TOOLTIP("Sharpening strength when the camera is still. Set to 0 with Extra Sharpening During Camera Pans above 0 to sharpen only while panning.")
> = 0.25;

uniform float NeuralSharpenMotionBoost <
    ui_category = "Optional HDR Sharpening";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.05;
    ui_label = "Extra Sharpening During Camera Pans";
    UI_TOOLTIP("Adds extra crispness during fast camera movement at a steady real-time rate across all framerates. Set to 0 to disable motion tracking.")
> = 0.0;

// NEURAL_SHARPEN_MOTION_* constants live in shared core.


uniform bool EnableSplitScreenCompare <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_label = "Split-Screen Before / After";
    UI_TOOLTIP("Shows the original unboosted image on the left and the boosted image on the right.")
> = false;

uniform float SplitScreenPosition <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.05; ui_max = 0.95; ui_step = 0.01;
    ui_label = "Split-Screen Divider Position";
    UI_TOOLTIP("Moves the Before / After divider line left or right across the screen.")
> = 0.50;

uniform bool ShowOSD <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_label = "Show Live Brightness Stats";
    UI_TOOLTIP("Displays incoming scene brightness, adjusted brightness, peak screen nits, and HDR mode in the top-right corner.")
> = false;

uniform float OSDBrightness <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.01; ui_max = 1.0; ui_step = 0.01;
    ui_label = "Stats Overlay Brightness";
    UI_TOOLTIP("Adjusts how bright the on-screen stats text and graph appear.")
> = 0.5;


#if ENABLE_NEAR_BLACK_LIFT
uniform float NearBlackLiftRangeNits <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.5; ui_max = 50.0; ui_step = 0.5;
    ui_label = "Dark Shadow Lift Fade Range (Nits)";
    UI_TOOLTIP("Brightness range where the Dark Shadow Lift smoothly fades back to normal.")
> = 10.0;
#else
static const float NearBlackLiftRangeNits = 10.0;
#endif

uniform float COLOR_PRESERVING_BOOST_KNEE <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.50; ui_max = 0.98; ui_step = 0.01;
    ui_label = "Highlight Color Protection Onset";
    UI_TOOLTIP("Controls how close to maximum brightness color protection starts holding back boost (0.85 recommended).")
> = 0.85;

uniform float BoostRollOffShape <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.25; ui_max = 4.0; ui_step = 0.01;
    ui_label = "Peak Roll-Off Softness";
    UI_TOOLTIP("Controls how early highlights taper toward your Peak Brightness Limit. Lower starts later; higher fades more gently.")
> = 1.25;

uniform float TransitionSpeed <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 2.0; ui_step = 0.01;
    ui_label = "Brightness Transition Time (Seconds)";
    UI_TOOLTIP("Smoothness time in real-world seconds so brightness adapts naturally at any framerate (0 = instant with no smoothing).")
> = 0.15;

uniform float TransitionFallScale <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.1; ui_max = 2.0; ui_step = 0.05;
    ui_label = "Bright-to-Dark Speedup Scale";
    UI_TOOLTIP("Speeds up fade-out when entering a dark scene so bright boost does not linger (1.0 = same speed both ways; lower = faster drop).")
> = 0.65;

uniform int APLMeasurementRate <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 30; ui_max = 360; ui_step = 6;
    ui_label = "Screen Scan Speed (Updates/Sec)";
    UI_TOOLTIP("Sets how many screen bands are measured per real-world second regardless of FPS (120 = full screen refresh every 50 ms at any framerate).")
> = 120;

uniform float CompensationFreezeAPLPercent <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 95.0; ui_step = 0.5;
    ui_label = "Hold Boost Above Scene Brightness (%)";
    UI_TOOLTIP("Freezes the monitor dimming boost curve above this overall screen brightness percentage (0 = off, uses full 3% to 100% curve).")
> = MONITOR_DEFAULT_FREEZE_APL;

uniform float APLReferenceWhiteNits <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 10.0; ui_max = MONITOR_REF_WHITE_SLIDER_MAX; ui_step = 1.0;
    ui_label = "Panel Reference White for APL Meter (Nits)";
    UI_TOOLTIP("Brightness level (in nits) treated as 100% APL by the panel dimming table and saturated-highlight ceiling (1000 default for Peak 1000 OLEDs; adjustable up to 4000 nits for other displays).")
> = MONITOR_DEFAULT_REF_WHITE_NITS;

uniform int APLInputMode <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "combo";
    ui_items = "Windows Linear HDR\0HDR10\0Automatic (Recommended)\0";
    ui_label = "HDR Signal Type";
    UI_TOOLTIP("Chooses how ReShade reads your game HDR signal. Automatic detects HDR10 or Windows Linear HDR and turns off cleanly in SDR.")
> = 2;

uniform float SIGNAL_REFERENCE_NITS <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 1.0; ui_max = 200.0; ui_step = 1.0;
    ui_label = "Windows Linear HDR White Level (Nits)";
    UI_TOOLTIP("Sets the brightness in nits represented by signal value 1.0 in Windows Linear HDR (80 nits is standard).")
> = 80.0;

#if APL_METRIC_MODE == 2
uniform float APLMetricBlendMaxWeight <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 100.0; ui_step = 1.0;
    ui_label = "[Experimental] Brightest-Channel Weight (%)";
    UI_TOOLTIP("0% averages red, green, and blue evenly; 100% measures the brightest color channel at each pixel.")
> = 50.0;
#else
static const float APLMetricBlendMaxWeight = 50.0;
#endif
static const int APLMetricMode = APL_METRIC_MODE;

#if ENABLE_LOW_APL_LIFT
uniform float LowAPLLift <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 1.0; ui_max = 1.5; ui_step = 0.01;
    ui_label = "[Experimental] Dim-Scene Lift Multiplier";
    UI_TOOLTIP("Extra brightness multiplier only in very dark scenes, fading out smoothly as the scene brightens. 1.0 = off.")
> = 1.0;

uniform float LowAPLLiftCutoffPercent <
    ui_category = "Advanced";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.5; ui_max = 30.0; ui_step = 0.5;
    ui_label = "[Experimental] Dim-Scene Lift Cutoff (%)";
    UI_TOOLTIP("Scene brightness percentage where the dim-scene lift finishes fading out to zero.")
> = 3.0;
#endif

uniform uint MeasurementClockMs < source = "timer"; >;
uniform bool IsScreenshotFrame < source = "screenshot"; >;

bool ShouldBypassForScreenshot()
{
    return ExcludeFromScreenshots && IsScreenshotFrame;
}

#if ENABLE_APL_GRAPH
uniform bool ShowAPLGraph <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_label = "Show Brightness Response Graph";
    UI_TOOLTIP("Shows original, monitor-dimmed, boosted, and target reference brightness curves.")
> = false;

uniform bool GraphShowBT2390Reference <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_label = "Show Reference Tone Curve";
    UI_TOOLTIP("Draws a standard HDR reference tone curve on the graph for comparison.")
> = false;

uniform bool GraphUseFullFieldWindowProjection <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_label = "Show Window-Size Brightness Mode";
    UI_TOOLTIP("Simulates measured white-box window sizes instead of a fixed scene brightness percentage.")
> = true;

uniform int GraphProjectionWindowSize <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_type = "combo";
    ui_items = "100% Window\0 50% Window\0 25% Window\0 15% Window\0 10% Window\0";
    ui_label = "Simulated White Box Size";
    UI_TOOLTIP("Selects which measured monitor window size to display on the graph.")
> = 0;

uniform float GraphAPLIndex <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 50.0; ui_step = 0.01;
    ui_label = "Simulated Scene Brightness (%)";
    UI_TOOLTIP("Sets the scene brightness percentage used when Window-Size Brightness Mode is off.")
> = 50.0;

uniform float GraphInputSignalLimitNits <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.0; ui_max = 4000.0; ui_step = 1.0;
    ui_label = "Graph Max Input Signal (Nits)";
    UI_TOOLTIP("Caps the maximum signal fed into the graph curves (0 = uncapped).")
> = 0.0;

uniform float GraphAxisMaxNits <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 100.0; ui_max = 10000.0; ui_step = 1.0;
    ui_label = "Graph Axis Top Limit (Nits)";
    UI_TOOLTIP("Sets the highest brightness value shown on both graph axes.")
> = MONITOR_DEFAULT_GRAPH_AXIS_NITS;

uniform float GraphOpacity <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_type = "slider";
    ui_min = 0.05; ui_max = 1.0; ui_step = 0.01;
    ui_label = "Graph Transparency";
    UI_TOOLTIP("Adjusts how solid or see-through the brightness graph appears.")
> = 0.5;

uniform bool GraphUsePQSpace <
    ui_category = "Compare & Stats Tools";
    ui_category_closed = true;
    ui_label = "Use Perceptual Graph Spacing";
    UI_TOOLTIP("Spaces the graph axes evenly by how human eyes perceive brightness while keeping nit labels.")
> = true;
#endif


// ============================================================================
// 4. INTERNAL PIPELINE LAYOUT & GPU RESOURCES
// ============================================================================

// Core APL_FFH_* constants live in shared core.

#define APL_FFH_TILE_COUNT_X ((BUFFER_WIDTH  + APL_FFH_TILE_SIZE - 1) / APL_FFH_TILE_SIZE)
#define APL_FFH_TILE_COUNT_Y ((BUFFER_HEIGHT + APL_FFH_TILE_SIZE - 1) / APL_FFH_TILE_SIZE)


// Persistent 16x16 histogram block for each 32-pixel-high screen row.
#define APL_FFH_ROW_HIST_TEX_W APL_FFH_BLOCK_W
#define APL_FFH_ROW_COUNT_TEX_W (APL_FFH_BLOCK_W + 1)
#define APL_FFH_ROW_TEX_H (APL_FFH_TILE_COUNT_Y * APL_FFH_BLOCK_H)


#if APL_FULLFRAME_ROLLING_PHASES < 0
    #error "APL_FULLFRAME_ROLLING_PHASES must be >= 0"
#endif

#if APL_FULLFRAME_ROLLING_PHASES > APL_FFH_TILE_COUNT_Y
    #error "APL_FULLFRAME_ROLLING_PHASES cannot exceed the number of full-frame tile rows"
#endif

#if APL_FULLFRAME_ROLLING_PHASES > 0
    #define APL_FFH_ROLLING_ROW_SLOTS ((APL_FFH_TILE_COUNT_Y + APL_FULLFRAME_ROLLING_PHASES - 1) / APL_FULLFRAME_ROLLING_PHASES)

    // Metadata stores a runtime signature and the completed row pixel count (APL_FFH_ROW_META_COUNT_* live in shared core).
    #if (BUFFER_WIDTH * APL_FFH_TILE_SIZE) > APL_FFH_ROW_META_COUNT_MASK
        #error "Rolling full-frame row pixel count exceeds the 20-bit metadata field"
    #endif
#else
    #define APL_FFH_ROLLING_ROW_SLOTS APL_FFH_TILE_COUNT_Y
#endif

#if (APL_FFH_THREADS_X * APL_FFH_PIXELS_X != APL_FFH_TILE_SIZE) || (APL_FFH_THREADS_Y * APL_FFH_PIXELS_Y != APL_FFH_TILE_SIZE)
    #error "Full-frame APL histogram tile/thread dimensions are inconsistent"
#endif
#if (APL_FFH_BLOCK_W * APL_FFH_BLOCK_H != APL_FFH_MAX_BINS)
    #error "Full-frame APL histogram block dimensions do not match maximum bin count"
#endif
#if (APL_FFH_COLOR_LUMA_BINS * APL_FFH_COLOR_RATIO_BINS != APL_FFH_MAX_BINS)
    #error "Color-preserving full-frame APL histogram dimensions are inconsistent"
#endif


// GPU state and histogram resources.
// Texel (0,0): solved APL (r, g), history valid (b), smoothed log gain (a).
// Texel (1,0): log-gain velocity (r), post-cut flush phases (g), prev raw APL (b), cut start phase (a).
texture TexAPL
{
    Width = 2;
    Height = 1;
    Format = RGBA32F;
};
sampler SamplerAPL
{
    Texture = TexAPL;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<float4> StorageAPL
{
    Texture = TexAPL;
};


// Three candidate roll-off parameter sets at gMax/3, 2*gMax/3, and gMax.
texture TexCandidateBoostParams
{
    Width = 3;
    Height = 1;
    Format = RGBA32F;
};
sampler SamplerCandidateBoostParams
{
    Texture = TexCandidateBoostParams;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<float4> StorageCandidateBoostParams
{
    Texture = TexCandidateBoostParams;
};


// Final boost parameters: gain, PQ range, knee, and compression span.
texture TexBoostParams
{
    Width = 1;
    Height = 1;
    Format = RGBA32F;
};
sampler SamplerBoostParams
{
    Texture = TexBoostParams;
};
storage2D<float4> StorageBoostParams
{
    Texture = TexBoostParams;
};

// Screenshot exclusion uses built-in ReShade IsScreenshotFrame uniform (zero guard texture needed).

texture TexAPLInstant
{
    Width = 1;
    Height = 1;
    Format = RGBA32F;
};
sampler SamplerAPLInstant
{
    Texture = TexAPLInstant;
};
storage2D<float4> StorageAPLInstant
{
    Texture = TexAPLInstant;
};

// Only lane zero of the setup pass writes this clock. Single-channel R32I
// supports typed UAV reads on D3D11.
// Slots 0..2: measurement cadence (lastMs, credit, lastRate).
// Slots 3..4: wall-clock smoothing (lastSmoothMs, deltaMs).
texture TexAPLMeasurementClock
{
    Width = 5;
    Height = 1;
    Format = R32I;
};
sampler2D<int> SamplerAPLMeasurementClock
{
    Texture = TexAPLMeasurementClock;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<int> StorageAPLMeasurementClock
{
    Texture = TexAPLMeasurementClock;
};

texture TexAPLPrev
{
    Width = 2;
    Height = 1;
    Format = RGBA32F;
};
sampler SamplerAPLPrev
{
    Texture = TexAPLPrev;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<float4> StorageAPLPrev
{
    Texture = TexAPLPrev;
};


// Exact 129-node PQ decode table used with linear filtering.
texture TexAPLFastPQNits
{
    Width = 129;
    Height = 1;
    Format = R32F;
};
sampler SamplerAPLFastPQNits
{
    Texture = TexAPLFastPQNits;
    AddressU = CLAMP;
    AddressV = CLAMP;
    MinFilter = LINEAR;
    MagFilter = LINEAR;
    MipFilter = POINT;
};
storage2D<float> StorageAPLFastPQNits
{
    Texture = TexAPLFastPQNits;
};

// Frame-built 1024-entry PQ LUTs (4 KB each: linear nits decode and fused below-knee boosted PQ).
texture TexPQFrameNits
{
    Width = 1024;
    Height = 1;
    Format = R32F;
};
sampler SamplerPQFrameNits
{
    Texture = TexPQFrameNits;
    AddressU = CLAMP;
    AddressV = CLAMP;
    MinFilter = LINEAR;
    MagFilter = LINEAR;
    MipFilter = POINT;
};
storage2D<float> StoragePQFrameNits
{
    Texture = TexPQFrameNits;
};

texture TexPQFrameBoost
{
    Width = 1024;
    Height = 1;
    Format = R32F;
};
sampler SamplerPQFrameBoost
{
    Texture = TexPQFrameBoost;
    AddressU = CLAMP;
    AddressV = CLAMP;
    MinFilter = LINEAR;
    MagFilter = LINEAR;
    MipFilter = POINT;
};
storage2D<float> StoragePQFrameBoost
{
    Texture = TexPQFrameBoost;
};


// Persistent row histograms. The count texture also stores the row maximum.
texture TexAPLRowHistCount
{
    Width = APL_FFH_ROW_COUNT_TEX_W;
    Height = APL_FFH_ROW_TEX_H;
    Format = R32I;
};
sampler2D<int> SamplerAPLRowHistCount
{
    Texture = TexAPLRowHistCount;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<int> StorageAPLRowHistCount
{
    Texture = TexAPLRowHistCount;
};

texture TexAPLRowHistOffset10
{
    Width = APL_FFH_ROW_HIST_TEX_W;
    Height = APL_FFH_ROW_TEX_H;
    Format = R32I;
};
sampler2D<int> SamplerAPLRowHistOffset10
{
    Texture = TexAPLRowHistOffset10;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<int> StorageAPLRowHistOffset10
{
    Texture = TexAPLRowHistOffset10;
};


texture TexAPLRowHistMaxNits
{
    Width = APL_FFH_ROW_HIST_TEX_W;
    Height = APL_FFH_ROW_TEX_H;
    Format = R32I;
};
sampler2D<int> SamplerAPLRowHistMaxNits
{
    Texture = TexAPLRowHistMaxNits;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<int> StorageAPLRowHistMaxNits
{
    Texture = TexAPLRowHistMaxNits;
};

#if APL_FULLFRAME_ROLLING_PHASES > 0


// Rolling-row validity metadata.
texture TexAPLRowMeta
{
    Width = 1;
    Height = APL_FFH_TILE_COUNT_Y;
    Format = R32I;
};
sampler2D<int> SamplerAPLRowMeta
{
    Texture = TexAPLRowMeta;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<int> StorageAPLRowMeta
{
    Texture = TexAPLRowMeta;
};
#endif

// Half-resolution PQ luminance ping-pong textures for edge-aware bilateral
// highlight detail recovery (Extract -> Bilateral H -> Bilateral V -> JBU Main).
#if !STRIP_HIGHLIGHT_PASSES
#define APL_HL_WIDTH  ((BUFFER_WIDTH  + 1) / 2)
#define APL_HL_HEIGHT ((BUFFER_HEIGHT + 1) / 2)

texture TexHLPQ_A
{
    Width = APL_HL_WIDTH;
    Height = APL_HL_HEIGHT;
    Format = R16F;
};
sampler SamplerHLPQ_A
{
    Texture = TexHLPQ_A;
    AddressU = CLAMP;
    AddressV = CLAMP;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<float> StorageHLPQ_A
{
    Texture = TexHLPQ_A;
};

texture TexHLPQ_B
{
    Width = APL_HL_WIDTH;
    Height = APL_HL_HEIGHT;
    Format = R16F;
};
sampler SamplerHLPQ_B
{
    Texture = TexHLPQ_B;
    AddressU = CLAMP;
    AddressV = CLAMP;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<float> StorageHLPQ_B
{
    Texture = TexHLPQ_B;
};
#endif

// Dedicated POINT sampler for exact 1-texel BackBuffer reads (used by Main_Boost & HDR Neural Sharpening).
sampler SamplerBackBufferPoint
{
    Texture = ReShade::BackBufferTex;
    AddressU = CLAMP;
    AddressV = CLAMP;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};

#if HDR_PIPELINE_COMPILED
// 16x16 R32F previous-frame coarse luma snapshot for FrameGen-safe neural sharpen motion boost (1 KB VRAM).
texture TexNeuralMotionPrev
{
    Width = 16;
    Height = 16;
    Format = R32F;
};
storage2D<float> StorageNeuralMotionPrev
{
    Texture = TexNeuralMotionPrev;
};

// 3x1 R32I wall-clock state: [0,0]=initialized flag, [1,0]=last sample ms, [2,0]=last smoothing integration ms.
texture TexNeuralMotionClock
{
    Width = 3;
    Height = 1;
    Format = R32I;
};
storage2D<int> StorageNeuralMotionClock
{
    Texture = TexNeuralMotionClock;
};

// 4x1 R32F motion state: [0,0]=smoothed motion [0,1], [1,0]=prev mean luma, [2,0]=panTarget, [3,0]=est ms/frame.
texture TexNeuralMotionState
{
    Width = 4;
    Height = 1;
    Format = R32F;
};
sampler SamplerNeuralMotionState
{
    Texture = TexNeuralMotionState;
    AddressU = CLAMP;
    AddressV = CLAMP;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};
storage2D<float> StorageNeuralMotionState
{
    Texture = TexNeuralMotionState;
};
#endif


#if ENABLE_APL_GRAPH


#define GRAPH_CURVE_SAMPLES 64

// Graph curve rows: remapped signal, predicted output, measured output, reference.


#define GCURVE_REMAPPED  0
#define GCURVE_CORRECTED 1
#define GCURVE_MEASURED  2
#define GCURVE_BT2390REF 3

texture TexGraphParams
{
    Width = 1;
    Height = 1;
    Format = RGBA32F;
};
sampler SamplerGraphParams
{
    Texture = TexGraphParams;
};


// Per-sample graph projection: remapped nits, predicted output, solved APL, valid flag.
texture TexGraphProjection
{
    Width  = GRAPH_CURVE_SAMPLES;
    Height = 1;
    Format = RGBA32F;
};
sampler SamplerGraphProjection
{
    Texture   = TexGraphProjection;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};


// Screen-space line segments for the four graph curves.
texture TexGraphCurves
{
    Width  = GRAPH_CURVE_SAMPLES;
    Height = 4;
    Format = RGBA32F;
};
sampler SamplerGraphCurves
{
    Texture   = TexGraphCurves;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};


#define GRAPH_LINE_COUNT 32
// Screen-space grid, tick, and identity-line segments.
texture TexGraphLines
{
    Width  = GRAPH_LINE_COUNT;
    Height = 1;
    Format = RGBA32F;
};
sampler SamplerGraphLines
{
    Texture   = TexGraphLines;
    MinFilter = POINT;
    MagFilter = POINT;
    MipFilter = POINT;
};

#endif



// ============================================================================
// 5. COLOR SCIENCE, PQ / EOTF, LUT & ROLL-OFF MATH
// ============================================================================

// Color/PQ math (GetLuma*, PQToLinear*, LinearToPQBT2100, NitsToPQ) lives in shared core.

float3 PQFrameLUT_ToNits(float3 pq)
{
    float3 u = saturate(pq) * (1023.0 / 1024.0) + (0.5 / 1024.0);
    return float3(
        tex2Dlod(SamplerPQFrameNits, float4(u.r, 0.5, 0.0, 0.0)).r,
        tex2Dlod(SamplerPQFrameNits, float4(u.g, 0.5, 0.0, 0.0)).r,
        tex2Dlod(SamplerPQFrameNits, float4(u.b, 0.5, 0.0, 0.0)).r
    );
}

float3 PQFrameLUT_Boosted(float3 pq)
{
    float3 u = saturate(pq) * (1023.0 / 1024.0) + (0.5 / 1024.0);
    return float3(
        tex2Dlod(SamplerPQFrameBoost, float4(u.r, 0.5, 0.0, 0.0)).r,
        tex2Dlod(SamplerPQFrameBoost, float4(u.g, 0.5, 0.0, 0.0)).r,
        tex2Dlod(SamplerPQFrameBoost, float4(u.b, 0.5, 0.0, 0.0)).r
    );
}

// APL_MODE_* constants live in shared core.
int ResolveDetectedColorSpaceMode()
{
#if BUFFER_COLOR_SPACE == 2
    return APL_MODE_SCRGB;
#elif BUFFER_COLOR_SPACE == 3
    return APL_MODE_PQ;
#elif BUFFER_COLOR_SPACE == 1
    return APL_MODE_SDR;
#else
    // Some RenoDX + Frame Generation hooks report BUFFER_COLOR_SPACE == 0 (unknown)
    // even on 10-bit PQ or 16-bit scRGB HDR swapchains; infer from backbuffer bit depth.
    #if BUFFER_COLOR_BIT_DEPTH == 16
        return APL_MODE_SCRGB;
    #elif BUFFER_COLOR_BIT_DEPTH == 10
        return APL_MODE_PQ;
    #else
        return APL_MODE_UNKNOWN;
    #endif
#endif
}

int ResolveEffectiveAPLInputMode()
{
    return (APLInputMode == 0)
        ? APL_MODE_SCRGB
        : ((APLInputMode == 1) ? APL_MODE_PQ : ResolveDetectedColorSpaceMode());
}

bool IsShaderActiveForInputMode()
{
    return ResolveEffectiveAPLInputMode() < APL_MODE_SDR;
}

bool IsEOTFBoostActive()
{
    return EnableEOTFBoost && IsShaderActiveForInputMode();
}

bool IsNearBlackLiftActive()
{
#if ENABLE_NEAR_BLACK_LIFT
    return IsEOTFBoostActive() && EnableNearBlackLift && (NearBlackLiftNits > 1e-6);
#else
    return false;
#endif
}

float EffectiveNearBlackLiftRangeNits()
{
    // Enforce >= 2x lift amount so near-black lift never folds backward on the curve.
    return max(NearBlackLiftRangeNits, max(NearBlackLiftNits * 2.0, 0.5));
}

bool NeedsAPLProcessing()
{
    return IsShaderActiveForInputMode() && (EnableEOTFBoost || ShowOSD);
}

// Screenshot exclusion uses ShouldBypassForScreenshot().


// PQ_BLACK & ComputeBT2390ShapedKneeStart live in shared core.

#if ENABLE_APL_GRAPH
float ApplyBT2390EETFToPQWithShape(float inputPQ, float sourcePeakNits, float targetPeakNits, float shapeControl)
{
    float safeSourcePeakNits = max(sourcePeakNits, 1e-4);
    float safeTargetPeakNits = max(targetPeakNits, 0.0);
    float result = saturate(inputPQ);

    if (safeTargetPeakNits <= 0.0)
    {
        result = PQ_BLACK;
    }
    else if (safeTargetPeakNits < safeSourcePeakNits - 1e-4)
    {
        float sourceBlackPQ = PQ_BLACK;
        float sourceWhitePQ = max(NitsToPQ(safeSourcePeakNits), sourceBlackPQ + 1e-6);
        float targetWhitePQ = min(NitsToPQ(safeTargetPeakNits), sourceWhitePQ - 1e-6);

        float pqRange = max(sourceWhitePQ - sourceBlackPQ, 1e-6);
        float e1 = saturate((saturate(inputPQ) - sourceBlackPQ) / pqRange);
        float maxLum = saturate((targetWhitePQ - sourceBlackPQ) / pqRange);

        if (maxLum < 1.0 - 1e-6)
        {
            float kneeStart = ComputeBT2390ShapedKneeStart(maxLum, shapeControl);
            float e2 = e1;

            if (e1 >= kneeStart)
            {
                float shoulderSpan = max(1.0 - kneeStart, 1e-6);
                float compressionSpan = max(maxLum - kneeStart, 1e-6);
                float u = saturate((e1 - kneeStart) / shoulderSpan);
                float shoulderPower = max(shoulderSpan / compressionSpan, 1.0);

                e2 = kneeStart + compressionSpan * (1.0 - pow(1.0 - u, shoulderPower));
            }
            result = saturate(e2 * pqRange + sourceBlackPQ);
        }
    }

    return result;
}

float ApplyBT2390EETFToNitsWithShape(float inputNits, float sourcePeakNits, float targetPeakNits, float shapeExponent)
{
    float safeInputNits = max(inputNits, 0.0);
    float outputPQ = ApplyBT2390EETFToPQWithShape(NitsToPQ(safeInputNits), sourcePeakNits, targetPeakNits, shapeExponent);
    return max(PQToLinearScalar(outputPQ) * 10000.0, 0.0);
}

float ApplyBT2390EETFToNits(float inputNits, float sourcePeakNits, float targetPeakNits)
{
    return ApplyBT2390EETFToNitsWithShape(inputNits, sourcePeakNits, targetPeakNits, 1.0);
}

float GetDigit(int digit, float2 uv)
{
    float result = 0.0;
    if (uv.x >= 0.0 && uv.x < 1.0 && uv.y >= 0.0 && uv.y < 1.0)
    {
        int patterns[10] = { 31599, 9362, 29671, 29391, 23497, 31183, 31215, 29257, 31727, 31695 };
        int num = patterns[clamp(digit, 0, 9)];
        int x = clamp(int(uv.x * 3.0), 0, 2);
        int y = clamp(int((1.0 - uv.y) * 5.0), 0, 4);
        result = float((uint(num) >> uint(x + y * 3)) & 1u);
    }
    return result;
}
#endif


// Remap01, SegmentLerp & FindCompAPLIndex live in shared core.

int FindGraphAPLIndex(float aplPct)
{
    int idx = 0;
    [unroll]
    for (int i = 0; i < GRAPH_APL_COUNT - 1; ++i)
        idx += int(step(GRAPH_APL_POINTS[i + 1], aplPct));
    return min(idx, GRAPH_APL_COUNT - 2);
}

// FindPerAPLStrengthIndex lives in shared core.

float ApplyCompensationFreezeAPL(float aplPct)
{
    float freezeAPL = CompensationFreezeAPLPercent;
    if (freezeAPL > 0.0)
        aplPct = min(aplPct, freezeAPL);

    return aplPct;
}

float LookupMeasuredComp1D(float aplPct)
{
    return LookupMeasuredComp1DCore(aplPct, CompensationFreezeAPLPercent);
}

#if PER_APL_BOOST_STRENGTH_ENABLE
float GetPerAPLBoostStrengthAtIndex(int idx)
{
    return GetPerAPLBoostStrengthCore(
        idx,
        float4(APLBoostStrength03, APLBoostStrength05, APLBoostStrength07, APLBoostStrength10),
        float4(APLBoostStrength14, APLBoostStrength18, APLBoostStrength22, APLBoostStrength25),
        float4(APLBoostStrength35, APLBoostStrength50, APLBoostStrength75, APLBoostStrength100)
    );
}

float LookupPerAPLBoostStrength(float aplPct)
{
    return LookupPerAPLBoostStrengthCore(
        aplPct,
        MaxAPLBoostStrength,
        EnablePerAPLBoostStrength,
        float4(APLBoostStrength03, APLBoostStrength05, APLBoostStrength07, APLBoostStrength10),
        float4(APLBoostStrength14, APLBoostStrength18, APLBoostStrength22, APLBoostStrength25),
        float4(APLBoostStrength35, APLBoostStrength50, APLBoostStrength75, APLBoostStrength100)
    );
}
#endif

float ComputeSceneBoostStrength(float currentAPL)
{
#if PER_APL_BOOST_STRENGTH_ENABLE
    return ComputeSceneBoostStrengthCore(
        currentAPL,
        MaxAPLBoostStrength,
        EnablePerAPLBoostStrength,
        float4(APLBoostStrength03, APLBoostStrength05, APLBoostStrength07, APLBoostStrength10),
        float4(APLBoostStrength14, APLBoostStrength18, APLBoostStrength22, APLBoostStrength25),
        float4(APLBoostStrength35, APLBoostStrength50, APLBoostStrength75, APLBoostStrength100)
    );
#else
    return max(MaxAPLBoostStrength, 0.0);
#endif
}

float ComputeLowAPLLiftLog2(float currentAPL)
{
#if !ENABLE_LOW_APL_LIFT
    return 0.0;
#else
    return ComputeLowAPLLiftLog2Core(currentAPL, LowAPLLift, LowAPLLiftCutoffPercent);
#endif
}

float ComputeSceneLogGainFromAPL(float currentAPL)
{
#if PER_APL_BOOST_STRENGTH_ENABLE
    bool perAplEnabled = EnablePerAPLBoostStrength;
    float4 s03_10 = float4(APLBoostStrength03, APLBoostStrength05, APLBoostStrength07, APLBoostStrength10);
    float4 s14_25 = float4(APLBoostStrength14, APLBoostStrength18, APLBoostStrength22, APLBoostStrength25);
    float4 s35_100 = float4(APLBoostStrength35, APLBoostStrength50, APLBoostStrength75, APLBoostStrength100);
#else
    bool perAplEnabled = false;
    float4 s03_10 = float4(1.0, 1.0, 1.0, 1.0);
    float4 s14_25 = float4(1.0, 1.0, 1.0, 1.0);
    float4 s35_100 = float4(1.0, 1.0, 1.0, 1.0);
#endif
#if ENABLE_LOW_APL_LIFT
    float lift = LowAPLLift;
    float liftCutoff = LowAPLLiftCutoffPercent;
#else
    float lift = 1.0;
    float liftCutoff = 3.0;
#endif
    return ComputeSceneLogGainFromAPLCore(
        currentAPL,
        CompensationFreezeAPLPercent,
        MaxAPLBoostStrength,
        perAplEnabled,
        s03_10, s14_25, s35_100,
        lift,
        liftCutoff
    );
}

float ComputeCandidateMaxLogGain()
{
#if PER_APL_BOOST_STRENGTH_ENABLE
    bool perAplEnabled = EnablePerAPLBoostStrength;
    float4 s03_10 = float4(APLBoostStrength03, APLBoostStrength05, APLBoostStrength07, APLBoostStrength10);
    float4 s14_25 = float4(APLBoostStrength14, APLBoostStrength18, APLBoostStrength22, APLBoostStrength25);
    float4 s35_100 = float4(APLBoostStrength35, APLBoostStrength50, APLBoostStrength75, APLBoostStrength100);
#else
    bool perAplEnabled = false;
    float4 s03_10 = float4(1.0, 1.0, 1.0, 1.0);
    float4 s14_25 = float4(1.0, 1.0, 1.0, 1.0);
    float4 s35_100 = float4(1.0, 1.0, 1.0, 1.0);
#endif
#if ENABLE_LOW_APL_LIFT
    float lift = LowAPLLift;
#else
    float lift = 1.0;
#endif
    return ComputeCandidateMaxLogGainCore(
        CompensationFreezeAPLPercent,
        MaxAPLBoostStrength,
        perAplEnabled,
        s03_10, s14_25, s35_100,
        lift
    );
}

float ComputeRollOffAnchorBoostedNitsFromSceneLogGain(float sceneLogGain)
{
    float rollOffEndNits = max(BoostRollOff, 0.0);
    return (rollOffEndNits <= 0.0) ? 0.0 : (max(rollOffEndNits, 1e-4) * exp2(sceneLogGain));
}

float4 ComputeBoostRolloffParamsFromSceneLogGain(float sceneLogGain)
{
    return ComputeBoostRolloffParamsCore(sceneLogGain, BoostRollOff, BoostRollOffShape);
}

float4 LoadCandidateBoostParams(int candidateIndex)
{
    int idx = clamp(candidateIndex, 1, 3);
    float u = (float(idx) - 0.5) / 3.0;
    return tex2Dlod(SamplerCandidateBoostParams, float4(u, 0.5, 0.0, 0.0));
}

// ApplyBT2390EETFToNitsWithPrecomputedParams & ComputeBoostedLumaNitsFromPrecomputedParams live in shared core.

#if !STRIP_HIGHLIGHT_PASSES
// 4-tap Joint Bilateral Upsample from half-res base PQ layer (halo-free at full-res edges).
float SampleHighlightBasePQ(int2 pixelCoord, float origPQ)
{
    float2 fh = (float2(pixelCoord) - 0.5) * 0.5;
    float2 p0 = clamp(floor(fh), 0.0.xx, float2(APL_HL_WIDTH - 1, APL_HL_HEIGHT - 1));
    float2 f = saturate(fh - p0);

    // GatherRed order: .x=(p0.x, p0.y+1), .y=(p0.x+1, p0.y+1), .z=(p0.x+1, p0.y), .w=(p0.x, p0.y).
    float2 gatherUV = (p0 + 1.0) / float2(APL_HL_WIDTH, APL_HL_HEIGHT);
    float4 s = tex2DgatherR(SamplerHLPQ_A, gatherUV);

    float sigmaR = max(HIGHLIGHT_DETAIL_EDGE_SIGMA, 0.005);
    float inv2R2Log2 = 0.72134752 / (sigmaR * sigmaR);
    float4 d = s - origPQ.xxxx;
    float4 bw = float4(
        (1.0 - f.x) * f.y,
        f.x * f.y,
        f.x * (1.0 - f.y),
        (1.0 - f.x) * (1.0 - f.y)
    );
    float4 w = bw * exp2(-(d * d) * inv2R2Log2);
    float sumW = dot(w, 1.0.xxxx);
    return (sumW > 1e-6) ? (dot(s, w) / sumW) : origPQ;
}

bool IsHighlightDetailActive(float4 boostParams, bool allowHighlightDetail)
{
    return allowHighlightDetail
        && IsEOTFBoostActive()
        && (BoostMode != 0)
        && (HighlightContrastStrength > 0.01)
        && (BoostRollOff > 0.0)
        && (boostParams.r > 1.000001)
        && (boostParams.g > 0.0);
}
#endif

// Compute boosted luminance with optional edge-aware local highlight detail recovery
// gated strictly by the analytical BT.2390 roll-off compression (1 - slope).
// In Fast mode (allowHighlightDetail == false), SampleHighlightBasePQ is dead-stripped.
float ComputeBoostedLumaNitsWithHighlightDetail(
    float inputLumaNits,
    float sharpenDeltaPQ,
    float4 boostParams,
    float boostedKneeNits,
    int2 pixelCoord,
    float4 rolloffMeta,
    bool allowHighlightDetail)
{
    float safeInputLumaNits = max(inputLumaNits, 0.0);
    float fullyBoostedNits = safeInputLumaNits * max(boostParams.r, 0.0);
    float pqRange = boostParams.g;
    float result = fullyBoostedNits;

    if (pqRange > 0.0 && fullyBoostedNits > boostedKneeNits)
    {
        float fullyBoostedPQ = NitsToPQ(fullyBoostedNits);
        float kneeStart = rolloffMeta.x;
        float e1 = saturate((fullyBoostedPQ - PQ_BLACK) / pqRange);

        if (e1 >= kneeStart)
        {
            float shoulderSpan = rolloffMeta.y;
            float compressionSpan = rolloffMeta.z;
            float u = saturate((e1 - kneeStart) / shoulderSpan);
            float shoulderPower = rolloffMeta.w;
            float oneMinusU = max(1.0 - u, 0.0);

            // Exact analytical derivative de2/de1 = (1 - u)^(shoulderPower - 1).
            float slope = pow(oneMinusU, max(shoulderPower - 1.0, 0.0));
            float e2 = kneeStart + compressionSpan * (1.0 - oneMinusU * slope);
            float rolledOffPQ = saturate(e2 * pqRange + PQ_BLACK);

#if STRIP_HIGHLIGHT_PASSES
            result = max(PQToLinearScalar(rolledOffPQ) * 10000.0, safeInputLumaNits);
#else
            if (!IsHighlightDetailActive(boostParams, allowHighlightDetail))
            {
                result = max(PQToLinearScalar(rolledOffPQ) * 10000.0, safeInputLumaNits);
            }
            else
            {
                float origPQ = NitsToPQ(safeInputLumaNits);
                if (rolledOffPQ <= origPQ)
                {
                    result = safeInputLumaNits;
                }
                else
                {
                    float compression = saturate(1.0 - slope);
                    if (compression > 1e-4)
                    {
                        float guidePQ = saturate(origPQ - sharpenDeltaPQ);
                        float basePQ = SampleHighlightBasePQ(pixelCoord, guidePQ);
                        float detailPQ = clamp(guidePQ - basePQ, -0.06, 0.06);
                        float recoveryStrength = max(HighlightContrastStrength, 0.0) * 0.01;

                        float rollOffCeilingPQ = saturate((kneeStart + compressionSpan) * pqRange + PQ_BLACK);
                        float ceilingPQ = max(origPQ, rollOffCeilingPQ);
                        rolledOffPQ = clamp(rolledOffPQ + recoveryStrength * compression * detailPQ, origPQ, ceilingPQ);
                    }
                    result = max(PQToLinearScalar(rolledOffPQ) * 10000.0, safeInputLumaNits);
                }
            }
#endif
        }
    }
    return result;
}

// Max3, ComputeMaxHuePreservingScale, SoftLimitBoostScaleFull & ConvertScRGBRec709ToRec2020 live in shared core.
float SoftLimitBoostScale(float desiredScale, float maxScale, float kneeFraction)
{
    return SoftLimitBoostScaleCore(desiredScale, maxScale, kneeFraction, ColorPreservingBoostPercent);
}

float ComputeNearBlackLiftScale(float lumaNits)
{
#if !ENABLE_NEAR_BLACK_LIFT
    return 1.0;
#else
    return ComputeNearBlackLiftScaleCore(lumaNits, IsNearBlackLiftActive(), NearBlackLiftNits, NearBlackLiftRangeNits);
#endif
}

float ApplyNearBlackLiftToLumaNits(float lumaNits)
{
#if !ENABLE_NEAR_BLACK_LIFT
    return max(lumaNits, 0.0);
#else
    return ApplyNearBlackLiftToLumaNitsCore(lumaNits, IsNearBlackLiftActive(), NearBlackLiftNits, NearBlackLiftRangeNits);
#endif
}

float3 ApplyNearBlackLift(float3 color, float liftRangePQ)
{
#if !ENABLE_NEAR_BLACK_LIFT
    return color;
#else
    float3 result = color;
    if (IsNearBlackLiftActive())
    {
        float rangeNits = EffectiveNearBlackLiftRangeNits();

        if (ResolveEffectiveAPLInputMode() == APL_MODE_PQ)
        {
            if (min(color.r, min(color.g, color.b)) < liftRangePQ && Max3(color) > PQ_BLACK)
            {
                float3 nits = PQToLinearBT2100(saturate(color)) * 10000.0;
                float luma = GetLuma2020(nits);
                if (luma > 0.0 && luma < rangeNits)
                {
                    float liftScale = ComputeNearBlackLiftScale(luma);
                    result = LinearToPQBT2100(saturate(max(nits * liftScale, 0.0) / 10000.0));
                }
            }
        }
        else
        {
            float lumaNits = GetSafeScRGBLuma709(color) * max(SIGNAL_REFERENCE_NITS, 1.0);
            if (lumaNits > 0.0 && lumaNits < rangeNits)
                result = ScaleScRGBSubRec2020Safe(color, ComputeNearBlackLiftScale(lumaNits));
        }
    }
    return result;
#endif
}

float3 ApplyHDRBrightnessBoost(
    float3 color,
    float sharpenDeltaPQ,
    float4 boostParams,
    float boostedKneeNits,
    float4 fastLutMeta,
    float shadowFloorPQ,
    float shadowFullPQ,
    int2 pixelCoord,
    float4 rolloffMeta,
    bool allowHighlightDetail)
{
    float3 result = color;
    if (boostParams.r > 1.000001 || boostParams.g > 0.0)
    {
        bool shadowProtectActive = EnableShadowProtection && (ShadowProtectNits > 0.0);
        bool colorPreserveActive = IsColorPreserveEnabled();
        float fastLutMaxPQ = fastLutMeta.x;
        float fastScrgbMaxNits = fastLutMeta.y;
        float cpMaxNits = fastLutMeta.z;

        if (ResolveEffectiveAPLInputMode() == APL_MODE_PQ)
        {
            float3 satColor = saturate(color);
            float max3 = Max3(satColor);
            float min3 = min(satColor.r, min(satColor.g, satColor.b));

            if (max3 <= fastLutMaxPQ && (max3 <= shadowFloorPQ || !shadowProtectActive || min3 >= shadowFullPQ))
            {
                if (max3 > shadowFloorPQ)
                    result = PQFrameLUT_Boosted(satColor);
            }
            else
            {
                float3 linearColorNits = PQFrameLUT_ToNits(satColor);
                float originalLumaNits = max(GetLuma2020(linearColorNits), 0.0);

                if (originalLumaNits > 1e-6 && !(shadowProtectActive && originalLumaNits <= ShadowProtectNits))
                {
                    if (max3 <= fastLutMaxPQ)
                    {
                        float colorScale = boostParams.r;
                        if (shadowProtectActive && originalLumaNits < ShadowProtectNits * 4.0)
                            colorScale = lerp(1.0, colorScale, smoothstep(ShadowProtectNits, ShadowProtectNits * 4.0, originalLumaNits));
                        result = LinearToPQBT2100(saturate(max(linearColorNits * colorScale, 0.0) / 10000.0));
                    }
                    else
                    {
                        float boostedLumaNits = ComputeBoostedLumaNitsWithHighlightDetail(
                            originalLumaNits, sharpenDeltaPQ, boostParams, boostedKneeNits, pixelCoord, rolloffMeta, allowHighlightDetail);
                        float colorScale = boostedLumaNits / originalLumaNits;

                        if (shadowProtectActive)
                        {
                            float shadowMask = smoothstep(ShadowProtectNits, ShadowProtectNits * 4.0, originalLumaNits);
                            colorScale = lerp(1.0, colorScale, shadowMask);
                        }

                        float3 boostedColorNits = linearColorNits * colorScale;
                        if (colorPreserveActive)
                        {
                            float outputChannelLimitNits = (BoostRollOff > 0.0) ? clamp(BoostRollOff, 1.0, 10000.0) : 10000.0;
                            boostedColorNits = ApplyHighlightColorPreserveRec2020Core(
                                linearColorNits,
                                colorScale,
                                outputChannelLimitNits,
                                max(APLReferenceWhiteNits, 1.0),
                                COLOR_PRESERVING_BOOST_KNEE,
                                ColorPreservingBoostPercent
                            );
                        }

                        result = LinearToPQBT2100(saturate(max(boostedColorNits, 0.0) / 10000.0));
                    }
                }
            }
        }
        else
        {
            float3 linearColor = color;
            float refNits = max(SIGNAL_REFERENCE_NITS, 1.0);
            float originalLumaNits = GetSafeScRGBLuma709(linearColor) * refNits;

            if (originalLumaNits > 1e-6 && !(shadowProtectActive && originalLumaNits <= ShadowProtectNits))
            {
                bool handledFast = false;
                if (fastScrgbMaxNits > 0.0 && originalLumaNits <= fastScrgbMaxNits)
                {
                    bool useFastScrgb = !colorPreserveActive;
                    if (colorPreserveActive)
                    {
                        float3 rec2020Color = ConvertScRGBRec709ToRec2020(linearColor);
                        useFastScrgb = (Max3(rec2020Color) * refNits <= cpMaxNits);
                    }
                    if (useFastScrgb)
                    {
                        float fastScale = ComputeScRGBFastScaleCore(originalLumaNits, boostParams.r, shadowProtectActive, ShadowProtectNits);
                        result = ScaleScRGBSubRec2020Safe(linearColor, fastScale);
                        handledFast = true;
                    }
                }

                if (!handledFast)
                {
                    float boostedLumaNits = ComputeBoostedLumaNitsWithHighlightDetail(
                        originalLumaNits, sharpenDeltaPQ, boostParams, boostedKneeNits, pixelCoord, rolloffMeta, allowHighlightDetail);
                    float colorScale = boostedLumaNits / originalLumaNits;

                    if (shadowProtectActive)
                    {
                        float shadowMask = smoothstep(ShadowProtectNits, ShadowProtectNits * 4.0, originalLumaNits);
                        colorScale = lerp(1.0, colorScale, shadowMask);
                    }

                    if (colorPreserveActive)
                    {
                        float outputChannelLimitNits = (BoostRollOff > 0.0) ? clamp(BoostRollOff, 1.0, 10000.0) : 10000.0;
                        float3 safeLin = SanitizeFiniteRGB(linearColor);
                        float3 rec2020Nits = ConvertScRGBRec709ToRec2020(safeLin) * refNits;
                        float3 pos2020 = max(rec2020Nits, float3(0.0, 0.0, 0.0));
                        float3 neg2020 = min(rec2020Nits, float3(0.0, 0.0, 0.0));
                        float3 protected2020 = ApplyHighlightColorPreserveRec2020Core(
                            pos2020,
                            colorScale,
                            outputChannelLimitNits,
                            max(APLReferenceWhiteNits, 1.0),
                            COLOR_PRESERVING_BOOST_KNEE,
                            ColorPreservingBoostPercent
                        );
                        float3 out709 = ConvertScRGBRec2020ToRec709((protected2020 + neg2020) / refNits);
                        if (Min3(rec2020Nits) < -1e-5)
                            out709 = max(out709, min(safeLin, float3(0.0, 0.0, 0.0)));
                        result = out709;
                    }
                    else
                    {
                        result = ScaleScRGBSubRec2020Safe(linearColor, colorScale);
                    }
                }
            }
        }
    }
    return result;
}


// Scalar response used by live APL analysis and graph simulation.
float ComputePostBoostNitsForSample(float lumaNits, float maxChannelNits, float4 boostParams)
{
#if ENABLE_NEAR_BLACK_LIFT
    float liftNits = NearBlackLiftNits;
    float liftRange = NearBlackLiftRangeNits;
#else
    float liftNits = 0.0;
    float liftRange = 10.0;
#endif
    return ComputePostBoostNitsCore(
        lumaNits,
        maxChannelNits,
        boostParams,
        IsEOTFBoostActive(),
        EnableShadowProtection,
        ShadowProtectNits,
        IsColorPreserveEnabled(),
        BoostRollOff,
        APLReferenceWhiteNits,
        ColorPreservingBoostPercent,
        COLOR_PRESERVING_BOOST_KNEE,
        IsNearBlackLiftActive(),
        liftNits,
        liftRange
    );
}

float ComputePostBoostMetricForSample(float lumaNits, float maxChannelNits, float4 boostParams)
{
    return saturate(
        ComputePostBoostNitsForSample(lumaNits, maxChannelNits, boostParams) /
        max(APLReferenceWhiteNits, 1.0)
    );
}


// EvaluateDisplayAPLResponseFromLogNodes & SolveClosedLoopDisplayAPLCore live in shared core.
float SolveClosedLoopDisplayAPLFromResponseNodes(float rawAPL, float3 responseNodes, float gMax)
{
#if PER_APL_BOOST_STRENGTH_ENABLE
    bool perAplEnabled = EnablePerAPLBoostStrength;
    float4 s03_10 = float4(APLBoostStrength03, APLBoostStrength05, APLBoostStrength07, APLBoostStrength10);
    float4 s14_25 = float4(APLBoostStrength14, APLBoostStrength18, APLBoostStrength22, APLBoostStrength25);
    float4 s35_100 = float4(APLBoostStrength35, APLBoostStrength50, APLBoostStrength75, APLBoostStrength100);
#else
    bool perAplEnabled = false;
    float4 s03_10 = float4(1.0, 1.0, 1.0, 1.0);
    float4 s14_25 = float4(1.0, 1.0, 1.0, 1.0);
    float4 s35_100 = float4(1.0, 1.0, 1.0, 1.0);
#endif
#if ENABLE_LOW_APL_LIFT
    float lift = LowAPLLift;
    float cutoff = LowAPLLiftCutoffPercent;
#else
    float lift = 1.0;
    float cutoff = 3.0;
#endif
    return SolveClosedLoopDisplayAPLCore(
        rawAPL, responseNodes, gMax,
        CompensationFreezeAPLPercent, MaxAPLBoostStrength, perAplEnabled,
        s03_10, s14_25, s35_100,
        lift, cutoff,
        0.0
    );
}


float SolveUniformSceneDisplayAPL(float rawAPL)
{
    float safeRawAPL = saturate(rawAPL);
    float result = safeRawAPL;

    if (safeRawAPL > 1e-6 && EnableEOTFBoost)
    {
        float gMax = ComputeCandidateMaxLogGain();
        if (gMax > 1e-6)
        {
            float representativeNits = safeRawAPL * max(APLReferenceWhiteNits, 1.0);
            float3 responseNodes;

            [unroll]
            for (int k = 1; k <= 3; ++k)
            {
                responseNodes[k - 1] = ComputePostBoostMetricForSample(
                    representativeNits,
                    representativeNits,
                    LoadCandidateBoostParams(k)
                );
            }
            result = SolveClosedLoopDisplayAPLFromResponseNodes(safeRawAPL, responseNodes, gMax);
        }
    }

    return result;
}


// ============================================================================
// 6. OPTIONAL DEBUG GRAPH SIMULATION & RENDERING
// ============================================================================

#if ENABLE_APL_GRAPH
static const int GRAPH_WINDOW_MODE_50  = 1;
static const int GRAPH_WINDOW_MODE_25  = 2;
static const int GRAPH_WINDOW_MODE_15  = 3;
static const int GRAPH_WINDOW_MODE_10  = 4;

int FindFullFieldWindowInputIndex(float inputNits)
{
    int idx = FULLFIELD_100_COUNT - 2;
    [loop]
    for (int i = 0; i < FULLFIELD_100_COUNT - 1; ++i)
    {
        if (inputNits < FULLFIELD_100_INPUT_NITS[i + 1])
        {
            idx = i;
            break;
        }
    }
    return idx;
}

int GetFullFieldWindowCountByMode(int mode)
{
    int cnt = FULLFIELD_100_COUNT;
    if (mode == GRAPH_WINDOW_MODE_10) cnt = FULLFIELD_10_COUNT;
    else if (mode == GRAPH_WINDOW_MODE_15) cnt = FULLFIELD_15_COUNT;
    else if (mode == GRAPH_WINDOW_MODE_25) cnt = FULLFIELD_25_COUNT;
    else if (mode == GRAPH_WINDOW_MODE_50) cnt = FULLFIELD_50_COUNT;
    return cnt;
}

float GetFullFieldWindowScaleByMode(int mode)
{
    float s = 1.00;
    if (mode == GRAPH_WINDOW_MODE_10) s = 0.10;
    else if (mode == GRAPH_WINDOW_MODE_15) s = 0.15;
    else if (mode == GRAPH_WINDOW_MODE_25) s = 0.25;
    else if (mode == GRAPH_WINDOW_MODE_50) s = 0.50;
    return s;
}

float GetFullFieldMeasuredNitsByModeAndIndex(int mode, int idx)
{
    float v = FULLFIELD_100_MEASURED_NITS[idx];
    if (mode == GRAPH_WINDOW_MODE_10) v = FULLFIELD_10_MEASURED_NITS[idx];
    else if (mode == GRAPH_WINDOW_MODE_15) v = FULLFIELD_15_MEASURED_NITS[idx];
    else if (mode == GRAPH_WINDOW_MODE_25) v = FULLFIELD_25_MEASURED_NITS[idx];
    else if (mode == GRAPH_WINDOW_MODE_50) v = FULLFIELD_50_MEASURED_NITS[idx];
    return v;
}

float SampleMeasuredOutputNitsFullFieldByMode(int mode, float targetNits)
{
    float clampedNits = clamp(targetNits, FULLFIELD_100_INPUT_NITS[0], FULLFIELD_100_INPUT_NITS[FULLFIELD_100_COUNT - 1]);
    int i0 = FindFullFieldWindowInputIndex(clampedNits);
    int i1 = min(i0 + 1, GetFullFieldWindowCountByMode(mode) - 1);

    return SegmentLerp(
        clampedNits,
        FULLFIELD_100_INPUT_NITS[i0], GetFullFieldMeasuredNitsByModeAndIndex(mode, i0),
        FULLFIELD_100_INPUT_NITS[i1], GetFullFieldMeasuredNitsByModeAndIndex(mode, i1)
    );
}

float GetFullFieldMeasuredMaxInputNitsByMode(int mode)
{
    return FULLFIELD_100_INPUT_NITS[GetFullFieldWindowCountByMode(mode) - 1];
}

float GetFullFieldMeasuredMaxOutputNitsByMode(int mode)
{
    int count = GetFullFieldWindowCountByMode(mode);
    float maxMeasuredNits = 0.0;

    [loop]
    for (int i = 0; i < count; ++i)
        maxMeasuredNits = max(maxMeasuredNits, GetFullFieldMeasuredNitsByModeAndIndex(mode, i));

    return maxMeasuredNits;
}


// Simulate a grayscale window on black with the live solver.
float4 ComputeFullFieldLiveProjectionByMode(int mode, float inputNits)
{
    float safeInputNits = max(inputNits, 0.0);
    float windowFraction = saturate(GetFullFieldWindowScaleByMode(mode));
    float referenceWhite = max(APLReferenceWhiteNits, 1.0);


    float rawWindowMetric = saturate(safeInputNits / referenceWhite);
    float rawAPL = saturate(windowFraction * rawWindowMetric);
    float displayAPL = rawAPL;
    float remappedSignalNits = safeInputNits;

    if (EnableEOTFBoost && rawAPL > 1e-6)
    {
        float gMax = ComputeCandidateMaxLogGain();

        if (gMax > 1e-6)
        {
            float3 responseNodes = rawAPL.xxx;

            [unroll]
            for (int k = 1; k <= 3; ++k)
            {
                float4 candidateParams = LoadCandidateBoostParams(k);
                float brightPixelMetric = ComputePostBoostMetricForSample(
                    safeInputNits,
                    safeInputNits,
                    candidateParams
                );


                responseNodes[k - 1] = saturate(windowFraction * brightPixelMetric);
            }

            displayAPL = SolveClosedLoopDisplayAPLFromResponseNodes(rawAPL, responseNodes, gMax);
        }

        float sceneLogGain = ComputeSceneLogGainFromAPL(displayAPL);
        float4 liveBoostParams = ComputeBoostRolloffParamsFromSceneLogGain(sceneLogGain);
        remappedSignalNits = ComputePostBoostNitsForSample(
            safeInputNits,
            safeInputNits,
            liveBoostParams
        );
    }
    else if (EnableEOTFBoost)
    {
        remappedSignalNits = ApplyNearBlackLiftToLumaNits(safeInputNits);
    }

    float predictedMeasuredOutputNits = SampleMeasuredOutputNitsFullFieldByMode(mode, remappedSignalNits);
    return float4(remappedSignalNits, predictedMeasuredOutputNits, displayAPL, 1.0);
}

float GraphTableComp2D(int aplIdx, int nitIdx)
{
    return GRAPH_COMP_TABLE_2D[aplIdx * NIT_COUNT + nitIdx];
}

float GetGraphMeasuredMaxInputNits()
{
    return NIT_POINTS[NIT_COUNT - 1];
}

int FindNitIndex(float inputNits)
{
    int idx = NIT_COUNT - 2;
    [loop]
    for (int i = 0; i < NIT_COUNT - 1; ++i)
    {
        if (inputNits < NIT_POINTS[i + 1])
        {
            idx = i;
            break;
        }
    }
    return idx;
}

float LookupGraphCompForAPLRow2D(int aplIdx, float inputNits)
{
    float clampedNits = clamp(inputNits, NIT_POINTS[0], NIT_POINTS[NIT_COUNT - 1]);
    int n0 = FindNitIndex(clampedNits);
    int n1 = min(n0 + 1, NIT_COUNT - 1);

    return SegmentLerp(
        clampedNits,
        NIT_POINTS[n0], GraphTableComp2D(aplIdx, n0),
        NIT_POINTS[n1], GraphTableComp2D(aplIdx, n1)
    );
}

float LookupMeasuredComp2DGraph(float aplPct, float inputNits)
{
    float clampedAPL = clamp(aplPct, GRAPH_APL_POINTS[0], GRAPH_APL_POINTS[GRAPH_APL_COUNT - 1]);
    int a0 = FindGraphAPLIndex(clampedAPL);
    int a1 = min(a0 + 1, GRAPH_APL_COUNT - 1);

    return SegmentLerp(
        clampedAPL,
        GRAPH_APL_POINTS[a0], LookupGraphCompForAPLRow2D(a0, inputNits),
        GRAPH_APL_POINTS[a1], LookupGraphCompForAPLRow2D(a1, inputNits)
    );
}

float SampleRealMeasuredOutputNitsForAPL(float aplPct, float targetNits)
{
    float comp = max(LookupMeasuredComp2DGraph(aplPct, targetNits), 1e-6);
    return targetNits / comp;
}

float GetAPLMaxMeasuredNits(float aplPct)
{
    float maxMeasured = 0.0;

    [loop]
    for (int i = 0; i < NIT_COUNT; ++i)
    {
        float targetNits = NIT_POINTS[i];
        maxMeasured = max(maxMeasured, SampleRealMeasuredOutputNitsForAPL(aplPct, targetNits));
    }

    return maxMeasured;
}

float SampleCorrectedOutputNitsForAPL(float aplPct, float boostedTargetNits, float maxMeasuredNits)
{
    float comp = max(LookupMeasuredComp2DGraph(aplPct, boostedTargetNits), 1e-6);
    return min(boostedTargetNits / comp, maxMeasuredNits);
}


float ApplyGraphInputSignalLimitNits(float inputNits)
{
    float safeInputNits = max(inputNits, 0.0);
    return (GraphInputSignalLimitNits > 0.0) ? min(safeInputNits, GraphInputSignalLimitNits) : safeInputNits;
}

float ComputeGraphCurveMeasuredRawOutputNits(bool useFullFieldWindowProjection, int fullFieldWindowMode, float graphRawAPLPercent, float inputNits)
{
    float limitedInputNits = ApplyGraphInputSignalLimitNits(inputNits);
    float result = 0.0;
    if (useFullFieldWindowProjection)
        result = SampleMeasuredOutputNitsFullFieldByMode(fullFieldWindowMode, limitedInputNits);
    else
        result = SampleRealMeasuredOutputNitsForAPL(graphRawAPLPercent, limitedInputNits);
    return result;
}

float ComputeBT2390ReferenceOutputNits(float inputNits, float sourcePeakNits, float targetPeakNits)
{
    return ApplyBT2390EETFToNits(inputNits, sourcePeakNits, targetPeakNits);
}

float GraphAxisCoordinateWithPQMax(float nits, float axisMaxNits, float axisMaxPQ)
{
    float safeNits = max(nits, 0.0);
    float safeAxisMaxNits = max(axisMaxNits, 1.0);
    return GraphUsePQSpace
        ? (NitsToPQ(safeNits) / max(axisMaxPQ, 1e-6))
        : (safeNits / safeAxisMaxNits);
}

float GraphTickValueFromFractionWithPQMax(float frac, float axisMaxNits, float axisMaxPQ)
{
    float safeAxisMaxNits = max(axisMaxNits, 1e-6);
    float safeFrac = saturate(frac);
    float result = safeAxisMaxNits * safeFrac;
    if (GraphUsePQSpace)
    {
        float tickPQ = axisMaxPQ * safeFrac;
        result = max(PQToLinearScalar(tickPQ) * 10000.0, 0.0);
    }
    return result;
}

float GraphSampleNitsFromFraction(float frac, float axisMaxNits, float axisMaxPQ)
{
    return GraphTickValueFromFractionWithPQMax(frac, axisMaxNits, axisMaxPQ);
}

float2 ToGraphPointWithPQMax(float2 graphPos, float2 graphSize, float axisMaxNits, float axisMaxPQ, float xNits, float yNits)
{
    float nx = saturate(GraphAxisCoordinateWithPQMax(xNits, axisMaxNits, axisMaxPQ));
    float ny = GraphAxisCoordinateWithPQMax(yNits, axisMaxNits, axisMaxPQ);
    return graphPos + float2(nx * graphSize.x, (1.0 - ny) * graphSize.y);
}

float DistanceToSegment(float2 p, float2 a, float2 b, out float h)
{
    float2 pa = p - a;
    float2 ba = b - a;
    float denom = max(dot(ba, ba), 1e-6);
    h = saturate(dot(pa, ba) / denom);
    return length(pa - ba * h);
}

float DrawGraphLine(float2 p, float2 a, float2 b, float thickness)
{
    float pad = thickness * 2.2;
    float2 bbMin = min(a, b) - pad.xx;
    float2 bbMax = max(a, b) + pad.xx;
    float result = 0.0;

    if (p.x >= bbMin.x && p.x <= bbMax.x && p.y >= bbMin.y && p.y <= bbMax.y)
    {
        float h;
        float d = DistanceToSegment(p, a, b, h);
        result = 1.0 - smoothstep(thickness, thickness * 1.8, d);
    }
    return result;
}

float DrawGraphDashedLine(float2 p, float2 a, float2 b, float thickness, float dashCount)
{
    float pad = thickness * 2.2;
    float2 bbMin = min(a, b) - pad.xx;
    float2 bbMax = max(a, b) + pad.xx;
    float result = 0.0;

    if (p.x >= bbMin.x && p.x <= bbMax.x && p.y >= bbMin.y && p.y <= bbMax.y)
    {
        float h;
        float d = DistanceToSegment(p, a, b, h);
        float lineMask = 1.0 - smoothstep(thickness, thickness * 1.8, d);
        float dashMask = step(frac(h * dashCount), 0.55);
        result = lineMask * dashMask;
    }
    return result;
}

float DrawGraphRect(float2 p, float2 minP, float2 maxP, float thickness)
{
    float inside = step(minP.x, p.x) * step(minP.y, p.y) * step(p.x, maxP.x) * step(p.y, maxP.y);
    float left   = 1.0 - smoothstep(thickness, thickness * 1.8, abs(p.x - minP.x));
    float right  = 1.0 - smoothstep(thickness, thickness * 1.8, abs(p.x - maxP.x));
    float top    = 1.0 - smoothstep(thickness, thickness * 1.8, abs(p.y - minP.y));
    float bottom = 1.0 - smoothstep(thickness, thickness * 1.8, abs(p.y - maxP.y));
    return inside * saturate(left + right + top + bottom);
}

int CountDigitsInt(int value)
{
    int v = max(value, 0);
    int digits = 1;
    if (v >= 10000) digits = 5;
    else if (v >= 1000) digits = 4;
    else if (v >= 100) digits = 3;
    else if (v >= 10) digits = 2;
    return digits;
}

float DrawDigitAt(float2 texcoord, float2 topRight, float scale, float aspect, int digit)
{
    float2 uv = texcoord;
    uv.x *= aspect;

    float2 anchor = topRight;
    anchor.x *= aspect;

    uv -= anchor;
    uv.x = -uv.x;

    return GetDigit(digit, uv / scale);
}

float DrawNumberRightAligned(float2 texcoord, float2 topRight, float scale, float aspect, int value)
{
    uint v = uint(max(value, 0));
    int digits = CountDigitsInt(int(v));
    float stepX = (scale * 0.82) / max(aspect, 1e-6);
    float mask = 0.0;

    mask += DrawDigitAt(texcoord, topRight, scale, aspect, int(v % 10u));

    if (digits >= 2)
        mask += DrawDigitAt(texcoord, topRight - float2(stepX, 0.0), scale, aspect, int((v / 10u) % 10u));

    if (digits >= 3)
        mask += DrawDigitAt(texcoord, topRight - float2(stepX * 2.0, 0.0), scale, aspect, int((v / 100u) % 10u));

    if (digits >= 4)
        mask += DrawDigitAt(texcoord, topRight - float2(stepX * 3.0, 0.0), scale, aspect, int((v / 1000u) % 10u));

    if (digits >= 5)
        mask += DrawDigitAt(texcoord, topRight - float2(stepX * 4.0, 0.0), scale, aspect, int((v / 10000u) % 10u));

    return saturate(mask);
}

float DrawNumberCentered(float2 texcoord, float2 centerTop, float scale, float aspect, int value)
{
    int digits = CountDigitsInt(value);
    float stepX = (scale * 0.82) / max(aspect, 1e-6);
    float totalWidth = stepX * float(max(digits - 1, 0));
    float2 topRight = centerTop + float2(totalWidth * 0.5, 0.0);
    return DrawNumberRightAligned(texcoord, topRight, scale, aspect, value);
}

float3 DrawAPLGraphOverlay(float2 texcoord, float3 sceneColor)
{
    float aspect = ReShade::ScreenSize.x / ReShade::ScreenSize.y;
    float2 p = texcoord;
    p.x *= aspect;


    float2 graphPos = float2(0.055 * aspect, 0.48);
    float2 graphSize = float2(0.43 * aspect, 0.44);
    float2 graphMin = graphPos;
    float2 graphMax = graphPos + graphSize;

    float thickness = 0.00105;
    float curveThickness = thickness * 0.95;
    float refThickness = thickness * 0.90;
    float gridThickness = 0.00050;
    float tickThickness = 0.00075;
    float labelScale = 0.014;
    float digitStepScaled = labelScale * 0.82;
    float margin = thickness * 5.0;

    float graphAxisMaxNits = clamp(GraphAxisMaxNits, 1.0, 10000.0);
    bool useFullFieldWindowProjection = GraphUseFullFieldWindowProjection;
    int fullFieldWindowMode = GraphProjectionWindowSize;
    float4 graphParams = tex2Dlod(SamplerGraphParams, float4(0.5, 0.5, 0.0, 0.0));
    float graphMaxMeasuredNits = useFullFieldWindowProjection
        ? GetFullFieldMeasuredMaxOutputNitsByMode(fullFieldWindowMode)
        : graphParams.g;
    float graphAxisMaxPQ = GraphUsePQSpace ? max(graphParams.b, 1e-6) : 0.0;

    float graphXMin = graphMin.x - margin;
    float graphXMax = graphMax.x + margin;

    float xLabelMinX = graphMin.x - labelScale * 2.0;
    float xLabelMaxX = graphMax.x + labelScale * 2.0;
    float xLabelMinY = graphMax.y - margin;
    float xLabelMaxY = graphMax.y + 0.010 + labelScale * 1.25;

    int maxAxisLabelDigits = CountDigitsInt((int)round(graphAxisMaxNits));
    float yLabelAnchorX = graphPos.x - graphSize.x * 0.035;
    float yLabelMinX = yLabelAnchorX - digitStepScaled * (float(maxAxisLabelDigits) + 0.25) - labelScale * 0.35;
    float yLabelMaxX = graphPos.x + margin;
    float yLabelMinY = graphMin.y - labelScale * 0.6;
    float yLabelMaxY = graphMax.y + labelScale * 0.6;

    bool inGraphX = (p.x >= graphXMin && p.x <= graphXMax);
    bool inOuterX = (p.x >= min(yLabelMinX, xLabelMinX) && p.x <= max(graphXMax, xLabelMaxX));

    bool inGraphCore = inOuterX && inGraphX && (p.y >= graphMin.y - margin) && (p.y <= graphMax.y + margin);
    bool inXLabelRegion = inOuterX && (p.x >= xLabelMinX) && (p.x <= xLabelMaxX) && (p.y >= xLabelMinY) && (p.y <= xLabelMaxY);
    bool inYLabelRegion = inOuterX && (p.x >= yLabelMinX) && (p.x <= yLabelMaxX) && (p.y >= yLabelMinY) && (p.y <= yLabelMaxY);
    bool anyRegion = inGraphCore || inXLabelRegion || inYLabelRegion;

    float inside = anyRegion ? (step(graphMin.x, p.x) * step(graphMin.y, p.y) * step(p.x, graphMax.x) * step(p.y, graphMax.y)) : 0.0;

    float frameMask = 0.0;
    float gridMask = 0.0;
    float tickMask = 0.0;
    float labelMask = 0.0;
    float refMask = 0.0;
    float idealPQRefMask = 0.0;
    float measuredMask = 0.0;
    float remappedMask = 0.0;
    float correctedMask = 0.0;

    if (inGraphCore)
    {
        frameMask = DrawGraphRect(p, graphMin, graphMax, thickness);


        [loop]
        for (int i = 0; i < 9; i++)
        {
            float uV = (float(i)     + 0.5) / float(GRAPH_LINE_COUNT);
            float uH = (float(i + 9) + 0.5) / float(GRAPH_LINE_COUNT);
            float4 segV = tex2Dlod(SamplerGraphLines, float4(uV, 0.5, 0.0, 0.0));
            float4 segH = tex2Dlod(SamplerGraphLines, float4(uH, 0.5, 0.0, 0.0));
            gridMask += DrawGraphLine(p, segV.xy, segV.zw, gridThickness) * 0.32;
            gridMask += DrawGraphLine(p, segH.xy, segH.zw, gridThickness) * 0.32;
        }


        [loop]
        for (int i = 0; i < 6; i++)
        {
            float uX = (float(i + 18) + 0.5) / float(GRAPH_LINE_COUNT);
            float uY = (float(i + 24) + 0.5) / float(GRAPH_LINE_COUNT);
            float4 segX = tex2Dlod(SamplerGraphLines, float4(uX, 0.5, 0.0, 0.0));
            float4 segY = tex2Dlod(SamplerGraphLines, float4(uY, 0.5, 0.0, 0.0));
            tickMask += DrawGraphLine(p, segX.xy, segX.zw, tickThickness);
            tickMask += DrawGraphLine(p, segY.xy, segY.zw, tickThickness);
        }


        {
            float uRef = (30.0 + 0.5) / float(GRAPH_LINE_COUNT);
            float4 segRef = tex2Dlod(SamplerGraphLines, float4(uRef, 0.5, 0.0, 0.0));
            refMask = DrawGraphDashedLine(p, segRef.xy, segRef.zw, refThickness, 22.0);
        }

    }

    if (inXLabelRegion || inYLabelRegion)
    {
        [loop]
        for (int i = 0; i < 6; i++)
        {


            float uX = (float(i + 18) + 0.5) / float(GRAPH_LINE_COUNT);
            float uY = (float(i + 24) + 0.5) / float(GRAPH_LINE_COUNT);
            float4 segX = tex2Dlod(SamplerGraphLines, float4(uX, 0.5, 0.0, 0.0));
            float4 segY = tex2Dlod(SamplerGraphLines, float4(uY, 0.5, 0.0, 0.0));
            float2 xTick = segX.zw;
            float2 yTick = segY.xy;


            float tickValue = GraphTickValueFromFractionWithPQMax(float(i) / 5.0, graphAxisMaxNits, graphAxisMaxPQ);
            int tickLabel = (int)round(tickValue);

            if (inXLabelRegion)
            {
                float2 xLabelCenter = float2(xTick.x / max(aspect, 1e-6), graphMax.y + 0.010);
                labelMask += DrawNumberCentered(texcoord, xLabelCenter, labelScale, aspect, tickLabel);
            }

            if (inYLabelRegion)
            {
                float2 yLabelTopRight = float2(yLabelAnchorX / max(aspect, 1e-6), yTick.y - labelScale * 0.52);
                labelMask += DrawNumberRightAligned(texcoord, yLabelTopRight, labelScale, aspect, tickLabel);
            }
        }
    }

    if (inGraphCore)
    {


        float curveX = saturate((p.x - graphMin.x) / max(graphSize.x, 1e-6));
        int centerSegment = clamp(
            int(floor(curveX * float(GRAPH_CURVE_SAMPLES - 1))),
            0,
            GRAPH_CURVE_SAMPLES - 2
        );

        [unroll]
        for (int neighbor = 0; neighbor < 5; ++neighbor)
        {
            int s = clamp(centerSegment + neighbor - 2, 0, GRAPH_CURVE_SAMPLES - 2);
            float u = (float(s) + 0.5) / float(GRAPH_CURVE_SAMPLES);

            float4 remappedSeg = tex2Dlod(SamplerGraphCurves, float4(u, 0.125, 0.0, 0.0));
            if (remappedSeg.x >= 0.0)
                remappedMask = max(remappedMask, DrawGraphLine(p, remappedSeg.xy, remappedSeg.zw, curveThickness * 0.95));

            float4 correctedSeg = tex2Dlod(SamplerGraphCurves, float4(u, 0.375, 0.0, 0.0));
            if (correctedSeg.x >= 0.0)
                correctedMask = max(correctedMask, DrawGraphLine(p, correctedSeg.xy, correctedSeg.zw, curveThickness));

            float4 measuredSeg = tex2Dlod(SamplerGraphCurves, float4(u, 0.625, 0.0, 0.0));
            if (measuredSeg.x >= 0.0)
                measuredMask = max(measuredMask, DrawGraphLine(p, measuredSeg.xy, measuredSeg.zw, curveThickness));

            if (GraphShowBT2390Reference && graphMaxMeasuredNits > 0.0)
            {
                float4 referenceSeg = tex2Dlod(SamplerGraphCurves, float4(u, 0.875, 0.0, 0.0));
                if (referenceSeg.x >= 0.0)
                    idealPQRefMask = max(
                        idealPQRefMask,
                        DrawGraphDashedLine(p, referenceSeg.xy, referenceSeg.zw, refThickness * 0.95, 18.0)
                    );
            }
        }
    }

    float3 graphColor = sceneColor;
    if (anyRegion)
    {
        bool isPQGraph = (ResolveEffectiveAPLInputMode() == APL_MODE_PQ);
        float inkLimit = isPQGraph ? 1.0 : 100.0;
        float bgMask = inside * 0.12;
        graphColor = lerp(graphColor, float3(0.0, 0.0, 0.0), bgMask * saturate(GraphOpacity * 0.95));
        graphColor = lerp(graphColor, min(float3(0.58, 0.58, 0.58) * OSDBrightness * 1.25, inkLimit), saturate(gridMask) * GraphOpacity);
        graphColor = lerp(graphColor, min(float3(0.90, 0.90, 0.90) * OSDBrightness * 1.45, inkLimit), saturate(tickMask) * GraphOpacity);
        graphColor = lerp(graphColor, min(float3(1.0, 1.0, 1.0) * OSDBrightness * 1.8, inkLimit), saturate(frameMask) * GraphOpacity);
        graphColor = lerp(graphColor, min(float3(0.85, 0.85, 0.85) * OSDBrightness * 1.7, inkLimit), saturate(labelMask) * saturate(GraphOpacity + 0.05));
        float measuredMaskSat = saturate(measuredMask);
        float correctedMaskSat = saturate(correctedMask);

        float3 measuredCurveColor = float3(0.62, 0.82, 1.00);
        float3 correctedCurveColor = float3(0.62, 0.62, 0.62);

        graphColor = lerp(graphColor, min(float3(0.40, 0.65, 1.00) * OSDBrightness * 2.0, inkLimit), saturate(refMask) * GraphOpacity);
        graphColor = lerp(graphColor, min(float3(1.00, 0.35, 0.92) * OSDBrightness * 2.0, inkLimit), saturate(idealPQRefMask) * saturate(GraphOpacity + 0.02));
        graphColor = lerp(graphColor, min(measuredCurveColor * OSDBrightness * 1.95, inkLimit), measuredMaskSat * saturate(GraphOpacity * 0.95));
        graphColor = lerp(graphColor, min(float3(0.30, 0.88, 0.42) * OSDBrightness * 1.55, inkLimit), saturate(remappedMask) * saturate(GraphOpacity + 0.06));
        graphColor = lerp(graphColor, min(correctedCurveColor * OSDBrightness * 1.85, inkLimit), correctedMaskSat * saturate(GraphOpacity + 0.20));
    }

    return graphColor;
}

#endif


// ============================================================================
// 7. LIVE APL MEASUREMENT & SOLVER PASSES (PASSES 0 - 4)
// ============================================================================

// Bilinear lookup in the 129-node PQ decode table.
float APL_FastPQCodeToNits(float pqCode)
{


    float u = (saturate(pqCode) * 128.0 + 0.5) * (1.0 / 129.0);
    return tex2Dlod(SamplerAPLFastPQNits, float4(u, 0.5, 0.0, 0.0)).r;
}

float3 APL_FastPQToNits(float3 pq)
{
    return float3(
        APL_FastPQCodeToNits(pq.r),
        APL_FastPQCodeToNits(pq.g),
        APL_FastPQCodeToNits(pq.b));
}

// APL_Quantize* live in shared core.

int APL_ActiveHistogramBins()
{
    return (IsEOTFBoostActive() && IsColorPreserveEnabled()) ? APL_FFH_MAX_BINS : APL_FFH_LUMA_BINS;
}

// APL_Histogram* & APL_Encode/Reconstruct* live in shared core.

int2 APL_HistogramBlockCoord(int binIndex)
{
    return int2(binIndex & 15, binIndex >> 4);
}

int2 APL_RowHistogramCoord(int rowIndex, int binIndex)
{
    int2 binCoord = APL_HistogramBlockCoord(binIndex);
    return int2(binCoord.x, rowIndex * APL_FFH_BLOCK_H + binCoord.y);
}

int2 APL_RowExactMaxLumaCoord(int rowIndex)
{
    return int2(APL_FFH_AUX_X, rowIndex * APL_FFH_BLOCK_H);
}

int2 APL_GlobalExactMaxLumaCoord()
{
    return int2(APL_FFH_AUX_X, 0);
}

int APL_DecodeStoredRollingPhase(float storedPhase)
{
#if APL_FULLFRAME_ROLLING_PHASES > 0
    return clamp(int(floor(storedPhase + 0.5)), 0, APL_FULLFRAME_ROLLING_PHASES - 1);
#else
    return 0;
#endif
}

int APL_AdvanceRollingPhase(int currentPhase, int phasesAdvanced)
{
#if APL_FULLFRAME_ROLLING_PHASES > 0
    uint sum = uint(max(currentPhase, 0)) + uint(max(phasesAdvanced, 0));
    return int(sum % uint(APL_FULLFRAME_ROLLING_PHASES));
#else
    return 0;
#endif
}

int APL_GetPhysicalRowFromDispatchSlot(int dispatchRowSlot, int rollingPhase)
{
#if APL_FULLFRAME_ROLLING_PHASES > 0
    return rollingPhase + dispatchRowSlot * APL_FULLFRAME_ROLLING_PHASES;
#else
    return dispatchRowSlot;
#endif
}

int APL_GetExpectedRowPixelCount(int rowIndex)
{
    int rowStartY = rowIndex * APL_FFH_TILE_SIZE;
    int rowHeight = clamp(BUFFER_HEIGHT - rowStartY, 0, APL_FFH_TILE_SIZE);
    return BUFFER_WIDTH * rowHeight;
}

int APL_GetExpectedTilePixelCount(int tileX, int rowIndex)
{
    int tileStartX = tileX * APL_FFH_TILE_SIZE;
    int tileStartY = rowIndex * APL_FFH_TILE_SIZE;
    int tileWidth = clamp(BUFFER_WIDTH - tileStartX, 0, APL_FFH_TILE_SIZE);
    int tileHeight = clamp(BUFFER_HEIGHT - tileStartY, 0, APL_FFH_TILE_SIZE);
    return tileWidth * tileHeight;
}

// Signature prevents rows built with different runtime settings from mixing.
int APL_GetRollingHistogramSignature(bool colorHistogram)
{
    int signalRef = clamp(int(SIGNAL_REFERENCE_NITS + 0.5), 1, 200);
    return clamp(ResolveEffectiveAPLInputMode(), 0, 1) + (colorHistogram ? 2 : 0) + signalRef * 4 + clamp(APLMetricMode, 0, 2) * 1024;
}

// Experimental APL metric. Luma stays the calibrated default; the other modes work on
// per-channel nits so saturated colors can weigh more than their luma.
float APL_ApplyMetric(float3 channelNits, float lumaNits)
{
    float metric = lumaNits;
    if (APLMetricMode != 0)
    {
        float3 c = max(channelNits, 0.0);
        float meanNits = (c.r + c.g + c.b) * (1.0 / 3.0);
        if (APLMetricMode == 1)
        {
            metric = meanNits;
        }
        else
        {
            float maxNits = max(c.r, max(c.g, c.b));
            metric = lerp(meanNits, maxNits, saturate(APLMetricBlendMaxWeight * 0.01));
        }
    }
    return metric;
}

void APL_DecodePackedFullFrameSample(
    int2 pixel,
    bool needsMaxHistogram,
    out int binIndex,
    out int packedContribution,
    out int maxNits2,
    out int lumaQ4,
    out int valid)
{
    binIndex = 0;
    packedContribution = 0;
    maxNits2 = 0;
    lumaQ4 = 0;
    valid = 0;

    if (pixel.x < 0 || pixel.y < 0 || pixel.x >= BUFFER_WIDTH || pixel.y >= BUFFER_HEIGHT)
        return;

    float3 color = SanitizeFiniteRGB(tex2Dfetch(ReShade::BackBuffer, pixel).rgb);
    float sceneNits = 0.0;
    float maxChannelNits = 0.0;

    if (ResolveEffectiveAPLInputMode() == APL_MODE_PQ)
    {
        float3 channelNits = APL_FastPQToNits(color);
        sceneNits = APL_ApplyMetric(channelNits, max(GetLuma2020(channelNits), 0.0));
        if (needsMaxHistogram)
            maxChannelNits = max(max(channelNits.r, channelNits.g), channelNits.b);
    }
    else
    {
        float refNits = max(SIGNAL_REFERENCE_NITS, 1.0);
        sceneNits = GetSafeScRGBLuma709(color) * refNits;
        if (APLMetricMode != 0)
            sceneNits = APL_ApplyMetric(ConvertScRGBRec709ToRec2020(color) * refNits, sceneNits);
        if (needsMaxHistogram)
        {
            float3 rec2020Color = ConvertScRGBRec709ToRec2020(color);
            maxChannelNits = max(Max3(rec2020Color), 0.0) * refNits;
        }
    }

    lumaQ4 = APL_QuantizeNitsQ4(sceneNits);
    int maxQ4 = needsMaxHistogram ? APL_QuantizeNitsQ4(maxChannelNits) : 0;
    int lumaBin = APL_HistogramLumaBin64(lumaQ4);
    binIndex = needsMaxHistogram
        ? lumaBin * APL_FFH_COLOR_RATIO_BINS + APL_HistogramColorRatioBin(lumaQ4, maxQ4)
        : lumaBin;

    int offset10 = APL_EncodeWithinBinOffset10(lumaQ4, lumaBin);
    packedContribution = APL_FFH_PACK_ONE_COUNT + offset10;
    maxNits2 = needsMaxHistogram ? APL_QuantizeMaxNits2(maxChannelNits) : 0;
    valid = 1;
}

groupshared int APL_SetupStartPhase;
groupshared int APL_SetupPhasesToRun;
groupshared int APL_TilePackedCountLuma[APL_FFH_MAX_BINS];
groupshared int APL_TileMaxNits[APL_FFH_MAX_BINS];
groupshared int APL_TileExactMaxLumaQ4;


void APL_AtomicAddMergedTileSample(int binIndex, int packedContribution, int maxNits2, int valid, bool needsMaxHistogram)
{
    if (valid == 0)
        return;

    atomicAdd(APL_TilePackedCountLuma[binIndex], packedContribution);
    if (needsMaxHistogram)
        atomicAdd(APL_TileMaxNits[binIndex], maxNits2);
}


// Wall-clock millisecond scheduler: advances 0..MAX_PHASES phases per execution so
// full-screen scan cadence stays identical at any FPS (e.g. 45 FPS vs 240 FPS).
int APL_ClaimMeasurementPhases(bool hasPrevious)
{
#if APL_FULLFRAME_ROLLING_PHASES > 0
    int maxPhases = APL_FULLFRAME_ROLLING_PHASES;
#else
    int maxPhases = 1;
#endif
    int rate = clamp(APLMeasurementRate, 30, 360);
    uint nowMs = MeasurementClockMs;
    int resultPhases = maxPhases;

    if (!hasPrevious)
    {
        tex2Dstore(StorageAPLMeasurementClock, int2(0, 0), int(nowMs));
        tex2Dstore(StorageAPLMeasurementClock, int2(1, 0), 0);
        tex2Dstore(StorageAPLMeasurementClock, int2(2, 0), rate);
    }
    else
    {
        uint lastMs = uint(tex2Dfetch(StorageAPLMeasurementClock, int2(0, 0)));
        int lastRate = tex2Dfetch(StorageAPLMeasurementClock, int2(2, 0));
        uint deltaMs = min(nowMs - lastMs, 10000u);
        if (rate != lastRate)
        {
            tex2Dstore(StorageAPLMeasurementClock, int2(0, 0), int(nowMs));
            tex2Dstore(StorageAPLMeasurementClock, int2(1, 0), 0);
            tex2Dstore(StorageAPLMeasurementClock, int2(2, 0), rate);
        }
        else
        {
            int credit = tex2Dfetch(StorageAPLMeasurementClock, int2(1, 0));
            int total = int(deltaMs) * rate + credit;
            if (deltaMs == 0u || total < 1000)
            {
                resultPhases = 0;
            }
            else
            {
                int phases = int(uint(total) / 1000u);
                int newCredit = (phases >= maxPhases) ? 0 : (total - phases * 1000);
                resultPhases = min(phases, maxPhases);

                tex2Dstore(StorageAPLMeasurementClock, int2(0, 0), int(nowMs));
                tex2Dstore(StorageAPLMeasurementClock, int2(1, 0), newCredit);
                tex2Dstore(StorageAPLMeasurementClock, int2(2, 0), rate);
            }
        }
    }

    return resultPhases;
}

void APL_UpdateSmoothClock(bool hasPrevious)
{
    uint nowMs = MeasurementClockMs;
    if (!hasPrevious)
    {
        tex2Dstore(StorageAPLMeasurementClock, int2(3, 0), int(nowMs));
        tex2Dstore(StorageAPLMeasurementClock, int2(4, 0), 0);
        return;
    }

    uint lastSmoothMs = uint(tex2Dfetch(StorageAPLMeasurementClock, int2(3, 0)));
    uint deltaMs = min(nowMs - lastSmoothMs, 60000u);
    tex2Dstore(StorageAPLMeasurementClock, int2(3, 0), int(nowMs));
    tex2Dstore(StorageAPLMeasurementClock, int2(4, 0), int(deltaMs));
}

[shader("compute")]
// Pass 1: claim wall-clock phases, copy history, and clear updated rows (bypassed during ReShade screenshots when configured).
void CS_SetupAndClearAPLFullFrameRowHistograms(uint3 threadID : SV_GroupThreadID)
{
    if (ShouldBypassForScreenshot())
        return;

    int localIndex = int(threadID.x);

    bool aplActive = NeedsAPLProcessing();
    bool boostActive = IsEOTFBoostActive();
    int activeBins = APL_ActiveHistogramBins();
    bool needsMaxHistogram = boostActive && IsColorPreserveEnabled();
    bool trackExactMax = aplActive && ShowOSD;

    if (localIndex == 0)
    {
        float4 previousAPL = 0.0.xxxx;
        float4 previousState = 0.0.xxxx;
        float storedPhase = 0.0;
        if (aplActive)
        {
            previousAPL = tex2Dfetch(SamplerAPL, int2(0, 0));
            previousState = tex2Dfetch(SamplerAPL, int2(1, 0));
            storedPhase = tex2Dlod(SamplerAPLInstant, float4(0.5, 0.5, 0.0, 0.0)).b;
        }
        int startPhase = APL_DecodeStoredRollingPhase(storedPhase);
        int phasesToRun = aplActive ? APL_ClaimMeasurementPhases(previousAPL.b > 0.0) : 0;

        APL_UpdateSmoothClock(aplActive && (previousAPL.b > 0.0));

        APL_SetupStartPhase = startPhase;
        APL_SetupPhasesToRun = phasesToRun;

        int encodedPhase = (phasesToRun <= 0) ? -1 : (int(uint(phasesToRun) << 8u) | (startPhase & 255));
        tex2Dstore(StorageAPLPrev, int2(0, 0),
            float4(previousAPL.r, float(encodedPhase), previousAPL.b, previousAPL.a));
        tex2Dstore(StorageAPLPrev, int2(1, 0), previousState);
    }
    barrier();
    if (APL_SetupPhasesToRun <= 0)
        return;

    if (localIndex < 3)
    {
        float4 candidateParams = float4(1.0, 0.0, 1.0, 0.0);
        if (boostActive)
        {
            float gMax = ComputeCandidateMaxLogGain();
            float candidateLogGain = gMax * (float(localIndex + 1) / 3.0);
            candidateParams = ComputeBoostRolloffParamsFromSceneLogGain(candidateLogGain);
        }
        tex2Dstore(StorageCandidateBoostParams, int2(localIndex, 0), candidateParams);
    }

    if (aplActive && (ResolveEffectiveAPLInputMode() == APL_MODE_PQ) && localIndex < 129)
    {
        float pqCode = float(localIndex) * (1.0 / 128.0);
        tex2Dstore(StorageAPLFastPQNits, int2(localIndex, 0), PQToLinearScalar(pqCode) * 10000.0);
    }

#if APL_FULLFRAME_ROLLING_PHASES > 0
    int rowSlots = APL_FFH_ROLLING_ROW_SLOTS;
    int signature = APL_GetRollingHistogramSignature(needsMaxHistogram);
#else
    int rowSlots = APL_FFH_TILE_COUNT_Y;
#endif
    int totalEntries = rowSlots * activeBins;

    if (aplActive && !trackExactMax)
    {
        [loop]
        for (int rowIndex = localIndex; rowIndex < APL_FFH_TILE_COUNT_Y; rowIndex += 256)
            tex2Dstore(StorageAPLRowHistCount, APL_RowExactMaxLumaCoord(rowIndex), 0);
    }

    if (aplActive)
    {
        [loop]
        for (int p = 0; p < APL_SetupPhasesToRun; ++p)
        {
            int phase = APL_AdvanceRollingPhase(APL_SetupStartPhase, p);
            [loop]
            for (int entry = localIndex; entry < totalEntries; entry += 256)
            {
                int rowSlot = int(uint(entry) / uint(activeBins));
                int binIndex = entry - rowSlot * activeBins;
                int rowIndex = APL_GetPhysicalRowFromDispatchSlot(rowSlot, phase);
                if (rowIndex < APL_FFH_TILE_COUNT_Y)
                {
                    int2 coord = APL_RowHistogramCoord(rowIndex, binIndex);
                    tex2Dstore(StorageAPLRowHistCount, coord, 0);
                    tex2Dstore(StorageAPLRowHistOffset10, coord, 0);
                    if (needsMaxHistogram)
                        tex2Dstore(StorageAPLRowHistMaxNits, coord, 0);
                    if (binIndex == 0)
                    {
                        if (trackExactMax)
                            tex2Dstore(StorageAPLRowHistCount, APL_RowExactMaxLumaCoord(rowIndex), 0);
#if APL_FULLFRAME_ROLLING_PHASES > 0
                        tex2Dstore(StorageAPLRowMeta, int2(0, rowIndex), int(uint(signature) << uint(APL_FFH_ROW_META_COUNT_BITS)));
#endif
                    }
                }
            }
        }
    }
}

[shader("compute")]
// Pass 2: decode source pixels across all claimed rolling phases and accumulate row histograms.
void CS_BuildAPLFullFrameRowHistogram(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID)
{
    if (ShouldBypassForScreenshot())
        return;

    bool aplActive = NeedsAPLProcessing();
    if (!aplActive)
        return;

    int encodedPhase = int(floor(tex2Dfetch(SamplerAPLPrev, int2(0, 0)).g + 0.5));
    int phasesToRun = (encodedPhase > 0) ? (encodedPhase >> 8) : 0;
    if (phasesToRun <= 0)
        return;
    int startPhase = encodedPhase & 255;

    uint localIndex = threadID.y * APL_FFH_THREADS_X + threadID.x;
    int activeBins = APL_ActiveHistogramBins();
    bool needsMaxHistogram = IsEOTFBoostActive() && IsColorPreserveEnabled();
    bool trackExactMax = aplActive && ShowOSD;

    [loop]
    for (int p = 0; p < phasesToRun; ++p)
    {
        int phase = APL_AdvanceRollingPhase(startPhase, p);

        if (localIndex < uint(activeBins))
        {
            APL_TilePackedCountLuma[localIndex] = 0;
            APL_TileMaxNits[localIndex] = 0;
        }
        if (trackExactMax && localIndex == 0u)
            APL_TileExactMaxLumaQ4 = 0;
        barrier();

        int physicalRow = APL_GetPhysicalRowFromDispatchSlot(int(groupID.y), phase);
        bool validPhysicalRow = physicalRow < APL_FFH_TILE_COUNT_Y;
        bool decodeThisGroup = validPhysicalRow;

        if (decodeThisGroup)
        {
            int2 pixelBase = int2(int(groupID.x) * APL_FFH_TILE_SIZE, physicalRow * APL_FFH_TILE_SIZE) + int2(threadID.xy) * 2;

            int b0, p0, m0, l0, v0;
            int b1, p1, m1, l1, v1;
            int b2, p2, m2, l2, v2;
            int b3, p3, m3, l3, v3;
            APL_DecodePackedFullFrameSample(pixelBase + int2(0, 0), needsMaxHistogram, b0, p0, m0, l0, v0);
            APL_DecodePackedFullFrameSample(pixelBase + int2(1, 0), needsMaxHistogram, b1, p1, m1, l1, v1);
            APL_DecodePackedFullFrameSample(pixelBase + int2(0, 1), needsMaxHistogram, b2, p2, m2, l2, v2);
            APL_DecodePackedFullFrameSample(pixelBase + int2(1, 1), needsMaxHistogram, b3, p3, m3, l3, v3);

            if (trackExactMax)
                atomicMax(APL_TileExactMaxLumaQ4, max(max(l0, l1), max(l2, l3)));

            if (v1 != 0 && v0 != 0 && b1 == b0) { p0 += p1; m0 += m1; v1 = 0; }
            if (v2 != 0 && v0 != 0 && b2 == b0) { p0 += p2; m0 += m2; v2 = 0; }
            if (v2 != 0 && v1 != 0 && b2 == b1) { p1 += p2; m1 += m2; v2 = 0; }
            if (v3 != 0 && v0 != 0 && b3 == b0) { p0 += p3; m0 += m3; v3 = 0; }
            if (v3 != 0 && v1 != 0 && b3 == b1) { p1 += p3; m1 += m3; v3 = 0; }
            if (v3 != 0 && v2 != 0 && b3 == b2) { p2 += p3; m2 += m3; v3 = 0; }

            APL_AtomicAddMergedTileSample(b0, p0, m0, v0, needsMaxHistogram);
            APL_AtomicAddMergedTileSample(b1, p1, m1, v1, needsMaxHistogram);
            APL_AtomicAddMergedTileSample(b2, p2, m2, v2, needsMaxHistogram);
            APL_AtomicAddMergedTileSample(b3, p3, m3, v3, needsMaxHistogram);
        }
        barrier();

        if (trackExactMax && decodeThisGroup && localIndex == 0u)
            atomicMax(StorageAPLRowHistCount, APL_RowExactMaxLumaCoord(physicalRow), APL_TileExactMaxLumaQ4);

        if (decodeThisGroup && localIndex < uint(activeBins))
        {
            int packedValue = APL_TilePackedCountLuma[localIndex];
            int count = packedValue >> APL_FFH_PACK_COUNT_SHIFT;
            if (count > 0)
            {
                int offsetSum10 = packedValue & APL_FFH_PACK_OFFSET_MASK;
                int2 rowCoord = APL_RowHistogramCoord(physicalRow, int(localIndex));
                atomicAdd(StorageAPLRowHistCount, rowCoord, count);
                atomicAdd(StorageAPLRowHistOffset10, rowCoord, offsetSum10);
                if (needsMaxHistogram)
                    atomicAdd(StorageAPLRowHistMaxNits, rowCoord, APL_TileMaxNits[localIndex]);
            }
        }

#if APL_FULLFRAME_ROLLING_PHASES > 0
        if (decodeThisGroup && localIndex == 0u)
        {
            int tilePixelCount = APL_GetExpectedTilePixelCount(int(groupID.x), physicalRow);
            if (tilePixelCount > 0)
                atomicAdd(StorageAPLRowMeta, int2(0, physicalRow), tilePixelCount);
        }
#endif
        barrier();
    }
}

groupshared uint APL_RowInclude[APL_FFH_TILE_COUNT_Y];
groupshared int APL_StripeCount[APL_FFH_MAX_BINS];
groupshared float APL_StripeOffset10[APL_FFH_MAX_BINS];
groupshared int APL_StripeFreshCount[APL_FFH_MAX_BINS];
groupshared float APL_StripeFreshOffset10[APL_FFH_MAX_BINS];
groupshared float4 APL_EvalWeightedMetrics[APL_FFH_MAX_BINS];
groupshared float APL_EvalPixelCount[APL_FFH_MAX_BINS];
groupshared float4 APL_EvalFreshWeighted[APL_FFH_MAX_BINS];
groupshared float APL_EvalFreshPixelCount[APL_FFH_MAX_BINS];
groupshared float APL_FrameLutGain;

#define APL_REDUCE_EVAL_STAGE(S)     if (localIndex < S) {         APL_EvalWeightedMetrics[localIndex] += APL_EvalWeightedMetrics[localIndex + S];         APL_EvalPixelCount[localIndex] += APL_EvalPixelCount[localIndex + S];         APL_EvalFreshWeighted[localIndex] += APL_EvalFreshWeighted[localIndex + S];         APL_EvalFreshPixelCount[localIndex] += APL_EvalFreshPixelCount[localIndex + S];     }     barrier();

float UpdateSmoothedLogGain(
    float targetAPL,
    float previousLogGain,
    float previousVel,
    float freshDisplayAPL,
    float freshRawAPL,
    float prevRawAPL,
    bool hasHistory,
    bool hasFreshSample,
    float activeCutFreshCount,
    float activeCutStartPhase,
    float nextRawAPL,
    int startPhase,
    int phasesToRun,
    int maxPhases)
{
    float targetLogGain = ComputeSceneLogGainFromAPL(targetAPL);
    float freshLogGain = hasFreshSample ? ComputeSceneLogGainFromAPL(freshDisplayAPL) : targetLogGain;
    float dtMs = max(float(tex2Dfetch(SamplerAPLMeasurementClock, int2(4, 0))), 0.0);
    float nextVel = 0.0;
    bool cutDetected = false;
    float smoothedLogGain = ComputeCriticallyDampedAlphaBetaGainCore(
        targetLogGain,
        previousLogGain,
        hasHistory ? previousVel : 0.0,
        freshLogGain,
        freshRawAPL,
        prevRawAPL,
        TransitionSpeed,
        TransitionFallScale,
        dtMs,
        MaxAPLBoostStrength,
        hasHistory,
        hasFreshSample,
        nextVel,
        cutDetected
    );

    float storedTargetAPL = cutDetected ? freshDisplayAPL : targetAPL;
    float storedCutFresh = cutDetected
        ? ((phasesToRun < maxPhases) ? float(phasesToRun) : 0.0)
        : activeCutFreshCount;
    float storedCutStart = cutDetected ? float(startPhase) : activeCutStartPhase;
    float storedPrevRaw = cutDetected ? freshRawAPL : nextRawAPL;

    float4 finalParams = ComputeBoostRolloffParamsFromSceneLogGain(smoothedLogGain);
    tex2Dstore(StorageAPL, int2(0, 0), float4(storedTargetAPL, storedTargetAPL, 1.0, smoothedLogGain));
    tex2Dstore(StorageAPL, int2(1, 0), float4(nextVel, storedCutFresh, storedPrevRaw, storedCutStart));
    tex2Dstore(StorageBoostParams, int2(0, 0), finalParams);
    return finalParams.r;
}

#if HDR_PIPELINE_COMPILED
// NeuralFastLinearToPQ lives in shared core.

groupshared int   gs_NSMotionAction;
groupshared int   gs_NSMotionMode;
groupshared float gs_NSMotionDtMs;
groupshared float gs_NSMotionStepMs;
groupshared float gs_NSMotionPrevMean;
groupshared float gs_NSMotionCurrMean;
groupshared float gs_NSMotionCurr[256];
groupshared float gs_NSMotionDiff[256];
groupshared float gs_NSMotionMove[256];
groupshared float gs_NSMotionColSum[16];
groupshared float gs_NSMotionColDiff[16];
groupshared float gs_NSMotionColMove[16];

// Single 256-thread group measuring camera-pan motion purely from wall-clock milliseconds
// (zero per-frame step drift and zero FPS dependence) on groupID.x == 1.
void RunNeuralSharpenMotionGroup(uint lane)
{
    uint2 gtid = uint2(lane & 15u, lane >> 4u);

    if (lane == 0u)
    {
        int action = 0;
        float dtMs = 16.666667;
        float stepMs = 0.0;
        float prevMean = 0.0;
        int inputMode = ResolveEffectiveAPLInputMode();
        bool active = EnableNeuralSharpen && (NeuralSharpenMotionBoost > 0.0001) && (inputMode < APL_MODE_SDR);
        gs_NSMotionMode = inputMode;

        if (!active)
        {
            if (tex2Dfetch(StorageNeuralMotionClock, int2(0, 0)) != 0)
            {
                tex2Dstore(StorageNeuralMotionClock, int2(0, 0), 0);
                tex2Dstore(StorageNeuralMotionState, int2(0, 0), 0.0);
                tex2Dstore(StorageNeuralMotionState, int2(2, 0), 0.0);
            }
        }
        else
        {
            int initialized = tex2Dfetch(StorageNeuralMotionClock, int2(0, 0));
            uint nowMs = MeasurementClockMs;
            if (initialized == 0)
            {
                tex2Dstore(StorageNeuralMotionClock, int2(0, 0), 1);
                tex2Dstore(StorageNeuralMotionClock, int2(1, 0), int(nowMs));
                tex2Dstore(StorageNeuralMotionClock, int2(2, 0), int(nowMs));
                tex2Dstore(StorageNeuralMotionState, int2(0, 0), 0.0);
                tex2Dstore(StorageNeuralMotionState, int2(2, 0), 0.0);
                action = 2;
            }
            else
            {
                uint lastSampleMs = uint(tex2Dfetch(StorageNeuralMotionClock, int2(1, 0)));
                uint lastSmoothMs = uint(tex2Dfetch(StorageNeuralMotionClock, int2(2, 0)));
                uint sampleDeltaMs = min(nowMs - lastSampleMs, 60000u);
                uint smoothDeltaMs = min(nowMs - lastSmoothMs, 60000u);

                if (sampleDeltaMs >= 12u)
                {
                    tex2Dstore(StorageNeuralMotionClock, int2(1, 0), int(nowMs));
                    tex2Dstore(StorageNeuralMotionClock, int2(2, 0), int(nowMs));
                    if (sampleDeltaMs >= 1000u)
                    {
                        // After a >=1s pause/alt-tab, re-seed baseline grid cleanly while decaying smoothed state.
                        float prevSmooth = tex2Dfetch(StorageNeuralMotionState, int2(0, 0));
                        float decayAlpha = 1.0 - exp(-float(smoothDeltaMs) / NEURAL_SHARPEN_MOTION_DECAY_MS);
                        tex2Dstore(StorageNeuralMotionState, int2(0, 0), lerp(prevSmooth, 0.0, decayAlpha));
                        tex2Dstore(StorageNeuralMotionState, int2(2, 0), 0.0);
                        action = 2;
                    }
                    else
                    {
                        dtMs = float(sampleDeltaMs);
                        stepMs = float(smoothDeltaMs);
                        prevMean = tex2Dfetch(StorageNeuralMotionState, int2(1, 0));
                        action = 3;
                    }
                }
                else if (smoothDeltaMs > 0u)
                {
                    tex2Dstore(StorageNeuralMotionClock, int2(2, 0), int(nowMs));
                    float prevSmooth = tex2Dfetch(StorageNeuralMotionState, int2(0, 0));
                    float target     = tex2Dfetch(StorageNeuralMotionState, int2(2, 0));
                    float tauMs      = (target > prevSmooth) ? 30.0 : NEURAL_SHARPEN_MOTION_DECAY_MS;
                    float alpha      = 1.0 - exp(-float(smoothDeltaMs) / tauMs);
                    tex2Dstore(StorageNeuralMotionState, int2(0, 0), lerp(prevSmooth, target, alpha));
                }
            }
        }

        gs_NSMotionAction = action;
        gs_NSMotionDtMs = dtMs;
        gs_NSMotionStepMs = stepMs;
        gs_NSMotionPrevMean = prevMean;
    }
    barrier();

    float curr = 0.0;
    float prev = 0.0;
    if (gs_NSMotionAction != 0)
    {
        float2 gridUV = float2(0.10, 0.10) + (float2(gtid) + 0.5) * (0.80 / 16.0);
        float3 sampleRGB = SanitizeFiniteRGB(tex2Dlod(ReShade::BackBuffer, float4(gridUV, 0.0, 0.0)).rgb);
        if (gs_NSMotionMode == APL_MODE_PQ)
            curr = GetPerceptualICtCpIntensityPQ(sampleRGB);
        else
            curr = GetPerceptualICtCpIntensityScRGB(sampleRGB, max(SIGNAL_REFERENCE_NITS, 1.0) * 0.0001);
        prev = tex2Dfetch(StorageNeuralMotionPrev, int2(gtid));
        tex2Dstore(StorageNeuralMotionPrev, int2(gtid), curr);
    }
    gs_NSMotionCurr[lane] = curr;
    barrier();

    if (lane < 16u)
    {
        float s = 0.0;
        if (gs_NSMotionAction != 0)
        {
            uint baseIdx = lane * 16u;
            [unroll]
            for (uint k = 0u; k < 16u; ++k)
                s += gs_NSMotionCurr[baseIdx + k];
        }
        gs_NSMotionColSum[lane] = s;
    }
    barrier();

    if (lane == 0u)
    {
        float meanCurr = 0.0;
        if (gs_NSMotionAction != 0)
        {
            float total = 0.0;
            [unroll]
            for (uint k = 0u; k < 16u; ++k)
                total += gs_NSMotionColSum[k];
            meanCurr = total * (1.0 / 256.0);
            if (gs_NSMotionAction == 2)
                tex2Dstore(StorageNeuralMotionState, int2(1, 0), meanCurr);
        }
        gs_NSMotionCurrMean = meanCurr;
    }
    barrier();

    float diffVal = 0.0;
    float moveVal = 0.0;
    if (gs_NSMotionAction == 3)
    {
        float rateScale = 16.666667 / max(gs_NSMotionDtMs, 1.0);
        float rawDiff = abs(curr - prev);
        float zmDiff  = abs((curr - gs_NSMotionCurrMean) - (prev - gs_NSMotionPrevMean));
        float d = min(rawDiff, zmDiff) * rateScale;
        diffVal = min(d, 0.25);
        moveVal = (d > 0.008) ? 1.0 : 0.0;
    }
    gs_NSMotionDiff[lane] = diffVal;
    gs_NSMotionMove[lane] = moveVal;
    barrier();

    if (lane < 16u)
    {
        float sd = 0.0;
        float sm = 0.0;
        if (gs_NSMotionAction == 3)
        {
            uint baseIdx = lane * 16u;
            [unroll]
            for (uint k = 0u; k < 16u; ++k)
            {
                sd += gs_NSMotionDiff[baseIdx + k];
                sm += gs_NSMotionMove[baseIdx + k];
            }
        }
        gs_NSMotionColDiff[lane] = sd;
        gs_NSMotionColMove[lane] = sm;
    }
    barrier();

    if ((lane == 0u) && (gs_NSMotionAction == 3))
    {
        float sumDiff = 0.0;
        float sumMove = 0.0;
        [unroll]
        for (uint k = 0u; k < 16u; ++k)
        {
            sumDiff += gs_NSMotionColDiff[k];
            sumMove += gs_NSMotionColMove[k];
        }

        float meanDiff = sumDiff * (1.0 / 256.0);
        float coverage = sumMove * (1.0 / 256.0);

        float coverageGate = saturate((coverage - 0.25) * (1.0 / 0.35));
        float magSignal    = saturate((meanDiff * NEURAL_SHARPEN_MOTION_SENSITIVITY - 0.006) * (1.0 / 0.030));
        float panTarget    = coverageGate * magSignal;

        float prevSmooth = tex2Dfetch(StorageNeuralMotionState, int2(0, 0));
        float tauMs      = (panTarget > prevSmooth) ? 30.0 : NEURAL_SHARPEN_MOTION_DECAY_MS;
        float alpha      = 1.0 - exp(-max(gs_NSMotionStepMs, 0.0) / tauMs);
        float newSmooth  = lerp(prevSmooth, panTarget, alpha);

        tex2Dstore(StorageNeuralMotionState, int2(0, 0), newSmooth);
        tex2Dstore(StorageNeuralMotionState, int2(1, 0), gs_NSMotionCurrMean);
        tex2Dstore(StorageNeuralMotionState, int2(2, 0), panTarget);
    }
}
#endif

[shader("compute")]
// Pass 3: group 0 reduces persistent row histograms, solves APL, and builds the PQ frame LUT;
// group 1 runs neural sharpen camera-pan motion estimation in parallel on a second SM.
void CS_EvaluateSolveAndSmoothAPLFullFrameHistogram(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID)
{
    if (ShouldBypassForScreenshot())
        return;

#if HDR_PIPELINE_COMPILED
    if (groupID.x != 0u)
    {
        RunNeuralSharpenMotionGroup(threadID.x);
        return;
    }
#endif
    bool aplActive = NeedsAPLProcessing();
    int localIndex = int(threadID.x);
    if (!aplActive)
    {
        if (localIndex == 0)
        {
            tex2Dstore(StorageAPLInstant, int2(0, 0), 0.0.xxxx);
            tex2Dstore(StorageAPL, int2(0, 0), 0.0.xxxx);
            tex2Dstore(StorageAPL, int2(1, 0), 0.0.xxxx);
            tex2Dstore(StorageBoostParams, int2(0, 0), float4(1.0, 0.0, 1.0, 0.0));
        }
        return;
    }

    bool boostActive = IsEOTFBoostActive();
    bool colorHistogram = boostActive && IsColorPreserveEnabled();
    int activeBins = colorHistogram ? APL_FFH_MAX_BINS : APL_FFH_LUMA_BINS;

    float4 prevData = tex2Dfetch(SamplerAPLPrev, int2(0, 0));
    float4 prevState = tex2Dfetch(SamplerAPLPrev, int2(1, 0));
    int encodedPhase = int(floor(prevData.g + 0.5));
    int phasesToRun = (encodedPhase > 0) ? (encodedPhase >> 8) : 0;
    int startPhase = (encodedPhase > 0) ? (encodedPhase & 255) : 0;
    bool runHistogram = (phasesToRun > 0);
#if APL_FULLFRAME_ROLLING_PHASES > 0
    uint maxPhasesU = uint(APL_FULLFRAME_ROLLING_PHASES);
#else
    uint maxPhasesU = 1u;
#endif
    int maxPhases = int(maxPhasesU);
    int prevCutFresh = int(floor(prevState.y + 0.5));
    int prevCutStart = int(floor(prevState.w + 0.5));
    bool activeFlush = (prevData.b > 0.0) && (prevCutFresh > 0) && (prevCutFresh + phasesToRun < maxPhases);
    int flushCount = activeFlush ? (prevCutFresh + phasesToRun) : 0;

    if (runHistogram)
    {
#if APL_FULLFRAME_ROLLING_PHASES > 0
        int expectedSignature = APL_GetRollingHistogramSignature(colorHistogram);
        [loop]
        for (int rowIndex = localIndex; rowIndex < APL_FFH_TILE_COUNT_Y; rowIndex += 256)
        {
            int rowMeta = tex2Dfetch(SamplerAPLRowMeta, int2(0, rowIndex));
            int rowCount = rowMeta & APL_FFH_ROW_META_COUNT_MASK;
            int rowSignature = (rowMeta >> APL_FFH_ROW_META_COUNT_BITS) & 0xFFF;
            bool valid = (rowCount == APL_GetExpectedRowPixelCount(rowIndex)) && (rowSignature == expectedSignature);
            uint rowFlags = 0u;
            if (valid)
            {
                uint rowPhase = uint(rowIndex) % maxPhasesU;
                bool isFresh = (phasesToRun >= maxPhases)
                    || (((rowPhase + maxPhasesU - uint(startPhase)) % maxPhasesU) < uint(phasesToRun));
                bool isPostCut = (!activeFlush)
                    || (((rowPhase + maxPhasesU - uint(max(prevCutStart, 0))) % maxPhasesU) < uint(flushCount));
                rowFlags = (isPostCut ? 1u : 0u) | (isFresh ? 2u : 0u);
            }
            APL_RowInclude[rowIndex] = rowFlags;
        }
#else
        [loop]
        for (int rowIndex = localIndex; rowIndex < APL_FFH_TILE_COUNT_Y; rowIndex += 256)
            APL_RowInclude[rowIndex] = 3u;
#endif
    }
    barrier();

    int pixelCountI = 0;
    float offsetSum10 = 0.0;
    float maxSumNits = 0.0;
    int freshCountI = 0;
    float freshOffsetSum10 = 0.0;
    float freshMaxSumNits = 0.0;

    if (runHistogram)
    {
        if (!colorHistogram)
        {
            int bin = localIndex & (APL_FFH_LUMA_BINS - 1);
            int stripe = localIndex >> 6;
            int binX = bin & 15;
            int binY = bin >> 4;
            [loop]
            for (int rowBase = stripe; rowBase < APL_FFH_TILE_COUNT_Y; rowBase += 16)
            {
                int r0 = rowBase;
                int r1 = rowBase + 4;
                int r2 = rowBase + 8;
                int r3 = rowBase + 12;
                uint f0 = (r0 < APL_FFH_TILE_COUNT_Y) ? APL_RowInclude[min(r0, APL_FFH_TILE_COUNT_Y - 1)] : 0u;
                uint f1 = (r1 < APL_FFH_TILE_COUNT_Y) ? APL_RowInclude[min(r1, APL_FFH_TILE_COUNT_Y - 1)] : 0u;
                uint f2 = (r2 < APL_FFH_TILE_COUNT_Y) ? APL_RowInclude[min(r2, APL_FFH_TILE_COUNT_Y - 1)] : 0u;
                uint f3 = (r3 < APL_FFH_TILE_COUNT_Y) ? APL_RowInclude[min(r3, APL_FFH_TILE_COUNT_Y - 1)] : 0u;
                bool v0 = (f0 != 0u);
                bool v1 = (f1 != 0u);
                bool v2 = (f2 != 0u);
                bool v3 = (f3 != 0u);

                if (v0 && v1 && v2 && v3)
                {
                    int2 c0 = int2(binX, r0 * APL_FFH_BLOCK_H + binY);
                    int2 c1 = int2(binX, r1 * APL_FFH_BLOCK_H + binY);
                    int2 c2 = int2(binX, r2 * APL_FFH_BLOCK_H + binY);
                    int2 c3 = int2(binX, r3 * APL_FFH_BLOCK_H + binY);
                    int n0 = tex2Dfetch(SamplerAPLRowHistCount, c0);
                    int o0 = tex2Dfetch(SamplerAPLRowHistOffset10, c0);
                    int n1 = tex2Dfetch(SamplerAPLRowHistCount, c1);
                    int o1 = tex2Dfetch(SamplerAPLRowHistOffset10, c1);
                    int n2 = tex2Dfetch(SamplerAPLRowHistCount, c2);
                    int o2 = tex2Dfetch(SamplerAPLRowHistOffset10, c2);
                    int n3 = tex2Dfetch(SamplerAPLRowHistCount, c3);
                    int o3 = tex2Dfetch(SamplerAPLRowHistOffset10, c3);
                    int a0 = int(f0 & 1u); int a1 = int(f1 & 1u); int a2 = int(f2 & 1u); int a3 = int(f3 & 1u);
                    int fr0 = int((f0 >> 1u) & 1u); int fr1 = int((f1 >> 1u) & 1u);
                    int fr2 = int((f2 >> 1u) & 1u); int fr3 = int((f3 >> 1u) & 1u);
                    pixelCountI += (n0 * a0 + n1 * a1) + (n2 * a2 + n3 * a3);
                    offsetSum10 += (float(o0 * a0) + float(o1 * a1)) + (float(o2 * a2) + float(o3 * a3));
                    freshCountI += (n0 * fr0 + n1 * fr1) + (n2 * fr2 + n3 * fr3);
                    freshOffsetSum10 += (float(o0 * fr0) + float(o1 * fr1)) + (float(o2 * fr2) + float(o3 * fr3));
                }
                else
                {
                    if (v0)
                    {
                        int2 c0 = int2(binX, r0 * APL_FFH_BLOCK_H + binY);
                        int n0 = tex2Dfetch(SamplerAPLRowHistCount, c0);
                        int o0 = tex2Dfetch(SamplerAPLRowHistOffset10, c0);
                        if ((f0 & 1u) != 0u) { pixelCountI += n0; offsetSum10 += float(o0); }
                        if ((f0 & 2u) != 0u) { freshCountI += n0; freshOffsetSum10 += float(o0); }
                    }
                    if (v1)
                    {
                        int2 c1 = int2(binX, r1 * APL_FFH_BLOCK_H + binY);
                        int n1 = tex2Dfetch(SamplerAPLRowHistCount, c1);
                        int o1 = tex2Dfetch(SamplerAPLRowHistOffset10, c1);
                        if ((f1 & 1u) != 0u) { pixelCountI += n1; offsetSum10 += float(o1); }
                        if ((f1 & 2u) != 0u) { freshCountI += n1; freshOffsetSum10 += float(o1); }
                    }
                    if (v2)
                    {
                        int2 c2 = int2(binX, r2 * APL_FFH_BLOCK_H + binY);
                        int n2 = tex2Dfetch(SamplerAPLRowHistCount, c2);
                        int o2 = tex2Dfetch(SamplerAPLRowHistOffset10, c2);
                        if ((f2 & 1u) != 0u) { pixelCountI += n2; offsetSum10 += float(o2); }
                        if ((f2 & 2u) != 0u) { freshCountI += n2; freshOffsetSum10 += float(o2); }
                    }
                    if (v3)
                    {
                        int2 c3 = int2(binX, r3 * APL_FFH_BLOCK_H + binY);
                        int n3 = tex2Dfetch(SamplerAPLRowHistCount, c3);
                        int o3 = tex2Dfetch(SamplerAPLRowHistOffset10, c3);
                        if ((f3 & 1u) != 0u) { pixelCountI += n3; offsetSum10 += float(o3); }
                        if ((f3 & 2u) != 0u) { freshCountI += n3; freshOffsetSum10 += float(o3); }
                    }
                }
            }
            APL_StripeCount[localIndex] = pixelCountI;
            APL_StripeOffset10[localIndex] = offsetSum10;
            APL_StripeFreshCount[localIndex] = freshCountI;
            APL_StripeFreshOffset10[localIndex] = freshOffsetSum10;
        }
        else
        {
            int binX = localIndex & 15;
            int binY = localIndex >> 4;
            [loop]
            for (int rowIndex = 0; rowIndex < APL_FFH_TILE_COUNT_Y; ++rowIndex)
            {
                uint rf = APL_RowInclude[rowIndex];
                if (rf != 0u)
                {
                    int2 sourceCoord = int2(binX, rowIndex * APL_FFH_BLOCK_H + binY);
                    int nVal = tex2Dfetch(SamplerAPLRowHistCount, sourceCoord);
                    float oVal = float(tex2Dfetch(SamplerAPLRowHistOffset10, sourceCoord));
                    float mVal = float(tex2Dfetch(SamplerAPLRowHistMaxNits, sourceCoord));
                    if ((rf & 1u) != 0u)
                    {
                        pixelCountI += nVal;
                        offsetSum10 += oVal;
                        maxSumNits += mVal;
                    }
                    if ((rf & 2u) != 0u)
                    {
                        freshCountI += nVal;
                        freshOffsetSum10 += oVal;
                        freshMaxSumNits += mVal;
                    }
                }
            }
        }
    }
    barrier();

    float4 weighted = 0.0.xxxx;
    float pixelCount = 0.0;
    float4 freshWeighted = 0.0.xxxx;
    float freshPixelCount = 0.0;

    if (runHistogram && localIndex < activeBins)
    {
        if (!colorHistogram)
        {
            pixelCountI = APL_StripeCount[localIndex]
                        + APL_StripeCount[localIndex + 64]
                        + APL_StripeCount[localIndex + 128]
                        + APL_StripeCount[localIndex + 192];
            offsetSum10 = APL_StripeOffset10[localIndex]
                        + APL_StripeOffset10[localIndex + 64]
                        + APL_StripeOffset10[localIndex + 128]
                        + APL_StripeOffset10[localIndex + 192];
            freshCountI = APL_StripeFreshCount[localIndex]
                        + APL_StripeFreshCount[localIndex + 64]
                        + APL_StripeFreshCount[localIndex + 128]
                        + APL_StripeFreshCount[localIndex + 192];
            freshOffsetSum10 = APL_StripeFreshOffset10[localIndex]
                             + APL_StripeFreshOffset10[localIndex + 64]
                             + APL_StripeFreshOffset10[localIndex + 128]
                             + APL_StripeFreshOffset10[localIndex + 192];
        }
        if (pixelCountI > 0)
        {
            pixelCount = float(pixelCountI);
            float meanLumaQ4 = APL_ReconstructMeanLumaQ4(localIndex, colorHistogram, pixelCount, offsetSum10);
            float sceneNits = max(meanLumaQ4 * 0.25, 0.0);
            float rawMetric = saturate(sceneNits / max(APLReferenceWhiteNits, 1.0));
            float3 candidateMetrics = rawMetric.xxx;

            if (boostActive)
            {
                float maxChannelNits = 0.0;
                if (colorHistogram)
                    maxChannelNits = max((maxSumNits / pixelCount) * 2.0, sceneNits);
                candidateMetrics.x = ComputePostBoostMetricForSample(sceneNits, maxChannelNits, LoadCandidateBoostParams(1));
                candidateMetrics.y = ComputePostBoostMetricForSample(sceneNits, maxChannelNits, LoadCandidateBoostParams(2));
                candidateMetrics.z = ComputePostBoostMetricForSample(sceneNits, maxChannelNits, LoadCandidateBoostParams(3));
            }

            weighted = float4(rawMetric, candidateMetrics) * pixelCount;
        }
        if (freshCountI > 0)
        {
            freshPixelCount = float(freshCountI);
            float fMeanLumaQ4 = APL_ReconstructMeanLumaQ4(localIndex, colorHistogram, freshPixelCount, freshOffsetSum10);
            float fSceneNits = max(fMeanLumaQ4 * 0.25, 0.0);
            float fRawMetric = saturate(fSceneNits / max(APLReferenceWhiteNits, 1.0));
            float3 fCandMetrics = fRawMetric.xxx;

            if (boostActive)
            {
                float fMaxChannelNits = 0.0;
                if (colorHistogram)
                    fMaxChannelNits = max((freshMaxSumNits / freshPixelCount) * 2.0, fSceneNits);
                fCandMetrics.x = ComputePostBoostMetricForSample(fSceneNits, fMaxChannelNits, LoadCandidateBoostParams(1));
                fCandMetrics.y = ComputePostBoostMetricForSample(fSceneNits, fMaxChannelNits, LoadCandidateBoostParams(2));
                fCandMetrics.z = ComputePostBoostMetricForSample(fSceneNits, fMaxChannelNits, LoadCandidateBoostParams(3));
            }

            freshWeighted = float4(fRawMetric, fCandMetrics) * freshPixelCount;
        }
    }

    APL_EvalWeightedMetrics[localIndex] = weighted;
    APL_EvalPixelCount[localIndex] = pixelCount;
    APL_EvalFreshWeighted[localIndex] = freshWeighted;
    APL_EvalFreshPixelCount[localIndex] = freshPixelCount;
    barrier();

    APL_REDUCE_EVAL_STAGE(128)
    APL_REDUCE_EVAL_STAGE(64)
    APL_REDUCE_EVAL_STAGE(32)
    APL_REDUCE_EVAL_STAGE(16)
    APL_REDUCE_EVAL_STAGE(8)
    APL_REDUCE_EVAL_STAGE(4)
    APL_REDUCE_EVAL_STAGE(2)
    APL_REDUCE_EVAL_STAGE(1)

    if (localIndex == 0)
    {
        float frameGain = 1.0;

        if (!runHistogram)
        {
            if (boostActive)
            {
                frameGain = UpdateSmoothedLogGain(
                    prevData.r,
                    prevData.a,
                    prevState.x,
                    prevData.r,
                    prevState.z,
                    prevState.z,
                    prevData.b > 0.0,
                    false,
                    prevState.y,
                    prevState.w,
                    prevState.z,
                    0,
                    0,
                    maxPhases
                );
            }
            else
            {
                tex2Dstore(StorageAPL, int2(0, 0), float4(prevData.r, prevData.r, 1.0, 0.0));
                tex2Dstore(StorageAPL, int2(1, 0), float4(0.0, prevState.y, prevState.z, prevState.w));
                tex2Dstore(StorageBoostParams, int2(0, 0), float4(1.0, 0.0, 1.0, 0.0));
            }
        }
        else
        {
            float rawAPL = 0.0;
            float3 responseNodes = 0.0.xxx;
            float exactRollingMaxNits = 0.0;
            float totalPixelCount = APL_EvalPixelCount[0];

            if (totalPixelCount > 0.0)
            {
                float4 averages = APL_EvalWeightedMetrics[0] / totalPixelCount;
                rawAPL = saturate(averages.r);
                responseNodes = saturate(averages.gba);
                if (ShowOSD)
                {
                    int exactMaxLumaQ4 = 0;
                    [loop]
                    for (int rowIndex = 0; rowIndex < APL_FFH_TILE_COUNT_Y; ++rowIndex)
                    {
                        if ((APL_RowInclude[rowIndex] & 1u) != 0u)
                            exactMaxLumaQ4 = max(exactMaxLumaQ4, tex2Dfetch(SamplerAPLRowHistCount, APL_RowExactMaxLumaCoord(rowIndex)));
                    }
                    exactRollingMaxNits = float(exactMaxLumaQ4) * 0.25;
                }
            }

            float freshTotalCount = APL_EvalFreshPixelCount[0];
            bool hasFreshSample = (freshTotalCount > 0.0);
            float freshRawAPL = rawAPL;
            float3 freshResponseNodes = responseNodes;
            if (hasFreshSample)
            {
                float4 fAvg = APL_EvalFreshWeighted[0] / freshTotalCount;
                freshRawAPL = saturate(fAvg.r);
                freshResponseNodes = saturate(fAvg.gba);
            }

            int nextRollingPhase = APL_AdvanceRollingPhase(startPhase, phasesToRun);

            tex2Dstore(
                StorageAPLInstant,
                int2(0, 0),
                float4(rawAPL, exactRollingMaxNits, float(nextRollingPhase), (totalPixelCount > 0.0) ? 1.0 : 0.0)
            );

            if (boostActive)
            {
                float gMax = ComputeCandidateMaxLogGain();
                float currentDisplayAPL = SolveClosedLoopDisplayAPLFromResponseNodes(rawAPL, responseNodes, gMax);
                float freshDisplayAPL = hasFreshSample
                    ? SolveClosedLoopDisplayAPLFromResponseNodes(freshRawAPL, freshResponseNodes, gMax)
                    : currentDisplayAPL;
                frameGain = UpdateSmoothedLogGain(
                    currentDisplayAPL,
                    prevData.a,
                    prevState.x,
                    freshDisplayAPL,
                    freshRawAPL,
                    prevState.z,
                    prevData.b > 0.0,
                    hasFreshSample,
                    activeFlush ? float(flushCount) : 0.0,
                    activeFlush ? float(prevCutStart) : 0.0,
                    rawAPL,
                    startPhase,
                    phasesToRun,
                    maxPhases
                );
            }
            else
            {
                tex2Dstore(StorageAPL, int2(0, 0), float4(rawAPL, rawAPL, 1.0, 0.0));
                tex2Dstore(StorageAPL, int2(1, 0), float4(0.0, 0.0, rawAPL, 0.0));
                tex2Dstore(StorageBoostParams, int2(0, 0), float4(1.0, 0.0, 1.0, 0.0));
            }
        }

        APL_FrameLutGain = frameGain;
    }
    barrier();

    int effMode = ResolveEffectiveAPLInputMode();
    if (effMode == APL_MODE_PQ)
    {
        float frameGain = max(APL_FrameLutGain, 0.0);
        bool buildFusedBoost = (frameGain > 1.000001);
        [unroll]
        for (int k = 0; k < 4; ++k)
        {
            int idx = localIndex + k * 256;
            float nits = 0.0;
            float boostedPQ = 0.0;
            ComputePQFrameLUTEntryCore(idx, frameGain, buildFusedBoost, nits, boostedPQ);
            tex2Dstore(StoragePQFrameNits, int2(idx, 0), nits);
            tex2Dstore(StoragePQFrameBoost, int2(idx, 0), boostedPQ);
        }
    }
}

#undef APL_REDUCE_EVAL_STAGE

// ============================================================================
// 8. OSD RENDERING (4x16 MONOSPACE GRID)
// ============================================================================

// OSD glyphs, layout & formatter helpers live in shared core.
float4 ComputeStatsOverlayBlend(float2 texcoord, float rawInputAPL, float outputAPL, float maxSceneNits, int inputMode)
{
    float aspect = ReShade::ScreenSize.x / ReShade::ScreenSize.y;
    return ComputeStatsOverlayBlendCore(
        texcoord, aspect, rawInputAPL, outputAPL, maxSceneNits, inputMode, OSDBrightness, APLMetricMode
    );
}

float3 DrawStatsOverlay(float2 texcoord, float3 sceneColor, float rawInputAPL, float outputAPL, float maxSceneNits, int inputMode)
{
    float4 overlay = ComputeStatsOverlayBlend(texcoord, rawInputAPL, outputAPL, maxSceneNits, inputMode);
    return sceneColor * (1.0 - overlay.a) + overlay.rgb;
}


// ============================================================================
// 9. HIGHLIGHT DETAIL RECOVERY PASSES (PASS 5)
// ============================================================================

// Pass 5: half-resolution fused PQ extract + separable groupshared bilateral filter for highlight detail recovery.
// (APL_HL_HALO and ComputeHighlightDetailSourceKneePQ live in shared core.)
#if !STRIP_HIGHLIGHT_PASSES
float HL_SampleFullResNits(int2 pFull, bool isPQ, float refNits)
{
    float3 color = SanitizeFiniteRGB(tex2Dfetch(ReShade::BackBuffer, pFull).rgb);
    return isPQ
        ? max(GetLuma2020(PQFrameLUT_ToNits(color)), 0.0)
        : (GetSafeScRGBLuma709(color) * refNits);
}

float HL_Sample2x2BoxNits(int hx, int hy, bool isPQ, float refNits)
{
    int2 pHalf = clamp(int2(hx, hy), int2(0, 0), int2(APL_HL_WIDTH - 1, APL_HL_HEIGHT - 1));
    int2 maxP = int2(BUFFER_WIDTH - 1, BUFFER_HEIGHT - 1);
    int2 p00 = min(pHalf * 2,                  maxP);
    int2 p10 = min(pHalf * 2 + int2(1, 0),     maxP);
    int2 p01 = min(pHalf * 2 + int2(0, 1),     maxP);
    int2 p11 = min(pHalf * 2 + int2(1, 1),     maxP);
    float n00 = HL_SampleFullResNits(p00, isPQ, refNits);
    float n10 = HL_SampleFullResNits(p10, isPQ, refNits);
    float n01 = HL_SampleFullResNits(p01, isPQ, refNits);
    float n11 = HL_SampleFullResNits(p11, isPQ, refNits);
    // Symmetric edge-preserving 2x2 pre-filter: averages smooth quads to eliminate sub-pixel shimmer,
    // and uses the rotationally symmetric trimmed mean (middle 2 of 4 samples) across sharp step edges
    // to eliminate the -0.5 px top-left shift of snapping to n00 while preventing mixed-edge halos.
    float nMin = min(min(n00, n10), min(n01, n11));
    float nMax = max(max(n00, n10), max(n01, n11));
    float qSpan = NeuralFastLinearToPQ(nMax * 0.0001) - NeuralFastLinearToPQ(nMin * 0.0001);
    float nSum = n00 + n10 + n01 + n11;
    return (qSpan <= max(HIGHLIGHT_DETAIL_EDGE_SIGMA, 0.005)) ? (0.25 * nSum) : (0.5 * (nSum - nMin - nMax));
}

float HL_ExtractPQAt(int hx, int hy, bool isPQ)
{
    float sceneNits = HL_Sample2x2BoxNits(hx, hy, isPQ, max(SIGNAL_REFERENCE_NITS, 1.0));
    return (sceneNits > 0.0) ? NeuralFastLinearToPQ(sceneNits * 0.0001) : 0.0;
}

groupshared float HL_TileRow[128 + APL_HL_HALO * 2];
groupshared float HL_SourceKneePQ_H;
groupshared float HL_LinearThresh_H;
groupshared uint  HL_TileHasBright_H;

[shader("compute")]
void CS_HL_ExtractAndBilateralH(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID)
{
    if (BoostMode == 0 || ShouldBypassForScreenshot() || !IsEOTFBoostActive() || HighlightContrastStrength <= 0.01 || BoostRollOff <= 0.0)
        return;

    float4 boostParams = tex2Dfetch(SamplerBoostParams, int2(0, 0));
    if (!IsHighlightDetailActive(boostParams, true))
        return;

    int lx = int(threadID.x);
    int groupBaseX = int(groupID.x) * 128;
    int groupBaseY = int(groupID.y) * 4;
    int hx = groupBaseX + lx;
    uint clampedHx = min(uint(max(hx, 0)), uint(max(APL_HL_WIDTH - 1, 0)));

    bool isPQ = (ResolveEffectiveAPLInputMode() == APL_MODE_PQ);
    float sigmaR = max(HIGHLIGHT_DETAIL_EDGE_SIGMA, 0.005);
    float stepHalf = max(HIGHLIGHT_DETAIL_RADIUS, 0.5) * 0.85;
    int maxOff = min(max(1, int(round(7.0 * stepHalf))), APL_HL_HALO);
    const float inv2S2Log2 = 0.05888551; // 0.5 * log2(e) / (3.5 * 3.5)
    float inv2R2Log2 = 0.72134752 / (sigmaR * sigmaR);
    int sIdx = APL_HL_HALO + lx;

    if (lx == 0)
    {
        float srcKneePQ = ComputeHighlightDetailSourceKneePQ(boostParams);
        HL_SourceKneePQ_H = srcKneePQ;
        float hThresh0 = srcKneePQ - 3.0 * sigmaR;
        HL_LinearThresh_H = (hThresh0 > PQ_BLACK) ? (PQToLinearScalar(hThresh0) * 10000.0) : 0.0;
        HL_TileHasBright_H = 0u;
    }
    barrier();

    float hThresh = HL_SourceKneePQ_H - 3.0 * sigmaR;
    float linThresh = HL_LinearThresh_H;
    float refNits = max(SIGNAL_REFERENCE_NITS, 1.0);

    float centerPQ[4];
    bool hasBright = false;
    [unroll]
    for (int r0 = 0; r0 < 4; ++r0)
    {
        int hy = groupBaseY + r0;
        float cpq = 0.0;
        if (hy < APL_HL_HEIGHT && APL_HL_WIDTH > 0)
        {
            float sceneNits = HL_Sample2x2BoxNits(int(clampedHx), hy, isPQ, refNits);
            if (sceneNits > 0.0)
            {
                cpq = NeuralFastLinearToPQ(sceneNits * 0.0001);
                if (sceneNits >= linThresh && hx < APL_HL_WIDTH && cpq >= hThresh)
                    hasBright = true;
            }
        }
        centerPQ[r0] = cpq;
    }
    if (hasBright)
        atomicOr(HL_TileHasBright_H, 1u);
    barrier();

    if (HL_TileHasBright_H == 0u)
    {
        [unroll]
        for (int r1 = 0; r1 < 4; ++r1)
        {
            int hy = groupBaseY + r1;
            if (hy < APL_HL_HEIGHT && hx < APL_HL_WIDTH)
                tex2Dstore(StorageHLPQ_B, int2(hx, hy), centerPQ[r1]);
        }
        return;
    }

    [loop]
    for (int rowOffset = 0; rowOffset < 4; ++rowOffset)
    {
        int hy = groupBaseY + rowOffset;
        float cpq = centerPQ[rowOffset];
        if (hy < APL_HL_HEIGHT)
            HL_TileRow[sIdx] = cpq;

        if (hy < APL_HL_HEIGHT && lx < maxOff)
        {
            HL_TileRow[APL_HL_HALO - 1 - lx] = HL_ExtractPQAt(groupBaseX - 1 - lx, hy, isPQ);
            HL_TileRow[APL_HL_HALO + 128 + lx] = HL_ExtractPQAt(groupBaseX + 128 + lx, hy, isPQ);
        }
        barrier();

        if (hy < APL_HL_HEIGHT && hx < APL_HL_WIDTH)
        {
            float outPQ = cpq;
            if (cpq >= hThresh)
            {
                float sumVal = cpq;
                float sumW = 1.0;
                [unroll]
                for (int k = 1; k <= 7; ++k)
                {
                    int off = min(max(1, int(round(float(k) * stepHalf))), APL_HL_HALO);
                    float spatialTerm = float(k * k) * inv2S2Log2;

                    float sPos = HL_TileRow[sIdx + off];
                    float dPos = sPos - cpq;
                    float wPos = exp2(-spatialTerm - (dPos * dPos) * inv2R2Log2);
                    sumVal += sPos * wPos;
                    sumW += wPos;

                    float sNeg = HL_TileRow[sIdx - off];
                    float dNeg = sNeg - cpq;
                    float wNeg = exp2(-spatialTerm - (dNeg * dNeg) * inv2R2Log2);
                    sumVal += sNeg * wNeg;
                    sumW += wNeg;
                }
                outPQ = sumVal / sumW;
            }

            tex2Dstore(StorageHLPQ_B, int2(hx, hy), outPQ);
        }
        // Finish shared row reads before any lane overwrites the next row.
        barrier();
    }
}

groupshared float HL_TileCol[(128 + APL_HL_HALO * 2) * 16];
groupshared uint HL_TileHasBright;
groupshared float HL_SourceKneePQ_V;

[shader("compute")]
void CS_HL_BilateralV(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID)
{
    if (BoostMode == 0 || ShouldBypassForScreenshot() || !IsEOTFBoostActive() || HighlightContrastStrength <= 0.01 || BoostRollOff <= 0.0)
        return;

    float4 boostParams = tex2Dfetch(SamplerBoostParams, int2(0, 0));
    if (!IsHighlightDetailActive(boostParams, true))
        return;

    int tx = int(threadID.x);
    int ty = int(threadID.y);
    int groupBaseX = int(groupID.x) * 16;
    int groupBaseY = int(groupID.y) * 128;
    int hx = groupBaseX + tx;
    int clampedX = min(hx, APL_HL_WIDTH - 1);

    float sigmaR = max(HIGHLIGHT_DETAIL_EDGE_SIGMA, 0.005);
    float stepHalf = max(HIGHLIGHT_DETAIL_RADIUS, 0.5) * 0.85;
    int maxOff = min(max(1, int(round(7.0 * stepHalf))), APL_HL_HALO);

    if (tx == 0 && ty == 0)
    {
        HL_TileHasBright = 0u;
        HL_SourceKneePQ_V = ComputeHighlightDetailSourceKneePQ(boostParams);
    }
    barrier();

    float vThresh = HL_SourceKneePQ_V - 3.0 * sigmaR;
    bool hasBright = false;

    [unroll]
    for (int r = 0; r < 8; ++r)
    {
        int ly = ty + r * 16;
        int hy = groupBaseY + ly;
        float v = tex2Dfetch(SamplerHLPQ_B, int2(clampedX, min(hy, APL_HL_HEIGHT - 1))).r;
        HL_TileCol[(APL_HL_HALO + ly) * 16 + tx] = v;
        if (hx < APL_HL_WIDTH && hy < APL_HL_HEIGHT && v >= vThresh)
            hasBright = true;
    }
    if (hasBright)
        atomicOr(HL_TileHasBright, 1u);
    barrier();

    if (HL_TileHasBright != 0u)
    {
        for (int h = ty; h < maxOff; h += 16)
        {
            int hyTop = max(groupBaseY - 1 - h, 0);
            int hyBot = min(groupBaseY + 128 + h, APL_HL_HEIGHT - 1);
            HL_TileCol[(APL_HL_HALO - 1 - h) * 16 + tx] = tex2Dfetch(SamplerHLPQ_B, int2(clampedX, hyTop)).r;
            HL_TileCol[(APL_HL_HALO + 128 + h) * 16 + tx] = tex2Dfetch(SamplerHLPQ_B, int2(clampedX, hyBot)).r;
        }
    }
    barrier();

    if (hx >= APL_HL_WIDTH)
        return;

    if (HL_TileHasBright == 0u)
    {
        [unroll]
        for (int r0 = 0; r0 < 8; ++r0)
        {
            int ly = ty + r0 * 16;
            int hy = groupBaseY + ly;
            if (hy < APL_HL_HEIGHT)
                tex2Dstore(StorageHLPQ_A, int2(hx, hy), HL_TileCol[(APL_HL_HALO + ly) * 16 + tx]);
        }
        return;
    }

    const float inv2S2Log2 = 0.05888551; // 0.5 * log2(e) / (3.5 * 3.5)
    float inv2R2Log2 = 0.72134752 / (sigmaR * sigmaR);

    [unroll]
    for (int r = 0; r < 8; ++r)
    {
        int ly = ty + r * 16;
        int hy = groupBaseY + ly;
        if (hy < APL_HL_HEIGHT)
        {
            int sy = APL_HL_HALO + ly;
            float centerPQ = HL_TileCol[sy * 16 + tx];
            float outPQ = centerPQ;

            if (centerPQ >= vThresh)
            {
                float sumVal = centerPQ;
                float sumW = 1.0;
                [unroll]
                for (int k = 1; k <= 7; ++k)
                {
                    int off = min(max(1, int(round(float(k) * stepHalf))), APL_HL_HALO);
                    float spatialTerm = float(k * k) * inv2S2Log2;

                    float sPos = HL_TileCol[(sy + off) * 16 + tx];
                    float dPos = sPos - centerPQ;
                    float wPos = exp2(-spatialTerm - (dPos * dPos) * inv2R2Log2);
                    sumVal += sPos * wPos;
                    sumW += wPos;

                    float sNeg = HL_TileCol[(sy - off) * 16 + tx];
                    float dNeg = sNeg - centerPQ;
                    float wNeg = exp2(-spatialTerm - (dNeg * dNeg) * inv2R2Log2);
                    sumVal += sNeg * wNeg;
                    sumW += wNeg;
                }
                outPQ = sumVal / sumW;
            }

            tex2Dstore(StorageHLPQ_A, int2(hx, hy), outPQ);
        }
    }
}
#endif // !STRIP_HIGHLIGHT_PASSES



// ============================================================================
// 10. MAIN OUTPUT PASS, OPTIONAL GRAPH PASSES & TECHNIQUE
// ============================================================================

#if HDR_PIPELINE_COMPILED
// Perceptual PQ / ICtCp Contrast-Adaptive Anti-Ringing HDR Sharpener (HDR-CAS).
// Cone-response intensity helpers & anti-ringing neighborhood CAS filter live in shared core.
float3 ApplyNeuralSharpenHDRFast(float3 origColor, float2 uv, int inputMode, float sharpenIntensity, out float appliedDeltaPQ)
{
    const float px = BUFFER_RCP_WIDTH;
    const float py = BUFFER_RCP_HEIGHT;
    float xL = uv.x - px;
    float xR = uv.x + px;
    float yT = uv.y - py;
    float yB = uv.y + py;

    float p0, p1, p2, p3, p4, p5, p6, p7, p8;
    float scrgbScale = max(SIGNAL_REFERENCE_NITS, 1.0) * 0.0001;
    [branch]
    if (inputMode == APL_MODE_PQ)
    {
        p4 = GetPerceptualICtCpIntensityPQ(origColor);
        p0 = GetPerceptualICtCpIntensityPQ(tex2Dlod(SamplerBackBufferPoint, float4(xL,   yT,   0.0, 0.0)).rgb);
        p1 = GetPerceptualICtCpIntensityPQ(tex2Dlod(SamplerBackBufferPoint, float4(uv.x, yT,   0.0, 0.0)).rgb);
        p2 = GetPerceptualICtCpIntensityPQ(tex2Dlod(SamplerBackBufferPoint, float4(xR,   yT,   0.0, 0.0)).rgb);
        p3 = GetPerceptualICtCpIntensityPQ(tex2Dlod(SamplerBackBufferPoint, float4(xL,   uv.y, 0.0, 0.0)).rgb);
        p5 = GetPerceptualICtCpIntensityPQ(tex2Dlod(SamplerBackBufferPoint, float4(xR,   uv.y, 0.0, 0.0)).rgb);
        p6 = GetPerceptualICtCpIntensityPQ(tex2Dlod(SamplerBackBufferPoint, float4(xL,   yB,   0.0, 0.0)).rgb);
        p7 = GetPerceptualICtCpIntensityPQ(tex2Dlod(SamplerBackBufferPoint, float4(uv.x, yB,   0.0, 0.0)).rgb);
        p8 = GetPerceptualICtCpIntensityPQ(tex2Dlod(SamplerBackBufferPoint, float4(xR,   yB,   0.0, 0.0)).rgb);
    }
    else
    {
        p4 = GetPerceptualICtCpIntensityScRGB(origColor, scrgbScale);
        p0 = GetPerceptualICtCpIntensityScRGB(tex2Dlod(SamplerBackBufferPoint, float4(xL,   yT,   0.0, 0.0)).rgb, scrgbScale);
        p1 = GetPerceptualICtCpIntensityScRGB(tex2Dlod(SamplerBackBufferPoint, float4(uv.x, yT,   0.0, 0.0)).rgb, scrgbScale);
        p2 = GetPerceptualICtCpIntensityScRGB(tex2Dlod(SamplerBackBufferPoint, float4(xR,   yT,   0.0, 0.0)).rgb, scrgbScale);
        p3 = GetPerceptualICtCpIntensityScRGB(tex2Dlod(SamplerBackBufferPoint, float4(xL,   uv.y, 0.0, 0.0)).rgb, scrgbScale);
        p5 = GetPerceptualICtCpIntensityScRGB(tex2Dlod(SamplerBackBufferPoint, float4(xR,   uv.y, 0.0, 0.0)).rgb, scrgbScale);
        p6 = GetPerceptualICtCpIntensityScRGB(tex2Dlod(SamplerBackBufferPoint, float4(xL,   yB,   0.0, 0.0)).rgb, scrgbScale);
        p7 = GetPerceptualICtCpIntensityScRGB(tex2Dlod(SamplerBackBufferPoint, float4(uv.x, yB,   0.0, 0.0)).rgb, scrgbScale);
        p8 = GetPerceptualICtCpIntensityScRGB(tex2Dlod(SamplerBackBufferPoint, float4(xR,   yB,   0.0, 0.0)).rgb, scrgbScale);
    }

    float localDeltaPQ = 0.0;
    float3 res = ApplyNeuralSharpenFromTapsCore(origColor, p0, p1, p2, p3, p4, p5, p6, p7, p8, inputMode, scrgbScale, sharpenIntensity, localDeltaPQ);
    appliedDeltaPQ = localDeltaPQ;
    return res;
}
#endif

// Cull the fullscreen triangle off-screen when screenshot exclusion fires or when all visible features are idle.
// Also hoists per-frame APL, boost parameters, linear roll-off knee, shadow/near-black thresholds, and motion sharpening out of PS_MainPass.
void VS_MainPass(
    in uint id : SV_VertexID,
    out float4 position : SV_Position,
    out float2 texcoord : TEXCOORD0,
    out nointerpolation float4 outBoostParams : TEXCOORD1,
    out nointerpolation float4 outMainMeta : TEXCOORD2,
    out nointerpolation float4 outRolloffMeta : TEXCOORD3,
    out nointerpolation float4 outShadowLiftMeta : TEXCOORD4,
    out nointerpolation float4 outFastLutMeta : TEXCOORD5)
{
    bool bypassShot = ShouldBypassForScreenshot();
    bool shaderActive = !bypassShot && IsShaderActiveForInputMode();
    bool boostActive = EnableEOTFBoost && shaderActive;

    float4 aplData = 0.0.xxxx;
    float4 boostParams = float4(1.0, 0.0, 1.0, 0.0);
    float boostedKneeNits = 0.0;
    float sourceKneeNits = 10000.0;

    if (boostActive)
    {
        aplData = tex2Dfetch(SamplerAPL, int2(0, 0));
        if (aplData.a > 1e-6)
        {
            boostParams = tex2Dlod(SamplerBoostParams, float4(0.5, 0.5, 0.0, 0.0));
            if (boostParams.g > 0.0)
            {
                float kneePQ = saturate(saturate(boostParams.b) * boostParams.g + PQ_BLACK);
                boostedKneeNits = PQToLinearScalar(kneePQ) * 10000.0;
                sourceKneeNits = boostedKneeNits / max(boostParams.r, 1.0);
            }
        }
    }

    float outputChannelLimitNits = (BoostRollOff > 0.0) ? clamp(BoostRollOff, 1.0, 10000.0) : 10000.0;
    float cpCeilingNits = min(outputChannelLimitNits, max(APLReferenceWhiteNits, 1.0));
    float cpMaxNits = IsColorPreserveEnabled()
        ? ComputeColorPreserveIdentityMaxNitsCore(boostParams.r, cpCeilingNits, COLOR_PRESERVING_BOOST_KNEE)
        : 10000.0;
    float fastMaxNits = min(sourceKneeNits, cpMaxNits);
    float safeFastMaxNits = (fastMaxNits < 9999.0) ? (fastMaxNits * 0.999) : 10000.0;
    float fastLutMaxPQ = (safeFastMaxNits < 9999.0) ? NitsToPQ(safeFastMaxNits) : 1.0;
    float fastScrgbMaxNits = safeFastMaxNits;

    float effectiveSharpenIntensity = 0.0;
#if HDR_PIPELINE_COMPILED
    if (shaderActive && EnableNeuralSharpen)
    {
        effectiveSharpenIntensity = max(NeuralSharpenIntensity, 0.0);
        if (NeuralSharpenMotionBoost > 0.0001)
        {
            float motionFactor = saturate(tex2Dlod(SamplerNeuralMotionState, float4(0.125, 0.5, 0.0, 0.0)).r);
            effectiveSharpenIntensity += NeuralSharpenMotionBoost * motionFactor;
        }
    }
#endif

    float shadowFloorPQ = PQ_BLACK;
    float shadowFullPQ = 0.0;
    if (boostActive && EnableShadowProtection && ShadowProtectNits > 0.0)
    {
        shadowFloorPQ = max(NitsToPQ(ShadowProtectNits), PQ_BLACK);
        shadowFullPQ = NitsToPQ(ShadowProtectNits * 4.0);
    }

    float liftRangePQ = 0.0;
#if ENABLE_NEAR_BLACK_LIFT
    if (!bypassShot && IsNearBlackLiftActive())
        liftRangePQ = NitsToPQ(EffectiveNearBlackLiftRangeNits());
#endif

    bool needsMainPass = !bypassShot && ShowOSD;
    if (shaderActive)
    {
        needsMainPass = needsMainPass
            || (boostActive && aplData.a > 1e-6)
            || (effectiveSharpenIntensity > 0.0001)
            || IsNearBlackLiftActive()
            || EnableSplitScreenCompare;
#if ENABLE_APL_GRAPH
        needsMainPass = needsMainPass || ShowAPLGraph;
#endif
    }

    outBoostParams = boostParams;
    outMainMeta = float4(aplData.g, aplData.a, boostedKneeNits, 0.0);
    float kneeStart = saturate(boostParams.b);
    float shoulderSpan = max(1.0 - kneeStart, 1e-6);
    float compressionSpan = max(boostParams.a, 1e-6);
    float shoulderPower = max(shoulderSpan / compressionSpan, 1.0);
    outRolloffMeta = float4(kneeStart, shoulderSpan, compressionSpan, shoulderPower);
    outShadowLiftMeta = float4(effectiveSharpenIntensity, shadowFloorPQ, shadowFullPQ, liftRangePQ);
    outFastLutMeta = float4(fastLutMaxPQ, fastScrgbMaxNits, cpMaxNits, sourceKneeNits);

    if (!needsMainPass)
    {
        texcoord = 0.0.xx;
        position = float4(-2.0, -2.0, 0.0, 1.0);
        return;
    }

    texcoord.x = (id == 2) ? 2.0 : 0.0;
    texcoord.y = (id == 1) ? 2.0 : 0.0;
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 RunMainPass(
    float4 vpos,
    float2 texcoord,
    float4 boostParams,
    float4 mainMeta,
    float4 rolloffMeta,
    float4 shadowLiftMeta,
    float4 fastLutMeta,
    bool allowHighlightDetail)
{
    int inputMode = ResolveEffectiveAPLInputMode();
    float3 origColor = SanitizeFiniteRGB(tex2Dlod(SamplerBackBufferPoint, float4(texcoord, 0.0, 0.0)).rgb);
    if (inputMode == APL_MODE_PQ)
        origColor = saturate(origColor);
    float3 finalColor = origColor;

    if (!ShouldBypassForScreenshot())
    {
        bool shaderActive = (inputMode < APL_MODE_SDR);
        bool boostActive = EnableEOTFBoost && shaderActive;
        float sharpenIntensity = shadowLiftMeta.x;
        float sharpenDeltaPQ = 0.0;
        float3 color = origColor;

        if (shaderActive)
        {
#if HDR_PIPELINE_COMPILED
            [branch]
            if (sharpenIntensity > 0.0001)
                color = ApplyNeuralSharpenHDRFast(origColor, texcoord, inputMode, sharpenIntensity, sharpenDeltaPQ);
#endif

            if (boostActive && mainMeta.y > 1e-6)
            {
                int2 pixelCoord = clamp(int2(vpos.xy), int2(0, 0), int2(BUFFER_WIDTH - 1, BUFFER_HEIGHT - 1));
                finalColor = ApplyHDRBrightnessBoost(
                    color,
                    sharpenDeltaPQ,
                    boostParams,
                    mainMeta.z,
                    fastLutMeta,
                    shadowLiftMeta.y,
                    shadowLiftMeta.z,
                    pixelCoord,
                    rolloffMeta,
                    allowHighlightDetail
                );
            }
            else
            {
                finalColor = color;
            }

            finalColor = ApplyNearBlackLift(finalColor, shadowLiftMeta.w);

            if (EnableSplitScreenCompare)
            {
                if (texcoord.x < SplitScreenPosition)
                {
                    finalColor = origColor;
                }
                else if (abs(texcoord.x - SplitScreenPosition) < (1.5 * BUFFER_RCP_WIDTH))
                {
                    float divScalar = (inputMode == APL_MODE_PQ)
                        ? LinearToPQBT2100(saturate(250.0 / 10000.0))
                        : (250.0 / max(SIGNAL_REFERENCE_NITS, 1.0));
                    finalColor = divScalar.xxx;
                }
            }

            if (inputMode == APL_MODE_PQ)
            {
                int2 ditherCoord = clamp(int2(vpos.xy), int2(0, 0), int2(BUFFER_WIDTH - 1, BUFFER_HEIGHT - 1));
                finalColor = ApplyPQ10BitTPDFDitherCore(saturate(SanitizeFiniteRGB(finalColor)), origColor, ditherCoord);
            }
        }

        if (ShowOSD)
        {
            float rawInputAPL = 0.0;
            float outputAPL = 0.0;
            float currentMaxSceneNits = 0.0;
            if (shaderActive)
            {
                float4 instantData = tex2Dlod(SamplerAPLInstant, float4(0.5, 0.5, 0.0, 0.0));
                rawInputAPL = saturate(instantData.r);
                outputAPL = boostActive ? saturate(mainMeta.x) : rawInputAPL;
                currentMaxSceneNits = max(instantData.g, 0.0);
            }
            finalColor = DrawStatsOverlay(
                texcoord,
                finalColor,
                rawInputAPL,
                outputAPL,
                currentMaxSceneNits,
                inputMode
            );
        }

#if ENABLE_APL_GRAPH
        if (shaderActive && ShowAPLGraph)
            finalColor = DrawAPLGraphOverlay(texcoord, finalColor);
#endif
    }

    if (inputMode == APL_MODE_PQ)
        finalColor = saturate(SanitizeFiniteRGB(finalColor));
    else if (inputMode == APL_MODE_SCRGB)
        finalColor = ClampScRGBFP16Safe(finalColor);
    else
        finalColor = SanitizeFiniteRGB(finalColor);

    return float4(finalColor, 1.0);
}

float4 PS_MainPass(
    float4 vpos : SV_Position,
    float2 texcoord : TEXCOORD0,
    nointerpolation float4 boostParams : TEXCOORD1,
    nointerpolation float4 mainMeta : TEXCOORD2,
    nointerpolation float4 rolloffMeta : TEXCOORD3,
    nointerpolation float4 shadowLiftMeta : TEXCOORD4,
    nointerpolation float4 fastLutMeta : TEXCOORD5) : SV_Target
{
    bool allowHighlightDetail = (BoostMode != 0) && (STRIP_HIGHLIGHT_PASSES == 0);
    return RunMainPass(vpos, texcoord, boostParams, mainMeta, rolloffMeta, shadowLiftMeta, fastLutMeta, allowHighlightDetail);
}

#if ENABLE_APL_GRAPH
void VS_GraphPass(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD0)
{
    if (!ShowAPLGraph || ShouldBypassForScreenshot() || !IsShaderActiveForInputMode())
    {
        texcoord = 0.0.xx;
        position = float4(-2.0, -2.0, 0.0, 1.0);
        return;
    }
    PostProcessVS(id, position, texcoord);
}

// Solve one fixed operating point for the standard APL graph.
float ComputeAPLGraphLiveOperatingPoint(float rawAPLPercent)
{
    return SolveUniformSceneDisplayAPL(saturate(rawAPLPercent * 0.01));
}

float4 PS_CalcGraphParams(float4 vpos : SV_Position, float2 texcoord : TexCoord) : SV_Target
{
    if (ShouldBypassForScreenshot())
        discard;
    float4 result = 0.0.xxxx;
    if (IsShaderActiveForInputMode() && ShowAPLGraph)
    {
        float graphAxisMaxNits = clamp(GraphAxisMaxNits, 1.0, 10000.0);
        float graphAxisMaxPQ = GraphUsePQSpace ? max(NitsToPQ(graphAxisMaxNits), 1e-6) : 0.0;

        if (GraphUseFullFieldWindowProjection)
        {
            result = float4(0.0, 0.0, graphAxisMaxPQ, 0.0);
        }
        else
        {
            float graphRawAPLPercent = clamp(GraphAPLIndex, 0.0, 100.0);
            float graphClosedLoopAPL = ComputeAPLGraphLiveOperatingPoint(graphRawAPLPercent);
            float graphClosedLoopAPLPercent = graphClosedLoopAPL * 100.0;
            float maxMeasuredNits = GetAPLMaxMeasuredNits(graphClosedLoopAPLPercent);
            result = float4(graphClosedLoopAPLPercent, maxMeasuredNits, graphAxisMaxPQ, 0.0);
        }
    }
    return result;
}

float4 ComputeAPLGraphLiveProjection(float displayAPL, float maxMeasuredNits, float inputNits)
{
    float safeInputNits = max(inputNits, 0.0);
    float remappedSignalNits = safeInputNits;

    if (EnableEOTFBoost && displayAPL > 1e-6)
    {
        float sceneLogGain = ComputeSceneLogGainFromAPL(displayAPL);
        float4 liveBoostParams = ComputeBoostRolloffParamsFromSceneLogGain(sceneLogGain);
        remappedSignalNits = ComputePostBoostNitsForSample(safeInputNits, safeInputNits, liveBoostParams);
    }
    else if (EnableEOTFBoost)
    {
        remappedSignalNits = ApplyNearBlackLiftToLumaNits(safeInputNits);
    }

    float displayAPLPercent = displayAPL * 100.0;
    float predictedMeasuredOutputNits = SampleCorrectedOutputNitsForAPL(
        displayAPLPercent, remappedSignalNits, maxMeasuredNits);

    return float4(remappedSignalNits, predictedMeasuredOutputNits, displayAPL, 1.0);
}

float4 PS_CalcGraphProjection(float4 vpos : SV_Position, float2 texcoord : TexCoord) : SV_Target
{
    if (ShouldBypassForScreenshot())
        discard;
    float4 result = 0.0.xxxx;
    if (IsShaderActiveForInputMode() && ShowAPLGraph)
    {
        int sampleIndex = min(int(vpos.x), GRAPH_CURVE_SAMPLES - 1);
        float t = float(sampleIndex) / float(GRAPH_CURVE_SAMPLES - 1);

        float graphAxisMaxNits = clamp(GraphAxisMaxNits, 1.0, 10000.0);
        float4 graphParams = tex2Dlod(SamplerGraphParams, float4(0.5, 0.5, 0.0, 0.0));
        float graphAxisMaxPQ = GraphUsePQSpace ? max(graphParams.b, 1e-6) : 0.0;
        float inputNits = GraphSampleNitsFromFraction(t, graphAxisMaxNits, graphAxisMaxPQ);
        float limitedInputNits = ApplyGraphInputSignalLimitNits(inputNits);

        if (GraphUseFullFieldWindowProjection)
        {
            result = ComputeFullFieldLiveProjectionByMode(GraphProjectionWindowSize, limitedInputNits);
        }
        else
        {
            float graphClosedLoopAPL = saturate(graphParams.r * 0.01);
            float graphMaxMeasuredNits = max(graphParams.g, 0.0);
            result = ComputeAPLGraphLiveProjection(graphClosedLoopAPL, graphMaxMeasuredNits, limitedInputNits);
        }
    }
    return result;
}

float4 PS_CalcGraphLines(float4 vpos : SV_Position, float2 texcoord : TexCoord) : SV_Target
{
    if (ShouldBypassForScreenshot())
        discard;
    float4 result = float4(-1.0, -1.0, -1.0, -1.0);
    if (IsShaderActiveForInputMode() && ShowAPLGraph)
    {
        int idx = int(vpos.x);

        float aspect       = ReShade::ScreenSize.x / ReShade::ScreenSize.y;
        float2 graphPos    = float2(0.055 * aspect, 0.48);
        float2 graphSize   = float2(0.43  * aspect, 0.44);
        float  tickLen     = graphSize.y * 0.018;

        float graphAxisMaxNits = clamp(GraphAxisMaxNits, 1.0, 10000.0);
        float4 graphParams     = tex2Dlod(SamplerGraphParams, float4(0.5, 0.5, 0.0, 0.0));
        float  graphAxisMaxPQ  = GraphUsePQSpace ? max(graphParams.b, 1e-6) : 0.0;

        float2 a = 0.0, b = 0.0;
        bool validLine = true;

        if (idx < 9)
        {
            int i = idx + 1;
            float tickValue = GraphTickValueFromFractionWithPQMax(float(i) / 10.0, graphAxisMaxNits, graphAxisMaxPQ);
            a = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, tickValue, 0.0);
            b = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, tickValue, graphAxisMaxNits);
        }
        else if (idx < 18)
        {
            int i = idx - 9 + 1;
            float tickValue = GraphTickValueFromFractionWithPQMax(float(i) / 10.0, graphAxisMaxNits, graphAxisMaxPQ);
            a = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, 0.0, tickValue);
            b = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, graphAxisMaxNits, tickValue);
        }
        else if (idx < 24)
        {
            int i = idx - 18;
            float tickValue = GraphTickValueFromFractionWithPQMax(float(i) / 5.0, graphAxisMaxNits, graphAxisMaxPQ);
            float2 xTick = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, tickValue, 0.0);
            a = xTick + float2(0.0, -tickLen);
            b = xTick;
        }
        else if (idx < 30)
        {
            int i = idx - 24;
            float tickValue = GraphTickValueFromFractionWithPQMax(float(i) / 5.0, graphAxisMaxNits, graphAxisMaxPQ);
            float2 yTick = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, 0.0, tickValue);
            a = yTick;
            b = yTick + float2(tickLen, 0.0);
        }
        else if (idx == 30)
        {
            a = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, 0.0, 0.0);
            b = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, graphAxisMaxNits, graphAxisMaxNits);
        }
        else
        {
            validLine = false;
        }

        if (validLine)
            result = float4(a, b);
    }
    return result;
}

float4 PS_CalcGraphCurves(float4 vpos : SV_Position, float2 texcoord : TexCoord) : SV_Target
{
    static const float4 SENTINEL = float4(-1.0, -1.0, -1.0, -1.0);

    if (ShouldBypassForScreenshot())
        discard;
    float4 result = SENTINEL;
    int s   = int(vpos.x);
    int row = int(vpos.y);

    if (IsShaderActiveForInputMode() && ShowAPLGraph && s < GRAPH_CURVE_SAMPLES - 1)
    {
        float aspect           = ReShade::ScreenSize.x / ReShade::ScreenSize.y;
        float2 graphPos        = float2(0.055 * aspect, 0.48);
        float2 graphSize       = float2(0.43  * aspect, 0.44);
        float graphAxisMaxNits = clamp(GraphAxisMaxNits, 1.0, 10000.0);

        float4 graphParams        = tex2Dlod(SamplerGraphParams, float4(0.5, 0.5, 0.0, 0.0));
        float  graphAxisMaxPQ     = GraphUsePQSpace ? max(graphParams.b, 1e-6) : 0.0;
        float  graphRawAPLPercent = clamp(GraphAPLIndex, 0.0, 100.0);

        bool useFF = GraphUseFullFieldWindowProjection;
        int fullFieldWindowMode = GraphProjectionWindowSize;

        float t0 = float(s)     / float(GRAPH_CURVE_SAMPLES - 1);
        float t1 = float(s + 1) / float(GRAPH_CURVE_SAMPLES - 1);
        float x0 = GraphSampleNitsFromFraction(t0, graphAxisMaxNits, graphAxisMaxPQ);
        float x1 = GraphSampleNitsFromFraction(t1, graphAxisMaxNits, graphAxisMaxPQ);

        float graphMaxMeasuredNits = useFF
            ? GetFullFieldMeasuredMaxOutputNitsByMode(fullFieldWindowMode)
            : graphParams.g;

        static const float invGraphSamples = 1.0 / float(GRAPH_CURVE_SAMPLES);
        float4 graphProjection0 = 0.0.xxxx;
        float4 graphProjection1 = 0.0.xxxx;

        if (row <= GCURVE_CORRECTED)
        {
            graphProjection0 = tex2Dlod(
                SamplerGraphProjection,
                float4((float(s) + 0.5) * invGraphSamples, 0.5, 0.0, 0.0)
            );
            graphProjection1 = tex2Dlod(
                SamplerGraphProjection,
                float4((float(s + 1) + 0.5) * invGraphSamples, 0.5, 0.0, 0.0)
            );
        }

        if (row == GCURVE_REMAPPED)
        {
            float y0 = graphProjection0.r;
            float y1 = graphProjection1.r;

            if (graphProjection0.a > 0.0 && graphProjection1.a > 0.0)
            {
                float2 a = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, x0, y0);
                float2 b = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, x1, y1);
                result = float4(a, b);
            }
        }
        else if (row == GCURVE_CORRECTED)
        {
            float y0 = graphProjection0.g;
            float y1 = graphProjection1.g;

            if (graphProjection0.a > 0.0 && graphProjection1.a > 0.0)
            {
                float2 a = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, x0, y0);
                float2 b = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, x1, y1);
                result = float4(a, b);
            }
        }
        else if (row == GCURVE_MEASURED)
        {
            float measuredMaxInputNits = useFF
                ? GetFullFieldMeasuredMaxInputNitsByMode(fullFieldWindowMode)
                : GetGraphMeasuredMaxInputNits();

            if (x0 < measuredMaxInputNits)
            {
                float mx1 = min(x1, measuredMaxInputNits);
                float y0  = ComputeGraphCurveMeasuredRawOutputNits(useFF, fullFieldWindowMode, graphRawAPLPercent, x0);
                float y1  = ComputeGraphCurveMeasuredRawOutputNits(useFF, fullFieldWindowMode, graphRawAPLPercent, mx1);
                float2 a  = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, x0, y0);
                float2 b  = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, mx1, y1);
                result = float4(a, b);
            }
        }
        else
        {
            float idealReferencePeakNits = max(graphMaxMeasuredNits, 0.0);
            if (GraphShowBT2390Reference && idealReferencePeakNits > 0.0)
            {
                float lx0 = ApplyGraphInputSignalLimitNits(x0);
                float lx1 = ApplyGraphInputSignalLimitNits(x1);
                float y0  = ComputeBT2390ReferenceOutputNits(lx0, graphAxisMaxNits, idealReferencePeakNits);
                float y1  = ComputeBT2390ReferenceOutputNits(lx1, graphAxisMaxNits, idealReferencePeakNits);
                float2 a  = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, x0, y0);
                float2 b  = ToGraphPointWithPQMax(graphPos, graphSize, graphAxisMaxNits, graphAxisMaxPQ, x1, y1);
                result = float4(a, b);
            }
        }
    }
    return result;
}
#endif

#if !HDR_PIPELINE_COMPILED
// Lightweight SDR-only pass: strips HDR compute/bilateral passes, culls off-screen
// when the OSD is hidden, and hardware-blends the OSD when visible.
void VS_SDR_OSD(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD0)
{
    if (!ShowOSD || ShouldBypassForScreenshot())
    {
        texcoord = 0.0.xx;
        position = float4(-2.0, -2.0, 0.0, 1.0);
        return;
    }

    texcoord.x = (id == 2) ? 2.0 : 0.0;
    texcoord.y = (id == 1) ? 2.0 : 0.0;
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 PS_SDR_OSD(float4 vpos : SV_Position, float2 texcoord : TEXCOORD0) : SV_Target
{
    float4 overlay = ComputeStatsOverlayBlend(texcoord, 0.0, 0.0, 0.0, APL_MODE_SDR);
    if (overlay.a <= 0.0)
        discard;
    return overlay;
}
#endif

// Single canonical technique supporting both Fast (BoostMode = 0) and Full (BoostMode = 1)
// in one preset-stable binding, plus visible screenshot exclusion via ExcludeFromScreenshots.
technique EOTF_Boost_FO32U2P_F06_v3 <
    ui_label = "FO32U2P HDR Brightness Boost";
    ui_tooltip = "Restores HDR scene brightness dimmed by your monitor while preserving pure 0.000-nit QD-OLED blacks. Switch between Fast (best FPS) and Full (extra highlight contrast) in Boost Quality Mode.";
>
{
#if HDR_PIPELINE_COMPILED
    pass APL_FrameSetup_And_RowHistogramClear
    {
        ComputeShader = CS_SetupAndClearAPLFullFrameRowHistograms<256, 1, 1>;
        DispatchSizeX = 1;
        DispatchSizeY = 1;
        DispatchSizeZ = 1;
        GenerateMipMaps = false;
    }

    pass APL_FullFrame_RowHistogramBuild
    {
        ComputeShader = CS_BuildAPLFullFrameRowHistogram<16, 16, 1>;
        DispatchSizeX = APL_FFH_TILE_COUNT_X;
        DispatchSizeY = APL_FFH_ROLLING_ROW_SLOTS;
        DispatchSizeZ = 1;
        GenerateMipMaps = false;
    }

    pass APL_Response_Solve_Smooth_And_Boost_Params
    {
        ComputeShader = CS_EvaluateSolveAndSmoothAPLFullFrameHistogram<256, 1, 1>;
        DispatchSizeX = 2;
        DispatchSizeY = 1;
        DispatchSizeZ = 1;
        GenerateMipMaps = false;
    }

#if ENABLE_APL_GRAPH
    pass Graph_Params
    {
        VertexShader = VS_GraphPass;
        PixelShader = PS_CalcGraphParams;
        RenderTarget = TexGraphParams;
    }

    pass Graph_Projection
    {
        VertexShader = VS_GraphPass;
        PixelShader = PS_CalcGraphProjection;
        RenderTarget = TexGraphProjection;
    }

    pass Graph_Lines
    {
        VertexShader = VS_GraphPass;
        PixelShader = PS_CalcGraphLines;
        RenderTarget = TexGraphLines;
    }

    pass Graph_Curves
    {
        VertexShader = VS_GraphPass;
        PixelShader = PS_CalcGraphCurves;
        RenderTarget = TexGraphCurves;
    }
#endif

#if !STRIP_HIGHLIGHT_PASSES
    pass HL_Extract_And_Bilateral_H
    {
        ComputeShader = CS_HL_ExtractAndBilateralH<128, 1, 1>;
        DispatchSizeX = (APL_HL_WIDTH + 127) / 128;
        DispatchSizeY = (APL_HL_HEIGHT + 3) / 4;
        DispatchSizeZ = 1;
        GenerateMipMaps = false;
    }

    pass HL_Bilateral_V
    {
        ComputeShader = CS_HL_BilateralV<16, 16, 1>;
        DispatchSizeX = (APL_HL_WIDTH + 15) / 16;
        DispatchSizeY = (APL_HL_HEIGHT + 127) / 128;
        DispatchSizeZ = 1;
        GenerateMipMaps = false;
    }
#endif

    pass Main_Boost
    {
        VertexShader = VS_MainPass;
        PixelShader = PS_MainPass;
    }
#else
    pass SDR_OSD_Bypass
    {
        VertexShader = VS_SDR_OSD;
        PixelShader = PS_SDR_OSD;
        BlendEnable = true;
        SrcBlend = ONE;
        DestBlend = INVSRCALPHA;
        SrcBlendAlpha = ZERO;
        DestBlendAlpha = ONE;
    }
#endif
}
