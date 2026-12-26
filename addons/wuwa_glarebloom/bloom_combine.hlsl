#ifndef GLARE_BLEND
#define GLARE_BLEND 1.0
#endif

#ifndef CB_SHIFT
#define CB_SHIFT 1
#endif

cbuffer UE4BloomCombineCB : register(b0, space0)
{
    float4 cb0[74 + CB_SHIFT];
};

Texture2D<float4> t0 : register(t0, space0);
Texture2D<float4> t1 : register(t1, space0);
Texture2D<float4> t2 : register(t2, space0);
Texture2D<float4> t3 : register(t3, space0);

SamplerState s0 : register(s0, space0);
SamplerState s1 : register(s1, space0);
SamplerState s2 : register(s2, space0);
SamplerState s3 : register(s3, space0);

// Bit-exact IEEE-754 UE4 bloom mip sanitizer (immune to dxc -O3 fast-math):
// Maps both NaN and +/-Inf to 0.0 BEFORE multiplying by weights `w` (preventing Inf * 0.0 = NaN),
// and clamps finite FP16 values to [-16.0, 65504.0].
float SanitizeBloomMipScalar(float x)
{
    uint bits = asuint(x);
    float result = 0.0;
    if ((bits & 0x7F800000u) != 0x7F800000u)
        result = clamp(asfloat(bits), -16.0, 65504.0);
    return result;
}

float4 SanitizeBloomMip4(float4 c)
{
    return float4(
        SanitizeBloomMipScalar(c.r),
        SanitizeBloomMipScalar(c.g),
        SanitizeBloomMipScalar(c.b),
        SanitizeBloomMipScalar(c.a)
    );
}

float4 main(noperspective float4 inUV : TEXCOORD0) : SV_Target0
{
    float2 uv = inUV.xy;
    float2 uv0 = clamp(uv, cb0[51 + CB_SHIFT].xy, cb0[51 + CB_SHIFT].zw);
    float2 uv1 = clamp(uv, cb0[58 + CB_SHIFT].xy, cb0[58 + CB_SHIFT].zw);
    float2 uv2 = clamp(uv, cb0[65 + CB_SHIFT].xy, cb0[65 + CB_SHIFT].zw);
    float2 uv3 = clamp(uv, cb0[72 + CB_SHIFT].xy, cb0[72 + CB_SHIFT].zw);

    float4 c0 = SanitizeBloomMip4(t0.Sample(s0, uv0));
    float4 c1 = SanitizeBloomMip4(t1.Sample(s1, uv1));
    float4 c2 = SanitizeBloomMip4(t2.Sample(s2, uv2));
    float4 c3 = SanitizeBloomMip4(t3.Sample(s3, uv3));

    float4 origW = SanitizeBloomMip4(cb0[73 + CB_SHIFT]);
    float sumOrig = origW.x + origW.y + origW.z + origW.w;
    float4 w = origW;

    if (sumOrig > 0.0)
    {
        uint tw0, th0, tw1, th1, tw2, th2, tw3, th3;
        t0.GetDimensions(tw0, th0);
        t1.GetDimensions(tw1, th1);
        t2.GetDimensions(tw2, th2);
        t3.GetDimensions(tw3, th3);

        // Calibrated dual-lobe CIE 146:2002 (tight corneal peak + exact annular lenticular veiling skirt)
        // scaled by relative mip ratio for 100% resolution invariance across 1080p/1440p/4K.
        float4 widths = max(float4((float)tw0, (float)tw1, (float)tw2, (float)tw3), 1.0);
        float4 relScale = max(widths.xxxx / widths, 1.0);
        float4 bHi = 0.10 * relScale;
        float4 bLo = float4(0.0, bHi.x, bHi.y, bHi.z);
        bHi = max(bHi, bLo + 0.04);
        float4 activeMask = step(float4(1e-6, 1e-6, 1e-6, 1e-6), origW);

        const float inv2ScSq = 1.0 / (2.0 * 0.08 * 0.08);
        float4 cLobe = max(exp(-bLo * bLo * inv2ScSq) - exp(-bHi * bHi * inv2ScSq), 0.0) * activeMask;
        float sumC = cLobe.x + cLobe.y + cLobe.z + cLobe.w;
        float4 cNorm = (sumC > 1e-6) ? (cLobe / sumC) : float4(0.0, 0.0, 0.0, 0.0);

        const float tvSq = 0.18 * 0.18;
        float4 vLobe = max(rsqrt(bLo * bLo + tvSq) - rsqrt(bHi * bHi + tvSq), 0.0) * activeMask;
        float sumV = vLobe.x + vLobe.y + vLobe.z + vLobe.w;
        float4 vNorm = (sumV > 1e-6) ? (vLobe / sumV) : float4(0.0, 0.0, 0.0, 0.0);

        float4 g = (cNorm * 0.55 + vNorm * 0.45) * activeMask;
        float  sumG = g.x + g.y + g.z + g.w;
        float  normScale = (sumG > 1e-6) ? (sumOrig / sumG) : 0.0;
        float4 glareW = g * normScale;

        w = lerp(origW, glareW, (float)(GLARE_BLEND));
    }

    float4 combined = c0 * w.x + c1 * w.y + c2 * w.z + c3 * w.w;
    return clamp(combined, float4(-16.0, -16.0, -16.0, -16.0), float4(65504.0, 65504.0, 65504.0, 65504.0));
}
