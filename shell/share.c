#include "share.h"
#include "device.h"
#include "lvgl.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int fd = -1;
static uint8_t *out;
static size_t out_len, out_off;
static uint32_t last_try;

static void drop(void) { if (fd >= 0) close(fd); fd = -1; out_len = out_off = 0; }

void share_tick(int want) {
    if (!want) { if (fd >= 0) drop(); device_share(0); return; }
    device_share(1);
    if (fd < 0) {
        if (last_try && lv_tick_elaps(last_try) < 1000) return;
        last_try = lv_tick_get() | 1;
        struct sockaddr_in a; memset(&a, 0, sizeof a);
        a.sin_family = AF_INET; a.sin_port = htons(8794); inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) return;
        if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) { close(s); return; }
        fcntl(s, F_SETFL, O_NONBLOCK);
        fd = s;
    }
    if (out_off >= out_len) {                                 /* idle: take the next frame */
        int w, h; const uint16_t *f = device_share_frame(&w, &h);
        if (f) {
            size_t n = 8 + (size_t)w * h * 2;
            if (!out) out = malloc(n);
            if (out) {
                uint32_t hd[2] = { (uint32_t)w, (uint32_t)h };
                memcpy(out, hd, 8); memcpy(out + 8, f, (size_t)w * h * 2);
                out_len = n; out_off = 0;
            }
        }
    }
    if (out_off < out_len) {
        ssize_t n = send(fd, out + out_off, out_len - out_off, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n > 0) out_off += (size_t)n;
        else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) drop();
    }
}
