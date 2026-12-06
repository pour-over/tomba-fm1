/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 pourover */
/* TOMBA-1 engine, on the Mac: renders scenarios to WAV and measures them.
 *   cc -O2 -ffp-contract=off -std=c99 -DTB_STANDALONE -Iapp -o build/render app/tools/render.c -lm
 *   build/render OUT_DIR [scenario]
 * -ffp-contract=off as on the device (no fused multiply-add), so the numbers match the FM-1's. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static double dbg_dry, dbg_wet, dbg_wet_hi;   /* the vault's in and out, summed squares; the out above ~1 kHz */
static float dbg_hx, dbg_hy;
static void probe(float dl, float dr, float wl, float wr)
{
    dbg_dry += (double)(dl * dl + dr * dr);
    dbg_wet += (double)(wl * wl + wr * wr);
    dbg_hy = 0.7518f * (dbg_hy + wl - dbg_hx);   /* one-pole highpass at ~1 kHz (22.05 kHz) */
    dbg_hx = wl;
    dbg_wet_hi += 2.0 * (double)(dbg_hy * dbg_hy);
}
#define TB_PROBE(dl, dr, wl, wr) probe(dl, dr, wl, wr)
#include "../tomba_dsp.c"

#define OUT_SR 44100
static float buf[2 * 256];

typedef struct { FILE *f; uint32_t n; } wav_t;
static void wav_open(wav_t *w, const char *dir, const char *name)
{
    char p[512];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    w->f = fopen(p, "wb");
    w->n = 0;
    if (!w->f) { perror(p); exit(1); }
    fwrite("RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\x44\xac\0\0\x10\xb1\x02\0\x04\0\x10\0data\0\0\0\0", 1, 44, w->f);
}
static void wav_put(wav_t *w, const float *lr, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < 2 * n; i++) {
        float x = lr[i] * 32767.0f;
        int16_t s = (int16_t)(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : (int)lrintf(x));
        fwrite(&s, 2, 1, w->f);
    }
    w->n += n;
}
static void wav_close(wav_t *w)
{
    uint32_t data = w->n * 4, riff = 36 + data;
    fseek(w->f, 4, SEEK_SET);
    fwrite(&riff, 4, 1, w->f);
    fseek(w->f, 40, SEEK_SET);
    fwrite(&data, 4, 1, w->f);
    fclose(w->f);
}

/* render seconds, with running stats per window. d2: the largest second difference, x[n] - 2 x[n-1] + x[n-2],
 * what a click is made of (a smooth low sound has almost none); env: 5 ms RMS windows, for the pump */
typedef struct { double ss; float peak, d2; uint32_t n; int bad; double gr; uint32_t grn; float grmin; } st_t;
static float h1[2], h2[2];
#define ENV_W 44                      /* 1 ms windows */
static float env_db[200000];
static uint32_t env_n, env_k;
static double env_ss;
static int env_on;
static double band_all, band_hi, band_lo;     /* the left channel's energy: all, above ~1 kHz, below ~200 Hz */
static float hp_x, hp_y, lp_y;
/* octave bands of the mono sum, 31.5 Hz .. 8 kHz: RBJ bandpasses (0 dB peak, an octave wide), at OUT_SR */
#define NOCT 9
static const float OCT_HZ[NOCT] = {31.5f, 63, 125, 250, 500, 1000, 2000, 4000, 8000};
static double oct_e[NOCT], oct_all;
static float oct_c[NOCT][5], oct_z[NOCT][4];
static void oct_init(void)
{
    int b;
    for (b = 0; b < NOCT; b++) {
        double w = 2 * M_PI * OCT_HZ[b] / OUT_SR, al = sin(w) * sinh(log(2.0) / 2 * 1.0 * w / sin(w)), a0 = 1 + al;
        oct_c[b][0] = (float)(al / a0); oct_c[b][1] = 0; oct_c[b][2] = (float)(-al / a0);
        oct_c[b][3] = (float)(-2 * cos(w) / a0); oct_c[b][4] = (float)((1 - al) / a0);
    }
}
static void oct_put(float x)
{
    int b;
    oct_all += (double)x * x;
    for (b = 0; b < NOCT; b++) {
        float *c = oct_c[b], *z = oct_z[b];
        float y = c[0] * x + c[1] * z[0] + c[2] * z[1] - c[3] * z[2] - c[4] * z[3];
        z[1] = z[0]; z[0] = x; z[3] = z[2]; z[2] = y;
        oct_e[b] += (double)y * y;
    }
}
static void oct_reset(void) { memset(oct_e, 0, sizeof oct_e); oct_all = 0; }
static void octaves(const char *what)
{
    int b;
    printf("  %-34s", what);
    for (b = 0; b < NOCT; b++)
        printf(" %g:%+.1f", OCT_HZ[b] >= 1000 ? OCT_HZ[b] / 1000 : OCT_HZ[b], 10 * log10(oct_e[b] / (oct_all + 1e-30) + 1e-30));
    printf("  (dB of the whole; k = kHz)\n");
}
static void run(wav_t *w, float sec, st_t *st)
{
    uint32_t total = (uint32_t)(sec * OUT_SR), done = 0;
    while (done < total) {
        uint32_t n = total - done < 256 ? total - done : 256, i;
        tb_render(buf, n);
        for (i = 0; i < 2 * n; i++) {
            float x = buf[i], d = fabsf(x - 2.0f * h1[i & 1] + h2[i & 1]);
            if (!(x == x) || fabsf(x) > 4.0f)
                st->bad = 1;
            st->ss += (double)x * x;
            if (fabsf(x) > st->peak)
                st->peak = fabsf(x);
            if (d > st->d2)
                st->d2 = d;
            h2[i & 1] = h1[i & 1];
            h1[i & 1] = x;
            if (i & 1)
                oct_put(0.5f * (buf[i - 1] + x));
            if (!(i & 1)) {
                hp_y = 0.8753f * (hp_y + x - hp_x);
                hp_x = x;
                lp_y += (x - lp_y) * 0.0281f;
                band_all += (double)x * x;
                band_hi += (double)hp_y * hp_y;
                band_lo += (double)lp_y * lp_y;
            }
            if (env_on) {
                env_ss += (double)x * x;
                if (++env_k >= 2 * ENV_W) {
                    if (env_n < sizeof env_db / sizeof env_db[0])
                        env_db[env_n++] = (float)(env_ss / (2 * ENV_W));   /* (mean square) */
                    env_ss = 0;
                    env_k = 0;
                }
            }
        }
        st->n += 2 * n;
        st->gr += (double)lm_g;
        st->grn++;
        if (lm_g < st->grmin || st->grn == 1)
            st->grmin = lm_g;
        if (w)
            wav_put(w, buf, n);
        done += n;
    }
}
static double db(double x) { return 20.0 * log10(x > 1e-12 ? x : 1e-12); }
static void report(const char *what, st_t *st)
{
    printf("  %-34s rms %6.1f dBFS  peak %6.1f dBFS  d2 %6.1f dB  lim %4.1f / %4.1f dB%s\n", what,
           db(sqrt(st->ss / (st->n ? st->n : 1))), db(st->peak), db(st->d2), st->grn ? -db(st->gr / st->grn) : 0.0,
           st->grn ? -db(st->grmin) : 0.0, st->bad ? "  ** NaN/overflow **" : "");
    memset(st, 0, sizeof *st);
}
/* the new boot: silence until the first note */

/* the app's defaults (app.c settings_defaults), the speaker set before tb_init so it starts there */
#define COLOR0 0.3f
#define FILTER0 tb_filter_pos(3000.0f)
static tb_macros_t M;
static void defaults(int speaker)
{
    M = (tb_macros_t){0.89f, 0.71f, 1.62f, 0.35f, 20.0f};
    tb_set_speaker(speaker);
    tb_init(7840);
    h1[0] = h1[1] = h2[0] = h2[1] = 0.0f;
    tb_set(&M);
    tb_set_color(COLOR0);
    tb_set_keep(0.6f);
    tb_set_env(5.0f, 30.0f, 0.1f, 1.5f);
    tb_set_filter(FILTER0);
    tb_set_keys(TB_KEYS_ONESHOT);
    tb_set_pump(0.0f, 90.0f, 0, 0.6f);
    tb_set_delay(0.5f, 0.45f, TB_DIV_DOTTED8);
    tb_set_pulse(0.35f);
    tb_set_drone_level(1.0f);
    tb_set_morph(20.0f, 4.0f, 6.0f);
    tb_set_evolve(0.5f);
    tb_set_evolve_speed(1.0f);
    tb_drone_shape(TB_DRONE_FIFTH);
}
static const char *const NN[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static void flames(void)             /* the drone's parts: note, level, leaving */
{
    tb_flame_t f[24];
    uint32_t n = tb_flames(f, 24), i;
    printf("     parts:");
    for (i = 0; i < n; i++)
        printf(" %s%d %3d%s", NN[f[i].note % 12], f[i].note / 12 - 1, f[i].level, f[i].leaving ? "v" : " ");
    printf("\n");
}
static double mem_peak(void)          /* the memory loop's loudest sample, dBFS */
{
    int m = 0;
    uint32_t i;
    for (i = 0; i < MEM_N; i++)
        m = abs(mem[i]) > m ? abs(mem[i]) : m;
    return db((double)m / 32767.0);
}
static void bands_reset(void) { band_all = band_hi = band_lo = 0; }
static void bands(const char *what)
{
    printf("  %-34s under 200 Hz %6.1f dB   over 1 kHz %6.1f dB   (shares of the whole)\n", what,
           10 * log10(band_lo / band_all + 1e-30), 10 * log10(band_hi / band_all + 1e-30));
}
static int note_voices(void)
{
    int n = 0, i;
    for (i = 0; i < NV; i++)
        n += vo[i].on && !vo[i].drone;
    return n;
}

/* the pump's depth: the output's 1 ms energies between t0 and t1 seconds, averaged by where they fall in the step
 * (period seconds), in 20 bins: the swing between the loudest and the quietest bin, and where the quietest falls */
static void pump_report(const char *what, float t0, float t1, float period)
{
    double e[20] = {0};
    int c[20] = {0}, k, lo = 0, hi = 0;
    uint32_t i;
    for (i = (uint32_t)(t0 * OUT_SR / ENV_W); i < (uint32_t)(t1 * OUT_SR / ENV_W) && i < env_n; i++) {
        double t = (i + 0.5) * ENV_W / (double)OUT_SR, ph = fmod(t, period) / period;   /* (a window is 0.998 ms) */
        k = (int)(ph * 20);
        e[k] += env_db[i];
        c[k]++;
    }
    for (k = 0; k < 20; k++) {
        e[k] = 10 * log10(e[k] / (c[k] ? c[k] : 1) + 1e-20);
        if (e[k] < e[lo]) lo = k;
        if (e[k] > e[hi]) hi = k;
    }
    printf("  %-38s swing %5.1f dB  (quietest at %3.0f %% of the step, loudest at %3.0f %%)\n", what, e[hi] - e[lo],
           lo * 5.0 + 2.5, hi * 5.0 + 2.5);
}

/* the vault alone: an impulse in, the energy decay (Schroeder) broadband and in octave-ish bands */
static void rt60_test(void)
{
    enum { N = (int)(FS * 30) };
    static float yl[N];
    int i;
    double e = 0, tot = 0;
    vault_init();
    vault_set(20.0f);
    printf("  lines: ");
    for (i = 0; i < NL; i++)
        printf("%u g %.4f c %.3f%s", LINE[i], line_g[i], line_c[i], i < NL - 1 ? " | " : "\n");
    for (i = 0; i < N; i++) {
        float l, r;
        vault_tick(i == 0 ? 1.0f : 0.0f, i == 0 ? 1.0f : 0.0f, &l, &r);
        yl[i] = l;
    }
    /* bands by a simple one-pole bandpass pair: centers 125, 500, 1000, 2000, 4000 Hz */
    {
        static const float FC[] = {0, 125, 500, 1000, 2000, 4000};
        int b;
        for (b = 0; b < 6; b++) {
            static double sch[N];
            double t20 = -1, t40 = -1;
            /* RBJ bandpass (0 dB peak), Q 1.4, run three times: 6th order, so the long low tail stays out */
            double w0 = 2 * M_PI * (FC[b] ? FC[b] : 1000) / FS, al = sin(w0) / (2 * 1.4), a0 = 1 + al;
            double B0 = al / a0, B2 = -al / a0, A1 = -2 * cos(w0) / a0, A2 = (1 - al) / a0;
            double x1[3] = {0}, x2[3] = {0}, y1[3] = {0}, y2[3] = {0};
            int s;
            tot = 0;
            for (i = 0; i < N; i++) {
                double x = yl[i];
                if (FC[b])
                    for (s = 0; s < 3; s++) {
                        double y = B0 * x + B2 * x2[s] - A1 * y1[s] - A2 * y2[s];
                        x2[s] = x1[s]; x1[s] = x; y2[s] = y1[s]; y1[s] = y; x = y;
                    }
                sch[i] = x * x;
                tot += sch[i];
            }
            e = tot;
            for (i = 0; i < N; i++) {
                double lvl = 10 * log10(e / tot + 1e-30);
                if (t20 < 0 && lvl <= -5 - 0.0)  t20 = i / FS;   /* (from -5 dB) */
                if (t40 < 0 && lvl <= -35)      { t40 = i / FS; break; }
                e -= sch[i];
            }
            printf("  RT60 %-6s  %5.1f s   (T30 from the decay curve)\n",
                   FC[b] ? (b == 1 ? "125Hz" : b == 2 ? "500Hz" : b == 3 ? "1kHz" : b == 4 ? "2kHz" : "4kHz") : "broad",
                   t40 > 0 && t20 >= 0 ? (t40 - t20) * 2.0 : -1.0);
        }
    }
}


int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    const char *only = argc > 2 ? argv[2] : "";
    wav_t w;
    st_t st = {0};
#define DO(name) (!*only || !strcmp(only, name))

    oct_init();
    if (!strcmp(only, "tickgrid")) {            /* TICKS 35 and 100 %: hits, throws, fills, grooves; the timing */
        static const float LV[2] = {0.35f, 1.0f};
        int c;
        for (c = 0; c < 2; c++) {
            tb_macros_t a = {0.89f, 0.71f, 1.62f, 0.25f, 14.0f};
            uint32_t f = 0, lastb, beat_f = 0, hits0, thr0, bar0, n_even = 0, fills = 0, pats = 0;
            uint32_t lasth, lastbar;
            int lastpat;
            double worst = 0;
            defaults(0);
            tb_set(&a);
            tb_set_keys(TB_KEYS_CENTER);
            tb_set_morph(20.0f, 4.0f, 6.0f);
            tb_set_evolve(0.5f);
            tb_set_ticks(LV[c], LV[c], 0.0f);   /* (no GLITCH: its stutters are off the grid on purpose) */
            tb_note_on(57, 0.8f);
            lastb = tb_beats();
            while (f < 22050u * 10u) {           /* (the swell in) */
                float l, r;
                engine_tick(&l, &r);
                f++;
            }
            hits0 = tk_hits; thr0 = tk_throws; bar0 = tk_bar; lasth = tk_hits; lastbar = tk_bar; lastpat = tk_pat;
            while (f < 22050u * 130u) {          /* two minutes */
                float l, r;
                engine_tick(&l, &r);
                f++;
                if (tb_beats() != lastb) { lastb = tb_beats(); beat_f = f; }
                if (tk_bar != lastbar) { lastbar = tk_bar; fills += tk_from < TK_STEPS; pats += tk_pat != lastpat; lastpat = tk_pat; }
                if (tk_hits != lasth) {
                    lasth = tk_hits;
                    if (tk_send <= 0.0f) {
                        double six = 60.0 / tb_tempo() * 22050.0 / 4.0, pos = (double)(f - beat_f) / six;
                        int st = (int)floor(pos + 0.5);
                        double off = (pos - st) * six / 22.05;
                        if (!(st & 1)) { n_even++; if (fabs(off) > fabs(worst)) worst = off; }
                    }
                }
            }
            printf("tickgrid TICKS %3d %%: %.1f hits a bar (%.1f thrown into the echo), %u fills in %u bars, %u groove "
                   "changes; on-beat 16ths worst %+.2f ms off (%u)\n", (int)(LV[c] * 100),
                   (double)(tk_hits - hits0) / (tk_bar - bar0), (double)(tk_throws - thr0) / (tk_bar - bar0),
                   fills, tk_bar - bar0, pats, worst, n_even);
        }
        return 0;
    }
    if (!strcmp(only, "ticks")) {               /* TICKS at 0, 35 % and 100 %, the app's defaults, A3, line out */
        static const float LV[3] = {0.0f, 0.35f, 1.0f};
        int c;
        printf("ticks: the app's defaults, A3, TICKS 0 / 35 / 100 %%; 15-45 s\n");
        for (c = 0; c < 3; c++) {
            tb_macros_t a = {0.89f, 0.71f, 1.62f, 0.25f, 14.0f};
            char t[40];
            defaults(0);
            tb_set(&a);
            tb_set_keys(TB_KEYS_CENTER);
            tb_set_morph(20.0f, 4.0f, 6.0f);
            tb_set_evolve(0.5f);
            tb_set_evolve_speed(1.0f);
            tb_set_delay(0.5f, 0.45f, TB_DIV_DOTTED8);
            tb_set_pulse(0.35f);
            tb_set_ticks(LV[c], 0.35f, 0.4f);
            tb_set_filter(FILTER0);
            snprintf(t, sizeof t, "ticks_%d.wav", (int)(LV[c] * 100));
            wav_open(&w, dir, t);
            tb_note_on(57, 0.8f);
            run(&w, 15, &st);
            memset(&st, 0, sizeof st);
            oct_reset();
            run(&w, 30, &st);
            snprintf(t, sizeof t, "TICKS %d %%", (int)(LV[c] * 100));
            report(t, &st);
            octaves(t);
            wav_close(&w);
        }
        return 0;
    }
    if (!strcmp(only, "storm")) {                /* the RAIN and its thunder alone, measured; the cost; a storm to hear */
        static const float S[3] = {0.2f, 0.5f, 1.0f};
        int c;
        uint32_t f;
        clock_t t0;
        double base_us, full_us, floor_ss = 0;
        defaults(0);
        printf("storm: the rain alone (no thunder), 20 s at each size: what goes into the room\n");
        for (c = 0; c < 3; c++) {
            double ss = 0;
            float pk = 0;
            rain_reset();
            playing = 1;
            frozen = 0;
            kick_gate = rn_gate = 1.0f;
            evolve = 0.0f;
            rn_amt = rn_st = rn_s = S[c];
            rn_gap = 1000000000u;
            for (f = 0; f < 22050u * 20u; f++) {
                float l = 0, r = 0;
                if (f % BLK == 0)
                    rain_block();
                rain_tick(&l, &r);
                l = rn_sl;                       /* (the rain is heard only through the room) */
                r = rn_sr;
                ss += (double)l * l + (double)r * r;
                if (fabsf(l) > pk) pk = fabsf(l);
                if (fabsf(r) > pk) pk = fabsf(r);
            }
            printf("  RAIN storm %3d %%: rms %6.1f dBFS  peak %6.1f dBFS\n", (int)(S[c] * 100), db(sqrt(ss / (2.0 * f))), db(pk));
        }
        printf("storm: the rain as heard, the whole engine (the drone at level 0, then at 100 %%), 20 s at each size;\n"
               "  REVERB 25 %% and 0. Rain alone: the total less the floor (RAIN 0 %%: TICKS and PULSE)\n");
        for (c = 0; c < 12; c++) {               /* 0 % first: the floor; then REVERB 0, where the rain stays; the drone */
            float s = c % 4 ? S[c % 4 - 1] : 0.0f, pk = 0;
            double ss = 0, gr = 0;
            uint32_t k, nb = 0;
            defaults(0);
            if (c >= 4) {
                tb_macros_t m = {0.89f, 0.71f, 1.62f, 0.0f, 14.0f};
                tb_set(&m);
            }
            if (c < 8)
                tb_set_drone_level(0.0f);
            tb_set_evolve(0.0f);
            tb_set_rain(s);
            tb_note_on(57, 0.8f);
            for (k = 0; k < 8u * 44100u / 256u; k++)
                tb_render(buf, 256);
            rn_gap = 1000000000u;
            rn_s = rn_st = s;
            for (k = 0; k < 20u * 44100u / 256u; k++, nb++) {
                uint32_t i;
                rn_gap = 1000000000u;
                tb_render(buf, 256);
                for (i = 0; i < 512u; i++) {
                    ss += (double)buf[i] * buf[i];
                    if (fabsf(buf[i]) > pk) pk = fabsf(buf[i]);
                }
                gr += lim_gr;
            }
            if (c % 4 == 0)
                floor_ss = ss / (512.0 * nb);
            printf("  %s REVERB %2d %%, RAIN %3d %%: rms %6.1f dBFS  peak %6.1f dBFS  the rain %6.1f dBFS  the compressor"
                   " %+5.1f dB\n", c >= 8 ? "drone" : "     ", c >= 4 && c < 8 ? 0 : 25, (int)(s * 100),
                   db(sqrt(ss / (512.0 * nb))), db(pk), c % 4 ? db(sqrt(fmax(ss / (512.0 * nb) - floor_ss, 1e-30))) : -240.0,
                   gr / nb);
        }
        for (c = 0; c < 6; c++) {                /* thunder, near to far */
            double ss = 0;
            float pk = 0, pkc = 0;
            uint32_t n = 0;
            rain_reset();
            kick_gate = rn_gate = 1.0f;
            rn_amt = rn_st = rn_s = 0.0f;
            rx = 12345u + 777u * (uint32_t)c;
            rn_s = c < 3 ? 1.0f : 0.5f;          /* (near-ish when it pours) */
            thunder_start();
            rn_s = 0.0f;
            while (th_on && n < 22050u * 60u) {
                float l = 0, r = 0;
                if (n % BLK == 0)
                    thunder_block();
                rain_tick(&l, &r);
                ss += (double)l * l + (double)r * r;
                if (fabsf(l) > pk) pk = fabsf(l);
                if (fabsf(r) > pk) pk = fabsf(r);
                if (fabsf(rn_sl) > pkc) pkc = fabsf(rn_sl);
                n++;
            }
            printf("  thunder %d: %4.1f s, rms %6.1f dBFS, peak %6.1f dBFS, crack into the room %6.1f dBFS\n", c,
                   n / 22050.0, db(sqrt(ss / (2.0 * (n ? n : 1)))), db(pk), db(pkc));
        }
        for (c = 0; c < 2; c++) {                /* the cost: the engine with and without a full storm and TAPE */
            tb_macros_t a = {0.89f, 0.71f, 1.62f, 0.25f, 14.0f};
            defaults(0);
            tb_set(&a);
            tb_set_keys(TB_KEYS_CENTER);
            tb_set_morph(20.0f, 4.0f, 6.0f);
            tb_set_evolve(0.5f);
            tb_set_ticks(0.25f, 0.35f, 0.4f);
            tb_set_rain(c ? 1.0f : 0.0f);
            tb_set_tape(c ? 1.0f : 0.0f);
            tb_note_on(57, 0.8f);
            for (f = 0; f < 22050u * 10u; f++) { float l, r; engine_tick(&l, &r); }
            if (c) { rn_s = rn_st = 1.0f; rn_gate = 1.0f; }
            t0 = clock();
            for (f = 0; f < 22050u * 30u; f++) {
                float l, r;
                engine_tick(&l, &r);
                if (c && !th_on && (f % 22050u) == 0u) thunder_start();
            }
            if (!c) base_us = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 / f;
            else full_us = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 / f;
        }
        printf("  cost: %.3f us a sample without, %.3f with RAIN 100 %% (thunder going), TAPE 100 %%: x%.2f\n", base_us,
               full_us, full_us / base_us);
        {                                        /* a storm to hear: four minutes, the app's defaults but these */
            tb_macros_t a = {0.89f, 0.71f, 1.62f, 0.25f, 14.0f};
            uint32_t th0, sg0, k;
            defaults(0);
            tb_set(&a);
            tb_set_keys(TB_KEYS_CENTER);
            tb_set_morph(20.0f, 4.0f, 6.0f);
            tb_set_evolve(0.8f);
            tb_set_evolve_speed(1.0f);
            tb_set_delay(0.5f, 0.45f, TB_DIV_DOTTED8);
            tb_set_pulse(0.35f);
            tb_set_ticks(0.3f, 0.35f, 0.4f);
            tb_set_rain(0.75f);
            tb_set_tape(0.25f);
            tb_set_filter(FILTER0);
            wav_open(&w, dir, "storm.wav");
            tb_note_on(57, 0.8f);
            th0 = rn_thunders;
            sg0 = tk_surges;
            printf("storm: A3, RAIN 75 %%, EVOLVE 80 %%, TICKS 30 %%, TAPE 25 %%; each 20 s\n");
            for (k = 0; k < 12; k++) {
                char t[80];
                run(&w, 20, &st);
                snprintf(t, sizeof t, "%3u s: storm %3.0f %%, thunder %u, surges %u", (k + 1) * 20, rn_s * 100.0f,
                         rn_thunders - th0, tk_surges - sg0);
                report(t, &st);
            }
            wav_close(&w);
        }
        return 0;
    }
    if (!strcmp(only, "tone")) {                 /* the app's own power-on settings (app.c push_macros), A3 */
        static const char *const NAME[4] = {"speaker cut on (USB in 1.0)", "line (no cut)", "line, FILTER open",
                                            "line, open, no PULSE"};
        int c;
        printf("tone: the app's defaults, A3 held as the drone; octave bands of 15-45 s\n");
        for (c = 0; c < 4; c++) {
            tb_macros_t a = {0.89f, 0.71f, 1.62f, 0.25f, 14.0f};
            defaults(c == 0);
            tb_set(&a);
            tb_set_keys(TB_KEYS_CENTER);
            tb_set_morph(20.0f, 4.0f, 6.0f);
            tb_set_evolve(0.5f);
            tb_set_evolve_speed(1.0f);
            tb_set_delay(0.5f, 0.45f, TB_DIV_DOTTED8);
            tb_set_pulse(c == 3 ? 0.0f : 0.35f);
            tb_set_filter(c >= 2 ? 0.0f : FILTER0);
            wav_open(&w, dir, c == 0 ? "tone_speaker.wav" : c == 1 ? "tone_line.wav" : c == 2 ? "tone_open.wav" : "tone_nopulse.wav");
            tb_note_on(57, 0.8f);
            run(&w, 15, &st);
            memset(&st, 0, sizeof st);
            oct_reset();
            run(&w, 30, &st);
            report(NAME[c], &st);
            octaves(NAME[c]);
            wav_close(&w);
        }
        return 0;
    }

    if (DO("morph")) {
        int k, from;
        printf("morph: every key is the key. A3 sets the drone (A1 A2 E3 A3 E4); E4 at 30 s moves it to E (E2 E3 B3 E4\n"
               "       B4) over MORPH 20 s: E3 and E4 stay, three leave and three arrive, one at a time\n");
        defaults(0);
        tb_set_keys(TB_KEYS_CENTER);
        wav_open(&w, dir, "02_morph.wav");
        tb_note_on(57, 0.8f);
        run(&w, 30, &st); report("0-30 s (A)", &st);
        flames();
        tb_note_on(64, 0.8f);
        for (k = 0; k < 7; k++) {
            char t[40];
            run(&w, 4, &st);
            snprintf(t, sizeof t, "%d-%d s (progress %.2f)", 30 + 4 * k, 34 + 4 * k, tb_morph(&from));
            report(t, &st);
            flames();
        }
        printf("  drone note %d (want 64), from %d (want 57), voices %d (want 5)\n", tb_drone_note(), from, tb_voices());
        printf("  PRESET to LOW PAD: it morphs too\n");
        tb_drone_shape(TB_DRONE_LOWPAD);
        run(&w, 26, &st); report("58-84 s (to LOW PAD)", &st);
        flames();
        tb_drone_shape(TB_DRONE_FIFTH);
        run(&w, 10, &st);
        printf("  keys at 94, 99, 101 s (C4, D4, G4): each starts over from where it is\n");
        tb_note_on(60, 0.8f);
        run(&w, 5, &st);
        tb_note_on(62, 0.8f);
        run(&w, 2, &st);
        printf("  at 101 s: voices %d\n", tb_voices());
        tb_note_on(67, 0.8f);
        run(&w, 30, &st); report("94-131 s (C, D, G)", &st);
        flames();
        printf("  drone note %d (want 67), voices %d (want 5)\n", tb_drone_note(), tb_voices());
        tb_note_on(67, 0.8f);
        run(&w, 1, &st);
        printf("  G4 again: drone note %d (want -1)\n", tb_drone_note());
        run(&w, 14, &st); report("131-146 s (let go: FADE 6 s)", &st);
        wav_close(&w);
    }
    if (DO("evolve")) {
        int e, k;
        printf("evolve: the drone alone (no delay, no pulse), A3, 3 minutes: the 1-s windows' level and share over 1 kHz;\n"
               "        the parts at the end (A1 A2 E3 A3 E4 to start); the last at SPEED 4x\n");
        for (e = 0; e < 4; e++) {
            double lo = 1e9, hi = -1e9, blo = 1e9, bhi = -1e9, sum = 0, sum2 = 0;
            char name[32];
            defaults(0);
            tb_set_keys(TB_KEYS_CENTER);
            tb_set_delay(0.0f, 0.45f, TB_DIV_DOTTED8);
            tb_set_pulse(0.0f);
            tb_set_evolve(e < 3 ? 0.5f * (float)e : 0.5f);
            tb_set_evolve_speed(e < 3 ? 1.0f : 4.0f);
            snprintf(name, sizeof name, e < 3 ? "03_evolve_%d.wav" : "03_evolve_%d_fast.wav", e < 3 ? 50 * e : 50);
            wav_open(&w, dir, name);
            tb_note_on(57, 0.8f);
            run(&w, 20, &st);
            memset(&st, 0, sizeof st);
            for (k = 0; k < 180; k++) {
                double l, b;
                bands_reset();
                run(&w, 1, &st);
                l = db(sqrt(st.ss / st.n));
                b = 10 * log10(band_hi / band_all + 1e-30);
                memset(&st, 0, sizeof st);
                lo = l < lo ? l : lo;
                hi = l > hi ? l : hi;
                blo = b < blo ? b : blo;
                bhi = b > bhi ? b : bhi;
                sum += l;
                sum2 += l * l;
            }
            wav_close(&w);
            printf("  EVOLVE %3d %%%s: level %6.1f .. %6.1f dBFS (sd %.2f dB), over 1 kHz %6.1f .. %6.1f dB\n", e < 3 ? 50 * e : 50,
                   e < 3 ? "" : " 4x", lo, hi,
                   sqrt(sum2 / 180 - (sum / 180) * (sum / 180)), blo, bhi);
            flames();
        }
    }
    if (DO("startover")) {
        printf("startover: the drone 30 s, then EDIT: the drone, the cloud and the memory go; the room rings out\n");
        defaults(0);
        tb_set_keys(TB_KEYS_CENTER);
        wav_open(&w, dir, "04_startover.wav");
        tb_note_on(57, 0.8f);
        run(&w, 30, &st); report("0-30 s", &st);
        tb_start_over();
        run(&w, 0.1f, &st);
        printf("  after EDIT: drone note %d (want -1)\n", tb_drone_note());
        run(&w, 2.9f, &st); report("0-3 s after", &st);
        printf("  3 s after: voices %d (want 0), memory peak %.1f dBFS\n", tb_voices(), mem_peak());
        run(&w, 7, &st); report("3-10 s after (the room's tail)", &st);
        printf("  10 s after: memory peak %.1f dBFS\n", mem_peak());
        run(&w, 20, &st); report("10-30 s after", &st);
        printf("  paused: A3 20 s, PLAY (pause) 3 s, EDIT, PLAY: only what the room still holds\n");
        tb_note_on(57, 0.8f);
        run(&w, 20, &st);
        tb_play(0);
        run(&w, 3, &st); report("paused 3 s (the room rings out)", &st);
        tb_start_over();
        run(&w, 0.1f, &st);
        printf("  paused, after EDIT: voices %d (want 0), memory peak %.1f dBFS\n", tb_voices(), mem_peak());
        tb_play(1);
        run(&w, 3, &st); report("0-3 s after PLAY", &st);
        run(&w, 7, &st); report("3-10 s after PLAY", &st);
        wav_close(&w);
    }
    if (DO("drone")) {
        printf("drone: silent; A3 at 1 s sets the drone (A1 A2 E3 A3 E4), nothing else; E4 at 31 s, C5 at 41 s;\n"
               "       A3 again at 80 s lets the drone go; D4 at 95 s sets a new one\n");
        defaults(0);
        wav_open(&w, dir, "01_drone.wav");
        run(&w, 1, &st); report("0-1 s (silence)", &st);
        tb_note_on(57, 0.8f);
        run(&w, 0.1f, &st);
        printf("  after A3: drone note %d (want 57), note voices %d (want 0), voices %d (want 5)\n", tb_drone_note(),
               note_voices(), tb_voices());
        run(&w, 9.9f, &st); report("1-11 s (swelling in, the pulse)", &st);
        bands_reset();
        run(&w, 20, &st); report("11-31 s (the drone, steady)", &st); bands("11-31 s");
        tb_note_on(64, 0.8f);
        run(&w, 10, &st); report("31-41 s (+ E4)", &st);
        tb_note_on(72, 0.7f);
        run(&w, 39, &st); report("41-80 s (+ C5)", &st);
        tb_note_on(57, 0.8f);
        run(&w, 0.1f, &st);
        printf("  A3 again: drone note %d (want -1)\n", tb_drone_note());
        run(&w, 14.9f, &st); report("80-95 s (the drone letting go)", &st);
        tb_note_on(62, 0.8f);
        run(&w, 0.1f, &st);
        printf("  D4: drone note %d (want 62), note voices %d\n", tb_drone_note(), note_voices());
        run(&w, 25, &st); report("95-120 s (the new drone)", &st);
        wav_close(&w);
    }
    if (DO("oneshot")) {
        int sec, gone = -1;
        float l10 = 0, l18 = 0, l25 = 0;
        printf("oneshot: A3 (the drone), then E4 at 1 s: it swells 5 s, holds, fades over its last third (30 s +-10 %%)\n");
        defaults(0);
        tb_note_on(57, 0.8f);
        run(0, 1, &st);
        tb_note_on(64, 0.8f);
        for (sec = 1; sec < 40; sec++) {
            int i;
            run(0, 1, &st);
            for (i = 0; i < NV; i++)
                if (vo[i].on && !vo[i].drone) {
                    if (sec == 10) l10 = vo[i].level;
                    if (sec == 18) l18 = vo[i].level;
                    if (sec == 25) l25 = vo[i].level;
                }
            if (gone < 0 && note_voices() == 0)
                gone = sec;
        }
        printf("  its level 9 s in %.2f, 17 s in %.2f (held: want 1.00 both), 24 s in %.2f (fading)\n", l10, l18, l25);
        printf("  it stopped %d s after it was played (want 27..33)\n", gone);
        report("0-40 s", &st);
        printf("  HOLD: a note holds until played again, then drops over DROP (1.5 s)\n");
        defaults(0);
        tb_set_keys(TB_KEYS_HOLD);
        tb_note_on(57, 0.8f);
        tb_note_on(64, 0.8f);
        run(0, 60, &st);
        printf("  after 60 s held: %d note voice(s) (want 1)\n", note_voices());
        tb_note_on(64, 0.8f);
        run(0, 3, &st);
        printf("  3 s after playing it again: %d (want 0); the drone %d (want 57)\n", note_voices(), tb_drone_note());
        tb_drone_let_go();
        run(0, 1, &st);
        printf("  HOME: drone note %d (want -1); ", tb_drone_note());
        tb_note_on(64, 0.5f);
        run(0, 1, &st);
        printf("the next key: drone note %d (want 64), note voices %d (want 0)\n", tb_drone_note(), note_voices());
    }
    if (DO("drop")) {
        int k;
        printf("drop: a note played again while it sounds fades out over DROP (1.5 s); EDIT drops them all\n");
        defaults(0);
        tb_note_on(57, 0.8f);
        tb_note_on(64, 0.8f);
        tb_note_on(67, 0.8f);
        run(0, 10, &st);
        printf("  at 10 s: %d note voices (want 2)\n", note_voices());
        tb_note_on(64, 0.8f);
        for (k = 0; k < 4; k++) {
            run(0, 0.5f, &st);
            printf("  %.1f s after E4 again: %d note voices\n", 0.5f * (float)(k + 1), note_voices());
        }
        report("10-12 s (E4 dropping)", &st);
        tb_all_off();
        run(0, 2.0f, &st);
        printf("  2 s after EDIT: %d note voices (want 0), drone note %d (want 57)\n", note_voices(), tb_drone_note());
    }
    if (DO("pulse")) {
        float lv[3] = {0.35f, 1.0f, 0.0f};
        int k;
        printf("pulse: the drone silent (DRONE 0), delay off: the pulse alone, 90 BPM\n");
        for (k = 0; k < 3; k++) {
            uint32_t b0;
            char t[64];
            defaults(0);
            tb_set_drone_level(0.0f);
            tb_set_delay(0.0f, 0.45f, TB_DIV_DOTTED8);
            tb_set_pulse(lv[k]);
            tb_note_on(57, 0.8f);
            if (k == 0)
                wav_open(&w, dir, "02_pulse_alone.wav");
            run(k == 0 ? &w : 0, 4, &st);
            memset(&st, 0, sizeof st);
            bands_reset();
            b0 = tb_beats();
            run(k == 0 ? &w : 0, 20, &st);
            snprintf(t, sizeof t, "PULSE %.0f %%, 4-24 s", lv[k] * 100);
            printf("  %u beats in 20 s (want 30)\n", tb_beats() - b0);
            report(t, &st);
            if (k < 2)
                bands(t);
            if (k == 0)
                wav_close(&w);
        }
        printf("  paused: the pulse stops; the drone let go: it fades out with it\n");
        defaults(0);
        tb_set_drone_level(0.0f);
        tb_set_delay(0.0f, 0.45f, TB_DIV_DOTTED8);
        tb_note_on(57, 0.8f);
        run(0, 10, &st);
        memset(&st, 0, sizeof st);
        tb_play(0);
        run(0, 1, &st);
        memset(&st, 0, sizeof st);
        run(0, 5, &st); report("paused, 1-6 s after", &st);
        tb_play(1);
        run(0, 5, &st);
        tb_drone_let_go();
        run(0, 4, &st);
        memset(&st, 0, sizeof st);
        run(0, 5, &st); report("drone let go, 4-9 s after", &st);
    }
    if (DO("delay")) {
        int i;
        printf("delay: an impulse into the delay alone, 90 BPM, dotted 1/8, 50 %% wet, feedback 45 %%\n");
        defaults(0);
        for (i = 0; i < 64; i++)
            control_block();
        printf("  time %.3f s (tb_delay_ms %.0f), dry %.3f, wet %.3f\n", dl_t / FS, tb_delay_ms(), dl_dry, dl_wet);
        {
            float pk[2][8] = {{0}};
            for (i = 0; i < (int)(4 * FS); i++) {
                float l = i == 0 ? 1.0f : 0.0f, r = l;
                int slot = (int)((i + 0.25f * FS) / (0.5f * FS));
                delay_tick(&l, &r, 0.0f);
                if (slot < 8) {
                    if (fabsf(l) > pk[0][slot]) pk[0][slot] = fabsf(l);
                    if (fabsf(r) > pk[1][slot]) pk[1][slot] = fabsf(r);
                }
            }
            for (i = 0; i < 8; i++)
                printf("  %.1f s: left %6.1f dB  right %6.1f dB\n", 0.5 * i, db(pk[0][i]), db(pk[1][i]));
        }
    }
    if (DO("vault")) {
        printf("vault: impulse response of the room at RT60 20 s (4 kHz rings half of it)\n");
        rt60_test();
        {
            st_t a = {0};
            defaults(0);
            tb_note_on(57, 0.8f);
            tb_note_on(64, 0.7f);
            tb_note_on(72, 0.7f);
            run(0, 20, &a);
            dbg_dry = dbg_wet = dbg_wet_hi = 0;
            run(0, 10, &a);
            printf("  the drone and two notes: wet/dry %+.1f dB; the wet's share over 1 kHz %.1f dB\n",
                   10 * log10(dbg_wet / dbg_dry), 10 * log10(dbg_wet_hi / dbg_wet));
        }
    }
    if (DO("speaker")) {
        printf("speaker: the drone (A3) + E4, C5: headphones, then nothing in the jack (the speaker) at 20 s\n");
        defaults(0);
        tb_note_on(57, 0.8f);
        tb_note_on(64, 0.8f);
        tb_note_on(72, 0.7f);
        wav_open(&w, dir, "04_speaker.wav");
        run(&w, 10, &st);
        memset(&st, 0, sizeof st);
        bands_reset();
        run(&w, 10, &st); report("10-20 s headphones", &st); bands("10-20 s headphones");
        tb_set_speaker(1);
        run(&w, 1, &st); report("20-21 s (unplugged: the crossfade)", &st);
        bands_reset();
        run(&w, 9, &st); report("21-30 s speaker", &st); bands("21-30 s speaker");
        wav_close(&w);
    }
    if (DO("levels")) {
        /* the worst a player can do: everything up, then the speaker. The peaks want -5 / -6 dBFS at most */
        int sp;
        printf("levels: COLOR 100, REVERB 100 %%, RT60 30 s, DELAY 80 %% at feedback 90 %%, PULSE 100 %%, the filter open,\n"
               "        the drone + 12 notes at full velocity, attack 0.5 s\n");
        for (sp = 0; sp < 2; sp++) {
            int k;
            defaults(sp);
            M.strength = 1.0f; M.structure = 0.0f; M.timbre = 2.0f; M.breath = 1.0f; M.decay = 30.0f;
            tb_set(&M);
            tb_set_color(1.0f);
            tb_set_filter(0.0f);
            tb_set_delay(0.8f, 0.9f, TB_DIV_DOTTED8);
            tb_set_pulse(1.0f);
            tb_set_env(0.5f, 30.0f, 0.1f, 1.5f);
            tb_set_drone_level(1.5f);
            tb_note_on(45, 1.0f);
            for (k = 0; k < 12; k++)
                tb_note_on(48 + 3 * k, 1.0f);
            run(0, 40, &st);
            report(sp ? "speaker, 0-40 s (want peak <= -6.0)" : "headphones, 0-40 s (want peak <= -5.0)", &st);
        }
        printf("  and the defaults, the drone + 3 notes:\n");
        defaults(0);
        tb_note_on(57, 0.8f); tb_note_on(64, 0.8f); tb_note_on(69, 0.7f); tb_note_on(76, 0.7f);
        run(0, 40, &st); report("defaults, headphones 0-40 s", &st);
    }
    if (DO("filter")) {
        static const float P[] = {-1.0f, -0.8f, -0.6f, TB_FILTER_TAME, -0.2f, 0.0f, 0.2f, 0.4f, 0.6f, 0.8f, 1.0f};
        int k, j;
        printf("filter: the drone + three notes, COLOR 60 %%; each position held 6 s, the last 3 measured\n");
        printf("  %6s %10s %8s %10s %10s\n", "pos", "cutoff", "rms", "<200 Hz", ">1 kHz");
        defaults(0);
        tb_set_color(0.6f);
        tb_set_env(2.0f, 120.0f, 0.0f, 1.5f);
        tb_note_on(57, 0.8f); tb_note_on(64, 0.7f); tb_note_on(72, 0.7f); tb_note_on(79, 0.6f);
        run(0, 10, &st);
        for (k = 0; k < (int)(sizeof P / sizeof P[0]); k++) {
            float hz = tb_filter_hz(P[k]);
            tb_set_filter(P[k]);
            run(0, 3, &st);
            bands_reset();
            memset(&st, 0, sizeof st);
            run(0, 3, &st);
            printf("  %+6.2f %7.0f %s %6.1f dB %7.1f dB %7.1f dB\n", P[k], hz, P[k] < 0 ? "LP" : P[k] > 0 ? "HP" : "  ",
                   db(sqrt(st.ss / st.n)), 10 * log10(band_lo / band_all), 10 * log10(band_hi / band_all));
        }
        tb_set_filter(-1.0f);
        run(0, 3, &st);
        memset(&st, 0, sizeof st);
        for (j = 0; j <= 100; j++) {
            tb_set_filter(-1.0f + 0.02f * (float)j);
            run(0, 0.2f, &st);
        }
        report("slow sweep -1 .. +1", &st);
    }
    if (DO("clock")) {
        int k;
        float spt = 44100.0f * 60.0f / (100.0f * 24.0f), acc = 0.0f;
        uint32_t b0;
        printf("clock: MIDI clock at 100 BPM for 20 s, then it stops\n");
        defaults(0);
        tb_set_pump(1.0f, 90.0f, 1, 0.6f);
        tb_note_on(69, 0.8f);
        tb_midi(0xFA, 0, 0);
        b0 = tb_beats();
        for (k = 0; k < (int)(20 * 44100 / 256); k++) {
            acc += 256.0f;
            while (acc >= spt) {
                tb_midi(0xF8, 0, 0);
                acc -= spt;
            }
            run(0, 256.0f / 44100.0f, &st);
            if (k == (int)(2 * 44100 / 256) || k == (int)(19 * 44100 / 256))
                printf("  at %2d s: clocked %d, tempo %.2f BPM (internal 90), delay %.0f ms\n",
                       k == (int)(2 * 44100 / 256) ? 2 : 19, tb_clocked(), tb_tempo(), tb_delay_ms());
        }
        printf("  %u beats in 20 s (want 33 or 34)\n", tb_beats() - b0);
        run(0, 1, &st);
        printf("  1 s after the clock stopped: clocked %d, tempo %.1f BPM\n", tb_clocked(), tb_tempo());
        report("0-21 s", &st);
    }
    if (DO("pump")) {
        printf("pump: the drone alone (delay off, pulse off), 120 BPM, 1/8\n");
        defaults(0);
        tb_set_delay(0.0f, 0.45f, TB_DIV_DOTTED8);
        tb_set_pulse(0.0f);
        tb_note_on(69, 0.8f);
        env_on = 1;
        env_n = env_k = 0;
        run(0, 20, &st);
        tb_set_pump(1.0f, 120.0f, 1, 0.6f);
        run(0, 10, &st);
        pump_report("10-20 s pump off", 10, 20, 0.25f);
        pump_report("22-30 s pump 100 %", 22, 30, 0.25f);
        env_on = 0;
        report("0-30 s", &st);
    }
    if (DO("stress")) {
        int k;
        printf("stress: COLOR 1, the drone + 11 notes, strength 1, structure 0, timbre 2, wet 100 %%, delay, pulse\n");
        defaults(0);
        M.strength = 1.0f; M.structure = 0.0f; M.timbre = 2.0f; M.breath = 1.0f; M.decay = 30.0f;
        tb_set(&M);
        tb_set_color(1.0f);
        tb_set_keep(0.95f);
        tb_set_pulse(1.0f);
        tb_note_on(50, 1.0f);
        for (k = 0; k < 11; k++)
            tb_note_on(53 + 2 * k, 1.0f);
        wav_open(&w, dir, "05_stress.wav");
        run(&w, 30, &st); report("0-30 s", &st);
        wav_close(&w);
    }
    if (DO("long")) {
        int k;
        printf("long: 40 minutes unattended (no WAV), the drone, pulse and delay on\n");
        defaults(0);
        tb_note_on(57, 0.8f);
        for (k = 0; k < 40; k++) {
            run(0, 60, &st);
            if (k == 0 || k == 19 || k == 39) { char t[48]; snprintf(t, sizeof t, "minute %d", k + 1); report(t, &st); }
            else memset(&st, 0, sizeof st);
        }
        tb_drone_let_go();
        run(0, 120, &st); report("minutes 41-42 (let go)", &st);
        run(0, 180, &st); report("minutes 43-45", &st);
    }
    if (!strcmp(only, "cpu_idle") || !strcmp(only, "cpu_boot") || !strcmp(only, "cpu_stress")) {
        /* 10 minutes, no WAV: run under /usr/bin/time -l and divide instructions by 26.46 M frames */
        defaults(0);
        tb_note_on(57, 0.8f);
        if (!strcmp(only, "cpu_idle"))
            tb_panic();
        if (!strcmp(only, "cpu_stress")) {      /* every voice: the drone + 19 notes held, COLOR 100, pump, the speaker */
            int k;
            M.strength = 1.0f; M.structure = 0.0f; M.timbre = 2.0f; M.breath = 1.0f; M.decay = 30.0f;
            tb_set(&M);
            tb_set_color(1.0f);
            tb_set_keys(TB_KEYS_HOLD);
            tb_set_pump(1.0f, 120.0f, 2, 0.6f);
            tb_set_speaker(1);
            tb_set_pulse(1.0f);
            for (k = 0; k < 19; k++)
                tb_note_on(58 + 2 * k, 1.0f);
        }
        run(0, 600, &st);
        report(only, &st);
    }
    if (!strcmp(only, "tour")) {
        /* a listen: power on, a key, a few notes, the knobs */
        int k;
        printf("tour: about 3 minutes\n");
        defaults(0);
        wav_open(&w, dir, "00_tour.wav");
        run(&w, 1, &st);
        tb_note_on(57, 0.8f);
        run(&w, 24, &st); report("0:01 A3: the drone, the pulse", &st);
        tb_note_on(64, 0.7f);
        run(&w, 15, &st); report("0:25 + E4", &st);
        tb_note_on(71, 0.6f);
        run(&w, 15, &st); report("0:40 + B4", &st);
        tb_note_on(74, 0.6f);
        run(&w, 20, &st); report("0:55 + D5", &st);
        for (k = 0; k < 40; k++) { tb_set_filter(FILTER0 - 0.4f * (float)k / 39.0f); run(&w, 0.5f, &st); }
        report("1:15 FILTER closing", &st);
        for (k = 0; k < 20; k++) { tb_set_filter(FILTER0 - 0.4f + 0.4f * (float)k / 19.0f); run(&w, 0.5f, &st); }
        report("1:35 ...and open again", &st);
        tb_note_on(57, 0.8f);
        run(&w, 4, &st);
        tb_note_on(62, 0.8f);
        run(&w, 26, &st); report("1:45 A3 again (let go), D4: a new drone", &st);
        tb_note_on(69, 0.7f);
        tb_note_on(76, 0.6f);
        run(&w, 30, &st); report("2:15 + A4, E5", &st);
        tb_play(0);
        run(&w, 20, &st); report("2:45 paused: the room rings out", &st);
        wav_close(&w);
    }
    return 0;
}
