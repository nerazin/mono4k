/* SPDX-License-Identifier: GPL-3.0-only */
/* Can also be compiled unchanged against v0.2.0's firmware/src and gen.
 * The five audio hashes come from that build, with the 1024/2048 frame
 * lines and the original delay store loop. No dependence on host padding. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "m2k_core.c"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "history:%d: %s\n", __LINE__, #x); exit(1); } } while (0)

static uint32_t seed;
static uint32_t next24(void)
{
    seed = seed * 1664525u + 1013904223u;
    return seed >> 8;
}
static uint32_t word(uint32_t h, int32_t x)
{
    return (h ^ (uint32_t)x) * 16777619u;
}

static void interpolator(void)
{
    seed = 9;
    for (int i = 0; i < 1000000; i++) {
        int32_t p[2];
        p[0] = i & 8 ? mm_sx(next24()) : (i & 1 ? MM_ONE : -0x800000);
        p[1] = i & 4 ? mm_sx(next24()) : (i & 2 ? MM_ONE : -0x800000);
        int32_t f = i % 3 ? (int32_t)(next24() >> 1) : 0x400000;
        const int64_t v = ((int64_t)0x800000 - f) * p[0] + (int64_t)f * p[1];
        const int32_t q = (int32_t)(v >> 23);
        const int32_t r = (int32_t)(v & 0x7fffff);
        CHECK(dl_interp(p, f) == q + (r > 0x400000 || (r == 0x400000 && (q & 1))));
    }
}

/* Write all addresses, then read through the full-bank address function.
 * Include both retained frames in dl_end, on every possible owning track. */
static void addresses(void)
{
    for (int bank = 0; bank < 6; bank++) {
        mm_dl_t d = {.count = 1, .fill = DL_LEN};
        d.bank[0] = (uint8_t)bank;
        memset(dl_mem, 0xa5, sizeof dl_mem);
        memset(dl_end, 0xa5, sizeof dl_end);
        for (unsigned j = 0; j < DL_LEN; j++)
            dl_store(&d, j, (int)j * 151, -((int)j * 401));
        for (unsigned j = 0; j < DL_LEN; j += 3) {
            int32_t l, r;
            dl_load(&d, j, &l, &r);
            CHECK(l == dl_decode(dl_encode((int)j * 151)));
            CHECK(r == dl_decode(dl_encode(-((int)j * 401))));
        }
        for (int b = 0; b < 6; b++) {
            if (b != bank) for (unsigned j = 0; j < DL_BYTES; j++) CHECK(dl_mem[b][j] == 0xa5);
            for (unsigned j = 0; j < 12; j++) if (b != bank || (j >= 3 && j < 9)) CHECK(dl_end[b][j] == 0xa5);
        }
    }
}

static uint32_t echoes(int count)
{
    seed = 152;
    mm_dl_t d = {.rate = mm_w(1), .time = mm_w(4048), .wpos = mm_w(16377),
                 .count = (uint8_t)count, .bank = {4, 1, 0, 5, 2, 3}};
    memset(dl_mem, 0x5a, sizeof dl_mem);
    memset(dl_end, 0x5a, sizeof dl_end);
    int32_t ctl[5] = {8 << 16, 0, 60 << 16, 0, 127 << 16};
    uint32_t h = 0, tick = 3200, direct = 0, fractional = 0;
    for (int n = 0; n < 32768; n++) {
        if (n % 143 == 142) {
            tick = 720 + next24() % 6481;
            for (int j = 0; j < 5; j++) ctl[j] = (int32_t)(next24() >> 1);
        }
        int32_t in[32], wet[32];
        for (int j = 0; j < 32; j++) in[j] = mm_sx(next24());
        mm_dl_block(&d, ctl, tick, in, wet);
        if (d.rate == mm_w(1) && !mm_lo(d.wpos)) direct++;
        if (mm_lo(d.wpos)) fractional++;
        for (int j = 0; j < 32; j++) h = word(h, wet[j]);
        h = word(h, d.ahead);
        h = word(h, d.fill);
        h = word(h, d.wide);
        h = word(h, mm_hi(d.wpos));
        h = word(h, mm_lo(d.wpos));
    }
    CHECK(direct && fractional && d.fill == DL_LEN);
    return h;
}

static uint32_t modulation(void)
{
    trk_t t = {0};
    seed = 4096;
    uint32_t h = 0;
    memset(mod_mem[0], 0, sizeof mod_mem[0]);
    for (int n = 0; n < 32768; n++) {
        int type = (n / 113) % 3, fine = n & 1;
        int depth = (type == 2 ? 206 : type ? 200 : 441) * (int)(n & 2 ? 127 : next24() & 127);
        int32_t mid[16], side[16];
        for (int i = 0; i < 16; i++) mid[i] = mm_sx(next24()) >> (fine ? 0 : 8);
        uint32_t inc = next24();
        mod_block(&t, mod_mem[0], mid, side, type, inc, depth, (int)(next24() % 255), fine);
        for (int i = 0; i < 16; i++) { h = word(h, mid[i]); h = word(h, side[i]); }
    }
    return h;
}

static uint32_t wow(void)
{
    seed = 2026;
    m2k_init(42);
    bus.tw = 0xffffe17eu;
    brec_t b = {.mvol = 110};
#ifdef M2K_CLIP_MODES
    b.clip = CLIP_SOFT;  /* v0.2.0's master */
#endif
    uint32_t h = 0;
    for (int n = 0; n < 32768; n++) {
        perf.on[PF_WOW] = n % 6000 < 3500;
        for (int i = 0; i < 16; i++) {
            b.L[i] = mm_sx(next24()) >> 8;
            b.R[i] = mm_sx(next24()) >> 8;
        }
        int16_t out[32];
        bus_block(&b, out);
        for (int j = 0; j < 32; j++) h = word(h, out[j]);
        h = word(h, bus.tlp_l);
        h = word(h, bus.tlp_r);
    }
    return h;
}

int main(void)
{
    interpolator();
    addresses();
    uint32_t h[5];
    h[0] = echoes(1); h[1] = echoes(3); h[2] = echoes(6);
    h[3] = modulation(); h[4] = wow();
    printf("  1M interpolations, six banks, 32768 blocks per path: %08x %08x %08x %08x %08x\n",
           h[0], h[1], h[2], h[3], h[4]);
    static const uint32_t golden[5] = {0x14ad4348, 0x7ba6d929, 0xdc1e0e33, 0x80fcd71f, 0xe78ccf23};
    CHECK(!memcmp(h, golden, sizeof h));
    return 0;
}
