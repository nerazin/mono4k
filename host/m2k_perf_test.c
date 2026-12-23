/* SPDX-License-Identifier: GPL-3.0-only */
/* Arithmetic checks for the high-polyphony paths. Compare the signal
 * before the filter, where the mix cannot hide errors. See tools/check.sh. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "m2k_core.c"

static int failures;
#define REQUIRE(x) do { if (!(x)) { \
    if (failures++ < 12) fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
} } while (0)

static uint32_t state = 42;
static uint32_t rand_word(void)
{
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}

static int32_t slow_div(int32_t x, int32_t y)
{
    const uint64_t mask = (1ULL << 56) - 1;
    uint64_t v = (uint64_t)mm_w(x) & mask;
    int carry = 0;
    for (int j = 0; j < 24; j++) {
        int add = (int)(v >> 55) != (y < 0);
        v = ((v << 1) + carry + (add ? (uint64_t)mm_w(y) : 0 - (uint64_t)mm_w(y))) & mask;
        carry = !(v >> 55);
    }
    return v & 0xffffff;
}

static void quotient(void)
{
    for (int i = 0; i < 100000; i++) {
        int32_t y = i < 8 ? i : (int32_t)rand_word() & MM_ONE;
        int32_t x = i % 5 == 0 ? 0x2b1100 : i % 5 == 1 ? 0x10000 :
                    i % 5 == 2 ? y - 1 : i % 5 == 3 ? y : (int32_t)rand_word() & MM_ONE;
        REQUIRE(mm_div(mm_w(x), y) == slow_div(x, y));
    }
}

/* pi32v2 signed single-result shift, with eight bits of headroom
 * for saturation. Round a shared half-biased SID drive before the
 * shift. Clearing the low integer bit after clipping loses +FS. */
static int32_t extract24(int64_t p, int shift)
{
    int64_t q = p >> (shift - 8);
    return (int32_t)CLAMP(q, INT32_MIN, INT32_MAX) >> 8;
}

static void rounding_test(void)
{
    static const int32_t edges[] = {
        -0x800002, -0x800001, -0x800000, -0x7fffff, -2, -1,
        0, 1, 0x7ffffe, 0x7fffff, 0x800000, 0x800001
    };
    for (unsigned i = 0; i < sizeof edges / sizeof *edges; i++) {
        for (int j = -2; j <= 2; j++) {
            const int64_t p = (int64_t)edges[i] * 0x800000 + 0x400000 + j;
            int64_t biased = p + 0x400000;
            biased -= ((uint32_t)biased >> 23) & 1;
            REQUIRE(extract24(biased, 23) == mm_sat(mm_rnd(2 * p)));
        }
    }
    /* Sweep every Q23 fraction for both parities and signs. */
    for (int i = -2; i < 2; i++) for (int j = 0; j < 0x800000; j++) {
        const int64_t p = (int64_t)i * 0x800000 + j;
        int64_t biased = p + 0x400000;
        biased -= ((uint32_t)biased >> 23) & 1;
        REQUIRE(extract24(biased, 23) == mm_sat(mm_rnd(2 * p)));
    }
    for (int shift = 17; shift <= 23; shift += 2)
        for (unsigned i = 0; i < sizeof edges / sizeof *edges; i++)
            for (int j = -1; j <= 1; j++) {
                int64_t p = (int64_t)edges[i] * (1LL << shift) + j;
                REQUIRE(extract24(p, shift) == CLAMP(p >> shift, -0x800000, MM_ONE));
            }
    printf("  signed extraction: 33554432 rounding cases and 204 boundary cases\n");
}

/* Conditions for the FM-1 smoothing, LP and AA updates. The integer
 * part of (1-f)x + gz stays in range even with the largest fraction. */
static void pole_bounds(void)
{
    for (unsigned i = 0; i < sizeof MM_TONE / sizeof *MM_TONE; i++)
        REQUIRE(MM_TONE[i] >= 0 && MM_TONE[i] <= MM_ONE);
    for (unsigned i = 0; i < sizeof MM_DL_AA / sizeof *MM_DL_AA; i++)
        REQUIRE(MM_DL_AA[i] >= 0 && MM_DL_AA[i] <= MM_ONE);
    for (unsigned i = 0; i < sizeof MM_FCOMP / 3; i++)
        REQUIRE(mm_t3(MM_FCOMP, i) >= 0 && mm_t3(MM_FCOMP, i) <= MM_ONE);
    for (unsigned i = 0; i < sizeof MM_FPOLE / sizeof *MM_FPOLE; i++) {
        int32_t f = MM_FPOLE[i];
        REQUIRE(f >= 0 && f <= MM_ONE);
        for (int j = 0; j < 16; j++) {
            int32_t g = j & 1 ? f : 0, x = j & 2 ? MM_ONE : -0x800000;
            int32_t z = j & 4 ? MM_ONE : -0x800000;
            mm_acc a = mm_w(x) + (j & 8 ? 0xffffff : 0) + mm_mac2(g, z, -f, x);
            REQUIRE(mm_sat48(a) == a);
        }
    }
}

/* Sweep the complete timing domain and hit the cache again through a
 * different fractional knob value that rounds to the same entry. */
static void delay_target_test(void)
{
    mm_dl_t d = {0};
    for (uint32_t tick = 720; tick <= 7200; tick++) for (int i = 0; i < 128; i++) {
        int64_t beat = (64LL * (0x800000u / tick) * 0x791fd0) >> 24;
        if (beat > 0x7fffff) beat = 0x7fffff;
        int64_t time = 2 * beat * ((i + 1) * 32768 - (i >= 118));
        int64_t rate = 1 << 24;
        if (time >= (int64_t)DL_LEN << 24) {
            time = (int64_t)(DL_LEN - 16) << 24;
            rate = (4LL * 0x21d10 * tick * MM_DL_INV[i]) >> 24;
        }
        mm_dl_set_target(&d, i << 16, tick);
        REQUIRE(d.target == time && d.target_rate == rate);
        mm_dl_set_target(&d, (i << 16) | 0x7fff, tick);
        REQUIRE(d.target == time && d.target_rate == rate);
    }
    printf("  delay timing: %u tempo/DTIM pairs and repeat lookups\n", 6481u * 128);
}

typedef struct {
    double ref, test, err;
    int peak, n;
} stats_t;

static void sample(stats_t *s, int32_t ref, int32_t fast)
{
    const int32_t d = fast - ref;
    s->ref += (double)ref * ref;
    s->test += (double)fast * fast;
    s->err += (double)d * d;
    if (d > s->peak) s->peak = d;
    if (-d > s->peak) s->peak = -d;
    s->n++;
}

static double report(const char *what, const stats_t *s)
{
    double db = 10 * log10((s->err + 1) / (s->ref + 1));
    printf("  %-18s %8d samples, residual %7.2f dB, level %+.5f dB, peak %d\n", what, s->n,
           db, 10 * log10((s->test + 1) / (s->ref + 1)), s->peak);
    REQUIRE(s->n > 0 && s->ref > 0 && s->test > 0);
    return db;
}

static void sid_test(void)
{
    for (int test = 0; test < 3; test++) {
        stats_t stat = {0}, pole[5] = {{0}};
        for (int shape = 0; shape < 5; shape++) for (int mode = 0; mode < 4; mode++) {
            mm_sid_t a, b;
            mm_sid_init(&a);
            mm_sid_init(&b);
            int32_t ctl[] = {29 << 16, 87 << 16, 127 << 16, (13 + shape * 25) << 16,
                             mode << 21, 127 << 16, 56 << 16};
            for (int i = 0; i < 2048; i++) {
                int32_t x[16], y[16];
                int pitch = mm_pitch((30 + (i / 127 * 11) % 58) * 64, 64 * 256);
                int prev = pitch + 900, trig = !(i % 127);
                if (test == 2) {
                    if (!(i % 17)) for (int j = 0; j < 7; j++) ctl[j] = rand_word() >> 1;
                    pitch = rand_word() % (MM_PITCH_MAX + 1);
                    prev = rand_word() % (MM_PITCH_MAX + 1);
                    trig = !(rand_word() & 7);
                }
                render_path = 0;
                mm_sid_block(&a, ctl, pitch, prev, trig, x);
                render_path = test == 1 && (i & 4) ? 0 : FAST_SID;
                mm_sid_block(&b, ctl, pitch, prev, trig, y);
                REQUIRE(a.x == b.x && a.y == b.y && a.sweep == b.sweep);
                REQUIRE(a.na == b.na && a.nb == b.nb && a.hold == b.hold && a.last == b.last);
                /* The high-polyphony lift changes the SID filter's persistent
                 * state as well as its block output. Keep that drift visible. */
                for (int j = 0; j < 5; j++) sample(&pole[j], a.pole[j], b.pole[j]);
                for (int j = 0; j < 16; j++) {
                    REQUIRE(y[j] >= -0x800000 && y[j] <= MM_ONE);
                    sample(&stat, x[j], y[j]);
                }
            }
        }
        const char *name[] = {"SID notes", "SID path changes", "SID random"};
        double db = report(name[test], &stat);
        int state_peak = 0;
        for (int j = 0; j < 5; j++) {
            if (pole[j].peak > state_peak) state_peak = pole[j].peak;
            double state_db = report("SID pole state", &pole[j]);
            REQUIRE(state_db < -90 && pole[j].peak <= 80);
        }
        printf("  SID max persistent-state delta %d counts (limit 80)\n", state_peak);
        REQUIRE(db < -90);
        REQUIRE(stat.peak <= 64);
    }
    render_path = 0;
}

/* Poison the unused part of the compact ramps and force the reference
 * to recalculate every coefficient. Compare the output and all persistent
 * state at each boundary, not just a final audio hash. */
static void filter_test(void)
{
    mm_filter_t a = {0}, b = {0};
    int hp = 0, lp = 0, hq = 0, lq = 0, dist = 0, eqf = 0, eqg = 0, machine = 0;
    int hits[16] = {0};
    for (int i = 0; i < 32768; i++) {
        if (!(i % 31)) {
            machine = rand_word() % M_COUNT;
            dist = rand_word() % 32513;
            eqf = rand_word() % 32513; eqg = rand_word() % 32513;
        }
        if (!(i % 11)) hp = (int)(rand_word() % 2720) - 128;
        if (!(i % 13)) lp = rand_word() % 4100;
        if (!(i % 17)) hq = i & 1 ? rand_word() % 32513 : 0;
        if (!(i % 19)) lq = i & 1 ? rand_word() % 32513 : 0;
        int32_t x[16], y[16];
        for (int j = 0; j < 16; j++) x[j] = y[j] = i & 4 ? mm_sx(rand_word()) : j & 1 ? MM_ONE : -0x800000;
        mm_coeff_t k, ref;
        memset(&k, 0x5a, sizeof k);
        memset(&ref, 0xa5, sizeof ref);
        b.clip = 0;
        b.lp.q8 = b.hp.q8 = -1;
        mm_eq(&a, eqf, eqg); mm_eq(&b, eqf, eqg);
        mm_coeff(&a, &k, machine, hp, lp, hq, lq, dist);
        mm_coeff(&b, &ref, machine, hp, lp, hq, lq, dist);
        REQUIRE(!ref.fixed);
        for (int j = 0; j < (k.fixed & FIX_SMOOTH ? 1 : 16); j++)
            REQUIRE(k.g[j] >= 0 && k.g[j] <= k.f[j] && k.f[j] <= MM_ONE);
        hits[k.fixed]++;
        mm_channel(&a.ch[0], &k, a.eq, x);
        mm_channel(&b.ch[0], &ref, b.eq, y);
        REQUIRE(!memcmp(x, y, sizeof x));
        REQUIRE(!memcmp(&a, &b, sizeof a));
    }
    for (int m = 0; m < 16; m++)
        if (!(m & (FIX_LP | FIX_HP)) || (m & (FIX_SMOOTH | FIX_DC)) == (FIX_SMOOTH | FIX_DC))
            REQUIRE(hits[m] > 0);
    printf("  filter: 32768 blocks, %d entirely fixed, %d fully moving\n", hits[15], hits[0]);
}

/* A moving GLO drive knob used to turn on the level hold for the PERFORM
 * key. When the control outran the gain, that hold could amplify the
 * limited samples past full scale. Check both channels before and after
 * reversals, including turns while the key is held and released. */
static void drive_test(void)
{
    int peak = 0, held = 0;
    for (int mode = 0; mode < 4; mode++) {
        m2k_init(42);
        int32_t gain = 0;
        int prev[2] = {0};
        for (int b = 0; b < 5000; b++) {
            brec_t r = {0};
            int16_t out[2 * M2K_SUB];
            int sweep = b % 512 < 256 ? b % 256 : 255 - b % 256;
            int knob = mode == 0 ? (b % 400 >= 200 ? 127 : 0) :
                       mode == 1 ? sweep / 16 * 8 + 7 : mode == 2 ? sweep / 2 :
                       b < 4500 ? (int)(rand_word() & 127) : 0;
            int key = mode == 3 && b < 4500 && b % 257 < 120;
            if (perf.on[PF_DRIV] != key) REQUIRE(bus_perform(PF_DRIV, key));
            r.glob[G_DRIV] = (uint8_t)knob;
            r.mvol = 100;
            r.sps = 1411200;
            for (int i = 0; i < M2K_SUB; i++) {
                r.L[i] = (int)(18000 * sin(2 * 3.14159265358979 * 44 * (b * M2K_SUB + i) / 44100));
                r.R[i] = -r.L[i];
            }
            if (!gain) gain = T_DRIV[knob];
            int step = CLAMP(T_DRIV[key ? 127 : knob] - gain, -24, 24);
            bus_block(&r, out);
            REQUIRE(bus.dv == gain + step);
            REQUIRE(bus.dv_g > 0 && bus.dv_g <= 32767 && bus.dv_gp > 0 && bus.dv_gp <= 32767);
            if (mode != 3) REQUIRE(bus.dv_g == 32767 && bus.dv_gp == 32767);
            if (key && bus.dv_g < 32767) held++;
            for (int i = 0; i < M2K_SUB; i++) for (int c = 0; c < 2; c++) {
                int x = c ? r.R[i] : r.L[i], y = out[2 * i + c];
                REQUIRE(x * y >= 0);
                if (mode != 3) {
                    int g = gain + ((step * (i + 1)) >> 4);
                    int ref = (int)(((int64_t)((x * g) >> 8) * T_MVOL[100]) >> 15);
                    REQUIRE(y == lim_soft(ref));
                    int jump = y > prev[c] ? y - prev[c] : prev[c] - y;
                    if (jump > peak) peak = jump;
                }
                prev[c] = y;
            }
            gain += step;
        }
        REQUIRE(bus.dv_g == 32767 && bus.dv_gp == 32767);
    }
    REQUIRE(held > 0 && peak < 1000);
    printf("  GLO drive: 640000 samples, 44 Hz peak step %d, PERFORM attenuation in %d held blocks\n", peak, held);
}

int main(void)
{
    quotient();
    rounding_test();
    pole_bounds();
    delay_target_test();
    sid_test();
    filter_test();
    drive_test();
    printf("  performance arithmetic: %d failures\n", failures);
    return failures != 0;
}
