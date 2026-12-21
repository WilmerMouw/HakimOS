#include "sound.h"
#ifndef __linux__
void sound_init(void) {}
void sound_config(int enabled, int volume) { (void)enabled; (void)volume; }
void sound_play(int kind) { (void)kind; }
#else
#include <sound/asound.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>

#define RATE 48000
#define CHUNK 256
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static int pending = -1, on = 1, vol = 50, ready;

static void mask(struct snd_pcm_hw_params *p, int k, int bit) {
    struct snd_mask *m = &p->masks[k - SNDRV_PCM_HW_PARAM_FIRST_MASK];
    memset(m, 0, sizeof *m); m->bits[bit >> 5] = 1u << (bit & 31);
}
static void val(struct snd_pcm_hw_params *p, int k, unsigned v) {
    struct snd_interval *i = &p->intervals[k - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
    i->min = i->max = v; i->integer = 1;
}
static int pcm_open(void) {
    int fd = open("/dev/snd/pcmC0D0p", O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    struct snd_pcm_hw_params p; memset(&p, 0, sizeof p);
    for (int i = 0; i < 3; i++) memset(&p.masks[i], 0xff, sizeof p.masks[i]);
    for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i++) p.intervals[i].max = ~0u;
    p.rmask = ~0u;
    mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
    val(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
    val(&p, SNDRV_PCM_HW_PARAM_RATE, RATE);
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p)) return -1;
    return fd;
}

/* A short decaying triangle wave; pitch and length depend on the kind. */
static void play(int fd, int kind, int volume) {
    static const int period[] = {40, 24, 60}, frames[] = {1680, 672, 2400};
    int len = frames[kind], per = period[kind], amp = volume * (kind == SOUND_TICK ? 70 : 120);
    short buf[CHUNK * 2];
    ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
    for (int t = 0; t < len + 4 * CHUNK; t += CHUNK) {
        for (int i = 0; i < CHUNK; i++) {
            int n = t + i, s = 0;
            if (n < len) {
                int ph = n % per, tri = (ph < per / 2 ? ph : per - ph) * 4 * 1024 / per - 1024;
                long long env = (long long)(len - n) * (len - n) * 1024 / ((long long)len * len);
                s = (int)(tri * env / 1024 * amp / 1024);
            }
            buf[2 * i] = buf[2 * i + 1] = (short)s;
        }
        struct snd_xferi x = { .buf = buf, .frames = CHUNK };
        if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x)) ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
    }
    ioctl(fd, SNDRV_PCM_IOCTL_DRAIN);
}

/* Some chips (the Tab S2's DSP) only make sound the first time when the stream is stopped after every beep.
   With HAKIM_SND_KEEP the stream never stops: silence is written all the time and the beeps are mixed in. */
static void keep_running(int fd) {
    short buf[CHUNK * 2];
    int kind = -1, pos = 0, volume = 50;
    ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
    for (;;) {
        pthread_mutex_lock(&lock);
        if (pending >= 0) { kind = pending; pos = 0; volume = vol; pending = -1; }
        pthread_mutex_unlock(&lock);
        static const int period[] = {40, 24, 60}, frames[] = {1680, 672, 2400};
        int len = kind >= 0 ? frames[kind] : 0, per = kind >= 0 ? period[kind] : 1, amp = kind >= 0 ? volume * (kind == SOUND_TICK ? 70 : 120) : 0;
        for (int i = 0; i < CHUNK; i++) {
            int n = pos + i, sm = 0;
            if (kind >= 0 && n < len) {
                int ph = n % per, tri = (ph < per / 2 ? ph : per - ph) * 4 * 1024 / per - 1024;
                long long env = (long long)(len - n) * (len - n) * 1024 / ((long long)len * len);
                sm = (int)(tri * env / 1024 * amp / 1024);
            }
            buf[2 * i] = buf[2 * i + 1] = (short)sm;
        }
        pos += CHUNK;
        if (kind >= 0 && pos >= len) kind = -1;
        struct snd_xferi x = { .buf = buf, .frames = CHUNK };
        if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x)) ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
    }
}

static void *worker(void *arg) {
    int fd = (int)(long)arg;
    if (getenv("HAKIM_SND_KEEP")) keep_running(fd);
    for (;;) {
        pthread_mutex_lock(&lock);
        while (pending < 0) pthread_cond_wait(&wake, &lock);
        int kind = pending, volume = vol;
        pending = -1;
        pthread_mutex_unlock(&lock);
        play(fd, kind, volume);
    }
    return 0;
}

void sound_init(void) {
    int c = getenv("HAKIM_MIXER_SET") ? -1 : open("/dev/snd/controlC0", O_RDWR | O_CLOEXEC);
    if (c >= 0) {
        struct snd_ctl_elem_value v; memset(&v, 0, sizeof v);
        v.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
        strcpy((char *)v.id.name, "Speaker Playback Volume");
        v.value.integer.value[0] = 6;
        ioctl(c, SNDRV_CTL_IOCTL_ELEM_WRITE, &v);
    }
    int fd = pcm_open();
    pthread_t t;
    if (fd >= 0 && !pthread_create(&t, 0, worker, (void *)(long)fd)) ready = 1;
}

void sound_config(int enabled, int volume) {
    pthread_mutex_lock(&lock);
    on = enabled; vol = volume < 0 ? 0 : volume > 100 ? 100 : volume;
    pthread_mutex_unlock(&lock);
}

void sound_play(int kind) {
    if (!ready) return;
    pthread_mutex_lock(&lock);
    if (on && vol > 0) { pending = kind; pthread_cond_signal(&wake); }
    pthread_mutex_unlock(&lock);
}
#endif
