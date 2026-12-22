/* SPDX-License-Identifier: GPL-3.0-only */
/* Out-of-line 56-bit filter updates, pi32v2. Each signed long MAC group consumes
 * its result before any load. Keep the two instructions before it free of loads.
 * The C reference and final state limits are in m2k_filter.c. */
    .section .text.m4k_pairs,"ax",@progbits
    .macro PAIR_BEGIN name
    .globl \name
    .type \name, @function
\name:
    [--sp] = {rets,r15-r4}
    sp += -4
    [sp+0] = r0
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r15 = 32
    .endm
    .macro WORDS
    r12 = 0x7fffff
    r13 = ~r12
    r9_r8 = r5_r4
    r9_r8 >>= 24
    r10 = smax(r8,r13)
    r10 = smin(r10,r12)
    r9_r8 = r7_r6
    r9_r8 >>= 24
    r11 = smax(r8,r13)
    r11 = smin(r11,r12)
    .endm
    .macro PAIR_END name, size
    if ((r15 & 1) == 0) goto 8f
    r1 += \size
8:
    r15 += -1
    if (r15 != 0) goto 1b
    r0 = [sp+0]
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r6
    [r0+12] = r7
    sp += 4
    {pc,r15-r4} = [sp++]
    .size \name, .-\name
    .endm
    .macro ADD_A
    r9_r8 = r10 * r12 (s)
    r9_r8 += r11 * r13 (s)
    r9_r8 <<= 1
    r4 += r8
    r5 = r5 + r9 + c
    .endm

/* lp state, coefficients, upsampled EQ, low-pass output */
    PAIR_BEGIN m4k_lp
1:
    WORDS
    [r3+0] = r10
    r3 += 4
    r12 = [r1+0]
    r13 = [r1+4]
    r14 = [r1+8]
    r0 = [r2+0]
    r2 += 4
    r14 <<= 4
    r9_r8 = r0 * r14 (s)
    r9_r8 += r11 * r12 (s)
    r9_r8 -= r10 * r13 (s)
    r9_r8 <<= 1
    r6 >>= 4
    r6 <<= 4
    r6 += r8
    r7 = r7 + r9 + c
    r7 <<= 8
    r7 >>>= 8
    ADD_A
    PAIR_END m4k_lp,12

/* hp state, coefficients, low-pass with two samples of history, clip */
    PAIR_BEGIN m4k_hp
1:
    WORDS
    r0 = [r2+0]
    r0 <<= 4
    r9_r8 = r5_r4
    r9_r8 >>= 17
    r0 += r8
    r0 = smax(r0,r13)
    r0 = smin(r0,r12)
    r9_r8 = r0 * r3 (s)
    r9_r8 >>= 15
    r8 = smax(r8,r13)
    r8 = smin(r8,r12)
    r8 += r8
    r8 = -r8
    r8 = smax(r8,r13)
    r8 = smin(r8,r12)
    [r2+0] = r8
    r0 = [r2+8]
    r12 = [r1+0]
    r13 = [r1+4]
    r14 = [r1+8]
    r2 += 4
    r14 = -r14
    r9_r8 = r0 * r14 (s)
    r9_r8 += r11 * r12 (s)
    r9_r8 -= r10 * r13 (s)
    r9_r8 <<= 1
    r6 += r8
    r7 = r7 + r9 + c
    r0 = r5 + 0x8000
    if (r0 < 65536) goto 2f
    r4 = r5 >>> 31
    r5 = 0x7fff
    r5 ^= r4
    r4 = ~r4
2:
    ADD_A
    PAIR_END m4k_hp,12

/* smoother state, f followed by g, high-pass results, output before decimation */
    PAIR_BEGIN m4k_smooth
1:
    WORDS
    r12 = [r1+0]
    r13 = [r1+64]
    r0 = [r2+0]
    r2 += 4
    [r3+0] = r11
    r3 += 4
    r14 = r10 - r11
    r9_r8 = r12 * r14 (s)
    r9_r8 <<= 1
    r6 += r8
    r7 = r7 + r9 + c
    r9_r8 = r0 * r13 (s)
    r9_r8 -= r10 * r12 (s)
    r9_r8 <<= 1
    r4 += r8
    r5 = r5 + r9 + c
    PAIR_END m4k_smooth,4

/* DC pole, t followed by c, previous input, in-place samples */
    .globl m4k_dc
    .type m4k_dc, @function
m4k_dc:
    [--sp] = {rets,r15-r4}
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r2+0]
    r12 = 0x7fffff
    r13 = ~r12
    r15 = 16
    r9_r8 = r5_r4
    r9_r8 >>= 24
    r7 = smax(r8,r13)
    r7 = smin(r7,r12)
1:
    r14 = [r3+0]
    r10 = [r1+64]
    r11 = [r1+0]
    r1 += 4
    r6 = r14 - r6
    r9_r8 = r6 * r10 (s)
    r9_r8 -= r7 * r11 (s)
    r9_r8 <<= 1
    r4 += r8
    r5 = r5 + r9 + c
    r9_r8 = r5_r4
    r9_r8 >>= 24
    r7 = smax(r8,r13)
    r7 = smin(r7,r12)
    [r3+0] = r7
    r3 += 4
    r6 = r14
    r15 += -1
    if (r15 != 0) goto 1b
    [r0+0] = r4
    [r0+4] = r5
    [r2+0] = r6
    {pc,r15-r4} = [sp++]
    .size m4k_dc, .-m4k_dc

/* Symmetric half-band interpolation and decimation. Input includes its history. */
    .globl m4k_up
    .type m4k_up, @function
m4k_up:
    [--sp] = {rets,r12-r4}
    r2 = -0xad743
    r3 = 0x4a4df0
    r4 = 0x7fffff
    r5 = ~r4
    r12 = 16
1:
    r6 = [r0+0]
    r7 = [r0+4]
    r10 = [r0+8]
    r11 = [r0+12]
    [r1+0] = r7
    r0 += 4
    r6 += r11
    r7 += r10
    r9_r8 = r2 * r6 (s)
    r9_r8 += r3 * r7 (s)
    r9_r8 >>= 23
    r8 = smax(r8,r5)
    r8 = smin(r8,r4)
    [r1+4] = r8
    r1 += 8
    r12 += -1
    if (r12 != 0) goto 1b
    {pc,r12-r4} = [sp++]
    .size m4k_up, .-m4k_up
    .globl m4k_down
    .type m4k_down, @function
m4k_down:
    [--sp] = {rets,r15-r4}
    r2 = -0x08ad89
    r3 = 0x0eeb88
    r4 = 0x39c201
    r5 = 0x7fffff
    r6 = ~r5
    r7 = 16
1:
    r10 = [r0+0]
    r11 = [r0+4]
    r12 = [r0+8]
    r13 = [r0+12]
    r14 = [r0+16]
    r15 = [r0+20]
    r0 += 8
    r10 += r15
    r11 += r14
    r12 += r13
    r9_r8 = r10 * r2 (s)
    r9_r8 += r11 * r3 (s)
    r9_r8 += r12 * r4 (s)
    r9_r8 >>= 23
    r8 = smax(r8,r6)
    r8 = smin(r8,r5)
    [r1+0] = r8
    r1 += 4
    r7 += -1
    if (r7 != 0) goto 1b
    {pc,r15-r4} = [sp++]
    .size m4k_down, .-m4k_down

/* Equalizer. Two preceding inputs and all-pass outputs, four coefficients,
 * input block and equalized output. */
    .globl m4k_eq
    .type m4k_eq, @function
m4k_eq:
    [--sp] = {rets,r15-r4}
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r12 = 0x7fffff
    r13 = ~r12
    r15 = 16
1:
    r14 = [r2+0]
    r10 = [r1+0]
    r11 = [r1+4]
    r2 += 4
    r10 += r10
    r8 = r5 - r7
    r6 = r14 - r6
    r9_r8 = r8 * r10 (s)
    r9_r8 += r6 * r11 (s)
    r9_r8 >>= 23
    r8 += r4
    r8 = smax(r8,r13)
    r8 = smin(r8,r12)
    r10 = [r1+8]
    r11 = [r1+12]
    r4 = r5
    r5 = r14
    r6 = r7
    r7 = r8
    r9_r8 = r14 * r10 (s)
    r9_r8 += r7 * r11 (s)
    r9_r8 >>= 21
    r8 = smax(r8,r13)
    r8 = smin(r8,r12)
    [r3+0] = r8
    r3 += 4
    r15 += -1
    if (r15 != 0) goto 1b
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r6
    [r0+12] = r7
    {pc,r15-r4} = [sp++]
    .size m4k_eq, .-m4k_eq

/* Three FX-CHORS taps. r0 holds the high halfword plane, r1 points to the
 * 24.24 delay, r2 is the span and r3 points to three phases. Only bits
 * 0..34 of the interpolated position address the 2048-word ring. */
    .globl m4k_taps
    .type m4k_taps, @function
m4k_taps:
    [--sp] = {rets,r15-r4}
    r4 = [r1+0]
    r5 = [r1+4]
    r1 = r0 + 4096
    r6 = 0
    r7 = 3
    r15 = 2047
1:
    r10 = [r3+0]
    r3 += 4
    r7 += -1
    r9_r8 = r10 * r2 (s)
    r9_r8 >>>= 7
    r8 += r4
    r9 = r9 + r5 + c
    r10 = r8 & 0xFFFFFF
    r9_r8 >>= 24
    r11 = r8 & r15
    r8 += 1
    r12 = r8 & r15
    r13 = h[r0+r11<<1] (s)
    r14 = h[r0+r12<<1] (s)
    r11 = b[r1+r11] (u)
    r12 = b[r1+r12] (u)
    r13 <<= 8
    r14 <<= 8
    r13 += r11
    r14 += r12
    r14 -= r13
    r6 += r13
    r9_r8 = r14 * r10 (s)
    r9_r8 >>= 24
    r6 += r8
    if (r7 != 0) goto 1b
    r0 = r6
    {pc,r15-r4} = [sp++]
    .size m4k_taps, .-m4k_taps

/* SID decimator. Keep this small loop in XIP. r2..r6 hold the five poles,
 * r7 the current sample. Signed Q23, convergent rounding: retain the guard
 * bit, clear it at an exact half when the integer part is even. */
    .section .text.m4k_sid,"ax",@progbits
    .macro SID_ROUND dst
    r10 = r8 << 10
    r9_r8 >>= 22
    r11 = r8 & 1
    r8 >>>= 1
    if (r10 != 0) goto 9f
    r11 = r11 & r8
9:
    r8 += r11
    r8 = smax(r8,r13)
    \dst = smin(r8,r14)
    .endm
/* Absolute product with Y two samples behind. Keep phase left-aligned
 * for 24-bit wrap. Delay the first increment for the two repeated words. */
    .globl m4k_sid_ring
    .type m4k_sid_ring, @function
m4k_sid_ring:
    [--sp] = {rets,r14-r4}
    r1 <<= 8
    r2 <<= 8
    r3 = 192
    r4 = 0
    r5 = 189
    r14 = 0x7fffff
    r13 = ~r14
1:
    r6 = [r0+0]
    r7 = r1 >>> 8
    r3 += -1
    r9_r8 = r6 * r7 (s)
    SID_ROUND r8
    r8 = abs(r8)
    r8 = smin(r8,r14)
    [r0+0] = r8
    r0 += 4
    if (r3 != r5) goto 2f
    r4 = r2
2:
    r1 += r4
    if (r3 != 0) goto 1b
    {pc,r14-r4} = [sp++]
    .size m4k_sid_ring, .-m4k_sid_ring

    .globl m4k_sid
    .type m4k_sid, @function
m4k_sid:
    [--sp] = {rets,r15-r4}
    sp += -8
    [sp+0] = r0
    r3 = r1 + 768
    [sp+4] = r3
    r7 = r0
    r0 = r1
    r1 = r2
    r2 = [r7+0]
    r3 = [r7+4]
    r4 = [r7+8]
    r5 = [r7+12]
    r6 = [r7+16]
    r12 = 0x6186
    r14 = 0x7fffff
    r13 = ~r14
1:
    r15 = 12
2:
    if (r15 != 1) goto 3f
    r10 = -0x1fe15
    r11 = 0x1d9bc
    r9_r8 = r2 * r10 (s)
    r9_r8 += r3 * r11 (s)
    r10 = 0x650d5
    r11 = 0x4866c
    r7 = r4 - r5
    r9_r8 += r7 * r10 (s)
    r9_r8 += r6 * r11 (s)
    r9_r8 >>= 17
    r8 = smax(r8,r13)
    r8 = smin(r8,r14)
    [r1+0] = r8
    r1 += 4
3:
    r7 = [r0+0]
    r0 += 4
    r10 = -0x7de784
    r11 = 0xfa1990
    r9_r8 = r2 * r10 (s)
    r9_r8 += r3 * r11 (s)
    r9_r8 += r7 * r12 (s)
    r2 = r3
    SID_ROUND r3
    r10 = -0x79ab8a
    r11 = 0xf7feb8
    r9_r8 = r4 * r10 (s)
    r9_r8 += r5 * r11 (s)
    r9_r8 += r7 * r12 (s)
    r4 = r5
    SID_ROUND r5
    r10 = 0x7ba342
    r9_r8 = r6 * r10 (s)
    r9_r8 += r7 * r12 (s)
    SID_ROUND r6
    r15 += -1
    if (r15 != 0) goto 2b
    r7 = [sp+4]
    if (r0 != r7) goto 1b
    r7 = [sp+0]
    [r7+0] = r2
    [r7+4] = r3
    [r7+8] = r4
    [r7+12] = r5
    [r7+16] = r6
    sp += 8
    {pc,r15-r4} = [sp++]
    .size m4k_sid, .-m4k_sid

/* Stereo delay, one channel. ctl = HP, last tap, LP, AA, ca, cl, -c,
 * g, send, feedback. Replace taps by wet output. The poles read their
 * previous saturated words and accumulate in Q23 until the block ends. */
    .section .text.m4k_delay,"ax",@progbits
    .macro DL_SAT pair,dst
    r9_r8 = \pair
    r9_r8 >>= 23
    r8 = smax(r8,r13)
    \dst = smin(r8,r14)
    .endm
    .globl m4k_delay
    .type m4k_delay, @function
m4k_delay:
    [--sp] = {rets,r15-r4}
    sp += -4
    r4 = [r0+0]
    r15 = [r0+4]
    r6 = [r0+8]
    r5 = r4 >>> 31
    r7 = r6 >>> 31
    r5_r4 <<= 23
    r7_r6 <<= 23
    r14 = 0x7fffff
    r13 = ~r14
    r8 = r1 + 64
    [sp+0] = r8
    DL_SAT r5_r4,r12
1:
    r10 = [r0+28]
    r11 = [r1+0]
    r8 = r11 - r15
    r15 = r11
    r5_r4 += r8 * r10 (s)
    DL_SAT r7_r6,r8
    r10 = [r0+24]
    r11 = [r0+20]
    [r1+0] = r8
    r1 += 4
    r8 = r12 - r8
    r7_r6 += r8 * r11 (s)
    r5_r4 += r12 * r10 (s)
    DL_SAT r5_r4,r12
    r11 = [sp+0]
    if (r1 != r11) goto 1b
    [r0+0] = r12
    [r0+4] = r15
    DL_SAT r7_r6,r8
    [r0+8] = r8
    r1 += -64
    r4 = [r0+12]
    r6 = [r0+16]
    r7 = [r0+32]
    r15 = [r0+36]
    r5 = r4 >>> 31
    r5_r4 <<= 23
    r11 = [sp+0]
    DL_SAT r5_r4,r12
2:
    r10 = [r2+0]
    r8 = [r1+0]
    r2 += 4
    r1 += 4
    r10 -= r12
    r5_r4 += r10 * r6 (s)
    r9_r8 = r8 * r15 (s)
    r9_r8 += r12 * r7 (s)
    r9_r8 >>= 23
    r8 = smax(r8,r13)
    r8 = smin(r8,r14)
    [r3+0] = r8
    r3 += 4
    DL_SAT r5_r4,r12
    if (r1 != r11) goto 2b
    [r0+12] = r12
    sp += 4
    {pc,r15-r4} = [sp++]
    .size m4k_delay, .-m4k_delay
