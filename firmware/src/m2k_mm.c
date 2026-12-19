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
    const int32_t near = mm_sat(mm_w(0x400000) + mm_mpy(syn[0], 0x400000));
    const int32_t far = mm_sat(mm_w(0x400000) - mm_mpy(syn[0], 0x400000));
    for (int i = 0; i < M2K_SUB; i++) {
        const int32_t l = mix[2 * i], rr = mix[2 * i + 1];
        out[0][i] = mm_sat(mm_mpy(near, l) + mm_mpy(far, rr));
        out[1][i] = syn[2] >= 0x400000 ? mm_sat(mm_mpy(l, far) + mm_mpy(rr, near)) : out[0][i];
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
