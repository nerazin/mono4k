/* SPDX-License-Identifier: GPL-3.0-only */
/* MONO4K: the Monomachine's own machines (firmware/src/m2k_mm.c) held to the cores they were ported from.
 *   cc -O2 -Wall -Wno-unused-function -Ifirmware/src -Ifirmware/gen -o build/host/m2k_mm_test host/m2k_mm_test.c -lm \
 *      && build/host/m2k_mm_test
 * Each machine plays 40,000 blocks of a random stimulus (block words anywhere in 0 .. 0x7fffff, any pitch index, trigs)
 * and its output's FNV-1a must be the one the mono-gnd-clap / mono-fm-clap / mono-swave-clap core gives for the same
 * stimulus (GOLD: from those cores, which are proven sample for sample against the Monomachine's OS 1.32B in an
 * emulator). SWAV-ENS's goes on through its chorus, at PAN 64, both sides hashed; FX-RINGMOD hears noise at any level,
 * another on each side, or for stretches of 256 blocks the same on both (MONO4K then works out one side, once the two
 * sides' memories are alike), both sides hashed. VO-6 reads the track's amp envelope: full, silent, any level, or one
 * under its 1/256 (where the vowel's level follows it), a new one every eighth block; its trigs come thick for 2048
 * blocks, then one in 512 for 2048, so that every consonant also plays out; and its three tables are hashed entry by
 * entry (one LSB in one of 6272 gains is seldom heard in a random run). FX-DYNAMIX hears FX-RINGMOD's noise, both
 * sides hashed, its two tables too. The amp's envelope: any words of ATK HOLD DEC REL, any tempo, a note on, its
 * end or a stop one block in sixteen. FX-CHORUS hashes every LP coefficient and both outputs over independent
 * inputs, jumps in the controls, silence and long sweeps. SID excludes the approximate MIX waveform. Delay
 * uses one full line, stereo noise, tempo changes, long and short delays and glides across the clock threshold.
 * M2K_MM_REF builds the other side with the cores on the
 * include path, and prints GOLD:
 *   cc -O2 -w -DM2K_MM_REF -DGOLD_HERE=0 -I ../mono-fm-clap/source -I ../mono-gnd-clap/source \
 *      -I ../mono-swave-clap/source -I ../mono-ringmod-clap/source -I ../mono-super-clap/source/cores \
 *      -o build/mm_ref host/m2k_mm_test.c -lm
 * Exit 1 on a difference. */
#include <stdint.h>
#include <stdio.h>
#ifdef M2K_MM_REF
#include "mono_gnd.h"
#include "mono_fm.h"
#include "mono_swave.h"
#include "mono_sid.h"
#include "mono_ringmod.h"
#include "mono_vo6.h"
#include "mono_dynamix.h"
#include "mono_chorus.h"
#else
#include "m2k_core.c"
#endif

#define BLOCKS 40000
#ifndef GOLD_HERE
#define GOLD_HERE 0xfc2b0cd0, 0xab8de6fa, 0x1380c0be, 0x5e2db3aa, 0xd1828d89, 0x36351a03, 0x04666dd0, 0x69f4ab15, 0xf7abfc48, \
    0xfebfff00, 0x299b6b0e, 0x63da7bd4, 0x667053ea, 0x3738a5e3, 0x7acdd2d0, 0xae7d6fce, 0x8087021b
#endif
#define NM 17
static const uint32_t GOLD[NM] = {GOLD_HERE};

static uint32_t rs;
static uint32_t rnd(void) { rs = rs * 1664525u + 1013904223u; return rs >> 8; }
static uint32_t h;
static void hash(const int32_t *x, int n)
{
    for (int i = 0; i < n; i++)
        for (int b = 0; b < 3; b++) h = (h ^ (((uint32_t)x[i] >> (8 * b)) & 255u)) * 16777619u;
}

/* machine k: 0 GND-SIN, 1 GND-NOIS, 2 FM+STAT, 3 FM+PAR, 4 FM+DYN, 5 SWAV-SAW, 6 SWAV-PULS, 7 SWAV-ENS, 8 FX-RINGMOD,
 * 9 VO-6, 10 its tables, 11 FX-DYNAMIX, 12 its tables, 13 the amp's envelope, 14 FX-CHORUS, 15 SID (except MIX), 16 stereo delay */
static uint32_t run(int k)
{
    int32_t syn[8], pitch = 0x2800, x[2][16], amp = 0x7fffff;
    rs = 1234567u + (uint32_t)k;
    h = 2166136261u;
    if (k == 15) {
#ifdef M2K_MM_REF
        MonoSid sid = {0};
        sid_init(&sid);
#else
        mm_sid_t sid;
        mm_sid_init(&sid);
#endif
        for (int b = 0; b < BLOCKS; b++) {
            if (!(b % 31)) {
                for (int j = 0; j < 7; j++) syn[j] = (int32_t)(rnd() & 0x7fffff);
                if (syn[3] >= 0x4ccccc && syn[3] < 0x666666) syn[3] = 0;
            }
            pitch = (int32_t)(rnd() % 0x5801);
            int32_t nx = b & 1 ? (int32_t)(rnd() % 0x5801) : 0;
            int32_t ny = (int32_t)(rnd() % 0x5801);
            int trig = !(rnd() & 31);
#ifdef M2K_MM_REF
            if (trig) sid_trig(&sid, syn);
            sid_block(&sid, syn, ms_freq(pitch), nx, ny, x[0]);
#else
            mm_sid_block(&sid, syn, pitch, nx ? nx : ny, trig, x[0]);
#endif
            hash(x[0], 16);
        }
        return h;
    }
    if (k == 16) {
#ifdef M2K_MM_REF
        static MonoDelay d;
        md_reset(&d);
        int32_t in[2][16];
#else
        mm_dl_t d = {.time = mm_w(8192), .rate = mm_w(1), .count = 6, .bank = {0, 1, 2, 3, 4, 5}};
        int32_t in[32], wet[32];
        m_set(dl_mem, 0x55, sizeof dl_mem);
        m_set(dl_end, 0xaa, sizeof dl_end);
#endif
        uint32_t tick = 2880;
        for (int b = 0; b < BLOCKS; b++) {
            if (!(b % 173)) {
                for (int i = 0; i < 5; i++) syn[i] = (int32_t)(rnd() % 0x7f0001);
                tick = 720 + rnd() % 6481;
            }
            if (b < 16000) syn[0] = b & 4096 ? 0x7f0000 : 0;
            for (int j = 0; j < 32; j++) {
                int32_t v = (int32_t)(rnd() << 8) >> 8;
#ifdef M2K_MM_REF
                in[j / 16][j % 16] = v;
#else
                in[j] = v;
#endif
            }
#ifdef M2K_MM_REF
            int32_t ctl[5] = {syn[0], syn[2], syn[3], syn[4], syn[1]};
            md_block(&d, ctl, tick, in, x);
            hash(x[0], 16); hash(x[1], 16);
#else
            mm_dl_block(&d, syn, tick, in, wet);
            hash(wet, 32);
#endif
            const int32_t clock[6] = {(int32_t)d.wpos, (int32_t)(d.wpos >> 24), (int32_t)d.time,
                (int32_t)(d.time >> 24), (int32_t)d.rate, (int32_t)(d.rate >> 24)};
            hash(clock, 6);
        }
        return h;
    }
    if (k == 10) {                     /* VO-6's tables */
#ifdef M2K_MM_REF
        hash(mc_cos + 139, 1556);
        for (int i = 0; i < 4; i++) hash(mv_gain[i], 1568);
        hash(mv_log, 256);
#else
        for (int i = 0; i < 1556; i++) { const int32_t v = mm_curve(MM_FCOS, 139 + i); hash(&v, 1); }
        for (int i = 0; i < 4 * 1568; i++) { const int32_t v = mm_t3(MM_VGAIN, i); hash(&v, 1); }
        hash(MM_VLOG, 256);
#endif
        return h;
    }
    if (k == 13) {                     /* the amp's envelope, and its attack table */
        int32_t amp[8] = {0, 0, 0x400000, 0x400000, 0, 0x400000, 0x400000, 0}, recip = 0x800000 / 2880;
#ifdef M2K_MM_REF
        MfAmp e = {3, 0, 0, {0, 0}};
        int32_t gain[2][16];
        hash(mf_attack, 128);
#else
        mm_amp_t e;
        mm_amp_init(&e);
        hash(MM_ATTACK, 128);
#endif
        for (int b = 0; b < 16 * BLOCKS; b++) {
            if (!(rnd() & 31)) { const int i = (int)(rnd() & 3); const uint32_t v = rnd() & 0x7fffff; amp[i] = (int32_t)(b < 5 * BLOCKS ? v & 0x7f0000 : v); }
            if (!(rnd() & 1023)) recip = 0x800000 / (int32_t)(720 + rnd() % 6481);
            const uint32_t r = rnd();
            const int note = r & 15 ? 0 : 1 + (int)((r >> 4) % 3);
#ifdef M2K_MM_REF
            mf_amp(&e, note, amp, recip, gain);
#else
            mm_amp_env(&e, note, amp, recip);
#endif
            const int32_t st[2] = {e.level, (int32_t)e.stage};
            hash(st, 2);
        }
        return h;
    }
    if (k == 12) {                     /* FX-DYNAMIX's */
#ifdef M2K_MM_REF
        hash(mx_fast, 128); hash(mx_slow, 128);
#else
        hash(MM_FAST, 128); hash(MM_SLOW, 128);
#endif
        return h;
    }
    if (k == 14) {
        /* Dirty storage on entry. Sweep both sides independently, then stress the interpolation
         * at zero delay and at full excursion, including a change back across the wrap. */
#ifdef M2K_MM_REF
        static MonoChorus ch;
        hash(md_coef, 128);
#else
        static mm_ch_line_t line[2];
        mm_ch_t ch;
        for (int i = 0; i < 128; i++) { int32_t v = MM_TONE[i]; hash(&v, 1); }
        m_set(line, 0x5a, sizeof line);
#endif
        for (int b = 0; b < BLOCKS; b++) {
            int32_t in[2][16];
            if (b < BLOCKS / 2 || !(b & 255))
                for (int j = 0; j < 8; j++) syn[j] = (int32_t)(rnd() & (b < 8192 ? 0x7f0000u : 0x7fffff));
            if (b >= 32768) {
                syn[0] = b & 1024 ? 0x7fffff : 0;
                syn[1] = syn[4] = syn[5] = 0x7fffff;
                syn[2] = b & 2048 ? 0x7fffff : 0;
            }
            for (int c = 0; c < 2; c++) for (int i = 0; i < 16; i++)
                in[c][i] = (b & 511) < 384 ? (int32_t)(rnd() << 8) >> 8 : 0;
#ifdef M2K_MM_REF
            if (!(b % 5000)) mh_reset(&ch, syn[0]);
            mh_block(&ch, syn, in, x);
#else
            if (!(b % 5000)) mm_ch_init(&ch, syn[0]);
            mm_ch_block(&ch, line, syn, in, x);
#endif
            hash(x[0], 16); hash(x[1], 16);
        }
        return h;
    }
    for (int i = 0; i < 8; i++) syn[i] = 0x400000;
#ifdef M2K_MM_REF
    MonoGnd g; MonoFm f; static MonoSwave w; static MonoRingmod q; static MonoVo6 vo; MonoDynamix dx;
    mx_reset(&dx);
    mv_init(&vo, syn);
    int32_t pan[2];
    mq_reset(&q);
    mg_init(&g, k == 1); mf_init(&f, k < 2 || k > 4 ? 0 : k - 2); ms_init(&w, k < 5 || k > 7 ? 0 : k - 5); ms_pan(0x400000, pan);
#else
    mm_gnd_t g; mm_fm_t f; mm_sw_t w; mm_ring_t q; mm_vo_t vo; mm_dx_t dx;
    mm_dx_init(&dx);
    mm_vo_init(&vo, syn);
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
        int trig = !(rnd() & 63);
        if (k == 9 && (b & 2048)) trig = (b & 511) == 100;
        int32_t in[2][16], ext[2][16];
        if (k == 8 || k == 11) {       /* (noise in and at EXT, each block at its own level, an eighth of them silent) */
            const int sa = (int)(rnd() & 7), sb = (int)(rnd() & 7), sc = (int)(rnd() & 7);
            for (int i = 0; i < 16; i++) {
                in[0][i] = sa == 7 ? 0 : ((int32_t)(rnd() << 8) >> 8) >> sa;
                in[1][i] = sc == 7 ? 0 : ((int32_t)(rnd() << 8) >> 8) >> sc;
                if (b & 256) in[1][i] = in[0][i];
                ext[0][i] = ext[1][i] = sb == 7 ? 0 : ((int32_t)(rnd() << 8) >> 8) >> sb;
            }
        }
        if (k == 9 && !(rnd() & 7)) {
            const uint32_t v = rnd(), w4 = rnd() & 3;
            amp = w4 == 0 ? 0x7fffff : w4 == 1 ? 0 : w4 == 2 ? (int32_t)(v & 0x7fffff) : (int32_t)(v & 0xffff);
        }
#ifdef M2K_MM_REF
        if (k < 2) mg_block(&g, syn, pitch, x);
        else if (k < 5) mf_block(&f, syn, pitch, trig, x[0]);
        else if (k < 8) ms_block(&w, syn, pitch, trig, x[0]);
        else if (k == 8) mq_block(&q, syn, pitch, in, ext, x);
        else if (k == 9) mv_block(&vo, syn, ms_freq(pitch), amp, trig, x[0]);
        else mx_block(&dx, syn, in, x);
        if (k == 7) { for (int i = 0; i < 16; i++) x[1][i] = x[0][i]; ms_chorus(&w, syn, pan, x); }
#else
        if (k == 0) mm_sin(&g, mm_freq(pitch), x[0], 0);
        else if (k == 1) mm_nois(&g, syn, x);
        else if (k < 5) mm_fm_block(&f, k - 2, syn, pitch, trig, x[0]);
        else if (k < 8) mm_sw_block(&w, k - 5, syn, pitch, trig, x[0]);
        else if (k == 8) mm_ring_block(&q, syn, pitch, in, ext[0], (b & 256) != 0, x);
        else if (k == 9) mm_vo_block(&vo, syn, pitch, amp, trig, x[0]);
        else mm_dx_block(&dx, syn, in, (b & 256) != 0, x);
        if (k == 7) { for (int i = 0; i < 16; i++) x[1][i] = x[0][i]; mm_chorus(&w, syn, pan, line, x); }
#endif
        hash(x[0], 16);
        if (k == 1 || k == 7 || k == 8 || k == 11) hash(x[1], 16);
    }
    return h;
}

int main(void)
{
    static const char *name[NM] = {"GND-SIN", "GND-NOIS", "FM+STAT", "FM+PAR", "FM+DYN", "SWAV-SAW", "SWAV-PULS", "SWAV-ENS", "FX-RINGMOD", "VO-6", "VO-6 tabs", "FX-DYNAMIX", "DYNMX tabs", "AMP env", "FX-CHORUS", "SID-6581", "Delay"};
    int bad = 0;
#ifdef M2K_MM_REF
    mg_tables(); mf_tables(); ms_tables(); mq_tables(); mv_tables(); mx_tables(); mh_tables();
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
