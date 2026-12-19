#include <stdlib.h>
#include <time.h>
/* Bluetooth probe through the kernel's management interface: btscan [seconds] */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
struct sa { uint16_t fam, dev, chan; };
static int s;
static void cmd(uint16_t op, uint16_t idx, const void *p, uint16_t n) {
    uint8_t b[512]; memcpy(b, &op, 2); memcpy(b + 2, &idx, 2); memcpy(b + 4, &n, 2); if (n) memcpy(b + 6, p, n);
    if (write(s, b, 6 + n) < 0) perror("write");
}
int main(int c, char **v) {
    int secs = c > 1 ? atoi(v[1]) : 10;
    s = socket(31, SOCK_RAW | 0x80000, 1);
    struct sa a = { 31, 0xffff, 3 };
    if (s < 0 || bind(s, (void *)&a, sizeof a) < 0) { perror("bind"); return 1; }
    uint8_t one = 1, io = 1;
    cmd(0x0001, 0xffff, 0, 0);
    cmd(0x0005, 0, &one, 1);          /* power on */
    cmd(0x000B, 0, &one, 1);          /* SSP */
    cmd(0x000D, 0, &one, 1);          /* LE */
    cmd(0x0018, 0, &io, 1);           /* IO capability: DisplayYesNo */
    uint8_t t = 7; cmd(0x0023, 0, &t, 1);   /* start discovery BR/EDR + LE */
    time_t end = time(0) + secs;
    while (time(0) < end) {
        struct pollfd p = { s, POLLIN, 0 };
        if (poll(&p, 1, 500) <= 0) continue;
        uint8_t b[1024]; int n = read(s, b, sizeof b); if (n < 6) continue;
        uint16_t ev = b[0] | b[1] << 8, len = b[4] | b[5] << 8;
        if (ev == 0x0012 && len >= 14) {
            printf("FOUND %02x:%02x:%02x:%02x:%02x:%02x type=%d rssi=%d eir=%d\n", b[11], b[10], b[9], b[8], b[7], b[6], b[12], (int8_t)b[13], b[18] | b[19] << 8);
            /* EIR: look for the name */
            int el = b[18] | b[19] << 8; uint8_t *e = b + 20;
            for (int i = 0; i + 1 < el && e[i];) { int l = e[i]; if (e[i + 1] == 9 || e[i + 1] == 8) printf("  NAME %.*s\n", l - 1, e + i + 2); i += l + 1; }
        } else printf("ev %04x len %d op %04x st %d\n", ev, len, b[6] | b[7] << 8, b[8]);
        fflush(stdout);
    }
    uint8_t st = 7; cmd(0x0024, 0, &st, 1);
    return 0;
}
