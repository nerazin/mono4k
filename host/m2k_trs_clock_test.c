/* SPDX-License-Identifier: GPL-3.0-only */
/* Clock measured on the FM-1. The UART is polled every 500 us. The main
 * loop often sees the audio cursor advance by two 128-frame fills at once. */
#include <stdio.h>
#include <stdlib.h>
#define M2K_FW 1
#define M2K_PATTERNS 64
#define M2K_PAT_SLOTS 2
#define M2K_PROJECTS 1
#define M2K_IMG_DATA 47104
#define POOL
#include "m2k_core.c"
#define BLK 128u
#define BLK_TICKS (BLK * 10000u / 441u * 24u)
#define PACE_TICKS_MS 24000u
#include "../firmware/fm1/m2k_pace.h"

int m2k_fw_store_get(uint32_t off, uint8_t *p, uint32_t n) { return -1; }
int m2k_fw_store_put(uint32_t off, const uint8_t *p, uint32_t n) { return -1; }

#define CHECK(test) do { if (!(test)) { fprintf(stderr,"FAIL line %d: %s\n", __LINE__, #test); exit(1); } } while (0)
#define MIDI_TRS 1u
#define MQ 256u
#define RING_PUBLISH() ((void)0)
static uint32_t midi_in_q[MQ], mi_w, mi_r, ticks;
static uint32_t fm1_ticks(void) { return ticks; }
#include "../firmware/fm1/src/midi_uart.c"

static void realtime(unsigned status)
{
    uint8_t out[3];
    um_byte(status);
    CHECK(mi_w - mi_r == 1);
    uint32_t pkt = midi_in_q[mi_r++ % MQ];
    CHECK((pkt & 255) == 0x1f && ((pkt >> 8) & 255) == status);
    m2k_midi_from(M2K_TRS, (pkt >> 8) & 255, (pkt >> 16) & 255, pkt >> 24);
    CHECK(m2k_midi_out(out, mx.now + M2K_SUB) == 1);
    CHECK(out[0] == status && !out[1] && !out[2]);  /* THRU never leaks a timestamp */
    CHECK(!m2k_midi_out(out, mx.now + M2K_SUB));
}

/* Dispatch on the same 256-frame boundaries as the FM-1. Compare step
 * starts in the render stream with the ideal grid, including the nominal
 * midpoint of the DMA interval. No audio output or DAC delay in this test. */
static void offset_test(int src, int bpm, int ms, int swing, unsigned mode, unsigned extra)
{
    m2k_init(42);
    m2k_pattern(24);
    m2k_setting(S_SYNI, src == M2K_TRS ? 80 : 48);
    m2k_setting(S_OFS, OFS_RANGE + ms);
    m2k_setting(S_THRU, 0);
    m2k_setting(S_SYNO, 0);
    PAT(cur_pat)->glob[G_LEN] = 16;
    PAT(cur_pat)->glob[G_SWNG] = swing ? 127 : 0;
    unsigned base = 6 - 2 * mode, depth = base + extra;
    int step = 0;
    const unsigned start = 72;
    for (unsigned i = 0; i <= start + 6 * 34; i++) {
        uint64_t ticks = 2400000u + (uint64_t)i * 60000000u / bpm;
        uint64_t poll = (ticks + 11999) / 12000 * 12000;
        unsigned irq = (unsigned)(poll * M2K_SR / 24000000u) & ~255u;
        while (mx.now < irq + depth * BLK) {
            unsigned frame = mx.now;
            seq_block();
            if (sq.n1x == (unsigned)step) continue;
            CHECK(sq.n1x == (unsigned)step + 1);
            if (step >= 2 && step < 32) {
                unsigned index = start + step * 6 + (swing && (step & 1) ? 3 : 0);
                int want = 4410 + (int)((uint64_t)index * 110250 / bpm) + (int)(base - 1) * 128 + ms * 441 / 10;
                CHECK(abs((int)frame - want) < (src == M2K_USB ? 110 : 50));
            }
            step++;
        }
        if (i == start) m2k_midi_from(src, 0xfa, 0, 0);
        uint16_t stamp = (uint16_t)(poll >> 10);
        uint16_t dma = (uint16_t)((uint64_t)irq * 625 / 1176);
        m2k_clock_in(src, stamp, pulse_phase(stamp, dma, depth, mode));
    }
    CHECK(step >= 33 && step <= 35 && mx.pulses == 205);
    m2k_midi_from(src, 0xfc, 0, 0);
    CHECK(!mx.ext && !mx.arm && !mx.preview);
}

static void offset_transport(void)
{
    m2k_init(42);
    m2k_pattern(24);
    m2k_setting(S_SYNI, 80);
    m2k_setting(S_SYNO, 100);
    m2k_setting(S_THRU, 100);
    m2k_setting(S_NOTO, 0);
    m2k_setting(S_OFS, OFS_RANGE - 15);
    realtime(0xfa);
    /* A turn through zero or a tempo change must not re-fire the
     * previewed step. Keep SYNC OUT at exactly one byte per real pulse. */
    uint32_t t = 0;
    for (unsigned i = 0; i < 960; i++) {
        if (i % 5 == 0) m2k_setting(S_OFS, (int)((i * 13) % 81));
        while (mx.now < (uint64_t)t * M2K_SR / 24000000) seq_block();
        ticks = t;
        realtime(0xf8);
        CHECK(mx.pulses == i + 1);
        CHECK(sq.n1x + mx.arm == i / 6 + 1 + (mx.preview != PREVIEW_NONE));
        t += i < 300 ? 400000 : i < 600 ? 500000 : 375000;
    }
    m2k_setting(S_OFS, OFS_RANGE);
    ticks = t;
    realtime(0xf8);
    for (int i = 0; i < 2000; i++) seq_block();
    CHECK(sq.n1x == 161);
    realtime(0xfc);
    m2k_setting(S_THRU, 0);  /* the Song Position packet is separate from the clock checks */
    m2k_setting(S_OFS, OFS_RANGE + 40);
    m2k_midi_from(M2K_TRS, 0xf2, 7, 0);
    realtime(0xfb);
    realtime(0xf8);
    CHECK(mx.arm && sq.n1x == 7);
    realtime(0xfc);
    for (int i = 0; i < 200; i++) seq_block();
    CHECK(!mx.ext && !mx.arm && !mx.preview && sq.n1x == 7);
}

int main(void)
{
    static const unsigned tempos[] = {150,120,128,137,90,60,30,174,200,240,285,150};
    m2k_init(42);
    m2k_setting(S_SYNI, 80);
    m2k_setting(S_NTIN, 112);
    m2k_setting(S_THRU, 100);
    m2k_midi(0xfa, 0, 0);                       /* USB is not the selected clock */
    CHECK(!m2k_playing());
    uint64_t base = 0;
    for (unsigned j = 0; j < sizeof tempos / sizeof *tempos; j++) {
        unsigned bpm = tempos[j];
        for (unsigned i = 1; i <= 700; i++) {
            uint64_t t = base + (uint64_t)i * 60000000u / bpm;
            t = (t + 11999) / 12000 * 12000;    /* 2 kHz poll */
            ticks = (uint32_t)t - 19000000u;    /* TIMER4 wraps during the first run */
            mx.now = (uint32_t)(t * M2K_SR / 24000000u) & ~255u;
            if (i == 80) realtime(0xfa);
            realtime(0xf8);
            seq_tempo();
            if (i >= 100) CHECK(seq_bpm() == bpm);
            if (i == 700) {
                CHECK(mx.pulses == 621);
                realtime(0xfc);
                CHECK(!m2k_playing());
            }
        }
        base += 700ull * 60000000u / bpm;
    }
    /* Preserve running status across real time bytes, even through the short timer wrap. */
    um_byte(0x90); um_byte(54);
    realtime(0xf8);
    um_byte(96); um_byte(55); um_byte(97);
    CHECK(mi_w - mi_r == 2 && !um.drops);
    CHECK(midi_in_q[mi_r++ % MQ] == 0x60369019u);
    CHECK(midi_in_q[mi_r++ % MQ] == 0x61379019u);
    puts("TRS clock, tempo changes, transport, timer wraps, THRU and running status passed");
    for (unsigned mode = 0; mode < BUF_COUNT; mode++) {
        offset_test(M2K_TRS, 150, -15, 0, mode, 0);
        offset_test(M2K_TRS, 150, -15, 1, mode, 2);
        offset_test(M2K_TRS, 120, -40, 0, mode, 0);
        offset_test(M2K_TRS, 300, 40, 1, mode, 0);
        offset_test(M2K_USB, 150, -15, 0, mode, 0);
    }
    offset_transport();
    puts("Signed external clock offsets, swing, buffer reserve, live changes and Stop passed");
    return 0;
}
