/* tabcamd: serves the tablet's own cameras (SC7730 DCAM, V4L2) as RGB565 frames on 127.0.0.1:8795, in the same framing as the
 * PC mirror and camd: u32 length + four u16 (x, y, w, h of the picture inside the frame) + OW*OH RGB565 pixels.
 * Request (one line, tab separated): SELF <w> <h> <fps> <front|rear> <mirror 0|1>
 * The sensors need their register tables as firmware (see docs/NIEUWE-TABLET.md); streaming only runs while a client is connected.
 * Needs the matching tables: with wrong ones the whole SoC locks up. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <linux/media.h>
#include <linux/videodev2.h>

#define CW 640
#define CH 480
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }
static int send_all(int fd, const void *b, size_t n) {
    const char *p = b; while (n) { ssize_t k = send(fd, p, n, MSG_NOSIGNAL); if (k <= 0) { if (k < 0 && errno == EINTR) continue; return -1; } p += k; n -= k; } return 0;
}

/* enable the link of the sensor whose entity name contains `name`, disable the other one */
static int select_sensor(const char *name) {
    int fd = open("/dev/media0", O_RDWR); if (fd < 0) return -1;
    struct media_entity_desc e[16]; int n = 0;
    for (unsigned id = 0; n < 16;) { memset(&e[n], 0, sizeof e[n]); e[n].id = id | MEDIA_ENT_ID_FLAG_NEXT; if (ioctl(fd, MEDIA_IOC_ENUM_ENTITIES, &e[n])) break; id = e[n].id; n++; }
    struct media_link_desc want, others[4]; int no = 0, have = 0;
    for (int i = 0; i < n; i++) {
        struct media_pad_desc pads[8]; struct media_link_desc links[8];
        struct media_links_enum le; memset(&le, 0, sizeof le); le.entity = e[i].id; le.pads = pads; le.links = links;
        if (ioctl(fd, MEDIA_IOC_ENUM_LINKS, &le)) continue;
        for (int k = 0; k < e[i].links && k < 8; k++) {
            if (links[k].source.entity != e[i].id) continue;
            if (strstr(e[i].name, name)) { want = links[k]; have = 1; }
            else if ((links[k].flags & MEDIA_LNK_FL_ENABLED) && no < 4) others[no++] = links[k];
        }
    }
    int rc = -1;
    if (have) {
        for (int i = 0; i < no; i++) { others[i].flags &= ~MEDIA_LNK_FL_ENABLED; ioctl(fd, MEDIA_IOC_SETUP_LINK, &others[i]); }
        want.flags |= MEDIA_LNK_FL_ENABLED; rc = ioctl(fd, MEDIA_IOC_SETUP_LINK, &want);
    }
    close(fd); return rc;
}

static int OW, OH, FPS, MIRROR;
static uint16_t *out;

static inline uint16_t c565(int r, int g, int b) {
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
}

static void serve(int cl, const char *line) {
    char l[200]; snprintf(l, sizeof l, "%s", line); char *f[8] = { 0 }; int nf = 0;
    for (char *p = strtok(l, "\t"); p && nf < 8; p = strtok(NULL, "\t")) f[nf++] = p;
    if (nf < 6 || strcmp(f[0], "SELF")) return;
    OW = atoi(f[1]); OH = atoi(f[2]); FPS = atoi(f[3]); MIRROR = atoi(f[5]);
    if (OW < 32 || OH < 32 || OW > 1920 || OH > 1200) return;
    if (FPS < 1 || FPS > 30) FPS = 15;
    if (select_sensor(!strcmp(f[4], "rear") ? "s5k4ecgx" : "sr200pc20m")) { fprintf(stderr, "[tabcamd] kan sensor niet kiezen\n"); return; }
    int fd = open("/dev/video0", O_RDWR); if (fd < 0) { perror("video0"); return; }
    int input = 0; ioctl(fd, VIDIOC_S_INPUT, &input);
    struct v4l2_format fm; memset(&fm, 0, sizeof fm); fm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fm.fmt.pix.width = CW; fm.fmt.pix.height = CH; fm.fmt.pix.pixelformat = V4L2_PIX_FMT_NV16; fm.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(fd, VIDIOC_S_FMT, &fm) || fm.fmt.pix.pixelformat != V4L2_PIX_FMT_NV16) { fprintf(stderr, "[tabcamd] s_fmt mislukt\n"); close(fd); return; }
    struct v4l2_requestbuffers rb; memset(&rb, 0, sizeof rb); rb.count = 4; rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; rb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &rb) || rb.count > 8) { perror("reqbufs"); close(fd); return; }
    void *mp[8]; size_t ml[8]; unsigned nb = 0;
    for (; nb < rb.count; nb++) {
        struct v4l2_buffer b; memset(&b, 0, sizeof b); b.type = rb.type; b.memory = V4L2_MEMORY_MMAP; b.index = nb;
        if (ioctl(fd, VIDIOC_QUERYBUF, &b)) break;
        ml[nb] = b.length; mp[nb] = mmap(0, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
        if (mp[nb] == MAP_FAILED || ioctl(fd, VIDIOC_QBUF, &b)) break;
    }
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (nb == rb.count && ioctl(fd, VIDIOC_STREAMON, &type) == 0) {
        free(out); out = calloc((size_t)OW * OH, 2);
        int rw = OW, rh = OW * CH / CW; if (rh > OH) { rh = OH; rw = OH * CW / CH; }
        rw &= ~1; rh &= ~1; int rx = (OW - rw) / 2, ry = (OH - rh) / 2;
        int *xm = malloc(rw * sizeof(int)); for (int x = 0; x < rw; x++) { int sx = x * CW / rw; xm[x] = MIRROR ? CW - 1 - sx : sx; }
        long last = 0; unsigned stride = fm.fmt.pix.bytesperline ? fm.fmt.pix.bytesperline : CW;
        for (;;) {
            struct pollfd pf[2] = { { fd, POLLIN, 0 }, { cl, POLLIN | POLLRDHUP, 0 } };
            if (poll(pf, 2, 3000) <= 0) { if (pf[0].revents == 0) break; }
            if (pf[1].revents & (POLLIN | POLLHUP | POLLRDHUP | POLLERR)) { char t[64]; int k = recv(cl, t, sizeof t, MSG_DONTWAIT); if (k == 0 || (k < 0 && errno != EAGAIN)) break; }
            if (!(pf[0].revents & POLLIN)) continue;
            struct v4l2_buffer b; memset(&b, 0, sizeof b); b.type = rb.type; b.memory = V4L2_MEMORY_MMAP;
            if (ioctl(fd, VIDIOC_DQBUF, &b)) break;
            long t = now_ms();
            if (t - last >= 1000 / FPS) {
                last = t; const uint8_t *Y = mp[b.index], *UV = Y + (size_t)stride * CH;
                for (int y = 0; y < rh; y++) {
                    int sy = y * CH / rh; const uint8_t *yr = Y + (size_t)sy * stride, *uv = UV + (size_t)sy * stride; uint16_t *d = out + (size_t)(ry + y) * OW + rx;
                    for (int x = 0; x < rw; x++) {
                        int sx = xm[x], c = 298 * (yr[sx] - 16) + 128, u = uv[sx & ~1] - 128, v = uv[(sx & ~1) + 1] - 128;
                        d[x] = c565((c + 409 * v) >> 8, (c - 100 * u - 208 * v) >> 8, (c + 516 * u) >> 8);
                    }
                }
                uint32_t len = (uint32_t)OW * OH * 2; uint16_t r[4] = { (uint16_t)rx, (uint16_t)ry, (uint16_t)rw, (uint16_t)rh }; uint8_t h[12]; memcpy(h, &len, 4); memcpy(h + 4, r, 8);
                if (send_all(cl, h, 12) < 0 || send_all(cl, out, len) < 0) { ioctl(fd, VIDIOC_QBUF, &b); break; }
            }
            ioctl(fd, VIDIOC_QBUF, &b);
        }
        free(xm); ioctl(fd, VIDIOC_STREAMOFF, &type);
    } else fprintf(stderr, "[tabcamd] streamon mislukt\n");
    for (unsigned i = 0; i < nb; i++) munmap(mp[i], ml[i]);
    close(fd);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(8795); inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (bind(ls, (void *)&a, sizeof a) < 0 || listen(ls, 2) < 0) { perror("bind"); return 1; }
    for (;;) {
        int fd = accept(ls, NULL, NULL); if (fd < 0) continue;
        int sb = 1 << 20; setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sb, sizeof sb);
        char line[200]; int n = 0; struct pollfd pf = { fd, POLLIN, 0 };
        while (n < (int)sizeof line - 1) { if (poll(&pf, 1, 3000) <= 0) break; char c; if (recv(fd, &c, 1, 0) <= 0) break; if (c == '\n') { line[n] = 0; serve(fd, line); break; } line[n++] = c; }
        close(fd);
    }
}
