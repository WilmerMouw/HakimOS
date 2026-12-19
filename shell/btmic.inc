/* ---------- HFP (hands-free): the earbuds' microphone ---------- */
struct sa_rc { uint16_t fam; uint8_t bd[6]; uint8_t ch; uint8_t pad; } __attribute__((packed));
struct sa_sco { uint16_t fam; uint8_t bd[6]; } __attribute__((packed));
static volatile int mic_run, mic_on, mic_want_sco = 1;
static pthread_t mic_th; static int mic_th_valid;
static volatile int mic_level;
static char mic_status[96] = "";

static int sdp_err;
static int sdp_rfcomm_channel(const uint8_t *addr, uint16_t uuid) {       /* ask the earbuds which RFCOMM channel a service lives on */
    int s = l2_connect(addr, 1); if (s < 0) { sdp_err = -errno; return -1; }
    uint8_t q[32] = { 0x06, 0, 1, 0, 13, 0x35, 0x03, 0x19, uuid >> 8, (uint8_t)uuid, 0x04, 0x00, 0x35, 0x03, 0x09, 0x00, 0x04, 0x00 };
    int ch = -1;
    if (write(s, q, 5 + 13) > 0) { uint8_t r[512]; int n = read(s, r, sizeof r);
        for (int i = 0; i + 4 < n; i++) if (r[i] == 0x19 && r[i + 1] == 0x00 && r[i + 2] == 0x03 && r[i + 3] == 0x08) { ch = r[i + 4]; break; } }
    close(s); return ch;
}
static int at_read(int fd, char *b, int max, int ms) {                    /* one AT line, ends with \r */
    int n = 0; struct pollfd pf = { fd, POLLIN, 0 };
    while (n < max - 1) { if (poll(&pf, 1, ms) <= 0) return n ? n : -1; char c; if (read(fd, &c, 1) <= 0) return -1; if (c == '\r') { if (n) break; else continue; } if (c == '\n') continue; b[n++] = c; }
    b[n] = 0; return n;
}
static void at_send(int fd, const char *s) { if (write(fd, s, strlen(s)) < 0) {} }

static void *mic_main(void *arg) {
    (void)arg; uint8_t a[6]; memcpy(a, cur, 6);
    snprintf(mic_status, sizeof mic_status, "microfoon: kanaal zoeken");
    int ch = sdp_rfcomm_channel(a, 0x111E);
    if (ch < 0) ch = sdp_rfcomm_channel(a, 0x1108);
    if (ch < 0) { snprintf(mic_status, sizeof mic_status, "microfoon: geen hands-free dienst (sdp %d)", sdp_err); goto out; }
    int rc = socket(AF_BT, SOCK_STREAM, 3); struct sa_rc ra = { AF_BT, { 0 }, (uint8_t)ch, 0 }; memcpy(ra.bd, a, 6);
    struct { uint8_t level, key; } sec = { 2, 0 }; setsockopt(rc, 274, 4, &sec, sizeof sec);
    if (connect(rc, (void *)&ra, sizeof ra) < 0) { snprintf(mic_status, sizeof mic_status, "microfoon: rfcomm %d mislukt (%s)", ch, strerror(errno)); close(rc); goto out; }
    int slc = 0; char l[128];
    for (int tries = 0; tries < 40 && !slc && mic_run; tries++) {
        int n = at_read(rc, l, sizeof l, 1500); if (n < 0) break;
        if (!strncmp(l, "AT+BRSF", 7)) at_send(rc, "\r\n+BRSF: 0\r\n\r\nOK\r\n");
        else if (!strncmp(l, "AT+CIND=?", 9)) at_send(rc, "\r\n+CIND: (\"service\",(0,1)),(\"call\",(0,1)),(\"callsetup\",(0-3)),(\"callheld\",(0-2)),(\"signal\",(0-5)),(\"roam\",(0,1)),(\"battchg\",(0-5))\r\n\r\nOK\r\n");
        else if (!strncmp(l, "AT+CIND?", 8)) at_send(rc, "\r\n+CIND: 1,0,0,0,5,0,5\r\n\r\nOK\r\n");
        else if (!strncmp(l, "AT+CMER", 7)) { at_send(rc, "\r\nOK\r\n"); slc = 1; }
        else if (!strncmp(l, "AT+CHLD=?", 9)) at_send(rc, "\r\n+CHLD: (0,1,2,3)\r\n\r\nOK\r\n");
        else at_send(rc, "\r\nOK\r\n");
    }
    if (!slc) { snprintf(mic_status, sizeof mic_status, "microfoon: handshake mislukt"); close(rc); goto out; }
    if (!mic_want_sco) {                          /* hands-free link only (keeps the earbuds "in use", no call audio) */
        snprintf(mic_status, sizeof mic_status, "hands-free actief"); mic_on = 1;
        while (mic_run) { struct pollfd pf = { rc, POLLIN, 0 }; if (poll(&pf, 1, 500) <= 0) continue; int n = at_read(rc, l, sizeof l, 10); if (n < 0) break; at_send(rc, "\r\nOK\r\n"); }
        close(rc); goto out;
    }
    int sc = socket(AF_BT, SOCK_SEQPACKET, 2);
    uint16_t voice = 0x0060; setsockopt(sc, 274, 11, &voice, sizeof voice);
    struct sa_sco sa = { AF_BT, { 0 } }; memcpy(sa.bd, a, 6);
    if (connect(sc, (void *)&sa, sizeof sa) < 0) { snprintf(mic_status, sizeof mic_status, "microfoon: audiokanaal mislukt (%s)", strerror(errno)); close(sc); close(rc); goto out; }
    mic_on = 1; snprintf(mic_status, sizeof mic_status, "microfoon aan");
    int peak = 0; uint8_t buf[256], sil[256] = {0};
    while (mic_run) {
        struct pollfd pf[2] = { { sc, POLLIN, 0 }, { rc, POLLIN, 0 } };
        if (poll(pf, 2, 500) <= 0) continue;
        if (pf[1].revents & (POLLIN | POLLHUP | POLLERR)) { int n = at_read(rc, l, sizeof l, 10); if (n < 0) break; at_send(rc, "\r\nOK\r\n"); }
        if (pf[0].revents & (POLLERR | POLLHUP)) break;
        if (pf[0].revents & POLLIN) {
            int n = read(sc, buf, sizeof buf); if (n <= 0) break;
            for (int i = 0; i + 1 < n; i += 2) { int v = (int16_t)(buf[i] | buf[i + 1] << 8); if (v < 0) v = -v; if (v > peak) peak = v; }
            mic_level = peak; if (write(sc, sil, n) < 0) {}
        }
    }
    close(sc); close(rc);
out:
    mic_on = 0; return NULL;
}
static void stop_mic(void) { if (mic_th_valid) { mic_run = 0; pthread_join(mic_th, NULL); mic_th_valid = 0; } }
static void start_mic(void) { stop_mic(); mic_run = 1; mic_status[0] = 0; mic_th_valid = !pthread_create(&mic_th, NULL, mic_main, NULL); }
