/* SPDX-License-Identifier: MPL-2.0 */
/* The sound on its own: any settings, punches and macros thrown at it (every sample finite and within +-1), how loud each
 * engine and scene is, that a chord holds for good, that FREEZE holds, and that everything off ends in silence. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../strom_dsp.h"
#include "plat.h"

int plat_cpu2_on(void) { return 0; }
int plat_cpu2_run(void (*f)(uint32_t), uint32_t a) { (void)f; (void)a; return 0; }
int plat_cpu2_wait(void) { return 0; }

static float b[512];
static int bad;
static double run(double sec, double *pk, double *dc)            /* the level, dB, over sec seconds */
{
    double s = 0, d = 0; int n = (int)(sec * 44100 / 256), i, j;
    if (pk) *pk = 0;
    for (i = 0; i < n; i++) {
        sd_render(b, 256);
        for (j = 0; j < 512; j++) {
            if (!(fabsf(b[j]) <= 1.0f)) { bad++; return 99; }
            s += b[j] * b[j]; d += b[j]; if (pk && fabs(b[j]) > *pk) *pk = fabs(b[j]);
        }
    }
    if (dc) *dc = d / (n * 512.0);
    return 10 * log10(s / (n * 512.0) + 1e-14);
}
static int any(void) { return rand() % 3 ? rand() % 128 : rand() % 2 ? 127 : 0; }

int main(void)
{
    static const char *E[] = {"SUPER", "PWM", "SYNC", "FM", "RING", "FOLD", "VOX", "DATA", "COIL"};
    int r, i, k; double pk, dc, a, c;
    scene_t *s = &sd_ctl.s;
    sd_factory(0, s);
    sd_init();
    srand(7);
    for (r = 0; r < 4000; r++) {
        for (i = 0; i < NLAY; i++) {
            layer_t *L = &s->L[i];
            if (rand() % 3) continue;
            L->on = rand() % 4 != 0; L->eng = rand() % NENG; L->nv = 1 + rand() % 4;
            for (k = 0; k < NVOX; k++) L->note[k] = 12 + rand() % 97;
            for (k = 0; k < LP_N; k++) L->p[k] = any();
            if (rand() % 4) L->p[LP_SWELL] = rand() % 50;
            L->p[LP_LRATE] &= 7; L->p[LP_LSHP] %= 5; L->p[LP_LDST] %= 5;
            sd_ctl.push[i] = any();
        }
        if (rand() % 3 == 0) for (k = 0; k < FX_N; k++) s->fx[k] = any();
        s->fx[FX_TIME] &= 7;
        for (k = 0; k < GL_N; k++) if (rand() % 9 == 0) s->glob[k] = any();
        for (k = 0; k < TD_N; k++) if (rand() % 9 == 0) s->tide[k] = any();
        for (k = 0; k < MC_N; k++) sd_ctl.macro[k] = rand() % 4 ? 0 : any();
        if (rand() % 9 == 0) s->bpm = any();
        if (rand() % 6 == 0) sd_ctl.freeze ^= 1;
        if (rand() % 6 == 0) sd_ctl.sync++;
        sd_ctl.morph = rand() % 5 ? 0 : any();
        sd_ctl.punch = rand() % 3 ? 0 : rand() & 2047;
        sd_limit = 1 + rand() % 4;
        k = bad; run(0.12, 0, 0);
        if (bad != k && bad < 5) printf("round %d bad\n", r);
    }
    printf("stress: %d of 4000 rounds bad\n", bad);
    sd_limit = 4;
    /* each engine alone, an A1 held on a plain setting */
    for (k = 0; k < NENG; k++) {
        static const uint8_t P0[LP_N] = {60, 50, 90, 100, 64, 0, 10, 0, 64, 10, 20, 0, 3, 0, 0, 0};
        memset(&sd_ctl, 0, sizeof sd_ctl);
        for (i = 0; i < NLAY; i++) { s->L[i].nv = 1; s->L[i].note[0] = 33; memcpy(s->L[i].p, P0, LP_N); }
        s->L[0].eng = k; s->fx[FX_CUT] = 127;
        run(3, 0, 0); s->L[0].on = 1; run(0.5, 0, 0);
        a = run(2, &pk, &dc);
        printf("engine %-6s A1 %6.1f dB peak %6.1f dc %+.3f", E[k], a, 20 * log10(pk + 1e-9), dc);
        if (a < -40 || fabs(dc) > 0.02) { bad++; printf(" BAD"); }
        s->L[0].nv = 4; s->L[0].note[1] = 57; s->L[0].note[2] = 60; s->L[0].note[3] = 64; run(0.5, 0, 0);
        printf("   chord %6.1f dB\n", run(2, 0, 0));
    }
    for (k = 0; k < NSCENE; k++) {
        memset(&sd_ctl, 0, sizeof sd_ctl);
        sd_factory(k, s); sd_init();
        run(20, 0, 0);
        a = run(12, &pk, &dc); run(45, 0, 0); c = run(12, 0, 0);
        printf("scene %-9s %6.1f dB peak %5.1f dc %+.3f   a minute on %6.1f dB\n", s->name, a, 20 * log10(pk), dc, c);
        if (a < -30 || c < -30 || fabs(dc) > 0.02) { bad++; printf("  BAD\n"); }
    }
    sd_ctl.freeze = 1; run(0.3, 0, 0);
    for (i = 0; i < NLAY; i++) { s->L[i].on = 0; s->L[i].p[LP_SWELL] = 0; }
    run(2, 0, 0); a = run(3, 0, 0); run(60, 0, 0); c = run(3, 0, 0);
    printf("frozen %.1f dB, a minute later %.1f dB\n", a, c);
    if (a < -50 || fabs(a - c) > 3) { bad++; printf("  BAD\n"); }
    sd_ctl.freeze = 0; s->fx[FX_SIZE] = 40; s->fx[FX_FDBK] = 30; run(20, 0, 0);
    a = run(2, 0, 0); printf("all out: %.1f dB\n", a);
    if (a > -75) { bad++; printf("  BAD\n"); }
    printf("%d bad\n", bad);
    return bad != 0;
}
