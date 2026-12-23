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

/* The FM-1 can keep a read-only copy of the generated curve in spare
 * RAM. Only CPU0 changes this pointer, between renders (m2k_proj.c). */
#ifdef M2K_FW
static const int32_t *mm_wave = MM_SINE;
#else
#define mm_wave MM_SINE
#endif

/* The JieLi compiler otherwise inlines most machines into one 6 KiB stack frame on a 4 KiB worker. */
#ifdef M2K_MUL_OUT
#define MM_BLOCK static __attribute__((noinline)) void
#else
#define MM_BLOCK static void
#endif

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
static inline int32_t mm_clip24(int32_t v) { return CLAMP(v, -0x800000, MM_ONE); }
static inline mm_acc mm_long(int32_t hi, uint32_t lo) { return mm_w(hi) | (lo & 0xffffff); }
static inline mm_acc mm_raw(mm_acc a) { return mm_long(mm_hi(a), mm_lo(a)); }
static inline int32_t mm_sat(mm_acc a)
{
    /* Fits a signed 48-bit word iff its high half fits signed 16 bits.
     * Keep the unsigned bias and comparison in one register on the FM-1. */
    const int32_t hi = (int32_t)(a >> 32);
    if ((uint32_t)hi + 32768u < 65536u) return (int32_t)(a >> 24);
    return (hi >> 31) ^ MM_ONE;
}
static inline mm_acc mm_sat48(mm_acc a)
{
    const mm_acc top = ((mm_acc)1 << 47) - 1;
    const int32_t hi = (int32_t)(a >> 32);
    if ((uint32_t)hi + 32768u < 65536u) return a;
    return (mm_acc)(hi >> 31) ^ top;
}
/* a table packed three bytes a word, low first (tools/gen_mm.c's put3: those read once a block or less) */
static inline int32_t mm_t3(const uint8_t *t, int i)
{
    const uint8_t *p = t + 3 * i;
    return (int32_t)(p[0] | (uint32_t)p[1] << 8) + (int8_t)p[2] * 65536;
}
static inline int32_t mm_curve(const int32_t *table, int i) { return table[i]; }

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
    const int32_t a = mm_wave[k], b = mm_wave[(k + 1) & 0x1fff];
    /* The interpolant is between two signed 24-bit endpoints. Truncating
     * first at bit 24 and then by shift-1 loses exactly the same low bits. */
    return (a + (int32_t)mul_sh(b - a, (int32_t)fr, 24)) >> (shift - 1);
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
MM_BLOCK mm_nois(mm_gnd_t *s, const int32_t *syn, int32_t out[2][M2K_SUB])
{
    enum { N = 2 * M2K_SUB };
    int32_t x[6 + N], y[6 + N], mix[N];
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
#ifdef M2K_PI32_DSP
    extern void m4k_pink(const int32_t *x, int32_t *y, const int32_t *coef);
    m4k_pink(x, y, MM_PINK);
#else
    for (int i = 0; i < N; i++) {
        mm_acc a = 0;
        for (int t = 0; t < 4; t++) a += mm_mpy(MM_PINK[t], x[i + 2 * t]);
        for (int t = 0; t < 3; t++) a += mm_mpy(MM_PINK[4 + t], y[i + 2 * t]);
        y[6 + i] = mm_sat(mm_shl(a, 2));
    }
#endif
    m_cpy(s->in, x + N, sizeof s->in);
    m_cpy(s->pink, y + N, sizeof s->pink);
#ifndef M2K_PI32_DSP
    int32_t red[N];
    for (int c = 0; c < 2; c++) {      /* red: its value before it adds the noise / 64 and leaks 839 / 2^23 */
        mm_acc a = mm_w(s->red[c]);
        for (int i = c; i < N; i += 2) {
            const int32_t was = red[i] = mm_sat(a);
            a += mm_mpy(0x020000, x[6 + i]) + mm_mpy(-0x347, was);
        }
        s->red[c] = mm_sat(a);
    }
#endif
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
    const int32_t g_own = mm_sat(mm_w(0x400000) + mm_mpy(syn[0], 0x400000));
    const int32_t g_oth = mm_sat(mm_w(0x400000) - mm_mpy(syn[0], 0x400000));
#ifdef M2K_PI32_DSP
    extern void m4k_red(int32_t *state, const int32_t *x, const int32_t *y, int32_t *mix);
    extern void m4k_width(const int32_t *mix, int32_t *out, int32_t gl, int32_t gr);
    for (int c = 0; c < 2; c++) {
        int32_t state[] = {s->red[c], gw, gp, gr};
        m4k_red(state, x + 6 + c, y + 6 + c, mix + c);
        s->red[c] = state[0];
    }
    m4k_width(mix, out[0], g_own, g_oth);
    if (syn[2] < 0x400000) m_cpy(out[1], out[0], sizeof out[0]);
#else
    for (int i = 0; i < N; i++)        /* (a gain at 0: its product left out) */
        mix[i] = mm_sat((gw ? mm_mpy(gw, x[6 + i]) : 0) + (gp ? mm_mpy(gp, y[6 + i]) : 0) + (gr ? mm_mpy(red[i], gr) : 0));
    for (int i = 0; i < M2K_SUB; i++) {
        const int32_t l = mix[2 * i], rr = mix[2 * i + 1];
        out[0][i] = mm_sat(mm_mpy(g_own, l) + mm_mpy(g_oth, rr));
        out[1][i] = syn[2] >= 0x400000 ? mm_sat(mm_mpy(l, g_oth) + mm_mpy(rr, g_own)) : out[0][i];
    }
#endif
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
static inline int32_t mm_lookup(mm_acc p, int shift) { return mm_sine_at(mm_hi(p) - MM_ADDR, mm_lo(p), shift); }

/* a block's phases, the step ramped from the last block's to inc (each taken before its step); mod, if given, added
 * to each step >> 12 (the carrier's FM) */
#ifdef M2K_PI32_DSP
extern void m4k_osc(mm_acc *p, int32_t *out, const int32_t *mod, const int32_t *sine);
extern void m4k_fb(mm_acc *p, int32_t *out, int32_t amount, const int32_t *sine);
extern int32_t m4k_fmix(const int32_t *cfg, const int32_t *x, const int32_t *y, int32_t *z);
extern void m4k_shape(int32_t *s, int32_t *x, int32_t tone, int32_t level);
extern void m4k_decimate(mm_decim_t *d, const int32_t *in, int32_t *out);
_Static_assert(sizeof(mm_decim_t) == 32 && MM_N == 32 && sizeof MM_SINE == 8193 * 4, "FM+ assembly layout");
#endif

/* Run the ramp and interpolation together. Only the low 37 bits address
 * the sine. Restore the table base once, not at every sample. */
static void mm_samples(mm_osc_t *o, mm_acc inc, const int32_t *mod, int32_t *x)
{
    const mm_acc old = o->inc, delta = mm_raw((inc - old) >> 5);
    o->inc = mm_raw(inc);
#ifdef M2K_PI32_DSP
    mm_acc p[] = {o->phase, old, delta};
    m4k_osc(p, x, mod, mm_wave);
    o->phase = mm_wrap(p[0]);
#else
    mm_acc a = old, b = o->phase;
    for (int i = 0; i < MM_N; i++) {
        a += delta;
        x[i] = mm_sine_at(mm_hi(b) & 8191, mm_lo(b), mod ? 3 : 1);
        b += a;
        if (mod) b += mm_w(mod[i]) >> 12;
    }
    o->phase = mm_wrap(b);
#endif
}

static void mm_osc(mm_osc_t *o, mm_acc inc, int32_t *x)
{
    mm_samples(o, inc, 0, x);
}
/* an operator fed back into its own phase (not interpolated) */
static void mm_fb_osc(mm_fbo_t *o, mm_acc inc, int32_t amount, int32_t *x)
{
#ifdef M2K_PI32_DSP
    mm_acc p[] = {o->phase, o->fb, inc};
    m4k_fb(p, x, amount * 2, mm_wave);
    o->phase = mm_raw(p[0]);
    o->fb = mm_raw(p[1]);
#else
    mm_acc b = o->phase, a = o->fb;
    for (int i = 0; i < MM_N; i++) {
        b = mm_wrap(b + inc + a);
        x[i] = mm_wave[mm_hi(b) - MM_ADDR];
        b -= a;
        a = amount ? mm_mpy(x[i], amount) : 0;
    }
    o->phase = mm_raw(b);
    o->fb = mm_raw(a);
#endif
}
static void mm_diff(int32_t *state, int32_t *x)
{
    int32_t prev = *state;
    for (int i = 0; i < MM_N; i++) {
        const int32_t s = x[i];
        x[i] = mm_clip24(s - prev);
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
        x[i] = mm_clip24(s + (int32_t)mul_sh(prev, k, 19));
        prev = s;
    }
    *state = prev;
}
/* The difference feeds the tone filter, which outputs its PREVIOUS value.
 * A feedback oscillator does not have the final level stage (level < 0). */
static void mm_shape(mm_fm_t *f, int op, int32_t tone, int32_t level, int32_t *x)
{
#ifdef M2K_PI32_DSP
    int32_t s[] = {f->diff[op], f->lp[op], f->fb[op]};
    m4k_shape(s, x, tone, level > 0 ? level : 0);
    f->diff[op] = s[0];
    f->lp[op] = s[1];
    if (level >= 0) f->fb[op] = s[2];
#else
    mm_diff(&f->diff[op], x);
    mm_lowpass(&f->lp[op], tone, x);
    if (level >= 0) mm_level(&f->fb[op], level, x);
#endif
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
#ifdef M2K_PI32_DSP
    m4k_decimate(d, c, out);
#else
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
#endif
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

/* Sum the operators before the modulator's pole. On PAR, clip the first
 * pair before adding the truncated third product. The third vector, when
 * present, is the next 32 words after y. */
static void mm_fmix(mm_fm_t *f, int32_t *mod, int32_t tone, const int32_t *x, int32_t gx,
                    const int32_t *y, int32_t gy, const int32_t *z, int32_t gz)
{
#ifdef M2K_PI32_DSP
    const int32_t cfg[] = {gx, gy, gz, 2 * tone, f->mod};
    f->mod = m4k_fmix(cfg, x, y, mod);
#else
    for (int i = 0; i < MM_N; i++) {
        int32_t v = mm_sat(mm_mac2(gx, x[i], gy, y[i]));
        mod[i] = gz ? mm_clip24(v + (int32_t)mul_sh(z[i], gz, 23)) : v;
    }
    mm_lowpass(&f->mod, tone, mod);
#endif
}

/* 1FRQ 1FIN 1ENV 1FB 2FRQ 2VOL TONE */
MM_BLOCK mm_stat(mm_fm_t *f, const int32_t *syn, mm_acc base, int32_t *mod)
{
    int32_t o2[MM_N], o1[MM_N];
    const int32_t tone = MM_TONE[(syn[6] >> 16) & 127];
    mm_osc(&f->op[0], mm_shl(mm_dmul(mm_ratio(syn[4]), base), 3), o2);
    mm_shape(f, 0, tone, mm_above(syn[5]), o2);
    const int32_t fine = mm_sat(((mm_w(syn[1]) - mm_w(0x400000)) >> 2) + mm_w(0x400000));
    const int32_t ratio = mm_sat(mm_shl(mm_mpy(fine, mm_ratio(syn[0])), 1));
    mm_fb_osc(&f->fbo, mm_raw(mm_shl(mm_dmul(ratio, base), 3)), mm_sat(mm_w(syn[3]) >> 11), o1);
    mm_shape(f, 1, tone, -1, o1);
    const int32_t g2 = mm_square4(syn[5]);
    f->env[0] = mm_decay_env(f->env[0], syn[2]);
    const int32_t g1 = mm_sat(mm_mpy(mm_square4(syn[2]), f->env[0]));
    mm_fmix(f, mod, tone, o2, g2, o1, g1, 0, 0);
}
/* 1FRQ 1ENV 2FRQ 2ENV 3FRQ 3ENV TONE */
MM_BLOCK mm_par(mm_fm_t *f, const int32_t *syn, mm_acc base, int32_t *mod)
{
    int32_t o[3][MM_N], g[3];
    const int32_t tone = MM_TONE[(syn[6] >> 16) & 127];
    for (int k = 0; k < 3; k++) {
        mm_osc(&f->op[k], mm_shl(mm_dmul(mm_ratio(syn[2 * k]), base), 3), o[k]);
        mm_shape(f, k, tone, mm_above(syn[2 * k + 1]), o[k]);
    }
    for (int k = 0; k < 3; k++) {
        f->env[k] = mm_decay_env(f->env[k], syn[2 * k + 1]);
        g[k] = mm_sat(mm_mpy(mm_square4(syn[2 * k + 1]), f->env[k]));
    }
    mm_fmix(f, mod, tone, o[0], g[0], o[1], g[1], o[2], g[2]);
}
/* 1FRQ 1FEN 1VOL 1VEN 2FRQ 2ENV 2FB */
MM_BLOCK mm_dyn(mm_fm_t *f, const int32_t *syn, mm_acc base, int32_t *mod)
{
    int32_t o1[MM_N], o2[MM_N];
    const mm_acc pe = mm_mpy(-mm_dyn_rate(syn[1]), f->env[2]);          /* the first's pitch envelope */
    f->env[2] = mm_sat(pe);
    const int32_t r1 = syn[0] > 0x7effff ? MM_ONE : syn[0];
    mm_osc(&f->op[0], mm_shl(mm_dmul(r1, mm_raw(base + (pe >> 12))), 1), o1);
    const mm_acc ve = mm_mpy(-mm_dyn_rate(syn[3]), f->env[1]);          /* its level envelope, about 1VOL */
    f->env[1] = mm_sat(ve);
    const mm_acc above = mm_w(syn[2]) + ve - mm_w(0x400000);
    mm_shape(f, 0, 0x400000, above >= 0 ? mm_sat(above) : 0, o1);
    const int32_t q = syn[4] > 0x7effff ? MM_ONE : syn[4];
    mm_fb_osc(&f->fbo, mm_raw(mm_shl(mm_dmul(mm_sat(mm_mpy(q, q)), base), 2)), mm_sat(mm_w(syn[6]) >> 11), o2);
    mm_shape(f, 1, 0x400000, -1, o2);
    const int32_t g1 = mm_sat(mm_shl(mm_mpy(syn[2], syn[2]) + mm_w(f->env[1]), 2));
    f->env[0] = mm_decay_env(f->env[0], syn[5]);
    const int32_t g2 = mm_sat(mm_mpy(mm_square4(syn[5]), f->env[0]));
    mm_fmix(f, mod, 0x400000, o1, g1, o2, g2, 0, 0);
}

/* a block of an FM+ machine. syn: its first seven SYN words; pitch: the pitch index; trig: a note's trig comes with it */
MM_BLOCK mm_fm_block(mm_fm_t *f, int machine, const int32_t *syn, int32_t pitch, int trig, int32_t *out)
{
    if (trig) mm_fm_trig(f, machine, syn);
    const mm_acc base = mm_sat48(mm_dmul(0x0be37c, mm_freq(pitch)));
    int32_t mod[MM_N], car[MM_N];
    if (machine == MM_STAT) mm_stat(f, syn, base, mod);
    else if (machine == MM_PAR) mm_par(f, syn, base, mod);
    else mm_dyn(f, syn, base, mod);
    mm_samples(&f->car, base, mod, car);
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
    uint64_t u = (uint64_t)a << 8;
    if (u >> 63) u = ~u;               /* (the bits like the sign: leading zeros now, 56 of them at most) */
    int n = 0;
    uint32_t v = (uint32_t)(u >> 32);
    if (!v) { v = (uint32_t)u; n = 32; }
    return 9 - n - (v ? __builtin_clz(v) : 31);
}
static inline mm_acc mm_normf(mm_acc a, int s) { return s >= 0 ? a >> (s > 63 ? 63 : s) : mm_shl(a, -s); }
static int32_t mm_div(mm_acc a, int32_t s)
{
    /* All three callers start with a positive whole word. The first
     * injected bit is zero, followed by 23 quotient bits. Divide in
     * 8+8+7 bit chunks: each remainder is below 2^23. Retain the
     * DSP's non-restoring overflow and zero-divisor behaviour below. */
    if (a >= 0 && !mm_lo(a) && s > 0 && s <= MM_ONE && a < mm_w(s)) {
        uint32_t v = (uint32_t)(a >> 16), den = (uint32_t)s;
        uint32_t q = v / den;
        v = (v - q * den) << 8;
        uint32_t mid = v / den;
        return (int32_t)((q << 15) + (mid << 7) + ((v - mid * den) << 7) / den);
    }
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
typedef struct { int n; int32_t time[64]; uint32_t phase[64]; } mm_edges_t;

static mm_acc mm_edges(mm_acc b, const mm_acc *step, int32_t *pos, mm_edges_t *e)
{
    e->n = 0;
    while (b <= mm_w(16) && e->n < 64) {
        e->time[e->n] = mm_hi(b);
        e->phase[e->n++] = mm_lo(b) << 5;              /* 24 fractional bits x 32 fit in 29 bits */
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
MM_BLOCK mm_saw(mm_sw_t *s, const int32_t *syn, int32_t pitch, mm_acc freq, int32_t *x)
{
    const int32_t p = pitch > 0x6000 ? 0x6000 : pitch;
    const int oct = p >> 11, idx = p & 0x7ff;
    mm_acc period[5], f[5], old[5];
    period[0] = mm_sat48(mm_mpy(0x17a6, mm_sat(mm_w(MM_EXP[0x7ff - idx]) >> oct)));
    f[0] = mm_sat48(mm_mpy(mm_sat(mm_shl(mm_w(MM_EXP[idx]) >> 12, oct)), 0x56982b));
    const int i1 = mm_sat(mm_rnd(mm_mpy(syn[1], 0x80))), i2 = mm_sat(mm_rnd(mm_mpy(syn[1], 0x40)));
    const int at[4] = {i1, i1, i2, i2};
    for (int k = 1; k < 5; k++) {
        f[k] = mm_sat48(mm_shl(mm_dmul(mm_t3(MM_DETUNE, (k & 1 ? 1 : 3) * 129 + at[k - 1]), f[0]), 1));
        period[k] = mm_sat48(mm_shl(mm_dmul(mm_t3(MM_DETUNE, (k & 1 ? 0 : 2) * 129 + at[k - 1]), period[0]), 1));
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
    const int32_t kd = mm_t3(MM_DC, s->dc_index);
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
MM_BLOCK mm_puls(mm_sw_t *s, const int32_t *syn, int32_t pitch, mm_acc freq, int32_t *x)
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
    const int32_t kd = mm_t3(MM_DC, s->dc_index);
    s->dc_index = mm_dc_index(pitch, 0x80000);
    mm_dc_block(s, kd, 2, x);
    const int32_t level[2] = {mm_sat(mm_mpy(syn[2], 0x200000)), mm_sat(mm_mpy(syn[3], 0x200000))};
    mm_subs(s, freq, level, x);
}
/* PCH2 PCH3 PCH4 WAVE PW */
MM_BLOCK mm_ens(mm_sw_t *s, const int32_t *syn, int32_t pitch, int32_t *x)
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
    mm_dc_block(s, mm_t3(MM_DC, 0), 3, x);
}

/* a block of a SWAVE machine. syn: its first seven SYN words; pitch: the pitch index; trig: a note's trig with it */
MM_BLOCK mm_sw_block(mm_sw_t *s, int machine, const int32_t *syn, int32_t pitch, int trig, int32_t *out)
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
MM_BLOCK mm_chorus(mm_sw_t *s, const int32_t *syn, const int32_t *pan, int32_t *line, int32_t io[2][M2K_SUB])
{
    if (s->count < 0x40) { s->count += 1; s->gate = 0; }
    else s->gate = MM_ONE;
    const int32_t sm = s->level;
    s->level = mm_sat(mm_mpy(syn[5], 0x066666) + mm_mpy(sm, 0x79999a));
    const int32_t dry = mm_sat(mm_w(MM_ONE) - mm_w(sm));
    const int32_t across = mm_sat(mm_w(MM_ONE) - (mm_w(syn[6]) >> 1));
    const int32_t s1 = mm_sat(mm_mpy(MM_ONE, sm)), sw = mm_sat(mm_mpy(sm, across));
    const int32_t gr = mm_sat(mm_mpy(pan[0], s->gate)), gl = mm_sat(mm_mpy(s->gate, pan[1]));
    const int32_t c[4] = {mm_sat(mm_mpy(gl, s1)), mm_sat(mm_mpy(gr, sw)), mm_sat(mm_mpy(sw, gl)), mm_sat(mm_mpy(s1, gr))};
#ifdef M2K_PI32_DSP
    extern void m4k_ens_lfo(int32_t *state, int32_t phase[2][16], int32_t rate);
    extern void m4k_ens_read(const int32_t *line, int32_t *phase, int base);
    extern void m4k_ens_mix(const int32_t *cfg, int32_t *write, const int32_t tap[2][16], int32_t io[2][16]);
    int32_t tap[2][M2K_SUB];
    const int32_t cfg[] = {dry, c[0], c[1], c[2], c[3]};
    m4k_ens_lfo(s->lfo, tap, 239);
    if (c[0] | c[1] | c[2] | c[3]) {
        m4k_ens_read(line, tap[0], s->wp - 400);
        m4k_ens_read(line, tap[1], s->wp - 400);
    }
    /* The write cursor is always aligned to 16 samples. When wet=0
     * the two LFO vectors are multiplied by zero, no tap reads needed. */
    m4k_ens_mix(cfg, line + s->wp, tap, io);
    s->wp = (s->wp + M2K_SUB) & 1023;
#else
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
#endif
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
#ifdef M2K_PI32_DSP
extern void m4k_drive(const int32_t *in, int32_t *out, int32_t *copy, int32_t gain);
#endif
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
#ifdef M2K_PI32_DSP
    extern void m4k_ap(int32_t (*state)[4], int32_t *io, const int32_t (*k)[2]);
    _Static_assert(MM_AP == 4, "FM-1 ring allpass layout");
    m4k_ap(s, x, MM_APC);
#else
    for (int j = 0; j < MM_AP; j++) {
        const int32_t ca = MM_APC[j][0], cb = MM_APC[j][1];
        int32_t *m = s[j];
        for (int i = 0; i < M2K_SUB; i++) {
            const int32_t y = mm_sat(mm_w(m[0]) + mm_mac2(m[1] - m[3], ca, x[i] - m[2], cb));
            m[0] = m[1]; m[1] = x[i];
            m[2] = m[3]; m[3] = y;
            x[i] = y;
        }
    }
#endif
}
/* a block. ctl: the block words of WAVE EXT MIX INP; pitch: the pitch index; in: the input, left and right; ext: the
 * EXT input; alike: the two inputs are the same (once the two sides' memories are too, so are their outputs: one side
 * is worked out and stands for both) */
MM_BLOCK mm_ring_block(mm_ring_t *q, const int32_t *ctl, int32_t pitch, int32_t in[2][M2K_SUB], const int32_t *ext,
                          int alike, int32_t out[2][M2K_SUB])
{
    int32_t sine[M2K_SUB], car[M2K_SUB], ap[2][M2K_SUB];
#ifdef M2K_PI32_DSP
    extern void m4k_ring_sine(const mm_acc *, int32_t *, const int32_t *);
    extern void m4k_square(int32_t *, const int32_t *, int32_t *);
    extern void m4k_carrier(int32_t *, int32_t *, const int32_t *, const int32_t *);
    extern void m4k_ring_mul(const int32_t *, int32_t *, int32_t *, const int32_t *);
    int32_t p1[2][M2K_SUB + 8];
#else
    int32_t dry[M2K_SUB], p1[2][M2K_SUB];
    int32_t sq[M2K_SUB + 1], shape[M2K_SUB], wave[M2K_SUB];
#endif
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
#ifdef M2K_PI32_DSP
    const mm_acc osc[] = {p, step};
    m4k_ring_sine(osc, sine, mm_wave);
#else
    for (int i = 0; i < M2K_SUB; i++) {
        p = mm_wrap(p + step);
        sine[i] = mm_lookup(p, 1);
    }
#endif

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
#ifndef M2K_PI32_DSP
    mm_acc a = mm_w(q->square);
    for (int i = 0; i < M2K_SUB; i++) {
        sq[i] = mm_sat(a);
        a += mm_mpy(0x2ccccd, q->ring[q->slot + i]) - mm_mpy(0x54, sq[i]);
    }
    sq[M2K_SUB] = q->square = mm_sat(a);
#endif

    /* WAVE above 64: towards a triangle, through a low-pass that follows the pitch */
    const int32_t c_old = q->shape_coef;
    {
        const mm_acc ix = mm_mpy(pitch, 0x15555) - mm_w(2);
        q->shape_coef = MM_LEAK[ix < 0 ? 0 : ix >= mm_w(255) ? 255 : mm_hi(ix)];
    }
    const mm_acc wb = mm_w(ctl[0]) - mm_w(0x400000);
    const int32_t w2 = mm_sat(wb < 0 ? 0 : (mm_acc)((uint64_t)wb << 1));
    const int32_t keep = mm_sat(mm_w(MM_ONE) - mm_w(w2)), tri = mm_sat(mm_mpy(w2, 0x19999a));
#ifdef M2K_PI32_DSP
    int32_t pulse[] = {q->square, q->shaped, c_old, keep, tri};
    m4k_square(pulse, q->ring + q->slot, car);
    q->square = pulse[0]; q->shaped = pulse[1];
#else
    a = mm_w(q->shaped);
    for (int i = 0; i < M2K_SUB; i++) {
        const int32_t prev = mm_sat(a);
        a += mm_mpy(c_old, sq[i] - prev);
        shape[i] = mm_sat(mm_mpy(keep, prev) + (tri ? mm_mpy(sq[i + 1], tri) : 0));
    }
    q->shaped = mm_sat(a);
#endif

    /* the DC blocker, its corner following the pitch, then x 16 */
    const int32_t kd = mm_t3(MM_DC, q->dc_index);
    q->dc_index = mm_dc_index(pitch, 0x80000);
    const int32_t g = mm_sat((mm_w(MM_ONE) - mm_w(kd) + mm_w(MM_ONE)) >> 1);
#ifndef M2K_PI32_DSP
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
#endif

    /* the carrier: the sine and the wave by WAVE (below 64), the EXT input by EXT */
    const int32_t w1 = mm_sat((mm_acc)((uint64_t)mm_w(ctl[0]) << 1)), own = mm_sat(mm_w(0x7f0000) - mm_w(ctl[1]));
    const int32_t ws = mm_sat(mm_mpy(own, mm_sat(mm_w(0x7f0000) - mm_w(w1)))), ww = mm_sat(mm_mpy(own, w1));
#ifdef M2K_PI32_DSP
    int32_t dc[] = {q->dc, q->dc_in, g, kd, ws, ww, ctl[1]};
    m4k_carrier(dc, car, sine, ext);
    q->dc = dc[0]; q->dc_in = dc[1];
#else
    for (int i = 0; i < M2K_SUB; i++)
        car[i] = mm_sat((ws ? mm_mpy(sine[i], ws) : 0) + (ww ? mm_mpy(wave[i], ww) : 0) + (ctl[1] ? mm_mpy(ext[i], ctl[1]) : 0));
#endif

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
#ifdef M2K_PI32_DSP
        /* Consume delay8 before overwriting it. The last eight dry
         * samples of this block survive the in-place carrier loop. */
        const int32_t cfg[] = {mix, plain, half_mix, q->carrier};
        m_cpy(p1[c], q->side[c].delay8, sizeof q->side[c].delay8);
        m4k_drive(x, p1[c] + 8, ap[c], gin);
        mm_allpass(q->side[c].ap[0], ap[c]);
        m4k_ring_mul(cfg, p1[c], ap[c], car);
        m_cpy(q->side[c].delay8, p1[c] + 16, sizeof q->side[c].delay8);
#else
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
#endif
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

/* --------------------------------------------------------------------------------------------------- VO-6 */
/* The Monomachine's VO-6 (its init P:$1464fc, trig $14653c, audio $1469bf; the owner's mono_vo6.h): a pulse a period
 * from the kernel's oscillator and noise, mixed by VOIC, through four formant resonators in series; beside it one of
 * twenty consonants, a filtered noise through the same four formants in parallel, with three small envelopes that move
 * the formants and the levels; a follower of the voice's level and the gain that evens it out; an output filter. A trig
 * starts the consonant, then the vowel. It reads the track's amp envelope (as the last block left it): the caller's. */
enum { MM_VOC1, MM_VOC2, MM_VSW, MM_VOIC, MM_CONS, MM_CLEN, MM_CVOL };
static const int32_t MM_VRAD[4] = {0x7f1766, 0x7ea3b7, 0x7e3072, 0x7d4b22};          /* r^2 = exp(-2 pi B / 44100) */
static const int32_t MM_VCOSK[4] = {-0x7f8b49, -0x7f50ed, -0x7f1692, -0x7ea1dd};     /* -2 r^2 / (1 + r^2) */

typedef struct {
    int32_t ring[64], slot;            /* the kernel oscillator's ring and slot */
    mm_acc phase;                      /* the time to the pulse's next edge */
    uint32_t noise[2];                 /* the noise generator's two words */
    int32_t res[2][4][2];              /* resonators: [series, parallel][formant][y[-1], y[-2]] */
    int32_t ramp[2][4][2];             /* their gain and coefficient at the end of the last block */
    int32_t nf_x[2], nf_y[2];          /* the consonant's noise filter */
    int32_t of_x[2], of_y[2];          /* the output filter */
    int32_t c_state, c_level;          /* consonant envelope: 1 attack, 2 hold, 3 decay, 4 release, 5 over */
    int32_t c_atk, c_hold, c_dec_n, c_dec, c_rel;
    int32_t v_state, v_level;          /* vowel: 0/1 the last vowel fading, 2 waiting, 3 rising, 4 on */
    int32_t v_wait, v_atk, v_count;
    int32_t c_vol;                     /* the consonant's volume */
    int32_t g_last, e_last;            /* the vowel gain and consonant envelope at the end of the last block */
    int32_t t_state, t_level, t_count, flag;   /* the vowel's cut (V-SW), and the consonant's routine over */
    int32_t f[4], f_freq;              /* the formants and frequency held while the consonant sounds */
    int32_t cons;                      /* CONS as the trig took it */
    int32_t rr_state, rr_level, rr_count;      /* RR's tremolo */
    mm_acc lev_b, lev_a;               /* the level follower */
} mm_vo_t;

/* its init routine, from cleared memory (it reads VOC1 and VOC2) */
static void mm_vo_init(mm_vo_t *v, const int32_t *syn)
{
    m_set(v, 0, sizeof *v);
    v->slot = 0x30;
    v->noise[0] = 0xa;
    v->noise[1] = 1;
    v->f_freq = 0x64;
    v->f[0] = mm_sat(mm_mpy(0x1300a8, syn[MM_VOC1]) + mm_w(0x3c0d29));
    v->f[1] = mm_sat(mm_w(0x49f427) + mm_mpy(0x19aa73, syn[MM_VOC2]));
    v->f[2] = 0x6277c6;
    v->f[3] = 0x679171;
}

/* a consonant's set-up at a trig (P:$146577 .. $1469bd): the three envelopes' steps and counts */
typedef struct {
    int32_t atk;                       /* the consonant envelope's rise a block */
    uint8_t hold_clen;                 /* its hold: CLEN's count, else none */
    int32_t dec_n, dec, rel;
    int32_t wait;                      /* blocks before the vowel rises */
    uint8_t wait_clen;                 /* ... plus CLEN's count */
    int32_t v_atk;                     /* the vowel's rise a block */
    uint8_t first;                     /* the last vowel fades out first (vowel state 1) */
    uint8_t fade;                      /* 1: its count from the amp's level, 2: none */
    uint8_t vsw;                       /* 1: V-SW picks the third machine's state, 2: and its level */
    uint8_t count;                     /* the third machine's count: 1 a constant, 2 CLEN's count + it */
    int32_t count_n;
    int32_t vol, vol_cvol;             /* the consonant's volume: vol + vol_cvol x CVOL */
} mm_vset_t;
static const mm_vset_t MM_VSET[21] = {
    /* -  */ {0x76e3, 0, 0xdc, 0x4a4e, 0xbe3, 0, 0, 0xedc6, 0, 0, 0, 0, 0, 0, 0},
    /* B  */ {0x2e709e, 0, 0, 0x17384f, 0x76e3, 0, 0, 0x2526e, 1, 1, 2, 1, 0x7c, 0, 0},
    /* D  */ {0x2e709e, 0, 0x18, 0x420c4, 0xedc6, 2, 0, 0x2526e, 1, 1, 1, 1, 0, 0x147ae, 0x8f5c3},
    /* F  */ {0xedc6, 1, 0x37, 0x12937, 0x76e3, 0xc0, 1, 0xedc6, 1, 1, 1, 1, 0, 0xccccd, 0x733333},
    /* G  */ {0x2e709e, 0, 0x18, 0x420c4, 0xedc6, 0x1b, 0, 0x2526e, 1, 1, 1, 1, 0, 0x66666, 0x266666},
    /* H  */ {0xedc6, 1, 0x37, 0, 0x2e709e, 0x8f, 1, 0x18c4a, 1, 0, 1, 1, 0, 0x147ae, 0xa3d71},
    /* J  */ {0xedc6, 1, 0xd, 0, 0x76e3, 0x89, 0, 0x2526e, 0, 0, 1, 2, 0x113, 0, 0},
    /* K  */ {0x2e709e, 0, 0x37, 0, 0xedc6, 0x39, 0, 0xedc6, 1, 1, 1, 1, 0, 0x147ae, 0x400000},
    /* L  */ {0xedc6, 1, 0x89, 0, 0x153ad, 0x89, 0, 0x2526e, 0, 0, 1, 2, 0xea, 0, 0},
    /* M  */ {0xedc6, 1, 0x89, 0, 0x153ad, 0x89, 0, 0x2526e, 0, 0, 1, 2, 0xea, 0, 0},
    /* N  */ {0xedc6, 1, 0x89, 0, 0x153ad, 0x89, 0, 0x2526e, 0, 0, 1, 2, 0xea, 0, 0},
    /* P  */ {0x949b9, 0, 0xd, 0x3b717, 0x4755, 0x1b, 0, 0x2526e, 1, 1, 1, 1, 0, 0x66666, 0x266666},
    /* R  */ {0xedc6, 1, 0xd, 0, 0x76e3, 0x52, 0, 0x18c4a, 0, 0, 1, 2, 0xc0, 0, 0},
    /* RR */ {0x2526e, 1, 0x89, 0, 0x153ad, 0x37, 0, 0x2526e, 0, 0, 1, 2, 0xb3, 0, 0},
    /* S  */ {0xedc6, 1, 0x37, 0x12937, 0x76e3, 0xc0, 1, 0xedc6, 1, 1, 1, 1, 0, 0xa3d7, 0x66666},
    /* SJ */ {0x18c4a, 1, 0x6e, 0, 0xedc6, 0xc0, 1, 0x2526e, 1, 2, 1, 1, 0, 0x147ae, 0xae148},
    /* T  */ {0x2e709e, 0, 0x52, 0x13d08, 0x2f8e, 0x55, 0, 0xa9d6, 1, 1, 1, 1, 0, 0x147ae, 0x333333},
    /* TJ */ {0xedc6, 1, 0x37, 0x12937, 0x76e3, 0xc0, 1, 0xedc6, 1, 1, 1, 1, 0, 0xccccd, 0x666666},
    /* TH */ {0x2e709e, 1, 0x18, 0x10831, 0x5f1c, 0x39, 1, 0x17f81, 1, 1, 1, 1, 0, 0x147ae, 0xae148},
    /* V  */ {0xedc6, 1, 0x37, 0, 0xedc6, 0x37, 0, 0x18c4a, 0, 0, 1, 2, 0x7c, 0x19999a, 0},
    /* Z  */ {0xedc6, 1, 0x37, 0x12937, 0x76e3, 0xc0, 1, 0xedc6, 1, 1, 1, 1, 0, 0xa3d7, 0x66666},
};
static inline int mm_vindex(int32_t cons) { return mm_hi(mm_mpy(0x15, cons)); }

/* its trig routine. amp: the track's amp envelope */
static void mm_vo_trig(mm_vo_t *v, const int32_t *syn, int32_t amp)
{
    const mm_acc d = mm_shl(v->lev_b, 1);
    v->lev_b = mm_long(mm_sat(d), mm_lo(d));
    v->c_state = 1; v->c_level = 0;
    v->v_state = 2; v->v_count = 0;
    v->t_state = 3; v->t_level = 0x7ffff8;
    v->flag = 1;
    v->rr_state = 1; v->rr_level = 0; v->rr_count = 0xf;
    v->cons = syn[MM_CONS];
    int32_t q = mm_sat(mm_mpy(syn[MM_CLEN], syn[MM_CLEN]));
    q = mm_sat(mm_mpy(q, q));
    const mm_acc len = mm_mpy(0x562, q);       /* CLEN^4, in blocks */
    const int32_t clen = mm_sat(len);
    const mm_vset_t *s = &MM_VSET[mm_vindex(v->cons)];
    v->c_atk = s->atk;
    v->c_hold = s->hold_clen ? clen : 0;
    v->c_dec_n = s->dec_n; v->c_dec = s->dec; v->c_rel = s->rel;
    v->v_wait = s->wait_clen ? mm_sat(len + mm_w(s->wait)) : s->wait;
    v->v_atk = s->v_atk;
    if (s->first) v->v_state = 1;
    if (s->fade == 1) v->v_count = mm_sat(mm_mpy(amp, 0x89));
    if (s->vsw) {
        const int on = ((syn[MM_VSW] + 0x8000) >> 16 & 0xff) >= 0x40;      /* (lsr on the high word alone) */
        v->t_state = on ? 3 : 1;
        if (s->vsw == 2) v->t_level = on ? 0x7ffff8 : 0x770a3d;
    }
    if (s->count == 1) v->t_count = s->count_n;
    else if (s->count == 2) v->t_count = mm_sat(mm_w(clen) + mm_w(s->count_n));
    v->c_vol = mm_sat(mm_w(s->vol) + mm_mpy(s->vol_cvol, syn[MM_CVOL]));
}

/* a biquad over the block (P:$1471ac): y = 2 (c0 x + c1 x[-1] + c2 x[-2] - c3 y[-1] - c4 y[-2]) */
static void mm_vbiquad(const int32_t *c, int32_t *xs, int32_t *ys, const int32_t *in, int32_t *out)
{
#ifdef M2K_PI32_DSP
    extern void m4k_bq(int32_t *s, const int32_t *k, const int32_t *in, int32_t *out);
    int32_t s[] = {xs[0], xs[1], ys[0], ys[1]};
    m4k_bq(s, c, in, out);
    xs[0] = s[0]; xs[1] = s[1]; ys[0] = s[2]; ys[1] = s[3];
#else
    int32_t x1 = xs[0], x2 = xs[1], y1 = ys[0], y2 = ys[1];
    for (int n = 0; n < M2K_SUB; n++) {
        const int32_t x = in[n];
        const mm_acc a = mm_shl(mm_mpy(x, c[0]) + mm_mpy(x1, c[1]) + mm_mpy(x2, c[2]) - mm_mpy(c[3], y1) - mm_mpy(c[4], y2), 1);
        x2 = x1; x1 = x;
        y2 = y1; y1 = mm_sat(a);
        out[n] = y1;
    }
    xs[0] = x1; xs[1] = x2; ys[0] = y1; ys[1] = y2;
#endif
}

/* a formant resonator over the block (P:$1471f5, $147204), its coefficient and gain ramped from the last block's (a
 * sixteenth of the way a sample: a shift). sum: its output added to what out holds (the consonant's four in parallel) */
static void mm_formant(mm_vo_t *v, int chain, int k, int32_t freq, const int32_t *in, int32_t *out, int sum)
{
    const int32_t f = freq < 0 ? 0 : freq;     /* (the routines keep it at or above 0) */
    const mm_acc coef = mm_mpy(mm_curve(MM_FCOS, 139 + mm_hi(mm_mpy(f, 0x614))), MM_VCOSK[k]);
    const int32_t gain = mm_t3(MM_VGAIN, k * 1568 + mm_hi(mm_mpy(f, 0x620)));
    int32_t *last = v->ramp[chain][k];
    /* Both ramps start on whole words, take sixteen 1/16 steps towards
     * another signed word and cannot overshoot. Four fractional bits suffice. */
    const int32_t dg = mm_clip24(gain - last[0]), dc = mm_sat(coef - mm_w(last[1]));
    int32_t ga = last[0] * 16, ca = last[1] * 16;
    last[0] = gain;
    last[1] = mm_sat(coef);
    const int32_t rad = MM_VRAD[k];
#ifdef M2K_PI32_DSP
    extern void m4k_formant(int32_t *s, const int32_t *ctl, const int32_t *in, int32_t *out);
    const int32_t ctl[] = {ga, ca, dg, dc, rad, sum};
    m4k_formant(v->res[chain][k], ctl, in, out);
#else
    int32_t y1 = v->res[chain][k][0], y2 = v->res[chain][k][1];
    const int still = !dg && !dc;              /* nothing to ramp (most blocks): the gain and coefficient as they are */
    int32_t g = last[0], c = last[1];
    for (int n = 0; n < M2K_SUB; n++) {
        if (!still) {
            g = ga >> 4; c = ca >> 4;
            ga += dg;
            ca += dc;
        }
        const mm_acc a = mm_mac2(g, in[n], -2 * c, y1) - mm_mpy(y2, rad);
        y2 = y1;
        y1 = mm_sat(a);
        out[n] = sum ? mm_sat(mm_w(out[n]) + a) : y1;
    }
    v->res[chain][k][0] = y1;
    v->res[chain][k][1] = y2;
#endif
}

/* one block. syn: the SYN words; pitch: the kernel's index; amp: the track's amp envelope, 24 bits; out: mono */
MM_BLOCK mm_vo_block(mm_vo_t *v, const int32_t *syn, int32_t pitch, int32_t amp, int trig, int32_t *out)
{
    if (trig) mm_vo_trig(v, syn, amp);
    const int32_t fq = mm_sat(mm_freq(pitch));
    int32_t o[8], F[4];
    for (int i = 0; i < 8; i++) o[i] = 0;
    F[0] = mm_sat(mm_mpy(0x1300a8, syn[MM_VOC1]) + mm_w(0x3c0d29));
    F[1] = mm_sat(mm_w(0x49f427) + mm_mpy(0x19aa73, syn[MM_VOC2]));
    F[2] = 0x6277c6;
    F[3] = 0x679171;
    if (mm_w(F[2]) - mm_w(F[1]) < mm_w(0x1a52f)) F[2] = mm_sat(mm_w(F[1]) + mm_w(0x1a52f));
    int32_t per = fq;
    if (v->v_state <= 1) { for (int i = 0; i < 4; i++) F[i] = v->f[i]; per = v->f_freq; }   /* held while the consonant sounds */
    else { for (int i = 0; i < 4; i++) v->f[i] = F[i]; v->f_freq = fq; }

    /* the pulse: the kernel's oscillator, one impulse a period */
    {
        const mm_acc a = mm_w(per);
        const int t = mm_clb(a);
        const int32_t quot = mm_div(mm_w(0x2b1100), mm_sat(mm_normf(a, t)));
        const mm_acc period = mm_raw(mm_normf(mm_w(quot), t + 0x1d)), step[2] = {period, period};
        static const int32_t height[2] = {0x0ccccd, 0x0ccccd};
        int32_t pos = 0;
        mm_edges_t e;
        v->phase = mm_edges(v->phase, step, &pos, &e);
        mm_next_slot(v->ring, &v->slot);
        pos = 0;
        mm_impulses(v->ring, v->slot, &e, height, &pos);
    }
    /* the noise: each word the sum of the two before, the pair taken the other way round at each block */
    int32_t src[M2K_SUB], nz[M2K_SUB], con[M2K_SUB];
    {
        uint32_t b = v->noise[0], x1 = v->noise[1];
        for (int i = 0; i < M2K_SUB / 2; i++) {
            b = (b + x1) & 0xffffff;
            const uint32_t a = (x1 + b) & 0xffffff;
            nz[2 * i] = mm_sx(b);
            nz[2 * i + 1] = mm_sx(a);
            x1 = a;
        }
        v->noise[0] = x1;
        v->noise[1] = b;
    }
    {
        const int32_t wn = syn[MM_VOIC] >> 9, wp = (syn[MM_VOIC] - 0x800000) >> 1;
        const int32_t *ring = &v->ring[v->slot];
        for (int n = 0; n < M2K_SUB; n++) {
            src[n] = mm_sat(mm_mpy(nz[n], wn) + mm_mpy(wp, ring[n]));
            nz[n] >>= 3;                       /* (x 1/8) */
        }
    }

    /* the envelopes (P:$146a79): a state that ends runs the next one in the same block */
    int skip = 0;                              /* the last vowel still fading: the other two wait */
    if (v->v_state < 2) {
        const mm_acc a = mm_mpy(amp, v->v_level);
        if (a > mm_w(0x147ae)) { v->v_level = mm_sat(a - mm_w(0xedc6)); skip = 1; }
        else {
            v->v_level = 0;
            if (v->v_count > 0) { --v->v_count; skip = 1; }
            else v->v_state = 2;
        }
    }
    if (!skip) {
        if (v->v_state == 2) {
            if (v->v_wait > 0) --v->v_wait;
            else v->v_state = 3;
        }
        if (v->v_state > 2) {
            if (v->v_level > 0x7eb852) { v->v_level = 0x7fffac; v->v_state = 4; }
            else v->v_level = mm_sat(mm_w(v->v_level) + mm_w(v->v_atk));
        }
        int go = 1;                            /* the consonant's envelope */
        if (v->c_state < 2) {
            if (v->c_level > 0x7eb852) v->c_state = 2;
            else { v->c_level = mm_sat(mm_w(v->c_level) + mm_w(v->c_atk)); go = 0; }
        }
        if (go && v->c_state == 2) {
            if (v->c_hold > 0) { --v->c_hold; go = 0; }
            else v->c_state = 3;
        }
        if (go && v->c_state == 3) {
            if (v->c_dec_n > 0) { --v->c_dec_n; v->c_level = mm_sat(mm_w(v->c_level) - mm_w(v->c_dec)); go = 0; }
            else v->c_state = 4;
        }
        if (go && v->c_state > 3) {
            if (v->c_level >= 0x147ae) v->c_level = mm_sat(mm_w(v->c_level) - mm_w(v->c_rel));
            else { v->c_level = 0; v->c_state = 5; }
        }
        go = v->t_state == 2;                  /* the third: after its count the vowel's cut falls */
        if (v->t_state < 2) {
            if (v->t_count > 0) --v->t_count;
            else { ++v->t_state; go = 1; }
        }
        if (go) {
            if (v->t_level >= 0x147ae) v->t_level = mm_sat(mm_w(v->t_level) - mm_w(0x2526e));
            else { ++v->t_state; v->t_level = 0; }
        }
    }

    /* the consonant's routine (P:$146b3d .. $146f8f): the formants' offsets, and its noise into con */
    const int32_t E = v->c_level, V = v->v_level;
    const int idx = v->v_state == 1 || v->flag > 1 ? 0 : mm_vindex(v->cons);
    int32_t c[5], mix = 0;
    int filter = 0;                            /* 1: the noise through c into con; 2: the source through c, then mixed
                                                * back by E; 3: Z's */
#define MV_TO(target, k) mm_sat(mm_mpy(mm_sat(mm_w(target) - mm_w(F[k])), E))
#define MV_BQ(c0, c1, c2, c3, c4) (c[0] = (c0), c[1] = (c1), c[2] = (c2), c[3] = (c3), c[4] = (c4), filter = 1)
#define MV_NEG(x) ((int32_t)(x) - 0x1000000)   /* a coefficient with its top bit set */
#define MV_FLAG() do { if (v->v_state > 3) v->flag = 2; } while (0)
    switch (idx) {
    case 1: {                                  /* B */
        const int32_t w = mm_sat(mm_w(0x7ffff8) - mm_w(V));
        o[0] = mm_sat(-mm_mpy(mm_sat(mm_mpy(0xccccd, F[0])), w));
        o[1] = mm_sat(-mm_mpy(mm_sat(mm_mpy(0xccccd, F[1])), w));
        MV_FLAG();
        break;
    }
    case 2: case 14: case 17: {                /* D, S, TJ */
        const mm_acc a = mm_mpy(mm_sat(mm_w(idx == 2 ? 0x6af0dd : idx == 14 ? 0x6d68a3 : 0x66d3e8) - mm_w(F[1])), E);
        o[5] = mm_sat(a);
        o[1] = mm_sat(mm_mpy(mm_sat(a), idx == 17 ? 0x7eb852 : 0x400000));
        if (idx == 2) MV_BQ(0xb57fc, 0x16aff7, 0xb57fc, MV_NEG(0xdf712c), 0xdeec2);
        else if (idx == 14) MV_BQ(0x26729d, MV_NEG(0xb31ac6), 0x26729d, MV_NEG(0xbdbfc1), 0x178a36);
        else MV_BQ(0x56916, MV_NEG(0xf52dd4), 0x56916, 0x41abc5, 0x17501d);
        break;
    }
    case 3:                                    /* F */
        o[0] = o[4] = MV_TO(0x423899, 0);
        o[1] = o[5] = MV_TO(0x5747bc, 1);
        MV_BQ(0x44345, 0, MV_NEG(0xfbbcbb), 0x108b19, 0x377976);
        break;
    case 4:                                    /* G */
        o[2] = mm_sat(mm_mpy(mm_sat(mm_w(0x7ffff8) - mm_w(V)), 0x511c4c));
        MV_FLAG();
        MV_BQ(0xf879, 0x1f0f3, 0xf879, MV_NEG(0x98261c), 0x2bbbca);
        break;
    case 5:                                    /* H */
        o[0] = o[1] = o[2] = o[3] = mm_sat(mm_mpy(0x41cf5, mm_sat(mm_w(0x7ffff8) - mm_w(V))));
        o[4] = o[5] = o[6] = o[7] = mm_sat(mm_mpy(0x41cf5, E));
        MV_FLAG();
        MV_BQ(0x30e9a, 0x61d34, 0x30e9a, MV_NEG(0xad3392), 0x1f06d6);
        break;
    case 6:                                    /* J */
        o[0] = MV_TO(0x40543d, 0); o[1] = MV_TO(0x607e5b, 1); o[2] = MV_TO(0x652eba, 2);
        break;
    case 7:                                    /* K */
        o[2] = mm_sat(mm_mpy(mm_sat(mm_w(0x7ffff8) - mm_w(V)), 0x41cf5));
        o[6] = mm_sat(mm_mpy(mm_sat(mm_w(0x7ffff8) - mm_w(E)), 0x41cf5));
        MV_BQ(0x6a9d, 0xd53a, 0x6a9d, MV_NEG(0x8f6951), 0x324122);
        MV_FLAG();
        break;
    case 8: case 10:                           /* L, N */
        o[0] = MV_TO(0x3c0d29, 0); o[1] = MV_TO(0x5c2239, 1);
        if (idx == 8) { MV_BQ(0x3dcc43, MV_NEG(0x896360), 0x3dcc43, MV_NEG(0x896360), 0x3b9885); mix = mm_sat(mm_w(E) - mm_w(0x800000)); }
        else { MV_BQ(0x37f898, MV_NEG(0x91f8f7), 0x37f898, MV_NEG(0x91f8f7), 0x2ff130); mix = mm_sat(mm_w(E) - mm_w(0x7ffff8)); }
        filter = 2;
        break;
    case 9:                                    /* M */
        o[0] = mm_sat(-mm_mpy(0x1b2583, E));
        MV_BQ(0x3bbcbb, MV_NEG(0x89bc72), 0x3bbcbb, MV_NEG(0x89bc72), 0x377976);
        mix = mm_sat(mm_w(E) - mm_w(0x7ffff8));
        filter = 2;
        break;
    case 11: {                                 /* P */
        const int32_t w = mm_sat(mm_w(0x7ffff8) - mm_w(V));
        o[4] = mm_sat(-mm_mpy(mm_sat(mm_mpy(0x266666, F[0])), w));
        o[0] = mm_sat(mm_mpy(o[4], 0x400000));
        o[5] = mm_sat(-mm_mpy(mm_sat(mm_mpy(0x266666, F[1])), w));
        o[1] = mm_sat(mm_mpy(o[5], 0x400000));
        if (v->c_state > 4) v->flag = 2;
        MV_BQ(0x4b6f, 0x96dd, 0x4b6f, MV_NEG(0x8cdb9b), 0x345220);
        break;
    }
    case 12:                                   /* R */
        o[0] = mm_sat(-mm_mpy(0x3c0d29, E));
        o[2] = MV_TO(0x5aa728, 2);
        break;
    case 13: {                                 /* RR: a tremolo on the first formant and the source */
        int go = 1;
        if (v->rr_state < 2) {
            if (v->rr_level >= 0x7eb852) { v->rr_level = 0x7fffac; v->rr_state = 2; }
            else { v->rr_level = mm_sat(mm_w(v->rr_level) + mm_w(0x28f5c)); go = 0; }
        }
        if (go && v->rr_state == 2) {
            if (v->rr_count > 0) { --v->rr_count; go = 0; }
            else { v->rr_count = 0xf; v->rr_state = 3; }
        }
        if (go && v->rr_state == 3) {
            if (v->rr_level > 0x28f5c) { v->rr_level = mm_sat(mm_w(v->rr_level) - mm_w(0x28f5c)); go = 0; }
            else { v->rr_level = 0; v->rr_state = 4; }
        }
        if (go && v->rr_state > 3) {
            if (v->rr_count > 0) --v->rr_count;
            else { v->rr_count = 0xf; v->rr_state = 1; }
        }
        o[0] = mm_sat(-mm_mpy(0x3c0d29, mm_sat(mm_mpy(v->rr_level, E))));
        o[2] = MV_TO(0x5aa728, 2);
        const int32_t w = mm_sat(mm_w(0x7fffac) - mm_mpy(0x59999a, E));
        for (int n = 0; n < M2K_SUB; n++) src[n] = mm_sat(mm_mpy(src[n], w));
        if (v->c_state == 5) v->flag = 2;
        break;
    }
    case 15: case 18:                          /* SJ, TH */
        o[0] = o[4] = MV_TO(0x40543d, 0);
        o[1] = o[5] = MV_TO(0x607e5b, 1);
        o[6] = MV_TO(0x652eba, 2);
        MV_BQ(0x1da8c4, 0, MV_NEG(0xe2573c), MV_NEG(0xdabcb2), 0x4ae79);
        break;
    case 16:                                   /* T */
        o[1] = o[5] = MV_TO(0x6262b7, 1);
        MV_BQ(0x4774a, 0x8ee95, 0x4774a, MV_NEG(0xb7e897), 0x19f492);
        break;
    case 19:                                   /* V */
        o[0] = MV_TO(0x423899, 0); o[1] = MV_TO(0x5747bc, 1);
        MV_BQ(0x24ab6, MV_NEG(0xfb6a94), 0x24ab6, 0x597817, 0x22a2f0);
        break;
    case 20:                                   /* Z: the source with half the noise through the filter, mixed back */
        o[0] = MV_TO(0x40543d, 0); o[1] = MV_TO(0x607e5b, 1);
        for (int n = 0; n < M2K_SUB; n++) nz[n] = mm_sat(mm_w(src[n]) + (mm_w(nz[n]) >> 1));
        MV_BQ(0x3cdb1f, MV_NEG(0x8649c2), 0x3cdb1f, MV_NEG(0x867152), 0x39ddcf);
        mix = mm_sat(mm_w(E) - mm_w(0x7ffff8));
        filter = 3;
        break;
    default: break;
    }
#undef MV_TO
#undef MV_BQ
#undef MV_NEG
#undef MV_FLAG
    if (filter == 0) m_cpy(con, nz, sizeof con);
    else mm_vbiquad(c, v->nf_x, v->nf_y, filter == 2 ? src : nz, con);
    if (filter >= 2)
        for (int n = 0; n < M2K_SUB; n++) src[n] = mm_sat(mm_mpy(con[n], E) + mm_mpy(src[n], mix));

    /* the formants: four in series for the voice, the same four in parallel for the consonant */
    int32_t a[M2K_SUB], b[M2K_SUB];
    m_set(b, 0, sizeof b);
    mm_formant(v, 0, 0, mm_sat(mm_w(o[0]) + mm_w(F[0])), src, a, 0);
    mm_formant(v, 0, 1, mm_sat(mm_w(o[1]) + mm_w(F[1])), a, src, 0);
    mm_formant(v, 0, 2, mm_sat(mm_w(o[2]) + mm_w(F[2])), src, a, 0);
    mm_formant(v, 0, 3, mm_sat(mm_w(o[3]) + mm_w(F[3])), a, src, 0);
    for (int k = 0; k < 4; k++) mm_formant(v, 1, k, mm_sat(mm_w(o[4 + k]) + mm_w(F[k])), con, b, 1);

    /* the voice's level, followed through two poles at a rate by the pitch, and the gain that evens it out */
    mm_acc level;
    {
        const int32_t rate = mm_sat(mm_w(fq) + mm_w(0x20c5));
#ifdef M2K_PI32_DSP
        extern void m4k_follow(mm_acc *p, int32_t rate, const int32_t *src);
        mm_acc p[] = {v->lev_b, v->lev_a};
        m4k_follow(p, rate * 2, src);
        const mm_acc lb = p[0], la = p[1];
#else
        mm_acc lb = v->lev_b, la = v->lev_a;
        for (int n = 0; n < M2K_SUB; n++) {
            const int32_t al = mm_sat(la);
            const mm_acc p = mm_mpy(mm_sat(lb), rate);
            lb += mm_mpy(src[n], src[n]) - p;
            la += p - mm_mpy(al, rate);
        }
#endif
        v->lev_b = mm_long(mm_sat(lb), mm_lo(lb));
        v->lev_a = mm_long(mm_sat(la), mm_lo(la));
        level = la;
    }
    int32_t even;
    {
        mm_acc l = level | ((mm_acc)1 << 24);
        const int n = mm_clb(l);
        l = mm_normf(l, n);
        const int r1 = mm_hi(mm_mpy(0x200, mm_hi(l)));
        const mm_acc lg = mm_shl(mm_long(-n, (uint32_t)MM_VLOG[(r1 - 0x100) & 0xff]), 17);
        mm_acc x = mm_w(0x600000) - lg;
        if (x < 0) x = 0;
        x = mm_rnd(x >> 7);
        const int shift = mm_hi(x >> 11) & 0x3f, frac = mm_hi(x) & 0x7ff;
        even = mm_sat(mm_shl(mm_w(MM_EXP[0x7ff - frac]) >> shift, 12));
    }
    const int32_t held = v->v_state == 1 ? 0x7ffff8 : mm_sat(mm_shl(mm_w(amp), 8));
    v->v_level = mm_sat(mm_mpy(v->t_level, mm_sat(mm_mpy(v->v_level, held))));
    {
        const mm_acc gain = mm_mpy(even, v->v_level);
        const int32_t g1 = mm_sat(gain), cv = v->c_vol;
        const int32_t dg = mm_sat(gain - mm_w(v->g_last)), de = mm_clip24(v->c_level - v->e_last);
        int32_t ga = v->g_last * 16, ea = v->e_last * 16;
        const int cons = cv && (v->e_last || v->c_level);      /* (else its two products are of 0: left out) */
        v->g_last = g1;
        v->e_last = v->c_level;
#ifdef M2K_PI32_DSP
        extern void m4k_vgain(const int32_t *p, const int32_t *src, const int32_t *b, int32_t *out);
        const int32_t p[] = {ga, ea, dg, de, cons ? cv : 0};
        m4k_vgain(p, src, b, a);
#else
        for (int n = 0; n < M2K_SUB; n++) {
            const int32_t g = ga >> 4, e = ea >> 4;
            ga += dg;
            ea += de;
            mm_acc y = mm_shl(mm_mpy(g, src[n]), 12);
            if (cons) y += mm_mpy(e, mm_sat(mm_mpy(b[n], cv)));
            a[n] = mm_sat(y);
        }
#endif
    }
    static const int32_t shape[5] = {0x3fffd6, 0x941206 - 0x1000000, 0x2e6f69, 0x8b8d50 - 0x1000000, 0x372839};
    mm_vbiquad(shape, v->of_x, v->of_y, a, out);
}

/* ------------------------------------------------------------------------------------------------ DYNAMIX */
/* The Monomachine's FX-DYNAMIX, a compressor (its audio routine P:$1477e6; the owner's mono_dynamix.h): the input x
 * INP^2 x 4; the louder side's power through a one-pole (RMS); the gain's target 2^-(RAT x (level - THRS)) in log2; the
 * gain after it a sample at a time, with ATK's one-pole, or REL's on a sample where the target has risen; out
 * (1 - MIX) x dry + MIX x (1 + 255 GAIN^2) x gain x dry. From its start the gain rises from 0, as the unit's.
 * Its knobs mean other things than MONO2K's FX-DYNMX's did on the same page (GAIN 64 is +36 dB here, +12 there; INP's
 * unity 64, not 100; another detector): a pattern or a sound saved before is turned as it is read (m2k_factory.c's
 * dyn_m4k) */
typedef struct {
    mm_acc power;                      /* the detector's smoothed power */
    int32_t gain, target;              /* the gain at the end of the last block, and the last sample's target */
} mm_dx_t;

static void mm_dx_init(mm_dx_t *x) { m_set(x, 0, sizeof *x); }

static inline int mm_dx_index(int32_t ctl) { return mm_sat(mm_mpy(ctl, 0x80)); }      /* a knob's word: 0 .. 127 */

/* one block. ctl: the block words of ATK REL THRS MIX RAT GAIN RMS INP. alike: both sides hear the same (in[1] not
 * read): the machine has no memory of its own for a side, so one is worked out, the other its copy */
MM_BLOCK mm_dx_block(mm_dx_t *x, const int32_t *ctl, int32_t in[2][M2K_SUB], int alike, int32_t out[2][M2K_SUB])
{
    int32_t dry[2][M2K_SUB], gain[M2K_SUB];
    const int sides = alike ? 1 : 2;
    const int32_t g_in = mm_sat(mm_mpy(ctl[7], ctl[7]));
    for (int c = 0; c < sides; c++)
#ifdef M2K_PI32_DSP
        m4k_drive(in[c], dry[c], 0, g_in);
#else
        for (int i = 0; i < M2K_SUB; i++) dry[c][i] = mm_sat(mm_shl(mm_mpy(in[c][i], g_in), 2));
#endif

    const int32_t avg = MM_FAST[mm_dx_index(ctl[6])];
    const mm_acc thr = mm_mpy(ctl[2], -0x300000) + mm_w(0x320000);
    const int32_t slope = mm_sat(mm_shl(mm_w(0x400000) - mm_mpy(ctl[4], 0x3fc000), 1));   /* 1 / the ratio */
    const int32_t atk = MM_FAST[mm_dx_index(ctl[0])], rel = MM_SLOW[mm_dx_index(ctl[1])];
#ifdef M2K_PI32_DSP
    extern void m4k_detector(int32_t *, const int32_t *, const int32_t *, int32_t *);
    extern void m4k_makeup(const int32_t *, const int32_t *, const int32_t *, int32_t *);
    /* Both smoothed states are convex combinations of unsigned 23-bit
     * words with coefficients <= 1581119. Keep all 24 fractional bits. */
    int32_t cfg[] = {(int32_t)mm_lo(x->power), mm_hi(x->power), x->gain, x->target,
                     avg * 512, slope, mm_hi(thr), (int32_t)(mm_lo(thr) >> 17),
                     atk * 512, rel * 512, (int32_t)(intptr_t)MM_VLOG, (int32_t)(intptr_t)MM_EXP};
    m4k_detector(cfg, dry[0], dry[!alike], gain);
    x->power = mm_long(cfg[1], (uint32_t)cfg[0]);
    x->gain = cfg[2]; x->target = cfg[3];
#else
    mm_acc g = mm_w(x->gain);
    for (int i = 0; i < M2K_SUB; i++) {
        /* the detector: the louder side's power */
        mm_acc l = mm_mpy(dry[0][i], dry[0][i]);
        if (!alike) { const mm_acc r = mm_mpy(dry[1][i], dry[1][i]); if (r > l) l = r; }
        x->power += mm_mpy(avg, mm_sat(l) - mm_sat(x->power));
        /* its log2 as the unit has it (normalised, the mantissa's from the table), and the cut in 1 / 2048 octaves */
        mm_acc a = x->power | ((mm_acc)1 << 24);
        const int t = mm_clb(a);
        a = mm_normf(a, t);
        const mm_acc lg = mm_shl(mm_w(-t) | MM_VLOG[mm_sat(mm_mpy(mm_hi(a), 0x200)) - 256], 17);
        mm_acc cut = mm_mpy(slope, mm_sat(lg - thr)) + mm_w(mm_sat(thr)) - mm_w(mm_sat(lg));
        if (cut < 0) cut = 0;
        const int32_t r = mm_hi(mm_rnd(cut >> 7));
        const int32_t target = mm_hi(mm_w(MM_EXP[2047 - (r & 0x7ff)]) >> ((r >> 11) & 0x3f));
        /* the gain after the target */
        const int32_t c = x->target >= target ? atk : rel;
        x->target = target;
        g += mm_mpy(c, target - mm_sat(g));
        gain[i] = mm_sat(g);
    }
    x->gain = mm_sat(g);
#endif

    const int32_t keep = mm_sat(mm_w(MM_ONE) - mm_w(ctl[3]));
    const int32_t makeup = mm_sat(mm_mpy(mm_sat(mm_mpy(ctl[5], ctl[5])), 0x7f8000) + mm_w(0x8000));
    const int32_t wet = mm_sat(mm_mpy(ctl[3], makeup));
    for (int c = 0; c < sides; c++)
#ifdef M2K_PI32_DSP
        m4k_makeup((const int32_t[]){keep, wet}, dry[c], gain, out[c]);
#else
        for (int i = 0; i < M2K_SUB; i++) {
            const int32_t squeezed = mm_sat(mm_mpy(dry[c][i], gain[i]));
            out[c][i] = mm_sat(mm_s56(mm_shl(mm_mpy(squeezed, wet), 8) + mm_mpy(keep, dry[c][i])));
        }
#endif
    if (alike) m_cpy(out[1], out[0], sizeof out[0]);
}

/* ---------------------------------------------------------------------------------------------------- AMP */
/* The Monomachine's amp envelope (the kernel's P:$88e .. $8d7; the owner's mf_amp): a straight rise of MM_ATTACK[ATK]
 * a block from wherever it is, a hold of HOLD / 32 beats by the tempo, then DEC's fall, a factor a block (127: none);
 * a note's end goes to REL's fall from any stage, a stop to a quick one. m2k_dsp.c's env_amp runs it wherever the amp
 * has no sustain (MONO2K's ADSR, SUS past 0, is its own, on these times) */
typedef struct { int32_t stage, level, held; } mm_amp_t;       /* 0 attack 1 hold 2 decay 3 release 4 quick release */

static void mm_amp_init(mm_amp_t *e) { e->stage = 3; e->level = 0; e->held = 0; }

/* one block. note: 1 a note on, 2 its end, 3 a stop, 0 nothing new; amp: the block words of ATK HOLD DEC REL; recip:
 * 0x800000 / (24 x BPM) */
static void mm_amp_env(mm_amp_t *e, int note, const int32_t *amp, int32_t recip)
{
    if (note == 1) e->stage = 0;
    else if (note >= 2) e->stage = note == 3 ? 4 : 3;
    if (e->stage == 0) {
        const mm_acc a = mm_w(e->level) + mm_w(MM_ATTACK[(amp[0] >> 16) & 127]);
        e->level = mm_sat(a);
        if (a > mm_w(MM_ONE) + 0xffffff) e->stage = e->held = 1;
    } else if (e->stage == 1) {
        const int32_t hold = amp[1] < 0x10000 ? 0 : amp[1];
        const mm_acc limit = mm_shl(mm_mpy(mm_sat(mm_mpy(recip, hold)), 0x791fd0), 1), a = mm_w(e->held) + mm_w(1);
        if (a > limit) e->stage = 2;
        else e->held = mm_sat(a);
    } else {
        const int32_t knob = e->stage == 2 ? amp[2] : e->stage == 3 ? amp[3] : 0x200000;
        const int k = mm_hi(mm_rnd((mm_w(knob) + mm_w(0x7fff)) >> 16));
        e->level = mm_sat(-mm_mpy(e->level, MM_DECAY[k < 0 ? 0 : k > 128 ? 128 : k]));
    }
}

/* -------------------------------------------------------------------------------------------- FX-CHORUS
 * Three swept taps per side. The two rings cost 12 KiB together: each 24-bit sample is a signed high halfword
 * and a low byte. No unaligned accesses, and no truncation in the feedback path. */
#define MM_CH_LEN 2048
typedef struct {
    int16_t hi[MM_CH_LEN];
    uint8_t lo[MM_CH_LEN];
} mm_ch_line_t;

typedef struct {
    mm_acc delay, depth;
    int32_t sn, cs, width, rs, rc, span, lp[2];
    int pos, fill;
} mm_ch_t;

static void mm_ch_init(mm_ch_t *h, int32_t del)
{
    m_set(h, 0, sizeof *h);
    h->sn = -MM_ONE - 1;
    h->delay = mm_w(mm_sat(mm_mpy(del, -992)));
    /* The unit mutes the taps for one whole turn of the rings. Overwrite every sample before reading any. */
    h->fill = MM_CH_LEN / M2K_SUB;
}

#ifdef M2K_PI32_DSP
_Static_assert(MM_CH_LEN == 2048 && __builtin_offsetof(mm_ch_line_t, lo) == 4096, "FM-1 tap layout");
typedef struct { mm_acc d, step; int32_t span, dw; } mm_sweep_t;
_Static_assert(__builtin_offsetof(mm_ch_t, cs) == __builtin_offsetof(mm_ch_t, sn) + 4 &&
               __builtin_offsetof(mm_sweep_t, span) == 16, "FM-1 oscillator and tap ramps");
extern void m4k_sweep(const mm_ch_line_t *, const mm_sweep_t *, const int32_t (*)[16], int32_t *);
extern void m4k_rotate(int32_t (*)[16], const int32_t *);
extern void m4k_ch_mix(int32_t *, const int32_t *, const int32_t *, int16_t *);
#else
static inline int32_t mm_ch_tap(const mm_ch_line_t *r, mm_acc d, int32_t span, int32_t phase)
{
    const mm_acc at = d + (mm_mpy(phase, span) >> 8);
    const int j = (int)(at >> 24) & (MM_CH_LEN - 1), k = (j + 1) & (MM_CH_LEN - 1);
    const int32_t a = r->hi[j] * 256 + r->lo[j], b = r->hi[k] * 256 + r->lo[k];
    return a + (int32_t)mul_sh(b - a, mm_lo(at), 24);
}
#endif

/* DEL DEP SPD MIX FB WID LP INP. The right pair is rotated by WID before making its 120 and 240 degree phases. */
/* The taps only see the rings at the start of this block. On two cores this part can run
 * alongside the source, even at minimum DEL. Leave the new input and feedback for mm_ch_mix. */
MM_BLOCK mm_ch_read(mm_ch_t *h, const mm_ch_line_t line[2], const int32_t *p, int32_t taps[2][M2K_SUB])
{
    const int32_t glide = 0x28f5c;
    const int32_t rate = mm_sat(mm_mpy(mm_sat(mm_mpy(p[2], p[2])), 0x956));

    /* 2% glides per block, ramps within the block. The width and span ramps start on whole words:
     * four fractional bits suffice (a 24-bit word x 16, plus at most fifteen steps). */
    int32_t rs = h->rs * 16, rc = h->rc * 16, span = h->span * 16;
    h->width = mm_sat(mm_w(h->width) + mm_mpy(p[5] - h->width, glide));
    const int k = h->width >> 12;
    h->rs = MM_SINE[k];
    h->rc = MM_SINE[k + 2048];
    const int32_t ds = h->rs - (rs >> 4), dc = h->rc - (rc >> 4);
    mm_acc d = h->delay;
    const int32_t target = mm_sat(mm_mpy(p[0], -992)) - 16;
    h->delay += mm_mpy(target - mm_sat(d), glide);
    h->depth += mm_mpy(-p[1] - mm_sat(h->depth), glide);
    h->span = mm_sat(mm_mpy(mm_sat(h->depth), mm_sat((h->delay + mm_w(16)) * 256)));
    const int32_t dw = h->span - (span >> 4);
    const mm_acc step = (h->delay - d + mm_w(16)) >> 4;
    d += mm_w(h->pos);

#ifdef M2K_PI32_DSP
    extern void m4k_ens_lfo(int32_t *state, int32_t phase[2][16], int32_t rate);
    int32_t phase[2][16];
    m4k_ens_lfo(&h->sn, phase, rate);
    if (h->fill) {
        m_set(taps, 0, 2 * M2K_SUB * sizeof **taps);
        return;
    }
    const mm_sweep_t sweep = {d, step, span, dw};
    const int32_t rot[] = {rs, rc, ds, dc};
    m4k_sweep(line, &sweep, phase, taps[0]);
    m4k_rotate(phase, rot);
    m4k_sweep(line + 1, &sweep, phase, taps[1]);
#else
    mm_acc s = mm_w(h->sn), co = mm_w(h->cs);
    int32_t late = h->sn;
    for (int i = 0; i < M2K_SUB; i++, d += step, rs += ds, rc += dc, span += dw) {
        const int32_t sn = (int32_t)(s >> 24), cs = (int32_t)(co >> 24);
        co = mm_sat48(co - mm_mpy(late, rate));
        late = sn;
        s = mm_sat48(s + mm_mpy(cs, rate));
        int32_t x = cs, y = sn;
        for (int c = 0; c < 2; c++) {
            int32_t wet = 0;
            if (!h->fill) {
                if (c) {
                    x = mm_sat(2 * dot(rc >> 4, cs, rs >> 4, sn));
                    y = mm_sat(2 * dot(rc >> 4, sn, -(rs >> 4), cs));
                }
                const mm_acc a = mm_w(-x) >> 1, b = mm_mpy(0x6ed9ec, y);
                const int32_t sum = mm_ch_tap(&line[c], d, span >> 4, x)
                                  + mm_ch_tap(&line[c], d, span >> 4, mm_sat(a + b))
                                  + mm_ch_tap(&line[c], d, span >> 4, mm_sat(a - b));
                wet = mm_sat(mm_mpy(0x2aaaaa, sum));   /* (1/3 x the open gate), truncated before the sum */
            }
            taps[c][i] = wet;
        }
    }
    h->sn = (int32_t)(s >> 24);
    h->cs = (int32_t)(co >> 24);
#endif
}

MM_BLOCK mm_ch_mix(mm_ch_t *h, mm_ch_line_t line[2], const int32_t *p, const int32_t in[2][M2K_SUB],
                   const int32_t taps[2][M2K_SUB], int32_t out[2][M2K_SUB])
{
    const int32_t mix = p[3], keep = MM_ONE - mix;
    const int32_t gain = mm_sat(mm_mpy(p[7], p[7]));
    const int32_t fb = -p[4] - 0xfd71;
    const int32_t back = mm_sat(mm_w(fb)), thru = mm_sat(mm_w(MM_ONE - fb) >> 1);
    const int32_t coef = MM_TONE[p[6] >> 16];
    for (int c = 0; c < 2; c++) {
#ifdef M2K_PI32_DSP
        int32_t cfg[] = {gain, thru, back, coef, keep, mix, h->lp[c],
                         (int32_t)(intptr_t)(line[c].lo + h->pos), (int32_t)(intptr_t)out[c]};
        m4k_ch_mix(cfg, in[c], taps[c], line[c].hi + h->pos);
        h->lp[c] = cfg[6];
#else
        mm_acc lp = mm_w(h->lp[c]);
        for (int i = 0; i < M2K_SUB; i++) {
            const int32_t wet = taps[c][i];
            const int32_t dry = mm_sat(mm_mpy(in[c][i], gain) * 4);
            const int32_t prev = mm_sat(lp);
            lp += mm_mpy(wet - prev, coef);
            const int32_t v = mm_sat(2 * dot(dry, thru, back, prev));
            line[c].hi[h->pos + i] = (int16_t)(v >> 8);
            line[c].lo[h->pos + i] = (uint8_t)v;
            out[c][i] = mm_sat(2 * dot(keep, dry, mix, wet));
        }
        h->lp[c] = mm_sat(lp);
#endif
    }
    h->pos = (h->pos + M2K_SUB) & (MM_CH_LEN - 1);
    if (h->fill) h->fill--;
}

static void mm_ch_block(mm_ch_t *h, mm_ch_line_t line[2], const int32_t *p,
                        const int32_t in[2][M2K_SUB], int32_t out[2][M2K_SUB])
{
    mm_ch_read(h, line, p, out);
    mm_ch_mix(h, line, p, in, out, out);
}
