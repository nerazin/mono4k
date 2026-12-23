/* SPDX-License-Identifier: GPL-3.0-only */
/* MONO4K track EQ, filters and DIST. Derived from the fixed-point mono-track-clap core
 * for OS 1.32B. Input and output are signed 24-bit samples, in blocks of 16 at 44100 Hz.
 * Coefficients and ramps are shared by the two channels. All state belongs to the track. */

typedef struct {
    int32_t x[2], ap[2], up[3], hp_in[2], down[5], prev[2];
    mm_acc lp[2], hp[2], smooth[2], dc[2];
} mm_fchan_t;

typedef struct { int32_t a, b, gain; } mm_pair_t;

typedef struct {
    mm_pair_t end, mid;
    int16_t step, shifted;
    int16_t target, q8;
    int32_t drive;
} mm_res_t;

typedef struct {
    mm_fchan_t ch[2];
    mm_res_t lp, hp;
    int32_t f, g, t, c;
    int32_t eq[4];
    int16_t eqf, eqg;
    uint8_t stereo, machine;
    int16_t dist8;
    int32_t clip, comp;
} mm_filter_t;

typedef struct {
    mm_pair_t lp[16], hp[16];
    int32_t f[16], g[16], t[16], c[16];
    int32_t clip, fixed;
    int32_t *low, *left;
} mm_coeff_t;

enum { FIX_LP = 1, FIX_HP = 2, FIX_SMOOTH = 4, FIX_DC = 8 };

/* The filter's axis has 128 steps per octave. Q8 knobs, 24-bit envelope and 2048 pitch
 * units per octave. BASE first rounds to even. Keep the fractional position through both
 * signed-square modulations and key tracking, truncating HP and LP separately. */
static inline int32_t mm_offset(int32_t v, int32_t env)
{
    v -= 64 * 256;
    int32_t depth = (v * (v < 0 ? -v : v)) >> 5;         /* |v| <= 2^14 */
    return (int32_t)mul_sh(depth, env, 23) * 7;
}

static void mm_positions(int32_t base, int32_t width, int32_t bof, int32_t wof, int32_t env,
                         int32_t pitch, int32_t *hp, int32_t *lp)
{
    const int32_t step = ((base + 7 + ((base >> 4) & 1)) >> 4) - 128;
    int32_t a = step * 32768 + mm_offset(bof, env);
    if (a > 1792 * 32768) a = 1792 * 32768;
    a += pitch * 2048;
    *hp = a >> 15;
    a += width * 2048 + mm_offset(wof, env);
    *lp = a < 0 ? 0 : a >> 15;
}

/* The DSP quotient here is floor(2^(31+n) / d). Two word divisions, the remainder
 * fits even at n=8 as d is a positive 24-bit fraction. */
static inline int32_t mm_recip(uint32_t d, int n)
{
    return (int32_t)(((0x80000000u / d) << n) + ((0x80000000u % d) << n) / d);
}

/* Only a change of quantised controls needs the reciprocal and table
 * lookups. Keep the small test in the channel setup on the FM-1. */
MM_BLOCK mm_eq_change(mm_filter_t *s, int f, int g)
{
    s->eqf = (int16_t)f;
    s->eqg = (int16_t)g;
    const int32_t w = mm_curve(MM_EQW, f), cut = g < 63 ? mm_t3(MM_EQCUT, g) : MM_ONE;
    const int32_t cosine = mm_curve(MM_FCOS, f + 527);
    const int32_t q = mm_recip((uint32_t)(w + cut) >> 1, 8);
    const int32_t k = (int32_t)mul_sh(q, cut - w, 17);
    s->eq[0] = (int32_t)mul_sh(-cosine, k + 0x800000, 24);
    s->eq[1] = k;
    s->eq[2] = mm_t3(MM_EQDRY, g);
    s->eq[3] = mm_t3(MM_EQAP, g);
}

static inline void mm_eq(mm_filter_t *s, int32_t eqf8, int32_t eqg8)
{
    const int f = (eqf8 * 1199) >> 15, g = eqg8 >> 8;
    if (s->eqf != f || s->eqg != g || !s->eq[2]) mm_eq_change(s, f, g);
}

/* Retain the low word in the pole pair's normalization, especially at bass cutoffs.
 * The smallest sine times radius on this axis is greater than 2048. */
static mm_pair_t mm_pair(int step, int32_t radius, int32_t drive)
{
    const int32_t co = mm_curve(MM_FCOS, step), si = mm_curve(MM_FSIN, step);
    if (radius > 0x7fffa4) radius = 0x7fffa4;
    const mm_acc a = mm_mpy(co, radius);
    mm_pair_t k;
    k.a = mm_sat(a - mm_w(0x800000));
    k.b = (int32_t)mul_sh(radius, si, 23);
    const mm_acc d = (mm_mpy(radius, radius) >> 1) - a + mm_w(0x400000);
    const int32_t q = mm_recip((uint32_t)k.b, 3);
    k.gain = mm_sat(mm_shl(mm_dmul(q, d), 10));
    if (drive >= 0) k.gain = mm_sat(mm_mpy(drive, k.gain));
    return k;
}

static inline int32_t mm_radius(int i)
{
    return mm_curve(MM_FRAD, i < -639 ? 0 : i + 639);
}

/* Both ramps start at their first control point and stop one sample short of the
 * next. The differences times seven fit 28 bits. */
static void mm_ramp8(mm_pair_t *p, mm_pair_t x, mm_pair_t y)
{
    int32_t a = x.a * 8, b = x.b * 8, g = x.gain * 8;
    for (int j = 0; j < 8; j++) {
        p[j].a = a >> 3; p[j].b = b >> 3; p[j].gain = g >> 3;
        a += y.a - x.a; b += y.b - x.b; g += y.gain - x.gain;
    }
}

static int mm_resonator(mm_res_t *s, int target, int32_t q8, int track, int32_t drive, mm_pair_t *r)
{
    /* The fractional radius still moves the midpoint on a held note. Only reuse both
     * sets of coefficients after the previous step AND radius have settled. */
    const mm_pair_t start = s->end;
    if (s->target != target || s->q8 != q8 || s->drive != drive || !start.b) {
        const int step = CLAMP(target, 0, 1599);
        const int over1 = target > 1471 ? target - 1471 : 0;
        const int over2 = target > 1599 ? target - 1599 : 0;
        const int32_t damp = 2 * (-525 * step - 6554 * over1 + track * over2);
        const int32_t q = damp <= -0x800000 ? 0 : (int32_t)mul_sh(0x800000 + damp, q8, 15);
        const mm_acc b = mm_w(step) + mm_mpy(-1774, q);
        const int shifted = mm_hi(b);
        const mm_acc half = (b + mm_w(s->shifted)) >> 1;
        const int mid = mm_hi(half);
        int32_t radius = mm_radius(mid);
        if (mm_lo(half)) radius += (int32_t)mul_sh(mm_radius(mid + 1) - radius, (int32_t)mm_lo(half), 23);
        /* The fractional multiply doubles the half-step interpolation weight. */
        s->mid = mm_pair((s->step + step + 1) >> 1, radius, drive);
        s->end = mm_pair(step, mm_radius(shifted), drive);
        s->target = (int16_t)target;
        s->q8 = (int16_t)(step == s->step && shifted == s->shifted ? q8 : -1);
        s->drive = drive;
        s->step = (int16_t)step;
        s->shifted = (int16_t)shifted;
    } else if (s->mid.a == start.a && s->mid.b == start.b && s->mid.gain == start.gain) {
        r[0] = start;
        return 1;
    }
    mm_ramp8(r, start, s->mid);
    mm_ramp8(r + 8, s->mid, s->end);
    return 0;
}

static void mm_ramp16(int32_t *r, int32_t *last, int32_t to)
{
    int32_t x = *last * 16, d = to - *last;             /* values in [0, 2^23) */
    for (int i = 0; i < 16; i++, x += d) r[i] = x >> 4;
    *last = to;
}

/* Machine-dependent headroom. Form the reciprocal at compile time. */
MM_BLOCK mm_coeff(mm_filter_t *s, mm_coeff_t *k, int machine, int hp, int lp, int32_t hq8,
                     int32_t lq8, int32_t dist8)
{
    /* Only the resonator pair depends on Q. Even while its midpoint
     * moves, f/g and t/c can be stationary. A valid clip is positive. */
    const int same = s->clip && machine == s->machine && dist8 == s->dist8;
    k->fixed = 0;
    k->low = 0;
    if (same && hp == s->hp.target) {
        k->t[0] = s->t; k->c[0] = s->c;
        k->fixed |= FIX_DC;
    }
    if (same && lp == s->lp.target) {
        k->f[0] = s->f; k->g[0] = s->g;
        k->fixed |= FIX_SMOOTH;
    }
    int32_t drive = s->lp.drive;
    /* A pitch or envelope sweep changes f, but neither the machine's
     * headroom nor the drive compensation. Keep the rounded multiplier
     * so each new f still gets its own, unaltered Q23 product. */
    if (!same) {
        int32_t room, reciprocal;
#define ROOM(v) do { room = (v); reciprocal = (int32_t)((1LL << 42) / (v)); } while (0)
        switch (machine) {
        case M_SAW: ROOM(0x0a05bc); break;
        case M_PUL: case M_VOX: ROOM(0x19999a); break;
        case M_ENS: ROOM(0x280000); break;
        case M_WAV: ROOM(0x100000); break;
        default: ROOM(0x200000); break;
        }
#undef ROOM
        drive = mm_t3(MM_FDRIVE, dist8 < 16384 ? dist8 >> 6 : 255);
        const int32_t over = dist8 > 16384 ? (dist8 - 16384) * 512 : 0;
        const int32_t post = 0x021333 + (int32_t)mul_sh(0x7deccd, (int32_t)mul_sh(over, over, 23), 23);
        s->comp = (int32_t)mul_sh(mm_t3(MM_FCOMP, over >> 15 > 57 ? 57 : over >> 15), room, 23);
        s->clip = (int32_t)mul_sh(reciprocal, post, 23);
        s->machine = (uint8_t)machine;
        s->dist8 = (int16_t)dist8;
    }
    if (!(k->fixed & FIX_SMOOTH)) {
        const int32_t f = mm_curve(MM_FPOLE, lp > 1699 ? 1699 : lp);
        mm_ramp16(k->f, &s->f, f);
        mm_ramp16(k->g, &s->g, (int32_t)mul_sh(s->comp, f, 23));
    }
    k->clip = s->clip;
    if (mm_resonator(&s->lp, lp, lq8, -22938, drive, k->lp)) k->fixed |= FIX_LP;
    if (mm_resonator(&s->hp, hp, hq8, -9830, -1, k->hp)) k->fixed |= FIX_HP;
    if (!(k->fixed & FIX_DC)) {
        const int32_t t = mm_curve(MM_FPOLE, s->hp.step + 128);
        mm_ramp16(k->t, &s->t, t);
        mm_ramp16(k->c, &s->c, (2 * MM_ONE - t) >> 1);
    }
}

#ifdef M2K_PI32_DSP
/* One register save for all seven stages. The two cores each use their
 * own stack for the oversampled planes. All offsets are bytes. */
extern void mm_channel(mm_fchan_t *, const mm_coeff_t *, const int32_t *, int32_t *);
#define CHECK_OFFSET(type, member, offset) _Static_assert(__builtin_offsetof(type, member) == (offset), #type "." #member)
CHECK_OFFSET(mm_fchan_t, x, 0);
CHECK_OFFSET(mm_fchan_t, ap, 8);
CHECK_OFFSET(mm_fchan_t, up, 16);
CHECK_OFFSET(mm_fchan_t, hp_in, 28);
CHECK_OFFSET(mm_fchan_t, down, 36);
CHECK_OFFSET(mm_fchan_t, prev, 56);
CHECK_OFFSET(mm_fchan_t, lp, 64);
CHECK_OFFSET(mm_fchan_t, hp, 80);
CHECK_OFFSET(mm_fchan_t, smooth, 96);
CHECK_OFFSET(mm_fchan_t, dc, 112);
CHECK_OFFSET(mm_coeff_t, lp, 0);
CHECK_OFFSET(mm_coeff_t, hp, 192);
CHECK_OFFSET(mm_coeff_t, f, 384);
CHECK_OFFSET(mm_coeff_t, g, 448);
CHECK_OFFSET(mm_coeff_t, t, 512);
CHECK_OFFSET(mm_coeff_t, c, 576);
CHECK_OFFSET(mm_coeff_t, clip, 640);
CHECK_OFFSET(mm_coeff_t, fixed, 644);
CHECK_OFFSET(mm_coeff_t, low, 648);
CHECK_OFFSET(mm_coeff_t, left, 652);
#undef CHECK_OFFSET
_Static_assert(sizeof(mm_pair_t) == 12 && FIX_LP == 1 && FIX_HP == 2 &&
               FIX_SMOOTH == 4 && FIX_DC == 8, "FM-1 filter layout");
#else
/* Hot path. The filter accumulators fit 56 bits. Keep the 24 low bits across updates
 * and limit the feedback reads separately. LP's driven state can wrap before the store. */
static inline int32_t mm_limit(int32_t v)
{
    return CLAMP(v, -0x800000, MM_ONE);
}

static inline int32_t mm_word(mm_acc v)
{
    return mm_limit((int32_t)(v >> 24));
}

MM_BLOCK mm_channel(mm_fchan_t *s, const mm_coeff_t *k, const int32_t *eq, int32_t *io)
{
    /* The all-pass always runs, including at the flat EQG step. Group equal
     * coefficients in a single product before truncating. */
    int32_t e[19], z[34], u[37];
    m_cpy(e, s->up, sizeof s->up);
    int32_t x0 = s->x[0], x1 = s->x[1], a0 = s->ap[0], a1 = s->ap[1];
    for (int i = 0; i < 16; i++) {
        const int32_t x = io[i];
        const int32_t ap = mm_limit(x0 + (int32_t)(mm_mac2(2 * eq[0], x1 - a1, eq[1], x - a0) >> 24));
        e[i + 3] = mm_limit((int32_t)(mm_mac2(eq[2], x, eq[3], ap) >> 22));
        x0 = x1; x1 = x; a0 = a1; a1 = ap;
    }
    s->x[0] = x0; s->x[1] = x1; s->ap[0] = a0; s->ap[1] = a1;
    m_cpy(s->up, e + 16, sizeof s->up);

    /* 4-tap half-band interpolation to 88.2 kHz. */
    for (int i = 0; i < 16; i++) {
        u[2 * i] = e[i + 1];
        u[2 * i + 1] = mm_limit((int32_t)(mm_mac2(-0x0ad743, e[i] + e[i + 3], 0x4a4df0, e[i + 1] + e[i + 2]) >> 24));
    }

    /* Coupled low-pass. The shift in the input path discards four low bits of b. */
    z[0] = s->hp_in[0]; z[1] = s->hp_in[1];
    mm_acc a = s->lp[0], b = s->lp[1];
    for (int n = 0; n < 32; n++) {
        const mm_pair_t p = k->lp[k->fixed & FIX_LP ? 0 : n >> 1];
        const int32_t x = mm_word(a), y = mm_word(b);
        z[n + 2] = x;
        b = mm_s56((b & ~(mm_acc)15) + mm_mpy(u[n], 16 * p.gain) + mm_mac2(p.a, y, -p.b, x));
        a += mm_mac2(p.a, x, p.b, y);
    }
    s->lp[0] = mm_sat48(a); s->lp[1] = mm_sat48(b);
    s->hp_in[0] = z[32]; s->hp_in[1] = z[33];

    /* High-pass by subtraction from the delayed input. The DSP left shift wraps
     * to 56 bits before limiting. The high word after that shift is a signed int32. */
    a = s->hp[0]; b = s->hp[1];
    for (int n = 0; n < 32; n++) {
        const mm_pair_t p = k->hp[k->fixed & FIX_HP ? 0 : n >> 1];
        const int32_t x = mm_word(a), y = mm_word(b);
        const int32_t hp = mm_limit((int32_t)((a >> 17) + z[n] * 16));
        b += mm_mac2(p.a, y, -p.b, x) - mm_mpy(p.gain, z[n + 2]);
        a = mm_sat48(a) + mm_mac2(p.a, x, p.b, y);
        const int32_t v = mm_limit((int32_t)mul_sh(k->clip, hp, 15));
        if (k->low && n < 12) k->low[(io == k->left ? 4 : 20) + n] = v;
        z[n] = mm_limit(-2 * v);
    }
    s->hp[0] = mm_sat48(a); s->hp[1] = mm_sat48(b);

    /* Two smoothing poles, both read before the update. */
    m_cpy(u, s->down, sizeof s->down);
    a = s->smooth[0]; b = s->smooth[1];
    for (int n = 0; n < 32; n++) {
        const int i = k->fixed & FIX_SMOOTH ? 0 : n >> 1;
        const int32_t x = mm_word(a), y = mm_word(b), f = k->f[i];
        u[n + 5] = y;
        b += mm_mpy(f, x - y);
        a += mm_mac2(k->g[i], z[n], -f, x);
    }
    s->smooth[0] = mm_sat48(a); s->smooth[1] = mm_sat48(b);
    m_cpy(s->down, u + 32, sizeof s->down);

    /* Symmetric 6-tap half-band decimator, then both DC blockers at 44.1 kHz. */
    for (int i = 0; i < 16; i++) {
        const int32_t *d = u + 2 * i;
        io[i] = mm_word(mm_mac2(-0x08ad89, d[0] + d[5], 0x0eeb88, d[1] + d[4]) + mm_mpy(0x39c201, d[2] + d[3]));
    }
    for (int j = 0; j < 2; j++) {
        a = s->dc[j];
        int32_t prev = s->prev[j], state = mm_word(a);
        for (int i = 0; i < 16; i++) {
            int n = k->fixed & FIX_DC ? 0 : i;
            a += mm_mac2(io[i] - prev, k->c[n], -state, k->t[n]);
            prev = io[i];
            io[i] = state = mm_word(a);
        }
        s->dc[j] = mm_sat48(a);
        s->prev[j] = prev;
    }
}
#endif

/* Only the main core may borrow an idle worker. Its channel uses the same
 * coefficient block, which stays live until the join below. */
static int par_right_begin(mm_filter_t *s, const mm_coeff_t *k, int32_t *right);

MM_BLOCK mm_filter(mm_filter_t *s, int machine, int hp, int lp, int32_t hq8, int32_t lq8,
                   int32_t dist8, int32_t eqf8, int32_t eqg8, int32_t *left, int32_t *right, int32_t *low)
{
    mm_coeff_t k;
    mm_eq(s, eqf8, eqg8);
    mm_coeff(s, &k, machine, hp, lp, hq8, lq8, dist8);
    if (low) {
        /* Reuse the not-yet-written stereo delay send. These are the
         * low halves of AMP's 48-bit input. The first three are shared
         * scratch on the original DSP, unavailable across parallel tracks. */
        low[0] = low[1] = low[2] = low[16] = low[17] = low[18] = 0;
        low[3] = s->comp; low[19] = k.clip;
        k.low = low; k.left = left;
    }
    if (right && !s->stereo) m_cpy(&s->ch[1], &s->ch[0], sizeof s->ch[0]);
    s->stereo = right != 0;
    const int split = right && m2k_par_ready && par_right_begin(s, &k, right);
    mm_channel(&s->ch[0], &k, s->eq, left);
    if (split) m2k_par_end();
    else if (right) mm_channel(&s->ch[1], &k, s->eq, right);
    else if (low) m_cpy(low + 16, low, 16 * sizeof *low);
}
