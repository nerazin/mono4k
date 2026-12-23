/* SPDX-License-Identifier: GPL-3.0-only */
/* Track filter regression. To regenerate the expected hashes use -DM2K_MM_REF and
 * the mono-super-clap source directory on the include path. Each run starts from
 * rest with a fixed machine, unlike switching a track's assignment during a tail.
 * Compare the envelope, both positions, the EQ and every 24-bit sample before AMP. */
#include <stdint.h>
#include <stdio.h>
#ifdef M2K_MM_REF
#include "mono_track.h"
static const int machine[] = {MT_NOIS, MT_SAW, MT_PULS, MT_ENS, MT_WAVE};
#else
#include "m2k_core.c"
static const int machine[] = {M_GNOI, M_SAW, M_PUL, M_ENS, M_WAV};
#endif

static uint32_t seed, sum;
static uint32_t random24(void)
{
    seed = seed * 1664525u + 1013904223u;
    return seed >> 8;
}

static void add(int32_t v)
{
    for (int i = 0; i < 3; i++) sum = (sum ^ ((uint32_t)v >> (8 * i) & 255)) * 16777619u;
}

static uint32_t curves(void)
{
    sum = 2166136261;
#ifdef M2K_MM_REF
    for (int i = 0; i < 1728; i++) { add(mc_cos[i]); add(mc_pole[i]); }
    for (int i = 0; i <= 1600; i++) add(mc_sin[i]);
    for (int i = -1774; i <= 1600; i++) add(mc_rad(i) > 0x7fffa4 ? 0x7fffa4 : mc_rad(i));
    for (int i = 0; i < 1199; i++) add(mc_eq_width[i]);
    for (int i = 0; i < 256; i++) { add(mc_drive[i]); add(mc_comp[i]); }
    for (int i = 0; i < 128; i++) { add(mc_eq_cut[i]); add(mc_eq_dry[i]); add(mc_eq_ap[i]); add(mt_fdecay[i]); }
#else
    for (int i = 0; i < 1728; i++) { add(mm_curve(MM_FCOS, i)); add(mm_curve(MM_FPOLE, i)); }
    for (int i = 0; i <= 1600; i++) add(mm_curve(MM_FSIN, i));
    for (int i = -1774; i <= 1600; i++) add(mm_radius(i) > 0x7fffa4 ? 0x7fffa4 : mm_radius(i));
    for (int i = 0; i < 1199; i++) add(mm_curve(MM_EQW, i));
    for (int i = 0; i < 256; i++) { add(mm_t3(MM_FDRIVE, i)); add(mm_t3(MM_FCOMP, i < 57 ? i : 57)); }
    for (int i = 0; i < 128; i++) {
        add(i < 63 ? mm_t3(MM_EQCUT, i) : MM_ONE);
        add(mm_t3(MM_EQDRY, i)); add(mm_t3(MM_EQAP, i)); add((int32_t)(T_FDEC_DEC[i] >> 7));
    }
#endif
    return sum;
}

static uint32_t check(int id)
{
    const int m = machine[id];
#ifdef M2K_MM_REF
    static MonoTrack tr;
    memset(&tr, 0, sizeof tr);
    tr.machine = m;
    int32_t w[MT_WORDS] = {0}, low[2][16];
    w[W_ROUTE] = MT_LP_KEY | MT_HP_KEY;
#else
    trk_t *t = &trk[0];
    m_set(t, 0, sizeof *t);
#endif
    int32_t v[11] = {0}, pitch = 0, io[2][16], hp, lp;
    sum = 2166136261;
    seed = 329711u + (uint32_t)id;
    for (int b = 0; b < 40000; b++) {
        /* Boundary settings, between-step words, fast jumps and long held tails.
         * v is the filter page, then DIST, EQF, EQG, each in Q8. */
        if (!(b % 31) || (b & 256)) {
            for (int i = 0; i < 11; i++) {
                int r = (int)random24();
                v[i] = (r % 5 == 0) ? 127 * 256 : (r % 5 == 1) ? 0 : r % (127 * 256 + 1);
            }
            pitch = (int)(random24() % 0x5801);
        }
        if (b % 251 < 25) v[0] = (b % 251) * 1024 + 8;    /* halfway, ties to even */
        int trig = !b || !(random24() & 63);
        for (int c = 0; c < 2; c++) for (int j = 0; j < 16; j++) {
            int32_t r = (int32_t)random24() - 0x800000;
            io[c][j] = (b & 128) ? r : (b & 64) ? r >> 5 : 0;
        }
#ifdef M2K_MM_REF
        for (int i = 0; i < 8; i++) w[W_BASE + i] = v[i] << 8;
        w[W_DIST] = v[8] << 8; w[W_EQF] = v[9] << 8; w[W_EQG] = v[10] << 8; w[W_FTRIG] = trig;
        mt_filter_env(&tr, w);
        mt_positions(w, tr.fenv, pitch, &hp, &lp);
        mt_filter(&tr, w, hp, lp, io, low, NULL, NULL);
        int32_t eq[4];
        mc_eq(w[W_EQF], w[W_EQG], eq);
        add(tr.fenv);
#else
        if (trig) { t->fstage = 1; t->fenv = 0; }
        t->eff[P_FATK] = (uint8_t)(v[4] >> 8); t->mod[P_FATK] = v[4] & 255;
        t->eff[P_FDEC] = (uint8_t)(v[5] >> 8); t->mod[P_FDEC] = v[5] & 255;
        env_filter(t);
        const int32_t env = (int32_t)(t->fenv >> 7);
        mm_positions(v[0], v[1], v[6], v[7], env, pitch, &hp, &lp);
        mm_filter(&t->filter, m, hp, lp, v[2], v[3], v[8], v[9], v[10], io[0], id ? NULL : io[1], NULL);
        const int32_t *eq = t->filter.eq;
        add(env);
#endif
        add(hp); add(lp);
        for (int j = 0; j < 4; j++) add(eq[j]);
        for (int c = 0; c < (id ? 1 : 2); c++) for (int j = 0; j < 16; j++) add(io[c][j]);
    }
    return sum;
}

/* Check the wiring on a sounding track as well. One GND-NOIS note goes from mono
 * to stereo and back while the filter rings. Compare pre-AMP samples on both sides
 * with the reference's always-stereo path, including the return to a mono source. */
static uint32_t live(void)
{
    static const int page[8] = {17, 18, 58, 65, 32, 63, 100, 54};
    int32_t io[2][16];
#ifdef M2K_MM_REF
    static MonoTrack tr;
    int32_t w[MT_WORDS] = {0}, low[2][16];
    w[W_ROUTE] = MT_LP_KEY | MT_HP_KEY;
    w[W_PITCH] = 60 * 2048 / 12;
    w[W_PMOD] = 64 << 16;
    w[W_TICK] = 2880;
    mt_reset(&tr, MT_NOIS, w[W_PITCH]);
    for (int i = 0; i < 8; i++) w[W_BASE + i] = page[i] << 16;
#else
    m2k_init(42);
    /* Read the pre-AMP scratch after rendering. MM reuses it for the
     * post-LEVEL bus, whereas SOFT leaves the filter output here. */
    m2k_setting(S_CLIP, enc(CLIP_SOFT, 3));
    m2k_pattern_t *p = PAT(cur_pat);
    pat_init(p, "FILT");
    kit_default(p, 0, M_GNOI);
    uint8_t *k = p->kit[0];
    k[P_DEC] = 127;
    for (int i = 0; i < 8; i++) k[P_BASE + i] = (uint8_t)page[i];
    m_cpy(trk[0].eff, k, P_COUNT);
    voice_on(0, 60, 100, 0);
#endif
    sum = 2166136261;
    for (int b = 0; b < 1024; b++) {
        const int stereo = (b >= 113 && b < 383) || b >= 770;
        const int tune = b < 319 ? 64 : 82, dist = b < 770 ? 60 : 94;
        const int eqf = (b / 8) & 127;
#ifdef M2K_MM_REF
        int32_t hp, lp;
        w[W_FTRIG] = b == 0;
        w[W_SYN] = 120 << 16; w[W_SYN + 1] = 8 << 16;
        w[W_SYN + 2] = stereo << 22; w[W_SYN + 7] = tune << 16;
        w[W_DIST] = dist << 16; w[W_EQF] = eqf << 16; w[W_EQG] = 75 << 16;
        const int pitch = mf_pitch(&tr.glide, &tr.trn, w[W_PITCH], w[W_SYN + 7], 0, w[W_TICK], w[W_PMOD], 0, 0, 0);
        mg_block(&tr.gnd, w + W_SYN, pitch, io);
        mt_filter_env(&tr, w);
        mt_positions(w, tr.fenv, pitch, &hp, &lp);
        mt_filter(&tr, w, hp, lp, io, low, NULL, NULL);
#else
        int16_t output[32];
        k[0] = 120; k[1] = 8; k[2] = (uint8_t)(stereo << 6); k[7] = (uint8_t)tune;
        k[P_DIST] = (uint8_t)dist; k[P_EQF] = (uint8_t)eqf; k[P_EQG] = 75;
        m_cpy(trk[0].eff, k, P_COUNT);
        m2k_render(output, 16);
        m_cpy(io[0], mml[0], sizeof io[0]);
        m_cpy(io[1], trk[0].filter.stereo ? mmr[0] : mml[0], sizeof io[1]);
#endif
        for (int c = 0; c < 2; c++) for (int j = 0; j < 16; j++) add(io[c][j]);
    }
    return sum;
}

int main(void)
{
#ifdef M2K_MM_REF
    mt_tables();
#else
    static const uint32_t expected[] = {0x9cbb5a9e, 0x9b26870b, 0xc5309d99, 0x0eb1ebb3, 0x38acc2fd, 0xf8873427, 0xd366b395};
#endif
    const char *names[] = {"curves", "stereo", "saw", "pulse/voice", "ensemble", "wave", "live"};
    int bad = 0;
    for (int i = 0; i <= 6; i++) {
        uint32_t v = !i ? curves() : i == 6 ? live() : check(i - 1);
        printf("  FILT %-12s 0x%08x", names[i], (unsigned)v);
#ifdef M2K_MM_REF
        puts("");
#else
        puts(v == expected[i] ? " the same" : " DIFFERS");
        bad |= v != expected[i];
#endif
    }
    return bad;
}
