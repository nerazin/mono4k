/* SPDX-License-Identifier: GPL-3.0-only */
/* Check the FM-1's unrolled stereo USB filter against a scalar convolution.
 * Only call the ring producer. No USB registers or timer on the host. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define HALF_FRAMES 256u
#define FELUCCA_UAC 1
#define RING_PUBLISH() ((void)0)
void fm1_delay_ms(unsigned ms);
static unsigned fm1_ticks(void) { return 0x9876u << 10; }
#include "../firmware/fm1/src/usb.c"

static int32_t sample(int rail)
{
    static uint32_t v = 7919u;
    v ^= v << 13;
    v ^= v >> 17;
    v ^= v << 5;
    return rail ? (v & 1 ? 32767 : -32768) : (int16_t)v;
}

static uint16_t channel(const int16_t *history, unsigned phase)
{
    const int reverse = phase >= UAC_FIR_L / 2;
    const int16_t *taps = UAC_FIR[reverse ? UAC_FIR_L - 1 - phase : phase];
    int64_t acc = 1 << (UAC_FIR_Q - 1);
    for (unsigned j = 0; j < UAC_FIR_N; j++)
        acc += history[j] * taps[reverse ? UAC_FIR_N - 1 - j : j];
    acc >>= UAC_FIR_Q;
    return (uint16_t)(acc > 32767 ? 32767 : acc < -32768 ? -32768 : acc);
}

int main(void)
{
    midi_in_rt(0xf8);
    midi_in_rt(0xfc);
    assert(mi_w == 2 && midi_in_q[0] == 0x9876f80fu && midi_in_q[1] == 0x0000fc0fu);
    /* Start near the counter wrap. Keep a linear reference history across
     * blocks, including the last 11 inputs from the previous call. */
    int16_t history[2][UAC_FIR_N] = {{0}};
    int32_t in[64];
    uint32_t frames = 0;
    ua_r = ua_w = UINT32_MAX - 127;
    for (unsigned block = 0; block < 65536; block++) {
        uint32_t phase = block % UAC_FIR_L;
        rs.ph = phase;
        for (unsigned i = 0; i < 64; i++) in[i] = sample(block % 7 == 0);
        uac_tap48(in, 32);
        for (unsigned i = 0; i < 32; i++) {
            for (unsigned side = 0; side < 2; side++) {
                int16_t *h = history[side];
                memmove(h, h + 1, (UAC_FIR_N - 1) * sizeof(*h));
                h[UAC_FIR_N - 1] = (int16_t)in[2 * i + side];
            }
            while (phase < UAC_FIR_L) {
                uint32_t expect = channel(history[0], phase) | (uint32_t)channel(history[1], phase) << 16;
                assert(ua_r != ua_w && ua_ring[ua_r % UA_N] == expect);
                ua_r++;
                frames++;
                phase += UAC_FIR_M;
            }
            phase -= UAC_FIR_L;
        }
        assert(ua_r == ua_w && !uac.overruns && rs.ph == phase && rs.w == 32 * (block + 1));
    }
    printf("  FM-1 USB 48 kHz matched on %u stereo frames across %u phases\n", frames, UAC_FIR_L);
    return 0;
}
