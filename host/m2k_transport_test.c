/* SPDX-License-Identifier: GPL-3.0-only */
/* MIDI, clock and edit regressions. Run in both track configurations. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "m2k_core.c"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static int render(int blocks)
{
    int16_t pcm[2 * 128];
    int peak = 0;
    while (blocks > 0) {
        int n = blocks > 8 ? 8 : blocks;
        m2k_render(pcm, n * M2K_SUB);
        for (int i = 0; i < 2 * n * M2K_SUB; i++) if (abs(pcm[i]) > peak) peak = abs(pcm[i]);
        blocks -= n;
    }
    return peak;
}

static m2k_pattern_t *fresh(void)
{
    m2k_init(42);
    ui.splash_end = 0;
    m2k_pattern(4);
    m2k_pattern_t *p = PAT(cur_pat);
    pattern_init_blank(p);
    for (int t = 0; t < M2K_TRACKS; t++) {
        kit_init(p, t, M_GSIN);
        p->kit[t][P_ATK] = 0;
        p->kit[t][P_DEC] = p->kit[t][P_REL] = 127;
        p->kit[t][P_SUS] = 90;
        p->kit[t][P_GATE] = 8;
    }
    work_reset_current();
    m2k_track(0);
    m2k_frame(250);
    return p;
}

static void tap(int button)
{
    m2k_button(button, 1);
    m2k_frame(ui.now + 20);
    m2k_button(button, 0);
}

/* Check message order and the actual pitches, including retriggers. */
static int notes(int *pitch, int capacity)
{
    uint8_t m[3];
    int held = -1, count = 0;
    while (m2k_midi_out(m, m2k_samples())) {
        CHECK(m[1] < 128 && m[2] < 128);
        if (m[0] == 0x90) {
            CHECK(held == -1 && m[2] && count < capacity);
            pitch[count++] = held = m[1];
        } else {
            CHECK(m[0] == 0x80 && m[1] == held);
            held = -1;
        }
    }
    CHECK(held == -1);
    return count;
}

static void clock_test(void)
{
    fresh();
    m2k_setting(S_SYNI, 48);
    m2k_midi(0xfa, 0, 0);
    for (int i = 0; i < 24; i++) { m2k_midi(0xf8, 0, 0); render(57); }
    CHECK(mx.ext && sq.step == 4);
    m2k_setting(S_SYNI, 0);
    CHECK(!mx.ext && !mx.arm && sq.playing && sq.step == 4 && seq_bpm() == 120);
    render(M2K_SR / M2K_SUB);
    CHECK(sq.step == 12);

    /* A pulse already armed the swung step. Preserve that deadline
     * once, even though no more pulses will arrive. */
    fresh()->glob[G_SWNG] = 127;
    m2k_setting(S_SYNI, 48);
    m2k_midi(0xfa, 0, 0);
    for (int i = 0; i < 6; i++) { m2k_midi(0xf8, 0, 0); render(57); }
    m2k_midi(0xf8, 0, 0);
    render(5);
    CHECK(sq.step == 1 && mx.arm && mx.arm_ctr > 0);
    int left = (mx.arm_ctr - 1) / (M2K_SUB << 8);
    m2k_setting(S_SYNI, 0);
    render(left);
    CHECK(sq.step == 1 && !mx.arm);
    render(1);
    CHECK(sq.step == 2);

    /* Each odd loop has an unpaired final sixteenth, including at 1/2x.
     * Each loop boundary must be within one 16-sample control block. */
    for (int len = 1; len <= 7; len++) {
        m2k_pattern_t *p = fresh();
        p->glob[G_LEN] = (uint8_t)len;
        p->glob[G_SWNG] = 127;
        p->glob[G_SPD1 + 1] = enc(2, 7);
        p->step[0][0].flags = p->step[1][0].flags = ST_TRIG;
        tap(B_PLAY);
        unsigned hits[2] = {0, 0};
        for (int i = 0; i < 5000 * len && hits[1] < 4; i++) {
            uint8_t prev[2] = {mon.trig[0], mon.trig[1]};
            render(1);
            for (int t = 0; t < 2; t++) if (prev[t] != mon.trig[t]) {
                int due = (int)hits[t]++ * len * (t + 1) * 11025;
                CHECK(abs(2 * (int)m2k_samples() - due) <= 2 * M2K_SUB);
            }
        }
        CHECK(hits[0] >= 7 && hits[1] == 4);
        if (len >= 2) CHECK(step_len(0) == 3 * (int32_t)sps_q8 / 2);
    }
}

static void position_test(void)
{
    const int positions[] = {0, 5, 6, 15, 16, 21, 32, 127, 128, 16383};
    for (unsigned j = 0; j < sizeof positions / sizeof *positions; j++) {
        m2k_pattern_t *p = fresh();
        int pos = positions[j];
        p->glob[G_TLEN1 + 1] = 5;
        p->glob[G_TLEN1 + 2] = 3;
        p->glob[G_SPD1 + 2] = enc(2, 7);
        p->step[0][0] = (m2k_step_t){60, ST_TRIG, C_2_2, 0};
        m2k_setting(S_SYNI, 48);
        sq.loops[0] = sq.loops[1] = sq.loops[2] = 99;
        uint8_t count = mon.trig[0];
        m2k_midi(0xf2, pos & 127, pos >> 7);
        m2k_midi(0xfb, 0, 0);
        m2k_midi(0xf8, 0, 0);
        render(2);
        CHECK(sq.step == pos % 16 + 1 && sq.loops[0] == pos / 16);
        CHECK(sq.loops[1] == pos / 5 && sq.loops[2] == pos / 6);
        CHECK((mon.trig[0] != count) == (pos % 32 == 16));
    }
}

static void live_test(void)
{
    for (int t = 0; t < M2K_TRACKS; t++) {
        m2k_pattern_t *p = fresh();
        tap(B_REC); tap(B_PLAY);
        CHECK(sq.ready);
        m2k_midi(0x90 | t, 58, 112);
        render(8);
        CHECK(!sq.ready && sq.playing && trk[t].gate);
        CHECK(p->step[t][0].note == 58 && p->step[t][0].flags == (ST_TRIG | ST_ACC));
        m2k_midi(0x90 | t, 58, 0);
        CHECK(!trk[t].gate);
        p = fresh();
        p->step[t][0] = (m2k_step_t){60, ST_TRIG, 0, 0};
        tap(B_PLAY);
        render(8);
        CHECK(trk[t].gate && trk[t].gate_left > 0);
        m2k_midi(0x80 | t, 59, 0);
        m2k_midi(0x80 | t, 60, 0);
        CHECK(trk[t].gate && trk[t].gate_left > 0);
    }

    fresh();
    m2k_midi_from(M2K_TRS, 0x90, 50, 100);
    m2k_midi(0x80, 50, 0);
    CHECK(trk[0].gate);
    m2k_midi(0x91, 60, 100);
    m2k_midi_from(M2K_TRS, 0x91, 60, 100);
    live_on_t(2, 72, 100);
    m2k_setting(S_NTIN, enc(1, 4));
    m2k_midi_from(M2K_TRS, 0x80, 50, 0);
    CHECK(!trk[0].gate && !sq.nheld[0] && trk[1].gate && trk[2].gate);
    m2k_setting(S_MCH, 8);
    CHECK(!trk[1].gate && trk[2].gate);
    live_off_t(2, 72);
    CHECK(!trk[2].gate);

    /* Unmapped channels play the track in view. Its fixed channel can
     * hold the same pitch across a selection change, on the same port. */
    fresh();
    m2k_midi(0x9f, 60, 100);
    m2k_midi(0xbf, 64, 127);
    m2k_track(1);
    CHECK(!sq.nkeys[0] && !trk[0].gate && !sq.arp_hold[0]);
    m2k_midi(0x91, 60, 100);
    m2k_midi(0x8f, 60, 0);
    CHECK(trk[1].gate);
    m2k_midi(0x9f, 60, 100);
    m2k_track(0);
    CHECK(trk[1].gate);
    m2k_midi(0x81, 60, 0);
    CHECK(!trk[1].gate);
    m2k_midi_from(M2K_TRS, 0x9f, 50, 100);
    m2k_midi_from(M2K_TRS, 0xbf, 64, 127);
    m2k_setting(S_NTIN, enc(1, 4));
    CHECK(!sq.arp_hold[0] && !trk[0].gate);

    fresh();
    m2k_midi(0x90, 48, 100);
    CHECK(render(128) > 0);
    m2k_midi(0xb0, 123, 0);
    CHECK(!trk[0].gate && !sq.nkeys[0] && !sq.nheld[0] && render(16) > 0);
    m2k_midi(0x90, 60, 100);
    CHECK(render(128) > 0);
    m2k_midi(0xb0, 120, 0);
    render(32);  /* the bus has a bounded pipeline */
    CHECK(!trk[0].gate && !trk[0].sounding && render(128) == 0);
    m2k_pattern_t *p = fresh();
    p->glob[G_POLY1] = 2;
    m2k_midi(0x90, 48, 100);
    m2k_midi(0x90, 52, 100);
    m2k_midi(0x92, 40, 100);
    m2k_midi(0xb0, 64, 127);
    m2k_midi(0x80, 48, 0);
    m2k_midi(0xb0, 123, 0);
    CHECK(!trk[0].gate && !trk[1].gate && trk[2].gate && !sq.arp_hold[0]);
}

static void repeats_test(void)
{
    int pitch[8];
    for (int on = 0; on <= 1; on++) for (int skip = 0; skip <= 1; skip++) {
        m2k_pattern_t *p = fresh();
        p->step[0][0] = (m2k_step_t){60, ST_TRIG | (skip ? ST_NOAMP : 0), 0, 4};
        m2k_setting(S_NOTO, 127 * on);
        tap(B_PLAY);
        uint8_t start = mon.trig[0];
        render(5500 / M2K_SUB);
        CHECK((uint8_t)(mon.trig[0] - start) == 4);
        int n = notes(pitch, 8);
        CHECK(n == (on && !skip ? 4 : 0));
        for (int i = 0; i < n; i++) CHECK(pitch[i] == 60);
    }

    m2k_pattern_t *p = fresh();
    p->step[0][0] = (m2k_step_t){60, ST_TRIG, 0, 4};
    m2k_setting(S_NOTO, 127);
    tap(B_PLAY);
    render(2);
    CHECK(mx.on[0] == 60);
    m2k_setting(S_NOTO, 0);
    render(5500 / M2K_SUB);
    CHECK(notes(pitch, 8) == 1 && pitch[0] == 60);

    p = fresh();
    p->kit[0][P_AMOD] = enc(1, 6);
    p->kit[0][P_ARNG] = enc(1, 4);
    p->kit[0][P_ASPD] = enc(1, 4);
    m2k_setting(S_NOTO, 127);
    tap(B_REC); tap(B_PLAY);
    m2k_midi(0x90, 120, 100);
    render(12000 / M2K_SUB);
    m2k_midi(0x80, 120, 0);
    render(128);
    CHECK(notes(pitch, 8) == 3 && pitch[0] == 120 && pitch[1] == 127 && pitch[2] == 120);
    m2k_pattern_t copy;
    uint8_t data[BLOB_MAX];
    int len = pat_pack(p, data);
    CHECK(pat_unpack(&copy, data, len));
    for (int i = 0; i < 3; i++)
        CHECK((copy.step[0][i].flags & ST_TRIG) && p->step[0][i].note == pitch[i] && copy.step[0][i].note == pitch[i]);
}

static void locks_test(void)
{
    m2k_pattern_t *p = fresh();
    for (int i = 0; i < M2K_LOCKS; i++) {
        int t = i / 64, s = i % 64;
        p->step[t][s].flags = ST_TRIG;
        CHECK(lock_set(t, s, P_VOL, s + 32));
    }
    ui.page = PG_AMP; ui.sub = 1; ui.grid = 1;
    ui.nheld = 1; ui.held[0] = 0;
    int pan = trk[0].eff[P_PAN];
    m2k_encoder(E_K3, 5);
    CHECK(!strcmp(ui.toast, "LOCKS FULL") && ui.held_edit);
    CHECK(trk[0].eff[P_PAN] == pan && lock_find(0, 0, P_PAN) < 0);
    m2k_encoder(E_K2, 1);
    CHECK(p->lock[lock_find(0, 0, P_VOL)].val != 32); /* an existing lock still edits */
    lock_clear_step(0, 2);
    ui.held[1] = 1; ui.nheld = 2;
    m2k_encoder(E_K3, 1);
    CHECK(trk[0].eff[P_PAN] == pan && lock_find(0, 0, P_PAN) < 0 && lock_find(0, 1, P_PAN) < 0);
    ui.nheld = 1;
    m2k_encoder(E_K3, 1);
    CHECK(lock_find(0, 0, P_PAN) >= 0);
    ui.nheld = 0; ui.grid = 0;
    sq.playing = sq.rec = 1; sq.step = 2;
    apply_locks(0, 1);
    ui.toast[0] = 0;
    m2k_encoder(E_K3, 1);
    CHECK(!strcmp(ui.toast, "LOCKS FULL") && trk[0].eff[P_PAN] == pan && lock_find(0, 1, P_PAN) < 0);
}

int main(void)
{
    clock_test();
    position_test();
    live_test();
    repeats_test();
    locks_test();
    printf("transport, MIDI and lock tests passed (%d tracks)\n", M2K_TRACKS);
    return 0;
}
