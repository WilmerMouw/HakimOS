/* Tiny ALSA mixer tool for tablets without tinymix:  mix            list all controls
 *                                                    mix "name" v [v..]   set a control (numbers, or enum item text) */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sound/asound.h>
#include <unistd.h>

static int find_id(int fd, const char *name, struct snd_ctl_elem_id *out) {
    struct snd_ctl_elem_list l; memset(&l, 0, sizeof l);
    ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l);
    struct snd_ctl_elem_id *ids = calloc(l.count, sizeof *ids);
    l.space = l.count; l.pids = ids;
    ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l);
    int found = 0;
    for (unsigned i = 0; i < l.used; i++)
        if (!strcmp((char *)ids[i].name, name)) { *out = ids[i]; found = 1; break; }
    free(ids); return found;
}
int main(int argc, char **argv) {
    int fd = open("/dev/snd/controlC0", O_RDWR);
    if (fd < 0) { perror("controlC0"); return 1; }
    if (argc == 1) {
        struct snd_ctl_elem_list l; memset(&l, 0, sizeof l);
        ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l);
        struct snd_ctl_elem_id *ids = calloc(l.count, sizeof *ids);
        l.space = l.count; l.pids = ids; ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l);
        for (unsigned i = 0; i < l.used; i++) {
            struct snd_ctl_elem_info in; memset(&in, 0, sizeof in); in.id = ids[i];
            ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &in);
            struct snd_ctl_elem_value v; memset(&v, 0, sizeof v); v.id = ids[i];
            ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &v);
            printf("%u\t%s\t%d\t", ids[i].numid, ids[i].name, in.type);
            if (in.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
                struct snd_ctl_elem_info e = in; e.value.enumerated.item = v.value.enumerated.item[0];
                ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &e); printf("%s", e.value.enumerated.name);
            } else if (in.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN || in.type == SNDRV_CTL_ELEM_TYPE_INTEGER) {
                for (unsigned c = 0; c < in.count && c < 4; c++) printf("%ld ", v.value.integer.value[c]);
                if (in.type == SNDRV_CTL_ELEM_TYPE_INTEGER) printf("(%ld..%ld)", in.value.integer.min, in.value.integer.max);
            }
            printf("\n");
        }
        return 0;
    }
    struct snd_ctl_elem_value v; memset(&v, 0, sizeof v);
    if (!find_id(fd, argv[1], &v.id)) { fprintf(stderr, "no control %s\n", argv[1]); return 2; }
    struct snd_ctl_elem_info in; memset(&in, 0, sizeof in); in.id = v.id;
    ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &in);
    for (int i = 2; i < argc && i - 2 < 128; i++) {
        if (in.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED && (argv[i][0] < '0' || argv[i][0] > '9')) {
            int found = -1;
            for (unsigned k = 0; k < in.value.enumerated.items; k++) {
                struct snd_ctl_elem_info e = in; e.value.enumerated.item = k;
                ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &e);
                if (!strcmp(e.value.enumerated.name, argv[i])) { found = k; break; }
            }
            if (found < 0) { fprintf(stderr, "no item %s\n", argv[i]); return 3; }
            v.value.enumerated.item[i - 2] = found;
        } else v.value.integer.value[i - 2] = atol(argv[i]);
    }
    if (argc == 3) for (unsigned c = 1; c < in.count && c < 128; c++) v.value.integer.value[c] = v.value.integer.value[0];
    if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v)) { perror("write"); return 4; }
    return 0;
}
