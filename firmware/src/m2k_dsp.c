/* SPDX-License-Identifier: GPL-3.0-only */
/* MONO4K tracks. The machine feeds the 24-bit EQ, filters and DIST (m2k_filter.c).
 * AMP, the extra effects, SRR, pan and sends follow. Control rate is one block of 16. */

typedef struct { int32_t s1, s2, g, k, d; } svf_t;

static void svf_set(svf_t *f, int32_t q3, int32_t r12)
{
    q3 = CLAMP(q3, 0, 1016);
    int32_t g = T_CUT_G[q3], k = 2 * r12;
    int32_t den = 4096 + ((k * g) >> 12) + ((g * g) >> 12);
    f->g = g;
    f->k = k;
    f->d = (int32_t)((1u << 28) / (uint32_t)den);
}

/* one ZDF state-variable step; returns lp, writes hp and bp */
static inline int32_t svf_tick(svf_t *f, int32_t x, int32_t *hp_out, int32_t *bp_out)
{
    int32_t hp = (int32_t)(((int64_t)(x - (int32_t)(((int64_t)(f->k + f->g) * f->s1) >> 12) - f->s2) * f->d) >> 16);
    int32_t v1 = (int32_t)(((int64_t)f->g * hp) >> 12);
    int32_t bp = v1 + f->s1;
    f->s1 = CLAMP(v1 + bp, -(1 << 21), 1 << 21);
    int32_t v2 = (int32_t)(((int64_t)f->g * bp) >> 12);
    int32_t lp = v2 + f->s2;
    f->s2 = CLAMP(v2 + lp, -(1 << 21), 1 << 21);
    if (hp_out) *hp_out = hp;
    if (bp_out) *bp_out = bp;
    return lp;
}

/* The snare and the modulation effects still use MONO2K's ZDF sections. */
#define ZS_MAX (1 << 28)
/* the remainders are under 2^30 (2^24): a word each, the FM-1's adds and stores 32-bit */
typedef struct { int32_t s1, s2, a1, a2, a3, k; uint32_t r1, r2; } zsvf_t;  /* a1 a2 a3 Q30, k Q24; r: remainders */
typedef struct { int32_t s, G; uint32_t r; } zop_t;                         /* G Q24 */

/* g, k Q24 (g = tan(pi fc / fs), k = 1 / Q); the one division a block is 32-bit. 1 / den from it alone holds 14
 * bits, and a low cutoff's damping is g k ~1e-5 of den: at 131 Hz HPQ 127 rounded to no damping at all. One Newton
 * step (multiplies only) takes it to Q30. Every value a word, g under 2^26, den under 2^31,
 * a1 at most 2^30, the step's error e under 2^20 */
static void zsvf_set(zsvf_t *f, uint32_t g, uint32_t k)
{
    int32_t den = (1 << 24) + (int32_t)mul_sh((int32_t)g, (int32_t)(g + k), 24);   /* Q24, 1 .. ~110 */
    int32_t a1 = (int32_t)((0x80000000u / (uint32_t)(den >> 10)) << 13);          /* Q30, ~14 bits */
    int32_t e = (1 << 30) + (int32_t)mul_sh(-den, a1, 24);                          /* Q30: 1 - den a1 */
    a1 += (int32_t)mul_sh(a1, e, 30);
    f->a1 = a1;
    f->a2 = (int32_t)mul_sh((int32_t)g, a1, 24);
    f->a3 = (int32_t)mul_sh((int32_t)g, f->a2, 24);
    f->k = (int32_t)k;
}

static inline void zsvf_tick(zsvf_t *f, int32_t v0, int32_t *lp, int32_t *bp, int32_t *hp)
{
    int32_t v3 = v0 - f->s2;
    int64_t p1 = dot(f->a1, f->s1, f->a2, v3) + f->r1;
    int64_t p2 = dot(f->a2, f->s1, f->a3, v3) + f->r2;
    int32_t v1 = (int32_t)(p1 >> 30), d2 = (int32_t)(p2 >> 30);
    f->r1 = (uint32_t)p1 & ((1u << 30) - 1);                   /* what the shift dropped: p - (p >> 30) * 2^30, the same */
    f->r2 = (uint32_t)p2 & ((1u << 30) - 1);                   /* bits for less work (two's complement) */
    int32_t v2 = f->s2 + d2;
    f->s1 = CLAMP(2 * v1 - f->s1, -ZS_MAX, ZS_MAX);
    f->s2 = CLAMP(2 * v2 - f->s2, -ZS_MAX, ZS_MAX);
    if (lp) *lp = v2;
    if (bp) *bp = v1;
    if (hp) *hp = v0 - (int32_t)mul_sh(f->k, v1, 24) - v2;
}

static inline int32_t zop_lp(zop_t *f, int32_t x)
{
    int64_t p = mul_sh(x - f->s, f->G, 0) + f->r;
    int32_t v = (int32_t)(p >> 24);
    f->r = (uint32_t)p & ((1u << 24) - 1);
    int32_t y = v + f->s;
    f->s = CLAMP(y + v, -ZS_MAX, ZS_MAX);
    return y;
}

/* a plain one-pole, y += G (x - y), G Q24 = 1 - e^(-2 pi fc / fs): GND-NOIS's colour, as fitted (tools/ref/gnoi_fit.py) */
static inline int32_t op_lp(zop_t *f, int32_t x)
{
    int64_t p = mul_sh(x - f->s, f->G, 0) + f->r;
    int32_t v = (int32_t)(p >> 24);
    f->r = (uint32_t)p & ((1u << 24) - 1);
    f->s += v;
    return f->s;
}

/* a Q24 coefficient at a filter position (1/96 octave over MIDI note 0, Q8), between table entries (T_FG:
 * rising, steps under 2^21, so the step's share is a word) */
static uint32_t fg_at(const uint32_t *T, int32_t pos)
{
    if (pos <= 0) return T[0];
    int32_t i = pos >> 8;
    if (i >= F_TOP) return T[F_TOP];
    return T[i] + (((T[i + 1] - T[i]) * (uint32_t)(pos & 255)) >> 8);
}

typedef struct {
    uint8_t note, gate, vel, sounding, slide, let_go;   /* let_go: a key or a MIDI note-off, not the sequencer */
    uint8_t dip;                       /* blocks left of the last note's fall to silence before an attack (voice_trig) */
    int32_t pitch, ptarget;            /* 1/64 semitones */
    uint8_t astage, fstage;            /* the amp's 1 attack 2 hold 3 decay (and sustain) 4 release; the filter's 1 attack
                                        * 2 decay (and sustain) 3 release */
    uint8_t fnote;                     /* the filter's trig came in a note (the gate open): its sustain holds for it */
    uint32_t aenv, fenv;               /* Q30 */
    uint32_t aph;                      /* the attack's way through, Q30, straight in time: aenv its square */
    int32_t hold;                      /* control blocks left in hold */
    int32_t amp0, amp1;                /* Q15, this block's ramp */
    int32_t gate_left;                 /* control blocks until the sequencer's note-off; <0: none */
    /* machine state */
    uint32_t ph[8];
    int32_t ms[6];
    uint32_t menv[3];                  /* Q30 envelopes owned by the machine */
    uint32_t lfsr, lfsr2;              /* the noise; GND-NOIS's second (ST) */
    zop_t gn[2][4];                    /* GND-NOIS: each noise's pink one-poles and the brown's top */
    zsvf_t vo[1];                      /* DRUM-SNR's noise filter (VO-6's formants were here: m2k_mm.c's now) */
    /* a trig over a sounding note: the old oscillators' state, played on and crossfaded into the restarted ones */
    uint8_t xf;                        /* blocks left of it (XF_N .. 1), 0 none */
    uint32_t xph[8], xmenv[3];
    int32_t xms[6];
    int32_t xlev;                      /* the amp when it began (Q15): the old fade from no louder than it was heard */
    int32_t acc;                       /* the accent's gain the last block (256 none) */
    mm_filter_t filter;               /* EQ through both DC blockers, before the amp */
    uint32_t srr_acc;
    int32_t srr_hold, srr_prev;
    int32_t srr_holds, srr_prevs;
    mm_dl_t delay;
    uint32_t dquiet;                   /* line clocks since the last audible input or return */
    uint8_t dmode;                     /* guard cost: the line is slowed or interpolated */
    uint8_t dsleep, dsent;             /* the delay was quiet last block; the track sent to it this one */
    /* LFOs */
    uint32_t lph[3];
    int32_t lval[3], lhold[3], lrnd[3];
    uint8_t ldone[3];
    uint32_t linc[3], lkey[3], lkb[3];    /* each one's rate, and the speed, MULT and tempo it came from (lkb 0: none) */
    /* params: the kit with this trig's locks, and the modulation in 1/256 steps */
    uint8_t eff[P_COUNT];
    int32_t mod[P_COUNT];              /* the LFOs' modulation, set a block at a time (modq: only what they touch) */
    int32_t peak;
    int32_t lvl;                       /* its blocks' peaks followed, falling ~93 ms: how loud it is heard (the CPU
                                        * guard's: a hat between its hits still counts) */
    uint8_t park;                      /* the CPU guard's fade (m2k_guard): blocks left of it and one, its note ended then */
    uint8_t held;                      /* and the guard keeps it resting: its trigs silent until there is room for it */
    uint8_t dcut;                      /* the guard's cut of its delay's echoes (a tail): blocks left of the fade and one */
    uint32_t park_lv;                  /* the amp when the fade began (Q30) */
    int32_t park_cost;                 /* what it cost sounding (trk_cost), to know when there is room */
    /* the modulation effect; its side (chorus and flanger across the stereo) high-passed and resampled as the mid */
    uint32_t mph;
    uint16_t mw;
    int32_t map[4], mfb;
    zop_t mhp1, mhp2;
    int32_t msrr_hold, msrr_prev;
    uint8_t mach;                      /* the machine its state is for */
    uint16_t ccost;                    /* its machine and chain's cost, the last block it sounded (T_MCOST) */
    uint32_t drng;                     /* SWAV-SAW's drift: its own generator (either core, in any order) */
    union { mm_sid_t sid; mm_gnd_t g; mm_fm_t f; mm_sw_t s; mm_ring_t r; mm_vo_t v; mm_dx_t x; mm_ch_t h; } mm;   /* the Monomachine's own machine (m2k_mm.c) */
    int32_t prch, link_pitch;          /* SID: neighbour and the last cross-DSP pitch */
    uint8_t mm_trig;                   /* a trig for it, taken with its next block */
    uint8_t mix_rem[2];                /* fractional mixer counts, Q8 */
    uint8_t mm_idle;                   /* the track rested since its last block (VO-6: its vowel's level fell to 0) */
    uint32_t aprev;                    /* the amp as the last block left it (Q30): VO-6 reads it, as the Monomachine's */
    mm_amp_t amp;                      /* the Monomachine's amp envelope (m2k_mm.c): aenv and astage follow it */
    uint8_t amp_ok, amp_on, amp_as;    /* its state made; a trig for it (voice_trig); the stage it last gave astage */
    uint32_t amp_ae;                   /* and the level it last gave aenv: either moved by another hand, it goes on from there */
    uint32_t afloor;                   /* and where it was at a trig over a note still heard: the Monomachine's attack
                                        * rises from there, MONO2K's from silence, so VO-6 reads no less through it */
} trk_t;

static trk_t trk[M2K_TRACKS];
/* POLY (format 24; m2k_seq.c's poly_*): a lead plays chords on itself and the tracks after it, each a voice: that track
 * rendering the lead's machine and sound (its own kept). lead[t]: whose sound track t plays (itself, or the lead that
 * borrows it); nv[t]: a lead's voices, itself the first (1: none). Without POLY every track its own lead, as ever */
static struct {
    uint8_t lead[M2K_TRACKS], nv[M2K_TRACKS];
    uint8_t on;                        /* a lead has voices (else nothing of POLY's runs: the engine as before 1.11) */
    uint8_t key[M2K_TRACKS];           /* the key each voice holds (0xFF none) */
    uint32_t age[M2K_TRACKS], clock;   /* when it was taken or let go: a free voice let go longest first, past VOIC the
                                        * oldest note taken */
    uint8_t ct, cs, cc, cn[8];         /* the chord being written: its lead (0xFF none), its step, its notes */
    uint32_t ctick;                    /* (when its first came) */
    uint8_t lc[M2K_TRACKS][8], nlc[M2K_TRACKS];   /* the last chord played on each lead's keys (a step key places it) */
} pv;
/* the machine each track renders this block: its own, a POLY voice its lead's (the sequencer's, every block: the
 * tracks read it as they read the pattern's before, so their code is the same) */
static uint8_t rmach[M2K_TRACKS];
/* The longest tap is 309 + (32767 * 127 * 441 >> 14) / 256,
 * strictly below 747 samples. Keep a full block of margin. */
#define MOD_LEN 768u
static int16_t mod_mem[M2K_TRACKS][MOD_LEN];
/* A track can have either SWAV-ENS or FX-CHORUS. T1 has no neighbour and needs only ENS.
 * Two of the other tracks use the free space in app.ld on either side of the main RAM banks.
 * ENS clears on assignment, FX-CHORUS writes one full turn before reading. */
#define ENS_LEN 1024u
typedef union { int32_t ens[ENS_LEN]; mm_ch_line_t ch[2]; } mach_line_t;
static int32_t ens_first[ENS_LEN];
static mach_line_t lines[M2K_TRACKS - 3] POOL, mach_line2 LOW_BUF, mach_line3 HIGH_BUF;
static mach_line_t *mach_line(int ti)  /* ti >= 1 */
{
    return ti == 1 ? &mach_line2 : ti == 2 ? &mach_line3 : &lines[ti - 3];
}
static int32_t *ens_line(int ti) { return ti ? mach_line(ti)->ens : ens_first; }
static int16_t blk[M2K_TRACKS][M2K_SUB];      /* machine output of this block */
static int16_t tout[M2K_TRACKS][M2K_SUB];     /* each track's output, after its amp, before its VOL: an FX machine's input */
static int16_t tside[M2K_TRACKS][M2K_SUB];    /* the side at tout, for FX-CHORUS */
static int16_t tvol[M2K_TRACKS][M2K_SUB];     /* and after its VOL, its clip and its LEV, as the Monomachine's FX hear it (FX-RING) */
/* Both 24-bit channels through the nonlinear filter. The scope still takes blk's mono mix. */
static int32_t mml[M2K_TRACKS][M2K_SUB], mmr[M2K_TRACKS][M2K_SUB];
/* Stable for the entire render, including a pipelined FX chain. */
static uint8_t track_clip;
static int32_t tpan[M2K_TRACKS];              /* each track's PAN as its last block took it (Q8): FX-RING hears the track
                                               * before panned, as the Monomachine's does (the track's own block sets it:
                                               * the same on one core and two) */
/* Connections that cross the two halves of a pipelined chain. While
 * the worker advances the prefix, the suffix reads this block's copy.
 * RING can also hear back two tracks via EXT. */
static struct {
    int16_t pre[2][M2K_SUB], post[M2K_SUB], side[M2K_SUB];
    int32_t stereo[2][M2K_SUB];        /* MM's post-LEVEL NEIBOR */
    int32_t pan;
    int active;                       /* first track in the suffix, or 0 */
} bridge;

static inline int32_t fx_pan(int ti)
{
    return ti && ti == bridge.active ? bridge.pan : ti ? tpan[ti - 1] : 64 * 256;
}
static inline int mm_machine(int m)
{
    return m == M_SID || m == M_GSIN || m == M_GNOI || m == M_FMS || m == M_FMD || m == M_FMP || m == M_SAW || m == M_PUL || m == M_ENS ||
           m == M_FXR || m == M_VOX || m == M_FXD || m == M_FXC;
}

static inline int filter_tune(int m)
{
    return mm_machine(m) && (m < M_FXC || m > M_FXD);
}

/* 128 steps per octave at step 1024 = 932.33 Hz, on the 20 Hz .. 20 kHz axis. */
static inline int filter_screen(int step) { return CLAMP(((step * 815) >> 10) - 250, 0, 1016); }

/* Only a knob or lock set above 127 opts into extra gain. An old LFO
 * sweep that reaches the ceiling must still stop at exactly 127. */
static inline int gain_param(int id) { return id == P_VOL || id == P_LEVL; }
static inline int32_t P8(const trk_t *t, int id)
{
    int32_t v = (int32_t)t->eff[id] * 256 + t->mod[id];
    const int top = gain_param(id) && t->eff[id] > 127 ? M2K_GAIN_MAX : 127;
    return CLAMP(v, 0, top * 256);
}
static inline int32_t P7(const trk_t *t, int id) { return P8(t, id) >> 8; }
/* bipolar, -64..63 (Q8) */
static inline int32_t PB8(const trk_t *t, int id) { return P8(t, id) - 64 * 256; }
/* a choice of n */
static inline int32_t PN(const trk_t *t, int id, int n) { return (P7(t, id) * n) >> 7; }
/* an LFO's TRCK: 0..127 the first six tracks as ever ((v * 6) >> 7), 128 on the tracks past them (format 21's
 * seventh, eighth: out of the knob's 0..127, so a pattern of six reads and sounds as it did in any build) */
#define TRCK_PAST 128
static inline int trck_of(int v) { return v < TRCK_PAST ? (v * M2K_TRACKS6) >> 7 : M2K_TRACKS6 + v - TRCK_PAST; }
/* the track an LFO moves: its modulated TRCK on the first six (one past them stands) */
static inline int lfo_trk(const trk_t *t, int id)
{
#if M2K_TRACKS > M2K_TRACKS6
    if (t->eff[id] >= TRCK_PAST) { int k = trck_of(t->eff[id]); return k < M2K_TRACKS ? k : M2K_TRACKS - 1; }
#endif
    return PN(t, id, M2K_TRACKS6);
}
/* a table between its entries at a parameter's Q8 (its LFO's share in it): an LFO glides through a law, never steps;
 * a whole value reads the entry itself, as the knob always has */
static uint32_t tq_u32_mid(const uint32_t *T, int32_t q8)       /* (out of line: a modulated value's, rare) */
{
    uint32_t a = T[q8 >> 8], b = T[(q8 >> 8) + 1], f = (uint32_t)q8 & 255u;
    return b >= a ? a + mulu_hi(b - a, f, 8) : a - mulu_hi(a - b, f, 8);
}
static inline uint32_t tq_u32(const uint32_t *T, int32_t q8) { return q8 & 255 ? tq_u32_mid(T, q8) : T[q8 >> 8]; }
static inline int32_t tq_u16(const uint16_t *T, int32_t q8)    /* (16-bit steps by a byte's share: a word) */
{
    int32_t a = T[q8 >> 8], f = q8 & 255;
    return f ? a + ((((int32_t)T[(q8 >> 8) + 1] - a) * f) >> 8) : a;
}
static inline int32_t tq_i16(const int16_t *T, int32_t q8)
{
    int32_t a = T[q8 >> 8], f = q8 & 255;
    return f ? a + ((((int32_t)T[(q8 >> 8) + 1] - a) * f) >> 8) : a;
}
/* a parameter times k, its share of a step too (P7 x k on a whole value; P8 x k under 2^31: k under 66000) */
static inline int32_t PK(const trk_t *t, int id, int32_t k) { return (P8(t, id) * k) >> 8; }

/* ------------------------------------------------------------------------------------------------ machines */

/* PolyBLEP saw, -32768..32767; inv = 0xFFFFFFFF / inc */
static inline int32_t blep_saw(uint32_t ph, uint32_t inc, uint32_t inv)
{
    int32_t s = (int32_t)(ph >> 16) - 32768;
    if (ph < inc) {
        uint32_t t = (ph * inv) >> 16;
        int32_t p = 2 * (int32_t)t - (int32_t)((t * t) >> 16) - 65536;
        s -= p >> 1;
    } else if (~ph < inc) {
        uint32_t u = (~ph * inv) >> 16, w = 65536 - u;
        s -= (int32_t)((w * w) >> 16) >> 1;
    }
    return s;
}

static inline int32_t fold16(int32_t y)
{
    int32_t p = (y + 32768) & 0x1FFFF;
    if (p > 65535) p = 131071 - p;
    return p - 32768;
}

static inline uint32_t noise_step(uint32_t *s) { uint32_t x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; *s = x; return x; }

#define HOLD_K (M2K_SR * 60u * 8u / M2K_SUB)   /* HOLD's control blocks a step at 1 BPM, Q8 (a step is 1 / 32 beat) */
#define RG_IN 256                      /* FX-RING's input: a track's 16 bits (tvol) as the Monomachine's 24, full scale to full scale */
static const uint16_t METAL_HZ[6] = {205, 304, 370, 523, 540, 800};

/* FM+DYN's depth at a point of its law (Q8 steps, 0..256), between table entries (rising, steps under 2^13) */
static inline uint32_t fmd_at(int32_t v8)
{
    int32_t i = v8 >> 8;
    if (i >= 256) return T_FMDV[256];
    return T_FMDV[i] + (((T_FMDV[i + 1] - T_FMDV[i]) * (uint32_t)(v8 & 255)) >> 8);
}

/* log2 in Q8 of x (x >= 1), and 2^(y / 256) in Q16 (y may be negative) */
static int32_t ilog2_q8(uint32_t x)
{
    if (!x) return 0;
    int p = 31;
    while (!(x >> p)) p--;
    uint32_t m = p >= 8 ? (x >> (p - 8)) & 255 : (x << (8 - p)) & 255;
    return p * 256 + T_LOG2M[m];
}
static uint32_t iexp2_q16(int32_t y)
{
    int32_t i = y >> 8;
    uint32_t f = T_EXP2F[y & 255];
    if (i >= 15) return 0x7FFFFFFFu;
    if (i < -16) return 0;
    return i >= 0 ? f << i : f >> -i;
}

/* FM+'s 24 ratio steps from a knob's 0..127, as the Monomachine's sound steps them (tools/ref/chain_fmstep43.spec): a
 * step begins at 5, 11, 16, 21, 27 .. 117, 123, rounded, where its screen (and the expert's sheet read off it) begins
 * eight of them a value later, at 6, 22, 38 .. 118 */
static inline int fr24(int v) { return (v * 24 + 8) >> 7; }

/* the DRM- drums: voice design after the Erica Synths LXR drum voices (GPL-3.0-only), MONO2K's own fixed point. Their
 * ramps fall a block at the LXR's time laws (T_DRM_RA, T_DRM_RD: its 64-sample steps as four of ours), shaped by its
 * curve: out(1/2) = c / 127, c x / ((127 - c) + (2c - 127) x), x and out Q15, one division a block */
static inline int32_t drm_curve(int32_t x, int32_t c)
{
    if (x <= 0) return 0;
    if (x >= 32768) return 32768;
    uint32_t num = (uint32_t)(c * x) << 8;                                   /* c x < 2^22 */
    uint32_t den = (uint32_t)((127 - c) * 32768 + (2 * c - 127) * x) >> 7;    /* 256 at least */
    return (int32_t)(num / den);
}
static inline int32_t drm_c(int v) { return 1 + ((v * 252 + 127) >> 8); }      /* a knob to c 1..126 */
static inline uint32_t drm_fall(uint32_t r, uint32_t d) { return r > d ? r - d : 0; }
#define DRM_K 18454938u                /* the snare's noise filter: Q 0.91 (k Q24) */
/* a carrier: SIN TRI SAW SQR, or NOIS (a new value each cycle of its pitch, held) */
static inline int32_t drm_wave(int w, uint32_t ph, uint32_t inc, uint32_t inv, trk_t *t, uint32_t prev)
{
    switch (w) {
    case 0: return sinp(ph);
    case 1: { int32_t s = (int32_t)(ph >> 15) - 65536; return (s < 0 ? -s : s) - 32768; }
    case 2: return -blep_saw(ph, inc, inv);                                  /* falling, as the LXR's */
    case 3: return (blep_saw(ph, inc, inv) - blep_saw(ph + 0x80000000u, inc, inv)) >> 1;
    default:
        if (ph < prev) t->ms[2] = (int32_t)noise_step(&t->lfsr) >> 16;
        return t->ms[2];
    }
}

/* a trig over a sounding note (legato: the amp over XF_MIN; an ATK 0 hit, over one heard past XF_HIT) on a machine
 * that restarts its oscillators or its PW sweep: the old state plays on for XF_N blocks, crossfaded into the new on a
 * smooth step (no kink at either end), from no louder than it was heard (xf_old); 2.9 ms, MONO2K's own declick: the
 * Monomachine restarts these at every trig, sounding or not (chain_fm26, ens18, pul38, sid36), so a sounding one
 * stepped (1.6.2). Its GND-SIN runs free (chain_kick40), MONO2K's starts at zero, as calibrated: run free on a legato
 * trig alone, it moved bank A's basses against their kicks (A04 0.8 dB louder), so it crossfades too. A fresh note
 * starts as it always has. The drums restart hard: their restart is the hit */
#define XF_N 8
#define XF_SH 7                        /* log2 of its samples */
#define XF_MIN 32                      /* the amp, Q15: under -60 dB a step is not heard */
#define XF_HIT 328                     /* an ATK 0 hit's: the track heard under -40 dBFS before it (its last block's peak) */
static int xf_machine(const trk_t *t, int m)
{
    switch (m) {
    case M_WAV: return 1;              /* (GND-SIN, the FM+, the SWAVEs and VO-6 are the Monomachine's, m2k_mm.c: they run on) */
    default: return 0;
    }
}
/* the crossfade's share of the new at its K-th sample (1 .. 2^XF_SH): 3 w^2 - 2 w^3, Q12 */
static inline int32_t xf_w(int32_t k) { return (k * k * (3 * (1 << XF_SH) - 2 * k)) >> (3 * XF_SH - 12); }

static void mach_trig(trk_t *t, int m, int legato)
{
    t->xf = 0;
    if (legato && xf_machine(t, m)) {
        m_cpy(t->xph, t->ph, sizeof t->ph);
        m_cpy(t->xms, t->ms, sizeof t->ms);
        m_cpy(t->xmenv, t->menv, sizeof t->menv);
        t->xf = XF_N;
        t->xlev = (int32_t)(t->aenv >> 15);
    }
    t->menv[0] = t->menv[1] = t->menv[2] = 1u << 30;
    switch (m) {
    case M_FMS: case M_FMD: case M_FMP: case M_SAW: case M_PUL: case M_ENS: case M_VOX: case M_SID:
        /* the Monomachine's: the FM+ envelopes, SWAV-PULS's PW sweep (PWRS) and VO-6's consonant and vowel start again
         * with the next block, every phase runs on (GND-SIN's too: no trig restarts it) */
        t->mm_trig = 1;
        break;
    case M_WAV:                        /* (legato: the sync's master too, so it does not jump the new a cycle on) */
        t->ph[0] = t->ph[1] = 0;
        if (legato) t->ph[2] = 0;
        break;
    case M_DKIK:                       /* the phases from the sine's rising zero crossing; the snap and the click */
        t->ph[0] = t->ph[1] = 0;
        t->ms[2] = 0;
        t->ms[0] = 32767;
        t->ms[1] = P7(t, P_SYN + 7) * 258;
        break;
    case M_DSNR:                       /* the tone from its start; the clap's repeats */
        t->ph[0] = 0;
        t->ms[5] = 0;
        t->ms[3] = PN(t, P_SYN + 6, 16);
        break;
    case M_DHAT: case M_DCYM:          /* the three from their start; the amp from where it is (a hit chokes the last) */
        t->ph[0] = t->ph[1] = t->ph[2] = 0;
        t->ms[5] = m == M_DCYM && P7(t, P_SYN + 6);
        if (t->ms[5]) t->menv[1] = 0;
        break;
    default:
        break;
    }
}

/* another machine on a sounding track (SET MACHINE, a sound loaded, a pattern change): the state is the last one's,
 * which read as this one's can be anything (a full-scale block, seconds of silence, overflows). It starts from rest,
 * as a trig starts it */
static void machine_reset(int ti, int m)
{
    trk_t *t = &trk[ti];
    m_set(t->ph, 0, sizeof t->ph);
    m_set(t->ms, 0, sizeof t->ms);
    m_set(t->gn, 0, sizeof t->gn);
    m_set(t->vo, 0, sizeof t->vo);
    if (m == M_GSIN || m == M_GNOI) mm_gnd_init(&t->mm.g);
    else if (m == M_FMS || m == M_FMD || m == M_FMP) mm_fm_init(&t->mm.f);
    else if (m == M_SAW || m == M_PUL || m == M_ENS) mm_sw_init(&t->mm.s, m == M_SAW ? MM_SAW : m == M_PUL ? MM_PULS : MM_ENS);
    else if (m == M_SID) mm_sid_init(&t->mm.sid);
    else if (m == M_FXR) mm_ring_init(&t->mm.r);
    else if (m == M_FXC) mm_ch_init(&t->mm.h, P8(t, P_SYN) << 8);
    else if (m == M_FXD) mm_dx_init(&t->mm.x);
    else if (m == M_VOX) {
        const int32_t voc[2] = {P8(t, P_SYN) << 8, P8(t, P_SYN + 1) << 8};      /* (its init reads VOC1 and VOC2) */
        mm_vo_init(&t->mm.v, voc);
    }
    if (m == M_ENS) m_set(ens_line(ti), 0, sizeof ens_first);
    mach_trig(t, m, 0);
    t->mach = (uint8_t)m;
}

/* GND-PERC's COLR (-64..63) to its one-pole's coefficient, on its low-pass side or its high-pass side */
static inline int32_t gprc_colr(int32_t c, int low)
{
    return low ? T_OP[CLAMP(127 + c * 3 / 2, 20, 127)] : T_OP[CLAMP(c * 8 / 5, 0, 102)];
}

#define MM_OUT(i, v) (mml[ti][i] = (v), o[i] = (int16_t)sat16(mml[ti][i] >> 6))   /* its 24 bits; blk's 16 for who looks */

/* At most one chorus can borrow the worker per block. A voice can fall asleep when its
 * envelope advances, so only commit the predicted state if mach_fx actually runs. */
static int par_ch = -1;
static struct {
    mm_ch_t state;
    int32_t taps[2][M2K_SUB];
} ch_read HIGH_BUF;

/* Keep the stereo buffers in one frame, off the other machines' stacks. FX-RING hears the neighbour
 * after VOL, clipping and LEV. DYNAMIX and CHORUS hear it before VOL so VOL 0 leaves only the effect.
 * The former two can work out one side at centre pan (the mean pan gain). CHORUS always uses both
 * gains and keeps the neighbour's stereo image, including a previous chorus. */
MM_BLOCK mach_fx(int ti, int m, int32_t pitch)
{
    trk_t *t = &trk[ti];
    int16_t *o = blk[ti];
    if (!ti && m == M_FXC) {
        for (int i = 0; i < M2K_SUB; i++) { MM_OUT(i, 0); mmr[ti][i] = 0; }
        return;
    }
    int32_t ctl[8], in[2][M2K_SUB], y[2][M2K_SUB];
    for (int k = 0; k < 8; k++) ctl[k] = P8(t, P_SYN + k) << 8;
    const int32_t sp = fx_pan(ti);
    const int alike = track_clip != CLIP_MM && m != M_FXC && sp == 64 * 256;
    const int cross = ti && ti == bridge.active;
    if (track_clip == CLIP_MM) {
        if (!ti) m_set(in, 0, sizeof in);
        else if (cross) m_cpy(in, bridge.stereo, sizeof in);
        else {
            m_cpy(in[0], mml[ti - 1], sizeof in[0]);
            m_cpy(in[1], mmr[ti - 1], sizeof in[1]);
        }
    } else {
        const int pp = mm_sat(mm_shl(mm_mpy(0x408e05, sp << 8), 1)) >> 12;
        int32_t gr = mm_wave[pp & 0x1fff], gl = mm_wave[(pp + 0x801) & 0x1fff];
        if (alike) gl = gr = (gl + gr) >> 1;
        const int16_t *src = cross ? (m == M_FXR ? bridge.post : bridge.pre[1]) :
                             ti ? (m == M_FXR ? tvol[ti - 1] : tout[ti - 1]) : 0;
        const int16_t *sd = cross ? bridge.side : ti ? tside[ti - 1] : 0;
#ifdef M2K_PI32_DSP
        extern void m4k_input(const int16_t *, const int16_t *, const int32_t *, int32_t (*)[M2K_SUB]);
        const int32_t pan[] = {gl, gr, alike};
        if (src) m4k_input(src, m == M_FXC ? sd : 0, pan, in);
        else m_set(in, 0, sizeof in);
#else
        for (int i = 0; i < M2K_SUB; i++) {
            const int32_t v = src ? src[i] : 0;
            const int32_t side = m == M_FXC ? sd[i] : 0;
            in[0][i] = mm_sat(mm_mpy((v + side) * RG_IN, gl));
            if (!alike) in[1][i] = mm_sat(mm_mpy((v - side) * RG_IN, gr));
        }
#endif
    }
    if (m == M_FXC && par_ch == ti) {
        t->mm.h = ch_read.state;
        mm_ch_mix(&t->mm.h, mach_line(ti)->ch, ctl, in, ch_read.taps, y);
    } else if (m == M_FXC) mm_ch_block(&t->mm.h, mach_line(ti)->ch, ctl, in, y);
    else if (m == M_FXD) mm_dx_block(&t->mm.x, ctl, in, alike, y);
    else {
        /* EXT uses the track two before, in place of the unit's external audio input. */
        const int32_t ring[4] = {ctl[0], ctl[1], ctl[3], ctl[7]};
        int32_t ex[M2K_SUB];
        const unsigned cross_ext = (unsigned)(ti - bridge.active);
        const int16_t *ext = bridge.active && cross_ext < 2 ? bridge.pre[cross_ext] :
                             ti > 1 ? tout[ti - 2] : 0;
        /* With EXT at zero that track can be running on the other CPU. */
        if (ring[1] && ext)
            for (int i = 0; i < M2K_SUB; i++) ex[i] = ext[i] * RG_IN;
        else m_set(ex, 0, sizeof ex);
        mm_ring_block(&t->mm.r, ring, mm_pitch(pitch, 64 * 256), in, ex, alike, y);
    }
    for (int i = 0; i < M2K_SUB; i++) {
        mml[ti][i] = y[0][i]; mmr[ti][i] = y[1][i];
        o[i] = (int16_t)sat16((y[0][i] + y[1][i]) >> 7);
    }
}

/* the machines: fill blk with 16 samples */
MM_BLOCK mach_instrument(int ti, int m, int32_t pitch)
{
    trk_t *t = &trk[ti];
    int16_t *o = blk[ti];
    int32_t *x24 = mml[ti];  /* mono machines write the filter input directly */
    const uint8_t *e = t->eff;
    (void)e;
    switch (m) {
    case M_GSIN: {                     /* FOLD SUB NOIS PDEP PDEC CLIK HARM TUNE: the Monomachine's page is TUNE alone, on
                                        * H (CC 55); A..G are MONO2K's own, nothing at init (a sine, as its) */
        /* the sine is the Monomachine's, bit for bit (m2k_mm.c): off its table at a quarter of full scale (32767
         * here), its step ramped across the block, running on through a trig; HARM and SUB ride its phase */
        int32_t env = (int32_t)(t->menv[0] >> 15);
        int32_t pq = pitch + ((PK(t, P_SYN + 3, 24) * env) >> 15);
        t->menv[0] = mulu_hi(t->menv[0], tq_u32(T_ENV_COEF, P8(t, P_SYN + 4)), 31);
        int32_t fold = P8(t, P_SYN + 0), sub = tq_u16(T_VOL, P8(t, P_SYN + 1));
        int32_t noi = tq_u16(T_VOL, P8(t, P_SYN + 2)) >> 1;
        int32_t harm = tq_u16(T_VOL, P8(t, P_SYN + 6));
        int32_t clk = ((int32_t)(t->menv[1] >> 15) * P8(t, P_SYN + 5)) >> 15;  /* 2^15 by 2^15 */
        t->menv[1] = mulu_hi(t->menv[1], 1700000000u, 31);
        int32_t x[M2K_SUB];
        uint32_t ph[M2K_SUB];
        mm_sin(&t->mm.g, mm_freq(mm_pitch(pq, P8(t, P_SYN + 7))), x, ph);
        if (!(harm | fold | sub | noi | clk)) {                             /* the sine alone: its 24 bits */
            for (int i = 0; i < M2K_SUB; i++) {
                t->ph[1] += (ph[i] - t->ph[0]) >> 1;
                t->ph[0] = ph[i];
                MM_OUT(i, x[i]);
            }
            break;
        }
        for (int i = 0; i < M2K_SUB; i++) {
            int32_t s = x[i] >> 6;
            if (harm) s += (sinp(ph[i] * 2) * harm) >> 16;
            if (fold) s = fold16((s * (256 + (fold >> 4))) >> 8);
            if (sub) s += (sinp(t->ph[1]) * sub) >> 15;
            uint32_t n = noise_step(&t->lfsr);
            if (noi) s += (((int32_t)n >> 16) * noi) >> 15;
            if (clk) s += (((int32_t)n >> 16) * clk) >> 15;
            t->ph[1] += (ph[i] - t->ph[0]) >> 1;                           /* the sub: half the sine's way */
            t->ph[0] = ph[i];
            MM_OUT(i, sat16(s) * 64);                                      /* (MONO2K's own additions are 16-bit) */
        }
        break;
    }
    case M_GPRC: {                     /* COLR S&H META MSPR PDEP PDEC GRIT - */
        int32_t env = (int32_t)(t->menv[0] >> 15);
        int32_t pq = pitch + ((PK(t, P_SYN + 4, 24) * env) >> 15);
        t->menv[0] = mulu_hi(t->menv[0], tq_u32(T_ENV_COEF, P8(t, P_SYN + 5)), 31);
        /* COLR -64..63: darker (a lowpass falling to ~300 Hz) or thinner (a highpass rising to ~5 kHz); between steps too */
        int32_t c8 = PB8(t, P_SYN + 0), colr = c8 >> 8, cf = c8 & 255;
        int32_t a = gprc_colr(colr, c8 < 0);
        if (cf) a += ((gprc_colr(colr + 1, c8 < 0) - a) * cf) >> 8;
        int32_t sh = P8(t, P_SYN + 1);
        uint32_t shinc = sh ? inc_of(pq - 24 * 64 + (sh >> 3)) : 0;
        int32_t meta = tq_u16(T_VOL, P8(t, P_SYN + 2));
        int32_t spread = 256 + PK(t, P_SYN + 3, 6);
        int32_t grit = P8(t, P_SYN + 6) >> 1;                               /* Q7 of a step */
        uint32_t minc[6];
        if (meta) {
            uint32_t base = inc_of(pq) >> 2;                     /* 1 at C4-ish: scale the 808's set by the note */
            for (int k = 0; k < 6; k++) minc[k] = mulu_hi(base, (uint32_t)METAL_HZ[k] * (uint32_t)spread, 13);
        }
        if (!t->ms[2]) t->ms[2] = 1;
        for (int i = 0; i < M2K_SUB; i++) {
            int32_t n;
            int clock = 1;
            if (sh) {
                uint32_t p = t->ph[0];
                t->ph[0] += shinc;
                clock = t->ph[0] < p;
            }
            if (clock) {
                int32_t w = (int32_t)noise_step(&t->lfsr) >> 16;
                if (grit) {            /* GRIT: towards the 93-step loop of an 8-bit console's short noise */
                    uint32_t x = (uint32_t)t->ms[2];
                    uint32_t bit = (x ^ (x >> 6)) & 1u;
                    x = (x >> 1) | (bit << 14);
                    t->ms[2] = (int32_t)x;
                    int32_t nes = (x & 1u) ? 24000 : -24000;
                    w += ((nes - w) * grit) >> 14;                          /* 2^17 by 2^14 */
                }
                t->ms[0] = w;
            }
            n = t->ms[0];
            /* colour: one-pole low (below 64) or the rest of it (above) */
            t->ms[1] += ((n - t->ms[1]) * a) >> 15;
            int32_t s = c8 < 0 ? t->ms[1] : c8 > 0 ? n - t->ms[1] : n;
            if (meta) {
                int32_t m6 = 0;
                for (int k = 0; k < 6; k++) { t->ph[2 + k] += minc[k]; m6 += (t->ph[2 + k] >> 31) ? 5400 : -5400; }
                s = s + (int32_t)mul_sh(m6 - s, meta, 15);                 /* COLR's thin noise and m6 apart: past 2^16 */
            }
            o[i] = (int16_t)sat16(s);
        }
        break;
    }
    case M_GNOI: {                     /* ST RED STON - - - - TUNE */
        /* the Monomachine's GND-NOIS, bit for bit (m2k_mm.c): the same at every note (the filter follows the note and
         * TUNE). Keep both channels at 24 bits */
        const int32_t syn[3] = {P8(t, P_SYN + 0) << 8, P8(t, P_SYN + 1) << 8, P8(t, P_SYN + 2) << 8};
        int32_t x[2][M2K_SUB];
        mm_nois(&t->mm.g, syn, x);
        for (int i = 0; i < M2K_SUB; i++) {
            mml[ti][i] = x[0][i]; mmr[ti][i] = x[1][i];
            o[i] = (int16_t)sat16((x[0][i] + x[1][i]) >> 7);
        }
        break;
    }
    case M_SID: {
        int32_t syn[7];
        for (int k = 0; k < 7; k++) syn[k] = P8(t, P_SYN + k) << 8;
        mm_sid_block(&t->mm.sid, syn, mm_pitch(pitch, P8(t, P_SYN + 7)), t->prch, t->mm_trig, x24);
        t->mm_trig = 0;
        for (int i = 0; i < M2K_SUB; i++) o[i] = (int16_t)sat16(x24[i] >> 6);
        break;
    }
    case M_FMS: case M_FMP: case M_FMD: {
        /* the Monomachine's FM+STAT, FM+PAR and FM+DYN, bit for bit (m2k_mm.c), on their pages:
         * 1FRQ 1FIN 1ENV 1FB 2FRQ 2VOL TONE TUNE / 1FRQ 1ENV 2FRQ 2ENV 3FRQ 3ENV TONE TUNE / 1FRQ 1FEN 1VOL 1VEN 2FRQ
         * 2ENV 2FB TUNE. A knob is its block word (its LFO's share in the low bits); out of the machine 24 bits, a
         * carrier at an eighth of full scale */
        int32_t syn[7];
        for (int k = 0; k < 7; k++) syn[k] = P8(t, P_SYN + k) << 8;
        mm_fm_block(&t->mm.f, m == M_FMS ? MM_STAT : m == M_FMP ? MM_PAR : MM_DYN, syn,
                    mm_pitch(pitch, P8(t, P_SYN + 7)), t->mm_trig, x24);
        t->mm_trig = 0;
        for (int i = 0; i < M2K_SUB; i++) o[i] = (int16_t)sat16(x24[i] >> 6);
        break;
    }
    case M_SAW: case M_PUL: {
        /* the Monomachine's SWAVE-SAW and SWAVE-PULS, bit for bit (m2k_mm.c), on their pages: UNIL UNIW UNIX DRFT SUBX
         * SUB1 SUB2 TUNE / UNIL UNIW SUB1 SUB2 PW PWAD PWRS TUNE. DRFT is MONO2K's own, on the knob the Monomachine
         * leaves free: the pitch wandering */
        int32_t pq = pitch, drift = m == M_SAW ? P8(t, P_SYN + 3) : 0;
        if (drift) {
            if (!t->drng) t->drng = 0x6C8E9CF5u ^ ((uint32_t)ti + 1u) * 0x9E3779B9u;   /* its own: either core, any order */
            t->ms[4] += (((int32_t)(noise_step(&t->drng) >> 20) - 2048) * drift) >> 17;   /* 2^11 by 2^15 */
            t->ms[4] = CLAMP(t->ms[4], -(drift >> 5), drift >> 5);
            pq += t->ms[4] >> 6;
        }
        int32_t syn[7];
        for (int k = 0; k < 7; k++) syn[k] = P8(t, P_SYN + k) << 8;
        mm_sw_block(&t->mm.s, m == M_SAW ? MM_SAW : MM_PULS, syn, mm_pitch(pq, P8(t, P_SYN + 7)), t->mm_trig, x24);
        t->mm_trig = 0;
        for (int i = 0; i < M2K_SUB; i++) o[i] = (int16_t)sat16(x24[i] >> 6);
        break;
    }
    case M_ENS: {                      /* PCH2 PCH3 PCH4 WAVE PW CHRL CHRW TUNE */
        /* ENS is mono into the filter. Its own stereo chorus follows the filter below. */
        int32_t syn[7];
        for (int k = 0; k < 7; k++) syn[k] = P8(t, P_SYN + k) << 8;
        mm_sw_block(&t->mm.s, MM_ENS, syn, mm_pitch(pitch, P8(t, P_SYN + 7)), 0, x24);
        t->mm_trig = 0;
        for (int i = 0; i < M2K_SUB; i++) o[i] = (int16_t)sat16(x24[i] >> 6);
        break;
    }
    case M_WAV: {                      /* WAVE SCAN STIM SYNC BITS DTUN MIX2 STEP */
        int32_t env = (int32_t)(t->menv[0] >> 15);
        if (P8(t, P_SYN + 2) < 127 * 256) t->menv[0] = mulu_hi(t->menv[0], tq_u32(T_ENV_COEF, P8(t, P_SYN + 2)), 31);
        /* the bank: MONO2K's 32 across WAVE's range (as it always was), or the owner's 64 two values a wave (an even
         * WAVE is one exactly, an odd one between two) */
        int big = PN(t, P_WBNK, 2), last = big ? 63 : 31;
        const int16_t *bank = big ? T_WAVES64 : T_WAVES;
        int32_t scan = (PB8(t, P_SYN + 1) * 2 * env) >> 15;
        int32_t pos = big ? (P8(t, P_SYN + 0) >> 1) + scan * 63 / 128
                          : (P8(t, P_SYN + 0) * 31) / 127 + scan * 31 / 128;      /* Q8 wave index */
        pos = CLAMP(pos, 0, last * 256);
        const int16_t *wa = &bank[(pos >> 8) * 256], *wb = &bank[CLAMP((pos >> 8) + 1, 0, last) * 256];
        /* a cycle's mean, out at playback for the owner's 64 (up to -29 % of the peak: a step at every trig, 13-17 dB
         * more under 60 Hz there, measured), and the gain that keeps a cycle so in 16 bits (four waves, to 32000); the
         * waves keep theirs, MONO2K's 32 play as they always have */
        int ia = pos >> 8, ib = CLAMP(ia + 1, 0, last);
        int32_t dca = big ? T_WAVES64_DC[ia] : 0, dcb = big ? T_WAVES64_DC[ib] : 0;
        int32_t ga = big ? T_WAVES64_G[ia] : 16384, gb = big ? T_WAVES64_G[ib] : 16384;
        int32_t dc = dca + (((dcb - dca) * (pos & 255)) >> 8), g = ga + (((gb - ga) * (pos & 255)) >> 8);
        int32_t wf = pos & 255;
        uint32_t inc = inc_of(pitch);
        uint32_t sinc = mulu_hi(inc, 256 + (uint32_t)PK(t, P_SYN + 3, 14), 8);
        uint32_t inc2 = inc_of(pitch + (PB8(t, P_SYN + 5) >> 5));
        int bits = 16 - (P7(t, P_SYN + 4) * 14 >> 7);                      /* (bits and STEP are steps) */
        int32_t mix2 = tq_u16(T_VOL, P8(t, P_SYN + 6));
        int stp = P7(t, P_SYN + 7) * 6 >> 7;   /* 0: smooth .. 5: 8 steps per cycle */
        uint32_t qmask = stp ? ~((1u << (24 + stp)) - 1) : 0xFFFFFFFFu;
        for (int i = 0; i < M2K_SUB; i++) {
            uint32_t pm = t->ph[2];
            t->ph[2] += inc;
            if (t->ph[2] < pm) t->ph[0] = 0;           /* hard sync to the master */
            uint32_t p = t->ph[0] & qmask;
            int32_t j = (int32_t)(p >> 24), f = stp ? 0 : (int32_t)((p >> 16) & 255);
            int32_t a = wa[j] + (((wa[(j + 1) & 255] - wa[j]) * f) >> 8);
            int32_t b = wb[j] + (((wb[(j + 1) & 255] - wb[j]) * f) >> 8);
            int32_t s = a + (((b - a) * wf) >> 8);
            s = ((s - dc) * g) >> 14;  /* the owner's waves play without their DC: no thump at a trig (wave_check) */
            if (mix2) {
                uint32_t q = t->ph[1] & qmask;
                int32_t j2 = (int32_t)(q >> 24);
                int32_t a2 = wa[j2];
                if (!stp) a2 += ((wa[(j2 + 1) & 255] - a2) * (int32_t)((q >> 16) & 255)) >> 8;
                s += ((((a2 - dca) * ga) >> 14) * mix2) >> 15;
                s = (s * 3) >> 2;
            }
            t->ph[0] += sinc;
            t->ph[1] += inc2;
            if (bits < 16) s = (s >> (16 - bits)) * (1 << (16 - bits));     /* a multiply: no left shift of a negative */
            o[i] = (int16_t)sat16(s);
        }
        break;
    }
    case M_DKIK: {                     /* WAVE PDEP PDEC PCRV FM FMFR SNAP CLIK */
        /* the drum voice: a carrier swept f0 (1 + A P) in hertz (A = 32 (PDEP / 127)^2, x33 at most), P a ramp falling
         * at PDEC's time on PCRV's curve; FM by a sine at FMFR semitones from the note, its depth riding P (a clang in
         * the attack, pure in the tail); the snap a blip of pitch, s^2 x 24 x SNAP over 7 ms; a 1 ms click on top */
        int w = PN(t, P_SYN + 0, 4);
        if (!(t->ms[2]++ & 3)) {       /* the sweep and the snap a step every 64 samples, as the LXR's (its attack) */
            int32_t c8 = P8(t, P_SYN + 3), e = (int32_t)(t->menv[0] >> 15);
            int32_t pc = drm_curve(e, drm_c(c8 >> 8));
            if (c8 & 255) pc += ((drm_curve(e, drm_c((c8 >> 8) + 1)) - pc) * (c8 & 255)) >> 8;   /* PCRV between steps */
            t->menv[0] = drm_fall(t->menv[0], 4 * tq_u32(T_DRM_RA, P8(t, P_SYN + 2)));
            int32_t sn = t->ms[0];
            t->menv[2] = 65536u + (uint32_t)((tq_u16(T_DRM_PAMT, P8(t, P_SYN + 1)) * pc) >> 7)
                         + (uint32_t)((((sn * sn) >> 15) * PK(t, P_SYN + 6, 48)) >> 7);
            t->ms[0] = sn > 6552 ? sn - 6552 : 0;
            t->ms[3] = pc;
        }
        int32_t pc = t->ms[3];
        uint32_t mul = t->menv[2];
        int64_t ic = mul64_sh(inc_of(pitch), (int32_t)mul, 16);            /* (an increment up to 2^32, mul 2^30) */
        uint32_t inc = ic > 0x7FFF0000u ? 0x7FFF0000u : (uint32_t)ic, inv = 0xFFFFFFFFu / (inc | 1u);
        uint32_t minc = inc_of(pitch + (PB8(t, P_SYN + 5) >> 2));
        int32_t amt = PK(t, P_SYN + 4, 258);
        int32_t fmd = (amt * pc) >> 15;                                     /* both Q15 */
        int sh = w ? 4 : 2;                                /* a cycle of phase at full on the sine, four on the others */
        int32_t clk = t->ms[1];
        for (int i = 0; i < M2K_SUB; i++) {
            uint32_t off = 0;
            if (fmd) off = (uint32_t)(((sinp(t->ph[1]) * amt) >> 15) * fmd) << sh;
            int32_t y = (drm_wave(w, t->ph[0] + off, inc, inv, t, 0) * 29491) >> 15;   /* -0.9 dB: room for the click */
            if (clk) { y += clk; clk -= (clk * 734 + 32767) >> 15; }
            t->ph[0] += inc;
            t->ph[1] += minc;
            o[i] = (int16_t)sat16(y);
        }
        t->ms[1] = clk;
        break;
    }
    case M_DSNR: {                     /* TONE PDEP PDEC NOIS MIX NFLT CLAP CSPC */
        /* the snare: a tone swept as the drum's (its curve fixed, fast with a long tail) and a sample-and-hold noise at
         * NOIS (22 kHz at 127, not on the note), crossfaded by MIX; NFLT filters the noise alone (below 64 a lowpass down
         * from 18 kHz, above a highpass up from 100 Hz); CLAP repeats the hit: so many quick falls at CSPC's spacing,
         * then the track's AMP from the top */
        int w = PN(t, P_SYN + 0, 4);
        if (!(t->ms[5]++ & 3)) {       /* the sweep a step every 64 samples, as the drum's */
            int32_t pc = drm_curve((int32_t)(t->menv[0] >> 15), 15);
            t->menv[0] = drm_fall(t->menv[0], 4 * tq_u32(T_DRM_RA, P8(t, P_SYN + 2)));
            t->menv[2] = 65536u + (uint32_t)((tq_u16(T_DRM_PAMT, P8(t, P_SYN + 1)) * pc) >> 7);
        }
        int64_t ic = mul64_sh(inc_of(pitch), (int32_t)t->menv[2], 16);
        uint32_t inc = ic > 0x7FFF0000u ? 0x7FFF0000u : (uint32_t)ic, inv = 0xFFFFFFFFu / (inc | 1u);
        int32_t n8 = P8(t, P_SYN + 3);
        uint32_t ninc = (uint32_t)((n8 >> 8) | 1) * 16870877u;                /* 22050 v / 127 Hz */
        if (n8 & 255) ninc += mulu_hi((uint32_t)(((n8 >> 8) + 1) | 1) * 16870877u - ninc, (uint32_t)(n8 & 255), 8);
        int32_t mix = PK(t, P_SYN + 4, 258);
        int32_t nf = PB8(t, P_SYN + 5);                                     /* Q8 */
        if (nf) zsvf_set(&t->vo[0], fg_at(T_FG, nf < 0 ? DRM_LP0 + nf * 9 : DRM_HP0 + nf * 10), DRM_K);
        int32_t g0 = t->ms[4], g1 = 32768;
        if (t->ms[3] > 0) {
            t->menv[1] = drm_fall(t->menv[1], tq_u32(T_DRM_RA, P8(t, P_SYN + 7)));
            g1 = drm_curve((int32_t)(t->menv[1] >> 15), 20);
            if (!t->menv[1] && --t->ms[3] > 0) t->menv[1] = 1u << 30;
        }
        t->ms[4] = g1;
        for (int i = 0; i < M2K_SUB; i++) {
            uint32_t p = t->ph[1];
            t->ph[1] += ninc;
            if (t->ph[1] < p) t->ms[2] = (((int32_t)noise_step(&t->lfsr) >> 16) * 29491) >> 15;
            int32_t n = t->ms[2];
            if (nf) { int32_t lp, hp; zsvf_tick(&t->vo[0], n * 256, &lp, 0, &hp); n = (nf < 0 ? lp : hp) / 256; }
            int32_t y = drm_wave(w, t->ph[0], inc, inv, t, 0);
            t->ph[0] += inc;
            y = (int32_t)(dot(y, 32768 - mix, n, mix) >> 15);
            int32_t g = g0 + (((g1 - g0) * i) >> 4);
            o[i] = (int16_t)sat16((int32_t)mul_sh(y, g, 15));               /* NFLT's resonance takes y past 2^16 */
        }
        break;
    }
    case M_DHAT: case M_DCYM: {        /* CARR M1FR M1 M2FR M2 WAVE CDEC OPEN / CARR M1FR M1 M2FR M2 WAVE ATK DEC */
        /* the hats and the cymbal: three oscillators on the note, each a semitone offset, as the LXR's: the carrier
         * phase-modulated by a sine (M1) and a sample-and-hold noise (M2) at their pitches, their sum saturated; their own
         * amp on its decay law (the track's AMP left open), a hit taking it from where it is. The hats: CDEC, or OPEN's
         * when not 0 (lock it on the open steps), the carrier at half; the cymbal: a rise at ATK's, then DEC's */
        int cym = m == M_DCYM, w = PN(t, P_SYN + 5, 5), slp = cym ? 2 : 6;   /* their curves: the LXR's inits' */
        uint32_t inc = inc_of(pitch + (PB8(t, P_SYN + 0) >> 2)), inv = 0xFFFFFFFFu / (inc | 1u);
        uint32_t i1 = inc_of(pitch + (PB8(t, P_SYN + 1) >> 2)), i2 = inc_of(pitch + (PB8(t, P_SYN + 3) >> 2));
        int32_t g1 = PK(t, P_SYN + 2, 258), g2 = PK(t, P_SYN + 4, 258);
        int32_t a0 = t->ms[4], a1;
        if (t->ms[5]) {
            uint32_t r = t->menv[1] + tq_u32(T_DRM_RA, P8(t, P_SYN + 6));
            t->menv[1] = r >= 1u << 30 ? 1u << 30 : r;
            if (t->menv[1] >= 1u << 30) t->ms[5] = 0;
            a1 = 32768 - drm_curve(32768 - (int32_t)(t->menv[1] >> 15), 127 - slp);       /* the decay's mirror */
        } else {
            int32_t dv = cym || P7(t, P_SYN + 7) ? P8(t, P_SYN + 7) : P8(t, P_SYN + 6);
            t->menv[1] = drm_fall(t->menv[1], tq_u32(T_DRM_RD, dv));
            a1 = drm_curve((int32_t)(t->menv[1] >> 15), slp);
        }
        t->ms[4] = a1;
        int32_t lvl = cym ? 32767 : 16384;
        for (int i = 0; i < M2K_SUB; i++) {
            int32_t m1 = (sinp(t->ph[1]) * g1) >> 15;
            uint32_t p2 = t->ph[2];
            t->ph[2] += i2;
            if (t->ph[2] < p2) t->ms[3] = (int32_t)noise_step(&t->lfsr2) >> 16;
            int32_t mm = sat16(m1 + ((t->ms[3] * g2) >> 15));
            uint32_t pp = t->ph[0];
            int32_t y = w < 4 ? drm_wave(w, pp + ((uint32_t)mm << (w ? 19 : 17)), inc, inv, t, 0)
                              : drm_wave(4, pp, inc, inv, t, pp - inc);
            t->ph[0] += inc;
            t->ph[1] += i1;
            int32_t a = a0 + (((a1 - a0) * i) >> 4);
            o[i] = (int16_t)sat16((((y * lvl) >> 15) * a) >> 15);          /* y 16-bit, lvl and a Q15 */
        }
        break;
    }
    case M_VOX: {                      /* VOC1 VOC2 V-SW VOIC CONS CLEN CVOL TUNE */
        /* the Monomachine's VO-6, bit for bit (m2k_mm.c): a pulse a period and noise by VOIC through four formants in
         * series (F1 on VOC1, F2 on VOC2), CONS's consonant beside them (CLEN its length, CVOL its level, V-SW the
         * vowel's cut after it), the gain that evens its level out. It reads the amp's envelope as the last block left
         * it: MONO2K's envelope here, 24 bits of it, and through an attack over a note still heard no less than that
         * note's level (afloor). A track that rested left its vowel at 0, as the Monomachine's amp at 0 does within a
         * block (the machine itself rests with the track here: there it runs on) */
        int32_t syn[7];
        for (int k = 0; k < 7; k++) syn[k] = P8(t, P_SYN + k) << 8;
        if (t->mm_idle) { t->mm.v.v_level = t->mm.v.g_last = 0; t->mm_idle = 0; }
        uint32_t av = t->aprev;
        if (t->astage != 1) t->afloor = 0;
        else if (av < t->afloor) av = t->afloor;
        mm_vo_block(&t->mm.v, syn, mm_pitch(pitch, P8(t, P_SYN + 7)), (int32_t)(av >> 7 > MM_ONE ? MM_ONE : av >> 7),
                    t->mm_trig, x24);
        t->mm_trig = 0;
        for (int i = 0; i < M2K_SUB; i++) o[i] = (int16_t)sat16(x24[i] >> 6);
        break;
    }
    default:
        m_set(o, 0, sizeof(int16_t) * M2K_SUB);
        break;
    }
}

#undef MM_OUT

static inline void mach_block(int ti, int m, int32_t pitch)
{
    if (m >= M_FXC && m <= M_FXD) mach_fx(ti, m, pitch);
    else mach_instrument(ti, m, pitch);
}

/* a block of a legato trig's crossfade (mach_trig): the machine once on the old state, once on the new, the old into
 * the new over XF_N blocks (xf_w). Both hear the same noise (its generators as the block found them), so what the
 * machine draws from it is the same in each. SWAV-ENS's chorus runs alike in both (its clock, its line's place) and
 * each writes the block's place in the line: it keeps the crossfade, as the side does, for the taps to come */
static void xf_swap(trk_t *t)
{
    uint32_t a[8];
    m_cpy(a, t->ph, sizeof t->ph); m_cpy(t->ph, t->xph, sizeof t->ph); m_cpy(t->xph, a, sizeof t->ph);
    m_cpy(a, t->ms, sizeof t->ms); m_cpy(t->ms, t->xms, sizeof t->ms); m_cpy(t->xms, a, sizeof t->ms);
    m_cpy(a, t->menv, sizeof t->menv); m_cpy(t->menv, t->xmenv, sizeof t->menv); m_cpy(t->xmenv, a, sizeof t->menv);
}

/* the old's share at the K-th sample, Q12: what the crossfade leaves it, under an amp past the one it was heard at (an
 * ATK 0 hit over a quiet tail) as much less, so it fades from its own level and the new hit is the new's */
static inline int32_t xf_old(const trk_t *t, int32_t k, int32_t amp)
{
    int32_t g = 4096 - xf_w(k);
    return amp > t->xlev ? g * t->xlev / amp : g;                     /* 2^12 by 2^15 */
}
static inline int16_t xf_mix(int32_t a, int32_t b, int32_t g) { return (int16_t)(b + (((a - b) * g) >> 12)); }   /* 2^16 by 2^12 */

static void xf_block(int ti, int m, int32_t pitch)
{
    trk_t *t = &trk[ti];
    int16_t old[M2K_SUB], *o = blk[ti];
    uint32_t r1 = t->lfsr, r2 = t->lfsr2;
    xf_swap(t);
    mach_block(ti, m, pitch);
    m_cpy(old, o, sizeof old);
    xf_swap(t);
    t->lfsr = r1;
    t->lfsr2 = r2;
    mach_block(ti, m, pitch);
    /* the amp across the block, as track_block ramps it: from the last block's to this one's */
    int32_t k = (XF_N - t->xf--) * M2K_SUB + 1, a0 = t->amp1, da = (int32_t)(t->aenv >> 15) - a0, g[M2K_SUB];
    for (int i = 0; i < M2K_SUB; i++) {
        g[i] = xf_old(t, k + i, a0 + ((da * i) >> 4));
        o[i] = xf_mix(old[i], o[i], g[i]);
    }
}

/* -------------------------------------------------------------------------------------------- envelopes */

static uint32_t hold_bpm = 120;       /* the pattern's tempo, for HOLD (set by each track's block) */
static int32_t amp_recip = 0x800000 / 2880;   /* and as the Monomachine's envelope takes it: 2^23 / (24 x BPM) */
/* MONO4K turns what MONO2K wrote on its own laws (the amp's ATK HOLD DEC REL, FX-DYNMX's page) to the Monomachine's:
 * the factory's sounds and bank as they are built, a pattern or a store as it is read, and it marks what it writes.
 * m2k_laws (the self-test's alone, for MONO2K's formats, stores and factory bytes as they were): none of it */
static uint8_t m2k_laws;
static uint32_t ext_bpm;               /* the clock in's tempo (GLO > MIDI SYNC IN), 0 when the pattern's rules */
static void mx_gate_end(int ti);       /* the sequencer's: a track's note ends (NOTES out) */

#define PARK_N 8                       /* the CPU guard's fade, blocks: 2.9 ms, one FM-1 render */

/* the filter's sustain level, FSUS's share of full (Q30): v / 127 at P8's Q8 (127 x 256 x 33026 under 2^30) */
static inline uint32_t fsus_of(int32_t fs8) { return (uint32_t)fs8 * 33026u; }

/* the CPU guard's fade (m2k_guard): the amp straight down to nothing over PARK_N blocks, then the note ends as a
 * release would; the amp's end the track's (both envelopes' paths). A tail's cut (not resting) gives way to a note
 * that comes meanwhile: it plays as ever */
static inline void env_park(trk_t *t)
{
    if (t->park) {                     /* (a note that comes in it ends the fade: voice_trig) */
        if (t->park == 1) { t->aenv = 0; t->astage = 0; }
        else {
            uint32_t cap = (t->park_lv / PARK_N) * (uint32_t)(t->park - 2);   /* (2^30 at most) */
            if (t->aenv > cap) t->aenv = cap;
        }
        t->park--;
    }
    if (t->astage == 0) t->sounding = 0;
}

/* amp: the Monomachine's own envelope (m2k_mm.c, mm_amp_env; MONO4K), aenv and astage after it. A trig is its note
 * on: it rises from wherever it is, straight. A key let go is its note's end, in any stage. The step's gate is
 * MONO2K's: its end is the note's end only where the envelope would hold for ever, DEC 127 in its decay (a note
 * as long as its gate). Under -90 dB in its fall the track rests, as ever; the envelope itself goes on */
static void env_amp(trk_t *t)
{
    mm_amp_t *e = &t->amp;
    int note = 0;
    if (!t->amp_ok) { mm_amp_init(e); t->amp_ok = 1; t->amp_as = t->astage; t->amp_ae = t->aenv; }
    if (t->amp_on) { note = 1; t->amp_on = 0; }
    else if (t->astage != t->amp_as || t->aenv != t->amp_ae) {     /* moved by another hand (MONO2K's ADSR, the
                                                                    * guard's fade, a reset): on from there */
        e->level = !t->astage ? 0 : t->aenv >> 7 > MM_ONE ? MM_ONE : (int32_t)(t->aenv >> 7);
        e->stage = t->astage == 1 ? 0 : t->astage == 2 ? 1 : t->astage == 3 ? 2 : 3;
        e->held = 1;
    }
    t->dip = 0;                    /* (MONO2K's fall to silence before an attack: its ADSR's alone now) */
    const int32_t amp[4] = {P8(t, P_ATK) << 8, P8(t, P_HOLD) << 8, P8(t, P_DEC) << 8, P8(t, P_REL) << 8};
    if (!note && e->stage < 3 && (t->let_go || (e->stage == 2 && !t->gate && amp[2] >= 127 << 16))) note = 2;
    mm_amp_env(e, note, amp, amp_recip);
    t->aenv = t->aph = e->level == MM_ONE ? 1u << 30 : (uint32_t)e->level << 7;   /* (its full, a 23-bit one, the chain's
                                        * unity: the amp's ramp then leaves the samples as they are) */
    t->astage = e->stage == 0 ? 1 : e->stage == 1 ? 2 : e->stage == 2 ? 3 : 4;
    if (e->stage >= 2 && t->aenv < (1u << 15)) { t->aenv = 0; t->astage = 0; }
    t->amp_as = t->astage;
    t->amp_ae = t->aenv;
}

/* The amp's sustain extension holds the decay at SUS (squared). Releasing the key
 * or reaching the end of the gate enters release from the current level. The filter
 * has its own linear envelope and sustain below. */
static __attribute__((noinline)) void env_adsr(trk_t *t)
{
    const int32_t s8 = P8(t, P_SUS), end = t->let_go || !t->gate;
    switch ((t->amp_on = 0, t->astage)) {    /* (its trig taken here: not the Monomachine's envelope's later) */
    case 1:
        if (t->dip) { t->aenv -= t->aenv / t->dip--; break; }   /* the last note out first (voice_trig) */
        if (s8 && end) { t->astage = 4; break; }
        t->aph += T_AATK_INC[t->eff[P_ATK]];        /* (MONO4K: the Monomachine's straight rise, by its ATK) */
        t->aenv = t->aph;
        if (t->aph >= (1u << 30)) {
            t->aenv = t->aph = 1u << 30;
            t->astage = 2;
            t->hold = (int32_t)((((uint32_t)t->eff[P_HOLD] * HOLD_K) / hold_bpm + 128) >> 8);   /* (127 too: 4 beats) */
        }
        break;
    case 2:
        if (t->hold < 0) { if (!t->gate) t->astage = 4; }
        else if (t->let_go || (s8 && end)) t->astage = 4;
        else if (t->hold-- <= 0) t->astage = 3;
        break;
    case 3: {
        if (t->let_go || (s8 && end)) { t->astage = 4; break; }
        int32_t d8 = P8(t, P_DEC);
        if (s8) {                      /* toward the sustain, s + (env - s) x DEC's coefficient, either way (an LFO or a
                                        * lock may move s); there, held */
            if (d8 < 127 * 256) {
                uint32_t s = tq_u32(T_SUS, s8), c = tq_u32(T_ADEC_COEF, d8);
                t->aenv = t->aenv >= s ? s + mulu_hi(t->aenv - s, c, 31) : s - mulu_hi(s - t->aenv, c, 31);
            }
            break;
        }
        if (d8 < 127 * 256) t->aenv = mulu_hi(t->aenv, tq_u32(T_ADEC_COEF, d8), 31);
        else if (!t->gate) t->astage = 4;
        if (t->aenv < (1u << 15)) { t->aenv = 0; t->astage = 0; }
        break;
    }
    case 4:
        t->aenv = mulu_hi(t->aenv, tq_u32(T_ADEC_COEF, P8(t, P_REL)), 31);
        if (t->aenv < (1u << 15)) { t->aenv = 0; t->astage = 0; }
        break;
    default:
        t->aenv = 0;
        break;
    }
    env_park(t);
}

/* The unit's attack and linear decay in Q30 (a 24-bit word times 128). ATK truncates,
 * DEC rounds up at the first fractional knob step. FSUS and FREL extend this on MONO4K. */
static void env_filter(trk_t *t)
{
    const int32_t fs8 = t->fnote ? P8(t, P_FSUS) : 0;
    const int end = t->let_go || !t->gate;
    if (t->fstage == 1) {
        if (fs8 && end) t->fstage = 3;
        else {
            t->fenv += T_AATK_INC[P7(t, P_FATK)];
            if (t->fenv >= (1u << 30)) { t->fenv = MM_ONE * 128u; t->fstage = 2; }
        }
    } else if (t->fstage == 2) {
        uint32_t d = T_FDEC_DEC[(P8(t, P_FDEC) + 255) >> 8];
        if (!fs8) t->fenv = t->fenv > d ? t->fenv - d : 0;
        else if (end) t->fstage = 3;
        else {                         /* to the sustain and no further (or up to it, should an LFO lift it) */
            uint32_t s = fsus_of(fs8);
            t->fenv = t->fenv > s ? (t->fenv - s > d ? t->fenv - d : s) : (s - t->fenv > d ? t->fenv + d : s);
        }
    } else if (t->fstage == 3) {
        uint32_t d = tq_u32(T_FDEC_DEC, P8(t, P_FREL));
        t->fenv = t->fenv > d ? t->fenv - d : 0;
    }
}

MM_BLOCK env_block(trk_t *t)
{
    if (t->eff[P_SUS] || t->mod[P_SUS]) env_adsr(t);
    else { env_amp(t); env_park(t); }
    env_filter(t);
}

/* ---------------------------------------------------------------------------------------------- the LFOs */

static int32_t lfo_shape(int w, uint32_t ph, int32_t *rnd)
{
    int32_t x = (int32_t)(ph >> 16);
    switch (w) {
    case 0: return x < 32768 ? x * 2 - 32768 : (65535 - x) * 2 - 32768;
    case 1: return sinp(ph);
    case 2: return ph < 0x80000000u ? 32767 : -32767;
    case 3: return 32767 - x;                                   /* saw, falling */
    case 4: {                                                   /* exp, unipolar (y * y to 2^32: unsigned) */
        uint32_t y = 65535u - (uint32_t)x;
        y = (y * y) >> 16;
        y = (y * y) >> 16;
        return (int32_t)(y >> 1);
    }
    case 5: return x >> 1;                                      /* ramp, unipolar */
    default: return *rnd;
    }
}

static uint32_t bpm10;                 /* tempo in 1/10 bpm, set by the sequencer */

/* an LFO's phase a control block (format 16, T_LSPD): SPD (Q8) a cycle in 2^((84 - SPD) / 12) beats of its clock (format
 * 15's, 1.45 % slow: saved LFOs keep their speed), 0 still, MULT (0..7) doubling it; at most 1/8 of a cycle a block
 * (345 Hz, about format 15's fastest): past it, a shape no more */
#define LFO_MAX (1u << 29)
static uint32_t lfo_inc(int32_t spd8, int mult, uint32_t b10)
{
    uint32_t base = mulu_hi(tq_u32(T_LSPD, spd8), b10, 8);
    return base > (LFO_MAX >> mult) ? LFO_MAX : base << mult;
}

/* the LFOs' modulation: at most three a track, so only what they touch is set, and cleared the block after */
typedef struct { uint8_t t, p; int32_t v; } modq_t;
static modq_t modq[M2K_TRACKS * 3], modp[M2K_TRACKS * 3];
static int modn, modpn;
/* and POLY's: an LFO of another track aimed at a lead moves its voices too (each voice's own LFOs move it alone, in
 * modq), added after: fanq this block's (the lead's first voice after it, how many, the parameter), fanp the last's */
typedef struct { uint8_t t, n, p; int32_t v; } fanq_t;
static fanq_t fanq[M2K_TRACKS * 3], fanp[M2K_TRACKS * 3];
static int fann, fanpn;

static void mod_add(int t, int p, int32_t v)
{
    for (int i = 0; i < modn; i++) if (modq[i].t == t && modq[i].p == p) { modq[i].v += v; return; }
    modq[modn++] = (modq_t){(uint8_t)t, (uint8_t)p, v};
}

static void mod_fan_apply(void)
{
    for (int i = 0; i < fanpn; i++) for (int k = 0; k < fanp[i].n; k++) trk[fanp[i].t + k].mod[fanp[i].p] = 0;
    for (int i = 0; i < modn; i++) trk[modq[i].t].mod[modq[i].p] = modq[i].v;   /* (what a voice's own set, again) */
    for (int i = 0; i < fann; i++) { for (int k = 0; k < fanq[i].n; k++) trk[fanq[i].t + k].mod[fanq[i].p] += fanq[i].v; fanp[i] = fanq[i]; }
    fanpn = fann;
    fann = 0;
}

static void mod_apply(void)
{
    for (int i = 0; i < modpn; i++) trk[modp[i].t].mod[modp[i].p] = 0;
    for (int i = 0; i < modn; i++) { trk[modq[i].t].mod[modq[i].p] = modq[i].v; modp[i] = modq[i]; }
    if (fann | fanpn) mod_fan_apply();
    modpn = modn;
    modn = 0;
}

static void lfo_block(int ti)
{
    trk_t *t = &trk[ti];
    for (int l = 0; l < 3; l++) {
        const int b = P_LFO + 8 * l;
        int dest = P7(t, b + L_DEST);
        if (dest == 0 || dest > P_COUNT) { t->lval[l] = 0; mon.lfo[ti][l] = 0; continue; }
        int wave = PN(t, b + L_WAVE, 7), trig = PN(t, b + L_TRIG, 5);
        int32_t spd8 = P8(t, b + L_SPD);
        int mult = PN(t, b + L_MULT, 8);
        uint32_t key = (uint32_t)spd8 << 3 | (uint32_t)mult;                /* (the same, the same rate) */
        if (key != t->lkey[l] || bpm10 != t->lkb[l] || !t->lkb[l]) {
            t->linc[l] = lfo_inc(spd8, mult, bpm10);
            t->lkey[l] = key;
            t->lkb[l] = bpm10;
        }
        uint32_t inc = t->linc[l];
        uint32_t p = t->lph[l];
        if (!t->ldone[l]) {
            t->lph[l] += inc;
            if (t->lph[l] < p) t->lrnd[l] = (int32_t)(rnd32() >> 16) - 32768;
            if (trig >= 3) {               /* ONE, HALF: a cycle or half of one from the trig's phase (PHAS), then held */
                uint32_t s = (uint32_t)t->eff[b + L_PHAS] << 25, a = p - s, z = t->lph[l] - s;
                if (trig == 3 && z < a) { t->ldone[l] = 1; t->lph[l] = s - 1u; }
                if (trig == 4 && z >= 0x80000000u && a < 0x80000000u) { t->ldone[l] = 1; t->lph[l] = s + 0x80000000u; }
            }
        }
        /* the depth (format 16): DPTH's distance from 64 squared, fine near 0, full at the ends (T_LDPTH: the old
         * -64..63 x 256), so a step of DPTH near the middle swings a fraction of a step, not two */
        int32_t depth = tq_i16(T_LDPTH, P8(t, b + L_DPTH));
        if (!depth && ti != mon.lfo_view) { t->lval[l] = 0; mon.lfo[ti][l] = 0; continue; }   /* its phase runs on; no
                                                                                             * shape for nothing */
        int32_t v = lfo_shape(wave, t->lph[l], &t->lrnd[l]);
        if (trig == 2) v = t->lhold[l];
        t->lval[l] = v;
        mon.lfo[ti][l] = v;
        if (depth) {                   /* (2^15 by 2^14: a word); aimed at a POLY lead from another track, its voices too */
            const int tg = lfo_trk(t, b + L_TRCK), mv = (v * depth) >> 14;
            mod_add(tg, dest - 1, mv);
            if (__builtin_expect(pv.on, 0) && pv.lead[ti] == ti && tg != ti && pv.nv[tg] > 1)
                fanq[fann++] = (fanq_t){(uint8_t)(tg + 1), (uint8_t)(pv.nv[tg] - 1), (uint8_t)(dest - 1), mv};
        }
    }
}

static void lfo_trig(trk_t *t)
{
    for (int l = 0; l < 3; l++) {
        const int b = P_LFO + 8 * l;
        int trig = (t->eff[b + L_TRIG] * 5) >> 7;
        if (trig == 0) continue;
        if (trig == 2) {
            t->lhold[l] = lfo_shape((t->eff[b + L_WAVE] * 7) >> 7, t->lph[l], &t->lrnd[l]);
            continue;
        }
        t->lph[l] = (uint32_t)t->eff[b + L_PHAS] << 25;
        t->ldone[l] = 0;
    }
}

/* ---------------------------------------------------------------------------------------------- voices */

/* the store: the working patterns, then the settings. PAT(i) is pattern i. Where RAM is short (the FM-1:
 * M2K_PAT_SLOTS 2) two patterns are unpacked at a time, the rest packed in the working image (m2k_proj.c, pat_load);
 * elsewhere every pattern is (and pat[i] is pattern i too) */
#ifndef M2K_PAT_SLOTS
#define M2K_PAT_SLOTS M2K_PATTERNS
#endif
static struct {
    m2k_pattern_t p[M2K_PAT_SLOTS];
    uint8_t set[S_COUNT];
} store_ POOL;
static int cur_pat;
#if M2K_PAT_SLOTS < M2K_PATTERNS
#if M2K_PAT_SLOTS != 2
#error "the pattern cache keeps two patterns unpacked"
#endif
#define PAT_CACHE 1
static int16_t pat_idx[2] = {-1, -1};           /* the pattern each slot holds, -1 none */
static m2k_pattern_t *pat_load(int i);
static inline m2k_pattern_t *PAT(int i)
{
    return pat_idx[0] == i ? &store_.p[0] : pat_idx[1] == i ? &store_.p[1] : pat_load(i);
}
#else
#define PAT_CACHE 0
#define PAT(i) (&store_.p[(i)])
#define pat (store_.p)
#endif
static int pat_can_open(int j);                  /* (m2k_proj.c) may pattern j become the playing one */
static uint8_t master_vol = 100;

/* the CPU guard (m2k_guard): a sounding track faded out, its note ended (env_block); resting (hold), its trigs silent
 * until there is room, else (a tail's cut) its next note as ever */
static void trk_park(int ti, int32_t cost, int hold)
{
    trk_t *t = &trk[ti];
    t->park = PARK_N + 1;
    t->park_lv = t->aenv;
    t->park_cost = cost;
    t->held = (uint8_t)(hold != 0);
}

/* a trig: the note always (a trigless trig moves the pitch too), then the amp (and the machine with it), the filter's
 * envelope and the LFOs, each unless SKIP masks it (ST_NOAMP, ST_NOFLT, ST_NOLFO) */
static void voice_trig(int ti, int note, int vel, int slide, unsigned skip)
{
    trk_t *t = &trk[ti];
    t->note = (uint8_t)note;
    t->ptarget = note * 64;
    t->vel = (uint8_t)vel;
    if (slide && t->sounding) {
        t->slide = 1;
        t->gate = 1;
        return;
    }
    t->slide = 0;
    if (!t->sounding || t->eff[P_PORT] == 0) t->pitch = t->ptarget;
    if (t->held) return;               /* (resting for the CPU guard: the note moves, nothing sounds) */
    if (!(skip & ST_NOAMP)) {
        /* over a note still heard: the machine crossfades its restart (mach_trig); ATK 0's hit masks one under XF_HIT
         * (a hit over a quiet tail restarts as it always has, as the drums do) */
        int legato = t->sounding && (t->aenv >> 15) >= XF_MIN && (t->eff[P_ATK] || t->peak >= XF_HIT);
        t->gate = 1;
        t->let_go = 0;
        t->sounding = 1;
        t->astage = 1;
        t->amp_on = 1;                 /* (the Monomachine's envelope's note on: env_block) */
        /* every attack from silence, its whole time heard on every note (the owner's, 2026-11-18: one carried on from
         * where the last note was came in short, a note played soon after another). ATK 0: percussive, its 1 ms rise
         * the hit's edge, as bank A's drums have it; a slower attack over a note still heard first lets that note fall
         * to silence, straight, in XF_N blocks (2.9 ms, while the machine crossfades): no step */
        t->aph = 0;
        t->afloor = legato ? t->aenv : 0;
        t->dip = (uint8_t)(t->eff[P_ATK] && legato ? XF_N : 0);
        t->park = 0;                   /* a tail's fade (the guard's) gives way to the note: it plays as ever */
        mach_trig(t, PAT(cur_pat)->machine[pv.lead[ti]], legato);
    }
    if (!(skip & ST_NOFLT)) {
        t->fstage = 1;
        t->fenv = 0;
        t->fnote = t->gate;            /* (a FILTER trig with no note open: its sustain has none to hold for, an AD) */
    }
    if (!(skip & ST_NOLFO)) lfo_trig(t);
    mon.trig[ti]++;
}

static void voice_on(int ti, int note, int vel, int slide) { voice_trig(ti, note, vel, slide, 0); }

static void mx_note_off(int t);        /* (the sequencer's: NOTES out) */

static void voice_off(int ti)
{
    trk_t *t = &trk[ti];
    t->gate = 0;
    t->gate_left = -1;
    t->let_go = 1;
    mx_note_off(ti);                   /* its note out ends with it (no gate end comes to send it) */
}

/* Mix the effect into the original dry sample. With a Q8 dry path,
 * splitting off the fraction keeps even the hottest filtered note times
 * MIX in a word. Avoid 16-bit truncation on engaging a tiny amount of MOD. */
static inline int32_t mod_blend(int32_t x, int32_t wet, int mix, int fine)
{
    if (!fine) return x + (((wet - x) * mix) >> 8);
    return x + (wet - (x >> 8)) * mix - (((x & 255) * mix + 128) >> 8);
}

/* the modulation effect over a block: a chorus (7..17 ms, swept), a flanger (0.5..5 ms, fed back) or a phaser (four
 * allpasses swept from 0.1 to 0.9, fed back), all on one triangle LFO; mix 0..254 of the wet. The chorus and the
 * flanger are stereo (MONO2K's own): two taps swept in opposite ways, the left hearing one and the right the other;
 * the mid (their mean) goes back into x, the side (half their difference) into side in Q8; the phaser stays in the middle.
 * Its state in locals through the block (the line's 16-bit writes may alias its write place: through t it was read
 * again after each), one type a loop, a sample at a time as before */
MM_BLOCK mod_block(trk_t *t, int16_t *buf, int32_t *x, int32_t *side, int type, uint32_t inc, int32_t dep, int32_t mix, int fine)
{
#ifdef M2K_PI32_DSP
    extern void m4k_mod(int32_t *, int16_t *, int32_t *, int32_t *);
    extern void m4k_phase(int32_t *, int32_t *, int32_t *, int32_t *);
    _Static_assert(MOD_LEN == 768 && M2K_SUB == 16, "MOD assembly layout");
    int32_t c[] = {(int32_t)t->mph, (int32_t)inc, dep, mix, t->mw, (type ? 20 : 309) << 8, fine, t->mfb};
    if (type == 2) {
        m4k_phase(c, x, side, t->map);
        t->mfb = c[7];
    } else {
        m4k_mod(c, buf, x, side);
        t->mw = (uint16_t)c[4];
    }
    t->mph = (uint32_t)c[0];
#else
    uint32_t mph = t->mph;
    if (type == 2) {
        int32_t m0 = t->map[0], m1 = t->map[1], m2 = t->map[2], m3 = t->map[3], mfb = t->mfb;
        for (int i = 0; i < M2K_SUB; i++) {
            mph += inc;
            int32_t tri = (int32_t)(mph >> 16);
            tri = tri < 32768 ? tri : 65535 - tri;
            int32_t a = 3277 + ((tri * dep) >> 15), v = (fine ? (x[i] + 128) >> 8 : x[i]) + (mfb >> 1), u;
            u = v - ((a * m0) >> 15); v = (int32_t)mul_sh(a, u, 15) + m0; m0 = CLAMP(u, -65536, 65536);
            u = v - ((a * m1) >> 15); v = (int32_t)mul_sh(a, u, 15) + m1; m1 = CLAMP(u, -65536, 65536);
            u = v - ((a * m2) >> 15); v = (int32_t)mul_sh(a, u, 15) + m2; m2 = CLAMP(u, -65536, 65536);
            u = v - ((a * m3) >> 15); v = (int32_t)mul_sh(a, u, 15) + m3; m3 = CLAMP(u, -65536, 65536);
            mfb = CLAMP(v, -65536, 65536);
            side[i] = 0;
            x[i] = mod_blend(x[i], v, mix, fine);
        }
        t->map[0] = m0; t->map[1] = m1; t->map[2] = m2; t->map[3] = m3; t->mfb = mfb;
    } else {
        int32_t mw = t->mw;
        const int32_t base = type == 0 ? 309 << 8 : 20 << 8;
        for (int i = 0; i < M2K_SUB; i++) {
            mph += inc;
            int32_t tri = (int32_t)(mph >> 16);
            tri = tri < 32768 ? tri : 65535 - tri;
            int32_t ys[2];
            for (int c = 0; c < 2; c++) {
                int32_t tr = c ? 32767 - tri : tri;
                int32_t pos = (mw << 8) - (base + ((tr * dep) >> 14));
                uint32_t j = (uint32_t)(pos < 0 ? pos + (int32_t)(MOD_LEN << 8) : pos) >> 8;
                int32_t f = pos & 255;
                /* One bit of headroom in the delay, also used by the flanger's feedback. */
                int32_t a = buf[j], b = buf[j == MOD_LEN - 1 ? 0 : j + 1];
                ys[c] = (a * 256 + (b - a) * f + 64) >> 7;
            }
            int32_t xi = fine ? (x[i] + 128) >> 8 : x[i];
            int32_t w = type == 1 ? xi + ((ys[0] * 18000 + 16384) >> 15) : xi;
            buf[mw] = (int16_t)sat16((w + 1) >> 1);
            if (++mw == MOD_LEN) mw = 0;
            int32_t y = (ys[0] + ys[1]) >> 1;
            side[i] = ((ys[0] - ys[1]) * mix) >> 1;
            x[i] = mod_blend(x[i], y, mix, fine);
        }
        t->mw = (uint16_t)mw;
    }
    t->mph = mph;
#endif
}

/* Both effects get mixer samples with eight fractional bits. Fold
 * LEVL into the gain once per block so a one-step send still follows the note. */
#define SEND_FRAC 8
#define SEND_ONE (1 << SEND_FRAC)
static inline int32_t fx_send(int32_t sample, int32_t gain)
{
    return (sample * gain + (1 << (14 - SEND_FRAC))) >> (15 - SEND_FRAC);
}

#define T_CLIP 32244                   /* a track's ceiling, per channel after the pan: just under full at LEV 127 */

/* The unit's ENS chorus follows AMP and SRR. Here the filter feeds it directly at
 * the centre pan gains, before MONO4K's amp, SRR and final pan. */
MM_BLOCK ens_after_filter(int ti, trk_t *t)
{
    const int32_t pan[2] = MM_PAN_MID;
    const int32_t syn[7] = {0, 0, 0, 0, 0, P8(t, P_SYN + 5) << 8, P8(t, P_SYN + 6) << 8};
    int32_t x[2][M2K_SUB];
    m_cpy(x[0], mml[ti], sizeof x[0]);
    m_cpy(x[1], mml[ti], sizeof x[1]);
    mm_chorus(&t->mm.s, syn, pan, ens_line(ti), x);
    m_cpy(mml[ti], x[0], sizeof x[0]);
    m_cpy(mmr[ti], x[1], sizeof x[1]);
}

/* The unit's filter inverts. With MONO4K's existing VOL and pan gains the reference
 * sine is 0.84 dB low at 1/32. Restore that level with a single Q12 trim (24 x 8 bits). */
static inline int32_t filter_level(int32_t v) { return (2048 - v * 141) >> 12; }

/* what a sounding track costs, Mac instructions a sample counted as the FM-1's budget is (CLAUDE.md): its machine and
 * the chain on the kit's defaults (one track held, less the idle render), then the machine's dearer settings and each
 * stage it has on; the two cores' split weighs them (m2k_fx.c, par_split) */
/* (MONO4K: GND-SIN, GND-NOIS, SID (except MIX), the FM+, the SWAVEs, VO-6 and the three FX are the Monomachine's own arithmetic, m2k_mm.c:
 * m2k_draw --library's cost of a sound of each, less what it was; FX-RING and FX-CHORS counted with a held saw, less the saw alone) */
static const uint16_t T_MCOST[M_COUNT] = {
    /* GSIN GPRC SID  FMS  FMD  SAW  ENS  WAV  VOX  FMP  PUL  FXC  FXR  FXD  GNOI DKIK DSNR DHAT DCYM */
       735, 720,1940,1185,1160, 685, 855, 735,1345,1425, 830,1460,1370, 990, 985, 740, 755, 765, 730
};
#define C_UNI_SAW 140                  /* SWAV-SAW's unison */
#define C_UNI_PUL 10                   /* SWAV-PULS's */
#define C_ENS_V 23                     /* SWAV-ENS: a voice past the root */
#define C_RING2 490                    /* FX-RING's second side (the track before it panned) */
#define C_DYN2 215                     /* FX-DYNMX's */
#define C_ENS_CH 100                   /* its chorus taps */
#define C_MOD 135                      /* MOD's chorus or flanger, and its side */
#define C_PHAS 75                      /* MOD's phaser */
#define C_CRUSH 40                     /* SRR or BITS */
#define C_FOLD 15                      /* FOLD or XOR */
#define C_SIDE 475                     /* a second 2x filter and the stereo mix */
#define C_ENS_SIDE 105                 /* ENS widens after its mono filter */

static int32_t glide_next(const trk_t *t)
{
    /* pitch: the note, its glide, the track's PTCH. A step's size rounded away from zero both ways (the shift alone
     * rounds down: a glide up stopped short of its note, or never left at a slow PORT) */
    int32_t g = t->slide && t->eff[P_PORT] == 0 ? T_GLIDE[40] : tq_u16(T_GLIDE, P8(t, P_PORT));
    int32_t gd = t->ptarget - t->pitch;
    int32_t gs = gd * g;                                                   /* notes 0..255 apart: under 2^31 */
    return t->pitch + ( gd > 0 ? (gs + 65535) >> 16 : gs >> 16);
}

/* Snapshot before the CPUs split the tracks. The previous track on the same
 * DSP supplies this block's pitch, including PTCH and TUNE. Model the link
 * across the two triples (6->1 and 3->4) with one block of latency. */
static inline void sid_neighbour(int i)
{
    int prev = i ? i - 1 : M2K_TRACKS6 - 1;
    const trk_t *t = &trk[prev];
    int32_t next = t->sounding || t->astage ? glide_next(t) : t->pitch;
    int32_t q = mm_pitch(next + (PB8(t, P_PTCH) >> 2), filter_tune(rmach[prev]) ? P8(t, P_SYN + 7) : 64 * 256);
    trk[i].prch = i == 0 || i == 3 ? trk[i].link_pitch : q;
    trk[i].link_pitch = q;
}

MM_BLOCK sid_neighbours(void)
{
    for (int i = 0; i < M2K_TRACKS; i++)
        if (rmach[i] == M_SID || i == 0 || i == 3) sid_neighbour(i);
}

/* Sampled on CPU0 with the bus parameters. Never use the pattern cache
 * on the audio worker; a miss can pack and replace a cache entry. */
static uint8_t track_accent;
#include "m2k_mixer.c"

/* one control block of one track: modulation, envelopes, the machine, then the chain, summed into lr */
static void track_block(int ti, int32_t *restrict L, int32_t *restrict R, int32_t *restrict dsend, int32_t *restrict rsend)
{
    trk_t *t = &trk[ti];
    int m = rmach[ti];                                 /* (a POLY voice plays its lead's) */
    if (t->gate_left > 0 && --t->gate_left == 0) { t->gate = 0; t->gate_left = -1; mx_gate_end(ti); }   /* the step's gate:
                                                          * hold and decay go on; its note out marked, sent after */
    t->aprev = t->aenv;
    env_block(t);
    /* an FX machine hears this track (the next one; FX-RING two on, its EXT): only then its tout and tvol are kept (no
     * one else reads them; the FX machine is with it on its core, after it) */
    const uint8_t *mc = rmach;
    const int heard = (ti + 1 < M2K_TRACKS && mc[ti + 1] >= M_FXC && mc[ti + 1] <= M_FXD) ||
                      (ti + 2 < M2K_TRACKS && mc[ti + 2] == M_FXR);
    const int chorus = ti + 1 < M2K_TRACKS && mc[ti + 1] == M_FXC;
    if (chorus) m_set(tside[ti], 0, sizeof tside[ti]);
    if (!t->sounding && t->astage == 0) {
        /* Active voices overwrite both taps and the whole delay send. */
        if (heard) {
            m_set(tout[ti], 0, sizeof tout[ti]);
            m_set(tvol[ti], 0, sizeof tvol[ti]);
        }
        if (t->delay.count) m_set(dsend, 0, 2 * M2K_SUB * sizeof *dsend);
        if (track_clip == CLIP_MM) {
            m_set(dsend, 0, 2 * M2K_SUB * sizeof *dsend);
            mm_silent(ti, dsend);
        }
        t->amp0 = t->amp1 = 0;
        t->peak = 0;
        /* A sleeping track does not keep processing silence. Clear its ringing state
         * once so a resonant tail cannot come back with the next note minutes later. */
        if (!t->mm_idle) {
            m_set(t->filter.ch, 0, sizeof t->filter.ch);
            t->filter.stereo = 0;
        }
        t->mm_idle = 1;
        /* An asleep track costs the guard almost nothing. Advance the delay with silence so a
         * later trig cannot bring back an old note. A fresh assignment still primes for 2048 samples. */
        if (m == M_FXC && ti) {
            if (t->mach != m) machine_reset(ti, m);
            mm_ch_t *h = &t->mm.h;
            for (int c = 0; c < 2; c++) {
                mm_ch_line_t *r = &mach_line(ti)->ch[c];
                m_set(r->hi + h->pos, 0, M2K_SUB * sizeof *r->hi);
                m_set(r->lo + h->pos, 0, M2K_SUB);
                h->lp[c] = 0;
            }
            h->pos = (h->pos + M2K_SUB) & (MM_CH_LEN - 1);
            if (h->fill) h->fill--;
        }
        mon.aenv[ti] = 0;
        mon.astage[ti] = 0;
        PROF(2);
        return;
    }
    if (t->mach != m) machine_reset(ti, m);
    t->pitch = glide_next(t);
    int32_t pitch = t->pitch + (PB8(t, P_PTCH) >> 2);
    PROF(2);
    if (t->xf) xf_block(ti, m, pitch);
    else mach_block(ti, m, pitch);
    t->mm_idle = 0;
    PROF_M(m);

    /* Both filters follow the pitch. An FX track has INP in place of TUNE. */
    int hp, lp;
    mm_positions(P8(t, P_BASE), P8(t, P_WDTH), P8(t, P_BOF), P8(t, P_WOF), (int32_t)(t->fenv >> 7),
                 mm_pitch(pitch, filter_tune(m) ? P8(t, P_SYN + 7) : 64 * 256), &hp, &lp);
    mon.cut_hp[ti] = filter_screen(hp);
    mon.cut_lp[ti] = filter_screen(lp);
    /* Once the sides diverge, let the right resonators ring through a return to mono input. */
    int side = m == M_FXC || (track_clip == CLIP_MM && (m == M_FXR || m == M_FXD || m == M_GNOI)) ||
               (m == M_GNOI && (t->filter.stereo || (P7(t, P_SYN + 2) >= 64 && P8(t, P_SYN)))) ||
               ((m == M_FXR || m == M_FXD) && (t->filter.stereo || fx_pan(ti) != 64 * 256));
    if (!mm_machine(m))
        for (int i = 0; i < M2K_SUB; i++) mml[ti][i] = blk[ti][i] * 64;
    mm_filter(&t->filter, m, hp, lp, P8(t, P_HPQ), P8(t, P_LPQ), P8(t, P_DIST),
              P8(t, P_EQF), P8(t, P_EQG), mml[ti], side ? mmr[ti] : 0, track_clip == CLIP_MM ? dsend : 0);
    if (m == M_ENS && track_clip != CLIP_MM) {
        ens_after_filter(ti, t);
        side = t->mm.s.level && P8(t, P_SYN + 6);
    }
    /* amp */
    t->amp0 = t->amp1;
    t->amp1 = (int32_t)(t->aenv >> 15);
    mon.aenv[ti] = t->amp1;
    mon.astage[ti] = t->astage;
    /* the rest between their table's steps too (an LFO on VOL, PAN, a send: no zipper); BITS and XOR are steps */
    int32_t vol = (int32_t)tq_u32(T_VOLK, P8(t, P_VOL));
    int32_t acc = 256 + (t->vel > 100 ? (track_accent * 2) : 0);
    vol = (vol * acc) >> 8;
    int32_t a_0 = t->amp0 ? t->acc : acc;               /* the accent the last block, on a sounding note */
    t->acc = acc;
    int32_t lev = tq_u16(T_VOL, P8(t, P_LEVL));
    int32_t srr = P8(t, P_SRR);
    uint32_t sinc = tq_u32(T_SRR_INC, srr);
    int bits = 16 - (P7(t, P_BITS) * 14 >> 7);
    int32_t fold = PK(t, P_FOLD, 6), xr = P7(t, P_XOR), xm = (xr * xr * 2) & 0x7FFF;
    int32_t pan = P8(t, P_PAN);
    tpan[ti] = pan;
    int32_t gl = tq_u16(T_PAN, pan), gr = tq_u16(T_PAN, 127 * 256 - pan);
    int ds = P8(t, P_DSND) != 64 * 256;
    /* LEVL at +3 dB is 46286 in Q15. Its products with the send
     * and clipped samples still fit signed 32 bits. */
    int32_t rs = (tq_u16(T_SEND, P8(t, P_SPU)) * lev + 16384) >> 15;
    int mtype = PN(t, P_MODT, 3);
    int32_t mmix = PK(t, P_MODM, 2), mdep = PK(t, P_MODD, mtype == 2 ? 206 : mtype ? 200 : 441);
    uint32_t minc = tq_u32(T_MOD_INC, P8(t, P_MODR));
    int32_t pk = 0;
    t->dsent = ds != 0;
    {                                  /* what this block cost, for the next one's split */
        int32_t c = T_MCOST[m];
        if (m == M_SAW || m == M_PUL) c += P7(t, P_SYN) ? (m == M_SAW ? C_UNI_SAW : C_UNI_PUL) : 0;
        else if (m == M_SID && (P8(t, P_SYN + 4) & 8192)) c += 150;    /* RING */
        else if (m == M_ENS) {
            for (int k = 0; k < 3; k++) c += T_ENS_PCH[P7(t, P_SYN + k)] == ENS_OFF ? 0 : C_ENS_V;
            c += P7(t, P_SYN + 5) ? C_ENS_CH : 0;
        }
        else if (m == M_FXR || m == M_FXD) c += side ? (m == M_FXR ? C_RING2 : C_DYN2) : 0;
        c += (mmix ? (mtype == 2 ? C_PHAS : C_MOD) : 0) + (srr || bits < 16 ? C_CRUSH : 0)
             + (fold || xr ? C_FOLD : 0) + (side ? (m == M_ENS ? C_ENS_SIDE : C_SIDE) : 0);
        t->ccost = (uint16_t)c;
    }
    if (track_clip == CLIP_MM) {
        mm_mixer_amp(ti, m, side, dsend, rsend, acc, heard);
        PROF(2);
        return;
    }
    /* Convert from the inverted filter output to MONO4K's mixer level. Keep headroom
     * for the amp, folds and sends. Form mid and side only after the nonlinear stages. */
    int32_t x[M2K_SUB], xs[M2K_SUB], msd[M2K_SUB];
    const int plain = !srr && bits >= 16 && !side;
    const int32_t a0 = t->amp0, da = t->amp1 - a0;
#ifdef M2K_PI32_DSP
    extern int32_t m4k_mix(int32_t *cfg, const int32_t *in, int32_t *l, int32_t *r);
    extern int32_t m4k_stereo(int32_t *cfg, const int32_t *in, int32_t *l, int32_t *r);
    extern void m4k_side(zop_t *, int32_t *, int32_t, int32_t);
    extern uint32_t m4k_crush(const int32_t *, int32_t *, int32_t *, int16_t *);
    _Static_assert(sizeof(intptr_t) == 4 && T_CLIP * 256 == 8254464 && M2K_SUB == 16 &&
                   SEND_FRAC == 8 && sizeof(zop_t) == 12 && ZS_MAX == 0x10000000 &&
                   __builtin_offsetof(trk_t, mhp2) == __builtin_offsetof(trk_t, mhp1) + 12 &&
                   __builtin_offsetof(trk_t, srr_prev) == __builtin_offsetof(trk_t, srr_hold) + 4 &&
                   __builtin_offsetof(trk_t, srr_prevs) == __builtin_offsetof(trk_t, srr_holds) + 4 &&
                   __builtin_offsetof(trk_t, msrr_prev) == __builtin_offsetof(trk_t, msrr_hold) + 4,
                   "mixer assembly layout");
    /* Optional pre/post VOL and side for the next two FX. The send
     * pair is needed even at DSND 64 for a still-ringing delay. */
    int32_t cfg[] = {a0 * 16, da, vol, gl, gr, lev,
                     side ? (int32_t)(intptr_t)mmr[ti] : t->mix_rem[0], t->mix_rem[1],
                     heard ? (int32_t)(intptr_t)tout[ti] : 0, heard ? (int32_t)(intptr_t)tvol[ti] : 0,
                     chorus ? (int32_t)(intptr_t)tside[ti] : 0,
                     ds || t->delay.count ? (int32_t)(intptr_t)dsend : 0,
                     rs ? (int32_t)(intptr_t)rsend : 0, rs, 0};
    if (!srr && bits == 16 && !mmix && !fold && !xr && a_0 == acc) {
        if (side) pk = m4k_stereo(cfg, mml[ti], L, R);
        else {
            extern int32_t m4k_dry(int32_t *, const int32_t *, int32_t *, int32_t *);
            pk = !heard && !cfg[11] && !rs ? m4k_dry(cfg, mml[ti], L, R) : m4k_mix(cfg, mml[ti], L, R);
            t->mix_rem[0] = (uint8_t)cfg[6]; t->mix_rem[1] = (uint8_t)cfg[7];
        }
#else
    if (side && !heard && !ds && !t->delay.count && !rs && !srr && bits == 16 && !mmix && !fold && !xr && a_0 == acc) {
        /* Direct stereo return. Keep both Q15 truncations, and pan mid and side
         * separately before clipping. At most 288768 after filter_level, AMP <= 1,
         * VOL with accent < 6 and each pan gain <= 1, so the sums fit 32 bits. */
        for (int i = 0; i < M2K_SUB; i++) {
            const int32_t mid = filter_level((mml[ti][i] + mmr[ti][i]) >> 1);
            const int32_t dif = filter_level((mml[ti][i] - mmr[ti][i]) >> 1);
            const uint64_t amp = mul2_q15(a0 + ((da * i) >> 4), mid, dif);
            const uint64_t v = mul2_q15(vol, (int32_t)amp, (int32_t)(amp >> 32));
            const uint64_t m_lr = mul2_q15((int32_t)v, gl, gr);
            const uint64_t s_lr = mul2_q15((int32_t)(v >> 32), gl, gr);
            const int32_t l = CLAMP((int32_t)m_lr + (int32_t)s_lr, -T_CLIP, T_CLIP);
            const int32_t r = CLAMP((int32_t)(m_lr >> 32) - (int32_t)(s_lr >> 32), -T_CLIP, T_CLIP);
            const int32_t al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
            if (al > pk) pk = al;
            if (ar > pk) pk = ar;
            L[i] += (l * lev) >> 15;
            R[i] += (r * lev) >> 15;
        }
#endif
        t->peak = pk;
        if (pk > mon.peak[ti]) mon.peak[ti] = pk;
        PROF(2);
        return;
    }
    if (plain && !fold && !xr) {
        /* Retain eight fractional bits through AMP, VOL, PAN and LEV. At very low
         * DIST an entire filtered sine can span just a few dozen mixer counts. */
        if (a0 == 32768 && !da) {
            for (int i = 0; i < M2K_SUB; i++) x[i] = (-141 * mml[ti][i]) >> 4;
        } else {
            for (int i = 0; i < M2K_SUB; i++)
                x[i] = (int32_t)mul_sh(-141 * mml[ti][i], a0 + ((da * i) >> 4), 12 + 15 - 8);
        }
    } else {
#ifdef M2K_PI32_DSP
        extern void m4k_fold_amp(const int32_t *, const int32_t *, const int32_t *, int32_t *);
        int32_t pre[] = {a0 * 16, da, fold ? fold + 256 : 0, xm, (int32_t)(intptr_t)xs};
        m4k_fold_amp(pre, mml[ti], side ? mmr[ti] : 0, x);
#else
        for (int i = 0; i < M2K_SUB; i++) {
            int32_t s = filter_level(side ? (mml[ti][i] + mmr[ti][i]) >> 1 : mml[ti][i]);
            if (side) xs[i] = filter_level((mml[ti][i] - mmr[ti][i]) >> 1);
            if (fold) s = fold16((sat16(s) * (256 + fold)) >> 8);
            if (xr) s = (int32_t)(int16_t)((uint16_t)sat16(s) ^ (uint16_t)xm);
            x[i] = (int32_t)mul_sh(s, a0 + ((da * i) >> 4), 15);
        }
#endif
    }
    if (plain && (fold || xr))
        for (int i = 0; i < M2K_SUB; i++) x[i] *= 256;
    if (mmix) {
        int16_t *mb = mod_mem[ti];
        mod_block(t, mb, x, msd, mtype, minc, mdep, mmix, plain);
        t->mhp1.G = t->mhp2.G = MOD_SIDE_HP;
    }
    if (chorus && (side || mmix)) {
        for (int i = 0; i < M2K_SUB; i++) {
            int32_t v = side ? (int32_t)mul_sh(xs[i], a0 + ((da * i) >> 4), 15) : 0;
            tside[ti][i] = (int16_t)sat16(v + (mmix ? msd[i] >> 8 : 0));
        }
    }
    int16_t *to = tout[ti];
    int hto = heard;                   /* (an FX machine hears it before VOL: its tout below, but not where taken here) */
    if (a_0 != acc) {                  /* an accent coming or going on a sounding note: across this block from the last
                                        * one's, as the amp's ramp (a step at the block's edge clicked): what VOL scales,
                                        * scaled by its share of this one's (a block now and then: its divisions too) */
        for (int i = 0; i < M2K_SUB; i++) {
            if (heard) to[i] = (int16_t)sat16(plain ? x[i] >> 8 : x[i]);
            int32_t r = ((a_0 + (((acc - a_0) * i) >> 4)) << 15) / acc;      /* Q15, under 2^16 */
            x[i] = (int32_t)mul_sh(x[i], r, 15);
            if (side) xs[i] = (int32_t)mul_sh(xs[i], r, 15);
            if (mmix && mtype != 2) msd[i] = (int32_t)mul_sh(msd[i], r, 15);
        }
        hto = 0;
    }
    if (plain && !vol) {
        /* VOL 0 keeps the pre-VOL neighbour. Only the post-VOL tap
         * and the delay get silence. The mix remainders stay unchanged. */
        if (hto) for (int i = 0; i < M2K_SUB; i++) to[i] = (int16_t)sat16(x[i] >> 8);
        if (heard) m_set(tvol[ti], 0, sizeof tvol[ti]);
        if (t->delay.count) m_set(dsend, 0, 2 * M2K_SUB * sizeof *dsend);
        t->peak = 0;
        PROF(2);
        return;
    }
#ifdef M2K_PI32_DSP
    const int mod_side = mmix && mtype != 2;
    cfg[0] = -1; cfg[1] = 0;                  /* already through the amp */
    if (mod_side) {
        m4k_side(&t->mhp1, msd, vol, plain ? T_PAN[64] : 0);
        cfg[14] = (int32_t)(intptr_t)msd;
    }
    if (plain) {
        if (!hto) cfg[8] = 0;                  /* pre-accent tap already taken */
        pk = m4k_mix(cfg, x, L, R);
        t->mix_rem[0] = (uint8_t)cfg[6]; t->mix_rem[1] = (uint8_t)cfg[7];
    } else {
        int32_t c[] = {-1, 0, vol, srr ? (int32_t)sinc : 0, (int32_t)t->srr_acc,
                       bits < 16 ? -(1 << (16 - bits)) : 0, 0};
        t->srr_acc = m4k_crush(c, x, &t->srr_hold, hto ? to : 0);
        if (mod_side) {
            c[2] = -1; c[6] = T_PAN[64];
            m4k_crush(c, msd, &t->msrr_hold, 0);
        }
        if (side) {
            c[0] = a0 * 16; c[1] = da; c[2] = vol; c[6] = 0;
            m4k_crush(c, xs, &t->srr_holds, 0);
        }
        cfg[6] = side ? (int32_t)(intptr_t)xs : 0;
        pk = m4k_stereo(cfg, x, L, R);
    }
#else
    int16_t *tv = tvol[ti];
    if (plain) {
        int32_t el = t->mix_rem[0], er = t->mix_rem[1];
        for (int i = 0; i < M2K_SUB; i++) {
            const int32_t s = (int32_t)mul_sh(x[i], vol, 15);
            const uint64_t lr = mul2_q15(s, gl, gr);
            int32_t sd = 0;
            if (mmix && mtype != 2) {
                int32_t ms = (int32_t)mul_sh(msd[i], vol, 15);
                ms -= zop_lp(&t->mhp1, ms);
                ms -= zop_lp(&t->mhp2, ms);
                sd = (int32_t)mul_sh(ms, T_PAN[64], 15);
            }
            const int32_t l = CLAMP((int32_t)lr + sd, -T_CLIP * 256, T_CLIP * 256);
            const int32_t r = CLAMP((int32_t)(lr >> 32) - sd, -T_CLIP * 256, T_CLIP * 256);
            int32_t al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
            if (ar > al) al = ar;
            if ((al >> 8) > pk) pk = al >> 8;
            /* Feed the remainder into the next sample. Silence stays silent. */
            const uint64_t scaled = mul2_q15(lev, l, r);
            el += (int32_t)scaled; er += (int32_t)(scaled >> 32);
            L[i] += el >> 8; R[i] += er >> 8;
            el &= 255; er &= 255;
            if (ds || rs || heard || t->delay.count) {
                const int32_t mm = CLAMP(s >> 8, -T_CLIP, T_CLIP);
                if (hto) to[i] = (int16_t)sat16(x[i] >> 8);
                if (heard) tv[i] = (int16_t)sat16((mm * lev) >> 15);
                dsend[i] = l; dsend[16 + i] = r;
                rsend[i] += fx_send(mm, rs);
            }
        }
        t->mix_rem[0] = (uint8_t)el; t->mix_rem[1] = (uint8_t)er;
        t->peak = pk;
        if (pk > mon.peak[ti]) mon.peak[ti] = pk;
        PROF(2);
        return;
    }
    if (!side) {         /* (no side of the machine's: the same steps as below, their state in locals and
                                        * the branches the block's: the dense patterns' case, SRR, BITS and MOD on) */
        const int msd_on = mmix && mtype != 2, bs = bits < 16 ? 16 - bits : 0;
        uint32_t sacc = t->srr_acc;
        int32_t sh = t->srr_hold, sp = t->srr_prev, mh = t->msrr_hold, mp = t->msrr_prev;
        zop_t h1 = t->mhp1, h2 = t->mhp2;
        for (int i = 0; i < M2K_SUB; i++) {
            int32_t s = x[i];
            if (hto) to[i] = (int16_t)sat16(s);
            s = (int32_t)mul_sh(s, vol, 15);
            if (srr) {
                sacc += sinc;
                if (sacc >= 65536u) { sacc -= 65536u; sp = sh; sh = s; }
                s = sp + (int32_t)mul_sh(sh - sp, (int32_t)sacc, 16);
            }
            if (bs) s = (sat16(s) >> bs) * (1 << bs);
            int32_t sd = 0;
            if (msd_on) {
                int32_t ms = (int32_t)mul_sh(msd[i], vol, 15);
                ms -= zop_lp(&h1, ms);
                ms -= zop_lp(&h2, ms);
                ms = (ms + 128) >> 8;
                if (srr) {
                    if (sacc < sinc) { mp = mh; mh = ms; }
                    ms = mp + (int32_t)mul_sh(mh - mp, (int32_t)sacc, 16);
                }
                if (bs) ms = (sat16(ms) >> bs) * (1 << bs);
                sd = (int32_t)mul_sh(ms, T_PAN[64], 15);
            }
            uint64_t lr = mul2_q15(s, gl, gr);
            int32_t l = (int32_t)CLAMP((int64_t)(int32_t)lr + sd, -T_CLIP, T_CLIP);
            int32_t r = (int32_t)CLAMP((int64_t)(int32_t)(lr >> 32) - sd, -T_CLIP, T_CLIP);
            int32_t as = l < 0 ? -l : l, ar = r < 0 ? -r : r;
            if (ar > as) as = ar;
            if (as > pk) pk = as;
            L[i] += (l * lev) >> 15;
            R[i] += (r * lev) >> 15;
            int32_t mm = CLAMP(s, -T_CLIP, T_CLIP);
            if (heard) tv[i] = (int16_t)sat16((mm * lev) >> 15);
            dsend[i] = l * 256; dsend[16 + i] = r * 256;
            rsend[i] += fx_send(mm, rs);
        }
        t->srr_acc = sacc; t->srr_hold = sh; t->srr_prev = sp; t->msrr_hold = mh; t->msrr_prev = mp;
        t->mhp1 = h1; t->mhp2 = h2;
        t->peak = pk;
        if (pk > mon.peak[ti]) mon.peak[ti] = pk;
        PROF(2);
        return;
    }
    for (int i = 0; i < M2K_SUB; i++) {
        int32_t s = x[i];
        if (hto) to[i] = (int16_t)sat16(s);                               /* an FX machine's input: before VOL, so VOL 0
                                                                           * keeps a track out of the mix and in the FX */
        s = (int32_t)mul_sh(s, vol, 15);
        /* the track clips here, a channel at a time after the pan: one ceiling for both while the pan holds the
         * louder side at or under it */
        if (srr) {                     /* resampled, and joined by straight lines as the Monomachine does (its images
                                        * fall twice as far in dB as a plain hold's) */
            t->srr_acc += sinc;
            if (t->srr_acc >= 65536u) { t->srr_acc -= 65536u; t->srr_prev = t->srr_hold; t->srr_hold = s; }
            s = t->srr_prev + (int32_t)mul_sh(t->srr_hold - t->srr_prev, (int32_t)t->srr_acc, 16);
        }
        if (bits < 16) s = (sat16(s) >> (16 - bits)) * (1 << (16 - bits));
        int32_t sd = 0, sl = 0, sr = 0;
        if (side) {
            int32_t ss = (int32_t)mul_sh(xs[i], a0 + ((da * i) >> 4), 15);
            ss = (int32_t)mul_sh(ss, vol, 15);
            if (srr) {
                if (t->srr_acc < sinc) { t->srr_prevs = t->srr_holds; t->srr_holds = ss; }   /* the mid's clock just ticked */
                ss = t->srr_prevs + (int32_t)mul_sh(t->srr_holds - t->srr_prevs, (int32_t)t->srr_acc, 16);
            }
            if (bits < 16) ss = (sat16(ss) >> (16 - bits)) * (1 << (16 - bits));
            /* a machine's left and right each by its side of the pan, as the Monomachine pans a stereo machine (MONO4K:
             * MONO2K added the side alike on both; at PAN 64 the same) */
            uint64_t sq = mul2_q15(ss, gl, gr);
            sl = (int32_t)sq;
            sr = (int32_t)(sq >> 32);
        }
        if (mmix && mtype != 2) {      /* the MOD effect's side: VOL, two high-passes (the low end in the middle), SRR */
            int32_t ms = (int32_t)mul_sh(msd[i], vol, 15);
            ms -= zop_lp(&t->mhp1, ms);
            ms -= zop_lp(&t->mhp2, ms);
            ms = (ms + 128) >> 8;
            if (srr) {
                if (t->srr_acc < sinc) { t->msrr_prev = t->msrr_hold; t->msrr_hold = ms; }
                ms = t->msrr_prev + (int32_t)mul_sh(t->msrr_hold - t->msrr_prev, (int32_t)t->srr_acc, 16);
            }
            if (bits < 16) ms = (sat16(ms) >> (16 - bits)) * (1 << (16 - bits));
            sd += (int32_t)mul_sh(ms, T_PAN[64], 15);
        }
        uint64_t lr = mul2_q15(s, gl, gr);
        int32_t l = (int32_t)CLAMP((int64_t)(int32_t)lr + sd + sl, -T_CLIP, T_CLIP);
        int32_t r = (int32_t)CLAMP((int64_t)(int32_t)(lr >> 32) - sd - sr, -T_CLIP, T_CLIP);
        int32_t as = l < 0 ? -l : l, ar = r < 0 ? -r : r;
        if (ar > as) as = ar;
        if (as > pk) pk = as;
        L[i] += (l * lev) >> 15;
        R[i] += (r * lev) >> 15;
        int32_t mm = CLAMP(s, -T_CLIP, T_CLIP);
        if (heard) tv[i] = (int16_t)sat16((mm * lev) >> 15);
        dsend[i] = l * 256; dsend[16 + i] = r * 256;
        rsend[i] += fx_send(mm, rs);
    }
#endif
    t->peak = pk;
    if (pk > mon.peak[ti]) mon.peak[ti] = pk;
    PROF(2);
}
