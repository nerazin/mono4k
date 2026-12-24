/* SPDX-License-Identifier: GPL-3.0-only */
/* Compile with PLAYBACK_REF and the v0.2.0 headers to reproduce the
 * reference hashes. Use 16 frames per call there and 16..128 here.
 * The current hashes use 0.3.4 with T3 selected (so the injected T3
 * key owns its gate) and MIDI emitted for each arp and ratchet hit.
 * They also match a run at 16 frames per call with T3 unselected.
 * Each sequence of edits is independent of the engine's random source. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "m2k_core.c"
#include "m2k_six.c"

static uint32_t edit_seed;
static unsigned draw(void)
{
    edit_seed = edit_seed * 1664525u + 1013904223u;
    return edit_seed >> 8;
}

static unsigned knob(void)
{
    unsigned v = draw();
    return v & 1 ? (v >> 1 & 127) : v & 2 ? 127 : 0;
}

static void setup(int scene)
{
    edit_seed = (unsigned)scene * 19u + 826u;
    m2k_init(scene + 1);
#ifdef M2K_CLIP_MODES
    m2k_setting(S_CLIP, enc(CLIP_SOFT, M2K_CLIP_MODES));
#endif
    m2k_setting(S_SYNO, 127);
    m2k_setting(S_NOTO, 127);
    m2k_pattern_t *p = PAT(cur_pat);
    six_pattern(p, M_FMP, scene % 3);
    for (int t = 0; t < 6; t++) {
        p->machine[t] = t >= 2 && scene % 5 == 1 ? M_FXC + draw() % 3 : draw() % M_COUNT;
        if (scene % 4 != 3)
            for (int j = 0; j < P_COUNT; j++) p->kit[t][j] = (uint8_t)knob();
        if (scene % 4)
            for (int j = 0; j < 3; j++) p->kit[t][P_LFO + 8 * j + L_DEST] = 0;
        p->kit[t][P_GATE] = p->kit[t][P_SUS] = 127;
        memcpy(trk[t].eff, p->kit[t], P_COUNT);
    }
    lockmap_build();
    seq_tempo();
    seq_play(1);
}

static void live_edit(int scene, int b)
{
    m2k_pattern_t *p = PAT(cur_pat);
    unsigned t = draw() % 6;
    if (b % 5 == 0) {
        uint8_t value = (uint8_t)knob();
        trk[t].eff[draw() % P_COUNT] = value;
    }
    if (b % 13 == 9) trk[t].eff[P_DTIM] = (uint8_t)knob();
    if (b % 17 == 0) trk[t].eff[P_DSND] = b & 1 ? 64 : (uint8_t)knob();
    if (b % 29 == 0) p->glob[G_TMPO] = (uint8_t)(draw() % 241);
    if (b % 61 == 15) p->machine[t] = (uint8_t)(draw() % M_COUNT);
    if (b == 80 || b == 97) m2k_midi(b == 80 ? 0x92 : 0x82, 56, b == 80 ? 111 : 0);
    if (b == 178 || b == 194) seq_play(b == 194);
    if (b == 42 && scene % 7 == 0) p->glob[G_POLY1] = 127;
    if (b == 144) p->glob[G_POLY1] = 0;
}

static uint32_t word(uint32_t h, uint32_t x) { return (h ^ x) * 16777619u; }

int main(int argc, char **argv)
{
    int long_run = argc == 2 && !strcmp(argv[1], "--long");
    if (argc != 1 && !long_run) return 2;
    uint32_t audio = 2166136261u, midi = 2166136261u;
    unsigned frames = 0, events = 0;
    for (int s = 0; s < (long_run ? 2048 : 64); s++) {
        setup(s);
        for (int b = 0; b < 256; b++) {
            live_edit(s, b);
            int16_t pcm[256];
            int n = 16 * (1 + draw() % 8);
#ifdef PLAYBACK_REF
            for (int f = 0; f < n; f += 16) m2k_render(pcm + 2 * f, 16);
#else
            m2k_render(pcm, n);
#endif
            frames += n;
            for (int j = 0; j < 2 * n; j++) audio = word(audio, (uint16_t)pcm[j]);
            uint8_t msg[3];
            int len;
            while ((len = m2k_midi_out(msg, m2k_samples())) > 0) {
                midi = word(midi, (unsigned)len);
                for (int j = 0; j < len; j++) midi = word(midi, msg[j]);
                events++;
            }
            midi = word(midi, 0); /* preserve the render boundary */
        }
        if (s == 63 || s == 2047) {
            printf("  %d scenes, %u stereo frames, %u MIDI messages, hashes %08x %08x\n",
                   s + 1, frames, events, audio, midi);
#ifdef PLAYBACK_REF
            if (s == 63 ? audio != 0x9ee77062u || midi != 0xe024ace2u
                        : audio != 0x31e548ceu || midi != 0x3cdc7827u) {
#else
            if (s == 63 ? audio != 0x9ee77062u || midi != 0x6735b4d6u
                        : audio != 0xe2e4c8f4u || midi != 0x2cf91af9u) {
#endif
                fprintf(stderr, "playback diverged after %d scenes\n", s + 1);
                return 1;
            }
        }
    }
    return 0;
}
