/* SPDX-License-Identifier: GPL-3.0-only */
/* Shared, deterministic input for the portable tests and an instrumented FM-1.
 * Include after m2k_core.c. A chain of six FX would have no input on T1:
 * give those cases a real source. DRY removes sends, MOD and bit effects,
 * WET keeps six delay lines, modulation, crush and moving filters, INIT
 * leaves the kit's effects in place. Hold all six notes in every set. */
enum { SIX_DRY, SIX_WET, SIX_INIT, SIX_MIXES = 5 };
static const uint8_t six_mix[SIX_MIXES][6] = {
    {M_FMP, M_VOX, M_ENS, M_SID, M_PUL, M_GNOI},
    {M_DKIK, M_DSNR, M_DHAT, M_SAW, M_FMD, M_WAV},
    {M_FMP, M_FXC, M_ENS, M_FXR, M_VOX, M_FXD},
    {M_FMS, M_FMD, M_FMP, M_SAW, M_PUL, M_ENS},
    {M_SID, M_VOX, M_FMP, M_FXC, M_FXR, M_FXD},
};

static void six_pattern(m2k_pattern_t *p, int m, int set)
{
    const int loaded = set == SIX_WET;
    pat_init(p, "SIX");
    p->glob[G_LEN] = 16;
    p->glob[G_TMPO] = 102;
    if (set != SIX_INIT) {
        p->glob[G_VERB] = loaded ? 78 : 0;
        p->glob[G_DRIV] = loaded ? 69 : 0;
        p->glob[G_ADPC] = loaded ? 14 : 0;
    }
    for (int t = 0; t < 6; t++) {
        int machine = m >= M_COUNT ? six_mix[m - M_COUNT][t] : !t && m >= M_FXC && m <= M_FXD ? M_SAW : m;
        kit_init(p, t, machine);
        uint8_t *v = p->kit[t];
        v[P_GATE] = v[P_SUS] = 127;
        for (int s = 0; s < 16; s++)
            p->step[t][s] = (m2k_step_t){(uint8_t)(38 + 3 * t + s * 7 % 12),
                                         (uint8_t)(ST_TRIG | (s % 4 ? 0 : ST_ACC)), C_ALWAYS, 0};
        if (set == SIX_INIT) continue;
        v[P_ATK] = 0;
        v[P_DEC] = v[P_REL] = 48;
        v[P_LEVL] = 75;
        v[P_VOL] = 90;
        v[P_DSND] = 64;
        v[P_SPU] = v[P_MODM] = v[P_BITS] = v[P_SRR] = v[P_FOLD] = v[P_XOR] = 0;
        if (loaded) {
            v[P_BASE] = 7; v[P_WDTH] = 49; v[P_HPQ] = 45; v[P_LPQ] = 56;
            v[P_WOF] = 98; v[P_FDEC] = 45; v[P_DIST] = 73; v[P_EQG] = 75;
            v[P_PAN] = (uint8_t)(14 + 20 * t);
            v[P_MODM] = 57; v[P_MODT] = enc(t % 3, 3); v[P_MODD] = 82; v[P_MODR] = 43;
            v[P_DSND] = t & 1 ? 15 : 112; v[P_DTIM] = (uint8_t)(15 + 15 * t);
            v[P_DFB] = 45; v[P_DBAS] = 8; v[P_DWID] = 106;
            v[P_SPU] = 55; v[P_BITS] = 12; v[P_SRR] = 21; v[P_FOLD] = 17;
            if (machine == M_GNOI) { v[0] = 110; v[2] = 108; }
            if (machine == M_ENS) { v[5] = 85; v[6] = 110; }
            if (machine == M_SID) {
                v[0] = 29; v[1] = 87; v[2] = 127; v[3] = (uint8_t)(t % 5 * 28);
                v[4] = 96; v[5] = 127; v[6] = 56;
            }
        }
    }
}

static void six_start(int m, int set)
{
    m2k_pattern_t *p = PAT(cur_pat);
    six_pattern(p, m, set);
    for (int t = 0; t < 6; t++) m_cpy(trk[t].eff, p->kit[t], P_COUNT);
    lockmap_build();
    seq_tempo();
    seq_play(1);
}
