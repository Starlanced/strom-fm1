/* SPDX-License-Identifier: MPL-2.0
 * Portions Copyright (C) 2026 Charles Vestal (fm1-base's template: the text helpers, app_say) */
/* STROM: the controls, the pages, the scenes' saving and the screen. The sound is in strom_dsp.c. Part of the unity
 * build, after the platform: gfx.c and announce.c are in scope. */
#include "strom_dsp.h"

#define K_BG RGB(4, 5, 18)
#define K_PANEL RGB(24, 27, 58)
#define K_LINE RGB(58, 64, 116)
#define K_ASH RGB(140, 148, 196)
#define K_BONE RGB(236, 242, 255)
#define K_ALERT RGB(255, 60, 60)
#define K_GOLD RGB(255, 214, 96)
static const uint16_t INK[NLAY] = {RGB(80, 210, 255), RGB(255, 96, 170), RGB(180, 255, 90), RGB(255, 160, 60)};

#define C (&sd_ctl)                      /* the UI writes it, the render copies it a block at a time */

/* -------------------------------------------------------------------------------------------- the store --- */
/* One sector, a record a save, one after another: a scene and the settings beside it. A scene's last good record is the
 * one that counts, so a record cut short costs only that save. When the sector is full (33 records) it is erased and each
 * saved scene written once (power lost in that instant loses the scenes). STROM's first version kept sixteen scenes in
 * one record: that is still read, and goes over to this at the first save. */
#define ST_AT 0xFE000u
#define ST_SEC 4096u
#define ST_REC 124u
#define ST_NREC (ST_SEC / ST_REC)
#define ST_GOOD 0xA5u                    /* a record's first byte, written last */
#define V1_SLOT 2048u
#define V1_MARK 0x4D525453u              /* "STRM" */
#define V1_NSCENE 16u
typedef struct { uint8_t cur, oct, morph; scene_t sc[NSCENE]; } body_t;
typedef char st_fits[ST_NREC > NSCENE && NSCENE <= 32 && ST_AT >= PLAT_XDATA2_LO && ST_AT + ST_SEC <= PLAT_XDATA2_HI ? 1 : -1];
static struct { body_t b; } st;
static uint32_t st_kept;                 /* the scenes that have been saved, a bit each */
static uint8_t st_stale;                 /* the sector holds something else: begin it again */

static uint32_t crc32_of(const void *p, uint32_t n)
{
    const uint8_t *b = p;
    uint32_t c = ~0u, k;
    while (n--) for (c ^= *b++, k = 0; k < 8u; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1u)));
    return ~c;
}
static int scene_ok(const scene_t *s)
{
    uint32_t l, k;
    for (l = 0; l < NLAY; l++) {
        const layer_t *L = &s->L[l];
        if (L->on > 1u || L->eng >= NENG || !L->nv || L->nv > NVOX || L->p[LP_LRATE] > 7u || L->p[LP_LSHP] > 4u || L->p[LP_LDST] > 4u) return 0;
        for (k = 0; k < NVOX; k++) if (L->note[k] > 127u) return 0;
        for (k = 0; k < LP_N; k++) if (L->p[k] > 127u) return 0;
    }
    for (k = 0; k < FX_N; k++) if (s->fx[k] > 127u) return 0;
    for (k = 0; k < 4u; k++) if (s->glob[k] > 127u || s->tide[k] > 127u) return 0;
    return s->fx[FX_TIME] < 8u && s->bpm < 128u && s->name[sizeof s->name - 1u] == 0;
}

/* a scene in its record: [0] ST_GOOD, scene, octave, morph, sum (2), then the layers (on, voices, engine in one byte;
 * notes; settings), effects, GLOBAL, TIDE, tempo, name */
#define ST_USED (6u + NLAY * (1u + NVOX + LP_N) + FX_N + GL_N + TD_N + 1u + 8u)
typedef char st_rec_fits[ST_USED <= ST_REC ? 1 : -1];
static void rec_pack(uint8_t *r, uint32_t i)
{
    const scene_t *s = &st.b.sc[i];
    uint8_t *d = r + 6;
    uint32_t l, c;
    memset(r, 0xFF, ST_REC);
    r[0] = ST_GOOD; r[1] = (uint8_t)i; r[2] = st.b.oct; r[3] = st.b.morph; r[4] = r[5] = 0;
    for (l = 0; l < NLAY; l++) {
        const layer_t *L = &s->L[l];
        *d++ = (uint8_t)(L->on | (L->nv - 1u) << 1 | L->eng << 3);
        memcpy(d, L->note, NVOX); d += NVOX;
        memcpy(d, L->p, LP_N); d += LP_N;
    }
    memcpy(d, s->fx, FX_N); d += FX_N;
    memcpy(d, s->glob, GL_N); d += GL_N;
    memcpy(d, s->tide, TD_N); d += TD_N;
    *d++ = s->bpm;
    memcpy(d, s->name, 8);
    c = crc32_of(r + 1, ST_REC - 1u);
    r[4] = (uint8_t)c; r[5] = (uint8_t)(c >> 8);
}
static int rec_unpack(const uint8_t *f, scene_t *s)          /* the scene's number, or -1 */
{
    uint8_t r[ST_REC];
    const uint8_t *d = r + 6;
    uint32_t l, c;
    memcpy(r, f, ST_REC);
    if (r[0] != ST_GOOD || r[1] >= NSCENE) return -1;
    r[4] = r[5] = 0;
    c = crc32_of(r + 1, ST_REC - 1u);
    if (f[4] != (uint8_t)c || f[5] != (uint8_t)(c >> 8)) return -1;
    memset(s, 0, sizeof *s);
    for (l = 0; l < NLAY; l++) {
        layer_t *L = &s->L[l];
        L->on = *d & 1u; L->nv = (uint8_t)((*d >> 1 & 3u) + 1u); L->eng = *d >> 3; d++;
        memcpy(L->note, d, NVOX); d += NVOX;
        memcpy(L->p, d, LP_N); d += LP_N;
    }
    memcpy(s->fx, d, FX_N); d += FX_N;
    memcpy(s->glob, d, GL_N); d += GL_N;
    memcpy(s->tide, d, TD_N); d += TD_N;
    s->bpm = *d++;
    memcpy(s->name, d, 8);
    return scene_ok(s) ? r[1] : -1;
}
static uint32_t st_next(void)            /* the first record after everything written */
{
    const uint8_t *f = plat_data(ST_AT);
    uint32_t n = ST_NREC * ST_REC;
    if (!f) return ST_NREC;
    while (n && f[n - 1u] == 0xFFu) n--;
    return (n + ST_REC - 1u) / ST_REC;
}
static int rec_write(uint32_t at, uint32_t i)
{
    uint8_t r[ST_REC];
    const uint8_t *f = plat_data(ST_AT + at * ST_REC);
    rec_pack(r, i);
    if (!f || plat_data_write(ST_AT + at * ST_REC + 1u, r + 1, ST_REC - 1u) || plat_data_write(ST_AT + at * ST_REC, r, 1u)) return -1;
    return memcmp(f, r, ST_REC) ? -1 : 0;
}
static int store_write(uint32_t i)       /* scene i, as it is in st */
{
    uint32_t at = st_next(), k;
    st_kept |= 1u << i;
    if (st_stale || at >= ST_NREC) {
        if (plat_data_erase(ST_AT)) return -1;
        for (at = 0, k = 0; k < NSCENE; k++) if (k != i && (st_kept >> k & 1u) && rec_write(at++, k)) return -1;
        st_stale = 0;
    }
    return rec_write(at, i);
}
static int v1_load(void)                 /* the first version's sixteen; 1: there were some */
{
    uint32_t a, seq = 0, i, h[3], n = 4u + V1_NSCENE * sizeof(scene_t);
    const uint8_t *f, *g = 0;
    static scene_t t;
    for (a = 0; a < 2u; a++) {
        f = plat_data(ST_AT + a * V1_SLOT);
        if (!f) return 0;
        memcpy(h, f, sizeof h);
        if (h[0] != V1_MARK || h[2] != crc32_of(f + 12, n) || f[12] != 1u) continue;
        if (!g || (int32_t)(h[1] - seq) > 0) { g = f + 12; seq = h[1]; }
    }
    if (!g) return 0;
    for (i = 0; i < V1_NSCENE; i++) {
        memcpy(&t, g + 4 + i * sizeof t, sizeof t);
        if (scene_ok(&t) && memcmp(&t, &st.b.sc[i], sizeof t)) { st.b.sc[i] = t; st_kept |= 1u << i; }
    }
    if (g[1] < V1_NSCENE) st.b.cur = g[1];
    if (g[2] < 6u) st.b.oct = g[2];
    if (g[3] < 128u) st.b.morph = g[3];
    return 1;
}
static void store_load(void)             /* over the factory's scenes */
{
    const uint8_t *f = plat_data(ST_AT);
    static scene_t t;
    uint32_t i, any = 0;
    for (i = 0; f && i < ST_NREC; i++) {
        const uint8_t *r = f + i * ST_REC;
        int n = rec_unpack(r, &t);
        if (n < 0) continue;
        st.b.sc[n] = t; st.b.cur = (uint8_t)n; st_kept |= 1u << n; any = 1;
        if (r[2] < 6u) st.b.oct = r[2];
        if (r[3] < 128u) st.b.morph = r[3];
    }
    if (any) return;
    (void)v1_load();
    st_stale = st_next() > 0u;
}

/* -------------------------------------------------------------------------------------------- the sound --- */
static float out_f[2 * APP_BLOCK];
static float gain_now;
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i;
    float gain = (float)master_q12 * (1.0f / 4096.0f) * 8300000.0f;
    if (n > APP_BLOCK) n = APP_BLOCK;
    sd_render(out_f, n);
    for (i = 0; i < n; i++) {
        gain_now += (gain - gain_now) * 0.004f;
        lr[2 * i] = (int32_t)(out_f[2 * i] * gain_now);
        lr[2 * i + 1] = (int32_t)(out_f[2 * i + 1] * gain_now);
    }
}
void app_panic(void) { sd_panic(); gain_now = 0.0f; }
static volatile uint32_t overloads;
void app_overload(void) { overloads++; }

static uint8_t armed, dirty;             /* armed: the layers PLAY brings in */
static int8_t octave = -2;               /* F1 to G3 */

void app_init(void)
{
    uint32_t i;
    for (i = 0; i < NSCENE; i++) sd_factory(i, &st.b.sc[i]);
    st.b.cur = 0; st.b.morph = 44; st.b.oct = (uint8_t)(octave + 3);
    store_load();
    octave = (int8_t)(st.b.oct - 3);
    C->s = st.b.sc[st.b.cur];
    for (i = 0; i < NLAY; i++) { if (C->s.L[i].on) armed |= (uint8_t)(1u << i); C->s.L[i].on = 0; }     /* silent until PLAY or a key */
    sd_init();
    (void)plat_cpu2_set(1);              /* layers 3 and 4 on the second core, if it runs */
}

/* ------------------------------------------------------------------------------------------- the pages --- */
enum { K_PCT, K_TUNE, K_PAN, K_LIST, K_BPM, K_GLIDE, K_SWELL, K_SIZE, K_MODE, K_MORPH };
typedef struct { const char *label; uint8_t hi, kind; const char *const *list; } par_t;
static const char *const ENG_NAME[NENG] = {"SUPER", "PWM", "SYNC", "FM", "RING", "FOLD", "VOX", "DATA", "COIL"};
static const char *const ENG_AB[NENG][2] = {{"SPREAD", "SUB"}, {"WIDTH", "MOTION"}, {"SYNC", "SWEEP"}, {"RATIO", "INDEX"}, {"TUNE", "RING"},
                                            {"FOLD", "SKEW"}, {"VOWEL", "BUZZ"}, {"LENGTH", "MUTATE"}, {"PITCH", "ARC"}};
static const char *const L_RATE[8] = {"8 BAR", "4 BAR", "2 BAR", "1 BAR", "1/2", "1/4", "1/8", "1/16"};
static const char *const L_SHAPE[5] = {"SINE", "FALL", "RISE", "SQUARE", "RANDOM"};
static const char *const L_DEST[5] = {"LEVEL", "CUTOFF", "PITCH", "KNOB 1", "KNOB 2"};
static const char *const L_TIME[8] = {"1/32", "1/16", "1/8T", "1/8", "3/16", "1/4", "3/8", "1/2"};
static const char *const PUNCH_NAME[PU_N] = {"STUTTER", "GATE", "CRUSH", "RING", "HIGHPASS", "LOWPASS", "THROW", "WASH", "DIVE", "RISE", "BLACKOUT"};
static const char *const LAYER_NAME[NLAY] = {"LAYER 1", "LAYER 2", "LAYER 3", "LAYER 4"};

/* HOME: LAYER, SHAPE, OUT. EDIT: SHAPE. LFO: PULSE, TIDE, SCENE. GLO: MIX, PAN. ENV: MACRO, GLOBAL. FX: the last four */
enum { PG_LAYER, PG_SHAPE, PG_OUT, PG_PULSE, PG_TIDE, PG_SCENE, PG_MIX, PG_PAN, PG_MACRO, PG_GLOBAL, PG_DIRT, PG_FILTER, PG_DELAY, PG_REVERB, NPG };
static const char *const PAGE_NAME[NPG] = {"LAYER", "SHAPE", "OUT", "PULSE", "TIDE", "SCENE", "MIX", "PAN", "MACRO", "GLOBAL", "DIRT", "FILTER", "DELAY", "REVERB"};
#define P(l) {l, 127, K_PCT, 0}
static const par_t PAR[NPG][4] = {
    {P(""), P(""), P("CUTOFF"), P("LEVEL")},
    {{"TUNE", 127, K_TUNE, 0}, {"GLIDE", 127, K_GLIDE, 0}, {"SWELL", 127, K_SWELL, 0}, P("DRIFT")},
    {{"PAN", 127, K_PAN, 0}, P("RESO"), P("DRIVE"), P("SPACE")},
    {{"RATE", 7, K_LIST, L_RATE}, P("DEPTH"), {"SHAPE", 4, K_LIST, L_SHAPE}, {"TARGET", 4, K_LIST, L_DEST}},
    {P("SPEED"), P("TIMBRE"), P("FILTER"), P("SPACE")},
    {{"MORPH", 127, K_MORPH, 0}, {"TEMPO", 127, K_BPM, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}},
    {P("LVL 1"), P("LVL 2"), P("LVL 3"), P("LVL 4")},
    {{"PAN 1", 127, K_PAN, 0}, {"PAN 2", 127, K_PAN, 0}, {"PAN 3", 127, K_PAN, 0}, {"PAN 4", 127, K_PAN, 0}},
    {P("VOLT"), P("VOID"), P("WARP"), P("SURGE")},
    {P("DETUNE"), P("SUB"), P("STATIC"), P("UNREST")},
    {P("DRIVE"), P("CRUSH"), P("RATE"), P("MIX")},
    {P("CUTOFF"), P("RESO"), {"MODE", 127, K_MODE, 0}, P("SWEEP")},
    {{"TIME", 7, K_LIST, L_TIME}, P("FDBK"), P("TONE"), P("MIX")},
    {{"SIZE", 127, K_SIZE, 0}, P("DAMP"), P("MOD"), P("MIX")}};
#undef P

static const uint8_t WK[16] = PLAT_WHITE_KEYS, BK[11] = PLAT_BLACK_KEYS;

static struct {
    char msg[2][24];
    uint32_t msg_until;
    uint32_t keys, btn, used;            /* used: buttons whose press became a hold's other half */
    uint32_t notekeys;                   /* the held keys that are the chord */
    uint8_t sel, page, fxpage, perf;     /* perf: FX mode, the keys are punches */
    int8_t chord;                        /* the layer the held keys play (-1: none held) */
    uint16_t punch_held, latch;
    uint32_t punch_at[PU_N], turned_at[4];
    uint32_t tap_at, tap_n, tap_from, save_at, morph_until;
    uint8_t rn, rn_pos;                  /* renaming (SAVE twice) */
    char rn_buf[9];
    uint8_t redraw, bank;                /* bank: SEL and SAVE's white keys are scenes 1-16 or 17-32 */
    uint32_t over_seen, over_at;
} ui;
static struct { scene_t s; uint8_t macro[MC_N], morph, dirty, on, turned; } spring;     /* SEL held: as it was */

static layer_t *cur(void) { return &C->s.L[ui.sel]; }

static void text_cat(char *d, const char *s)
{
    while (*d) d++;
    while (*s) *d++ = *s++;
    *d = 0;
}
static void int_text(int32_t v, char *b)
{
    char t[12];
    int n = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    do t[n++] = (char)('0' + u % 10u); while ((u /= 10u) && n < 11);
    if (v < 0) *b++ = '-';
    while (n) *b++ = t[--n];
    *b = 0;
}
static void tenths_text(int32_t v, char *b)
{
    char t[3] = {'.', (char)('0' + (v < 0 ? -v : v) % 10), 0};
    if (v < 0) { *b++ = '-'; v = -v; }
    int_text(v / 10, b);
    text_cat(b, t);
}
static void time_text(float s, char *b)
{
    if (s < 1.0f) { int_text((int32_t)(s * 1000.0f + 0.5f), b); text_cat(b, "MS"); }
    else { tenths_text((int32_t)(s * 10.0f + 0.5f), b); text_cat(b, "S"); }
}
static void note_text(uint32_t note, char *b)
{
    static const char *const N[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    char o[12];
    b[0] = 0;
    text_cat(b, N[note % 12u]);
    int_text((int32_t)(note / 12u) - 1, o);
    text_cat(b, o);
}
void app_say(const char *a, const char *b)
{
    uint32_t i;
    char t[48];
    for (i = 0; i < 23u && a && a[i]; i++) ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++) ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.msg_until = plat_ms() + 1300u;
    ui.redraw = 1;
    if (ann_on()) {
        t[0] = 0;
        text_cat(t, ui.msg[0]);
        if (ui.msg[1][0]) { text_cat(t, " "); text_cat(t, ui.msg[1]); }
        ann_say(t, 0, ANN_NOW);
    }
}

static uint8_t *knob(uint32_t k, const par_t **d, const char **label)
{
    layer_t *L = cur();
    const par_t *D = &PAR[ui.page][k];
    if (!D->label) return 0;
    *d = D;
    *label = ui.page == PG_LAYER && k < 2u ? ENG_AB[L->eng][k] : D->label;
    switch (ui.page) {
    case PG_LAYER: return &L->p[LP_A + k];
    case PG_SHAPE: return &L->p[LP_TUNE + k];
    case PG_OUT: return &L->p[LP_PAN + k];
    case PG_PULSE: return &L->p[LP_LRATE + k];
    case PG_TIDE: return &C->s.tide[k];
    case PG_SCENE: return k ? &C->s.bpm : &st.b.morph;
    case PG_MIX: return &C->s.L[k].p[LP_LEVEL];
    case PG_PAN: return &C->s.L[k].p[LP_PAN];
    case PG_MACRO: return &C->macro[k];
    case PG_GLOBAL: return &C->s.glob[k];
    default: return &C->s.fx[(ui.page - PG_DIRT) * 4u + k];
    }
}

static void value_text(const par_t *d, uint32_t v, char *t)
{
    int32_t s = (int32_t)v - 64;
    float u = (float)v * (1.0f / 127.0f);
    t[0] = 0;
    switch (d->kind) {
    case K_LIST: text_cat(t, d->list[v <= d->hi ? v : d->hi]); break;
    case K_TUNE: s = s * 120 / 63; if (s > 0) { t[0] = '+'; t[1] = 0; tenths_text(s, t + 1); } else tenths_text(s, t); break;
    case K_PAN: if (!s) text_cat(t, "MID"); else { t[0] = s < 0 ? 'L' : 'R'; int_text((s < 0 ? -s : s) * 100 / 64, t + 1); } break;
    case K_BPM: int_text(80 + (int32_t)v, t); break;
    case K_GLIDE: time_text(0.003f + u * u * 8.0f, t); break;
    case K_SWELL: time_text(0.02f * fm_exp2f(u * 11.0f), t); break;
    case K_SIZE: time_text(0.5f * fm_exp2f(u * 6.3f), t); break;
    case K_MORPH: time_text(sd_morph_s(v), t); break;
    case K_MODE: text_cat(t, v < 22u ? "LOW" : v < 42u ? "LO-BD" : v < 85u ? "BAND" : v < 106u ? "BD-HI" : "HIGH"); break;
    default: int_text((int32_t)(v * 100u + 63u) / 127, t); break;
    }
}

static void knob_turn(uint32_t k, int32_t e)
{
    const par_t *d;
    const char *label;
    uint8_t *v = knob(k, &d, &label);
    int32_t n, a = e < 0 ? -e : e;
    if (!v) return;
    if (d->hi > 50u) e = a > 3 ? e * 4 : a > 1 ? e * 2 : e;
    n = clamp((int32_t)*v + e, 0, d->hi);
    if (ui.page == PG_MACRO && (ui.btn >> B_ENV & 1u)) { n = e > 0 ? 127 : 0; ui.used |= 1u << B_ENV; }     /* ENV held: all or nothing */
    ui.turned_at[k] = plat_ms();
    ui.redraw = 1;
    if (n == *v) return;
    *v = (uint8_t)n;
    if (ui.page != PG_MACRO) dirty = 1;
    if (spring.on && !spring.turned) { spring.turned = 1; app_say("FOR NOW", "LET GO: BACK"); }
    if (ann_on()) {
        char t[40], o[16];
        t[0] = 0;
        value_text(d, (uint32_t)n, o);
        text_cat(t, label); text_cat(t, " "); text_cat(t, o);
        ann_say(t, 0, ANN_NOW);
    }
}

static void page_set(uint32_t p) { ui.page = (uint8_t)p; app_say(PAGE_NAME[p], p <= PG_PULSE ? ENG_NAME[cur()->eng] : ""); }
static void home_step(int32_t e) { page_set(ui.page <= PG_OUT ? (uint32_t)((ui.page + e + 3) % 3) : PG_LAYER); }

/* ------------------------------------------------------------------------------------ layers and scenes --- */
static uint32_t on_mask(void) { uint32_t m = 0; for (uint32_t i = 0; i < NLAY; i++) if (C->s.L[i].on) m |= 1u << i; return m; }
static void layer_in_out(uint32_t l)
{
    C->s.L[l].on ^= 1u;
    if (C->s.L[l].on) armed |= (uint8_t)(1u << l); else if (on_mask()) armed &= (uint8_t)~(1u << l);
    app_say(LAYER_NAME[l], C->s.L[l].on ? "IN" : "OUT");
    dirty = 1;
}
static void play_toggle(void)
{
    uint32_t i, m = on_mask();
    if (m) armed = (uint8_t)m;
    else if (!armed) armed = (uint8_t)(1u << ui.sel);
    for (i = 0; i < NLAY; i++) C->s.L[i].on = !m && (armed >> i & 1u);
    app_say(m ? "FADING" : "RISING", m ? "OUT" : "");
}

static void scene_recall(uint32_t i)
{
    uint32_t k, was = on_mask(), f;
    char t[24];
    static scene_t s;
    s = st.b.sc[i];
    armed = 0;
    sd_limit = NVOX;                     /* (a new scene: every voice again) */
    for (k = 0; k < NLAY; k++) { if (s.L[k].on) armed |= (uint8_t)(1u << k); if (!was) s.L[k].on = 0; }
    f = plat_lock();                     /* the render sees one scene or the other */
    C->s = s;
    C->morph = was ? st.b.morph : 0u;
    plat_unlock(f);
    ui.morph_until = plat_ms() + 200u + (uint32_t)(sd_morph_s(st.b.morph) * 1500.0f);
    st.b.cur = (uint8_t)i;
    dirty = 0;
    int_text((int32_t)i + 1, t);
    text_cat(t, " ");
    text_cat(t, s.name);
    app_say("SCENE", t);
}
static void scene_store(uint32_t i)
{
    char t[24];
    uint32_t k;
    scene_t *s = &st.b.sc[i];
    *s = C->s;
    if (!on_mask()) for (k = 0; k < NLAY; k++) s->L[k].on = armed >> k & 1u;      /* (saved while silent: what PLAY would bring) */
    st.b.cur = (uint8_t)i;
    st.b.oct = (uint8_t)(octave + 3);
    int_text((int32_t)i + 1, t);
    text_cat(t, " ");
    text_cat(t, s->name);
    if (store_write(i) == 0) { dirty = 0; app_say("SAVED", t); }
    else app_say("SAVE", "FAILED");
}

static uint32_t mut_seed = 0x1D872B41u;
static void mutate(void)                 /* every layer's K1, K2, cutoff, drift and pulse depth, nudged */
{
    static const uint8_t W[5] = {LP_A, LP_B, LP_CUT, LP_DRIFT, LP_LDEP};
    mut_seed ^= plat_ms() << 8;
    if (!mut_seed) mut_seed = 1;
    for (uint32_t i = 0; i < NLAY; i++) for (uint32_t k = 0; k < 5u; k++) {
        uint8_t *v = &C->s.L[i].p[W[k]];
        mut_seed ^= mut_seed << 13; mut_seed ^= mut_seed >> 17; mut_seed ^= mut_seed << 5;
        *v = (uint8_t)clamp((int32_t)*v + (int32_t)((mut_seed >> 8) % 49u) - 24, 0, 127);
    }
    dirty = 1;
    app_say("MUTATED", "");
}

/* names: the letters one can have */
static const char RN_SET[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-./#";
static void rename_begin(void)
{
    uint32_t q, k;
    ui.rn = 1; ui.rn_pos = 0;
    for (q = 0; q < 8u; q++) {
        char c = C->s.name[q];
        for (k = 0; RN_SET[k] && RN_SET[k] != c; k++) ;
        if (!c) while (q < 8u) ui.rn_buf[q++] = ' ';
        else ui.rn_buf[q] = RN_SET[k] ? c : ' ';
    }
    ui.rn_buf[8] = 0;
    app_say("RENAME", "K1 MOVE K2 LETTER");
}
static void rename_keep(void)
{
    int32_t n = 8;
    uint32_t q;
    while (n > 0 && ui.rn_buf[n - 1] == ' ') n--;
    for (q = 0; q < sizeof C->s.name; q++) C->s.name[q] = q < (uint32_t)n ? ui.rn_buf[q] : 0;
    if (!n) memcpy(C->s.name, "SCENE", 5);
    ui.rn = 0;
    scene_store(st.b.cur);
}

/* ------------------------------------------------------------------------------------------- the chords --- */
/* Keys held together build a chord on the selected layer (a fifth note replaces the last). Let go and it goes on; the
 * next key played afresh begins another, the voices gliding there. With nothing sounding a key brings its layer in */
static void chord_note(uint32_t note, int fresh)
{
    layer_t *L;
    char t[24], o[8];
    uint32_t j;
    if (note > 127u) note = 127u;
    if (fresh || ui.chord < 0) ui.chord = (int8_t)ui.sel;
    L = &C->s.L[ui.chord];
    if (fresh) {
        for (j = 0; j < NVOX; j++) L->note[j] = (uint8_t)note;
        L->nv = 1;
        if (!on_mask()) { L->on = 1; armed |= (uint8_t)(1u << ui.chord); }
    } else {
        for (j = 0; j < L->nv; j++) if (L->note[j] == note) return;
        if (L->nv < NVOX) { L->note[L->nv] = (uint8_t)note; L->nv++; }
        else L->note[NVOX - 1u] = (uint8_t)note;
    }
    dirty = 1;
    t[0] = 0;
    for (j = 0; j < L->nv; j++) { note_text(L->note[j], o); if (j) text_cat(t, " "); text_cat(t, o); }
    app_say(LAYER_NAME[ui.chord], t);
}
static void octaves(uint32_t from, uint32_t to, int32_t d, const char *who)      /* whole chords an octave, all or none */
{
    uint32_t i, j;
    int ok = 1;
    for (i = from; i < to; i++) for (j = 0; j < NVOX; j++) { int32_t n = C->s.L[i].note[j] + d; ok &= n >= 12 && n <= 108; }
    if (ok) for (i = from; i < to; i++) for (j = 0; j < NVOX; j++) {
        C->s.L[i].note[j] = (uint8_t)(C->s.L[i].note[j] + d);
        spring.s.L[i].note[j] = C->s.L[i].note[j];           /* (kept when SEL goes) */
    }
    if (ok) dirty = 1;
    app_say(who, !ok ? "AT THE END" : d > 0 ? "OCTAVE UP" : "OCTAVE DOWN");
}

static uint8_t midi_down[128];
static uint32_t midi_held;
static void chord_free(void) { if (ui.chord >= 0 && !ui.notekeys && !midi_held) { C->push[ui.chord] = 0; ui.chord = -1; } }
static void midi_poll(void)              /* notes build chords as the keys do; a few controllers */
{
    uint32_t pkt, guard = 64;
    int port;
    while (guard-- && plat_midi_in(&pkt, &port)) {
        uint32_t kind = pkt >> 8 & 0xF0u, d1 = pkt >> 16 & 0x7Fu, d2 = pkt >> 24 & 0x7Fu;
        if (kind == 0x90u && d2) {
            if (!midi_down[d1]) { chord_note(d1, !midi_held && !ui.notekeys); midi_down[d1] = 1; midi_held++; }
        } else if (kind == 0x80u || kind == 0x90u) {
            if (midi_down[d1]) { midi_down[d1] = 0; midi_held--; chord_free(); }
        } else if (kind == 0xA0u || kind == 0xD0u) {
            if (ui.chord >= 0) C->push[ui.chord] = (uint8_t)(kind == 0xA0u ? d2 : d1);
        } else if (kind == 0xB0u) {
            uint8_t *v = d1 == 1u ? &cur()->p[LP_A] : d1 == 7u ? &cur()->p[LP_LEVEL] : d1 == 74u ? &C->s.fx[FX_CUT] : d1 == 71u ? &C->s.fx[FX_RESO]
                       : d1 == 91u ? &C->s.fx[FX_VERB] : d1 == 93u ? &C->s.fx[FX_ECHO] : 0;
            if (v) { *v = (uint8_t)d2; dirty = 1; ui.redraw = 1; }
            if (d1 == 120u || d1 == 123u) { memset(midi_down, 0, sizeof midi_down); midi_held = 0; chord_free(); }
        }
    }
}

/* ------------------------------------------------------------------------------------------- the panel --- */
static int white_of(uint32_t k) { for (uint32_t i = 0; i < 16u; i++) if (WK[i] == k) return (int)i; return -1; }
static int black_of(uint32_t k) { for (uint32_t i = 0; i < 11u; i++) if (BK[i] == k) return (int)i; return -1; }

static void punch_down(uint32_t b, uint32_t now)     /* on while held; tapped twice or held 2 s, latched; again, off */
{
    uint16_t bit = (uint16_t)(1u << b);
    if (ui.latch & bit) { ui.latch &= (uint16_t)~bit; app_say(PUNCH_NAME[b], "OFF"); ui.punch_at[b] = 0; return; }
    if (ui.punch_at[b] && now - ui.punch_at[b] < 350u) { ui.latch |= bit; app_say(PUNCH_NAME[b], "LATCHED"); }
    else app_say(PUNCH_NAME[b], "");
    ui.punch_at[b] = now;
    ui.punch_held |= bit;
}

static void key_down(uint32_t k)
{
    int w = white_of(k), b = black_of(k);
    if ((ui.btn & (1u << B_SAVE | 1u << B_SEL)) && (b == 0 || b == 1)) {        /* the first two black keys: which sixteen */
        ui.bank = (uint8_t)b;
        if (ui.btn >> B_SAVE & 1u) ui.used |= 1u << B_SAVE;
        app_say("WHITE KEYS", b ? "17 TO 32" : "1 TO 16");
        return;
    }
    if (ui.btn >> B_SAVE & 1u) { if (w >= 0) { ui.used |= 1u << B_SAVE; scene_store((uint32_t)w + 16u * ui.bank); } return; }
    if (ui.btn >> B_SEL & 1u) { if (w >= 0) { ui.used |= 1u << B_SEL; scene_recall((uint32_t)w + 16u * ui.bank); } return; }
    if (ui.btn >> B_GLO & 1u) { if (w >= 0 && w < NLAY) { ui.used |= 1u << B_GLO; layer_in_out((uint32_t)w); } return; }
    if (ui.perf) {                                   /* FX: punches on the black keys, layers on the first white ones */
        if (b >= 0) punch_down((uint32_t)b, plat_ms());
        else if (w < NLAY) layer_in_out((uint32_t)w);
        return;
    }
    chord_note((uint32_t)clamp(53 + (int32_t)k + 12 * octave, 0, 127), !ui.notekeys && !midi_held);
    ui.notekeys |= 1u << k;
}
static void key_up(uint32_t k)
{
    int b = black_of(k);
    if (b >= 0) ui.punch_held &= (uint16_t)~(1u << b);
    ui.notekeys &= ~(1u << k);
    chord_free();
}

static void tap(uint32_t now)            /* REC: the pulses begin again here; tapped in time, the tempo too */
{
    char t[12];
    C->sync++;
    if (now - ui.tap_at > 1600u) { ui.tap_n = 0; ui.tap_from = now; app_say("PULSES", "FROM HERE"); }
    else {
        int32_t bpm = (int32_t)(60000u * ++ui.tap_n / (now - ui.tap_from ? now - ui.tap_from : 1u));
        while (bpm < 80) bpm *= 2;
        while (bpm > 207) bpm /= 2;
        C->s.bpm = (uint8_t)clamp(bpm - 80, 0, 127);
        dirty = 1;
        int_text(C->s.bpm + 80, t);
        app_say("TEMPO", t);
    }
    ui.tap_at = now;
}

static void button_down(uint32_t b, uint32_t now)
{
    int sel = ui.btn >> B_SEL & 1u, glo = ui.btn >> B_GLO & 1u;
    if (ui.rn && b != B_SAVE) { ui.rn = 0; app_say("NAME", "AS IT WAS"); return; }
    if (b == B_SEL || b == B_SAVE) ui.bank = st.b.cur / 16u;
    switch (b) {
    case B_PLAY:
        if (sel) { ui.used |= 1u << B_SEL; mutate(); } else play_toggle();
        break;
    case B_SEQ: layer_in_out(ui.sel); break;
    case B_REC: tap(now); break;
    case B_ARP: C->freeze ^= 1u; app_say("FREEZE", C->freeze ? "ON" : "OFF"); break;
    case B_EDIT: page_set(PG_SHAPE); break;
    case B_LFO: page_set(ui.page == PG_PULSE ? PG_TIDE : ui.page == PG_TIDE ? PG_SCENE : PG_PULSE); break;
    case B_FX:                                       /* FX mode; in it, the next effects page. HOME leaves */
        if (!ui.perf) { ui.perf = 1; ui.page = ui.fxpage; app_say("FX", "KEYS ARE EFFECTS"); }
        else page_set(ui.fxpage = (uint8_t)(PG_DIRT + (ui.page >= PG_DIRT ? ui.page - PG_DIRT + 1u : 0u) % 4u));
        break;
    case B_ENV:                                      /* MACRO at once, so held it snaps; let go on it, GLOBAL */
        if (ui.page != PG_MACRO) { page_set(PG_MACRO); ui.used |= 1u << B_ENV; }
        break;
    case B_GLO:
        if (ui.btn >> B_ENV & 1u) {
            for (uint32_t k = 0; k < MC_N; k++) C->macro[k] = 0;
            ui.used |= 1u << B_ENV | 1u << B_GLO;
            app_say("MACROS", "ALL OFF");
        }
        break;
    case B_OCTDN:
    case B_OCTUP: {
        char t[8];
        int32_t d = b == B_OCTUP ? 1 : -1;
        if (glo) { ui.used |= 1u << B_GLO; octaves(0, NLAY, 12 * d, "ALL LAYERS"); break; }
        if (sel) { octaves(ui.sel, ui.sel + 1u, 12 * d, LAYER_NAME[ui.sel]); break; }
        octave = (int8_t)clamp(octave + d, -3, 2);
        int_text(octave, t);
        app_say("OCTAVE", t);
        break; }
    case B_SEL:
        spring.s = C->s; memcpy(spring.macro, C->macro, MC_N); spring.morph = st.b.morph; spring.dirty = dirty;
        spring.on = 1; spring.turned = 0;
        break;
    case B_SAVE:
        if (ui.rn) { ui.used |= 1u << B_SAVE; rename_keep(); ui.save_at = 0; }
        else if (ui.save_at && now - ui.save_at < 400u) { ui.used |= 1u << B_SAVE; rename_begin(); ui.save_at = 0; }
        else ui.save_at = now;
        break;
    default: break;                                  /* HOME: when let go */
    }
}
static void button_up(uint32_t b, int used)
{
    if (b == B_SEL) {
        if (spring.turned && !used) {
            uint32_t f = plat_lock(), k;
            for (k = 0; k < NLAY; k++) spring.s.L[k].on = C->s.L[k].on;
            C->s = spring.s; memcpy(C->macro, spring.macro, MC_N); st.b.morph = spring.morph;
            plat_unlock(f);
            dirty = spring.dirty;
            app_say("SPRUNG BACK", "");
        }
        spring.on = spring.turned = 0;
        return;
    }
    if (used) return;
    if (b == B_SAVE) scene_store(st.b.cur);
    else if (b == B_GLO) page_set(ui.page == PG_MIX ? PG_PAN : PG_MIX);
    else if (b == B_ENV) page_set(PG_GLOBAL);
    else if (b == B_HOME) {
        if (ui.perf) { ui.perf = 0; ui.punch_held = 0; ui.page = PG_LAYER; app_say("KEYS", "NOTES"); }   /* (latched punches stay) */
        else home_step(1);
    }
}

static void lights(void)
{
    uint32_t b = ui.btn, dimb = 0, k = ui.keys, dimk = 0, i, j;
    if (on_mask()) b |= 1u << B_PLAY;
    if (cur()->on) b |= 1u << B_SEQ;
    if (C->freeze) b |= 1u << B_ARP;
    if (ui.perf) b |= 1u << B_FX;
    b |= 1u << (ui.page <= PG_OUT ? ui.page == PG_SHAPE ? B_EDIT : B_HOME : ui.page <= PG_SCENE ? B_LFO : ui.page <= PG_PAN ? B_GLO
                : ui.page <= PG_GLOBAL ? B_ENV : B_FX);
    if (dirty) dimb |= 1u << B_SAVE;
    if (on_mask() && plat_ms() - ui.tap_at > 1600u) {        /* the beat, on REC */
        static uint8_t seen; static uint32_t at;
        if (seen != sd_beat) { seen = sd_beat; at = plat_ms(); }
        if (plat_ms() - at < 70u) dimb |= 1u << B_REC;
    }
    if (ui.btn & (1u << B_SEL | 1u << B_SAVE)) {
        if (st.b.cur / 16u == ui.bank) k |= 1u << WK[st.b.cur % 16u];
        k |= 1u << BK[ui.bank]; dimk |= 1u << BK[ui.bank ^ 1u];
    }
    else if (ui.perf || (ui.btn >> B_GLO & 1u)) {
        for (i = 0; i < NLAY; i++) if (C->s.L[i].on) k |= 1u << WK[i]; else dimk |= 1u << WK[i];
        if (ui.perf) for (i = 0; i < PU_N; i++) { if (C->punch >> i & 1u) k |= 1u << BK[i]; else dimk |= 1u << BK[i]; }
    } else for (i = 0; i < NLAY; i++) {              /* the chords: the selected layer's bright */
        const layer_t *L = &C->s.L[i];
        if (!L->on) continue;
        for (j = 0; j < L->nv; j++) {
            int32_t at = (int32_t)L->note[j] - 53 - 12 * octave;
            if (at < 0 || at >= (int32_t)NKEYS) continue;
            if (i == ui.sel) k |= 1u << at; else dimk |= 1u << at;
        }
    }
    plat_lights(b, k, dimb & ~b, dimk & ~k, 1);
}

static void input(void)
{
    uint32_t keys, btn = plat_buttons(), k, was = ui.btn, now = plat_ms();
    int32_t e;
    touch_poll();
    keys = touch_keys();
    ui.btn = btn;
    for (k = 0; k < NB; k++) {
        uint32_t bit = 1u << k;
        if ((btn & bit) && !(was & bit)) { ui.used &= ~bit; button_down(k, now); ui.redraw = 1; }
        else if (!(btn & bit) && (was & bit)) { button_up(k, (ui.used & bit) != 0); ui.redraw = 1; }
    }
    midi_poll();
    for (k = 0; k < NKEYS; k++) {
        uint32_t bit = 1u << k;
        if ((keys & bit) && !(ui.keys & bit)) { key_down(k); ui.redraw = 1; }
        else if (!(keys & bit) && (ui.keys & bit)) { key_up(k); ui.redraw = 1; }
    }
    ui.keys = keys;
    if (ui.chord >= 0 && ui.notekeys) {              /* pressed harder: louder and brighter */
        uint32_t p = 0;
        for (k = 0; k < NKEYS; k++) if ((ui.notekeys >> k & 1u) && touch_pressure(k) > p) p = touch_pressure(k);
        C->push[ui.chord] = (uint8_t)(p > 127u ? 127u : p);
    }
    for (k = 0; k < PU_N; k++)
        if ((ui.punch_held & ~ui.latch) >> k & 1u && now - ui.punch_at[k] >= 2000u) {
            ui.latch |= (uint16_t)(1u << k);
            app_say(PUNCH_NAME[k], "LATCHED");
        }
    C->punch = ui.punch_held | ui.latch;
    if (C->morph && (int32_t)(now - ui.morph_until) >= 0) C->morph = 0;
    if ((e = plat_enc(EN_SELECT)) != 0) {
        if (btn >> B_HOME & 1u) { ui.used |= 1u << B_HOME; home_step(e > 0 ? 1 : -1); }
        else {
            ui.sel = (uint8_t)((ui.sel + (e > 0 ? 1u : NLAY - 1u)) % NLAY);
            if (ui.page == PG_SHAPE || ui.page == PG_OUT) ui.page = PG_LAYER;       /* a new layer: its first page */
            app_say(LAYER_NAME[ui.sel], ENG_NAME[cur()->eng]);
        }
    }
    if ((e = plat_enc(EN_ALGO)) != 0) {
        e = e > 0 ? 1 : -1;
        if (ui.perf) page_set(ui.fxpage = (uint8_t)(PG_DIRT + ((ui.page >= PG_DIRT ? ui.page - PG_DIRT : 0) + e + 4) % 4));
        else {
            uint8_t *g = &cur()->eng;
            *g = (uint8_t)((uint32_t)(*g + e + NENG) % NENG);
            if (spring.on) spring.turned = 1;
            dirty = 1;
            app_say(LAYER_NAME[ui.sel], ENG_NAME[*g]);
        }
    }
    if ((e = plat_enc(EN_PRESET)) != 0) scene_recall((st.b.cur + (e > 0 ? 1u : NSCENE - 1u)) % NSCENE);
    for (k = 0; k < 4u; k++) {
        if ((e = plat_enc(EN_K1 + (int)k)) == 0) continue;
        if (!ui.rn) { knob_turn(k, e); continue; }
        e = e > 0 ? 1 : -1;
        if (k == 0u) ui.rn_pos = (uint8_t)clamp(ui.rn_pos + e, 0, 7);
        else if (k == 1u) {
            int32_t at = 0, n = (int32_t)sizeof RN_SET - 1;
            while (at < n && RN_SET[at] != ui.rn_buf[ui.rn_pos]) at++;
            ui.rn_buf[ui.rn_pos] = RN_SET[(at + e + n) % n];
        }
        ui.redraw = 1;
    }
    lights();
}
void app_input_only(void) { input(); }

/* ------------------------------------------------------------------------------------------ the screen --- */
/* A picture to each scene (pictures.h). In the first the layers are worlds on their orbits, swelling with their sound,
 * their chords' notes moons, the output a wave through them. Under it the four layers a row each, and K1..K4. */
#define WIN_Y 24
#define WIN_H 90
#define ROW_Y 114
#define ROW_H 18
#define KNOB_Y 186
static int32_t band_y;

static uint16_t mix(uint16_t a, uint16_t b, uint32_t t)      /* a to b, t 0..32 */
{
    uint32_t r = ((a >> 11) * (32u - t) + (b >> 11) * t) >> 5, g = ((a >> 5 & 63u) * (32u - t) + (b >> 5 & 63u) * t) >> 5;
    uint32_t bl = ((a & 31u) * (32u - t) + (b & 31u) * t) >> 5;
    return (uint16_t)(r << 11 | g << 5 | bl);
}
static int32_t isqrt(int32_t v) { int32_t r = 0; while ((r + 1) * (r + 1) <= v) r++; return r; }
static int32_t isin(uint32_t t)          /* 1024 a turn, +-256 */
{
    int32_t x = (int32_t)(t & 511u), v = x * (512 - x) / 256;
    v = v * (198 + v * 58 / 256) / 256;  /* (a parabola, refined: circles are round) */
    return t & 512u ? -v : v;
}
static void band(int32_t y, int32_t h)   /* a band of the sky */
{
    uint32_t i, s = 0x5EED1234u, tw = plat_ms() >> 9;
    cv_begin(240, (uint32_t)h, K_BG);
    band_y = y;
    for (i = 0; i < 90u; i++) {
        int32_t sx, sy;
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        sx = (int32_t)((s >> 4) % 240u);
        sy = (int32_t)((s >> 14) % 240u) - y;
        if (sy < 0 || sy >= h) continue;
        cv_pset(sx, sy, mix(K_BG, K_BONE, 5u + (s >> 28) + (((s >> 24) + tw) % 7u == 0u ? 11u : 0u)));
    }
}
/* a planet lit from the upper left. kind: 0 a sun, 1 banded, 2 ringed, 3 cratered */
static void planet(int32_t cx, int32_t cy, int32_t r, uint16_t c, uint32_t kind, int dim)
{
    int32_t x, y, rr = r * r;
    cy -= band_y;
    for (y = -r; y <= r; y++) {
        int32_t half = isqrt(rr - y * y);
        for (x = -half; x <= half; x++) {
            int32_t d = (x * 2 + y * 2 + r * 3) * 26 / (r * 6 + 1);
            if (kind == 0u) d = (x * x + y * y) * 14 / (rr + 1);
            if (kind == 1u && ((y + r) * 7 / (2 * r + 1) & 1)) d += 5;
            if (kind == 3u && ((x - r / 3) * (x - r / 3) + (y + r / 4) * (y + r / 4) < rr / 9
                               || (x + r / 2) * (x + r / 2) + (y - r / 3) * (y - r / 3) < rr / 16)) d += 7;
            cv_pset(cx + x, cy + y, mix(c, K_BG, (uint32_t)clamp(d + (dim ? 16 : 0), 0, 30)));
        }
    }
    if (kind == 2u) {
        int32_t a = r * 9 / 5, b = r * 5 / 9 + 1;
        for (x = -a; x <= a; x++) {
            y = b * isqrt((a * a - x * x) * 16) / (a * 4);
            cv_pset(cx + x, cy + y - x / 5, mix(c, K_BONE, dim ? 4u : 16u));
            if (x * x + (y + x / 5) * (y + x / 5) > rr) cv_pset(cx + x, cy - y - x / 5, mix(c, K_BG, 12));
        }
    }
}
static void ball(int32_t cx, int32_t cy, int32_t r, uint16_t c)      /* a small flat one, in the band's own rows */
{
    for (int32_t y = -r; y <= r; y++) {
        int32_t h = isqrt(r * r + r - y * y);
        cv_rect(cx - h, cy + y, 2 * h + 1, 1, c);
    }
}

static void draw_header(uint32_t now)
{
    char t[24], o[12];
    int32_t x;
    cv_begin(240, WIN_Y, K_BG);
    if (now < ui.msg_until) {
        x = cv_text(8, 4, &FONT_B, ui.msg[0], K_BONE);
        cv_text(x + 8, 4, text_w(&FONT_B, ui.msg[1]) < 224 - x ? &FONT_B : &FONT_XS, ui.msg[1], INK[ui.sel]);
    } else {
        x = cv_text(8, 4, &FONT_B, APP_NAME, INK[ui.sel]);
        int_text(st.b.cur + 1, t);
        text_cat(t, " ");
        text_cat(t, C->s.name);
        x = cv_text(x + 10, 6, &FONT_XS, t, K_ASH);
        cv_text(x + 8, 6, &FONT_XS, PAGE_NAME[ui.page], K_BONE);
        int_text((int32_t)plat_cpu_pct(), o);
        text_cat(o, "%");
        cv_text(234 - text_w(&FONT_XS, o), 6, &FONT_XS, o, ui.over_at && now - ui.over_at < 2000u ? K_ALERT : K_LINE);
    }
    cv_blit(0, 0);
}

static void win_punches(void)
{
    for (uint32_t d = 0; d < PU_N; d++) {
        int on = C->punch >> d & 1u;
        int32_t x = 4 + (int32_t)(d % 3u) * 78, y = 3 + (int32_t)(d / 3u) * 21;
        cv_rect(x, y, 76, 19, on ? K_GOLD : K_PANEL);
        cv_text(x + (76 - text_w(&FONT_XS, PUNCH_NAME[d])) / 2, y + 2, &FONT_XS, PUNCH_NAME[d], on ? K_BG : K_ASH);
        if (ui.latch >> d & 1u) cv_rect(x + 3, y + 16, 70, 2, K_BG);
    }
}

#include "pictures.h"

static void win_worlds(uint32_t now)     /* the first picture */
{
    uint32_t i, j;
    int32_t py = 0;
    uint16_t wave = mix(K_BG, C->freeze ? K_BONE : INK[ui.sel], 14);
    for (i = 0; i < SCOPE_N; i++) {      /* the output */
        int32_t y = 46 - sd_scope[i] * 40 / 127;
        if (i) cv_line((int32_t)i * 2 - 1, py, (int32_t)i * 2 + 1, y, wave);
        py = y;
    }
    for (i = 0; i < NLAY; i++) {
        const layer_t *L = &C->s.L[i];
        uint32_t ph = C->freeze ? 300u * i : now / (26u + 5u * i) + 300u * i;
        int32_t cx = 33 + (int32_t)i * 58 + isin(ph + 256u) * 7 / 256, cy = 46 + isin(ph) * 13 / 256, lv = sd_meter[i], r = 8 + lv * 7 / 255, k;
        for (k = lv / 64; k > 0; k--) ball(cx, cy, r + 2 * k, mix(INK[i], K_BG, (uint32_t)(23 + 2 * k)));      /* its glow */
        planet(cx, WIN_Y + cy, r, INK[i], i, !L->on && lv < 8);
        for (j = 0; j < L->nv; j++) {    /* its notes */
            uint32_t a = now / 5u + j * 1024u / L->nv;
            if (C->freeze) a = j * 1024u / L->nv + 100u;
            cv_rect(cx + isin(a + 256u) * (r + 8) / 256 - 1, cy + isin(a) * (r + 8) * 2 / 5 / 256 - 1, 2, 2, L->on ? K_BONE : K_ASH);
        }
        if (i == ui.sel) { cv_rect(cx - 9, 84, 19, 2, INK[i]); cv_rect(cx, 81, 1, 3, INK[i]); }
    }
}
static void win_sky(uint32_t now)        /* the scene's picture, and over it the tempo */
{
    char t[8];
    if (!picture(now)) win_worlds(now);
    if (C->freeze) cv_text(6, 3, &FONT_T, "FROZEN", K_BONE);
    else if (C->morph) cv_text(6, 3, &FONT_T, "MORPHING", K_GOLD);
    int_text(80 + C->s.bpm, t);
    cv_text(234 - text_w(&FONT_T, t), 3, &FONT_T, t, sd_beat & 1u && on_mask() ? K_BONE : K_ASH);
}

static void draw_window(uint32_t now)
{
    uint16_t edge = mix(K_BG, INK[ui.sel], 16);
    band(WIN_Y, WIN_H);
    if (ui.perf) win_punches(); else win_sky(now);
    cv_rect(1, 0, 238, 1, edge); cv_rect(1, WIN_H - 1, 238, 1, edge);
    cv_rect(0, 1, 1, WIN_H - 2, edge); cv_rect(239, 1, 1, WIN_H - 2, edge);
    cv_blit(0, WIN_Y);
}

/* a layer a row: its number, engine, root (and how many notes more), level with LEVEL's mark */
static void draw_layers(void)
{
    char t[12];
    cv_begin(240, 4u * ROW_H, K_BG);
    for (uint32_t i = 0; i < NLAY; i++) {
        const layer_t *L = &C->s.L[i];
        int32_t y = (int32_t)i * ROW_H, x;
        int on = L->on;
        uint16_t ink = INK[i];
        if (i == ui.sel) cv_rect(0, y, 240, ROW_H, K_PANEL);
        cv_rect(4, y + 2, 15, 15, on ? ink : K_LINE);
        t[0] = (char)('1' + i); t[1] = 0;
        cv_text(8, y + 1, &FONT_B, t, on ? K_BG : K_ASH);
        cv_text(26, y + 1, &FONT_B, ENG_NAME[L->eng], on ? K_BONE : K_ASH);
        note_text(L->note[0], t);
        x = cv_text(92, y + 1, &FONT_B, t, on ? ink : K_ASH);
        if (L->nv > 1u) { t[0] = '+'; t[1] = (char)('0' + L->nv - 1u); t[2] = 0; cv_text(x + 2, y + 4, &FONT_XS, t, on ? ink : K_ASH); }
        cv_rect(140, y + 6, 94, 7, K_LINE);
        cv_rect(140, y + 6, sd_meter[i] * 94 / 255, 7, on ? ink : K_ASH);
        cv_rect(140 + L->p[LP_LEVEL] * 93 / 127, y + 3, 1, 13, K_BONE);
    }
    cv_blit(0, ROW_Y);
}

static void draw_knobs(void)
{
    char t[24];
    uint32_t k;
    cv_begin(240, 240 - KNOB_Y, K_BG);
    cv_rect(0, 0, 240, 1, K_LINE);
    if (ui.rn) {
        cv_text(4, 3, &FONT_XS, "K1 MOVE   K2 LETTER   SAVE KEEPS", K_ASH);
        for (k = 0; k < 8u; k++) {
            char c[2] = {ui.rn_buf[k], 0};
            int me = k == ui.rn_pos;
            cv_text(10 + (int32_t)k * 28, 19, &FONT_M, c, me ? K_GOLD : K_BONE);
            cv_rect(8 + (int32_t)k * 28, 46, 24, me ? 4 : 1, me ? K_GOLD : K_LINE);
        }
        cv_blit(0, KNOB_Y);
        return;
    }
    for (k = 0; k < 4u; k++) {
        const par_t *d;
        const char *label;
        uint8_t *v = knob(k, &d, &label);
        int32_t x = 4 + (int32_t)k * 60, w;
        const felucca_font_t *f;
        uint16_t ink = ui.page == PG_MIX || ui.page == PG_PAN ? INK[k] : ui.page <= PG_PULSE ? INK[ui.sel] : K_GOLD;
        int lit = ui.turned_at[k] && plat_ms() - ui.turned_at[k] < 600u;
        if (!v) continue;
        value_text(d, *v, t);
        cv_text(x, 4, &FONT_XS, label, lit ? K_BONE : K_ASH);
        f = text_w(&FONT_M, t) <= 56 ? &FONT_M : text_w(&FONT_B, t) <= 56 ? &FONT_B : &FONT_XS;
        cv_text(x, f == &FONT_M ? 18 : 24, f, t, lit ? K_BONE : ink);
        cv_rect(x, 46, 54, 4, K_LINE);
        w = *v * 54 / d->hi;
        if (d->kind == K_TUNE || d->kind == K_PAN) {
            cv_rect(x + (w < 27 ? w : 27), 46, w < 27 ? 27 - w : w - 27, 4, ink);
            cv_rect(x + 27, 44, 1, 8, K_ASH);
        } else cv_rect(x, 46, w, 4, ink);
    }
    cv_blit(0, KNOB_Y);
}

void app_splash(void)                    /* four worlds in a line, a wave through them, the name */
{
    for (int32_t y = 0; y < 240; y += 80) {
        int32_t x, p = 0;
        band(y, 80);
        for (x = 0; x < 240; x += 2) {
            int32_t v = 88 - y + isin((uint32_t)x * 17u) * 34 / 256 + isin((uint32_t)x * 47u) * 10 / 256;
            if (x) cv_line(x - 2, p, x, v, mix(K_BG, INK[0], 20));
            p = v;
        }
        planet(34, 88, 12, INK[3], 3, 0); planet(82, 70, 16, INK[1], 1, 0);
        planet(142, 92, 25, INK[0], 2, 0); planet(208, 80, 11, INK[2], 0, 0);
        cv_text(120 - text_w(&FONT_L, APP_NAME) / 2, 164 - y, &FONT_L, APP_NAME, K_BONE);
        cv_text(120 - text_w(&FONT_XS, "DRONES FROM THE MAINS") / 2, 208 - y, &FONT_XS, "DRONES FROM THE MAINS", INK[0]);
        cv_blit(0, (uint32_t)y);
    }
}

static void speak(void)
{
    if (ann_on() && ann_where()) {
        char t[80];
        t[0] = 0;
        text_cat(t, APP_NAME ". SCENE ");
        text_cat(t, C->s.name);
        text_cat(t, ". ");
        text_cat(t, LAYER_NAME[ui.sel]);
        text_cat(t, " ");
        text_cat(t, ENG_NAME[cur()->eng]);
        text_cat(t, ". PAGE ");
        text_cat(t, PAGE_NAME[ui.page]);
        ann_say(t, 0, ANN_NOW);
    }
    ann_tick(plat_ms());
}

void app_ui_init(void)
{
    touch_on(1);
    palette_set(2);
    ui.chord = -1;
    ui.fxpage = PG_DIRT;
    lcd_fill(0, 0, 240, 240, K_BG);
    ui.redraw = 1;
}

/* the render overloaded in three seconds running, the load still high: each chord sounds one note fewer, until the
 * next scene is called up. A thinner chord rather than a broken sound */
static void cpu_guard(uint32_t now)
{
    static uint32_t seen, at, run;
    uint32_t o = overloads;
    if (now - at < 1000u) return;
    run = o != seen && plat_cpu_pct() > 88u ? run + 1u : 0u;
    seen = o; at = now;
    if (run < 3u || sd_limit <= 1u) return;
    run = 0;
    sd_limit--;
    app_say("CPU FULL", "CHORDS THINNED");
}

/* one band a frame at most, so the controls stay quick */
void app_frame(void)
{
    static uint32_t want, last_win, last_row, turn;
    uint32_t now = plat_ms(), k;
    input();
    speak();
    cpu_guard(now);
    if (overloads != ui.over_seen) { ui.over_seen = overloads; ui.over_at = now; want |= 1u; }
    if (ui.msg_until && now >= ui.msg_until) { ui.msg_until = 0; want |= 1u; }
    if (now - last_row >= 50u) { last_row = now; want |= 2u; }
    if (!ui.perf && now - last_win >= 66u) { last_win = now; want |= 4u; }
    for (k = 0; k < 4u; k++) if (ui.turned_at[k] && now - ui.turned_at[k] >= 600u) { ui.turned_at[k] = 0; want |= 8u; }
    if (ui.redraw) { ui.redraw = 0; want = 15u; }
    for (k = 0; k < 4u; k++) {           /* in turn, so none waits for ever */
        turn = (turn + 1u) & 3u;
        if (!(want >> turn & 1u)) continue;
        want &= ~(1u << turn);
        if (turn == 0u) draw_header(now);
        else if (turn == 1u) draw_layers();
        else if (turn == 2u) draw_window(now);
        else draw_knobs();
        break;
    }
}

#ifdef PLAT_HOST
int app_expect(const char *what, int *got)
{
    const layer_t *L = cur();
    if (!strcmp(what, "scene")) *got = st.b.cur + 1;
    else if (!strcmp(what, "sel")) *got = ui.sel + 1;
    else if (!strcmp(what, "page")) *got = ui.page;
    else if (!strcmp(what, "on")) *got = (int)on_mask();
    else if (!strcmp(what, "eng")) *got = L->eng;
    else if (!strcmp(what, "nv")) *got = L->nv;
    else if (!strcmp(what, "dirty")) *got = dirty;
    else if (!strcmp(what, "punch")) *got = C->punch;
    else if (!strcmp(what, "freeze")) *got = C->freeze;
    else if (!strcmp(what, "morph")) *got = C->morph != 0;
    else if (!strcmp(what, "bpm")) *got = C->s.bpm + 80;
    else if (!strncmp(what, "name", 4)) *got = C->s.name[atoi(what + 4) & 7];
    else if (!strncmp(what, "note", 4)) *got = L->note[atoi(what + 4) & 3];
    else if (!strncmp(what, "macro", 5)) *got = C->macro[atoi(what + 5) & 3];
    else if (!strncmp(what, "fx", 2)) *got = C->s.fx[atoi(what + 2) & 15];
    else if (!strncmp(what, "p", 1) && what[1] >= '0' && what[1] <= '9') *got = L->p[atoi(what + 1) & 15];
    else return 0;
    return 1;
}
#endif
