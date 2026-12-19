/* SPDX-License-Identifier: GPL-3.0-only */
/* The tables of firmware/src/m2k_mm.c (the Monomachine's own machines), from their formulas:
 *   cc -O2 -o build/gen_mm tools/gen_mm.c -lm && build/gen_mm > firmware/gen/m2k_mm_tables.h
 * Each is the table the Monomachine's OS 1.32B holds, word for word, rebuilt from a formula and a short list of the
 * entries where its own rounding went the other way (as the mono-*-clap cores build them at start-up: here once, on
 * the host, since the firmware has no floats). No word of the OS is copied. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* entries of the pitch table where the OS's is one LSB under the formula */
static const uint32_t exp_low[64] = {
    0x00000001, 0x00000000, 0x00000000, 0x00008040, 0x00000000, 0x00000000, 0x40012004, 0x00000080,
    0x80004000, 0x00000000, 0x28000408, 0x06100000, 0x00000000, 0x00000006, 0x00200000, 0x02003018,
    0x00000000, 0x9000460c, 0x00000090, 0x01410002, 0x01810480, 0x00004800, 0x82000500, 0x00868020,
    0x41080610, 0x4a142004, 0x18018004, 0x20002800, 0x30010000, 0x22062492, 0x00502844, 0x00042db1,
    0x00140804, 0x30440014, 0x40235104, 0x02002448, 0x24370104, 0x40506120, 0x88610a22, 0x801a00b0,
    0x0c0c209d, 0x0c21210c, 0x2a418020, 0xc1048884, 0xe974ba59, 0x11082820, 0x83416318, 0x5208260c,
    0x2c84208a, 0x42638174, 0x205e8410, 0x0228a101, 0x0828a040, 0xa1097d08, 0xd6c79050, 0xc429d423,
    0x444d8846, 0x220afd63, 0x24fd40d8, 0xa80880ac, 0x04983580, 0x0364f9ac, 0x1b6c0653, 0x980c94c7
};

static void put(const char *name, const char *what, const int32_t *t, int n)
{
    printf("/* %s */\nstatic const int32_t %s[%d] = {", what, name, n);
    for (int i = 0; i < n; i++) printf("%s%ld,", i % 8 ? " " : "\n    ", (long)t[i]);
    printf("\n};\n\n");
}

/* a table read once a block or less, three bytes a word, low first (m2k_mm.c's mm_t3): the FM-1's flash is short */
static void put3(const char *name, const char *what, const int32_t *t, int n)
{
    printf("/* %s (24 bits a word, packed) */\nstatic const uint8_t %s[3 * %d] = {", what, name, n);
    for (int i = 0; i < n; i++) {
        if (t[i] < -0x800000 || t[i] > 0x7fffff) { fprintf(stderr, "%s[%d] is not 24 bits\n", name, i); exit(1); }
        printf("%s%u,%u,%u,", i % 8 ? " " : "\n    ", (unsigned)(t[i] & 255), (unsigned)(t[i] >> 8 & 255), (unsigned)(t[i] >> 16 & 255));
    }
    printf("\n};\n\n");
}

int main(void)
{
    static int32_t sine[0x2000], ex[0x800], tone[128], decay[129], leak[256], dc[1600], detune[4 * 129], interval[2 * 128];
    static int32_t vcos[1556], vgain[4 * 1568], vlog[256], fast[128], slow[128];
    /* sin(k pi / 4096): the boot code's 48-bit recurrence */
    const int32_t c1 = 0x7ffffd, c0 = 0x885869;                 /* round(cos(pi/4096) x 2^47) */
    const int64_t top = ((int64_t)1 << 47) - 1;
    int64_t prev = 0, cur = ((int64_t)0x1921 << 24) | 0xfb2aed;   /* round(sin(pi/4096) x 2^47) */
    sine[0] = 0;
    sine[1] = 0x1921;
    for (int k = 2; k < 0x2000; k++) {
        const int32_t s1 = (int32_t)(cur >> 24), s0 = (int32_t)(cur & 0xffffff);
        int64_t a = (int64_t)c0 * s0 * 2;
        a = (a >> 24) + (int64_t)c1 * s0 * 2;
        a += (int64_t)s1 * c0 * 2;
        a = (a >> 24) + (int64_t)c1 * s1 * 2;
        int64_t next = a * 2 - prev;
        next = next > top ? top : next < -top - 1 ? -top - 1 : next;
        sine[k] = (int32_t)(next >> 24);
        prev = cur;
        cur = next;
    }
    /* 2^(22 + k/2048): pitch to frequency */
    for (int k = 0; k < 0x800; k++)
        ex[k] = (int32_t)floor(exp2(22 + k / 2048.0)) - (int32_t)(exp_low[k >> 5] >> (k & 31) & 1);
    /* FM+'s TONE: the one-pole that puts two of them 3 dB down at 10 Hz x 2000^(k/128) */
    const double m = sqrt(2.0) - 1.0, pi = 3.14159265358979323846;
    for (int k = 0; k < 128; k++) {
        const double c = 1.0 - cos(2.0 * pi * 10.0 * pow(2000.0, k / 128.0) / 44100.0);
        tone[k] = (int32_t)floor((sqrt(c * c + 2.0 * c * m) - c) / m * 8388608.0 + 0.5);
    }
    tone[50] += 1; tone[70] += 1; tone[99] -= 1;
    /* a decay's factor a block (negative): 60 dB in 64 x e^(c k) blocks; 127 holds, the word after the table is 1 */
    for (int k = 0; k < 127; k++)
        decay[k] = -(int32_t)floor(8388608.0 * pow(10.0, -3.0 / 64 * exp(-0.06730291836 * k)) + 0.5);
    decay[127] = -0x800000;
    decay[128] = 1;

    /* SWAVE: the integrator's leak by pitch, 1 - e^(-2 pi f / 44100), f from 4 Hz over 12.5 octaves */
    for (int k = 0; k < 256; k++)
        leak[k] = (int32_t)floor((1 - exp(-2 * pi * 4.003922 * pow(2, 12.5 * k / 255) / 44100)) * 8388608 + 0.5);
    static const short high[] = {191, 193, 210, 225, 232};      /* one LSB higher in the OS's */
    for (unsigned i = 0; i < sizeof high / sizeof high[0]; i++) leak[high[i]] += 1;
    /* its DC blocker by pitch: the one-pole formula at A4 - 83 semitones x 2^(k/128) */
    for (int k = 0; k < 1600; k++) {
        const double c = 1 - cos(2 * pi * 440 * pow(2, -83 / 12.0 + k / 128.0) / 44100);
        dc[k] = (int32_t)floor((sqrt(c * c + 2 * c * m) - c) / m * 8388608 + 0.5);
    }
    /* SAW's detune by UNIW, x 2^22: period x (1 + k/4096), frequency / that, period x (1 - k/4096), frequency / that;
     * the last word (UNIW rounding to 128) reads the table after it */
    for (int k = 0; k < 128; k++) {
        detune[k] = 0x400000 + 1024 * k;
        detune[129 + k] = (int32_t)floor(17179869184.0 / (4096 + k) + 0.5);
        detune[258 + k] = 0x400000 - 1024 * k;
        detune[387 + k] = (int32_t)floor(17179869184.0 / (4096 - k) + 0.5);
    }
    detune[128] = detune[129 + 128] = detune[258 + 128] = 0x400000;
    detune[387 + 128] = 0x00d008;
    /* ENS's intervals by PCHx, x 2^21, period then frequency: semitones, or a just ratio; and the values each takes */
    static const struct { signed char semi, num, den, run; } steps[33] = {
        {-12, 0, 0, 2}, {-11, 0, 0, 4}, {-10, 0, 0, 4}, {-9, 0, 0, 4}, {-8, 0, 0, 4}, {0, 2, 3, 4}, {-7, 0, 0, 4},
        {-6, 0, 0, 4}, {-5, 0, 0, 3}, {0, 3, 4, 4}, {-4, 0, 0, 4}, {0, 4, 5, 4}, {0, 5, 6, 4}, {-3, 0, 0, 4},
        {-2, 0, 0, 4}, {-1, 0, 0, 4}, {0, 0, 0, 3}, {1, 0, 0, 4}, {2, 0, 0, 4}, {3, 0, 0, 4}, {0, 6, 5, 4},
        {0, 5, 4, 4}, {4, 0, 0, 4}, {0, 4, 3, 4}, {5, 0, 0, 3}, {6, 0, 0, 4}, {7, 0, 0, 4}, {0, 3, 2, 4},
        {8, 0, 0, 4}, {9, 0, 0, 4}, {10, 0, 0, 4}, {11, 0, 0, 4}, {12, 0, 0, 5}
    };
    for (int q = 0, k = 0; q < 33; q++) {
        const double r = steps[q].num ? (double)steps[q].num / steps[q].den : exp2(steps[q].semi / 12.0);
        for (int n = 0; n < steps[q].run; n++, k++) {
            interval[k] = (int32_t)floor(2097152.0 / r + 0.5);
            interval[128 + k] = (int32_t)floor(2097152.0 * r + 0.5);
        }
    }

    /* VO-6's formants on the track filter's axis (128 steps an octave, step 1024 = 932.33 Hz, at 88.2 kHz): the
     * cosines from its step 139 on, and each resonator's input gain: a two-pole of 50, 75, 100 and 150 Hz whose peak
     * sits at the asked frequency, scaled to a noise gain of 1 */
    for (int i = 0; i < 1556; i++) {
        const double r = rint(cos(2 * pi * 440 * pow(2, 13 / 12.0 + (i + 139 - 1024) / 128.0) / 88200) * 8388608.0);
        vcos[i] = r > 0x7fffff ? 0x7fffff : (int32_t)r;
    }
    vcos[1396 - 139] += 1;                                       /* the OS's rounds this one the other way */
    static const double band[4] = {50, 75, 100, 150};
    for (int k = 0; k < 4; k++) {
        const double r2 = exp(-2 * pi * band[k] / 44100), pole = 2 * r2 / (1 + r2);
        for (int i = 0; i < 1568; i++) {
            const double w = 2 * pi * 440 * pow(2, 13 / 12.0 + (i + 128 * 13 / 12.0 - 1024) / 128.0) / 88200;
            const double c = 2 * pole * cos(w);
            vgain[k * 1568 + i] = (int32_t)floor(sqrt((1 - r2) * ((1 + r2) * (1 + r2) - c * c) / (1 + r2)) * 8388608.0 + 0.5);
        }
    }
    vgain[2 * 1568 + 1487] -= 1;                                 /* the OS's is one lower here */
    /* and its level follower's logarithm (FX-DYNAMIX's too) */
    for (int i = 0; i < 256; i++) vlog[i] = (int32_t)floor(log2(512.0 / (257 + i)) * 16777216.0);
    /* FX-DYNAMIX's one-poles, to -20 dB in t: the fast (ATK, RMS) 0.25 ms x 200^(k/128), the slow (REL) 2.5 ms x 60^(k/128) */
    for (int k = 0; k < 128; k++) {
        fast[k] = (int32_t)lround((1 - exp(-log(10.0) / (44100 * 0.00025 * pow(200, k / 128.0)))) * 8388608);
        slow[k] = (int32_t)lround((1 - exp(-log(10.0) / (44100 * 0.0025 * pow(60, k / 128.0)))) * 8388608);
    }

    printf("/* SPDX-License-Identifier: GPL-3.0-only */\n/* generated by tools/gen_mm.c: do not edit */\n\n");
    put("MM_SINE", "sin(k pi / 4096), 24-bit", sine, 0x2000);
    put3("MM_EXP", "2^(22 + k / 2048)", ex, 0x800);
    put("MM_TONE", "FM+'s TONE: a one-pole's coefficient", tone, 128);
    put("MM_DECAY", "minus a decay's factor a block", decay, 129);
    put("MM_LEAK", "SWAVE: the integrator's leak by pitch", leak, 256);
    put3("MM_DC", "SWAVE: the DC blocker by pitch", dc, 1600);
    put3("MM_DETUNE", "SWAV-SAW's detune by UNIW, four rows of 129", detune, 4 * 129);
    put("MM_INTERVAL", "SWAV-ENS's intervals by PCHx: periods, then frequencies", interval, 2 * 128);
    put3("MM_VCOS", "VO-6: the formants' cosines, the track filter's from its step 139", vcos, 1556);
    put3("MM_VGAIN", "VO-6: the four resonators' input gains by frequency, four rows of 1568", vgain, 4 * 1568);
    put("MM_VLOG", "VO-6 and FX-DYNAMIX: log2(512 / (257 + i)) x 2^24", vlog, 256);
    put("MM_FAST", "FX-DYNAMIX: ATK's and RMS's one-pole", fast, 128);
    put("MM_SLOW", "FX-DYNAMIX: REL's one-pole", slow, 128);
    return 0;
}
