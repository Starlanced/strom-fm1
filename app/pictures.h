/* SPDX-License-Identifier: MPL-2.0 */
/* STROM's pictures for the window (240 x 90), one to a scene. In all of them each layer has a part of its own, in its
 * colour, brighter and bigger as it sounds; FREEZE stops them. Integers only; everything drawn is clipped by cv_*.
 * Included by app.c, after its drawing helpers. */
enum { PC_WORLDS, PC_HOLE, PC_WORM, PC_FLARE, PC_RINGS, PC_WARP, PC_GALAXY, PC_ECLIPSE, PC_PULSAR };
static const uint8_t PICTURE[NSCENE] = {
    PC_WORLDS, PC_PULSAR, PC_WARP, PC_RINGS, PC_GALAXY, PC_WORM, PC_FLARE, PC_PULSAR,       /* STROM .. SIGNAL */
    PC_WORLDS, PC_HOLE, PC_ECLIPSE, PC_WARP, PC_WORM, PC_GALAXY, PC_HOLE, PC_FLARE,         /* ORBIT .. SONNE */
    PC_GALAXY, PC_WARP, PC_RINGS, PC_PULSAR, PC_FLARE, PC_ECLIPSE, PC_RINGS, PC_HOLE,       /* NEBEL .. SIRENE */
    PC_WORM, PC_WARP, PC_GALAXY, PC_WORLDS, PC_PULSAR, PC_ECLIPSE, PC_FLARE, PC_HOLE};      /* TUNNEL .. ABGRUND */

#define PX 120                           /* the window's middle */
#define PY 45
static uint32_t pc_t;                    /* the pictures' clock, ms: runs faster as it gets louder */
static int32_t pc_lv[NLAY + 1];          /* the levels, smoothed, 0..255 */

static uint32_t pc_hash(uint32_t x) { x *= 0x9E3779B1u; x ^= x >> 15; x *= 0x85EBCA77u; return x ^ x >> 13; }
static int32_t pc_root(int32_t v)        /* the whole part of a square root, v < 65536 */
{
    int32_t r = 0, b;
    if (v <= 0) return 0;
    for (b = 128; b; b >>= 1) if ((r + b) * (r + b) <= v) r += b;
    return r;
}
static int32_t icos(uint32_t t) { return isin(t + 256u); }
static uint32_t pc_lit(uint32_t i)       /* how bright layer i is, 7..32: one that is in shows even between its pulses */
{
    return (C->s.L[i].on ? 17u : 7u) + (uint32_t)pc_lv[i] * (C->s.L[i].on ? 15u : 25u) / 255u;
}

static void pc_step(uint32_t now)
{
    static uint32_t last;
    uint32_t dt = now - last, i;
    last = now;
    if (dt > 200u) dt = 200u;
    if (!C->freeze) pc_t += dt + dt * (uint32_t)pc_lv[NLAY] / 200u;
    for (i = 0; i <= NLAY; i++) pc_lv[i] += (clamp(sd_meter[i] * 7 / 4, 0, 255) - pc_lv[i]) / 2;
}

/* BLACK HOLE: a disc of light round it, a layer to each belt, and the disc's far side bent up over the top */
static void hole_disc(int front)
{
    for (uint32_t k = 0; k < 24u; k++) {
        int32_t a = 26 + (int32_t)k * 3, b = a * 2 / 11;
        uint32_t l = k * NLAY / 24u, rot = pc_t * 30u / (uint32_t)(a + 20), t;
        uint16_t ink = mix(K_BONE, INK[l], 8u + k * 22u / 23u);
        for (t = front ? 0u : 512u; t < (front ? 512u : 1024u); t += 5u) {
            uint32_t h = pc_hash(k << 8 | ((t + 1024u - (rot & 1023u)) >> 4 & 63u)) & 15u;
            int32_t lit = (int32_t)(pc_lit(l) * (9u + h) / 21u) - icos(t) * 5 / 256;       /* (the side coming at us brighter) */
            if (lit > 2) cv_rect(PX + icos(t) * a / 256, PY + isin(t) * b / 256, 2, 1, mix(K_BG, ink, (uint32_t)(lit > 32 ? 32 : lit)));
        }
    }
}
static void pic_hole(void)
{
    int32_t r;
    uint32_t t, lit = 12u + (uint32_t)pc_lv[NLAY] * 20u / 255u;
    hole_disc(0);
    ball(PX, PY, 20, 0);
    for (r = 20; r < 28; r++) for (t = 0; t < 1024u; t += 6u) {
        uint32_t h = pc_hash((uint32_t)r << 8 | ((t + pc_t / 6u) >> 5 & 31u)) & 7u, up = t >= 512u;
        uint32_t v = lit * (uint32_t)(29 - r) / 9u * (5u + h) / 12u;
        if (!up && r > 22) continue;
        cv_pset(PX + icos(t) * r / 256, PY + isin(t) * r / 256, mix(K_BG, mix(K_GOLD, INK[ui.sel], (uint32_t)(r - 20) * 3u), v));
    }
    for (t = 0; t < 1024u; t += 6u) cv_pset(PX + icos(t) * 19 / 256, PY + isin(t) * 19 / 256, K_BONE);
    hole_disc(1);
}

/* WORMHOLE: rings coming at us down a winding throat, each a layer's */
static void pic_worm(void)
{
    enum { SEG = 20, RINGS = 14 };
    int32_t px[SEG + 1], py[SEG + 1];
    uint32_t go = pc_t / 9u, first = go / 64u, have = 0;
    for (int32_t i = RINGS - 1; i >= 0; i--) {
        int32_t z = i * 64 + 64 - (int32_t)(go & 63u), r = 4340 / (z + 30), k;
        int32_t cx = PX + isin((uint32_t)z / 2u + pc_t / 20u) * z / 5120, cy = PY + isin((uint32_t)z / 2u + pc_t / 27u + 300u) * z / 14000;
        uint32_t l = (first + (uint32_t)i) & 3u, near = (uint32_t)(32 - z * 26 / 900);
        uint16_t ring = mix(K_BG, INK[l], (near + 8u > 32u ? 32u : near + 8u) * pc_lit(l) / 32u), spoke = mix(K_BG, K_ASH, 3u + near / 2u);
        r += r * pc_lv[l] / 900;
        if (i == RINGS - 1) ball(cx, cy, 3, mix(K_ASH, K_BONE, (uint32_t)pc_lv[NLAY] / 8u));
        for (k = 0; k <= SEG; k++) {
            uint32_t a = (uint32_t)(k * 1024 / SEG) + (uint32_t)z / 3u + pc_t / 40u;
            int32_t x = cx + icos(a) * r / 256, y = cy + isin(a) * r * 3 / 4 / 256;
            if (have && k < SEG) cv_line(px[k], py[k], x, y, spoke);
            if (k) {
                cv_line(px[k - 1], py[k - 1], x, y, ring);
                if (z < 420) cv_line(px[k - 1], py[k - 1] + 1, x, y + 1, ring);
                if (z < 160) cv_line(px[k - 1] + 1, py[k - 1], x + 1, y, ring);
            }
            px[k] = x; py[k] = y;        /* (this ring's, over the last one's) */
        }
        have = 1;
    }
}

/* SOLAR PROMINENCE: the sun's edge, and four loops of fire standing on it, a layer's each */
static void pic_flare(void)
{
    const uint16_t hot = RGB(255, 196, 70), red = RGB(190, 36, 10);
    int32_t y, x, i;
    for (y = 50; y < 90; y += 2) {
        int32_t half = pc_root(19600 - (190 - y) * (190 - y));
        for (x = PX - half; x < PX + half; x += 4) {
            int32_t v = isin((uint32_t)(x * 23 + y * 31) + pc_t / 14u) + isin((uint32_t)(x * 11 - y * 47 + 4096) - pc_t / 19u) + 512;
            int32_t edge = (19600 - (190 - y) * (190 - y) - (x - PX) * (x - PX)) / 260;      /* (its rim glows) */
            v = v * 20 / 1024 + (edge < 10 ? 12 - edge : 0);
            cv_rect(x, y, 4, 2, mix(red, hot, (uint32_t)clamp(v, 0, 32)));
        }
    }
    for (i = 0; i < NLAY; i++) {
        static const uint8_t AT[NLAY] = {34, 92, 150, 208};
        int32_t cx = AT[i], foot = 193 - pc_root(19600 - (cx - PX) * (cx - PX)), s;
        int32_t h = 12 + pc_lv[i] * 36 / 255;
        uint32_t t;
        for (s = 0; s < 5; s++) {
            int32_t w = 9 + s * 3 + isin(pc_t / 9u + (uint32_t)(i * 260 + s * 90)) * 3 / 256, hh = h - 8 + s * 3;
            int32_t lean = isin(pc_t / 13u + (uint32_t)i * 333u) * 6 / 256;
            for (t = 0; t <= 512u; t += 9u) {
                int32_t up = isin(t);
                uint32_t v = pc_hash((uint32_t)(i * 8 + s) << 8 | ((t - pc_t / 5u) >> 5 & 63u)) & 15u;
                cv_rect(cx + icos(t) * w / 256 + lean * up / 256, foot - up * hh / 256, 2, 2,
                        mix(K_BG, mix(hot, INK[i], (uint32_t)(10 + up * 20 / 256)), pc_lit((uint32_t)i) * (6u + v) / 21u));
            }
        }
    }
}

/* SATURN'S RINGS: close by; each layer one of the broad rings, fine ones inside it */
static void rings_half(int front)
{
    enum { N = 38 };
    for (int32_t x = 0; x < 240; x++) {
        int32_t dx = x - 88, k, was = 0, tilt = -dx / 8;
        for (k = 0; k < N; k++) {
            int32_t a = 36 + k * 2, y = pc_root(a * a - dx * dx) / 4;
            uint32_t l = (uint32_t)k * NLAY / N, h = pc_hash((uint32_t)k + 77u) % 12u, v = pc_lit(l) * (20u - h) / 20u;
            if (k && y > was && k != 19 && k != 20 && k != 9) {          /* (two gaps) */
                if (!front && dx > 0 && dx < 34) v /= 4u;               /* the planet's shadow */
                cv_rect(x, front ? PY + tilt + was : PY + tilt - y, 1, y - was, mix(K_BG, mix(INK[l], K_BONE, h), v));
            }
            was = y;
        }
    }
}
static void pic_rings(void)
{
    uint32_t i;
    rings_half(0);
    planet(88, WIN_Y + PY, 27, RGB(236, 200, 140), 1, 0);
    rings_half(1);
    for (i = 0; i < 26u; i++) {          /* ice, glinting as it goes round */
        uint32_t h = pc_hash(i + 5u), t = h + pc_t / (12u + i % 9u);
        int32_t a = 40 + (int32_t)(h >> 12) % 68, dx = icos(t) * a / 256, dy = isin(t) * a / 1024;
        if (dy < 0 && dx > -30 && dx < 34) continue;
        cv_rect(88 + dx, PY - dx / 8 + dy, 2, 1, K_BONE);
    }
}

/* WARP SPEED: the stars drawn out into lines, longer as it gets louder */
static void pic_warp(void)
{
    for (uint32_t i = 0; i < 110u; i++) {
        uint32_t h = pc_hash(i + 900u), l = i & 3u;
        int32_t sx = (int32_t)(h & 1023u) - 512, sy = (int32_t)(h >> 10 & 511u) - 256;
        int32_t z = (int32_t)(((h >> 19) + 8192u - (pc_t / 3u & 1023u)) & 1023u) + 16, z2 = z + 10 + z / 8 + pc_lv[l] * z / 400;
        int32_t x = PX + sx * 60 / z, y = PY + sy * 60 / z, x2 = PX + sx * 60 / z2, y2 = PY + sy * 60 / z2;
        uint32_t v = (uint32_t)(32 - z * 26 / 1040);
        if (x2 < 0 || x2 >= 240 || y2 < 0 || y2 >= 90 || (sx > -40 && sx < 40 && sy > -40 && sy < 40)) continue;
        cv_line(x2, y2, x, y, mix(K_BG, INK[l], v * (12u + pc_lit(l)) / 44u));
        if (z < 420) cv_line((x + x2) / 2, (y + y2) / 2, x, y, mix(INK[l], K_BONE, v * 3u / 4u));
    }
    for (int32_t r = 7; r > 0; r -= 2) ball(PX, PY, r, mix(K_BG, K_BONE, (uint32_t)((8 - r) * (2 + pc_lv[NLAY] / 90))));
}

/* GALAXY: four arms, a layer's each, turning */
static void pic_galaxy(void)
{
    uint32_t i, j;
    for (i = 0; i < NLAY; i++) for (j = 0; j < 170u; j++) {
        uint32_t h = pc_hash(i << 8 | j), t;
        int32_t r = 7 + (int32_t)j * 3 / 5, wide = 2 + r / 12, x, y;
        t = i * 256u + 4096u - (uint32_t)r * 7u + pc_t / 24u;
        x = PX + icos(t) * r / 256 + (int32_t)(h & 31u) * wide / 16 - wide;
        y = PY + isin(t) * r / 640 + (int32_t)(h >> 5 & 31u) * wide / 32 - wide / 2;
        cv_rect(x, y, h >> 10 & 1u ? 1 : 2, h >> 10 & 3u ? 1 : 2,
                mix(K_BG, h >> 12 & 7u ? mix(K_BONE, INK[i], (uint32_t)clamp(r / 2, 0, 32)) : K_BONE, pc_lit(i) * (20u + (h >> 16 & 15u)) / 35u));
    }
    for (int32_t r = 11; r > 0; r -= 2)
        for (int32_t y = -r / 2; y <= r / 2; y++) {
            int32_t w = pc_root(r * r - 4 * y * y);
            cv_rect(PX - w, PY + y, 2 * w + 1, 1, mix(K_BG, RGB(255, 236, 190), (uint32_t)((13 - r) * (12 + pc_lv[NLAY] / 16) / 12 + 3)));
        }
}

/* ECLIPSE: the sun behind a black moon, its corona the sound itself; a quarter of it to a layer */
static void pic_eclipse(void)
{
    uint32_t i;
    int32_t r = 23;
    for (i = 0; i < 256u; i++) {
        uint32_t t = i * 4u, l = i / 64u, h = pc_hash(i / 3u) & 15u;
        int32_t s = sd_scope[i * SCOPE_N / 256u], len, m;
        s = s < 0 ? -s : s;
        len = 5 + (int32_t)h * (20 + pc_lv[l]) / 200 + s * 30 / 127 + pc_lv[l] / 14 + isin(pc_t / 7u + i * 60u) * 2 / 256;
        m = r + len / 2;
        cv_line(PX + icos(t) * m / 256, PY + isin(t) * m / 256, PX + icos(t) * (r + len) / 256, PY + isin(t) * (r + len) / 256, mix(K_BG, INK[l], pc_lit(l) * 5u / 8u));
        cv_line(PX + icos(t) * r / 256, PY + isin(t) * r / 256, PX + icos(t) * m / 256, PY + isin(t) * m / 256, mix(INK[l], K_BONE, 8u + pc_lit(l) / 2u));
    }
    ball(PX, PY, r, 0);
    for (i = 0; i < 1024u; i += 6u) cv_pset(PX + icos(i) * r / 256, PY + isin(i) * r / 256, K_BONE);
    i = pc_t / 60u + 700u;               /* the last bead of light */
    ball(PX + icos(i) * r / 256, PY + isin(i) * r / 256, 2 + pc_lv[NLAY] / 100, K_BONE);
}

/* PULSAR: a small star, its field in loops (a layer's each), two beams sweeping, a ring thrown off at every beat */
static void pic_pulsar(void)
{
    static uint8_t seen;
    static uint32_t from;
    uint32_t i, t, a = pc_t / 4u;
    int32_t k, d;
    if (seen != sd_beat) { seen = sd_beat; from = pc_t; }
    d = (int32_t)(pc_t - from) / 7;
    if (d < 120 && pc_lv[NLAY] > 6) for (t = 0; t < 1024u; t += 5u)
        cv_pset(PX + icos(t) * (8 + d) / 256, PY + isin(t) * (8 + d) / 256, mix(K_BONE, K_BG, (uint32_t)(8 + d * 24 / 120)));
    for (i = 0; i < NLAY; i++) for (t = 0; t < 512u; t += 5u) {
        int32_t R = 26 + (int32_t)i * 23 + pc_lv[i] * 8 / 255, s = isin(t), r = R * s / 256 * s / 256, x = r * s / 256, y = r * icos(t) / 256;
        uint32_t v = pc_hash(i << 8 | ((t + pc_t / 8u) >> 5 & 31u)) & 15u;
        uint16_t c = mix(K_BG, INK[i], pc_lit(i) * (8u + v) / 23u);
        cv_rect(PX + x, PY + y, 2, 1, c);
        cv_rect(PX - x - 1, PY - y, 2, 1, c);
    }
    for (k = -5; k <= 5; k++) {
        uint32_t b = a + (uint32_t)(k * 5 + 1024), v = (uint32_t)(26 - (k < 0 ? -k : k) * 4);
        uint16_t c = mix(K_BG, mix(K_BONE, INK[ui.sel], 14), v * (10u + (uint32_t)pc_lv[NLAY] / 12u) / 32u);
        cv_line(PX, PY, PX + icos(b) * 130 / 256, PY + isin(b) * 130 / 256, c);
        cv_line(PX, PY, PX - icos(b) * 130 / 256, PY - isin(b) * 130 / 256, c);
    }
    for (k = 9; k > 3; k -= 2) ball(PX, PY, k, mix(K_BG, K_BONE, (uint32_t)(32 - k * 2)));
    ball(PX, PY, 4, K_BONE);
}

static int picture(uint32_t now)         /* the scene's; 0: the worlds, which app.c draws */
{
    uint32_t i;
    pc_step(now);
    switch (PICTURE[st.b.cur % NSCENE]) {
    case PC_HOLE: pic_hole(); break;
    case PC_WORM: pic_worm(); break;
    case PC_FLARE: pic_flare(); break;
    case PC_RINGS: pic_rings(); break;
    case PC_WARP: pic_warp(); break;
    case PC_GALAXY: pic_galaxy(); break;
    case PC_ECLIPSE: pic_eclipse(); break;
    case PC_PULSAR: pic_pulsar(); break;
    default: return 0;
    }
    for (i = 0; i < NLAY; i++) {         /* the layers along the bottom: the selected one marked as under its world */
        int32_t cx = 33 + (int32_t)i * 58;
        if (i == ui.sel) { cv_rect(cx - 11, 81, 23, 6, K_BG); cv_rect(cx - 9, 84, 19, 2, INK[i]); cv_rect(cx, 81, 1, 3, INK[i]); }
        else { cv_rect(cx - 5, 83, 11, 4, K_BG); cv_rect(cx - 3, 84, 7, 2, mix(K_BG, INK[i], C->s.L[i].on ? 22u : 8u)); }
    }
    return 1;
}
