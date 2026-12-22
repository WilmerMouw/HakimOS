/* micd: the tablet's microphone for the PC's voice helper ("he Hakim").
 * Serves 16 kHz mono S16LE on 127.0.0.1:8796 (the PC reaches it through `adb forward`). The microphone is only open while the
 * PC is connected. To keep the PC idle in a quiet room only sound is sent: every block is prefixed with a u16 byte count, and a
 * count of 0 (once a second) means "still quiet". The last 0.6 s before a sound are sent along, so the first word is complete.
 * `micd test <seconds>` prints the level per second instead (nothing is stored). */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <sound/asound.h>

#define RATE 48000
#define BLK 320                 /* 20 ms at 16 kHz */
#define PRE 30                  /* blocks kept from before the sound */
#define TAIL 60                 /* blocks sent after the last sound (1.2 s) */

static void mask(struct snd_pcm_hw_params *p, int k, int bit) {
    struct snd_mask *m = &p->masks[k - SNDRV_PCM_HW_PARAM_FIRST_MASK]; memset(m, 0, sizeof *m); m->bits[bit >> 5] = 1u << (bit & 31);
}
static void val(struct snd_pcm_hw_params *p, int k, unsigned v) {
    struct snd_interval *i = &p->intervals[k - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL]; i->min = i->max = v; i->integer = 1;
}
static void ctl(int c, const char *name, int v) {
    struct snd_ctl_elem_value e; memset(&e, 0, sizeof e); e.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
    strncpy((char *)e.id.name, name, sizeof e.id.name - 1); e.value.integer.value[0] = e.value.integer.value[1] = v;
    if (ioctl(c, SNDRV_CTL_IOCTL_ELEM_WRITE, &e) < 0) fprintf(stderr, "[micd] %s: %s\n", name, strerror(errno));
}
static int mic_open(void) {
    int c = open("/dev/snd/controlC0", O_RDWR | O_CLOEXEC);
    if (c >= 0) {
        ctl(c, "ADCL Mixer MIC Switch", 1); ctl(c, "ADCR Mixer MIC Switch", 1);
        ctl(c, "Mic Boost Volume", 3); ctl(c, "ADC Digital Capture Volume", 37); ctl(c, "ADC Capture Volume", getenv("MIC_VOL") ? atoi(getenv("MIC_VOL")) : 54);
        close(c);
    }
    int fd = open("/dev/snd/pcmC0D0c", O_RDWR | O_CLOEXEC); if (fd < 0) { perror("[micd] open"); return -1; }
    struct snd_pcm_hw_params p; memset(&p, 0, sizeof p);
    for (int i = 0; i < 3; i++) memset(&p.masks[i], 0xff, sizeof p.masks[i]);
    for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i++) p.intervals[i].max = ~0u;
    p.rmask = ~0u;
    mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED); mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
    val(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 2); val(&p, SNDRV_PCM_HW_PARAM_RATE, RATE);
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p)) { perror("[micd] hw_params"); close(fd); return -1; }
    ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
    return fd;
}
/* one 20 ms block at 16 kHz mono, DC removed; returns its RMS or -1 */
static int block(int fd, int16_t *o) {
    static int16_t in[BLK * 3 * 2]; static float dc; int got = 0;
    while (got < BLK * 3) {
        struct snd_xferi x = { .buf = in + got * 2, .frames = BLK * 3 - got };
        if (ioctl(fd, SNDRV_PCM_IOCTL_READI_FRAMES, &x) < 0) {
            if (errno == EPIPE || errno == EBADFD) { if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) return -1; got = 0; continue; }
            if (errno == EINTR) continue;
            return -1;
        }
        got += x.result;
    }
    double e = 0;
    for (int i = 0; i < BLK; i++) {
        float s = (in[i * 6] + in[i * 6 + 2] + in[i * 6 + 4]) / 3.0f;
        dc += (s - dc) * 0.002f; s -= dc;
        o[i] = s > 32767 ? 32767 : s < -32768 ? -32768 : (int16_t)s; e += (double)o[i] * o[i];
    }
    return (int)sqrt(e / BLK);
}
static int put(int s, const void *b, size_t n) {
    const char *p = b; while (n) { ssize_t k = send(s, p, n, MSG_NOSIGNAL); if (k <= 0) { if (k < 0 && errno == EINTR) continue; return -1; } p += k; n -= k; } return 0;
}
static int put_block(int s, const int16_t *b) { uint8_t m[2 + BLK * 2]; m[0] = (BLK * 2) & 255; m[1] = (BLK * 2) >> 8; memcpy(m + 2, b, BLK * 2); return put(s, m, sizeof m); }

static void serve(int s) {
    int fd = mic_open(); if (fd < 0) return;
    static int16_t ring[PRE][BLK]; int rp = 0, rn = 0, tail = 0, quiet = 0, loud = 0; float floor_ = 300;
    for (int i = 0; i < 75; i++) if (block(fd, ring[0]) < 0) { close(fd); return; }   /* opening it gives a loud pop */
    for (;;) {
        struct pollfd pf = { s, POLLIN | POLLRDHUP, 0 };
        if (poll(&pf, 1, 0) > 0) { char t[16]; if ((pf.revents & (POLLHUP | POLLRDHUP | POLLERR)) || recv(s, t, sizeof t, MSG_DONTWAIT) == 0) break; }
        int16_t b[BLK]; int r = block(fd, b); if (r < 0) break;
        floor_ += (r - floor_) * (r < floor_ ? 0.05f : 0.002f);                       /* background level: falls fast, rises slowly */
        int hot = r > floor_ * 2.2f + 40; loud = hot ? loud + 1 : 0;
        if (loud >= 3) {
            if (!tail) for (int i = 0; i < rn; i++) if (put_block(s, ring[(rp - rn + i + PRE) % PRE])) goto out;
            tail = TAIL; rn = 0;
        }
        if (tail) { tail--; quiet = 49; if (put_block(s, b)) break; }
        else {
            memcpy(ring[rp], b, sizeof b); rp = (rp + 1) % PRE; if (rn < PRE) rn++;
            if (++quiet >= 50) { quiet = 0; if (put(s, "\0\0", 2)) break; }
        }
    }
out:
    close(fd);
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc > 1 && !strcmp(argv[1], "test")) {
        int fd = mic_open(), secs = argc > 2 ? atoi(argv[2]) : 5; if (fd < 0) return 1;
        for (int t = 0; t < secs; t++) { int lo = 1 << 30, hi = 0; double re = 0, im = 0; long n = 0; for (int i = 0; i < 50; i++) { int16_t b[BLK]; int r = block(fd, b); if (r < 0) { perror("read"); return 1; } if (r < lo) lo = r; if (r > hi) hi = r; for (int k = 0; k < BLK; k++, n++) { re += b[k] * cos(2 * M_PI * 700 * n / 16000); im += b[k] * sin(2 * M_PI * 700 * n / 16000); } } printf("rms %d..%d, 700 Hz %.1f\n", lo, hi, sqrt(re * re + im * im) * 1.414 / n); fflush(stdout); }
        return 0;
    }
    int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(8796); inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (bind(ls, (void *)&a, sizeof a) < 0 || listen(ls, 1) < 0) { perror("bind"); return 1; }
    for (;;) { int s = accept(ls, NULL, NULL); if (s < 0) continue; struct timeval tv = { 3, 0 }; setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv); serve(s); close(s); }
}
