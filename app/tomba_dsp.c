/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 pourover */
/* TOMBA-1 engine. See tomba_dsp.h for the signal flow.
 *
 * Everything runs at 22.05 kHz (half the codec's rate) and is lifted to 44.1 kHz at the very end: the room keeps
 * nothing above ~1 kHz, so the top octave costs CPU and buys nothing. The memory loop runs at 11.025 kHz.
 *
 * Built two ways:
 *   firmware: an fm1-base o2 unit (fm1.toml o2 = ["tomba_dsp.c"]); big buffers go in the .pool RAM region
 *   Mac test: cc -DTB_STANDALONE tools/render.c (tools/render.c includes this file) */
#include "tomba_dsp.h"
#ifdef TB_STANDALONE
#define TB_POOL
#else
#include "plat.h"
#define TB_POOL PLAT_POOL
#endif

#define FS 22050.0f                  /* the engine's rate */
#define BLK 32u                      /* control block: coefficients, envelopes, LFOs every 1.45 ms */
#define MEM_FS 11025.0f
#define MEM_SEC 7                    /* (10 before the delay: its 1.5 s line took the other 3 s's 66 KB) */
#define MEM_N (MEM_SEC * 11025)      /* 77,175 int16 = 151 KB of pool */

/* ------------------------------------------------------------------------------------------------- math --- */
typedef union { float f; uint32_t u; } fb_t;
static inline float fabs_(float x) { fb_t b; b.f = x; b.u &= 0x7FFFFFFFu; return b.f; }
static inline float floor_(float x) { int32_t i = (int32_t)x; return (float)(i - (x < (float)i)); }
static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline float minf(float a, float b) { return a < b ? a : b; }
static inline float maxf(float a, float b) { return a > b ? a : b; }

static inline float exp2_(float x)   /* 2^x, ~1e-7 relative */
{
    float fl, f, p;
    int32_t i;
    fb_t b;
    if (x < -126.0f)
        return 0.0f;
    if (x > 126.0f)
        x = 126.0f;
    fl = floor_(x);
    f = x - fl;
    i = (int32_t)fl;
    p = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
    b.f = p;
    b.u += (uint32_t)i << 23;
    return b.f;
}

static inline float log2_(float x)   /* x > 0 */
{
    fb_t b;
    int32_t e;
    float m, t, t2;
    b.f = x;
    e = (int32_t)((b.u >> 23) & 255u) - 127;
    b.u = (b.u & 0x007FFFFFu) | 0x3F800000u;
    m = b.f;                                   /* [1, 2) */
    t = (m - 1.0f) / (m + 1.0f);
    t2 = t * t;
    return (float)e + t * (2.8853901f + t2 * (0.96179669f + t2 * (0.57707801f + t2 * 0.41219858f)));
}

static inline float db2lin(float db) { return exp2_(db * 0.16609640f); }
static inline float lin2db(float x) { return 6.0205999f * log2_(maxf(x, 1e-9f)); }

static inline float sin_turns(float x)        /* sin(2 pi x), any x */
{
    float y, y2;
    x -= floor_(x + 0.5f);                    /* [-0.5, 0.5) */
    if (x > 0.25f)
        x = 0.5f - x;
    else if (x < -0.25f)
        x = -0.5f - x;
    y = x * 6.2831853f;
    y2 = y * y;
    return y * (1.0f + y2 * (-0.16666667f + y2 * (0.0083333331f + y2 * (-0.00019840874f + y2 * 2.7525562e-6f))));
}
static inline float cos_turns(float x) { return sin_turns(x + 0.25f); }

/* one pole toward a target over tau seconds, per step of `step` samples */
static float pole(float tau, float step) { return 1.0f - exp2_(-1.4426950f * step / (tau * FS)); }

/* ---------------------------------------------------------------------------------------- the PRNGs --- */
/* the gesture: mulberry32, exactly Tomba's, so seed + macros = the same gesture */
static uint32_t rng_a;
static float rnd(void)
{
    uint32_t t;
    rng_a += 0x6D2B79F5u;
    t = rng_a;
    t = (t ^ (t >> 15)) * (rng_a | 1u);
    t ^= t + (t ^ (t >> 7)) * (t | 61u);
    return (float)((t ^ (t >> 14)) >> 8) * (1.0f / 16777216.0f);
}
/* the weather: drones re-roll on every summon and must never repeat (Tomba used Math.random for them) */
static uint32_t wx = 0x2545F491u;
static float wrnd(void)
{
    wx ^= wx << 13;
    wx ^= wx >> 17;
    wx ^= wx << 5;
    return (float)(wx >> 8) * (1.0f / 16777216.0f);
}

/* ------------------------------------------------------------------------------------------- biquad --- */
typedef struct { float b0, b1, b2, a1, a2, x1[2], x2[2], y1[2], y2[2]; } bq_t;
/* RBJ lowpass, Q given in dB as Web Audio's BiquadFilterNode reads it */
static void bq_lowpass(bq_t *f, float hz, float q_db)
{
    float w = clampf(hz / FS, 0.0005f, 0.49f);
    float s = sin_turns(w), c = cos_turns(w);
    float q = db2lin(q_db), al = s / (2.0f * q), a0 = 1.0f + al, inv = 1.0f / a0;
    f->b0 = (1.0f - c) * 0.5f * inv;
    f->b1 = (1.0f - c) * inv;
    f->b2 = f->b0;
    f->a1 = -2.0f * c * inv;
    f->a2 = (1.0f - al) * inv;
}
static void bq_highpass(bq_t *f, float hz, float q)   /* RBJ highpass, Q as a ratio */
{
    float w = clampf(hz / FS, 0.0005f, 0.49f);
    float s = sin_turns(w), c = cos_turns(w);
    float al = s / (2.0f * q), inv = 1.0f / (1.0f + al);
    f->b0 = (1.0f + c) * 0.5f * inv;
    f->b1 = -(1.0f + c) * inv;
    f->b2 = f->b0;
    f->a1 = -2.0f * c * inv;
    f->a2 = (1.0f - al) * inv;
}
static inline float bq_run(bq_t *f, int ch, float x)
{
    float y = f->b0 * x + f->b1 * f->x1[ch] + f->b2 * f->x2[ch] - f->a1 * f->y1[ch] - f->a2 * f->y2[ch] + 1e-18f;
    f->x2[ch] = f->x1[ch];
    f->x1[ch] = x;
    f->y2[ch] = f->y1[ch];
    f->y1[ch] = y;
    return y;
}

/* --------------------------------------------------------------------------------------------- state --- */
static tb_macros_t mac = {0.89f, 0.71f, 1.62f, 0.35f, 20.0f};
static float color;                  /* 0 = pure sines; 1 = Tomba's own triangles and saws, built from sines */
static float keep = 0.6f;            /* how much of each lap the memory keeps */
static float keep_in = 0.8f;         /* sqrt(1 - keep^2): what a lap adds, so the loop's level holds steady */
static float env_att = 5.0f, env_len = 30.0f, env_spread = 0.1f, env_rel = 1.5f;   /* the notes */
static uint8_t keys_mode;            /* TB_KEYS_ONESHOT */
static float drone_lvl = 1.0f;
static float morph_s = 20.0f, swell_s = 4.0f, fade_s = 6.0f;   /* MORPH, SWELL, FADE */
static float evolve = 0.5f, ev_speed = 1.0f, k_vgain;
static float ev_base;                /* the drone's key part (Hz, unweathered): EVOLVE's moves are chord tones of it */
static uint32_t ev_next;             /* blocks to EVOLVE's next move */
static uint8_t ev_kind;
static uint32_t morph_at, morph_n;   /* the last morph: when (engine samples), how long (blocks); 0 none */
static int16_t morph_from = -1;
static volatile int16_t drone_note = -1;   /* the note that set the sounding drone; -1: none (the next note sets it) */
static int16_t drone_last = -1;      /* ...and the last one, for HOME */
static uint8_t drone_kind;           /* TB_DRONE_FIFTH */
static float beat_pos;               /* 0..1 within the beat (a quarter): the pump's and the pulse's */
static uint32_t beats;               /* beats so far */
static int clocked(void);
static volatile uint8_t playing = 1, frozen;
static uint8_t muted;
static uint32_t frames;              /* engine samples since boot */
static uint32_t ctl;                 /* samples into the control block */

/* ---------------------------------------------------------------------------------------- pad voices --- */
#define NV 24                         /* 5 for the drone, 19 for notes ringing over each other */
#define NP 5                          /* partials: harmonics 1..5, each a sine */
typedef struct {
    float c[NP], s[NP], kc[NP], ks[NP], amp[NP], damp[NP];
    float recipe[NP];                /* partial levels at COLOR 1, after the drone's lowpass */
    float f0, gain, vel, level, target, att, rel, pl, pr;
    float lfo[NP + 1], lfo_inc[NP + 1];   /* NP partial breaths (0 = the fundamental's), one pitch wander */
    float l0;                        /* a one-shot: the level its swell starts from (a retrigger is seamless) */
    float gain_t;                    /* the gain it glides to (a shared note keeps sounding through a morph) */
    float ev[2], ev_inc[2], pan0;    /* EVOLVE: two slow phases (17..53 s, 29..83 s) and the pan it started at */
    float next, next_k;              /* after WAIT blocks the target becomes NEXT, approached by NEXT_K */
    float shown;                     /* its level with EVOLVE's share, for the screen */
    uint32_t wait;
    uint8_t role;                    /* a drone part: 0 the floor, 1 the key, 2.. above */
    uint8_t wave;                    /* W_*: a part EVOLVE moves keeps its wave and light */
    float lpf;
    uint32_t t, att_n, hold_n, dec_n;   /* ...its blocks so far, of swell, of hold, of fade */
    int16_t note;                    /* MIDI note, -1 for a drone voice */
    uint8_t on, drone, np;           /* np: partials worth computing this block */
    uint8_t os;                      /* 1: a one-shot (its own envelope); 2: dropping (a raised-cosine fade from
                                      * l0 over dec_n blocks); 0: toward target (drone, HOLD) */
} voice_t;
static voice_t vo[NV];

enum { W_SIN, W_TRI, W_SAW };
static const float RECIPE[3][NP] = {
    {1.0f, 0.0f, 0.0f, 0.0f, 0.0f},
    {1.0f, 0.0f, 1.0f / 9.0f, 0.0f, 1.0f / 25.0f},       /* a triangle's odd harmonics */
    {1.0f, 1.0f / 2.0f, 1.0f / 3.0f, 1.0f / 4.0f, 1.0f / 5.0f},
};
/* the drones, on A3 (each is moved to the key that sets it). FIFTH, deep: the key an octave down and a fifth above
 * that, with the octave under it for a floor and the key itself (and its fifth) on top; then Tomba's three, note for
 * note, two octaves under the key. g: each voice's share */
static const struct { float f[5]; uint8_t w[5]; float g[5]; float lp, level; } DRONE[4] = {
    {{55.0f, 110.0f, 165.0f, 220.0f, 330.0f}, {W_TRI, W_TRI, W_TRI, W_TRI, W_SIN}, {1.0f, 1.0f, 0.85f, 0.6f, 0.4f},
     2600.0f, 0.19f},                                                                                      /* fifth */
    {{27.5f, 41.25f, 55.0f, 82.5f, 110.0f}, {W_TRI, W_SIN, W_TRI, W_SIN, W_TRI}, {1, 1, 1, 1, 1}, 380.0f, 0.22f},      /* low warm pad */
    {{55.0f, 82.5f, 123.75f, 185.63f, 278.44f}, {W_TRI, W_SAW, W_TRI, W_TRI, W_SIN}, {1, 1, 1, 1, 1}, 1100.0f, 0.15f},  /* fifths */
    {{55.0f, 55.3f, 82.5f, 110.4f, 165.0f}, {W_SAW, W_TRI, W_SAW, W_TRI, W_SAW}, {1, 1, 1, 1, 1}, 900.0f, 0.16f},     /* cluster */
};
#define KEY_GAIN 0.07f
#define PAD_TRIM 3.0f                 /* +9.5 dB after the memory: the boot room at about -20 dBFS, peaks near -5 */

static float lp_mag(float f, float fc)  /* |H| of a 12 dB/oct lowpass, Web Audio's default Q (1 dB) */
{
    float x = f / fc, q = 1.1220185f, a = 1.0f - x * x, b = x / q;
    float m2 = a * a + b * b;
    return 1.0f / (m2 > 1e-12f ? (float)exp2_(0.5f * log2_(m2)) : 1e-6f);
}

static voice_t *voice_alloc(void)
{
    voice_t *best = 0;
    uint32_t i;
    for (i = 0; i < NV; i++)
        if (!vo[i].on)
            return &vo[i];
    for (i = 0; i < NV; i++)                 /* a voice on its way out, the quietest */
        if (vo[i].target == 0.0f && !vo[i].wait && (!best || vo[i].level < best->level))
            best = &vo[i];
    if (best)
        return best;
    for (i = 0; i < NV; i++)                 /* else the quietest key voice */
        if (!vo[i].drone && (!best || vo[i].level < best->level))
            best = &vo[i];
    return best ? best : &vo[0];
}

static void voice_start(voice_t *v, float f0, const float *recipe, float lp, float gain, float pan, int note,
                        int drone, float att, float rel)
{
    uint32_t j;
    float th = (pan + 1.0f) * 0.125f;        /* equal-power pan, in turns */
    v->on = 1;
    v->os = 0;
    v->drone = (uint8_t)drone;
    v->note = (int16_t)note;
    v->f0 = f0;
    v->gain = v->gain_t = gain;
    v->pan0 = pan;
    v->wait = 0;
    v->role = 0;
    v->vel = 1.0f;
    v->target = 1.0f;
    v->att = pole(att, (float)BLK);
    v->rel = pole(rel, (float)BLK);
    v->pl = cos_turns(th);
    v->pr = sin_turns(th);
    for (j = 0; j < NP; j++) {
        float fj = f0 * (float)(j + 1);
        v->recipe[j] = recipe[j] * (lp > 0.0f ? lp_mag(fj, lp) : 1.0f);
        if (v->level == 0.0f) {              /* a fresh voice: random phases (a stolen one keeps its own) */
            float ph = wrnd();
            v->c[j] = cos_turns(ph);
            v->s[j] = sin_turns(ph);
            v->amp[j] = 0.0f;
        }
    }
    for (j = 0; j <= NP; j++) {              /* breaths 9..37 s, the wander 23..61 s */
        float per = j < NP ? 9.0f + wrnd() * 28.0f : 23.0f + wrnd() * 38.0f;
        v->lfo[j] = wrnd();
        v->lfo_inc[j] = (float)BLK / (per * FS);
    }
    for (j = 0; j < 2u; j++) {               /* EVOLVE's two: 17..53 s and 29..83 s, never in step */
        float per = j ? 29.0f + wrnd() * 54.0f : 17.0f + wrnd() * 36.0f;
        v->ev[j] = wrnd();
        v->ev_inc[j] = (float)BLK / (per * FS);
    }
}

/* a drone's five parts on this root (semitones from A3): pitch, wave, level, pan; re-rolled a little every time */
static void drone_chord(int kind, int root, float *f, float *g, float *pan, float *lp)
{
    uint32_t k;
    float tr = exp2_((float)root / 12.0f);
    wx ^= frames * 2654435761u + 0x9E3779B9u;  /* the summon's moment stirs the weather */
    if (!wx)
        wx = 1;
    *lp = DRONE[kind].lp * (0.85f + wrnd() * 0.3f);   /* +-15 % filter wander per summon: same drone, other light */
    for (k = 0; k < 5u; k++) {
        float det = 1.0f + (wrnd() * 2.0f - 1.0f) * 0.004f;   /* +-0.4 %: the beating moves every summon */
        f[k] = DRONE[kind].f[k] * tr * det;
        g[k] = DRONE[kind].level / 5.0f * DRONE[kind].g[k] * (0.8f + wrnd() * 0.4f);   /* +-20 %: it re-voices */
        pan[k] = ((float)k / 2.0f - 1.0f) * 0.25f;
    }
}

static void drone_now(int kind, int root)    /* from nothing: every part swells in over SWELL */
{
    uint32_t i, k;
    float f[5], g[5], pan[5], lp;
    for (i = 0; i < NV; i++)                 /* the old drone lets go */
        if (vo[i].on && vo[i].drone) {
            vo[i].target = 0.0f;
            vo[i].wait = 0;
        }
    morph_n = 0;
    if (kind < 0 || kind >= TB_DRONE_NONE)
        return;
    drone_chord(kind, root, f, g, pan, &lp);
    for (k = 0; k < 5u; k++) {
        voice_t *v = voice_alloc();
        voice_start(v, f[k], RECIPE[DRONE[kind].w[k]], lp, g[k], pan[k], -1, 1, swell_s, fade_s);
        v->role = (uint8_t)k;
        v->wave = DRONE[kind].w[k];
        v->lpf = lp;
    }
    ev_base = DRONE[kind].f[0] * exp2_((float)root / 12.0f) * 2.0f;
    ev_kind = (uint8_t)kind;
}

/* to a new key (or kind) over MORPH: a note both chords share keeps sounding; the others cross over one at a time,
 * the old ones leaving through the first half, the new ones arriving from 15 % to 65 % in, each over about a third */
static void drone_morph(int kind, int root)
{
    uint32_t i, k, T = (uint32_t)(morph_s * FS / (float)BLK) + 1u;
    float f[5], g[5], pan[5], lp, kk = pole(0.12f * morph_s, (float)BLK);
    uint8_t taken[NV], kept[5];
    drone_chord(kind, root, f, g, pan, &lp);
    for (i = 0; i < NV; i++) {
        voice_t *v = &vo[i];
        taken[i] = 0;
        if (!v->on || !v->drone || !v->wait)
            continue;
        if (v->next > 0.0f && v->level < 1e-4f) {   /* still waiting to come in: it never will */
            v->on = 0;
            v->level = 0.0f;
            for (k = 0; k < NP; k++)
                v->amp[k] = v->damp[k] = 0.0f;
        } else {                              /* coming in already, or waiting to leave: it leaves now */
            v->wait = 0;
            v->target = 0.0f;
            v->rel = kk;
        }
    }
    for (k = 0; k < 5u; k++) {               /* the notes both share */
        kept[k] = 0;
        for (i = 0; i < NV; i++) {
            voice_t *v = &vo[i];
            float r;
            if (!v->on || !v->drone || v->target <= 0.0f || taken[i])
                continue;
            r = v->f0 / f[k];
            if (r > 0.988f && r < 1.012f) {  /* (within 20 cents: the weather's +-0.4 % twice) */
                taken[i] = kept[k] = 1;
                v->gain_t = g[k];
                v->role = (uint8_t)k;
                break;
            }
        }
    }
    for (i = 0; i < NV; i++) {               /* the rest of the old leave, one at a time */
        voice_t *v = &vo[i];
        if (v->on && v->drone && v->target > 0.0f && !taken[i]) {
            v->wait = 1u + (uint32_t)(wrnd() * 0.5f * (float)T);
            v->next = 0.0f;
            v->next_k = kk;
        }
    }
    for (k = 0; k < 5u; k++) {               /* the new arrive, one at a time */
        voice_t *v;
        if (kept[k])
            continue;
        v = voice_alloc();
        voice_start(v, f[k], RECIPE[DRONE[kind].w[k]], lp, g[k], pan[k], -1, 1, swell_s, fade_s);
        v->role = (uint8_t)k;
        v->wave = DRONE[kind].w[k];
        v->lpf = lp;
        v->target = 0.0f;
        v->wait = 1u + (uint32_t)((0.15f + 0.5f * wrnd()) * (float)T);
        v->next = 1.0f;
        v->next_k = kk;
    }
    morph_at = frames;
    morph_n = T;
    ev_base = DRONE[kind].f[0] * exp2_((float)root / 12.0f) * 2.0f;
    ev_kind = (uint8_t)kind;
    ev_next = T + (uint32_t)(10.0f * FS / (float)BLK);   /* (no move until it has arrived) */
}

/* EVOLVE's move: one of the parts above the key goes, and another tone of the chord comes in its place (the octave,
 * the fifth, the ninth, the twelfth, two octaves), each over about 8 s (SPEED faster or slower). The floor and the
 * key stay. How often: every 20 s at EVOLVE 100 %, 50 s at 50 %, never at 0 (SPEED faster or slower) */
static void evolve_move(void)
{
    static const float POOL[5] = {1.5f, 2.0f, 2.25f, 3.0f, 4.0f};
    voice_t *old = 0, *v;
    uint32_t i, n = 0, k, j, tries;
    float kk = pole(2.7f / ev_speed, (float)BLK), f = 0.0f;
    for (i = 0; i < NV; i++)                 /* a part above the key, sounding, not on its way anywhere */
        if (vo[i].on && vo[i].drone && vo[i].role >= 2u && vo[i].target > 0.0f && !vo[i].wait && vo[i].level > 0.5f &&
            wrnd() * (float)(++n) < 1.0f)
            old = &vo[i];
    if (!old || ev_base <= 0.0f)
        return;
    for (tries = 0; tries < 8u && f == 0.0f; tries++) {   /* a tone of the chord not sounding already */
        float c = ev_base * POOL[(uint32_t)(wrnd() * 5.0f) % 5u];
        f = c;
        for (j = 0; j < NV; j++)
            if (vo[j].on && vo[j].drone && vo[j].target > 0.0f && vo[j].f0 / c > 0.97f && vo[j].f0 / c < 1.03f)
                f = 0.0f;
        if (c > 1500.0f)
            f = 0.0f;
    }
    if (f == 0.0f)
        return;
    v = voice_alloc();
    if (v == old)
        return;
    k = old->role;
    voice_start(v, f * (1.0f + (wrnd() * 2.0f - 1.0f) * 0.004f), RECIPE[old->wave], old->lpf,
                old->gain_t * minf(1.0f, exp2_(0.5f * log2_(old->f0 / f))), old->pan0, -1, 1, swell_s, fade_s);
    v->role = (uint8_t)k;
    v->wave = old->wave;
    v->lpf = old->lpf;
    v->att = kk;
    old->target = 0.0f;
    old->rel = kk;
}

/* the drone lets go (6 s release); the next note sets a new one */
static void drone_let_go_now(void)
{
    uint32_t i;
    float k = pole(fade_s, (float)BLK);
    for (i = 0; i < NV; i++)
        if (vo[i].on && vo[i].drone) {
            vo[i].target = 0.0f;
            vo[i].wait = 0;
            vo[i].rel = k;
        }
    drone_note = -1;
    morph_n = 0;
}

static void drone_set_now(int kind, int note)   /* a drone on this note: its pitch two octaves down (A3 -> Tomba's) */
{
    if (kind < 0 || kind >= TB_DRONE_NONE) {
        drone_let_go_now();
        return;
    }
    if (drone_note >= 0) {                    /* sounding: it moves there over MORPH */
        morph_from = drone_note;
        drone_morph(kind, note - 57);
    } else {
        if (!clocked())
            beat_pos = 0.9999f;               /* a drone from nothing: the pulse's first beat with it */
        drone_now(kind, note - 57);
    }
    drone_note = drone_last = (int16_t)note;
}

static void drop_now(voice_t *v)             /* fade to nothing over DROP, from where it is */
{
    v->os = 2;
    v->t = 0;
    v->l0 = v->level;
    v->target = 0.0f;                         /* (on its way out: voice_alloc takes these first) */
    v->dec_n = (uint32_t)(env_rel * FS / (float)BLK) + 1u;
}

static void note_on_now(int note, float vel)
{
    uint32_t i;
    voice_t *v = 0;
    float pan = clampf((float)(note - 65) / 40.0f, -0.4f, 0.4f), prod, nv;
    if (keys_mode == TB_KEYS_CENTER) {       /* every key is the key: the drone goes there; its own key lets it go */
        (void)vel;
        if (drone_kind >= TB_DRONE_NONE)
            return;
        if (note == drone_note)
            drone_let_go_now();
        else
            drone_set_now(drone_kind, note);
        return;
    }
    if (drone_kind < TB_DRONE_NONE) {
        if (drone_note < 0) {                /* the first key: the drone, nothing else */
            drone_set_now(drone_kind, note);
            return;
        }
        if (note == drone_note) {            /* the drone's key again: it lets go (the next key sets a new one) */
            drone_let_go_now();
            return;
        }
    }
    for (i = 0; i < NV; i++)                 /* the same note still sounding */
        if (vo[i].on && !vo[i].drone && vo[i].note == note)
            v = &vo[i];
    /* played again while it sounds, it drops: held (HOLD), or a one-shot still swelling or above -16 dB. A one-shot
     * fading near its end is struck again instead */
    if (v && v->os != 2 && v->target > 0.0f && (v->os != 1 || v->t < v->att_n || v->level >= 0.15f)) {
        drop_now(v);
        return;
    }
    if (!v)
        v = voice_alloc();
    prod = v->level * v->vel;                /* what it sounds at now: the new note picks up from there */
    voice_start(v, 440.0f * exp2_((float)(note - 69) / 12.0f), RECIPE[W_TRI], 1400.0f, KEY_GAIN, pan, note, 0,
                env_att, env_rel);
    nv = 0.35f + 0.65f * clampf(vel, 0.0f, 1.0f);
    v->vel = nv;
    v->level = minf(prod / nv, 1.0f);
    if (keys_mode == TB_KEYS_ONESHOT) {      /* swell over ATTACK, hold, fade to nothing over the last third of
                                              * LENGTH (+-SPREAD): it comes in for its length */
        float len = env_len * (1.0f + env_spread * (wrnd() * 2.0f - 1.0f)), att = minf(env_att, 0.6f * len);
        float fade = minf(0.35f * len, len - att);
        v->os = 1;
        v->t = 0;
        v->l0 = v->level;
        v->att_n = (uint32_t)(att * FS / (float)BLK) + 1u;
        v->hold_n = (uint32_t)((len - att - fade) * FS / (float)BLK);
        v->dec_n = (uint32_t)(fade * FS / (float)BLK) + 1u;
    }
}

static void all_off_now(void)                /* every note drops over DROP; the drone stays */
{
    uint32_t i;
    for (i = 0; i < NV; i++)
        if (vo[i].on && !vo[i].drone && vo[i].os != 2)
            drop_now(&vo[i]);
}

/* the memory's clearing: 1 the cloud fading out, 2 zeroing the loop a piece a block, then the cloud back */
static float g_gate;                 /* (the pause gate, below) */
static float kick_gate, kick_amp;    /* (the pulse, below) */
static uint8_t clr_state;
static uint32_t clr_pos, clr_wait;
static float clr_g = 1.0f, k_clr;

static void start_over_now(void)             /* everything goes: the drone, the notes, the memory. The room rings out */
{
    uint32_t i, j;
    float k = pole(0.6f, (float)BLK);        /* (about 2 s to nothing) */
    int now = !playing && g_gate < 0.01f;    /* paused and silent already: at once */
    for (i = 0; i < NV; i++) {
        voice_t *v = &vo[i];
        if (!v->on)
            continue;
        if (now || v->level < 1e-4f) {
            v->on = 0;
            v->level = v->target = 0.0f;
            v->wait = 0;
            for (j = 0; j < NP; j++)
                v->amp[j] = v->damp[j] = 0.0f;
            continue;
        }
        v->os = 0;
        v->wait = 0;
        v->target = 0.0f;
        v->rel = k;
    }
    drone_note = -1;
    morph_n = 0;
    kick_gate = 0.0f;                         /* the pulse stops (its last beat rings out) */
    if (now)
        kick_amp = 0.0f;
    clr_state = now ? 2u : 1u;
    clr_pos = 0;
    clr_wait = now ? 0u : (uint32_t)(4.0f * FS / (float)BLK);   /* (the drone is at -58 dB by then) */
    if (now)
        clr_g = 0.0f;
}

/* two single-producer queues, both drained at the top of a control block: 0 the main loop's, 1 the render's */
enum { EV_ON, EV_ALLOFF, EV_DRONE, EV_SHAPE, EV_LETGO, EV_AGAIN, EV_CLEAR, EV_THUNDER };
static void thunder_go(float d);
typedef struct { uint8_t type, a; int8_t b; uint8_t vel; } ev_t;
#define NQ 64u
static ev_t evq[2][NQ];
static volatile uint8_t evh[2], evt[2];
static void post(uint32_t q, uint8_t type, int a, int b, int vel)
{
    ev_t *e;
    if ((uint8_t)(evh[q] - evt[q]) >= NQ)
        return;                                 /* (full: 64 events in 1.45 ms; dropped) */
    e = &evq[q][evh[q] % NQ];
    e->type = type;
    e->a = (uint8_t)a;
    e->b = (int8_t)b;
    e->vel = (uint8_t)vel;
    evh[q]++;                                    /* published last */
}
static void drain(void)
{
    uint32_t q;
    for (q = 0; q < 2u; q++)
        while (evt[q] != evh[q]) {
            ev_t e = evq[q][evt[q] % NQ];
            if (e.type == EV_ON)
                note_on_now(e.a, (float)e.vel / 127.0f);
            else if (e.type == EV_ALLOFF)
                all_off_now();
            else if (e.type == EV_DRONE) {
                if (e.a < TB_DRONE_NONE)
                    drone_kind = e.a;
                drone_set_now(e.a, 57 + e.b);
            }
            else if (e.type == EV_SHAPE) {           /* a sounding drone re-voices; NONE lets it go */
                drone_kind = e.a;
                if (e.a >= TB_DRONE_NONE)
                    drone_let_go_now();
                else if (drone_note >= 0)
                    drone_set_now(e.a, drone_note);
            } else if (e.type == EV_LETGO)
                drone_let_go_now();
            else if (e.type == EV_CLEAR)
                start_over_now();
            else if (e.type == EV_THUNDER)
                thunder_go(1.0f - (float)e.vel / 127.0f);
            else if (drone_last >= 0 && drone_kind < TB_DRONE_NONE)   /* EV_AGAIN */
                drone_set_now(drone_kind, drone_last);
            evt[q]++;
        }
}
void tb_drone(int kind, int root) { post(0, EV_DRONE, kind, root, 0); }
void tb_drone_shape(int kind) { post(0, EV_SHAPE, kind, 0, 0); }
void tb_drone_let_go(void) { post(0, EV_LETGO, 0, 0, 0); }
void tb_drone_again(void) { post(0, EV_AGAIN, 0, 0, 0); }
int tb_drone_note(void) { return drone_note; }
void tb_note_on(int note, float vel) { post(0, EV_ON, note, 0, (int)(clampf(vel, 0.0f, 1.0f) * 127.0f + 0.5f)); }
void tb_note_off(int note) { (void)note; }
void tb_all_off(void) { post(0, EV_ALLOFF, 0, 0, 0); }
void tb_start_over(void) { post(0, EV_CLEAR, 0, 0, 0); }
void tb_thunder(float near) { post(0, EV_THUNDER, 0, 0, (int)(clampf(near, 0.0f, 1.0f) * 127.0f + 0.5f)); }

/* ---------------------------------------------------------------------------------------------- pump --- */
/* A sidechain duck on the drone alone: down at every step (1/4, 1/8, 1/16), back over SHAPE of it. The steps come
 * from MIDI clock while it arrives (24 a beat; Start puts the next one on the downbeat), else from TEMPO. */
static float pump_depth, pump_bpm = 90.0f, pump_shape = 0.6f;
static uint8_t pump_rate = 1;
static float pump_ph;                /* 0..1 within the step */
static float pump_t = 1.0f, pump_g = 1.0f, k_pump;   /* the block's target, the gain eased toward it per sample */
static uint32_t clk_n, clk_at, clk_until, clk_mark, clk_mark_n;   /* ticks since Start; times in engine samples */
static float clk_spt;                /* engine samples per tick, measured over each beat */
static int clocked(void) { return (int32_t)(clk_until - frames) > 0; }
static uint32_t beat_at;             /* when the last beat fired */
#define BEAT_GAP ((uint32_t)(0.1f * FS))
static void kick_hit(void);

void tb_midi(uint8_t st, uint8_t d1, uint8_t d2)   /* the render context */
{
    if (st == 0xF8u) {                        /* clock */
        if (!clocked()) {                     /* after a silence: count afresh */
            clk_mark = frames;
            clk_mark_n = clk_n;
        }
        clk_n++;
        clk_at = frames;
        if (clk_n - clk_mark_n >= 24u) {      /* a beat's worth: the tempo */
            float d = (float)(frames - clk_mark) / (float)(clk_n - clk_mark_n);
            clk_spt = clk_spt > 0.0f ? clk_spt + (d - clk_spt) * 0.5f : d;
            clk_mark = frames;
            clk_mark_n = clk_n;
        }
        clk_until = frames + (uint32_t)(0.5f * FS);
    } else if (st == 0xFAu) {                 /* start: the next tick is the downbeat */
        clk_n = 0;
        clk_mark = frames;
        clk_mark_n = 0;
    } else if ((st & 0xF0u) == 0x90u && d2) {
        post(1, EV_ON, d1 & 0x7Fu, 0, d2 & 0x7Fu);
    } else if ((st & 0xF0u) == 0xB0u && (d1 == 123u || d1 == 120u)) {   /* all notes off / all sound off */
        post(1, EV_ALLOFF, 0, 0, 0);
    }
}

static void pump_block(void)
{
    static const float STEPS[3] = {1.0f, 2.0f, 4.0f};   /* the pump's steps a beat: 1/4, 1/8, 1/16 */
    float x, was = beat_pos;
    if (clocked() && clk_n) {                 /* where the clock says we are */
        float spt = clk_spt > 0.0f ? clk_spt : FS * 60.0f / (pump_bpm * 24.0f);
        float in = minf((float)(frames - clk_at) / spt, 0.999f);
        beat_pos = ((float)((clk_n - 1u) % 24u) + in) / 24.0f;
    } else {
        beat_pos += (float)BLK * pump_bpm / (FS * 60.0f);
        beat_pos -= floor_(beat_pos);
    }
    if (beat_pos < was && frames - beat_at >= BEAT_GAP) {   /* a new beat: the pulse. Not twice in 0.1 s: a clock
                                              * starting just after a free-run beat would re-anchor it and flam */
        beat_at = frames;
        kick_hit();
    }
    pump_ph = beat_pos * STEPS[pump_rate];
    pump_ph -= floor_(pump_ph);
    x = pump_ph / pump_shape;
    x = x >= 1.0f ? 1.0f : x * x * (3.0f - 2.0f * x);     /* back up along a smoothstep */
    pump_t = 1.0f - pump_depth * (1.0f - x);
}

void tb_set_pump(float depth, float bpm, int rate, float shape)
{
    pump_depth = clampf(depth, 0.0f, 1.0f);
    pump_bpm = clampf(bpm, 40.0f, 200.0f);
    pump_rate = (uint8_t)(rate < 0 ? 0 : rate > 2 ? 2 : rate);
    pump_shape = clampf(shape, 0.1f, 1.0f);
}
float tb_tempo(void) { return clocked() && clk_spt > 0.0f ? FS * 60.0f / (clk_spt * 24.0f) : pump_bpm; }
int tb_clocked(void) { return clocked(); }

uint32_t tb_lit(int first, int n)
{
    uint32_t m = 0, i;
    int d = drone_note;
    if (d >= first && d < first + n)
        m |= 1u << (d - first);
    for (i = 0; i < NV; i++)
        if (vo[i].on && !vo[i].drone && vo[i].level > 0.02f && vo[i].note >= first && vo[i].note < first + n)
            m |= 1u << (vo[i].note - first);
    return m;
}

int tb_voices(void)
{
    int n = 0;
    uint32_t i;
    for (i = 0; i < NV; i++)
        n += vo[i].on && vo[i].level > 0.01f;
    return n;
}

/* a block's control for one voice: envelope, breaths, wander, each partial's rotation and amplitude ramp */
static void voice_block(voice_t *v)
{
    uint32_t j;
    float wander, f, inv = 1.0f / (float)BLK, dl, ev_lv = 1.0f, ev_col = color, wd = 0.0025f;
    if (v->os == 2) {                         /* dropping: a raised-cosine fade from where it was */
        float x = (float)v->t / (float)v->dec_n;
        if (x >= 1.0f) {
            if (v->level == 0.0f) {
                v->on = 0;
                return;
            }
            v->level = 0.0f;
        } else {
            v->level = v->l0 * (0.5f + 0.5f * cos_turns(0.5f * x));
        }
        v->t++;
    } else if (v->os) {                       /* a one-shot: a raised-cosine swell, a hold, a raised-cosine fade */
        if (v->t < v->att_n) {
            float x = (float)v->t / (float)v->att_n;
            v->level = v->l0 + (1.0f - v->l0) * (0.5f - 0.5f * cos_turns(0.5f * x));
        } else if (v->t < v->att_n + v->hold_n) {
            v->level = 1.0f;
        } else {
            float x = (float)(v->t - v->att_n - v->hold_n) / (float)v->dec_n;
            if (x >= 1.0f) {
                if (v->level == 0.0f) {       /* (a block after it reached zero: its partials ramped down) */
                    v->on = 0;
                    return;
                }
                v->level = 0.0f;
            } else {
                v->level = 0.5f + 0.5f * cos_turns(0.5f * x);
            }
        }
        v->t++;
    } else {
        if (v->wait && --v->wait == 0u) {    /* its turn in a morph */
            v->target = v->next;
            if (v->next > v->level)
                v->att = v->next_k;
            else
                v->rel = v->next_k;
        }
        v->level += (v->target - v->level) * (v->target > v->level ? v->att : v->rel);
        if (v->target == 0.0f && v->level < 2e-4f && !v->wait) {
            v->on = 0;
            v->level = 0.0f;
            return;
        }
    }
    dl = v->drone ? drone_lvl : 1.0f;
    for (j = 0; j <= NP; j++) {
        v->lfo[j] += v->drone ? v->lfo_inc[j] * ev_speed : v->lfo_inc[j];
        if (v->lfo[j] >= 1.0f)
            v->lfo[j] -= 1.0f;
    }
    v->gain += (v->gain_t - v->gain) * k_vgain;
    if (v->drone) {                           /* EVOLVE: each part's level, light, place and pitch wander */
        float s1, s2, m;
        for (j = 0; j < 2u; j++) {
            v->ev[j] += v->ev_inc[j] * ev_speed;
            if (v->ev[j] >= 1.0f)
                v->ev[j] -= 1.0f;
        }
        s1 = sin_turns(v->ev[0]);
        s2 = sin_turns(v->ev[1]);
        m = 0.5f + 0.25f * (s1 + s2);        /* 0..1, slow, never quite repeating */
        ev_lv = 1.0f - evolve * (v->role < 2u ? 0.45f : 0.85f) * m;   /* the floor and the key keep more */
        ev_col = minf(1.0f, color + evolve * 0.8f * maxf(0.0f, s2));    /* the overtones bloom now and then */
        wd = 0.0015f + 0.0045f * evolve;    /* 2.6 .. 10 cents */
        {
            float th = (clampf(v->pan0 + evolve * 0.3f * (s1 - s2), -0.9f, 0.9f) + 1.0f) * 0.125f;
            v->pl = cos_turns(th);
            v->pr = sin_turns(th);
        }
    }
    v->shown = v->level * ev_lv;
    wander = 1.0f + wd * sin_turns(v->lfo[NP]);
    f = v->f0 * wander;
    v->np = 0;
    for (j = 0; j < NP; j++) {
        float fj = f * (float)(j + 1), a, w, g;
        if (j == 0)
            a = 0.85f + 0.15f * sin_turns(v->lfo[0]);
        else if (v->recipe[j] * ev_col > 0.0f)
            a = v->recipe[j] * ev_col * (0.5f + 0.5f * sin_turns(v->lfo[j]));
        else
            a = 0.0f;
        a *= v->level * v->vel * v->gain * dl * ev_lv;
        if (fj > 0.45f * FS)
            a = 0.0f;
        if (a <= 1e-7f && v->amp[j] <= 1e-7f) {   /* silent partial: no oscillator this block */
            v->amp[j] = 0.0f;
            v->damp[j] = 0.0f;
            continue;
        }
        v->np = (uint8_t)(j + 1);
        v->damp[j] = (a - v->amp[j]) * inv;
        w = fj / FS;
        v->kc[j] = cos_turns(w);
        v->ks[j] = sin_turns(w);
        g = 1.5f - 0.5f * (v->c[j] * v->c[j] + v->s[j] * v->s[j]);   /* keep the oscillator on its circle */
        v->c[j] *= g;
        v->s[j] *= g;
    }
}

static inline float voice_tick(voice_t *v)
{
    uint32_t j;
    float m = 0.0f;
    for (j = 0; j < v->np; j++) {
        float c = v->c[j], s = v->s[j];
        v->c[j] = c * v->kc[j] - s * v->ks[j];
        v->s[j] = s * v->kc[j] + c * v->ks[j];
        m += v->s[j] * v->amp[j];
        v->amp[j] += v->damp[j];
    }
    return m;
}

/* ------------------------------------------------------------------------------------------- memory --- */
/* The track Tomba re-dreams, made live: a 10 s loop that records the pad. Each lap keeps KEEP of what was there
 * (the loop evolves; untended, it forgets). Frozen, it stops recording and the playhead is pinned. */
static int16_t mem[MEM_N] TB_POOL;
static uint32_t mem_w;
static uint8_t mem_lap;              /* the first lap is written plain, then overdubbed */
static float mem_acc;
static uint8_t mem_odd;

static inline void mem_write(float x)  /* at 22.05 kHz; every second sample lands */
{
    if (!mem_odd) {
        mem_acc = x;
        mem_odd = 1;
        return;
    }
    mem_odd = 0;
    x = (mem_acc + x) * 0.5f;
    {
        float old = (float)mem[mem_w] * (1.0f / 32767.0f), y;
        y = mem_lap ? old * keep + x * keep_in : x;
        y = clampf(y, -1.0f, 1.0f);
        mem[mem_w] = (int16_t)(y * 32767.0f);
    }
    if (++mem_w >= MEM_N) {
        mem_w = 0;
        mem_lap = 1;
    }
}

/* ------------------------------------------------------------------------------------------- grains --- */
#define NG 16                         /* Tomba's busiest cloud overlaps about 8 */
typedef struct { float pos, inc, gl, gr, ph, dph; uint8_t on; } grain_t;
static grain_t gr[NG];
static uint8_t g_act[NG], g_nact;     /* the sounding ones, packed: the loop visits only them */
static float next_grain;             /* engine samples until the next grain */
static float lag_sec;                /* the cloud's playhead trails the write head by this */
static bq_t cloud_lp;

#define NMOTES 64
static volatile uint8_t mote_head, mote_tail;
static tb_mote_t motes[NMOTES];

static void spawn_grain(void)
{
    uint32_t i;
    grain_t *g = 0;
    float dur, radius, center, pos, rate = 1.0f, pan, th;
    int rev;
    for (i = 0; i < NG; i++)
        if (!gr[i].on) {
            g = &gr[i];
            break;
        }
    /* the draws in Tomba's order: duration, scatter, direction, the pitch lottery, drift, pan */
    dur = 0.09f + rnd() * 0.22f;
    radius = (1.0f - mac.structure) * minf(8.0f, (float)MEM_SEC * 0.43f);
    lag_sec = radius + 0.7f;         /* forward grains (2x, 0.31 s) never reach the write head */
    center = (float)mem_w / MEM_FS - lag_sec;
    pos = center + (rnd() * 2.0f - 1.0f) * radius;
    pos -= (float)MEM_SEC * floor_(pos / (float)MEM_SEC);
    rev = rnd() < (1.0f - mac.structure) * 0.35f;
    if (mac.timbre < 1.0f) {
        if (rnd() < (1.0f - mac.timbre) * 0.55f)
            rate = 0.5f;                                   /* subharmonic */
    } else if (mac.timbre > 1.0f) {
        float r = rnd(), po = (mac.timbre - 1.0f) * 0.4f, pf = (mac.timbre - 1.0f) * 0.3f;
        if (r < po)
            rate = 2.0f;                                   /* octave up */
        else if (r < po + pf)
            rate = 1.5f;                                   /* fifth up */
    }
    rate *= 1.0f + (rnd() * 2.0f - 1.0f) * 0.004f;         /* +-0.4 % drift: life, not chorus */
    pan = (rnd() * 2.0f - 1.0f) * 0.8f;
    if (!g)
        return;                                            /* (all 16 sounding: this one is skipped, the draws kept) */
    th = (pan + 1.0f) * 0.125f;
    g->on = 1;
    g_act[g_nact++] = (uint8_t)(g - gr);
    g->pos = pos * MEM_FS;
    g->inc = (rev ? -rate : rate) * (MEM_FS / FS);
    g->gl = cos_turns(th);
    g->gr = sin_turns(th);
    g->ph = 0.0f;
    g->dph = 1.0f / (dur * FS);
    if ((uint8_t)(mote_head - mote_tail) < NMOTES) {      /* for the screen: an ember */
        tb_mote_t *m = &motes[mote_head % NMOTES];
        m->pos = (uint8_t)(pos * (255.0f / (float)MEM_SEC));
        m->rev = (uint8_t)rev;
        m->rate_x4 = (uint8_t)(rate * 4.0f + 0.5f);
        mote_head++;
    }
}

static inline void grains_tick(float *l, float *r)
{
    uint32_t k = 0;
    float sl = 0.0f, sr = 0.0f;
    while (k < g_nact) {
        grain_t *g = &gr[g_act[k]];
        uint32_t i0 = (uint32_t)g->pos, i1 = i0 + 1u >= MEM_N ? 0u : i0 + 1u;
        float fr = g->pos - (float)i0, a = (float)mem[i0], b = (float)mem[i1];
        float e = g->ph < 0.5f ? g->ph : 1.0f - g->ph;     /* triangle 0 -> 0.5 -> 0 */
        float x = (a + (b - a) * fr) * e;
        sl += x * g->gl;
        sr += x * g->gr;
        g->pos += g->inc;
        if (g->pos >= (float)MEM_N)
            g->pos -= (float)MEM_N;
        else if (g->pos < 0.0f)
            g->pos += (float)MEM_N;
        g->ph += g->dph;
        if (g->ph >= 1.0f) {                                 /* done: the last active one takes its place */
            g->on = 0;
            g_act[k] = g_act[--g_nact];
            continue;
        }
        k++;
    }
    *l = sl * (1.0f / 32767.0f);
    *r = sr * (1.0f / 32767.0f);
}

/* --------------------------------------------------------------------------------------------- vault --- */
/* Tomba's vault was a synthesized 14 s impulse response: noise darkening as it decays, seven early reflections in
 * the first 60 ms. Here it is a feedback delay network that does the same thing live: 8 lines through a Hadamard
 * matrix, each with a lowpass that takes the highs first (porous masonry), slowly modulated so long sine tails do
 * not ring metallic; two allpasses smear the onset; seven taps make the walls. */
#define NL 8
static const uint16_t LINE[NL] = {701, 863, 1013, 1201, 1427, 1663, 1913, 2281};   /* 32..103 ms */
/* (the vault's buffers in the pool too, 59 KB: the 96 KB of .data/.bss stays the platform's and the UI's) */
static float line_buf[701 + 863 + 1013 + 1201 + 1427 + 1663 + 1913 + 2281 + NL * 8] TB_POOL;
static float *line_p[NL];
static uint16_t line_n[NL], line_w[NL];
static float line_g[NL], line_c[NL], line_lp[NL], line_mod[NL], line_mph[NL];
static const float MOD_HZ[NL] = {0.071f, 0.113f, 0.157f, 0.191f, 0.233f, 0.271f, 0.307f, 0.349f};

#define AP_N 4
static const uint16_t AP_LEN[AP_N] = {142, 379, 107, 277};   /* two per channel */
static float ap_buf[142 + 379 + 107 + 277] TB_POOL;
static float *ap_p[AP_N];
static uint16_t ap_w[AP_N];

#define ER_N 1323                     /* 60 ms */
static float er_buf[2][ER_N] TB_POOL;
static uint16_t er_w;
static uint16_t er_tap[2][7];
static float er_g[2][7];
static float vault_norm = 0.25f;

/* Each line's gain sets the RT60 low down; its one-pole lowpass is solved so that 4 kHz rings half of that (Tomba's
 * took 2 kHz down in a quarter: darker; this room keeps its highs, and nothing under 300 Hz goes in) */
#define DAMP_HZ 4000.0f
#define DAMP_SHARE 0.5f
static void vault_set(float rt60)
{
    uint32_t i;
    const float cw = cos_turns(DAMP_HZ / FS);
    float hf = rt60 * DAMP_SHARE, gsum = 0.0f;
    for (i = 0; i < NL; i++) {
        float d = (float)LINE[i], g = exp2_(-9.9657843f * d / (FS * rt60));
        /* |H(DAMP_HZ)|^2 = G2 for y += c (x - y), p = 1 - c: (1-G2) p^2 - 2 (1 - G2 cw) p + (1-G2) = 0, the small root */
        float G2 = exp2_(-2.0f * 9.9657843f * d / FS * (1.0f / hf - 1.0f / rt60));
        float a = 1.0f - G2, h = 1.0f - G2 * cw, disc = maxf(h * h - a * a, 0.0f);
        float p = a > 1e-9f ? (h - exp2_(0.5f * log2_(maxf(disc, 1e-20f)))) / a : 0.0f;
        line_g[i] = g;
        line_c[i] = clampf(1.0f - p, 0.05f, 1.0f);
        gsum += g * g;
    }
    gsum /= (float)NL;
    /* steady wet = steady dry (tools/render.c vault), so BREATH 0.30 is 30 % wet: notes within about 1 dB; the
     * drone's few pure sines land on or between the room's modes, so each summon comes out within about +-3 dB */
    vault_norm = 2.36f * exp2_(0.5f * log2_(maxf(1.0f - gsum, 1e-6f)));
}

static void vault_init(void)
{
    uint32_t i, k, ch;
    float *p = line_buf;
    for (i = 0; i < NL; i++) {
        line_p[i] = p;
        line_n[i] = (uint16_t)(LINE[i] + 8u);
        p += line_n[i];
        line_w[i] = 0;
        line_lp[i] = 0.0f;
        line_mph[i] = (float)i / (float)NL;
    }
    p = ap_buf;
    for (i = 0; i < AP_N; i++) {
        ap_p[i] = p;
        p += AP_LEN[i];
        ap_w[i] = 0;
    }
    for (ch = 0; ch < 2u; ch++)               /* the walls: 5..60 ms, alternating, mirrored between channels */
        for (k = 0; k < 7u; k++) {
            float t = 0.005f + wrnd() * 0.055f;
            float pol = (k % 2u == 0u ? 1.0f : -1.0f) * (ch == 0u ? 1.0f : -1.0f);
            er_tap[ch][k] = (uint16_t)minf(t * FS, (float)(ER_N - 1));
            er_g[ch][k] = pol * (0.25f + wrnd() * 0.3f);
        }
    vault_set(mac.decay);
}

static inline float ap_run(uint32_t i, float x)
{
    float *b = ap_p[i], d = b[ap_w[i]], y = d - 0.6f * x;
    b[ap_w[i]] = x + 0.6f * y;
    if (++ap_w[i] >= AP_LEN[i])
        ap_w[i] = 0;
    return y;
}

static void vault_block(void)
{
    uint32_t i;
    for (i = 0; i < NL; i++) {
        line_mph[i] += MOD_HZ[i] * (float)BLK / FS;
        if (line_mph[i] >= 1.0f)
            line_mph[i] -= 1.0f;
        line_mod[i] = 4.0f + 3.0f * sin_turns(line_mph[i]);   /* 1..7 samples of the 8 spare */
    }
}

static inline void vault_tick(float inl, float inr, float *outl, float *outr)
{
    float y[NL], a, b, c, d, e, f, g, h, ol, orr, dl, dr, el = 0.0f, er = 0.0f;
    uint32_t i, k;
    /* the walls */
    er_buf[0][er_w] = inl;
    er_buf[1][er_w] = inr;
    for (k = 0; k < 7u; k++) {
        int32_t j0 = (int32_t)er_w - (int32_t)er_tap[0][k], j1 = (int32_t)er_w - (int32_t)er_tap[1][k];
        el += er_buf[0][j0 < 0 ? j0 + ER_N : j0] * er_g[0][k];
        er += er_buf[1][j1 < 0 ? j1 + ER_N : j1] * er_g[1][k];
    }
    if (++er_w >= ER_N)
        er_w = 0;
    /* the onset smeared */
    dl = ap_run(1, ap_run(0, inl));
    dr = ap_run(3, ap_run(2, inr));
    /* the lines: read (modulated, interpolated), darkened, decayed */
    for (i = 0; i < NL; i++) {
        float rp = (float)line_w[i] - (float)LINE[i] - line_mod[i], fr, v0, v1;
        int32_t i0;
        if (rp < 0.0f)
            rp += (float)line_n[i];
        i0 = (int32_t)rp;
        fr = rp - (float)i0;
        v0 = line_p[i][i0];
        v1 = line_p[i][i0 + 1 >= (int32_t)line_n[i] ? 0 : i0 + 1];
        line_lp[i] += line_c[i] * (v0 + (v1 - v0) * fr - line_lp[i]);
        y[i] = line_lp[i] * line_g[i];
    }
    ol = 0.35355339f * (y[0] - y[1] + y[2] - y[3] + y[4] - y[5] + y[6] - y[7]);
    orr = 0.35355339f * (y[0] + y[1] - y[2] - y[3] + y[4] + y[5] - y[6] - y[7]);
    /* Hadamard 8, in place, /sqrt(8) */
    a = y[0] + y[1]; b = y[0] - y[1]; c = y[2] + y[3]; d = y[2] - y[3];
    e = y[4] + y[5]; f = y[4] - y[5]; g = y[6] + y[7]; h = y[6] - y[7];
    y[0] = a + c; y[2] = a - c; y[1] = b + d; y[3] = b - d;
    y[4] = e + g; y[6] = e - g; y[5] = f + h; y[7] = f - h;
    a = y[0] + y[4]; e = y[0] - y[4]; b = y[1] + y[5]; f = y[1] - y[5];
    c = y[2] + y[6]; g = y[2] - y[6]; d = y[3] + y[7]; h = y[3] - y[7];
    {
        const float s = 0.35355339f, il = 0.5f * dl, ir = 0.5f * dr;
        float in[NL];
        in[0] = a * s + il; in[1] = b * s + ir; in[2] = c * s - il; in[3] = d * s - ir;
        in[4] = e * s + il; in[5] = f * s - ir; in[6] = g * s - il; in[7] = h * s + ir;
        for (i = 0; i < NL; i++) {
            line_p[i][line_w[i]] = in[i] + 1e-18f;            /* (never denormal: a tail asleep stays cheap) */
            if (++line_w[i] >= line_n[i])
                line_w[i] = 0;
        }
    }
    *outl = (ol + 0.12f * el) * vault_norm;
    *outr = (orr + 0.12f * er) * vault_norm;
}

/* ------------------------------------------------------------------------------------- output stage --- */
/* the FILTER (ALGO): a DJ's, one knob. Below 0 a lowpass, 60 Hz at -1 up to 9 kHz at 0; above 0 a highpass, 20 Hz at
 * 0 up to 1.2 kHz at 1 (higher leaves a sine pad almost nothing). Two TPT state-variable filters (Simper's) in series,
 * both always running, so nothing switches: the lowpass stays at 9 kHz on the highpass side, the highpass at 20 Hz on
 * the lowpass side, and each fades in over the first 0.08 of its side (0 is dry, open). Their coefficients change a
 * control block apart without a click. The Q is TAME's (0.5 dB, 1.06), so the default, a lowpass at 1 kHz with the
 * highpass faded out, sounds as Tomba's tame did. */
static float filt_pos = TB_FILTER_TAME, filt_now = TB_FILTER_TAME, k_filt;
typedef struct { float ic1[2], ic2[2], a1, a2, a3, w; } svf_t;
static svf_t f_lp, f_hp;
#define SV_K 0.94406f                        /* 1 / Q, Q = 10^(0.5/20) */
#define FILT_OCT 7.22882f                    /* log2(150): the lowpass, 60 Hz .. 9 kHz */
#define FILT_HP_OCT 5.90689f                 /* log2(60): the highpass, 20 Hz .. 1.2 kHz */
float tb_filter_hz(float pos)
{
    return pos < 0.0f ? 9000.0f * exp2_(FILT_OCT * pos) : pos > 0.0f ? 20.0f * exp2_(FILT_HP_OCT * pos) : 0.0f;
}
float tb_filter_pos(float hz) { return clampf(log2_(clampf(hz, 60.0f, 9000.0f) / 9000.0f) / FILT_OCT, -1.0f, 0.0f); }
static void svf_set(svf_t *f, float fc, float w)
{
    float t = 0.5f * fc / FS, g = sin_turns(t) / cos_turns(t);   /* tan(pi fc / FS), from turns */
    f->a1 = 1.0f / (1.0f + g * (g + SV_K));
    f->a2 = g * f->a1;
    f->a3 = g * f->a2;
    f->w = w;
}
static void filter_block(void)
{
    float p;
    filt_now += (filt_pos - filt_now) * k_filt;
    if (fabs_(filt_now - filt_pos) < 1e-5f)
        filt_now = filt_pos;
    p = filt_now;
    svf_set(&f_lp, 9000.0f * exp2_(FILT_OCT * minf(p, 0.0f)), minf(1.0f, maxf(-p, 0.0f) * 12.5f));
    svf_set(&f_hp, 20.0f * exp2_(FILT_HP_OCT * maxf(p, 0.0f)), minf(1.0f, maxf(p, 0.0f) * 12.5f));
}
static inline float filter_run(int ch, float x)
{
    svf_t *f = &f_lp;
    float v3 = x - f->ic2[ch], v1 = f->a1 * f->ic1[ch] + f->a2 * v3, v2 = f->ic2[ch] + f->a2 * f->ic1[ch] + f->a3 * v3;
    f->ic1[ch] = 2.0f * v1 - f->ic1[ch] + 1e-18f;
    f->ic2[ch] = 2.0f * v2 - f->ic2[ch] + 1e-18f;
    x += f->w * (v2 - x);                    /* the lowpass */
    f = &f_hp;
    v3 = x - f->ic2[ch];
    v1 = f->a1 * f->ic1[ch] + f->a2 * v3;
    v2 = f->ic2[ch] + f->a2 * f->ic1[ch] + f->a3 * v3;
    f->ic1[ch] = 2.0f * v1 - f->ic1[ch] + 1e-18f;
    f->ic2[ch] = 2.0f * v2 - f->ic2[ch] + 1e-18f;
    return x + f->w * ((x - SV_K * v1 - v2) - x);   /* the highpass */
}
/* the DELAY, on everything: one line and a ping-pong from it (the left reads it at T, the right and the feedback at
 * 2T: the echoes go left, right, left...). T is a division of the tempo, halved until 2T fits the line, and eased (a
 * tape's glide, not a click, when the tempo moves). The loop thins and darkens as it goes round */
#define DL_N 33075u                          /* 1.5 s at 22.05 kHz, int16: 66 KB of pool */
static int16_t dl_buf[DL_N] TB_POOL;
static uint32_t dl_w;
static float dl_mix = 0.5f, dl_fb = 0.45f, dl_t, k_dlt;
static float dl_dry = 1.0f, dl_wet, dl_lp, dl_hpx, dl_hpy;
static uint8_t dl_div = TB_DIV_DOTTED8;
static const float DIV_BEATS[TB_NDIVS] = {1.0f, 0.75f, 0.5f, 0.25f, 1.0f / 3.0f};
#define DL_LP_K 0.7226f                      /* one-pole lowpass at 4.5 kHz */
#define DL_HP_K 0.9582f                      /* one-pole highpass at 150 Hz */
static float delay_target(void)
{
    float t = 60.0f / tb_tempo() * DIV_BEATS[dl_div] * FS;
    while (2.0f * t > (float)(DL_N - 4u))
        t *= 0.5f;
    return t;
}
static void delay_block(void)
{
    float t = delay_target();
    dl_t = dl_t > 0.0f ? dl_t + (t - dl_t) * k_dlt : t;
    dl_dry += (cos_turns(0.25f * dl_mix) - dl_dry) * k_filt;   /* equal power: 50 % is both at -3 dB */
    dl_wet += (sin_turns(0.25f * dl_mix) - dl_wet) * k_filt;
}
static inline float dl_read(float d)
{
    float rp = (float)dl_w - d, fr, a, b;
    int32_t i0;
    if (rp < 0.0f)
        rp += (float)DL_N;
    i0 = (int32_t)rp;
    fr = rp - (float)i0;
    a = (float)dl_buf[i0];
    b = (float)dl_buf[i0 + 1 >= (int32_t)DL_N ? 0 : i0 + 1];
    return (a + (b - a) * fr) * (1.0f / 32767.0f);
}
static inline void delay_tick(float *l, float *r, float send)   /* send: into the line only (the TICKS' throws) */
{
    float a = dl_read(dl_t), b = dl_read(2.0f * dl_t), in;
    dl_lp += (b - dl_lp) * DL_LP_K;
    dl_hpy = DL_HP_K * (dl_hpy + dl_lp - dl_hpx) + 1e-18f;
    dl_hpx = dl_lp;
    in = clampf(0.5f * (*l + *r) + send + dl_fb * dl_hpy, -1.0f, 1.0f);
    dl_buf[dl_w] = (int16_t)(in * 32767.0f);
    if (++dl_w >= DL_N)
        dl_w = 0;
    *l = *l * dl_dry + a * dl_wet;
    *r = *r * dl_dry + b * dl_wet;
}

/* the PULSE: a sine kick, its pitch falling 100 -> 44 Hz over ~35 ms and ringing ~0.2 s, through a lowpass at 110 Hz
 * so nothing of it clicks or ticks: felt more than heard. On every beat while a drone sounds (it fades in with it) */
static float kick_lvl = 0.35f, kick_gate, kick_amp, kick_penv, kick_ph, kick_atk;
static float k_kpitch, k_kdec, k_katk, k_kgate;
static bq_t kick_lp;
#define KICK_GAIN 0.55f                      /* PULSE 100 %: peaks near -8 dBFS */
static void kick_hit(void)
{
    beats++;
    if (kick_lvl <= 0.0f || kick_gate < 0.01f || !playing || frozen)
        return;
    kick_amp = kick_gate;
    kick_penv = 1.0f;
    kick_ph = 0.0f;
    kick_atk = 0.0f;
}
static inline float kick_tick(void)
{
    float k = 0.0f;
    if (kick_amp > 1e-4f) {
        kick_ph += (44.0f + 56.0f * kick_penv) * (1.0f / FS);
        if (kick_ph >= 1.0f)
            kick_ph -= 1.0f;
        kick_penv *= k_kpitch;
        kick_atk = minf(1.0f, kick_atk + k_katk);
        k = sin_turns(kick_ph) * kick_amp * kick_atk;
        kick_amp *= k_kdec;
    }
    return bq_run(&kick_lp, 0, k) * kick_lvl * KICK_GAIN;
}

/* the TICKS: a glitchy hi-hat made of digital ticks, the kind the echo once threw back by accident. A groove from
 * a few hat patterns, each with its own swing, every hit left out now and then (ghosts most often), so every bar
 * comes out a little different; every four bars EVOLVE may move it to another groove. Phrases are eight bars: the
 * eighth ends in a fill (a beat of rolls that speed up, triplets, stutters or a buzz, rising), every sixteenth
 * sometimes in half a bar of it, and any bar may roll into the downbeat. The groove stays dry; the rolls and fills
 * are thrown into the echo. A hit is a millisecond or a few of noise held a sample or more (grit), or a short burst
 * of a square high up; GLITCH turns more of them into stutters (the same few milliseconds again and again, a buffer
 * caught), zaps (a square sweeping through the aliasing) and crushed bits (three levels, chopped on and off); RAIN
 * turns some into water drops. TICKS sets how loud, BUSY how busy (the ghost notes, the rolls).
 * A SURGE now and then (thunder makes one likely; EVOLVE, rarely, starts one on its own): the groove drops out and
 * comes back from nothing over two to four bars, louder and busier, rolling into a fill; a big groove for four to
 * eight bars; then it dies away over eight to sixteen. While a drone sounds and plays */
#define TK_STEPS 16
#define TK_NPAT 6
#define TK_NFILL 6
#define TK_GAIN 0.34f                        /* TICKS 100 %, an accent: peaks near -10 dBFS */
#define TK_THROW 1.2f                        /* a roll's or a fill's level into the echo */
#define TK_Q 16
static const uint8_t TK_PAT[TK_NPAT][TK_STEPS] = {   /* 0 rest, 1 ghost, 2 hit, 3 accent */
    {0, 1, 3, 1, 0, 1, 3, 1, 0, 1, 3, 1, 0, 1, 3, 2},   /* off-beats */
    {1, 1, 3, 1, 2, 1, 3, 1, 1, 1, 3, 1, 2, 1, 3, 1},   /* eighths, ghosts between */
    {0, 0, 3, 1, 0, 2, 0, 3, 0, 0, 3, 1, 0, 2, 1, 3},   /* skippy */
    {2, 1, 2, 1, 3, 1, 2, 1, 2, 1, 2, 1, 3, 1, 2, 2},   /* running sixteenths */
    {0, 0, 3, 0, 0, 0, 0, 2, 0, 0, 3, 0, 0, 1, 0, 0},   /* sparse, dub */
    {0, 1, 3, 0, 1, 0, 3, 1, 0, 1, 3, 0, 1, 3, 0, 2}};  /* broken */
static const float TK_SWING[TK_NPAT] = {0.10f, 0.16f, 0.22f, 0.06f, 0.18f, 0.12f};   /* the odd 16ths late, of a 16th */
static const uint8_t TK_FILL[TK_NFILL][4] = {        /* hits in each 16th of a fill's beat (0: a rest) */
    {2, 2, 4, 4}, {3, 3, 3, 3}, {1, 2, 0, 4}, {4, 0, 4, 0}, {0, 3, 0, 6}, {2, 3, 4, 6}};
static float tk_lvl = 0.25f, tk_busy = 0.35f, tk_glitch = 0.4f, tk_rain;   /* TICKS, BUSY, GLITCH; RAIN */
static uint8_t tk_pat, tk_fill, tk_from = TK_STEPS;   /* the groove; this bar's fill and the step it starts on */
static int8_t tk_last = -1;                  /* the step the beat was last on */
static uint32_t tk_bar;
enum { TK_AUTO, TK_PLAIN, TK_ZAP, TK_CRUSH, TK_DROP };   /* a hit: still to choose, a tick, zapped, crushed, a drop */
typedef struct { int32_t at; float amp, send, inc; uint32_t seed; uint8_t kind; } tk_hit_t;
static tk_hit_t tk_q[TK_Q];                  /* hits to come: samples away; inc 0: noise; seed 0: noise of its own */
static uint32_t tk_qn;
static int32_t tk_left, tk_hold_n, tk_hold_k, tk_chop, tk_chop_k;   /* the hit sounding: samples left; holds, chops */
static float tk_amp, tk_dec, tk_val, tk_pan, tk_ph, tk_inc, tk_incm, tk_hx, tk_hy, tk_send;
static uint32_t tk_ns;                       /* the hit's noise: a stutter's copies are the same noise again */
static uint8_t tk_kind, tk_chop_on;
static uint32_t tk_hits, tk_throws, tk_glitches, tk_surges;   /* (counted, for tools/render.c) */
static uint8_t sg_phase, sg_armed;           /* the surge: 0 none, 1 from nothing, 2 the big groove, 3 dying away */
static uint32_t sg_bar, sg_len;              /* bars into this part of it, and its length */
static float sg_e, sg_m = 1.0f;              /* its energy (0..1); the groove's level (0 where it comes from nothing) */
static void tk_put(int32_t at, float amp, float send, float inc, uint8_t kind, uint32_t seed)
{
    if (tk_qn < TK_Q) {
        tk_hit_t *h = &tk_q[tk_qn++];
        h->at = at;
        h->amp = amp;
        h->send = send;
        h->inc = inc;
        h->kind = kind;
        h->seed = seed;
    }
}
static float tk_noise(void)                  /* -1..1, the hit's own */
{
    tk_ns ^= tk_ns << 13;
    tk_ns ^= tk_ns >> 17;
    tk_ns ^= tk_ns << 5;
    return (float)(tk_ns >> 8) * (2.0f / 16777216.0f) - 1.0f;
}
static float tk_u(void) { return 0.5f + 0.5f * tk_noise(); }
static uint32_t tk_seed(void) { return (uint32_t)(wrnd() * 16777215.0f) + 1u; }
static void tk_hit(const tk_hit_t *h)
{
    float a = h->amp, inc = h->inc;
    uint32_t seed = h->seed;
    uint8_t kind = h->kind;
    if (kind == TK_AUTO) {                   /* RAIN makes some of them drops; GLITCH stutters, zaps, crushes */
        kind = TK_PLAIN;
        if (wrnd() < 0.5f * tk_rain) {
            kind = TK_DROP;
        } else if (wrnd() < 0.6f * tk_glitch) {
            float q = wrnd();
            tk_glitches++;
            if (q < 0.4f) {                  /* a stutter: copies 1.4 - 7 ms apart, the same noise, fading */
                int32_t n = 2 + (int32_t)(wrnd() * 3.99f), sp = 30 + (int32_t)(wrnd() * 125.0f), j;
                seed = tk_seed();
                for (j = 1; j <= n; j++)
                    tk_put(sp * j, a * (1.0f - 0.14f * (float)j), h->send, inc, TK_PLAIN, seed);
            } else {
                kind = q < 0.72f ? TK_ZAP : TK_CRUSH;
            }
        }
    }
    tk_ns = seed ? seed : tk_seed();
    tk_kind = kind;
    tk_amp = a;
    tk_send = h->send;
    tk_inc = inc;
    tk_ph = 0.0f;
    if (kind == TK_ZAP) {                    /* a square sweeping through the aliasing: down, now and then up */
        float from = 0.3f + 0.15f * wrnd(), to = 0.012f + 0.02f * wrnd();
        if (wrnd() < 0.3f) {
            float t = from;
            from = 2.0f * to;
            to = t;
        }
        tk_left = 50 + (int32_t)(wrnd() * 150.0f);
        tk_inc = from;
        tk_incm = exp2_(log2_(to / from) / (float)tk_left);
        tk_amp *= 0.8f;
        tk_pan = (wrnd() - 0.5f) * 1.2f;
    } else if (kind == TK_CRUSH) {           /* noise held 4 - 12 samples, three levels, chopped on and off */
        tk_hold_n = 4 + (int32_t)(wrnd() * 8.99f);
        tk_hold_k = 0;
        tk_chop = tk_chop_k = 6 + (int32_t)(wrnd() * 18.0f);
        tk_chop_on = 1;
        tk_left = 90 + (int32_t)(wrnd() * 180.0f);
        tk_pan = (wrnd() - 0.5f) * 1.2f;
    } else if (kind == TK_DROP) {            /* a water drop: a bubble, 1.3 - 3.6 kHz, ringing up 1.5 - 2x */
        tk_left = 110 + (int32_t)(wrnd() * 260.0f);
        tk_inc = 1300.0f / FS * exp2_(1.47f * wrnd());
        tk_incm = exp2_((0.55f + 0.5f * wrnd()) / (float)tk_left);
        tk_amp *= 2.0f;                      /* (the highpass takes more of it) */
        tk_pan = (wrnd() - 0.5f) * 1.4f;
    } else {                                 /* a tick: its length, hold and place from its own noise (a stutter's
                                              * copies, the same) */
        if (inc > 0.0f) {                    /* a square: 0.5 - 2.5 ms */
            tk_left = 11 + (int32_t)(tk_u() * 44.0f);
        } else {                             /* noise held 1..3 samples (up to 6 with GLITCH): 0.4 - 4 ms */
            tk_hold_n = 1 + (int32_t)(tk_u() * (2.99f + 3.0f * tk_glitch));
            tk_hold_k = 0;
            tk_left = 9 + (int32_t)(tk_u() * 80.0f);
        }
        tk_pan = (tk_u() - 0.5f) * 1.2f;
    }
    tk_dec = exp2_((kind == TK_DROP ? -6.6f : -10.0f) / (float)tk_left);   /* down 60 dB over it (a drop, 40) */
    tk_hits++;
    tk_throws += h->send > 0.0f;
}
static float tk_sq_inc(void)                 /* a groove hit's square, now and then: FS/4, /6 or /8 (5.5, 3.7, 2.8 kHz) */
{
    float r = wrnd();
    return r > 0.2f ? 0.0f : r < 0.08f ? 0.25f : r < 0.14f ? 1.0f / 6.0f : 0.125f;
}
static void sg_at(int s)                     /* the surge's energy, and the groove's level, at step s of this bar */
{
    float x = ((float)sg_bar + (float)s * (1.0f / (float)TK_STEPS)) / (float)(sg_len ? sg_len : 1u);
    sg_e = sg_phase == 1 ? x : sg_phase == 2 ? 1.0f : sg_phase == 3 ? 1.0f - x : 0.0f;
    sg_m = sg_phase == 1 ? x * (0.3f + 0.7f * x) : 1.0f;
}
static float tk_busy_now(void)               /* BUSY, and the surge's: sparse as it comes from nothing, then busy */
{
    return clampf(tk_busy + 0.5f * sg_e - (sg_phase == 1 ? 0.35f * (1.0f - sg_e) : 0.0f), 0.0f, 1.0f);
}
static void tk_thunder(float near)           /* thunder: a surge, likely; the nearer, the likelier */
{
    if (!sg_phase && tk_lvl > 0.0f && wrnd() < 0.3f + 0.5f * near)
        sg_armed = 1;
}
static void tk_new_bar(void)
{
    uint32_t b = ++tk_bar;
    float r = wrnd();
    if (sg_phase && ++sg_bar >= sg_len) {    /* the surge, bar by bar */
        sg_bar = 0;
        if (sg_phase == 1) {
            sg_phase = 2;
            sg_len = 4u + (uint32_t)(wrnd() * 4.99f);
        } else if (sg_phase == 2) {
            sg_phase = 3;
            sg_len = 8u + (uint32_t)(wrnd() * 8.99f);
        } else {
            sg_phase = 0;
        }
    } else if (!sg_phase && tk_lvl > 0.0f && (sg_armed || ((b & 7u) == 1u && b > 1u && wrnd() < 0.04f * evolve))) {
        sg_phase = 1;                        /* from nothing over two to four bars, into a driving groove */
        sg_bar = 0;
        sg_len = 2u + (uint32_t)(wrnd() * 2.99f);
        tk_pat = (uint8_t)(wrnd() < 0.5f ? 3 : 1);
        tk_surges++;
    }
    sg_armed = 0;
    sg_at(0);
    if (!sg_phase && (b & 3u) == 1u && b > 1u && wrnd() < 0.2f + 0.6f * evolve)   /* every four bars: maybe a new groove */
        tk_pat = (uint8_t)((tk_pat + 1u + (uint32_t)(wrnd() * (float)(TK_NPAT - 1) * 0.999f)) % TK_NPAT);
    tk_fill = (uint8_t)(wrnd() * (float)TK_NFILL * 0.999f);
    if (sg_phase == 1 && sg_bar + 1u == sg_len)
        tk_from = sg_len > 2u ? 8 : 12;      /* the surge's lead-in rolls into the big groove */
    else if ((b & 15u) == 0u && r < 0.25f + 0.5f * evolve)
        tk_from = 8;                         /* the sixteenth bar: half a bar of fill */
    else if ((b & 7u) == 0u)
        tk_from = 12;                        /* the phrase's (eight bars') last beat */
    else if (r < 0.04f + 0.2f * tk_busy_now())
        tk_from = 15;                        /* a roll into the downbeat */
    else
        tk_from = TK_STEPS;
}
static void ticks_block(void)                /* each control block: a new step? */
{
    int s = (int)((beats & 3u) << 2) + (int)(beat_pos * 4.0f), v, n, j;
    float six, base, a, bz;
    if (s > TK_STEPS - 1)
        s = TK_STEPS - 1;
    if (s == tk_last)
        return;
    tk_last = (int8_t)s;
    if (s == 0)
        tk_new_bar();
    if (tk_lvl <= 0.0f || kick_gate < 0.01f || !playing || frozen)
        return;
    sg_at(s);
    bz = tk_busy_now();
    six = 60.0f / tb_tempo() * FS * 0.25f;   /* a 16th, in samples */
    base = TK_GAIN * (0.15f + 0.85f * (tk_lvl + (1.0f - tk_lvl) * 0.4f * sg_e)) * kick_gate * sg_m;
    if (base < 1e-4f)
        return;
    if (s >= tk_from) {                      /* the fill: its own hits, rising, into the echo */
        int len = TK_STEPS - tk_from, i = (s - tk_from) * 4 / len;
        n = tk_from == 15 ? 3 + (int)(wrnd() * 1.99f) : TK_FILL[tk_fill][i];
        for (j = 0; j < n; j++) {
            float f = ((float)(s - tk_from) + (float)j / (float)n) / (float)len;   /* 0..1 through the fill */
            float inc = wrnd() < 0.55f ? 0.1f + 0.15f * f : 0.0f;                 /* the squares rise */
            tk_put((int32_t)((float)j * six / (float)n), base * (0.45f + 0.55f * f) * (0.85f + 0.3f * wrnd()),
                   TK_THROW, inc, TK_AUTO, 0u);
        }
        return;
    }
    v = TK_PAT[tk_pat][s];
    if (!v)
        return;
    if (wrnd() >= (v == 3 ? 0.45f + 0.45f * bz : v == 2 ? 0.2f + 0.45f * bz : 0.05f + 0.45f * bz))
        return;                              /* this bar it rests (ghosts most often) */
    a = base * (v == 3 ? 1.0f : v == 2 ? 0.65f : 0.35f) * (0.88f + 0.24f * wrnd());
    {
        int32_t at = (s & 1) ? (int32_t)(TK_SWING[tk_pat] * six) : 0;
        if (wrnd() < 0.04f + 0.2f * bz) {    /* a roll: the 16th split in two, three or four, into the echo */
            n = 2 + (int)(wrnd() * 2.99f);
            for (j = 0; j < n; j++)
                tk_put(at + (int32_t)((float)j * (six - (float)at) / (float)n), a * (1.0f - 0.12f * (float)j),
                       TK_THROW, wrnd() < 0.4f ? 0.125f + 0.06f * (float)j : 0.0f, TK_AUTO, 0u);
        } else {
            tk_put(at + (int32_t)(wrnd() * 22.0f), a, 0.0f, tk_sq_inc(), TK_AUTO, 0u);   /* (up to 1 ms late) */
        }
    }
}
/* one sample: the dry hit added to l, r; what goes into the echo to *send */
static inline void ticks_tick(float *l, float *r, float *send)
{
    float x = 0.0f, y;
    uint32_t i;
    for (i = 0; i < tk_qn;) {
        if (--tk_q[i].at <= 0) {
            tk_hit_t h = tk_q[i];
            tk_q[i] = tk_q[--tk_qn];
            tk_hit(&h);
        } else {
            i++;
        }
    }
    if (tk_left > 0) {
        if (tk_kind == TK_DROP) {
            tk_ph += tk_inc;
            if (tk_ph >= 1.0f)
                tk_ph -= 1.0f;
            tk_inc *= tk_incm;
            x = sin_turns(tk_ph);
        } else if (tk_kind == TK_CRUSH) {
            if (--tk_hold_k <= 0) {
                float q = tk_noise();
                tk_val = q > 0.33f ? 1.0f : q < -0.33f ? -1.0f : 0.0f;
                tk_hold_k = tk_hold_n;
            }
            if (--tk_chop_k <= 0) {
                tk_chop_on ^= 1u;
                tk_chop_k = tk_chop;
            }
            x = tk_chop_on ? tk_val : 0.0f;
        } else if (tk_inc > 0.0f) {          /* a square (a zap's sweeping) */
            tk_ph += tk_inc;
            if (tk_ph >= 1.0f)
                tk_ph -= 1.0f;
            if (tk_kind == TK_ZAP)
                tk_inc *= tk_incm;
            x = tk_ph < 0.5f ? 1.0f : -1.0f;
        } else {
            if (--tk_hold_k <= 0) {
                tk_val = tk_noise();
                tk_hold_k = tk_hold_n;
            }
            x = tk_val;
        }
        x *= tk_amp;
        tk_amp *= tk_dec;
        tk_left--;
    } else if (fabs_(tk_hy) < 1e-6f) {
        *send = 0.0f;
        return;
    }
    y = 0.5f * (tk_hy + x - tk_hx);          /* a one-pole highpass near 2.5 kHz: a tick, no thump */
    tk_hx = x;
    tk_hy = y;
    *l += y * (1.0f - tk_pan);
    *r += y * (1.0f + tk_pan);
    *send = y * tk_send;
}
static void ticks_reset(void)
{
    tk_left = 0;
    tk_qn = 0;
    tk_hx = tk_hy = tk_amp = tk_send = 0.0f;
    tk_last = -1;
    tk_bar = 0;
    tk_from = TK_STEPS;
    tk_pat = (uint8_t)(wrnd() * (float)TK_NPAT * 0.999f);
    sg_phase = sg_armed = 0;
    sg_bar = sg_len = 0;
    sg_e = 0.0f;
    sg_m = 1.0f;
}

/* the RAIN: a storm around the drone, made of what rain is made of. A sizzle of thousands of tiny drops a second
 * (each a click; together a hiss with grain in it), a roar under a downpour, drops tapping on things (each a short
 * ring at a pitch of its own), drops into water (a bubble, its pitch rising as it rings: the plink), and thunder: a
 * crack when it is close (into the room), then the rumble, rolling in peals for seconds, low and wide. RAIN sets the
 * storm's size; EVOLVE how far it swings between lulls and squalls, SPEED how fast the fronts pass; gusts move it in
 * level, brightness and place. Thunder comes when it pours, and often sets the TICKS off (a surge). While a drone
 * sounds and plays. The rain is heard only through the room, all of it, whatever REVERB is; the thunder's rumble
 * stays dry (the room takes nothing under 300 Hz) and its crack goes into the room */
#define RN_WET 0.8f                          /* the rain into the room: as loud as 1.1's dry rain (tools/render.c storm) */
#define RN_TOP 0.5533f                       /* the storm's own loudness eased at the top: at its fullest 7 dB down
                                              * (1 - RN_TOP), at half 1.3, light rain as it was (1.3.3) */
#define TH_ROOM 1.0f                         /* the crack into the room */
#define RN_NT 6                              /* taps ringing at once */
#define RN_NB 6                              /* bubbles */
#define TH_NP 8                              /* a thunder's peals, at most */
#define TH_GAIN 0.45f                        /* the rumble: a near one peaks near -6 dBFS, rms near -26 */
#define TH_CRACK 0.25f
static uint32_t rx = 0x9E3779B9u;            /* the rain's own dice: the drone's weather stays as it was */
static float rrnd(void)
{
    rx ^= rx << 13;
    rx ^= rx >> 17;
    rx ^= rx << 5;
    return (float)(rx >> 8) * (1.0f / 16777216.0f);
}
static float rbip(void) { return 2.0f * rrnd() - 1.0f; }
static float rn_sqrt(float x) { return x > 1e-12f ? exp2_(0.5f * log2_(x)) : 0.0f; }
static float rn_amt, rn_gate, rn_s, rn_st, rn_gust, rn_gust_t, k_rgate, k_gust;   /* RAIN; the storm now, its aim */
static float rn_g = 1.0f;                    /* (RN_TOP's gain now, a block's) */
static float rn_mood = 1.0f;                 /* the front's: a lull 0.3, steady rain 1, a squall 1.8 */
static uint32_t rn_front, rn_gust_n, rn_gap;
static float rn_wp, rn_wamp, rn_wk, rn_bal, rn_ramp, rn_tp, rn_tamp, rn_bp, rn_bamp;   /* this block's rain */
static float rn_whx[2], rn_why[2], rn_wl[2], rn_r1[2], rn_r2[2], rn_rh[2];   /* the sizzle's, the roar's filters */
static struct { float c, r2, y1, y2, gl, gr; int32_t left; } rn_t[RN_NT];
static struct { float ph, inc, incm, amp, dec, gl, gr; int32_t left; } rn_b[RN_NB];
static float rn_sl, rn_sr;                   /* into the room (the next sample's) */
static uint32_t rn_thunders;                 /* (counted, for tools/render.c) */
static uint8_t th_on;
static uint32_t th_np, th_mod_n;
static float th_t, th_end, th_lvl, th_pan, th_env, th_denv, th_mod, th_mod_t, th_crack, th_ck, th_cx;
static struct { float at, amp, att, dec; } th_p[TH_NP];
static bq_t th_lp;
static float th_g1[2], th_g2[2];
static void thunder_go(float d)              /* d how far: 0 a crack overhead, a fast swell, short peals; 1 slow, low */
{
    float near = 1.0f - d, spread = 1.5f + 4.5f * d;
    uint32_t k;
    th_on = 1;
    th_t = th_end = 0.0f;
    th_lvl = 0.35f + 0.65f * near;
    th_pan = 0.7f * rbip();
    bq_lowpass(&th_lp, 70.0f + 230.0f * near, 2.0f);
    th_np = 3u + (uint32_t)(rrnd() * 5.99f);
    for (k = 0; k < th_np; k++) {
        th_p[k].at = k ? rrnd() * spread : 0.02f + 0.3f * d * rrnd();
        th_p[k].amp = k ? 0.3f + 0.7f * rrnd() : 1.0f;
        th_p[k].att = (0.04f + 0.45f * d) * (0.5f + rrnd());
        th_p[k].dec = 0.5f + 2.0f * rrnd() + 1.5f * d;
        th_end = maxf(th_end, th_p[k].at + th_p[k].att + 5.0f * th_p[k].dec);
    }
    th_crack = near > 0.55f ? (near - 0.55f) * 2.2f : 0.0f;
    th_ck = exp2_(-1.4426950f / ((0.05f + 0.15f * rrnd()) * FS));
    rn_thunders++;
    tk_thunder(near);
}
static void thunder_start(void)              /* the storm's own: near when it pours */
{
    thunder_go(clampf(rrnd() * (1.25f - rn_s), 0.0f, 1.0f));
}
static void thunder_block(void)              /* the peals' envelope, rolling (a slow random sway in it) */
{
    float e = 0.0f;
    uint32_t k;
    if (!th_on)
        return;
    th_t += (float)BLK / FS;
    for (k = 0; k < th_np; k++) {
        float u = th_t - th_p[k].at;
        if (u > 0.0f)
            e += th_p[k].amp * (u < th_p[k].att ? u / th_p[k].att
                                                : exp2_(-1.4426950f * (u - th_p[k].att) / th_p[k].dec));
    }
    if (th_mod_n) {
        th_mod_n--;
    } else {
        th_mod_t = 0.5f + 0.5f * rrnd();
        th_mod_n = 25u + (uint32_t)(rrnd() * 60.0f);
    }
    th_mod += (th_mod_t - th_mod) * 0.08f;
    e = minf(e, 1.4f) * th_lvl * th_mod * rn_gate * TH_GAIN;   /* (peals piling up: held under) */
    th_denv = (e - th_env) * (1.0f / (float)BLK);
    if (th_t > th_end) {
        th_on = 0;
        th_env = th_denv = 0.0f;
    }
}
static void rain_block(void)
{
    float want = playing && !frozen ? kick_gate : 0.0f, i, f, rms, step = (float)BLK / FS;
    rn_gate += (want - rn_gate) * k_rgate;
    if (rn_front) {                          /* the fronts: a lull, steady rain or a squall */
        rn_front--;
    } else {
        float r = rrnd();
        rn_mood = r < 0.3f ? 0.3f : r < 0.72f ? 1.0f : 1.8f;
        rn_front = (uint32_t)((20.0f + 50.0f * rrnd()) / ev_speed * FS / (float)BLK);
    }
    rn_st = clampf(rn_amt * (1.0f + evolve * (rn_mood - 1.0f)), 0.0f, 1.0f);   /* (RAIN and EVOLVE move it within a front) */
    rn_s += (rn_st - rn_s) * pole(rn_amt <= 0.0f ? 1.5f : (rn_st > rn_s ? 10.0f : 16.0f) / ev_speed, (float)BLK);
    if (rn_gust_n) {                         /* gusts */
        rn_gust_n--;
    } else {
        rn_gust_t = rbip() * (0.25f + 0.75f * evolve);
        rn_gust_n = (uint32_t)((1.5f + 5.0f * rrnd()) / ev_speed * FS / (float)BLK);
    }
    rn_gust += (rn_gust_t - rn_gust) * k_gust;
    i = clampf(rn_s * (1.0f + 0.35f * rn_gust), 0.0f, 1.0f);
    f = minf(1.0f, 8.0f * rn_s) * rn_gate;   /* (in from nothing) */
    rn_g = 1.0f - RN_TOP * i * i;
    rn_wp = (1200.0f + 8500.0f * i * (0.4f + 0.6f * i)) / FS;   /* dense even when light: a fine hiss of drops */
    rms = (0.008f + 0.055f * i) * f;
    rn_wamp = rms * 1.6f / rn_sqrt(rn_wp * (1.0f / 7.0f));
    rn_wk = 1.0f - exp2_(-1.4426950f * 6.2831853f * (2600.0f + 5000.0f * i) / FS);
    rn_bal = 0.3f * rn_gust;
    rn_ramp = 0.3f * i * i * f;
    rn_tp = (2.0f + 50.0f * i) / FS;
    rn_tamp = (0.05f + 0.07f * i) * f;
    rn_bp = (0.3f + 10.0f * i) / FS;
    rn_bamp = 0.07f * f;
    if (rn_gap) {                            /* thunder, when it pours: up to 2.5 a minute; 18 s apart at least */
        rn_gap--;
    } else if (rn_s > 0.35f && rn_gate > 0.5f && !th_on) {
        float x = (rn_s - 0.35f) / 0.65f;
        if (rrnd() < 2.5f / 60.0f * x * rn_sqrt(x) * step) {
            thunder_start();
            rn_gap = (uint32_t)(18.0f / ev_speed * FS / (float)BLK);
        }
    }
    thunder_block();
}
static inline void rain_tick(float *l, float *r)
{
    float ol = 0.0f, orr = 0.0f, tl = 0.0f, tr = 0.0f, sl, sr;
    uint32_t k;
    if (rn_gate > 1e-4f && rn_s > 1e-4f) {
        int c;
        float w[2];
        for (c = 0; c < 2; c++) {            /* the sizzle: tiny drops, each a click; the roar under a downpour */
            float x = 0.0f, y;
            if (rrnd() < rn_wp) {
                float u = rrnd();
                x = (rrnd() < 0.5f ? -rn_wamp : rn_wamp) * u * u * u;
            }
            y = 0.834f * (rn_why[c] + x - rn_whx[c]);   /* highpass ~700 Hz */
            rn_whx[c] = x;
            rn_why[c] = y;
            rn_wl[c] += (y - rn_wl[c]) * rn_wk; /* lowpass, brighter as it pours */
            w[c] = rn_wl[c];
            if (rn_ramp > 1e-5f) {
                rn_r1[c] += (rbip() - rn_r1[c]) * 0.226f;   /* ~900 Hz, twice, less what is under ~150 Hz */
                rn_r2[c] += (rn_r1[c] - rn_r2[c]) * 0.226f;
                rn_rh[c] += (rn_r2[c] - rn_rh[c]) * 0.042f;
                w[c] += rn_ramp * (rn_r2[c] - rn_rh[c]);
            }
        }
        ol = w[0] * (1.0f - rn_bal);
        orr = w[1] * (1.0f + rn_bal);
        if (rrnd() < rn_tp) {                /* a drop taps something: a ring at its pitch, 1 - 13 ms */
            uint32_t j = 0;
            float hz = 700.0f * exp2_(2.7f * rrnd()), tau = rrnd() < 0.8f ? 0.0012f + 0.003f * rrnd()
                                                                           : 0.005f + 0.008f * rrnd();
            float rr = exp2_(-1.4426950f / (tau * FS)), u = rrnd(), p = rbip();
            for (k = 1; k < RN_NT; k++)
                if (rn_t[k].left < rn_t[j].left)
                    j = k;
            rn_t[j].c = 2.0f * rr * cos_turns(hz / FS);
            rn_t[j].r2 = rr * rr;
            rn_t[j].y1 = rn_tamp * (0.15f + 0.85f * u * u) * sin_turns(hz / FS);
            rn_t[j].y2 = 0.0f;
            rn_t[j].gl = 1.0f - 0.7f * p;
            rn_t[j].gr = 1.0f + 0.7f * p;
            rn_t[j].left = (int32_t)(6.9f * tau * FS);
        }
        if (rrnd() < rn_bp) {                /* a drop into water: a bubble, 0.9 - 3.6 kHz, rising as it rings */
            uint32_t j = 0;
            float hz = 900.0f * exp2_(2.0f * rrnd()), len = 80.0f + 300.0f * rrnd(), p = rbip();
            for (k = 1; k < RN_NB; k++)
                if (rn_b[k].left < rn_b[j].left)
                    j = k;
            rn_b[j].ph = 0.0f;
            rn_b[j].inc = hz / FS;
            rn_b[j].incm = exp2_((0.4f + 0.7f * rrnd()) / len);
            rn_b[j].amp = rn_bamp * (0.3f + 0.7f * rrnd()) * (1.4f - 0.4f * (hz - 900.0f) / 2700.0f);   /* big: low */
            rn_b[j].dec = exp2_(-6.64f / len);
            rn_b[j].gl = 1.0f - 0.8f * p;
            rn_b[j].gr = 1.0f + 0.8f * p;
            rn_b[j].left = (int32_t)len;
        }
    }
    for (k = 0; k < RN_NT; k++)
        if (rn_t[k].left > 0) {
            float y = rn_t[k].c * rn_t[k].y1 - rn_t[k].r2 * rn_t[k].y2;
            rn_t[k].y2 = rn_t[k].y1;
            rn_t[k].y1 = y;
            rn_t[k].left--;
            tl += y * rn_t[k].gl;
            tr += y * rn_t[k].gr;
        }
    for (k = 0; k < RN_NB; k++)
        if (rn_b[k].left > 0) {
            float y;
            rn_b[k].ph += rn_b[k].inc;
            if (rn_b[k].ph >= 1.0f)
                rn_b[k].ph -= 1.0f;
            rn_b[k].inc *= rn_b[k].incm;
            y = sin_turns(rn_b[k].ph) * rn_b[k].amp;
            rn_b[k].amp *= rn_b[k].dec;
            rn_b[k].left--;
            tl += y * rn_b[k].gl;
            tr += y * rn_b[k].gr;
        }
    sl = RN_WET * rn_g * (ol + tl);          /* the rain: all of it into the room, none dry */
    sr = RN_WET * rn_g * (orr + tr);
    ol = orr = 0.0f;
    if (th_on) {                             /* the thunder: low and wide, a growl over it; the crack into the room */
        float cn = rbip(), a = 0.6f * cn + 0.4f * rbip(), b = 0.6f * cn + 0.4f * rbip(), ya, yb;
        th_env += th_denv;
        th_g1[0] += (a - th_g1[0]) * 0.133f;
        th_g2[0] += (th_g1[0] - th_g2[0]) * 0.05f;
        th_g1[1] += (b - th_g1[1]) * 0.133f;
        th_g2[1] += (th_g1[1] - th_g2[1]) * 0.05f;
        ya = th_env * (2.5f * bq_run(&th_lp, 0, a) + 0.5f * (th_g1[0] - th_g2[0]));
        yb = th_env * (2.5f * bq_run(&th_lp, 1, b) + 0.5f * (th_g1[1] - th_g2[1]));
        ol += ya * (1.0f - 0.5f * th_pan);
        orr += yb * (1.0f + 0.5f * th_pan);
        if (th_crack > 1e-4f) {
            float x = rbip() * (rrnd() < 0.25f ? 1.0f : 0.15f), y = (x - th_cx) * th_crack * TH_CRACK * rn_gate;
            th_cx = x;
            th_crack *= th_ck;
            sl += TH_ROOM * y * (1.0f - 0.5f * th_pan);
            sr += TH_ROOM * y * (1.0f + 0.5f * th_pan);
        }
    }
    *l += ol;
    *r += orr;
    rn_sl = sl;
    rn_sr = sr;
}
static void rain_reset(void)
{
    uint32_t k;
    static const bq_t zb;
    rn_gate = rn_s = rn_st = rn_gust = rn_gust_t = 0.0f;
    rn_front = rn_gust_n = rn_gap = 0;
    rn_sl = rn_sr = 0.0f;
    for (k = 0; k < 2; k++)
        rn_whx[k] = rn_why[k] = rn_wl[k] = rn_r1[k] = rn_r2[k] = rn_rh[k] = th_g1[k] = th_g2[k] = 0.0f;
    for (k = 0; k < RN_NT; k++)
        rn_t[k].left = 0;
    for (k = 0; k < RN_NB; k++)
        rn_b[k].left = 0;
    th_on = 0;
    th_env = th_denv = th_crack = th_cx = 0.0f;
    th_mod = 1.0f;
    th_mod_n = 0;
    th_lp = zb;
    k_rgate = pole(1.5f, (float)BLK);
    k_gust = pole(1.2f, (float)BLK);
}

/* the TAPE, on all of it after the FILTER: wow (a slow, uneven waver of pitch), flutter (a fast, small one), the
 * drift of a worn transport, the peaks saturated, the top darker; past half, now and then the tape lifts off the
 * head for a moment (a dip, duller). At 0 a straight wire, 6.8 ms late */
#define TP_N 512u
#define TP_D0 150.0f
static float tp_buf[2][TP_N];
static uint32_t tp_w, tp_drn, tp_dropn;
static float tp_amt, tp_g, tp_d = TP_D0, tp_dd, tp_wow, tp_wrate = 0.55f, tp_f1, tp_f2, tp_dr, tp_drt;
static float tp_s, tp_k = 1.0f, tp_drive = 1.0f, tp_inv = 1.0f, tp_lp[2], tp_drop = 1.0f, tp_dropt = 1.0f;
static float k_tpdr, k_tpdrop;
static void tape_block(void)
{
    float g, w, d, fc, step = (float)BLK / FS;
    tp_g += (tp_amt - tp_g) * k_filt;
    g = tp_g;
    tp_wow += tp_wrate * step;
    if (tp_wow >= 1.0f) {                    /* each turn of the wow a little different */
        tp_wow -= 1.0f;
        tp_wrate = 0.4f + 0.3f * rrnd();
    }
    tp_f1 += 6.3f * step;
    if (tp_f1 >= 1.0f)
        tp_f1 -= 1.0f;
    tp_f2 += 10.7f * step;
    if (tp_f2 >= 1.0f)
        tp_f2 -= 1.0f;
    if (tp_drn) {
        tp_drn--;
    } else {
        tp_drt = rbip();
        tp_drn = (uint32_t)((0.8f + 2.0f * rrnd()) * FS / (float)BLK);
    }
    tp_dr += (tp_drt - tp_dr) * k_tpdr;
    w = g * (0.35f + 0.65f * g);             /* wow and drift: +-130 samples (about +-25 cents) at full */
    d = TP_D0 + w * (85.0f * sin_turns(tp_wow) + 45.0f * tp_dr) + g * (sin_turns(tp_f1) + 0.45f * sin_turns(tp_f2));
    tp_dd = (d - tp_d) * (1.0f / (float)BLK);
    if (tp_dropn) {
        if (!--tp_dropn)
            tp_dropt = 1.0f;
    } else if (g > 0.45f && rrnd() < (g - 0.45f) * (g - 0.45f) * 0.6f * step) {   /* at full, one in ~6 s */
        tp_dropt = 0.3f + 0.45f * rrnd();
        tp_dropn = 1u + (uint32_t)((0.04f + 0.18f * rrnd()) * FS / (float)BLK);
    }
    tp_drop += (tp_dropt - tp_drop) * k_tpdrop;
    tp_s = minf(1.0f, 4.0f * g);
    fc = (9800.0f - 6600.0f * g) * (0.35f + 0.65f * tp_drop);
    tp_k = 1.0f - exp2_(-1.4426950f * 6.2831853f * fc / FS);
    tp_drive = 1.0f + 2.4f * g;
    tp_inv = 1.0f / tp_drive;
}
static inline void tape_tick(float *l, float *r)
{
    float rp, fr, o[2];
    int32_t i0, i1, c;
    tp_d += tp_dd;
    tp_buf[0][tp_w] = *l;
    tp_buf[1][tp_w] = *r;
    rp = (float)tp_w - tp_d;
    if (rp < 0.0f)
        rp += (float)TP_N;
    i0 = (int32_t)rp;
    fr = rp - (float)i0;
    i1 = (i0 + 1) & (int32_t)(TP_N - 1u);
    for (c = 0; c < 2; c++) {
        float a = tp_buf[c][i0], u, y;
        a += (tp_buf[c][i1] - a) * fr;
        u = clampf(a * tp_drive, -1.5f, 1.5f);   /* a cubic: unity low down, flat at the top */
        y = (u - 0.14814815f * u * u * u) * tp_inv;
        y = a + tp_s * (y - a);
        tp_lp[c] += (y - tp_lp[c]) * tp_k;
        y += tp_s * (tp_lp[c] - y);
        o[c] = y * tp_drop;
    }
    *l = o[0];
    *r = o[1];
    tp_w = (tp_w + 1u) & (TP_N - 1u);
}
static void tape_reset(void)
{
    uint32_t i;
    for (i = 0; i < TP_N; i++)
        tp_buf[0][i] = tp_buf[1][i] = 0.0f;
    tp_w = tp_drn = tp_dropn = 0;
    tp_d = TP_D0;
    tp_dd = tp_dr = tp_drt = 0.0f;
    tp_g = tp_amt;
    tp_lp[0] = tp_lp[1] = 0.0f;
    tp_drop = tp_dropt = 1.0f;
    k_tpdr = pole(0.6f, (float)BLK);
    k_tpdrop = pole(0.012f, (float)BLK);
}

/* the vault's input: nothing under 300 Hz goes in (two biquads, a 4th-order Butterworth) */
static bq_t vin1, vin2;

/* the built-in speaker (nothing in the jack): a 4th-order highpass at 200 Hz (a little speaker only rattles and
 * clips on what is under it), the limiter a dB lower; crossfaded over 50 ms on a plug */
static bq_t spk1, spk2;
static float spk_w, spk_to, k_spk;

/* the limiter, last: 1.45 ms of lookahead and the peak held that long, so the gain is down before the peak gets
 * there. -5 dBFS (headphones), -6 dBFS (the speaker), before MASTER; the ceiling under it for what slips through */
#define LA 32u
#define LIM_HP 0.56f
#define LIM_SPK 0.5f
static float la_buf[2][LA];
static uint32_t la_w, lm_hold;
static float lm_env, lm_g = 1.0f, k_lma, k_lmr, k_lme;

static float lim_gr = 0.0f, lim_g = 1.0f, lim_dg = 0.0f, lim_peak;
static uint32_t lim_n;
static float lim_att, lim_rel;
static float g_lin, g_grn, g_mix, g_gate;   /* smoothed: linear, cloud, wet share, the pause gate */
static float k_g, k_gate;
static float lvl;
static float prev_l, prev_r;
static uint8_t half;

/* Tomba's DynamicsCompressorNode: -14 dB threshold, 6:1, 8 dB knee, 4 ms attack, 300 ms release, and the
 * makeup gain Web Audio adds on its own (0.6 of the full-range reduction: +7 dB) */
static float lim_curve(float x)
{
    const float T = -14.0f, R = 6.0f, W = 8.0f;
    float o = x - T;
    if (2.0f * o < -W)
        return x;
    if (2.0f * fabs_(o) <= W) {
        float z = o + W * 0.5f;
        return x + (1.0f / R - 1.0f) * z * z / (2.0f * W);
    }
    return T + o / R;
}

/* ----------------------------------------------------------------------------------------- control --- */
static float tgt_lin(void) { return frozen ? 0.0f : cos_turns(mac.strength * 0.25f); }
static float tgt_grn(void) { return frozen ? 1.0f : sin_turns(mac.strength * 0.25f); }
static float t_lin, t_grn, t_mix, t_dir;   /* this block's targets */
static float g_dir;                  /* the drone's own path, smoothed (0 while frozen) */
static float t_send, g_send, t_ddir, g_ddir;   /* the drone into the memory, and on its own path (below) */
/* The drone goes two ways: into the memory (the cloud re-dreams it, unpumped) and on its own path (pumped). With
 * the pump at 0 it is half and half, which keeps Tomba's boot level (tools/render.c boot: -20.7 dBFS, as before).
 * As PUMP rises, the drone moves off the cloud (to 10 %) and onto its own path, the power kept: else the steady
 * cloud would hide the pump. */
#define DRONE_SEND 0.5f
#define DRONE_DIRECT 1.3f
#define CLOUD_K PAD_TRIM             /* the cloud gives back about what the memory took, then the trim */

static void control_block(void)
{
    uint32_t i;
    drain();
    for (i = 0; i < NV; i++)
        if (vo[i].on)
            voice_block(&vo[i]);
    vault_block();
    pump_block();
    ticks_block();
    rain_block();
    tape_block();
    filter_block();
    delay_block();
    kick_gate += ((drone_note >= 0 ? 1.0f : 0.0f) - kick_gate) * k_kgate;
    if (ev_next)
        ev_next--;
    else {
        if (drone_note >= 0 && playing && !frozen && evolve >= 0.05f && tb_morph(0) >= 1.0f)
            evolve_move();
        ev_next = (uint32_t)((20.0f + 60.0f * (1.0f - evolve)) / ev_speed * (0.5f + wrnd()) * FS / (float)BLK);
    }
    if (clr_state == 1u && clr_g < 1e-3f) {  /* start over: the cloud is out, the loop is zeroed */
        clr_state = 2;
        clr_pos = 0;
    }
    if (clr_state == 2u) {
        uint32_t n = MEM_N - clr_pos < 4096u ? MEM_N - clr_pos : 4096u, j;
        for (j = 0; j < n; j++)
            mem[clr_pos + j] = 0;
        clr_pos += n;
        if (clr_pos >= MEM_N) {
            mem_lap = 0;
            clr_state = 3;
        }
    }
    if (clr_wait)
        clr_wait--;
    if (clr_state == 3u && !clr_wait)       /* (after the drone's fade, so the loop doesn't keep its last breath) */
        clr_state = 0;
    bq_lowpass(&cloud_lp, 1200.0f * exp2_(mac.timbre * 1.85f), 1.0f);
    t_lin = tgt_lin();               /* equal-power (cos/sin of strength): -3 dB each at the middle, no dip */
    t_grn = tgt_grn();
    t_dir = frozen ? 0.0f : 1.0f;    /* frozen: only the cloud plays, the drone's own path too */
    t_send = DRONE_SEND * (1.0f - 0.8f * pump_depth);
    t_ddir = exp2_(0.5f * log2_(DRONE_DIRECT * DRONE_DIRECT + CLOUD_K * CLOUD_K * (DRONE_SEND * DRONE_SEND - t_send * t_send)));
    t_mix = maxf(TB_BREATH_FLOOR, mac.breath);
}

/* above 0.7 the output bends smoothly toward 0.98 instead of clipping (the compressor should keep it below) */
static inline float ceiling(float x)
{
    float a = fabs_(x), u;
    if (a <= 0.7f)
        return x;
    u = (a - 0.7f) * (1.0f / 0.28f);
    u = u * (27.0f + u * u) / (27.0f + 9.0f * u * u);        /* tanh, rational */
    u = 0.7f + 0.28f * minf(u, 1.0f);
    return x < 0.0f ? -u : u;
}

#ifndef TB_PROBE
#define TB_PROBE(dl, dr, wl, wr)     /* (the Mac test's tap on the vault's in and out: tools/render.c) */
#endif

/* one engine sample */
static void engine_tick(float *ol, float *orr)
{
    uint32_t i;
    float pl = 0.0f, pr = 0.0f, dl = 0.0f, dr = 0.0f, cl, cr, sl, sr, wl, wr, ml, mr, b, dg;
    if (ctl == 0u)
        control_block();
    if (++ctl >= BLK)
        ctl = 0;
    /* the notes, and the drone apart */
    for (i = 0; i < NV; i++)
        if (vo[i].on) {
            float m = voice_tick(&vo[i]);
            if (vo[i].drone) {
                dl += m * vo[i].pl;
                dr += m * vo[i].pr;
            } else {
                pl += m * vo[i].pl;
                pr += m * vo[i].pr;
            }
        }
    g_gate += ((playing ? 1.0f : 0.0f) - g_gate) * k_gate;
    pl *= g_gate;
    pr *= g_gate;
    dl *= g_gate;
    dr *= g_gate;
    /* the memory records the notes and half the drone (unpumped); the cloud re-dreams them */
    if (playing && !frozen && !clr_state)
        mem_write((pl + pr + g_send * (dl + dr)) * 0.5f);
    if (playing) {                                 /* (paused, the wait holds: the cloud resumes where it was) */
        next_grain -= 1.0f;
        while (next_grain <= 0.0f) {               /* density 6 + 16 strength a second, +-30 % jitter: it breathes */
            float density = 6.0f + mac.strength * 16.0f;
            spawn_grain();
            next_grain += FS / density * (0.7f + 0.6f * rnd());
        }
    }
    grains_tick(&cl, &cr);
    clr_g += ((clr_state ? 0.0f : 1.0f) - clr_g) * k_clr;
    cl *= clr_g;
    cr *= clr_g;
    cl = bq_run(&cloud_lp, 0, cl);
    cr = bq_run(&cloud_lp, 1, cr);
    /* equal-power crossfade: strength (the memory above took the pad at its own level; the trim comes here) */
    g_lin += (t_lin - g_lin) * k_g;
    g_grn += (t_grn - g_grn) * k_g;
    g_mix += (t_mix - g_mix) * k_g;
    g_dir += (t_dir - g_dir) * k_g;
    g_send += (t_send - g_send) * k_g;
    g_ddir += (t_ddir - g_ddir) * k_g;
    pump_g += (pump_t - pump_g) * k_pump;          /* (5 ms: the duck lands fast but does not click) */
    dg = g_dir * g_ddir;
    sl = (pl * g_lin + cl * g_grn) * PAD_TRIM + dl * pump_g * dg;
    sr = (pr * g_lin + cr * g_grn) * PAD_TRIM + dr * pump_g * dg;
    /* the vault, fed nothing under 300 Hz: the room rings bright and stays out of the low end. REVERB is the drone's
     * send into it and the room comes back whole (the same mix as a wet/dry crossfade, the room linear), so the rain
     * goes in at its own level, all of it, whatever REVERB is. Turned down, REVERB lets the room ring out */
    b = g_mix;
    {
        float vl = bq_run(&vin2, 0, bq_run(&vin1, 0, sl)), vr = bq_run(&vin2, 1, bq_run(&vin1, 1, sr));
        vault_tick(vl * b + rn_sl, vr * b + rn_sr, &wl, &wr);
    }
    TB_PROBE(sl * b, sr * b, wl, wr);        /* (the room's own gain: what went in, what came out) */
    ml = sl * (1.0f - b) + wl;
    mr = sr * (1.0f - b) + wr;
    /* the compressor, stereo-linked, its gain computed every 4 samples. It listens as if the pump were not there
     * (what the pump took from the dry drone, added back): else it would swell back every duck */
    dg *= (1.0f - pump_g) * (1.0f - b);
    lim_peak = maxf(lim_peak, maxf(fabs_(ml + dl * dg), fabs_(mr + dr * dg)));
    if (++lim_n >= 4u) {
        float x = lin2db(lim_peak), want = lim_curve(x) - x, g;
        lim_gr += (want - lim_gr) * (want < lim_gr ? lim_att : lim_rel);
        g = db2lin(lim_gr + 7.0f);
        lim_dg = (g - lim_g) * 0.25f;
        lim_peak = 0.0f;
        lim_n = 0;
    }
    lim_g += lim_dg;
    ml *= lim_g;
    mr *= lim_g;
    /* the DELAY on everything, the TICKS' throws into it, the TICKS dry after it, the RAIN; the PULSE under it,
     * dry (no echo, no room); the FILTER on all of it, then the TAPE */
    {
        float tl = 0.0f, tr = 0.0f, ts;
        ticks_tick(&tl, &tr, &ts);
        delay_tick(&ml, &mr, ts);
        ml += tl;
        mr += tr;
    }
    rain_tick(&ml, &mr);
    {
        float k = kick_tick();
        ml = filter_run(0, ml + k);
        mr = filter_run(1, mr + k);
    }
    tape_tick(&ml, &mr);                     /* the TAPE on all of it */
    /* the speaker's highpass, crossfaded in while nothing is in the jack */
    {
        float hl = bq_run(&spk2, 0, bq_run(&spk1, 0, ml)), hr = bq_run(&spk2, 1, bq_run(&spk1, 1, mr));
        spk_w += (spk_to - spk_w) * k_spk;
        ml += (hl - ml) * spk_w;
        mr += (hr - mr) * spk_w;
    }
    /* the limiter: the peak 32 samples ahead sets the gain the sample leaving now gets */
    {
        float a = maxf(fabs_(ml), fabs_(mr)), thr = LIM_HP + (LIM_SPK - LIM_HP) * spk_w, want, xl, xr;
        if (a >= lm_env) {
            lm_env = a;
            lm_hold = LA;
        } else if (lm_hold) {
            lm_hold--;
        } else {
            lm_env += (a - lm_env) * k_lme;
        }
        want = lm_env > thr ? thr / lm_env : 1.0f;
        lm_g += (want - lm_g) * (want < lm_g ? k_lma : k_lmr);
        xl = la_buf[0][la_w];
        xr = la_buf[1][la_w];
        la_buf[0][la_w] = ml;
        la_buf[1][la_w] = mr;
        if (++la_w >= LA)
            la_w = 0;
        ml = ceiling(xl * lm_g);
        mr = ceiling(xr * lm_g);
    }
    lvl += (maxf(fabs_(ml), fabs_(mr)) - lvl) * 0.0005f;
    *ol = ml;
    *orr = mr;
    frames++;
}

/* ------------------------------------------------------------------------------------------- public --- */
void tb_init(uint32_t seed)
{
    uint32_t i;
    float *p;
    for (i = 0; i < MEM_N; i++)
        mem[i] = 0;
    for (p = line_buf; p < line_buf + sizeof line_buf / sizeof line_buf[0]; p++)
        *p = 0.0f;
    for (p = ap_buf; p < ap_buf + sizeof ap_buf / sizeof ap_buf[0]; p++)
        *p = 0.0f;
    for (i = 0; i < ER_N; i++)
        er_buf[0][i] = er_buf[1][i] = 0.0f;
    for (i = 0; i < NV; i++)
        vo[i].on = 0, vo[i].level = 0.0f;
    for (i = 0; i < NG; i++)
        gr[i].on = 0;
    drone_note = drone_last = -1;            /* silent: the first note sets the drone */
    drone_kind = TB_DRONE_FIFTH;
    for (i = 0; i < DL_N; i++)
        dl_buf[i] = 0;
    dl_w = 0;
    dl_t = dl_lp = dl_hpx = dl_hpy = 0.0f;
    dl_dry = cos_turns(0.25f * dl_mix);
    dl_wet = sin_turns(0.25f * dl_mix);
    k_dlt = pole(0.25f, (float)BLK);
    for (i = 0; i < LA; i++)
        la_buf[0][i] = la_buf[1][i] = 0.0f;
    la_w = lm_hold = 0;
    lm_env = 0.0f;
    lm_g = 1.0f;
    k_lma = 1.0f - exp2_(-1.4426950f * 3.0f / (float)LA);   /* 95 % of the way down within the lookahead */
    k_lmr = pole(0.2f, 1.0f);
    k_lme = pole(0.05f, 1.0f);
    kick_gate = kick_amp = kick_penv = kick_ph = kick_atk = 0.0f;
    ticks_reset();
    rain_reset();
    tape_reset();
    beats = 0;
    beat_pos = 0.0f;
    k_kpitch = exp2_(-1.4426950f / (0.035f * FS));
    k_kdec = exp2_(-1.4426950f / (0.2f * FS));
    k_katk = 1.0f / (0.004f * FS);
    k_kgate = pole(1.0f, (float)BLK);
    {
        static const bq_t zb;
        kick_lp = vin1 = vin2 = spk1 = spk2 = zb;
    }
    bq_lowpass(&kick_lp, 110.0f, -3.0103f);
    bq_highpass(&vin1, 300.0f, 0.5412f);
    bq_highpass(&vin2, 300.0f, 1.3066f);
    bq_highpass(&spk1, 200.0f, 0.5412f);
    bq_highpass(&spk2, 200.0f, 1.3066f);
    spk_w = spk_to;
    k_spk = pole(0.05f, 1.0f);
    pump_ph = 0.0f;
    pump_t = pump_g = 1.0f;
    clk_n = clk_at = clk_until = clk_mark = clk_mark_n = 0;
    clk_spt = 0.0f;
    {
        static const bq_t zero;
        cloud_lp = zero;
    }
    {
        static const svf_t zs;
        f_lp = f_hp = zs;
    }
    filt_now = filt_pos;
    evh[0] = evt[0] = evh[1] = evt[1] = 0;
    mote_head = mote_tail = 0;
    playing = 1;
    frozen = 0;
    frames = ctl = 0;
    beat_at = 0u - BEAT_GAP;             /* so the first beat fires */
    k_vgain = pole(2.0f, (float)BLK);
    k_clr = pole(0.15f, 1.0f);
    clr_g = 1.0f;
    clr_state = 0;
    clr_wait = 0;
    morph_n = 0;
    morph_from = -1;
    ev_next = (uint32_t)(40.0f * FS / (float)BLK);
    ev_base = 0.0f;
    mem_w = 0;
    mem_lap = 0;
    mem_odd = 0;
    next_grain = 0.0f;
    er_w = 0;
    lim_gr = 0.0f;
    lim_g = 1.0f;
    lim_dg = lim_peak = 0.0f;
    lim_n = 0;
    lvl = prev_l = prev_r = 0.0f;
    half = 0;
    rng_a = seed;
    wx ^= seed * 2246822519u;
    if (!wx)
        wx = 1;
    k_g = pole(0.04f, 1.0f);                 /* setTargetAtTime(..., 0.04): Tomba's macro smoothing */
    k_gate = pole(0.03f, 1.0f);
    k_pump = pole(0.005f, 1.0f);
    k_filt = pole(0.04f, (float)BLK);
    g_dir = t_dir = 1.0f;
    g_send = t_send = DRONE_SEND;
    g_ddir = t_ddir = DRONE_DIRECT;
    lim_att = pole(0.004f, 4.0f);
    lim_rel = pole(0.3f, 4.0f);
    g_lin = t_lin = tgt_lin();
    g_grn = t_grn = tgt_grn();
    g_mix = t_mix = mac.breath;
    g_nact = 0;
    g_gate = 1.0f;
    vault_init();
    bq_lowpass(&cloud_lp, 1200.0f * exp2_(mac.timbre * 1.85f), 1.0f);
    filter_block();
    muted = 0;
}

void tb_set(const tb_macros_t *m)
{
    float d = clampf(m->decay, 4.0f, 30.0f);
    int redo = d != mac.decay;
    mac.strength = clampf(m->strength, 0.0f, 1.0f);
    mac.structure = clampf(m->structure, 0.0f, 1.0f);
    mac.timbre = clampf(m->timbre, 0.0f, 2.0f);
    mac.breath = clampf(m->breath, TB_BREATH_FLOOR, 1.0f);   /* clamped here as well: no route silences the vault */
    mac.decay = d;
    if (redo)
        vault_set(d);
}

void tb_set_color(float c) { color = clampf(c, 0.0f, 1.0f); }
void tb_set_filter(float pos) { filt_pos = clampf(pos, -1.0f, 1.0f); }
void tb_set_keep(float k)
{
    keep = clampf(k, 0.0f, 0.95f);
    keep_in = exp2_(0.5f * log2_(maxf(1.0f - keep * keep, 1e-6f)));
}
void tb_set_env(float attack, float length, float spread, float release)
{
    env_att = clampf(attack, 0.05f, 20.0f);
    env_len = clampf(length, 2.0f, 120.0f);
    env_spread = clampf(spread, 0.0f, 0.5f);
    env_rel = clampf(release, 0.2f, 40.0f);
}
void tb_set_keys(int mode) { keys_mode = (uint8_t)(mode == TB_KEYS_HOLD ? TB_KEYS_HOLD : mode == TB_KEYS_CENTER ? TB_KEYS_CENTER : TB_KEYS_ONESHOT); }
void tb_set_morph(float morph, float swell, float fade)
{
    morph_s = clampf(morph, 2.0f, 120.0f);
    swell_s = clampf(swell, 0.5f, 30.0f);
    fade_s = clampf(fade, 0.5f, 40.0f);
}
void tb_set_evolve(float e) { evolve = clampf(e, 0.0f, 1.0f); }
void tb_set_evolve_speed(float x) { ev_speed = clampf(x, 0.25f, 4.0f); }
float tb_morph(int *from)
{
    float p;
    if (from)
        *from = morph_from;
    if (!morph_n)
        return 1.0f;
    p = (float)(frames - morph_at) / ((float)morph_n * (float)BLK);
    return p >= 1.0f ? 1.0f : p;
}
uint32_t tb_flames(tb_flame_t *out, uint32_t max)
{
    uint32_t i, k = 0;
    for (i = 0; i < NV && k < max; i++) {
        voice_t *v = &vo[i];
        float n;
        if (!v->on || !v->drone || (v->shown < 0.004f && !(v->wait && v->next > 0.0f)))
            continue;
        n = 69.0f + 12.0f * log2_(v->f0 / 440.0f);
        out[k].note = (uint8_t)clampf(n + 0.5f, 0.0f, 127.0f);
        out[k].level = (uint8_t)(clampf(v->shown, 0.0f, 1.0f) * 255.0f);
        out[k].leaving = (uint8_t)(v->target <= 0.0f && !(v->wait && v->next > 0.0f));
        out[k].role = v->role;
        k++;
    }
    return k;
}
void tb_set_drone_level(float x) { drone_lvl = clampf(x, 0.0f, 1.5f); }
void tb_set_delay(float mix, float feedback, int div)
{
    dl_mix = clampf(mix, 0.0f, 1.0f);
    dl_fb = clampf(feedback, 0.0f, 0.9f);
    dl_div = (uint8_t)(div < 0 ? 0 : div >= TB_NDIVS ? TB_NDIVS - 1 : div);
}
float tb_delay_ms(void) { return delay_target() * (1000.0f / FS); }
void tb_set_pulse(float level) { kick_lvl = clampf(level, 0.0f, 1.0f); }
void tb_set_ticks(float level, float busy, float glitch)
{
    tk_lvl = clampf(level, 0.0f, 1.0f);
    tk_busy = clampf(busy, 0.0f, 1.0f);
    tk_glitch = clampf(glitch, 0.0f, 1.0f);
}
void tb_set_rain(float amount)
{
    float a = clampf(amount, 0.0f, 1.0f);
    if (a > 0.0f && rn_amt <= 0.0f)
        rn_front = 0;                        /* from nothing: a front at once (else the aim follows RAIN, rain_block) */
    rn_amt = tk_rain = a;
}
void tb_set_tape(float amount) { tp_amt = clampf(amount, 0.0f, 1.0f); }
uint32_t tb_beats(void) { return beats; }
void tb_set_speaker(int on) { spk_to = on ? 1.0f : 0.0f; }
void tb_reseed(uint32_t seed) { rng_a = seed; }
void tb_play(int on) { playing = (uint8_t)(on != 0); }
int tb_playing(void) { return playing; }
void tb_freeze(int on) { frozen = (uint8_t)(on != 0); }
int tb_frozen(void) { return frozen; }
void tb_panic(void)
{
    uint32_t i;
    muted = 1;
    kick_amp = 0.0f;
    tk_left = 0;
    tk_qn = 0;
    sg_phase = 0;
    th_on = 0;
    th_env = th_denv = 0.0f;
    for (i = 0; i < RN_NT; i++)
        rn_t[i].left = 0;
    for (i = 0; i < RN_NB; i++)
        rn_b[i].left = 0;
    for (i = 0; i < NV; i++)
        vo[i].on = 0;
    for (i = 0; i < NG; i++)
        gr[i].on = 0;
    g_nact = 0;
}

void tb_render(float *lr, uint32_t n)
{
    uint32_t i;
    if (muted) {
        for (i = 0; i < 2u * n; i++)
            lr[i] = 0.0f;
        return;
    }
    for (i = 0; i < n; i++) {               /* 44.1 kHz out: a new engine sample every second frame, the one
                                             * between interpolated (its images land above 20 kHz, 50 dB down) */
        float l, r;
        if (!half) {
            engine_tick(&l, &r);
            lr[2u * i] = (prev_l + l) * 0.5f;
            lr[2u * i + 1u] = (prev_r + r) * 0.5f;
            prev_l = l;
            prev_r = r;
            half = 1;
        } else {
            lr[2u * i] = prev_l;
            lr[2u * i + 1u] = prev_r;
            half = 0;
        }
    }
}

uint32_t tb_motes(tb_mote_t *out, uint32_t max)
{
    uint32_t k = 0;
    while (k < max && mote_tail != mote_head) {
        out[k++] = motes[mote_tail % NMOTES];
        mote_tail++;
    }
    return k;
}
float tb_playhead(void)
{
    float p = (float)mem_w / MEM_FS - lag_sec;
    p -= (float)MEM_SEC * floor_(p / (float)MEM_SEC);
    return p / (float)MEM_SEC;
}
float tb_room_phase(void)
{
    float t = (float)frames / FS;
    return (t - mac.decay * floor_(t / mac.decay)) / mac.decay;
}
float tb_level(void) { return lvl; }
float tb_drone_glow(void)
{
    uint32_t i;
    float m = 0.0f;
    for (i = 0; i < NV; i++)
        if (vo[i].on && vo[i].drone && vo[i].target > 0.0f && vo[i].level > m)
            m = vo[i].level;
    return m;
}
uint32_t tb_candles(tb_candle_t *out, uint32_t max)
{
    uint32_t i, k = 0;
    for (i = 0; i < NV && k < max; i++) {
        voice_t *v = &vo[i];
        float life = 1.0f;
        if (!v->on || v->drone || v->note < 0 || v->level < 0.01f)
            continue;
        if (v->os == 1) {                    /* a one-shot burns down over its whole length */
            uint32_t all = v->att_n + v->hold_n + v->dec_n;
            life = 1.0f - (float)v->t / (float)(all ? all : 1u);
        } else if (v->os == 2) {             /* dropping: gutters out with its level */
            life = v->level;
        }
        out[k].note = (uint8_t)v->note;
        out[k].life = (uint8_t)(clampf(life, 0.0f, 1.0f) * 255.0f);
        out[k].level = (uint8_t)(clampf(v->level, 0.0f, 1.0f) * 255.0f);
        out[k].dropping = (uint8_t)(v->os == 2);
        k++;
    }
    return k;
}
