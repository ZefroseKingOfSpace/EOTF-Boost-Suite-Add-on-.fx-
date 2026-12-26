// ============================================================================
// addon_shaders.hlsl — Compute Shader Suite for FO32U2P_EOTF_PreFG.addon64
// Single shared FO32U2P (F06) math core via #include "fo32u2p_f06_eotf_core.hlsli".
// Strict SM 5.0 (D3D11 fxc /WX) & SM 6.0 (D3D12 dxc -WX) compliance:
//   - <= 8 UAVs per stage, zero simultaneous SRV+UAV aliasing
//   - Typed UAV reads restricted to single-channel R32_SINT / R32_FLOAT only
// ============================================================================

#include "fo32u2p_f06_eotf_core.hlsli"

cbuffer AddonCB : register(b0)
{
    uint   BufferWidth;
    uint   BufferHeight;
    float  BufferRcpWidth;
    float  BufferRcpHeight;

    uint   MeasurementClockMs;
    uint   EnableEOTFBoost;
    uint   BoostMode;                 // 0 = Fast (no highlight passes), 1 = Full
    int    EffectiveInputMode;        // 0 = scRGB, 1 = PQ

    float  MaxAPLBoostStrength;
    float  BoostRollOff;
    float  HighlightContrastStrength;
    uint   EnableShadowProtection;

    float  ShadowProtectNits;
    uint   EnableNearBlackLift;
    float  NearBlackLiftNits;
    float  NearBlackLiftRangeNits;

    uint   EnableColorPreserve;
    float  ColorPreservingBoostPercent;
    float  ColorPreservingBoostKnee;
    float  BoostRollOffShape;

    uint   EnablePerAPLBoostStrength;
    uint   APLMeasurementRate;
    float  TransitionSpeed;
    float  TransitionFallScale;

    float4 PerAPLStrength03_10;
    float4 PerAPLStrength14_25;
    float4 PerAPLStrength35_100;

    float  CompensationFreezeAPLPercent;
    float  APLReferenceWhiteNits;
    uint   EnableNeuralSharpen;
    float  NeuralSharpenIntensity;

    float  NeuralSharpenMotionBoost;
    uint   EnableSplitScreenCompare;
    float  SplitScreenPosition;
    uint   ShowOSD;

    float  OSDBrightness;
    uint   RollingPhases;
    uint   TileCountX;
    uint   TileCountY;

    uint   RollingRowSlots;
    uint   HalfWidth;
    uint   HalfHeight;
    float  PreUIWhiteNits;

    int    PreUIGamma;
    uint   HudMeasurePass;
    uint   UseHudAplDelta;
    uint   Pad2;
};

static const float SignalReferenceNits = 80.0;

SamplerState SamplerPointClamp  : register(s0);
SamplerState SamplerLinearClamp : register(s1);

// Contiguous per-stage SRVs (t0..t(K-1)) and UAVs (u0..u(M-1)) are declared inside each #ifdef STAGE_* block.

// ----------------------------------------------------------------------------
// Shared Shader Helpers
// ----------------------------------------------------------------------------
bool Addon_IsColorPreserveActive()
{
    return (EnableColorPreserve != 0u) && (ColorPreservingBoostPercent > 0.0);
}

bool Addon_IsHdrMode()
{
    return IsHdrInputModeCore(EffectiveInputMode);
}

float3 Addon_DecodeInputColor(float3 raw)
{
    return (EffectiveInputMode == APL_MODE_RENODX_PREUI)
        ? PreUIToScRGB709Core(raw, PreUIWhiteNits, PreUIGamma)
        : raw;
}

bool Addon_IsBoostActive()
{
    return (EnableEOTFBoost != 0u) && Addon_IsHdrMode();
}

bool Addon_NeedsAPLProcessing()
{
    return Addon_IsHdrMode() && ((EnableEOTFBoost != 0u) || (ShowOSD != 0u));
}

bool Addon_IsNearBlackLiftActive()
{
    return Addon_IsBoostActive() && (EnableNearBlackLift != 0u) && (NearBlackLiftNits > 1e-6);
}

int Addon_ActiveHistogramBins()
{
    return (Addon_IsBoostActive() && Addon_IsColorPreserveActive()) ? APL_FFH_MAX_BINS : APL_FFH_LUMA_BINS;
}

int2 Addon_RowHistogramCoord(int rowIndex, int binIndex)
{
    int binY = binIndex >> 4;
    int binX = binIndex & 15;
    return int2(binX, rowIndex * APL_FFH_BLOCK_H + binY);
}

int2 Addon_RowExactMaxLumaCoord(int rowIndex)
{
    return int2(APL_FFH_AUX_X, rowIndex * APL_FFH_BLOCK_H);
}

int Addon_DecodeStoredRollingPhase(float storedPhase)
{
    uint maxPhases = max(RollingPhases, 1u);
    int rounded = int(floor(storedPhase + 0.5));
    int modVal = (rounded >= 0)
        ? int(uint(rounded) % maxPhases)
        : -int(uint(-rounded) % maxPhases);
    return (modVal < 0) ? (modVal + int(maxPhases)) : modVal;
}

int Addon_AdvanceRollingPhase(int currentPhase, int phasesAdvanced)
{
    uint maxPhases = max(RollingPhases, 1u);
    uint sum = uint(max(currentPhase, 0)) + uint(max(phasesAdvanced, 0));
    return int(sum % maxPhases);
}

int Addon_GetPhysicalRowFromDispatchSlot(int dispatchRowSlot, int rollingPhase)
{
    int step = max(int(RollingPhases), 1);
    return dispatchRowSlot * step + rollingPhase;
}

int Addon_GetExpectedRowPixelCount(int rowIndex)
{
    int y0 = rowIndex * APL_FFH_TILE_SIZE;
    int rowHeight = clamp(int(BufferHeight) - y0, 0, APL_FFH_TILE_SIZE);
    return int(BufferWidth) * rowHeight;
}

int Addon_GetExpectedTilePixelCount(int tileX, int rowIndex)
{
    int x0 = tileX * APL_FFH_TILE_SIZE;
    int y0 = rowIndex * APL_FFH_TILE_SIZE;
    int tileW = clamp(int(BufferWidth) - x0, 0, APL_FFH_TILE_SIZE);
    int tileH = clamp(int(BufferHeight) - y0, 0, APL_FFH_TILE_SIZE);
    return tileW * tileH;
}

int Addon_GetRollingHistogramSignature(bool colorHistogram)
{
    int baseSig = colorHistogram ? 1 : 0;
    baseSig += (EffectiveInputMode << 3);
    baseSig += ((int(BufferWidth) & 15) << 6);
    return (baseSig & 2047) + 1;
}

bool Addon_IsHighlightDetailActive(float4 boostParams)
{
    return (BoostMode != 0u)
        && Addon_IsBoostActive()
        && (HighlightContrastStrength > 0.01)
        && (BoostRollOff > 0.0)
        && (boostParams.r > 1.000001)
        && (boostParams.g > 0.0);
}

// ============================================================================
// STAGE 1: CS_SetupAndClear
// ============================================================================
#ifdef STAGE_SETUP
Texture2D<float4> SrvAPLInstant : register(t0);
Texture2D<float4> SrvAPL        : register(t1);

RWTexture2D<int>    UavAPLMeasurementClock : register(u0);
RWTexture2D<float4> UavAPLPrev             : register(u1);
RWTexture2D<float>  UavAPLFastPQNits       : register(u2);
RWTexture2D<int>    UavAPLRowHistCount     : register(u3);
RWTexture2D<int>    UavAPLRowHistOffset10  : register(u4);
RWTexture2D<int>    UavAPLRowHistMaxNits   : register(u5);
RWTexture2D<int>    UavAPLRowMeta          : register(u6);

groupshared int gs_SetupStartPhase;
groupshared int gs_SetupPhasesToRun;

int Setup_ClaimMeasurementPhases(bool hasPrevious)
{
    int maxPhases = max(int(RollingPhases), 1);
    int rate = clamp(int(APLMeasurementRate), 30, 360);
    uint nowMs = MeasurementClockMs;
    int resultPhases = maxPhases;

    if (!hasPrevious)
    {
        UavAPLMeasurementClock[int2(0, 0)] = int(nowMs);
        UavAPLMeasurementClock[int2(1, 0)] = 0;
        UavAPLMeasurementClock[int2(2, 0)] = rate;
    }
    else
    {
        uint lastMs = uint(UavAPLMeasurementClock[int2(0, 0)]);
        int lastRate = UavAPLMeasurementClock[int2(2, 0)];
        uint deltaMs = min(nowMs - lastMs, 10000u);
        if (rate != lastRate)
        {
            UavAPLMeasurementClock[int2(0, 0)] = int(nowMs);
            UavAPLMeasurementClock[int2(1, 0)] = 0;
            UavAPLMeasurementClock[int2(2, 0)] = rate;
        }
        else
        {
            int credit = UavAPLMeasurementClock[int2(1, 0)];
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

                UavAPLMeasurementClock[int2(0, 0)] = int(nowMs);
                UavAPLMeasurementClock[int2(1, 0)] = newCredit;
                UavAPLMeasurementClock[int2(2, 0)] = rate;
            }
        }
    }

    return resultPhases;
}

void Setup_UpdateSmoothClock(bool hasPrevious)
{
    uint nowMs = MeasurementClockMs;
    if (!hasPrevious)
    {
        UavAPLMeasurementClock[int2(3, 0)] = int(nowMs);
        UavAPLMeasurementClock[int2(4, 0)] = 0;
        return;
    }

    uint lastSmoothMs = uint(UavAPLMeasurementClock[int2(3, 0)]);
    uint deltaMs = min(nowMs - lastSmoothMs, 60000u);
    UavAPLMeasurementClock[int2(3, 0)] = int(nowMs);
    UavAPLMeasurementClock[int2(4, 0)] = int(deltaMs);
}

[numthreads(256, 1, 1)]
void CS_SetupAndClear(uint3 threadID : SV_GroupThreadID)
{
    int localIndex = int(threadID.x);
    bool aplActive = Addon_NeedsAPLProcessing();
    bool boostActive = Addon_IsBoostActive();
    int activeBins = Addon_ActiveHistogramBins();
    bool needsMaxHistogram = boostActive && Addon_IsColorPreserveActive();
    bool trackExactMax = aplActive && (ShowOSD != 0u);

    if (localIndex == 0)
    {
        float4 previousAPL = float4(0.0, 0.0, 0.0, 0.0);
        float4 previousState = float4(0.0, 0.0, 0.0, 0.0);
        float storedPhase = 0.0;
        if (aplActive)
        {
            previousAPL = SrvAPL.Load(int3(0, 0, 0));
            previousState = SrvAPL.Load(int3(1, 0, 0));
            storedPhase = SrvAPLInstant.Load(int3(0, 0, 0)).b;
        }
        int startPhase = Addon_DecodeStoredRollingPhase(storedPhase);
        int phasesToRun = aplActive ? Setup_ClaimMeasurementPhases(previousAPL.b > 0.0) : 0;

        Setup_UpdateSmoothClock(aplActive && (previousAPL.b > 0.0));

        gs_SetupStartPhase = startPhase;
        gs_SetupPhasesToRun = phasesToRun;

        int encodedPhase = (phasesToRun <= 0) ? -1 : (int(uint(phasesToRun) << 8u) | (startPhase & 255));
        UavAPLPrev[int2(0, 0)] = float4(previousAPL.r, float(encodedPhase), previousAPL.b, previousAPL.a);
        UavAPLPrev[int2(1, 0)] = previousState;
    }
    GroupMemoryBarrierWithGroupSync();

    if (gs_SetupPhasesToRun <= 0 || !aplActive)
        return;

    if (EffectiveInputMode == APL_MODE_PQ && localIndex < 129)
    {
        float pqCode = float(localIndex) * (1.0 / 128.0);
        UavAPLFastPQNits[int2(localIndex, 0)] = PQToLinearScalar(pqCode) * 10000.0;
    }

    int rowSlots = int(RollingRowSlots);
    int tileCountY = int(TileCountY);
    int signature = Addon_GetRollingHistogramSignature(needsMaxHistogram);
    int totalEntries = rowSlots * activeBins;

    if (!trackExactMax)
    {
        [loop]
        for (int rowIndex = localIndex; rowIndex < tileCountY; rowIndex += 256)
            UavAPLRowHistCount[Addon_RowExactMaxLumaCoord(rowIndex)] = 0;
    }

    [loop]
    for (int p = 0; p < gs_SetupPhasesToRun; ++p)
    {
        int phase = Addon_AdvanceRollingPhase(gs_SetupStartPhase, p);
        [loop]
        for (int entry = localIndex; entry < totalEntries; entry += 256)
        {
            int rowSlot = int(uint(entry) / uint(activeBins));
            int binIndex = entry - rowSlot * activeBins;
            int rowIndex = Addon_GetPhysicalRowFromDispatchSlot(rowSlot, phase);
            if (rowIndex < tileCountY)
            {
                int2 coord = Addon_RowHistogramCoord(rowIndex, binIndex);
                UavAPLRowHistCount[coord] = 0;
                UavAPLRowHistOffset10[coord] = 0;
                if (needsMaxHistogram)
                    UavAPLRowHistMaxNits[coord] = 0;
                if (binIndex == 0)
                {
                    if (trackExactMax)
                        UavAPLRowHistCount[Addon_RowExactMaxLumaCoord(rowIndex)] = 0;
                    UavAPLRowMeta[int2(0, rowIndex)] = int(uint(signature) << uint(APL_FFH_ROW_META_COUNT_BITS));
                }
            }
        }
    }
}
#endif // STAGE_SETUP

// ============================================================================
// STAGE 2: CS_BuildRowHistogram
// ============================================================================
#ifdef STAGE_BUILD
Texture2D<float4> SrvSceneSrc      : register(t0);
Texture2D<float4> SrvAPLPrev       : register(t1);
Texture2D<float>  SrvAPLFastPQNits : register(t2);

RWTexture2D<int> UavAPLRowHistCount    : register(u0);
RWTexture2D<int> UavAPLRowHistOffset10 : register(u1);
RWTexture2D<int> UavAPLRowHistMaxNits  : register(u2);
RWTexture2D<int> UavAPLRowMeta         : register(u3);

float Addon_FastPQCodeToNits(float pqCode)
{
    float u = saturate(pqCode) * (128.0 / 129.0) + (0.5 / 129.0);
    return SrvAPLFastPQNits.SampleLevel(SamplerLinearClamp, float2(u, 0.5), 0);
}

float3 Addon_FastPQToNits(float3 pq)
{
    return float3(
        Addon_FastPQCodeToNits(pq.r),
        Addon_FastPQCodeToNits(pq.g),
        Addon_FastPQCodeToNits(pq.b)
    );
}

groupshared int gs_TilePackedCountLuma[APL_FFH_MAX_BINS];
groupshared int gs_TileMaxNits[APL_FFH_MAX_BINS];
groupshared int gs_TileExactMaxLumaQ4;

void Build_DecodeSample(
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

    if (pixel.x < 0 || pixel.y < 0 || pixel.x >= int(BufferWidth) || pixel.y >= int(BufferHeight))
        return;

    float3 color = SanitizeFiniteRGB(SrvSceneSrc.Load(int3(pixel, 0)).rgb);
    float sceneNits = 0.0;
    float maxChannelNits = 0.0;

    if (EffectiveInputMode == APL_MODE_PQ)
    {
        float3 channelNits = Addon_FastPQToNits(color);
        sceneNits = max(GetLuma2020(channelNits), 0.0);
        if (needsMaxHistogram)
            maxChannelNits = max(max(channelNits.r, channelNits.g), channelNits.b);
    }
    else
    {
        float3 linColor = Addon_DecodeInputColor(color);
        float refNits = max(SignalReferenceNits, 1.0);
        sceneNits = GetSafeScRGBLuma709(linColor) * refNits;
        if (needsMaxHistogram)
        {
            float3 rec2020Color = ConvertScRGBRec709ToRec2020(linColor);
            maxChannelNits = max(Max3(rec2020Color), 0.0) * refNits;
        }
    }

    lumaQ4 = APL_QuantizeNitsQ4(sceneNits);
    int maxQ4 = needsMaxHistogram ? APL_QuantizeNitsQ4(maxChannelNits) : 0;
    int lumaBin = APL_HistogramLumaBin64(lumaQ4);
    binIndex = needsMaxHistogram
        ? (lumaBin * APL_FFH_COLOR_RATIO_BINS + APL_HistogramColorRatioBin(lumaQ4, maxQ4))
        : lumaBin;

    int offset10 = APL_EncodeWithinBinOffset10(lumaQ4, lumaBin);
    packedContribution = APL_FFH_PACK_ONE_COUNT + offset10;
    maxNits2 = needsMaxHistogram ? APL_QuantizeMaxNits2(maxChannelNits) : 0;
    valid = 1;
}

void Build_AtomicAddMergedTileSample(int binIndex, int packedContribution, int maxNits2, int valid, bool needsMaxHistogram)
{
    if (valid == 0)
        return;
    InterlockedAdd(gs_TilePackedCountLuma[binIndex], packedContribution);
    if (needsMaxHistogram)
        InterlockedAdd(gs_TileMaxNits[binIndex], maxNits2);
}

[numthreads(16, 16, 1)]
void CS_BuildRowHistogram(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID)
{
    bool aplActive = Addon_NeedsAPLProcessing();
    if (!aplActive)
        return;

    int encodedPhase = int(floor(SrvAPLPrev.Load(int3(0, 0, 0)).g + 0.5));
    int phasesToRun = (encodedPhase > 0) ? (encodedPhase >> 8) : 0;
    if (phasesToRun <= 0)
        return;
    int startPhase = encodedPhase & 255;

    uint localIndex = threadID.y * uint(APL_FFH_THREADS_X) + threadID.x;
    int activeBins = Addon_ActiveHistogramBins();
    bool needsMaxHistogram = Addon_IsBoostActive() && Addon_IsColorPreserveActive();
    bool trackExactMax = aplActive && (ShowOSD != 0u);
    int tileCountY = int(TileCountY);

    [loop]
    for (int p = 0; p < phasesToRun; ++p)
    {
        int phase = Addon_AdvanceRollingPhase(startPhase, p);

        if (localIndex < uint(activeBins))
        {
            gs_TilePackedCountLuma[localIndex] = 0;
            gs_TileMaxNits[localIndex] = 0;
        }
        if (trackExactMax && localIndex == 0u)
            gs_TileExactMaxLumaQ4 = 0;
        GroupMemoryBarrierWithGroupSync();

        int physicalRow = Addon_GetPhysicalRowFromDispatchSlot(int(groupID.y), phase);
        bool validPhysicalRow = physicalRow < tileCountY;

        if (validPhysicalRow)
        {
            int2 pixelBase = int2(int(groupID.x) * APL_FFH_TILE_SIZE, physicalRow * APL_FFH_TILE_SIZE) + int2(threadID.xy) * 2;

            int b0, p0, m0, l0, v0;
            int b1, p1, m1, l1, v1;
            int b2, p2, m2, l2, v2;
            int b3, p3, m3, l3, v3;
            Build_DecodeSample(pixelBase + int2(0, 0), needsMaxHistogram, b0, p0, m0, l0, v0);
            Build_DecodeSample(pixelBase + int2(1, 0), needsMaxHistogram, b1, p1, m1, l1, v1);
            Build_DecodeSample(pixelBase + int2(0, 1), needsMaxHistogram, b2, p2, m2, l2, v2);
            Build_DecodeSample(pixelBase + int2(1, 1), needsMaxHistogram, b3, p3, m3, l3, v3);

            if (trackExactMax)
            {
                int dummyPrev;
                InterlockedMax(gs_TileExactMaxLumaQ4, max(max(l0, l1), max(l2, l3)), dummyPrev);
            }

            if (v1 != 0 && v0 != 0 && b1 == b0) { p0 += p1; m0 += m1; v1 = 0; }
            if (v2 != 0 && v0 != 0 && b2 == b0) { p0 += p2; m0 += m2; v2 = 0; }
            if (v2 != 0 && v1 != 0 && b2 == b1) { p1 += p2; m1 += m2; v2 = 0; }
            if (v3 != 0 && v0 != 0 && b3 == b0) { p0 += p3; m0 += m3; v3 = 0; }
            if (v3 != 0 && v1 != 0 && b3 == b1) { p1 += p3; m1 += m3; v3 = 0; }
            if (v3 != 0 && v2 != 0 && b3 == b2) { p2 += p3; m2 += m3; v3 = 0; }

            Build_AtomicAddMergedTileSample(b0, p0, m0, v0, needsMaxHistogram);
            Build_AtomicAddMergedTileSample(b1, p1, m1, v1, needsMaxHistogram);
            Build_AtomicAddMergedTileSample(b2, p2, m2, v2, needsMaxHistogram);
            Build_AtomicAddMergedTileSample(b3, p3, m3, v3, needsMaxHistogram);
        }
        GroupMemoryBarrierWithGroupSync();

        if (trackExactMax && validPhysicalRow && localIndex == 0u)
        {
            int dummyPrevMax;
            InterlockedMax(UavAPLRowHistCount[Addon_RowExactMaxLumaCoord(physicalRow)], gs_TileExactMaxLumaQ4, dummyPrevMax);
        }

        if (validPhysicalRow && localIndex < uint(activeBins))
        {
            int packedValue = gs_TilePackedCountLuma[localIndex];
            int count = packedValue >> APL_FFH_PACK_COUNT_SHIFT;
            if (count > 0)
            {
                int offsetSum10 = packedValue & APL_FFH_PACK_OFFSET_MASK;
                int2 rowCoord = Addon_RowHistogramCoord(physicalRow, int(localIndex));
                InterlockedAdd(UavAPLRowHistCount[rowCoord], count);
                InterlockedAdd(UavAPLRowHistOffset10[rowCoord], offsetSum10);
                if (needsMaxHistogram)
                    InterlockedAdd(UavAPLRowHistMaxNits[rowCoord], gs_TileMaxNits[localIndex]);
            }
        }

        if (validPhysicalRow && localIndex == 0u)
        {
            int tilePixelCount = Addon_GetExpectedTilePixelCount(int(groupID.x), physicalRow);
            if (tilePixelCount > 0)
                InterlockedAdd(UavAPLRowMeta[int2(0, physicalRow)], tilePixelCount);
        }
        GroupMemoryBarrierWithGroupSync();
    }
}
#endif // STAGE_BUILD

// ============================================================================
// STAGE 3: CS_SolveSmoothAndBuildLUT (Dispatch 2, 1, 1)
// ============================================================================
#ifdef STAGE_SOLVE
Texture2D<float4> SrvSceneSrc            : register(t0);
Texture2D<float4> SrvAPLPrev             : register(t1);
Texture2D<int>    SrvAPLRowHistCount     : register(t2);
Texture2D<int>    SrvAPLRowHistOffset10  : register(t3);
Texture2D<int>    SrvAPLRowHistMaxNits   : register(t4);
Texture2D<int>    SrvAPLRowMeta          : register(t5);
Texture2D<int>    SrvAPLMeasurementClock : register(t6);
Texture2D<float>  SrvHudAplState         : register(t7);

RWTexture2D<float4> UavAPL               : register(u0);
RWTexture2D<float4> UavBoostParams       : register(u1);
RWTexture2D<float4> UavAPLInstant        : register(u2);
RWTexture2D<float>  UavPQFrameNits       : register(u3);
RWTexture2D<float>  UavPQFrameBoost      : register(u4);
RWTexture2D<float>  UavNeuralMotionPrev  : register(u5);
RWTexture2D<int>    UavNeuralMotionClock : register(u6);
RWTexture2D<float>  UavNeuralMotionState : register(u7);

groupshared float4 gs_CandBoostParams[3];
groupshared uint   gs_RowInclude[256];
groupshared int    gs_StripeCount[APL_FFH_MAX_BINS];
groupshared float  gs_StripeOffset10[APL_FFH_MAX_BINS];
groupshared int    gs_StripeFreshCount[APL_FFH_MAX_BINS];
groupshared float  gs_StripeFreshOffset10[APL_FFH_MAX_BINS];
groupshared float4 gs_EvalWeightedMetrics[APL_FFH_MAX_BINS];
groupshared float  gs_EvalPixelCount[APL_FFH_MAX_BINS];
groupshared float4 gs_EvalFreshWeighted[APL_FFH_MAX_BINS];
groupshared float  gs_EvalFreshPixelCount[APL_FFH_MAX_BINS];
groupshared float  gs_FrameLutGain;

// Motion estimation shared memory for groupID.x != 0
groupshared int   gs_NSMotionAction;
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

float Solve_PostBoostMetricForSample(float lumaNits, float maxChannelNits, float4 boostParams)
{
    float n = ComputePostBoostNitsCore(
        lumaNits,
        maxChannelNits,
        boostParams,
        Addon_IsBoostActive(),
        EnableShadowProtection != 0u,
        ShadowProtectNits,
        Addon_IsColorPreserveActive(),
        BoostRollOff,
        APLReferenceWhiteNits,
        ColorPreservingBoostPercent,
        ColorPreservingBoostKnee,
        Addon_IsNearBlackLiftActive(),
        NearBlackLiftNits,
        NearBlackLiftRangeNits
    );
    return saturate(n / max(APLReferenceWhiteNits, 1.0));
}

void Solve_StorePrecomputedParams(float4 finalParams)
{
    float boostedKneeNits = 0.0;
    float sourceKneeNits = 10000.0;
    float sourceKneePQ = 1.0;
    if (finalParams.g > 0.0)
    {
        float kneePQ = saturate(saturate(finalParams.b) * finalParams.g + PQ_BLACK);
        boostedKneeNits = PQToLinearScalar(kneePQ) * 10000.0;
        sourceKneeNits = boostedKneeNits / max(finalParams.r, 1.0);
        sourceKneePQ = NitsToPQ(sourceKneeNits);
    }

    float outputLimitNits = (BoostRollOff > 0.0) ? clamp(BoostRollOff, 1.0, 10000.0) : 10000.0;
    float cpCeilingNits = min(outputLimitNits, max(APLReferenceWhiteNits, 1.0));
    float cpMaxNits = Addon_IsColorPreserveActive()
        ? ComputeColorPreserveIdentityMaxNitsCore(finalParams.r, cpCeilingNits, ColorPreservingBoostKnee)
        : 10000.0;
    float fastMaxNits = min(sourceKneeNits, cpMaxNits);
    float safeFastMaxNits = (fastMaxNits < 9999.0) ? (fastMaxNits * 0.999) : 10000.0;
    float fastLutMaxPQ = (safeFastMaxNits < 9999.0) ? NitsToPQ(safeFastMaxNits) : 1.0;
    float fastScrgbMaxNits = safeFastMaxNits;

    float4 rolloffMeta = ComputeRolloffMetaFromBoostParams(finalParams);

    bool shadowProt = (EnableShadowProtection != 0u) && (ShadowProtectNits > 0.0);
    float shadowFloorPQ = shadowProt ? max(NitsToPQ(ShadowProtectNits), PQ_BLACK) : PQ_BLACK;
    float shadowFullPQ  = shadowProt ? NitsToPQ(ShadowProtectNits * 4.0) : 0.0;
    bool nbActive = Addon_IsNearBlackLiftActive();
    float liftRangePQ = nbActive
        ? NitsToPQ(EffectiveNearBlackLiftRangeNitsCore(NearBlackLiftRangeNits, NearBlackLiftNits))
        : 0.0;

    float splitDivPQ = LinearToPQBT2100(saturate(250.0 / 10000.0));

    UavBoostParams[int2(0, 0)] = finalParams;
    UavBoostParams[int2(1, 0)] = float4(boostedKneeNits, sourceKneePQ, fastLutMaxPQ, cpMaxNits);
    UavBoostParams[int2(2, 0)] = rolloffMeta;
    UavBoostParams[int2(3, 0)] = float4(shadowFloorPQ, shadowFullPQ, liftRangePQ, sourceKneeNits);
    UavBoostParams[int2(4, 0)] = float4(0.0, splitDivPQ, fastScrgbMaxNits, outputLimitNits);
}

float Solve_UpdateSmoothedLogGain(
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
    float targetLogGain = ComputeSceneLogGainFromAPLCore(
        targetAPL,
        CompensationFreezeAPLPercent,
        MaxAPLBoostStrength,
        EnablePerAPLBoostStrength != 0u,
        PerAPLStrength03_10,
        PerAPLStrength14_25,
        PerAPLStrength35_100,
        1.0,
        3.0
    );
    float freshLogGain = hasFreshSample ? ComputeSceneLogGainFromAPLCore(
        freshDisplayAPL,
        CompensationFreezeAPLPercent,
        MaxAPLBoostStrength,
        EnablePerAPLBoostStrength != 0u,
        PerAPLStrength03_10,
        PerAPLStrength14_25,
        PerAPLStrength35_100,
        1.0,
        3.0
    ) : targetLogGain;

    float elapsedMs = float(max(SrvAPLMeasurementClock.Load(int3(4, 0, 0)), 0));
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
        elapsedMs,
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

    float4 finalParams = ComputeBoostRolloffParamsCore(smoothedLogGain, BoostRollOff, BoostRollOffShape);
    UavAPL[int2(0, 0)] = float4(storedTargetAPL, storedTargetAPL, 1.0, smoothedLogGain);
    UavAPL[int2(1, 0)] = float4(nextVel, storedCutFresh, storedPrevRaw, storedCutStart);
    Solve_StorePrecomputedParams(finalParams);
    return finalParams.r;
}

void RunNeuralSharpenMotionGroup(uint lane)
{
    uint2 gtid = uint2(lane & 15u, lane >> 4u);

    if (lane == 0u)
    {
        int action = 0;
        float dtMs = 16.666667;
        float stepMs = 0.0;
        float prevMean = 0.0;
        bool active = (EnableNeuralSharpen != 0u) && (NeuralSharpenMotionBoost > 0.0001) && Addon_IsHdrMode();

        if (!active)
        {
            if (UavNeuralMotionClock[int2(0, 0)] != 0)
            {
                UavNeuralMotionClock[int2(0, 0)] = 0;
                UavNeuralMotionState[int2(0, 0)] = 0.0;
                UavNeuralMotionState[int2(2, 0)] = 0.0;
            }
        }
        else
        {
            int initialized = UavNeuralMotionClock[int2(0, 0)];
            uint nowMs = MeasurementClockMs;
            if (initialized == 0)
            {
                UavNeuralMotionClock[int2(0, 0)] = 1;
                UavNeuralMotionClock[int2(1, 0)] = int(nowMs);
                UavNeuralMotionClock[int2(2, 0)] = int(nowMs);
                UavNeuralMotionState[int2(0, 0)] = 0.0;
                UavNeuralMotionState[int2(2, 0)] = 0.0;
                action = 2;
            }
            else
            {
                uint lastSampleMs = uint(UavNeuralMotionClock[int2(1, 0)]);
                uint lastSmoothMs = uint(UavNeuralMotionClock[int2(2, 0)]);
                uint sampleDeltaMs = min(nowMs - lastSampleMs, 60000u);
                uint smoothDeltaMs = min(nowMs - lastSmoothMs, 60000u);

                if (sampleDeltaMs >= 12u)
                {
                    UavNeuralMotionClock[int2(1, 0)] = int(nowMs);
                    UavNeuralMotionClock[int2(2, 0)] = int(nowMs);
                    if (sampleDeltaMs >= 1000u)
                    {
                        float prevSmooth = UavNeuralMotionState[int2(0, 0)];
                        float decayAlpha = 1.0 - exp(-float(smoothDeltaMs) / NEURAL_SHARPEN_MOTION_DECAY_MS);
                        UavNeuralMotionState[int2(0, 0)] = lerp(prevSmooth, 0.0, decayAlpha);
                        UavNeuralMotionState[int2(2, 0)] = 0.0;
                        action = 2;
                    }
                    else
                    {
                        dtMs = float(sampleDeltaMs);
                        stepMs = float(smoothDeltaMs);
                        prevMean = UavNeuralMotionState[int2(1, 0)];
                        action = 3;
                    }
                }
                else if (smoothDeltaMs > 0u)
                {
                    UavNeuralMotionClock[int2(2, 0)] = int(nowMs);
                    float prevSmooth = UavNeuralMotionState[int2(0, 0)];
                    float prevTarget = UavNeuralMotionState[int2(2, 0)];
                    float tauMs = (prevTarget > prevSmooth) ? 30.0 : NEURAL_SHARPEN_MOTION_DECAY_MS;
                    float alpha = 1.0 - exp(-float(smoothDeltaMs) / tauMs);
                    UavNeuralMotionState[int2(0, 0)] = lerp(prevSmooth, prevTarget, alpha);
                }
            }
        }

        gs_NSMotionAction = action;
        gs_NSMotionDtMs = dtMs;
        gs_NSMotionStepMs = stepMs;
        gs_NSMotionPrevMean = prevMean;
    }
    GroupMemoryBarrierWithGroupSync();

    if (gs_NSMotionAction == 0)
    {
        if (lane == 0u)
        {
            float effSharpen = ((EnableNeuralSharpen != 0u) && Addon_IsHdrMode())
                ? (max(NeuralSharpenIntensity, 0.0) + NeuralSharpenMotionBoost * saturate(UavNeuralMotionState[int2(0, 0)]))
                : 0.0;
            UavNeuralMotionState[int2(3, 0)] = effSharpen;
        }
        return;
    }

    float prev = 0.0;
    float curr = 0.0;
    if (gs_NSMotionAction >= 2)
    {
        float2 gridUV = float2(0.10, 0.10) + (float2(gtid) + 0.5) * (0.80 / 16.0);
        float3 sampleRGB = SanitizeFiniteRGB(SrvSceneSrc.SampleLevel(SamplerLinearClamp, gridUV, 0).rgb);
        if (EffectiveInputMode == APL_MODE_PQ)
            curr = GetPerceptualICtCpIntensityPQ(sampleRGB);
        else
            curr = GetPerceptualICtCpIntensityScRGB(Addon_DecodeInputColor(sampleRGB), max(SignalReferenceNits, 1.0) * 0.0001);

        prev = UavNeuralMotionPrev[int2(gtid)];
        UavNeuralMotionPrev[int2(gtid)] = curr;
    }
    gs_NSMotionCurr[lane] = curr;
    GroupMemoryBarrierWithGroupSync();

    if (lane < 16u)
    {
        float colSum = 0.0;
        uint baseIdx = lane * 16u;
        [unroll]
        for (uint k = 0u; k < 16u; ++k)
            colSum += gs_NSMotionCurr[baseIdx + k];
        gs_NSMotionColSum[lane] = colSum;
    }
    GroupMemoryBarrierWithGroupSync();

    if (lane == 0u)
    {
        float meanCurr = 0.0;
        if (gs_NSMotionAction >= 2)
        {
            float total = 0.0;
            [unroll]
            for (uint k = 0u; k < 16u; ++k)
                total += gs_NSMotionColSum[k];
            meanCurr = total * (1.0 / 256.0);
            if (gs_NSMotionAction == 2)
                UavNeuralMotionState[int2(1, 0)] = meanCurr;
        }
        gs_NSMotionCurrMean = meanCurr;
    }
    GroupMemoryBarrierWithGroupSync();

    float diffVal = 0.0;
    float moveVal = 0.0;
    if (gs_NSMotionAction == 3)
    {
        float rateScale = 16.666667 / max(gs_NSMotionDtMs, 1.0);
        float rawDiff = abs(curr - prev);
        float zmDiff = abs((curr - gs_NSMotionCurrMean) - (prev - gs_NSMotionPrevMean));
        float d = min(rawDiff, zmDiff) * rateScale;
        diffVal = min(d, 0.25);
        moveVal = (d > 0.008) ? 1.0 : 0.0;
    }
    gs_NSMotionDiff[lane] = diffVal;
    gs_NSMotionMove[lane] = moveVal;
    GroupMemoryBarrierWithGroupSync();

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
    GroupMemoryBarrierWithGroupSync();

    if (lane == 0u && gs_NSMotionAction == 3)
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
        float magSignal = saturate((meanDiff * NEURAL_SHARPEN_MOTION_SENSITIVITY - 0.006) * (1.0 / 0.030));
        float panTarget = coverageGate * magSignal;

        float prevSmooth = UavNeuralMotionState[int2(0, 0)];
        float tauMs = (panTarget > prevSmooth) ? 30.0 : NEURAL_SHARPEN_MOTION_DECAY_MS;
        float alpha = 1.0 - exp(-max(gs_NSMotionStepMs, 0.0) / tauMs);
        float newSmooth = lerp(prevSmooth, panTarget, alpha);

        UavNeuralMotionState[int2(0, 0)] = newSmooth;
        UavNeuralMotionState[int2(1, 0)] = gs_NSMotionCurrMean;
        UavNeuralMotionState[int2(2, 0)] = panTarget;
    }
    if (lane == 0u)
    {
        float effSharpen = ((EnableNeuralSharpen != 0u) && Addon_IsHdrMode())
            ? (max(NeuralSharpenIntensity, 0.0) + NeuralSharpenMotionBoost * saturate(UavNeuralMotionState[int2(0, 0)]))
            : 0.0;
        UavNeuralMotionState[int2(3, 0)] = effSharpen;
    }
}

#define SOLVE_REDUCE_STAGE(STEP) \
    if (localIndex < STEP) \
    { \
        gs_EvalWeightedMetrics[localIndex] += gs_EvalWeightedMetrics[localIndex + STEP]; \
        gs_EvalPixelCount[localIndex] += gs_EvalPixelCount[localIndex + STEP]; \
        gs_EvalFreshWeighted[localIndex] += gs_EvalFreshWeighted[localIndex + STEP]; \
        gs_EvalFreshPixelCount[localIndex] += gs_EvalFreshPixelCount[localIndex + STEP]; \
    } \
    GroupMemoryBarrierWithGroupSync();

[numthreads(256, 1, 1)]
void CS_SolveSmoothAndBuildLUT(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID)
{
    if (groupID.x != 0u)
    {
        RunNeuralSharpenMotionGroup(threadID.x);
        return;
    }

    bool aplActive = Addon_NeedsAPLProcessing();
    int localIndex = int(threadID.x);
    if (!aplActive)
    {
        if (localIndex == 0)
        {
            UavAPL[int2(0, 0)] = float4(0.0, 0.0, 0.0, 0.0);
            UavAPL[int2(1, 0)] = float4(0.0, 0.0, 0.0, 0.0);
            Solve_StorePrecomputedParams(float4(1.0, 0.0, 1.0, 0.0));
            UavAPLInstant[int2(0, 0)] = float4(0.0, 0.0, 0.0, 0.0);
        }
        return;
    }

    bool boostActive = Addon_IsBoostActive();
    int activeBins = Addon_ActiveHistogramBins();
    bool colorHistogram = (activeBins > APL_FFH_LUMA_BINS);
    float4 prevData = SrvAPLPrev.Load(int3(0, 0, 0));
    float4 prevState = SrvAPLPrev.Load(int3(1, 0, 0));
    int encodedPhase = int(floor(prevData.g + 0.5));
    int phasesToRun = (encodedPhase > 0) ? (encodedPhase >> 8) : 0;
    int startPhase = (encodedPhase > 0) ? (encodedPhase & 255) : 0;
    bool runHistogram = phasesToRun > 0;
    int tileCountY = min(int(TileCountY), 256);
    uint maxPhasesU = max(RollingPhases, 1u);
    int maxPhases = int(maxPhasesU);
    int prevCutFresh = int(floor(prevState.y + 0.5));
    int prevCutStart = int(floor(prevState.w + 0.5));
    bool activeFlush = (prevData.b > 0.0) && (prevCutFresh > 0) && (prevCutFresh + phasesToRun < maxPhases);
    int flushCount = activeFlush ? (prevCutFresh + phasesToRun) : 0;

    if (runHistogram && localIndex < 3)
    {
        float4 candidateParams = float4(1.0, 0.0, 1.0, 0.0);
        if (boostActive)
        {
            float gMax = ComputeCandidateMaxLogGainCore(
                CompensationFreezeAPLPercent,
                MaxAPLBoostStrength,
                EnablePerAPLBoostStrength != 0u,
                PerAPLStrength03_10,
                PerAPLStrength14_25,
                PerAPLStrength35_100,
                1.0
            );
            float candidateLogGain = gMax * (float(localIndex + 1) / 3.0);
            candidateParams = ComputeBoostRolloffParamsCore(candidateLogGain, BoostRollOff, BoostRollOffShape);
        }
        gs_CandBoostParams[localIndex] = candidateParams;
    }

    int expectedSignature = Addon_GetRollingHistogramSignature(colorHistogram);
    if (runHistogram)
    {
        [loop]
        for (int rowIndex = localIndex; rowIndex < tileCountY; rowIndex += 256)
        {
            int meta = SrvAPLRowMeta.Load(int3(0, rowIndex, 0));
            int rowSig = int(uint(meta) >> uint(APL_FFH_ROW_META_COUNT_BITS));
            int rowPixels = meta & ((1 << APL_FFH_ROW_META_COUNT_BITS) - 1);
            int expectedPixels = Addon_GetExpectedRowPixelCount(rowIndex);
            bool valid = (expectedPixels > 0 && rowSig == expectedSignature && rowPixels == expectedPixels);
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
            gs_RowInclude[rowIndex] = rowFlags;
        }
    }
    GroupMemoryBarrierWithGroupSync();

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
            int stripe = localIndex >> 6;
            int binIndex = localIndex & 63;
            int binX = binIndex & 15;
            int binY = binIndex >> 4;
            int rowStart = (stripe * tileCountY) >> 2;
            int rowEnd = ((stripe + 1) * tileCountY) >> 2;
            [loop]
            for (int rBase = rowStart; rBase < rowEnd; rBase += 4)
            {
                int r0 = rBase;
                int r1 = rBase + 1;
                int r2 = rBase + 2;
                int r3 = rBase + 3;
                uint f0 = gs_RowInclude[r0];
                uint f1 = (r1 < rowEnd) ? gs_RowInclude[r1] : 0u;
                uint f2 = (r2 < rowEnd) ? gs_RowInclude[r2] : 0u;
                uint f3 = (r3 < rowEnd) ? gs_RowInclude[r3] : 0u;
                bool v0 = (f0 != 0u);
                bool v1 = (f1 != 0u);
                bool v2 = (f2 != 0u);
                bool v3 = (f3 != 0u);

                if (v0 && v1 && v2 && v3)
                {
                    int3 c0 = int3(binX, r0 * APL_FFH_BLOCK_H + binY, 0);
                    int3 c1 = int3(binX, r1 * APL_FFH_BLOCK_H + binY, 0);
                    int3 c2 = int3(binX, r2 * APL_FFH_BLOCK_H + binY, 0);
                    int3 c3 = int3(binX, r3 * APL_FFH_BLOCK_H + binY, 0);
                    int n0 = SrvAPLRowHistCount.Load(c0);
                    int o0 = SrvAPLRowHistOffset10.Load(c0);
                    int n1 = SrvAPLRowHistCount.Load(c1);
                    int o1 = SrvAPLRowHistOffset10.Load(c1);
                    int n2 = SrvAPLRowHistCount.Load(c2);
                    int o2 = SrvAPLRowHistOffset10.Load(c2);
                    int n3 = SrvAPLRowHistCount.Load(c3);
                    int o3 = SrvAPLRowHistOffset10.Load(c3);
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
                        int3 c0 = int3(binX, r0 * APL_FFH_BLOCK_H + binY, 0);
                        int n0 = SrvAPLRowHistCount.Load(c0);
                        int o0 = SrvAPLRowHistOffset10.Load(c0);
                        if ((f0 & 1u) != 0u) { pixelCountI += n0; offsetSum10 += float(o0); }
                        if ((f0 & 2u) != 0u) { freshCountI += n0; freshOffsetSum10 += float(o0); }
                    }
                    if (v1)
                    {
                        int3 c1 = int3(binX, r1 * APL_FFH_BLOCK_H + binY, 0);
                        int n1 = SrvAPLRowHistCount.Load(c1);
                        int o1 = SrvAPLRowHistOffset10.Load(c1);
                        if ((f1 & 1u) != 0u) { pixelCountI += n1; offsetSum10 += float(o1); }
                        if ((f1 & 2u) != 0u) { freshCountI += n1; freshOffsetSum10 += float(o1); }
                    }
                    if (v2)
                    {
                        int3 c2 = int3(binX, r2 * APL_FFH_BLOCK_H + binY, 0);
                        int n2 = SrvAPLRowHistCount.Load(c2);
                        int o2 = SrvAPLRowHistOffset10.Load(c2);
                        if ((f2 & 1u) != 0u) { pixelCountI += n2; offsetSum10 += float(o2); }
                        if ((f2 & 2u) != 0u) { freshCountI += n2; freshOffsetSum10 += float(o2); }
                    }
                    if (v3)
                    {
                        int3 c3 = int3(binX, r3 * APL_FFH_BLOCK_H + binY, 0);
                        int n3 = SrvAPLRowHistCount.Load(c3);
                        int o3 = SrvAPLRowHistOffset10.Load(c3);
                        if ((f3 & 1u) != 0u) { pixelCountI += n3; offsetSum10 += float(o3); }
                        if ((f3 & 2u) != 0u) { freshCountI += n3; freshOffsetSum10 += float(o3); }
                    }
                }
            }
            gs_StripeCount[localIndex] = pixelCountI;
            gs_StripeOffset10[localIndex] = offsetSum10;
            gs_StripeFreshCount[localIndex] = freshCountI;
            gs_StripeFreshOffset10[localIndex] = freshOffsetSum10;
        }
        else
        {
            int binX = localIndex & 15;
            int binY = localIndex >> 4;
            [loop]
            for (int rowIndex = 0; rowIndex < tileCountY; ++rowIndex)
            {
                uint rf = gs_RowInclude[rowIndex];
                if (rf != 0u)
                {
                    int3 sourceCoord = int3(binX, rowIndex * APL_FFH_BLOCK_H + binY, 0);
                    int nVal = SrvAPLRowHistCount.Load(sourceCoord);
                    float oVal = float(SrvAPLRowHistOffset10.Load(sourceCoord));
                    float mVal = float(SrvAPLRowHistMaxNits.Load(sourceCoord));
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
    GroupMemoryBarrierWithGroupSync();

    float4 weighted = float4(0.0, 0.0, 0.0, 0.0);
    float pixelCount = 0.0;
    float4 freshWeighted = float4(0.0, 0.0, 0.0, 0.0);
    float freshPixelCount = 0.0;

    if (runHistogram && localIndex < activeBins)
    {
        if (!colorHistogram)
        {
            pixelCountI = gs_StripeCount[localIndex]
                        + gs_StripeCount[localIndex + 64]
                        + gs_StripeCount[localIndex + 128]
                        + gs_StripeCount[localIndex + 192];
            offsetSum10 = gs_StripeOffset10[localIndex]
                        + gs_StripeOffset10[localIndex + 64]
                        + gs_StripeOffset10[localIndex + 128]
                        + gs_StripeOffset10[localIndex + 192];
            freshCountI = gs_StripeFreshCount[localIndex]
                        + gs_StripeFreshCount[localIndex + 64]
                        + gs_StripeFreshCount[localIndex + 128]
                        + gs_StripeFreshCount[localIndex + 192];
            freshOffsetSum10 = gs_StripeFreshOffset10[localIndex]
                             + gs_StripeFreshOffset10[localIndex + 64]
                             + gs_StripeFreshOffset10[localIndex + 128]
                             + gs_StripeFreshOffset10[localIndex + 192];
        }
        if (pixelCountI > 0)
        {
            pixelCount = float(pixelCountI);
            float meanLumaQ4 = APL_ReconstructMeanLumaQ4(localIndex, colorHistogram, pixelCount, offsetSum10);
            float sceneNits = max(meanLumaQ4 * 0.25, 0.0);
            float rawMetric = saturate(sceneNits / max(APLReferenceWhiteNits, 1.0));
            float3 candidateMetrics = float3(rawMetric, rawMetric, rawMetric);

            if (boostActive)
            {
                float maxChannelNits = 0.0;
                if (colorHistogram)
                    maxChannelNits = max((maxSumNits / pixelCount) * 2.0, sceneNits);
                candidateMetrics.x = Solve_PostBoostMetricForSample(sceneNits, maxChannelNits, gs_CandBoostParams[0]);
                candidateMetrics.y = Solve_PostBoostMetricForSample(sceneNits, maxChannelNits, gs_CandBoostParams[1]);
                candidateMetrics.z = Solve_PostBoostMetricForSample(sceneNits, maxChannelNits, gs_CandBoostParams[2]);
            }

            weighted = float4(rawMetric, candidateMetrics) * pixelCount;
        }
        if (freshCountI > 0)
        {
            freshPixelCount = float(freshCountI);
            float fMeanLumaQ4 = APL_ReconstructMeanLumaQ4(localIndex, colorHistogram, freshPixelCount, freshOffsetSum10);
            float fSceneNits = max(fMeanLumaQ4 * 0.25, 0.0);
            float fRawMetric = saturate(fSceneNits / max(APLReferenceWhiteNits, 1.0));
            float3 fCandMetrics = float3(fRawMetric, fRawMetric, fRawMetric);

            if (boostActive)
            {
                float fMaxChannelNits = 0.0;
                if (colorHistogram)
                    fMaxChannelNits = max((freshMaxSumNits / freshPixelCount) * 2.0, fSceneNits);
                fCandMetrics.x = Solve_PostBoostMetricForSample(fSceneNits, fMaxChannelNits, gs_CandBoostParams[0]);
                fCandMetrics.y = Solve_PostBoostMetricForSample(fSceneNits, fMaxChannelNits, gs_CandBoostParams[1]);
                fCandMetrics.z = Solve_PostBoostMetricForSample(fSceneNits, fMaxChannelNits, gs_CandBoostParams[2]);
            }

            freshWeighted = float4(fRawMetric, fCandMetrics) * freshPixelCount;
        }
    }

    gs_EvalWeightedMetrics[localIndex] = weighted;
    gs_EvalPixelCount[localIndex] = pixelCount;
    gs_EvalFreshWeighted[localIndex] = freshWeighted;
    gs_EvalFreshPixelCount[localIndex] = freshPixelCount;
    GroupMemoryBarrierWithGroupSync();

    SOLVE_REDUCE_STAGE(128)
    SOLVE_REDUCE_STAGE(64)
    SOLVE_REDUCE_STAGE(32)
    SOLVE_REDUCE_STAGE(16)
    SOLVE_REDUCE_STAGE(8)
    SOLVE_REDUCE_STAGE(4)
    SOLVE_REDUCE_STAGE(2)
    SOLVE_REDUCE_STAGE(1)

    if (localIndex == 0)
    {
        float frameGain = 1.0;

        if (!runHistogram)
        {
            if (boostActive)
            {
                frameGain = Solve_UpdateSmoothedLogGain(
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
                UavAPL[int2(0, 0)] = float4(prevData.r, prevData.r, 1.0, 0.0);
                UavAPL[int2(1, 0)] = float4(0.0, prevState.y, prevState.z, prevState.w);
                Solve_StorePrecomputedParams(float4(1.0, 0.0, 1.0, 0.0));
            }
        }
        else
        {
            float rawAPL = 0.0;
            float3 responseNodes = float3(0.0, 0.0, 0.0);
            float exactRollingMaxNits = 0.0;
            float totalPixelCount = gs_EvalPixelCount[0];

            if (totalPixelCount > 0.0)
            {
                float4 averages = gs_EvalWeightedMetrics[0] / totalPixelCount;
                rawAPL = saturate(averages.r);
                responseNodes = saturate(averages.gba);
                if (ShowOSD != 0u)
                {
                    int exactMaxLumaQ4 = 0;
                    [loop]
                    for (int rowIndex = 0; rowIndex < tileCountY; ++rowIndex)
                    {
                        if ((gs_RowInclude[rowIndex] & 1u) != 0u)
                        {
                            int2 mc = Addon_RowExactMaxLumaCoord(rowIndex);
                            exactMaxLumaQ4 = max(exactMaxLumaQ4, SrvAPLRowHistCount.Load(int3(mc, 0)));
                        }
                    }
                    exactRollingMaxNits = float(exactMaxLumaQ4) * 0.25;
                }
            }

            float freshTotalCount = gs_EvalFreshPixelCount[0];
            bool hasFreshSample = (freshTotalCount > 0.0);
            float freshRawAPL = rawAPL;
            float3 freshResponseNodes = responseNodes;
            if (hasFreshSample)
            {
                float4 fAvg = gs_EvalFreshWeighted[0] / freshTotalCount;
                freshRawAPL = saturate(fAvg.r);
                freshResponseNodes = saturate(fAvg.gba);
            }

            int nextRollingPhase = Addon_AdvanceRollingPhase(startPhase, phasesToRun);
            UavAPLInstant[int2(0, 0)] = float4(rawAPL, exactRollingMaxNits, float(nextRollingPhase), (totalPixelCount > 0.0) ? 1.0 : 0.0);

            if (boostActive)
            {
                float gMax = ComputeCandidateMaxLogGainCore(
                    CompensationFreezeAPLPercent,
                    MaxAPLBoostStrength,
                    EnablePerAPLBoostStrength != 0u,
                    PerAPLStrength03_10,
                    PerAPLStrength14_25,
                    PerAPLStrength35_100,
                    1.0
                );
                float hudAplDelta = 0.0;
                if (UseHudAplDelta != 0u)
                {
                    float hudValid = SrvHudAplState.Load(int3(3, 0, 0));
                    if (hudValid > 0.5)
                    {
                        hudAplDelta = clamp(SanitizeFiniteScalar(SrvHudAplState.Load(int3(2, 0, 0))), -0.50, 0.65);
                        // 1-bit scene-cut guard: on a hard 3D scene cut (B7 raw APL jump), the stored HUD delta
                        // came from the prior scene — bound negative and positive carryover symmetrically to the
                        // new scene's own luminance (+/-min(0.15, 0.35 * freshRawAPL)) so bright->dark cuts never
                        // crush Cut Frame 1 to 1.0x unboosted and closing a bright overlay into a dark 0.01 scene
                        // never spikes ~3.27x on Cut Frame 1, while preserving full [-0.50, +0.65] steady-frame ABL.
                        bool hudHardCut = (prevData.b > 0.0) && hasFreshSample &&
                            (abs(freshRawAPL - prevState.z) >= B7_SCENECUT_RAWAPL_THRESH);
                        if (hudHardCut)
                        {
                            float maxCut = min(0.15, 0.35 * freshRawAPL);
                            hudAplDelta = clamp(hudAplDelta, -maxCut, maxCut);
                        }
                    }
                }
                float currentDisplayAPL = SolveClosedLoopDisplayAPLCore(
                    rawAPL,
                    responseNodes,
                    gMax,
                    CompensationFreezeAPLPercent,
                    MaxAPLBoostStrength,
                    EnablePerAPLBoostStrength != 0u,
                    PerAPLStrength03_10,
                    PerAPLStrength14_25,
                    PerAPLStrength35_100,
                    1.0,
                    3.0,
                    hudAplDelta
                );
                float freshDisplayAPL = hasFreshSample ? SolveClosedLoopDisplayAPLCore(
                    freshRawAPL,
                    freshResponseNodes,
                    gMax,
                    CompensationFreezeAPLPercent,
                    MaxAPLBoostStrength,
                    EnablePerAPLBoostStrength != 0u,
                    PerAPLStrength03_10,
                    PerAPLStrength14_25,
                    PerAPLStrength35_100,
                    1.0,
                    3.0,
                    hudAplDelta
                ) : currentDisplayAPL;

                frameGain = Solve_UpdateSmoothedLogGain(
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
                UavAPL[int2(0, 0)] = float4(rawAPL, rawAPL, 1.0, 0.0);
                UavAPL[int2(1, 0)] = float4(0.0, 0.0, rawAPL, 0.0);
                Solve_StorePrecomputedParams(float4(1.0, 0.0, 1.0, 0.0));
            }
        }

        gs_FrameLutGain = frameGain;
    }
    GroupMemoryBarrierWithGroupSync();

    if (EffectiveInputMode == APL_MODE_PQ)
    {
        float frameGain = max(gs_FrameLutGain, 0.0);
        bool buildFusedBoost = (frameGain > 1.000001);
        [unroll]
        for (int k = 0; k < 4; ++k)
        {
            int idx = localIndex + k * 256;
            float nits = 0.0;
            float boostedPQ = 0.0;
            ComputePQFrameLUTEntryCore(idx, frameGain, buildFusedBoost, nits, boostedPQ);
            UavPQFrameNits[int2(idx, 0)] = nits;
            UavPQFrameBoost[int2(idx, 0)] = boostedPQ;
        }
    }
}
#endif // STAGE_SOLVE

// ============================================================================
// STAGE 4: CS_HL_ExtractAndBilateralH (Half-res extract + horizontal bilateral)
// ============================================================================
#ifdef STAGE_HL_H
Texture2D<float4> SrvSceneSrc    : register(t0);
Texture2D<float4> SrvBoostParams : register(t1);
Texture2D<float>  SrvPQFrameNits : register(t2);

RWTexture2D<float> UavHLPQ_B : register(u0);

float3 Addon_PQFrameLUT_ToNits(float3 pq)
{
    float3 u = saturate(pq) * (1023.0 / 1024.0) + (0.5 / 1024.0);
    return float3(
        SrvPQFrameNits.SampleLevel(SamplerLinearClamp, float2(u.r, 0.5), 0),
        SrvPQFrameNits.SampleLevel(SamplerLinearClamp, float2(u.g, 0.5), 0),
        SrvPQFrameNits.SampleLevel(SamplerLinearClamp, float2(u.b, 0.5), 0)
    );
}

groupshared float HL_Tile2D[4][32 + APL_HL_HALO * 2];
groupshared float HL_SourceKneePQ_H;
groupshared uint  HL_TileHasBright_H;
groupshared uint  HL_Active_H;

float HL_SampleFullResNits(int2 pFull, bool isPQ, float refNits)
{
    float3 color = SanitizeFiniteRGB(SrvSceneSrc.Load(int3(pFull, 0)).rgb);
    float result = 0.0;
    if (isPQ)
    {
        if (Max3(color) > PQ_BLACK)
            result = max(GetLuma2020(Addon_PQFrameLUT_ToNits(color)), 0.0);
    }
    else if (color.r != 0.0 || color.g != 0.0 || color.b != 0.0)
    {
        result = GetSafeScRGBLuma709(Addon_DecodeInputColor(color)) * refNits;
    }
    return result;
}

float HL_Sample2x2BoxNits(int hx, int hy, bool isPQ, float refNits)
{
    int cx = clamp(hx, 0, int(HalfWidth) - 1);
    int cy = clamp(hy, 0, int(HalfHeight) - 1);
    int2 maxP = int2(int(BufferWidth) - 1, int(BufferHeight) - 1);
    int2 p00 = min(int2(cx * 2,     cy * 2),     maxP);
    int2 p10 = min(int2(cx * 2 + 1, cy * 2),     maxP);
    int2 p01 = min(int2(cx * 2,     cy * 2 + 1), maxP);
    int2 p11 = min(int2(cx * 2 + 1, cy * 2 + 1), maxP);
    float n00 = HL_SampleFullResNits(p00, isPQ, refNits);
    float n10 = HL_SampleFullResNits(p10, isPQ, refNits);
    float n01 = HL_SampleFullResNits(p01, isPQ, refNits);
    float n11 = HL_SampleFullResNits(p11, isPQ, refNits);
    // Symmetric edge-preserving 2x2 pre-filter: averages smooth quads to eliminate sub-pixel shimmer,
    // and uses the rotationally symmetric trimmed mean (middle 2 of 4 samples) across sharp step edges.
    float nMin = min(min(n00, n10), min(n01, n11));
    float nMax = max(max(n00, n10), max(n01, n11));
    float result = 0.0;
    if (nMax > 0.0)
    {
        float nSum = n00 + n10 + n01 + n11;
        if (nMax <= nMin * 1.0001)
        {
            result = 0.25 * nSum;
        }
        else
        {
            float qSpan = NeuralFastLinearToPQ(nMax * 0.0001) - NeuralFastLinearToPQ(nMin * 0.0001);
            result = (qSpan <= max(HIGHLIGHT_DETAIL_EDGE_SIGMA, 0.005)) ? (0.25 * nSum) : (0.5 * (nSum - nMin - nMax));
        }
    }
    return result;
}

float HL_ExtractPQAt(int hx, int hy, bool isPQ)
{
    float sceneNits = HL_Sample2x2BoxNits(hx, hy, isPQ, max(SignalReferenceNits, 1.0));
    return (sceneNits > 0.0) ? NeuralFastLinearToPQ(sceneNits * 0.0001) : 0.0;
}

// 2D 32x4 tile extraction + horizontal bilateral (3 barriers total vs 9, 4x finer dark-tile skip granularity).
[numthreads(32, 4, 1)]
void CS_HL_ExtractAndBilateralH(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID)
{
    if (BoostMode == 0u || !Addon_IsBoostActive() || HighlightContrastStrength <= 0.01 || BoostRollOff <= 0.0)
        return;

    int lx = int(threadID.x);
    int ly = int(threadID.y);
    float sigmaR = max(HIGHLIGHT_DETAIL_EDGE_SIGMA, 0.005);
    if (lx == 0 && ly == 0)
    {
        float4 boostParams = SrvBoostParams.Load(int3(0, 0, 0));
        uint act = Addon_IsHighlightDetailActive(boostParams) ? 1u : 0u;
        HL_Active_H = act;
        if (act != 0u)
            HL_SourceKneePQ_H = SrvBoostParams.Load(int3(1, 0, 0)).y;
        HL_TileHasBright_H = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    if (HL_Active_H == 0u)
        return;

    int groupBaseX = int(groupID.x) * 32;
    int groupBaseY = int(groupID.y) * 4;
    int hx = groupBaseX + lx;
    int hy = groupBaseY + ly;
    int hw = int(HalfWidth);
    int hh = int(HalfHeight);
    uint clampedHx = min(uint(max(hx, 0)), uint(max(hw - 1, 0)));

    bool isPQ = (EffectiveInputMode == APL_MODE_PQ);
    float stepHalf = max(HIGHLIGHT_DETAIL_RADIUS, 0.5) * 0.85;
    int maxOff = min(max(1, int(round(7.0 * stepHalf))), APL_HL_HALO);
    const float inv2S2Log2 = 0.05888551;
    float inv2R2Log2 = 0.72134752 / (sigmaR * sigmaR);
    int sIdx = APL_HL_HALO + lx;

    float hThresh = HL_SourceKneePQ_H - 3.0 * sigmaR;
    float refNits = max(SignalReferenceNits, 1.0);

    float cpq = 0.0;
    if (hy < hh && hw > 0)
    {
        float sceneNits = HL_Sample2x2BoxNits(int(clampedHx), hy, isPQ, refNits);
        if (sceneNits > 0.0)
            cpq = NeuralFastLinearToPQ(sceneNits * 0.0001);
        HL_Tile2D[ly][sIdx] = cpq;
        if (hx < hw && cpq >= hThresh)
            InterlockedOr(HL_TileHasBright_H, 1u);
    }
    GroupMemoryBarrierWithGroupSync();

    if (HL_TileHasBright_H == 0u)
    {
        if (hy < hh && hx < hw)
            UavHLPQ_B[int2(hx, hy)] = cpq;
        return;
    }

    if (hy < hh && lx < maxOff)
    {
        HL_Tile2D[ly][APL_HL_HALO - 1 - lx] = HL_ExtractPQAt(groupBaseX - 1 - lx, hy, isPQ);
        HL_Tile2D[ly][APL_HL_HALO + 32 + lx] = HL_ExtractPQAt(groupBaseX + 32 + lx, hy, isPQ);
    }
    GroupMemoryBarrierWithGroupSync();

    if (hy < hh && hx < hw)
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

                float sPos = HL_Tile2D[ly][sIdx + off];
                float dPos = sPos - cpq;
                float wPos = exp2(-spatialTerm - (dPos * dPos) * inv2R2Log2);
                sumVal += sPos * wPos;
                sumW += wPos;

                float sNeg = HL_Tile2D[ly][sIdx - off];
                float dNeg = sNeg - cpq;
                float wNeg = exp2(-spatialTerm - (dNeg * dNeg) * inv2R2Log2);
                sumVal += sNeg * wNeg;
                sumW += wNeg;
            }
            outPQ = sumVal / sumW;
        }
        UavHLPQ_B[int2(hx, hy)] = outPQ;
    }
}
#endif // STAGE_HL_H

// ============================================================================
// STAGE 5: CS_HL_BilateralV (Half-res vertical bilateral -> HLPQ_A)
// ============================================================================
#ifdef STAGE_HL_V
Texture2D<float>  SrvHLPQ_B      : register(t0);
Texture2D<float4> SrvBoostParams : register(t1);

RWTexture2D<float> UavHLPQ_A : register(u0);

groupshared float HL_TileCol[(128 + APL_HL_HALO * 2) * 16];
groupshared uint  HL_TileHasBright;
groupshared float HL_SourceKneePQ_V;
groupshared uint  HL_Active_V;

[numthreads(16, 16, 1)]
void CS_HL_BilateralV(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID)
{
    if (BoostMode == 0u || !Addon_IsBoostActive() || HighlightContrastStrength <= 0.01 || BoostRollOff <= 0.0)
        return;

    int tx = int(threadID.x);
    int ty = int(threadID.y);
    if (tx == 0 && ty == 0)
    {
        float4 boostParams = SrvBoostParams.Load(int3(0, 0, 0));
        uint act = Addon_IsHighlightDetailActive(boostParams) ? 1u : 0u;
        HL_Active_V = act;
        HL_TileHasBright = 0u;
        if (act != 0u)
            HL_SourceKneePQ_V = SrvBoostParams.Load(int3(1, 0, 0)).y;
    }
    GroupMemoryBarrierWithGroupSync();

    if (HL_Active_V == 0u)
        return;

    int groupBaseX = int(groupID.x) * 16;
    int groupBaseY = int(groupID.y) * 128;
    int hx = groupBaseX + tx;
    int hw = int(HalfWidth);
    int hh = int(HalfHeight);
    int clampedX = min(hx, hw - 1);

    float sigmaR = max(HIGHLIGHT_DETAIL_EDGE_SIGMA, 0.005);
    float stepHalf = max(HIGHLIGHT_DETAIL_RADIUS, 0.5) * 0.85;
    int maxOff = min(max(1, int(round(7.0 * stepHalf))), APL_HL_HALO);

    float vThresh = HL_SourceKneePQ_V - 3.0 * sigmaR;
    bool hasBright = false;

    [unroll]
    for (int rIn = 0; rIn < 8; ++rIn)
    {
        int ly = ty + rIn * 16;
        int hy = groupBaseY + ly;
        float v = SrvHLPQ_B.Load(int3(clampedX, min(hy, hh - 1), 0));
        HL_TileCol[(APL_HL_HALO + ly) * 16 + tx] = v;
        if (hx < hw && hy < hh && v >= vThresh)
            hasBright = true;
    }
    if (hasBright)
        InterlockedOr(HL_TileHasBright, 1u);
    GroupMemoryBarrierWithGroupSync();

    if (HL_TileHasBright != 0u)
    {
        for (int h = ty; h < maxOff; h += 16)
        {
            int hyTop = max(groupBaseY - 1 - h, 0);
            int hyBot = min(groupBaseY + 128 + h, hh - 1);
            HL_TileCol[(APL_HL_HALO - 1 - h) * 16 + tx] = SrvHLPQ_B.Load(int3(clampedX, hyTop, 0));
            HL_TileCol[(APL_HL_HALO + 128 + h) * 16 + tx] = SrvHLPQ_B.Load(int3(clampedX, hyBot, 0));
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (hx >= hw)
        return;

    if (HL_TileHasBright == 0u)
    {
        [unroll]
        for (int rClean = 0; rClean < 8; ++rClean)
        {
            int ly = ty + rClean * 16;
            int hy = groupBaseY + ly;
            if (hy < hh)
                UavHLPQ_A[int2(hx, hy)] = HL_TileCol[(APL_HL_HALO + ly) * 16 + tx];
        }
        return;
    }

    const float inv2S2Log2 = 0.05888551;
    float inv2R2Log2 = 0.72134752 / (sigmaR * sigmaR);

    [unroll]
    for (int rOut = 0; rOut < 8; ++rOut)
    {
        int ly = ty + rOut * 16;
        int hy = groupBaseY + ly;
        if (hy < hh)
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
            UavHLPQ_A[int2(hx, hy)] = outPQ;
        }
    }
}
#endif // STAGE_HL_V

// ============================================================================
// STAGE 6: CS_MainBoost (Reads SrvSceneSrc -> Writes OutSceneUAV, zero race)
//          CS_MainBoostInPlace (D3D12 Typed UAV Load/Store in-place, 0 copy)
// ============================================================================
#if defined(STAGE_MAIN) || defined(STAGE_MAIN_INPLACE)
#ifdef STAGE_MAIN_INPLACE
Texture2D<float4> SrvAPL               : register(t0);
Texture2D<float4> SrvBoostParams       : register(t1);
Texture2D<float4> SrvAPLInstant        : register(t2);
Texture2D<float>  SrvPQFrameNits       : register(t3);
Texture2D<float>  SrvPQFrameBoost      : register(t4);
Texture2D<float>  SrvHLPQ_A            : register(t5);
Texture2D<float>  SrvNeuralMotionState : register(t6);
#else
Texture2D<float4> SrvSceneSrc          : register(t0);
Texture2D<float4> SrvAPL               : register(t1);
Texture2D<float4> SrvBoostParams       : register(t2);
Texture2D<float4> SrvAPLInstant        : register(t3);
Texture2D<float>  SrvPQFrameNits       : register(t4);
Texture2D<float>  SrvPQFrameBoost      : register(t5);
Texture2D<float>  SrvHLPQ_A            : register(t6);
Texture2D<float>  SrvNeuralMotionState : register(t7);
#endif

RWTexture2D<float4> OutSceneUAV : register(u0);

float3 Addon_PQFrameLUT_ToNits(float3 pq)
{
    float3 u = saturate(pq) * (1023.0 / 1024.0) + (0.5 / 1024.0);
    return float3(
        SrvPQFrameNits.SampleLevel(SamplerLinearClamp, float2(u.r, 0.5), 0),
        SrvPQFrameNits.SampleLevel(SamplerLinearClamp, float2(u.g, 0.5), 0),
        SrvPQFrameNits.SampleLevel(SamplerLinearClamp, float2(u.b, 0.5), 0)
    );
}

float3 Addon_PQFrameLUT_Boosted(float3 pq)
{
    float3 u = saturate(pq) * (1023.0 / 1024.0) + (0.5 / 1024.0);
    return float3(
        SrvPQFrameBoost.SampleLevel(SamplerLinearClamp, float2(u.r, 0.5), 0),
        SrvPQFrameBoost.SampleLevel(SamplerLinearClamp, float2(u.g, 0.5), 0),
        SrvPQFrameBoost.SampleLevel(SamplerLinearClamp, float2(u.b, 0.5), 0)
    );
}

float Main_SampleHighlightBasePQ(int2 pixelCoord, float origPQ)
{
    float2 fh = (float2(pixelCoord) - 0.5) * 0.5;
    float2 halfDim = float2(float(HalfWidth), float(HalfHeight));
    float2 p0 = clamp(floor(fh), float2(0.0, 0.0), halfDim - 1.0);
    float2 f = saturate(fh - p0);
    float2 gatherUV = (p0 + 1.0) / halfDim;
    float4 s = SrvHLPQ_A.GatherRed(SamplerPointClamp, gatherUV);

    float sigmaR = max(HIGHLIGHT_DETAIL_EDGE_SIGMA, 0.005);
    float inv2R2Log2 = 0.72134752 / (sigmaR * sigmaR);
    float4 d = s - float4(origPQ, origPQ, origPQ, origPQ);
    float4 bw = float4(
        (1.0 - f.x) * f.y,
        f.x * f.y,
        f.x * (1.0 - f.y),
        (1.0 - f.x) * (1.0 - f.y)
    );
    float4 w = bw * exp2(-(d * d) * inv2R2Log2);
    float sumW = dot(w, float4(1.0, 1.0, 1.0, 1.0));
    return (sumW > 1e-6) ? (dot(s, w) / sumW) : origPQ;
}

float Main_ComputeBoostedLumaWithHighlightDetail(
    float inputLumaNits,
    float sharpenDeltaPQ,
    float4 boostParams,
    float boostedKneeNits,
    int2 pixelCoord,
    float4 rolloffMeta,
    bool highlightDetailActive)
{
    float safeInputLumaNits = max(inputLumaNits, 0.0);
    float fullyBoostedNits = safeInputLumaNits * max(boostParams.r, 0.0);
    float pqRange = boostParams.g;

    if (pqRange <= 0.0 || fullyBoostedNits <= boostedKneeNits)
        return fullyBoostedNits;

    float fullyBoostedPQ = NitsToPQ(fullyBoostedNits);
    float kneeStart = rolloffMeta.x;
    float e1 = saturate((fullyBoostedPQ - PQ_BLACK) / pqRange);
    if (e1 < kneeStart)
        return fullyBoostedNits;

    float shoulderSpan = rolloffMeta.y;
    float compressionSpan = rolloffMeta.z;
    float u = saturate((e1 - kneeStart) / shoulderSpan);
    float shoulderPower = rolloffMeta.w;
    float oneMinusU = max(1.0 - u, 0.0);

    float slope = pow(oneMinusU, max(shoulderPower - 1.0, 0.0));
    float e2 = kneeStart + compressionSpan * (1.0 - oneMinusU * slope);
    float rolledOffPQ = saturate(e2 * pqRange + PQ_BLACK);

    if (!highlightDetailActive)
        return max(PQToLinearScalar(rolledOffPQ) * 10000.0, safeInputLumaNits);

    float origPQ = NitsToPQ(safeInputLumaNits);
    if (rolledOffPQ <= origPQ)
        return safeInputLumaNits;

    float compression = saturate(1.0 - slope);
    if (compression > 1e-4)
    {
        float guidePQ = saturate(origPQ - sharpenDeltaPQ);
        float basePQ = Main_SampleHighlightBasePQ(pixelCoord, guidePQ);
        float detailPQ = clamp(guidePQ - basePQ, -0.06, 0.06);
        float recoveryStrength = max(HighlightContrastStrength, 0.0) * 0.01;
        float rollOffCeilingPQ = saturate((kneeStart + compressionSpan) * pqRange + PQ_BLACK);
        float ceilingPQ = max(origPQ, rollOffCeilingPQ);
        rolledOffPQ = clamp(rolledOffPQ + recoveryStrength * compression * detailPQ, origPQ, ceilingPQ);
    }

    return max(PQToLinearScalar(rolledOffPQ) * 10000.0, safeInputLumaNits);
}

float3 Main_ApplyHDRBrightnessBoost(
    float3 color,
    float sharpenDeltaPQ,
    float4 boostParams,
    float4 meta1,
    float4 meta3,
    float4 meta4,
    int2 pixelCoord,
    float4 rolloffMeta,
    bool highlightDetailActive)
{
    if (boostParams.r <= 1.000001 && boostParams.g <= 0.0)
        return color;

    bool shadowProtectActive = (EnableShadowProtection != 0u) && (ShadowProtectNits > 0.0);
    bool colorPreserveActive = Addon_IsColorPreserveActive();
    float boostedKneeNits = meta1.x;
    float fastLutMaxPQ = meta1.z;
    float cpMaxNits = meta1.w;
    float shadowFloorPQ = meta3.x;
    float shadowFullPQ = meta3.y;
    float fastScrgbMaxNits = meta4.z;
    float outputChannelLimitNits = meta4.w;

    if (EffectiveInputMode == APL_MODE_PQ)
    {
        float3 satColor = saturate(color);
        float max3 = Max3(satColor);
        float min3 = Min3(satColor);

        if (max3 <= fastLutMaxPQ)
        {
            if (max3 <= shadowFloorPQ)
                return color;
            if (!shadowProtectActive || min3 >= shadowFullPQ)
                return Addon_PQFrameLUT_Boosted(satColor);
        }

        float3 linearColorNits = Addon_PQFrameLUT_ToNits(satColor);
        float originalLumaNits = max(GetLuma2020(linearColorNits), 0.0);

        if (originalLumaNits <= 1e-6 || (shadowProtectActive && originalLumaNits <= ShadowProtectNits))
            return color;

        // Saturated midtones below fastLutMaxPQ (min3 < shadowFullPQ): reuse already-fetched linearColorNits cleanly (no double LUT fetch).
        if (max3 <= fastLutMaxPQ)
        {
            float colorScale = boostParams.r;
            if (shadowProtectActive && originalLumaNits < ShadowProtectNits * 4.0)
                colorScale = lerp(1.0, colorScale, smoothstep(ShadowProtectNits, ShadowProtectNits * 4.0, originalLumaNits));
            return LinearToPQBT2100(saturate(max(linearColorNits * colorScale, float3(0.0, 0.0, 0.0)) / 10000.0));
        }

        float boostedLumaNits = Main_ComputeBoostedLumaWithHighlightDetail(
            originalLumaNits, sharpenDeltaPQ, boostParams, boostedKneeNits, pixelCoord, rolloffMeta, highlightDetailActive);
        float colorScale = boostedLumaNits / originalLumaNits;

        if (shadowProtectActive)
        {
            float shadowMask = smoothstep(ShadowProtectNits, ShadowProtectNits * 4.0, originalLumaNits);
            colorScale = lerp(1.0, colorScale, shadowMask);
        }

        float3 boostedColorNits = linearColorNits * colorScale;
        if (colorPreserveActive)
        {
            boostedColorNits = ApplyHighlightColorPreserveRec2020Core(
                linearColorNits,
                colorScale,
                outputChannelLimitNits,
                max(APLReferenceWhiteNits, 1.0),
                ColorPreservingBoostKnee,
                ColorPreservingBoostPercent
            );
        }
        return LinearToPQBT2100(saturate(max(boostedColorNits, float3(0.0, 0.0, 0.0)) / 10000.0));
    }

    float3 linearColor = color;
    float refNits = max(SignalReferenceNits, 1.0);
    float originalLumaNits = GetSafeScRGBLuma709(linearColor) * refNits;

    if (originalLumaNits <= 1e-6 || (shadowProtectActive && originalLumaNits <= ShadowProtectNits))
        return color;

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
            return ScaleScRGBSubRec2020Safe(linearColor, fastScale);
        }
    }

    float boostedLumaNits = Main_ComputeBoostedLumaWithHighlightDetail(
        originalLumaNits, sharpenDeltaPQ, boostParams, boostedKneeNits, pixelCoord, rolloffMeta, highlightDetailActive);
    float colorScale = boostedLumaNits / originalLumaNits;

    if (shadowProtectActive)
    {
        float shadowMask = smoothstep(ShadowProtectNits, ShadowProtectNits * 4.0, originalLumaNits);
        colorScale = lerp(1.0, colorScale, shadowMask);
    }

    if (colorPreserveActive)
    {
        float3 safeLin = SanitizeFiniteRGB(linearColor);
        float3 rec2020Nits = ConvertScRGBRec709ToRec2020(safeLin) * refNits;
        float3 pos2020 = max(rec2020Nits, float3(0.0, 0.0, 0.0));
        float3 neg2020 = min(rec2020Nits, float3(0.0, 0.0, 0.0));
        float3 protected2020 = ApplyHighlightColorPreserveRec2020Core(
            pos2020,
            colorScale,
            outputChannelLimitNits,
            max(APLReferenceWhiteNits, 1.0),
            ColorPreservingBoostKnee,
            ColorPreservingBoostPercent
        );
        float3 out709 = ConvertScRGBRec2020ToRec709((protected2020 + neg2020) / refNits);
        if (Min3(rec2020Nits) < -1e-5)
            out709 = max(out709, min(safeLin, float3(0.0, 0.0, 0.0)));
        return out709;
    }

    return ScaleScRGBSubRec2020Safe(linearColor, colorScale);
}

float3 Main_ApplyNearBlackLift(float3 color, float liftRangePQ, bool nearBlackActive)
{
    if (!nearBlackActive)
        return color;

    float rangeNits = EffectiveNearBlackLiftRangeNitsCore(NearBlackLiftRangeNits, NearBlackLiftNits);
    if (EffectiveInputMode == APL_MODE_PQ)
    {
        if (Min3(color) >= liftRangePQ || Max3(color) <= PQ_BLACK)
            return color;
        float3 nits = PQToLinearBT2100(saturate(color)) * 10000.0;
        float luma = GetLuma2020(nits);
        if (luma <= 0.0 || luma >= rangeNits)
            return color;
        float liftScale = ComputeNearBlackLiftScaleCore(luma, true, NearBlackLiftNits, NearBlackLiftRangeNits);
        return LinearToPQBT2100(saturate(max(nits * liftScale, float3(0.0, 0.0, 0.0)) / 10000.0));
    }

    float lumaNits = GetSafeScRGBLuma709(color) * max(SignalReferenceNits, 1.0);
    if (lumaNits <= 0.0 || lumaNits >= rangeNits)
        return color;
    return ScaleScRGBSubRec2020Safe(color, ComputeNearBlackLiftScaleCore(lumaNits, true, NearBlackLiftNits, NearBlackLiftRangeNits));
}

groupshared float4 gs_MainAPL;
groupshared float4 gs_MainBoostParams;
groupshared float4 gs_MainMeta1;
groupshared float4 gs_MainRolloffMeta;
groupshared float4 gs_MainMeta3;
groupshared float4 gs_MainMeta4;
groupshared float4 gs_MainInstant;
#ifndef STAGE_MAIN_INPLACE
groupshared float  gs_MainEffSharpen;
groupshared uint   gs_SharpTileActive;
groupshared float  gs_SharpTileI[18 * 18];
#endif

[numthreads(16, 16, 1)]
#ifdef STAGE_MAIN_INPLACE
void CS_MainBoostInPlace(uint3 threadID : SV_GroupThreadID, uint3 dispatchID : SV_DispatchThreadID)
#else
void CS_MainBoost(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID, uint3 dispatchID : SV_DispatchThreadID)
#endif
{
    uint tx = threadID.x;
    uint ty = threadID.y;
    uint lane = ty * 16u + tx;

    bool shaderActive = Addon_IsHdrMode();
    bool boostActive = Addon_IsBoostActive();

    // Broadcast per-frame 1x1 / 5x1 metadata once per 256-pixel tile via groupshared SRAM
    if (lane == 0u)
    {
        float4 apl = float4(0.0, 0.0, 0.0, 0.0);
        float4 bp  = float4(1.0, 0.0, 1.0, 0.0);
        float4 m1  = float4(0.0, 1.0, 1.0, 10000.0);
        float4 rm  = float4(1.0, 1e-6, 1e-6, 1.0);
        float4 m3  = float4(PQ_BLACK, 0.0, 0.0, 10000.0);
        float4 m4  = float4(0.0, 0.0, 10000.0, 10000.0);
        if (shaderActive)
        {
            // Always load m3 (Near-Black Lift rangePQ) and m4 (Split-Screen PQ divider) even when
            // apl.a <= 1e-6 (APL <= 3% or Master == 0) or boost is off; Solve_StorePrecomputedParams
            // populates both unconditionally across all branches.
            m3 = SrvBoostParams.Load(int3(3, 0, 0));
            m4 = SrvBoostParams.Load(int3(4, 0, 0));
            if (boostActive)
            {
                apl = SrvAPL.Load(int3(0, 0, 0));
                if (apl.a > 1e-6)
                {
                    bp = SrvBoostParams.Load(int3(0, 0, 0));
                    m1 = SrvBoostParams.Load(int3(1, 0, 0));
                    rm = SrvBoostParams.Load(int3(2, 0, 0));
                }
            }
        }

#ifndef STAGE_MAIN_INPLACE
        float effShp = 0.0;
        if (shaderActive && (EnableNeuralSharpen != 0u))
            effShp = max(SrvNeuralMotionState.Load(int3(3, 0, 0)), 0.0);
        gs_MainEffSharpen = effShp;
        gs_SharpTileActive = 0u;
#endif

        float4 inst = float4(0.0, 0.0, 0.0, 0.0);
        if ((ShowOSD != 0u) && shaderActive)
            inst = SrvAPLInstant.Load(int3(0, 0, 0));

        gs_MainAPL = apl;
        gs_MainBoostParams = bp;
        gs_MainMeta1 = m1;
        gs_MainRolloffMeta = rm;
        gs_MainMeta3 = m3;
        gs_MainMeta4 = m4;
        gs_MainInstant = inst;
    }
    GroupMemoryBarrierWithGroupSync();

    int2 pixelCoord = int2(dispatchID.xy);
    bool inBounds = (dispatchID.x < BufferWidth) && (dispatchID.y < BufferHeight);
#ifdef STAGE_MAIN_INPLACE
    if (!inBounds)
        return;
    float4 srcSample = OutSceneUAV[pixelCoord];
#else
    int2 groupBase = int2(int(groupID.x) * 16, int(groupID.y) * 16);
    int2 maxCoord = int2(int(BufferWidth) - 1, int(BufferHeight) - 1);
    int2 clampedCoord = clamp(pixelCoord, int2(0, 0), maxCoord);
    float4 srcSample = SrvSceneSrc.Load(int3(clampedCoord, 0));
#endif
    float3 origColor = SanitizeFiniteRGB(srcSample.rgb);
    float origAlpha = SanitizeFiniteAlpha(srcSample.a);
    if (EffectiveInputMode == APL_MODE_PQ)
        origColor = saturate(origColor);
    else if (EffectiveInputMode == APL_MODE_RENODX_PREUI)
        origColor = PreUIToScRGB709Core(origColor, PreUIWhiteNits, PreUIGamma);

    float4 aplData = gs_MainAPL;
    float4 boostParams = gs_MainBoostParams;
    float4 meta1 = gs_MainMeta1;
    float4 rolloffMeta = gs_MainRolloffMeta;
    float4 meta3 = gs_MainMeta3;
    float4 meta4 = gs_MainMeta4;

    bool nearBlackActive = Addon_IsNearBlackLiftActive();
    float liftRangePQ = meta3.z;

#ifdef STAGE_MAIN_INPLACE
    // Exact zero-black skip: 0.000-nit QD-OLED black pixels stay untouched without issuing a 4K UAV write.
    if (!nearBlackActive && ShowOSD == 0u && EnableSplitScreenCompare == 0u)
    {
        bool isExactZeroBlack = (EffectiveInputMode == APL_MODE_PQ)
            ? (Max3(origColor) <= PQ_BLACK && all(srcSample.rgb == origColor) && origAlpha == srcSample.a)
            : (srcSample.r == 0.0 && srcSample.g == 0.0 && srcSample.b == 0.0 && origAlpha == srcSample.a);
        if (isExactZeroBlack)
            return;
    }
#endif

    float3 color = origColor;
    float3 finalColor = origColor;
    float sharpenDeltaPQ = 0.0;

#ifndef STAGE_MAIN_INPLACE
    float effectiveSharpenIntensity = gs_MainEffSharpen;
    // 18x18 (16x16 + 1px border) groupshared Perceptual PQ / ICtCp HDR-CAS Sharpener:
    // Reuses already-loaded center origColor across 256 threads + fetches only 68 border texels.
    [branch]
    if (shaderActive && (effectiveSharpenIntensity > 0.0001))
    {
        bool isPQ = (EffectiveInputMode == APL_MODE_PQ);
        float scrgbScale = max(SignalReferenceNits, 1.0) * 0.0001;
        float cI = isPQ
            ? GetPerceptualICtCpIntensityPQ(origColor)
            : GetPerceptualICtCpIntensityScRGB(origColor, scrgbScale);
        gs_SharpTileI[(ty + 1u) * 18u + (tx + 1u)] = cI;
        if (cI > 0.0)
            InterlockedOr(gs_SharpTileActive, 1u);
        GroupMemoryBarrierWithGroupSync();

        if (gs_SharpTileActive != 0u)
        {
            if (lane < 68u)
            {
                int bx = 0;
                int by = 0;
                if (lane < 18u)
                {
                    bx = int(lane);
                    by = 0;
                }
                else if (lane < 36u)
                {
                    bx = int(lane - 18u);
                    by = 17;
                }
                else if (lane < 52u)
                {
                    bx = 0;
                    by = int(lane - 36u) + 1;
                }
                else
                {
                    bx = 17;
                    by = int(lane - 52u) + 1;
                }
                int2 hCoord = clamp(groupBase + int2(bx - 1, by - 1), int2(0, 0), maxCoord);
                float3 hRGB = Addon_DecodeInputColor(SanitizeFiniteRGB(SrvSceneSrc.Load(int3(hCoord, 0)).rgb));
                gs_SharpTileI[by * 18 + bx] = isPQ
                    ? GetPerceptualICtCpIntensityPQ(hRGB)
                    : GetPerceptualICtCpIntensityScRGB(hRGB, scrgbScale);
            }
            GroupMemoryBarrierWithGroupSync();

            if (inBounds && cI > 0.0)
            {
                uint r0 = ty * 18u;
                uint r1 = (ty + 1u) * 18u;
                uint r2 = (ty + 2u) * 18u;
                float p0 = gs_SharpTileI[r0 + tx];
                float p1 = gs_SharpTileI[r0 + tx + 1u];
                float p2 = gs_SharpTileI[r0 + tx + 2u];
                float p3 = gs_SharpTileI[r1 + tx];
                float p5 = gs_SharpTileI[r1 + tx + 2u];
                float p6 = gs_SharpTileI[r2 + tx];
                float p7 = gs_SharpTileI[r2 + tx + 1u];
                float p8 = gs_SharpTileI[r2 + tx + 2u];
                color = ApplyNeuralSharpenFromTapsCore(
                    origColor, p0, p1, p2, p3, cI, p5, p6, p7, p8,
                    EffectiveInputMode, scrgbScale, effectiveSharpenIntensity, sharpenDeltaPQ);
            }
        }
    }

    if (!inBounds)
        return;
#endif

    float2 texcoord = (float2(pixelCoord) + 0.5) * float2(BufferRcpWidth, BufferRcpHeight);

    if (shaderActive)
    {
        if (boostActive && aplData.a > 1e-6)
        {
            bool highlightActive = Addon_IsHighlightDetailActive(boostParams);
            finalColor = Main_ApplyHDRBrightnessBoost(
                color,
                sharpenDeltaPQ,
                boostParams,
                meta1,
                meta3,
                meta4,
                pixelCoord,
                rolloffMeta,
                highlightActive
            );
        }
        else
        {
            finalColor = color;
        }

        finalColor = Main_ApplyNearBlackLift(finalColor, liftRangePQ, nearBlackActive);

        if (EnableSplitScreenCompare != 0u)
        {
            if (texcoord.x < SplitScreenPosition)
            {
                finalColor = origColor;
            }
            else if (abs(texcoord.x - SplitScreenPosition) < (1.5 * BufferRcpWidth))
            {
                float divScalar = (EffectiveInputMode == APL_MODE_PQ)
                    ? meta4.y
                    : (250.0 / max(SignalReferenceNits, 1.0));
                finalColor = float3(divScalar, divScalar, divScalar);
            }
        }

        if (EffectiveInputMode == APL_MODE_PQ)
            finalColor = ApplyPQ10BitTPDFDitherCore(saturate(SanitizeFiniteRGB(finalColor)), origColor, pixelCoord);
    }

    if (ShowOSD != 0u)
    {
        float rawInputAPL = 0.0;
        float outputAPL = 0.0;
        float currentMaxSceneNits = 0.0;
        if (shaderActive)
        {
            float4 instantData = gs_MainInstant;
            rawInputAPL = saturate(instantData.r);
            outputAPL = boostActive ? saturate(aplData.g) : rawInputAPL;
            currentMaxSceneNits = max(instantData.g, 0.0);
        }
        float aspect = float(BufferWidth) / max(float(BufferHeight), 1.0);
        int osdMode = (EffectiveInputMode == APL_MODE_RENODX_PREUI) ? APL_MODE_SCRGB : EffectiveInputMode;
        float4 overlay = ComputeStatsOverlayBlendCore(
            texcoord, aspect, rawInputAPL, outputAPL, currentMaxSceneNits, osdMode, OSDBrightness, 0
        );
        finalColor = finalColor * (1.0 - overlay.a) + overlay.rgb;
    }

    if (EffectiveInputMode == APL_MODE_PQ)
        finalColor = saturate(SanitizeFiniteRGB(finalColor));
    else if (EffectiveInputMode == APL_MODE_RENODX_PREUI)
        finalColor = ClampScRGBFP16Safe(ScRGB709ToPreUICore(finalColor, PreUIWhiteNits, PreUIGamma));
    else
        finalColor = ClampScRGBFP16Safe(finalColor);

#ifdef STAGE_MAIN_INPLACE
    if (all(finalColor == srcSample.rgb) && origAlpha == srcSample.a)
        return;
#endif
    OutSceneUAV[pixelCoord] = float4(finalColor, origAlpha);
}
#endif // STAGE_MAIN || STAGE_MAIN_INPLACE

// ============================================================================
// STAGE 7: CS_InverseBoostForScreenshot (Clean Screenshot Strip for 2x/3x/4x FG)
// Runs ONLY on the single Present where PrintScreen fires on a generated frame
// without an un-boosted native capture slot (0.000 ms cost during normal play).
// ============================================================================
#ifdef STAGE_INV_SHOT
Texture2D<float4> SrvSceneSrc    : register(t0);
Texture2D<float4> SrvAPL         : register(t1);
Texture2D<float4> SrvBoostParams : register(t2);
Texture2D<float>  SrvPQFrameNits : register(t3);

RWTexture2D<float4> OutSceneUAV : register(u0);

groupshared float4 gs_InvAPL;
groupshared float4 gs_InvBoostParams;

[numthreads(16, 16, 1)]
void CS_InverseBoostForScreenshot(uint3 threadID : SV_GroupThreadID, uint3 dispatchID : SV_DispatchThreadID)
{
    uint lane = threadID.y * 16u + threadID.x;
    if (lane == 0u)
    {
        gs_InvAPL = SrvAPL.Load(int3(0, 0, 0));
        gs_InvBoostParams = SrvBoostParams.Load(int3(0, 0, 0));
    }
    GroupMemoryBarrierWithGroupSync();

    if (dispatchID.x >= BufferWidth || dispatchID.y >= BufferHeight)
        return;

    int2 pixelCoord = int2(dispatchID.xy);
    float2 texcoord = (float2(pixelCoord) + 0.5) * float2(BufferRcpWidth, BufferRcpHeight);
    bool skipSplitLeft = (EnableSplitScreenCompare != 0u) && (texcoord.x < SplitScreenPosition);

    float4 srcSample = SrvSceneSrc.Load(int3(pixelCoord, 0));
    float3 origColor = SanitizeFiniteRGB(srcSample.rgb);
    float origAlpha = SanitizeFiniteAlpha(srcSample.a);
    if (EffectiveInputMode == APL_MODE_PQ)
        origColor = saturate(origColor);
    else if (EffectiveInputMode == APL_MODE_RENODX_PREUI)
        origColor = PreUIToScRGB709Core(origColor, PreUIWhiteNits, PreUIGamma);

    bool shaderActive = Addon_IsHdrMode();
    bool boostActive = Addon_IsBoostActive();
    bool nearBlackActive = Addon_IsNearBlackLiftActive();
    float4 aplData = gs_InvAPL;
    float4 boostParams = gs_InvBoostParams;

    bool hasEotfBoost = (aplData.a > 1e-6) && (boostParams.r > 1.000001 || boostParams.g > 0.0);
    float4 effBoostParams = float4(1.0, 0.0, 1.0, 0.0);
    if (hasEotfBoost)
        effBoostParams = boostParams;

    float3 outColor = origColor;
    if (!skipSplitLeft && shaderActive && boostActive && (hasEotfBoost || nearBlackActive))
    {
        bool shadowProtect = (EnableShadowProtection != 0u) && (ShadowProtectNits > 0.0);
        bool colorPreserve = hasEotfBoost && Addon_IsColorPreserveActive();
        float refNits = max(SignalReferenceNits, 1.0);
        float nbRangeNits = nearBlackActive
            ? EffectiveNearBlackLiftRangeNitsCore(NearBlackLiftRangeNits, NearBlackLiftNits)
            : 0.0;

        if (EffectiveInputMode == APL_MODE_PQ)
        {
            if (Max3(origColor) > PQ_BLACK)
            {
                float3 outNits = PQToLinearBT2100(origColor) * 10000.0;
                if (hasEotfBoost || (GetLuma2020(outNits) < nbRangeNits))
                {
                    float invScale = InverseBoostScaleRec2020NitsCore(
                        outNits, effBoostParams,
                        shadowProtect, ShadowProtectNits,
                        colorPreserve, BoostRollOff, APLReferenceWhiteNits,
                        ColorPreservingBoostPercent, ColorPreservingBoostKnee,
                        nearBlackActive, NearBlackLiftNits, NearBlackLiftRangeNits);
                    outColor = LinearToPQBT2100(saturate(max(outNits * invScale, float3(0.0, 0.0, 0.0)) / 10000.0));
                }
            }
        }
        else
        {
            float3 rec2020Nits = ConvertScRGBRec709ToRec2020(origColor) * refNits;
            float3 pos2020 = max(rec2020Nits, float3(0.0, 0.0, 0.0));
            if (Max3(pos2020) > 1e-6 && (hasEotfBoost || (GetLuma2020(pos2020) < nbRangeNits)))
            {
                float invScale = InverseBoostScaleRec2020NitsCore(
                    pos2020, effBoostParams,
                    shadowProtect, ShadowProtectNits,
                    colorPreserve, BoostRollOff, APLReferenceWhiteNits,
                    ColorPreservingBoostPercent, ColorPreservingBoostKnee,
                    nearBlackActive, NearBlackLiftNits, NearBlackLiftRangeNits);
                float3 neg2020 = min(rec2020Nits, float3(0.0, 0.0, 0.0));
                outColor = ConvertScRGBRec2020ToRec709((pos2020 * invScale + neg2020) / refNits);
            }
        }
    }

    if (EffectiveInputMode == APL_MODE_PQ)
        outColor = saturate(SanitizeFiniteRGB(outColor));
    else if (EffectiveInputMode == APL_MODE_RENODX_PREUI)
        outColor = ClampScRGBFP16Safe(ScRGB709ToPreUICore(outColor, PreUIWhiteNits, PreUIGamma));
    else
        outColor = ClampScRGBFP16Safe(outColor);

    OutSceneUAV[pixelCoord] = float4(outColor, origAlpha);
}
#endif // STAGE_INV_SHOT

// ============================================================================
// STAGE 9: CS_MeasureHudAplDelta (Dispatch 1, 1, 1)
// Stratified 64x64 (4,096-pixel) APL sampler for Before-HUD (3D World Only):
//   HudMeasurePass == 0: measures post-boost Pre-UI 3D APL -> UavHudAplState[0,0]
//   HudMeasurePass == 1: measures Post-UI final frame APL  -> UavHudAplState[1,0],
//                        writes signed HUD delta [2,0] = postUI - preUI and valid [3,0] = 1
//   HudMeasurePass >= 2: clears all 4 slots to 0 when leaving Before-HUD mode
// Uses single-channel R32_FLOAT (4x1) so typed UAV read is legal in both SM5.0 & SM6.0.
// ============================================================================
#ifdef STAGE_HUD_APL
Texture2D<float4>  SrvHudMeasureTex : register(t0);
RWTexture2D<float> UavHudAplState   : register(u0);

groupshared float gs_HudAplSum[256];

[numthreads(16, 16, 1)]
void CS_MeasureHudAplDelta(uint3 groupThreadID : SV_GroupThreadID, uint localIndex : SV_GroupIndex)
{
    if (HudMeasurePass >= 2u)
    {
        if (localIndex < 4u)
            UavHudAplState[int2(int(localIndex), 0)] = 0.0;
        return;
    }

    float localSum = 0.0;
    if (BufferWidth > 0u && BufferHeight > 0u && Addon_IsHdrMode())
    {
        float invRef = 1.0 / max(APLReferenceWhiteNits, 1.0);
        bool isPQ = (EffectiveInputMode == APL_MODE_PQ);
        int baseX = int(groupThreadID.x) * 4;
        int baseY = int(groupThreadID.y) * 4;
        int maxX = int(BufferWidth) - 1;
        int maxY = int(BufferHeight) - 1;
        float cellStepX = float(BufferWidth) * (1.0 / 64.0);
        float cellStepY = float(BufferHeight) * (1.0 / 64.0);

        // Exact linear-decoded 2x2 sub-cell box sampling per 64x64 grid cell via integer Load():
        // eliminates non-linear PQ bilinear Jensen bias (-73%..-99% on sharp bright HUD text)
        // and ensures a true 2x2 spatial footprint at 4K/1440p/1080p (where UV centers hit X_frac=0).
        [loop]
        for (int sy = 0; sy < 4; ++sy)
        {
            int py0 = clamp(int(floor((float(baseY + sy) + 0.5) * cellStepY - 0.5)), 0, maxY);
            int py1 = min(py0 + 1, maxY);
            [loop]
            for (int sx = 0; sx < 4; ++sx)
            {
                int px0 = clamp(int(floor((float(baseX + sx) + 0.5) * cellStepX - 0.5)), 0, maxX);
                int px1 = min(px0 + 1, maxX);

                float cellSum = 0.0;
                [unroll]
                for (int dy = 0; dy < 2; ++dy)
                {
                    int py = (dy == 0) ? py0 : py1;
                    [unroll]
                    for (int dx = 0; dx < 2; ++dx)
                    {
                        int px = (dx == 0) ? px0 : px1;
                        float3 raw = SanitizeFiniteRGB(SrvHudMeasureTex.Load(int3(px, py, 0)).rgb);
                        float nits = isPQ
                            ? max(GetLuma2020(PQToLinearBT2100(saturate(raw)) * 10000.0), 0.0)
                            : (GetSafeScRGBLuma709(Addon_DecodeInputColor(raw)) * SignalReferenceNits);
                        cellSum += saturate(nits * invRef);
                    }
                }
                localSum += 0.25 * cellSum;
            }
        }
    }

    gs_HudAplSum[localIndex] = localSum;
    GroupMemoryBarrierWithGroupSync();

    [unroll]
    for (uint stride = 128u; stride > 0u; stride >>= 1u)
    {
        if (localIndex < stride)
            gs_HudAplSum[localIndex] += gs_HudAplSum[localIndex + stride];
        GroupMemoryBarrierWithGroupSync();
    }

    if (localIndex == 0u)
    {
        float avgApl = saturate(SanitizeFiniteScalar(gs_HudAplSum[0] * (1.0 / 4096.0)));
        if (HudMeasurePass == 0u)
        {
            UavHudAplState[int2(0, 0)] = avgApl;
        }
        else
        {
            float preApl = saturate(SanitizeFiniteScalar(UavHudAplState[int2(0, 0)]));
            float prevDelta = clamp(SanitizeFiniteScalar(UavHudAplState[int2(2, 0)]), -0.50, 0.65);
            float hadPrev = UavHudAplState[int2(3, 0)];
            float rawDelta = avgApl - preApl;
            // Hard Pre-UI/Post-UI frame-mismatch guard: a drop beyond -0.55 exceeds real opaque HUD
            // occlusion and indicates a 1-frame scene cut between Pre-UI and Post-UI measurement.
            // Damp toward [-0.15, 0.0] on mismatch while preserving exact [-0.50, +0.65] OLED ABL deltas.
            float delta = (rawDelta < -0.55)
                ? clamp((hadPrev > 0.5) ? max(prevDelta, -0.15) : -0.15, -0.15, 0.0)
                : clamp(rawDelta, -0.50, 0.65);
            UavHudAplState[int2(1, 0)] = avgApl;
            UavHudAplState[int2(2, 0)] = delta;
            UavHudAplState[int2(3, 0)] = 1.0;
        }
    }
}
#endif // STAGE_HUD_APL
