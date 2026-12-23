/* SPDX-License-Identifier: GPL-3.0-only */
/* Out-of-line pi32v2 kernels for the three neighbour effects. See
 * m2k_dsp.c and m2k_mm.c for the integer reference and Q formats.
 * Separate load and long multiply even across taken branches. */
    .section .text.m4k_fx,"ax",@progbits

/* Neighbour input. The pre-pan sum can exceed signed 16 bits. The
 * multiply includes RG_IN=256, so a shift of 15, not 23. */
    BEGIN m4k_input
    r4 = [r2+0]
    r5 = [r2+4]
    r6 = [r2+8]
    r7 = 16
    r11 = 0
1:
    r10 = h[r0++] (s)
    if (r1 == 0) goto 2f
    r11 = h[r1++] (s)
2:
    r12 = r10 + r11
    r10 -= r11
    r9_r8 = r12 * r4 (s)
    r8 = r9_r8 >>> 7
    r8 >>>= 8
    [r3+0] = r8
    if (r6 != 0) goto 3f
    r9_r8 = r10 * r5 (s)
    r8 = r9_r8 >>> 7
    r8 >>>= 8
    [r3+64] = r8
3:
    r3 += 4
    if (--r7 != 0) goto 1b
    END m4k_input

/* INP^2 with two extra bits, at most four full scales. RING also
 * needs this input in a second buffer for its allpass sections. */
    BEGIN m4k_drive
    r4 = 16
1:
    r7 = [r0+0]
    r0 += 4
    r4 += -1
    r9_r8 = r7 * r3 (s)
    r8 = r9_r8 >>> 13
    r8 >>>= 8
    [r1++] = r8
    if (r2 == 0) goto 2f
    [r2++] = r8
2:
    if (r4 != 0) goto 1b
    END m4k_drive

/* CHORS input, feedback, packed writes and output. cfg:
 * gain, thru, back, coef, keep, mix, lp, low-byte plane, out.
 * The read taps may alias the output. The three-tap mean and
 * the coefficient are bounded Q23, so the LP word stays in range.
 * Keep it in the high register, with the low bits carried across
 * the block. The two line cursors stay in registers too. */
    .section .text.m4k_ch,"ax",@progbits
    BEGIN m4k_ch_mix
    r5 = [r0+24]
    r6 = [r0+28]
    r7 = [r0+32]
    r4 = 0
    r15 = r1 + 64
1:
    r10 = [r1++]
    r11 = [r2++]
    r14 = [r0+0]
    r12 = r5
    r13 = r11 - r12
    r9_r8 = r10 * r14 (s)
    r8 = r9_r8 >>> 13
    r10 = [r0+12]
    r13 += r13
    r10 <<= 8
    r5_r4 += r13 * r10 (s)
    r13 = r5
    r10 = [r0+4]
    r13 = [r0+8]
    r8 >>>= 8
    r14 = r8
    r9_r8 = r14 * r10 (s)
    r9_r8 += r12 * r13 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    b[r6++] = r8
    r10 = [r0+16]
    r12 = [r0+20]
    r8 >>>= 8
    h[r3++] = r8
    r9_r8 = r14 * r10 (s)
    r9_r8 += r11 * r12 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    [r7++] = r8
    if (r1 != r15) goto 1b
    [r0+24] = r5
    END m4k_ch_mix

/* Right oscillator pair in place. Input is the unrotated (sn,cs)
 * pair for each sample, coefficients are two linear ramps in Q4. */
    BEGIN m4k_rotate
    r4 = [r1+0]
    r5 = [r1+4]
    r6 = [r1+8]
    r7 = [r1+12]
    r3 = 16
1:
    r10 = [r0+0]
    r11 = [r0+64]
    r12 = r4 >>> 4
    r13 = r5 >>> 4
    r9_r8 = r11 * r13 (s)
    r9_r8 += r10 * r12 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    [r0+64] = r8
    r9_r8 = r10 * r13 (s)
    r9_r8 -= r11 * r12 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    [r0++] = r8
    r4 += r6
    r5 += r7
    if (--r3 != 0) goto 1b
    END m4k_rotate

/* One-third of a revolution either way, then all three interpolated
 * delay taps. Only 11 integer and 24 fractional address bits are live.
 * Unroll across taps so the delay and span stay in registers. */
    .macro TAP next
    r9_r8 = r10 * r7 (s)
    r9_r8 >>>= 7
    r8 += r4
    r9 = r9 + r5 + c
    r10 = r8 & 0xffffff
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
    .if \next
    r10 = [sp+\next]
    .endif
    r6 += r8
    .endm
    BEGIN m4k_sweep
    sp += -32
    r4 = [r1+0]
    r5 = [r1+4]
    r7 = [r1+16]
    [sp+0] = r1
    [sp+4] = r7
    r8 = r2 + 64
    [sp+8] = r8
    r1 = r0 + 4096
    r15 = 2047
1:
    r10 = [r2+64]
    r11 = [r2+0]
    r7 = [sp+4]
    r12 = 0x400000
    r12 = -r12
    r13 = 0x6ed9ec
    r9_r8 = r10 * r12 (s)
    r9_r8 += r11 * r13 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    [sp+12] = r8
    r9_r8 = r10 * r12 (s)
    r9_r8 -= r11 * r13 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    [sp+16] = r8
    r6 = 0
    r7 >>>= 4
    TAP 12
    r2 += 4
    TAP 16
    r3 += 4
    TAP 0
    r10 = 0x2aaaaa
    r3 += -4
    r9_r8 = r6 * r10 (s)
    r9_r8 >>= 23
    r11 = [sp+0]
    [r3++] = r8
    r8 = [r11+8]
    r9 = [r11+12]
    r7 = [sp+4]
    r10 = [r11+20]
    r12 = [sp+8]
    r4 += r8
    r5 = r5 + r9 + c
    r7 += r10
    [sp+4] = r7
    if (r2 != r12) goto 1b
    sp += 32
    END m4k_sweep

/* RING. The table lookup uses only the low 13.24 bits of phase.
 * Add before interpolating, unlike GND-SIN. */
    .section .text.m4k_ring,"ax",@progbits
    BEGIN m4k_ring_sine
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r15 = 16
    r14 = 8191
1:
    r4 += r6
    r5 = r5 + r7 + c
    r9_r8 = r5_r4
    r9_r8 >>= 24
    r8 = r8 & r14
    /* Entry 8192 is identical to entry 0. */
    r9 = r8 + 1
    r10 = [r2+r8<<2]
    r11 = [r2+r9<<2]
    r12 = r4 & 0xffffff
    r11 -= r10
    r9_r8 = r11 * r12 (s)
    r9_r8 >>= 24
    r8 += r10
    [r1++] = r8
    if (--r15 != 0) goto 1b
    END m4k_ring_sine

/* Square integrator and its pitch-dependent pole, both in Q23.
 * The pole hears the previous square, the triangle the next one. */
    BEGIN m4k_square
    r4 = [r0+0]
    r6 = [r0+4]
    r15 = [r0+8]
    r14 = [r0+12]
    r11 = [r0+16]
    r12 = r4
    r5 = r4 >>> 31
    r7 = r6 >>> 31
    r5_r4 <<= 23
    r7_r6 <<= 23
    r3 = r1 + 64
1:
    r8 = [r1++]
    r9 = 0x2ccccd
    r10 = 0x54
    r5_r4 += r8 * r9 (s)
    r5_r4 -= r12 * r10 (s)
    r10 = r5_r4 >>> 15
    r8 = r7_r6 >>> 15
    r13 = r8 >>> 8
    r12 -= r13
    r7_r6 += r12 * r15 (s)
    r8 = r7
    r12 = r10 >>> 8
    r9_r8 = r13 * r14 (s)
    r9_r8 += r12 * r11 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    [r2++] = r8
    if (r1 != r3) goto 1b
    [r0+0] = r12
    r6 = r7_r6 >>> 15
    r6 >>>= 8
    [r0+4] = r6
    END m4k_square

/* DC blocker and the two crossfades. Recover the shifted word before
 * saturating to preserve the original 56-bit wrap. Overwrite shape. */
    BEGIN m4k_carrier
    sp += -4
    r4 = [r0+0]
    r6 = [r0+4]
    r5 = r4 >>> 31
    r5_r4 <<= 23
    r14 = 0x7fffff
    r15 = ~r14
    r7 = r1 + 64
    [sp+0] = r7
1:
    r10 = [r1+0]
    r11 = [r0+8]
    r12 = [r0+12]
    r8 = r5_r4 >>> 15
    r8 >>>= 8
    r13 = r10 - r6
    r6 = r10
    r7 = r4 >> 19
    r10 = r5 << 13
    r7 = r7 | r10
    r5_r4 += r13 * r11 (s)
    r5_r4 -= r8 * r12 (s)
    r8 = r5
    r9 = [r0+16]
    r10 = [r0+20]
    r11 = [r0+24]
    r12 = [r2++]
    r13 = [r3++]
    r7 = smax(r7,r15)
    r7 = smin(r7,r14)
    r9_r8 = r12 * r9 (s)
    r9_r8 += r7 * r10 (s)
    r9_r8 += r13 * r11 (s)
    r8 = r9_r8 >>> 15
    r7 = [sp+0]
    r8 >>>= 8
    [r1++] = r8
    if (r1 != r7) goto 1b
    r4 = r5_r4 >>> 15
    r4 >>>= 8
    [r0+0] = r4
    [r0+4] = r6
    sp += 4
    END m4k_carrier

/* First path: eight samples behind, mean of adjacent carriers.
 * Second path: between the two allpass banks, current carrier. */
    BEGIN m4k_ring_mul
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r0 = 16
1:
    r10 = [r3++]
    r11 = [r1+0]
    r12 = [r2+0]
    r13 = r10 + r7
    r7 = r10
    r9_r8 = r13 * r6 (s)
    r9_r8 >>= 23
    r8 += r5
    r9_r8 = r11 * r8 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    [r1++] = r8
    r9_r8 = r10 * r4 (s)
    r9_r8 >>= 23
    r8 += r5
    r9_r8 = r12 * r8 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    [r2++] = r8
    if (--r0 != 0) goto 1b
    END m4k_ring_mul

/* DYNAMIX. cfg: the two words of POWER, GAIN, TARGET, RMS, slope,
 * THRS (word and top 7 fraction bits), ATK, REL, log and exp tables.
 * Both one-poles start non-negative, with coefficients below 1/4.
 * They cannot leave the positive 24-bit interval. */
    .section .text.m4k_dx,"ax",@progbits
    BEGIN m4k_detector
    sp += -4
    r4 = [r0+0]
    r5 = [r0+4]
    r7 = [r0+8]
    r14 = [r0+12]
    r4 <<= 8
    r6 = 0
    r15 = 0x7fffff
    r8 = r1 + 64
    [sp+0] = r8
1:
    r10 = [r1+0]
    r11 = [r2+0]
    r12 = [r0+16]
    r10 = abs(r10)
    r11 = abs(r11)
    r10 = smax(r10,r11)
    r9_r8 = r10 * r10 (s)
    r9_r8 >>= 23
    r8 = smin(r8,r15)
    r8 -= r5
    r5_r4 += r8 * r12 (s)
    /* Normalising POWER|1 can shift at most 22 places. Extract
     * the eight mantissa bits with one double-word right shift. */
    r9_r8 = r5_r4
    r9 = r9 | 1
    r10 = clz(r9)
    r10 += -9
    r11 = 46
    r11 -= r10
    r9_r8 >>= r11
    r8 = r8 & 255
    r9 = [r0+40]
    r9 = [r9+r8<<2]
    r12 = [r0+24]
    r13 = [r0+28]
    r10 <<= 17
    r11 = r9 >> 7
    r10 += r11
    r10 -= r12
    r9 = r9 & 127
    r11 = r10
    if (r9 >= r13) goto 2f
    r11 += -1
2:
    /* The log is below 23 octaves and THRS below 25. No clipping
     * of their difference. The low six bits disappear before RND:
     * add half a unit minus 64, plus 64 for an odd retained word. */
    r12 = [r0+20]
    r13 = 0x800000
    r1 += 4
    r9_r8 = r11 * r12 (s)
    r9_r8 -= r10 * r13 (s)
    r10 = r8 >> 30
    r10 = r10 & 1
    r10 <<= 6
    r11 = 0x1fffffc0
    r10 += r11
    r12 = 0
    r8 += r10
    r9 = r9 + r12 + c
    r9_r8 >>= 30
    r8 = smax(r8,r12)
    r9 = [r0+44]
    r10 = ~r8
    r13 = 2047
    r10 = r10 & r13
    r10 = [r9+r10<<2]
    r11 = r8 >> 11
    r10 = r10 >> r11
    r12 = [r0+32]
    if (r14 >= r10) goto 3f
    r12 = [r0+36]
3:
    r14 = r10
    r10 -= r7
    r7_r6 += r10 * r12 (s)
    [r3+0] = r7
    r2 += 4
    r3 += 4
    r8 = [sp+0]
    if (r1 != r8) goto 1b
    r4 >>= 8
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r7
    [r0+12] = r14
    sp += 4
    END m4k_detector

    BEGIN m4k_makeup
    r4 = [r0+0]
    r5 = [r0+4]
    r5 <<= 8
    r6 = 16
    r14 = 0x7fffff
    r15 = ~r14
1:
    r10 = [r1+0]
    r11 = [r2+0]
    r1 += 4
    r2 += 4
    r9_r8 = r10 * r11 (s)
    r9_r8 >>= 23
    r9_r8 = r8 * r5 (s)
    r9_r8 += r10 * r4 (s)
    r9_r8 >>= 23
    r8 = smax(r8,r15)
    r8 = smin(r8,r14)
    [r3+0] = r8
    r3 += 4
    if (--r6 != 0) goto 1b
    END m4k_makeup
