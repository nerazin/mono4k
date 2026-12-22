/* SPDX-License-Identifier: GPL-3.0-only */
/* SID-6581. Native fixed-point port of the Monomachine machine, checked against
 * mono-super-clap. MIX is a model of the combined waveform, not chip data. */

/* Bits of the folded triangle pull each other low. Approximate the threshold
 * on each output wire by a weighted sum of the 11 varying bits and pairs one
 * or two wires apart. The halves have slightly different thresholds. Fit
 * coefficients only, no sample exceptions. Evaluate once, before audio. */
static int8_t mm_sid_mix[4096];
static void mm_sid_waves(void)
{
    static const int16_t w[8][32] = {
        /* bias, fall, 11 bit weights, 10 adjacent pairs, 9 pairs at distance two */
        {-143,0,20,24,16,0,17,16,16,17,22,21,21},
        {-919,-2,89,97,111,113,0,146,156,134,143,118,129},
        {-1186,14,42,91,169,193,82,0,86,115,132,150,185,48,-13,-20,23,101,78,78,69,37,33},
        {-1190,12,103,107,108,171,166,86,0,111,205,195,176,-35,36,-15,-35,53,86,110,27,-1,27},
        {-1196,12,90,86,115,132,185,99,105,0,112,104,199,-5,22,10,18,-21,13,112,115,35,52,8,27,0,-6,-14,106,9,92,12},
        {-1200,5,70,80,94,108,140,150,131,142,0,143,135,28,22,12,20,42,0,-24,142,143,34,25,9,8,27,-17,10,131,-1,135},
        {-1200,4,77,100,100,134,166,170,196,140,137,0,178,22,15,21,-1,17,30,9,6,137,178,15,3,9,17,-1,-8,32,140,54},
        {-1200,7,100,97,128,136,169,192,238,252,157,189,0,32,13,35,8,12,13,27,31,72,189,-3,4,9,16,11,10,0,37,157}
    };
    static int ready;
    if (ready) return;
    for (unsigned i = 0; i < 2048; i++) {
        unsigned mask = i | ((i & (i >> 1)) << 11) | ((i & (i >> 2)) << 21);
        int a = 0, b = 0;
        for (int j = 0; j < 8; j++) if (i & (8u << j)) {
            int v = w[j][0];
            for (unsigned m = mask; m; m &= m - 1) v += w[j][2 + __builtin_ctz(m)];
            if (v >= 0) a |= 1 << j;
            if (v + w[j][1] >= 0) b |= 1 << j;
        }
        mm_sid_mix[i] = (int8_t)a;
        mm_sid_mix[4095 - i] = (int8_t)b;
    }
    ready = 1;
}

typedef struct {
    int32_t x, y, sweep, pole[5], last, hold;
    uint32_t na, nb;
} mm_sid_t;

static void mm_sid_init(mm_sid_t *s)
{
    m_set(s, 0, sizeof *s);
    s->na = 0x19b5;
}

#ifdef M2K_PI32_DSP
extern void m4k_sid_ring(int32_t *buf, uint32_t phase, uint32_t step);
extern void m4k_sid(int32_t *p, const int32_t *wave, int32_t *out);
#define mm_sid_decimate m4k_sid
#else
/* Signed Q23 MAC, ties to even. Intermediate sums below 2^49. */
MUL_FN int32_t mm_sid_pole(int32_t x, int32_t y, int32_t u, int32_t a, int32_t b)
{
    const int64_t p = (int64_t)x * a + (int64_t)y * b + (int64_t)u * 0x6186;
    int32_t v = (int32_t)((p + 0x3fffff + ((p >> 23) & 1)) >> 23);
    return CLAMP(v, -0x800000, MM_ONE);
}

/* Two second-order sections and one first-order section in parallel.
 * The output taps see the state just BEFORE the last update of each 12. */
MM_BLOCK mm_sid_decimate(int32_t *p, const int32_t *wave, int32_t *out)
{
    int32_t a = p[0], b = p[1], c = p[2], d = p[3], e = p[4];
    for (int i = 0; i < 16; i++) {
        for (int k = 0; k < 12; k++) {
            if (k == 11) {
                mm_acc sum = mm_mac2(a, -0x1fe15, b, 0x1d9bc) + mm_mac2(c, 0x650d5, d, -0x650d5) + mm_mpy(e, 0x4866c);
                out[i] = mm_sat(sum * 64);
            }
            int32_t u = *wave++;
            int32_t x = mm_sid_pole(a, b, u, -2 * 0x3ef3c2, 2 * 0x7d0cc8);
            int32_t y = mm_sid_pole(c, d, u, -2 * 0x3cd5c5, 2 * 0x7bff5c);
            e = mm_sat(mm_rnd(mm_mac2(e, 2 * 0x3dd1a1, u, 0x6186)));
            a = b; b = x; c = d; d = y;
        }
    }
    p[0] = a; p[1] = b; p[2] = c; p[3] = d; p[4] = e;
}

#endif

MM_BLOCK mm_sid_block(mm_sid_t *s, const int32_t *syn, int32_t pitch, int32_t prev, int trig, int32_t *out)
{
    if (trig && syn[2] >= 0x400000) s->sweep = 0;
    const int sync = syn[4] >= 0x400000, ring = syn[4] & 0x200000;
    const int wave = syn[3] < 0x199999 ? 0 : syn[3] < 0x333333 ? 1 :
                     syn[3] < 0x4ccccc ? 2 : syn[3] < 0x666666 ? 3 : 4;
    mm_acc f = mm_freq(pitch) >> 15;
    f += mm_mpy((int32_t)mm_lo(f), 0xfd9fb3);
    /* LSR changes only the middle word. A carry above it still saturates. */
    f = (f & ~((mm_acc)0xffffff << 24)) | mm_w((int32_t)(mm_lo(f >> 24) >> 5));
    int32_t dx = mm_sat(wave == 4 ? mm_shl(f, 4) : f);
    const int32_t idx = syn[5] >= 0x400000 ? prev : 0x800 + (syn[6] >> 10);
    int32_t ex = mm_sat(mm_shl(mm_w(mm_t3(MM_EXP, idx & 2047)) >> 10, idx >> 11));
    f = mm_mpy(0x20b40, ex) >> 18;
    f = mm_mpy((int32_t)mm_lo(f), 0xfd9fb3);
    int32_t dy = f >> 48 ? MM_ONE : (int32_t)(mm_lo(f >> 24) >> 2);
    uint32_t x = (uint32_t)s->x, y = (uint32_t)s->y;
    int32_t buf[192];
    /* SYNC swaps the steps. Sample after the increment there, before it otherwise. */
    if (sync) {
        y &= 0xffffff;
        for (int i = 0; i < 192; i++) {
            y += dx;
            x += dy;
            if (y & 0x1000000) { y &= 0xffffff; x = 0; }
            buf[i] = mm_sx(x);
        }
    } else {
        for (int i = 0; i < 192; i++) { buf[i] = mm_sx(x); x += dx; }
        y += (uint32_t)dy * 192u;
    }
    if (ring) {
        /* The first three products see Y[0], then Y[i-2]. */
        uint32_t q = (uint32_t)s->y + (sync ? dx : 0);
#ifdef M2K_PI32_DSP
        m4k_sid_ring(buf, q, sync ? dx : dy);
#else
        for (int i = 0; i < 192; i++) {
            mm_acc r = mm_rnd(mm_mpy(buf[i], mm_sx(q)));
            buf[i] = mm_sat(r < 0 ? -r : r);
            if (i >= 2) q += sync ? dx : dy;
        }
#endif
    } else if (wave == 0) {
        for (int i = 0; i < 192; i++) {
            int v = (buf[i] < 0 ? -buf[i] : buf[i]) * 2 - 0x800000;
            buf[i] = v > MM_ONE ? MM_ONE : v;
        }
    } else if (wave == 2) {
        s->sweep = mm_sx((uint32_t)(s->sweep + (syn[1] >> 9)));
        int32_t pw = mm_sx((uint32_t)(s->sweep + 2 * syn[0]));
        if (pw < 0) pw = -pw;
        if (pw > MM_ONE) pw = MM_ONE;
        for (int i = 0; i < 192; i++) {
            int32_t v = (buf[i] - pw) * 128;
            buf[i] = CLAMP(v, -0x800000, MM_ONE);
        }
    } else if (wave == 3) {
        /* Work backwards: two samples per lookup, first pair of lookups repeated. */
        for (int i = 190; i >= 0; i -= 2) {
            unsigned k = ((uint32_t)buf[i < 4 ? i : i - 4] >> 12) & 4095;
            buf[i] = buf[i + 1] = mm_sid_mix[k] * 65536;
        }
    } else if (wave == 4) {
        /* Two linked noise registers. The second lap of the scratch ring is
         * still there when the phase sampler runs, one value per four samples. */
        uint32_t a = s->na, b = s->nb, carry = 0;
        for (int i = -24; i < 24; i++) {
            if (i >= 0) for (int j = 0; j < 2; j++) {
                int k = i * 8 + j * 4;
                if (buf[k] < s->last) s->hold = mm_sx(j ? b : a);
                s->last = buf[k];
                buf[k] = buf[k + 1] = buf[k + 2] = buf[k + 3] = s->hold;
            }
            uint32_t c = a >> 23;
            a = ((a << 1 | carry) & 0xffffff) ^ (c ? 0x658100 : 0);
            carry = b >> 23;
            b = ((b << 1 | c) & 0xffffff) ^ (carry ? 0x658100 : 0);
        }
        s->na = a; s->nb = b;
    }
    s->x = mm_sx(x); s->y = mm_sx(y);
    mm_sid_decimate(s->pole, buf, out);
}
