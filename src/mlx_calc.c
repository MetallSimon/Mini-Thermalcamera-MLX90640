#include "mlx_calc.h"

extern void (*g_idle_hook)(void);   /* keeps USB serviced during the long calculation */

/* own float helpers - avoids linking libm */
typedef union { float f; uint32_t u; } fu_t;
static float p2(int e) { fu_t v; v.u = (uint32_t)(e + 127) << 23; return v.f; }     /* 2^e, -126..127 */
static float fsqrt(float x)                                /* x * 1/sqrt(x), Newton on rsqrt: no divisions */
{
    if (x <= 0) return 0;
    fu_t v = { x };
    v.u = 0x5F3759DFu - (v.u >> 1);
    float y = v.f, h = 0.5f * x;
    y *= 1.5f - h * y * y; y *= 1.5f - h * y * y; y *= 1.5f - h * y * y;
    return x * y;
}
static float fabs_(float x) { return x < 0 ? -x : x; }
static float pow4(float x) { x *= x; return x * x; }

static int sx(int v, int bits) { return v >= (1 << (bits - 1)) ? v - (1 << bits) : v; }
#define SCALEALPHA 0.000001f

static int nib(const uint16_t *ee, int base, int i) { return sx((ee[base + i / 4] >> (4 * (i % 4))) & 0xF, 4); }

static float alpha_raw(const uint16_t *ee, const mlx_params_t *p, int px)
{
    int accRem = ee[32] & 0xF, accColS = (ee[32] >> 4) & 0xF, accRowS = (ee[32] >> 8) & 0xF;
    int alphaScale = ((ee[32] >> 12) & 0xF) + 30;
    int i = px / 32, j = px % 32;
    float t = (float)(sx((ee[64 + px] & 0x3F0) >> 4, 6) * (1 << accRem));
    t = (float)ee[33] + (float)(nib(ee, 34, i) * (1 << accRowS)) + (float)(nib(ee, 40, j) * (1 << accColS)) + t;
    t = t / p2(alphaScale);
    t -= p->tgc * (p->cpAlpha[0] + p->cpAlpha[1]) / 2;
    return SCALEALPHA / t;
}

static float kta_raw(const uint16_t *ee, int px)
{
    int split = 2 * ((px / 32) % 2) + (px % 2);
    int rc[4] = { sx(ee[54] >> 8, 8), sx(ee[55] >> 8, 8), sx(ee[54] & 0xFF, 8), sx(ee[55] & 0xFF, 8) };
    int s1 = ((ee[56] >> 4) & 0xF) + 8, s2 = ee[56] & 0xF;
    int k = sx((ee[64 + px] & 0xE) >> 1, 3) * (1 << s2);
    return (float)(rc[split] + k) / p2(s1);
}

static float kv_raw(const uint16_t *ee, int px)
{
    int split = 2 * ((px / 32) % 2) + (px % 2);
    int t[4] = { sx(ee[52] >> 12, 4), sx((ee[52] >> 4) & 0xF, 4), sx((ee[52] >> 8) & 0xF, 4), sx(ee[52] & 0xF, 4) };
    return (float)t[split] / p2((ee[56] >> 8) & 0xF);
}

void mlx_extract(const uint16_t *ee, mlx_params_t *p)
{
    p->kVdd = (int16_t)(sx(ee[51] >> 8, 8) * 32);
    p->vdd25 = (int16_t)((((ee[51] & 0xFF) - 256) << 5) - 8192);
    p->KvPTAT = (float)sx(ee[50] >> 10, 6) / 4096.0f;
    p->KtPTAT = (float)sx(ee[50] & 0x3FF, 10) / 8.0f;
    p->vPTAT25 = ee[49];
    p->alphaPTAT = (float)(ee[16] & 0xF000) / 16384.0f + 8.0f;
    p->gainEE = (int16_t)ee[48];
    p->tgc = (float)sx(ee[60] & 0xFF, 8) / 32.0f;
    p->resolutionEE = (ee[56] >> 12) & 3;
    p->KsTa = (float)sx(ee[60] >> 8, 8) / 8192.0f;

    int step = ((ee[63] >> 12) & 3) * 10;
    p->ct[0] = -40; p->ct[1] = 0;
    p->ct[2] = (int16_t)(((ee[63] >> 4) & 0xF) * step);
    p->ct[3] = (int16_t)(p->ct[2] + ((ee[63] >> 8) & 0xF) * step);
    p->ct[4] = 400;
    float sc = p2((ee[63] & 0xF) + 8);
    p->ksTo[0] = sx(ee[61] & 0xFF, 8) / sc; p->ksTo[1] = sx(ee[61] >> 8, 8) / sc;
    p->ksTo[2] = sx(ee[62] & 0xFF, 8) / sc; p->ksTo[3] = sx(ee[62] >> 8, 8) / sc;
    p->ksTo[4] = -0.0002f;

    /* compensation pixel */
    int aS = ((ee[32] >> 12) & 0xF) + 27;
    p->cpOffset[0] = (int16_t)sx(ee[58] & 0x3FF, 10);
    p->cpOffset[1] = (int16_t)(sx(ee[58] >> 10, 6) + p->cpOffset[0]);
    p->cpAlpha[0] = (float)sx(ee[57] & 0x3FF, 10) / p2(aS);
    p->cpAlpha[1] = (1.0f + (float)sx(ee[57] >> 10, 6) / 128.0f) * p->cpAlpha[0];
    p->cpKta = (float)sx(ee[59] & 0xFF, 8) / p2(((ee[56] >> 4) & 0xF) + 8);
    p->cpKv = (float)sx(ee[59] >> 8, 8) / p2((ee[56] >> 8) & 0xF);

    /* alpha: two passes (find max for the integer scale, then store) to avoid a 3 KB float buffer */
    float amax = 0;
    for (int i = 0; i < 768; i++) { float a = alpha_raw(ee, p, i); if (a > amax) amax = a; }
    int s = 0; while (amax < 32767.4f) { amax *= 2; s++; }
    p->alphaScale = (uint8_t)s;
    for (int i = 0; i < 768; i++) p->alpha[i] = (uint16_t)(alpha_raw(ee, p, i) * p2(s) + 0.5f);

    /* offsets */
    int occRem = ee[16] & 0xF, occColS = (ee[16] >> 4) & 0xF, occRowS = (ee[16] >> 8) & 0xF;
    for (int i = 0; i < 768; i++) {
        int o = sx(ee[64 + i] >> 10, 6) * (1 << occRem);
        p->offset[i] = (int16_t)((int16_t)ee[17] + nib(ee, 18, i / 32) * (1 << occRowS) + nib(ee, 24, i % 32) * (1 << occColS) + o);
    }

    /* kta / kv, stored as int8 with a common scale */
    float m = 0;
    for (int i = 0; i < 768; i++) { float k = fabs_(kta_raw(ee, i)); if (k > m) m = k; }
    s = 0; while (m < 63.4f) { m *= 2; s++; }
    p->ktaScale = (uint8_t)s;
    for (int i = 0; i < 768; i++) { float k = kta_raw(ee, i) * p2(s); p->kta[i] = (int8_t)(k < 0 ? k - 0.5f : k + 0.5f); }
    m = 0;
    for (int i = 0; i < 768; i++) { float k = fabs_(kv_raw(ee, i)); if (k > m) m = k; }
    s = 0; while (m < 63.4f) { m *= 2; s++; }
    p->kvScale = (uint8_t)s;
    for (int i = 0; i < 768; i++) { float k = kv_raw(ee, i) * p2(s); p->kv[i] = (int8_t)(k < 0 ? k - 0.5f : k + 0.5f); }

    p->calibrationModeEE = (uint8_t)(((ee[10] & 0x800) >> 4) ^ 0x80);
    p->ilChessC[0] = (float)sx(ee[53] & 0x3F, 6) / 16.0f;
    p->ilChessC[1] = (float)sx((ee[53] & 0x7C0) >> 6, 5) / 2.0f;
    p->ilChessC[2] = (float)sx((ee[53] & 0xF800) >> 11, 5) / 8.0f;
}

float mlx_calc(const uint16_t *f, const mlx_params_t *p, float emis, int16_t *out, float *vdd_out)
{
    int resRAM = (f[832] & 0x0C00) >> 10;
    float rc = p2(p->resolutionEE) / p2(resRAM);
    float vdd = (rc * (int16_t)f[810] - p->vdd25) / p->kVdd + 3.3f;
    float ptat = (int16_t)f[800], art = (int16_t)f[768];
    art = (ptat / (ptat * p->alphaPTAT + art)) * 262144.0f;
    float ta = (art / (1 + p->KvPTAT * (vdd - 3.3f)) - p->vPTAT25) / p->KtPTAT + 25;
    if (vdd_out) *vdd_out = vdd;

    float tr = ta - 8;                                  /* reflected temperature, open-air estimate */
    float ta4 = pow4(ta + 273.15f), tr4 = pow4(tr + 273.15f);
    float taTr = tr4 - (tr4 - ta4) / emis;
    const float *ks = p->ksTo;
    float acr[4];
    acr[0] = 1 / (1 + ks[0] * 40); acr[1] = 1;
    acr[2] = 1 + ks[1] * p->ct[2];
    acr[3] = acr[2] * (1 + ks[2] * (p->ct[3] - p->ct[2]));

    float gain = (float)p->gainEE / (int16_t)f[778];
    int mode = (f[832] & 0x1000) >> 5;
    int sp = f[833];
    float k = (1 + p->cpKta * (ta - 25)) * (1 + p->cpKv * (vdd - 3.3f));
    float cp[2] = { (int16_t)f[776] * gain - p->cpOffset[0] * k, (int16_t)f[808] * gain };
    if (mode == p->calibrationModeEE) cp[1] -= p->cpOffset[1] * k;
    else cp[1] -= (p->cpOffset[1] + p->ilChessC[0]) * k;

    float ktaS = p2(p->ktaScale), kvS = p2(p->kvScale), alS = p2(p->alphaScale);
    float dTa = ta - 25, dV = vdd - 3.3f, ksTa = 1 + p->KsTa * dTa;
    for (int px = 0; px < 768; px++) {
        if (g_idle_hook && !(px & 3)) g_idle_hook();
        int il = (px / 32) % 2, chess = il ^ (px % 2);
        int pat = mode == 0 ? il : chess;
        if (pat != sp) continue;
        int conv = ((px + 2) / 4 - (px + 3) / 4 + (px + 1) / 4 - px / 4) * (1 - 2 * il);
        float ir = (int16_t)f[px] * gain;
        ir -= p->offset[px] * (1 + p->kta[px] / ktaS * dTa) * (1 + p->kv[px] / kvS * dV);
        if (mode != p->calibrationModeEE) ir += p->ilChessC[2] * (2 * il - 1) - p->ilChessC[1] * conv;
        ir -= p->tgc * cp[sp];
        ir /= emis;
        float a = SCALEALPHA * alS / p->alpha[px] * ksTa;
        float Sx = a * a * a * (ir + a * taTr);
        Sx = Sx > 0 ? fsqrt(fsqrt(Sx)) * ks[1] : 0;
        float To = fsqrt(fsqrt(ir / (a * (1 - ks[1] * 273.15f) + Sx) + taTr)) - 273.15f;
        int r = To < p->ct[1] ? 0 : To < p->ct[2] ? 1 : To < p->ct[3] ? 2 : 3;
        To = fsqrt(fsqrt(ir / (a * acr[r] * (1 + ks[r] * (To - p->ct[r]))) + taTr)) - 273.15f;
        float v = To * 100.0f;
        out[px] = (int16_t)(v > 32000 ? 32000 : v < -32000 ? -32000 : v);
    }
    return ta;
}
