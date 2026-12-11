/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 pourover */
/* TOMBA-1 — the Tomba re-dreamer as a drone machine, an FM-1 firmware engine.
 * Plain C99, float only (no double: the FM-1's FPU is single precision), no libc beyond <stdint.h>.
 * The same file builds into the firmware (app.c) and into the Mac test harness (tools/render.c).
 *
 *   the first key ── the DRONE: that note and a fifth above it, an octave under and over (5 sines) ──┐
 *   every other key ── a one-shot: swells in, sounds about 30 s, fades ─────────────────────────────┤
 *   both ── into MEMORY: a 7 s loop that overdubs and forgets ─► grain cloud (the slow evolving) ────┤
 *   linear ⊕ cloud ⊕ drone (PUMP ducks it) ─┬─► dry ─────────────────────────────────┐              │
 *                                           └─► HP 300 Hz ─► VAULT (FDN, RT60 20 s) ─┤ REVERB (wet) │
 *   compressor ─► DELAY (ping-pong, tempo, 50 % wet) ─► + PULSE (a low-passed 808 on every beat) ─►
 *   FILTER (LP .. open .. HP) ─► speaker EQ (no headphones: nothing under ~200 Hz) ─► limiter ─► out
 * Silent at power-on. The first key sets the drone; its key again lets it go (the next key sets a new one).
 * A note played again while it sounds drops: it fades out over DROP (tb_set_env's release).
 */
#pragma once
#include <stdint.h>

#define TB_SR 44100.0f

/* FIFTH: the key and a fifth above it (the default); then Tomba's three, at Tomba's pitch two octaves under the key */
enum { TB_DRONE_FIFTH, TB_DRONE_LOWPAD, TB_DRONE_FIFTHS, TB_DRONE_CLUSTER, TB_DRONE_NONE, TB_NDRONES };

typedef struct {
    float strength;   /* 0..1    linear <-> cloud, and grain density 6 + 16 s per second   (Tomba boot 0.89) */
    float structure;  /* 0..1    1 = grains stay on the playhead, 0 = scattered, reversed    (0.71) */
    float timbre;     /* 0..2    pitch lottery (below 1: sub-octaves, above: octaves, fifths) and the cloud's LP (1.62) */
    float breath;     /* 0.18..1 REVERB, the wet share of the mix: 0.35 = 35 % wet. Never below 0.18 */
    float decay;      /* 4..30   the vault's RT60, seconds (20) */
} tb_macros_t;

#define TB_BREATH_FLOOR 0.0f

void tb_init(uint32_t seed);                 /* everything to silence, the PRNG seeded */
void tb_set(const tb_macros_t *m);           /* macros: smoothed inside, safe to call any time */
void tb_set_color(float c);                  /* 0 = pure sines; 1 = Tomba's triangles and saws, from sines */
void tb_set_keep(float k);                   /* 0..0.95: how much of itself the memory loop keeps each lap (0.6) */
/* the notes: attack and length in seconds (a one-shot swells over attack, holds, and fades over its last third);
 * spread 0..0.5 = each note's length varies by +-spread; release, seconds: the DROP, a raised-cosine fade to nothing:
 * a note played again while it sounds, HOLD's let-go, tb_all_off */
void tb_set_env(float attack, float length, float spread, float release);
/* the FILTER, one knob: -1..0 a lowpass from 60 Hz up to open, 0 open (dry), 0..1 a highpass from open up to 1.2 kHz.
 * Smoothed inside (~40 ms) */
void tb_set_filter(float pos);
float tb_filter_hz(float pos);               /* the cutoff at pos (lowpass below 0, highpass above; 0: none) */
float tb_filter_pos(float hz);               /* the lowpass position for a cutoff */
#define TB_FILTER_TAME (-0.438513f)            /* Tomba's own: a lowpass at 1 kHz */
enum { TB_KEYS_ONESHOT, TB_KEYS_HOLD, TB_KEYS_CENTER };   /* CENTER: every key is the key; the drone moves there */
void tb_set_keys(int mode);                  /* ONESHOT: every note rings its length, key up or not. HOLD: a note
                                              * holds until it is played again */
void tb_set_drone_level(float x);            /* 0..1.5, the drone's level */
/* the pump: the drone ducks on every step and swells back over SHAPE of it. depth 0..1; bpm 40..200 (MIDI clock
 * overrides it while one comes in): the TEMPO, the delay's and the pulse's too; rate 0 = 1/4, 1 = 1/8, 2 = 1/16 */
void tb_set_pump(float depth, float bpm, int rate, float shape);
float tb_tempo(void);                        /* the tempo now, BPM */
int tb_clocked(void);                        /* 1 while MIDI clock is setting it */
/* the DELAY on everything: mix 0..1 (0.5: dry and echoes equal, equal power), feedback 0..0.9, the time a division of
 * the tempo (halved until it fits 0.75 s) */
enum { TB_DIV_QUARTER, TB_DIV_DOTTED8, TB_DIV_EIGHTH, TB_DIV_SIXTEENTH, TB_DIV_TRIPLET8, TB_NDIVS };   /* (TRIPLET8: an
                                              * eighth-note triplet, a third of a beat; last, so saves keep their meaning) */
void tb_set_delay(float mix, float feedback, int div);
float tb_delay_ms(void);                     /* the echo's time now */
/* the PULSE: a sine kick, 808-ish, low-passed to nothing above ~110 Hz, on every beat (4/4) while the drone sounds.
 * level 0..1 (0 off; 1 peaks near -8 dBFS) */
void tb_set_pulse(float level);
/* the TICKS: a glitchy hi-hat of digital ticks, while the drone sounds: grooves with swing, eight-bar phrases ending in
 * fills, rolls; the groove dry, the rolls and fills thrown into the echo; now and then a surge (thunder makes one
 * likely): from nothing over a few bars into a big groove, then dying away. level 0..1 (0 off), busy 0..1 (the
 * ghosts, the rolls), glitch 0..1 (stutters, zaps, crushed bits). EVOLVE moves it to another groove now and then */
void tb_set_ticks(float level, float busy, float glitch);
/* the RAIN: a storm (sizzle, roar, taps, drops into water, thunder) while the drone sounds; amount 0..1 (0 none) is
 * its size, EVOLVE how far it swings, SPEED how fast. The ticks turn partly to drops with it */
void tb_set_rain(float amount);
/* the TAPE on all of it: wow, flutter, saturation, a darker top, dropouts past half. amount 0..1 (0 a straight wire) */
void tb_set_tape(float amount);
uint32_t tb_beats(void);                     /* the pulse's beats so far (the screen flashes on each) */
/* the built-in speaker (no headphones): nothing under ~200 Hz reaches it, a little less level; crossfaded */
void tb_set_speaker(int on);
void tb_reseed(uint32_t seed);               /* the grain gesture's PRNG (repeatable: seed + macros = same gesture) */

/* Notes and drones are queued and applied inside the render, so the UI never writes a voice the audio interrupt is
 * reading. The main loop (keys, encoders) uses these: */
void tb_drone(int kind, int root_semis);     /* summon a drone now on note 57 + root_semis (the Mac harness) */
void tb_drone_shape(int kind);               /* the drone's kind: a sounding drone re-voices; NONE lets it go */
void tb_drone_let_go(void);                  /* the drone fades; the next note sets a new one */
void tb_drone_again(void);                   /* the last drone summoned again (new weather), if there was one */
int tb_drone_note(void);                     /* the note that set the sounding drone, or -1 (none, or waiting) */
void tb_note_on(int note, float vel);        /* a note: the first (while waiting) sets the drone, the drone's own
                                              * again lets it go, any other is a one-shot (or HOLD's) */
void tb_note_off(int note);                  /* (no effect: the notes are one-shots or held; kept for MIDI's shape) */
void tb_thunder(float near);                 /* thunder now: near 1 overhead with a crack, 0 far and low */
void tb_start_over(void);                    /* everything goes over about 2 s (at once if paused): the drone, the
                                              * notes, the memory loop. The room and the echoes ring out */
void tb_set_morph(float morph, float swell, float fade);   /* MORPH 2..120 s: a new key's crossing. SWELL 0.5..30 s:
                                              * a drone from nothing. FADE 0.5..40 s: a drone let go */
void tb_set_evolve(float e);
void tb_set_evolve_speed(float x);           /* 0.25..4: EVOLVE slower or faster (its wander and its moves) */                 /* 0..1: how far the drone's parts wander (level, overtones, place, pitch) */
float tb_morph(int *from);                   /* the last morph's progress 0..1 (1: none or done); *from its old key */
typedef struct { uint8_t note, level, leaving, role; } tb_flame_t;
uint32_t tb_flames(tb_flame_t *out, uint32_t max);   /* the drone's parts: nearest note, level with EVOLVE, leaving
                                              * (fading out), role (0 floor, 1 key, 2.. above) */
void tb_all_off(void);                       /* every note drops over DROP (not the drone) */
uint32_t tb_lit(int first_note, int n);      /* bit k: note first_note + k is sounding (the drone's key too) */
/* ...and the render context (MIDI read in app_render) uses this one, its own queue (clock read at once): */
void tb_midi(uint8_t status, uint8_t d1, uint8_t d2);

void tb_play(int on);                        /* pause stops the pad, the cloud and the pulse; the vault rings out */
void tb_freeze(int on);                      /* freeze forever: memory stops recording, the playhead is pinned */
int tb_frozen(void);
int tb_playing(void);
void tb_panic(void);                         /* silence now, until tb_init */

/* render n stereo frames into lr (interleaved, float, peaks held under the limiter's ceiling: -5 dBFS, -6 on the
 * speaker, before the platform's gain) */
void tb_render(float *lr, uint32_t n);

/* for the screen */
typedef struct { uint8_t pos; uint8_t rev; uint8_t rate_x4; } tb_mote_t;
uint32_t tb_motes(tb_mote_t *out, uint32_t max);   /* grains born since the last call (position 0..255 in the loop) */
typedef struct { uint8_t note, life, level, dropping; } tb_candle_t;
uint32_t tb_candles(tb_candle_t *out, uint32_t max);   /* the notes sounding: life 255 .. 0 as a one-shot burns down */
float tb_playhead(void);                     /* 0..1 within the memory loop */
float tb_room_phase(void);                   /* 0..1 over one RT60 */
float tb_level(void);                        /* output level, 0..1, smoothed */
float tb_drone_glow(void);                   /* the drone's level now, 0..1 (its swell in and fade out) */
int tb_voices(void);                         /* sounding pad voices */
