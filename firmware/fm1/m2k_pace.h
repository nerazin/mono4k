/* SPDX-License-Identifier: GPL-3.0-only */
/* MONO2K on the FM-1: the glue's pacing of the sound and the screen (m2k_fm1.c), apart from the platform so that the
 * host's guard bench (host/m2k_guard_bench.c) runs this very code against load traces. The includer defines
 * BLK_TICKS (a render's real time in ticks) and PACE_TICKS_MS (ticks a millisecond), and has the core's
 * m2k_guard and m2k_guard_gap (m2k.h) */
#ifndef M2K_PACE_H
#define M2K_PACE_H

/* One audio interrupt takes two blocks. Keep a spare pair in MIN once
 * the two renders leave less than ~2.3 ms for the screen. Above 85%
 * both short modes use six blocks and NORM keeps its original eight.
 * Each reserve lasts until a second of lighter renders has passed.
 * Change only the target. Never skip or repeat audio on a switch. */
#define RING 8u
#define RING_NORMAL 6u
#define RING_BATCH (RING_NORMAL / 2u)
#define RESERVE_BLOCKS 345u   /* 44100 / 128, rounded up */
static uint32_t reserve_time, min_reserve;
static uint32_t buffer_mode;  /* main loop only. Zero at boot and during flash writes. */
static inline uint32_t render_limit(void)
{
    if (buffer_mode == BUF_NORM) return reserve_time ? RING : RING_NORMAL;
    if (reserve_time) return RING_NORMAL;
    return buffer_mode == BUF_MIN && !min_reserve ? 2u : 4u;
}

/* Map the poll time to the next writable frame. Reference the midpoint
 * of the two-block DMA interval at the selected base depth. Include any
 * temporary reserve already in the ring so a busy render doesn't move
 * the beat. Both timestamps use TIMER4 >> 10, modulo 65536. */
static inline int pulse_phase(uint16_t stamp, uint16_t irq, uint32_t depth, uint32_t mode)
{
    int ticks = (int16_t)(stamp - irq);
    if (ticks < -1024 || ticks > 1024 || depth > RING) return 0;
    int frames = (ticks * 1176 + (ticks < 0 ? -312 : 312)) / 625;  /* 44100 / (24 MHz / 1024) */
    return frames + ((int)RING_NORMAL - 2 * (int)mode - (int)depth - 1) * (int)BLK;
}

static uint32_t ravg;                   /* the render's time, followed over ~8 renders */
static uint32_t busy_ticks, busy_t0;    /* the first core's busy time (renders, frames, strips) over each quarter second */
static uint32_t frame_gap = 33u;        /* ms between frames: 33 (30 a second) to 100, as the first core has room */

/* before a render: the CPU guard (m2k_guard, 1.11), on the render's load, the blocks ahead and the shorts so far; it
 * may fade a track first, or have the screen give way */
static void pace_guard(uint32_t ahead, uint32_t shorts)
{
    m2k_guard((int)(ravg / (BLK_TICKS / 100u)), (int)ahead, (int)render_limit(), (int)shorts);
}

/* after it: its time */
static void pace_rendered(uint32_t dt)
{
    /* A run of long renders can empty six blocks before the normal
     * average catches up. React faster above 110% and 150%, then use
     * the same eight-render decay as the guard's saving estimate. */
    if (dt > BLK_TICKS * 3u / 2u && dt > ravg)
        ravg += (dt - ravg) >> 1;
    else if (dt > BLK_TICKS * 110u / 100u && dt > ravg)
        ravg += (dt - ravg) >> 2;
    else
        ravg = ravg - (ravg >> 3) + (dt >> 3);
    if (dt > BLK_TICKS * 85u / 100u) reserve_time = RESERVE_BLOCKS;
    else if (reserve_time) reserve_time--;
    if (dt > BLK_TICKS * 60u / 100u) min_reserve = RESERVE_BLOCKS;
    else if (min_reserve) min_reserve--;
    busy_ticks += dt;
}

/* the first core's share (the sound, the frames, the strips) every quarter second: over 85 % the frames come further
 * apart, under 70 % closer */
static void pace_busy(uint32_t now)
{
    uint32_t span = now - busy_t0;
    if (span < 250u * PACE_TICKS_MS) return;
    uint32_t pct = busy_ticks / (span / 100u);
    if (pct > 85u) frame_gap = frame_gap + 8u > 100u ? 100u : frame_gap + 8u;
    else if (pct < 70u) frame_gap = frame_gap < 37u ? 33u : frame_gap - 4u;
    busy_ticks = 0;
    busy_t0 += span;
}

/* may a frame be drawn, SINCE ms after the last with AHEAD blocks in the ring. The sound first: while the ring is under
 * half full a frame waits (it is drawn whole, nothing rendered meanwhile), 150 ms at most; while the guard has the
 * screen give way (m2k_guard_gap), its gap at least, and twice that at most */
static int pace_frame_due(uint32_t since, uint32_t ahead)
{
    const uint32_t g = (uint32_t)m2k_guard_gap(), gap = frame_gap > g ? frame_gap : g;
    return since >= gap && (ahead >= render_limit() / 2u || since >= (g ? 2u * g : 150u));
}
#endif
