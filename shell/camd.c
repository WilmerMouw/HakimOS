#define _GNU_SOURCE
/* camd.c - camera viewer daemon for the tablet (runs standalone, no PC needed).
 * Joins the camera's Wi-Fi (shell/wifi.c), opens its RTSP stream over TCP, decodes H264 with libavcodec
 * and serves RGB565 frames on 127.0.0.1:8793 using the same framing as the PC-mirror protocol:
 *   frame:  u32 len, u16 rx, ry, rw, rh, then len bytes RGB565
 *   status: u32 0x80000000|n, 8 pad bytes, then n bytes of text
 * Request from the shell:  "CAM\t<w>\t<h>\t<fps>\t<ssid>\t<pass>\t<rtsp-url>\n"
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <libavcodec/avcodec.h>
#include "wifi.h"

/* libavcodec built without the AV1 code still references this film-grain helper from its H264 SEI parser */
void ff_aom_uninit_film_grain_params(void *p) { (void)p; }

static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }

/* ---------- output to the shell ---------- */
static int cl = -1;
static int send_all(int fd, const void *p, size_t n) {
    const uint8_t *b = p; while (n) { struct pollfd pf = { fd, POLLOUT, 0 }; if (poll(&pf, 1, 3000) <= 0) return -1; ssize_t k = send(fd, b, n, MSG_NOSIGNAL); if (k <= 0) { if (errno == EINTR || errno == EAGAIN) continue; return -1; } b += k; n -= k; }
    return 0;
}
static int status(const char *fmt, ...) {
    char t[160]; va_list ap; va_start(ap, fmt); vsnprintf(t, sizeof t, fmt, ap); va_end(ap);
    uint32_t len = 0x80000000u | (uint32_t)strlen(t); uint8_t h[12] = { 0 }; memcpy(h, &len, 4);
    fprintf(stderr, "[camd] %s\n", t);
    if (send_all(cl, h, 12) < 0) return -1; return send_all(cl, t, strlen(t));
}

/* ---------- buffered socket reader ---------- */
typedef struct { int fd; uint8_t b[65536]; int pos, len; } rd_t;
static int rd_fill(rd_t *r, int ms) {
    if (r->pos < r->len) return 1;
    struct pollfd pf = { r->fd, POLLIN, 0 }; int p = poll(&pf, 1, ms); if (p <= 0) return p;
    int n = recv(r->fd, r->b, sizeof r->b, 0); if (n <= 0) return -1; r->pos = 0; r->len = n; return 1;
}
static int rd_byte(rd_t *r, int ms) { int k = rd_fill(r, ms); if (k <= 0) return k == 0 ? -2 : -1; return r->b[r->pos++]; }
static int rd_exact(rd_t *r, uint8_t *dst, int n, int ms) {
    while (n > 0) { int k = rd_fill(r, ms); if (k <= 0) return -1; int c = r->len - r->pos; if (c > n) c = n; if (dst) memcpy(dst, r->b + r->pos, c); r->pos += c; if (dst) dst += c; n -= c; }
    return 0;
}

/* ---------- RTSP ---------- */
static int rtsp_cseq;
static int rtsp_txn(rd_t *r, const char *req, char *resp, int max) {          /* sends req, reads status line + headers + body */
    if (send_all(r->fd, req, strlen(req)) < 0) return -1;
    int n = 0, c;
    while (n < max - 1) { c = rd_byte(r, 4000); if (c < 0) return -1; resp[n++] = c; if (n >= 4 && !memcmp(resp + n - 4, "\r\n\r\n", 4)) break; }
    resp[n] = 0; int cl2 = 0; char *p = strcasestr(resp, "Content-Length:"); if (p) cl2 = atoi(p + 15);
    if (cl2 > 0 && n + cl2 < max) { if (rd_exact(r, (uint8_t *)resp + n, cl2, 4000) < 0) return -1; n += cl2; resp[n] = 0; }
    return n;
}
static int b64v(int c) { if (c >= 'A' && c <= 'Z') return c - 'A'; if (c >= 'a' && c <= 'z') return c - 'a' + 26; if (c >= '0' && c <= '9') return c - '0' + 52; if (c == '+') return 62; if (c == '/') return 63; return -1; }
static int b64dec(const char *s, int sl, uint8_t *out) {
    int n = 0, acc = 0, bits = 0; for (int i = 0; i < sl; i++) { int v = b64v(s[i]); if (v < 0) continue; acc = acc << 6 | v; bits += 6; if (bits >= 8) { bits -= 8; out[n++] = acc >> bits & 255; } } return n;
}

/* ---------- decoding / scaling ---------- */
static AVCodecContext *cc; static AVFrame *fr; static AVPacket *pkt;
static uint8_t *au; static int au_len, au_cap; static uint32_t au_ts; static int au_have;
static uint16_t *out565; static int OW, OH, RX, RY, RW, RH, FPS; static int *xmap; static int map_sw, map_sh;
static long last_sent, shown;
static uint8_t ps[1024]; static int ps_len;      /* SPS+PPS (Annex B), re-sent when we skip ahead to a keyframe */
static int drop_mode;                           /* behind: skip everything until the next keyframe */

static void au_add(const uint8_t *nal, int n) {
    if (au_len + n + 4 > au_cap) { au_cap = (au_len + n + 4) * 2; au = realloc(au, au_cap); }
    au[au_len++] = 0; au[au_len++] = 0; au[au_len++] = 0; au[au_len++] = 1; memcpy(au + au_len, nal, n); au_len += n;
}
static inline uint16_t clamp565(int r, int g, int b) {
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
}
static int emit(AVFrame *f) {
    int sw = f->width, sh = f->height;
    if (sw != map_sw || sh != map_sh) {                      /* (re)compute letterbox + column map */
        map_sw = sw; map_sh = sh; int rw = OW, rh = OW * sh / sw; if (rh > OH) { rh = OH; rw = OH * sw / sh; }
        RW = rw & ~1; RH = rh & ~1; RX = (OW - RW) / 2; RY = (OH - RH) / 2; free(xmap); xmap = malloc(RW * sizeof(int));
        for (int x = 0; x < RW; x++) xmap[x] = x * sw / RW; memset(out565, 0, (size_t)OW * OH * 2);
    }
    long t = now_ms(); if (t - last_sent < 1000 / (FPS ? FPS : 15)) return 0;
    last_sent = t;
    for (int y = 0; y < RH; y++) {
        int sy = y * sh / RH; const uint8_t *Y = f->data[0] + sy * f->linesize[0], *U = f->data[1] + (sy >> 1) * f->linesize[1], *V = f->data[2] + (sy >> 1) * f->linesize[2];
        uint16_t *d = out565 + (size_t)(RY + y) * OW + RX;
        for (int x = 0; x < RW; x++) {
            int sx = xmap[x], c = 298 * (Y[sx] - 16) + 128, dd = U[sx >> 1] - 128, e = V[sx >> 1] - 128;
            d[x] = clamp565((c + 409 * e) >> 8, (c - 100 * dd - 208 * e) >> 8, (c + 516 * dd) >> 8);
        }
    }
    uint32_t len = (uint32_t)OW * OH * 2; uint16_t r[4] = { RX, RY, RW, RH }; uint8_t h[12]; memcpy(h, &len, 4); memcpy(h + 4, r, 8);
    if (send_all(cl, h, 12) < 0 || send_all(cl, out565, len) < 0) return -1;
    shown++; return 0;
}
static int decode_au(void) {
    if (!au_len) return 0;
    pkt->data = au; pkt->size = au_len;
    int rc = avcodec_send_packet(cc, pkt); au_len = 0; au_have = 0;
    if (rc < 0) return 0;
    while (avcodec_receive_frame(cc, fr) >= 0) if (emit(fr) < 0) return -1;
    return 0;
}
static void on_rtp(const uint8_t *p, int n) {
    if (n < 13 || (p[0] >> 6) != 2) return;
    int hl = 12 + 4 * (p[0] & 15); if (p[0] & 0x10) { if (n < hl + 4) return; hl += 4 + 4 * ((p[hl + 2] << 8) | p[hl + 3]); }
    if (n <= hl) return;
    int marker = p[1] >> 7; uint32_t ts = p[4] << 24 | p[5] << 16 | p[6] << 8 | p[7];
    if (au_have && ts != au_ts) decode_au();
    au_ts = ts; au_have = 1;
    const uint8_t *d = p + hl; int dl = n - hl, t = d[0] & 31;
    if (drop_mode) {
        int nt = t == 28 && dl > 1 ? ((d[1] >> 7) ? (d[1] & 31) : 0) : t == 24 && dl > 3 ? (d[3] & 31) : t;
        if (nt != 5) { au_len = 0; au_have = 0; return; }
        drop_mode = 0; au_len = 0; au_have = 0; if (ps_len) { memcpy(au, ps, ps_len); au_len = ps_len; }
    }
    if (t >= 1 && t <= 23) au_add(d, dl);
    else if (t == 24) { int o = 1; while (o + 2 <= dl) { int s = d[o] << 8 | d[o + 1]; o += 2; if (o + s > dl) break; au_add(d + o, s); o += s; } }
    else if (t == 28 && dl > 2) {
        int start = d[1] >> 7; uint8_t nh = (d[0] & 0xe0) | (d[1] & 31);
        if (start) au_add(&nh, 1);
        if (au_len + dl + 4 > au_cap) { au_cap = (au_len + dl + 4) * 2; au = realloc(au, au_cap); }
        memcpy(au + au_len, d + 2, dl - 2); au_len += dl - 2;
    }
    if (marker) decode_au();
}

static int stream_once(const char *url) {
    char host[64] = "", path[200] = "/"; int port = 554;
    if (strncmp(url, "rtsp://", 7)) { status("ongeldig adres"); return -1; }
    const char *h = url + 7; const char *sl = strchr(h, '/'); int hl = sl ? (int)(sl - h) : (int)strlen(h); if (hl > 63) hl = 63;
    memcpy(host, h, hl); host[hl] = 0; char *co = strchr(host, ':'); if (co) { *co = 0; port = atoi(co + 1); } if (sl) snprintf(path, sizeof path, "%s", sl);
    int fd = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a = { 0 }; a.sin_family = AF_INET; a.sin_port = htons(port); inet_pton(AF_INET, host, &a.sin_addr);
    int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    struct timeval tv = { 5, 0 }; setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(fd, (void *)&a, sizeof a) < 0) { status("camera niet bereikbaar (%s)", strerror(errno)); close(fd); return -1; }
    static rd_t R; R.fd = fd; R.pos = R.len = 0; static char req[600], resp[8192]; char base[300]; snprintf(base, sizeof base, "rtsp://%s:%d%s", host, port, path);
    rtsp_cseq = 1;
    snprintf(req, sizeof req, "DESCRIBE %s RTSP/1.0\r\nCSeq: %d\r\nAccept: application/sdp\r\nUser-Agent: HakimOS\r\n\r\n", base, rtsp_cseq++);
    int n = rtsp_txn(&R, req, resp, sizeof resp); if (n < 0 || !strstr(resp, " 200")) { status("camera weigert de stream"); close(fd); return -1; }
    uint8_t sps[512]; int nal_n = 0; char *sp = strstr(resp, "sprop-parameter-sets=");
    if (sp) { sp += 21; char *e = sp; while (*e && *e != ';' && *e != '\r' && *e != '\n') e++; char *s0 = sp; while (s0 < e) { char *c = s0; while (c < e && *c != ',') c++; nal_n = b64dec(s0, c - s0, sps); if (nal_n > 0) au_add(sps, nal_n); s0 = c + 1; } }
    char ctl[200] = "trackID=1"; char *m = strstr(resp, "m=video"); if (m) { char *c = strstr(m, "a=control:"); if (c) { c += 10; int k = 0; while (c[k] && c[k] != '\r' && c[k] != '\n' && k < 190) k++; memcpy(ctl, c, k); ctl[k] = 0; } }
    char surl[500]; if (!strncmp(ctl, "rtsp://", 7)) snprintf(surl, sizeof surl, "%s", ctl); else snprintf(surl, sizeof surl, "%s%s%s", base, base[strlen(base) - 1] == '/' ? "" : "/", ctl);
    snprintf(req, sizeof req, "SETUP %s RTSP/1.0\r\nCSeq: %d\r\nTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n\r\n", surl, rtsp_cseq++);
    n = rtsp_txn(&R, req, resp, sizeof resp); if (n < 0 || !strstr(resp, " 200")) { status("camera weigert SETUP"); close(fd); return -1; }
    char sess[80] = ""; char *s = strcasestr(resp, "Session:"); if (s) { s += 8; while (*s == ' ') s++; int k = 0; while (s[k] && s[k] != ';' && s[k] != '\r' && k < 70) k++; memcpy(sess, s, k); sess[k] = 0; }
    snprintf(req, sizeof req, "PLAY %s RTSP/1.0\r\nCSeq: %d\r\nSession: %s\r\nRange: npt=0.000-\r\n\r\n", base, rtsp_cseq++, sess);
    n = rtsp_txn(&R, req, resp, sizeof resp); if (n < 0 || !strstr(resp, " 200")) { status("camera weigert PLAY"); close(fd); return -1; }
    ps_len = au_len < (int)sizeof ps ? au_len : 0; if (ps_len) memcpy(ps, au, ps_len);
    status("beeld wordt geladen..."); drop_mode = 0; au_have = 0; shown = 0; long t_ka = now_ms(), t_ok = now_ms(), t_fps = now_ms(); long fshown = 0; int err = 0; long skipped = 0;
    while (!err) {
        int c = rd_byte(&R, 1000);
        if (c == -2) { if (now_ms() - t_ok > 8000) { status("geen beeld meer van de camera"); err = 1; } goto keep; }
        if (c < 0) { status("verbinding met de camera verbroken"); err = 1; break; }
        t_ok = now_ms();
        { int pend = 0; if (!drop_mode && ioctl(fd, FIONREAD, &pend) == 0 && pend + (R.len - R.pos) > 120000) { drop_mode = 1; au_len = 0; au_have = 0; skipped++; } }
        if (c != '$') continue;                                    /* skip stray RTSP text */
        { uint8_t hd[3]; if (rd_exact(&R, hd, 3, 3000) < 0) { err = 1; break; } int len = hd[1] << 8 | hd[2]; static uint8_t pb[65536];
          if (rd_exact(&R, pb, len, 3000) < 0) { err = 1; break; } if (hd[0] == 0) { on_rtp(pb, len); } }
    keep:
        { struct pollfd pf = { cl, POLLIN | POLLRDHUP, 0 }; if (poll(&pf, 1, 0) > 0 && (pf.revents & (POLLIN | POLLHUP | POLLRDHUP | POLLERR))) { char b[64]; int k = recv(cl, b, sizeof b, MSG_DONTWAIT); if (k == 0 || (k < 0 && errno != EAGAIN)) { err = 2; break; } } }
        if (now_ms() - t_ka > 20000) { t_ka = now_ms(); snprintf(req, sizeof req, "GET_PARAMETER %s RTSP/1.0\r\nCSeq: %d\r\nSession: %s\r\n\r\n", base, rtsp_cseq++, sess); send_all(fd, req, strlen(req)); }
        if (now_ms() - t_fps > 5000) { fprintf(stderr, "[camd] %.1f fps, ingehaald: %ld keer\n", (shown - fshown) * 1000.0 / (now_ms() - t_fps), skipped); fshown = shown; t_fps = now_ms(); }
    }
    snprintf(req, sizeof req, "TEARDOWN %s RTSP/1.0\r\nCSeq: %d\r\nSession: %s\r\n\r\n", base, rtsp_cseq++, sess); send(fd, req, strlen(req), MSG_NOSIGNAL);
    close(fd); return err == 2 ? 2 : -1;
}

static void serve_client(int fd) {
    cl = fd; char line[700]; int n = 0; struct pollfd pf = { fd, POLLIN, 0 };
    while (n < (int)sizeof line - 1) { if (poll(&pf, 1, 3000) <= 0) return; char c; if (recv(fd, &c, 1, 0) <= 0) return; if (c == '\n') break; line[n++] = c; }
    line[n] = 0; char *f[8] = { 0 }; int nf = 0; for (char *p = strtok(line, "\t"); p && nf < 8; p = strtok(NULL, "\t")) f[nf++] = p;
    if (nf < 7 || strcmp(f[0], "CAM")) return;
    OW = atoi(f[1]); OH = atoi(f[2]); FPS = atoi(f[3]); const char *ssid = f[4], *pass = f[5], *url = f[6];
    if (OW < 64 || OH < 64 || OW > 1920 || OH > 1200) return;
    free(out565); out565 = calloc((size_t)OW * OH, 2); map_sw = 0;
    char ip[40] = "192.168.11.50"; { const char *h = url + 7; const char *e = h; while (*e && *e != '/' && *e != ':') e++; char host[40] = ""; int k = e - h; if (k > 39) k = 39; memcpy(host, h, k); char *ld = strrchr(host, '.'); if (ld) { *ld = 0; snprintf(ip, sizeof ip, "%s.50", host); } }
    for (;;) {
        if (ssid[0] && !wifi_connected()) {
            status("wifi verbinden met %s...", ssid);
            int r = wifi_connect(ssid, pass, ip);
            if (r != 0 && !wifi_connected()) { status("wifi: %s", wifi_error()); for (int i = 0; i < 6; i++) { sleep(1); struct pollfd p2 = { cl, POLLIN | POLLRDHUP, 0 }; if (poll(&p2, 1, 0) > 0 && (p2.revents & (POLLHUP | POLLRDHUP | POLLERR))) return; } continue; }
        }
        int r = stream_once(url); if (r == 2) return;
        for (int i = 0; i < 4; i++) { sleep(1); struct pollfd p2 = { cl, POLLIN | POLLRDHUP, 0 }; if (poll(&p2, 1, 0) > 0 && (p2.revents & (POLLHUP | POLLRDHUP | POLLERR))) return; }
    }
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264); if (!codec) { fprintf(stderr, "no h264 decoder\n"); return 1; }
    cc = avcodec_alloc_context3(codec); cc->flags2 |= AV_CODEC_FLAG2_FAST; cc->thread_count = 3; cc->thread_type = FF_THREAD_FRAME; cc->skip_loop_filter = AVDISCARD_ALL;   /* frame threads: LOW_DELAY would force one core */
    if (avcodec_open2(cc, codec, NULL) < 0) { fprintf(stderr, "open failed\n"); return 1; }
    fr = av_frame_alloc(); pkt = av_packet_alloc();
    int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = { 0 }; a.sin_family = AF_INET; a.sin_port = htons(8793); inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (bind(ls, (void *)&a, sizeof a) < 0 || listen(ls, 2) < 0) { perror("bind"); return 1; }
    for (;;) {
        int fd = accept(ls, NULL, NULL); if (fd < 0) continue;
        int sb = 1 << 20; setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sb, sizeof sb);
        serve_client(fd); close(fd); cl = -1; avcodec_flush_buffers(cc); au_len = 0; au_have = 0;
    }
}
