// tools/rcas.hlsl - FidelityFX RCAS + optional motion-adaptive boost (CS 5.0).
// Precompiled offline by tools/compile_rcas.ps1 into src/features/gpu_dlss_rcas_cs.h.
Texture2D<float4> g_inColor  : register(t0);
Texture2D<float2> g_inMV     : register(t1);
RWTexture2D<float4> g_outColor : register(u0);

cbuffer RcasCB : register(b0)
{
    uint  g_outW;
    uint  g_outH;
    uint  g_mvW;
    uint  g_mvH;
    float g_sharpness;
    float g_motionBoost;
    float g_mvScaleX;
    float g_mvScaleY;
};

static const float kRcasLimit = 0.25f - (1.0f / 16.0f);

bool is_finite3(float3 v)
{
    return all(isfinite(v));
}

[numthreads(16, 16, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= g_outW || dtid.y >= g_outH)
        return;

    int2 p = int2(dtid.xy);
    int2 maxP = int2((int)g_outW - 1, (int)g_outH - 1);

    float4 cSample = g_inColor.Load(int3(p, 0));
    float3 c = cSample.rgb;
    float  alpha = cSample.a;

    float effSharp = saturate(g_sharpness);
    if (g_motionBoost > 0.0f && g_mvW > 0 && g_mvH > 0)
    {
        int2 mp = int2(
            min((dtid.x * g_mvW) / g_outW, g_mvW - 1),
            min((dtid.y * g_mvH) / g_outH, g_mvH - 1));
        float2 mv = g_inMV.Load(int3(mp, 0)) * float2(g_mvScaleX, g_mvScaleY);
        float mvLen = isfinite(mv.x) && isfinite(mv.y) ? length(mv) : 0.0f;
        effSharp = saturate(g_sharpness + g_motionBoost * saturate(mvLen));
    }

    if (effSharp <= 1e-4f || !is_finite3(c))
    {
        g_outColor[p] = float4(c, alpha);
        return;
    }

    float3 n = g_inColor.Load(int3(clamp(p + int2( 0, -1), int2(0, 0), maxP), 0)).rgb;
    float3 s = g_inColor.Load(int3(clamp(p + int2( 0,  1), int2(0, 0), maxP), 0)).rgb;
    float3 w = g_inColor.Load(int3(clamp(p + int2(-1,  0), int2(0, 0), maxP), 0)).rgb;
    float3 e = g_inColor.Load(int3(clamp(p + int2( 1,  0), int2(0, 0), maxP), 0)).rgb;

    if (!is_finite3(n) || !is_finite3(s) || !is_finite3(w) || !is_finite3(e))
    {
        g_outColor[p] = float4(c, alpha);
        return;
    }

    bool allNonNeg = (min(min(c.r, c.g), c.b) >= 0.0f) &&
                     (min(min(n.r, n.g), n.b) >= 0.0f) &&
                     (min(min(s.r, s.g), s.b) >= 0.0f) &&
                     (min(min(w.r, w.g), w.b) >= 0.0f) &&
                     (min(min(e.r, e.g), e.b) >= 0.0f);

    float bL = n.g * 0.5f + (n.r + n.b) * 0.25f;
    float dL = w.g * 0.5f + (w.r + w.b) * 0.25f;
    float eL = c.g * 0.5f + (c.r + c.b) * 0.25f;
    float fL = e.g * 0.5f + (e.r + e.b) * 0.25f;
    float hL = s.g * 0.5f + (s.r + s.b) * 0.25f;

    // Noise detection (matching FidelityFX RCAS)
    float nz = 0.25f * (bL + dL + fL + hL) - eL;
    float maxL = max(max(max(bL, dL), max(fL, hL)), eL);
    float minL = min(min(min(bL, dL), min(fL, hL)), eL);
    float rangeL = max(maxL - minL, 1e-6f);
    nz = saturate(abs(nz) / rangeL);
    nz = -0.5f * nz + 1.0f;

    // Min/max of 4-tap cross and center for lobe clamping
    float3 mn4 = min(min(n, s), min(w, e));
    float3 mx4 = max(max(n, s), max(w, e));
    float3 mn4C = min(mn4, c);
    float3 mx4C = max(mx4, c);

    // Peak limiters matching AMD FidelityFX RCAS
    float3 hitMin = mn4C / max(4.0f * mx4, 1e-5f);
    float3 hitMax = (1.0f - mx4C) / min(4.0f * mn4 - 4.0f, -1e-5f);
    // For HDR values > 1.0f, fall back to upper bound derived from mx4C instead of clamping to 1.0
    float3 peakMax = max(mx4C, 1.0f);
    hitMax = (peakMax - mx4C) / min(4.0f * mn4 - 4.0f * peakMax, -1e-5f);
    float3 lobeRGB = max(-hitMin, hitMax);
    float lobe = max(-kRcasLimit, min(max(max(lobeRGB.r, lobeRGB.g), lobeRGB.b), 0.0f));

    // Convert user sharpness [0..1] to RCAS attenuation (0=no sharpen, 1=max sharpen)
    float stops = (1.0f - effSharp) * 2.0f;
    float con = exp2(-stops);
    float wgt = lobe * con * nz;

    float rcp = 1.0f / (4.0f * wgt + 1.0f);
    float3 outRgb = (wgt * (n + s + w + e) + c) * rcp;
    if (!is_finite3(outRgb))
        outRgb = c;
    else if (allNonNeg)
        outRgb = max(outRgb, 0.0f);

    g_outColor[p] = float4(outRgb, alpha);
}
