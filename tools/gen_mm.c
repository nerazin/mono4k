/* SPDX-License-Identifier: GPL-3.0-only */
/* The tables of firmware/src/m2k_mm.c (the Monomachine's own machines), from their formulas:
 *   cc -O2 -o build/gen_mm tools/gen_mm.c -lm && build/gen_mm > firmware/gen/m2k_mm_tables.h
 * The original machine curves are rebuilt from a formula and a short list of the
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

static void put8(const char *name, const char *what, const int *t, int n, int bits)
{
    printf("/* %s */\nstatic const uint%d_t %s[%d] = {", what, bits, name, n);
    for (int i = 0; i < n; i++) printf("%s%d,", i % 16 ? " " : "\n    ", t[i]);
    printf("\n};\n\n");
}
static int knob(double v) { return v < 0 ? 0 : v > 127 ? 127 : (int)floor(v + 0.5); }

static int32_t fraction(double x)
{
    const double v = rint(8388608.0 * x);
    return v > 0x7fffff ? 0x7fffff : (int32_t)v;
}

static double omega(int step)
{
    return 2 * 3.14159265358979323846 * 440 * pow(2, 13 / 12.0 + (step - 1024) / 128.0) / 88200;
}

static void filter_tables(void)
{
    /* 128 steps per octave at twice the sample rate. VO-6 uses these same cosines from 139 up. */
    int32_t c[1728], s[1608], pole[1728], radius[2240], width[1200];
    for (int i = 0; i < 1728; i++) {
        const double w = omega(i), a = 1 - cos(w), m = sqrt(2.0) - 1;
        c[i] = fraction(cos(w));
        if (i < 1608) s[i] = (int32_t)rint(8388607 * sin(w));
        pole[i] = fraction((sqrt(a * a + 2 * a * m) - a) / m);
    }
    c[1396]++;                         /* opposite rounding */
    /* Radius is limited after interpolation. Below -639 both neighbours already exceed the limit. */
    for (int i = -639; i <= 1600; i++) radius[i + 639] = fraction(exp(-omega(i) / 1.1));
    if (radius[1] < 0x7fffa4) exit(1);
    for (int i = 0; i < 1200; i++) width[i] = fraction(tan(0.25538075778 * omega(i + 527)));
    /* The current link map has room for word addressing. No variable-length
     * difference decode while the envelope sweeps the cutoff or the formants. */
    put("MM_FCOS", "Filter / VO-6 cosine", c, 1728);
    put("MM_FSIN", "Filter sine", s, 1608);
    put("MM_FPOLE", "Smoothing and DC pole", pole, 1728);
    put("MM_FRAD", "Pole radius", radius, 2240);
    put("MM_EQW", "Equalizer width", width, 1200);

    int32_t drive[256], comp[58], cut[64], dry[128], ap[128];
    for (int i = 0; i < 256; i++)
        drive[i] = fraction(exp(-0.09531018589 - 0.0388485254 * (255 - i)));
    for (int i = 0; i < 58; i++) {
        const double p = 1 + 60.6867447 * (i / 256.0) * (i / 256.0);
        comp[i] = fraction(fmax(sqrt(0.125), fmax(1 / p, 1 / sqrt(2 * p))));
    }
    comp[2]--; comp[4]++; comp[6]--; comp[8]--; comp[11]++; comp[12]++;
    comp[19]++; comp[20]++; comp[21]++; comp[29]--; comp[56]++;
    for (int i = 0; i < 128; i++) {
        const double x = pow(2, 5.0 * (i - 63) / 64), h = (x - 1) * (i < 63 ? 0.5 : 1);
        if (i < 64) cut[i] = fraction(x);
        dry[i] = (int32_t)rint(61589.173 * (1 + h));
        ap[i] = (int32_t)rint(-61589.173 * h);
    }
    put3("MM_FDRIVE", "DIST gain before the low-pass", drive, 256);
    put3("MM_FCOMP", "DIST compensation after the clip, constant from 57", comp, 58);
    put3("MM_EQCUT", "EQ cut, unity from 63", cut, 64);
    put3("MM_EQDRY", "EQ direct gain", dry, 128);
    put3("MM_EQAP", "EQ all-pass gain", ap, 128);
}


/* SID: lift the two biquads and the pole through eleven updates. Each
 * column is one basis vector (old pair or one oscillator sample).
 * The final two columns are the same response to a constant and a
 * unit ramp, for a run with no wrap or pulse edge. Q28, not OS data. */
static void sid_lift(void)
{
    const int a[] = {-2 * 0x3ef3c2, -2 * 0x3cd5c5, 0};
    const int b[] = {2 * 0x7d0cc8, 2 * 0x7bff5c, 2 * 0x3dd1a1};
    int32_t k[5 * 15];
    for (int r = 0; r < 5; r++) {
        int32_t *p = k + r * 15;
        p[13] = p[14] = 0;
        for (int j = 0; j < 13; j++) {
            double u = j == 0, v = j == 1;
            for (int t = 0; t < 11; t++) {
                double y = (a[r / 2] * u + b[r / 2] * v + (j == t + 2 ? 0x6186 : 0)) / 8388608.0;
                u = v; v = y;
            }
            p[j] = (int32_t)llround((r == 0 || r == 2 ? u : v) * 268435456.0);
            if (j >= 2) { p[13] += p[j]; p[14] += p[j] * (j - 2); }
        }
    }
    put("MM_SID_LIFT", "SID: eleven steps, five states x 15 weights, Q28", k, 5 * 15);
}

/* Bits of the folded triangle pull each other low. Approximate the threshold
 * on each output wire by a weighted sum of the 11 varying bits and pairs one
 * or two wires apart. The halves have slightly different thresholds. Fit
 * coefficients only, no sample exceptions. This is not a copy of MIXED. */
static void sid_waves(void)
{
    int8_t wave[4096];
    static const int16_t w[8][32] = {
        /* bias, fall, 11 bit weights, 10 adjacent pairs, 9 pairs at distance two */
        {-143,0,20,24,16,0,17,16,16,17,22,21,21},
        {-919,-2,89,97,111,113,0,146,156,134,143,118,129},
        {-1186,14,42,91,169,193,82,0,86,115,132,150,185,48,-13,-20,23,101,78,78,69,37,33},
        {-1190,12,103,107,108,171,166,86,0,111,205,195,176,-35,36,-15,-35,53,86,110,27,-1,27},
        {-1196,12,90,86,115,132,185,99,105,0,112,104,199,-5,22,10,18,-21,13,112,115,35,52,8,27,0,-6,-14,106,9,92,12},
        {-1200,5,70,80,94,108,140,150,131,142,0,143,135,28,22,12,20,42,0,-24,142,143,34,25,9,8,27,-17,10,131,-1,135},
        {-1200,4,77,100,100,134,166,170,196,140,137,0,178,22,15,21,-1,17,30,9,6,137,178,15,3,9,17,-1,-8,32,140,54},
        {-1200,7,100,97,128,136,169,192,238,252,157,189,0,32,13,35,8,12,13,27,31,72,189,-3,4,9,16,11,10,0,37,157}
    };
    for (unsigned i = 0; i < 2048; i++) {
        unsigned mask = i | ((i & (i >> 1)) << 11) | ((i & (i >> 2)) << 21);
        int a = 0, b = 0;
        for (int j = 0; j < 8; j++) if (i & (8u << j)) {
            int v = w[j][0];
            for (unsigned m = mask; m; m &= m - 1) v += w[j][2 + __builtin_ctz(m)];
            if (v >= 0) a |= 1 << j;
            if (v + w[j][1] >= 0) b |= 1 << j;
        }
        wave[i] = (int8_t)a;
        wave[4095 - i] = (int8_t)b;
    }
    puts("/* SID-6581: fitted weighted-bit model, signed bytes */");
    printf("static const int8_t MM_SID_WAVE[4096] = {");
    for (int i = 0; i < 4096; i++) printf("%s%d,", i % 32 ? " " : "\n    ", wave[i]);
    printf("\n};\n\n");
}

int main(void)
{
    static int32_t sine[0x2001], ex[0x800], tone[128], decay[129], leak[256], dc[1600], detune[4 * 129], interval[2 * 128];
    static int32_t vgain[4 * 1568], vlog[256], fast[128], slow[128], attack[128];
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
    /* the amp envelope's rise a block by ATK: 0.5 e^(-c k), to six decimals */
    for (int k = 0; k < 128; k++) {
        const int64_t micro = (int64_t)floor(5e5 * exp(-0.08354855518 * k) + 0.5);
        attack[k] = (int32_t)((micro * 8388608 + 500000) / 1000000);
    }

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

    /* VO-6 resonator gains for 50, 75, 100 and 150 Hz bands, scaled to a noise gain of 1. */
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

    /* MONO2K's FX-DYNMX page to the Monomachine's (a pattern or a sound saved before MONO4K's, m2k_factory.c's
     * dyn_m4k): each knob to the one that does the nearest to what MONO2K's did.
     * ATK, REL: MONO2K's time constants 0.1 ms x 2000^(v/127) and 5 ms x 600^(v/127); the unit's times to -20 dB
     * 0.25 ms x 200^(k/128) and 2.5 ms x 60^(k/128) (its longest release 150 ms: MONO2K's past it stop there).
     * THRS: MONO2K's -60 .. 0 dB of its 16 bits' peak, 12 dB lower in the unit's 24 as the input is handed over (INP
     * below), and 3 dB lower again: the unit's reads the mean power, a sine's 3 dB under its peak (measured on both,
     * a held sine: within 2.3 dB over six settings; a sound all spikes, a saw's resets, the unit's squeezes less than
     * MONO2K's did, by up to 12 dB); the unit's -75.26 dB + 0.5644 a step. RAT: MONO2K's 1 - 1/ratio (1 .. 20:1, a limiter at 127) as the unit's
     * 0.996 RAT / 128. GAIN: MONO2K's 24 dB over the knob as the unit's 1 + 255 (GAIN / 128)^2. RMS: MONO2K's read a block at a time
     * (its peak, to its RMS at 127) and smoothed in its attack and release; the unit's detector as it is at 0 follows a
     * bass note's every half cycle, so 64 (3.5 ms) to 90 (10 ms).
     * INP: MONO2K's took the track before at INP / 100 in its 16 bits; MONO4K hands the unit's the same signal x 256,
     * each side at a centre pan's 0.7071, and the unit takes it x 4 (INP / 128)^2: the same level into the chain after
     * it (a 64th of the 24 bits) is 4 (INP / 128)^2 = 64 old / (100 x 256 x 0.7071) */
    static int c_atk[128], c_rel[128], c_thr[128], c_rat[128], c_gain[128], c_rms[128], c_inp[128];
    for (int v = 0; v < 128; v++) {
        c_atk[v] = knob(128 * log(0.1 * pow(2000, v / 127.0) * log(10.0) / 0.25) / log(200.0));
        c_rel[v] = knob(128 * log(5 * pow(600, v / 127.0) * log(10.0) / 2.5) / log(60.0));
        c_thr[v] = knob((-60 + 60 * v / 127.0 - 20 * log10(4.0) - 10 * log10(2.0) + 25 * 10 * log10(2.0)) / (24 / 128.0 * 10 * log10(2.0)));
        const double k = v == 127 ? 1 : 1 - 1 / (1 + 19 * pow(v / 126.0, 1.5));
        c_rat[v] = knob(128 * k / (2 * 0x3fc000 / 8388608.0));
        c_gain[v] = knob(128 * sqrt((pow(2, v * 1020 / (127.0 * 256)) - 1) / 255));
        c_rms[v] = knob(64 + 26 * v / 127.0);
        c_inp[v] = knob(128 * sqrt(64 * v / (100 * 256 * 0.70710678 * 4)));
    }

    printf("/* SPDX-License-Identifier: GPL-3.0-only */\n/* generated by tools/gen_mm.c: do not edit */\n\n");
    /* The track delay and FX-CHORUS share TONE's first 128 pole coefficients.
     * The delay's anti-alias pole is indexed by the line clock, 0 to 128. */
    int32_t aa[129], inv[128];
    for (int k = 0; k <= 128; k++) {
        const double f = 20000.0 * (k + 1) / 129.0;
        const double c = 1.0 - cos(2.0 * pi * f / 44100.0);
        aa[k] = (int32_t)floor((sqrt(c * c + 2.0 * c * m) - c) / m * 8388608.0 + 0.5);
        if (k < 128) inv[k] = (int32_t)ceil(8388607.0 / (k + 1) - 0.5);
    }
    aa[20]--; aa[32]++; aa[33]--; aa[70]--; aa[90]--; aa[119]++;
    inv[34]++; inv[91]--; inv[93]++; inv[96]++; inv[104]++; inv[116]++;
    put("MM_DL_AA", "Delay anti-alias pole by line rate", aa, 129);
    put("MM_DL_INV", "Delay reciprocal by DTIM", inv, 128);
    sid_lift();
    sid_waves();
    /* The former triangle rate in Hz to the new oscillator, and the old wet filter's pole to
     * the nearest feedback pole. The top of either old knob can exceed the new one's range. */
    int ch_spd[128], ch_cut[128], ch_wet[128];
    for (int v = 0; v < 128; v++) {
        const double hz = 0.05 * pow(160, v / 127.0), max_hz = (44100.0 * 0x956 / 8388608.0) / (2 * pi);
        ch_spd[v] = knob(128 * sqrt(hz / max_hz));
        const double f = 1370 * pow(1.61, (v >> 1) / 8.0);
        const double lp = (1 - exp(-2 * pi * f / 44100)) * 8388608.0;
        int k = 0;
        while (k < 127 && tone[k] + tone[k + 1] < 2 * lp) k++;
        ch_cut[v] = k;
        /* Relative rms for uncorrelated taps. The old stereo signal was the mean of two
         * at centre pan plus their half-difference at full gain times WID. Now each ear
         * gets the mean of three at centre pan. The feedback-dependent gain is separate. */
        const double w = v / 127.0;
        ch_wet[v] = (int)lround(256 * sqrt(2.0 / (3.0 * (1 + 2 * w * w))));
    }
    put8("MM_CHC_WET", "FX-CHORUS: relative wet level at the former WID, Q8", ch_wet, 128, 8);
    put8("MM_CHC_SPD", "FX-CHORUS: former SPD to the new rate", ch_spd, 128, 8);
    put8("MM_CHC_LP", "FX-CHORUS: former LP to the new cutoff", ch_cut, 128, 8);
    sine[0x2000] = sine[0];           /* contiguous interpolation through the phase wrap */
    put("MM_SINE", "sin(k pi / 4096), 24-bit with guard word", sine, 0x2001);
    put("MM_EXP", "2^(22 + k / 2048)", ex, 0x800);
    put("MM_TONE", "FM+'s TONE: a one-pole's coefficient", tone, 128);
    put("MM_DECAY", "minus a decay's factor a block", decay, 129);
    put("MM_ATTACK", "the amp envelope's rise a block by ATK", attack, 128);
    put("MM_LEAK", "SWAVE: the integrator's leak by pitch", leak, 256);
    put3("MM_DC", "SWAVE: the DC blocker by pitch", dc, 1600);
    put3("MM_DETUNE", "SWAV-SAW's detune by UNIW, four rows of 129", detune, 4 * 129);
    put("MM_INTERVAL", "SWAV-ENS's intervals by PCHx: periods, then frequencies", interval, 2 * 128);
    filter_tables();
    put3("MM_VGAIN", "VO-6: the four resonators' input gains by frequency, four rows of 1568", vgain, 4 * 1568);
    put("MM_VLOG", "VO-6 and FX-DYNAMIX: log2(512 / (257 + i)) x 2^24", vlog, 256);
    put("MM_FAST", "FX-DYNAMIX: ATK's and RMS's one-pole", fast, 128);
    put("MM_SLOW", "FX-DYNAMIX: REL's one-pole", slow, 128);
    put8("MM_DXC_ATK", "MONO2K's FX-DYNMX page to the unit's (dyn_m4k): ATK", c_atk, 128, 8);
    put8("MM_DXC_REL", "REL", c_rel, 128, 8);
    put8("MM_DXC_THRS", "THRS", c_thr, 128, 8);
    put8("MM_DXC_RAT", "RAT", c_rat, 128, 8);
    put8("MM_DXC_GAIN", "GAIN", c_gain, 128, 8);
    put8("MM_DXC_RMS", "RMS", c_rms, 128, 8);
    put8("MM_DXC_INP", "INP", c_inp, 128, 8);
    return 0;
}
