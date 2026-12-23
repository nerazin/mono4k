/* SPDX-License-Identifier: GPL-3.0-only */
/* Out-of-line 56-bit filter updates, pi32v2. Each signed long MAC group consumes
 * its result before any load. Keep the two instructions before it free of loads.
 * The C reference and final state limits are in m2k_filter.c. */
    .section .text.m4k_pairs,"ax",@progbits
/* One public entry. The local stages may clobber all sixteen registers.
 * The sample planes are private to the calling core and contain 33 words
 * at sp+16 and 34 words at sp+148. EQ reads each input before overwriting
 * it. See the layout checks and the portable algorithm in m2k_filter.c. */
    .macro FILTER_STAGE op,bit
    r4 = [sp+12]
    if ((r4 & \bit) != 0) goto 8f
    call m4k_\op
    goto 9f
8:
    call m4k_\op\()_fix
9:
    .endm
    .globl mm_channel
    .type mm_channel, @function
mm_channel:
    [--sp] = {rets,r15-r4}
    sp += -284
    [sp+0] = r0
    [sp+4] = r1
    [sp+8] = r3
    r4 = [r1+644]
    [sp+12] = r4
    r1 = r2
    r2 = r3
    call m4k_eq
    r2 = [sp+0]
    r0 = [sp+8]
    r1 = sp + 16
    r2 += 16
    call m4k_up
    r0 = [sp+0]
    r1 = [sp+4]
    r4 = [r0+28]
    r5 = [r0+32]
    [sp+148] = r4
    [sp+152] = r5
    r0 += 64
    r2 = sp + 16
    r3 = sp + 156
    FILTER_STAGE lp,1
    r0 = [sp+0]
    r1 = [sp+4]
    r4 = [sp+276]
    r5 = [sp+280]
    [r0+28] = r4
    [r0+32] = r5
    r3 = [r1+640]
    r0 += 80
    r1 += 192
    r2 = sp + 16
    FILTER_STAGE hp,2
    /* The upsampled scratch is dead after LP. HP left the inputs
     * to the clipper there, before the saturating double. */
    r1 = [sp+4]
    r2 = [r1+648]
    if (r2 == 0) goto 7f
    r3 = [r1+652]
    r4 = [sp+8]
    r2 += 16
    if (r3 == r4) goto 5f
    r2 += 64
5:
    r3 = sp + 16
    r4 = 12
    r5 = -0x800000
    r6 = ~r5
6:
    r7 = [r3++]
    r7 = smax(r7,r5)
    r7 = smin(r7,r6)
    [r2++] = r7
    if (--r4 != 0) goto 6b
7:
    r0 = [sp+0]
    r1 = [sp+4]
    r4 = [r0+52]
    [sp+16] = r4
    r0 += 96
    r1 += 384
    r2 = sp + 148
    r3 = sp + 20
    FILTER_STAGE smooth,4
    r0 = sp + 16
    r1 = [sp+8]
    r2 = [sp+0]
    r2 += 36
    call m4k_down
    r0 = [sp+0]
    r1 = [sp+4]
    r3 = [sp+8]
    r2 = r0 + 56
    r0 += 112
    r1 += 512
    FILTER_STAGE dc,8
    sp += 284
    {pc,r15-r4} = [sp++]
    .size mm_channel, .-mm_channel

/* Saturating the high word alone would retain an old fraction at a
 * clipped endpoint. Select all ones or zero before undoing the Q8 shift. */
    .macro LIMIT_STATE hi,lo,word
    if (\hi == \word) goto 7f
    \lo = \hi >>> 31
    \lo = ~\lo
    \hi = \word
7:
    .endm
    .macro PAIR_BEGIN name
    .type \name, @function
\name:
    sp += -4
    [sp+0] = r0
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r15 = 32
    .endm
/* Align the 56-bit state at the top of the register pair: the high
 * register gives the exact feedback word, and LP's B wraps at 56 bits.
 * For the other sums 32 updates of at most 3 FS plus the initial state
 * still fit. Scale the sample, not the signed Q31 coefficient. Both
 * oversampled steps use the same coefficients, even on a moving ramp. */
    .macro POLES op
    .if \op == 2
    r13 = [r1+64]
    r12 = [r1++]
    .else
    r12 = [r1++]
    r13 = [r1++]
    r14 = [r1++]
    r14 <<= 8
    .endif
    r12 <<= 8
    r13 <<= 8
    .endm

    .macro RESONATOR name,op,fixed
    PAIR_BEGIN \name
    r5_r4 <<= 8
    r7_r6 <<= 8
    r15 = 16
    .if \fixed
    POLES \op
    .endif
    .if \op == 2
    r11 = r5 - r7
    r10 = r5 + r5
    .else
    r8 = -0x800000
    r9 = ~r8
    r10 = smax(r5,r8)
    r11 = smax(r7,r8)
    .endif
1:
    .if !\fixed
    POLES \op
    .endif
    .rept 2
    .if \op == 1
    r0 = [r2+132]
    .elseif \op == 2
    r0 = [r2+0]
    .else
    r0 = [r2++]
    .endif
    .if \op != 2
    r10 = smin(r10,r9)
    r11 = smin(r11,r9)
    .endif
    .if \op == 0
    /* LP stores the old x, discarding the bottom four bits of B. */
    [r3++] = r10
    r10 += r10
    r11 += r11
    r0 <<= 5
    r6 >>= 12
    r6 <<= 12
    r7_r6 += r0 * r14 (s)
    r7_r6 += r11 * r12 (s)
    r7_r6 -= r10 * r13 (s)
    r5_r4 += r10 * r12 (s)
    r5_r4 += r11 * r13 (s)
    .elseif \op == 1
    /* The shifted product is bounded by 2^42 / 0xa05bc times 256
     * (< 2^31). Negate, double WITH signed saturation, then clip to 24.
     * A wrapping double can reverse the sign at maximum SAW drive. */
    r0 <<= 4
    /* A pair shifted into a single register clamps unsigned overflow
     * to 0xffffffff on this CPU. Extract the wrapping bits explicitly. */
    r8 = r5 << 7
    r0 += r8
    r8 = r4 >> 25
    r0 += r8
    r8 = ~r9
    r0 = smax(r0,r8)
    r0 = smin(r0,r9)
    r9_r8 = r0 * r3 (s)
    r8 = r9_r8 >>> 15
    [r2+0] = r8
    r8 = -r8
    r8 = r8 + r8 (ssat)
    r9 = -0x800000
    r8 = smax(r8,r9)
    r9 = ~r9
    r8 = smin(r8,r9)
    r0 = [r2+140]
    [r2+132] = r8
    r2 += 4
    r8 = ~r9
    if (r5 == r10) goto 2f
    r4 = r5 >>> 31
    r4 = ~r4
    r5 = r10
2:
    r0 += r0
    r10 += r10
    r11 += r11
    r7_r6 -= r0 * r14 (s)
    r7_r6 += r11 * r12 (s)
    r7_r6 -= r10 * r13 (s)
    r5_r4 += r10 * r12 (s)
    r5_r4 += r11 * r13 (s)
    .else
    /* With 0 <= g <= f < 1 the two high-word sums are convex:
     * (1-f)x + gz and (1-f)y + fx. The carried fractions are < 1,
     * so neither high word can leave the signed 24-bit interval. */
    /* Keep both cursors separate from the memory operations. Leave
     * two arithmetic instructions after the last MAC before loading. */
    [r3+0] = r7
    r2 += 4
    r3 += 4
    r11 += r11
    r0 += r0
    r7_r6 += r12 * r11 (s)
    r5_r4 += r0 * r13 (s)
    r5_r4 -= r10 * r12 (s)
    r11 = r5 - r7
    r10 = r5 + r5
    .endif
    /* Consume the MACs immediately. Carry the lower limit across the
     * next input load, with the two upper limits still to follow it. */
    .if \op != 2
    r11 = smax(r7,r8)
    r10 = smax(r5,r8)
    .endif
    .endr
    if (--r15 != 0) goto 1b
    .if \op != 2
    r10 = smin(r10,r9)
    r11 = smin(r11,r9)
    LIMIT_STATE r5,r4,r10
    LIMIT_STATE r7,r6,r11
    .endif
    r0 = [sp+0]
    r5_r4 >>>= 8
    r7_r6 >>>= 8
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r6
    [r0+12] = r7
    sp += 4
    rts
    .size \name, .-\name
    .endm
    RESONATOR m4k_lp,0,0
    RESONATOR m4k_lp_fix,0,1
    RESONATOR m4k_hp,1,0
    RESONATOR m4k_hp_fix,1,1
    RESONATOR m4k_smooth,2,0
    RESONATOR m4k_smooth_fix,2,1

/* Both DC blockers in series. Keep their two independent previous inputs
 * and accumulator fractions, including at changes of the coefficient path. */
    .macro DC_COEFF
    r11 = [r1+64]
    r10 = [r1++]
    r10 <<= 8
    r11 <<= 8
    .endm
    .macro DC_PAIR name,fixed
    PAIR_BEGIN \name
    sp += -4
    [sp+0] = r2
    r5_r4 <<= 8
    r7_r6 <<= 8
    r8 = [r2+0]
    r9 = [r2+4]
    r0 = 0x7fffff
    r2 = ~r0
    r15 = 16
    .if \fixed
    DC_COEFF
    .endif
    r12 = smax(r5,r2)
    r12 = smin(r12,r0)
    r14 = smax(r7,r2)
    r14 = smin(r14,r0)
    /* Keep both clipped state words across samples, without rounding
     * the two running fractional accumulators. */
1:
    .if !\fixed
    DC_COEFF
    .endif
    r13 = [r3+0]
    r8 = r13 - r8
    r12 += r12
    r8 += r8
    r5_r4 += r8 * r11 (s)
    r5_r4 -= r12 * r10 (s)
    r12 = smax(r5,r2)
    r12 = smin(r12,r0)
    r8 = r13
    r9 = r12 - r9
    r14 += r14
    r9 += r9
    r7_r6 += r9 * r11 (s)
    r7_r6 -= r14 * r10 (s)
    r14 = smax(r7,r2)
    r14 = smin(r14,r0)
    r9 = r12
    [r3++] = r14
    if (--r15 != 0) goto 1b
    r2 = [sp+0]
    r0 = [sp+4]
    [r2+0] = r8
    [r2+4] = r9
    LIMIT_STATE r5,r4,r12
    LIMIT_STATE r7,r6,r14
    r5_r4 >>>= 8
    r7_r6 >>>= 8
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r6
    [r0+12] = r7
    sp += 8
    rts
    .size \name, .-\name
    .endm
    DC_PAIR m4k_dc,0
    DC_PAIR m4k_dc_fix,1

/* Keep the histories in the tap registers. The last three interpolator
 * samples and last five decimator samples become the next block's prefix. */
    .macro UPSTEP a,b,c,d
    \d = [r0++]
    [r1++] = \b
    \a += \d
    r13 = \b + \c
    r9_r8 = r2 * \a (s)
    r9_r8 += r3 * r13 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    [r1++] = r8
    .endm
    .type m4k_up, @function
m4k_up:
    r4 = r2
    r2 = -0xad743
    r3 = 0x4a4df0
    r12 = 4
    r6 = [r4+0]
    r7 = [r4+4]
    r10 = [r4+8]
1:
    UPSTEP r6,r7,r10,r11
    UPSTEP r7,r10,r11,r6
    UPSTEP r10,r11,r6,r7
    UPSTEP r11,r6,r7,r10
    if (--r12 != 0) goto 1b
    [r4+0] = r6
    [r4+4] = r7
    [r4+8] = r10
    rts
    .size m4k_up, .-m4k_up
    .type m4k_down, @function
m4k_down:
    r5 = r2
    r2 = -0x08ad89
    r3 = 0x0eeb88
    r4 = 0x39c201
    r7 = 8
    r10 = [r5+0]
    r11 = [r5+4]
    r12 = [r5+8]
    r13 = [r5+12]
1:
    .rept 2
    r14 = [r0++]
    r15 = [r0++]
    r10 += r15
    r11 += r14
    r8 = r12 + r13
    r9_r8 = r8 * r4 (s)
    r9_r8 += r10 * r2 (s)
    r9_r8 += r11 * r3 (s)
    r8 = r9_r8 >>> 15
    r11_r10 = r13_r12
    r13_r12 = r15_r14
    r8 >>>= 8
    [r1++] = r8
    .endr
    if (--r7 != 0) goto 1b
    r6 = [r0+0]
    [r5+0] = r10
    [r5+4] = r11
    [r5+8] = r12
    [r5+12] = r13
    [r5+16] = r6
    rts
    .size m4k_down, .-m4k_down

/* Equalizer. Two preceding inputs and all-pass outputs, four coefficients,
 * input block and equalized output. Alternate the histories in registers. */
    .macro EQ_STEP x0,x1,a0,a1
    r14 = [r2++]
    r8 = \x1 - \a1
    \a0 = r14 - \a0
    r9_r8 = r8 * r10 (s)
    r9_r8 += \a0 * r11 (s)
    r9_r8 >>= 23
    r8 += \x0
    r8 = smax(r8,r13)
    \a0 = smin(r8,r12)
    \x0 = r14
    r9_r8 = r14 * r0 (s)
    r9_r8 += \a0 * r1 (s)
    r8 = r9_r8 >>> 13
    r8 >>>= 8
    [r3++] = r8
    .endm
    .type m4k_eq, @function
m4k_eq:
    sp += -4
    [sp+0] = r0
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r12 = 0x7fffff
    r13 = ~r12
    r10 = [r1+0]
    r11 = [r1+4]
    r0 = [r1+8]
    r1 = [r1+12]
    r10 += r10
    r15 = 8
1:
    EQ_STEP r4,r5,r6,r7
    EQ_STEP r5,r4,r7,r6
    if (--r15 != 0) goto 1b
    r0 = [sp+0]
    sp += 4
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r6
    [r0+12] = r7
    rts
    .size m4k_eq, .-m4k_eq

/* SID decimator. Add half a Q23 word to the common drive once for
 * all three poles. Subtract the integer parity from the low word.
 * This changes the integer only at an odd half tie. There is no
 * borrow into the high word since bit 23 is set on each subtraction.
 * A signed single-result shift clips to int32, so extracting at bit
 * 15 then shifting by eight gives exactly the signed 24-bit limit. */
/* Keep the SID kernels in cached flash. In simultaneous stress tests
 * the pole loop and the ring generators corrupted state in internal RAM.
 * The linked addresses are checked by the device build. */
    .section .text.sid_wave,"ax",@progbits
    .macro SID_EVEN lo
    r10 = uextra(\lo, p:23, l:1)
    \lo -= r10
    .endm
    .macro SID_SECTION a,b,k
    r9_r8 = r13_r12
    r9_r8 += \a * r10 (s)
    r9_r8 += \b * \k (s)
    SID_EVEN r8
    r8 = r9_r8 >>> 15
    \a = r8 >>> 8
    .endm
    .macro SID_STEP off,a,b,c,d,last=0
    /* Each input has a constant displacement. The address never
     * participates in the arithmetic or in a loop condition. */
    r7 = [r0+\off]
    .if \last
    /* No further input loads. Keep the output in the return register. */
    r0 = r8 >>> 8
    r11 = 0x6186
    .endif
    r10 = -0x7de784
    r12 = 0x400000
    r13 = 0
    r13_r12 += r7 * r11 (s)
    SID_SECTION \a,\b,r1
    r10 = -0x79ab8a
    SID_SECTION \c,\d,r15
    /* This first-order section cannot clip. Both coefficients
     * are positive and their sum is less than 0x800000. */
    r13_r12 += r6 * r14 (s)
    SID_EVEN r12
    r6 = r13_r12 >>> 23
    .endm
/* Generate the ring input directly. Phase is left-aligned for 24-bit
 * wrap. q advances independently of the SYNC reset and starts with
 * three copies of the same phase, matching the scratch-ring latency. */
    .macro SID_RING_SAMPLE sync
    .if \sync
    r6 = r5
    r5 += r2
    r4 += r3
    if (r5 >= r6) goto 7f
    r4 = 0
7:
    r6 = r4 >>> 8
    .else
    r6 = r4 >>> 8
    r4 += r2
    .endif
    r7 = r12 >>> 8
    r8 = 0x400000
    r9 = 0
    r9_r8 += r6 * r7 (s)
    SID_EVEN r8
    r8 = r9_r8 >>> 23
    r8 = abs(r8)
    r8 = smin(r8,r14)
    [r1++] = r8
    .endm
    .macro SID_RING_WAVE name,sync
    .balign 16
    .globl \name
    .type \name, @function
\name:
    [--sp] = {rets,r15-r4}
    r4 = [r0+0]
    r5 = [r0+4]
    r2 <<= 8
    r3 <<= 8
    r4 <<= 8
    r5 <<= 8
    .if \sync
    r12 = r5 + r2
    .else
    r12 = r5
    .endif
    r15 = 3
    r14 = 0x7fffff
1:
    SID_RING_SAMPLE \sync
    r15 += -1
    if (r15 != 0) goto 1b
    r15 = 189
2:
    .if \sync
    r12 += r2
    .else
    r12 += r3
    .endif
    SID_RING_SAMPLE \sync
    r15 += -1
    if (r15 != 0) goto 2b
    .if !\sync
    r6 = 192
    r6 *= r3
    r5 += r6
    .endif
    r4 >>>= 8
    r5 >>>= 8
    [r0+0] = r4
    [r0+4] = r5
    {pc,r15-r4} = [sp++]
    .size \name, .-\name
    .endm
    SID_RING_WAVE m4k_sid_ring,0
    SID_RING_WAVE m4k_sid_sync,1

    .section .text.sid_poles,"ax",@progbits
    .balign 16
/* One output per call. Keep all twelve updates straight-line so a
 * loop counter cannot carry through the long multiply groups. No
 * output cursor. Only the five pole words are written by this leaf. */
    .globl m4k_sid
    .type m4k_sid, @function
m4k_sid:
    [--sp] = {rets,r15-r4}
    sp += -4
    [sp+0] = r0
    r7 = r0
    r0 = r1
    r2 = [r7+0]
    r3 = [r7+4]
    r4 = [r7+8]
    r5 = [r7+12]
    r6 = [r7+16]
    r1 = 0xfa1990
    r15 = 0xf7feb8
    r11 = 0x6186
    r14 = 0x7ba342
    SID_STEP  0,r2,r3,r4,r5
    SID_STEP  4,r3,r2,r5,r4
    SID_STEP  8,r2,r3,r4,r5
    SID_STEP 12,r3,r2,r5,r4
    SID_STEP 16,r2,r3,r4,r5
    SID_STEP 20,r3,r2,r5,r4
    SID_STEP 24,r2,r3,r4,r5
    SID_STEP 28,r3,r2,r5,r4
    SID_STEP 32,r2,r3,r4,r5
    SID_STEP 36,r3,r2,r5,r4
    /* After eleven updates the newer states are in r2 and r4. */
    SID_STEP 40,r2,r3,r4,r5
    r10 = -0x1fe15
    r11 = 0x1d9bc
    r9_r8 = r3 * r10 (s)
    r9_r8 += r2 * r11 (s)
    r10 = 0x650d5
    r11 = 0x4866c
    r7 = r5 - r4
    r9_r8 += r7 * r10 (s)
    r9_r8 += r6 * r11 (s)
    r8 = r9_r8 >>> 9
    SID_STEP 44,r3,r2,r5,r4,1
    r7 = [sp+0]
    [r7+0] = r2
    [r7+4] = r3
    [r7+8] = r4
    [r7+12] = r5
    [r7+16] = r6
    sp += 4
    {pc,r15-r4} = [sp++]
    .size m4k_sid, .-m4k_sid

/* Stereo delay, one channel. ctl = HP, last tap, LP, AA, ca, cl, -c,
 * g, send, feedback. Replace taps by wet output. The poles read their
 * previous saturated words and accumulate in Q23 until the block ends. */
    .section .text.m4k_delay,"ax",@progbits
/* Read 16 fractional positions into the preloaded window. A whole
 * source sample and a Q23 product, round the sum to nearest even. */
    .globl m4k_interp
    .type m4k_interp, @function
m4k_interp:
    [--sp] = {rets,r15-r4}
    r14 = 16
    goto 1f
    /* SRR's downward pass has 1..16 positions. Its Q24 step
     * is a multiple of 65536, leaving the low byte for the count. */
    .globl m4k_interp_n
    .type m4k_interp_n, @function
m4k_interp_n:
    [--sp] = {rets,r15-r4}
    r14 = r3 & 255
    r3 = r3 & -256
1:
    r5 = r2 >> 24
    r5 <<= 2
    r5 += r1
    r10 = [r5+0]
    r11 = [r5+4]
    r7 = r2 & 0xffffff
    r7 >>= 1
    r11 -= r10
    r8 = 0x400000
    r9 = 0
    r9_r8 += r11 * r7 (s)
    r11 = r8 << 9
    r8 = r9_r8 >>> 23
    r8 += r10
    /* At an exact half it is the sum with the base tap that must be even. */
    if (r11 == 0) {
        r8 = r8 & -2
    }
    [r0++] = r8
    r2 += r3
    if (--r14 != 0) goto 1b
    {pc,r15-r4} = [sp++]
    .size m4k_interp, .-m4k_interp
    .size m4k_interp_n, .-m4k_interp_n

    /* Align the accumulators so the high half is the Q23 state.
     * Each of the 16 steps adds at most three full-scale units.
     * Shift coefficients by eight and double the differences instead
     * of shifting a possibly-unity coefficient into its sign bit. */
    .macro DL_CLIP hi,dst
    \dst = smax(\hi,r13)
    \dst = smin(\dst,r14)
    .endm
    .globl m4k_delay
    .type m4k_delay, @function
m4k_delay:
    [--sp] = {rets,r15-r4}
    r5 = [r0+0]
    r15 = [r0+4]
    r7 = [r0+8]
    r8 = [r0+28]
    r9 = [r0+24]
    r10 = [r0+20]
    r8 <<= 8
    r9 <<= 8
    r10 <<= 8
    r4 = 0
    r6 = 0
    r14 = 0x7fffff
    r13 = ~r14
    /* r1 reads either the window or the interpolator output. r0
     * writes the wet plane. Keep its end in r2 until the AA pass. */
    sp += -8
    [sp+0] = r0
    [sp+4] = r2
    r0 = [r0+40]
    r2 = r0 + 64
    DL_CLIP r5,r12
1:
    .rept 2
    r11 = [r1++]
    r15 = r11 - r15
    r15 += r15
    r5_r4 += r15 * r8 (s)
    r15 = r11
    /* LP and AA move toward a limited word with coefficients below
     * unity. Only the highpass and the final feedback sum can clip. */
    [r0++] = r7
    r11 = r12 - r7
    r11 += r11
    r12 += r12
    r7_r6 += r11 * r10 (s)
    r5_r4 += r12 * r9 (s)
    r11 = r7                    /* consume LP product before the next load */
    DL_CLIP r5,r12
    .endr
    if (r0 != r2) goto 1b
    r11 = r2
    r1 = r0
    r0 = [sp+0]
    r2 = [sp+4]
    [r0+0] = r12
    [r0+4] = r15
    [r0+8] = r7
    r1 += -64
    r5 = [r0+12]
    r6 = [r0+16]
    r7 = [r0+32]
    r15 = [r0+36]
    r4 = 0
    r6 <<= 8
    r12 = r5
2:
    r10 = [r2++]
    r8 = [r1++]
    r10 -= r12
    r10 += r10
    r5_r4 += r10 * r6 (s)
    r9_r8 = r8 * r15 (s)
    r9_r8 += r12 * r7 (s)
    r8 = r9_r8 >>> 15
    r8 >>>= 8
    [r3++] = r8
    r12 = r5
    if (r1 != r11) goto 2b
    [r0+12] = r12
    sp += 8
    {pc,r15-r4} = [sp++]
    .size m4k_delay, .-m4k_delay

/* Preserve the two Q15 truncations and round after them. The silence
 * detector sees both wet samples BEFORE the return gain and fade. */
    .globl m4k_return
    .type m4k_return, @function
m4k_return:
    [--sp] = {rets,r15-r4}
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = 0
    r7 = 0
    r15 = r1 + 64
1:
    r11 = [r1+64]
    r10 = [r1++]
    r12 = abs(r10)
    r13 = abs(r11)
    r9_r8 = r4 * r10 (s)
    r9_r8 >>= 15
    r11_r10 = r4 * r11 (s)
    r11_r10 >>= 15
    r7 = r7 | r12
    r7 = r7 | r13
    r12 = [r2+0]
    r13 = [r3+0]
    r8 += 128
    r10 += 128
    r8 >>>= 8
    r10 >>>= 8
    r12 += r8
    r13 += r10
    [r2++] = r12
    [r3++] = r13
    r8 = abs(r8)
    r10 = abs(r10)
    r8 += r10
    r6 = smax(r6,r8)
    r4 += r5
    if (r1 != r15) goto 1b
    [r0+0] = r6
    [r0+4] = r7
    {pc,r15-r4} = [sp++]
    .size m4k_return, .-m4k_return

#include "m2k_voices.S"
#include "m2k_effects.S"
#include "m2k_mix.S"
