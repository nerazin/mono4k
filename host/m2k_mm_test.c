/* SPDX-License-Identifier: GPL-3.0-only */
/* MONO4K: the Monomachine's own machines (firmware/src/m2k_mm.c) held to the cores they were ported from.
 *   cc -O2 -Wall -Wno-unused-function -Ifirmware/src -Ifirmware/gen -o build/host/m2k_mm_test host/m2k_mm_test.c -lm \
 *      && build/host/m2k_mm_test
 * Each machine plays 40,000 blocks of a random stimulus (block words anywhere in 0 .. 0x7fffff, any pitch index, trigs)
 * and its output's FNV-1a must be the one the mono-gnd-clap / mono-fm-clap / mono-swave-clap core gives for the same
 * stimulus (GOLD: from those cores, which are proven sample for sample against the Monomachine's OS 1.32B in an
 * emulator). SWAV-ENS's goes on through its chorus, at PAN 64, both sides hashed; FX-RINGMOD hears noise at any level,
 * another on each side, or for stretches of 256 blocks the same on both (MONO4K then works out one side, once the two
 * sides' memories are alike), both sides hashed. M2K_MM_REF builds the other side, with the cores' folders on the
 * include path, and prints GOLD:
 *   cc -O2 -w -DM2K_MM_REF -DGOLD_HERE=0 -I ../mono-fm-clap/source -I ../mono-gnd-clap/source \
 *      -I ../mono-swave-clap/source -I ../mono-ringmod-clap/source -o build/mm_ref host/m2k_mm_test.c -lm
 * Exit 1 on a difference. */
#include <stdint.h>
#include <stdio.h>
#ifdef M2K_MM_REF
#include "mono_gnd.h"
#include "mono_fm.h"
#include "mono_swave.h"
#include "mono_ringmod.h"
#else
#include "m2k_core.c"
#endif

#define BLOCKS 40000
#ifndef GOLD_HERE
#define GOLD_HERE 0xfc2b0cd0, 0xab8de6fa, 0x1380c0be, 0x5e2db3aa, 0xd1828d89, 0x36351a03, 0x04666dd0, 0x69f4ab15, 0xf7abfc48
#endif
#define NM 9
static const uint32_t GOLD[NM] = {GOLD_HERE};

static uint32_t rs;
static uint32_t rnd(void) { rs = rs * 1664525u + 1013904223u; return rs >> 8; }
static uint32_t h;
static void hash(const int32_t *x, int n)
{
    for (int i = 0; i < n; i++)
        for (int b = 0; b < 3; b++) h = (h ^ (((uint32_t)x[i] >> (8 * b)) & 255u)) * 16777619u;
}

/* machine k: 0 GND-SIN, 1 GND-NOIS, 2 FM+STAT, 3 FM+PAR, 4 FM+DYN, 5 SWAV-SAW, 6 SWAV-PULS, 7 SWAV-ENS, 8 FX-RINGMOD */
static uint32_t run(int k)
{
    int32_t syn[8], pitch = 0x2800, x[2][16];
    rs = 1234567u + (uint32_t)k;
    h = 2166136261u;
    for (int i = 0; i < 8; i++) syn[i] = 0x400000;
#ifdef M2K_MM_REF
    MonoGnd g; MonoFm f; static MonoSwave w; static MonoRingmod q;
    int32_t pan[2];
    mq_reset(&q);
    mg_init(&g, k == 1); mf_init(&f, k < 2 || k > 4 ? 0 : k - 2); ms_init(&w, k < 5 || k > 7 ? 0 : k - 5); ms_pan(0x400000, pan);
#else
    mm_gnd_t g; mm_fm_t f; mm_sw_t w; mm_ring_t q;
    mm_ring_init(&q);
    static int32_t line[1024];
    const int32_t pan[2] = MM_PAN_MID;
    mm_gnd_init(&g); mm_fm_init(&f); mm_sw_init(&w, k < 5 || k > 7 ? 0 : k - 5); m_set(line, 0, sizeof line);
#endif
    for (int b = 0; b < BLOCKS; b++) {
        /* the first third: knobs as the panel sends them; then any word */
        if (!(rnd() & 7)) {            /* (one change in eight to 0: a level off, where a product is left out) */
            int i = rnd() & 7; uint32_t v = rnd() & 0x7fffff;
            if (!(rnd() & 7)) v = 0;
            syn[i] = (int32_t)(b < BLOCKS / 3 ? v & 0x7f0000 : v);
        }
        if (!(rnd() & 15)) pitch = (int32_t)(rnd() % (0x5800 + 1));
        const int trig = !(rnd() & 63);
        int32_t in[2][16], ext[2][16];
        if (k == 8) {                  /* (noise in and at EXT, each block at its own level, an eighth of them silent) */
            const int sa = (int)(rnd() & 7), sb = (int)(rnd() & 7), sc = (int)(rnd() & 7);
            for (int i = 0; i < 16; i++) {
                in[0][i] = sa == 7 ? 0 : ((int32_t)(rnd() << 8) >> 8) >> sa;
                in[1][i] = sc == 7 ? 0 : ((int32_t)(rnd() << 8) >> 8) >> sc;
                if (b & 256) in[1][i] = in[0][i];
                ext[0][i] = ext[1][i] = sb == 7 ? 0 : ((int32_t)(rnd() << 8) >> 8) >> sb;
            }
        }
#ifdef M2K_MM_REF
        if (k < 2) mg_block(&g, syn, pitch, x);
        else if (k < 5) mf_block(&f, syn, pitch, trig, x[0]);
        else if (k < 8) ms_block(&w, syn, pitch, trig, x[0]);
        else {
            mq_block(&q, syn, pitch, in, ext, x);
        }
        if (k == 7) { for (int i = 0; i < 16; i++) x[1][i] = x[0][i]; ms_chorus(&w, syn, pan, x); }
#else
        if (k == 0) mm_sin(&g, mm_freq(pitch), x[0], 0);
        else if (k == 1) mm_nois(&g, syn, x);
        else if (k < 5) mm_fm_block(&f, k - 2, syn, pitch, trig, x[0]);
        else if (k < 8) mm_sw_block(&w, k - 5, syn, pitch, trig, x[0]);
        else mm_ring_block(&q, syn, pitch, in, ext[0], (b & 256) != 0, x);
        if (k == 7) { for (int i = 0; i < 16; i++) x[1][i] = x[0][i]; mm_chorus(&w, syn, pan, line, x); }
#endif
        hash(x[0], 16);
        if (k == 1 || k >= 7) hash(x[1], 16);
    }
    return h;
}

int main(void)
{
    static const char *name[NM] = {"GND-SIN", "GND-NOIS", "FM+STAT", "FM+PAR", "FM+DYN", "SWAV-SAW", "SWAV-PULS", "SWAV-ENS", "FX-RINGMOD"};
    int bad = 0;
#ifdef M2K_MM_REF
    mg_tables(); mf_tables(); ms_tables(); mq_tables();
    for (int k = 0; k < NM; k++) printf("0x%08x%s", run(k), k < NM - 1 ? ", " : "\n");
#else
    for (int k = 0; k < NM; k++) {
        const uint32_t v = run(k);
        printf("  %-10s %08x %s\n", name[k], v, v == GOLD[k] ? "the same" : "DIFFERS");
        bad |= v != GOLD[k];
    }
    /* the pitch: A4 (note 69, TUNE 64) is the Monomachine's 439.95 Hz (its index 12117, half a step under 440) */
    const uint64_t mhz = (uint64_t)mm_dmul(0x17c6f9, mm_freq(mm_pitch(69 * 64, 64 * 256))) * 44100u * 1000u >> 37;
    printf("  A4         %u.%03u Hz %s\n", (unsigned)(mhz / 1000), (unsigned)(mhz % 1000), mhz == 439950 ? "" : "WRONG");
    bad |= mhz != 439950;
#endif
    (void)name;
    return bad;
}
