/* wifi.c - tiny Wi-Fi client for the tablet (no wpa_supplicant / iw needed).
 * Talks nl80211 directly. WPA2-PSK uses the firmware's own 4-way handshake: we hand it the PMK
 * (PBKDF2-HMAC-SHA1 of passphrase+ssid), so no supplicant is required. Static IP, no DHCP.
 * CLI:  wifi scan | wifi connect <ssid> <pass|-> [ip] | wifi down
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <linux/netlink.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>
#include "wifi.h"

/* ---------- SHA1 / HMAC / PBKDF2 ---------- */
typedef struct { uint32_t h[5]; uint64_t len; uint8_t buf[64]; int n; } sha1_t;
#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
static void sha1_block(sha1_t *c, const uint8_t *p) {
    uint32_t w[80], a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4], t;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & cc) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ cc ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDC; }
        else { f = b ^ cc ^ d; k = 0xCA62C1D6; }
        t = ROL(a, 5) + f + e + k + w[i]; e = d; d = cc; cc = ROL(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}
static void sha1_init(sha1_t *c) { c->h[0] = 0x67452301; c->h[1] = 0xEFCDAB89; c->h[2] = 0x98BADCFE; c->h[3] = 0x10325476; c->h[4] = 0xC3D2E1F0; c->len = 0; c->n = 0; }
static void sha1_upd(sha1_t *c, const void *data, size_t n) {
    const uint8_t *p = data; c->len += n;
    while (n--) { c->buf[c->n++] = *p++; if (c->n == 64) { sha1_block(c, c->buf); c->n = 0; } }
}
static void sha1_fin(sha1_t *c, uint8_t out[20]) {
    uint64_t bits = c->len * 8; uint8_t pad = 0x80; sha1_upd(c, &pad, 1); pad = 0;
    while (c->n != 56) sha1_upd(c, &pad, 1);
    uint8_t l[8]; for (int i = 0; i < 8; i++) l[i] = bits >> (56 - 8 * i);
    sha1_upd(c, l, 8);
    for (int i = 0; i < 5; i++) { out[4 * i] = c->h[i] >> 24; out[4 * i + 1] = c->h[i] >> 16; out[4 * i + 2] = c->h[i] >> 8; out[4 * i + 3] = c->h[i]; }
}
static void hmac_sha1(const uint8_t *key, int kl, const uint8_t *m1, int l1, const uint8_t *m2, int l2, uint8_t out[20]) {
    uint8_t k[64] = { 0 }, ip[64], op[64], in[20]; sha1_t c;
    if (kl > 64) { sha1_init(&c); sha1_upd(&c, key, kl); sha1_fin(&c, k); } else memcpy(k, key, kl);
    for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
    sha1_init(&c); sha1_upd(&c, ip, 64); sha1_upd(&c, m1, l1); if (l2) sha1_upd(&c, m2, l2); sha1_fin(&c, in);
    sha1_init(&c); sha1_upd(&c, op, 64); sha1_upd(&c, in, 20); sha1_fin(&c, out);
}
static void pmk_from_pass(const char *pass, const char *ssid, uint8_t pmk[32]) {
    int pl = strlen(pass), sl = strlen(ssid); uint8_t t[20], u[20], blk[40], res[40];
    for (int b = 1; b <= 2; b++) {
        memcpy(blk, ssid, sl); blk[sl] = 0; blk[sl + 1] = 0; blk[sl + 2] = 0; blk[sl + 3] = b;
        hmac_sha1((const uint8_t *)pass, pl, blk, sl + 4, NULL, 0, u); memcpy(t, u, 20);
        for (int i = 1; i < 4096; i++) { hmac_sha1((const uint8_t *)pass, pl, u, 20, NULL, 0, u); for (int j = 0; j < 20; j++) t[j] ^= u[j]; }
        memcpy(res + (b - 1) * 20, t, 20);
    }
    memcpy(pmk, res, 32);
}

/* ---------- netlink plumbing ---------- */
static int nl = -1, fam = 0, grp_scan = 0, grp_mlme = 0, ifidx = 0; static uint32_t seqn = 1;
static char errmsg[120];
const char *wifi_error(void) { return errmsg; }
typedef struct { uint8_t d[8192]; int n; } nb_t;
static void nb_start(nb_t *b, uint16_t type, uint16_t flags, uint8_t cmd) {
    struct nlmsghdr *h = (void *)b->d; memset(h, 0, sizeof *h); h->nlmsg_type = type; h->nlmsg_flags = NLM_F_REQUEST | flags; h->nlmsg_seq = seqn++;
    struct genlmsghdr *g = (void *)(b->d + NLMSG_HDRLEN); g->cmd = cmd; g->version = 1; g->reserved = 0; b->n = NLMSG_HDRLEN + GENL_HDRLEN;
}
static void nb_put(nb_t *b, uint16_t t, const void *p, int l) {
    struct nlattr *a = (void *)(b->d + b->n); a->nla_type = t; a->nla_len = NLA_HDRLEN + l; if (l) memcpy((uint8_t *)a + NLA_HDRLEN, p, l);
    b->n += NLA_ALIGN(a->nla_len); memset(b->d + b->n - (NLA_ALIGN(a->nla_len) - a->nla_len), 0, NLA_ALIGN(a->nla_len) - a->nla_len);
}
static void nb_u32(nb_t *b, uint16_t t, uint32_t v) { nb_put(b, t, &v, 4); }
static int nb_send(nb_t *b) { ((struct nlmsghdr *)b->d)->nlmsg_len = b->n; return send(nl, b->d, b->n, 0); }
typedef void (*nl_cb)(uint8_t cmd, struct nlattr *attrs, int alen, void *u);
static int nl_recv(int ms, nl_cb cb, void *u, int want_seq) {      /* returns 1 on DONE/ACK, 0 timeout, <0 error */
    struct pollfd pf = { nl, POLLIN, 0 }; static uint8_t rb[32768];
    for (;;) {
        if (poll(&pf, 1, ms) <= 0) return 0;
        int n = recv(nl, rb, sizeof rb, 0); if (n <= 0) return -1;
        for (struct nlmsghdr *h = (void *)rb; NLMSG_OK(h, n); h = NLMSG_NEXT(h, n)) {
            if (h->nlmsg_type == NLMSG_ERROR) { int e = ((struct nlmsgerr *)NLMSG_DATA(h))->error; if (want_seq && h->nlmsg_seq == (uint32_t)want_seq) return e ? e : 1; continue; }
            if (h->nlmsg_type == NLMSG_DONE) { if (want_seq && h->nlmsg_seq == (uint32_t)want_seq) return 1; continue; }
            struct genlmsghdr *g = NLMSG_DATA(h);
            if (cb) cb(g->cmd, (void *)((uint8_t *)g + GENL_HDRLEN), h->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN, u);
        }
    }
}
#define NLA_FOR(a, p, l) for ((a) = (void *)(p); (uint8_t *)(a) + NLA_HDRLEN <= (uint8_t *)(p) + (l) && (a)->nla_len >= NLA_HDRLEN; (a) = (void *)((uint8_t *)(a) + NLA_ALIGN((a)->nla_len)))
#define NLA_DATA(a) ((void *)((uint8_t *)(a) + NLA_HDRLEN))
#define NLA_LEN(a) ((int)(a)->nla_len - NLA_HDRLEN)

static void fam_cb(uint8_t cmd, struct nlattr *attrs, int alen, void *u) {
    (void)cmd; (void)u; struct nlattr *a;
    NLA_FOR(a, attrs, alen) {
        if ((a->nla_type & 0x3fff) == CTRL_ATTR_FAMILY_ID) fam = *(uint16_t *)NLA_DATA(a);
        else if ((a->nla_type & 0x3fff) == CTRL_ATTR_MCAST_GROUPS) {
            struct nlattr *g; NLA_FOR(g, NLA_DATA(a), NLA_LEN(a)) {
                struct nlattr *x; char *name = NULL; uint32_t id = 0;
                NLA_FOR(x, NLA_DATA(g), NLA_LEN(g)) { if ((x->nla_type & 0x3fff) == CTRL_ATTR_MCAST_GRP_NAME) name = NLA_DATA(x); else if ((x->nla_type & 0x3fff) == CTRL_ATTR_MCAST_GRP_ID) id = *(uint32_t *)NLA_DATA(x); }
                if (name && !strcmp(name, "scan")) grp_scan = id; else if (name && !strcmp(name, "mlme")) grp_mlme = id;
            }
        }
    }
}
static int nl_open(void) {
    if (nl >= 0) return 0;
    nl = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC); if (nl < 0) { snprintf(errmsg, sizeof errmsg, "netlink: %s", strerror(errno)); return -1; }
    nb_t b; nb_start(&b, GENL_ID_CTRL, 0, CTRL_CMD_GETFAMILY); nb_put(&b, CTRL_ATTR_FAMILY_NAME, "nl80211", 8); int sq = seqn - 1; nb_send(&b);
    nl_recv(2000, fam_cb, NULL, sq);
    if (!fam) { snprintf(errmsg, sizeof errmsg, "nl80211 niet beschikbaar (modules geladen?)"); close(nl); nl = -1; return -1; }
    if (grp_scan) setsockopt(nl, 270, 1, &grp_scan, 4);
    if (grp_mlme) setsockopt(nl, 270, 1, &grp_mlme, 4);
    return 0;
}
static int if_up(const char *name, int up) {
    int s = socket(AF_INET, SOCK_DGRAM, 0); struct ifreq r; memset(&r, 0, sizeof r); snprintf(r.ifr_name, IFNAMSIZ, "%s", name);
    if (ioctl(s, SIOCGIFFLAGS, &r) < 0) { close(s); return -1; }
    if (up) r.ifr_flags |= IFF_UP; else r.ifr_flags &= ~IFF_UP;
    int rc = ioctl(s, SIOCSIFFLAGS, &r); close(s); return rc;
}
static int if_ip(const char *name, const char *ip, const char *mask) {
    int s = socket(AF_INET, SOCK_DGRAM, 0); struct ifreq r; memset(&r, 0, sizeof r); snprintf(r.ifr_name, IFNAMSIZ, "%s", name);
    struct sockaddr_in *a = (void *)&r.ifr_addr; a->sin_family = AF_INET; inet_pton(AF_INET, ip, &a->sin_addr);
    int rc = ioctl(s, SIOCSIFADDR, &r); a->sin_family = AF_INET; inet_pton(AF_INET, mask, &a->sin_addr); rc |= ioctl(s, SIOCSIFNETMASK, &r); close(s); return rc;
}
static int wifi_prepare(void) {
    if (nl_open() < 0) return -1;
    ifidx = if_nametoindex("wlan0"); if (!ifidx) { snprintf(errmsg, sizeof errmsg, "wlan0 bestaat niet (firmware?)"); return -1; }
    if_up("wlan0", 1); return 0;
}

/* ---------- scan ---------- */
typedef struct { wifi_ap *out; int max, n; int done; } scan_ctx;
static void parse_ies(const uint8_t *ie, int l, wifi_ap *ap) {
    while (l >= 2 && ie[1] + 2 <= l) {
        if (ie[0] == 0) { int n = ie[1] < 32 ? ie[1] : 32; memcpy(ap->ssid, ie + 2, n); ap->ssid[n] = 0; }
        else if (ie[0] == 48) ap->secure = 2;
        else if (ie[0] == 221 && ie[1] >= 4 && !memcmp(ie + 2, "\x00\x50\xf2\x01", 4) && !ap->secure) ap->secure = 1;
        l -= ie[1] + 2; ie += ie[1] + 2;
    }
}
static void scan_cb(uint8_t cmd, struct nlattr *attrs, int alen, void *u) {
    scan_ctx *c = u; struct nlattr *a;
    if (cmd == NL80211_CMD_NEW_SCAN_RESULTS && alen < 100) { c->done = 1; return; }   /* event, not a dump entry */
    if (cmd == NL80211_CMD_SCAN_ABORTED) { c->done = -1; return; }
    if (cmd != NL80211_CMD_NEW_SCAN_RESULTS) return;
    NLA_FOR(a, attrs, alen) if (a->nla_type == NL80211_ATTR_BSS && c->n < c->max) {
        wifi_ap ap; memset(&ap, 0, sizeof ap); struct nlattr *b;
        NLA_FOR(b, NLA_DATA(a), NLA_LEN(a)) {
            if (b->nla_type == NL80211_BSS_BSSID) memcpy(ap.bssid, NLA_DATA(b), 6);
            else if (b->nla_type == NL80211_BSS_FREQUENCY) ap.freq = *(uint32_t *)NLA_DATA(b);
            else if (b->nla_type == NL80211_BSS_SIGNAL_MBM) ap.dbm = *(int32_t *)NLA_DATA(b) / 100;
            else if (b->nla_type == NL80211_BSS_INFORMATION_ELEMENTS) parse_ies(NLA_DATA(b), NLA_LEN(b), &ap);
        }
        if (ap.ssid[0]) c->out[c->n++] = ap;
    }
}
int wifi_scan(wifi_ap *out, int max) {
    if (wifi_prepare() < 0) return -1;
    scan_ctx c = { out, max, 0, 0 }; nb_t b;
    nb_start(&b, fam, 0, NL80211_CMD_TRIGGER_SCAN); nb_u32(&b, NL80211_ATTR_IFINDEX, ifidx); int sq = seqn - 1; nb_send(&b);
    int r = nl_recv(1000, NULL, NULL, sq); if (r < 0 && r != -EBUSY) { snprintf(errmsg, sizeof errmsg, "scan: %s", strerror(-r)); return -1; }
    time_t t0 = time(0);
    while (time(0) - t0 < 12 && !c.done) nl_recv(500, scan_cb, &c, 0);
    nb_start(&b, fam, NLM_F_DUMP, NL80211_CMD_GET_SCAN); nb_u32(&b, NL80211_ATTR_IFINDEX, ifidx); sq = seqn - 1; nb_send(&b);
    nl_recv(3000, scan_cb, &c, sq);
    return c.n;
}

/* ---------- connect ---------- */
typedef struct { int status; int got; } conn_ctx;
static void conn_cb(uint8_t cmd, struct nlattr *attrs, int alen, void *u) {
    conn_ctx *c = u; struct nlattr *a;
    if (getenv("WIFI_DEBUG")) { fprintf(stderr, "[wifi] event cmd=%d attrs:", cmd); NLA_FOR(a, attrs, alen) fprintf(stderr, " %d", a->nla_type); fprintf(stderr, "\n"); }
    if (cmd == NL80211_CMD_CONNECT) {
        c->got = 1; c->status = 0;
        NLA_FOR(a, attrs, alen) { if (a->nla_type == NL80211_ATTR_STATUS_CODE) c->status = *(uint16_t *)NLA_DATA(a); else if (a->nla_type == NL80211_ATTR_TIMED_OUT) c->status = 998; }
    }
    else if (cmd == NL80211_CMD_DISCONNECT && !c->got) { c->got = 1; c->status = 999; }
}
int wifi_connect(const char *ssid, const char *pass, const char *ip) {
    if (wifi_prepare() < 0) return -1;
    wifi_ap aps[40]; int n = wifi_scan(aps, 40); int sec = 0, found = 0, bi = -1;
    for (int i = 0; i < n; i++) if (!strcmp(aps[i].ssid, ssid) && (bi < 0 || aps[i].dbm > aps[bi].dbm)) bi = i;
    if (bi < 0) { snprintf(errmsg, sizeof errmsg, "netwerk '%s' niet gevonden", ssid); return -2; }
    found = 1; sec = aps[bi].secure; (void)found;
    nb_t b; nb_start(&b, fam, 0, NL80211_CMD_CONNECT);
    nb_u32(&b, NL80211_ATTR_IFINDEX, ifidx); nb_put(&b, NL80211_ATTR_SSID, ssid, strlen(ssid)); nb_put(&b, NL80211_ATTR_MAC, aps[bi].bssid, 6);
    nb_u32(&b, NL80211_ATTR_WIPHY_FREQ, aps[bi].freq); nb_u32(&b, NL80211_ATTR_AUTH_TYPE, NL80211_AUTHTYPE_OPEN_SYSTEM);
    if (sec && pass && strcmp(pass, "-")) {
        uint8_t pmk[32]; pmk_from_pass(pass, ssid, pmk);
        uint32_t ver = sec == 2 ? NL80211_WPA_VERSION_2 : NL80211_WPA_VERSION_1, ci = 0x000FAC04, akm = 0x000FAC02;
        nb_put(&b, NL80211_ATTR_PRIVACY, NULL, 0); nb_u32(&b, NL80211_ATTR_WPA_VERSIONS, ver);
        nb_put(&b, NL80211_ATTR_CIPHER_SUITES_PAIRWISE, &ci, 4); nb_u32(&b, NL80211_ATTR_CIPHER_SUITE_GROUP, ci);
        nb_put(&b, NL80211_ATTR_AKM_SUITES, &akm, 4); nb_put(&b, NL80211_ATTR_PMK, pmk, 32); nb_put(&b, NL80211_ATTR_CONTROL_PORT, NULL, 0);
    } else if (sec) { snprintf(errmsg, sizeof errmsg, "netwerk is beveiligd: wachtwoord nodig"); return -3; }
    int sq = seqn - 1; nb_send(&b);
    int r = nl_recv(2000, NULL, NULL, sq); if (r < 0) { snprintf(errmsg, sizeof errmsg, "verbinden: %s", strerror(-r)); return -4; }
    conn_ctx c = { 0, 0 }; time_t t0 = time(0);
    while (time(0) - t0 < 15 && !c.got) nl_recv(500, conn_cb, &c, 0);
    if (!c.got) { snprintf(errmsg, sizeof errmsg, "geen antwoord van het netwerk (fout wachtwoord?)"); return -5; }
    if (c.status) { snprintf(errmsg, sizeof errmsg, c.status == 999 || c.status == 998 ? "verbinding mislukt (fout wachtwoord?)" : "verbinden mislukt (code %d)", c.status); return -6; }
    for (int i = 0; i < 20 && !wifi_connected(); i++) usleep(250000);        /* the link must really be up */
    if (!wifi_connected()) { snprintf(errmsg, sizeof errmsg, "wifi-link kwam niet omhoog (fout wachtwoord?)"); return -7; }
    if (ip && *ip) if_ip("wlan0", ip, "255.255.255.0");
    return 0;
}
int wifi_connected(void) {
    FILE *f = fopen("/sys/class/net/wlan0/carrier", "r"); if (!f) return 0; int c = 0; if (fscanf(f, "%d", &c) != 1) c = 0; fclose(f); return c == 1;
}
void wifi_down(void) { if (nl >= 0) { nb_t b; nb_start(&b, fam, 0, NL80211_CMD_DISCONNECT); nb_u32(&b, NL80211_ATTR_IFINDEX, ifidx); nb_send(&b); nl_recv(500, NULL, NULL, 0); } }

#ifdef WIFI_CLI
int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "scan")) {
        wifi_ap aps[60]; int n = wifi_scan(aps, 60); if (n < 0) { printf("FOUT %s\n", wifi_error()); return 1; }
        for (int i = 0; i < n; i++) printf("%-32s %4d dBm  %u MHz  %s\n", aps[i].ssid, aps[i].dbm, aps[i].freq, aps[i].secure == 2 ? "WPA2" : aps[i].secure == 1 ? "WPA" : "open");
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "connect")) {
        int r = wifi_connect(argv[2], argv[3], argc > 4 ? argv[4] : "192.168.11.50");
        printf(r == 0 ? "VERBONDEN\n" : "FOUT %d %s\n", r, wifi_error()); return r != 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "down")) { wifi_prepare(); wifi_down(); return 0; }
    printf("wifi scan | wifi connect <ssid> <pass|-> [ip] | wifi down\n"); return 1;
}
#endif
