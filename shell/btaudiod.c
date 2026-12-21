/* btaudiod - Bluetooth audio for the tablet: scan, pair and stream PC sound to earbuds (A2DP source, SBC).
 *
 * There is no BlueZ on the tablet, so this talks to the kernel directly:
 *   - the management socket (scan, pairing, link keys),
 *   - L2CAP sockets for AVDTP (signalling) and the media channel.
 * Control: line commands on 127.0.0.1:8792 (see handle_cmd), or `btaudiod <command...>` from a shell.
 * Audio in: 44.1 kHz 16 bit stereo PCM from 127.0.0.1:8791 (the PC agent, through adb reverse), or a test tone.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <math.h>
#include <time.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include "sbc/sbc.h"

#define AF_BT 31
#define PORT_CTL 8792
#define PORT_PCM 8791
static int LAT_MAX = 1 << 30;       /* the small send buffer already bounds the queue; dropping here only misfires (the queue counts overhead too) */
#define KEYFILE "/mnt/tabdata/bt/keys.bin"

/* ---------- state ---------- */
typedef struct { uint8_t a[6]; uint8_t type; int rssi; char name[48]; int audio; int paired; int seen; int conn; } dev_t_;
static dev_t_ devs[48]; static int ndev;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static int mg = -1;                       /* management socket */
static volatile int discovering;
static char status_txt[96] = "idle";
static volatile int stream_run, stream_on;
static volatile int use_tone;
static uint8_t cur[6]; static int have_cur;
static pthread_t stream_th;
static volatile int peer_gone;            /* the earbuds we stream to dropped the link (case closed, out of range) */
static long auto_due;                     /* monotonic ms at which to start streaming to a device that just connected */
static int names_dirty;
static int stream_th_valid;
static volatile int stream_alive;
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }
static int pair_wait_ok;                 /* result of the last pairing: 0 pending, 1 ok, -1 failed */

struct sa_hci { uint16_t fam, dev, chan; };
struct sa_l2 { uint16_t fam; uint16_t psm; uint8_t bd[6]; uint16_t cid; uint8_t bdt; } __attribute__((packed));

static void fmt_addr(const uint8_t *a, char *o) { sprintf(o, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]); }
static int parse_addr(const char *s, uint8_t *a) {
    unsigned v[6]; if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[5], &v[4], &v[3], &v[2], &v[1], &v[0]) != 6) return -1;
    for (int i = 0; i < 6; i++) a[i] = v[i]; return 0;
}
static void set_status(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); pthread_mutex_lock(&mu); vsnprintf(status_txt, sizeof status_txt, fmt, ap); pthread_mutex_unlock(&mu); va_end(ap); fprintf(stderr, "[%ld] status: %s\n", (long)time(0), status_txt);
}

/* ---------- management interface ---------- */
#ifndef USERBT
static void mcmd(uint16_t op, uint16_t idx, const void *p, uint16_t n) {
    uint8_t b[600]; memcpy(b, &op, 2); memcpy(b + 2, &idx, 2); memcpy(b + 4, &n, 2); if (n) memcpy(b + 6, p, n);
    if (write(mg, b, 6 + n) < 0) perror("mgmt write");
}
#endif
static dev_t_ *find_dev(const uint8_t *a, int type, int create) {
    for (int i = 0; i < ndev; i++) if (!memcmp(devs[i].a, a, 6) && (devs[i].type == type)) return &devs[i];
    if (!create || ndev >= 48) return NULL;
    dev_t_ *d = &devs[ndev++]; memset(d, 0, sizeof *d); memcpy(d->a, a, 6); d->type = type; return d;
}
#ifndef USERBT
static void save_key(const uint8_t *k) {   /* k: addr(6) type(1) key_type(1) value(16) pin_len(1) */
    mount(NULL, "/mnt/tabdata", NULL, MS_REMOUNT, NULL);
    FILE *f = fopen(KEYFILE, "ab"); if (f) { fwrite(k, 1, 25, f); fclose(f); }
    sync();
    mount("/dev/block/mmcblk0p26", "/mnt/tabdata", "ext4", MS_REMOUNT | MS_RDONLY, NULL);
}
#endif
#define NAMEFILE "/mnt/tabdata/bt/names.txt"
static void save_names(void) {
    char buf[48 * 80]; int n = 0;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < ndev && n < (int)sizeof buf - 90; i++) if (devs[i].paired && devs[i].name[0] && devs[i].type == 0) {
        char as[20]; fmt_addr(devs[i].a, as); n += sprintf(buf + n, "%s %s\n", as, devs[i].name); }
    names_dirty = 0; pthread_mutex_unlock(&mu);
#ifndef USERBT
    mount(NULL, "/mnt/tabdata", NULL, MS_REMOUNT, NULL);
#endif
    FILE *f = fopen(NAMEFILE, "wb"); if (f) { fwrite(buf, 1, n, f); fclose(f); }
    sync();
#ifndef USERBT
    mount("/dev/block/mmcblk0p26", "/mnt/tabdata", "ext4", MS_REMOUNT | MS_RDONLY, NULL);
#endif
}
static void load_names(void) {
    FILE *f = fopen(NAMEFILE, "rb"); if (!f) return; char l[120];
    while (fgets(l, sizeof l, f)) { char as[24]; uint8_t a[6]; if (sscanf(l, "%23s", as) != 1 || parse_addr(as, a)) continue;
        dev_t_ *d = find_dev(a, 0, 1); char *nm = l + strlen(as) + 1; nm[strcspn(nm, "\r\n")] = 0; if (d) { d->paired = 1; snprintf(d->name, sizeof d->name, "%s", nm); } }
    fclose(f);
}
#ifndef USERBT
static void load_keys(void) {
    FILE *f = fopen(KEYFILE, "rb"); if (!f) return;
    uint8_t body[3 + 25 * 20]; uint16_t cnt = 0; uint8_t k[25];
    while (cnt < 20 && fread(k, 1, 25, f) == 25) { memcpy(body + 3 + 25 * cnt, k, 25); cnt++;
        dev_t_ *d = find_dev(k, k[6], 1); if (d) d->paired = 1; }
    fclose(f); if (!cnt) return;
    body[0] = 0; memcpy(body + 1, &cnt, 2); mcmd(0x0012, 0, body, 3 + 25 * cnt);
}
#endif
static void parse_eir(dev_t_ *d, const uint8_t *e, int len) {
    for (int i = 0; i + 1 < len && e[i];) {
        int l = e[i], t = e[i + 1];
        if (i + l >= len + 0 && i + 1 + l > len) break;
        if ((t == 8 || t == 9) && l > 1) { int n = l - 1 > 47 ? 47 : l - 1; if (t == 9 || !d->name[0]) { memcpy(d->name, e + i + 2, n); d->name[n] = 0; } }
        if (t == 3 || t == 2) for (int k = 0; k + 1 < l - 1; k += 2) { uint16_t u = e[i + 2 + k] | e[i + 3 + k] << 8; if (u == 0x110B || u == 0x110A || u == 0x1108 || u == 0x111E) d->audio = 1; }
        if (t == 0x0D && l >= 4) { int major = (e[i + 3] & 0x1f); if (major == 4) d->audio = 1; }
        i += l + 1;
    }
}
#ifndef USERBT
static void on_event(const uint8_t *b, int n) {
    uint16_t ev = b[0] | b[1] << 8, len = b[4] | b[5] << 8; const uint8_t *p = b + 6; (void)n;
    pthread_mutex_lock(&mu);
    if (ev == 0x0012 && len >= 14) {                         /* device found */
        dev_t_ *d = find_dev(p, p[6], 1);
        if (d) { d->rssi = (int8_t)p[7]; d->seen = 1; int el = p[12] | p[13] << 8; if (14 + el <= len) { char old[48]; strcpy(old, d->name); parse_eir(d, p + 14, el); if (d->paired && strcmp(old, d->name)) names_dirty = 1; } }
    } else if (ev == 0x000B && len >= 7) {                   /* a device connected: iPhone-style, start playing to paired earbuds at once */
        dev_t_ *d = find_dev(p, p[6], 1);
        if (d) { fprintf(stderr, "[%ld] connected\n", (long)time(0)); d->conn = 1; if (d->paired && d->type == 0 && !stream_alive) { memcpy(cur, d->a, 6); have_cur = 1; auto_due = now_ms() + 1500; } }
    } else if (ev == 0x000C && len >= 7) {                   /* disconnected: earbuds back in the case or out of range */
        dev_t_ *d = find_dev(p, p[6], 1); if (d) d->conn = 0; { time_t tt = time(0); fprintf(stderr, "[%ld] disconnect reason=%d (2=remote user, 3=remote low resources, 8=timeout, 22=local host)\n", (long)tt, len >= 8 ? p[7] : -1); }
        if (have_cur && !memcmp(cur, p, 6)) { peer_gone = 1; auto_due = 0; }
    } else if (ev == 0x0013 && len >= 2) { discovering = p[1]; }
    else if (ev == 0x000F && len >= 11) {                    /* user confirm: earbuds use "just works" */
        uint8_t r[7]; memcpy(r, p, 7); mcmd(0x001C, 0, r, 7);
    } else if (ev == 0x000E && len >= 8) {                   /* legacy PIN */
        uint8_t r[24] = {0}; memcpy(r, p, 7); r[7] = 4; memcpy(r + 8, "0000", 4); mcmd(0x0016, 0, r, 24);
    } else if (ev == 0x0009 && len >= 25) {                  /* new link key */
        uint8_t k[25]; memcpy(k, p + 1, 25 > len - 1 ? len - 1 : 25);
        pthread_mutex_unlock(&mu); save_key(k); pthread_mutex_lock(&mu);
        dev_t_ *d = find_dev(p + 1, p[7], 1); if (d) d->paired = 1;
    } else if (ev == 0x0001 && len >= 3) {                   /* command complete */
        uint16_t op = p[0] | p[1] << 8;
        if (op == 0x0019) pair_wait_ok = p[2] == 0 ? 1 : -1;
    }
    pthread_mutex_unlock(&mu);
}
static void mgmt_pump(int ms) {
    struct pollfd pf = { mg, POLLIN, 0 };
    while (poll(&pf, 1, ms) > 0) { uint8_t b[1100]; int n = read(mg, b, sizeof b); if (n >= 6) on_event(b, n); ms = 0; }
}

#endif
#ifdef USERBT
#include "btstack.inc"
#else
/* ---------- AVDTP / A2DP ---------- */
static int l2_connect(const uint8_t *addr, uint16_t psm) {
    int s = socket(AF_BT, SOCK_SEQPACKET, 0); if (s < 0) return -1;
    struct { uint8_t level, key; } sec = { 2, 0 }; setsockopt(s, 274, 4, &sec, sizeof sec);
    struct sa_l2 a; memset(&a, 0, sizeof a); a.fam = AF_BT; a.psm = psm; memcpy(a.bd, addr, 6); a.bdt = 0;
    struct timeval tv = { 15, 0 }; setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv); setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (connect(s, (void *)&a, sizeof a) < 0) { close(s); return -1; }
    return s;
}
#endif
static int tlabel = 1;
/* send a command, wait for its answer; returns the length of the answer parameters or -1 (reject) */
static int avdtp(int s, uint8_t sig, const uint8_t *par, int pl, uint8_t *out, int outmax) {
    uint8_t m[64]; int t = (tlabel++ & 15);
    m[0] = t << 4; m[1] = sig; if (pl) memcpy(m + 2, par, pl);
    if (write(s, m, 2 + pl) < 0) return -1;
    for (int tries = 0; tries < 8; tries++) {
        uint8_t r[700]; int n = read(s, r, sizeof r); if (n < 2) return -1;
        int type = r[0] & 3;
        if (type == 0) {                                      /* the sink sends us something: accept it */
            uint8_t a[2] = { (uint8_t)((r[0] & 0xf0) | 2), r[1] };
            if (r[1] == 0x0D || r[1] == 0x01 || r[1] == 0x02) a[0] = (r[0] & 0xf0) | 3; /* we have nothing to say about these */
            if (r[1] == 0x0D) a[0] = (r[0] & 0xf0) | 2;
            write(s, a, 2); continue;
        }
        if ((r[0] >> 4) != t) continue;
        if (type == 2) { int l = n - 2; if (l > outmax) l = outmax; if (l > 0) memcpy(out, r + 2, l); return l; }
        return -1;
    }
    return -1;
}
static int sbc_cfg(sbc_t *s, int bitpool) {
    sbc_init(s, 0); s->frequency = SBC_FREQ_44100; s->blocks = SBC_BLK_16; s->subbands = SBC_SB_8;
    s->mode = SBC_MODE_STEREO; s->allocation = SBC_AM_LOUDNESS; s->bitpool = bitpool; s->endian = SBC_LE; return 0;
}
static ssize_t read_full(int fd, void *b, size_t n) { size_t g = 0; while (g < n) { ssize_t r = read(fd, (char *)b + g, n - g); if (r <= 0) return -1; g += r; } return g; }
static int pcm_open(void) {
    int s = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a = { AF_INET, htons(PORT_PCM), { htonl(0x7f000001) } };
    struct timeval tv = { 3, 0 }; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    int rb = 4096; setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rb, sizeof rb);
    if (connect(s, (void *)&a, sizeof a) < 0) { close(s); return -1; }
    return s;
}

static void *stream_main(void *arg) {
    (void)arg; stream_alive = 1; uint8_t a[6]; memcpy(a, cur, 6);
    char as[20]; fmt_addr(a, as);
    set_status("verbinden met %s", as);
    int sig = l2_connect(a, 0x19);
    if (sig < 0) { set_status("niet bereikbaar: zitten de oortjes in het bakje?"); goto done; }
    uint8_t buf[256]; int n = avdtp(sig, 0x01, NULL, 0, buf, sizeof buf);       /* DISCOVER */
    if (n < 2) { set_status("fout: oortjes melden geen audio-eindpunt"); close(sig); goto done; }
    int acp = -1;
    for (int i = 0; i + 1 < n; i += 2) { int seid = buf[i] >> 2, inuse = (buf[i] >> 1) & 1, media = buf[i + 1] >> 4, tsep = (buf[i + 1] >> 3) & 1; if (media == 0 && tsep == 1 && !inuse) { acp = seid; break; } }
    if (acp < 0) { set_status("fout: geen vrij audio-eindpunt"); close(sig); goto done; }
    uint8_t p1 = acp << 2; n = avdtp(sig, 0x02, &p1, 1, buf, sizeof buf);        /* GET_CAPABILITIES */
    int minbp = 2, maxbp = 53, i = 0, got = 0;
    while (n > 0 && i + 1 < n) { int cat = buf[i], l = buf[i + 1]; if (cat == 7 && l >= 6 && buf[i + 3] == 0) { minbp = buf[i + 6]; maxbp = buf[i + 7]; got = 1; } i += 2 + l; }
    if (!got) { set_status("fout: oortjes ondersteunen geen SBC"); close(sig); goto done; }
    int bp = 35; if (bp > maxbp) bp = maxbp; if (bp < minbp) bp = minbp;
    uint8_t cfg[16] = { (uint8_t)(acp << 2), 1 << 2, 0x01, 0x00, 0x07, 0x06, 0x00, 0x00, 0x20 | 0x02, 0x10 | 0x04 | 0x02, (uint8_t)bp, (uint8_t)bp };
    if (avdtp(sig, 0x03, cfg, 12, buf, sizeof buf) < 0) { set_status("fout: instellen geweigerd"); close(sig); goto done; }
    p1 = acp << 2;
    if (avdtp(sig, 0x06, &p1, 1, buf, sizeof buf) < 0) { set_status("fout: openen geweigerd"); close(sig); goto done; }
    int med = l2_connect(a, 0x19);
    if (med < 0) { set_status("fout: geen mediakanaal"); close(sig); goto done; }
    if (avdtp(sig, 0x07, &p1, 1, buf, sizeof buf) < 0) { set_status("fout: starten geweigerd"); close(med); close(sig); goto done; }
    { int sb = 4096; setsockopt(med, SOL_SOCKET, SO_SNDBUF, &sb, sizeof sb); }   /* keep the queue towards the earbuds short */
    int omtu = 672; { uint8_t o[16]; socklen_t ol = sizeof o; if (getsockopt(med, 6, 1, o, &ol) == 0) { uint16_t v = o[0] | o[1] << 8; if (v > 100) omtu = v; } }
    sbc_t sb; sbc_cfg(&sb, bp);
    size_t cs = sbc_get_codesize(&sb), fl = sbc_get_frame_length(&sb);
    int per = (omtu - 13) / fl; if (per > 5) per = 5;   /* small packets = low latency */ if (per < 1) per = 1;
    int src = use_tone ? -1 : pcm_open();
    set_status("speelt op %s%s", as, use_tone ? " (testtoon)" : (src < 0 ? " (stilte, pc-geluid niet bereikbaar)" : ""));
    stream_on = 1; peer_gone = 0; long drop_since = 0; int stalls = 0;
    { struct timeval wt = { 1, 0 }; setsockopt(med, SOL_SOCKET, SO_SNDTIMEO, &wt, sizeof wt); }
    uint16_t seq = 0; uint32_t ts = 0, ssrc = 0x48414B49; double ph = 0;
    struct timespec t0; clock_gettime(CLOCK_MONOTONIC, &t0); double next = 0;
    int16_t pcm[128 * 2 * 12]; uint8_t pk[1000];
    while (stream_run) {
        size_t need = cs * per; int got_pcm = 0;
        if (use_tone) { for (size_t k = 0; k < need / 4; k++) { int16_t v = (int16_t)(6000 * sin(ph)); ph += 2 * M_PI * 440.0 / 44100.0; pcm[2 * k] = pcm[2 * k + 1] = v; } got_pcm = 1; }
        else {
            if (src < 0) { src = pcm_open(); }
            if (src >= 0) { if (read_full(src, pcm, need) == (ssize_t)need) got_pcm = 1; else { close(src); src = -1; } }
            if (!got_pcm) memset(pcm, 0, need);
        }
        /* pace to real time so the earbuds' buffer never over- or underruns */
        double due = next; struct timespec t1; clock_gettime(CLOCK_MONOTONIC, &t1);
        double now = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
        if (!use_tone && got_pcm) next = now; else { if (due > now) usleep((useconds_t)((due - now) * 1e6)); }
        next += (double)(need / 4) / 44100.0; if (next < now - 0.5) next = now;
        pk[0] = 0x80; pk[1] = 0x60; pk[2] = seq >> 8; pk[3] = seq; pk[4] = ts >> 24; pk[5] = ts >> 16; pk[6] = ts >> 8; pk[7] = ts; pk[8] = ssrc >> 24; pk[9] = ssrc >> 16; pk[10] = ssrc >> 8; pk[11] = ssrc;
        pk[12] = per; int off = 13;
        for (int k = 0; k < per; k++) { ssize_t w; if (sbc_encode(&sb, (uint8_t *)pcm + k * cs, cs, pk + off, sizeof pk - off, &w) < 0) break; off += w; }
        { int oq = 0; ioctl(med, 0x5411, &oq);    /* the earbuds fell behind: drop this packet instead of letting the delay grow */
          if (oq > LAT_MAX) { if (!drop_since) drop_since = now_ms(); else if (now_ms() - drop_since > 3000) { set_status("oortjes antwoorden niet meer"); break; }
              seq++; ts += per * 128; continue; }
          drop_since = 0; }
        if (peer_gone) { set_status("idle"); break; }
        { struct pollfd ef = { med, 0, 0 }; if (poll(&ef, 1, 0) > 0 && (ef.revents & (POLLERR | POLLHUP))) { set_status("idle"); break; } }
        if (write(med, pk, off) < 0) { if (errno == EAGAIN || errno == EINTR) { if (++stalls >= 3) { set_status("oortjes antwoorden niet meer"); break; } continue; } set_status("verbinding verbroken"); break; }
        stalls = 0;
        seq++; ts += per * 128;
        { static int dbg; if (++dbg % 100 == 0 && getenv("BTLAT")) { int inq = 0, outq = 0; if (src >= 0) ioctl(src, 0x541B, &inq); ioctl(med, 0x5411, &outq);
              fprintf(stderr, "pcm waiting %d B (%d ms), bt send queue %d B\n", inq, inq / 176, outq); } }
        /* answer anything the earbuds send on the signalling channel (e.g. suspend / close) */
        struct pollfd pf = { sig, POLLIN, 0 };
        if (poll(&pf, 1, 0) > 0) { uint8_t r[64]; int rn = read(sig, r, sizeof r); if (rn < 2) { set_status("oortjes hebben de verbinding verbroken"); break; }
            if ((r[0] & 3) == 0) { uint8_t ac[2] = { (uint8_t)((r[0] & 0xf0) | 2), r[1] }; write(sig, ac, 2); if (r[1] == 0x08 || r[1] == 0x0A) { set_status("oortjes hebben gestopt"); break; } } }
    }
    { uint8_t cl = acp << 2; avdtp(sig, 0x08, &cl, 1, buf, sizeof buf); }
    if (src >= 0) close(src); close(med); close(sig); sbc_finish(&sb);
done:
    stream_on = 0;
    if (!strncmp(status_txt, "speelt", 6)) set_status("idle");
    stream_alive = 0;
    return NULL;
}
static void stop_stream(void) { if (stream_th_valid) { stream_run = 0; pthread_join(stream_th, NULL); stream_th_valid = 0; } }
static void start_stream(void) { stop_stream(); stream_run = 1; peer_gone = 0; stream_th_valid = !pthread_create(&stream_th, NULL, stream_main, NULL); }

#ifdef USERBT
static volatile int mic_run, mic_on, mic_want_sco; static volatile int mic_level; static char mic_status[96] = "niet beschikbaar"; static void start_mic(void) {} static void stop_mic(void) {}
#else
#include "btmic.inc"
#endif

/* ---------- commands ---------- */
static void handle_cmd(char *line, FILE *out) {
    char *tok[6] = {0}; int nt = 0; for (char *p = strtok(line, " \r\n"); p && nt < 6; p = strtok(NULL, " \r\n")) tok[nt++] = p;
    if (!nt) return;
    if (!strcmp(tok[0], "scan")) {
        pthread_mutex_lock(&mu); for (int i = 0; i < ndev; i++) devs[i].seen = 0; pthread_mutex_unlock(&mu);
#ifdef USERBT
        bt_scan(); fprintf(out, "OK\n");
#else
        uint8_t t = 7; mcmd(0x0024, 0, &t, 1); mgmt_pump(200); mcmd(0x0023, 0, &t, 1); fprintf(out, "OK\n");
#endif
    } else if (!strcmp(tok[0], "stopscan")) {
#ifdef USERBT
        bt_stopscan();
#else
        uint8_t t = 7; mcmd(0x0024, 0, &t, 1);
#endif
        fprintf(out, "OK\n"); }
    else if (!strcmp(tok[0], "list")) {
        pthread_mutex_lock(&mu);
        for (int i = 0; i < ndev; i++) { if (!devs[i].seen && !devs[i].paired) continue; char as[20]; fmt_addr(devs[i].a, as);
            fprintf(out, "DEV %s %d %d %d %d %d %s\n", as, devs[i].type, devs[i].rssi, devs[i].audio, devs[i].paired, devs[i].conn, devs[i].name[0] ? devs[i].name : "-"); }
        fprintf(out, "SCANNING %d\nEND\n", discovering); pthread_mutex_unlock(&mu);
    } else if (!strcmp(tok[0], "pair") && nt >= 2) {
        uint8_t p[8]; if (parse_addr(tok[1], p)) { fprintf(out, "ERR adres\n"); return; }
        p[6] = nt >= 3 ? atoi(tok[2]) : 0; p[7] = 1;
#ifdef USERBT
        fprintf(out, bt_pair(p) ? "OK\n" : "ERR koppelen mislukt\n");
#else
        uint8_t t = 7; mcmd(0x0024, 0, &t, 1);                   /* stop scanning first, pairing is more reliable */
        pair_wait_ok = 0; mcmd(0x0019, 0, p, 8);
        for (int i = 0; i < 300 && !pair_wait_ok; i++) mgmt_pump(100);
        fprintf(out, pair_wait_ok == 1 ? "OK\n" : "ERR koppelen mislukt\n");
#endif
    } else if (!strcmp(tok[0], "play") && nt >= 2) {
        if (parse_addr(tok[1], cur)) { fprintf(out, "ERR adres\n"); return; }
        use_tone = nt >= 3 && !strcmp(tok[2], "tone"); have_cur = 1; start_stream(); fprintf(out, "OK\n");
    } else if (!strcmp(tok[0], "mic") && nt >= 2) {
        if (!strcmp(tok[1], "on")) { mic_want_sco = 1; if (!have_cur) { fprintf(out, "ERR geen oortjes\n"); return; } start_mic(); fprintf(out, "OK\n"); }
        else if (!strcmp(tok[1], "off")) { stop_mic(); fprintf(out, "OK\n"); }
        else fprintf(out, "MIC %s on=%d peak=%d\n", mic_status, mic_on, mic_level);
#ifdef USERBT
    } else if (!strcmp(tok[0], "raw") && nt >= 2) {      /* debugging: raw HCI command, "raw <opcode hex> <param hex>" */
        uint8_t pr[255]; int pn = 0; unsigned op = strtoul(tok[1], NULL, 16);
        if (nt >= 3) for (const char *h = tok[2]; h[0] && h[1] && pn < 255; h += 2) { unsigned v; sscanf(h, "%2x", &v); pr[pn++] = v; }
        hci_cmd(op, pr, pn); fprintf(out, "OK\n");
#endif
    } else if (!strcmp(tok[0], "stop")) { stop_stream(); set_status("idle"); fprintf(out, "OK\n"); }
    else if (!strcmp(tok[0], "unpair") && nt >= 2) {
        uint8_t p[8]; if (parse_addr(tok[1], p)) { fprintf(out, "ERR adres\n"); return; }
        p[6] = 0; p[7] = 1;
#ifdef USERBT
        bt_unpair(p);
#else
        mcmd(0x001B, 0, p, 8);
#endif
        fprintf(out, "OK\n");
    } else if (!strcmp(tok[0], "status")) {
        pthread_mutex_lock(&mu);
        char st[110]; snprintf(st, sizeof st, "%s", status_txt);
        if (!strcmp(st, "idle")) { snprintf(st, sizeof st, "niet verbonden"); for (int i = 0; i < ndev; i++) if (devs[i].conn && devs[i].paired) { snprintf(st, sizeof st, "verbonden met %s", devs[i].name[0] ? devs[i].name : "oortjes"); break; } }
        else if (!strncmp(st, "speelt op ", 10)) { for (int i = 0; i < ndev; i++) if (!memcmp(devs[i].a, cur, 6) && devs[i].name[0]) { snprintf(st, sizeof st, "speelt op %s", devs[i].name); break; } }
        fprintf(out, "STATUS %s\n", st); pthread_mutex_unlock(&mu); }
    else fprintf(out, "ERR onbekend commando\n");
}

static int client(int argc, char **argv) {
    int s = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a = { AF_INET, htons(PORT_CTL), { htonl(0x7f000001) } };
    if (connect(s, (void *)&a, sizeof a) < 0) { puts("ERR btaudiod draait niet"); return 1; }
    char l[256] = ""; for (int i = 1; i < argc; i++) { strcat(l, argv[i]); strcat(l, " "); } strcat(l, "\n"); write(s, l, strlen(l));
    char b[1024]; int n; while ((n = read(s, b, sizeof b)) > 0) fwrite(b, 1, n, stdout); return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) return client(argc, argv);
    signal(SIGPIPE, SIG_IGN);
    if (getenv("BTLATMAX")) LAT_MAX = atoi(getenv("BTLATMAX"));
#ifdef USERBT
    if (bt_init()) { fprintf(stderr, "bluetooth chip did not start\n"); return 1; }
#else
    mg = socket(AF_BT, SOCK_RAW | 0x80000, 1); struct sa_hci a = { AF_BT, 0xffff, 3 };
    if (mg < 0 || bind(mg, (void *)&a, sizeof a) < 0) { perror("management socket"); return 1; }
    uint8_t one = 1, io = 3;                                      /* io 3 = NoInputNoOutput: earbuds then pair without questions */
    mcmd(0x0005, 0, &one, 1); mcmd(0x000B, 0, &one, 1); mcmd(0x000D, 0, &one, 1); mcmd(0x0007, 0, &one, 1); mcmd(0x0009, 0, &one, 1);
    io = 1; mcmd(0x0018, 0, &io, 1);
    uint8_t nm[260] = {0}; strcpy((char *)nm, "HakimOS"); mcmd(0x000F, 0, nm, 260);
    mgmt_pump(300); load_keys(); load_names(); mgmt_pump(300);
#endif
    int ls = socket(AF_INET, SOCK_STREAM, 0); int on = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in la = { AF_INET, htons(PORT_CTL), { htonl(0x7f000001) } };
    if (bind(ls, (void *)&la, sizeof la) < 0 || listen(ls, 4) < 0) { perror("control socket"); return 1; }
    for (;;) {
        struct pollfd pf[2] = { { mg, POLLIN, 0 }, { ls, POLLIN, 0 } };
        int pr = poll(pf, 2, 500);
        if (names_dirty) save_names();
        if (auto_due && now_ms() >= auto_due) { auto_due = 0; if (!stream_alive) { use_tone = 0; start_stream(); } if (!mic_on) { mic_want_sco = 0; start_mic(); } }
        if (pr <= 0) continue;
        #ifndef USERBT
        if (pf[0].revents & POLLIN) { uint8_t b[1100]; int n = read(mg, b, sizeof b); if (n >= 6) on_event(b, n); }
#endif
        if (pf[1].revents & POLLIN) {
            int c = accept(ls, NULL, NULL); if (c < 0) continue;
            struct timeval tv = { 2, 0 }; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            char l[256]; int n = read(c, l, sizeof l - 1);
            if (n > 0) { l[n] = 0; FILE *f = fdopen(c, "w"); handle_cmd(l, f); fclose(f); } else close(c);
        }
    }
}
