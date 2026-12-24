/* SPDX-License-Identifier: GPL-3.0-only */
/* Included after the track effects. The MM path uses signed 24-bit words
 * until the ordered bus has finished. The other mixers keep their own
 * arithmetic, delay format and neighbour taps. */
typedef struct {
    int32_t gain[2], level;
    int32_t phase, last[2], older[2], newer[2];
} mm_mix_t;
static mm_mix_t mm_mix[M2K_TRACKS];

/* Two 16-frame transfers between the two groups of three. Keep T3
 * separately: it is also T4's stereo input. T1+T2 is already saturated
 * in that order. Never sum T4..T6 independently. */
static struct {
    int32_t first[2][2][16], third[2][2][16];
    unsigned at, near;
} mm_link;

static inline int32_t mix_gain(const uint32_t *ext, int v)
{
    /* word = v * 256, squared in Q23. 32512 squared fits int32. */
    return v <= 127 * 256 ? (v * v) >> 7 : (int32_t)tq_u32(ext, v - 127 * 256);
}

/* The unit's two linear interpolations. The delay reuses the same
 * convergent rounding. Only the input block, two history pairs and
 * the down-rate samples that fit in this block need storage. */
MM_BLOCK mix_rate(mm_mix_t *s, int knob, int32_t *io)
{
    int k = (knob + 127 + ((knob >> 8) & 1)) >> 8;
    int p = k ? s->phase : s->phase >> 1;
    if (!k && !p) {
        for (int c = 0; c < 2; c++) {
            int32_t *x = io + c * 16;
            int32_t a = s->newer[c], b = s->last[c];
            s->older[c] = x[13]; s->newer[c] = x[14]; s->last[c] = x[15];
            for (int i = 15; i >= 2; i--) x[i] = x[i - 2];
            x[0] = a; x[1] = b;
        }
        s->phase = 0;
        return;
    }
    const int step = (256 + 30 * k) << 16;
    const int g = T_MM_RATE[k];
    /* Rounding the reciprocal can leave the next phase just below
     * zero. The first pair then starts at -1 on the left and 16 on
     * the right. Bias both addresses by one for the unsigned PI loop.
     * The history pointer can advance 17 places even though only 16
     * points were produced. Word 52 belongs to R and 70 reads as zero. */
    const int at = mm_hi(mm_rnd(2 * mm_dmul(g, mm_w(16) - p) + 0x7fffff));
    const int used = at > 16 ? 16 : at;
    int32_t buf[72], *x = buf + 1;
    buf[0] = buf[71] = 0;
    for (int c = 0; c < 2; c++) {
        x[17 * c] = s->last[c];
        m_cpy(x + 17 * c + 1, io + c * 16, 16 * sizeof *x);
        s->last[c] = io[c * 16 + 15];
        x[34 + c * 18] = s->older[c]; x[35 + c * 18] = s->newer[c];
    }
    /* A sudden rate decrease can put the right read into the last
     * downsampled left words. The DSP writes all 16 points, even the
     * speculative ones beyond this block. Reproduce the overlapping
     * stores, including the table of read positions at 128..144. */
    int32_t a = p + used * step;
    int32_t q = (35 << 24) - (int32_t)(2 * mm_dmul(g, p));
    if (q >= (34 << 24)) {
#ifdef M2K_PI32_DSP
        extern void m4k_interp_n(int32_t *, const int32_t *, uint32_t, uint32_t);
        if (used) {
            m4k_interp_n(x + 36, buf, p + (1 << 24), step | used);
            m4k_interp_n(x + 54, buf + 17, p + (1 << 24), step | used);
        }
#else
        int32_t z = p + (1 << 24);
        for (int i = 0; i < used; i++, z += step) {
            const int j = z >> 24, f = (z & 0xffffff) >> 1;
            x[36 + i] = dl_interp(buf + j, f);
            x[54 + i] = dl_interp(buf + j + 17, f);
        }
#endif
    } else {
        m_set(x + 35, 0, 17 * sizeof *x);
        m_set(x + 53, 0, 17 * sizeof *x);
        int32_t prev[2] = {s->newer[0], s->newer[1]};
        unsigned z = (unsigned)p;
        for (int i = 0; i < 16; i++, z += (unsigned)step) {
            for (int c = 0; c < 2; c++) {
                int j = (int)(z >> 24) + 17 * c;
                int32_t pair[2];
                for (int h = 0; h < 2; h++, j++) {
                    pair[h] = j < 70 ? x[j] : j >= 128 && j <= 144 ?
                        (int)(((unsigned)p + (j - 128) * (unsigned)step) >> 24) : j == 254 ? step >> 8 : 0;
                    if (!h) x[35 + 18 * c + i] = prev[c];
                }
                prev[c] = dl_interp(pair, (z & 0xffffff) >> 1);
            }
        }
        x[51] = prev[0]; x[69] = prev[1];
    }
    for (int c = 0; c < 2; c++) {
        s->older[c] = x[34 + at + c * 18];
        s->newer[c] = x[35 + at + c * 18];
    }
    /* The fractional part in the next phase is halved, even at SRR 0. */
    a = (a & ~0xffffff) + ((a & 0xffffff) >> 1) - (16 << 24);
    s->phase = a > step ? step : a;
#ifdef M2K_PI32_DSP
    m4k_interp(io, x, q, 4 * g);
    m4k_interp(io + 16, x + 18, q, 4 * g);
#else
    for (int i = 0; i < 16; i++, q += 4 * g) {
        int j = q >> 24, f = (q & 0xffffff) >> 1;
        io[i] = dl_interp(x + j, f);
        io[i + 16] = dl_interp(x + j + 18, f);
    }
#endif
}

/* One 16-frame ramp per side, starting at the previous target. The DSP
 * first truncates the difference to a word, then uses its sixteenths.
 * Extended VOL can exceed unity, so keep the gains in 32 bits. */
MM_BLOCK mix_amp_side(int32_t *y, const int32_t *x, int32_t *state, int32_t amp, int32_t pan)
{
    mm_acc to = mm_mpy(amp, pan);
    int32_t end = (int32_t)(to >> 24), old = *state;
    *state = end;
    int32_t step = end - old;
#ifdef M2K_PI32_DSP
    extern void m4k_amp24(int32_t *, const int32_t *, int32_t, int32_t);
    m4k_amp24(y, x, old * 16, step);
#else
    for (int i = 0; i < 16; i++) {
        int32_t gain = old + ((step * i) >> 4);
        int64_t lo = mul_sh(gain, y[i] & 0xffffff, 24);
        y[i] = mm_clip24((int32_t)((mul_sh(gain, x[i], 0) + lo) >> 19));
    }
#endif
}

MM_BLOCK mm_silent(int ti, int32_t *ds)
{
    mm_mix_t *s = &mm_mix[ti];
    s->gain[0] = s->gain[1] = 0;
    if (s->last[0] || s->last[1] || s->newer[0] || s->newer[1] || s->older[0] || s->older[1] || s->phase)
        mix_rate(s, P8(&trk[ti], P_SRR), ds);
}

/* No extra normalization of the MM path. FOLD/XOR operate on the mid
 * at their existing scale and return to the filter's units. */
MM_BLOCK mix_fold(int ti, int side, int fold, int xr)
{
    for (int i = 0; i < 16; i++) {
        int32_t l = mml[ti][i], r = side ? mmr[ti][i] : l;
        int32_t mid = (l + r) >> 1;
        int32_t v = filter_level(mid);
        if (fold) v = fold16((sat16(v) * (256 + fold)) >> 8);
        if (xr) v = (int16_t)((uint16_t)sat16(v) ^ (uint16_t)((xr * xr * 2) & 32767));
        int32_t delta = (-4096 * v) / 141 - mid;
        mml[ti][i] = mm_clip24(l + delta);
        if (side) mmr[ti][i] = mm_clip24(r + delta);
    }
}

/* Stereo MOD is an insert between AMP and SRR. Preserve the dry side
 * and keep the extra modulation taps in the existing 16-bit delay RAM. */
MM_BLOCK mix_mod(int ti, int32_t *y, int mix)
{
    trk_t *t = &trk[ti];
    int32_t mid[16], side[16];
    int type = PN(t, P_MODT, 3), dep = PK(t, P_MODD, type == 2 ? 206 : type ? 200 : 441);
    for (int i = 0; i < 16; i++) mid[i] = (y[i] + y[i + 16]) >> 1;
    mod_block(t, mod_mem[ti], mid, side, type, tq_u32(T_MOD_INC, P8(t, P_MODR)), dep, mix, 1);
    for (int i = 0; i < 16; i++) {
        int32_t dif = ((y[i] - y[i + 16]) >> 1) + side[i];
        y[i] = mm_clip24(mid[i] + dif);
        y[i + 16] = mm_clip24(mid[i] - dif);
    }
}

MM_BLOCK mm_mixer_amp(int ti, int m, int side, int32_t *y, int32_t *rs, int acc, int heard)
{
    trk_t *t = &trk[ti];
    mm_mix_t *s = &mm_mix[ti];
    int fold = PK(t, P_FOLD, 6), xr = P7(t, P_XOR);
    if (fold || xr) mix_fold(ti, side, fold, xr);
    int32_t vol = mix_gain(T_MM_VOL, P8(t, P_VOL));
    const int env = t->aenv >= (1u << 30) ? MM_ONE : (int)(t->aenv >> 7);
    int32_t amp = (int32_t)mul_sh(env, vol, 23);
    if (acc != 256) amp = (int32_t)mul_sh(amp, acc, 8);
    int pan = P8(t, P_PAN);
    int pp = (int32_t)mul_sh(0x408e05, pan, 26);
    if (pp > 2047) pp = 2047;  /* Saturation before the sine lookup, including hard right. */
    const int32_t pair[2] = {mm_wave[pp & 8191], mm_wave[(pp + 0x801) & 8191]};
    mix_amp_side(y, mml[ti], &s->gain[0], amp, pair[1]);
    mix_amp_side(y + 16, side ? mmr[ti] : mml[ti], &s->gain[1], amp, pair[0]);
    /* RING EXT is a mono4k source two tracks back. Keep the pre-VOL
     * source live even when its own mixer level is zero. */
    if (heard && ti + 2 < M2K_TRACKS && rmach[ti + 2] == M_FXR)
        for (int i = 0; i < 16; i++) {
            int32_t x = side ? (mml[ti][i] + mmr[ti][i]) >> 1 : mml[ti][i];
            tout[ti][i] = (int16_t)sat16((int32_t)mul_sh(filter_level(x), t->amp0 + (((t->amp1 - t->amp0) * i) >> 4), 15));
        }
    int mix = PK(t, P_MODM, 2);
    if (mix) mix_mod(ti, y, mix);
    mix_rate(s, P8(t, P_SRR), y);
    const int bits = (P7(t, P_BITS) * 14) >> 7;
    if (bits) for (int i = 0; i < 32; i++) y[i] &= -(256 << bits);
    if (m == M_ENS) {
        const int32_t syn[7] = {0, 0, 0, 0, 0, P8(t, P_SYN + 5) << 8, P8(t, P_SYN + 6) << 8};
        mm_chorus(&t->mm.s, syn, pair, ens_line(ti), (int32_t (*)[16])y);
    }
    int send = tq_u16(T_SEND, P8(t, P_SPU));
    if (send) {
        int lev = mix_gain(T_MM_LEVL, P8(t, P_LEVL));
        send = (int32_t)((mul_sh(send, lev, 0) + 0x400000) >> 23);
        for (int i = 0; i < 16; i++) rs[i] += fx_send((y[i] + y[16 + i]) >> 9, send);
    }
    int32_t pk = 0;
    for (int i = 0; i < 32; i++) {
        int32_t a = y[i] < 0 ? -y[i] : y[i];
        if (a > pk) pk = a;
    }
    pk >>= 8;
    t->peak = pk;
    if (pk > mon.peak[ti]) mon.peak[ti] = pk;
}

/* TRK LV scales the sum, with a single truncation. No MULTI ENV on
 * this instrument: use its idle word (full) just as the DSP does. */
MM_BLOCK mix_level(int ti, const int32_t *dry, int wet)
{
    mm_mix_t *s = &mm_mix[ti];
    int32_t lv = mix_gain(T_MM_LEVL, P8(&trk[ti], P_LEVL));
    int32_t end = (int32_t)mul_sh(MM_ONE - 1, lv, 23);
    int32_t old = s->level, step = end - old;
    s->level = end;
#ifdef M2K_PI32_DSP
    extern void m4k_level24(int32_t *, int32_t *, const int32_t *, const int32_t *);
    const int32_t ramp[3] = {old * 16, step, wet};
    m4k_level24(mml[ti], mmr[ti], dry, ramp);
#else
    for (int i = 0; i < 16; i++) {
        const int32_t scale = old + ((step * i) >> 4);
        const int32_t l = dry[i] + (wet ? mml[ti][i] : 0);
        const int32_t r = dry[i + 16] + (wet ? mmr[ti][i] : 0);
        mml[ti][i] = mm_clip24((int32_t)mul_sh(l, scale, 23));
        mmr[ti][i] = mm_clip24((int32_t)mul_sh(r, scale, 23));
    }
#endif
    if (ti == 2) {
        for (int i = 0; i < 16; i++) {
            int32_t (*p)[16] = mm_link.third[mm_link.near];
            int32_t l = p[0][i], r = p[1][i];
            p[0][i] = mml[ti][i]; p[1][i] = mmr[ti][i];
            mml[ti][i] = l; mmr[ti][i] = r;
        }
        mm_link.near ^= 1;
    }
}

/* CPU0 after join. A pipelined chain materialises the prefix before
 * CPU1 can reuse its buffers. The suffix continues that exact sum. */
MM_BLOCK mix_ordered(int32_t *l, int32_t *r, int start, int end)
{
    if (!start) {
#ifdef M2K_PREVIEW_CHORUS
        /* The browser's isolated machine sheet auditions T2 alone.
         * T2 has already consumed T1 at full level. */
        if (M2K_PREVIEW_CHORUS) {
            m_set(mml[0], 0, sizeof mml[0]);
            m_set(mmr[0], 0, sizeof mmr[0]);
        }
#endif
        int32_t (*p)[16] = mm_link.first[mm_link.at];
        mm_link.at ^= 1;
        for (int i = 0; i < 16; i++) {
            l[i] = p[0][i]; r[i] = p[1][i];
            p[0][i] = mm_clip24(mml[0][i] + mml[1][i]);
            p[1][i] = mm_clip24(mmr[0][i] + mmr[1][i]);
        }
        start = 2;
    }
    for (int t = start; t < end; t++) {
        for (int i = 0; i < 16; i++) {
            l[i] = mm_clip24(l[i] + mml[t][i]);
            r[i] = mm_clip24(r[i] + mmr[t][i]);
        }
    }
    if (end == M2K_TRACKS) for (int i = 0; i < 16; i++) {
        l[i] >>= 8; r[i] >>= 8;
    }
}
