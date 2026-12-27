/* SPDX-License-Identifier: MPL-2.0 */
/* STROM's sound: four layers, each a held chord of up to four notes on one of nine electronic engines, into one chain
 * (dirt, delay, reverb, filter) with eleven punch effects and four macros. No sequencer: what moves is each layer's
 * PULSE (a throb locked to one tempo), its DRIFT, and the TIDE through everything.
 *
 * The UI writes the bytes of sd_ctl whenever it likes; the render copies them at each block's start and glides to them.
 * Single-precision float only, no 64-bit multiplies (felucca-bsp docs/CPU.md). */
#pragma once
#include <stdint.h>

#define NLAY 4
#define NVOX 4
#define NSCENE 32

enum { E_SUPER, E_PWM, E_SYNC, E_FM, E_RING, E_FOLD, E_VOX, E_DATA, E_COIL, NENG };

/* a layer's settings, 0..127 unless noted; four to a page */
enum { LP_A, LP_B, LP_CUT, LP_LEVEL,            /* LAYER */
       LP_TUNE, LP_GLIDE, LP_SWELL, LP_DRIFT,   /* SHAPE: +-12 semitones round 64; 3 ms..8 s; 20 ms..41 s */
       LP_PAN, LP_RES, LP_DRIVE, LP_SPACE,      /* OUT: SPACE is what it sends to the delay and the reverb */
       LP_LRATE, LP_LDEP, LP_LSHP, LP_LDST,     /* PULSE: rate 0..7, depth, shape 0..4, target 0..4 */
       LP_N };
enum { FX_DRIVE, FX_CRUSH, FX_RATE, FX_DIRT, FX_CUT, FX_RESO, FX_MODE, FX_SWEEP,
       FX_TIME, FX_FDBK, FX_TONE, FX_ECHO, FX_SIZE, FX_DAMP, FX_MOD, FX_VERB, FX_N };   /* TIME 0..7, tempo-locked */
enum { GL_DETUNE, GL_SUB, GL_STATIC, GL_UNREST, GL_N };
enum { TD_SPEED, TD_TIMBRE, TD_FILTER, TD_SPACE, TD_N };
enum { MC_VOLT, MC_VOID, MC_WARP, MC_SURGE, MC_N };
enum { PU_STUTTER, PU_GATE, PU_CRUSH, PU_RING, PU_HIPASS, PU_LOPASS, PU_THROW, PU_WASH, PU_DIVE, PU_RISE, PU_DARK, PU_N };

typedef struct {
    uint8_t on, eng, nv, note[NVOX], p[LP_N];
} layer_t;
typedef struct {                                /* bytes only: saved as it is */
    layer_t L[NLAY];
    uint8_t fx[FX_N], glob[GL_N], tide[TD_N];
    uint8_t bpm;                                /* 80 + this */
    char name[9];
} scene_t;

typedef struct {
    scene_t s;
    uint8_t macro[MC_N], push[NLAY];            /* push: a held key's pressure */
    uint8_t freeze, morph;                      /* morph: while a scene glides in, over 0.1 + (morph/127)^2 x 20 s */
    uint8_t sync;                               /* changed: the pulses start again together */
    uint16_t punch;
} ctl_t;
extern ctl_t sd_ctl;
extern volatile uint8_t sd_limit;          /* voices a layer may sound, 1..4: fewer when the CPU is full */

#define SCOPE_N 120
extern volatile uint8_t sd_meter[NLAY + 1];     /* 0..255: the layers, the output */
extern volatile int8_t sd_scope[SCOPE_N];
extern volatile uint8_t sd_beat;                /* counts the beats */

float sd_morph_s(uint32_t morph);
void sd_init(void);
void sd_panic(void);
void sd_render(float *lr, uint32_t n);          /* n <= 256 stereo frames */

void sd_factory(uint32_t i, scene_t *s);        /* scenes.c */
