#include "ws.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define CLOSE closesocket
typedef SOCKET sock_t;
#else
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#define CLOSE close
#define INVALID_SOCKET (-1)
typedef int sock_t;
#endif

static sock_t fd = INVALID_SOCKET;
static unsigned char buf[70000];
static int len;

static void drop(void) { if (fd != INVALID_SOCKET) CLOSE(fd); fd = INVALID_SOCKET; len = 0; }
int ws_connected(void) { return fd != INVALID_SOCKET; }
void ws_close(void) { drop(); }

int ws_connect(const char *host, int port) {
#ifdef _WIN32
    static int init; if (!init) { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); init = 1; }
#endif
    drop();
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    if (getenv("TABDECK_PORT")) port = atoi(getenv("TABDECK_PORT"));
    a.sin_family = AF_INET; a.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, host, &a.sin_addr) != 1) return 0;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == INVALID_SOCKET) return 0;
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) { drop(); return 0; }
    char req[256];
    int n = snprintf(req, sizeof req,
        "GET / HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGFiZGVja3RhYmRlY2sxMg==\r\nSec-WebSocket-Version: 13\r\n\r\n", host, port);
    send(fd, req, n, 0);
    /* read the response headers byte by byte so no frame data is swallowed */
    char h[1024]; int hl = 0;
    while (hl < (int)sizeof h - 1) {
        if (recv(fd, h + hl, 1, 0) != 1) { drop(); return 0; }
        h[++hl] = 0;
        if (hl >= 4 && !memcmp(h + hl - 4, "\r\n\r\n", 4)) break;
    }
    if (!strstr(h, " 101 ")) { drop(); return 0; }
    return 1;
}

void ws_send(const char *text) {
    if (fd == INVALID_SOCKET) return;
    size_t n = strlen(text);
    unsigned char f[1024]; int o = 0;
    if (n > sizeof f - 8) return;
    f[o++] = 0x81;
    if (n < 126) f[o++] = 0x80 | (unsigned char)n;
    else { f[o++] = 0x80 | 126; f[o++] = n >> 8; f[o++] = n & 255; }
    memset(f + o, 0, 4); o += 4;            /* zero mask: payload stays as is */
    memcpy(f + o, text, n);
    if (send(fd, (char *)f, o + (int)n, 0) < 0) drop();
}

int ws_poll(char *out, int cap) {
    if (fd == INVALID_SOCKET) return 0;
    fd_set r; FD_ZERO(&r); FD_SET(fd, &r);
    struct timeval tv = {0, 0};
    if (len < (int)sizeof buf && select((int)fd + 1, &r, NULL, NULL, &tv) > 0) {
        int n = recv(fd, (char *)buf + len, (int)sizeof buf - len, 0);
        if (n <= 0) { drop(); return 0; }
        len += n;
    }
    if (len < 2) return 0;
    int hdr = 2, pl = buf[1] & 0x7f;
    if (pl == 126) { if (len < 4) return 0; pl = buf[2] << 8 | buf[3]; hdr = 4; }
    else if (pl == 127) { drop(); return 0; }
    if (hdr + pl > (int)sizeof buf) { drop(); return 0; }
    if (len < hdr + pl) return 0;
    int op = buf[0] & 0x0f, got = 0;
    if (op == 1 && pl < cap) { memcpy(out, buf + hdr, pl); out[pl] = 0; got = 1; }
    else if (op == 8) { drop(); return 0; }
    len -= hdr + pl; memmove(buf, buf + hdr + pl, len);
    return got;
}
