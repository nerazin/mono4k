/* SPDX-License-Identifier: GPL-3.0-only */
/* Compile with -DM2K_MM_REF and mono-super-clap/source on the include
 * path to run the same vectors through the normal-range reference.
 * Supply both halves of AMP's input. The first three low words supplied
 * by an actual track can differ on the two instruments. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef M2K_MM_REF
#define MONO_TRACK_HOST_H
#include "mono_track.h"
#else
#include "m2k_core.c"
#endif

static uint32_t seed = 89151;
static int32_t sample(void)
{
    seed = seed * 1664525u + 1013904223u;
    return (int32_t)(seed >> 8) - 8388608;
}

/* A rounded reciprocal can carry a negative fraction into the next
 * frame. Check both the interpolated points and the next history pair
 * across that boundary, including the 17th history position at SRR 0. */
static uint32_t rate_boundary(void)
{
#ifdef M2K_MM_REF
    static MonoSrrChorus s;
    sr_reset(&s);
#else
    mm_mix_t s = {0};
#endif
    uint32_t h = 2166136261u;
    for (int b = 0; b < 32; b++) {
        int32_t x[32];
        for (int i = 0; i < 32; i++) x[i] = sample();
        int k = b % 4 == 0 ? 0 : b % 4 == 1 ? 127 : b * 3;
        int phase = b & 4 ? -1 : -8388700;
#ifdef M2K_MM_REF
        if (!(b & 1)) {
            s.phase_hi = -1;
            s.phase_lo = (uint32_t)phase & 0xffffff;
        }
        int32_t y[2][16];
        memcpy(y, x, sizeof y);
        sr_srr(&s, k << 16, y);
        memcpy(x, y, sizeof x);
        int32_t history[] = {s.s1[0], s.s1[1], s.s2[0], s.s2[1], s.phase_hi * 16777216 + (int)s.phase_lo};
#else
        if (!(b & 1)) s.phase = phase;
        mix_rate(&s, k << 8, x);
        int32_t history[] = {s.older[0], s.older[1], s.newer[0], s.newer[1], s.phase};
#endif
        for (int i = 0; i < 32; i++) h = (h ^ (uint32_t)x[i]) * 16777619u;
        for (int i = 0; i < 5; i++) h = (h ^ (uint32_t)history[i]) * 16777619u;
    }
    return h;
}

int main(void)
{
#ifdef M2K_MM_REF
    static MonoTrack s;
    mt_tables();
    mt_reset(&s, MT_NOIS, 0);
#else
    m2k_init(42);
    mixer_select();
    trk_t *t = &trk[0];
    memset(t, 0, sizeof *t);
#endif
    uint32_t hash = 2166136261u;
    for (int b = 0; b < 32768; b++) {
        int32_t a[32], y[32];
        for (int i = 0; i < 32; i++) {
            a[i] = sample() >> (b % 6);
            y[i] = sample();
        }
        int vol = b < 16384 ? b >> 7 : sample() & 127;
        int pan = b < 16384 ? b & 127 : sample() & 127;
        int rate = b % 4 == 0 ? 0 : b % 4 == 1 ? 32512 : (sample() & 32767) % 32513;
        int env = b & 2 ? 8388607 : sample() & 8388607;
#ifdef M2K_MM_REF
        int32_t w[MT_WORDS] = {0}, g[2][16], out[2][16];
        w[W_HOLD] = 127 << 16;
        w[W_VOL] = vol << 16;
        w[W_PAN] = pan << 16;
        s.amp.level = env;
        s.amp.stage = 1;
        s.amp.held = 0;
        mf_amp(&s.amp, 0, w, 2912, g);
        for (int i = 0; i < 32; i++)
            out[i / 16][i % 16] = mf_apply(g[i / 16][i % 16], mf_long(a[i], (uint32_t)y[i]));
        sr_srr(&s.srr, rate << 8, out);
        memcpy(y, out, sizeof out);
#else
        t->aenv = (uint32_t)env << 7;
        t->eff[P_PAN] = (uint8_t)pan;
        t->eff[P_VOL] = (uint8_t)vol;
        t->eff[P_SRR] = (uint8_t)(rate >> 8);
        t->mod[P_SRR] = rate & 255;
        memcpy(mml[0], a, sizeof mml[0]);
        memcpy(mmr[0], a + 16, sizeof mmr[0]);
        int32_t reverb[16] = {0};
        mm_mixer_amp(0, M_GNOI, 1, y, reverb, 256, 0);
#endif
        for (int i = 0; i < 32; i++) hash = (hash ^ (uint32_t)y[i]) * 16777619u;
    }
    printf("  MM AMP, PAN and SRR over 1048576 channel samples, hash %08x\n", (unsigned)hash);
    seed = 89151;
    uint32_t edge = rate_boundary();
    printf("  SRR boundary samples and history %08x\n", (unsigned)edge);
    return hash != 0x5ea3e0b2u || edge != 0x85b400fcu;
}
