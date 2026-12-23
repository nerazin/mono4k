/* SPDX-License-Identifier: GPL-3.0-only */
/* Standalone mixer tests. One project gives the FM-1's SET layout. */
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#define M2K_PROJECTS 1
#include "m2k_core.c"
#include "m2k_six.c"

/* Frozen renders from the 0.3.3 source. Include all 128 DRIV settings,
 * both directions of the knob ramp, mixed FX and all delay densities. */
static uint32_t legacy(int machine, int set)
{
    m2k_init(42);
    m2k_setting(S_CLIP, enc(CLIP_SOFT, 3));
    six_start(machine, set);
    uint32_t h = 2166136261u;
    int16_t out[256];
    for (int b = 0; b < 1024; b++) {
        PAT(cur_pat)->glob[G_DRIV] = (uint8_t)((b / 8 * 93) & 127);
        m2k_render(out, 128);
        for (int i = 0; i < 256; i++) h = (h ^ (uint16_t)out[i]) * 16777619u;
    }
    return h;
}

static void transfer(void)
{
    assert(T_DRIV[0] == 256 && T_MVOL[100] == 32768);
    for (int32_t v = -131072; v <= 131072; v++) {
        int32_t l = v, r = -v;
        drive_pair(&l, &r, 256, 32768, 0, 1);
        assert(l == (v > 32767 ? 32767 : v < -32768 ? -32768 : v));
        assert(r == (v > 32768 ? -32768 : v < -32767 ? 32767 : -v));
        if (v >= -32767 && v <= 32767) assert(l == -r);
    }
#ifdef CLIP_EXHAUSTIVE
    /* Every signed int32 input, including both endpoints. */
    for (int64_t x = INT_MIN; x <= INT_MAX; x++) {
        volatile int32_t a = (int32_t)x;
        int32_t l = a, r = a;
        drive_pair(&l, &r, 256, 32768, 0, 1);
        assert(l == (x < -32768 ? -32768 : x > 32767 ? 32767 : x) && r == l);
    }
#endif
    for (int d = 0; d < 128; d++) for (int mv = 0; mv < 128; mv++) {
        int32_t l = INT_MIN, r = INT_MAX;
        bus.dv_l = INT_MAX; bus.dv_r = INT_MIN;
        drive_pair(&l, &r, T_DRIV[d], T_MVOL[mv], drive_mix(d), 1);
        assert(l >= -32768 && l <= 0 && r >= 0 && r <= 32767);
        if (mv == 100 && d <= 96) assert(l == -32768 && r == 32767);
    }
    for (int v = 1; v <= 159 * 256; v++) {
        assert(mix_gain(T_MM_VOL, v) >= mix_gain(T_MM_VOL, v - 1));
        assert(mix_gain(T_MM_LEVL, v) >= mix_gain(T_MM_LEVL, v - 1));
        if (v <= 127 * 256) assert(mix_gain(T_MM_VOL, v) == (v * v >> 7));
    }
    assert(fabs(20 * log10(mix_gain(T_MM_VOL, 159 * 256) / 8388608.) - 8) < .00001);
    assert(fabs(20 * log10(mix_gain(T_MM_LEVL, 159 * 256) / 8388608.) - 3) < .00001);
    int32_t y[32] = {0}, rs[16] = {0};
    m2k_init(42);
    trk_t *t = &trk[0];
    memset(t, 0, sizeof *t);
    t->eff[P_PAN] = t->eff[P_VOL] = 127;
    t->aenv = 1u << 30;
    mm_mixer_amp(0, M_GSIN, 0, y, rs, 256, 0);
    assert(mm_mix[0].gain[0] == -1 && mm_mix[0].gain[1] > 8200000);
}

static int32_t sat(int x) { return x < -8388608 ? -8388608 : x > 8388607 ? 8388607 : x; }
static void order(void)
{
    int32_t a[3][6][32] = {0}, l[16], r[16], dry[32];
    unsigned u = 251;
    m2k_init(42);
    mixer_select();
    for (int b = 0; b < 4096; b++) {
        int k = b % 3;
        for (int t = 0; t < 6; t++) {
            trk[t].eff[P_LEVL] = 127;
            trk[t].mod[P_LEVL] = 0;
            mm_mix[t].level = 8258046;
            for (int i = 0; i < 32; i++) {
                u = 1664525u * u + 1013904223u;
                dry[i] = (int32_t)(u >> 8) - 8388608;
                if (b < 3) dry[i] = t < 2 ? 7500000 : t == 2 ? -7500000 : 0;
                int32_t wet = b < 3 ? 0 : (int)(u & 0xffffff) - 8388608;
                (i < 16 ? mml[t] : mmr[t])[i % 16] = wet;
                a[k][t][i] = sat((int32_t)(((int64_t)dry[i] + wet) * 8258046 >> 23));
            }
            mix_level(t, dry, 1);
        }
        int cut = 2 + b % 3;
        mix_ordered(l, r, 0, cut);
        mix_ordered(l, r, cut, 6);
        for (int i = 0; i < 32; i++) {
            int32_t v = 0;
            for (int j = 0; j < 6; j++) v = sat(v + a[j < 3 ? (k + 1) % 3 : k][j][i]);
            assert((i < 16 ? l : r)[i % 16] == (v >> 8));
        }
    }
}

static void settings(void)
{
    static uint8_t blob[1024 * 1024];
    int cap;
    uint8_t *buf = m2k_store_buf(&cap);
    m2k_init(42);
    ui.splash_end = 0;
    ui.page = PG_GLO; ui.sub = GS_SET;
    mixer_select();
    assert(track_clip == CLIP_MM && knob_at(3) == SETTING(S_CLIP));
    for (int i = 1; i <= 3; i++) {
        if (i == 3) m2k_button(B_OCTD, 1);
        m2k_encoder(E_K4, 1);
        if (i == 3) m2k_button(B_OCTD, 0);
        mixer_select();
        assert(track_clip == i % 3);
    }
    for (int i = 0; i < 3; i++) {
        m2k_setting(S_CLIP, enc(i, 3));
        m2k_pattern(21);
        mixer_select();
        assert(track_clip == i);
        int n = m2k_store_pack();
        assert(n > 26 && n <= cap && n <= (int)sizeof blob);
        memcpy(blob, buf, n);
        for (int j = 0; j < 5; j++) {
            m2k_init(91);
            memcpy(buf, blob, n);
            if (j == 1) buf[10 + S_CLIP_TAG] = 0;
            if (j == 2) buf[10 + S_CLIP] = buf[10 + S_CLIP_TAG] = 255;
            if (j == 3) buf[10 + S_CLIP] = 97;
            if (j == 4) buf[10 + S_CLIP] = buf[10 + S_CLIP_TAG] = 0;
            assert(m2k_store_unpack(n));
            mixer_select();
            assert(track_clip == (j ? CLIP_MM : i));
            assert(cur_pat == 21);
        }
    }
}

int main(void)
{
    const uint32_t hash[] = {2078014706u, 4195360652u, 2126354786u, 723375176u, 2775798945u};
    for (int i = 0; i < 5; i++) assert(legacy(M_COUNT + i, i % 3) == hash[i]);
    transfer();
    order();
    settings();
    puts("  CLIP passed. Legacy PCM, hard transfer, extremes, gains, ordered bus, SET and storage");
    return 0;
}
