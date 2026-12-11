/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 pourover */
/* TOMBA-1: the panel, the screen and the settings around the engine (tomba_dsp.c).
 * Part of fm1-base's unity build (device/unity.c, host/plat_host.c), after the platform: gfx.c, announce.c and
 * lib/touch.c are in scope.
 *
 *   A deep drone that evolves, silent at power-on. Every key is the key: the first sets the drone (the key an octave
 *   down and a fifth over it, the octave under that for a floor, the key itself and its fifth on top); another key
 *   moves it there over MORPH (the notes both share stay, the rest cross over one at a time); the drone's own key
 *   lets it go. It never sits still: EVOLVE moves each part's level, light, place and pitch, and now and then trades
 *   a part for another tone of the chord; SPEED makes all of that slower or faster. A low, muted pulse plays 4/4
 *   under it, a glitchy hi-hat of digital ticks over it, rain around it if you like (a storm that comes and goes,
 *   its thunder setting the ticks off); a long bright room and a ping-pong echo round it, a tape under all of it.
 *
 *   K1 FILTER (left a lowpass, the middle open, right a highpass)   K2 REVERB (wet)   K3 EVOLVE   K4 TAPE (wow,
 *              flutter, saturation, a darker top)
 *   FX held:   K1 DECAY (the room's RT60)   K2 DELAY (wet)   K3 TIME (the echo: 1/4, 3/16, 1/8, 1/8T, 1/16; at
 *              power-on 3/16 or 1/8T, a coin toss at the first drone)   K4 GLITCH (the
 *              ticks: how busy they are, ghosts, rolls and fills, and how many stutter, zap or crush: one value)
 *   ENV held:  K1 SWELL (a drone from nothing; letting go takes 1.5 times it)   K2 SPEED (EVOLVE's, and the storm's)
 *              K3 DRONE (its level)   K4 COLOR
 *   LFO held:  K1 CLOUD (the memory's grains)   K2 STRUCTURE   K3 TIMBRE   K4 MEMORY (kept per lap)
 *   ARP held:  K1 TICKS (their level)   K2 TEMPO   K3 RAIN (the storm's size)   K4 PULSE
 *   SELECT  MORPH: how long a new key takes        ALGO  TEMPO (66.6 BPM at power-on, always; MIDI clock overrides it)
 *   PRESET  the drone: OPEN FIFTH, LOW PAD, FIFTHS, CLUSTER (a sounding one morphs into it)
 *   EDIT    start over: the drone, the memory and the pulse go (the room rings out); the next key starts afresh
 *   HOME    the drone lets go; pressed again, the last one returns
 *   PLAY    play / pause (the room rings out)    REC   freeze forever / thaw    SEQ   a new seed (the grain gesture)
 *   OCT- / OCT+  the keys' octave    SAVE  keep all of it across a power cycle    MASTER  the volume
 *   GLO     Bluetooth MIDI: pressed, the devices around (ALGO picks one); again, connect to it; connected, again lets
 *           it go (and forgets it). Held a second: Bluetooth off / on. The device connected is remembered (SAVE) and
 *           found again at power-on or when it drops out. The keys go out to USB and Bluetooth; MIDI in (notes,
 *           clock) comes from either.
 *   SEL     Bluetooth audio out (fm1.toml bt_audio): pressed, the speakers and headphones (the remembered ones first,
 *           then a scan's; ALGO picks one); again, connect it: the sound goes there and the FM-1's own output is
 *           muted. Connected, again lets it go. Held a second on the list: forget the remembered one picked. The last
 *           one is connected again at power-on (SAVE keeps that) and when it drops out, unless let go by hand.
 *   A 37-key keyboard (M-VAVE's SMK-37 Pro and its kind): its faders, encoders, pads and wheels (kb_take). Any pitch
 *           wheel is INTENSITY, any mod wheel CLOUD. Its AUTO pad plays by itself (ap_frame): round the circle of
 *           fourths from the key, then any key at any time, the settings drifting, rain and thunder coming and going.
 *   The screen: a doorway with the key in it in big dots, a flame for each part of the drone with its note under it.
 *   Whatever you touch fills the screen for a moment, large. The speaker: with nothing in the headphone jack and no
 *   computer recording over USB, nothing under ~200 Hz goes to it (fm1.toml headphones = true, usb_audio_channels). */
#include "tomba_dsp.h"

/* ------------------------------------------------------------------------------------------ settings --- */
#define SET_MAGIC 0x544D4237u                /* "TMB7": the ARP page (TICKS, BUSY, RAIN, PULSE), TAPE, GLITCH. TMB6's
                                              * and TMB5's carry over, the new ones (and TICKS) at their defaults;
                                              * TMB4's what still means the same (the drone, filter, echo, pulse,
                                              * cloud, tempo, Bluetooth device); TMB3's the Bluetooth device, seed,
                                              * octave and tempo */
#define SET_MAGIC_TMB6 0x544D4236u
#define SET_MAGIC_TMB5 0x544D4235u
#define SET_MAGIC_TMB4 0x544D4234u
#define SET_MAGIC_TMB3 0x544D4233u
typedef struct {
    uint32_t magic;
    float filter, reverb, evolve, tape;      /* the four */
    float decay, delay, glitch;              /* FX (TIME: div) */
    float swell, speed, drone_lvl, color;    /* ENV */
    float strength, structure, timbre, keep; /* LFO: Tomba's cloud */
    float ticks, busy, rain, pulse;          /* ARP */
    float morph, tempo;                      /* SELECT, ALGO */
    uint32_t seed;
    int8_t octave;
    uint8_t drone, div;
    uint8_t ble_off;                         /* Bluetooth switched off (GLO held) */
    char dev[21];                            /* the Bluetooth MIDI device to find again ("" none) */
    uint8_t bta_auto;                        /* SEL: the last Bluetooth speaker connected again at power-on (a byte of
                                              * the struct's padding: a TMB7 save from 1.1 reads 0) */
} settings_t;
_Static_assert(sizeof(settings_t) == 120u, "settings_t: TMB7's size (1.1's saves load by it)");
typedef struct {                             /* TMB6's and TMB5's (TMB5: fade where ticks is) */
    uint32_t magic;
    float filter, reverb, evolve, speed;
    float decay, delay, pulse;
    float swell, ticks, drone_lvl, color;
    float strength, structure, timbre, keep;
    float morph, tempo;
    uint32_t seed;
    int8_t octave;
    uint8_t drone, div;
    uint8_t ble_off;
    char dev[21];
} settings6_t;
typedef struct {                             /* TMB4's (2026-12-05, the first drone machine) */
    uint32_t magic;
    float filter, reverb, delay, pulse;
    float decay, feedback, color;
    float attack, length, release, drone_lvl;
    float strength, structure, timbre, keep;
    float pump, tempo;
    uint32_t seed;
    int8_t octave;
    uint8_t drone, hold, rate, div;
    uint8_t ble_off;
    char dev[21];
} settings4_t;
typedef struct {                             /* TMB3's */
    uint32_t magic;
    float strength, structure, timbre, breath, decay, filter, keep, drone_lvl, color;
    float attack, length, spread, release;
    float pump, tempo, shape;
    uint32_t seed;
    int8_t octave;
    uint8_t drone, hold, rate;
    uint8_t ble_off;
    char dev[21];
} settings3_t;
static settings_t set;
static uint8_t set_dirty;
#define FEEDBACK 0.45f                       /* the echo's */
#define FILTER_HOME 0.0f                     /* power-on: OPEN */
#define TEMPO_HOME 66.6f                     /* power-on: always this, whatever was saved */
static float fade_of(float swell) { return swell * 1.5f; }   /* FADE follows SWELL (4 s in, 6 s out at power-on) */

static void settings_defaults(void)
{
    uint32_t j;
    set.magic = SET_MAGIC;
    set.filter = FILTER_HOME;
    set.reverb = 0.18f;
    set.evolve = 0.5f;
    set.tape = 0.0f;
    set.decay = 14.0f;
    set.delay = 0.5f;
    set.glitch = 0.4f;
    set.swell = 4.0f;
    set.speed = 1.0f;
    set.drone_lvl = 1.0f;
    set.color = 0.3f;
    set.strength = 0.89f;                    /* Tomba's boot macros, the cloud's */
    set.structure = 0.71f;
    set.timbre = 1.62f;
    set.keep = 0.6f;
    set.ticks = 0.0f;                        /* the default patch: the drone alone (TICKS, RAIN, PULSE off) */
    set.busy = 0.4f;                         /* (GLITCH's: one value, push_macros) */
    set.rain = 0.0f;
    set.pulse = 0.0f;
    set.morph = 20.0f;
    set.tempo = TEMPO_HOME;
    set.seed = 7840u;
    set.octave = 0;
    set.drone = TB_DRONE_CLUSTER;
    set.div = TB_DIV_DOTTED8;
    set.ble_off = 0;
    for (j = 0; j < sizeof set.dev; j++)
        set.dev[j] = 0;
    set.bta_auto = 0;
}

static int in_range(float v, float lo, float hi) { return v >= lo && v <= hi; }   /* (NaN fails both) */
static int settings_ok(void)
{
    return set.magic == SET_MAGIC && in_range(set.filter, -1, 1) && in_range(set.reverb, 0, 1) &&
           in_range(set.evolve, 0, 1) && in_range(set.tape, 0, 1) && in_range(set.decay, 4, 30) &&
           in_range(set.delay, 0, 1) && in_range(set.glitch, 0, 1) && in_range(set.swell, 0.5f, 30) &&
           in_range(set.speed, 0.25f, 4) && in_range(set.drone_lvl, 0, 1.5f) && in_range(set.color, 0, 1) &&
           in_range(set.ticks, 0, 1) && in_range(set.busy, 0, 1) && in_range(set.rain, 0, 1) &&
           in_range(set.pulse, 0, 1) &&
           in_range(set.strength, 0, 1) && in_range(set.structure, 0, 1) && in_range(set.timbre, 0, 2) &&
           in_range(set.keep, 0, 0.95f) && in_range(set.morph, 2, 120) && in_range(set.tempo, 40, 200) &&
           set.octave >= -2 && set.octave <= 2 && set.drone < TB_DRONE_NONE && set.div < TB_NDIVS &&
           set.ble_off <= 1u && set.dev[20] == 0;
}

/* INTENSITY (any pitch wheel): 0 the patch as set; up, more of everything to come (ticks, rain and thunder, the
 * pulse, EVOLVE's changes sooner and bigger); down, less (the ticks go first, then the pulse and the rain; less room,
 * echo and cloud; EVOLVE stiller). Eased (kb_frame); never saved: the settings stay as they are */
static float inten;
static float more(float v, float to, float up) { return v < to ? v + (to - v) * up : v; }   /* toward TO, never down */
static float less(float dn, float by) { return dn * by < 1.0f ? 1.0f - dn * by : 0.0f; }
static void push_macros(void)
{
    tb_macros_t m;
    float up = inten > 0.0f ? inten : 0.0f, dn = inten < 0.0f ? -inten : 0.0f;
    m.strength = more(set.strength, 0.95f, up) * less(dn, 0.6f);
    m.structure = set.structure;
    m.timbre = set.timbre;
    m.breath = more(set.reverb, 0.35f, up) * less(dn, 0.75f);
    m.decay = set.decay;
    tb_set(&m);
    tb_set_filter(set.filter);
    tb_set_color(set.color);
    tb_set_keep(set.keep);
    tb_set_drone_level(set.drone_lvl);
    tb_set_keys(TB_KEYS_CENTER);
    tb_set_morph(set.morph, set.swell, fade_of(set.swell));
    tb_set_evolve(more(set.evolve, 0.9f, up) * less(dn, 0.8f));
    tb_set_evolve_speed(set.speed * (1.0f + up) / (1.0f + dn));
    tb_set_pump(0.0f, set.tempo, 0, 0.6f);   /* (no pump: the tempo for the pulse and the echo) */
    tb_set_delay(set.delay * less(dn, 0.6f), FEEDBACK, set.div);
    tb_set_pulse(more(set.pulse, 0.4f, up) * less(dn, 1.5f));
    tb_set_ticks(more(set.ticks, 0.5f, up) * less(dn, 2.0f), more(set.glitch, 0.75f, up) * less(dn, 0.5f),
                 more(set.glitch, 0.6f, up) * less(dn, 1.0f));
    tb_set_rain(more(set.rain, 0.7f, up) * less(dn, 1.5f));
    tb_set_tape(set.tape);
}

int tomba_ble_off(void) { return set.ble_off; }

static void keep_device(uint8_t off, const char *dev)   /* a saved Bluetooth device, carried over */
{
    uint32_t j;
    set.ble_off = off <= 1u ? off : 0;
    for (j = 0; j < sizeof set.dev - 1u; j++)
        set.dev[j] = dev[j];
    set.dev[sizeof set.dev - 1u] = 0;
}

void app_init(void)
{
    static union { settings_t s; settings6_t x; settings4_t f; settings3_t o; } u;
    int got = plat_store_load(OBJ_SETTINGS, &u, sizeof u);
    if (got == (int)sizeof set && u.s.magic == SET_MAGIC) {
        set = u.s;
    } else {
        settings_defaults();
        if (got == (int)sizeof(settings6_t) && (u.x.magic == SET_MAGIC_TMB6 || u.x.magic == SET_MAGIC_TMB5)) {
            set.filter = u.x.filter;         /* TMB6, TMB5: all of it but TICKS (its level means less now) */
            set.reverb = u.x.reverb;
            set.evolve = u.x.evolve;
            set.speed = u.x.speed;
            set.decay = u.x.decay;
            set.delay = u.x.delay;
            set.pulse = u.x.pulse;
            set.swell = u.x.swell;
            set.drone_lvl = u.x.drone_lvl;
            set.color = u.x.color;
            set.strength = u.x.strength;
            set.structure = u.x.structure;
            set.timbre = u.x.timbre;
            set.keep = u.x.keep;
            set.morph = u.x.morph;
            set.tempo = u.x.tempo;
            set.seed = u.x.seed;
            set.octave = u.x.octave;
            set.drone = u.x.drone;
            set.div = u.x.div;
            keep_device(u.x.ble_off, u.x.dev);
            if (!settings_ok())
                settings_defaults();
        } else if (got == (int)sizeof(settings4_t) && u.f.magic == SET_MAGIC_TMB4) {   /* TMB4: what still means the same */
            keep_device(u.f.ble_off, u.f.dev);
            set.seed = u.f.seed % 10000u;
            if (u.f.octave >= -2 && u.f.octave <= 2)
                set.octave = u.f.octave;
            if (u.f.drone < TB_DRONE_NONE)
                set.drone = u.f.drone;
            if (u.f.div < TB_NDIVS)
                set.div = u.f.div;
            if (in_range(u.f.tempo, 40, 200))
                set.tempo = u.f.tempo;
            if (in_range(u.f.filter, -1, 1))
                set.filter = u.f.filter;
            if (in_range(u.f.delay, 0, 1))
                set.delay = u.f.delay;
            if (in_range(u.f.pulse, 0, 1))
                set.pulse = u.f.pulse;
            if (in_range(u.f.color, 0, 1))
                set.color = u.f.color;
            if (in_range(u.f.drone_lvl, 0, 1.5f))
                set.drone_lvl = u.f.drone_lvl;
        } else if (got == (int)sizeof(settings3_t) && u.o.magic == SET_MAGIC_TMB3) {   /* TMB3: the player's own */
            keep_device(u.o.ble_off, u.o.dev);
            set.seed = u.o.seed % 10000u;
            if (u.o.octave >= -2 && u.o.octave <= 2)
                set.octave = u.o.octave;
            if (in_range(u.o.tempo, 40, 200))
                set.tempo = u.o.tempo;
        }
    }
    if (!settings_ok())
        settings_defaults();
    if (set.bta_auto > 1u)                   /* (the padding byte of an older save, should it hold anything) */
        set.bta_auto = 0;
    set.tempo = TEMPO_HOME;                  /* power-on is always 66.6 BPM */
    set.drone = TB_DRONE_CLUSTER;            /* and the drone a CLUSTER (PRESET and the pads change it; not kept) */
    set.busy = set.glitch;                   /* BUSY and GLITCH are one value (an older save's GLITCH) */
    set.div = TB_DIV_DOTTED8;                /* the echo: dotted 1/8 or the triplet, a coin toss at the first drone */
    tb_init(set.seed);
    push_macros();
    tb_drone_shape(set.drone);               /* silent until the first key: it sets the drone */
}

/* ----------------------------------------------------------------------------------------------- audio --- */
static float fbuf[2u * APP_BLOCK];
static float gain_now;

/* A 37-key keyboard with pads, encoders and faders: M-VAVE's SMK-37 Pro and its kind (EROK's MKE-P37), as they come,
 * on their first knob and fader bank. Its keys (channel 1) set the drone as the FM-1's do. Taken here, in the audio
 * interrupt, and acted on in the frame (kb_frame): the 8 encoders, CC 48..55 on channel 6 (top row FILTER, EVOLVE,
 * SPEED, TEMPO; bottom row DECAY, DELAY, TAPE, GLITCH); the 4 faders, CC 64..67 on channel 1 (REVERB, TICKS, PULSE, RAIN); the mod
 * wheel, CC 1 (CLOUD); any pitch wheel (INTENSITY); the 16 pads, notes 36..51 on channel 10 (kb_pad). The faders are
 * taken once one has said a value between its ends (a sustain pedal says 0 or 127 on CC 64) or the rest of the
 * keyboard was seen; the pads once it was seen (before, channel 10's notes are notes). The encoders send a count
 * 0..127 and take one back: TOMBA-1 sends its settings to them (kb_frame), so a turn goes on from the setting */
enum { KB_ENC = 0, KB_FAD = 8, KB_MOD = 12, KB_N = 13, KB_PADS = 16 };
static volatile uint8_t kb_val[KB_N], kb_seq[KB_N];   /* the interrupt's: each control's last value, and a count */
static volatile uint8_t kb_pad_vel[KB_PADS], kb_pad_seq[KB_PADS];
static volatile uint16_t kb_wheel = 8192u;
static volatile uint8_t kb_wheel_seq, kb_known;       /* the keyboard seen: an encoder, the mod wheel, a fader */

static int kb_take(uint8_t st, uint8_t d1, uint8_t d2)   /* 1: one of the keyboard's controls (not for the engine) */
{
    uint8_t ch = st & 0x0Fu, ty = st & 0xF0u;
    int i = -1;
    if (ty == 0xE0u) {                       /* a pitch wheel, any channel: INTENSITY */
        kb_wheel = (uint16_t)(d1 | d2 << 7);
        kb_wheel_seq++;
        return 1;
    }
    if (ty == 0xB0u) {
        if (ch == 5u && d1 >= 48u && d1 <= 55u)
            i = KB_ENC + d1 - 48;
        else if (ch == 0u && d1 >= 64u && d1 <= 67u && (kb_known || (d2 && d2 < 127u)))
            i = KB_FAD + d1 - 64;
        else if (d1 == 1u)
            i = KB_MOD;
        if (i < 0)
            return 0;
        kb_val[i] = d2;
        kb_seq[i]++;
        kb_known = 1;
        return 1;
    }
    if (ch == 9u && kb_known && (ty == 0x90u || ty == 0x80u || ty == 0xA0u || ty == 0xD0u)) {   /* the pads */
        if (ty == 0x90u && d2 && d1 >= 36u && d1 <= 51u) {
            kb_pad_vel[d1 - 36u] = d2;
            kb_pad_seq[d1 - 36u]++;
        }
        return 1;                            /* (their releases and pressure: nothing) */
    }
    return 0;
}

static void midi_in(void)                    /* audio interrupt: the packets that came in (notes, clock; the keyboard) */
{
    uint32_t pkt;
    int port;
    while (plat_midi_in(&pkt, &port)) {
        uint8_t st = (uint8_t)(pkt >> 8), d1 = (uint8_t)(pkt >> 16), d2 = (uint8_t)(pkt >> 24);
        if (!kb_take(st, d1, d2))
            tb_midi(st, d1, d2);
    }
}

/* a computer recording the FM-1 over USB (fm1.toml usb_audio_channels = 4: plat_usb_ch answers only while one
 * does; channels 3 and 4 stay silent): what it records is a line, so the speaker's low cut stays off it. Held half a
 * second, so a dropped packet doesn't flip it. (The host always answers: there, the jack alone decides) */
static volatile uint8_t usb_rec;
static uint32_t usb_rec_left;

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i;
    float gain = (float)master_q12 / 4096.0f * 8300000.0f;   /* MASTER, read once a block; 1.0 = full scale */
    midi_in();
    if (n > APP_BLOCK)
        n = APP_BLOCK;
#ifndef PLAT_HOST
    {
        uint32_t run;
        if (plat_usb_ch(0, &run))
            usb_rec_left = 22050u;
        else
            usb_rec_left = usb_rec_left > n ? usb_rec_left - n : 0u;
        usb_rec = (uint8_t)(usb_rec_left != 0u);
    }
#endif
    tb_render(fbuf, n);
    for (i = 0; i < n; i++) {
        gain_now += (gain - gain_now) * 0.004f;               /* ~5 ms: turning MASTER does not click */
        lr[2u * i] = (int32_t)(fbuf[2u * i] * gain_now);
        lr[2u * i + 1u] = (int32_t)(fbuf[2u * i + 1u] * gain_now);
    }
}

void app_panic(void) { tb_panic(); }

/* -------------------------------------------------------------------------------------------- text --- */
static int text_eq(const char *a, const char *b)   /* (no libc string calls on the device) */
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}
static void text_cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (*s)
        *d++ = *s++;
    *d = 0;
}
static void int_text(int32_t v, char *b)
{
    char t[12];
    int n = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    do
        t[n++] = (char)('0' + u % 10u);
    while ((u /= 10u) && n < 11);
    if (v < 0)
        *b++ = '-';
    while (n)
        *b++ = t[--n];
    *b = 0;
}
static void fix2_text(float v, char *b)      /* 0.89 -> ".89", 1.62 -> "1.62" */
{
    int32_t c = (int32_t)(v * 100.0f + 0.5f);
    char t[12];
    b[0] = 0;
    if (c >= 100) {
        int_text(c / 100, t);
        text_cat(b, t);
    }
    t[0] = '.';
    t[1] = (char)('0' + (c / 10) % 10);
    t[2] = (char)('0' + c % 10);
    t[3] = 0;
    text_cat(b, t);
}
static void pct_text(float v, char *b)
{
    int_text((int32_t)(v * 100.0f + 0.5f), b);
    text_cat(b, "%");
}
static void tempo_text(float bpm, char *b)  /* 90 -> "90", 66.6 -> "66.6" */
{
    int32_t d = (int32_t)(bpm * 10.0f + 0.5f);
    char t[3];
    int_text(d / 10, b);
    if (d % 10) {
        t[0] = '.';
        t[1] = (char)('0' + d % 10);
        t[2] = 0;
        text_cat(b, t);
    }
}
static void sec_text(float s, char *b)
{
    char t[12];
    int32_t d = (int32_t)(s * 10.0f + 0.5f);
    if (d < 100) {                            /* one decimal under 10 s */
        int_text(d / 10, b);
        t[0] = '.';
        t[1] = (char)('0' + d % 10);
        t[2] = 0;
        text_cat(b, t);
    } else {
        int_text((int32_t)(s + 0.5f), b);
    }
    text_cat(b, "S");
}
static void hz_text(float hz, char *b)
{
    char t[12];
    if (hz >= 1000.0f) {
        int32_t d = (int32_t)(hz / 100.0f + 0.5f);
        int_text(d / 10, b);
        t[0] = '.';
        t[1] = (char)('0' + d % 10);
        t[2] = 0;
        text_cat(b, t);
        text_cat(b, "K");
    } else {
        int_text((int32_t)(hz + 0.5f), b);
    }
}

static void filter_text(char *b)             /* "LP 1.0K", "OPEN", "HP 450" */
{
    char t[12];
    b[0] = 0;
    if (set.filter == 0.0f) {
        text_cat(b, "OPEN");
        return;
    }
    text_cat(b, set.filter < 0.0f ? "LP " : "HP ");
    hz_text((float)(int32_t)(tb_filter_hz(set.filter) + 0.5f), t);   /* (1 kHz reads 1.0K) */
    text_cat(b, t);
}

static const char *const DRONE_NAME[TB_NDRONES] = {"OPEN FIFTH", "LOW PAD", "FIFTHS", "CLUSTER", "NONE"};
static const char *const NOTE_NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char *const DIV_NAME[TB_NDIVS] = {"1/4", "3/16", "1/8", "1/16", "1/8T"};   /* the echo, a note value */
static const uint8_t DIV_ORDER[TB_NDIVS] = {TB_DIV_QUARTER, TB_DIV_DOTTED8, TB_DIV_EIGHTH, TB_DIV_TRIPLET8,
                                            TB_DIV_SIXTEENTH};   /* TIME's steps, longest first */
static int32_t div_pos(uint32_t div)
{
    int32_t i;
    for (i = 0; i < TB_NDIVS - 1 && DIV_ORDER[i] != div; i++)
        ;
    return i;
}

/* -------------------------------------------------------------------------------------------- the UI --- */
static struct {
    char msg[2][24];                         /* the last message: a name and what it says */
    uint32_t zoom_until;                     /* the screen is the zoom until then (0: not) */
    int32_t zoom_k;                          /* the setting it shows, -1 the message */
#if FM1B_SMK
    uint64_t keys;                           /* (the MKE-P37's 37) */
    uint32_t btn;
#else
    uint32_t keys, btn;
#endif
    uint8_t page;                            /* 0 the four; FX, ENV, LFO or ARP held: 1, 2, 3, 4 */
    uint8_t params_dirty, had_drone, speaker, was_zoom;
    uint8_t time_tossed, time_hand;          /* the echo's power-on coin toss done; TIME set by hand before it */
    int16_t last_drone;                      /* the drone's note the screen last knew */
    int16_t last_key;                        /* the last drone's note (-1: none since power-on) */
    uint32_t frame_n, params_at;
    uint32_t beat_seen, beat_at;             /* the pulse's beats counted; when the last one fell */
    float glow;                              /* the drone's level, eased: the doorway's light */
    uint8_t dev_page;                        /* GLO: the Bluetooth MIDI devices around, listed (lib/btdev) */
    uint32_t glo_t;                          /* GLO went down (0: not held, or its hold already acted) */
    uint32_t dev_at;                         /* the page's last touch: it closes itself after 30 s */
    uint32_t seek_t0, seek_after;            /* finding the remembered device: this scan's start; not before */
    uint8_t spk_page;                        /* SEL: the speakers and headphones, listed (plat_bta_*) */
    uint8_t spk_up, spk_user, spk_tries;     /* Bluetooth audio on; a connect asked by hand; power-on's tries */
    int8_t spk_pick;                         /* ALGO's pick on that list */
    int8_t spk_was;                          /* plat_bta_state() last frame */
    uint32_t sel_t;                          /* SEL went down (0: not held, or its hold already acted) */
    uint32_t spk_at, spk_try_at;             /* the list's last touch (it closes after 30 s); the next try not before */
    char spk_name[17];                       /* the speaker connecting or connected */
} ui;

static void announce(const char *a, const char *b)   /* to a screen reader (announce.c, fm1-reader) only */
{
    char t[48];
    if (ann_on()) {
        t[0] = 0;
        text_cat(t, a);
        if (b && b[0]) {
            text_cat(t, " ");
            text_cat(t, b);
        }
        ann_say(t, 0, ANN_NOW);
    }
}

void app_say(const char *a, const char *b)   /* a message: it fills the screen a moment, and is said */
{
    uint32_t i;
    for (i = 0; i < 23u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.zoom_k = -1;
    ui.zoom_until = (plat_ms() + 1500u) | 1u;
    ui.params_dirty = 1;
    announce(ui.msg[0], ui.msg[1]);
}

static int ap_on(void);
static void speak(void)                      /* a screen reader that has just started listening hears the state */
{
    char t[112], v[12];
    if (ann_on() && ann_where()) {
        int d = tb_drone_note();
        t[0] = 0;
        text_cat(t, APP_NAME ". ");
        if (ap_on())
            text_cat(t, "AUTO. ");
        text_cat(t, DRONE_NAME[set.drone]);
        if (d >= 0) {
            text_cat(t, " IN ");
            text_cat(t, NOTE_NAME[d % 12]);
        }
        text_cat(t, ". REVERB ");
        pct_text(set.reverb, v);
        text_cat(t, v);
        text_cat(t, ". EVOLVE ");
        pct_text(set.evolve, v);
        text_cat(t, v);
        text_cat(t, ". TEMPO ");
        tempo_text(tb_tempo(), v);
        text_cat(t, v);
        text_cat(t, tb_frozen() ? ". FROZEN" : tb_playing() ? ". PLAYING" : ". PAUSED");
        ann_say(t, 0, ANN_NOW);
    }
    ann_tick(plat_ms());
}

enum { K_FILTER, K_REVERB, K_EVOLVE, K_TAPE, K_DECAY, K_DELAY, K_TIME, K_GLITCH, K_SWELL, K_SPEED, K_DRONE, K_COLOR,
       K_CLOUD, K_STRUCTURE, K_TIMBRE, K_MEMORY, K_TICKS, K_ARP_TEMPO, K_RAIN, K_PULSE, K_MORPH, K_TEMPO, K_ALL };   /* (K_ARP_TEMPO: TEMPO, as K_TEMPO) */
#define NPAGES 5                             /* the four, FX, ENV, LFO, ARP: K_MORPH is the first after them */
static const char *const KNOB_NAME[K_ALL] = {"FILTER", "REVERB", "EVOLVE", "TAPE",
                                             "DECAY", "DELAY", "TIME", "GLITCH",
                                             "SWELL", "SPEED", "DRONE", "COLOR",
                                             "CLOUD", "STRUCTURE", "TIMBRE", "MEMORY",
                                             "TICKS", "TEMPO", "RAIN", "PULSE",
                                             "MORPH", "TEMPO"};
static const char *const KNOB_WHERE[K_ALL] = {"K1", "K2", "K3", "K4", "FX + K1", "FX + K2", "FX + K3", "FX + K4",
                                              "ENV + K1", "ENV + K2", "ENV + K3", "ENV + K4",
                                              "LFO + K1", "LFO + K2", "LFO + K3", "LFO + K4",
                                              "ARP + K1", "ARP + K2", "ARP + K3", "ARP + K4", "SELECT", "ALGO"};

static void off_or_pct(float v, char *b)
{
    if (v <= 0.0f) {
        b[0] = 0;
        text_cat(b, "OFF");
    } else {
        pct_text(v, b);
    }
}

static void speed_text(float x, char *b)     /* 0.25 -> "0.3X", 1 -> "1.0X", 4 -> "4.0X" */
{
    int32_t d = (int32_t)(x * 10.0f + 0.5f);
    char t[4];
    int_text(d / 10, b);
    t[0] = '.';
    t[1] = (char)('0' + d % 10);
    t[2] = 'X';
    t[3] = 0;
    text_cat(b, t);
}

static void knob_value(int32_t k, char *b)
{
    b[0] = 0;
    switch (k) {
    case K_FILTER: filter_text(b); break;
    case K_REVERB: off_or_pct(set.reverb, b); break;
    case K_EVOLVE: off_or_pct(set.evolve, b); break;
    case K_TAPE: off_or_pct(set.tape, b); break;
    case K_SPEED: speed_text(set.speed, b); break;
    case K_DECAY: sec_text(set.decay, b); break;
    case K_GLITCH: off_or_pct(set.glitch, b); break;
    case K_RAIN: off_or_pct(set.rain, b); break;
    case K_DELAY: off_or_pct(set.delay, b); break;
    case K_TIME: text_cat(b, DIV_NAME[set.div]); break;
    case K_PULSE: off_or_pct(set.pulse, b); break;
    case K_SWELL: sec_text(set.swell, b); break;
    case K_TICKS: off_or_pct(set.ticks, b); break;
    case K_DRONE: pct_text(set.drone_lvl, b); break;
    case K_COLOR: pct_text(set.color, b); break;
    case K_CLOUD: pct_text(set.strength, b); break;
    case K_STRUCTURE: pct_text(set.structure, b); break;
    case K_TIMBRE: fix2_text(set.timbre, b); break;
    case K_MEMORY: pct_text(set.keep, b); break;
    case K_MORPH: sec_text(set.morph, b); break;
    default: tempo_text(tb_tempo(), b); break;
    }
}

static float lg2(float x)                    /* log2, near enough for a bar (x > 0) */
{
    union { float f; uint32_t u; } b;
    int32_t e;
    float m;
    b.f = x;
    e = (int32_t)((b.u >> 23) & 255u) - 127;
    b.u = (b.u & 0x7FFFFFu) | 0x3F800000u;
    m = b.f - 1.0f;
    return (float)e + m * (1.3466f - 0.3466f * m);
}

static float knob_norm(int32_t k)            /* where its bar reaches, 0..1 (the FILTER: 0.5 is open) */
{
    float v;
    switch (k) {
    case K_FILTER: v = 0.5f + 0.5f * set.filter; break;
    case K_REVERB: v = set.reverb; break;
    case K_EVOLVE: v = set.evolve; break;
    case K_TAPE: v = set.tape; break;
    case K_SPEED: v = 0.5f + 0.25f * lg2(set.speed); break;
    case K_DECAY: v = (set.decay - 4.0f) / 26.0f; break;
    case K_GLITCH: v = set.glitch; break;
    case K_RAIN: v = set.rain; break;
    case K_DELAY: v = set.delay; break;
    case K_TIME: v = (float)(TB_NDIVS - 1 - div_pos(set.div)) / (float)(TB_NDIVS - 1); break;   /* longer: further */
    case K_PULSE: v = set.pulse; break;
    case K_SWELL: v = lg2(set.swell / 0.5f) / lg2(60.0f); break;
    case K_TICKS: v = set.ticks; break;
    case K_DRONE: v = set.drone_lvl / 1.5f; break;
    case K_COLOR: v = set.color; break;
    case K_CLOUD: v = set.strength; break;
    case K_STRUCTURE: v = set.structure; break;
    case K_TIMBRE: v = set.timbre / 2.0f; break;
    case K_MEMORY: v = set.keep / 0.95f; break;
    case K_MORPH: v = lg2(set.morph / 2.0f) / lg2(60.0f); break;
    default: v = (tb_tempo() - 40.0f) / 160.0f; break;
    }
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

static float stepf(float v, int32_t e, float step, float lo, float hi)
{
    v += (float)e * step;
    return v < lo ? lo : v > hi ? hi : v;
}
static float stepx(float v, int32_t e, float ratio, float lo, float hi)   /* multiplicative steps */
{
    while (e > 0) {
        v *= ratio;
        e--;
    }
    while (e < 0) {
        v /= ratio;
        e++;
    }
    return v < lo ? lo : v > hi ? hi : v;
}
#define EIGHTH_OCT 1.0905077f                /* a step of 2^(1/8) */

static void knob_shown(int32_t k);
static void knob_turn(int32_t k, int32_t e)
{
    switch (k) {
    case K_FILTER: {                         /* crossing the middle, it stops at OPEN */
        float was = set.filter;
        set.filter = stepf(set.filter, e, 0.02f, -1, 1);
        if ((was < 0.0f && set.filter > 0.0f) || (was > 0.0f && set.filter < 0.0f) ||
            (set.filter > -0.005f && set.filter < 0.005f))
            set.filter = 0.0f;
        break;
    }
    case K_REVERB: set.reverb = stepf(set.reverb, e, 0.01f, 0, 1); break;
    case K_EVOLVE: set.evolve = stepf(set.evolve, e, 0.02f, 0, 1); break;
    case K_TAPE: set.tape = stepf(set.tape, e, 0.02f, 0, 1); break;
    case K_SPEED: set.speed = stepx(set.speed, e, EIGHTH_OCT, 0.25f, 4); break;
    case K_DECAY: set.decay = stepf(set.decay, e, 0.5f, 4, 30); break;
    case K_GLITCH: set.busy = set.glitch = stepf(set.glitch, e, 0.02f, 0, 1); break;   /* one value: BUSY too */
    case K_RAIN: set.rain = stepf(set.rain, e, 0.02f, 0, 1); break;
    case K_DELAY: set.delay = stepf(set.delay, e, 0.02f, 0, 1); break;
    case K_TIME: set.div = DIV_ORDER[clamp(div_pos(set.div) + (e > 0 ? -1 : 1), 0, TB_NDIVS - 1)]; break;   /* right: longer */
    case K_PULSE: set.pulse = stepf(set.pulse, e, 0.02f, 0, 1); break;
    case K_SWELL: set.swell = stepx(set.swell, e, EIGHTH_OCT, 0.5f, 30); break;
    case K_TICKS: set.ticks = stepf(set.ticks, e, 0.02f, 0, 1); break;
    case K_DRONE: set.drone_lvl = stepf(set.drone_lvl, e, 0.02f, 0, 1.5f); break;
    case K_COLOR: set.color = stepf(set.color, e, 0.02f, 0, 1); break;
    case K_CLOUD: set.strength = stepf(set.strength, e, 0.01f, 0, 1); break;
    case K_STRUCTURE: set.structure = stepf(set.structure, e, 0.01f, 0, 1); break;
    case K_TIMBRE: set.timbre = stepf(set.timbre, e, 0.02f, 0, 2); break;
    case K_MEMORY: set.keep = stepf(set.keep, e, 0.05f, 0, 0.95f); break;
    case K_MORPH: set.morph = stepx(set.morph, e, EIGHTH_OCT, 2, 120); break;
    default: set.tempo = stepf(set.tempo, e, 1.0f, 40, 200); break;   /* TEMPO: a BPM a step (66.6, 67.6 ...) */
    }
    knob_shown(k);
}

static void ap_hand(uint32_t bit);
static void knob_shown(int32_t k)            /* a setting changed: to the engine, and the screen shows it, large */
{
    char t[12];
    ap_hand(1u << k);
    if (k == K_TIME)
        ui.time_hand = 1;
    push_macros();
    set_dirty = 1;
    ui.params_dirty = 1;
    knob_value(k, t);
    if ((k == K_TEMPO || k == K_ARP_TEMPO) && tb_clocked()) {
        app_say("TEMPO", "MIDI CLOCK HAS IT");
        return;
    }
    ui.zoom_k = k;                           /* the screen is this setting, large, a moment */
    ui.zoom_until = (plat_ms() + 1800u) | 1u;
    announce(KNOB_NAME[k], t);
}

static void summon(void)                     /* Tomba: summoning a drone thaws time */
{
    if (tb_frozen())
        tb_freeze(0);
    if (!tb_playing())
        tb_play(1);
    ui.params_dirty = 1;
}

/* ------------------------------------------------------------------------- the buttons (and the pads) --- */
static void act_play(void)                   /* PLAY: the transport outranks the freeze */
{
    if (tb_frozen()) {
        tb_freeze(0);
        tb_play(1);
    } else {
        tb_play(!tb_playing());
    }
    app_say(tb_playing() ? "PLAYING" : "PAUSED", tb_playing() ? "" : "THE ROOM RINGS OUT");
}
static void act_freeze(void)                 /* REC: nothing to freeze while paused */
{
    if (!tb_playing() && !tb_frozen()) {
        app_say("PAUSED", "NOTHING TO FREEZE");
    } else {
        tb_freeze(!tb_frozen());
        app_say(tb_frozen() ? "FROZEN" : "THAWED", tb_frozen() ? "FOREVER" : "");
    }
}
static void act_seed(void)                   /* SEQ: a new seed for the grain gesture */
{
    char t[12];
    set.seed = (plat_ms() * 2654435761u ^ set.seed * 40503u) % 10000u;
    tb_reseed(set.seed);
    set_dirty = 1;
    int_text((int32_t)set.seed, t);
    app_say("SEED", t);
}
static void act_home(void)                   /* HOME: the drone lets go; pressed again, it returns */
{
    if (tb_drone_note() >= 0) {
        tb_drone_let_go();
        app_say("LET GO", "");
    } else if (ui.had_drone) {
        summon();
        tb_drone_again();
        app_say("BACK", DRONE_NAME[set.drone]);
    } else {
        app_say("DRONE", "PLAY A KEY");
    }
}
static void act_start_over(void)             /* EDIT: all of it goes, the room rings out */
{
    if (tb_frozen())
        tb_freeze(0);
    tb_start_over();
    app_say("START OVER", "");
}
static void act_save(void)
{
    if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
        set_dirty = 0;
        app_say("SAVED", "");
    } else {
        app_say("SAVE", "FAILED");
    }
}
#define AP_KIND (1u << 31)                   /* (ap_hand: the drone's kind) */
static void drone_pick(uint32_t kind)        /* PRESET: the drone's kind (a sounding one morphs into it) */
{
    ap_hand(AP_KIND);
    set.drone = (uint8_t)kind;
    set_dirty = 1;
    if (tb_drone_note() >= 0)
        summon();
    tb_drone_shape(set.drone);
    app_say("DRONE", DRONE_NAME[set.drone]);
}

/* ------------------------------------------------------------------------------------ AUTO (a pad) --- */
/* AUTO plays by itself. From the key sounding (or A, with none), round the circle of fourths: each key a fourth up or a
 * fifth down, whichever stays nearer home, twelve of them and home again, each held 8 bars (longer when MORPH is: the
 * crossing and a few seconds more) with the MORPH AUTO started with. Then any key, at any time: 3 to 20 bars, a MORPH
 * of 3 to 45 s, for 6 to 12 keys; then round the circle again from wherever it is, and so on. All the while the
 * settings drift (one every few seconds glides to somewhere new over 8 to 24 s; TICKS, PULSE, RAIN and TAPE are now
 * and then off), the drone's kind and the echo's time change now and then, and thunder comes (often in rain, now and
 * then without). TEMPO, VOLUME, SWELL, MEMORY and the drone's level stay the player's. A setting touched by hand is
 * left alone until AUTO starts again; a key played moves home there and goes round the circle from it; letting the
 * drone go (its key, HOME, START OVER) stops AUTO. Paused or frozen, AUTO waits. Not saved: power-on is not AUTO */
typedef struct {
    float *v;
    float lo, hi, off;                       /* its range; the chance a new place is off (0) */
    uint8_t k;                               /* its knob (ap_hand's bit) */
} ap_par_t;
static const ap_par_t AP_PAR[] = {
    {&set.filter, -0.6f, 0.1f, 0.0f, K_FILTER},   {&set.reverb, 0.12f, 0.55f, 0.0f, K_REVERB},
    {&set.evolve, 0.3f, 0.9f, 0.0f, K_EVOLVE},    {&set.tape, 0.05f, 0.45f, 0.4f, K_TAPE},
    {&set.decay, 8.0f, 26.0f, 0.0f, K_DECAY},     {&set.delay, 0.15f, 0.6f, 0.15f, K_DELAY},
    {&set.glitch, 0.1f, 0.75f, 0.0f, K_GLITCH},   {&set.speed, 0.5f, 2.0f, 0.0f, K_SPEED},
    {&set.color, 0.1f, 0.6f, 0.0f, K_COLOR},      {&set.strength, 0.6f, 0.95f, 0.0f, K_CLOUD},
    {&set.structure, 0.4f, 0.9f, 0.0f, K_STRUCTURE}, {&set.timbre, 0.8f, 1.8f, 0.0f, K_TIMBRE},
    {&set.ticks, 0.1f, 0.55f, 0.35f, K_TICKS},    {&set.pulse, 0.15f, 0.6f, 0.35f, K_PULSE},
    {&set.rain, 0.1f, 0.85f, 0.3f, K_RAIN},
};
#define AP_NPAR (sizeof AP_PAR / sizeof AP_PAR[0])
static struct {
    uint8_t on, phase, moves, left;          /* phase 0: the circle (moves of 12); 1: any key (left before the next
                                              * circle) */
    uint32_t circles;                        /* circles begun (for the simulator) */
    float morph0;                            /* the MORPH AUTO started with: the circle's */
    int16_t home, note;                      /* the circle's home; the key AUTO last played */
    uint32_t r;                              /* its own PRNG */
    uint32_t t, last;                        /* AUTO's clock, ms (stopped while paused or frozen); the frame's */
    uint32_t key_due, mid_due, par_due, thunder_due, key_at;   /* (t; key_at: plat_ms) */
    uint32_t hands;                          /* settings touched by hand (bits: K_*, AP_KIND) */
    uint32_t thunders, drifts;               /* (counted, for the simulator) */
    uint8_t moving[AP_NPAR];
    float to[AP_NPAR], rate[AP_NPAR];        /* each drift's goal, and its step a ms */
} ap;

static float ex2(float y);
static void ap_hand(uint32_t bit) { ap.hands |= bit; }
static int ap_on(void) { return ap.on; }
static uint32_t ap_rnd(void)
{
    ap.r ^= ap.r << 13;
    ap.r ^= ap.r >> 17;
    ap.r ^= ap.r << 5;
    return ap.r;
}
static float ap_uni(float lo, float hi) { return lo + (hi - lo) * (float)(ap_rnd() >> 8) * (1.0f / 16777216.0f); }
static uint32_t ap_bars_ms(float bars) { return (uint32_t)(bars * 240000.0f / tb_tempo()); }

static void ap_key(int32_t note)             /* a key, as a hand would play it (never the drone's own: that lets go) */
{
    if (note == tb_drone_note())
        return;
    summon();
    tb_note_on((int)note, 0.75f);
    ap.note = (int16_t)note;
    ap.key_at = plat_ms() | 1u;
}
static void ap_next_due(void)                /* when the next key comes; the drone's kind and the echo between */
{
    uint32_t hold;
    if (ap.phase == 0) {
        float m = set.morph * 1000.0f + 6000.0f;
        hold = ap_bars_ms(8.0f);
        if ((float)hold < m)
            hold = (uint32_t)m;
    } else {
        if (!(ap.hands & 1u << K_MORPH))     /* any time: a MORPH of 3..45 s (even on a log scale) */
            set.morph = 3.0f * ex2(ap_uni(0.0f, 3.907f));
        hold = ap_bars_ms((float)(3u + ap_rnd() % 18u));
        if ((float)hold < set.morph * 1000.0f + 3000.0f)
            hold = (uint32_t)(set.morph * 1000.0f + 3000.0f);
        push_macros();
    }
    ap.key_due = ap.t + hold;
    ap.mid_due = ap.t + hold / 2u;
}
static void ap_circle(int32_t from)          /* home here: round the circle of fourths from it */
{
    ap.home = ap.note = (int16_t)from;
    ap.phase = 0;
    ap.moves = 0;
    ap.circles++;
    if (!(ap.hands & 1u << K_MORPH) && set.morph != ap.morph0) {   /* the circle's crossings: the MORPH it began with */
        set.morph = ap.morph0;
        push_macros();
    }
    ap_next_due();
}
static void ap_toggle(void)
{
    uint32_t i;
    int32_t d = tb_drone_note();
    if (ap.on) {
        ap.on = 0;
        app_say("AUTO", "OFF");
        return;
    }
    ap.on = 1;
    ap.hands = 0;
    ap.r = (plat_ms() * 2654435761u ^ set.seed * 40503u) | 1u;
    ap.t = 0;
    ap.last = plat_ms();
    ap.thunders = ap.drifts = ap.circles = 0;
    ap.morph0 = set.morph;
    for (i = 0; i < AP_NPAR; i++)
        ap.moving[i] = 0;
    ap.par_due = 1500u;
    ap.thunder_due = 20000u + ap_rnd() % 40000u;
    if (d < 0) {                             /* nothing sounding: AUTO plays the first key (the last drone's, or A) */
        int32_t n = ui.last_key >= 0 ? ui.last_key : 57 + 12 * set.octave;
        ap_key(n);
        ap_circle(n);
    } else {
        summon();
        ap.key_at = plat_ms() | 1u;
        ap_circle(d);
    }
    app_say("AUTO", "ROUND THE FOURTHS");
}

static void ap_settings(uint32_t dt)
{
    uint32_t i;
    int moved = 0;
    if ((int32_t)(ap.t - ap.par_due) >= 0) { /* one setting to somewhere new */
        i = ap_rnd() % AP_NPAR;
        if (!(ap.hands & 1u << AP_PAR[i].k)) {
            const ap_par_t *p = &AP_PAR[i];
            float to = ap_uni(0.0f, 1.0f) < p->off ? 0.0f : ap_uni(p->lo, p->hi), d = to - *p->v;
            ap.to[i] = to;
            ap.rate[i] = (d < 0.0f ? -d : d) / ap_uni(8000.0f, 24000.0f);
            ap.moving[i] = 1;
            ap.drifts++;
        }
        ap.par_due = ap.t + 3000u + ap_rnd() % 6000u;
    }
    for (i = 0; i < AP_NPAR; i++) {
        float *v, step;
        if (!ap.moving[i])
            continue;
        if (ap.hands & 1u << AP_PAR[i].k) {  /* a hand took it */
            ap.moving[i] = 0;
            continue;
        }
        v = AP_PAR[i].v;
        step = ap.rate[i] * (float)dt;
        if (*v < ap.to[i] - step)
            *v += step;
        else if (*v > ap.to[i] + step)
            *v -= step;
        else {
            *v = ap.to[i];
            ap.moving[i] = 0;
        }
        moved = 1;
    }
    if (moved) {
        set.busy = set.glitch;               /* (one value) */
        push_macros();
        set_dirty = 1;
        ui.params_dirty = 1;
    }
}

static void ap_frame(uint32_t now)
{
    uint32_t dt = (int32_t)(now - ap.last) > 0 ? now - ap.last : 0u;   /* (signed: a pad acted on during this frame
                                              * stamps plat_ms, a little after the frame's own now) */
    int32_t d = tb_drone_note();
    ap.last = now;
    if (!ap.on)
        return;
    if ((int32_t)(now - ap.key_at) > 1000) { /* (a key AUTO played has had a moment to sound) */
        if (d < 0) {                         /* the drone let go: AUTO stops */
            ap.on = 0;
            app_say("AUTO", "OFF");
            return;
        }
        if (d != ap.note) {                  /* a key played: home moves there, round the circle again */
            ap.key_at = now | 1u;
            ap_circle(d);
        }
    }
    if (!tb_playing() || tb_frozen())        /* paused or frozen: AUTO waits */
        return;
    if (dt > 200u)
        dt = 200u;
    ap.t += dt;
    ap_settings(dt);
    if ((int32_t)(ap.t - ap.thunder_due) >= 0) {   /* thunder: often in rain, now and then without */
        tb_thunder(ap_uni(0.15f, 1.0f));
        ap.thunders++;
        ap.thunder_due = ap.t + (set.rain >= 0.3f ? 12000u + ap_rnd() % 38000u : 60000u + ap_rnd() % 140000u);
    }
    if (ap.mid_due && (int32_t)(ap.t - ap.mid_due) >= 0) {   /* between keys: the kind, the echo, now and then */
        uint32_t x = ap_rnd() % 100u;
        ap.mid_due = 0;
        if (x < 25u && !(ap.hands & AP_KIND)) {
            set.drone = (uint8_t)((set.drone + 1u + ap_rnd() % (TB_DRONE_NONE - 1u)) % TB_DRONE_NONE);
            tb_drone_shape(set.drone);
            set_dirty = 1;
        } else if (x < 40u && !(ap.hands & 1u << K_TIME)) {
            static const uint8_t DIVS[3] = {TB_DIV_DOTTED8, TB_DIV_TRIPLET8, TB_DIV_EIGHTH};
            set.div = DIVS[ap_rnd() % 3u];
            push_macros();
            set_dirty = 1;
        }
        ui.params_dirty = 1;
    }
    if ((int32_t)(ap.t - ap.key_due) >= 0) { /* the next key */
        int32_t n;
        if (ap.phase == 1 && !ap.left) {     /* enough of any key: round the circle again, from here */
            ap_circle(ap.note);
            app_say("AUTO", "ROUND THE FOURTHS");
        }
        if (ap.phase == 0) {                 /* a fourth up or a fifth down: whichever stays nearer home */
            int32_t up = ap.note + 5, dn = ap.note - 7;
            n = (up - ap.home < ap.home - dn) ? up : dn;
            if (++ap.moves >= 12u) {         /* home again: any key at any time, for 6 to 12 of them */
                ap.phase = 1;
                ap.left = (uint8_t)(6u + ap_rnd() % 7u);
                app_say("AUTO", "ANY KEY, ANY TIME");
            }
        } else {                             /* any other key, within the octave around home */
            int32_t pc = (ap.note % 12 + 1 + (int32_t)(ap_rnd() % 11u)) % 12, lo = ap.home - 6;
            n = lo + ((pc - lo % 12 + 24) % 12);
            ap.left--;
        }
        ap_key(n);
        ap_next_due();
    }
}

/* -------------------------------------------------------------------------------- the keyboard (kb_take) --- */
static const uint8_t KB_KNOB[KB_N] = {K_FILTER, K_EVOLVE, K_SPEED, K_TEMPO, K_DECAY, K_DELAY, K_TAPE, K_GLITCH,
                                      K_REVERB, K_TICKS, K_PULSE, K_RAIN, K_CLOUD};
static struct {
    uint8_t seq[KB_N], pad_seq[KB_PADS], wheel_seq;   /* the interrupt's counts, as last taken */
    uint8_t at[8];                           /* each encoder's count, as far as we know (0xFF: not known) */
    uint8_t shown[8];                        /* the setting it was last given or gave, 0..127 (0xFF: send it) */
    uint8_t top;                             /* INTENSITY at the top (its thunder fired) */
    int8_t said;                             /* INTENSITY last shown, in tens */
    float want;                              /* where the pitch wheel is, -1..1 */
    uint32_t tap_at, tap_ms, tap_n;          /* TAP TEMPO */
} kb;

static float ex2(float y)                    /* 2^y for |y| < 8 (a cubic for the fraction: 1e-4) */
{
    int32_t i = (int32_t)(y + 8.0f) - 8;
    float f = y - (float)i, r = 1.0f + f * (0.6960656f + f * (0.2244399f + f * 0.0794945f));
    for (; i > 0; i--)
        r *= 2.0f;
    for (; i < 0; i++)
        r *= 0.5f;
    return r;
}
static uint32_t knob_cc(int32_t k)           /* a setting as an encoder's count, 0..127 (the FILTER: 64 is open) */
{
    if (k == K_FILTER)
        return (uint32_t)(set.filter >= 0.0f ? 64.5f + 63.0f * set.filter : 64.5f + 64.0f * set.filter);
    return (uint32_t)(knob_norm(k) * 127.0f + 0.5f);
}
static void knob_from_cc(int32_t k, uint32_t v)   /* a count to the setting: knob_cc's inverse */
{
    float x = (float)v / 127.0f;
    switch (k) {
    case K_FILTER: set.filter = v >= 64u ? (float)(v - 64u) / 63.0f : -(float)(64u - v) / 64.0f; break;
    case K_EVOLVE: set.evolve = x; break;
    case K_SPEED: set.speed = ex2(4.0f * x - 2.0f); break;   /* 0.25..4, 1 in the middle */
    case K_TAPE: set.tape = x; break;
    case K_DECAY: set.decay = 4.0f + 26.0f * x; break;
    case K_DELAY: set.delay = x; break;
    case K_GLITCH: set.busy = set.glitch = x; break;
    case K_REVERB: set.reverb = x; break;
    case K_TICKS: set.ticks = x; break;
    case K_PULSE: set.pulse = x; break;
    case K_RAIN: set.rain = x; break;
    default: set.strength = x; break;        /* K_CLOUD */
    }
    knob_shown(k);
}

static void tap_tempo(void)                  /* TAP: the tempo from the last taps (a first tap, or a pause, starts over) */
{
    uint32_t now = plat_ms(), d = now - kb.tap_at;
    kb.tap_at = now;
    if (d < 290u || d > 1600u) {
        kb.tap_n = 0;
        app_say("TAP", "AGAIN");
        return;
    }
    kb.tap_ms = kb.tap_n ? (kb.tap_ms + d) / 2u : d;
    kb.tap_n++;
    set.tempo = (float)(uint32_t)(60000.0f / (float)kb.tap_ms + 0.5f);
    set.tempo = set.tempo < 40.0f ? 40.0f : set.tempo > 200.0f ? 200.0f : set.tempo;
    knob_shown(K_TEMPO);
}

/* the pads, as they lie: top row 40 41 42 43 | 48 49 50 51, bottom row 36 37 38 39 | 44 45 46 47 (48: AUTO) */
static void kb_pad(uint32_t note, uint32_t vel)
{
    switch (note) {
    case 36: act_play(); break;
    case 37: act_freeze(); break;
    case 38: act_home(); break;
    case 39: act_start_over(); break;
    case 40: case 41: case 42: case 43: drone_pick(note - 40u); break;   /* OPEN FIFTH, LOW PAD, FIFTHS, CLUSTER */
    case 44:                                 /* THUNDER: a hard hit is overhead */
        tb_thunder((float)vel / 127.0f);
        app_say("THUNDER", vel >= 96u ? "OVERHEAD" : vel >= 48u ? "NEAR" : "FAR");
        break;
    case 45: act_seed(); break;
    case 46: tap_tempo(); break;
    case 47: act_save(); break;
    case 48: ap_toggle(); break;             /* AUTO */
    default:                                 /* 49..51: the echo, 1/8 3/16 1/4 */
        set.div = (uint8_t)(TB_DIV_SIXTEENTH - (note - 48u));
        knob_shown(K_TIME);
        break;
    }
}

static void kb_frame(void)
{
    uint32_t i, j;
    uint8_t s;
    float was = inten;
    for (i = 0; i < KB_N; i++) {
        uint32_t v;
        int32_t d = 0;
        if ((s = kb_seq[i]) == kb.seq[i])
            continue;
        kb.seq[i] = s;
        v = kb_val[i];
        if (i < 8u) {                        /* an encoder: a count far from where it was is one out of step (the
                                              * first turn, the keyboard restarted): they are all given the settings */
            if (kb.at[i] == 0xFFu || v > kb.at[i] + 4u || v + 4u < kb.at[i]) {
                for (j = 0; j < 8u; j++)
                    kb.shown[j] = 0xFFu;
                continue;
            }
            d = (int32_t)v - (int32_t)kb.at[i];
            kb.at[i] = (uint8_t)v;
        }
        if (KB_KNOB[i] == K_TEMPO) {         /* TEMPO: a BPM a click from where it is (66.6 BPM stays .6), not a
                                              * count's place in 40..200 */
            if (d)
                knob_turn(K_TEMPO, d);
        } else {
            knob_from_cc(KB_KNOB[i], v);
        }
        if (i < 8u)
            kb.shown[i] = (uint8_t)knob_cc(KB_KNOB[i]);
    }
    if (kb_known)                            /* the encoders follow the settings, whatever moved them */
        for (i = 0; i < 8u; i++) {
            uint32_t c = knob_cc(KB_KNOB[i]);
            if (c != kb.shown[i]) {
                plat_midi_send(0x0Bu | 0xB5u << 8 | (48u + i) << 16 | c << 24, TO_USB | TO_BLE);
                kb.shown[i] = kb.at[i] = (uint8_t)c;
            }
        }
    for (i = 0; i < KB_PADS; i++)
        if ((s = kb_pad_seq[i]) != kb.pad_seq[i]) {
            kb.pad_seq[i] = s;
            kb_pad(36u + i, kb_pad_vel[i]);
        }
    if ((s = kb_wheel_seq) != kb.wheel_seq) {   /* INTENSITY: where the wheel is (a little either side of the middle is
                                                 * the middle) */
        float x = ((float)kb_wheel - 8192.0f) / (kb_wheel >= 8192u ? 8191.0f : 8192.0f);
        int32_t ten;
        kb.wheel_seq = s;
        kb.want = x > -0.04f && x < 0.04f ? 0.0f : x;
        if (kb.want >= 0.95f && !kb.top) {   /* all the way up: thunder now */
            kb.top = 1;
            tb_thunder(0.8f);
        } else if (kb.want < 0.8f) {
            kb.top = 0;
        }
        ten = (int32_t)(kb.want * 10.0f + (kb.want < 0.0f ? -0.5f : 0.5f));
        if (ten != kb.said) {
            char t[8];
            kb.said = (int8_t)ten;
            t[0] = ten > 0 ? '+' : '-';
            int_text(ten < 0 ? -ten * 10 : ten * 10, t + 1);
            app_say("INTENSITY", ten ? t : "THE PATCH");
        }
    }
    inten += (kb.want - inten) * 0.02f;      /* eased: most of the way in 2.5 s, there in 4.5 */
    if (inten - kb.want < 0.005f && kb.want - inten < 0.005f)
        inten = kb.want;
    if (inten != was)
        push_macros();
}

/* ---------------------------------------------------------------------------------- Bluetooth audio --- */
/* SEL: the sound to Bluetooth headphones or a speaker (fm1-base's A2DP source, plat_bta_*). The list is the
 * remembered ones (the last first) and then a scan's new ones. Bluetooth audio stays off until it is wanted: SEL, or
 * power-on's connect when the last speaker was connected and not let go by hand (set.bta_auto, kept with SAVE). */
static int spk_busy(int st)                  /* a link under way or up: SEL lets it go */
{
    return st == PLAT_BTA_PAGING || st == PLAT_BTA_LINKED || st == PLAT_BTA_SETUP || st == PLAT_BTA_STREAMING;
}
static int spk_out(void)                     /* the sound goes to the speaker (the FM-1's own output muted) */
{
    return ui.spk_up && plat_bta_state() == PLAT_BTA_STREAMING && plat_bta_out_device();
}
static void spk_on(void)
{
    if (!ui.spk_up) {
        plat_bta_on(1);
        ui.spk_up = 1;
    }
}
static void spk_copy(char *d, const char *s) /* 17 bytes */
{
    uint32_t j;
    for (j = 0; j < 16u && s[j]; j++)
        d[j] = s[j];
    d[j] = 0;
}
static int spk_entry(int i, char *name)      /* the list's entry i: remembered k -> k + 1, found f -> -(f + 1), 0 none */
{
    char nm[17], kn[17];
    int k, f, nk, at;
    if (i < 0)
        return 0;
    for (nk = 0; plat_bta_known(nk, nm); nk++)
        if (nk == i) {
            if (name)
                spk_copy(name, nm);
            return nk + 1;
        }
    for (f = 0, at = nk; plat_bta_found(f, nm); f++) {
        for (k = 0; k < nk && !(plat_bta_known(k, kn) && text_eq(kn, nm)); k++)
            ;
        if (k < nk)
            continue;                        /* (remembered: listed already) */
        if (at++ == i) {
            if (name)
                spk_copy(name, nm);
            return -(f + 1);
        }
    }
    return 0;
}
static int spk_count(void)
{
    int n = 0;
    while (n < 12 && spk_entry(n, 0))
        n++;
    return n;
}
static void spk_say(void)                    /* the entry ALGO points at */
{
    char name[17];
    if (spk_entry(ui.spk_pick, name))
        app_say("SPEAKER", name);
    else
        app_say("SPEAKERS", "SEARCHING");
}
static void spk_auto(int on)                 /* connected again at power-on, or not (SAVE keeps it) */
{
    if (set.bta_auto != (uint8_t)on) {
        set.bta_auto = (uint8_t)on;
        set_dirty = 1;
    }
}
static void spk_close(void)                  /* the list closes (its scan stops) */
{
    if (ui.spk_page && ui.spk_up)
        plat_bta_scan(0);
    ui.spk_page = 0;
    ui.params_dirty = 1;
}
static void spk_off(void)                    /* Bluetooth off: the link ends, the radio's Classic side quiet */
{
    spk_close();
    if (ui.spk_up) {
        plat_bta_hangup();
        plat_bta_on(0);
        ui.spk_up = 0;
    }
    ui.spk_was = PLAT_BTA_OFF;
}
static void spk_button(void)                 /* SEL: list; then connect the pick; connected, let it go */
{
    char name[17];
    int e;
    if (set.ble_off) {
        app_say("BLUETOOTH", "OFF");
        return;
    }
    spk_on();
    if (!ui.spk_page) {
        if (spk_busy(plat_bta_state())) {    /* let go by hand: not connected again at power-on */
            plat_bta_hangup();
            ui.spk_user = 0;
            spk_auto(0);
            app_say("LET GO", ui.spk_name);
            return;
        }
        ui.dev_page = 0;                     /* (one list at a time: GLO's closes) */
        ui.spk_page = 1;
        ui.spk_pick = 0;
        ui.spk_at = plat_ms();
        plat_bta_scan(1);
        spk_say();
        ui.params_dirty = 1;
        return;
    }
    e = spk_entry(ui.spk_pick, name);
    spk_close();
    if (!e) {
        app_say("SPEAKERS", "NONE FOUND");
        return;
    }
    if (e > 0)
        (void)plat_bta_reconnect(e - 1);
    else
        plat_bta_pick(-e - 1);
    spk_copy(ui.spk_name, name);
    ui.spk_user = 1;
    app_say("CONNECTING", name);
}
static void spk_hold(void)                   /* SEL held a second on the list: forget the remembered one picked */
{
    char name[17];
    int e;
    if (!ui.spk_page)
        return;
    e = spk_entry(ui.spk_pick, name);
    ui.spk_at = plat_ms();
    ui.params_dirty = 1;
    if (e <= 0) {
        app_say("SPEAKER", e ? "NOT REMEMBERED" : "NONE");
        return;
    }
    if (e == 1) {                            /* the last one: if it is the one connected, it goes too */
        if (spk_busy(plat_bta_state()))
            plat_bta_hangup();
        spk_auto(0);
    }
    plat_bta_forget(e - 1);
    if (ui.spk_pick > 0 && !spk_entry(ui.spk_pick, 0))
        ui.spk_pick--;
    app_say("FORGOT", name);
}
static void spk_frame(void)                  /* main loop: power-on's connect, the list's scan, the news */
{
    static int found;
    uint32_t now = plat_ms();
    char name[17];
    int st, n;
    if (set.bta_auto && !set.ble_off && !ui.spk_page && ui.spk_tries < 4u && (int32_t)(now - ui.spk_try_at) >= 0) {
        st = ui.spk_up ? plat_bta_state() : PLAT_BTA_OFF;
        if (!spk_busy(st) && st != PLAT_BTA_SCANNING) {   /* four tries, 30 s apart (a speaker switched on later) */
            spk_on();
            if (plat_bta_known(0, name) && plat_bta_reconnect(0) == 0) {
                spk_copy(ui.spk_name, name);
                ui.spk_user = 0;
                ui.spk_tries++;
            } else {
                ui.spk_tries = 4u;           /* (none remembered: nothing to try) */
            }
        }
        ui.spk_try_at = now + 30000u;
    }
    if (!ui.spk_up)
        return;
    st = plat_bta_state();
    if (ui.spk_page && now - ui.spk_at > 30000u)
        spk_close();
    if (ui.spk_page && st != PLAT_BTA_SCANNING && !spk_busy(st))
        plat_bta_scan(2);                    /* (the scan again while the list is up, what it found kept) */
    n = ui.spk_page ? spk_count() : 0;
    if (ui.spk_page && n != found) {         /* the list grew: the first one is named at once */
        if (!found && n)
            spk_say();
        ui.params_dirty = 1;
    }
    found = n;
    if (plat_bta_lost() == PLAT_BTA_LOST_STREAMING) {   /* it went away while playing: tried again, as at power-on */
        app_say("SPEAKER LOST", ui.spk_name);
        ui.spk_tries = 0;
        ui.spk_try_at = now + 3000u;
    }
    if (st != ui.spk_was) {
        if (st == PLAT_BTA_STREAMING) {
            if (!ui.spk_name[0] && plat_bta_known(0, name))
                spk_copy(ui.spk_name, name);
            app_say("CONNECTED", ui.spk_name);
            spk_auto(1);
            ui.spk_tries = 0;
            ui.spk_user = 0;
        } else if (spk_busy(ui.spk_was) && ui.spk_was != PLAT_BTA_STREAMING && !spk_busy(st)) {
            if (ui.spk_user)                 /* a connect asked by hand that did not get there */
                app_say(st == PLAT_BTA_REFUSED ? "REFUSED" : "NO ANSWER", ui.spk_name);
            ui.spk_user = 0;
        }
        ui.spk_was = (int8_t)st;
        ui.params_dirty = 1;
    }
}

/* ---------------------------------------------------------------------------------------- Bluetooth --- */
static void ble_toggle(void)                 /* GLO held: off ends every link, the radio quiet; kept with SAVE */
{
    set.ble_off = (uint8_t)!set.ble_off;
    set_dirty = 1;
    ui.dev_page = 0;
    if (set.ble_off) {
        spk_off();
    } else {
        ui.spk_tries = 0;                    /* (the last speaker tried again, as at power-on) */
        ui.spk_try_at = plat_ms() + 2000u;
    }
    plat_ble_enable(!set.ble_off);
    app_say("BLUETOOTH", set.ble_off ? "OFF" : "ON");
}
static void dev_say(void)                    /* the device ALGO points at */
{
    char name[21];
    if (btdev_found(btdev_pick(), name, 0))
        app_say("DEVICE", name);
    else
        app_say("BLUETOOTH", "LOOKING");
}
static void dev_button(void)                 /* GLO: look; then connect the pick; connected, let it go */
{
    int ev;
    if (!btdev_busy() && !ui.dev_page) {
        spk_close();                         /* (one list at a time: SEL's closes) */
        ui.dev_page = 1;
        ui.dev_at = plat_ms();
        app_say("BLUETOOTH", "LOOKING");
        return;
    }
    ev = btdev_save();
    ui.dev_page = 0;
    if (ev == BTDEV_LET_GO) {                /* let go by hand: not looked for again */
        app_say("LET GO", btdev_name());
        if (set.dev[0]) {
            set.dev[0] = 0;
            set_dirty = 1;
        }
    } else {
        app_say(ev == BTDEV_CONNECTING ? "CONNECTING" : "BLUETOOTH", ev == BTDEV_CONNECTING ? btdev_name() : "NO DEVICE");
    }
}
static void ble_frame(void)                  /* main loop: the page's scan, finding the remembered device, the news */
{
    static int found;
    uint32_t now = plat_ms();
    int seek, ev, n, i;
    char name[21];
    if (!FM1B_BLE)
        return;
    if (ui.dev_page && now - ui.dev_at > 30000u) {
        ui.dev_page = 0;
        ui.params_dirty = 1;
    }
    /* the remembered device, looked for in scans of 15 s, 5 s apart (a full list starts afresh), while nothing else
     * holds the one link */
    seek = FM1B_BLE_CENTRAL && !set.ble_off && set.dev[0] && !ui.dev_page && !btdev_busy() && !plat_ble_connected() &&
           (int32_t)(now - ui.seek_after) >= 0;
    if (seek && !ui.seek_t0)
        ui.seek_t0 = now | 1u;
    else if (!seek)
        ui.seek_t0 = 0;
    if (seek && now - ui.seek_t0 > 15000u) {
        ui.seek_after = now + 5000u;
        ui.seek_t0 = 0;
        seek = 0;
    }
    btdev_page((ui.dev_page || seek) && !set.ble_off);
    n = btdev_count();
    if (seek)
        for (i = 0; i < n; i++)
            if (btdev_found(i, name, 0) && text_eq(name, set.dev)) {
                btdev_choose(i);
                if (btdev_save() == BTDEV_CONNECTING)
                    app_say("CONNECTING", set.dev);
                break;
            }
    if (ui.dev_page && n != found) {         /* the list grew: the first one found is named at once */
        if (!found && n)
            dev_say();
        ui.params_dirty = 1;
    }
    found = ui.dev_page ? n : 0;
    while ((ev = btdev_event()) != BTDEV_NONE) {
        switch (ev) {
        case BTDEV_CONNECTED:
            if (!text_eq(set.dev, btdev_name())) {   /* remembered (SAVE keeps it across a power cycle) */
                const char *d = btdev_name();
                uint32_t j;
                for (j = 0; j < sizeof set.dev - 1u && d[j]; j++)
                    set.dev[j] = d[j];
                while (j < sizeof set.dev)
                    set.dev[j++] = 0;
                set_dirty = 1;
            }
            app_say("CONNECTED", btdev_name());
            break;
        case BTDEV_NO_ANSWER:
            ui.seek_after = now + 5000u;
            app_say("NO ANSWER", btdev_name());
            break;
        case BTDEV_LOST:
            ui.seek_after = now + 2000u;
            app_say("DEVICE LOST", btdev_name());
            break;
        case BTDEV_COMPUTER:
            app_say("BLUETOOTH", "COMPUTER");
            break;
        case BTDEV_COMPUTER_GONE:
            app_say("BLUETOOTH", "COMPUTER GONE");
            break;
        default:
            break;
        }
        ui.params_dirty = 1;
    }
}

#if FM1B_SMK
/* the EROK MKE-P37 (fm1-base --board mke): its 37 keys, the lowest C3 at OCTAVE 0, each press's velocity the scan's */
typedef uint64_t keys_t;
#define KEYS_N PLAT_KEYS37
#define KEY0 48
#define KEY_VEL(k) plat_key_vel(k)
#else
typedef uint32_t keys_t;
#define KEYS_N NKEYS
#define KEY0 53
#define KEY_VEL(k) touch_vel(k)
#endif
static void input(void)
{
    keys_t keys;
    uint32_t btn = plat_buttons(), k;
    int32_t e, first = KEY0 + 12 * set.octave;
    uint8_t speaker;
#if FM1B_SMK
    keys = plat_keys37();
#else
    touch_poll();
    keys = touch_keys();
#endif
    ui.page = (uint8_t)((btn >> B_FX) & 1u ? 1 : (btn >> B_ENV) & 1u ? 2 : (btn >> B_LFO) & 1u ? 3 :
                        (btn >> B_ARP) & 1u ? 4 : 0);
    for (k = 0; k < KEYS_N; k++) {           /* key 0 is F3 (MIDI 53; the MKE-P37's: C3, 48) */
        keys_t bit = (keys_t)1 << k;
        uint32_t note = (uint32_t)(first + (int32_t)k);
        if ((keys & bit) && !(ui.keys & bit)) {
            uint32_t v = KEY_VEL(k);
            if (tb_drone_note() != (int)note)
                summon();                    /* a key wakes it: paused or frozen, it plays */
            tb_note_on((int)note, (float)v / 127.0f);   /* (the engine: the key, a morph there, or its let-go) */
            plat_midi_send(0x09u | 0x90u << 8 | note << 16 | v << 24, TO_USB | TO_BLE);
        } else if (!(keys & bit) && (ui.keys & bit)) {
            plat_midi_send(0x08u | 0x80u << 8 | note << 16, TO_USB | TO_BLE);
        }
    }
    if (tb_drone_note() >= 0)
        ui.had_drone = 1;
    for (k = 0; k < NB; k++) {
        uint32_t bit = 1u << k;
        if (!(btn & bit) || (ui.btn & bit))
            continue;
        switch (k) {
        case B_PLAY:
            act_play();
            break;
        case B_REC:
            act_freeze();
            break;
        case B_SEQ:
            act_seed();
            break;
        case B_HOME:
            act_home();
            break;
        case B_OCTDN:
        case B_OCTUP: {
            int32_t o = clamp(set.octave + (k == B_OCTUP ? 1 : -1), -2, 2);
            char t[4];
            if (o != set.octave) {           /* (no note-offs owed: the drone ignores key up) */
                set.octave = (int8_t)o;
                set_dirty = 1;
                t[0] = o < 0 ? '-' : '+';
                t[1] = (char)('0' + (o < 0 ? -o : o));
                t[2] = 0;
                app_say("OCTAVE", o ? t : "0");
            }
            break;
        }
        case B_EDIT:
            act_start_over();
            break;
        case B_GLO:                          /* acted on at release; held a second, Bluetooth off / on */
            if (FM1B_BLE)
                ui.glo_t = plat_ms() | 1u;
            break;
        case B_SEL:                          /* Bluetooth audio: acted on at release; held a second, forget */
            if (FM1B_BT_AUDIO)
                ui.sel_t = plat_ms() | 1u;
            break;
        case B_SAVE:
            act_save();
            break;
        default:
            break;
        }
    }
    if (ui.glo_t) {
        if (btn >> B_GLO & 1u) {
            if (plat_ms() - ui.glo_t >= 1000u) {
                ui.glo_t = 0;
                ble_toggle();
            }
        } else {
            ui.glo_t = 0;
            if (set.ble_off)
                app_say("BLUETOOTH", "OFF");
            else if (FM1B_BLE_CENTRAL)
                dev_button();
        }
    }
    if (ui.sel_t) {
        if (btn >> B_SEL & 1u) {
            if (plat_ms() - ui.sel_t >= 1000u) {
                ui.sel_t = 0;
                spk_hold();
            }
        } else {
            ui.sel_t = 0;
            spk_button();
        }
    }
    for (k = 0; k < 4u; k++)                /* K1..K4: the four, or a held page's four */
        if ((e = plat_enc((int)(EN_K1 + k))) != 0)
            knob_turn((int32_t)k + 4 * ui.page, e);
    if ((e = plat_enc(EN_SELECT)) != 0)      /* MORPH */
        knob_turn(K_MORPH, e);
    if ((e = plat_enc(EN_PRESET)) != 0)      /* the drone's kind */
        drone_pick((uint32_t)(set.drone + (uint32_t)(e % TB_DRONE_NONE + TB_DRONE_NONE)) % TB_DRONE_NONE);
    if ((e = plat_enc(EN_ALGO)) != 0 && ui.dev_page) {   /* the page up: ALGO picks the device */
        btdev_choose(btdev_pick() + (e > 0 ? 1 : -1));
        ui.dev_at = plat_ms();
        dev_say();
    } else if (e != 0 && ui.spk_page) {      /* SEL's list up: ALGO picks the speaker */
        int n = spk_count(), p = ui.spk_pick + (e > 0 ? 1 : -1);
        ui.spk_pick = (int8_t)(p < 0 ? 0 : p >= n ? (n ? n - 1 : 0) : p);
        ui.spk_at = plat_ms();
        ui.params_dirty = 1;
        spk_say();
    } else if (e != 0) {                     /* the TEMPO */
        knob_turn(K_TEMPO, e);
    }
#if defined(__EMSCRIPTEN__) || FM1B_SMK
    speaker = 0;                             /* the browser: the computer's own speakers or headphones, a line; the
                                              * MKE-P37: no speaker in it, its jack is a line */
#else
    speaker = (uint8_t)(plat_headphones() != 1 && !usb_rec && !spk_out());   /* nothing in the jack (or not read
                                                                 * yet), no computer recording and no Bluetooth
                                                                 * speaker taking the sound: the FM-1's speaker */
#endif
    if (speaker != ui.speaker) {
        ui.speaker = speaker;
        tb_set_speaker(speaker);
    }
    if (keys != ui.keys || btn != ui.btn)
        ui.params_dirty = 1;
    ui.keys = keys;
    ui.btn = btn;
    plat_glow(1);
    plat_leds((tb_playing() ? 1u << B_PLAY : 0u) | (tb_frozen() ? 1u << B_REC : 0u) |
              (set_dirty ? 1u << B_SAVE : 0u) | (btn & (1u << B_FX | 1u << B_ENV | 1u << B_LFO | 1u << B_ARP)) |
              (ui.dev_page || btdev_ready() ? 1u << B_GLO : 0u) | (ui.spk_page || spk_out() ? 1u << B_SEL : 0u),
              FM1B_SMK ? 0u : (uint32_t)keys | tb_lit(first, NKEYS));  /* the drone's key stays lit (the MKE-P37's
                                                                          * keys: no lights) */
}

void app_input_only(void) { input(); }

/* --------------------------------------------------------------------------------------------- the screen --- */
/* Made for its size (240 x 240 on a small panel, at arm's length): few things, large. A solid bar on top; a doorway
 * with the key in it in big dots, a flame for each part of the drone with its note under it; the page's four
 * settings at the foot. Whatever you touch fills the whole screen for a moment: its name on a bar, its value in big
 * dots, a fat bar for where it sits. */
#define HDR_H 30
#define SCENE_Y 30
#define FOOT_Y 176
#define KNOB_Y FOOT_Y                        /* (the device page's rows) */
#define AX 120                               /* the arch: its centre, its spring line, its radii */
#define AY 94
#define ARI 46
#define ARO 60
#define ARCH_TOP (AY - ARO)
#define FLOOR 146
#define C_SOOT RGB(13, 10, 8)
#define C_PANEL RGB(11, 9, 8)
#define C_EARTH RGB(26, 20, 16)
#define C_STONE RGB(78, 70, 62)
#define C_STONE_HI RGB(132, 120, 104)
#define C_MORTAR RGB(44, 38, 33)
#define C_TRACK RGB(52, 46, 40)
#define C_FAINT RGB(120, 108, 92)
#define C_BONE RGB(232, 218, 192)
#define C_WAX RGB(196, 182, 156)
#define C_AMBER RGB(255, 180, 86)
#define C_FLAME RGB(255, 226, 150)
#define C_EMBER RGB(222, 92, 46)
#define C_OXBLOOD RGB(156, 67, 52)
#define C_SAGE RGB(140, 176, 120)
#define C_ICE RGB(150, 200, 236)
#define C_GHOST RGB(34, 28, 24)              /* the big dots' unlit cells */

static const uint16_t PAGE_HUE[NPAGES] = {RGB(236, 206, 150), RGB(240, 160, 80), RGB(226, 120, 96), RGB(144, 184, 124),
                                          RGB(128, 168, 208)};   /* ARP: rain's slate blue */

static uint16_t mix565(int32_t r0, int32_t g0, int32_t b0, int32_t r1, int32_t g1, int32_t b1, int32_t t)   /* t 0..256 */
{
    int32_t r, g, b;
    t = t < 0 ? 0 : t > 256 ? 256 : t;
    r = r0 + (r1 - r0) * t / 256;
    g = g0 + (g1 - g0) * t / 256;
    b = b0 + (b1 - b0) * t / 256;
    return RGB(r, g, b);
}

static void strip_begin(int32_t sy, int32_t h, uint16_t bg)   /* a strip of the screen, drawn in screen rows */
{
    cv_begin(240, (uint32_t)h, bg);
    cv_oy = -sy;
}

static int32_t tri8(uint32_t x)              /* a triangle wave, -64..63 over 256 */
{
    int32_t v = (int32_t)(x & 255u);
    return v < 128 ? v - 64 : 191 - v;
}

static int32_t isqrt(int32_t v)
{
    int32_t r = 0;
    while ((r + 1) * (r + 1) <= v)
        r++;
    return r;
}

static int8_t arch_wo[FLOOR - ARCH_TOP + 1], arch_wi[FLOOR - ARCH_TOP + 1];   /* each row's half-widths: the
                                                                               * stone's, the opening's (-1: none) */
static void arch_init(void)
{
    int32_t y;
    for (y = ARCH_TOP; y <= FLOOR; y++) {
        int32_t dy = AY - y, i = y - ARCH_TOP;
        arch_wo[i] = (int8_t)(dy <= 0 ? ARO : isqrt(ARO * ARO + ARO - dy * dy));
        arch_wi[i] = (int8_t)(dy <= 0 ? ARI : dy <= ARI ? isqrt(ARI * ARI + ARI - dy * dy) : -1);
    }
}

/* ---- the big dots: a 5 x 7 face, a row a byte, bit 4 the left column */
static const char DM_CH[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789%./#+-:?";
static const uint8_t DM[][7] = {
    {14, 17, 17, 31, 17, 17, 17}, {30, 17, 17, 30, 17, 17, 30}, {14, 17, 16, 16, 16, 17, 14},   /* A B C */
    {28, 18, 17, 17, 17, 18, 28}, {31, 16, 16, 30, 16, 16, 31}, {31, 16, 16, 30, 16, 16, 16},   /* D E F */
    {14, 17, 16, 23, 17, 17, 15}, {17, 17, 17, 31, 17, 17, 17}, {14, 4, 4, 4, 4, 4, 14},         /* G H I */
    {7, 2, 2, 2, 2, 18, 12}, {17, 18, 20, 24, 20, 18, 17}, {16, 16, 16, 16, 16, 16, 31},         /* J K L */
    {17, 27, 21, 21, 17, 17, 17}, {17, 17, 25, 21, 19, 17, 17}, {14, 17, 17, 17, 17, 17, 14},   /* M N O */
    {30, 17, 17, 30, 16, 16, 16}, {14, 17, 17, 17, 21, 18, 13}, {30, 17, 17, 30, 20, 18, 17},   /* P Q R */
    {15, 16, 16, 14, 1, 1, 30}, {31, 4, 4, 4, 4, 4, 4}, {17, 17, 17, 17, 17, 17, 14},           /* S T U */
    {17, 17, 17, 17, 17, 10, 4}, {17, 17, 17, 21, 21, 21, 10}, {17, 17, 10, 4, 10, 17, 17},     /* V W X */
    {17, 17, 17, 10, 4, 4, 4}, {31, 1, 2, 4, 8, 16, 31},                                         /* Y Z */
    {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14}, {14, 17, 1, 2, 4, 8, 31},             /* 0 1 2 */
    {31, 2, 4, 2, 1, 17, 14}, {2, 6, 10, 18, 31, 2, 2}, {31, 16, 30, 1, 1, 17, 14},               /* 3 4 5 */
    {6, 8, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8}, {14, 17, 17, 14, 17, 17, 14},             /* 6 7 8 */
    {14, 17, 17, 15, 1, 2, 12},                                                                   /* 9 */
    {24, 25, 2, 4, 8, 19, 3}, {0, 0, 0, 0, 0, 12, 12}, {0, 1, 2, 4, 8, 16, 0},                    /* % . / */
    {10, 10, 31, 10, 31, 10, 10}, {0, 4, 4, 31, 4, 4, 0}, {0, 0, 0, 31, 0, 0, 0},                 /* # + - */
    {0, 12, 12, 0, 12, 12, 0}, {14, 17, 1, 2, 4, 0, 4},                                           /* : ? */
};
static const uint8_t *dm_glyph(char c)       /* 0: a space */
{
    uint32_t i;
    if (c == ' ')
        return 0;
    if (c >= 'a' && c <= 'z')
        c = (char)(c - 32);
    for (i = 0; DM_CH[i]; i++)
        if (DM_CH[i] == c)
            return DM[i];
    return DM[sizeof DM_CH - 2u];            /* '?' */
}
static void dm_span(const uint8_t *g, int32_t *l, int32_t *r)   /* the lit columns, first and last */
{
    uint32_t m = 0, j;
    for (j = 0; j < 7u; j++)
        m |= g[j];
    *l = 0;
    *r = -1;
    for (j = 0; j < 5u; j++)
        if (m >> (4u - j) & 1u) {
            if (*r < 0)
                *l = (int32_t)j;
            *r = (int32_t)j;
        }
}
static int32_t dm_cells(const char *s)       /* the width in cells, proportional */
{
    int32_t n = 0, l, r;
    for (; *s; s++) {
        const uint8_t *g = dm_glyph(*s);
        if (!g) {
            n += 3;
            continue;
        }
        dm_span(g, &l, &r);
        n += r - l + 2;
    }
    return n > 0 ? n - 1 : 0;
}
static void dm_dot(int32_t x, int32_t y, int32_t d, uint16_t c)   /* a dot, its corners rounded when large */
{
    if (d >= 4) {
        cv_rect(x + 1, y, d - 2, d, c);
        cv_rect(x, y + 1, d, d - 2, c);
    } else {
        cv_rect(x, y, d, d, c);
    }
}
/* big (pitch 8 and up): round dots with gaps, the unlit ones ghosted if asked. Smaller: solid blocks, so the
 * letters stay bold rather than going to a spray of specks */
static void dm_text(int32_t x, int32_t y, const char *s, int32_t pitch, uint16_t on, uint16_t off, int ghost)
{
    int32_t l, r, i, j, big = pitch >= 8, d = big ? pitch - 2 : pitch;
    for (; *s; s++) {
        const uint8_t *g = dm_glyph(*s);
        if (!g) {
            x += 3 * pitch;
            continue;
        }
        dm_span(g, &l, &r);
        for (j = 0; j < 7; j++)
            for (i = l; i <= r; i++) {
                int32_t px = x + (i - l) * pitch, py = y + j * pitch;
                if (g[j] >> (4 - i) & 1u) {
                    if (big)
                        dm_dot(px, py, d, on);
                    else
                        cv_rect(px, py, d, d, on);
                } else if (ghost && big) {
                    dm_dot(px, py, d, off);
                }
            }
        x += (r - l + 2) * pitch;
    }
}

static uint32_t cell_hash(uint32_t i)        /* each dot's own moment in a morph, 0..255 */
{
    i = i * 2654435761u + 0x7F4A7C15u;
    i ^= i >> 15;
    i *= 2246822519u;
    return i >> 24;
}

/* the key in the doorway: its letter in big dots (and a smaller sharp). A morph takes the old one's dots out and
 * puts the new one's in, each at its own moment, so the stone re-carves itself over MORPH */
static void draw_key(int32_t d, int32_t from, int32_t p, int32_t lit, int frozen)
{
    const char *nn = NOTE_NAME[d % 12], *on = from >= 0 ? NOTE_NAME[from % 12] : "";
    const uint8_t *gn = dm_glyph(nn[0]), *go = on[0] ? dm_glyph(on[0]) : 0, *gs = dm_glyph('#');
    int sn = nn[1] == '#', so = on[0] && on[1] == '#';
    int32_t P = 8, Q = 4, w = 5 * P - 2 + (sn || so ? 3 + 5 * Q : 0), x0 = AX - w / 2, y0 = 58, i, j;
    for (j = 0; j < 7; j++)
        for (i = 0; i < 5; i++) {
            int a = gn[j] >> (4 - i) & 1, b = go ? go[j] >> (4 - i) & 1 : 0, show;
            uint32_t h = cell_hash((uint32_t)(j * 5 + i) + (uint32_t)d * 131u);
            int32_t t = 96 + j * 22;         /* the dots warm toward the floor */
            if (p >= 256)
                show = a;
            else
                show = (a && (b || (int32_t)h < p)) || (b && !a && (int32_t)h >= p);
            if (show)
                dm_dot(x0 + i * P, y0 + j * P, P - 2,
                       frozen ? mix565(70, 100, 130, 200, 230, 250, lit) : mix565(120, 60, 30, 255, 214 - t / 4, 150 - t / 3, lit));
            else
                dm_dot(x0 + i * P, y0 + j * P, P - 2, frozen ? RGB(20, 28, 40) : C_GHOST);
        }
    if (sn || so)                            /* the sharp, smaller, at the letter's shoulder */
        for (j = 0; j < 7; j++)
            for (i = 0; i < 5; i++) {
                int a = sn && (gs[j] >> (4 - i) & 1), b = so && (gs[j] >> (4 - i) & 1), show;
                uint32_t h = cell_hash((uint32_t)(40 + j * 5 + i));
                show = p >= 256 ? a : (a && (b || (int32_t)h < p)) || (b && !a && (int32_t)h >= p);
                if (show)
                    dm_dot(x0 + 5 * P + 3 + i * Q, y0 + j * Q, Q - 1,
                           frozen ? mix565(70, 100, 130, 200, 230, 250, lit) : mix565(120, 60, 30, 255, 220, 150, lit));
            }
}

/* a flame on its candle: x its centre, h its height (the candle under it), lvl 0..255, leaving: guttering */
static void draw_flame(int32_t x, int32_t h, int32_t lvl, int leaving, uint32_t now, uint32_t seed, int frozen)
{
    int32_t base = FLOOR - 7, top, r;
    cv_rect(x - 4, base, 8, 7, leaving ? C_FAINT : C_WAX);   /* the candle */
    cv_rect(x - 4, base, 8, 1, leaving ? C_TRACK : C_BONE);
    cv_rect(x, base - 2, 1, 2, C_MORTAR);   /* the wick */
    if (h < 3) {                             /* out: a thread of smoke */
        cv_pset(x + (int32_t)((now / 180u + seed) & 1u), base - 5, C_FAINT);
        cv_pset(x, base - 9, C_TRACK);
        return;
    }
    top = base - 1 - h;
    for (r = 0; r < h; r++) {
        int32_t t = r * 256 / h, s = t < 176 ? t * 256 / 176 : 256 - (t - 176) * 2, half, off;
        int32_t y = top + r, warm = lvl * (leaving ? 160 : 256) / 256;
        half = 1 + 4 * s / 256;
        off = tri8(now / 6u + seed * 53u + (uint32_t)r * 14u) * (256 - t) / 6400;   /* it sways most at the tip */
        if (frozen) {
            cv_rect(x - half + off, y, 2 * half + 1, 1, mix565(30, 50, 80, 90, 140, 210, warm));
            if (half > 2)
                cv_rect(x - half + 2 + off, y, 2 * half - 3, 1, mix565(60, 90, 120, 190, 225, 250, warm));
        } else {
            cv_rect(x - half + off, y, 2 * half + 1, 1, mix565(60, 22, 10, 222, 92, 46, warm));
            if (half > 2)
                cv_rect(x - half + 2 + off, y, 2 * half - 3, 1, mix565(90, 50, 20, 255, 214, 130, warm));
            if (half > 3 && t > 150)
                cv_rect(x - 1 + off, y, 3, 1, mix565(120, 90, 60, 255, 246, 220, warm));
        }
    }
}

typedef struct { uint32_t born; uint8_t x, big; } mote_t;
#define NMOTE 32
static mote_t mote[NMOTE];
static uint32_t mote_n;

static int32_t beat_flash(uint32_t now, uint32_t ms)   /* 256 at the pulse's beat, to 0 over ms (no pulse: 0) */
{
    uint32_t age = now - ui.beat_at;
    if (set.pulse <= 0.0f || tb_drone_note() < 0 || !tb_playing() || tb_frozen() || !ui.beat_at || age >= ms)
        return 0;
    return 256 - (int32_t)(age * 256u / ms);
}

static void draw_header(uint32_t now)
{
    char v[12];
    int32_t x, fl = beat_flash(now, 260u);
    int frozen = tb_frozen(), paused = !tb_playing();
    uint16_t bar = frozen ? C_ICE : paused ? RGB(128, 118, 104) : C_BONE;
    const char *st = frozen ? "FROZEN" : paused ? "PAUSED" : tb_drone_note() >= 0 ? DRONE_NAME[set.drone] : "TOMBA";
    strip_begin(0, HDR_H, C_SOOT);
    cv_rect(0, 0, 240, HDR_H - 2, bar);
    cv_rect(8, 7, 13, 3, C_OXBLOOD);         /* the mark: a keystone */
    cv_rect(9, 10, 11, 4, C_OXBLOOD);
    cv_rect(10, 14, 9, 8, C_OXBLOOD);
    x = 28;
    if (ap.on) {                             /* AUTO playing: its word before the drone's kind */
        cv_text(x, 6, &FONT_B, "AUTO", C_OXBLOOD);
        x += text_w(&FONT_B, "AUTO") + 6;
    }
    cv_text(x, 6, &FONT_B, st, C_SOOT);
    cv_rect(220, 8, 12, 12, fl ? mix565(120, 60, 40, 200, 40, 20, fl) : C_SOOT);   /* the beat */
    tempo_text(tb_tempo(), v);
    x = 212 - text_w(&FONT_B, v);
    cv_text(x, 6, &FONT_B, v, C_SOOT);
    if (tb_clocked()) {
        x -= 6 + text_w(&FONT_T, "CLK");
        cv_text(x, 10, &FONT_T, "CLK", C_SOOT);
    } else if (FM1B_BLE && !set.ble_off && (btdev_ready() || plat_ble_connected())) {
        x -= 12;
        cv_rect(x, 12, 6, 6, RGB(60, 110, 60));   /* Bluetooth MIDI: a green dot while connected */
    }
    if (spk_out())
        cv_rect(x - 10, 12, 6, 6, RGB(60, 90, 150));   /* Bluetooth audio: a blue dot while the speaker plays */
    cv_blit(0, 0);
}

/* AUTO's own figure: a wraith in the doorway, one bit deep as the old castle games drew them, at 2 pixels a dot. Its
 * arms rise on each beat (PULSE on or off); while the key moves it fades through itself and drifts across the
 * doorway, all but its eyes, which take the drone's glow. The key is carved in the keystone meanwhile */
#define GH_H 39
static const uint32_t GH[2][3][GH_H] = {   /* (decimal: the build takes 0x0001xxxx for registers) bit 31 the left; the planes: 1 black, 2 white, 3 shade, 4 eye */
    {   /* arms down */
        {49152u, 73728u, 139264u, 266240u, 530432u, 1051648u, 2100224u, 2344448u,
         4711936u, 5240576u, 4822784u, 5093120u, 5240576u, 4712192u, 8635264u, 50332128u,
         201326712u, 268435468u, 545526022u, 1166283154u, 1434719147u, 3061977965u, 1224870802u, 16911104u,
         8521472u, 8457728u, 4262912u, 4201472u, 2103296u, 2109440u, 1060864u, 1073152u,
         548864u, 286720u, 157696u, 95232u, 75776u, 36864u, 24576u},
        {0u, 49152u, 114688u, 253952u, 520192u, 1046528u, 2095104u, 1850368u,
         3677184u, 3149312u, 3149312u, 3149312u, 3149312u, 3677696u, 8142592u, 16777088u,
         67108832u, 268435448u, 528215804u, 1048309372u, 712765014u, 1232989842u, 16643840u, 16643584u,
         8257024u, 8321024u, 4126720u, 4192256u, 2093056u, 2088960u, 1040384u, 1032192u,
         507904u, 245760u, 114688u, 51200u, 61440u, 24576u, 0u},
        {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
         0u, 0u, 417792u, 147456u, 0u, 0u, 0u, 0u,
         0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
         0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
         0u, 0u, 0u, 0u, 0u, 0u, 0u},
    },
    {   /* arms up: on the beat */
        {49152u, 73728u, 139264u, 266240u, 530432u, 1051648u, 2100224u, 2344448u,
         4711936u, 5240576u, 4822784u, 5093120u, 1229977490u, 3066554221u, 1434698667u, 1157628306u,
         536870918u, 268435468u, 201592952u, 50598368u, 8655744u, 8524544u, 16911232u, 16911104u,
         8521472u, 8457728u, 4262912u, 4201472u, 2103296u, 2109440u, 1060864u, 1073152u,
         1097728u, 2326528u, 5177344u, 5931008u, 2949120u, 1179648u, 786432u},
        {0u, 49152u, 114688u, 253952u, 520192u, 1046528u, 2095104u, 1850368u,
         3677184u, 3149312u, 3149312u, 3149312u, 3149312u, 1228414610u, 712785494u, 1056964476u,
         536870908u, 268435448u, 66842592u, 16510848u, 8121856u, 8252928u, 16643840u, 16643584u,
         8257024u, 8321024u, 4126720u, 4192256u, 2093056u, 2088960u, 1040384u, 1032192u,
         1015808u, 1966080u, 3670016u, 3211264u, 1703936u, 786432u, 0u},
        {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
         0u, 0u, 417792u, 147456u, 0u, 0u, 0u, 0u,
         0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
         0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
         0u, 0u, 0u, 0u, 0u, 0u, 0u},
    },
};
static void draw_wraith(int32_t sy, int32_t h, uint32_t now, int32_t d, int32_t p, int32_t lit, int frozen)
{
    static const uint8_t BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    int32_t m = p >= 256 ? 0 : p < 128 ? p : 256 - p;   /* 0..128: how far into a move */
    int32_t a = 256 - m * 5 / 4, r, x;       /* (mid-move: 96, a third of it there) */
    int fr = ui.beat_at && now - ui.beat_at < 260u && tb_playing() && !frozen;
    int32_t x0 = AX - 32 + tri8(now / 23u + 64u) * 2 / 64 + ((d & 1) ? m : -m) * 8 / 128;
    int32_t y0 = 48 + tri8(now / 14u) * 3 / 64;
    uint16_t wh = frozen ? RGB(200, 226, 250) : RGB(236, 238, 240), bk = RGB(6, 5, 4);
    uint16_t ey = frozen ? mix565(60, 100, 140, 190, 235, 255, lit) : mix565(150, 50, 10, 255, 170, 80, lit);
    for (r = 0; r < GH_H; r++) {
        int32_t y = y0 + 2 * r;
        uint32_t b0 = GH[fr][0][r], b1 = GH[fr][1][r], b2 = GH[fr][2][r];
        if (y + 2 <= sy || y >= sy + h || !(b0 | b1 | b2))
            continue;
        for (x = 0; x < 32; x++) {
            uint32_t bit = 1u << (31 - x);
            int c = (b0 & bit ? 1 : 0) | (b1 & bit ? 2 : 0) | (b2 & bit ? 4 : 0);
            if (!c || (c == 3 && ((x + r) & 1)))   /* (the shade: every other dot) */
                continue;
            if (c != 4 && a < 256 && BAYER[(r & 3) * 4 + (x & 3)] * 16 + 8 >= a)
                continue;
            cv_rect(x0 + 2 * x, y, 2, 2, c == 4 ? ey : c == 1 ? bk : wh);
        }
    }
}
static void carve_key(int32_t d)             /* the key cut into the keystone, its sharp smaller at the shoulder */
{
    const char *nn = NOTE_NAME[d % 12];
    const uint8_t *g = dm_glyph(nn[0]), *gs = dm_glyph('#');
    int32_t i, j, x0 = nn[1] == '#' ? AX - 7 : AX - 5, y0 = ARCH_TOP - 2;
    uint16_t c = RGB(40, 30, 24);
    for (j = 0; j < 7; j++)
        for (i = 0; i < 5; i++) {
            if (g && g[j] >> (4 - i) & 1)
                cv_rect(x0 + 2 * i, y0 + 2 * j, 2, 2, c);
            if (nn[1] == '#' && gs[j] >> (4 - i) & 1)
                cv_pset(x0 + 11 + i, y0 + j, c);
        }
}

static void draw_scene(uint32_t now)
{
    uint32_t i, nm, n;
    int32_t sy, y, d = tb_drone_note(), from = -1, p256, gl = (int32_t)(ui.glow * 256.0f);
    int32_t flash = beat_flash(now, 360u), frozen = tb_frozen(), xs[24], order[24];
    tb_mote_t m[16];
    tb_flame_t f[24];
    float pr = tb_morph(&from);
    p256 = (int32_t)(pr * 256.0f);
    nm = tb_motes(m, 16);
    n = tb_flames(f, 24);
    if (tb_level() < 0.001f)                 /* (grains reading silence: no sparks) */
        nm = 0;
    for (i = 0; i < nm; i++) {               /* new grains become sparks in the doorway */
        mote_t *e = &mote[mote_n++ % NMOTE];
        e->born = now | 1u;
        e->x = (uint8_t)(AX - ARI + 6 + (int32_t)m[i].pos * (2 * ARI - 12) / 255);
        e->big = (uint8_t)(m[i].rate_x4 >= 8u);
    }
    for (i = 0; i < n; i++)                  /* the parts, low to high, spread along the floor */
        order[i] = (int32_t)i;
    for (i = 1; i < n; i++) {
        int32_t k = order[i], j = (int32_t)i - 1;
        while (j >= 0 && f[order[j]].note > f[k].note) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = k;
    }
    for (i = 0; i < n; i++)
        xs[i] = n == 1u ? AX : 22 + (int32_t)i * 196 / (int32_t)(n - 1u);
    for (sy = SCENE_Y; sy < FOOT_Y; sy += 64) {
        int32_t h = FOOT_Y - sy < 64 ? FOOT_Y - sy : 64, lit = gl + flash / 8;
        strip_begin(sy, h, C_SOOT);
        cv_rect(0, FLOOR, 240, FOOT_Y - FLOOR, C_EARTH);
        for (y = sy > ARCH_TOP ? sy : ARCH_TOP; y < sy + h && y < FLOOR; y++) {   /* the arch, row by row */
            int32_t r = y - ARCH_TOP, wo = arch_wo[r], wi = arch_wi[r];
            cv_rect(AX - wo, y, 2 * wo + 1, 1, C_STONE);
            if (wi >= 0) {                   /* the doorway, lit from the floor up by the drone */
                int32_t t = (y - (AY - ARI)) * 256 / (FLOOR - (AY - ARI)), l = lit > 256 ? 256 : lit;
                t = t * t / 256;
                cv_rect(AX - wi, y, 2 * wi + 1, 1, frozen ? mix565(6, 8, 12, 50, 84, 120, t * l / 256)
                                                          : mix565(8, 6, 4, 132, 64, 24, t * l / 256));
                cv_rect(AX - wi - 2, y, 2, 1, C_STONE_HI);
                cv_rect(AX + wi + 1, y, 2, 1, C_STONE_HI);
            }
        }
        for (y = AY + 6; y < FLOOR; y += 13) {   /* the jambs' courses */
            cv_rect(AX - ARO, y, ARO - ARI - 2, 2, C_MORTAR);
            cv_rect(AX + ARI + 3, y, ARO - ARI - 2, 2, C_MORTAR);
        }
        for (y = ARCH_TOP - 4; y <= ARCH_TOP + 13; y++) {   /* the keystone: the pulse lights it */
            int32_t hw = 7 + (ARCH_TOP + 13 - y) / 4;
            cv_rect(AX - hw, y, 2 * hw + 1, 1, mix565(140, 128, 110, 250, 120, 60, flash));
        }
        cv_rect(0, FLOOR, 240, 2, C_STONE);  /* the floor */
        if (ap.on && d >= 0) {               /* AUTO: the wraith, the key in the keystone */
            carve_key(d);
            draw_wraith(sy, h, now, d, p256, 110 + gl * 146 / 256, frozen);
        } else if (d >= 0) {
            draw_key(d, from, p256, 110 + gl * 146 / 256, frozen);
        } else {                             /* the invitation, breathing */
            uint32_t q = now % 3000u;
            int32_t b = (int32_t)(q < 1500u ? q * 256u / 1500u : (3000u - q) * 256u / 1500u);
            uint16_t col = mix565(70, 60, 50, 200, 180, 146, b);
            cv_text(AX - text_w(&FONT_M, "PLAY") / 2, 70, &FONT_M, "PLAY", col);
            cv_text(AX - text_w(&FONT_M, "A KEY") / 2, 98, &FONT_M, "A KEY", col);
        }
        for (i = 0; i < NMOTE; i++) {        /* sparks, rising and fading */
            mote_t *e = &mote[i];
            uint32_t age = now - e->born;
            int32_t s = e->big ? 3 : 2;
            if (!e->born || age >= 2400u)
                continue;
            cv_rect(e->x + tri8(age / 12u + i * 40u) / 32, FLOOR - 14 - (int32_t)(age * 60u / 2400u), s, s,
                    frozen ? mix565(180, 210, 240, 20, 30, 40, (int32_t)(age * 256u / 2400u))
                           : mix565(255, 200, 120, 40, 20, 10, (int32_t)(age * 256u / 2400u)));
        }
        for (i = 0; i < n; i++) {            /* a flame for each part, its note on the floor under it */
            tb_flame_t *q = &f[order[i]];
            int32_t hgt = q->level < 8u ? 0 : 6 + (int32_t)q->level * 24 / 255 + tri8(now / 9u + (uint32_t)order[i] * 77u) / 40;
            char t[6], o[2];
            int32_t oc = (int32_t)q->note / 12 - 1;   /* (MIDI 60 is C4) */
            draw_flame(xs[i], hgt, (int32_t)q->level, q->leaving, now, (uint32_t)q->note, frozen);
            t[0] = 0;
            text_cat(t, NOTE_NAME[q->note % 12]);
            if (oc >= 0 && oc <= 9) {
                o[0] = (char)('0' + oc);
                o[1] = 0;
                text_cat(t, o);
            }
            cv_text(xs[i] - text_w(&FONT_B, t) / 2, FLOOR + 6, &FONT_B, t,
                    q->leaving ? C_TRACK : q->level < 160u ? C_FAINT : C_BONE);
        }
        cv_blit(0, (uint32_t)sy);
    }
}

static void draw_devices(void)               /* GLO's page: the Bluetooth MIDI devices around, ALGO's pick lit */
{
    char t[32], name[21], v[12];
    int n = btdev_count(), pick = btdev_pick(), top, i;
    btdev_title(t);
    cv_text(8, KNOB_Y + 4, &FONT_XS, t, C_SAGE);
    top = pick < 2 ? 0 : pick - 1;           /* three rows, the pick kept in view */
    if (top > n - 3)
        top = n - 3 < 0 ? 0 : n - 3;
    for (i = top; i < n && i < top + 3; i++)
        if (btdev_found(i, name, 0)) {
            cv_text(8, KNOB_Y + 20 + (i - top) * 14, &FONT_XS, i == pick ? ">" : "", C_WHITE);
            cv_text(18, KNOB_Y + 20 + (i - top) * 14, &FONT_XS, name, i == pick ? C_WHITE : C_FAINT);
        }
    cv_text(8, KNOB_Y + 50, &FONT_T, n ? "ALGO PICKS   GLO CONNECTS" : "GLO AGAIN CLOSES", C_FAINT);
    t[0] = 0;                                /* the CPU, quietly */
    text_cat(t, "CPU ");
    int_text((int32_t)plat_cpu_pct(), v);
    text_cat(t, v);
    text_cat(t, "%");
    cv_text(232 - text_w(&FONT_T, t), KNOB_Y + 50, &FONT_T, t, C_TRACK);
}

static void draw_speakers(void)              /* SEL's list: the speakers and headphones, ALGO's pick lit */
{
    char name[17];
    int n = spk_count(), pick = ui.spk_pick, top, i, e;
    cv_text(8, KNOB_Y + 4, &FONT_XS, plat_bta_state() == PLAT_BTA_SCANNING ? "Looking for speakers" :
            "Speakers, headphones", C_SAGE);
    top = pick < 2 ? 0 : pick - 1;           /* three rows, the pick kept in view */
    if (top > n - 3)
        top = n - 3 < 0 ? 0 : n - 3;
    for (i = top; i < n && i < top + 3; i++)
        if ((e = spk_entry(i, name)) != 0) {
            int32_t y = KNOB_Y + 20 + (i - top) * 14;
            cv_text(8, y, &FONT_XS, i == pick ? ">" : "", C_WHITE);
            cv_text(18, y, &FONT_XS, name, i == pick ? C_WHITE : C_FAINT);
            if (e > 0)
                cv_rect(226, y + 4, 5, 5, C_SAGE);   /* remembered: a dot */
        }
    cv_text(8, KNOB_Y + 50, &FONT_T, !n ? "SEL AGAIN CLOSES" : spk_entry(pick, 0) > 0 ? "SEL CONNECTS   HOLD FORGETS" :
            "ALGO PICKS   SEL CONNECTS", C_FAINT);
}

static void draw_bar(int32_t x, int32_t y, int32_t w, int32_t h, int32_t k, uint16_t hue)   /* where k sits */
{
    int32_t v = (int32_t)(knob_norm(k) * (float)w + 0.5f), a, b;
    cv_rect(x, y, w, h, C_TRACK);
    if (k == K_FILTER) {                     /* from the middle (open) toward the lowpass or the highpass */
        a = v < w / 2 ? v : w / 2;
        b = v < w / 2 ? w / 2 : v;
        cv_rect(x + a, y, b - a, h, hue);
        cv_rect(x + w / 2 - 1, y - 2, 2, h + 4, C_BONE);
    } else {
        cv_rect(x, y, v, h, hue);
    }
}

static void draw_foot(void)                  /* the page's four: name, value, a bar */
{
    uint32_t i;
    strip_begin(FOOT_Y, 240 - FOOT_Y, C_PANEL);
    cv_rect(0, FOOT_Y, 240, 2, C_MORTAR);
    if (ui.dev_page) {
        draw_devices();
    } else if (ui.spk_page) {
        draw_speakers();
    } else {
        for (i = 0; i < 4u; i++) {
            int32_t k = (int32_t)i + 4 * ui.page, cx = 30 + 60 * (int32_t)i;
            const char *name = KNOB_NAME[k];
            const felucca_font_t *fn = text_w(&FONT_XS, name) <= 58 ? &FONT_XS : &FONT_T;
            char t[12];
            uint16_t hue = PAGE_HUE[ui.page];
            cv_text(cx - text_w(fn, name) / 2, FOOT_Y + 7, fn, name, hue);
            knob_value(k, t);
            cv_text(cx - text_w(&FONT_B, t) / 2, FOOT_Y + 25, &FONT_B, t, C_BONE);
            draw_bar(cx - 24, FOOT_Y + 50, 48, 6, k, hue);
        }
    }
    cv_blit(0, FOOT_Y);
}

/* the zoom: what was touched, the whole screen. A setting: its name on a bar, its value in big dots, a fat bar,
 * where it lives. A message: its name on the bar, what it says below, in dots if short */
static void draw_zoom(void)
{
    int32_t k = ui.zoom_k, sy, cells, pitch, wv;
    uint16_t hue = k >= 0 && k < K_MORPH ? PAGE_HUE[k / 4] : k >= K_MORPH ? C_BONE : C_AMBER;
    const char *title = k >= 0 ? KNOB_NAME[k] : ui.msg[0];
    char v[24];
    const felucca_font_t *tf;
    if (k >= 0)
        knob_value(k, v);
    else {
        v[0] = 0;
        text_cat(v, ui.msg[1]);
    }
    if (k < 0 && !v[0]) {                    /* a message with nothing more to say: the whole screen is it */
        char a[24], b[24];
        int32_t i, ca, cb, cm, y0;
        a[0] = b[0] = 0;
        if (dm_cells(title) * 7 <= 224) {    /* one line, if it stays big */
            text_cat(a, title);
        } else {                             /* else two, at the first space */
            for (i = 0; title[i] && title[i] != ' ' && i < 23; i++)
                a[i] = title[i];
            a[i] = 0;
            if (title[i] == ' ')
                text_cat(b, title + i + 1);
        }
        ca = dm_cells(a);
        cb = dm_cells(b);
        cm = ca > cb ? ca : cb;
        pitch = cm ? 224 / cm : 13;
        if (pitch > (b[0] ? 12 : 13))
            pitch = b[0] ? 12 : 13;
        y0 = 120 - (b[0] ? 16 * pitch : 7 * pitch) / 2;
        for (sy = 0; sy < 240; sy += 64) {
            int32_t h = 240 - sy < 64 ? 240 - sy : 64;
            strip_begin(sy, h, hue);
            dm_text(120 - ca * pitch / 2, y0, a, pitch, C_SOOT, 0, 0);
            if (b[0])
                dm_text(120 - cb * pitch / 2, y0 + 9 * pitch, b, pitch, C_SOOT, 0, 0);
            cv_blit(0, (uint32_t)sy);
        }
        return;
    }
    tf = text_w(&FONT_L, title) <= 224 ? &FONT_L : &FONT_M;
    cells = dm_cells(v);
    pitch = cells ? 224 / cells : 0;
    if (pitch > 13)
        pitch = 13;
    wv = cells * pitch;
    for (sy = 0; sy < 240; sy += 64) {
        int32_t h = 240 - sy < 64 ? 240 - sy : 64;
        strip_begin(sy, h, C_SOOT);
        cv_rect(0, 0, 240, 50, hue);
        cv_text(120 - text_w(tf, title) / 2, tf == &FONT_L ? 9 : 13, tf, title, C_SOOT);
        if (v[0] && pitch >= 4) {            /* the value, in big dots */
            int32_t y0 = (k >= 0 ? 116 : 130) - 7 * pitch / 2;
            dm_text(120 - wv / 2, y0, v, pitch, k >= 0 ? RGB(255, 238, 206) : C_BONE, C_GHOST, pitch >= 11);   /* ghosts only when roomy */
        } else if (v[0]) {                   /* too long for dots: words, two lines at most */
            char a[24], b[24];
            int32_t i, cut = -1, n = 0;
            for (i = 0; v[i]; i++)
                if (v[i] == ' ' && i <= 11)
                    cut = i;
            for (i = 0; v[i] && (cut < 0 || i < cut); i++)
                a[n++] = v[i];
            a[n] = 0;
            b[0] = 0;
            if (cut >= 0) {
                n = 0;
                for (i = cut + 1; v[i]; i++)
                    b[n++] = v[i];
                b[n] = 0;
            }
            cv_text(120 - text_w(&FONT_M, a) / 2, b[0] ? 90 : 108, &FONT_M, a, C_BONE);
            if (b[0])
                cv_text(120 - text_w(&FONT_M, b) / 2, 124, &FONT_M, b, C_BONE);
        }
        if (k >= 0) {
            draw_bar(16, 190, 208, 18, k, hue);
            cv_text(120 - text_w(&FONT_B, KNOB_WHERE[k]) / 2, 216, &FONT_B, KNOB_WHERE[k], C_FAINT);
        }
        cv_blit(0, (uint32_t)sy);
    }
}

void app_ui_init(void)
{
    uint32_t i;
#ifdef APP_TOUCH
    touch_on(1);
#endif
    arch_init();
    lcd_fill(0, 0, 240, 240, C_BLACK);
    ui.last_drone = ui.last_key = -1;
    ui.zoom_k = -1;
    ui.time_tossed = ui.time_hand = 0;       /* (the simulator's reboot keeps the app's memory) */
    ap.on = 0;
    ui.speaker = 0xFFu;
    ui.params_dirty = 1;
    ui.spk_up = ui.spk_page = ui.spk_user = ui.spk_tries = 0;   /* (Bluetooth audio off at a boot: the simulator's
                                              * reboot keeps the app's memory, a power cycle does not) */
    ui.spk_pick = 0;
    ui.spk_name[0] = 0;
    ui.spk_was = PLAT_BTA_OFF;
    ui.spk_try_at = plat_ms() + 3000u;       /* the last speaker, if kept: tried once Bluetooth is up */
    for (i = 0; i < 8u; i++)                 /* the keyboard's encoders: not known yet */
        kb.at[i] = kb.shown[i] = 0xFFu;
#if FM1B_SMK
    kb_known = 1;                            /* (the MKE-P37 itself: its knobs are given the settings at once) */
#endif
    kb.want = inten = 0.0f;
    kb.top = 0;
    kb.said = 0;
}

void app_frame(void)
{
    static uint8_t last_page, last_clk;
    uint32_t now = plat_ms(), b;
    int32_t d;
    int zoom;
    input();
    speak();
    ble_frame();
    spk_frame();
    kb_frame();
    ap_frame(now);
    d = tb_drone_note();
    if (d >= 0 && !ui.time_tossed) {         /* the first drone since power-on: the echo's coin toss (a hand's
                                              * timing), unless TIME was set by hand already */
        ui.time_tossed = 1;
        if (!ui.time_hand) {
            set.div = (now * 2654435761u) >> 31 ? TB_DIV_TRIPLET8 : TB_DIV_DOTTED8;
            push_macros();
        }
    }
    if (d >= 0)
        ui.last_key = (int16_t)d;
    if (d != ui.last_drone) {                /* the drone came, moved or went: said (the screen shows it) */
        if (d >= 0)
            announce(ui.last_drone >= 0 ? "TO" : "DRONE", NOTE_NAME[d % 12]);
        else if (ui.last_drone >= 0)
            announce("LET GO", "");
        ui.last_drone = (int16_t)d;
    }
    b = tb_beats();
    if (b != ui.beat_seen) {
        ui.beat_seen = b;
        ui.beat_at = now | 1u;
    }
    if (ui.page != last_page || tb_clocked() != last_clk) {
        last_page = ui.page;
        last_clk = (uint8_t)tb_clocked();
        ui.params_dirty = 1;
    }
    zoom = ui.zoom_until && (int32_t)(ui.zoom_until - now) > 0;
    if (!zoom)
        ui.zoom_until = 0;
    if ((ui.frame_n++ % 3u) == 0u) {         /* 20 frames a second */
        ui.glow += ((tb_playing() ? tb_drone_glow() : 0.0f) - ui.glow) * 0.15f;   /* paused: the light goes */
        if (zoom) {
            draw_zoom();
        } else {
            draw_header(now);
            draw_scene(now);
            if (ui.was_zoom)
                ui.params_dirty = 1;         /* back from the zoom: the foot too */
        }
        ui.was_zoom = (uint8_t)zoom;
    }
    if (!zoom && !ui.was_zoom && (ui.params_dirty || now - ui.params_at > 500u)) {   /* the foot */
        ui.params_dirty = 0;
        ui.params_at = now;
        draw_foot();
    }
}

#ifdef PLAT_HOST
int app_expect(const char *what, int *got)
{
    if (!strcmp(what, "playing"))
        *got = tb_playing();
    else if (!strcmp(what, "frozen"))
        *got = tb_frozen();
    else if (!strcmp(what, "drone"))
        *got = set.drone;
    else if (!strcmp(what, "drone_note"))
        *got = tb_drone_note();
    else if (!strcmp(what, "morphing"))
        *got = tb_morph(0) < 1.0f;
    else if (!strcmp(what, "reverb_pct"))
        *got = (int)(set.reverb * 100.0f + 0.5f);
    else if (!strcmp(what, "evolve_pct"))
        *got = (int)(set.evolve * 100.0f + 0.5f);
    else if (!strcmp(what, "speed_x10"))
        *got = (int)(set.speed * 10.0f + 0.5f);
    else if (!strcmp(what, "decay"))
        *got = (int)(set.decay + 0.5f);
    else if (!strcmp(what, "delay_pct"))
        *got = (int)(set.delay * 100.0f + 0.5f);
    else if (!strcmp(what, "div"))
        *got = set.div;
    else if (!strcmp(what, "auto"))          /* AUTO: on; its phase (0 the circle, 1 anywhere); moves round the
                                              * circle; its home key; thunder it struck; settings it moved */
        *got = ap.on;
    else if (!strcmp(what, "auto_phase"))
        *got = ap.phase;
    else if (!strcmp(what, "auto_moves"))
        *got = ap.moves;
    else if (!strcmp(what, "auto_circles"))
        *got = (int)ap.circles;
    else if (!strcmp(what, "auto_home"))
        *got = ap.home;
    else if (!strcmp(what, "auto_thunder"))
        *got = (int)ap.thunders;
    else if (!strcmp(what, "auto_drifts"))
        *got = (int)ap.drifts;
    else if (!strcmp(what, "auto_hands"))
        *got = (int)(ap.hands & 0x7FFFFFFFu);
    else if (!strcmp(what, "morph_x10"))
        *got = (int)(set.morph * 10.0f + 0.5f);
    else if (!strcmp(what, "delay_ms"))
        *got = (int)(tb_delay_ms() + 0.5f);
    else if (!strcmp(what, "pulse_pct"))
        *got = (int)(set.pulse * 100.0f + 0.5f);
    else if (!strcmp(what, "swell_ds"))
        *got = (int)(set.swell * 10.0f + 0.5f);
    else if (!strcmp(what, "ticks_pct"))
        *got = (int)(set.ticks * 100.0f + 0.5f);
    else if (!strcmp(what, "busy_pct"))
        *got = (int)(set.busy * 100.0f + 0.5f);
    else if (!strcmp(what, "rain_pct"))
        *got = (int)(set.rain * 100.0f + 0.5f);
    else if (!strcmp(what, "tape_pct"))
        *got = (int)(set.tape * 100.0f + 0.5f);
    else if (!strcmp(what, "glitch_pct"))
        *got = (int)(set.glitch * 100.0f + 0.5f);
    else if (!strcmp(what, "drone_pct"))
        *got = (int)(set.drone_lvl * 100.0f + 0.5f);
    else if (!strcmp(what, "color_pct"))
        *got = (int)(set.color * 100.0f + 0.5f);
    else if (!strcmp(what, "cloud_pct"))
        *got = (int)(set.strength * 100.0f + 0.5f);
    else if (!strcmp(what, "memory_pct"))
        *got = (int)(set.keep * 100.0f + 0.5f);
    else if (!strcmp(what, "morph"))
        *got = (int)(set.morph + 0.5f);
    else if (!strcmp(what, "inten_pct"))
        *got = (int)(inten * 100.0f + (inten < 0.0f ? -0.5f : 0.5f));
    else if (!strcmp(what, "kb_known"))
        *got = kb_known;
    else if (!strcmp(what, "filter_pct"))
        *got = (int)(set.filter * 100.0f + (set.filter < 0.0f ? -0.5f : 0.5f));
    else if (!strcmp(what, "tempo"))
        *got = (int)(tb_tempo() + 0.5f);
    else if (!strcmp(what, "tempo_x10"))
        *got = (int)(tb_tempo() * 10.0f + 0.5f);
    else if (!strcmp(what, "clocked"))
        *got = tb_clocked();
    else if (!strcmp(what, "beats"))
        *got = (int)tb_beats();
    else if (!strcmp(what, "speaker"))
        *got = ui.speaker;
    else if (!strcmp(what, "octave"))
        *got = set.octave;
    else if (!strcmp(what, "seed"))
        *got = (int)set.seed;
    else if (!strcmp(what, "voices"))
        *got = tb_voices();
    else if (!strcmp(what, "lit"))
        *got = (int)tb_lit(53 + 12 * set.octave, NKEYS);
    else if (!strcmp(what, "zoom"))          /* the screen is the zoom: the setting's number, -1 a message, -2 none */
        *got = ui.zoom_until ? ui.zoom_k : -2;
    else if (!strcmp(what, "dirty"))
        *got = set_dirty;
    else if (!strcmp(what, "dev_page"))
        *got = ui.dev_page;
    else if (!strcmp(what, "ble_off"))
        *got = set.ble_off;
    else if (!strcmp(what, "dev_known"))     /* a device remembered, to find again */
        *got = set.dev[0] != 0;
    else if (!strcmp(what, "spk_page"))      /* SEL's list up */
        *got = ui.spk_page;
    else if (!strcmp(what, "spk_count"))     /* its entries */
        *got = spk_count();
    else if (!strcmp(what, "spk_pick"))
        *got = ui.spk_pick;
    else if (!strcmp(what, "spk_out"))       /* the sound goes to the speaker */
        *got = spk_out();
    else if (!strcmp(what, "bta_auto"))      /* the last speaker connected again at power-on */
        *got = set.bta_auto;
    else
        return 0;
    return 1;
}
#endif
