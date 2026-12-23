/* SPDX-License-Identifier: GPL-3.0-only */
/* SID-6581. Native fixed-point port of the Monomachine machine, checked against
 * mono-super-clap. MIX is a model of the combined waveform, not chip data. */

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
extern void m4k_sid_ring(mm_sid_t *s, int32_t *buf, uint32_t dx, uint32_t dy);
extern void m4k_sid_sync(mm_sid_t *s, int32_t *buf, uint32_t dx, uint32_t dy);
extern int32_t m4k_sid(int32_t *p, const int32_t *wave);
static inline void mm_sid_decimate(int32_t *p, const int32_t *wave, int32_t *out)
{
    for (int i = 0; i < 16; i++) out[i] = m4k_sid(p, wave + i * 12);
}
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

/* At high polyphony evaluate the same 11-step linear recurrences as
 * dot products. Round/limit once after eleven steps, then take the
 * output and do the twelfth step as usual. Both paths use the same
 * five histories at the boundary, even when the path changes.
 * 13 products of 24 x 32 bits and the rounding bias fit 60 bits. */
MUL_FN int32_t sid_row(const int32_t *h, int32_t a, int32_t b, const int32_t *w, int linear)
{
    int64_t sum = (int64_t)h[0] * a + (int64_t)h[1] * b;
    if (linear) sum += (int64_t)h[13] * w[0] + (int64_t)h[14] * (w[1] - w[0]);
    else for (int j = 0; j < 11; j++) sum += (int64_t)h[j + 2] * w[j];
    return mm_clip24((int32_t)((sum + (1 << 27)) >> 28));
}

MM_BLOCK mm_sid_lift(int32_t *p, const int32_t *wave, int32_t *out)
{
    for (int i = 0; i < M2K_SUB; i++, wave += 12) {
        int k = 2;
        while (k < 11 && wave[k] - wave[k - 1] == wave[1] - wave[0]) k++;
        int32_t z[5];
        for (int j = 0; j < 5; j++) {
            int ix = j & ~1;
            z[j] = sid_row(MM_SID_LIFT + 15 * j, p[ix], p[j == 4 ? 4 : ix + 1], wave, k == 11);
        }
        /* Only the first pair can clip (the other two impulse L1 norms
         * are < .68 and .09). Its homogeneous response is bounded by
         * 1.05|b| + 6|b-a|, and the next 11 inputs add at most .134 FS.
         * Near that limit keep all eleven intermediate saturations. */
        int32_t d = p[1] - p[0];
        if ((p[1] < 0 ? -p[1] : p[1]) + 6 * (d < 0 ? -d : d) >= 0x680000) {
            z[0] = p[0]; z[1] = p[1];
            for (int t = 0; t < 11; t++) {
                int32_t x = mm_sid_pole(z[0], z[1], wave[t], -2 * 0x3ef3c2, 2 * 0x7d0cc8);
                z[0] = z[1]; z[1] = x;
            }
        }
        mm_acc sum = mm_mac2(z[0], -0x1fe15, z[1], 0x1d9bc) + mm_mac2(z[2], 0x650d5, z[3], -0x650d5) + mm_mpy(z[4], 0x4866c);
        out[i] = mm_sat(sum * 64);
        p[0] = z[1]; p[2] = z[3];
        p[1] = mm_sid_pole(z[0], z[1], wave[11], -2 * 0x3ef3c2, 2 * 0x7d0cc8);
        p[3] = mm_sid_pole(z[2], z[3], wave[11], -2 * 0x3cd5c5, 2 * 0x7bff5c);
        p[4] = mm_sid_pole(0, z[4], wave[11], 0, 2 * 0x3dd1a1);
    }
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
    int32_t ex = mm_sat(mm_shl(mm_w(MM_EXP[idx & 2047]) >> 10, idx >> 11));
    f = mm_mpy(0x20b40, ex) >> 18;
    f = mm_mpy((int32_t)mm_lo(f), 0xfd9fb3);
    int32_t dy = f >> 48 ? MM_ONE : (int32_t)(mm_lo(f >> 24) >> 2);
    uint32_t x = (uint32_t)s->x, y = (uint32_t)s->y;
    int32_t buf[192];
#ifdef M2K_PI32_DSP
    if (ring) {
        _Static_assert(__builtin_offsetof(mm_sid_t, x) == 0 && __builtin_offsetof(mm_sid_t, y) == 4,
                       "SID phase layout");
        if (sync) m4k_sid_sync(s, buf, (uint32_t)dx, (uint32_t)dy);
        else m4k_sid_ring(s, buf, (uint32_t)dx, (uint32_t)dy);
        x = (uint32_t)s->x;
        y = (uint32_t)s->y;
    } else {
#endif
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
        for (int i = 0; i < 192; i++) {
            mm_acc r = mm_rnd(mm_mpy(buf[i], mm_sx(q)));
            buf[i] = mm_sat(r < 0 ? -r : r);
            if (i >= 2) q += sync ? dx : dy;
        }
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
            buf[i] = buf[i + 1] = MM_SID_WAVE[k] * 65536;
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
#ifdef M2K_PI32_DSP
    }
#endif
    s->x = mm_sx(x); s->y = mm_sx(y);
#ifdef M2K_PI32_DSP
    /* The lifted path has a measurable wet-bus residual and stays host-only. */
    mm_sid_decimate(s->pole, buf, out);
#else
    if (render_path & FAST_SID) mm_sid_lift(s->pole, buf, out);
    else mm_sid_decimate(s->pole, buf, out);
#endif
}
