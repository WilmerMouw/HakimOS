/* forcemod <module.ko> [params]: load a kernel module ignoring modversions and vermagic */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/syscall.h>
int main(int c, char **v) {
    if (c < 2) return 2;
    int fd = open(v[1], O_RDONLY);
    if (fd < 0) { perror("open"); return 1; }
    long r = syscall(SYS_finit_module, fd, c > 2 ? v[2] : "", 3 /* IGNORE_MODVERSIONS|IGNORE_VERMAGIC */);
    if (r) { printf("%s: %s\n", v[1], strerror(errno)); return 1; }
    printf("ok %s\n", v[1]); return 0;
}
