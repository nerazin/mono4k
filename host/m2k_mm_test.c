/* SPDX-License-Identifier: GPL-3.0-only */
/* MONO4K: the Monomachine's own machines (firmware/src/m2k_mm.c) held to the cores they were ported from.
 *   cc -O2 -Wall -Wno-unused-function -Ifirmware/src -Ifirmware/gen -o build/host/m2k_mm_test host/m2k_mm_test.c -lm \
 *      && build/host/m2k_mm_test
 * Each machine plays 40,000 blocks of a random stimulus (block words anywhere in 0 .. 0x7fffff, any pitch index, trigs)
 * and its output's FNV-1a must be the one the mono-gnd-clap / mono-fm-clap core gives for the same stimulus (GOLD: from
 * those cores, which are proven sample for sample against the Monomachine's OS 1.32B in an emulator). M2K_MM_REF builds
 * the other side, with the cores' folder on the include path, and prints GOLD:
 *   cc -O2 -w -DM2K_MM_REF -I ../mono-fm-clap/source -I ../mono-gnd-clap/source -o build/mm_ref host/m2k_mm_test.c -lm
 * Exit 1 on a difference. */
#include <stdint.h>
#include <stdio.h>
#ifdef M2K_MM_REF
#include "mono_gnd.h"
#include "mono_fm.h"
#else
#include "m2k_core.c"
#endif

#define BLOCKS 40000
static const uint32_t GOLD[5] = {0xbaaa647c, 0x9b89e1f1, 0xe1f3b08b, 0x3f26aae4, 0x302f0c45};

static uint32_t rs;
static uint32_t rnd(void) { rs = rs * 1664525u + 1013904223u; return rs >> 8; }
static uint32_t h;
static void hash(const int32_t *x, int n)
{
    for (int i = 0; i < n; i++)
        for (int b = 0; b < 3; b++) h = (h ^ (((uint32_t)x[i] >> (8 * b)) & 255u)) * 16777619u;
}

/* machine k: 0 GND-SIN, 1 GND-NOIS, 2 FM+STAT, 3 FM+PAR, 4 FM+DYN */
static uint32_t run(int k)
{
    int32_t syn[8], pitch = 0x2800, x[2][16];
    rs = 1234567u + (uint32_t)k;
    h = 2166136261u;
    for (int i = 0; i < 8; i++) syn[i] = 0x400000;
#ifdef M2K_MM_REF
    MonoGnd g; MonoFm f;
    mg_init(&g, k == 1); mf_init(&f, k < 2 ? 0 : k - 2);
#else
    mm_gnd_t g; mm_fm_t f;
    mm_gnd_init(&g); mm_fm_init(&f);
#endif
    for (int b = 0; b < BLOCKS; b++) {
        /* the first third: knobs as the panel sends them; then any word */
        if (!(rnd() & 7)) { int i = rnd() & 7; uint32_t v = rnd() & 0x7fffff; syn[i] = (int32_t)(b < BLOCKS / 3 ? v & 0x7f0000 : v); }
        if (!(rnd() & 15)) pitch = (int32_t)(rnd() % (0x5800 + 1));
        const int trig = !(rnd() & 63);
#ifdef M2K_MM_REF
        if (k < 2) mg_block(&g, syn, pitch, x);
        else mf_block(&f, syn, pitch, trig, x[0]);
#else
        if (k == 0) mm_sin(&g, mm_freq(pitch), x[0], 0);
        else if (k == 1) mm_nois(&g, syn, x);
        else mm_fm_block(&f, k - 2, syn, pitch, trig, x[0]);
#endif
        hash(x[0], 16);
        if (k == 1) hash(x[1], 16);
    }
    return h;
}

int main(void)
{
    static const char *name[5] = {"GND-SIN", "GND-NOIS", "FM+STAT", "FM+PAR", "FM+DYN"};
    int bad = 0;
#ifdef M2K_MM_REF
    mg_tables(); mf_tables();
    for (int k = 0; k < 5; k++) printf("0x%08x%s", run(k), k < 4 ? ", " : "\n");
#else
    for (int k = 0; k < 5; k++) {
        const uint32_t v = run(k);
        printf("  %-8s %08x %s\n", name[k], v, v == GOLD[k] ? "the same" : "DIFFERS");
        bad |= v != GOLD[k];
    }
    /* the pitch: A4 (note 69, TUNE 64) is the Monomachine's 439.95 Hz (its index 12117, half a step under 440) */
    const uint64_t mhz = (uint64_t)mm_dmul(0x17c6f9, mm_freq(mm_pitch(69 * 64, 64 * 256))) * 44100u * 1000u >> 37;
    printf("  A4       %u.%03u Hz %s\n", (unsigned)(mhz / 1000), (unsigned)(mhz % 1000), mhz == 439950 ? "" : "WRONG");
    bad |= mhz != 439950;
#endif
    (void)name;
    return bad;
}
