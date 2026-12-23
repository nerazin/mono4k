/* SPDX-License-Identifier: GPL-3.0-only */
/* Control-rate oracle: a single 16-frame block on one CPU never coalesces
 * controls, prefetches taps or pipelines an FX chain. Compare each render
 * and the state it leaves behind with several worker completion orders. */
#ifdef SIX_THREADS
#include <pthread.h>
#include <stdatomic.h>
#include <sched.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "m2k_core.c"
#include "m2k_dense.c"
#include "m2k_six.c"

/* Raise this for long stress runs. Each scene seeds its own generator,
 * so a failure remains reproducible when the sweep is extended. */
#ifndef SIX_RANDOM_CASES
#define SIX_RANDOM_CASES 24
#endif
enum { REF, SERIAL, EARLY, LATE, PARTIAL, REFUSE,
#ifdef SIX_THREADS
       THREADED,
#endif
       MODES };
enum { MIXED = M_COUNT * 3, DENSE = MIXED + 2 * SIX_MIXES,
       CHAIN, CROSS, CHANGES, EXTREME, OVERLOAD, EXTCLOCK, RANDOM, TRIPLE = RANDOM + SIX_RANDOM_CASES, CASES };
enum { N = 192, FR = 128 };
static int mode, scene, block, handoffs, chains, refused, channels, prefetches, guards;
static unsigned cut_mask;
static unsigned messages, samples;
static void (*pending)(void);
static void fail(int line, const char *what)
{
    fprintf(stderr, "six_test:%d: scene %d, mode %d, render %d: %s\n", line, scene, mode, block, what);
    exit(1);
}
#define CHECK(x) do { if (!(x)) fail(__LINE__, #x); } while (0)

static void worker(void (*fn)(void))
{
    uint8_t w = mx.qw;
    fn();
    CHECK(w == mx.qw);
}
#ifdef SIX_THREADS
/* Pair each submission, early publication and completion with its own
 * acquire. Do not serialize the worker with the audio thread in between. */
static atomic_int busy, published;
static void *thread_worker(void *unused)
{
    (void)unused;
    for (;;) {
        int job = atomic_load_explicit(&busy, memory_order_acquire);
        if (job < 0) return NULL;
        if (!job) { sched_yield(); continue; }
        pending();
        atomic_store_explicit(&busy, 0, memory_order_release);
    }
}
#else
static int published;
#endif
static void publish(void) { published = 1; }
static int ready(int taps)
{
#ifdef SIX_THREADS
    if (mode == THREADED) return taps ? published : !busy;
#endif
    return taps ? published : !pending;
}
static int dispatch(void (*fn)(void))
{
    CHECK(!pending);
    published = 0;
    if (fn == par_mix || (fn == par_job && bridge.active)) chains++;
    if (bridge.active) cut_mask |= 1u << bridge.active;
    if (fn == par_channel) channels++;
    if (mode == REFUSE) { refused++; return 0; }
#ifdef SIX_THREADS
    if (mode == THREADED) {
        pending = fn;
        atomic_store_explicit(&busy, 1, memory_order_release);
        return 1;
    }
#endif
    if (mode == EARLY) worker(fn);
    else {
        if (mode == PARTIAL && fn == par_job && par_last) {
            worker(par_produce);
            CHECK(published && (par_mask & (1u << par_first)) && !(par_last & par_mask));
            handoffs++;
            fn = par_mix;
        } else if (mode == PARTIAL && fn == par_job && par_ch >= 0) {
            worker(par_read);
            CHECK(published);
            prefetches++;
            fn = par_mix;
        }
        pending = fn;
    }
    return 1;
}
static void join_job(void)
{
#ifdef SIX_THREADS
    if (mode == THREADED) {
        while (atomic_load_explicit(&busy, memory_order_acquire)) sched_yield();
    } else
#endif
    if (pending) worker(pending);
    pending = 0;
}

/* Include live slots, modulator memories and the ownership of the
 * delay banks. Check the large backing stores at the end of each run. */
static uint32_t words(const void *data, size_t n)
{
    const uint8_t *p = data;
    uint32_t h = 0;
    while (n >= 4) {
        uint32_t x;
        memcpy(&x, p, sizeof x);
        h = h * 65599u + x;
        p += 4; n -= 4;
    }
    while (n--) h = h * 65599u + *p++;
    return h;
}
#define HASH(x) words(&(x), sizeof(x))
static void compare_state(void)
{
    uint32_t v[] = {HASH(sq), HASH(mx), HASH(pv), HASH(rng), HASH(trk), HASH(bus), HASH(perf),
                    HASH(brec), HASH(bcur), HASH(tout), HASH(tside), HASH(tvol), HASH(tpan),
                    HASH(dl_active), HASH(rmach), HASH(grd), HASH(mon),
                    HASH(mm_mix), HASH(mm_link), HASH(clip_edge), HASH(track_clip)};
    static uint32_t gold[N][sizeof v / sizeof *v];
    if (!mode) memcpy(gold[block], v, sizeof v);
    else for (size_t k = 0; k < sizeof v / sizeof *v; k++) if (v[k] != gold[block][k]) {
        fprintf(stderr, "state %zu: %08x vs %08x\n", k, v[k], gold[block][k]);
        fail(__LINE__, "state after render");
    }
    if (block == N - 1) {
        uint32_t mem[] = {HASH(dl_mem), HASH(dl_end), HASH(mod_mem), HASH(rv_buf), HASH(gl_buf),
                          HASH(tp_buf), HASH(ens_first), HASH(mach_line2), HASH(mach_line3), HASH(lines)};
        static uint32_t want[sizeof mem / sizeof *mem];
        if (!mode) memcpy(want, mem, sizeof mem);
        else CHECK(!memcmp(want, mem, sizeof mem));
    }
}
static uint32_t noise;
static unsigned draw(void)
{
    noise = noise * 1664525u + 1013904223u;
    return noise >> 8;
}
static unsigned knob(void)
{
    unsigned r = draw();
    return (r & 1) ? (r >> 1 & 127) : (r & 2) ? 127 : 0;
}
static void start(void)
{
    memset(dl_mem, 0xa5, sizeof dl_mem);
    memset(dl_end, 0xa5, sizeof dl_end);
    memset(&mon, 0, sizeof mon);
    memset(tout, 0, sizeof tout);
    memset(tside, 0, sizeof tside);
    memset(tvol, 0, sizeof tvol);
    memset(blk, 0, sizeof blk);
    for (int t = 1; t < M2K_TRACKS; t++) memset(mach_line(t), 0xa5, sizeof(mach_line_t));
    m2k_init(42);
#ifdef SIX_CLIP
    m2k_setting(S_CLIP, enc(SIX_CLIP, M2K_CLIP_MODES));
#endif
    m2k_par_begin = mode >= EARLY ? dispatch : 0;
    m2k_par_end = join_job;
    m2k_par_publish = publish;
    m2k_par_ready = ready;
    m2k_setting(S_SYNO, 127);
    m2k_setting(S_NOTO, 127);
    if (scene < MIXED) { six_start(scene % M_COUNT, scene / M_COUNT); return; }
    if (scene < DENSE) {
        six_start(M_COUNT + (scene - MIXED) % SIX_MIXES, scene < MIXED + SIX_MIXES ? SIX_DRY : SIX_INIT);
        return;
    }
    m2k_pattern_t *p = PAT(cur_pat);
    if (scene == TRIPLE) {
        const uint8_t machines[6] = {M_GNOI, M_VOX, M_SAW, M_FXC, M_FXR, M_FXD};
        six_pattern(p, M_FXC, SIX_WET);
        for (int t = 0; t < 6; t++) p->machine[t] = machines[t];
        p->kit[4][P_SYN + 1] = 103;
        /* Drive both the stereo and mono neighbour taps past unity. */
        for (int t = 0; t < 6; t++) p->kit[t][P_VOL] = p->kit[t][P_LEVL] = M2K_GAIN_MAX;
        for (int t = 0; t < 2; t++) {
            uint8_t *l = p->kit[t] + P_LFO;
            l[L_DEST] = 8; l[L_TRCK] = 32; l[L_DPTH] = 102;
            l[L_WAVE] = 126; l[L_SPD] = 123; l[L_MULT] = 127;
        }
    } else if (scene >= RANDOM) {
        noise = (uint32_t)scene;
        six_pattern(p, M_FMP, SIX_WET);
        for (int t = 0; t < 6; t++) {
            p->machine[t] = (uint8_t)(draw() % M_COUNT);
            if (t && draw() % 3 == 0) p->machine[t] = (uint8_t)(M_FXC + draw() % 3);
            for (int k = 0; k < P_COUNT; k++) p->kit[t][k] = (uint8_t)knob();
            if (scene & 1) {
                p->kit[t][P_VOL] = (uint8_t)(128 + (draw() & 31));
                p->kit[t][P_LEVL] = (uint8_t)(128 + (draw() & 31));
            }
            p->kit[t][P_GATE] = p->kit[t][P_SUS] = 127;
        }
    } else if (scene == DENSE || scene == OVERLOAD) dense_pattern(p);
    else {
        six_pattern(p, M_FXC, scene == CROSS);
        const uint8_t machines[6] = {M_ENS, M_FXD, M_FXC, M_FXR, M_FXR, M_FXD};
        for (int t = 0; t < 6; t++) {
            uint8_t *k = p->kit[t];
            p->machine[t] = machines[t];
            if (t == 3 || t == 4) k[P_SYN + 1] = 103;
            k[P_PAN] = (uint8_t)(25 * t);
            if (scene == EXTREME) {
                k[P_HPQ] = k[P_LPQ] = k[P_DIST] = k[P_EQG] = 127;
                k[P_BITS] = 127; k[P_SRR] = 126;
                k[P_FOLD] = k[P_XOR] = 127;
            }
        }
    }
    for (int t = 0; t < M2K_TRACKS; t++) memcpy(trk[t].eff, p->kit[t], P_COUNT);
    lockmap_build();
    seq_tempo();
    seq_play(1);
    if (scene == EXTCLOCK) { m2k_setting(S_SYNI, 127); m2k_midi(0xfa, 0, 0); }
}
static uint32_t fake_clock(void) { return 0; }
static void chain_measure(int cut)
{
    static const int track_cost[3][6] = {
        {90, 80, 10, 40, 45, 60},
        {40, 40, 40, 50, 50, 50},
        {10, 10, 10, 10, 60, 60}
    };
    m2k_clock = fake_clock;
    for (int t = 0; t < 6; t++) par_meas[t] = track_cost[cut - 2][t] * 16;
    par_meas[M2K_TRACKS] = 20 * 16;
}

static void controls(void)
{
    m2k_pattern_t *p = PAT(cur_pat);
    int i = block;
    if (scene == TRIPLE) {
        if (M2K_TRACKS == 6) chain_measure(i % 3 + 2);
        trk[2].eff[P_VOL] = (uint8_t)(i & 8 ? 0 : 90);
        trk[4].eff[P_SYN + 1] = (uint8_t)(i & 4 ? 127 : 0);
        /* Cross the split and self-modulate the second LFO, then return
         * to two active prefix LFOs. The serial run has no lookahead. */
        trk[0].eff[P_LFO + L_TRCK] = (uint8_t)(i % 9 == 3 ? 100 : 32);
        trk[0].eff[P_LFO + L_DEST] = (uint8_t)(i % 11 == 3 ? P_LFO + L_SPD + 1 : 8);
    } else if (scene >= RANDOM) {
        int t = (int)(draw() % 6);
        if (i % 11 == 6) p->machine[t] = (uint8_t)(draw() % M_COUNT);
        for (int j = 0; j < 3; j++) {
            int k = (int)(draw() % P_COUNT);
            trk[t].eff[k] = (uint8_t)knob();
        }
        if (i % 7 == 4) trk[t].eff[P_SYN + 1] = (i & 1) ? 127 : 0;
    } else if (scene == CHAIN || scene == CROSS) {
        if (M2K_TRACKS == 6) chain_measure(i % 3 + 2);
        trk[2].eff[P_PAN] = (uint8_t)(i * 7 & 127);
        trk[3].eff[P_SYN] = (uint8_t)(i * 3 & 127);
        trk[4].eff[P_SYN + 1] = (uint8_t)(i * 9 & 127);
        if (i == 23) trk[2].gate_left = 5;
        if (i == 55) trk[5].gate_left = 1;
        if (i == 70) p->machine[0] = M_SID;
        if (i == 71) p->machine[3] = M_SID;
        if (i == 84) { p->machine[0] = M_ENS; p->machine[3] = M_FXR; }
        if (i == 123) { seq_play(0); }
        if (i == 135) { seq_play(1); }
    } else if (scene == CHANGES) {
        int t = i % 6;
        trk[t].eff[P_DSND] = (i & 8) ? 64 : (i * 13 & 127);
        trk[t].eff[P_DTIM] = (uint8_t)(i * 17 & 127);
        trk[t].eff[P_PORT] = 90;
        p->glob[G_TMPO] = (uint8_t)(30 + i % 192);
        p->glob[G_SPD1 + 1] = i & 16 ? 20 : 0;
        if (i >= 8 && i < 70) {
            uint8_t *l = trk[t].eff + P_LFO + (i % 3) * 8;
            l[L_DEST] = (uint8_t)(1 + (i & 1 ? P_PAN : P_BASE));
            l[L_DPTH] = 104; l[L_TRCK] = 90;
        }
        if (i == 76) for (int k = 0; k < 6; k++)
            for (int j = 0; j < 3; j++) trk[k].eff[P_LFO + 8 * j + L_DEST] = 0;
        if (i == 85) m2k_midi(0x91, 51, 100);
        if (i == 116) m2k_midi(0x81, 51, 0);
        if (i == 123) p->glob[G_POLY1] = 127;
        if (i == 158) p->glob[G_POLY1] = 0;
    } else if (scene == EXTCLOCK && i % 4 == 0) m2k_midi(0xf8, 0, 0);
    if (scene == OVERLOAD) {
        /* The guard estimates half the saving when a worker is present.
         * Supply the same two-core budget even to the serial oracle. */
        m2k_par_begin = dispatch;
        int cut = m2k_guard(i < 10 ? 60 : 143, i < 10 ? 7 : 1, 8, i / 12);
        m2k_par_begin = mode >= EARLY ? dispatch : 0;
        if (cut >= 0) guards++;
    }
}

/* Check that each eligible cut can win and that the function uses the
 * measured cost once it has all six tracks and the bus. The live tests
 * compare the selected routing against serial PCM and persistent state. */
static void chain_balance(void)
{
    if (M2K_TRACKS != 6) return;
    m2k_init(42);
    for (int cut = 2; cut <= 4; cut++) {
        chain_measure(cut);
        CHECK(chain_cut(8) == cut);
    }
    m2k_clock = NULL;
}
static void run(void)
{
    static int16_t gold[N][FR * 2];
    start();
    unsigned ticks = 0;
    for (block = 0; block < N; block++) {
        controls();
#ifdef SIX_SWITCH
        m2k_setting(S_CLIP, enc((block / 3 + scene) % 3, 3));
#endif
        int frames = scene == CHANGES ? (block % 8 + 1) * M2K_SUB : FR;
        int16_t got[FR * 2 + 2];
        memset(got, 0x37, sizeof got);
        if (!mode) for (int f = 0; f < frames; f += M2K_SUB) m2k_render(got + 2 * f, M2K_SUB);
        else m2k_render(got, frames);
        CHECK(!pending && !par_pending_job && !bridge.active && par_ch < 0);
        CHECK(got[2 * frames] == 0x3737 && got[2 * frames + 1] == 0x3737);
        ticks += frames;
        CHECK(mx.now == ticks && sq.tick == ticks / M2K_SUB);
        if (!mode) memcpy(gold[block], got, frames * 2 * sizeof *got);
        else {
            CHECK(!memcmp(gold[block], got, frames * 2 * sizeof *got));
            samples += frames * 2;
        }
        compare_state();
        uint8_t msg[3];
        static uint32_t midi[N];
        uint32_t sum = 1;
        int len;
        while ((len = m2k_midi_out(msg, m2k_samples())) > 0) {
            sum = 65599u * sum + words(msg, (size_t)len) + (unsigned)len;
            messages++;
        }
        if (!mode) midi[block] = sum;
        else CHECK(midi[block] == sum);
    }
}
#ifdef SIX_EXHAUSTIVE
/* Check the scheduler itself, not PCM, for every ordered sextet. The
 * processor reading a neighbour must own it, or wait for its publication.
 * Repeat with both settings of the additional RING input. */
static void all_routes(void)
{
    _Static_assert(M2K_TRACKS == 6, "six tracks");
    unsigned sets = 1, early = 0;
    m2k_init(42);
    m2k_par_ready = ready;
    m2k_par_publish = publish;
    for (int t = 0; t < 6; t++) {
        sets *= M_COUNT;
        trk[t].sounding = 1;
        trk[t].mod[P_SYN + 1] = 0;
        trk[t].dsleep = 1;
    }
    for (int ext = 0; ext <= 1; ext++) {
        for (int t = 0; t < 6; t++) trk[t].eff[P_SYN + 1] = (uint8_t)ext;
        for (unsigned index = 0; index < sets; index++) {
            unsigned x = index;
            for (int t = 0; t < 6; t++, x /= M_COUNT) rmach[t] = (uint8_t)(x % M_COUNT);
            par_tie_last = 255;  /* force a new cost-based decision */
            unsigned mask = par_split();
            CHECK(!(mask & par_depend) && mask < 64);
            if (par_depend) { early++; CHECK(mask >> par_source & 1); }
            for (int t = 1; t < 6; t++) {
                if (rmach[t] < M_FXC || rmach[t] > M_FXD) continue;
                int n = ext && rmach[t] == M_FXR && t > 1 ? 2 : 1;
                for (int src = t - n; src < t; src++) {
                    if (((mask >> t) ^ (mask >> src)) & 1)
                        CHECK((par_depend >> t & 1) && src == par_source);
                }
            }
        }
    }
    printf("  %u ordered assignments x 2 EXT settings, %u early sources\n", sets, early);
}
#endif
#ifdef SIX_AUDIO
/* Optional long run. Set SIX_AUDIO to SIX_DRY, SIX_INIT or SIX_WET
 * and pass a half-open range of T1/T2 pairs (0 361 for the whole
 * sweep). Vary T6 fastest, or T1 for DRY (then T6/T5 index the pairs). Each
 * combination gets one 16-frame block in a continuous sequence of kit
 * edits. Compare the serial result with deferred worker completion,
 * including the last result still in the bus pipeline. Define SIX_MAX_GAIN
 * to run all six tracks at maximum VOL and LEVL in each kit. */
static int all_audio(int lo, int hi)
{
    _Static_assert(M2K_TRACKS == 6 && M_COUNT == 19, "19 machines, six tracks");
    _Static_assert(SIX_AUDIO >= SIX_DRY && SIX_AUDIO <= SIX_INIT, "kit set");
    enum { PAIRS = M_COUNT * M_COUNT, RUN = PAIRS * PAIRS };
    static int16_t pcm[RUN + 1][2 * M2K_SUB];
    static uint8_t kit[M_COUNT][P_COUNT];
    const size_t count = SIX_AUDIO == SIX_INIT ? P_COUNT : 8;
    CHECK(lo >= 0 && lo < hi && hi <= PAIRS);
    m2k_init(42);
    for (int i = 0; i < M_COUNT; i++) {
        m2k_pattern_t *p = PAT(cur_pat);
        kit_init(p, 0, i);
        memcpy(kit[i], p->kit[0], P_COUNT);
        kit[i][P_GATE] = kit[i][P_SUS] = 127;
#ifdef SIX_MAX_GAIN
        kit[i][P_VOL] = kit[i][P_LEVL] = M2K_GAIN_MAX;
#endif
    }
    for (int pair = lo; pair < hi; pair++) {
        int voices = 0;
        for (int pass = 0; pass < 2; pass++) {
            /* DRY and WET keep the same common controls across machine
             * changes. INIT takes the new machine's entire kit. */
            scene = SIX_AUDIO * M_COUNT + M_FMP;
            mode = pass ? PARTIAL : REF;
            start();
            m2k_pattern_t *p = PAT(cur_pat);
#ifdef SIX_MAX_GAIN
            for (int t = 0; t < 6; t++) {
                p->kit[t][P_VOL] = p->kit[t][P_LEVL] = M2K_GAIN_MAX;
                trk[t].eff[P_VOL] = trk[t].eff[P_LEVL] = M2K_GAIN_MAX;
            }
#endif
            for (block = 0; block <= RUN; block++) {
                if (block < RUN) {
                    int index = pair * RUN + block;
                    for (int j = 5; j >= 0; j--, index /= M_COUNT) {
                        int t = SIX_AUDIO == SIX_DRY ? 5 - j : j;
                        int m = index % M_COUNT;
                        if (block && p->machine[t] == m) continue;
                        p->machine[t] = (uint8_t)m;
                        memcpy(p->kit[t], kit[m], count);
                        memcpy(trk[t].eff, kit[m], count);
                    }
                }
                int16_t got[2 * M2K_SUB];
                m2k_render(got, M2K_SUB);
                CHECK(!pending && !par_pending_job && !bridge.active && par_ch < 0);
                CHECK(!memcmp(rmach, p->machine, M2K_TRACKS));
                if (pass && block < RUN) {
                    int live = 0;
                    for (int t = 0; t < 6; t++) {
                        CHECK(trk[t].mach == rmach[t]);
                        if (trk[t].sounding) live++;
                    }
                    if (live == 6) voices++;
                }
                if (!pass) memcpy(pcm[block], got, sizeof got);
                else if (memcmp(pcm[block], got, sizeof got)) {
                    fprintf(stderr, "pair %d, output block %d\n", pair, block);
                    fail(__LINE__, "all machine assignments");
                }
            }
            block = N - 1;
            compare_state();
        }
        printf("pair %d matched %d assignments and %d channel samples, six sounding in %d\n",
               pair, RUN, (RUN + 1) * 2 * M2K_SUB, voices);
        fflush(stdout);
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3) return all_audio(atoi(argv[1]), atoi(argv[2]));
    CHECK(argc == 1);
#else
int main(void)
{
#endif
    chain_balance();
#ifdef SIX_EXHAUSTIVE
    all_routes();
#endif
#ifdef SIX_THREADS
    pthread_t thread;
    CHECK(!pthread_create(&thread, NULL, thread_worker, NULL));
#endif
    for (scene = 0; scene < CASES; scene++) {
        int n = chains;
        m2k_clock = NULL;
        for (mode = 0; mode < MODES; mode++) run();
        if (M2K_TRACKS == 6 && (scene == M_FXC || scene == M_FXR || scene == M_FXD ||
                                scene == CHAIN || scene == CROSS || scene == TRIPLE)) CHECK(chains > n);
    }
#ifdef SIX_THREADS
    busy = -1;
    CHECK(!pthread_join(thread, NULL));
#endif
    if (M2K_TRACKS == 6) CHECK(handoffs && cut_mask == 0x1c);
    CHECK(messages && channels && prefetches && guards && refused);
    if (M2K_TRACKS == 8) CHECK(!chains);
    printf("  %d scenes x %d schedules, %u stereo channel samples match, %u MIDI messages,\n"
           "  %d chain jobs (cut mask %#x), %d early sources, %d taps, %d channels, %d refusals and %d guard actions\n",
           CASES, MODES, samples, messages, chains, cut_mask, handoffs, prefetches, channels, refused, guards);
    return 0;
}
