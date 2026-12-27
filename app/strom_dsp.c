/* SPDX-License-Identifier: MPL-2.0 */
/* STROM: the layers and the effects. See strom_dsp.h. */
#include "strom_dsp.h"
#include "fastmath.h"
#include "plat.h"

#define FS 44100.0f
#define BLK 256u
#define TICK 16u                         /* control rate */

ctl_t sd_ctl;
volatile uint8_t sd_limit = NVOX;
volatile uint8_t sd_meter[NLAY + 1], sd_beat;
volatile int8_t sd_scope[SCOPE_N];

static ctl_t R;                          /* this block's copy */
static float mac[MC_N];                  /* the macros, smoothed */

static inline float u7(uint32_t v) { return (float)v * (1.0f / 127.0f); }
static inline float sat(float x)         /* a soft clip, +-1 */
{
    float x2;
    x = fm_clampf(x, -3.0f, 3.0f);
    x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}
static inline uint32_t rnd(uint32_t *s) { uint32_t x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return *s = x; }
static inline float noise(uint32_t *s) { return (float)(int32_t)rnd(s) * (1.0f / 2147483648.0f); }
static inline float hz(float semis) { return 440.0f * fm_exp2f((semis - 69.0f) * (1.0f / 12.0f)); }
static inline float blep(float t, float dt)
{
    if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}
static inline float frac(float x) { return x - (float)(int32_t)x; }      /* x >= 0 */
/* sin(2 pi x), x >= 0: a parabola, refined (its error under 0.12 %) */
static inline float sn(float x)
{
    float y;
    x = 0.5f - (x - (float)(int32_t)x);
    y = 16.0f * x * (0.5f - fm_fabsf(x));
    return y * (0.775f + 0.225f * fm_fabsf(y));
}
static inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
float sd_morph_s(uint32_t m) { float u = u7(m); return 0.1f + u * u * 20.0f; }

/* ------------------------------------------------------------------------------------------ what all share --- */
static float beat, beatinc;              /* the beat, 0..32, and what a tick adds */
static float kset, kglide;               /* how fast settings (and, morphing, notes) get there, a tick */
static float tide_ph[2], tide_v[NLAY], tide_g;
static float bend, bend_d;               /* DIVE and RISE: semitones, and what a tick adds */
static uint32_t grng = 0x5A17C0DEu;
static float wob, wob_to, dip = 1.0f, dip_to = 1.0f;      /* UNREST */
static uint8_t sync_seen;

/* ------------------------------------------------------------------------------------------------ layers --- */
typedef struct { float ph[4], semis, vg, fb, f1[4], tab[32]; uint32_t rng; } vox_t;
typedef struct {
    vox_t v[NVOX];
    float s[LP_N];                       /* the settings, smoothed, 0..1 */
    float amp, last, xf, norm, push, lfo, lfo_ph, sh, drift, drift_to, slow, sf[2][2], dc[2][2];
    uint32_t drift_n, rng;
    uint8_t eng;
} lay_t;
static lay_t Y[NLAY];
static float lb[NLAY][2][BLK];

static const float LFO_LEN[8] = {32, 16, 8, 4, 2, 1, 0.5f, 0.25f};      /* beats a turn */
static const float FM_R[12] = {0.5f, 1, 1.007f, 1.5f, 2, 2.76f, 3, 3.51f, 4, 5.4f, 7, 9.01f};
static const float VOWEL[5][2] = {{290, 700}, {420, 980}, {680, 1180}, {470, 1750}, {300, 2250}};
static const float WL[NVOX] = {0.9f, 1.0f, 0.5f, 0.8f}, WR[NVOX] = {0.9f, 0.5f, 1.0f, 0.8f}, APART[NVOX] = {0.0f, 0.31f, -0.27f, 0.17f};

/* one voice of one engine, added to l and r: A and B its two knobs, g0 and dg its gain */
static void osc(vox_t *v, uint32_t eng, float inc, float A, float B, float slow, float gl, float gr, float *l, float *r, uint32_t n)
{
    uint32_t i;
    switch (eng) {
    default:
    case E_SUPER: {                      /* three saws spread left to right, a sine under them */
        float d = 0.0004f + 0.02f * A * A, i1 = inc * (1.0f + d), i2 = inc * (1.0f - d * 0.87f), i3 = inc * 0.5f;
        for (i = 0; i < n; i++) {
            float c, a, b, s;
            v->ph[0] += inc; if (v->ph[0] >= 1.0f) v->ph[0] -= 1.0f;
            v->ph[1] += i1; if (v->ph[1] >= 1.0f) v->ph[1] -= 1.0f;
            v->ph[2] += i2; if (v->ph[2] >= 1.0f) v->ph[2] -= 1.0f;
            v->ph[3] += i3; if (v->ph[3] >= 1.0f) v->ph[3] -= 1.0f;
            c = 2.0f * v->ph[0] - 1.0f - blep(v->ph[0], inc);
            a = 2.0f * v->ph[1] - 1.0f - blep(v->ph[1], i1);
            b = 2.0f * v->ph[2] - 1.0f - blep(v->ph[2], i2);
            s = 1.1f * B * fm_sin_turns(v->ph[3]);
            l[i] += (0.45f * c + 0.6f * a + 0.2f * b + s) * gl;
            r[i] += (0.45f * c + 0.2f * a + 0.6f * b + s) * gr;
        }
        break; }
    case E_PWM: {                        /* two pulses a hair apart, their widths moving */
        float mv = fm_sin_turns(slow * 5.0f), m2 = fm_sin_turns(slow * 7.0f + 0.3f), w = 0.5f - 0.43f * A;
        float w1 = fm_clampf(w + 0.38f * B * mv, 0.04f, 0.96f), w2 = fm_clampf(w + 0.38f * B * m2, 0.04f, 0.96f), i1 = inc * 1.0031f;
        for (i = 0; i < n; i++) {
            float t, a, b;
            v->ph[0] += inc; if (v->ph[0] >= 1.0f) v->ph[0] -= 1.0f;
            v->ph[1] += i1; if (v->ph[1] >= 1.0f) v->ph[1] -= 1.0f;
            v->ph[2] += (w1 - v->ph[2]) * 0.01f; v->ph[3] += (w2 - v->ph[3]) * 0.01f;
            t = v->ph[0] + v->ph[2]; if (t >= 1.0f) t -= 1.0f;
            a = 2.0f * (v->ph[0] - t) - blep(v->ph[0], inc) + blep(t, inc);
            t = v->ph[1] + v->ph[3]; if (t >= 1.0f) t -= 1.0f;
            b = 2.0f * (v->ph[1] - t) - blep(v->ph[1], i1) + blep(t, i1);
            a += 2.0f * v->ph[2] - 1.0f; b += 2.0f * v->ph[3] - 1.0f;      /* (no offset at any width) */
            l[i] += (0.65f * a + 0.25f * b) * gl;
            r[i] += (0.25f * a + 0.65f * b) * gr;
        }
        break; }
    case E_SYNC: {                       /* a saw reset by another, its pitch sweeping by itself */
        float q = 1.0f + 6.0f * A + 4.0f * B * (0.5f + 0.5f * fm_sin_turns(slow)), i2 = fm_minf(inc * q, 0.4f), x;
        for (i = 0; i < n; i++) {
            v->ph[0] += inc;
            v->ph[1] += i2; if (v->ph[1] >= 1.0f) v->ph[1] -= 1.0f;
            if (v->ph[0] >= 1.0f) { v->ph[0] -= 1.0f; v->ph[1] = frac(v->ph[0] * q); }
            x = 2.0f * v->ph[1] - 1.0f - blep(v->ph[1], i2);
            v->fb += (x - v->fb) * 0.6f;
            l[i] += v->fb * gl; r[i] += v->fb * gr;
        }
        break; }
    case E_FM: {                         /* two operators; left and right bent opposite ways */
        float a = A * 11.0f, q, ix = B * B * 1.3f, m;
        uint32_t j = (uint32_t)(a + 0.5f);
        q = FM_R[j > 11u ? 11u : j];
        for (i = 0; i < n; i++) {
            v->ph[0] += inc; if (v->ph[0] >= 1.0f) v->ph[0] -= 1.0f;
            v->ph[1] = frac(v->ph[1] + inc * q);
            v->fb = m = sn(v->ph[1] + v->fb * 0.14f * B + 1.0f);
            m *= ix;
            l[i] += 1.05f * sn(v->ph[0] + m + 4.0f) * gl;
            r[i] += 1.05f * sn(v->ph[0] - m + 4.0f) * gr;
        }
        break; }
    case E_RING: {                       /* a saw against a sine that is never quite in tune with it */
        float q = 0.25f * fm_exp2f(A * 5.0f), i1 = fm_minf(inc * q, 0.45f), x, y;
        for (i = 0; i < n; i++) {
            v->ph[0] += inc; if (v->ph[0] >= 1.0f) v->ph[0] -= 1.0f;
            v->ph[1] += i1; if (v->ph[1] >= 1.0f) v->ph[1] -= 1.0f;
            x = 2.0f * v->ph[0] - 1.0f - blep(v->ph[0], inc);
            y = x * 1.7f;
            l[i] += (x + (y * fm_sin_turns(v->ph[1]) - x) * B) * gl;
            r[i] += (x + (y * fm_sin_turns(v->ph[1] + 0.25f) - x) * B) * gr;
        }
        break; }
    case E_FOLD: {                       /* sines folded over themselves */
        float d = 0.14f + 1.25f * A * A, k = 0.25f * B + 4.0f, i1 = inc * 1.0023f, a, b;
        for (i = 0; i < n; i++) {
            v->ph[0] += inc; if (v->ph[0] >= 1.0f) v->ph[0] -= 1.0f;
            v->ph[1] += i1; if (v->ph[1] >= 1.0f) v->ph[1] -= 1.0f;
            a = sn(v->ph[0]); b = sn(v->ph[1]);
            l[i] += sn((a + 0.3f * b) * d + k) * gl;
            r[i] += sn((b + 0.3f * a) * d + k) * gr;
        }
        break; }
    case E_VOX: {                        /* a machine's throat: a saw through two formants, buzzing at half its pitch */
        float a = A * 3.99f, q = 0.13f, g1, g2, d1, d2, w, am = B * 0.9f;
        uint32_t j = (uint32_t)a;
        w = a - (float)j;
        g1 = fm_tanf(FM_PI * lerp(VOWEL[j][0], VOWEL[j + 1u][0], w) / FS);
        g2 = fm_tanf(FM_PI * lerp(VOWEL[j][1], VOWEL[j + 1u][1], w) / FS);
        d1 = 1.0f / (1.0f + g1 * (g1 + q)); d2 = 1.0f / (1.0f + g2 * (g2 + q));
        for (i = 0; i < n; i++) {
            float s, h, b1, b2;
            v->ph[0] += inc; if (v->ph[0] >= 1.0f) v->ph[0] -= 1.0f;
            v->ph[1] += inc * 0.5f; if (v->ph[1] >= 1.0f) v->ph[1] -= 1.0f;
            s = 2.0f * v->ph[0] - 1.0f - blep(v->ph[0], inc);
            s *= 1.0f - am * (0.5f + 0.5f * fm_sin_turns(v->ph[1]));
            h = (s - (q + g1) * v->f1[0] - v->f1[1]) * d1; b1 = g1 * h + v->f1[0]; v->f1[0] = b1 + g1 * h; v->f1[1] += 2.0f * g1 * b1;
            h = (s - (q + g2) * v->f1[2] - v->f1[3]) * d2; b2 = g2 * h + v->f1[2]; v->f1[2] = b2 + g2 * h; v->f1[3] += 2.0f * g2 * b2;
            l[i] += (0.3f * s + 0.75f * b1 + 0.45f * b2) * gl;
            r[i] += (0.3f * s + 0.45f * b1 + 0.75f * b2) * gr;
        }
        for (i = 0; i < 4u; i++) v->f1[i] = fm_flush(v->f1[i]);
        break; }
    case E_DATA: {                       /* a few random numbers read round and round at the pitch, and rewritten */
        uint32_t len = 4u + (uint32_t)(A * 27.99f), at, mut = (uint32_t)(B * B * 4294967000.0f);
        float x;
        for (i = 0; i < n; i++) {
            v->ph[0] += inc;
            if (v->ph[0] >= 1.0f) {
                v->ph[0] -= 1.0f;
                if (mut && rnd(&v->rng) < mut) v->tab[rnd(&v->rng) % len] = noise(&v->rng) > 0.0f ? 0.8f : -0.8f;
            }
            at = (uint32_t)(v->ph[0] * (float)len);
            x = v->tab[at & 31u];
            v->fb += (x - v->fb) * 0.7f;
            v->f1[0] += (v->fb - v->f1[0]) * 0.002f;     /* (its own offset off) */
            x = v->fb - v->f1[0];
            l[i] += x * gl; r[i] += x * gr;
        }
        break; }
    case E_COIL: {                       /* each cycle strikes a ringing coil; ARC makes the strikes uneven */
        float q = 1.5f + 22.0f * A * A, w, x;
        for (i = 0; i < n; i++) {
            v->ph[0] += inc;
            if (v->ph[0] >= 1.0f) {
                v->ph[0] -= 1.0f;
                x = noise(&v->rng);
                v->f1[0] = 1.0f - B * (x > 0.0f ? x : -x * 0.3f);
            }
            w = 1.0f - v->ph[0]; w *= w;
            x = fm_sin_turns(v->ph[0] * q) * w * v->f1[0] * 1.5f + 0.4f * fm_sin_turns(v->ph[0]);
            l[i] += x * gl;
            r[i] += (fm_sin_turns(v->ph[0] * q * 1.02f) * w * v->f1[0] * 1.5f + 0.4f * fm_sin_turns(v->ph[0])) * gr;
        }
        break; }
    }
}
static const float ENG_GAIN[NENG] = {0.62f, 0.62f, 0.8f, 0.8f, 0.8f, 0.8f, 0.8f, 0.8f, 0.9f};

static void layer(uint32_t li, uint32_t frames)
{
    lay_t *y = &Y[li];
    const layer_t *L = &R.s.L[li];
    const uint8_t *p = L->p;
    float swell = 0.02f * fm_exp2f(u7(p[LP_SWELL]) * 11.0f), up = (float)TICK / (FS * swell);
    float gs = u7(p[LP_GLIDE]), kn = fm_minf(1.0f - fm_expf(-(float)TICK * 3.0f / (FS * (0.003f + gs * gs * 8.0f))), kglide);
    float det = u7(R.s.glob[GL_DETUNE]) + mac[MC_WARP] * 1.3f, len = LFO_LEN[p[LP_LRATE] & 7u];
    static const float SURGE_LEN[NLAY] = {1.0f, 0.5f, 2.0f, 0.25f};
    uint32_t t, i, j, c, done;
    for (t = 0, done = 0; done < frames; t++, done += TICK) {
        uint32_t n = frames - done < TICK ? frames - done : TICK;
        float *ol = lb[li][0] + done, *or = lb[li][1] + done, xl[TICK], xr[TICK];
        float A, B, cut, lf, ph, semis, am = 1.0f, lv, da, av, g, k, den, tv = tide_v[li], b = beat + (float)t * beatinc, pan, pg[2], drv, pre, post, dep;
        for (i = 0; i < LP_N; i++) y->s[i] += (u7(p[i]) - y->s[i]) * kset;
        y->push += (u7(R.push[li]) - y->push) * 0.01f;
        y->amp = fm_clampf(y->amp + (L->on ? up : -up), 0.0f, 1.0f);
        /* another engine: out, over, in */
        if (y->eng != L->eng) {
            y->xf -= 0.03f;
            if (y->xf <= 0.0f || y->amp == 0.0f) {
                y->xf = 0.0f; y->eng = L->eng < NENG ? L->eng : 0;
                for (j = 0; j < NVOX; j++) {
                    vox_t *v = &y->v[j];
                    v->fb = v->f1[0] = v->f1[1] = v->f1[2] = v->f1[3] = 0.0f;
                    v->ph[1] = v->ph[2] = v->ph[3] = 0.25f;
                }
            }
        } else y->xf = fm_minf(y->xf + 0.03f, 1.0f);
        /* the slow things */
        y->slow = frac(y->slow + 0.07f * (float)TICK / FS);
        if (!y->drift_n--) { y->drift_n = 2000u + rnd(&y->rng) % 9000u; y->drift_to = noise(&y->rng); }
        y->drift += (y->drift_to - y->drift) * 0.0006f;
        ph = frac(b / len);
        if (ph < y->lfo_ph) y->sh = noise(&y->rng);
        y->lfo_ph = ph;
        switch (p[LP_LSHP]) {
        case 0: lf = -fm_sin_turns(ph + 0.25f); break;       /* (from the bottom) */
        case 1: lf = 1.0f - 2.0f * ph; break;
        case 2: lf = 2.0f * ph - 1.0f; break;
        case 3: lf = ph < 0.5f ? 1.0f : -1.0f; break;
        default: lf = y->sh; break;
        }
        y->lfo += (lf - y->lfo) * 0.14f;
        lf = y->lfo;
        dep = y->s[LP_LDEP];
        A = y->s[LP_A] + tv * u7(R.s.tide[TD_TIMBRE]) * 0.45f + y->drift * (y->s[LP_DRIFT] + mac[MC_WARP]) * 0.22f;
        B = y->s[LP_B];
        cut = y->s[LP_CUT] * 9.0f + y->push * 1.6f + mac[MC_VOLT] * 0.8f;
        semis = (y->s[LP_TUNE] * 127.0f - 64.0f) * (12.0f / 63.0f) + y->drift * (y->s[LP_DRIFT] * 0.35f + mac[MC_WARP] * 0.5f) + wob + bend + (float)t * bend_d;
        switch (p[LP_LDST]) {
        case 0: am = 1.0f - dep * (0.5f - 0.5f * lf); break;
        case 1: cut += lf * dep * 3.5f; break;
        case 2: semis += lf * dep * dep * 12.0f; break;
        case 3: A += lf * dep * 0.6f; break;
        default: B += lf * dep * 0.6f; break;
        }
        if (mac[MC_SURGE] > 0.001f) am *= 1.0f - mac[MC_SURGE] * 0.95f * fm_minf(frac(b / SURGE_LEN[li]) * 1.6f, 1.0f);
        A = fm_clampf(A, 0.0f, 1.0f); B = fm_clampf(B, 0.0f, 1.0f);
        lv = y->s[LP_LEVEL];
        lv = lv * lv * y->amp * y->amp * (3.0f - 2.0f * y->amp) * y->xf * am * dip * (1.0f + 0.5f * y->push);
        av = y->last; da = (lv - av) / (float)n; y->last = lv;
        y->norm += (1.0f / (0.55f + 0.45f * (float)L->nv) - y->norm) * 0.01f;
        if (lv < 1e-6f && av < 1e-6f) {                      /* silent: the notes wait where they are to be */
            for (i = 0; i < n; i++) ol[i] = or[i] = 0.0f;
            for (j = 0; j < NVOX; j++) { y->v[j].semis = L->note[j]; y->v[j].vg = j < L->nv ? 1.0f : 0.0f; }
            continue;
        }
        for (i = 0; i < n; i++) xl[i] = xr[i] = 0.0f;
        for (j = 0; j < NVOX; j++) {
            vox_t *v = &y->v[j];
            float vt = j < L->nv ? 1.0f : 0.0f;
            if (v->vg < 0.001f) { if (vt == 0.0f) { v->vg = 0.0f; continue; } v->semis = L->note[j]; }
            v->vg += (vt - v->vg) * 0.02f;
            v->semis += ((float)L->note[j] - v->semis) * kn;
            g = v->vg * y->norm * ENG_GAIN[y->eng];
            osc(v, y->eng, fm_minf(hz(v->semis + semis + APART[j] * det * det) / FS, 0.2f), A, B, frac(y->slow + 0.13f * (float)j), g * WL[j], g * WR[j], xl, xr, n);
        }
        /* its filter, drive, level and place */
        k = 2.0f - 1.88f * fm_minf(y->s[LP_RES] + mac[MC_VOLT] * 0.25f, 1.0f);
        g = fm_tanf(FM_PI * 28.0f * fm_exp2f(fm_clampf(cut, 0.0f, 9.2f)) / FS);
        den = 1.0f / (1.0f + g * (g + k));
        drv = fm_minf(y->s[LP_DRIVE] + mac[MC_VOLT] * 0.6f, 1.2f);
        pre = 1.0f + 11.0f * drv * drv; post = 0.95f / (1.0f + 1.4f * drv);
        pan = y->s[LP_PAN];
        pg[0] = fm_minf(2.0f - 2.0f * pan, 1.0f); pg[1] = fm_minf(2.0f * pan, 1.0f);
        for (c = 0; c < 2u; c++) {
            float *x = c ? xr : xl, *o = c ? or : ol, a = av, s1 = y->sf[c][0], s2 = y->sf[c][1], d0 = y->dc[c][0], d1 = y->dc[c][1];
            for (i = 0; i < n; i++) {
                float h = (x[i] - (k + g) * s1 - s2) * den, bp = g * h + s1, lo;
                s1 = sat((bp + g * h) * 0.4f) * 2.5f;
                lo = g * bp + s2; s2 = lo + g * bp;
                a += da;
                h = sat(lo * pre);
                d1 = h - d0 + 0.998f * d1; d0 = h;
                o[i] = d1 * post * a * pg[c];
            }
            y->sf[c][0] = fm_flush(s1); y->sf[c][1] = fm_flush(s2); y->dc[c][0] = d0; y->dc[c][1] = fm_flush(d1);
        }
    }
}

/* ----------------------------------------------------------------------------------------------- effects --- */
#define ECHO_N 32768u                    /* stereo frames at half rate: 1.48 s */
static int16_t echo[ECHO_N][2] PLAT_POOL;
#define RING_N 8192u                     /* the output's last 0.18 s, for STUTTER */
static int16_t ring[RING_N][2] PLAT_POOL;
#define RV_N 2816u                       /* eight lines at half rate */
static float rv[8][RV_N] PLAT_POOL;
static const uint16_t RV_LEN[8] = {1087, 1283, 1447, 1663, 1811, 2053, 2311, 2687};
#define AP_N 512u
static float ap[2][AP_N] PLAT_POOL;
static const uint16_t AP_LEN[2] = {173, 311};
static uint32_t ew, rw, ringw, st_at, st_k, st_n, half, apos[2];
static uint8_t stut;
static float elen = 8000.0f, elp[2], ein, rin, eo[2], ep[2], ro[2], rp[2], rlp[8], rmod;
static float fxs[FX_N], globs[GL_N], fs1[2], fs2[2], fcut = 9.2f, fmode, crh[2], crc, ringph, chopg = 1.0f, dark = 1.0f, sweep;
static float subph, subf = 40.0f, subg, humph, crk, thr, wash, ringg, gfr;
static float peak[NLAY + 1];
static uint32_t scope_n, scope_k;
static const float DTIME[8] = {0.125f, 0.25f, 0.333333f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f};     /* beats */

static inline int16_t to16(float x) { return (int16_t)(fm_clampf(x, -1.9f, 1.9f) * 17000.0f); }
#define FROM16 (1.0f / 17000.0f)

static void effects(float *lr, uint32_t frames)
{
    uint32_t pu = R.punch, i, l, c, t, done, j;
    float volt = mac[MC_VOLT], vast = mac[MC_VOID], etarget, spb = (float)TICK / beatinc;      /* frames a beat */
    float g8[8], rtime, lowest = 200.0f, any = 0.0f, tsp = tide_g * u7(R.s.tide[TD_SPACE]) * 0.4f;
    int frz = R.freeze;
    for (l = 0; l < NLAY; l++) {
        const layer_t *L = &R.s.L[l];
        if (Y[l].amp > 0.0f) {
            for (j = 0; j < L->nv && j < NVOX; j++) if ((float)L->note[j] < lowest) lowest = L->note[j];
            any = fm_maxf(any, Y[l].amp);
        }
    }
    if (lowest < 200.0f) { while (lowest > 40.0f) lowest -= 12.0f; subf += (hz(lowest - (lowest > 28.0f ? 12.0f : 0.0f) + bend) - subf) * 0.05f; }
    etarget = fm_minf(DTIME[R.s.fx[FX_TIME] & 7u] * spb * 0.5f, (float)(ECHO_N - 8u));
    if (fm_fabsf(etarget - elen) > 3000.0f) elen = etarget;
    rtime = 0.5f * fm_exp2f(fm_minf(u7(R.s.fx[FX_SIZE]) + vast * 0.6f, 1.05f) * 6.3f);
    for (l = 0; l < 8u; l++) g8[l] = frz ? 1.0f : fm_expf(-6.9078f * (float)RV_LEN[l] / (22050.0f * rtime));
    if (pu >> PU_STUTTER & 1u) {
        if (!stut) { stut = 1; st_at = ringw; st_k = 0; st_n = (uint32_t)fm_minf(spb * 0.25f, (float)(RING_N - 8u)); }
    } else stut = 0;

    for (t = 0, done = 0; done < frames; t++, done += TICK) {
        uint32_t n = frames - done < TICK ? frames - done : TICK;
        float fg, fk, fden, wl, wb, wh, pre, post, dmix, step, levels, crush, rate, fb, dl, vl, elpc, rlpc, b = beat + (float)t * beatinc, chop, m0, tdark, sub, stat, ff;
        for (i = 0; i < FX_N; i++) fxs[i] += (u7(R.s.fx[i]) - fxs[i]) * kset;
        for (i = 0; i < GL_N; i++) globs[i] += (u7(R.s.glob[i]) - globs[i]) * kset;
        elen += fm_clampf(etarget - elen, -3.0f, 3.0f);
        thr += ((pu >> PU_THROW & 1u ? 1.0f : 0.0f) - thr) * 0.02f;
        wash += ((pu >> PU_WASH & 1u ? 1.0f : 0.0f) - wash) * 0.01f;
        ringg += ((pu >> PU_RING & 1u ? 1.0f : 0.0f) - ringg) * 0.02f;
        gfr += ((frz ? 1.0f : 0.0f) - gfr) * 0.02f;
        tdark = pu >> PU_DARK & 1u ? 0.0f : 1.0f;
        chop = (pu >> PU_GATE & 1u) && frac(b * 4.0f) >= 0.5f ? 0.0f : 1.0f;
        crush = pu >> PU_CRUSH & 1u ? 0.8f : fm_minf(fxs[FX_CRUSH] + volt * 0.2f, 1.0f);
        rate = pu >> PU_CRUSH & 1u ? 0.6f : fxs[FX_RATE];
        dmix = pu >> PU_CRUSH & 1u ? 1.0f : fm_minf(fxs[FX_DIRT] + volt, 1.0f);
        pre = 1.0f + 9.0f * fm_minf(fxs[FX_DRIVE] * fxs[FX_DRIVE] + volt * 0.6f, 1.3f); post = 0.95f / (1.0f + 0.12f * pre);
        step = 1.0f + rate * rate * 30.0f;
        levels = fm_exp2f(15.0f - 12.5f * crush);
        fb = fm_minf(fxs[FX_FDBK] * 0.98f + vast * 0.3f + thr * 0.7f, 0.985f);
        dl = fm_minf(fxs[FX_ECHO] * fxs[FX_ECHO] * 1.1f + thr * 0.7f + vast * 0.2f, 1.2f);
        vl = fxs[FX_VERB] + vast * 0.6f + tsp + wash * 0.7f;
        vl = fm_clampf(vl, 0.0f, 1.2f); vl = fm_maxf(vl, gfr * 0.5f);
        elpc = 0.05f + 0.93f * fxs[FX_TONE] * fxs[FX_TONE];
        rlpc = 1.0f - 0.93f * fm_minf(fxs[FX_DAMP], 1.0f);
        if (frz) rlpc = 1.0f;
        rmod = frac(rmod + 0.31f * (float)TICK / FS);
        /* the filter over everything: K3 from low-pass through band-pass to high-pass */
        sweep = frac(sweep + 0.045f * (float)TICK / FS);
        ff = fxs[FX_CUT] * 9.2f + fm_sin_turns(sweep) * fxs[FX_SWEEP] * 3.0f + tide_g * u7(R.s.tide[TD_FILTER]) * 3.0f;
        m0 = fxs[FX_MODE];
        if (pu >> PU_LOPASS & 1u) { ff = 3.6f; m0 = 0.0f; }
        if (pu >> PU_HIPASS & 1u) { ff = 5.6f; m0 = 1.0f; }
        fcut += (fm_clampf(ff, 0.0f, 9.2f) - fcut) * 0.03f;
        fmode += (m0 - fmode) * 0.03f;
        wl = fm_clampf(1.0f - 2.0f * fmode, 0.0f, 1.0f); wh = fm_clampf(2.0f * fmode - 1.0f, 0.0f, 1.0f); wb = 1.0f - wl - wh;
        fk = 1.5f - 1.4f * fxs[FX_RESO];
        wb *= fk * 1.3f;
        fg = fm_tanf(FM_PI * 28.0f * fm_exp2f(fcut) / FS);
        fden = 1.0f / (1.0f + fg * (fg + fk));
        subg += (globs[GL_SUB] * globs[GL_SUB] * any * 0.75f - subg) * 0.01f;
        stat = globs[GL_STATIC] * globs[GL_STATIC];
        if (stat > 0.0f && (rnd(&grng) & 0xFFFFu) < (uint32_t)(stat * 900.0f)) crk = 1.0f;
        for (i = 0; i < n; i++) {
            uint32_t at = done + i;
            float m[2] = {0, 0}, w = 0.0f, x, y, q, wv[2];
            for (l = 0; l < NLAY; l++) {
                float a = lb[l][0][at], e = lb[l][1][at];
                q = fm_maxf(fm_fabsf(a), fm_fabsf(e));
                if (q > peak[l]) peak[l] = q;
                m[0] += a; m[1] += e;
                w += (a + e) * 0.5f * (Y[l].s[LP_SPACE] + thr * 0.4f + wash * 0.4f);
            }
            subph += subf / FS; if (subph >= 1.0f) subph -= 1.0f;
            sub = fm_sin_turns(subph) * subg;
            if (stat > 0.0f) {                               /* the floor: hiss, the mains, sparks */
                humph += 50.0f / FS; if (humph >= 1.0f) humph -= 1.0f;
                x = noise(&grng);
                x = stat * any * (0.05f * x + 0.05f * sat(4.0f * fm_sin_turns(humph)) + 0.5f * crk * x);
                crk *= 0.985f;
                m[0] += x; m[1] += x * 0.8f; w += x * 0.5f;
            }
            /* the dirt */
            crc += 1.0f;
            for (c = 0; c < 2u; c++) {
                x = sat(m[c] * pre) * post;
                if (crc >= step) crh[c] = fm_floorf(x * levels + 0.5f) / levels;
                m[c] = m[c] + (crh[c] - m[c]) * dmix + sub;
            }
            if (crc >= step) crc -= step;
            w = sat(w * (1.0f + 1.5f * fxs[FX_DRIVE])) * 0.9f;
            dark += (tdark - dark) * 0.0008f;
            w *= dark;
            /* the delay and the reverb at half rate, in turns */
            half ^= 1u;
            if (half) {
                float rd = (float)ew - (frz ? fm_floorf(elen) : elen), f0, e[2];
                uint32_t a0, a1;
                if (rd < 0.0f) rd += (float)ECHO_N;
                a0 = (uint32_t)rd; f0 = rd - (float)a0; a0 &= ECHO_N - 1u; a1 = (a0 + 1u) & (ECHO_N - 1u);
                for (c = 0; c < 2u; c++) {
                    e[c] = ((float)echo[a0][c] + ((float)echo[a1][c] - (float)echo[a0][c]) * f0) * FROM16;
                    ep[c] = eo[c];
                    if (frz) elp[c] = e[c]; else elp[c] += (e[c] - elp[c]) * elpc;
                    eo[c] = elp[c];
                }
                x = (ein + w) * 0.5f;
                if (frz) { echo[ew][0] = echo[a0][0]; echo[ew][1] = echo[a0][1]; }
                else { echo[ew][0] = to16(sat(x + eo[1] * fb)); echo[ew][1] = to16(sat(eo[0] * fb)); }
                ew = (ew + 1u) & (ECHO_N - 1u);
                rp[0] = ro[0]; rp[1] = ro[1];                /* (the reverb's next pair comes a frame later) */
            } else {
                float s = 0.0f, d[8];
                x = (rin + w) * 0.35f + (eo[0] + eo[1]) * 0.12f;
                if (frz) x = 0.0f;
                for (c = 0; c < 2u; c++) {
                    float z = ap[c][apos[c]];
                    y = x - 0.62f * z; ap[c][apos[c]] = y; x = z + 0.62f * y;
                    if (++apos[c] >= AP_LEN[c]) apos[c] = 0;
                }
                for (l = 0; l < 8u; l++) {
                    int32_t a = (int32_t)rw - (int32_t)RV_LEN[l];
                    if (a < 0) a += (int32_t)RV_N;
                    d[l] = rv[l][a];
                }
                if (!frz && fxs[FX_MOD] > 0.0f) {            /* two lines breathe */
                    for (l = 0; l < 2u; l++) {
                        float md = (1.0f + fm_sin_turns(rmod + 0.5f * (float)l)) * 9.0f * fxs[FX_MOD], z;
                        int32_t a = (int32_t)rw - (int32_t)RV_LEN[l * 5u] + (int32_t)md, a2;
                        z = md - (float)(int32_t)md;
                        if (a < 0) a += (int32_t)RV_N;
                        a2 = a + 1; if (a2 >= (int32_t)RV_N) a2 = 0;
                        d[l * 5u] = rv[l * 5u][a] + (rv[l * 5u][a2] - rv[l * 5u][a]) * z;
                    }
                }
                for (l = 0; l < 8u; l++) { rlp[l] += (d[l] - rlp[l]) * rlpc; d[l] = rlp[l] * g8[l]; s += d[l]; }
                s *= 0.25f;
                for (l = 0; l < 8u; l++) rv[l][rw] = fm_clampf(d[l] - s + (l & 1u ? -x : x), -3.0f, 3.0f);
                rw = rw + 1u >= RV_N ? 0u : rw + 1u;
                ro[0] = (d[0] - d[2] + d[4] - d[6]) * 0.62f; ro[1] = (d[1] - d[3] + d[5] - d[7]) * 0.62f;
            }
            ein = rin = w;
            for (c = 0; c < 2u; c++) {
                y = half ? 0.5f * (ep[c] + eo[c]) : eo[c];
                wv[c] = half ? rp[c] : 0.5f * (rp[c] + ro[c]);
                m[c] = m[c] * dark + y * dl + wv[c] * vl * 1.15f;
            }
            if (ringg > 0.001f) {
                ringph += 137.0f / FS; if (ringph >= 1.0f) ringph -= 1.0f;
                x = 1.0f + (1.5f * fm_sin_turns(ringph) - 1.0f) * ringg;
                m[0] *= x; m[1] *= x;
            }
            for (c = 0; c < 2u; c++) {
                float h = (m[c] - (fk + fg) * fs1[c] - fs2[c]) * fden, bp = fg * h + fs1[c], lo;
                fs1[c] = bp + fg * h;
                lo = fg * bp + fs2[c]; fs2[c] = lo + fg * bp;
                m[c] = lo * wl + bp * wb + h * wh;
            }
            if (stut == 2u) {
                uint32_t a = (st_at + st_k) & (RING_N - 1u);
                float e = (float)(st_k < 48u ? st_k : st_n - st_k < 48u ? st_n - st_k : 48u) * (1.0f / 48.0f);
                m[0] = (float)ring[a][0] * FROM16 * e; m[1] = (float)ring[a][1] * FROM16 * e;
                if (++st_k >= st_n) st_k = 0;
            } else {
                ring[ringw][0] = to16(m[0]); ring[ringw][1] = to16(m[1]);
                ringw = (ringw + 1u) & (RING_N - 1u);
                if (stut && ++st_k >= st_n) { stut = 2u; st_k = 0; }
            }
            chopg += (chop - chopg) * 0.015f;
            for (c = 0; c < 2u; c++) {
                x = sat(m[c] * chopg * 1.05f) * 0.95f;
                q = fm_fabsf(x);
                if (q > peak[NLAY]) peak[NLAY] = q;
                lr[2u * at + c] = x;
            }
            if (++scope_n >= 12u) {
                scope_n = 0;
                sd_scope[scope_k] = (int8_t)((lr[2u * at] + lr[2u * at + 1u]) * 63.0f);
                if (++scope_k >= SCOPE_N) scope_k = 0;
            }
        }
        for (c = 0; c < 2u; c++) { fs1[c] = fm_flush(fs1[c]); fs2[c] = fm_flush(fs2[c]); elp[c] = fm_flush(elp[c]); }
        for (l = 0; l < 8u; l++) rlp[l] = fm_flush(rlp[l]);
        crk = fm_flush(crk);
    }
}

/* ------------------------------------------------------------------------------------------------ render --- */
static uint32_t job_n;
static void half_job(uint32_t arg) { (void)arg; layer(2, job_n); layer(3, job_n); }      /* the second core */

void sd_render(float *lr, uint32_t n)
{
    const volatile uint8_t *s = (const volatile uint8_t *)&sd_ctl;
    uint8_t *d = (uint8_t *)&R;
    uint32_t i, was = (uint32_t)beat;
    float sp, w, un, to, blk;
    int on2;
    if (n > BLK) n = BLK;
    for (i = 0; i < sizeof R; i++) d[i] = s[i];
    for (i = 0; i < NLAY; i++) {
        if (R.s.L[i].nv > NVOX || !R.s.L[i].nv) R.s.L[i].nv = 1;
        if (R.s.L[i].nv > sd_limit) R.s.L[i].nv = sd_limit;
    }
    blk = (float)n / FS;
    beatinc = (float)TICK * (80.0f + (float)R.s.bpm) / (60.0f * FS);
    if (R.sync != sync_seen) { sync_seen = R.sync; beat = 0.0f; }
    if (R.morph) { kset = 1.0f - fm_expf(-(float)TICK * 4.0f / (FS * sd_morph_s(R.morph))); kglide = kset; }
    else { kset = 0.025f; kglide = 1.0f; }
    for (i = 0; i < MC_N; i++) mac[i] += (u7(R.macro[i]) - mac[i]) * 0.08f;
    /* TIDE: two slow waves that never quite meet, each layer at its own place in them */
    sp = u7(R.s.tide[TD_SPEED]);
    sp = 0.008f * fm_exp2f(sp * 7.5f) * (1.0f + 2.0f * mac[MC_WARP]);
    tide_ph[0] = frac(tide_ph[0] + sp * blk); tide_ph[1] = frac(tide_ph[1] + sp * 0.618f * blk);
    tide_g = 0.6f * fm_sin_turns(tide_ph[0]) + 0.4f * fm_sin_turns(tide_ph[1]);
    for (i = 0; i < NLAY; i++) tide_v[i] = 0.6f * fm_sin_turns(tide_ph[0] + 0.27f * (float)i) + 0.4f * fm_sin_turns(tide_ph[1] + 0.41f * (float)i);
    /* UNREST: the pitch wanders, the current drops */
    un = u7(R.s.glob[GL_UNREST]) + mac[MC_WARP] * 0.6f;
    if ((rnd(&grng) & 63u) == 0u) wob_to = noise(&grng);
    w = un * un * 0.8f * wob_to;
    wob += (w - wob) * 0.05f;
    if ((rnd(&grng) & 0xFFFu) < (uint32_t)(un * un * 60.0f)) dip_to = 0.15f;
    else if ((rnd(&grng) & 15u) == 0u) dip_to = 1.0f;
    dip += (dip_to - dip) * 0.35f;
    /* DIVE and RISE */
    to = R.punch >> PU_DIVE & 1u ? -24.0f : R.punch >> PU_RISE & 1u ? 12.0f : 0.0f;
    w = to == 0.0f ? (0.0f - bend) * 0.06f : fm_clampf(to - bend, -12.0f * blk, 8.0f * blk);
    if (to == 0.0f && fm_fabsf(bend) < 0.001f) { bend = 0.0f; w = 0.0f; }
    bend_d = w * (float)TICK / (float)n;
    job_n = n;
    on2 = plat_cpu2_on() && plat_cpu2_run(half_job, 0);
    layer(0, n);
    layer(1, n);
    if (!on2 || plat_cpu2_wait() != 0) half_job(0);
    effects(lr, n);
    bend += w;
    beat += beatinc * (float)n / (float)TICK;
    if (beat >= 32.0f) beat -= 32.0f;
    if ((uint32_t)beat != was) sd_beat++;
    for (i = 0; i <= NLAY; i++) {
        sd_meter[i] = (uint8_t)(fm_minf(peak[i] * (i < NLAY ? 1.4f : 1.0f), 1.0f) * 255.0f);
        peak[i] *= 0.88f;
    }
}

void sd_panic(void)
{
    for (uint32_t i = 0; i < NLAY; i++) { sd_ctl.s.L[i].on = 0; Y[i].amp = 0.0f; Y[i].last = 0.0f; }
}

void sd_init(void)
{
    uint32_t i, j, k;
    for (i = 0; i < NLAY; i++) {
        lay_t *y = &Y[i];
        y->rng = 0x9E3779B9u * (i + 1u);
        y->norm = 1.0f;
        y->eng = sd_ctl.s.L[i].eng;
        for (k = 0; k < LP_N; k++) y->s[k] = u7(sd_ctl.s.L[i].p[k]);
        for (j = 0; j < NVOX; j++) {
            vox_t *v = &y->v[j];
            v->rng = 0x2545F491u * (i * NVOX + j + 1u);
            v->semis = sd_ctl.s.L[i].note[j];
            for (k = 0; k < 4u; k++) v->ph[k] = (noise(&v->rng) + 1.0f) * 0.49f;
            for (k = 0; k < 32u; k++) v->tab[k] = noise(&v->rng) > 0.0f ? 0.8f : -0.8f;
        }
    }
    for (i = 0; i < FX_N; i++) fxs[i] = u7(sd_ctl.s.fx[i]);
    for (i = 0; i < GL_N; i++) globs[i] = u7(sd_ctl.s.glob[i]);
    beatinc = 0.0006f;
}
