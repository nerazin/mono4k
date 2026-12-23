/* SPDX-License-Identifier: GPL-3.0-only */
/* The modulation and mixer loops of m2k_dsp.c. pi32v2 only.
 * The two dry formats are integral and Q8. Do not round the dry part
 * of a Q8 mix through the copy that is sent to the delay line. */
    .section .text.m4k_mod,"ax",@progbits
    .macro MOD_START
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    .endm
    .macro BLEND dry,wet,fine,a,b
    if (\fine == 0) goto 6f
    \a = \dry >>> 8
    \b = \dry & 255
    \wet -= \a
    \b *= r7
    \wet *= r7
    \b += 128
    \b >>= 8
    \wet -= \b
    goto 7f
6:
    \wet -= \dry
    \wet *= r7
    \wet >>>= 8
7:
    \wet += \dry
    .endm

/* Both taps have the same head, but the two LFO products truncate
 * independently. A wrap can occur at either tap's second sample. */
    .macro MOD_TAP pos
    \pos *= r6
    \pos >>= 14
    \pos = r12 - \pos
    ifs (\pos >= 0) goto 2f
    \pos += 196608
2:
    r13 = \pos >> 8
    \pos = \pos & 255
    r14 = h[r1+r13<<1] (s)
    r13 += 1
    if (r13 < 768) goto 3f
    r13 = 0
3:
    r15 = h[r1+r13<<1] (s)
    r15 -= r14
    r15 *= \pos
    r14 <<= 8
    r15 += 64
    r15 += r14
    \pos = r15 >>> 7
    .endm
    BEGIN m4k_mod
    MOD_START
    r8 = [r0+16]
    r9 = [r0+20]
    sp += -4
    r10 = r2 + 64
    [sp+0] = r10
1:
    r4 += r5
    r10 = r4 >> 16
    r11 = 65535
    r11 -= r10
    r10 = smin(r10,r11)
    r11 = 32767
    r11 -= r10
    r12 = r8 << 8
    r12 -= r9
    MOD_TAP r10
    MOD_TAP r11
    r12 = [r2+0]
    r15 = [r0+24]
    r13 = r12
    if (r15 == 0) goto 4f
    r13 += 128
    r13 >>>= 8
4:
    if (r9 != 5120) goto 5f
    r14 = 18000
    r14 *= r10
    r14 += 16384
    r14 >>>= 15
    r13 += r14
5:
    r13 += 1
    r13 >>>= 1
    r14 = 32767
    r13 = smin(r13,r14)
    r14 = -r14
    r13 = smax(r13,r14)
    r14 = r8 << 1
    r14 += r1
    h[r14+0] = r13
    r8 += 1
    if (r8 < 768) goto 8f
    r8 = 0
8:
    r13 = r10 - r11
    r10 += r11
    r13 *= r7
    r10 >>>= 1
    r13 >>>= 1
    [r3++] = r13
    BLEND r12,r10,r15,r11,r13
    [r2++] = r10
    r14 = [sp+0]
    if (r2 != r14) goto 1b
    sp += 4
    [r0+0] = r4
    [r0+16] = r8
    END m4k_mod

/* The stored allpass state fits 17 magnitude bits and a < 29439.
 * The first product fits a signed word. Only the unrestricted u needs
 * a long product; clip the state, NOT the input of the second multiply. */
    .macro MOD_AP state
    r6 = \state
    r6 *= r3
    r6 >>>= 15
    r6 = r14 - r6
    r9_r8 = r6 * r3 (s)
    r9_r8 >>= 15
    r14 = r8 + \state
    r8 = 65536
    r9 = -r8
    \state = smin(r6,r8)
    \state = smax(\state,r9)
    .endm
    BEGIN m4k_phase
    MOD_START
    sp += -12
    [sp+0] = r3
    r8 = r1 + 64
    [sp+4] = r8
    [sp+8] = r2
    r10 = [r3+0]
    r11 = [r3+4]
    r12 = [r3+8]
    r13 = [r3+12]
    r14 = [r0+28]
    r2 = [r0+24]
1:
    r4 += r5
    r3 = r4 >> 16
    r8 = 65535
    r8 -= r3
    r3 = smin(r3,r8)
    r3 *= r6
    r3 >>= 15
    r3 += 3277
    r15 = [r1+0]
    r8 = r15
    if (r2 == 0) goto 2f
    r8 += 128
    r8 >>>= 8
2:
    r14 >>>= 1
    r14 += r8
    MOD_AP r10
    MOD_AP r11
    MOD_AP r12
    MOD_AP r13
    r3 = r14
    r14 = smin(r14,r8)
    r14 = smax(r14,r9)
    BLEND r15,r3,r2,r8,r9
    [r1++] = r3
    r6 = [r0+8]
    r8 = [sp+4]
    if (r1 != r8) goto 1b
    r3 = [sp+0]
    r2 = [sp+8]
    sp += 12
    [r3+0] = r10
    [r3+4] = r11
    [r3+8] = r12
    [r3+12] = r13
    [r0+28] = r14
    [r0+0] = r4
    r8 = 0
    .rept 16
    [r2++] = r8
    .endr
    END m4k_phase

/* Two ZDF highpasses in series. Each input is x - s. Only the low
 * 24 bits feed the next remainder. Keep the original order: VOL,
 * then the two poles, then either centre PAN in Q8 or round to Q0. */
    .macro SIDE_HP s,rem
    r12 -= \s
    r8 = \rem
    r9 = 0
    r9_r8 += r12 * r6 (s)
    \rem = r8 & 0xffffff
    r9_r8 >>= 24
    r12 -= r8
    r8 += r8
    \s += r8
    \s = smax(\s,r15)
    \s = smin(\s,r7)
    .endm
    BEGIN m4k_side
    r4 = [r0+0]
    r5 = [r0+12]
    r6 = [r0+4]
    r10 = [r0+8]
    r11 = [r0+20]
    r7 = 0x10000000
    r14 = 16
1:
    r12 = [r1+0]
    r15 = -r7
    r14 += -1
    r9_r8 = r12 * r2 (s)
    r9_r8 >>= 15
    r12 = r8
    SIDE_HP r4,r10
    SIDE_HP r5,r11
    if (r3 == 0) goto 2f
    r9_r8 = r12 * r3 (s)
    r9_r8 >>= 15
    goto 3f
2:
    r12 += 128
    r8 = r12 >>> 8
3:
    [r1++] = r8
    if (r14 != 0) goto 1b
    [r0+0] = r4
    [r0+12] = r5
    [r0+8] = r10
    [r0+20] = r11
    END m4k_side

/* With SRR and BITS both active, only new holds need a source
 * sample. For an already amplified plane with no pre-VOL reader
 * nothing observes the intervening samples. The modulator arrives
 * after VOL. Its final centre pan fits after the 16-bit mask. */
    .macro HOLD_PLANE mod
1:
    r10 += r7
    if (r10 < 65536) goto 2f
    r8 = [r1+0]
    r10 -= r5
    r12 = r11
    .if \mod
    r11 = r8
    .else
    r9_r8 = r8 * r6 (s)
    r9_r8 >>= 15
    r11 = r8
    .endif
2:
    r8 = r11 - r12
    r9_r8 = r8 * r10 (s)
    r9_r8 >>= 16
    r8 += r12
    r8 = smin(r8,r3)
    r8 = smax(r8,r4)
    r8 = r8 & r13
    .if \mod
    r8 *= r15
    r8 >>>= 15
    .endif
    [r1++] = r8
    if (--r14 != 0) goto 1b
    goto 9f
    .endm

/* Q0 input, one plane. The machine side alone needs AMP, MOD has
 * already had VOL. Every plane starts at the SAME SRR clock. Zero
 * increment bypasses the interpolator and preserves both holds. */
    BEGIN m4k_crush
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r10 = [r0+16]
    r11 = [r2+0]
    r12 = [r2+4]
    r13 = [r0+20]
    r15 = [r0+24]
    r14 = 16
    if (r3 != 0) goto 8f
    if (r7 == 0) goto 8f
    if (r13 == 0) goto 8f
    ifs (r4 < 0) goto 7f
    goto 8f
7:
    r3 = 32767
    r4 = -r3
    r5 = 65536
    ifs (r6 < 0) goto 7f
    HOLD_PLANE 0
7:
    HOLD_PLANE 1
8:
1:
    r8 = [r1+0]
    r14 += -1
    if (r3 == 0) goto 2f
    r9 = 32767
    r0 = smin(r8,r9)
    r9 = -r9
    r0 = smax(r0,r9)
    h[r3+0] = r0
    r3 += 2
2:
    ifs (r4 < 0) goto 3f
    r9 = r4 >>> 4
    r4 += r5
    r9_r8 = r8 * r9 (s)
    r9_r8 >>= 15
3:
    ifs (r6 < 0) goto 4f
    r9_r8 = r8 * r6 (s)
    r9_r8 >>= 15
4:
    if (r7 == 0) goto 6f
    r10 += r7
    if (r10 < 65536) goto 5f
    r9 = 65536
    r10 -= r9
    r12 = r11
    r11 = r8
5:
    r8 = r11 - r12
    r9_r8 = r8 * r10 (s)
    r9_r8 >>= 16
    r8 += r12
6:
    if (r13 == 0) goto 7f
    r9 = 32767
    r8 = smin(r8,r9)
    r9 = -r9
    r8 = smax(r8,r9)
    r8 = r8 & r13
7:
    if (r15 == 0) goto 8f
    r9_r8 = r8 * r15 (s)
    r9_r8 >>= 15
8:
    [r1++] = r8
    if (r14 != 0) goto 1b
9:
    [r2+0] = r11
    [r2+4] = r12
    r0 = r10
    END m4k_crush

/* Packed stereo delay. r3 holds 4*n plus the phase of the first
 * requested frame. Write exactly n words on either side, including
 * when the next tap window borrows the same storage. */
    .section .text.m4k_delay,"ax",@progbits
    .macro EXPAND12 q,value
    r10 = uextra(\q, p:7, l:4)
    \value = \q & 127
    if (r10 == 0) goto 5f
    \value += 128
    \value = \value << r10
    goto 6f
5:
    \value += \value
6:
    if (\q < 2048) goto 7f
    \value = -\value
7:
    .endm
    .macro STEREO12 a,b
    r8 = b[r0+0] (u)
    r9 = b[r0+1] (u)
    r11 = b[r0+2] (u)
    r0 += 3
    r10 = r11 & 15
    r11 >>= 4
    r10 <<= 8
    r11 <<= 8
    r8 += r10
    r9 += r11
    EXPAND12 r8,\a
    EXPAND12 r9,\b
    .endm
    /* Truncate signed thirds toward zero, including negative multiples
     * of three. The numerator is bounded by 3*0x800000. */
    .macro THIRD a,b,x,y
    r12 = \a + \a
    r13 = \b + \b
    r12 += \x
    r13 += \y
    r9_r8 = r12 * r15 (s)
    r11_r10 = r13 * r15 (s)
    r12 >>= 31
    r13 >>= 31
    r9 += r12
    r11 += r13
    [r1++] = r9
    [r2++] = r11
    if (r1 == r14) goto 4f
    .endm
    BEGIN m4k_sparse
    r14 = r3 >> 2
    r14 <<= 2
    r14 += r1
    r3 = r3 & 3
    r15 = 0x55555556
    STEREO12 r4,r5
1:
    if (r3 != 0) goto 2f
    [r1++] = r4
    [r2++] = r5
    if (r1 == r14) goto 4f
2:
    STEREO12 r6,r7
    if (r3 == 2) goto 3f
    THIRD r4,r5,r6,r7
3:
    THIRD r6,r7,r4,r5
    r3 = 0
    r5_r4 = r7_r6
    goto 1b
4:
    END m4k_sparse

/* The integral path into MOD and crush. The side plane keeps its
 * own gain stage after MOD. Fold clips before multiplication, and
 * XOR clips again after the triangle (including its -32768). */
    .section .text.m4k_mod,"ax",@progbits
    BEGIN m4k_fold_amp
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r0 = [r0+16]
    r10 = -141
    r11 = 32767
    r12 = -r11
    r13 = 16
    r14 = 131071
1:
    r8 = [r1++]
    if (r2 == 0) goto 2f
    r9 = [r2++]
    r15 = r8 - r9
    r8 += r9
    r15 >>>= 1
    r8 >>>= 1
    r15 *= r10
    r15 += 2048
    r15 >>>= 12
    [r0++] = r15
2:
    r8 *= r10
    r8 += 2048
    r8 >>>= 12
    if (r6 == 0) goto 3f
    r8 = smax(r8,r12)
    r8 = smin(r8,r11)
    r8 *= r6
    r8 >>>= 8
    r8 += 32768
    r8 = r8 & r14
    r9 = r14 - r8
    r8 = smin(r8,r9)
    r8 += r12
    r8 += -1
3:
    if (r7 == 0) goto 4f
    r8 = smax(r8,r12)
    r8 = smin(r8,r11)
    r8 = r8 ^ r7
4:
    r9 = r4 >>> 4
    r4 += r5
    r9_r8 = r8 * r9 (s)
    r9_r8 >>= 15
    [r3++] = r8
    if (--r13 != 0) goto 1b
    END m4k_fold_amp

/* No neighbour, sends, side or MOD. Keep the two error feeds and
 * the same five truncations as m4k_mix. */
    BEGIN m4k_dry
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = 0
    r7 = 8254464
    r12 = [r0+24]
    r13 = [r0+28]
    r14 = 16
    r15 = -r7
1:
    r10 = [r1++]
    r11 = [r0+8]
    r9 = -141
    r10 *= r9
    r8 = r4 >>> 4
    r9_r8 = r8 * r10 (s)
    r9_r8 >>= 19
    r9_r8 = r8 * r11 (s)
    r9_r8 >>= 15
    r9 = [r0+12]
    r11 = [r0+16]
    r4 += r5
    r14 += -1
    r11_r10 = r8 * r11 (s)
    r11_r10 >>= 15
    r10 = smax(r10,r15)
    r10 = smin(r10,r7)
    r9_r8 = r8 * r9 (s)
    r9_r8 >>= 15
    r11 = [r0+20]
    r8 = smax(r8,r15)
    r8 = smin(r8,r7)
    r9 = abs(r8)
    r6 = smax(r6,r9)
    r9 = abs(r10)
    r6 = smax(r6,r9)
    r9_r8 = r8 * r11 (s)
    r9_r8 >>= 15
    r11_r10 = r10 * r11 (s)
    r11_r10 >>= 15
    r12 += r8
    r13 += r10
    r9 = [r2+0]
    r11 = [r3+0]
    r8 = r12 >>> 8
    r10 = r13 >>> 8
    r12 = r12 & 255
    r13 = r13 & 255
    r9 += r8
    r11 += r10
    [r2++] = r9
    [r3++] = r11
    if (r14 != 0) goto 1b
    [r0+24] = r12
    [r0+28] = r13
    r0 = r6 >> 8
    END m4k_dry
