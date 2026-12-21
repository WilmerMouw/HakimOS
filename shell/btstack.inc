/* btstack.inc - a small Bluetooth host stack in userspace (BR/EDR only), included by btaudiod.c when built with -DUSERBT.
 *
 * For tablets whose kernel has no HCI driver for the Bluetooth chip (Galaxy Tab S2: Qualcomm ROME on /dev/ttyHS0, no hci_uart,
 * no vhci). It speaks H4 to the chip, downloads the chip firmware, and implements just enough of HCI, pairing and L2CAP for A2DP.
 * L2CAP channels are handed out as socketpair fds, so the AVDTP/SBC code in btaudiod.c works unchanged.
 */
#include <termios.h>

#ifndef BTBAUD
#define BTBAUD B921600
#define BTBAUD_CODE 10
#endif
#define FWDIR "/mnt/tabdata/bt/fw/"
#define UARTDEV "/dev/ttyHS0"
static int uart = -1;
static int bt_dbg;
static pthread_mutex_t hmu = PTHREAD_MUTEX_INITIALIZER, wmu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t hcv = PTHREAD_COND_INITIALIZER;
static uint8_t local_addr[6];

static void hexdump(const char *t, const uint8_t *p, int n) {
    if (!bt_dbg) return; fprintf(stderr, "%s", t); for (int i = 0; i < n && i < 48; i++) fprintf(stderr, " %02x", p[i]); fprintf(stderr, "%s\n", n > 48 ? " ..." : "");
}
static void abs_deadline(struct timespec *ts, int ms) {
    clock_gettime(CLOCK_REALTIME, ts); ts->tv_sec += ms / 1000; ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) { ts->tv_sec++; ts->tv_nsec -= 1000000000L; }
}

/* ---------- H4 transport and commands ---------- */
static volatile int chip_asleep, wake_ack;      /* in-band sleep (IBS): 0xFE = chip goes to sleep, 0xFD = chip wants us awake, 0xFC = acknowledge */
static void raw_write(const void *b, int n) { int off = 0; while (off < n) { int w = write(uart, (const char *)b + off, n - off); if (w <= 0) { if (errno == EINTR || errno == EAGAIN) { usleep(1000); continue; } break; } off += w; } }
static void h4_write(uint8_t type, const void *p, int n) {
    uint8_t b[1100]; if (n > 1090) return; b[0] = type; memcpy(b + 1, p, n);
    pthread_mutex_lock(&wmu);
    if (chip_asleep) {
        for (int i = 0; i < 20 && chip_asleep; i++) { uint8_t w = 0xFD; wake_ack = 0; raw_write(&w, 1); for (int k = 0; k < 25 && !wake_ack && chip_asleep; k++) usleep(10000); if (wake_ack) break; }
        chip_asleep = 0;
    }
    raw_write(b, n + 1);
    pthread_mutex_unlock(&wmu);
}
struct qc { uint16_t op; uint8_t n; uint8_t p[255]; };
static struct qc cq[64]; static unsigned cqh, cqt; static int ncmd = 1;
static void cmd_flush(void) {            /* hmu held */
    while (ncmd > 0 && cqh != cqt) {
        struct qc *c = &cq[cqh % 64]; cqh++; ncmd--;
        uint8_t b[260]; b[0] = c->op; b[1] = c->op >> 8; b[2] = c->n; memcpy(b + 3, c->p, c->n);
        hexdump("tx cmd", b, 3 + c->n); h4_write(1, b, 3 + c->n);
    }
}
static void hci_cmd(uint16_t op, const void *p, int n) {
    pthread_mutex_lock(&hmu);
    if (cqt - cqh >= 64) cqh++;
    struct qc *c = &cq[cqt % 64]; cqt++; c->op = op; c->n = n; if (n) memcpy(c->p, p, n);
    cmd_flush(); pthread_mutex_unlock(&hmu);
}
static pthread_mutex_t smu = PTHREAD_MUTEX_INITIALIZER;
static uint16_t w_op; static int w_on, w_vendor, w_done, w_len; static uint8_t w_buf[300];
/* send a command and wait for its Command Complete (or, with vendor, a vendor event); returns the return-parameter length or -1 */
static int hci_sync(uint16_t op, const void *p, int n, uint8_t *rsp, int rmax, int vendor, int ms) {
    pthread_mutex_lock(&smu);
    pthread_mutex_lock(&hmu); w_op = op; w_on = 1; w_vendor = vendor; w_done = 0; w_len = -1; pthread_mutex_unlock(&hmu);
    hci_cmd(op, p, n);
    struct timespec ts; abs_deadline(&ts, ms);
    pthread_mutex_lock(&hmu);
    while (!w_done) if (pthread_cond_timedwait(&hcv, &hmu, &ts)) break;
    int r = w_done ? w_len : -1; if (r > rmax) r = rmax; if (r > 0 && rsp) memcpy(rsp, w_buf, r);
    if (!w_done || (vendor && ncmd == 0)) { ncmd = 1; cmd_flush(); }
    w_on = 0; pthread_mutex_unlock(&hmu); pthread_mutex_unlock(&smu); return r;
}

/* ---------- ACL, L2CAP ---------- */
struct acl { int used; uint16_t h; uint8_t a[6]; int enc, auth_fail, failed; uint8_t rb[1400]; int rl, rexp; };
static struct acl acls[8];
struct ch { int used; uint16_t h, lcid, rcid, psm; int st; /* 1 conn req sent, 2 configuring, 3 open */ int fd, ufd, cfg_in, cfg_out, claimed, incoming, omtu; };
static struct ch chs[16];
static int acl_max = 0, acl_credits = 0;
static uint8_t sig_id = 1; static uint16_t next_cid = 0x40;

static struct acl *acl_by_h(uint16_t h) { for (int i = 0; i < 8; i++) if (acls[i].used && acls[i].h == h) return &acls[i]; return NULL; }
static struct acl *acl_by_a(const uint8_t *a) { for (int i = 0; i < 8; i++) if (acls[i].used && !memcmp(acls[i].a, a, 6)) return &acls[i]; return NULL; }
static struct ch *ch_by_l(uint16_t h, uint16_t lcid) { for (int i = 0; i < 16; i++) if (chs[i].used && chs[i].h == h && chs[i].lcid == lcid) return &chs[i]; return NULL; }

static void acl_send_raw(uint16_t h, const uint8_t *d, int n) {      /* d = complete L2CAP frame; fragments to the controller's buffer size, respects its credits */
    int off = 0, first = 1;
    while (off < n) {
        int seg = n - off; if (seg > acl_max) seg = acl_max;
        struct timespec ts; abs_deadline(&ts, 2000);
        pthread_mutex_lock(&hmu);
        while (acl_credits <= 0) if (pthread_cond_timedwait(&hcv, &hmu, &ts)) { acl_credits = 1; break; }
        acl_credits--; pthread_mutex_unlock(&hmu);
        uint8_t b[1100]; uint16_t hf = h | (first ? 0x0000 : 0x1000); b[0] = hf; b[1] = hf >> 8; b[2] = seg; b[3] = seg >> 8; memcpy(b + 4, d + off, seg);
        h4_write(2, b, 4 + seg); off += seg; first = 0;
    }
}
static void l2_send(uint16_t h, uint16_t cid, const void *p, int n) {
    uint8_t b[1100]; if (n > 1000) return; b[0] = n; b[1] = n >> 8; b[2] = cid; b[3] = cid >> 8; memcpy(b + 4, p, n); acl_send_raw(h, b, 4 + n);
}
static void sig_send(uint16_t h, uint8_t code, uint8_t id, const void *p, int n) {
    uint8_t b[300]; b[0] = code; b[1] = id; b[2] = n; b[3] = n >> 8; if (n) memcpy(b + 4, p, n); l2_send(h, 1, b, 4 + n);
}
static void ch_free(struct ch *c) {      /* hmu held */
    if (c->fd >= 0) close(c->fd); c->fd = -1;
    if (c->ufd >= 0 && !c->claimed) close(c->ufd); c->ufd = -1; c->used = 0;
}
static struct ch *ch_new(uint16_t h, uint16_t psm) {      /* hmu held */
    for (int i = 0; i < 16; i++) if (!chs[i].used) {
        struct ch *c = &chs[i]; memset(c, 0, sizeof *c); int sv[2];
        if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv)) return NULL;
        int sb = 4096; setsockopt(sv[1], SOL_SOCKET, SO_SNDBUF, &sb, sizeof sb); setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &sb, sizeof sb);
        c->used = 1; c->h = h; c->psm = psm; c->lcid = next_cid++; if (next_cid > 0xFFF0) next_cid = 0x40; c->fd = sv[0]; c->ufd = sv[1]; c->omtu = 672; return c;
    }
    return NULL;
}
static void cfg_req(struct ch *c) { uint8_t b[8] = { c->rcid, c->rcid >> 8, 0, 0, 1, 2, 0xA0, 0x02 }; sig_send(c->h, 0x04, sig_id++, b, 8); }   /* our MTU 672 */
static void l2cap_signal(uint16_t h, const uint8_t *p, int n) {
    while (n >= 4) {
        uint8_t code = p[0], id = p[1]; int l = p[2] | p[3] << 8; if (4 + l > n) return; const uint8_t *d = p + 4;
        switch (code) {
        case 0x02: if (l >= 4) {                                        /* connection request from the earbuds */
            uint16_t psm = d[0] | d[1] << 8, scid = d[2] | d[3] << 8; uint8_t r[8];
            struct ch *c = psm == 0x19 ? ch_new(h, psm) : NULL;
            if (!c) { r[0] = 0; r[1] = 0; r[2] = scid; r[3] = scid >> 8; r[4] = 2; r[5] = 0; r[6] = 0; r[7] = 0; sig_send(h, 0x03, id, r, 8); break; }
            c->rcid = scid; c->incoming = 1; c->st = 2;
            r[0] = c->lcid; r[1] = c->lcid >> 8; r[2] = scid; r[3] = scid >> 8; r[4] = 0; r[5] = 0; r[6] = 0; r[7] = 0; sig_send(h, 0x03, id, r, 8);
            cfg_req(c); } break;
        case 0x03: if (l >= 8) {                                        /* connection response to ours */
            uint16_t dcid = d[0] | d[1] << 8, scid = d[2] | d[3] << 8, res = d[4] | d[5] << 8; struct ch *c = ch_by_l(h, scid);
            if (c && c->st == 1) { if (res == 0) { c->rcid = dcid; c->st = 2; cfg_req(c); } else if (res != 1) { c->st = -1; } pthread_cond_broadcast(&hcv); } } break;
        case 0x04: if (l >= 4) {                                        /* config request: accept whatever they ask */
            uint16_t dcid = d[0] | d[1] << 8; struct ch *c = ch_by_l(h, dcid);
            if (c) { for (int i = 4; i + 1 < l;) { int ot = d[i] & 0x7f, ol = d[i + 1]; if (ot == 1 && ol == 2 && i + 3 < l) c->omtu = d[i + 2] | d[i + 3] << 8; i += 2 + ol; }
                uint8_t r[6] = { (uint8_t)c->rcid, (uint8_t)(c->rcid >> 8), 0, 0, 0, 0 }; sig_send(h, 0x05, id, r, 6);
                c->cfg_in = 1; if (c->cfg_out && c->st == 2) c->st = 3; pthread_cond_broadcast(&hcv); } } break;
        case 0x05: if (l >= 6) {                                        /* config response to ours */
            uint16_t scid = d[0] | d[1] << 8, res = d[4] | d[5] << 8; struct ch *c = ch_by_l(h, scid);
            if (c) { if (res == 0) { c->cfg_out = 1; if (c->cfg_in && c->st == 2) c->st = 3; } else c->st = -1; pthread_cond_broadcast(&hcv); } } break;
        case 0x06: if (l >= 4) {                                        /* disconnect request */
            uint16_t dcid = d[0] | d[1] << 8, scid = d[2] | d[3] << 8; struct ch *c = ch_by_l(h, dcid);
            uint8_t r[4] = { d[0], d[1], d[2], d[3] }; sig_send(h, 0x07, id, r, 4); (void)scid;
            if (c) { ch_free(c); pthread_cond_broadcast(&hcv); } } break;
        case 0x07: if (l >= 4) { uint16_t scid = d[2] | d[3] << 8; struct ch *c = ch_by_l(h, scid); if (c) ch_free(c); } break;
        case 0x08: sig_send(h, 0x09, id, d, l); break;                  /* echo */
        case 0x0A: if (l >= 2) {                                        /* information request */
            uint16_t t = d[0] | d[1] << 8; uint8_t r[12] = { d[0], d[1], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
            if (t == 2) sig_send(h, 0x0B, id, r, 8); else if (t == 3) { r[4] = 2; sig_send(h, 0x0B, id, r, 12); } else { r[2] = 1; sig_send(h, 0x0B, id, r, 4); } } break;
        default: break;
        }
        p += 4 + l; n -= 4 + l;
    }
}
static void l2cap_recv(uint16_t h, uint16_t cid, const uint8_t *p, int n) {
    if (cid == 1) { l2cap_signal(h, p, n); return; }
    struct ch *c = ch_by_l(h, cid);
    if (c && c->st == 3 && c->fd >= 0) { if (send(c->fd, p, n, MSG_DONTWAIT) < 0) {} }
}
static void acl_rx(uint16_t hf, const uint8_t *p, int n) {
    uint16_t h = hf & 0x0FFF, pb = (hf >> 12) & 3; struct acl *a = acl_by_h(h); if (!a) return;
    if (pb == 1) { if (!a->rexp) return; if (a->rl + n > (int)sizeof a->rb) { a->rexp = 0; return; } memcpy(a->rb + a->rl, p, n); a->rl += n; }
    else { if (n < 4) return; a->rl = 0; if (n > (int)sizeof a->rb) return; memcpy(a->rb, p, n); a->rl = n; a->rexp = 4 + (p[0] | p[1] << 8); }
    if (a->rexp && a->rl >= a->rexp) { int l = a->rexp - 4; uint16_t cid = a->rb[2] | a->rb[3] << 8; a->rexp = 0; l2cap_recv(h, cid, a->rb + 4, l); }
}

/* ---------- keys ---------- */
static struct { uint8_t a[6]; uint8_t kt; uint8_t k[16]; } keys[24]; static int nkeys;
static void keys_write(void) {
    FILE *f = fopen(KEYFILE, "wb"); if (!f) return;
    for (int i = 0; i < nkeys; i++) { uint8_t r[25]; memcpy(r, keys[i].a, 6); r[6] = 0; r[7] = keys[i].kt; memcpy(r + 8, keys[i].k, 16); r[24] = 0; fwrite(r, 1, 25, f); }
    fclose(f); sync();
}
static void key_store(const uint8_t *a, const uint8_t *k, uint8_t kt) {
    int i; for (i = 0; i < nkeys; i++) if (!memcmp(keys[i].a, a, 6)) break;
    if (i == nkeys) { if (nkeys >= 24) return; nkeys++; }
    memcpy(keys[i].a, a, 6); memcpy(keys[i].k, k, 16); keys[i].kt = kt; keys_write();
}
static void key_drop(const uint8_t *a) {
    for (int i = 0; i < nkeys; i++) if (!memcmp(keys[i].a, a, 6)) { keys[i] = keys[--nkeys]; keys_write(); return; }
}
static int key_find(const uint8_t *a) { for (int i = 0; i < nkeys; i++) if (!memcmp(keys[i].a, a, 6)) return i; return -1; }
static void keys_load(void) {
    FILE *f = fopen(KEYFILE, "rb"); if (!f) return; uint8_t r[25];
    while (nkeys < 24 && fread(r, 1, 25, f) == 25) { memcpy(keys[nkeys].a, r, 6); keys[nkeys].kt = r[7]; memcpy(keys[nkeys].k, r + 8, 16); dev_t_ *d = find_dev(r, 0, 1); if (d) d->paired = 1; nkeys++; }
    fclose(f);
}

/* ---------- HCI events ---------- */
static struct { uint8_t a[6]; uint8_t psrm; uint16_t clk; } seen_tab[32]; static int nseen;
static uint8_t name_q[16][6]; static int name_qn;
static int pair_addr_valid; static uint8_t pair_addr[6];
static void name_next(void) {          /* hmu held */
    if (!name_qn) return; uint8_t p[10]; memcpy(p, name_q[0], 6); p[6] = 1; p[7] = 0; p[8] = 0; p[9] = 0;
    memmove(name_q[0], name_q[1], 6 * 15); name_qn--;
    struct qc *c = &cq[cqt % 64]; cqt++; c->op = 0x0419; c->n = 10; memcpy(c->p, p, 10); cmd_flush();
}
static void hci_event(uint8_t ev, const uint8_t *p, int n) {
    switch (ev) {
    case 0x0E: if (n >= 3) { pthread_mutex_lock(&hmu); ncmd = p[0]; uint16_t op = p[1] | p[2] << 8;
            if (w_on && op == w_op && !w_done) { w_len = n - 3; if (w_len > 300) w_len = 300; memcpy(w_buf, p + 3, w_len); w_done = 1; }
            cmd_flush(); pthread_cond_broadcast(&hcv); pthread_mutex_unlock(&hmu); } break;
    case 0x0F: if (n >= 4) { pthread_mutex_lock(&hmu); ncmd = p[1]; uint16_t op = p[2] | p[3] << 8;
            if (w_on && op == w_op && !w_done && p[0] != 0) { w_len = -1; w_done = 1; }
            if (p[0] != 0 && bt_dbg) fprintf(stderr, "cmd %04x status %02x\n", op, p[0]);
            cmd_flush(); pthread_cond_broadcast(&hcv); pthread_mutex_unlock(&hmu); } break;
    case 0xFF: pthread_mutex_lock(&hmu); if (w_on && w_vendor && !w_done) { w_len = n > 300 ? 300 : n; memcpy(w_buf, p, w_len); w_done = 1; pthread_cond_broadcast(&hcv); } pthread_mutex_unlock(&hmu); break;
    case 0x13: pthread_mutex_lock(&hmu); for (int i = 0; i < p[0] && 1 + 4 * i + 3 < n; i++) acl_credits += p[1 + 4 * p[0] + 2 * i] | p[2 + 4 * p[0] + 2 * i] << 8; pthread_cond_broadcast(&hcv); pthread_mutex_unlock(&hmu); break;
    case 0x03: if (n >= 11) {                                           /* connection complete */
        pthread_mutex_lock(&hmu); uint16_t h = p[1] | p[2] << 8; struct acl *a = acl_by_a(p + 3);
        if (p[9] == 1) {
            if (p[0] == 0) { if (!a) for (int i = 0; i < 8; i++) if (!acls[i].used) { a = &acls[i]; break; }
                if (a) { memset(a, 0, sizeof *a); a->used = 1; a->h = h; memcpy(a->a, p + 3, 6); a->enc = p[10]; } }
            else if (a) { a->failed = p[0]; }
            else for (int i = 0; i < 8; i++) if (!acls[i].used) { a = &acls[i]; memset(a, 0, sizeof *a); a->used = 0; a->failed = p[0]; memcpy(a->a, p + 3, 6); break; }
        }
        pthread_cond_broadcast(&hcv); pthread_mutex_unlock(&hmu);
        if (p[0] == 0 && p[9] == 1) { pthread_mutex_lock(&mu); dev_t_ *d = find_dev(p + 3, 0, 1);
            if (d) { d->conn = 1; if (d->paired && !stream_alive) { memcpy(cur, d->a, 6); have_cur = 1; auto_due = now_ms() + 2500; } } pthread_mutex_unlock(&mu); } } break;
    case 0x04: if (n >= 10) { if (p[9] == 1 || p[9] == 0) { uint8_t r[7]; memcpy(r, p, 6); r[6] = 0; hci_cmd(0x0409, r, 7); } else { uint8_t r[7]; memcpy(r, p, 6); r[6] = 0x0F; hci_cmd(0x040A, r, 7); } } break;
    case 0x05: if (n >= 4) {                                            /* disconnection complete */
        uint16_t h = p[1] | p[2] << 8; pthread_mutex_lock(&hmu); struct acl *a = acl_by_h(h); uint8_t ad[6] = { 0 }; int had = 0;
        if (a) { memcpy(ad, a->a, 6); had = 1; a->used = 0; }
        for (int i = 0; i < 16; i++) if (chs[i].used && chs[i].h == h) ch_free(&chs[i]);
        pthread_cond_broadcast(&hcv); pthread_mutex_unlock(&hmu);
        if (had) { pthread_mutex_lock(&mu); dev_t_ *d = find_dev(ad, 0, 1); if (d) d->conn = 0;
            fprintf(stderr, "[%ld] disconnect reason=0x%02x\n", (long)time(0), p[3]);
            if (have_cur && !memcmp(cur, ad, 6)) { peer_gone = 1; auto_due = 0; } pthread_mutex_unlock(&mu); } } break;
    case 0x06: if (n >= 3) {                                            /* authentication complete */
        uint16_t h = p[1] | p[2] << 8; pthread_mutex_lock(&hmu); struct acl *a = acl_by_h(h);
        if (a && p[0] != 0) a->auth_fail = p[0];
        if (a && p[0] == 0 && !a->enc) { uint8_t r[3] = { (uint8_t)h, (uint8_t)(h >> 8), 1 }; struct qc *c = &cq[cqt % 64]; cqt++; c->op = 0x0413; c->n = 3; memcpy(c->p, r, 3); cmd_flush(); }
        pthread_cond_broadcast(&hcv); pthread_mutex_unlock(&hmu); } break;
    case 0x08: if (n >= 4) { uint16_t h = p[1] | p[2] << 8; pthread_mutex_lock(&hmu); struct acl *a = acl_by_h(h); if (a) { a->enc = p[0] == 0 && p[3]; if (p[0]) a->auth_fail = p[0]; } pthread_cond_broadcast(&hcv); pthread_mutex_unlock(&hmu); } break;
    case 0x16: if (n >= 6) { uint8_t r[23] = { 0 }; memcpy(r, p, 6); r[6] = 4; memcpy(r + 7, "0000", 4); hci_cmd(0x040D, r, 23); } break;
    case 0x17: if (n >= 6) { int i = key_find(p);
        if (i >= 0) { uint8_t r[22]; memcpy(r, p, 6); memcpy(r + 6, keys[i].k, 16); hci_cmd(0x040B, r, 22); } else hci_cmd(0x040C, p, 6); } break;
    case 0x18: if (n >= 23) { key_store(p, p + 6, p[22]); pthread_mutex_lock(&mu); dev_t_ *d = find_dev(p, 0, 1); if (d) d->paired = 1; pthread_mutex_unlock(&mu); } break;
    case 0x31: if (n >= 6) { uint8_t r[9]; memcpy(r, p, 6); r[6] = 1; r[7] = 0; r[8] = 0x04; hci_cmd(0x042B, r, 9); } break;     /* IO capability: display+yes/no, general bonding */
    case 0x33: if (n >= 6) { hci_cmd(0x042C, p, 6); } break;                                                                    /* user confirmation: just works */
    case 0x36: if (n >= 7) { if (pair_addr_valid && !memcmp(pair_addr, p + 1, 6)) { pair_wait_ok = p[0] == 0 ? 1 : -1; } } break;
    case 0x01: pthread_mutex_lock(&mu); discovering = 0; pthread_mutex_unlock(&mu);
        pthread_mutex_lock(&hmu); name_next(); pthread_mutex_unlock(&hmu); break;
    case 0x02: case 0x22: case 0x2F: if (n >= 1) {
        int sz = ev == 0x2F ? 254 : 14; int cnt = p[0];
        for (int i = 0; i < cnt && 1 + (i + 1) * sz <= n; i++) {
            const uint8_t *r = p + 1 + i * sz; pthread_mutex_lock(&mu); dev_t_ *d = find_dev(r, 0, 1);
            { int k; for (k = 0; k < nseen; k++) if (!memcmp(seen_tab[k].a, r, 6)) break; if (k == nseen && nseen < 32) nseen++;
              if (k < 32) { memcpy(seen_tab[k].a, r, 6); seen_tab[k].psrm = r[6]; seen_tab[k].clk = (ev == 0x02 ? r[12] | r[13] << 8 : r[11] | r[12] << 8); } }
            if (d) { d->seen = 1; int co = ev == 0x02 ? 9 : 8; uint32_t cod = r[co] | r[co + 1] << 8 | r[co + 2] << 16; if (((cod >> 8) & 0x1f) == 4) d->audio = 1;
                if (ev != 0x02) d->rssi = (int8_t)r[13]; if (ev == 0x2F) parse_eir(d, r + 14, 240);
                if (!d->name[0] && name_qn < 16) { int dup = 0; for (int k = 0; k < name_qn; k++) if (!memcmp(name_q[k], r, 6)) dup = 1; if (!dup) memcpy(name_q[name_qn++], r, 6); } }
            pthread_mutex_unlock(&mu); } } break;
    case 0x07: if (n >= 7) { pthread_mutex_lock(&mu); dev_t_ *d = find_dev(p + 1, 0, 1);
            if (d && p[0] == 0) { snprintf(d->name, sizeof d->name, "%.47s", (const char *)p + 7); if (d->paired) names_dirty = 1; } pthread_mutex_unlock(&mu);
        pthread_mutex_lock(&hmu); name_next(); pthread_mutex_unlock(&hmu); } break;
    default: break;
    }
}
static int rd_full(int fd, uint8_t *b, int n) { int g = 0; while (g < n) { int r = read(fd, b + g, n - g); if (r < 0 && (errno == EINTR || errno == EAGAIN)) continue; if (r <= 0) return -1; g += r; } return 0; }
static void *rx_main(void *arg) {
    (void)arg; uint8_t t, h[4], b[1100];
    for (;;) {
        if (rd_full(uart, &t, 1)) break;
        if (t == 4) { if (rd_full(uart, h, 2) || rd_full(uart, b, h[1])) break; hexdump("rx evt", (uint8_t[]){ h[0], h[1] }, 2); hexdump("   par", b, h[1]); hci_event(h[0], b, h[1]); }
        else if (t == 2) { if (rd_full(uart, h, 4)) break; int l = h[2] | h[3] << 8; if (l > 1090 || rd_full(uart, b, l)) break; acl_rx(h[0] | h[1] << 8, b, l); }
        else if (t == 3) { if (rd_full(uart, h, 3) || rd_full(uart, b, h[2])) break; }
        else if (t == 0xFE) { if (bt_dbg) fprintf(stderr, "ibs sleep\n"); chip_asleep = 1; }
        else if (t == 0xFD) { if (bt_dbg) fprintf(stderr, "ibs wake request\n"); uint8_t ack = 0xFC; chip_asleep = 0; pthread_mutex_lock(&wmu); raw_write(&ack, 1); pthread_mutex_unlock(&wmu); }
        else if (t == 0xFC) { wake_ack = 1; chip_asleep = 0; }
        else if (bt_dbg) fprintf(stderr, "rx junk %02x\n", t);
    }
    fprintf(stderr, "uart reader stopped\n"); return NULL;
}
static void *tx_main(void *arg) {         /* data from the AVDTP code to the earbuds */
    (void)arg;
    for (;;) {
        struct pollfd pf[16]; int idx[16], np = 0;
        pthread_mutex_lock(&hmu);
        for (int i = 0; i < 16; i++) if (chs[i].used && chs[i].st == 3 && chs[i].fd >= 0) { pf[np].fd = chs[i].fd; pf[np].events = POLLIN; pf[np].revents = 0; idx[np++] = i; }
        pthread_mutex_unlock(&hmu);
        if (poll(pf, np, 30) <= 0) { if (!np) usleep(30000); continue; }
        for (int k = 0; k < np; k++) if (pf[k].revents) {
            struct ch *c = &chs[idx[k]]; uint8_t b[1100]; int n = recv(pf[k].fd, b, sizeof b, MSG_DONTWAIT);
            pthread_mutex_lock(&hmu); int ok = c->used && c->fd == pf[k].fd; uint16_t h = c->h, rc = c->rcid, lc = c->lcid;
            if (ok && n > 0) { pthread_mutex_unlock(&hmu); if (n > c->omtu) n = c->omtu; l2_send(h, rc, b, n); }
            else if (ok && n == 0) { uint8_t r[4] = { (uint8_t)rc, (uint8_t)(rc >> 8), (uint8_t)lc, (uint8_t)(lc >> 8) }; ch_free(c); pthread_mutex_unlock(&hmu); sig_send(h, 0x06, sig_id++, r, 4); }
            else pthread_mutex_unlock(&hmu);
        }
    }
}

/* ---------- connect / channels for the AVDTP code ---------- */
static uint16_t acl_connect(const uint8_t *a, int ms) {
    struct timespec ts; abs_deadline(&ts, ms); pthread_mutex_lock(&hmu);
    struct acl *x = acl_by_a(a);
    if (!x) { uint8_t r[13]; memcpy(r, a, 6); r[6] = 0x18; r[7] = 0xCC; r[8] = 2; r[9] = 0; r[10] = 0; r[11] = 0; r[12] = 1;
        for (int k = 0; k < nseen; k++) if (!memcmp(seen_tab[k].a, a, 6)) { r[8] = seen_tab[k].psrm; r[10] = seen_tab[k].clk; r[11] = seen_tab[k].clk >> 8 | 0x80; }
        for (int i = 0; i < 8; i++) if (!acls[i].used && !memcmp(acls[i].a, a, 6)) acls[i].failed = 0;
        pthread_mutex_unlock(&hmu); hci_cmd(0x0405, r, 13); pthread_mutex_lock(&hmu);
        while (!(x = acl_by_a(a))) { int f = 0; for (int i = 0; i < 8; i++) if (!acls[i].used && !memcmp(acls[i].a, a, 6) && acls[i].failed) f = 1;
            if (f || pthread_cond_timedwait(&hcv, &hmu, &ts)) { pthread_mutex_unlock(&hmu); return 0; } } }
    uint16_t h = x->h;
    if (!x->enc) {
        x->auth_fail = 0; uint8_t r[2] = { (uint8_t)h, (uint8_t)(h >> 8) }; pthread_mutex_unlock(&hmu); hci_cmd(0x0411, r, 2); pthread_mutex_lock(&hmu);
        while ((x = acl_by_h(h)) && !x->enc && !x->auth_fail) if (pthread_cond_timedwait(&hcv, &hmu, &ts)) break;
        if (!x || !x->enc) { pthread_mutex_unlock(&hmu); return 0; }
    }
    pthread_mutex_unlock(&hmu); return h;
}
/* a channel to psm on the earbuds; returns a SOCK_SEQPACKET fd carrying the SDUs, or -1 */
static int l2_connect(const uint8_t *addr, uint16_t psm) {
    struct timespec ts; abs_deadline(&ts, 15000);
    pthread_mutex_lock(&hmu); struct acl *x = acl_by_a(addr);                  /* the earbuds already opened this channel themselves? */
    if (x) for (int i = 0; i < 16; i++) if (chs[i].used && chs[i].h == x->h && chs[i].psm == psm && chs[i].incoming && !chs[i].claimed) {
        struct ch *c = &chs[i]; while (c->used && c->st == 2) if (pthread_cond_timedwait(&hcv, &hmu, &ts)) break;
        if (c->used && c->st == 3) { c->claimed = 1; int u = c->ufd; pthread_mutex_unlock(&hmu); return u; } }
    pthread_mutex_unlock(&hmu);
    uint16_t h = acl_connect(addr, 20000); if (!h) { errno = EHOSTUNREACH; return -1; }
    pthread_mutex_lock(&hmu); struct ch *c = ch_new(h, psm); if (!c) { pthread_mutex_unlock(&hmu); return -1; }
    c->st = 1; uint8_t r[4] = { (uint8_t)psm, (uint8_t)(psm >> 8), (uint8_t)c->lcid, (uint8_t)(c->lcid >> 8) };
    pthread_mutex_unlock(&hmu); sig_send(h, 0x02, sig_id++, r, 4); pthread_mutex_lock(&hmu);
    while (c->used && c->st != 3 && c->st != -1) if (pthread_cond_timedwait(&hcv, &hmu, &ts)) break;
    int u = -1; if (c->used && c->st == 3) { c->claimed = 1; u = c->ufd; } else ch_free(c);
    pthread_mutex_unlock(&hmu); return u;
}

/* ---------- chip bring-up (Qualcomm ROME) ---------- */
static int read_file(const char *path, uint8_t **out) {
    FILE *f = fopen(path, "rb"); if (!f) return -1; fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    *out = malloc(n); if (fread(*out, 1, n, f) != (size_t)n) { fclose(f); return -1; } fclose(f); return n;
}
static int rome_download(const char *path, int is_nvm) {
    uint8_t *d; int n = read_file(path, &d); if (n < 0) { fprintf(stderr, "firmware %s missing\n", path); return -1; }
    if (is_nvm && n > 24 && d[4] == 2 && d[5] == 0 && d[6] == 6 && d[7] == 0) memcpy(d + 16, local_addr, 6);   /* tag 2 = device address */
    for (int off = 0; off < n;) {
        int seg = n - off > 243 ? 243 : n - off; uint8_t c[250], r[300]; c[0] = 0x1E; c[1] = seg; memcpy(c + 2, d + off, seg);
        if (hci_sync(0xFC00, c, seg + 2, r, sizeof r, 1, 3000) < 0) { fprintf(stderr, "firmware segment at %d failed\n", off); free(d); return -1; }
        off += seg;
    }
    free(d); return 0;
}
static void uart_speed(speed_t s) {
    struct termios t; tcgetattr(uart, &t); cfsetispeed(&t, s); cfsetospeed(&t, s); tcsetattr(uart, TCSANOW, &t);
}
static int bt_up(void) {
    char rf[96];
    for (int i = 0; i < 8; i++) {        /* power the chip through rfkill */
        snprintf(rf, sizeof rf, "/sys/class/rfkill/rfkill%d/type", i); FILE *f = fopen(rf, "r"); if (!f) continue; char ty[32] = ""; if (fgets(ty, sizeof ty, f)) {} fclose(f);
        if (!strncmp(ty, "bluetooth", 9)) { snprintf(rf, sizeof rf, "/sys/class/rfkill/rfkill%d/state", i); f = fopen(rf, "w"); if (f) { fputs("0", f); fclose(f); usleep(300000); f = fopen(rf, "w"); if (f) { fputs("1", f); fclose(f); } } }
    }
    usleep(500000);
    uart = open(UARTDEV, O_RDWR | O_NOCTTY); if (uart < 0) { perror(UARTDEV); return -1; }
    struct termios t; tcgetattr(uart, &t); cfmakeraw(&t); t.c_cflag |= CRTSCTS | CLOCAL | CREAD; t.c_cflag &= ~CSTOPB; cfsetispeed(&t, B115200); cfsetospeed(&t, B115200); tcsetattr(uart, TCSANOW, &t);
    tcflush(uart, TCIOFLUSH);
    pthread_t th; pthread_create(&th, NULL, rx_main, NULL);
    uint8_t r[300]; int n;
    if (hci_sync(0x0C03, NULL, 0, r, sizeof r, 0, 3000) < 0) { fprintf(stderr, "chip does not answer reset\n"); return -1; }
    n = hci_sync(0xFC00, "\x19", 1, r, sizeof r, 1, 3000);
    hexdump("rome version:", r, n);
    int rom = 0;
    if (n >= 10 && r[0] == 0x00) rom = r[8] | r[9] << 8;       /* edl header (2) + product id (4) + patch version (2) + rom version (2) */
    fprintf(stderr, "rome rom version 0x%04x\n", rom);
    /* faster uart: SBC at 44.1 kHz needs far more than 115200 baud */
    { uint8_t b = BTBAUD_CODE; hci_cmd(0xFC48, &b, 1); tcdrain(uart); usleep(3000); uart_speed(BTBAUD);   /* the chip switches at once; its answer comes at the new speed */
      usleep(200000); pthread_mutex_lock(&hmu); ncmd = 1; pthread_mutex_unlock(&hmu); }
    /* address: the chip has none by default; make one once and keep it */
    FILE *f = fopen("/mnt/tabdata/bt/addr.bin", "rb"); if (!f || fread(local_addr, 1, 6, f) != 6) {
        if (f) fclose(f); f = NULL; int rf2 = open("/dev/urandom", O_RDONLY); if (rf2 >= 0) { if (read(rf2, local_addr, 6) < 6) {} close(rf2); }
        local_addr[5] = (local_addr[5] & 0x3F) | 0xC0; f = fopen("/mnt/tabdata/bt/addr.bin", "wb"); if (f) { fwrite(local_addr, 1, 6, f); } }
    if (f) fclose(f);
    char rp[96], np[96];
    snprintf(rp, sizeof rp, FWDIR "rampatch_tlv_%d.%d.tlv", rom >> 8, rom & 0xff); snprintf(np, sizeof np, FWDIR "nvm_tlv_%d.%d.bin", rom >> 8, rom & 0xff);
    if (access(rp, R_OK)) { snprintf(rp, sizeof rp, FWDIR "rampatch_tlv.img"); snprintf(np, sizeof np, FWDIR "nvm_tlv.bin"); }
    fprintf(stderr, "firmware %s\n", rp);
    if (rome_download(rp, 0)) return -1;
    usleep(20000);
    if (rome_download(np, 1)) return -1;
    usleep(2000000);                 /* the chip restarts with the new firmware */
    { static const speed_t sp[] = { BTBAUD, BTBAUD, B3000000, B3000000, B3000000, BTBAUD, B3000000, B115200 }; int ok = 0;
      for (unsigned k = 0; k < sizeof sp / sizeof *sp && !ok; k++) {
          fprintf(stderr, "probe speed %u\n", k); uart_speed(sp[k]); usleep(50000); tcflush(uart, TCIFLUSH); { uint8_t w = 0xFD; wake_ack = 0; pthread_mutex_lock(&wmu); raw_write(&w, 1); pthread_mutex_unlock(&wmu); usleep(150000); fprintf(stderr, "wake ack %d\n", wake_ack); } pthread_mutex_lock(&hmu); ncmd = 1; pthread_mutex_unlock(&hmu);
          if (hci_sync(0x0C03, NULL, 0, r, sizeof r, 0, 1500) >= 0) { fprintf(stderr, "chip answers at speed index %u\n", k); ok = 1; } }
      if (!ok) { fprintf(stderr, "chip silent after firmware\n"); return -1; } }
    n = hci_sync(0x1005, NULL, 0, r, sizeof r, 0, 2000);       /* read buffer size: status, acl len(2), sco len(1), acl num(2), sco num(2) */
    if (n >= 8 && r[0] == 0) { acl_max = r[1] | r[2] << 8; acl_credits = r[4] | r[5] << 8; } else { acl_max = 339; acl_credits = 4; }
    if (acl_max > 1000) acl_max = 1000;
    fprintf(stderr, "acl buffers: %d x %d\n", acl_credits, acl_max);
    n = hci_sync(0x1001, NULL, 0, r, sizeof r, 0, 2000); hexdump("local version:", r, n); n = hci_sync(0x1003, NULL, 0, r, sizeof r, 0, 2000); hexdump("features:", r, n);
    n = hci_sync(0x1009, NULL, 0, r, sizeof r, 0, 2000);
    if (n >= 7) { char as[20]; fmt_addr(r + 1, as); fprintf(stderr, "local address %s\n", as); }
    { uint8_t em[8] = { 0xff, 0xff, 0xfb, 0xff, 0x07, 0xf8, 0xbf, 0x3d }; hci_sync(0x0C01, em, 8, r, sizeof r, 0, 2000); }
    { uint8_t v = 1; hci_sync(0x0C56, &v, 1, r, sizeof r, 0, 2000); }                        /* simple pairing on */
    { uint8_t v = 2; hci_sync(0x0C45, &v, 1, r, sizeof r, 0, 2000); }                        /* inquiry results with rssi + eir */
    { uint8_t nm[248] = { 0 }; strcpy((char *)nm, "HakimOS"); hci_sync(0x0C13, nm, 248, r, sizeof r, 0, 2000); }
    { uint8_t cod[3] = { 0x0C, 0x01, 0x1A }; hci_sync(0x0C24, cod, 3, r, sizeof r, 0, 2000); }
    { uint8_t v = 3; hci_sync(0x0C1A, &v, 1, r, sizeof r, 0, 2000); }                        /* inquiry + page scan: earbuds can reconnect */
    { uint8_t v[2] = { 0x00, 0x60 }; hci_sync(0x0C18, v, 2, r, sizeof r, 0, 2000); }          /* page timeout 15 s */
    { uint8_t v[2] = { 0, 0 }; hci_sync(0x080F, v, 2, r, sizeof r, 0, 2000); }
    return 0;
}
static int bt_init(void) {
    bt_dbg = getenv("BTDEBUG") != NULL;
    keys_load(); load_names();
    if (bt_up()) return -1;
    pthread_t th; pthread_create(&th, NULL, tx_main, NULL);
    return 0;
}
static void bt_scan(void) { uint8_t p[5] = { 0x33, 0x8B, 0x9E, 8, 0 }; hci_cmd(0x0402, NULL, 0); usleep(100000); discovering = 1; hci_cmd(0x0401, p, 5); }
static void bt_stopscan(void) { hci_cmd(0x0402, NULL, 0); }
static int bt_pair(const uint8_t *a) {
    memcpy(pair_addr, a, 6); pair_addr_valid = 1; pair_wait_ok = 0; bt_stopscan(); usleep(300000);
    { uint8_t v = 0, r[8]; hci_sync(0x0C1A, &v, 1, r, sizeof r, 0, 2000); }
    struct acl *x; pthread_mutex_lock(&hmu); x = acl_by_a(a); int up = x != NULL; pthread_mutex_unlock(&hmu);
    if (up) { /* already connected: just authenticate */ }
    key_drop(a);
    uint16_t h = acl_connect(a, 30000);
    for (int i = 0; i < 100 && !pair_wait_ok && !h; i++) usleep(100000);
    for (int i = 0; i < 50 && !pair_wait_ok && h; i++) usleep(100000);
    { uint8_t v = 3, r[8]; hci_sync(0x0C1A, &v, 1, r, sizeof r, 0, 2000); }
    pair_addr_valid = 0; return h != 0 || pair_wait_ok == 1;
}
static void bt_unpair(const uint8_t *a) { key_drop(a); pthread_mutex_lock(&mu); dev_t_ *d = find_dev(a, 0, 0); if (d) { d->paired = 0; names_dirty = 1; } pthread_mutex_unlock(&mu); }
