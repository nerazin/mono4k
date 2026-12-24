/* SPDX-License-Identifier: GPL-3.0-only */
/* The FM-1's store and the Patch Editor's link (firmware/fm1/m2k_link.c) on a flash in memory, with the core as the
 * FM-1 builds it (64 patterns, two unpacked, one project), and the host's side of the link as web/editor.js speaks it: a store
 * read out and written back, and what a wrong, cut, stalled, refused or busy write leaves; the pattern cache's
 * write-back, saves that rewrite only what changed, settings, DEMO, damaged stores. The flash is NOR: a write only
 * clears bits, and one over a byte not erased is counted as a fault.
 *
 *   cc -O2 -Wall -Wno-unused-function -Ifirmware/src -Ifirmware/gen -o build/host/m2k_link_test host/m2k_link_test.c
 *   build/host/m2k_link_test [WEB_STORE] [FM1_STORE_OUT]
 *
 * WEB_STORE: a store the browser wrote for the FM-1 (build/host/m2k_host --web-store PATH), written through the link;
 * FM1_STORE_OUT: the store read out of the FM-1, for the browser to read (m2k_host --fm1-store PATH). */
#include <stdio.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#define M2K_FW 1
#define M2K_PATTERNS 64
#define M2K_PAT_SLOTS 2
#define M2K_PROJECTS 1
#define M2K_IMG_DATA 47104
#define POOL
#include "../firmware/src/m2k_core.c"

/* ---- the platform, as m2k_link.c uses it */
#define APP_NAME "MONO4K"
#define APP_VER "0.0"
#include "../firmware/fm1/m2k_bank.h"
#define FELUCCA_ID "FM-1_980"
static uint8_t flash[0x100000];
static int flash_faults, flash_fail_at = -1, flash_writes, flash_erases;
static uint8_t flash_ok = 1;
static volatile uint32_t fm1_ms;
static void fm1_wdt_feed(void) {}

/* Model a worst-case pending DMA half at every erase and page program.
 * The normal six-block queue must drain and refill without skipping the
 * release tail or modifying the project being serialized. */
static int timing, queued, missed, renders;
static uint32_t tail_hash;
static void dma_half(void)
{
    if (!timing) return;
    if (queued < 2) missed++;
    else queued -= 2;
}
static void tail_block(void)
{
    int16_t pcm[256];
    m2k_render(pcm, 128);
    for (int i = 0; i < 256; i++) tail_hash = (tail_hash ^ (uint16_t)pcm[i]) * 16777619u;
    renders++;
}
static void store_audio(void)
{
    if (timing) for (int i = 0; i < 3 && queued < 6; i++, queued++) tail_block();
}
/* Lose power part-way through an operation, or immediately after it.
 * longjmp skips error recovery and every remaining instruction of the save. */
static jmp_buf power;
static int cut_after, partial, damage;
static int fl_erase4k(uint32_t off, uint32_t *took)
{
    *took = 0;
    if (off & 0xFFFu || off + 4096u > sizeof flash) return -1;
    int cut = cut_after && !--cut_after;
    memset(flash + off, 0xFF, cut && partial ? 2048 : 4096);
    if (cut) longjmp(power, 1);
    flash_erases++;
    dma_half();
    return 0;
}
static int fl_write(uint32_t off, const uint8_t *p, uint32_t n)
{
    if (off + n > sizeof flash || flash_writes++ == flash_fail_at) return -1;
    int cut = cut_after && !--cut_after;
    if (cut && partial) n /= 2;
    for (uint32_t j = 0; j < n; j += 256) dma_half();
    for (uint32_t i = 0; i < n; i++) {
        if (flash[off + i] != 0xFF) flash_faults++;
        flash[off + i] &= p[i];
    }
    /* A program nominally succeeds but a bit in the payload or the
     * final generation word is bad. Only reading it back can catch it. */
    if (damage == 1 && n == 256 && off == BANK_AT) flash[off + 16] ^= 1;
    if (damage == 2 && n == 16 && off == BANK_AT) flash[off + 12] ^= 1;
    if (cut) longjmp(power, 1);
    return 0;
}
static int st_read(uint32_t off, void *dst, uint32_t n)
{
    if (off + n > sizeof flash) return -1;
    memcpy(dst, flash + off, n);
    return 0;
}

/* the update entry's hooks (ota.c: only its 7-bit packing is used here); a reply is kept for the test */
static uint8_t reply[1024];
static uint32_t reply_n;
static int replies;
static int ota_wire_send(const uint8_t *p, uint32_t n)
{
    if (n <= sizeof reply) { memcpy(reply, p, n); reply_n = n; }
    replies++;
    return 0;
}
static int ota_frame_get(const uint8_t **p, uint32_t *n) { (void)p; (void)n; return 0; }
static void ota_frame_done(void) {}
static uint32_t ota_now_ms(void) { return fm1_ms; }
static void ota_idle(void) {}
static int ota_erase(uint32_t off) { (void)off; return -1; }
static int ota_prog(uint32_t off, const void *p, uint32_t n) { (void)off; (void)p; (void)n; return -1; }
static int ota_fread(uint32_t off, void *p, uint32_t n) { (void)off; (void)p; (void)n; return -1; }
static void ota_show(uint32_t step, int32_t code) { (void)step; (void)code; }
static void ota_commit(const uint8_t *parm) { (void)parm; }
#include "../firmware/fm1/src/ota.c"

#include "../firmware/fm1/m2k_link.c"

static void erase_flash(void)
{
    memset(flash, 0xFF, sizeof flash);
    store_load();  /* a different instrument also starts with no active slot */
}

/* ---- the editor's side */
static uint8_t ans[512];
static uint32_t ans_n;
static int wire_max;

/* a request through the platform's hook; the status of the one answer, decoded into ans (-1 not taken, -2 no answer
 * or a malformed one) */
static int req(int cmd, const uint8_t *body, uint32_t n)
{
    uint8_t f[640];
    uint32_t w = 0;
    f[w++] = 0x7D; f[w++] = 'M'; f[w++] = '2'; f[w++] = 'K'; f[w++] = (uint8_t)cmd;
    w += ota_pack7(body, n, f + w);
    if (w + 2u > 640u) return -3;                 /* (F0 and F7 around it: the platform's frame) */
    replies = 0;
    if (!app_sysex(f, w)) return -1;
    lk_service();
    if (replies != 1 || reply_n < 8u || reply[0] != 0xF0 || reply[reply_n - 1] != 0xF7 || reply[1] != 0x7D ||
        reply[2] != 'M' || reply[3] != '2' || reply[4] != 'K' || reply[5] != (cmd | 0x40)) return -2;
    for (uint32_t i = 1; i + 1 < reply_n; i++) if (reply[i] & 0x80) return -2;
    if ((int)reply_n > wire_max) wire_max = (int)reply_n;
    ans_n = ota_unpack7(reply + 6, reply_n - 7, ans, sizeof ans);
    return ans[0];
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t crc32(const uint8_t *p, uint32_t n) { return ~crc_more(0xFFFFFFFFu, p, n); }

/* the store read out: INFO, then READ 128 bytes at a time (as large as the region: a full store is ~105 KB) */
static uint8_t rx[BANK_LEN];
static int read_store(uint32_t *len)
{
    if (req(LK_INFO, 0, 0) != LK_OK || ans_n < 9u) return 0;
    uint32_t n = rd32(ans + 1), c = rd32(ans + 5);
    if (n > sizeof rx) return 0;
    for (uint32_t at = 0; at < n;) {
        uint8_t q[5];
        wr32(q, at);
        q[4] = (uint8_t)(n - at > 128u ? 128u : n - at);
        if (req(LK_READ, q, 5) != LK_OK || rd32(ans + 1) != at || ans[5] != q[4]) return 0;
        memcpy(rx + at, ans + 6, ans[5]);
        at += ans[5];
    }
    *len = n;
    return crc32(rx, n) == c;
}

/* a store written: BEGIN, WRITE 256 bytes at a time, END; the END's status (or -10 - the step that failed) */
static int write_store(const uint8_t *b, uint32_t n, uint32_t crc, uint32_t stop_after)
{
    uint8_t q[4 + 256];
    wr32(q, n);
    wr32(q + 4, crc);
    if (req(LK_BEGIN, q, 8) != LK_OK) return -10 - ans[0];
    for (uint32_t at = 0, k = 0; at < n; k++) {
        if (k == stop_after) return -100;
        uint32_t c = n - at > 256u ? 256u : n - at;
        wr32(q, at);
        memcpy(q + 4, b + at, c);
        if (req(LK_WRITE, q, 4 + c) != LK_OK || rd32(ans + 1) != at + c) return -20 - ans[0];
        at += c;
    }
    return req(LK_END, 0, 0);
}

static int fails;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) fails++;
}

/* a sound's note by its name, so each state's slot 6 has its own (the store's 'R'; m2k_host --web-store sets it so) */
static uint8_t name_root(const char *s) { unsigned h = 0; while (*s) h = h * 31u + (uint8_t)*s++; return (uint8_t)(24 + h % 72); }

static void mark(const char *pn, const char *sn)   /* a state to tell apart: pattern A01's name, sound slot 6's, its note */
{
    memset(PAT(0)->name, 0, 8);
    memcpy(PAT(0)->name, pn, strlen(pn));
    memset(snd[5].name, 0, 8);
    memcpy(snd[5].name, sn, strlen(sn));
    snd_root[5] = name_root(sn);
}
static int marked(const char *pn, const char *sn)
{
    return !strcmp(PAT(0)->name, pn) && !strcmp(snd[5].name, sn) && snd_root[5] == name_root(sn);
}
static int stored(void) { return store_load(); }

/* the pattern cache (the FM-1 keeps two of its 64 patterns unpacked, the rest packed in the working image) */
static int trigs_of(int i)
{
    int n = 0;
    for (int t = 0; t < M2K_TRACKS; t++) for (int st = 0; st < M2K_STEPS; st++) n += PAT(i)->step[t][st].flags & ST_TRIG ? 1 : 0;
    return n;
}

static void fill(int i, int seed)                 /* every step of every track a trig, its note by seed */
{
    for (int t = 0; t < M2K_TRACKS; t++)
        for (int st = 0; st < M2K_STEPS; st++) {
            m2k_step_t *x = &PAT(i)->step[t][st];
            x->flags = ST_TRIG;
            x->note = (uint8_t)(24 + (seed * 7 + t * 5 + st) % 72);
            x->cond = 0;
            x->rtrg = 0;
        }
}

static uint32_t bank_hash(void)                   /* every pattern packed, and the sound library (m2k_host --bank-hash) */
{
    uint8_t blob[BLOB_MAX];
    uint32_t h = 2166136261u;
    for (int i = 0; i < M2K_PATTERNS; i++) { int n = pat_pack(PAT(i), blob); for (int k = 0; k < n; k++) h = (h ^ blob[k]) * 16777619u; }
    for (int i = 0; i < M2K_SOUNDS; i++) {                 /* (the sounds as the store keeps them: SND_REC, then 'A') */
        const uint8_t *sb = (const uint8_t *)&snd[i];
        for (unsigned k = 0; k < SND_REC; k++) h = (h ^ sb[k]) * 16777619u;
    }
    if (snd_adsr(snd)) for (int i = 0; i < M2K_SOUNDS; i++) for (int k = P_COUNT_V21; k < P_COUNT; k++) h = (h ^ snd[i].kit[k]) * 16777619u;
    return h;
}

static void cache_tests(void)
{
    static int16_t buf[256];
    erase_flash();
    m2k_init(3);
    printf("     bank hash %08x\n", bank_hash());
    int names = !strcmp(PAT(0)->name, "CIRCUIT") && !strcmp(PAT(3)->name, "LANTERN");
    for (int i = 16; i < 64; i++) names &= !strcmp(PAT(i)->name, "INIT") && trigs_of(i) == 0;
    check(names && work_img.used < 20000u, "64 patterns: bank A's demos, banks B-D INIT, the blanks taking no room");

    m2k_pattern(16);                              /* B01 */
    PAT(16)->step[2][5].flags = ST_TRIG; PAT(16)->step[2][5].note = 49;
    m2k_pattern(36);                              /* C05 */
    PAT(36)->step[0][0].flags = ST_TRIG; PAT(36)->step[0][0].note = 40;
    m2k_pattern(0);
    m2k_pattern(63);
    int kept = cur_pat == 63 && PAT(16)->step[2][5].note == 49 && trigs_of(16) == 1 && PAT(36)->step[0][0].note == 40;
    store_save();
    m2k_init(4);
    int back = store_load() && PAT(16)->step[2][5].note == 49 && trigs_of(36) == 1 && !strcmp(PAT(0)->name, "CIRCUIT");
    check(kept && back, "patterns edited, left and come back to keep their steps, through a save and a boot");

    m2k_pattern(16);
    seq_play(1);
    m2k_pattern(36);                              /* queued: at the end of the bar */
    int queued = cur_pat == 16 && sq.queued == 36;
    for (int f = 0; f < 44100 * 12 && cur_pat == 16; f += 128) m2k_render(buf, 128);
    int switched = cur_pat == 36;
    for (int f = 0; f < 44100 * 2; f += 128) m2k_render(buf, 128);
    seq_play(0);
    check(queued && switched && trigs_of(16) == 1, "a pattern queued while playing opens at the end of the bar");

    /* the working image fills: a pattern that would not leave the playing one room is refused, and nothing is lost */
    int filled[64] = {0}, last = -1, refused = 0;
    for (int i = 16; i < 64 && !refused; i++) {
        m2k_pattern(i);
        if (cur_pat != i) { refused = 1; break; }
        fill(i, i);
        filled[i] = 1;
        last = i;
    }
    int intact = refused && last > 20;
    for (int i = 16; i <= last; i++) intact &= !filled[i] || (trigs_of(i) == 6 * 64 && PAT(i)->step[3][9].note == (uint8_t)(24 + (i * 7 + 15 + 9) % 72));
    printf("     the working image: %u of %u B, patterns full after %d full ones\n", work_img.used, IMG_DATA, last - 15);
    store_save();
    m2k_init(5);
    int stored = store_load();
    for (int i = 16; i <= last; i++) stored &= trigs_of(i) == 6 * 64;
    check(intact && stored, "patterns full: the next refused, every full one intact, through a save and a boot");

    /* a near-full store: the project saved as well, both images near their room */
    project_save(0);
    uint32_t nf = 0;
    int rd = read_store(&nf);
    static uint8_t big[BANK_LEN];
    memcpy(big, rx, nf);
    erase_flash();            /* another FM-1 */
    m2k_init(6);
    int wr = write_store(big, nf, crc32(big, nf), ~0u) == LK_OK;
    for (int i = 16; i <= last; i++) wr &= trigs_of(i) == 6 * 64;
    printf("     a near-full store: %u B\n", nf);
    check(rd && nf > 0x10000u && wr, "a near-full store (over 64 KB) read out, written into another FM-1 and played");
}

/* every step a trig and 384 locks: the most a pattern packs to */
static void fill_most(int i, int seed)
{
    fill(i, seed);
    for (int k = 0; k < M2K_LOCKS; k++) PAT(i)->lock[k] = (m2k_lock_t){(uint8_t)(k % 6), (uint8_t)((k / 6) % 64), P_VOL, (uint8_t)((k + seed) & 127)};
}

static uint32_t pat_hash(int i)
{
    uint8_t blob[BLOB_MAX];
    int n = pat_pack(PAT(i), blob);
    uint32_t h = 2166136261u;
    for (int k = 0; k < n; k++) h = (h ^ blob[k]) * 16777619u;
    return h;
}

/* the cache writes back both patterns it holds: the one played before is counted with the one playing (an edited
 * pattern left held is never dropped unwritten); and an image filled from elsewhere says PROJECT FULL rather than
 * save without the edits */
static void writeback_tests(void)
{
    static int16_t buf[256];
    int lost = 0, unsaved = 0;
    for (int e = 0; e < 384; e += 32) {          /* the image filled to a different point each run */
        erase_flash();
        m2k_init(3);
        for (int i = 16; i < 30; i++) { m2k_pattern(i); fill(i, i); }
        m2k_pattern(40);
        for (int k = 0; k < e; k++) { PAT(40)->step[k / 64][k % 64].flags = ST_TRIG; PAT(40)->step[k / 64][k % 64].note = 50; }
        int ed[4] = {51, 52, 53, 54}, opened[4] = {0};
        uint32_t h[4] = {0};
        m2k_pattern(50);
        seq_play(1);
        m2k_pattern(51);                          /* queued: into the slot not holding D03 */
        for (int f = 0; f < 44100 * 20 && cur_pat != 51; f += 128) m2k_render(buf, 128);
        seq_play(0);
        for (int k = 0; k < 4; k++) {             /* D04 .. D07, each opened in turn (or PATTERNS FULL) and filled */
            if (k) m2k_pattern(ed[k]);
            if (cur_pat != ed[k]) break;
            opened[k] = 1;
            fill_most(ed[k], k + 1);
            h[k] = pat_hash(ed[k]);
        }
        unsaved += !project_save(0);
        store_save();
        m2k_init(9);
        store_load();
        for (int k = 0; k < 4; k++) lost += opened[k] && pat_hash(ed[k]) != h[k];
    }
    check(!lost && !unsaved, "the cache: patterns edited one after the other, PROJECT SAVED and a boot: every edit kept");

    /* a store whose working image leaves no room (a browser's, near the FM-1's room): A01 grows past it */
    erase_flash();
    m2k_init(3);
    int fi = 16;
    for (; fi < M2K_PATTERNS; fi++) {
        pattern_init_blank(&pat_tmp);
        for (int t = 0; t < M2K_TRACKS; t++) for (int s = 0; s < M2K_STEPS; s++) { pat_tmp.step[t][s].flags = ST_TRIG; pat_tmp.step[t][s].note = (uint8_t)(30 + fi); }
        int n = pat_pack_img(&pat_tmp);
        if (work_img.used + (uint32_t)n > IMG_DATA - 300u) break;
        pat_drop();
        check(img_put_pat(&work_img, fi, &pat_tmp), "pack a near-full working image");
    }
    if (fi < M2K_PATTERNS) {               /* the next one in part, so 200 bytes are left whatever a pattern packs to */
        pattern_init_blank(&pat_tmp);
        pat_tmp.step[0][0].flags = ST_TRIG;
        int n1 = pat_pack_img(&pat_tmp), k = 1 + ((int)(IMG_DATA - work_img.used) - 200 - n1) / 4;
        for (int j = 0; j < k && j < M2K_TRACKS * M2K_STEPS; j++) pat_tmp.step[j / M2K_STEPS][j % M2K_STEPS].flags = ST_TRIG;
        int n = pat_pack_img(&pat_tmp);
        pat_drop();
        if (k > 0 && work_img.used + (uint32_t)n <= IMG_DATA)
            check(img_put_pat(&work_img, fi, &pat_tmp), "pack the final partial pattern");
    }
    pat_drop();
    cur_pat = 0;
    project_save(0);
    store_save();
    uint32_t failed = saves_failed;
    for (int t = 4; t < 6; t++) for (int s = 0; s < 64; s++) { PAT(0)->step[t][s].flags = ST_TRIG; PAT(0)->step[t][s].note = 72; }
    int mine = trigs_of(0), refused = !project_save(0);
    store_save();
    int told = refused && saves_failed == failed + 1 && trigs_of(0) == mine;   /* PROJECT FULL; the edits still there */
    for (int i = 16; i < 20; i++) pattern_init_blank(PAT(i));      /* the player INITs four patterns (HOME + SEQ held) */
    int saved = project_save(0);
    store_save();
    m2k_init(4);
    int back = store_load() && trigs_of(0) == mine;
    check(told && saved && back, "a working image with no room: SAVE says PROJECT FULL and keeps the edits; patterns INIT, it saves them");
}

/* a store the core refuses (its CRC right, an image's length wrong): the FM-1 keeps what it had, in the flash too */
static void refused_tests(void)
{
    erase_flash();
    m2k_init(1);
    mark("MYWORK", "MYSND");
    uint32_t na = 0;
    read_store(&na);
    static uint8_t a[BANK_LEN];
    memcpy(a, rx, na);
    a[10 + S_COUNT + 8] ^= 1;                    /* the working image's length one off */
    int st = write_store(a, na, crc32(a, na), ~0u);
    check(st == LK_REFUSED && marked("MYWORK", "MYSND") && stored() && marked("MYWORK", "MYSND"),
          "a store the core refuses: LK_REFUSED, what the FM-1 played kept, and in its flash");
}

/* while the sequencer plays, a write's pieces and its END are answered PLAYING (a sector's erase stops the sound for
 * ~50 ms): nothing erased, the transfer kept, going on once it stands; one that stalls meanwhile is written back then */
static void playing_tests(void)
{
    erase_flash();
    m2k_init(1);
    mark("PLAYA", "SNDPA");
    uint32_t na = 0;
    read_store(&na);
    static uint8_t a[BANK_LEN];
    memcpy(a, rx, na);
    mark("PLAYB", "SNDPB");
    store_save();
    uint8_t q[4 + 256];
    wr32(q, na); wr32(q + 4, crc32(a, na));
    int ok = req(LK_BEGIN, q, 8) == LK_OK;
    uint32_t at = 0;
    for (int k = 0; k < 20 && ok; k++, at += 256) { wr32(q, at); memcpy(q + 4, a + at, 256); ok = req(LK_WRITE, q, 260) == LK_OK; }
    sq.playing = 1;
    int e0 = flash_erases, w0 = flash_writes;
    wr32(q, at); memcpy(q + 4, a + at, 256);
    int held = req(LK_WRITE, q, 260) == LK_PLAYING && rd32(ans + 1) == at && req(LK_END, 0, 0) == LK_PLAYING && lk_open &&
               flash_erases == e0 && flash_writes == w0 && marked("PLAYB", "SNDPB");
    sq.playing = 0;
    for (; at < na && ok; at += 256) {
        uint32_t c = na - at > 256u ? 256u : na - at;
        wr32(q, at); memcpy(q + 4, a + at, c);
        ok = req(LK_WRITE, q, 4 + c) == LK_OK;
    }
    ok = ok && req(LK_END, 0, 0) == LK_OK && marked("PLAYA", "SNDPA");
    check(held && ok, "while it plays: a write's pieces and its END answered PLAYING, nothing erased; it goes on once it stands");

    mark("PLAYC", "SNDPC");
    store_save();
    wr32(q, na); wr32(q + 4, crc32(a, na));
    ok = req(LK_BEGIN, q, 8) == LK_OK;
    for (at = 0; at < 20 * 256 && ok; at += 256) { wr32(q, at); memcpy(q + 4, a + at, 256); ok = req(LK_WRITE, q, 260) == LK_OK; }
    sq.playing = 1;
    e0 = flash_erases;
    fm1_ms += 5000;
    lk_service();                                /* stalled: ended, its save waiting */
    uint32_t h[4];
    int waits = ok && !lk_open && save_due && flash_erases == e0 && store_header(st_live, h);
    sq.playing = 0;
    if (save_due && !m2k_playing() && !lk_open) { store_save(); save_due = 0; }   /* the glue's loop (m2k_fm1.c) */
    check(waits && stored() && marked("PLAYC", "SNDPC"), "a write that stalls while it plays: the FM-1's state written back once it stands");
}

/* a save rewrites only what changed: one the flash holds already writes nothing, a knob turned the sectors it moved */
static void save_tests(void)
{
    erase_flash();
    m2k_init(1);
    store_save();
    int e0 = flash_erases, w0 = flash_writes;
    store_save();
    int same = flash_erases == e0 && flash_writes == w0;
    /* The other slot must first get a full store. Subsequent edits
     * only erase sectors that differ from that slot's previous save. */
    m2k_pattern(2);
    store_save();
    m2k_pattern(3);
    PAT(3)->kit[2][P_PAN] ^= 1;                  /* a knob, a detent: the store as long as it was */
    int pan = PAT(3)->kit[2][P_PAN];
    e0 = flash_erases;
    flash_faults = 0;
    store_save();
    int few = flash_erases - e0;
    m2k_init(2);
    int back = stored() && PAT(3)->kit[2][P_PAN] == pan;
    printf("     a save after a knob turned: %d of %u sectors erased\n", few, (unsigned)(BANK_LEN / 4096u));
    check(same && few >= 1 && few <= 2 && back && !flash_faults, "a save the flash holds already writes nothing; a knob turned rewrites its sector and the header's");
}

static void clip_store_test(void)
{
    erase_flash();
    m2k_init(42);
    ui.splash_end = 0;
    store_save();
    int ok = 1;
    const int steps[] = {1, 1, -1, -1};
    const int want[] = {CLIP_HARD, CLIP_SOFT, CLIP_HARD, CLIP_MM};
    flash_faults = 0;
    for (int j = 0; j < 4; j++) {
        m2k_init(42);
        ok &= store_load();
        ui.splash_end = 0;
        ui.page = PG_GLO; ui.sub = GS_SET;
        m2k_button(B_PLAY, 1); m2k_button(B_PLAY, 0);
        m2k_dirty();
        m2k_encoder(E_K4, steps[j]);
        int16_t out[256];
        for (int b = 0; b < 1033; b++) m2k_render(out, 128);
        ok &= !m2k_dirty() && m2k_playing() && track_clip == want[j];
        m2k_render(out, 128);
        ok &= m2k_dirty() && !m2k_dirty();
        m2k_button(B_PLAY, 1); m2k_button(B_PLAY, 0);
        store_save();
        m2k_init(101);
        ok &= store_load();
        m2k_render(out, 128);
        ok &= track_clip == want[j] && store_.set[S_CLIP_TAG] == CLIP_TAG;
        ok &= store_.set[S_CLIP] == enc(want[j], M2K_CLIP_MODES);
    }
    check(ok && !flash_faults, "GLO CLIP during play, delayed save after Stop, all three choices after reboot");
}

static void buffer_store_test(void)
{
    erase_flash();
    m2k_init(42);
    ui.splash_end = 0;
    ui.page = PG_GLO; ui.sub = GS_PLAY;
    int ok = knob_at(0) == SETTING(S_MUTQ) && knob_at(1) == SETTING(S_REST) &&
             knob_at(2) == SETTING(S_BUF) && knob_at(3) == SETTING(S_OFS) && m2k_buffer_mode() == BUF_NORM;
    int16_t pcm[256];
    static const char *const labels[] = {"NORM", "LOW", "MIN"};
    for (unsigned j = 1; j <= BUF_COUNT; j++) {
        unsigned mode = j % BUF_COUNT;
        m2k_button(B_PLAY, 1); m2k_button(B_PLAY, 0);
        m2k_dirty();
        if (!mode) m2k_button(B_OCTD, 1);
        m2k_encoder(E_K3, 1);
        if (!mode) m2k_button(B_OCTD, 0);
        char text[16];
        const char *unit;
        fmt(pinfo(0, knob_at(2)), 0, knob_value(knob_at(2)), text, &unit);
        ok &= m2k_playing() && m2k_buffer_mode() == mode && !strcmp(text, labels[mode]);
        ok &= !strcmp(unit, buffer_time(6 - 2 * mode));
        m2k_frame(10);
        for (int i = 0; i < 1033; i++) m2k_render(pcm, 128);
        ok &= !m2k_dirty();
        m2k_render(pcm, 128);
        ok &= m2k_dirty() && !m2k_dirty();
        m2k_button(B_PLAY, 1); m2k_button(B_PLAY, 0);
        store_save();
        m2k_init(43);
        ok &= store_load() && m2k_buffer_mode() == mode;
        ui.splash_end = 0;
        ui.page = PG_GLO; ui.sub = GS_PLAY;
    }
    check(ok && !flash_faults, "GLO PLAY knob 3 changes BUF while playing, saves after Stop and resets with OCT-");

    uint32_t h[4];
    st_read(st_live, h, sizeof h);
    uint8_t *settings = flash + st_live + STORE_HDR + 10;
    ok = !settings[S_BUF] && !settings[S_BUF_TAG];
    for (int i = 0; i < 3; i++) {
        settings[S_BUF] = i == 0 ? enc(BUF_MIN, BUF_COUNT) : i == 1 ? 255 : 96;
        settings[S_BUF_TAG] = i ? BUF_TAG : 0;
        ok &= m2k_store_unpack((int)h[1]) && m2k_buffer_mode() == BUF_NORM && knob_value(SETTING(S_BUF)) == 0;
    }
    check(ok, "untagged, erased and malformed BUF settings open at NORM");
}

static void offset_store_test(void)
{
    erase_flash();
    m2k_init(42);
    m2k_setting(S_BUF, enc(BUF_MIN, BUF_COUNT));
    m2k_setting(S_SYNI, 80);
    store_save();
    int ok = !clock_offset();
    static const int offsets[] = {-40, -15, 1, 40, 0};
    for (unsigned j = 0; j < sizeof offsets / sizeof *offsets; j++) {
        int ms = offsets[j];
        ui.splash_end = 0;
        ui.page = PG_GLO; ui.sub = GS_PLAY;
        m2k_frame(300);
        m2k_midi_from(M2K_TRS, 0xfa, 0, 0);
        if (ms) {
            int d = ms > clock_offset() ? 1 : -1;
            int count = abs(ms - clock_offset());
            for (int i = 0; i < count; i++) {
                int old = clock_offset();
                ui.now += 6;
                m2k_encoder(E_K4, d);
                ok &= clock_offset() == old + d;   /* one ms, even on a fast turn */
            }
        } else {
            m2k_button(B_OCTD, 1); m2k_encoder(E_K4, 1); m2k_button(B_OCTD, 0);
        }
        char text[16], want[16];
        const char *unit;
        snprintf(want, sizeof want, ms > 0 ? "+%d" : "%d", ms);
        fmt(pinfo(0, knob_at(3)), 0, knob_value(knob_at(3)), text, &unit);
        ok &= !strcmp(text, want) && !strcmp(unit, "MS") && mx.ext && m2k_playing();
        m2k_frame(900);
        m2k_midi_from(M2K_TRS, 0xfc, 0, 0);
        store_save();
        m2k_init(43);
        ok &= store_load() && clock_offset() == ms && clk_from() == 2 && m2k_buffer_mode() == BUF_MIN;
    }
    check(ok && !flash_faults, "GLO PLAY knob 4 signed clock offset, one ms per click, reboot and OCT- reset");
    uint32_t h[4];
    st_read(st_live, h, sizeof h);
    uint8_t *settings = flash + st_live + STORE_HDR + 10;
    ok = !settings[S_OFS] && !settings[S_OFS_TAG];
    for (int i = 0; i < 3; i++) {
        settings[S_OFS] = i == 0 ? 17 : i == 1 ? 255 : 2 * OFS_RANGE + 1;
        settings[S_OFS_TAG] = i ? OFS_TAG : 0;
        ok &= m2k_store_unpack((int)h[1]) && !clock_offset() && knob_value(SETTING(S_OFS)) == OFS_RANGE;
    }
    check(ok, "untagged, erased and out-of-range clock offsets open at zero");
}

static void stop_save_test(void)
{
    static uint8_t expected[BANK_LEN];
    uint32_t ref = 0;
    int blocks = 0;
    for (int run = 0; run < 2; run++) {
        erase_flash();
        m2k_init(42);
        m2k_frame(10);
        m2k_frame(3010);
        m2k_pattern(3);
        m2k_dirty();
        m2k_button(B_PLAY, 1); m2k_button(B_PLAY, 0);
        for (int b = 0; b < 400; b++) tail_block();
        PAT(cur_pat)->kit[1][P_PAN] ^= 1;
        m2k_button(B_SAVE, 1); m2k_button(B_SAVE, 0);
        save_due = (uint8_t)m2k_dirty();
        check(save_due && m2k_playing(), "SAVE queued during playback");
        m2k_button(B_PLAY, 1); m2k_button(B_PLAY, 0);
        queued = 6;
        missed = renders = 0;
        tail_hash = 2166136261u;
        timing = !run;
        if (save_due && !m2k_playing() && !lk_open) { store_save(); save_due = 0; }
        timing = 0;
        if (!run) {
            blocks = renders;
            ref = tail_hash;
            memcpy(expected, flash + BANK_AT, BANK_LEN);
            check(!save_due && !missed && blocks >= 34 && queued >= 4, "Stop with a pending SAVE keeps DMA supplied between flash pages");
        } else {
            for (int i = 0; i < blocks; i++) tail_block();
            check(tail_hash == ref && !memcmp(expected, flash + BANK_AT, BANK_LEN) && store_load(),
                  "interleaved save matches uninterrupted audio and the complete flash image");
        }
    }
}

/* GLO > MIDI's channel turned on the panel: saved once it has stood 3 s, there after a power cycle */
static void setting_tests(void)
{
    static int16_t buf[256];
    erase_flash();
    m2k_init(1);
    store_save();
    m2k_dirty();
    ui.page = PG_GLO; ui.sub = GS_MIDI;
    edit(0, 1);
    edit(0, 1);
    int v = store_.set[S_MCH], early = m2k_dirty();
    for (int f = 0; f < 44100 * 3 + 4410; f += 128) m2k_render(buf, 128);
    if (m2k_dirty()) save_due = 1;               /* the glue's loop */
    if (save_due && !m2k_playing() && !lk_open) { store_save(); save_due = 0; }
    m2k_init(2);
    check(!early && v > 0 && store_load() && store_.set[S_MCH] == v, "a setting turned is saved once it stands, there after a power cycle");
}

/* GLO > SET > DEMO on the FM-1: A01-A04 back, A05 the player's kept */
static void demo_tests(void)
{
    m2k_init(1);
    for (uint32_t ms = 0; ms <= 3000; ms += 500) m2k_frame(ms);
    m2k_pattern(4);
    memset(PAT(4)->name, 0, 8); memcpy(PAT(4)->name, "MINE", 4);
    for (int s = 0; s < 64; s++) PAT(4)->step[0][s].flags = ST_TRIG;
    m2k_pattern(0);
    memset(PAT(0)->name, 0, 8); memcpy(PAT(0)->name, "WIPED", 5);
    ui.page = PG_GLO; ui.sub = GS_SET; ui.now = 3200;
    int dk = knob_param(PG_GLO, GS_SET, 2) == SETTING(23);
    edit(2, 1);
    m2k_button(B_OCTU, 1); m2k_button(B_OCTU, 0);   /* YES */
    int mine = 0;
    for (int s = 0; s < 64; s++) mine += PAT(4)->step[0][s].flags & ST_TRIG;
    check(dk && !strcmp(PAT(0)->name, "CIRCUIT") && !strcmp(PAT(3)->name, "LANTERN") && !strcmp(PAT(4)->name, "MINE") && mine == 64 &&
          !strcmp(ui.toast2, "A01-A04, THE REST KEPT"), "DEMO: A01-A04 back, A05 the player's kept, the message says so");
}

/* damaged stores in the flash, read as at boot: refused, or played and drawn, the patterns opening one by one */
static void fuzz_tests(void)
{
    static uint8_t good[BANK_LEN];
    static int16_t buf[256];
    uint32_t r = 777;
    erase_flash();
    m2k_init(1);
    for (int i = 16; i < 20; i++) { m2k_pattern(i); fill(i, i); }
    store_save();
    uint32_t h[4];
    st_read(st_live, h, 16);
    uint32_t n = h[1];
    memcpy(good, flash + st_live + STORE_HDR, n);
    int loaded = 0;
    for (int it = 0; it < 120; it++) {
        memcpy(flash + st_live + STORE_HDR, good, n);
        uint32_t len = n;
        for (int k = 0, f = 1 + (int)((r = r * 1664525u + 1013904223u) >> 8) % 8; k < f; k++) {
            r = r * 1664525u + 1013904223u;
            flash[st_live + STORE_HDR + (r >> 8) % n] ^= (uint8_t)(1u << (r & 7u));
        }
        r = r * 1664525u + 1013904223u;
        if ((r >> 8) % 4 == 0) len = (r >> 12) % n;
        m2k_init(2);
        if (!m2k_store_unpack((int)len)) continue;
        loaded++;
        for (int j = 0; j < 6; j++) {               /* six opened through the cache, the last played (from the boot's
                                                     * state: a track's machine changed under its sound is the DSP's) */
            r = r * 1664525u + 1013904223u;
            m2k_pattern((int)((r >> 8) % 24));
            m2k_frame(4000 + 40u * (uint32_t)(it * 6 + j));
        }
        seq_play(1);
        for (int f = 0; f < 128 * 6; f += 128) m2k_render(buf, 128);
        seq_play(0);
    }
    printf("     damaged stores in the flash: %d of 120 loaded\n", loaded);
    check(loaded > 10, "damaged stores in the flash: refused, or played and drawn with their patterns opening");
}

/* Exercise both sides of the RAM mirror boundary and the full image.
 * This synthetic image is discarded before the real project tests. */
static void wave_room(void)
{
    static uint8_t bytes[IMG_DATA];
    for (unsigned i = 0; i < IMG_DATA; i++) bytes[i] = (uint8_t)(i * 57 + 121);
    const unsigned limit = IMG_DATA - sizeof MM_SINE;
    img_clear(proj, "ROOM");
    check(img_put(proj, 0, bytes, limit), "project touches but does not enter sine copy");
    img_wave_init();
    check(mm_wave != MM_SINE && !memcmp(mm_wave, MM_SINE, sizeof MM_SINE) &&
          !memcmp(proj->data, bytes, limit), "both aligned tables and all project bytes intact");
    check(img_put(proj, 1, bytes + limit, 1) && mm_wave == MM_SINE, "first new byte evicts sine copy");
    check(img_put(proj, 1, bytes + limit, IMG_DATA - limit), "full project still fits");
    img_wave_init();
    check(mm_wave == MM_SINE && !memcmp(proj->data, bytes, IMG_DATA), "full image takes priority");
    check(img_put(proj, 1, bytes, 0) && mm_wave == MM_SINE, "shrinking does not reactivate stale data");
    img_wave_init();
    check(mm_wave != MM_SINE && !memcmp(mm_wave, MM_SINE, sizeof MM_SINE), "refill at initialization");
}

static uint8_t before_cut[BANK_LEN], incoming[SLOT_LEN];
static uint32_t incoming_n;

/* Reboot after every erase and page program of an autosave or USB restore.
 * Compare the complete prior or next payload, including sounds and settings. */
static int cut_once(int restore, int nth)
{
    memcpy(flash + BANK_AT, before_cut, BANK_LEN);
    m2k_init(42);
    if (!store_load() || !marked("PREV", "SOUND1")) return -1;
    uint32_t old = st_live;
    int interrupted = 1;
    if (!setjmp(power)) {
        cut_after = nth;
        if (restore) write_store(incoming, incoming_n, crc32(incoming, incoming_n), ~0u);
        else {
            store_.set[S_CLIP_TAG] = CLIP_TAG;
            store_.set[S_CLIP] = enc(CLIP_SOFT, 3);
            store_save();
        }
        interrupted = 0;
    }
    cut_after = 0;
    lk_open = lk_pending = lk_done = save_due = st_dry = 0;
    sec_at = -1;
    m2k_init(1);
    if (!store_load() || memcmp(flash + old, before_cut + (old - BANK_AT), SLOT_LEN)) return -1;
    if (st_live == old) return interrupted ? 1 : -1;
    if (restore) {
        if (!marked("NEXT", "SOUND2") || memcmp(flash + st_live + STORE_HDR, incoming, incoming_n)) return -1;
    } else if (!marked("PREV", "SOUND1") || store_.set[S_CLIP] != enc(CLIP_SOFT, 3)) return -1;
    return interrupted;
}

static void power_tests(void)
{
    erase_flash();
    m2k_init(1);
    mark("NEXT", "SOUND2");
    check(read_store(&incoming_n) && incoming_n < SLOT_LEN, "prepare a USB restore");
    memcpy(incoming, rx, incoming_n);
    flash_faults = 0;
    for (int legacy = 0; legacy <= 1; legacy++) {
        erase_flash();
        m2k_init(1);
        if (!legacy) { mark("OLDER", "OLD"); store_save(); }
        mark("PREV", "SOUND1");
        store_save();
        if (legacy) wr32(flash + SLOT_ORIG + 12, 0);
        memcpy(before_cut, flash + BANK_AT, BANK_LEN);
        for (int restore = 0; restore < 2; restore++) {
            int ok = 1, total = 0;
            for (partial = 0; partial <= 1; partial++) {
                int rc = 1;
                for (int i = 1; rc > 0 && i < 1000; i++) {
                    rc = cut_once(restore, i);
                    total += rc > 0;
                }
                ok &= rc == 0;
            }
            printf("     %s %s: %d power cuts\n", legacy ? "legacy" : "rotating", restore ? "restore" : "autosave", total);
            check(ok && total >= 36 && !flash_faults, "only complete stores boot after interrupted erase, payload or header");
        }
    }
    /* Force rollover, then damage the newer slot. */
    erase_flash();
    mark("NEXT", "SOUND2");
    store_save();
    wr32(flash + st_live + 12, 0x0000FFFFu);
    check(store_load() && st_gen == 65535, "generation before wrap");
    mark("WRAP", "NEXT");
    store_save();
    check(store_load() && !st_gen && marked("WRAP", "NEXT"), "generation wraps to zero");
    flash[st_live + STORE_HDR + 10] ^= 1;
    check(store_load() && marked("NEXT", "SOUND2"), "a corrupt latest payload falls back to the previous slot");

    for (int fault = 1; fault <= 2; fault++) {
        erase_flash();
        m2k_init(1);
        mark("PREV", "SOUND1");
        store_save();
        damage = fault;
        int status = write_store(incoming, incoming_n, crc32(incoming, incoming_n), ~0u);
        damage = 0;
        int kept = status == LK_FLASH && marked("PREV", "SOUND1") && req(LK_END, 0, 0) == LK_IDLE;
        m2k_init(2);
        check(kept && store_load() && marked("PREV", "SOUND1") && st_live == SLOT_ORIG,
              fault == 1 ? "payload readback catches a silent flash error" : "a damaged generation cannot commit");
    }
}

int main(int argc, char **argv)
{
    wave_room();
    erase_flash();
    m2k_init(1);
    check(!store_load(), "an erased flash holds no store: the factory's bank stays");

    check(crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u, "the store's CRC-32 is the editor's (zlib's): 123456789, CBF43926");
    uint8_t f0[4] = {0x00, 0x59, 0x11, 0x00};
    check(!app_sysex(f0, 4), "the update entry's frames are left to it");
    check(req(LK_HELLO, 0, 0) == LK_OK && ans[1] == 1 && ans[2] == 64 && ans[3] == 1 && ans[4] == M2K_SOUNDS &&
          !memcmp(ans + 8, "MONO4K", 6) && rd32(ans + 24) == M2K_IMG_DATA,
          "HELLO: the link's version, 64 patterns, 1 project, 128 sounds, the name, the image's room");

    mark("LINKA", "SNDA");
    uint32_t na = 0;
    check(read_store(&na) && na > 1000u, "the store read out: saved first, 128 bytes a reply, its CRC-32 agrees");
    printf("     store %u B, the longest reply %d wire bytes\n", na, wire_max);
    check(wire_max <= 3 * 64, "a reply fits the platform's SysEx queue (64 USB-MIDI packets) without waiting");
    static uint8_t a[BANK_LEN];
    memcpy(a, rx, na);
    check(!memcmp(a, flash + st_live + STORE_HDR, na), "what was read is what the flash holds");
    if (argc > 2) {
        FILE *f = fopen(argv[2], "wb");
        if (f) { fwrite(a, 1, na, f); fclose(f); }
    }

    mark("LINKB", "SNDB");
    store_save();
    check(stored() && marked("LINKB", "SNDB"), "(a second state saved)");
    flash_faults = 0;
    int st = write_store(a, na, crc32(a, na), ~0u);
    check(st == LK_OK && marked("LINKA", "SNDA"), "a store written: the core reads it, the patterns and the sounds (their notes too)");
    check(stored() && marked("LINKA", "SNDA"), "and it is the FM-1's store from then on");
    check(flash_faults == 0, "no byte programmed without its erase");
    int writes = flash_writes;
    fm1_ms += 8000;
    int retry = req(LK_END, 0, 0);
    fm1_ms += 8000;
    check(retry == LK_OK && req(LK_END, 0, 0) == LK_OK && flash_writes == writes && marked("LINKA", "SNDA"),
          "lost END response: both browser retries acknowledge the same commit without writing again");
    fm1_ms += 8000;
    check(req(LK_END, 0, 0) == LK_IDLE, "a stale END receives no acknowledgement");

    mark("LINKC", "SNDC");
    check(write_store(a, na, crc32(a, na) ^ 1u, ~0u) == LK_CRC && marked("LINKC", "SNDC"),
          "a wrong CRC is refused: the FM-1 keeps what it plays");
    check(stored() && marked("LINKC", "SNDC"), "and its own state is back in the flash");

    uint8_t q[4 + 8];
    wr32(q, na); wr32(q + 4, crc32(a, na));
    check(req(LK_BEGIN, q, 8) == LK_OK, "(a write begun)");
    wr32(q, 256); memset(q + 4, 0, 8);
    check(req(LK_WRITE, q, 12) == LK_ORDER && rd32(ans + 1) == 0, "a chunk out of order is refused, the next offset said");
    fm1_ms += 5000;
    lk_service();
    check(!lk_open && stored() && marked("LINKC", "SNDC"), "a write that stalls 4 s ends: the FM-1's state back in the flash");

    check(write_store(a, na, crc32(a, na), 5) == -100, "(a write cut after five chunks)");
    fm1_ms += 5000;
    lk_service();
    check(stored() && marked("LINKC", "SNDC"), "a write cut short leaves the FM-1 as it was");

    sq.playing = 1;
    check(req(LK_INFO, 0, 0) == LK_PLAYING && req(LK_BEGIN, q, 8) == LK_PLAYING, "while it plays: neither read nor write");
    sq.playing = 0;

    check(req(LK_END, 0, 0) == LK_IDLE && req(LK_WRITE, q, 12) == LK_IDLE, "an END or a chunk with no write begun: refused");
    wr32(q, SLOT_LEN); wr32(q + 4, 0);
    check(req(LK_BEGIN, q, 8) == LK_BIG, "a store larger than the region: refused");
    check(req(0x30, 0, 0) == LK_BAD, "an unknown request: answered, refused");

    flash_fail_at = flash_writes + 1;              /* (the write's second program: the sectors it holds alike are left) */
    st = write_store(a, na, crc32(a, na), ~0u);
    flash_fail_at = -1;
    check(st != LK_OK && stored() && marked("LINKC", "SNDC"), "a flash that fails during a write: refused, the FM-1's state kept");

    if (argc > 1) {                                /* the browser's store for the FM-1 */
        FILE *f = fopen(argv[1], "rb");
        static uint8_t w[BANK_LEN];
        size_t n = f ? fread(w, 1, sizeof w, f) : 0;
        if (f) fclose(f);
        check(n > 0 && write_store(w, (uint32_t)n, crc32(w, (uint32_t)n), ~0u) == LK_OK && marked("WEB16", "WEBSND"),
              "a store the browser wrote for the FM-1 (64 patterns, 1 project): written and read");
    }

    cache_tests();
    writeback_tests();
    refused_tests();
    playing_tests();
    save_tests();
    clip_store_test();
    buffer_store_test();
    offset_store_test();
    stop_save_test();
    setting_tests();
    demo_tests();
    fuzz_tests();
    power_tests();

    uint8_t pk[10] = {0, 1, 2, 0x7F, 0x80, 0xFF, 0x55, 0xAA, 0x01, 0xFE}, pw[16];
    uint32_t pn = ota_pack7(pk, 10, pw);
    printf("     pack7 of 00 01 02 7F 80 FF 55 AA 01 FE:");
    for (uint32_t i = 0; i < pn; i++) printf(" %02X", pw[i]);
    printf("\n");
    printf("%s (%d failed)\n", fails ? "link test FAILED" : "link test passed", fails);
    return fails != 0;
}
