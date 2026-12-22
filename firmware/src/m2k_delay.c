/* SPDX-License-Identifier: GPL-3.0-only */
/* Track delay, after mono-super-clap's mono_delay.h. A full stereo line on
 * the FM-1 takes the whole 96 KiB delay pool. Lend its precision and then
 * its bandwidth to other tracks, keeping the clock and taps running. */
#define DL_LEN 16384u
#define DL_MASK (DL_LEN - 1)
#define DL_BANK 5460u
#define DL_BYTES (3 * DL_BANK)
static uint8_t dl_mem[M2K_TRACKS][DL_BYTES] POOL;
/* Four more frames complete a ring. Keep those outside the pool. */
static uint8_t dl_end[M2K_TRACKS][12];

typedef struct {
    mm_acc time, rate, wpos;
    int32_t hp_y[2], hp_x[2], lp[2], aa[2], hist[2];
    uint8_t bank[6], count;            /* 6: exact, 3: compact, 1: every third frame */
    uint16_t fill, wide;               /* past frames valid in the first bank and the two extra phases */
    uint16_t begin, end;               /* ages [begin,end) with linear high bits, the rest logarithmic */
    uint8_t ahead;                     /* speculative writes past the new pointer */
} mm_dl_t;

/* A bank stores both channels together. The first three hold successive
 * phases of a 3:1 interleave. The next three supply the low twelve bits.
 * No aligned halfword loads from packed addresses. */
static inline uint8_t *dl_pair(const mm_dl_t *d, unsigned j, unsigned plane)
{
    if (j >= 3 * DL_BANK) return dl_end[d->bank[plane]] + 3 * (j - 3 * DL_BANK);
    unsigned k = j / 3;
    return dl_mem[d->bank[plane + j - 3 * k]] + 3 * k;
}

static inline void dl_pack(uint8_t *p, unsigned l, unsigned r)
{
    p[0] = (uint8_t)l;
    p[1] = (uint8_t)r;
    p[2] = (uint8_t)(((l >> 8) & 15) | ((r >> 4) & 240));
}

/* Compact lines: sign, four exponent and seven fraction bits. Linear near
 * silence. Round to nearest instead of throwing away quiet echoes. */
static inline unsigned dl_encode(int32_t v)
{
    unsigned a = (unsigned)(v < 0 ? -v : v), sign = v < 0 ? 2048 : 0;
    a >>= 1;
    if (a < 256) return sign | a;
    unsigned e = 24u - (unsigned)__builtin_clz(a);
    unsigned m = (a + (1u << (e - 1))) >> e;
    unsigned q = (e << 7) + m;
    return sign | (q > 2047 ? 2047 : q);
}

static inline int32_t dl_decode(unsigned q)
{
    unsigned e = (q >> 7) & 15;
    int32_t v = e ? (int32_t)((128 + (q & 127)) << (e - 1)) : (int32_t)(q & 127);
    return q & 2048 ? -2 * v : 2 * v;
}

static inline void dl_store(mm_dl_t *d, unsigned j, int32_t l, int32_t r)
{
    if (d->count == 1 && j < DL_LEN - 1 && j % 3) return;
    uint8_t *hi = dl_pair(d, j, 0);
    if (d->count == 6) {
        dl_pack(hi, (unsigned)l >> 12, (unsigned)r >> 12);
        dl_pack(dl_pair(d, j, 3), (unsigned)l, (unsigned)r);
    } else dl_pack(hi, dl_encode(l), dl_encode(r));
}

static inline void dl_load(const mm_dl_t *d, unsigned j, int32_t *l, int32_t *r)
{
    unsigned age = ((unsigned)mm_hi(d->wpos) - j - 1) & DL_MASK;
    if (age >= d->fill && age < DL_LEN - d->ahead) { *l = *r = 0; return; }
    const uint8_t *p = dl_pair(d, j, 0);
    unsigned a = p[0] | ((p[2] & 15u) << 8), b = p[1] | ((p[2] & 240u) << 4);
    int linear = age >= DL_LEN - d->ahead ? d->count == 6 : age >= d->begin && age < d->end;
    if (!linear) {
        *l = dl_decode(a); *r = dl_decode(b);
    } else if (d->count == 6) {
        p = dl_pair(d, j, 3);
        *l = mm_sx((a << 12) | p[0] | ((p[2] & 15u) << 8));
        *r = mm_sx((b << 12) | p[1] | ((p[2] & 240u) << 4));
    } else {
        /* History that lost its low plane. Reconstruct the centre of
         * each bin except for the two closest to digital silence. */
        *l = a == 0 || a == 4095 ? 0 : mm_sx(a << 12) + 2048;
        *r = b == 0 || b == 4095 ? 0 : mm_sx(b << 12) + 2048;
    }
}

/* Read a contiguous window before overwriting either side. The right tap
 * leads by one sample. Positive and zero sends swap the lines on return. */
MM_BLOCK dl_window(const mm_dl_t *d, unsigned j, int ping, int32_t *p, int n)
{
    int32_t *l = p + 34 * ping, *r = p + 34 * !ping;
    if (d->count > 1 && d->wide >= d->fill) {
        for (int k = 0; k < n; k++) dl_load(d, (j + k) & DL_MASK, l + k, r + k);
        return;
    }
    /* One bank left. Interpolate between retained frames. The last to
     * first interval is only one frame, since 16384 mod 3 is one. */
    int k = -(int)(j % 3);
    j -= (unsigned)(-k);
    int32_t a, b;
    dl_load(d, j, &a, &b);
    while (k < n) {
        int step = j == DL_MASK ? 1 : 3;
        j = (j + step) & DL_MASK;
        int32_t x, y;
        dl_load(d, j, &x, &y);
        if (k >= 0) { l[k] = a; r[k] = b; }
        if (step == 3) {
            if (k >= -1 && k + 1 < n) { l[k + 1] = (2 * a + x) / 3; r[k + 1] = (2 * b + y) / 3; }
            if (k + 2 < n) { l[k + 2] = (a + 2 * x) / 3; r[k + 2] = (b + 2 * y) / 3; }
        }
        k += step;
        a = x; b = y;
    }
}

/* DTIM + 1 in 64ths of a beat. Above the line length, slow the clock. */
static void mm_dl_target(int32_t dtim, uint32_t tick, mm_acc *time, mm_acc *rate)
{
    int i = (dtim + 0x8000) >> 16;
    if (i > 127) i = 127;
    int32_t beat = mm_sat(mm_mpy((int32_t)(0x800000u / tick), 0x791fd0) * 32);
    *time = mm_mpy((i + 1) * 0x8000 - (i >= 118), beat);
    *rate = mm_w(1);
    if (*time >= mm_w(DL_LEN)) {
        *time = mm_w(DL_LEN - 16);
        *rate = mm_dmul(0x21d10, mm_mpy((int32_t)tick, MM_DL_INV[i]));
    }
}

static inline int32_t dl_interp(const int32_t *x, int32_t f)
{
    return f ? mm_sat(mm_rnd(mm_w(x[0]) + mm_mpy(x[1] - x[0], f))) : x[0];
}

static inline int32_t dl_send(int32_t value)
{
    int32_t x = value - 0x400000;
    x = (x < 0 ? -x : x) * 2;
    if (x > MM_ONE) x = MM_ONE;
    return (int32_t)mul_sh(x, x, 23);
}

#ifdef M2K_PI32_DSP
extern void m4k_delay(int32_t *ctl, int32_t *tap, const int32_t *in, int32_t *put);
#endif

/* Knob order is DTIM DSND DFB DBAS DWID, Q16. Planar stereo in and wet out. */
MM_BLOCK mm_dl_block(mm_dl_t *d, const int32_t *ctl, uint32_t tick, const int32_t *in, int32_t *wet)
{
    mm_acc target, dest;
    mm_dl_target(ctl[0], tick, &target, &dest);
    const mm_acc cur = d->time;
    int32_t speed = 0x400000;
    if (d->rate >= mm_w(1) - 16384 && cur != target) {
        speed = cur > target ? 0x500000 : 0x300000;
        d->time += CLAMP(target - cur, mm_w(-4), mm_w(4));
    }
    if (cur >= mm_w(DL_LEN - 16) && (dest != mm_w(1) || d->rate != dest)) {
        mm_acc r = mm_mpysu(0x0ccccd, mm_lo(dest)) + mm_mpysu(0x733333, mm_lo(d->rate));
        d->rate = (r >> 24) + mm_mac2(0x0ccccd, mm_hi(dest), 0x733333, mm_hi(d->rate));
    }
    const mm_acc rate = d->rate;
    const unsigned w = (unsigned)mm_hi(d->wpos), frac = mm_lo(d->wpos);
    const unsigned read = (w - (unsigned)mm_hi(d->time)) & DL_MASK;
    const int ping = ctl[1] >= 0x400000;
    const int direct = rate == mm_w(1) && !frac;
    int32_t x[68];
    dl_window(d, read, ping, x, direct ? (speed == 0x400000 ? 17 : 23) : 34);

    const int32_t c = MM_TONE[ctl[3] >> 16], g = 0x800000 - ((c + 1) >> 1);
    int top = (ctl[3] + ctl[4]) >> 16;
    const int32_t cl = MM_TONE[top > 127 ? 127 : top];
    unsigned clock = (unsigned)rate >> 17;
    const int32_t ca = MM_DL_AA[d->count == 1 ? clock / 3 : clock];
    const int32_t send = dl_send(ctl[1]), fb = 2 * ctl[2];
    const unsigned step = (unsigned)(mm_dmul(speed, rate) * 2);
    /* One channel at a time. Writes to x start behind the reads on the
     * second side. On the first side a slow clock could overtake the read,
     * so keep its 17 new words separately. */
    int32_t left[17];
    for (int ch = 0; ch < 2; ch++) {
        int32_t *put = ch ? x + 17 : left;
        const int32_t *tap = x + 35 * ch;
        put[0] = d->hist[ch];
        if (direct && speed == 0x400000) m_cpy(wet, tap, 16 * sizeof *wet);
        else {
            unsigned pos = frac;
            for (int i = 0; i < 16; i++, pos += step)
                wet[i] = dl_interp(tap + (pos >> 24), (pos & 0xffffff) >> 1);
        }
#ifdef M2K_PI32_DSP
        int32_t state[] = {d->hp_y[ch], d->hp_x[ch], d->lp[ch], d->aa[ch], ca, cl, -c, g, send, fb};
        m4k_delay(state, wet, in, put + 1);
        d->hp_y[ch] = state[0]; d->hp_x[ch] = state[1];
        d->lp[ch] = state[2]; d->aa[ch] = state[3];
#else
        mm_acc h = mm_w(d->hp_y[ch]), l = mm_w(d->lp[ch]), a = mm_w(d->aa[ch]);
        int32_t last = d->hp_x[ch];
        for (int i = 0; i < 16; i++) {
            const int32_t v = wet[i];
            const int32_t hp = mm_sat(h), lp = mm_sat(l), aa = mm_sat(a);
            h += mm_mac2(v - last, g, hp, -c);
            l += mm_mpy(hp - lp, cl);
            a += mm_mpy(in[i] - aa, ca);
            last = v;
            wet[i] = lp;
            put[i + 1] = mm_sat(mm_mac2(lp, fb, aa, send));
        }
        d->hp_y[ch] = mm_sat(h); d->hp_x[ch] = last;
        d->lp[ch] = mm_sat(l); d->aa[ch] = mm_sat(a);
#endif
        d->hist[ch] = put[16];
        in += 16; wet += 16;
    }
    const unsigned advance = frac + (unsigned)rate * 16;
    unsigned used = advance >> 24;
    unsigned n = 0;
    if (direct) {
        for (; n < 16; n++) dl_store(d, (w + n) & DL_MASK, left[n], x[n + 17]);
    } else {
        /* Keep the same scratch layout for speculative writes across the
         * block boundary. The DSP can read these while gliding at full time. */
        m_cpy(x, left, sizeof left);
        mm_acc inv = (mm_acc)mm_div(mm_w(0x10000), (int32_t)(rate >> 2)) << 7;
        mm_acc a = mm_dmul((int32_t)frac, inv) >> 1;
        mm_acc pos = a ? inv - a : 0;
        if (pos < mm_w(16)) for (; n < 16 && pos < mm_w(50); n++, pos += inv) {
            const int32_t *p = x + mm_hi(pos);
            int32_t f = (int32_t)(mm_lo(pos) >> 1);
            dl_store(d, (w + n) & DL_MASK, dl_interp(p, f), dl_interp(p + 17, f));
        }
    }
    d->wpos = (d->wpos + rate * 16) & (mm_w(DL_LEN) - 1);
    d->ahead = (uint8_t)(n > used ? n - used : 0);
    if (d->fill < DL_LEN) d->fill = (uint16_t)CLAMP(d->fill + used, 0u, DL_LEN);
    if (d->count > 1 && d->wide < DL_LEN) d->wide = (uint16_t)CLAMP(d->wide + used, 0u, DL_LEN);
    if (d->count == 6 || d->end) {
        d->end = (uint16_t)CLAMP(d->end + used, 0u, DL_LEN);
        if (d->count < 6) {
            if (d->begin + used < d->end) d->begin += used;
            else d->begin = d->end = 0;
        }
    }
}
