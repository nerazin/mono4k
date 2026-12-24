/* SPDX-License-Identifier: GPL-3.0-only */
/* MONO2K on the FM-1: the store in the flash and the Patch Editor's link to it. Included by m2k_fm1.c after the
 * platform; host/m2k_link_test.c runs it on a flash in memory. From the platform it takes fl_erase4k, fl_write,
 * st_read, flash_ok, store_audio, fm1_wdt_feed, fm1_ms, ota_pack7 / ota_unpack7 and ota_wire_send; BANK_AT / BANK_LEN and
 * APP_NAME / APP_VER are the glue's. */

/* Always write the inactive slot. Its first sector is programmed with an
 * erased header. Only publish a length, CRC and generation after reading
 * the payload back. Generation and its complement share the old reserved
 * word so a torn program cannot make an older slot look newer. */
static uint32_t st_live, st_source;
static uint16_t st_gen;
static uint32_t st_target(void) { return st_live == SLOT_ORIG ? BANK_AT : SLOT_ORIG; }
#define STORE_MAGIC 0x464B324Du                 /* "M2KF" */
#define STORE_HDR 16u
/* The sector persists across SysEx packets. sec_at starts invalid and each
 * new sector is filled before use, so the buffer needs no boot initialization. */
#ifdef M2K_PI32_DSP
static uint8_t sec[4096] __attribute__((section(".store_sector"), aligned(4)));
#else
static uint8_t sec[4096];
#endif
static int32_t sec_at = -1;                     /* the sector the buffer holds, -1 none */
static uint32_t st_crc, saves_failed;
static uint8_t save_due, st_dry;                /* st_dry: the stream counted into st_crc, nothing written */

static uint32_t crc_more(uint32_t c, const uint8_t *p, uint32_t n)
{
    static const uint32_t T[16] = {0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u,
                                   0x4DB26158u, 0x5005713Cu, 0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
                                   0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu};   /* a nibble at a time */
    while (n--) {
        c ^= *p++;
        c = (c >> 4) ^ T[c & 15u];
        c = (c >> 4) ^ T[c & 15u];
    }
    return c;
}

static int sec_flush(void)
{
    uint32_t took, at, k;
    uint8_t cmp[256];
    int rc;
    if (sec_at < 0) return 0;
    at = st_target() + (uint32_t)sec_at * 4096u;
    for (k = 0; k < 4096u; k += sizeof cmp) {   /* the same bytes there already: no erase */
        store_audio();
        if (st_read(at + k, cmp, sizeof cmp) || memcmp(cmp, sec + k, sizeof cmp)) break;
    }
    if (k == 4096u) { sec_at = -1; return 0; }
    fm1_wdt_feed();
    rc = fl_erase4k(at, &took);
    /* fl_write drops the interrupt mask after each 256-byte page.
     * Give the sound the same opportunity before starting the next. */
    for (k = 0; !rc && k < 4096u; k += 256u) {
        store_audio();
        rc = fl_write(at + k, sec + k, 256u);
    }
    store_audio();
    sec_at = -1;
    return rc;
}

int m2k_fw_store_put(uint32_t off, const uint8_t *p, uint32_t n)
{
    if (off > SLOT_LEN - STORE_HDR || n > SLOT_LEN - STORE_HDR - off) return -1;
    off += STORE_HDR;
    while (n) {
        uint32_t s = off >> 12, o = off & 4095u, k = 4096u - o;
        if (k > n) k = n;
        /* Bound the dry pass too. A single packed image can be 46 KiB. */
        if (!o) store_audio();
        st_crc = crc_more(st_crc, p, k);
        if (!st_dry) {
            if ((int32_t)s != sec_at) {
                if (sec_flush()) return -1;
                sec_at = (int32_t)s;
                memset(sec, 0xFF, sizeof sec);
            }
            memcpy(sec + o, p, k);
        }
        off += k;
        p += k;
        n -= k;
    }
    return 0;
}

int m2k_fw_store_get(uint32_t off, uint8_t *p, uint32_t n)
{
    if (!st_source || off > SLOT_LEN - STORE_HDR || n > SLOT_LEN - STORE_HDR - off) return -1;
    return st_read(st_source + STORE_HDR + off, p, n);
}

static int store_crc(uint32_t slot, uint32_t len, uint32_t crc, int during_save)
{
    uint8_t b[256];
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t at = 0; at < len; at += sizeof b) {
        uint32_t k = len - at > sizeof b ? sizeof b : len - at;
        if (!(at & 4095u)) fm1_wdt_feed();
        if (during_save) store_audio();
        if (st_read(slot + STORE_HDR + at, b, k)) return 0;
        c = crc_more(c, b, k);
    }
    return ~c == crc;
}

static int store_header(uint32_t slot, uint32_t *h)
{
    if (st_read(slot, h, STORE_HDR) || h[0] != STORE_MAGIC || !h[1] || h[1] > SLOT_LEN - STORE_HDR) return 0;
    return (slot == SLOT_ORIG && !h[3]) || ((h[3] >> 16) ^ (h[3] & 65535u)) == 65535u;
}

static int store_load(void)
{
    uint32_t h[2][4], slots[2] = {SLOT_ORIG, BANK_AT};
    int valid[2], first;
    st_live = st_source = st_gen = 0;
    if (!flash_ok) return 0;
    for (int i = 0; i < 2; i++) valid[i] = store_header(slots[i], h[i]);
    /* Adjacent generations, including 65535 -> 0. A legacy header is generation zero. */
    first = valid[1] && (!valid[0] || (uint16_t)(h[1][3] - h[0][3]) == 1);
    for (int j = 0; j < 2; j++) {
        int i = first ^ j;
        if (!valid[i] || !store_crc(slots[i], h[i][1], h[i][2], 0)) continue;
        st_source = slots[i];
        if (m2k_store_unpack((int)h[i][1])) {
            st_live = st_source;
            st_gen = (uint16_t)h[i][3];
            return 1;
        }
    }
    st_source = 0;
    return 0;
}

static int store_commit(uint32_t len, uint32_t crc, int restore)
{
    uint32_t slot = st_target(), gen = (uint16_t)(st_gen + 1);
    uint32_t h[4] = {STORE_MAGIC, len, crc, gen | ((gen ^ 65535u) << 16)}, readback[4];
    if (sec_flush() || !store_crc(slot, len, crc, 1)) return -1;
    if (restore) {
        st_source = slot;
        int valid = m2k_store_check((int)len);
        st_source = st_live;
        if (!valid) return 0;
    }
    if (fl_write(slot, (const uint8_t *)h, STORE_HDR) ||
        st_read(slot, readback, STORE_HDR) || memcmp(h, readback, STORE_HDR)) return -1;
    st_gen = (uint16_t)gen;
    st_live = st_source = slot;
    return 1;
}

static void store_save(void)
{
    uint32_t h[4], crc;
    int len;
    if (!flash_ok) return;
    st_crc = 0xFFFFFFFFu;
    st_dry = 1;
    len = m2k_store_pack();
    st_dry = 0;
    if (len <= 0) { saves_failed++; return; }
    crc = ~st_crc;
    if (st_live && store_header(st_live, h) && h[1] == (uint32_t)len && h[2] == crc) return;
    st_crc = 0xFFFFFFFFu;
    sec_at = -1;
    if (m2k_store_pack() != len || ~st_crc != crc || store_commit((uint32_t)len, crc, 0) != 1) saves_failed++;
}

/* ---- the link: the website's Patch Editor reads the store and writes one back over USB-MIDI SysEx,
 * F0 7D 'M' '2' 'K' cmd pack7(body) F7, each request answered (cmd | 0x40, a status first) before the host sends the
 * next (the platform keeps one frame). The store goes out as it lies in the flash, saved first, 128 bytes a reply;
 * one comes in the same way, 256 bytes a request, into the inactive slot, and its header is written once its length
 * and CRC-32 agree; the core then reads it as at boot. Anything that fails or stalls (4 s) writes the FM-1's own state
 * back. Only while the sequencer stands: a sector's erase stops the sound (a write or its END while it plays is
 * answered PLAYING, the transfer kept open; the state written back once it stands). */
enum { LK_HELLO = 1, LK_INFO, LK_READ, LK_BEGIN, LK_WRITE, LK_END };
enum { LK_OK, LK_PLAYING, LK_BIG, LK_IDLE, LK_ORDER, LK_FLASH, LK_CRC, LK_REFUSED, LK_BAD };
#define LK_IN 640u                               /* the platform's frame */
static uint8_t lk_in[LK_IN], lk_dec[320], lk_out[140], lk_wire[8u + 162u];
static uint32_t lk_n, lk_len, lk_crc, lk_at, lk_ms;
static uint8_t lk_pending, lk_open, lk_done;

static int app_sysex(const uint8_t *p, uint32_t n)
{
    if (n < 5u || p[0] != 0x7Du || p[1] != 'M' || p[2] != '2' || p[3] != 'K') return 0;
    if (!lk_pending && n <= LK_IN) {
        memcpy(lk_in, p, n);
        lk_n = n;
        lk_pending = 1;
    }
    return 1;
}

static uint32_t lk_rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void lk_wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static void lk_reply(uint32_t cmd, uint32_t n)   /* lk_out[0..n) */
{
    uint32_t w = 0;
    lk_wire[w++] = 0xF0; lk_wire[w++] = 0x7D; lk_wire[w++] = 'M'; lk_wire[w++] = '2'; lk_wire[w++] = 'K';
    lk_wire[w++] = (uint8_t)(cmd | 0x40u);
    w += ota_pack7(lk_out, n, lk_wire + w);
    lk_wire[w++] = 0xF7;
    ota_wire_send(lk_wire, w);
}

static void lk_status(uint32_t cmd, uint32_t st) { lk_out[0] = (uint8_t)st; lk_reply(cmd, 1); }

static void lk_abort(void)                       /* a write cut short: the FM-1's own state back into the flash */
{
    lk_open = 0;
    if (m2k_playing()) save_due = 1;             /* (the glue saves once the sequencer stands) */
    else store_save();
}

static void lk_service(void)
{
    uint32_t cmd, d, h[4];
    if (lk_open && fm1_ms - lk_ms > 4000u) lk_abort();
    if (!lk_pending) return;
    cmd = lk_in[4];
    d = ota_unpack7(lk_in + 5, lk_n - 5u, lk_dec, sizeof lk_dec);
    lk_pending = 0;
    if (cmd != LK_END) lk_done = 0;
    if (d > sizeof lk_dec) { lk_status(cmd, LK_BAD); return; }
    switch (cmd) {
    case LK_HELLO: {                             /* 1, the counts, playing, the name and version, the image's room */
        static const char nm[] = APP_NAME " " APP_VER;
        uint32_t i;
        memset(lk_out, 0, 28);
        lk_out[0] = LK_OK; lk_out[1] = 1; lk_out[2] = M2K_PATTERNS; lk_out[3] = M2K_PROJECTS; lk_out[4] = M2K_SOUNDS;
        lk_out[5] = (uint8_t)m2k_playing();
        for (i = 0; i < 16u && nm[i]; i++) lk_out[8 + i] = (uint8_t)nm[i];
        lk_wr32(lk_out + 24, M2K_IMG_DATA);      /* the most a project's packed patterns may take */
        lk_reply(cmd, 28);
        break;
    }
    case LK_INFO: {                              /* saved now, then its length and CRC */
        uint32_t failed = saves_failed;
        if (lk_open) lk_abort();
        if (m2k_playing()) { lk_status(cmd, LK_PLAYING); break; }
        store_save();
        save_due = 0;
        if (saves_failed != failed || !st_live || !store_header(st_live, h)) { lk_status(cmd, LK_FLASH); break; }
        lk_out[0] = LK_OK;
        lk_wr32(lk_out + 1, h[1]);
        lk_wr32(lk_out + 5, h[2]);
        lk_reply(cmd, 9);
        break;
    }
    case LK_READ: {                              /* off, n (up to 128) -> off, n, the bytes */
        uint32_t off, n;
        if (d < 5u) { lk_status(cmd, LK_BAD); break; }
        off = lk_rd32(lk_dec);
        n = lk_dec[4] > 128u ? 128u : lk_dec[4];
        if (m2k_fw_store_get(off, lk_out + 6, n)) { lk_status(cmd, LK_BIG); break; }
        lk_out[0] = LK_OK;
        lk_wr32(lk_out + 1, off);
        lk_out[5] = (uint8_t)n;
        lk_reply(cmd, 6u + n);
        break;
    }
    case LK_BEGIN:                               /* length, CRC */
        if (d < 8u) { lk_status(cmd, LK_BAD); break; }
        if (m2k_playing()) { lk_status(cmd, LK_PLAYING); break; }
        lk_len = lk_rd32(lk_dec);
        lk_crc = lk_rd32(lk_dec + 4);
        if (!lk_len || lk_len > SLOT_LEN - STORE_HDR || !flash_ok) { lk_status(cmd, LK_BIG); break; }
        lk_open = 1;
        lk_at = 0;
        lk_ms = fm1_ms;
        st_crc = 0xFFFFFFFFu;
        sec_at = -1;
        lk_status(cmd, LK_OK);
        break;
    case LK_WRITE: {                             /* off, the bytes (up to 256) -> status, the next offset */
        uint32_t off = d >= 4u ? lk_rd32(lk_dec) : 0, n = d >= 4u ? d - 4u : 0, st = LK_OK;
        if (!lk_open) st = LK_IDLE;
        else if (m2k_playing()) { st = LK_PLAYING; lk_ms = fm1_ms; }   /* nothing written: the same piece once it stands */
        else if (d < 5u || off != lk_at || lk_at + n > lk_len) st = LK_ORDER;
        else if (m2k_fw_store_put(off, lk_dec + 4, n)) { st = LK_FLASH; lk_abort(); }
        else { lk_at += n; lk_ms = fm1_ms; }
        lk_out[0] = (uint8_t)st;
        lk_wr32(lk_out + 1, lk_at);
        lk_reply(cmd, 5);
        break;
    }
    case LK_END: {
        uint32_t st = LK_OK;
        /* The browser retries twice at eight seconds if the final reply
         * was lost. Replay only this transaction's successful END. */
        if (!lk_open) { lk_status(cmd, lk_done && fm1_ms - lk_ms < 20000u ? LK_OK : LK_IDLE); break; }
        if (m2k_playing()) { lk_ms = fm1_ms; lk_status(cmd, LK_PLAYING); break; }
        lk_open = 0;
        if (lk_at != lk_len || ~st_crc != lk_crc) st = LK_CRC;
        else {
            int rc = store_commit(lk_len, lk_crc, 1);
            if (rc < 0) st = LK_FLASH;
            else if (!rc) st = LK_REFUSED;
            else if (!m2k_store_unpack((int)lk_len)) st = LK_FLASH;
        }
        if (st == LK_OK) {
            save_due = 0;
            lk_done = 1;
            lk_ms = fm1_ms;
        } else if (st != LK_FLASH) store_save();
        lk_status(cmd, st);
        break;
    }
    default: lk_status(cmd, LK_BAD); break;
    }
}
