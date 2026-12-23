/* SPDX-License-Identifier: GPL-3.0-only */
/* MONO4K, pi32v2. See m2k_mm.c for the portable reference. Each long
 * multiply is separated from loads, including across loop boundaries.
 * The product is consumed in registers before any following load. */
    .macro BEGIN name
    .globl \name
    .type \name, @function
\name:
    [--sp] = {rets,r15-r4}
    .endm
    .macro END name
    {pc,r15-r4} = [sp++]
    .size \name, .-\name
    .endm

/* FM+ ramp and sine. Only bits 0..36 matter; +8192 wraps in the table.
 * The carrier has an extra two-bit shift, then mod[i] * 4096 on phase. */
    .section .text.m4k_fm,"ax",@progbits
    .macro OSC_STEP carrier
    /* A pair shift wraps the address. Entry 8192 is sine[0]. */
    r11_r10 = r5_r4
    r11_r10 >>= 24
    r10 = r10 & r14
    r12 = [r3+r10<<2]
    r10 += 1
    r13 = [r3+r10<<2]
    r11 = r4 & 0xffffff
    r13 -= r12
    r11_r10 = r13 * r11 (s)
    r11_r10 >>= 24
    r12 += r10
    r6 += r8
    r7 = r7 + r9 + c
    r4 += r6
    r5 = r5 + r7 + c
    .if \carrier
    r10 = [r2++]
    r11 = r10 >>> 20
    r10 <<= 12
    r4 += r10
    r5 = r5 + r11 + c
    r12 >>>= 2
    .endif
    [r1++] = r12
    .endm
    BEGIN m4k_osc
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r8 = [r0+16]
    r9 = [r0+20]
    r14 = 8191
    r15 = 16
    if (r2 != 0) goto 2f
1:
    OSC_STEP 0
    OSC_STEP 0
    if (--r15 != 0) goto 1b
    goto 3f
2:
    OSC_STEP 1
    OSC_STEP 1
    if (--r15 != 0) goto 2b
3:
    [r0+0] = r4
    [r0+4] = r5
    END m4k_osc

/* Feedback operator. The previous product moves the lookup, but not
 * the running phase. Wrap at the lookup, before subtracting it again. */
    BEGIN m4k_fb
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r8 = [r0+16]
    r9 = [r0+20]
    r14 = 0x14a0
    r15 = 32
1:
    r4 += r8
    r5 = r5 + r9 + c
    r4 += r6
    r5 = r5 + r7 + c
    r10 = r5 & 31
    r5 = r10 | r14
    r10 <<= 8
    r11 = r4 >> 24
    r10 = r10 | r11
    r12 = [r3+r10<<2]
    r4 -= r6
    r5 = r5 - r7 - !c
    r7_r6 = r2 * r12 (s)
    r11_r10 = r7_r6
    [r1++] = r12
    if (--r15 != 0) goto 1b
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r6
    [r0+12] = r7
    END m4k_fb

/* Operator mixer and the common modulator pole. Tone lies in [0,1):
 * its state remains between successive signed 24-bit inputs. */
    BEGIN m4k_fmix
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r9 = [r0+16]
    r8 = 0
    r7 <<= 7
    r0 = 32
1:
    r10 = [r1++]
    r11 = [r2++]
    [r3++] = r9
    r0 += -1
    r13_r12 = r10 * r4 (s)
    r13_r12 += r11 * r5 (s)
    r10 = r13_r12 >>> 15
    r10 >>>= 8
    if (r6 == 0) goto 2f
    r11 = [r2+124]
    r14 = 0x7fffff
    r15 = ~r14
    r13_r12 = r11 * r6 (s)
    r13_r12 >>= 23
    r10 += r12
    r10 = smax(r10,r15)
    r10 = smin(r10,r14)
2:
    r10 -= r9
    r10 += r10
    r9_r8 += r10 * r7 (s)
    r12 = r9
    if (r0 != 0) goto 1b
    r0 = r9
    END m4k_fmix

/* GND-NOIS. x and y have three stereo frames of history. Keep all
 * seven terms before truncating the pink IIR. Each partial sum
 * is consumed before loading the next set of coefficients. */
    .section .text.m4k_noise,"ax",@progbits
    BEGIN m4k_pink
    r3 = 32
    r14 = 0x7fffff
    r15 = ~r14
1:
    r4 = [r0+0]
    r5 = [r0+8]
    r6 = [r0+16]
    r7 = [r0+24]
    r10 = [r2+0]
    r11 = [r2+4]
    r12 = [r2+8]
    r13 = [r2+12]
    r0 += 4
    r3 += -1
    r9_r8 = r4 * r10 (s)
    r9_r8 += r5 * r11 (s)
    r9_r8 += r6 * r12 (s)
    r9_r8 += r7 * r13 (s)
    r13_r12 = r9_r8
    r4 = [r1+0]
    r5 = [r1+8]
    r6 = [r1+16]
    r7 = [r2+16]
    r10 = [r2+20]
    r11 = [r2+24]
    r1 += 4
    r9_r8 = r13_r12
    r9_r8 += r4 * r7 (s)
    r9_r8 += r5 * r10 (s)
    r9_r8 += r6 * r11 (s)
    r9_r8 >>= 21
    r8 = smax(r8,r15)
    r8 = smin(r8,r14)
    [r1+20] = r8
    if (r3 != 0) goto 1b
    END m4k_pink

/* r0: red integrator state; white, pink and mixed samples in r1..3.
 * One channel; the other is interleaved. r0[1..3] contain the gains. */
    BEGIN m4k_red
    r4 = [r0+0]
    r10 = [r0+4]
    r11 = [r0+8]
    r12 = [r0+12]
    r5 = r4 >>> 8
    r4 <<= 24
    r14 = 0x7fffff
    r15 = ~r14
    r13 = 16
1:
    r6 = [r1+0]
    r7 = [r2+0]
    r9_r8 = r5_r4
    r9_r8 >>= 24
    r8 = smax(r8,r15)
    r8 = smin(r8,r14)
    r1 += 8
    r2 += 8
    r9 = -1678
    r5_r4 += r8 * r9 (s)
    r9 = 0x40000
    r5_r4 += r6 * r9 (s)
    r13 += -1
    r9_r8 = r8 * r12 (s)
    r9_r8 += r6 * r10 (s)
    r9_r8 += r7 * r11 (s)
    r9_r8 >>= 23
    r8 = smax(r8,r15)
    r8 = smin(r8,r14)
    [r3+0] = r8
    r3 += 8
    r9_r8 = r5_r4
    if (r13 != 0) goto 1b
    r9_r8 >>= 24
    r8 = smax(r8,r15)
    r8 = smin(r8,r14)
    [r0+0] = r8
    END m4k_red

/* Interleaved noise, left then right outputs. The gains sum to 1. */
    BEGIN m4k_width
    r4 = 16
1:
    r5 = [r0+0]
    r6 = [r0+4]
    r0 += 8
    r4 += -1
    r9_r8 = r5 * r2 (s)
    r9_r8 += r6 * r3 (s)
    r9_r8 >>= 23
    [r1+0] = r8
    r9_r8 = r5 * r3 (s)
    r9_r8 += r6 * r2 (s)
    r9_r8 >>= 23
    [r1+64] = r8
    r1 += 4
    if (r4 != 0) goto 1b
    END m4k_width

/* Extra entries in either mixer: addresses for the three neighbour
 * signals, planar DLY, mono reverb, and the reverb send gain. All use
 * caller-local cursors. A zero address omits that signal altogether.
 * A negative AMP is the second entry mode: take the prepared planes
 * from the effects, and optionally add the panned MOD side at cfg+56. */
    .macro PRE_TAP offset,sig,p,a,b
    \p = [r0+\offset]
    if (\p == 0) goto 8f
    /* sat16 is symmetric. A clipped negative sample may feed another FX. */
    \a = -32767
    \b = smax(\sig,\a)
    \a = -\a
    \b = smin(\b,\a)
    h[\p++] = \b
    [r0+\offset] = \p
8:
    .endm
    .macro POST_TAP x,p,y,z
    \p = [r0+36]
    \y = [r0+48]
    \z = \p | \y
    if (\z == 0) goto 7f
    \z = -32244
    \x = smax(\x,\z)
    \z = -\z
    \x = smin(\x,\z)
    if (\p == 0) goto 8f
    \z = [r0+20]
    \z *= \x
    \z >>>= 15
    /* Only the 16-bit FX-RING tap can run out of room above LEVL 127.
     * Keep the full signal for the independent reverb and mix. */
    \y = 32767
    \z = smin(\z,\y)
    \y = -\y
    \z = smax(\z,\y)
    h[\p++] = \z
    [r0+36] = \p
    \y = [r0+48]
8:
    if (\y == 0) goto 7f
    \z = [r0+52]
    \p = [\y+0]
    \z *= \x
    \z += 64
    \z >>>= 7
    \p += \z
    [\y++] = \p
    [r0+48] = \y
7:
    .endm

/* Direct mono track, after the filter. cfg: AMP in sixteenths, delta,
 * VOL, PAN left, right, LEV and the two Q8 error feeds. Shift at each
 * gain boundary as in track_block, not just once at the output. */
    .section .text.m4k_mix,"ax",@progbits
    BEGIN m4k_mix
    r4 = [r0+0]
    r12 = [r0+24]
    r13 = [r0+28]
    r6 = 0
    r7 = 8254464
    r15 = -r7
    r14 = 16
1:
    r10 = [r1++]
    r11 = [r0+8]
    ifs (r4 < 0) goto 3f
    r9 = -141
    r10 *= r9
    r8 = r4 >>> 4
    r9_r8 = r8 * r10 (s)
    r9_r8 >>= 19
    goto 4f
3:
    r8 = r10
4:
    r10 = r8 >>> 8
    PRE_TAP 32,r10,r5,r9,r15
    r15 = -r7
    r9_r8 = r8 * r11 (s)
    r9_r8 >>= 15
    r5 = r8 >>> 8
    POST_TAP r5,r9,r10,r11
    r5 = [r0+4]
    r10 = [r0+12]
    r11 = [r0+16]
    r4 += r5
    r5 = r8
    r9_r8 = r5 * r10 (s)
    r9_r8 >>= 15
    r11_r10 = r5 * r11 (s)
    r11_r10 >>= 15
    r9 = [r0+56]
    if (r9 == 0) goto 5f
    r11 = [r9++]
    r8 += r11
    r10 -= r11
    [r0+56] = r9
5:
    r5 = [r0+20]
    r8 = smax(r8,r15)
    r8 = smin(r8,r7)
    r10 = smax(r10,r15)
    r10 = smin(r10,r7)
    r9 = [r0+44]
    if (r9 == 0) goto 2f
    [r9+0] = r8
    [r9+64] = r10
    r9 += 4
    [r0+44] = r9
2:
    r9 = abs(r8)
    r11 = abs(r10)
    r6 = smax(r6,r9)
    r6 = smax(r6,r11)
    r9_r8 = r5 * r8 (s)
    r9_r8 >>= 15
    r11_r10 = r5 * r10 (s)
    r11_r10 >>= 15
    r12 += r8
    r13 += r10
    /* Pair each plane load with the independent Q8 extraction. */
    r8 = r12 >>> 8  #
    r5 = [r2+0]
    r12 = r12 & 255
    r8 += r5
    r10 = r13 >>> 8  #
    r5 = [r3+0]
    r13 = r13 & 255
    r10 += r5
    [r2++] = r8
    [r3++] = r10
    if (--r14 != 0) goto 1b
    [r0+24] = r12
    [r0+28] = r13
    r0 = r6 >> 8
    END m4k_mix

/* PAN applies to each machine plane before they combine. A prepared
 * mono plane has an identically zero machine side, but MOD can still
 * add a separate stereo signal. Keep the tap and both sends in order. */
    .macro FINISH_PLANE mono,sent=0
    .if \sent
    /* Prepared mono, both sends active and no post-VOL tap.
     * Keep the two send cursors and clipping limits in registers. */
    r9 = [r0+52]
    r12 = [r10+0]
    r13 = smax(r8,r15)
    r13 = smin(r13,r14)
    r9 *= r13
    r9 += 64
    r9 >>>= 7
    r12 += r9
    [r10++] = r12
    .else
    r13 = r8
    POST_TAP r13,r14,r15,r12
    .endif
    .if \mono
    .if !\sent
    r14 = 32244
    r15 = -r14
    .endif
    r13_r12 = r4 * r8 (s)
    r13_r12 >>= 15
    r9_r8 = r5 * r8 (s)
    r9_r8 >>= 15
    .else
    r9 = [r0+12]
    r11 = [r0+16]
    r7 += -1
    r13 = r8
    r13_r12 = r9 * r8 (s)
    r13_r12 >>= 15
    r15_r14 = r9 * r10 (s)
    r15_r14 >>= 15
    r12 += r14
    r9_r8 = r11 * r8 (s)
    r9_r8 >>= 15
    r11_r10 = r11 * r10 (s)
    r11_r10 >>= 15
    r8 -= r10
    r14 = 32244
    r15 = -r14
    .endif
    r9 = [r0+56]
    if (r9 == 0) goto 5f
    r13 = [r9++]
    r12 += r13
    r8 -= r13
    [r0+56] = r9
5:
    r8 = smax(r8,r15)
    r8 = smin(r8,r14)
    r12 = smax(r12,r15)
    r12 = smin(r12,r14)
    .if \sent
    r9 = r12 << 8
    [r11+0] = r9
    r9 = r8 << 8
    [r11+64] = r9
    r11 += 4
    .else
    r9 = [r0+44]
    if (r9 == 0) goto 2f
    r11 = r12 << 8
    [r9+0] = r11
    r11 = r8 << 8
    [r9+64] = r11
    r9 += 4
    [r0+44] = r9
2:
    .endif
    r9 = abs(r8)
    r13 = abs(r12)
    r6 = smax(r6,r9)
    r9 = [r0+20]
    r6 = smax(r6,r13)
    r12 *= r9
    r8 *= r9
    r12 >>>= 15
    r8 >>>= 15
    r9 = [r2+0]
    r13 = [r3+0]
    r12 += r9
    r8 += r13
    [r2++] = r12
    [r3++] = r8
    .endm

/* Stereo direct output. Keep the mid/side shifts before the -141 trim
 * and both sets of PAN products separate, even at centre pan. */
    BEGIN m4k_stereo
    r4 = [r0+0]
    r5 = [r0+24]
    r6 = 0
    r7 = 16
    ifs (r4 < 0) goto 6f
1:
    r8 = [r1++]
    r9 = [r5++]
    r10 = r8 - r9
    r8 += r9
    r10 >>>= 1
    r8 >>>= 1
    r11 = -141
    r8 *= r11
    r10 *= r11
    r8 += 2048
    r10 += 2048
    r11 = [r0+4]
    r12 = [r0+8]
    r13 = r4 >>> 4
    r4 += r11
    r8 >>>= 12
    r10 >>>= 12
    r9_r8 = r8 * r13 (s)
    r9_r8 >>= 15
    r11_r10 = r10 * r13 (s)
    r11_r10 >>= 15
    PRE_TAP 32,r8,r13,r14,r15
    PRE_TAP 40,r10,r13,r14,r15
    r9_r8 = r8 * r12 (s)
    r9_r8 >>= 15
    r11_r10 = r10 * r12 (s)
    r11_r10 >>= 15
    FINISH_PLANE 0
    if (r7 != 0) goto 1b
    goto 9f
6:
    if (r5 == 0) goto 6f
1:
    r8 = [r1++]
    r10 = [r5++]
    FINISH_PLANE 0
    if (r7 != 0) goto 1b
    goto 9f
6:
    r4 = [r0+12]
    r5 = [r0+16]
    r9 = [r0+36]
    r10 = [r0+48]
    r11 = [r0+44]
    if (r9 != 0) goto 6f
    if (r10 == 0) goto 6f
    if (r11 == 0) goto 6f
    r14 = 32244
    r15 = -r14
1:
    r8 = [r1++]
    FINISH_PLANE 1,1
    if (--r7 != 0) goto 1b
    goto 9f
6:
1:
    r8 = [r1++]
    FINISH_PLANE 1
    if (--r7 != 0) goto 1b
9:
    r0 = r6
    END m4k_stereo

/* Ensemble LFOs. The second oscillator sees the previous sample of
 * the first, not the current one. Clamp the whole 24.24 state. */
    .section .text.m4k_ens,"ax",@progbits
    BEGIN m4k_ens_lfo
    r5 = [r0+0]
    r7 = [r0+4]
    r4 = 0
    r6 = 0
    r8 = r5
    r9 = r2 << 9
    r10 = 0x7fffff
    r11 = ~r10
    r15 = 16
1:
    [r1+0] = r5
    [r1+64] = r7
    r12 = r7
    r1 += 4
    r7_r6 -= r8 * r9 (s)
    r13 = smax(r7,r11)
    r13 = smin(r13,r10)
    r8 = r5
    r5_r4 += r12 * r9 (s)
    r14 = smax(r5,r11)
    r14 = smin(r14,r10)
    if (r7 == r13) goto 2f
    r6 = r7 >>> 31
    r6 = ~r6
    r7 = r13
2:
    if (r5 == r14) goto 3f
    r4 = r5 >>> 31
    r4 = ~r4
    r5 = r14
3:
    if (--r15 != 0) goto 1b
    [r0+0] = r5
    [r0+4] = r7
    END m4k_ens_lfo

    BEGIN m4k_ens_read
    r3 = 680
    r4 = 16
    r5 = 1023
1:
    r6 = [r1+0]
    r4 += -1
    r7 = r2
    r9_r8 = r6 * r3 (s)
    r10 = r8 & 0xffffff
    r9_r8 >>= 24
    r7 += r8
    r6 = r7 + 1
    r7 = r7 & r5
    r6 = r6 & r5
    r11 = [r0+r7<<2]
    r12 = [r0+r6<<2]
    r2 += 1
    r12 -= r11
    r9_r8 = r12 * r10 (s)
    r9_r8 >>= 24
    r8 += r11
    [r1+0] = r8
    r1 += 4
    if (r4 != 0) goto 1b
    END m4k_ens_read

    BEGIN m4k_ens_mix
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r0 = [r0+16]
    r15 = 16
    r14 = 0x7fffff
1:
    r10 = [r3+0]
    r11 = [r3+64]
    r12 = [r2+0]
    r13 = [r2+64]
    r8 = r10 + r11
    r8 >>>= 1
    [r1+0] = r8
    r1 += 4
    r2 += 4
    r9_r8 = r10 * r4 (s)
    r9_r8 += r12 * r5 (s)
    r9_r8 += r13 * r7 (s)
    r9_r8 >>= 23
    r10 = ~r14
    r8 = smax(r8,r10)
    r8 = smin(r8,r14)
    [r3+0] = r8
    r9_r8 = r11 * r4 (s)
    r9_r8 += r12 * r6 (s)
    r9_r8 += r13 * r0 (s)
    r9_r8 >>= 23
    r8 = smax(r8,r10)
    r8 = smin(r8,r14)
    [r3+64] = r8
    r3 += 4
    if (--r15 != 0) goto 1b
    END m4k_ens_mix

/* FM+ operator. Difference, tone, one sample of level boost. The pole
 * moves by a fraction < 1 towards a clipped word. Even with the low
 * bits carried, the high word stays inside the signed 24-bit interval.
 * Use the entire high register for that word, as in m4k_fmix. */
    .macro SHAPE_STEP boost
    r11 = [r1+0]
    r12 = r11 - r4
    r4 = r11
    r12 = smax(r12,r14)
    r12 = smin(r12,r13)
    r10 = r7
    r12 -= r10
    r12 += r12
    r7_r6 += r12 * r2 (s)
    r11 = r7
    .if \boost
    r9_r8 = r5 * r3 (s)
    r9_r8 >>= 19
    r8 += r10
    r5 = r10
    r8 = smax(r8,r14)
    r8 = smin(r8,r13)
    [r1++] = r8
    .else
    r5 = r10
    [r1++] = r10
    .endif
    .endm
    BEGIN m4k_shape
    r4 = [r0+0]
    r7 = [r0+4]
    r5 = [r0+8]
    r6 = 0
    r2 <<= 8
    r13 = 0x7fffff
    r14 = ~r13
    r15 = 16
    if (r3 != 0) goto 2f
1:
    SHAPE_STEP 0
    SHAPE_STEP 0
    if (--r15 != 0) goto 1b
    goto 3f
2:
    SHAPE_STEP 1
    SHAPE_STEP 1
    if (--r15 != 0) goto 2b
3:
    [r0+0] = r4
    [r0+4] = r7
    [r0+8] = r5
    END m4k_shape

/* Four allpass updates per pair. Old x, y and the clipped first stage
 * stay in registers. Floor(a + p/2^23) = a + floor(p/2^23) for integral a. */
    .macro AP_STEP prev, y, in, k
    r12 = \in - \y
    r14 = \k
    r13_r12 = r12 * r14 (s)
    r13_r12 >>= 23
    r12 += \prev
    \prev = \in
    r12 = smax(r12,r1)
    \y = smin(r12,r15)
    .endm
    BEGIN m4k_decimate
    sp += -8
    [sp+0] = r0
    r3 = r1 + 128
    [sp+4] = r3
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r8 = [r0+16]
    r9 = [r0+20]
    r10 = [r0+24]
    r11 = [r0+28]
    r0 = r1
    r15 = 0x7fffff
    r1 = ~r15
1:
    r3 = [r0+0]
    AP_STEP r4,r8,r3,0x2bc9ca
    r3 = [r0+4]
    AP_STEP r5,r9,r3,0x0cfce3
    AP_STEP r6,r10,r8,0x6f0f12
    AP_STEP r7,r11,r9,0x4e63df
    r12 = r10 + r11
    r12 >>>= 2
    [r2+0] = r12
    r2 += 4
    r0 += 8
    r14 = [sp+4]
    if (r0 != r14) goto 1b
    r0 = [sp+0]
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r6
    [r0+12] = r7
    [r0+16] = r8
    [r0+20] = r9
    [r0+24] = r10
    [r0+28] = r11
    sp += 8
    END m4k_decimate

/* FX-RING: four biquads in place. r4..r7: x2 x1 y2 y1. */
    .section .text.m4k_ap,"ax",@progbits
    .macro RING_AP x2,x1,y2,y1
    r12 = [r1+0]
    r8 = \x1 - \y1
    \y2 = r12 - \y2
    r9_r8 = r8 * r10 (s)
    r9_r8 += \y2 * r11 (s)
    r9_r8 >>= 23
    r8 += \x2
    \x2 = r12
    r8 = smax(r8,r15)
    \y2 = smin(r8,r14)
    [r1++] = \y2
    .endm
    BEGIN m4k_ap
    r3 = 4
    r14 = 0x7fffff
    r15 = ~r14
1:
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r10 = [r2+0]
    r11 = [r2+4]
    r13 = 4
2:
    .rept 2
    RING_AP r4,r5,r6,r7
    RING_AP r5,r4,r7,r6
    .endr
    if (--r13 != 0) goto 2b
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r6
    [r0+12] = r7
    r0 += 16
    r1 += -64
    r2 += 8
    if (--r3 != 0) goto 1b
    END m4k_ap

/* VO-6: ramped resonator. The parallel bank adds the unbounded MAC
 * to the output. Only the feedback state itself uses the clipped word. */
    .section .text.m4k_vo,"ax",@progbits
    BEGIN m4k_follow
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r3 = 16
    r13 = 0x7fffff
    r14 = ~r13
1:
    r12 = [r2+0]
    r9_r8 = r5_r4
    r9_r8 >>= 24
    r10 = smax(r8,r14)
    r10 = smin(r10,r13)
    r9_r8 = r7_r6
    r9_r8 >>= 24
    r11 = smax(r8,r14)
    r11 = smin(r11,r13)
    r11 = r10 - r11
    r15 = r12 + r12
    r5_r4 += r12 * r15 (s)
    r5_r4 -= r10 * r1 (s)
    r7_r6 += r11 * r1 (s)
    r9_r8 = r5_r4
    r9_r8 = r7_r6
    r2 += 4
    if (--r3 != 0) goto 1b
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r6
    [r0+12] = r7
    END m4k_follow

/* Vowel level x 4096 wraps at bit 56 before adding the consonant.
 * Test the high word on the sum before discarding the fractional bits. */
    BEGIN m4k_vgain
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r0 = [r0+16]
    r13 = 0x7fffff
    r14 = ~r13
    r15 = 16
1:
    r10 = [r1+0]
    r11 = r4 >>> 4
    r1 += 4
    r9_r8 = r10 * r11 (s)
    r9_r8 <<= 13
    r9 <<= 8
    r9 >>>= 8
    if (r0 == 0) goto 2f
    r10 = [r2+0]
    r12 = r5 >>> 4
    r2 += 4
    r11_r10 = r10 * r0 (s)
    r11_r10 >>= 23
    r10 = smax(r10,r14)
    r10 = smin(r10,r13)
    r12 += r12
    r9_r8 += r10 * r12 (s)
2:
    r10 = r9 + 0x8000
    if (r10 < 65536) goto 3f
    r8 = r9 >>> 31
    r8 ^= r13
    goto 4f
3:
    r9_r8 >>= 24
4:
    [r3+0] = r8
    r3 += 4
    r4 += r6
    r5 += r7
    if (--r15 != 0) goto 1b
    END m4k_vgain

    BEGIN m4k_formant
    sp += -8
    [sp+0] = r0
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r1+0]
    r7 = [r1+4]
    r10 = [r1+8]
    r11 = [r1+12]
    r12 = [r1+16]
    r0 = [r1+20]
    [sp+4] = r0
    r13 = 0x7fffff
    r14 = ~r13
    r15 = 16
1:
    r0 = [r2+0]
    r1 = r6 >>> 4
    r6 += r10
    r9_r8 = r0 * r1 (s)
    r9_r8 -= r5 * r12 (s)
    r1 = r7 >>> 4
    r1 += r1
    r9_r8 -= r4 * r1 (s)
    r9_r8 >>= 23
    r0 = [sp+4]
    r7 += r11
    r5 = r4
    r4 = smax(r8,r14)
    r4 = smin(r4,r13)
    if (r0 == 0) goto 2f
    r1 = [r3+0]
    r8 += r1
    r8 = smax(r8,r14)
    r8 = smin(r8,r13)
    [r3+0] = r8
    goto 3f
2:
    [r3+0] = r4
3:
    r2 += 4
    r3 += 4
    if (--r15 != 0) goto 1b
    r0 = [sp+0]
    [r0+0] = r4
    [r0+4] = r5
    sp += 8
    END m4k_formant

/* VO-6: consonant and output filters. Five signed products, one shift. */
    BEGIN m4k_bq
    sp += -8
    [sp+0] = r0
    r4 = [r0+0]
    r5 = [r0+4]
    r6 = [r0+8]
    r7 = [r0+12]
    r10 = [r1+0]
    r11 = [r1+4]
    r12 = [r1+8]
    r13 = [r1+12]
    r14 = [r1+16]
    r1 = 0x7fffff
    r15 = 16
1:
    r0 = [r2+0]
    r2 += 4
    r15 += -1
    r9_r8 = r0 * r10 (s)
    r9_r8 += r4 * r11 (s)
    r9_r8 += r5 * r12 (s)
    r9_r8 -= r6 * r13 (s)
    r9_r8 -= r7 * r14 (s)
    r9_r8 >>= 22
    r9 = ~r1
    r5 = r4
    r4 = r0
    r7 = r6
    r6 = smax(r8,r9)
    r6 = smin(r6,r1)
    [r3+0] = r6
    r3 += 4
    if (r15 != 0) goto 1b
    r0 = [sp+0]
    [r0+0] = r4
    [r0+4] = r5
    [r0+8] = r6
    [r0+12] = r7
    sp += 8
    END m4k_bq

/* Q23 MM gain ramps. Both kernels consume each wide product before
 * the next load. Keep the low 24 input bits until the AMP multiply. */
    .section .text.m4k_mmlevel,"ax",@progbits
    BEGIN m4k_amp24
    r4 = -0x800000
    r5 = ~r4
    r6 = 16
1:
    r7 = [r0+0]
    r10 = [r1++]
    r7 = r7 & 0xffffff
    r11 = r2 >>> 4
    r9_r8 = r7 * r11 (s)
    r9_r8 >>>= 24
    r9_r8 += r10 * r11 (s)
    r8 = r9_r8 >>> 19
    r2 += r3
    r8 = smax(r8,r4)
    r8 = smin(r8,r5)
    [r0++] = r8
    if (--r6 != 0) goto 1b
    END m4k_amp24

/* LEVEL. Accumulate the two words before the wide multiply, then
 * truncate and saturate once. step is per 16 samples. */
    BEGIN m4k_level24
    r4 = -0x800000
    r5 = ~r4
    r6 = 16
    r7 = [r3+0]
    r14 = [r3+4]
    r15 = [r3+8]
1:
    r10 = [r2+0]
    r11 = [r2+64]
    if (r15 != 0) {
        r12 = [r0+0]
        r13 = [r1+0]
        r10 += r12
        r11 += r13
    }
    r12 = r7 >>> 4
    r7 += r14
    r9_r8 = r10 * r12 (s)
    r10 = r9_r8 >>> 23
    r9_r8 = r11 * r12 (s)
    r11 = r9_r8 >>> 23
    r10 = smax(r10,r4)
    r11 = smax(r11,r4)
    r10 = smin(r10,r5)
    r11 = smin(r11,r5)
    [r0++] = r10
    [r1++] = r11
    r2 += 4
    if (--r6 != 0) goto 1b
    END m4k_level24
