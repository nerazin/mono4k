/* SPDX-License-Identifier: GPL-3.0-only */
/* MONO4K: the Monomachine's own machines, bit for bit.
 *
 * GND-SIN, GND-NOIS and the three FM+ as the Monomachine's OS 1.32B computes them: ported by hand from its DSP56300
 * code (the mono-gnd-clap and mono-fm-clap cores, each proven sample for sample against that code in an emulator) and
 * held to those cores by host/m2k_mm_test.c. The arithmetic is the DSP's: 24-bit words, 56-bit accumulators,
 * truncation and saturation where it has them. A block is 16 samples, as there; the controls are the block words its
 * main CPU sends (a knob at v is v << 16); the pitch is its pitch index (2048 an octave).
 *
 * Where two products of one coefficient met in a sum they are one product of the difference here (c x - c y =
 * c (x - y), whole numbers: the same bits, half the multiplies). The 64-bit products are out of line on the FM-1, as
 * every other one (MUL_FN, m2k_core.c).
 *
 * The tables are firmware/gen/m2k_mm_tables.h (tools/gen_mm.c: from formulas, no word of the OS copied). */
#include "m2k_mm_tables.h"

#define MM_ONE 0x7fffff
#define MM_PITCH_MAX 0x5800
#define MM_ADDR 0x14a000               /* the sine table's address there: the FM+ operators' phases hold it */

typedef int64_t mm_acc;                /* a 56-bit accumulator, sign-extended; also a 24.24 long word */

static inline mm_acc mm_s56(mm_acc v) { return (mm_acc)((uint64_t)v << 8) >> 8; }
static inline mm_acc mm_shl(mm_acc v, int n) { return mm_s56((mm_acc)((uint64_t)v << n)); }
static inline mm_acc mm_w(int32_t x) { return (mm_acc)((uint64_t)(int64_t)x << 24); }
MUL_FN mm_acc mm_mpy(int32_t x, int32_t y) { return (mm_acc)((uint64_t)((int64_t)x * y) << 1); }
MUL_FN mm_acc mm_mpysu(int32_t s, uint32_t u) { return (mm_acc)((uint64_t)((int64_t)s * (int32_t)(u & 0xffffff)) << 1); }
static inline int32_t mm_hi(mm_acc a) { return (int32_t)((uint32_t)(a >> 24) << 8) >> 8; }
static inline uint32_t mm_lo(mm_acc a) { return (uint32_t)a & 0xffffff; }
static inline int32_t mm_sx(uint32_t v) { return (int32_t)(v << 8) >> 8; }
static inline mm_acc mm_long(int32_t hi, uint32_t lo) { return mm_w(hi) | (lo & 0xffffff); }
static inline mm_acc mm_raw(mm_acc a) { return mm_long(mm_hi(a), mm_lo(a)); }
static inline int32_t mm_sat(mm_acc a)
{
    const mm_acc v = a >> 24;
    return v > MM_ONE ? MM_ONE : v < -MM_ONE - 1 ? -MM_ONE - 1 : (int32_t)v;
}
static inline mm_acc mm_sat48(mm_acc a)
{
    const mm_acc top = ((mm_acc)1 << 47) - 1;
    return a > top ? top : a < -top - 1 ? -top - 1 : a;
}
/* x times a 48-bit long word, the upper 48 bits */
static inline mm_acc mm_dmul(int32_t x, mm_acc y) { return (mm_mpysu(x, mm_lo(y)) >> 24) + mm_mpy(x, mm_hi(y)); }

/* MONO4K's pitch (1/64 semitones, glided, PTCH in) and a TUNE knob (Q8) as the kernel's pitch index: the note's word
 * whole, 2048 / 12 a semitone rounded down as its main CPU sends it, then TUNE's 683 of the index over its range (+-2
 * semitones; 341.5 at 64: there a note's index is half a step under 440 Hz's) */
static inline int32_t mm_pitch(int32_t pq6, int32_t tune8)
{
    int32_t p = (pq6 < 0 ? 0 : pq6 * 8 / 3) + ((683 * tune8) >> 15);
    return p > MM_PITCH_MAX ? MM_PITCH_MAX : p;
}
/* the kernel's frequency word for a pitch index */
static mm_acc mm_freq(int32_t pitch)
{
    const int32_t x = mm_sat(mm_shl(mm_w(MM_EXP[pitch & 0x7ff]) >> 10, pitch >> 11));
    return mm_mpy(x, 0x1d22a) >> 3;
}
/* the sine between two entries at a 24-bit fraction, x 2 >> shift */
static inline int32_t mm_sine_at(int k, uint32_t fr, int shift)
{
    const int32_t a = MM_SINE[k], b = MM_SINE[(k + 1) & 0x1fff];
    return mm_sat((mm_w(a) + mm_w(a) + mm_mpysu(b - a, fr)) >> shift);
}

/* ---------------------------------------------------------------------------------------------------- GND */

typedef struct {
    mm_acc phase, step;                /* SIN: the table's place and its fraction; the last block's step */
    uint32_t noise[2];                 /* NOIS: the generator's two words */
    int32_t in[6], pink[6];            /* its pink filter's last three inputs and outputs, left then right */
    int32_t red[2];                    /* its integrators */
} mm_gnd_t;

static void mm_gnd_init(mm_gnd_t *s)
{
    m_set(s, 0, sizeof *s);
    s->noise[0] = 10;
    s->noise[1] = 1;
}

/* SIN: one sine off the table at a quarter of full scale, its step ramped across the block; it runs on, a note does
 * not restart it. ph: each sample's phase as 32 bits of a cycle (for MONO4K's own HARM and SUB), or 0 */
static void mm_sin(mm_gnd_t *s, mm_acc freq, int32_t *out, uint32_t *ph)
{
    const mm_acc step = mm_dmul(0x17c6f9, freq), ramp = mm_raw((step - s->step) >> 4);
    mm_acc a = s->step, b = s->phase;
    s->step = mm_raw(step);
    for (int i = 0; i < M2K_SUB; i++) {
        const int k = mm_hi(b) & 0x1fff;
        const uint32_t f = mm_lo(b);
        out[i] = mm_sine_at(k, f, 3);
        if (ph) ph[i] = (uint32_t)k << 19 | f >> 5;
        a += ramp;
        b += a;
        b = (mm_acc)((uint64_t)b & ~((uint64_t)0xffe000 << 24));
    }
    s->phase = mm_raw(b);
}

/* the pink filter: inputs n-3 .. n, then outputs n-3 .. n-1; its sum x 4 */
static const int32_t MM_PINK[7] = {-0x008371, 0x05e4f1, -0x0b2de8, 0x05d05a, 0x10b5c7, -0x408d71, 0x4fd6ae};

/* NOIS: two noise words a sample (left, right), each the sum of the two before it; a third-order pink filter and a
 * leaky integrator (red) on them. syn: ST RED STON. RED fades white (a quarter of full scale) to pink at 64 and on to
 * red; ST the width, STON (64 and up) the stereo */
static void mm_nois(mm_gnd_t *s, const int32_t *syn, int32_t out[2][M2K_SUB])
{
    enum { N = 2 * M2K_SUB };
    int32_t x[6 + N], y[6 + N], red[N], mix[N];
    uint32_t b = s->noise[0], q = s->noise[1];
    for (int i = 0; i < N; i += 2) {
        b = (b + q) & 0xffffff;
        q = (q + b) & 0xffffff;
        x[6 + i] = mm_sx(b);
        x[7 + i] = mm_sx(q);
    }
    s->noise[0] = q;                   /* (kept the other way round) */
    s->noise[1] = b;
    m_cpy(x, s->in, sizeof s->in);
    m_cpy(y, s->pink, sizeof s->pink);
    for (int i = 0; i < N; i++) {
        mm_acc a = 0;
        for (int t = 0; t < 4; t++) a += mm_mpy(MM_PINK[t], x[i + 2 * t]);
        for (int t = 0; t < 3; t++) a += mm_mpy(MM_PINK[4 + t], y[i + 2 * t]);
        y[6 + i] = mm_sat(mm_shl(a, 2));
    }
    m_cpy(s->in, x + N, sizeof s->in);
    m_cpy(s->pink, y + N, sizeof s->pink);
    for (int c = 0; c < 2; c++) {      /* red: its value before it adds the noise / 64 and leaks 839 / 2^23 */
        mm_acc a = mm_w(s->red[c]);
        for (int i = c; i < N; i += 2) {
            const int32_t was = red[i] = mm_sat(a);
            a += mm_mpy(0x020000, x[6 + i]) + mm_mpy(-0x347, was);
        }
        s->red[c] = mm_sat(a);
    }
    const int32_t r = syn[1];
    int32_t gw = 0, gp, gr = 0;
    const mm_acc d = mm_w(MM_ONE) - mm_w(r) - mm_w(r);
    if (d >= 0) {
        gw = mm_sat(d >> 2);
        gp = mm_sat(mm_shl(mm_w(r), 1));
    } else {
        const mm_acc e = mm_shl(mm_w(r) - mm_w(0x400000), 1);
        gr = mm_sat(e);
        gp = mm_sat(mm_w(MM_ONE) - e);
    }
    for (int i = 0; i < N; i++)        /* (a gain at 0: its product left out) */
        mix[i] = mm_sat((gw ? mm_mpy(gw, x[6 + i]) : 0) + (gp ? mm_mpy(gp, y[6 + i]) : 0) + (gr ? mm_mpy(red[i], gr) : 0));
    const int32_t g_own = mm_sat(mm_w(0x400000) + mm_mpy(syn[0], 0x400000));
    const int32_t g_oth = mm_sat(mm_w(0x400000) - mm_mpy(syn[0], 0x400000));
    for (int i = 0; i < M2K_SUB; i++) {
        const int32_t l = mix[2 * i], rr = mix[2 * i + 1];
        out[0][i] = mm_sat(mm_mpy(g_own, l) + mm_mpy(g_oth, rr));
        out[1][i] = syn[2] >= 0x400000 ? mm_sat(mm_mpy(l, g_oth) + mm_mpy(rr, g_own)) : out[0][i];
    }
}

/* ---------------------------------------------------------------------------------------------------- FM+ */

/* The three run at twice the rate, 32 samples a block, on the same parts: sine operators (interpolated, their
 * frequency ramped across the block; or not interpolated, fed back on themselves), each one's output differentiated,
 * low-passed (TONE's, or fixed) and added to by the part of its level knob above 64; the operators summed, under
 * decaying envelopes, into a modulator that bends the carrier's step; the carrier halved in rate by two stages of
 * allpass pairs. A trig restarts the envelopes only: the phases run on. */
#define MM_N (2 * M2K_SUB)
enum { MM_STAT, MM_PAR, MM_DYN };

typedef struct { mm_acc phase, inc; } mm_osc_t;     /* a ramped operator: its phase and the last block's step */
typedef struct { mm_acc phase, fb; } mm_fbo_t;      /* a feedback operator: its phase and fed-back term */
typedef struct { int32_t xe, xo, v0, v1, ya, yb, yc, yd; } mm_decim_t;
typedef struct {
    mm_osc_t op[3];                    /* STAT: 2FRQ's operator; PAR: the three; DYN: 1FRQ's */
    mm_fbo_t fbo;                      /* STAT: 1FRQ's operator; DYN: 2FRQ's */
    mm_osc_t car;                      /* the carrier */
    int32_t diff[3], lp[3], fb[3];     /* each operator's difference, low-pass and level states */
    int32_t mod;                       /* the modulator's low-pass */
    int32_t env[3];                    /* STAT: 1ENV's; PAR: the three; DYN: 2ENV's, 1VEN's and 1FEN's amounts */
    mm_decim_t dec;
} mm_fm_t;

static void mm_fm_init(mm_fm_t *f)
{
    m_set(f, 0, sizeof *f);
    for (int k = 0; k < 3; k++) f->op[k].phase = mm_w(MM_ADDR);
    f->fbo.phase = f->car.phase = mm_w(MM_ADDR);
}

static inline mm_acc mm_wrap(mm_acc p) { return mm_w((mm_hi(p) & 0x1fff) + MM_ADDR) | mm_lo(p); }

/* a block's phases, the step ramped from the last block's to inc (each taken before its step); mod, if given, added
 * to each step >> 12 (the carrier's FM) */
static void mm_phases(mm_osc_t *o, mm_acc inc, const int32_t *mod, mm_acc *ph)
{
    const mm_acc old = o->inc, delta = mm_raw((inc - old) >> 5);
    o->inc = mm_raw(inc);
    mm_acc a = old, b = o->phase;
    for (int i = 0; i < MM_N; i++) {
        a += delta;
        ph[i] = b;
        b += a;
        if (mod) b += mm_w(mod[i]) >> 12;
        b = mm_wrap(b);
    }
    o->phase = b;
}
static inline int32_t mm_lookup(mm_acc p, int shift) { return mm_sine_at(mm_hi(p) - MM_ADDR, mm_lo(p), shift); }

static void mm_osc(mm_osc_t *o, mm_acc inc, int32_t *x)
{
    mm_acc ph[MM_N];
    mm_phases(o, inc, 0, ph);
    for (int i = 0; i < MM_N; i++) x[i] = mm_lookup(ph[i], 1);
}
/* an operator fed back into its own phase (not interpolated) */
static void mm_fb_osc(mm_fbo_t *o, mm_acc inc, int32_t amount, int32_t *x)
{
    mm_acc b = o->phase, a = o->fb;
    for (int i = 0; i < MM_N; i++) {
        b = mm_wrap(b + inc + a);
        x[i] = MM_SINE[mm_hi(b) - MM_ADDR];
        b -= a;
        a = amount ? mm_mpy(x[i], amount) : 0;
    }
    o->phase = mm_raw(b);
    o->fb = mm_raw(a);
}
static void mm_diff(int32_t *state, int32_t *x)
{
    int32_t prev = *state;
    for (int i = 0; i < MM_N; i++) {
        const int32_t s = x[i];
        x[i] = mm_sat(mm_w(s) - mm_w(prev));
        prev = s;
    }
    *state = prev;
}
static void mm_lowpass(int32_t *state, int32_t c, int32_t *x)
{
    mm_acc a = mm_w(*state);
    if (c == 0x400000) {               /* (FM+DYN's fixed half: the product is a shift) */
        for (int i = 0; i < MM_N; i++) {
            const int32_t y = mm_sat(a);
            a += (mm_acc)((uint64_t)(int64_t)(x[i] - y) << 23);
            x[i] = y;
        }
    } else {
        for (int i = 0; i < MM_N; i++) {
            const int32_t y = mm_sat(a);
            a += mm_mpy(c, x[i] - y);
            x[i] = y;
        }
    }
    *state = mm_sat(a);
}
/* k (the part of a level knob above 64) adds the operator's sample before, x 16 k: louder, not fed back */
static void mm_level(int32_t *state, int32_t k, int32_t *x)
{
    int32_t prev = *state;
    if (!k) { *state = x[MM_N - 1]; return; }                              /* (a knob at 64 or under: as it is) */
    for (int i = 0; i < MM_N; i++) {
        const int32_t s = x[i];
        x[i] = mm_sat(mm_shl(mm_mpy(prev, k), 4) + mm_w(s));
        prev = s;
    }
    *state = prev;
}
/* the operators' ratios to the carrier by xFRQ, x 2^20: 1/4, 1/2 to 3 in halves, then 4 5 6 7 in each octave to 64 */
static inline int32_t mm_ratio(int32_t knob)
{
    const int k = mm_hi(mm_mpy(0x18, mm_sat(mm_w(knob) + mm_w(0x8000))));
    return k == 0 ? 0x4000 : k < 7 ? k << 15 : (4 + (k - 7) % 4) << (16 + (k - 7) / 4);
}
static inline int32_t mm_above(int32_t knob) { return knob >= 0x400000 ? knob - 0x400000 : 0; }
static inline int32_t mm_square4(int32_t v) { return mm_sat(mm_shl(mm_mpy(v, v), 2)); }
/* an envelope's fall a block from a knob above 64: 1 - 8 (knob - 64)^4 */
static inline int32_t mm_decay_env(int32_t env, int32_t knob)
{
    if (knob < 0x400000) return env;
    const int32_t e = knob - 0x400000, e2 = mm_sat(mm_mpy(e, e));
    return mm_sat(mm_mpy(mm_sat(mm_w(MM_ONE) - mm_mpy(e2, e2)), env));
}
/* FM+DYN's envelope rate: the decay table by the knob's distance from 64 */
static inline int32_t mm_dyn_rate(int32_t knob)
{
    mm_acc b = (mm_w(knob) - mm_w(0x400000)) >> 15;
    if (b < 0) b = -b;
    return MM_DECAY[mm_hi(mm_w(0x80) - b)];
}
/* two stages of allpass pairs, then the two branches' mean: 32 samples to 16 */
static void mm_decimate(mm_decim_t *d, const int32_t *c, int32_t *out)
{
    int32_t v[MM_N + 2];
    v[0] = d->v0; v[1] = d->v1;
    int32_t ya = d->ya, xe = d->xe, xo = d->xo;
    mm_acc yb = mm_w(d->yb);
    for (int k = 0; k < M2K_SUB; k++) {
        const int32_t ybs = mm_sat(yb);
        ya = mm_sat(mm_w(xe) + mm_mpy(0x2bc9ca, c[2 * k] - ya));
        yb = mm_w(xo) + mm_mpy(0x0cfce3, c[2 * k + 1] - ybs);
        xe = c[2 * k]; xo = c[2 * k + 1];
        v[2 + 2 * k] = ya; v[3 + 2 * k] = mm_sat(yb);
    }
    d->ya = ya; d->yb = mm_sat(yb); d->xe = xe; d->xo = xo;
    int32_t yc = d->yc;
    mm_acc yd = mm_w(d->yd);
    for (int k = 0; k < M2K_SUB; k++) {
        const int32_t yds = mm_sat(yd);
        yc = mm_sat(mm_w(v[2 * k]) + mm_mpy(0x6f0f12, v[2 + 2 * k] - yc));
        yd = mm_w(v[1 + 2 * k]) + mm_mpy(0x4e63df, v[3 + 2 * k] - yds);
        out[k] = (yc + mm_sat(yd)) >> 2;                                    /* (each x 1/2, their sum halved) */
    }
    d->yc = yc; d->yd = mm_sat(yd); d->v0 = v[MM_N]; d->v1 = v[MM_N + 1];
}

/* a trig: the envelopes start again */
static void mm_fm_trig(mm_fm_t *f, int machine, const int32_t *syn)
{
    if (machine != MM_DYN) { f->env[0] = f->env[1] = f->env[2] = MM_ONE; return; }
    f->env[0] = MM_ONE;
    const mm_acc a = mm_w(syn[3]) - mm_w(0x400000);     /* 1VEN, scaled by 1VOL under 64 */
    const int32_t x = mm_sat(mm_mpy(mm_sat(a), syn[2]));
    f->env[1] = mm_sat(mm_shl(a < 0 ? mm_w(x) : a, 2));
    mm_acc b = mm_w(syn[1]) - mm_w(0x400000);           /* 1FEN: its square with its sign, halved under 64 */
    if (b < 0) b >>= 1;
    const int32_t s = mm_sat(b);
    f->env[2] = mm_sat(mm_mpy(mm_sat(b < 0 ? -b : b), s));
}

/* 1FRQ 1FIN 1ENV 1FB 2FRQ 2VOL TONE */
static void mm_stat(mm_fm_t *f, const int32_t *syn, mm_acc base, int32_t *mod)
{
    int32_t o2[MM_N], o1[MM_N];
    const int32_t tone = MM_TONE[(syn[6] >> 16) & 127];
    mm_osc(&f->op[0], mm_shl(mm_dmul(mm_ratio(syn[4]), base), 3), o2);
    mm_diff(&f->diff[0], o2);
    mm_lowpass(&f->lp[0], tone, o2);
    mm_level(&f->fb[0], mm_above(syn[5]), o2);
    const int32_t fine = mm_sat(((mm_w(syn[1]) - mm_w(0x400000)) >> 2) + mm_w(0x400000));
    const int32_t ratio = mm_sat(mm_shl(mm_mpy(fine, mm_ratio(syn[0])), 1));
    mm_fb_osc(&f->fbo, mm_raw(mm_shl(mm_dmul(ratio, base), 3)), mm_sat(mm_w(syn[3]) >> 11), o1);
    mm_diff(&f->diff[1], o1);
    mm_lowpass(&f->lp[1], tone, o1);
    const int32_t g2 = mm_square4(syn[5]);
    f->env[0] = mm_decay_env(f->env[0], syn[2]);
    const int32_t g1 = mm_sat(mm_mpy(mm_square4(syn[2]), f->env[0]));
    for (int i = 0; i < MM_N; i++) mod[i] = mm_sat(mm_mpy(g2, o2[i]) + mm_mpy(g1, o1[i]));
    mm_lowpass(&f->mod, tone, mod);
}
/* 1FRQ 1ENV 2FRQ 2ENV 3FRQ 3ENV TONE */
static void mm_par(mm_fm_t *f, const int32_t *syn, mm_acc base, int32_t *mod)
{
    int32_t o[3][MM_N], g[3];
    const int32_t tone = MM_TONE[(syn[6] >> 16) & 127];
    for (int k = 0; k < 3; k++) {
        mm_osc(&f->op[k], mm_shl(mm_dmul(mm_ratio(syn[2 * k]), base), 3), o[k]);
        mm_diff(&f->diff[k], o[k]);
        mm_lowpass(&f->lp[k], tone, o[k]);
        mm_level(&f->fb[k], mm_above(syn[2 * k + 1]), o[k]);
    }
    for (int k = 0; k < 3; k++) {
        f->env[k] = mm_decay_env(f->env[k], syn[2 * k + 1]);
        g[k] = mm_sat(mm_mpy(mm_square4(syn[2 * k + 1]), f->env[k]));
    }
    for (int i = 0; i < MM_N; i++)
        mod[i] = mm_sat(mm_w(mm_sat(mm_mpy(g[0], o[0][i]) + mm_mpy(g[1], o[1][i]))) + mm_mpy(o[2][i], g[2]));
    mm_lowpass(&f->mod, tone, mod);
}
/* 1FRQ 1FEN 1VOL 1VEN 2FRQ 2ENV 2FB */
static void mm_dyn(mm_fm_t *f, const int32_t *syn, mm_acc base, int32_t *mod)
{
    int32_t o1[MM_N], o2[MM_N];
    const mm_acc pe = mm_mpy(-mm_dyn_rate(syn[1]), f->env[2]);          /* the first's pitch envelope */
    f->env[2] = mm_sat(pe);
    const int32_t r1 = syn[0] > 0x7effff ? MM_ONE : syn[0];
    mm_osc(&f->op[0], mm_shl(mm_dmul(r1, mm_raw(base + (pe >> 12))), 1), o1);
    mm_diff(&f->diff[0], o1);
    mm_lowpass(&f->lp[0], 0x400000, o1);
    const mm_acc ve = mm_mpy(-mm_dyn_rate(syn[3]), f->env[1]);          /* its level envelope, about 1VOL */
    f->env[1] = mm_sat(ve);
    const mm_acc above = mm_w(syn[2]) + ve - mm_w(0x400000);
    mm_level(&f->fb[0], above >= 0 ? mm_sat(above) : 0, o1);
    const int32_t q = syn[4] > 0x7effff ? MM_ONE : syn[4];
    mm_fb_osc(&f->fbo, mm_raw(mm_shl(mm_dmul(mm_sat(mm_mpy(q, q)), base), 2)), mm_sat(mm_w(syn[6]) >> 11), o2);
    mm_diff(&f->diff[1], o2);
    mm_lowpass(&f->lp[1], 0x400000, o2);
    const int32_t g1 = mm_sat(mm_shl(mm_mpy(syn[2], syn[2]) + mm_w(f->env[1]), 2));
    f->env[0] = mm_decay_env(f->env[0], syn[5]);
    const int32_t g2 = mm_sat(mm_mpy(mm_square4(syn[5]), f->env[0]));
    for (int i = 0; i < MM_N; i++) mod[i] = mm_sat(mm_mpy(g1, o1[i]) + mm_mpy(g2, o2[i]));
    mm_lowpass(&f->mod, 0x400000, mod);
}

/* a block of an FM+ machine. syn: its first seven SYN words; pitch: the pitch index; trig: a note's trig comes with it */
static void mm_fm_block(mm_fm_t *f, int machine, const int32_t *syn, int32_t pitch, int trig, int32_t *out)
{
    if (trig) mm_fm_trig(f, machine, syn);
    const mm_acc base = mm_sat48(mm_dmul(0x0be37c, mm_freq(pitch)));
    int32_t mod[MM_N], car[MM_N];
    mm_acc ph[MM_N];
    if (machine == MM_STAT) mm_stat(f, syn, base, mod);
    else if (machine == MM_PAR) mm_par(f, syn, base, mod);
    else mm_dyn(f, syn, base, mod);
    mm_phases(&f->car, base, mod, ph);
    for (int i = 0; i < MM_N; i++) car[i] = mm_lookup(ph[i], 3);
    mm_decimate(&f->dec, car, out);
}

/* -------------------------------------------------------------------------------------------------- SWAVE */

/* SAW, PULS and ENS on the kernel's oscillator: each edge of a wave is a band-limited impulse (off a table of 32
 * phases), written into a ring of 64 samples; a leaky integrator turns the impulses into the wave, a DC blocker
 * follows. No trig restarts them (PULS's PW sweep alone, with PWRS).
 *  - SAW: five saws: the main one (every other impulse raised by SUBX: a saw an octave down), two detuned up and
 *    down by UNIW at UNIL, two by half as much at UNIL x UNIX; and two sines an octave and two down, SUB1 and SUB2.
 *  - PULS: three pulses, the width PW swept by PWAD; two of them detuned by UNIW at UNIL; and the two sines.
 *  - ENS: four oscillators an octave down, three at the intervals PCH2..4 (silent at unison), from saw to pulse by
 *    WAVE and PW; and its chorus (mm_chorus). */
enum { MM_SAW, MM_PULS, MM_ENS };

/* The oscillators' band-limited impulse: half of a windowed sinc at 32 points a sample, peak 0.5. The one table here
 * copied from the Monomachine's OS (its kernel's Y:$131..$333: no formula gives it), with the owner's OK for MONO4K
 * (2026-12-19), as mono-swave-clap and mono-ringmod-clap carry it. Index -1 is MM_IMPULSE[0]. */
static const int32_t MM_IMPULSE[515] = {
    0x000000, 0x000000, 0x000000, 0x000001, 0x000002, 0x000005, 0x000008, 0x00000b,
    0x000010, 0x000016, 0x00001c, 0x000024, 0x00002c, 0x000034, 0x00003d, 0x000047,
    0x000050, 0x000059, 0x000062, 0x00006a, 0x000072, 0x000078, 0x00007c, 0x00007f,
    0x000080, 0x00007f, 0x00007a, 0x000073, 0x000069, 0x00005c, 0x00004a, 0x000035,
    0x00001d, 0x000000, -0x000021, -0x000046, -0x00006e, -0x00009b, -0x0000cb, -0x0000ff,
    -0x000136, -0x000170, -0x0001ad, -0x0001ec, -0x00022c, -0x00026d, -0x0002af, -0x0002f1,
    -0x000332, -0x000371, -0x0003ae, -0x0003e7, -0x00041d, -0x00044e, -0x000479, -0x00049e,
    -0x0004bc, -0x0004d1, -0x0004dd, -0x0004e0, -0x0004d8, -0x0004c6, -0x0004a7, -0x00047d,
    -0x000445, -0x000401, -0x0003af, -0x000350, -0x0002e4, -0x00026a, -0x0001e2, -0x00014e,
    -0x0000ad, 0x000000, 0x0000b8, 0x00017b, 0x000248, 0x00031d, 0x0003f9, 0x0004db,
    0x0005c1, 0x0006aa, 0x000795, 0x00087f, 0x000966, 0x000a49, 0x000b26, 0x000bfa,
    0x000cc3, 0x000d80, 0x000e2d, 0x000eca, 0x000f54, 0x000fc9, 0x001026, 0x00106b,
    0x001095, 0x0010a3, 0x001092, 0x001063, 0x001013, 0x000fa2, 0x000f0e, 0x000e58,
    0x000d7e, 0x000c82, 0x000b63, 0x000a21, 0x0008bd, 0x000739, 0x000595, 0x0003d4,
    0x0001f7, 0x000000, -0x00020e, -0x000430, -0x000664, -0x0008a6, -0x000af3, -0x000d46,
    -0x000f9d, -0x0011f2, -0x001441, -0x001687, -0x0018be, -0x001ae2, -0x001cee, -0x001edd,
    -0x0020ac, -0x002255, -0x0023d3, -0x002523, -0x00263f, -0x002725, -0x0027d0, -0x00283c,
    -0x002867, -0x00284d, -0x0027ed, -0x002743, -0x00264e, -0x00250e, -0x002381, -0x0021a7,
    -0x001f80, -0x001d0e, -0x001a51, -0x00174d, -0x001402, -0x001076, -0x000cab, -0x0008a5,
    -0x00046b, 0x000000, 0x000494, 0x00094c, 0x000e21, 0x00130a, 0x001801, 0x001cfc,
    0x0021f4, 0x0026e0, 0x002bb7, 0x00306f, 0x0034ff, 0x00395f, 0x003d84, 0x004166,
    0x0044fb, 0x00483b, 0x004b1d, 0x004d98, 0x004fa7, 0x005140, 0x00525d, 0x0052f8,
    0x00530c, 0x005295, 0x00518d, 0x004ff3, 0x004dc4, 0x004b00, 0x0047a5, 0x0043b5,
    0x003f32, 0x003a1f, 0x00347f, 0x002e58, 0x0027b1, 0x002090, 0x0018fd, 0x001103,
    0x0008aa, 0x000000, -0x0008f1, -0x00121a, -0x001b6f, -0x0024e1, -0x002e60, -0x0037dd,
    -0x004147, -0x004a8f, -0x0053a3, -0x005c71, -0x0064eb, -0x006cfd, -0x007498, -0x007baa,
    -0x008225, -0x0087f8, -0x008d14, -0x00916c, -0x0094f3, -0x00979b, -0x00995b, -0x009a28,
    -0x0099fa, -0x0098ca, -0x009693, -0x009350, -0x008f00, -0x0089a2, -0x008337, -0x007bc2,
    -0x007349, -0x0069d1, -0x005f65, -0x00540f, -0x0047da, -0x003ad5, -0x002d11, -0x001e9f,
    -0x000f92, 0x000000, 0x001001, 0x00205a, 0x0030f1, 0x0041ad, 0x005272, 0x006324,
    0x0073a8, 0x0083df, 0x0093ad, 0x00a2f5, 0x00b199, 0x00bf7d, 0x00cc85, 0x00d893,
    0x00e38f, 0x00ed5d, 0x00f5e7, 0x00fd14, 0x0102d0, 0x010707, 0x0109a8, 0x010aa5,
    0x0109f0, 0x01077f, 0x01034b, 0x00fd50, 0x00f58a, 0x00ebfc, 0x00e0a9, 0x00d399,
    0x00c4d6, 0x00b46c, 0x00a26e, 0x008eee, 0x007a03, 0x0063c6, 0x004c53, 0x0033cb,
    0x001a4e, 0x000000, -0x001af8, -0x003671, -0x005242, -0x006e3e, -0x008a39, -0x00a604,
    -0x00c16f, -0x00dc4b, -0x00f668, -0x010f96, -0x0127a5, -0x013e68, -0x0153af, -0x01674e,
    -0x01791c, -0x0188ee, -0x01969e, -0x01a209, -0x01ab0e, -0x01b18e, -0x01b570, -0x01b69c,
    -0x01b501, -0x01b08f, -0x01a93d, -0x019f05, -0x0191e5, -0x0181e3, -0x016f06, -0x01595c,
    -0x0140f8, -0x0125f1, -0x010863, -0x00e871, -0x00c640, -0x00a1fa, -0x007bce, -0x0053f1,
    -0x002a98, 0x000000, 0x002b9a, 0x0057f3, 0x0084c9, 0x00b1d3, 0x00dec9, 0x010b62,
    0x013751, 0x01624b, 0x018c04, 0x01b42f, 0x01da82, 0x01feb2, 0x022079, 0x023f8f,
    0x025bb4, 0x0274a6, 0x028a2a, 0x029c08, 0x02aa0e, 0x02b40e, 0x02b9e0, 0x02bb62,
    0x02b877, 0x02b10a, 0x02a50e, 0x029479, 0x027f4d, 0x026591, 0x024754, 0x0224ad,
    0x01fdba, 0x01d2a1, 0x01a390, 0x0170be, 0x013a65, 0x0100ca, 0x00c438, 0x008500,
    0x004379, 0x000000, -0x004508, -0x008b39, -0x00d227, -0x011963, -0x01607b, -0x01a6fb,
    -0x01ec6d, -0x023059, -0x027248, -0x02b1c4, -0x02ee56, -0x03278c, -0x035cf4, -0x038e22,
    -0x03baab, -0x03e22e, -0x04044a, -0x0420a9, -0x0436fb, -0x0446f7, -0x04505d, -0x0452f6,
    -0x044e96, -0x044319, -0x043067, -0x041672, -0x03f539, -0x03ccc5, -0x039d2b, -0x03668d,
    -0x032918, -0x02e505, -0x029a99, -0x024a25, -0x01f406, -0x0198a4, -0x013870, -0x00d3e8,
    -0x006b93, 0x000000, 0x006e38, 0x00de73, 0x01500b, 0x01c252, 0x023495, 0x02a61d,
    0x03162d, 0x03840a, 0x03eef6, 0x045631, 0x04b900, 0x0516a6, 0x056e6d, 0x05bfa2,
    0x060997, 0x064ba6, 0x068532, 0x06b5a6, 0x06dc76, 0x06f925, 0x070b40, 0x071262,
    0x070e34, 0x06fe6f, 0x06e2db, 0x06bb52, 0x0687bf, 0x06481d, 0x05fc7d, 0x05a4ff,
    0x0541da, 0x04d354, 0x0459c9, 0x03d5a8, 0x034773, 0x02afbd, 0x020f2f, 0x016681,
    0x00b67e, 0x000000, -0x00bc0c, -0x017cad, -0x0240d9, -0x03077c, -0x03cf73, -0x049793,
    -0x055ea7, -0x062371, -0x06e4ae, -0x07a115, -0x08575b, -0x090632, -0x09ac4e, -0x0a4861,
    -0x0ad925, -0x0b5d57, -0x0bd3ba, -0x0c3b1c, -0x0c9252, -0x0cd841, -0x0d0bd9, -0x0d2c1a,
    -0x0d3816, -0x0d2eee, -0x0d0fdb, -0x0cda28, -0x0c8d38, -0x0c2885, -0x0baba2, -0x0b163a,
    -0x0a6814, -0x09a112, -0x08c130, -0x07c889, -0x06b752, -0x058ddd, -0x044c9a, -0x02f415,
    -0x0184f5, 0x000000, 0x0199eb, 0x0347d2, 0x05089e, 0x06db24, 0x08be1b, 0x0ab027,
    0x0cafd5, 0x0ebb9e, 0x10d1e9, 0x12f109, 0x151746, 0x1742d7, 0x1971e9, 0x1ba29e,
    0x1dd312, 0x20015a, 0x222b89, 0x244fae, 0x266bdc, 0x287e26, 0x2a84a8, 0x2c7d81,
    0x2e66dc, 0x303eef, 0x3203ff, 0x33b45d, 0x354e71, 0x36d0b1, 0x3839ac, 0x398807,
    0x3aba7f, 0x3bcfec, 0x3cc740, 0x3d9f8a, 0x3e57f9, 0x3eefd7, 0x3f6691, 0x3fbbb3,
    0x3feee9, 0x400000, 0x3feee9
};

typedef struct {
    int32_t ring[64];                  /* impulses still to be integrated */
    int32_t slot;                      /* the ring's 16-sample slot in play: 0, 16, 32 or 48 */
    mm_acc edge[5];                    /* each oscillator's time to its next edge */
    int32_t list[4];                   /* PULS, ENS: which interval comes next, high or low */
    int32_t amp[4];                    /* which impulse height comes next (SAW: one for all) */
    mm_acc freq[5];                    /* SAW, ENS: each oscillator's frequency, the last block */
    int32_t integ, leak;               /* the integrator, and its leak (SAW, ENS: the last block's) */
    int32_t dc, dc_in, dc_index;       /* the DC blocker; SAW, PULS: the last block's place in MM_DC */
    mm_acc sub_inc[2], sub_phase[2];   /* SAW, PULS: the sines' steps and phases */
    int32_t pw_sweep;                  /* PULS: PWAD's sweep */
    int32_t count, gate, level;        /* ENS's chorus: blocks since the start (to 64), the wet's gate, CHRL smoothed */
    int32_t lfo[2], wp;                /* its two LFOs, and its line's write place */
} mm_sw_t;

static void mm_sw_init(mm_sw_t *s, int machine)
{
    m_set(s, 0, sizeof *s);
    s->slot = 0x30;
    if (machine == MM_ENS) { s->lfo[0] = -MM_ONE - 1; return; }
    s->sub_phase[0] = s->sub_phase[1] = mm_w(MM_ADDR);
}

/* RND: convergent rounding at the high word; CLB: 9 less the equal leading bits (0 for 0); NORMF by it; 24 DIV steps */
static inline mm_acc mm_rnd(mm_acc a)
{
    const uint32_t lo = mm_lo(a);
    mm_acc r = a - lo;
    if (lo > 0x800000 || (lo == 0x800000 && (mm_hi(a) & 1))) r += mm_w(1);
    return r;
}
static int mm_clb(mm_acc a)
{
    if (!a) return 0;
    const uint64_t u = (uint64_t)a << 8, s = u >> 63;
    int n = 0;
    while (n < 56 && ((u >> (63 - n)) & 1) == s) n++;
    return 9 - n;
}
static inline mm_acc mm_normf(mm_acc a, int s) { return s >= 0 ? a >> (s > 63 ? 63 : s) : mm_shl(a, -s); }
static int32_t mm_div(mm_acc a, int32_t s)
{
    uint64_t d = (uint64_t)a & 0xffffffffffffffULL;
    const uint64_t sv = (uint64_t)mm_w(s);
    unsigned carry = 0;
    for (int i = 0; i < 24; i++) {
        const int add = (int)((d >> 55) & 1) != ((s >> 23) & 1);
        d = ((d << 1) | carry) & 0xffffffffffffffULL;
        d = ((add ? d + sv : d - sv) & 0xffffffff000000ULL) | (d & 0xffffff);
        carry = !((d >> 55) & 1);
    }
    return (int32_t)(d & 0xffffff);
}

/* the edges in this block, from b (the time to the next), every step[pos] samples, pos alternating */
typedef struct { int n; int32_t time[64]; mm_acc phase[64]; } mm_edges_t;

static mm_acc mm_edges(mm_acc b, const mm_acc *step, int32_t *pos, mm_edges_t *e)
{
    e->n = 0;
    while (b <= mm_w(16) && e->n < 64) {
        e->time[e->n] = mm_hi(b);
        e->phase[e->n++] = (mm_acc)((uint64_t)mm_lo(b) << 5);              /* (16 x its fraction, doubled) */
        b += step[*pos];
        *pos ^= 1;
    }
    return mm_raw(b - mm_w(16));
}
/* a band-limited impulse for each edge, of heights h2[pos] alternating, into the ring */
static void mm_impulses(int32_t *ring, int32_t slot, const mm_edges_t *e, const int32_t *h2, int32_t *pos)
{
    for (int n = 0; n < e->n; n++) {
        const int32_t h = h2[*pos];
        *pos ^= 1;
        const int ph = mm_hi(e->phase[n]);
        const mm_acc hb = mm_mpysu(h, mm_lo(e->phase[n])) >> 1;
        const int32_t wf = mm_sat(hb), wn = mm_sat(-hb + mm_w(h));
        int r0 = (slot + e->time[n] - 1) & 63, r2 = (slot + e->time[n] + 16) & 63;
        int i4 = 33 - ph, i5 = 481 + ph;
        mm_acc a = mm_w(ring[r2]), b = mm_w(ring[r0]);
        for (int k = 0; k < M2K_SUB; k++) {
            a += mm_mpy(MM_IMPULSE[i5], wf) + mm_mpy(MM_IMPULSE[i5 - 1], wn);
            i5 -= 32;
            ring[r0] = mm_sat(b);
            r0 = (r0 + 1) & 63;
            b = mm_w(ring[r0]) + mm_mpy(MM_IMPULSE[i4], wf) + mm_mpy(MM_IMPULSE[i4 + 1], wn);
            i4 += 32;
            ring[r2] = mm_sat(a);
            r2 = (r2 + 1) & 63;
            a = mm_w(ring[r2]);
        }
        ring[r0] = mm_sat(b);
    }
}
/* the ring moves on a slot; the slot just read is cleared */
static void mm_next_slot(int32_t *ring, int32_t *slot)
{
    m_set(&ring[*slot], 0, M2K_SUB * sizeof ring[0]);
    *slot = (*slot + M2K_SUB) & 63;
}
/* an edge's time when the frequency changes: by the old frequency x the new period */
static mm_acc mm_rescale(int32_t old_hi, mm_acc period, mm_acc edge)
{
    mm_acc a = mm_dmul(old_hi, period);
    const int t = mm_clb(a);
    a = mm_dmul(mm_sat(mm_normf(a, t)), edge);
    return mm_raw(mm_sat48(mm_normf(a, -t - 24)));
}
static void mm_integrate(mm_sw_t *s, int32_t gain, int32_t leak, int32_t *x)
{
    mm_acc a = mm_w(s->integ);
    for (int i = 0; i < M2K_SUB; i++) {
        x[i] = mm_sat(a);
        a += mm_mpy(gain, s->ring[s->slot + i]) - mm_mpy(leak, x[i]);
    }
    s->integ = mm_sat(a);
}
/* the leak by pitch, between MM_LEAK's entries at pitch / 96 - offset */
static int32_t mm_leak_of(int32_t pitch, int offset)
{
    mm_acc ix = mm_mpy(pitch, 0x15555) - mm_w(offset);
    if (ix < 0) ix = 0;
    const int k = mm_hi(ix);
    return mm_sat((mm_mpysu(MM_LEAK[k + 1] - MM_LEAK[k], mm_lo(ix)) >> 1) + mm_w(MM_LEAK[k]));
}
static int mm_dc_index(int32_t pitch, int32_t scale)
{
    const mm_acc ix = mm_mpy(pitch, scale) + mm_w(-128);
    return ix < 0 ? 0 : ix > mm_w(0x63f) ? 0x63f : mm_hi(ix);
}
/* the DC blocker at coefficient kd, then x 2^shift */
static void mm_dc_block(mm_sw_t *s, int32_t kd, int shift, int32_t *x)
{
    const int32_t g = mm_sat((mm_w(MM_ONE) - mm_w(kd) + mm_w(MM_ONE)) >> 1);
    mm_acc a = mm_w(s->dc);
    int32_t xp = s->dc_in;
    for (int i = 0; i < M2K_SUB; i++) {
        const int32_t prev = mm_sat(a), in = x[i];
        x[i] = mm_sat(mm_shl(a, shift));
        a += mm_mpy(in - xp, g) - mm_mpy(kd, prev);
        xp = in;
    }
    s->dc = mm_sat(a);
    s->dc_in = xp;
}
/* SAW and PULS: the two sines (one and two octaves down) added at their levels. The second of each pair of samples
 * takes the table's next entry, not the value between, as the original */
static void mm_subs(mm_sw_t *s, mm_acc freq, const int32_t *level, int32_t *x)
{
    mm_acc inc = mm_sat48(mm_dmul(0x17c6f9, freq));
    for (int k = 0; k < 2; k++) {
        inc >>= 1;
        const mm_acc old = s->sub_inc[k], delta = mm_raw((inc - old) >> 4);
        s->sub_inc[k] = mm_raw(inc);
        mm_acc a = old, b = s->sub_phase[k], ph[M2K_SUB];
        for (int i = 0; i < M2K_SUB; i++) {
            a += delta;
            ph[i] = b;
            b += a;
            b = mm_wrap(b);
        }
        s->sub_phase[k] = mm_raw(b);
        if (!level[k]) continue;                                           /* (silent: its products left out) */
        for (int i = 0; i < M2K_SUB; i += 2) {
            x[i] = mm_sat(mm_w(x[i]) + mm_mpy(level[k], mm_lookup(ph[i], 1)));
            const int j = mm_hi(ph[i + 1]) - MM_ADDR;
            x[i + 1] = mm_sat(mm_w(x[i + 1]) + mm_mpy(MM_SINE[(j + 1) & 0x1fff], level[k]));
        }
    }
}

/* UNIL UNIW UNIX - SUBX SUB1 SUB2 */
static void mm_saw(mm_sw_t *s, const int32_t *syn, int32_t pitch, mm_acc freq, int32_t *x)
{
    const int32_t p = pitch > 0x6000 ? 0x6000 : pitch;
    const int oct = p >> 11, idx = p & 0x7ff;
    mm_acc period[5], f[5], old[5];
    period[0] = mm_sat48(mm_mpy(0x17a6, mm_sat(mm_w(MM_EXP[0x7ff - idx]) >> oct)));
    f[0] = mm_sat48(mm_mpy(mm_sat(mm_shl(mm_w(MM_EXP[idx]) >> 12, oct)), 0x56982b));
    const int i1 = mm_sat(mm_rnd(mm_mpy(syn[1], 0x80))), i2 = mm_sat(mm_rnd(mm_mpy(syn[1], 0x40)));
    const int at[4] = {i1, i1, i2, i2};
    for (int k = 1; k < 5; k++) {
        f[k] = mm_sat48(mm_shl(mm_dmul(MM_DETUNE[(k & 1 ? 1 : 3) * 129 + at[k - 1]], f[0]), 1));
        period[k] = mm_sat48(mm_shl(mm_dmul(MM_DETUNE[(k & 1 ? 0 : 2) * 129 + at[k - 1]], period[0]), 1));
    }
    for (int k = 0; k < 5; k++) { old[k] = s->freq[k]; s->freq[k] = f[k]; }
    if (mm_hi(f[0]) != mm_hi(old[0]))
        for (int k = 0; k < 5; k++) s->edge[k] = mm_rescale(mm_hi(old[k]), period[k], s->edge[k]);
    /* heights: the main saw's alternate (SUBX), the outer pair at UNIL, the inner at UNIL x UNIX */
    const int32_t main2[2] = {mm_sat(mm_w(0x1d41d) + mm_mpy(syn[4], 0x0ebe67)), 0x1d41d};
    const int32_t unil = mm_sat(mm_mpy(syn[0], 0x1d41d)), inner = mm_sat(mm_mpy(syn[2], unil));   /* (not "unix": some compilers define it) */
    for (int k = 0; k < 5; k++) {
        mm_edges_t e;
        int32_t pos = 0;
        const mm_acc step[2] = {period[k], period[k]};
        s->edge[k] = mm_edges(s->edge[k], step, &pos, &e);
        if (k == 0) {
            mm_next_slot(s->ring, &s->slot);
            mm_impulses(s->ring, s->slot, &e, main2, &s->amp[0]);
        } else {
            const int32_t h = k < 3 ? unil : inner, h2[2] = {h, h};
            if (h) mm_impulses(s->ring, s->slot, &e, h2, &pos);                           /* (at height 0 they add nothing) */
        }
    }
    const int32_t leak = s->leak;
    s->leak = mm_leak_of(p, 20);
    mm_integrate(s, 0x7eb852, leak, x);
    const int32_t kd = MM_DC[s->dc_index];
    s->dc_index = mm_dc_index(p, 0xb3333);
    mm_dc_block(s, kd, 3, x);
    const int32_t level[2] = {mm_sat(mm_mpy(syn[5], 0x80000)), mm_sat(mm_mpy(syn[6], 0x80000))};
    mm_subs(s, freq, level, x);
}

/* a period, 2822400 / frequency, normalised into and out of a 24-bit division */
static mm_acc mm_period(mm_acc freq)
{
    const mm_acc fz = freq >= mm_w(0x4074) ? mm_w(0x4074) : freq;
    const int t = mm_clb(fz);
    const int32_t quot = mm_div(mm_w(0x2b1100), mm_sat(mm_normf(fz, t)));
    return mm_sat48(mm_normf(mm_w(quot), t + 0x1d));
}
/* a pulse's high and low times from its period and duty */
static void mm_split(int32_t duty, mm_acc period, mm_acc *out)
{
    out[0] = mm_dmul(duty, period);
    out[1] = period - out[0];
}
/* UNIL UNIW SUB1 SUB2 PW PWAD PWRS */
static void mm_puls(mm_sw_t *s, const int32_t *syn, int32_t pitch, mm_acc freq, int32_t *x)
{
    const mm_acc period = mm_period(freq);
    /* the width: PW and PWAD's sweep, folded */
    s->pw_sweep = (int32_t)((uint32_t)(s->pw_sweep + (syn[5] >> 9)) << 8) >> 8;
    mm_acc b = (mm_w(syn[4]) + mm_w(s->pw_sweep)) >> 1;
    if (b >= mm_w(0x400000)) b -= mm_w(0x800000);
    b = mm_shl(b, 1);
    if (b < 0) b = -b;
    const int32_t duty = mm_sat(mm_w(0x147ae) + mm_mpy(mm_sat(b), 0x7d70a4));
    /* three periods: as it is, and UNIW / 64 longer and shorter */
    mm_acc hl[3][2];
    mm_split(duty, period, hl[0]);
    mm_acc d = ((mm_acc)(-mm_mpysu(syn[1], mm_lo(period))) >> 24) - mm_mpy(syn[1], mm_hi(period));
    d = (d >> 6) + period;
    if (d < 0) d = 0;
    const mm_acc u = (mm_dmul(syn[1], period) >> 6) + period;
    mm_split(duty, mm_raw(u), hl[1]);
    mm_split(duty, mm_sat48(d), hl[2]);
    const int32_t g = mm_sat(mm_mpy(0x70a3d, syn[0])), gn = mm_sat(-mm_mpy(0x70a3d, syn[0]));
    const int32_t h2[3][2] = {{0x70a3d, -0x70a3d}, {g, gn}, {g, gn}};
    for (int k = 0; k < 3; k++) {
        const mm_acc step[2] = {mm_raw(hl[k][0]), mm_raw(hl[k][1])};
        mm_acc e0 = s->edge[k];
        if (e0 > step[s->list[k] ^ 1]) e0 = step[s->list[k] ^ 1];
        mm_edges_t e;
        s->edge[k] = mm_edges(e0, step, &s->list[k], &e);
        if (k == 0) mm_next_slot(s->ring, &s->slot);
        if (k == 0 || g) mm_impulses(s->ring, s->slot, &e, h2[k], &s->amp[k]);
        else s->amp[k] ^= e.n & 1;                                         /* (UNIL 0: no height, the turn kept) */
    }
    mm_integrate(s, 0x333333, 0x54, x);
    const int32_t kd = MM_DC[s->dc_index];
    s->dc_index = mm_dc_index(pitch, 0x80000);
    mm_dc_block(s, kd, 2, x);
    const int32_t level[2] = {mm_sat(mm_mpy(syn[2], 0x200000)), mm_sat(mm_mpy(syn[3], 0x200000))};
    mm_subs(s, freq, level, x);
}
/* PCH2 PCH3 PCH4 WAVE PW */
static void mm_ens(mm_sw_t *s, const int32_t *syn, int32_t pitch, int32_t *x)
{
    int32_t p = pitch >= 0x4d55 ? 0x4d55 : pitch;
    p = p < 0x800 ? 0 : p - 0x800;
    const int oct = p >> 11, idx = p & 0x7ff;
    mm_acc period[4], f[4];
    period[0] = mm_sat48(mm_mpy(mm_sat(mm_w(MM_EXP[0x7ff - idx]) >> oct), 0x17a6));
    f[0] = mm_sat48(mm_mpy(mm_sat(mm_shl(mm_w(MM_EXP[idx]) >> 12, oct)), 0x56982b));
    int32_t ratio[4] = {0};
    for (int k = 1; k < 4; k++) {
        const int n = mm_hi(mm_mpy(0x80, syn[k - 1]));
        period[k] = mm_sat48(mm_shl(mm_dmul(MM_INTERVAL[n], period[0]), 2));
        f[k] = mm_sat48(mm_shl(mm_dmul(MM_INTERVAL[128 + n], f[0]), 2));
        ratio[k] = MM_INTERVAL[128 + n];
    }
    int32_t old[4];
    for (int k = 0; k < 4; k++) { old[k] = mm_hi(s->freq[k]); s->freq[k] = f[k]; }
    const int32_t duty = mm_sat(mm_w(0x147ae) + mm_mpy(syn[4], 0x7d70a4));
    mm_acc hl[4][2];
    for (int k = 0; k < 4; k++) {
        mm_split(duty, period[k], hl[k]);
        hl[k][0] = mm_sat48(hl[k][0]);
        hl[k][1] = mm_sat48(hl[k][1]);
        if (mm_hi(f[k]) != old[k]) s->edge[k] = mm_rescale(old[k], period[k], s->edge[k]);
    }
    /* heights by WAVE: from a saw (alike) towards a pulse (opposite) */
    const int32_t h[2] = {mm_sat(mm_w(0x5c28f) + mm_mpy(syn[3], -0x09de7d)), mm_sat(mm_w(0x5c28f) + mm_mpy(syn[3], -0x01bdda))};
    for (int k = 0; k < 4; k++) {
        mm_edges_t e;
        const int mute = k && ratio[k] == 0x200000;                        /* a voice at unison: silent, its edges kept */
        const int32_t pos = s->amp[k];
        s->edge[k] = mm_edges(s->edge[k], hl[k], &s->list[k], &e);
        if (k == 0) mm_next_slot(s->ring, &s->slot);
        if (mute) s->amp[k] = pos ^ (e.n & 1);
        else mm_impulses(s->ring, s->slot, &e, h, &s->amp[k]);
    }
    const int32_t leak = s->leak;
    s->leak = mm_leak_of(pitch, 21);
    mm_integrate(s, 0x400000, leak, x);
    mm_dc_block(s, MM_DC[0], 3, x);
}

/* a block of a SWAVE machine. syn: its first seven SYN words; pitch: the pitch index; trig: a note's trig with it */
static void mm_sw_block(mm_sw_t *s, int machine, const int32_t *syn, int32_t pitch, int trig, int32_t *out)
{
    if (trig && machine == MM_PULS && syn[6] >= 0x400000) s->pw_sweep = 0;   /* PWRS */
    const mm_acc freq = mm_sat48(mm_freq(pitch));
    if (machine == MM_SAW) mm_saw(s, syn, pitch, freq, out);
    else if (machine == MM_PULS) mm_puls(s, syn, pitch, freq, out);
    else mm_ens(s, syn, pitch, out);
}

/* PAN's two gains at 64 (its quarter sine: right, left): MONO4K runs the chorus ahead of its own chain, in the middle */
#define MM_PAN_MID {MM_SINE[0x408], MM_SINE[0xc09]}

/* ENS's chorus. io: left and right, in place; pan: PAN's two gains; line: its 1024 samples. A mono sum into the line,
 * read at 400 +- 340 samples by two LFOs a quarter turn apart (0.2 Hz); the left gets the first and the right the
 * second, at CHRL (smoothed) and panned, each mixed into the other side by 1 - CHRW / 2; the dry falls by CHRL. The
 * wet is silent for the first 64 blocks. */
static void mm_chorus(mm_sw_t *s, const int32_t *syn, const int32_t *pan, int32_t *line, int32_t io[2][M2K_SUB])
{
    if (s->count < 0x40) { s->count += 1; s->gate = 0; }
    else s->gate = MM_ONE;
    const int32_t sm = s->level;
    s->level = mm_sat(mm_mpy(syn[5], 0x066666) + mm_mpy(sm, 0x79999a));
    const int32_t dry = mm_sat(mm_w(MM_ONE) - mm_w(sm));
    const int32_t across = mm_sat(mm_w(MM_ONE) + mm_mpy(syn[6], -0x400000));
    const int32_t s1 = mm_sat(mm_mpy(MM_ONE, sm)), sw = mm_sat(mm_mpy(sm, across));
    const int32_t gr = mm_sat(mm_mpy(pan[0], s->gate)), gl = mm_sat(mm_mpy(s->gate, pan[1]));
    const int32_t c[4] = {mm_sat(mm_mpy(gl, s1)), mm_sat(mm_mpy(gr, sw)), mm_sat(mm_mpy(sw, gl)), mm_sat(mm_mpy(s1, gr))};
    int32_t lfo[2][M2K_SUB];           /* the LFOs, stepped on (forward Euler, saturating at 48 bits) */
    mm_acc a = mm_w(s->lfo[0]), b = mm_w(s->lfo[1]);
    int32_t y1 = s->lfo[0];
    for (int i = 0; i < M2K_SUB; i++) {
        const int32_t y0 = mm_sat(b);
        lfo[1][i] = y0;
        b = mm_sat48(b - mm_mpy(0xef, y1));
        lfo[0][i] = y1 = mm_sat(a);
        a = mm_sat48(a + mm_mpy(y0, 0xef));
    }
    s->lfo[0] = mm_sat(a);
    s->lfo[1] = mm_sat(b);
    const int wet = c[0] | c[1] | c[2] | c[3];                             /* (all at 0: the taps unread) */
    int32_t tap[2][M2K_SUB];
    const int base = s->wp - 400;
    if (wet)
        for (int t = 0; t < 2; t++)
            for (int i = 0; i < M2K_SUB; i++) {
                const mm_acc off = mm_mpy(lfo[t][i], 0x154);
                const int at = base + i + mm_hi(off);
                const int32_t d0 = line[at & 1023], d1 = line[(at + 1) & 1023];
                tap[t][i] = mm_sat((mm_mpysu(d1 - d0, mm_lo(off)) >> 1) + mm_w(d0));
            }
    for (int i = 0; i < M2K_SUB; i++) line[(s->wp + i) & 1023] = (io[0][i] + io[1][i]) >> 1;
    s->wp = (s->wp + M2K_SUB) & 1023;
    for (int i = 0; i < M2K_SUB; i++) {
        if (wet) {
            io[0][i] = mm_sat(mm_mpy(dry, io[0][i]) + mm_mpy(tap[0][i], c[0]) + mm_mpy(tap[1][i], c[2]));
            io[1][i] = mm_sat(mm_mpy(io[1][i], dry) + mm_mpy(tap[0][i], c[1]) + mm_mpy(tap[1][i], c[3]));
        } else {
            io[0][i] = mm_sat(mm_mpy(dry, io[0][i]));
            io[1][i] = mm_sat(mm_mpy(io[1][i], dry));
        }
    }
}

/* ------------------------------------------------------------------------------------------------ RINGMOD */

/* FX-RINGMOD. The carrier: a sine and a band-limited square at the track's pitch (the SWAVE oscillator's impulses,
 * integrated), the square shaped towards a triangle by WAVE above 64, crossfaded with the sine by WAVE below 64, and
 * with the EXT input by EXT. Each side's input (x INP^2 x 4), through an 8-sample delay, times the carrier (averaged
 * over two samples); and through an 8th-order allpass, times the carrier, through the allpass again; a side's output
 * half its own delay half and half the OTHER side's allpass half. MIX: how much of the carrier, how much of a plain
 * 1, in both products. The EXT input is one signal here (the Monomachine's has two sides: with them alike, as a
 * MONO4K track hands it, both sides' carriers are the same). */
#define MM_AP 4
static const int32_t MM_APC[MM_AP][2] = {      /* a second-order allpass: y = cb x + ca x1 + x2 - ca y1 - cb y2 */
    {0x349cf2, -0x2ce02a}, {0x568ef0, 0x1dafa8}, {0x0075b6, 0x188629}, {-0x4c66eb, 0x170fca},
};
typedef struct {
    mm_acc edge;                       /* samples to the square's next edge */
    int32_t sign, slot;                /* which edge comes next; the impulse ring's slot */
    int32_t ring[64];
    mm_acc inc, freq, phase;           /* the sine's step and the frequency word, the last block; the sine's place */
    int32_t square, shaped, shape_coef;    /* the integrator, the shaping low-pass and its coefficient */
    int32_t dc_index, dc, dc_in;       /* the DC blocker */
    int32_t carrier;                   /* the last carrier sample */
    struct {                           /* a side: left, right */
        int32_t ap[2][MM_AP][4];       /* [pass][section]: x[n-2], x[n-1], y[n-2], y[n-1] */
        int32_t delay8[8], delay7[7];  /* the last block's last samples */
    } side[2];
} mm_ring_t;

static void mm_ring_init(mm_ring_t *q)
{
    m_set(q, 0, sizeof *q);
    q->slot = 0x30;
    q->phase = mm_w(MM_ADDR);
}
static void mm_allpass(int32_t s[MM_AP][4], int32_t *x)
{
    for (int j = 0; j < MM_AP; j++) {
        const int32_t ca = MM_APC[j][0], cb = MM_APC[j][1];
        int32_t *m = s[j];
        for (int i = 0; i < M2K_SUB; i++) {
            const int32_t y = mm_sat(mm_w(m[0]) + mm_mpy(m[1] - m[3], ca) + mm_mpy(x[i] - m[2], cb));
            m[0] = m[1]; m[1] = x[i];
            m[2] = m[3]; m[3] = y;
            x[i] = y;
        }
    }
}
/* a block. ctl: the block words of WAVE EXT MIX INP; pitch: the pitch index; in: the input, left and right; ext: the
 * EXT input; alike: the two inputs are the same (once the two sides' memories are too, so are their outputs: one side
 * is worked out and stands for both) */
static void mm_ring_block(mm_ring_t *q, const int32_t *ctl, int32_t pitch, int32_t in[2][M2K_SUB], const int32_t *ext,
                          int alike, int32_t out[2][M2K_SUB])
{
    int32_t sine[M2K_SUB], sq[M2K_SUB + 1], shape[M2K_SUB], wave[M2K_SUB], car[M2K_SUB];
    int32_t dry[M2K_SUB], ap[2][M2K_SUB], p1[2][M2K_SUB];
    const mm_acc freq = mm_sat48(mm_freq(pitch)), period = mm_period(freq);

    /* the sine: this block from the last block's place and step; the next place from the square's phase */
    const mm_acc e9 = mm_shl(q->edge, 9), old_inc = q->inc;
    q->inc = mm_raw(mm_dmul(0x17c6f9, freq));
    mm_acc nb = mm_shl(mm_mpy(mm_hi(e9), mm_hi(mm_shl(old_inc, 10))), 4);
    if (q->sign == 0) nb += mm_w(0x1000);
    nb -= mm_w(0x800);
    nb = (nb & ~((mm_acc)0xffffff << 24)) | ((mm_acc)(((nb >> 24) & 0xffffff) & 0x1fff) << 24);
    nb = mm_s56(-(nb - mm_w(0x1fff))) + mm_w(MM_ADDR);
    mm_acc p = q->phase;
    q->phase = mm_raw(nb);
    const mm_acc step = mm_sat48(old_inc);
    for (int i = 0; i < M2K_SUB; i++) {
        p = mm_wrap(p + step);
        sine[i] = mm_lookup(p, 1);
    }

    /* the square's phase, rescaled when the frequency changes */
    const mm_acc old_freq = q->freq;
    q->freq = freq;
    mm_acc r = mm_dmul(mm_sat(mm_shl(old_freq, 8)), period);
    const int t2 = mm_clb(r);
    r = mm_normf(r, t2);
    r = mm_dmul(mm_sat(r), q->edge);
    r = mm_normf(mm_dmul(0x5f1be3, mm_raw(r)), -t2 - 0x17);

    /* its edges in this block, half a period apart, a band-limited impulse each, up and down in turn */
    const mm_acc half = mm_sat48(period >> 1), steps[2] = {half, half};
    static const int32_t h2[2] = {0x5ae148, -0x5ae148};
    mm_edges_t e;
    int32_t pos = 0;
    q->edge = mm_edges(mm_raw(r), steps, &pos, &e);
    mm_next_slot(q->ring, &q->slot);
    mm_impulses(q->ring, q->slot, &e, h2, &q->sign);

    /* integrated into a square (a slight leak) */
    mm_acc a = mm_w(q->square);
    for (int i = 0; i < M2K_SUB; i++) {
        sq[i] = mm_sat(a);
        a += mm_mpy(0x2ccccd, q->ring[q->slot + i]) - mm_mpy(0x54, sq[i]);
    }
    sq[M2K_SUB] = q->square = mm_sat(a);

    /* WAVE above 64: towards a triangle, through a low-pass that follows the pitch */
    const int32_t c_old = q->shape_coef;
    {
        const mm_acc ix = mm_mpy(pitch, 0x15555) - mm_w(2);
        q->shape_coef = MM_LEAK[ix < 0 ? 0 : ix >= mm_w(255) ? 255 : mm_hi(ix)];
    }
    const mm_acc wb = mm_w(ctl[0]) - mm_w(0x400000);
    const int32_t w2 = mm_sat(wb < 0 ? 0 : (mm_acc)((uint64_t)wb << 1));
    const int32_t keep = mm_sat(mm_w(MM_ONE) - mm_w(w2)), tri = mm_sat(mm_mpy(w2, 0x19999a));
    a = mm_w(q->shaped);
    for (int i = 0; i < M2K_SUB; i++) {
        const int32_t prev = mm_sat(a);
        a += mm_mpy(c_old, sq[i] - prev);
        shape[i] = mm_sat(mm_mpy(keep, prev) + (tri ? mm_mpy(sq[i + 1], tri) : 0));
    }
    q->shaped = mm_sat(a);

    /* the DC blocker, its corner following the pitch, then x 16 */
    const int32_t kd = MM_DC[q->dc_index];
    q->dc_index = mm_dc_index(pitch, 0x80000);
    const int32_t g = mm_sat((mm_w(MM_ONE) - mm_w(kd) + mm_w(MM_ONE)) >> 1);
    a = mm_w(q->dc);
    int32_t xp = q->dc_in;
    for (int i = 0; i < M2K_SUB; i++) {
        const int32_t prev = mm_sat(a);
        wave[i] = mm_sat(mm_shl(a, 4));
        a += mm_mpy(shape[i] - xp, g) - mm_mpy(kd, prev);
        xp = shape[i];
    }
    q->dc = mm_sat(a);
    q->dc_in = xp;

    /* the carrier: the sine and the wave by WAVE (below 64), the EXT input by EXT */
    const int32_t w1 = mm_sat((mm_acc)((uint64_t)mm_w(ctl[0]) << 1)), own = mm_sat(mm_w(0x7f0000) - mm_w(ctl[1]));
    const int32_t ws = mm_sat(mm_mpy(own, mm_sat(mm_w(0x7f0000) - mm_w(w1)))), ww = mm_sat(mm_mpy(own, w1));
    for (int i = 0; i < M2K_SUB; i++)
        car[i] = mm_sat((ws ? mm_mpy(sine[i], ws) : 0) + (ww ? mm_mpy(wave[i], ww) : 0) + (ctl[1] ? mm_mpy(ext[i], ctl[1]) : 0));

    /* each side's input, its allpass half and its 8-sample delay half */
    const int32_t gin = mm_sat(mm_mpy(ctl[3], ctl[3]));
    const int32_t mix = ctl[2], half_mix = mm_sat(mm_w(mix) >> 1);
    const mm_acc gm = mm_w(0x7f0000) - mm_w(mix);
    const int32_t plain = mm_sat(gm < 0 ? 0 : gm);
    int sides = 1;
    if (alike) {
        const int32_t *s0 = (const int32_t *)&q->side[0], *s1 = (const int32_t *)&q->side[1];
        for (unsigned k = 0; k < sizeof q->side[0] / sizeof(int32_t); k++) if (s0[k] != s1[k]) { sides = 2; break; }
    } else sides = 2;
    for (int c = sides - 1; c >= 0; c--) {     /* (the right first, as the original) */
        const int32_t *x = in[alike ? 0 : c];                               /* (alike: the left is both) */
        for (int i = 0; i < M2K_SUB; i++) ap[c][i] = dry[i] = mm_sat((mm_acc)((uint64_t)mm_mpy(x[i], gin) << 2));
        mm_allpass(q->side[c].ap[0], ap[c]);
        int32_t last = q->carrier;
        for (int i = 0; i < M2K_SUB; i++) {
            const int32_t d8 = i < 8 ? q->side[c].delay8[i] : dry[i - 8];
            const int32_t avg = mm_sat(mm_mpy(last + car[i], half_mix));
            p1[c][i] = mm_sat(mm_mpy(d8, avg + plain));
            last = car[i];
        }
        for (int i = 0; i < 8; i++) q->side[c].delay8[i] = dry[8 + i];
        for (int i = 0; i < M2K_SUB; i++) ap[c][i] = mm_sat(mm_mpy(ap[c][i], mm_sat(mm_mpy(mix, car[i])) + plain));
        mm_allpass(q->side[c].ap[1], ap[c]);
    }
    q->carrier = car[M2K_SUB - 1];

    /* out: half the other side's allpass half and half this side's delay half, 7 samples later */
    for (int c = 0; c < sides; c++) {
        const int32_t *o = ap[sides == 1 ? 0 : !c];
        for (int i = 0; i < M2K_SUB; i++) out[c][i] = (o[i] + (i < 7 ? q->side[c].delay7[i] : p1[c][i - 7])) >> 1;
        for (int i = 0; i < 7; i++) q->side[c].delay7[i] = p1[c][9 + i];
    }
    if (sides == 1) {                          /* the other side went the same way */
        m_cpy(&q->side[1], &q->side[0], sizeof q->side[0]);
        m_cpy(out[1], out[0], sizeof out[0]);
    }
}
