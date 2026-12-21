/* Tablet backend: DRM dumb buffer for output, evdev for touch. No external libraries. */
#ifdef __linux__
#include "device.h"
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int key_fd[4], nkeys;
static int fd, touch_fd = -1, pw, ph, rotate;
static uint32_t pitch, fb_id;
static uint8_t *map;
static int W, H;

static uint32_t tick(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static int drm_open(const char *path) {
    fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    struct drm_mode_card_res res; memset(&res, 0, sizeof res);
    uint32_t crtcs[8], conns[8], encs[8], fbs[8];
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_connectors || !res.count_crtcs
        || res.count_crtcs > 8 || res.count_connectors > 8 || res.count_encoders > 8 || res.count_fbs > 8) { close(fd); return 0; }
    res.crtc_id_ptr = (uintptr_t)crtcs; res.connector_id_ptr = (uintptr_t)conns;
    res.encoder_id_ptr = (uintptr_t)encs; res.fb_id_ptr = (uintptr_t)fbs;
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) { close(fd); return 0; }
    for (unsigned i = 0; i < res.count_connectors; i++) {
        static struct drm_mode_modeinfo modes[64];
        struct drm_mode_get_connector c; memset(&c, 0, sizeof c);
        c.connector_id = conns[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes || c.count_modes > 64) continue;
        c.modes_ptr = (uintptr_t)modes; c.count_props = 0; c.count_encoders = 0;
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.connection != 1) continue;
        pw = modes[0].hdisplay; ph = modes[0].vdisplay;
        struct drm_mode_create_dumb cd = { .width = pw, .height = ph, .bpp = 32 };
        if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) break;
        pitch = cd.pitch;
        struct drm_mode_fb_cmd fc = { .width = pw, .height = ph, .pitch = pitch, .bpp = 32, .depth = 24, .handle = cd.handle };
        if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fc)) break;
        fb_id = fc.fb_id;
        struct drm_mode_map_dumb md = { .handle = cd.handle };
        if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) break;
        map = mmap(0, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
        if (map == MAP_FAILED) break;
        memset(map, 0, cd.size);
        struct drm_mode_crtc sc; memset(&sc, 0, sizeof sc);
        sc.crtc_id = crtcs[0]; sc.fb_id = fb_id; sc.set_connectors_ptr = (uintptr_t)&conns[i];
        sc.count_connectors = 1; sc.mode = modes[0]; sc.mode_valid = 1;
        if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &sc)) { perror("SETCRTC"); break; }
        fprintf(stderr, "display %s %dx%d pitch %u\n", path, pw, ph, pitch);
        return 1;
    }
    close(fd); return 0;
}

static int Wp, Hp;               /* physical size after rotation (landscape) */
static int cfg_rotate = -1, cfg_short, cfg_tflip = -1;
void device_geometry(int *a, int *b, int *r) { *a = Wp; *b = Hp; *r = rotate; }

/* /mnt/tabdata/display.conf (optional): "rotate 270", "short 720" (logical short side, 480..1000) */
static void read_display_conf(void) {
    FILE *f = fopen("/mnt/tabdata/display.conf", "r"); char k[32]; int v;
    if (!f) return;
    while (fscanf(f, "%31s %d", k, &v) == 2) { if (!strcmp(k, "rotate")) cfg_rotate = v; else if (!strcmp(k, "short")) cfg_short = v; else if (!strcmp(k, "touch_flip")) cfg_tflip = v; }
    fclose(f);
}

static int first_dir(const char *dir, char *out, int n) {
    DIR *d = opendir(dir); struct dirent *e; if (!d) return 0;
    while ((e = readdir(d))) if (e->d_name[0] != '.') { snprintf(out, n, "%s", e->d_name); closedir(d); return 1; }
    closedir(d); return 0;
}
static int ps_of_type(const char *want, char *out, int n) {
    DIR *d = opendir("/sys/class/power_supply"); struct dirent *e; if (!d) return 0;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char p[160], t[24] = ""; snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name);
        FILE *f = fopen(p, "r"); if (!f) continue;
        if (fscanf(f, "%23s", t) != 1) t[0] = 0; fclose(f);
        if (!strcmp(t, want)) { snprintf(out, n, "%s", e->d_name); closedir(d); return 1; }
    }
    closedir(d); return 0;
}
const char *device_path(const char *key) {
    static char buf[8][200]; static int done[8]; int i = !strcmp(key, "backlight") ? 0 : !strcmp(key, "backlight_max") ? 1 : !strcmp(key, "usb_online") ? 2
        : !strcmp(key, "udc_state") ? 3 : !strcmp(key, "battery_cap") ? 4 : !strcmp(key, "battery_status") ? 5 : -1;
    if (i < 0) return "";
    if (done[i]) return buf[i];
    char n[96];
    if (i < 2) {
        /* a backlight class device with a real range; some Qualcomm panels expose a dummy one (max 0) and the real one under leds */
        char dir[160] = ""; int mx = 0;
        if (first_dir("/sys/class/backlight", n, sizeof n)) {
            snprintf(dir, sizeof dir, "/sys/class/backlight/%s", n);
            char mp[200]; snprintf(mp, sizeof mp, "%s/max_brightness", dir);
            FILE *mf = fopen(mp, "r"); if (mf) { if (fscanf(mf, "%d", &mx) != 1) mx = 0; fclose(mf); }
        }
        if (mx < 2) {
            DIR *d = opendir("/sys/class/leds"); struct dirent *e; dir[0] = 0;
            while (d && (e = readdir(d))) if (strstr(e->d_name, "backlight")) { snprintf(dir, sizeof dir, "/sys/class/leds/%s", e->d_name); break; }
            if (d) closedir(d);
        }
        if (!dir[0]) return "";
        snprintf(buf[i], 200, "%s/%s", dir, i ? "max_brightness" : "brightness");
    }
    else if (i == 2) { if (ps_of_type("USB", n, sizeof n) || ps_of_type("Mains", n, sizeof n)) snprintf(buf[i], 200, "/sys/class/power_supply/%s/online", n); else return ""; }
    else if (i == 3) { if (first_dir("/sys/class/udc", n, sizeof n)) snprintf(buf[i], 200, "/sys/class/udc/%s/state", n); else return ""; }
    else { if (ps_of_type("Battery", n, sizeof n)) snprintf(buf[i], 200, "/sys/class/power_supply/%s/%s", n, i == 4 ? "capacity" : "status"); else return ""; }
    done[i] = 1; return buf[i];
}
void device_identity(char *id, int idn, char *name, int namen) {
    snprintf(id, idn, "unknown"); snprintf(name, namen, "Tablet");
    FILE *f = fopen("/sys/class/android_usb/android0/iSerial", "r");
    if (f) { if (fgets(id, idn, f)) id[strcspn(id, "\r\n")] = 0; fclose(f); }
    if (!strcmp(id, "unknown") || !id[0]) {
        f = fopen("/proc/cpuinfo", "r"); char l[128];
        while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "Serial", 6) && strchr(l, ':')) { snprintf(id, idn, "%s", strchr(l, ':') + 2); id[strcspn(id, "\r\n")] = 0; break; }
        if (f) fclose(f);
    }
    f = fopen("/proc/device-tree/model", "r");
    if (f) { if (fgets(name, namen, f)) name[strcspn(name, "\r\n\"\\")] = 0; fclose(f); }
    for (char *c = id; *c; c++) if (*c == '"' || *c == '\\') *c = '_';
}

static uint16_t *share_buf; static int share_want, share_ready; static uint32_t share_t;
void device_share(int on) { share_want = on; if (on && !share_buf && W) share_buf = malloc((size_t)W * H * 2); if (!on) share_ready = 0; }
const uint16_t *device_share_frame(int *w, int *h) { if (!share_ready || !share_buf) return NULL; share_ready = 0; *w = W; *h = H; return share_buf; }

static int use_fb, fb_swap;
static inline uint32_t fb_px(uint32_t c) { return fb_swap ? (c & 0xFF00FF00u) | (c >> 16 & 255) | (c & 255) << 16 : c; }
static inline void put_px(int ox, int oy, uint32_t c) {     /* ox,oy in the rotated physical space */
    int dx = ox, dy = oy;
    if (rotate == 90)       { dx = pw - 1 - oy; dy = ox; }
    else if (rotate == 180) { dx = pw - 1 - ox; dy = ph - 1 - oy; }
    else if (rotate == 270) { dx = oy; dy = ph - 1 - ox; }
    ((uint32_t *)(map + dy * pitch))[dx] = fb_px(c);
}
/* The interface is drawn at a fixed logical size (short side 600..800) and scaled to the real panel here. */
static void flush_scaled(const lv_area_t *a, const uint32_t *src) {
    int x0 = a->x1 * Wp / W - 1, x1 = (a->x2 + 1) * Wp / W + 1, y0 = a->y1 * Hp / H - 1, y1 = (a->y2 + 1) * Hp / H + 1;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > Wp - 1) x1 = Wp - 1; if (y1 > Hp - 1) y1 = Hp - 1;
    for (int oy = y0; oy <= y1; oy++) {
        int fy = ((oy * 2 + 1) * H * 128 / Hp) - 128; if (fy < 0) fy = 0;       /* 8.8 fixed point, pixel centres */
        int sy = fy >> 8, wy = fy & 255, sy2 = sy + 1 < H ? sy + 1 : sy; if (sy >= H) sy = sy2 = H - 1;
        for (int ox = x0; ox <= x1; ox++) {
            int fx = ((ox * 2 + 1) * W * 128 / Wp) - 128; if (fx < 0) fx = 0;
            int sx = fx >> 8, wx = fx & 255, sx2 = sx + 1 < W ? sx + 1 : sx; if (sx >= W) sx = sx2 = W - 1;
            uint32_t p00 = src[sy * W + sx], p10 = src[sy * W + sx2], p01 = src[sy2 * W + sx], p11 = src[sy2 * W + sx2], o = 0;
            for (int sh = 0; sh < 24; sh += 8) {
                int t = ((p00 >> sh & 255) * (256 - wx) + (p10 >> sh & 255) * wx), b = ((p01 >> sh & 255) * (256 - wx) + (p11 >> sh & 255) * wx);
                o |= (uint32_t)((t * (256 - wy) + b * wy) >> 16) << sh;
            }
            put_px(ox, oy, o);
        }
    }
}

/* Phones and tablets with a Qualcomm/Samsung display driver have no DRM, only the old framebuffer. */
static struct fb_var_screeninfo fbv;
static int fb_open(void) {
    static const char *paths[] = { "/dev/graphics/fb0", "/dev/fb0" };
    for (int i = 0; i < 2; i++) {
        fd = open(paths[i], O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        struct fb_fix_screeninfo fx;
        if (ioctl(fd, FBIOGET_VSCREENINFO, &fbv) || ioctl(fd, FBIOGET_FSCREENINFO, &fx) || fbv.bits_per_pixel != 32) { close(fd); continue; }
        map = mmap(0, fx.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED) { close(fd); continue; }
        pw = fbv.xres; ph = fbv.yres; pitch = fx.line_length; use_fb = 1;
        fb_swap = fbv.red.offset == 0;              /* RGBA instead of BGRA */
        fbv.yoffset = 0; fbv.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
        memset(map, 0, (size_t)pitch * ph);
        ioctl(fd, FBIOPAN_DISPLAY, &fbv);
        fprintf(stderr, "framebuffer %s %dx%d pitch %u swap %d\n", paths[i], pw, ph, pitch, fb_swap);
        return 1;
    }
    return 0;
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
    const uint32_t *src = (const uint32_t *)px;
    if (W != Wp || H != Hp) flush_scaled(a, src);
    else for (int y = a->y1; y <= a->y2; y++)
        for (int x = a->x1; x <= a->x2; x++) {
            int dx = x, dy = y;
            if (rotate == 90)       { dx = pw - 1 - y; dy = x; }
            else if (rotate == 180) { dx = pw - 1 - x; dy = ph - 1 - y; }
            else if (rotate == 270) { dx = y; dy = ph - 1 - x; }
            ((uint32_t *)(map + dy * pitch))[dx] = fb_px(src[y * W + x]);
        }
    if (lv_display_flush_is_last(d) && share_want && share_buf && !share_ready && tick() - share_t >= 150) {
        const uint32_t *s = (const uint32_t *)px; size_t n = (size_t)W * H;
        for (size_t i = 0; i < n; i++) { uint32_t p = s[i]; share_buf[i] = ((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x1F); }
        share_ready = 1; share_t = tick();
    }
    if (lv_display_flush_is_last(d)) {
        if (use_fb) ioctl(fd, FBIOPAN_DISPLAY, &fbv);
        else { struct drm_mode_fb_dirty_cmd dc = { .fb_id = fb_id }; ioctl(fd, DRM_IOCTL_MODE_DIRTYFB, &dc); }
    }
    lv_display_flush_ready(d);
}

static void touch_to_logical(int rx, int ry, int rmax_x, int rmax_y, int *lx, int *ly) {
    int x, y, ox, oy;
    if ((rmax_x < rmax_y) != (pw < ph)) {       /* the touch chip is mounted turned a quarter relative to the panel */
        int fl = cfg_tflip < 0 ? 2 : cfg_tflip;
        x = ry * pw / (rmax_y + 1); y = rx * ph / (rmax_x + 1);
        if (fl & 1) x = pw - 1 - x;
        if (fl & 2) y = ph - 1 - y;
    } else {
        int fl = cfg_tflip < 0 ? 0 : cfg_tflip;
        x = rx * pw / (rmax_x + 1); y = ry * ph / (rmax_y + 1);
        if (fl & 1) x = pw - 1 - x;
        if (fl & 2) y = ph - 1 - y;
    }
    ox = x; oy = y;
    if (rotate == 90)       { ox = y; oy = pw - 1 - x; }
    else if (rotate == 180) { ox = pw - 1 - x; oy = ph - 1 - y; }
    else if (rotate == 270) { ox = ph - 1 - y; oy = x; }
    *lx = ox * W / Wp; *ly = oy * H / Hp;
}

/* all fingers, for the drawing widget (LVGL itself only follows slot 0) */
static struct { int on, x, y; } fin[10];
static struct input_absinfo tax, tay;
int device_touches(int *xs, int *ys, int max) {
    int n = 0;
    for (int i = 0; i < 10 && tax.maximum; i++) {
        if (!fin[i].on) continue;
        int lx, ly; touch_to_logical(fin[i].x, fin[i].y, tax.maximum, tay.maximum, &lx, &ly);
        if (n < max) { xs[n] = lx; ys[n] = ly; }
        n++;
    }
    return n;
}

static void read_touch(lv_indev_t *in, lv_indev_data_t *data) {
    static int rx, ry, down;
    static struct input_absinfo ax, ay;
    if (!ax.maximum) {
        ioctl(touch_fd, EVIOCGABS(ABS_MT_POSITION_X), &ax);
        ioctl(touch_fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay);
        fprintf(stderr, "touch range %d x %d\n", ax.maximum, ay.maximum);
    }
    tax = ax; tay = ay;
    struct input_event e; int slot0 = 1; static int cur;
    while (read(touch_fd, &e, sizeof e) == sizeof e) {
        if (e.type == EV_ABS && e.code == ABS_MT_SLOT) cur = e.value >= 0 && e.value < 10 ? e.value : 0;
        else if (e.type == EV_ABS && e.code == ABS_MT_TRACKING_ID) fin[cur].on = e.value >= 0;
        else if (e.type == EV_ABS && e.code == ABS_MT_POSITION_X) fin[cur].x = e.value;
        else if (e.type == EV_ABS && e.code == ABS_MT_POSITION_Y) fin[cur].y = e.value;
        if (e.type == EV_ABS && e.code == ABS_MT_SLOT) slot0 = e.value == 0;
        else if (e.type == EV_ABS && slot0 && e.code == ABS_MT_POSITION_X) rx = e.value;
        else if (e.type == EV_ABS && slot0 && e.code == ABS_MT_POSITION_Y) ry = e.value;
        else if (e.type == EV_KEY && e.code == BTN_TOUCH) down = e.value;
    }
    int lx, ly; touch_to_logical(rx, ry, ax.maximum, ay.maximum, &lx, &ly);
    data->point.x = lx; data->point.y = ly;
    data->state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void loopback_up(void) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq r; memset(&r, 0, sizeof r); strcpy(r.ifr_name, "lo");
    if (!ioctl(s, SIOCGIFFLAGS, &r)) { r.ifr_flags |= IFF_UP | IFF_RUNNING; ioctl(s, SIOCSIFFLAGS, &r); }
    close(s);
}

static int power_event;
static long long power_down_ms;
static long long now_ms(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* 1 = short press, 2 = held for 1.5 s. Cleared when read. */
int device_power_key(void) { int p = power_event; power_event = 0; return p; }

int device_volume_keys(void) {
    int n = 0;
    struct input_event e;
    if (power_down_ms && now_ms() - power_down_ms > 1500) { power_event = 2; power_down_ms = 0; }
    for (int i = 0; i < nkeys; i++)
        while (read(key_fd[i], &e, sizeof e) == sizeof e) {
            if (e.type != EV_KEY) continue;
            if (e.code == KEY_POWER) {
                if (e.value == 1) power_down_ms = now_ms();
                else if (e.value == 2 && power_down_ms && now_ms() - power_down_ms > 1500) { power_event = 2; power_down_ms = 0; }
                else if (e.value == 0 && power_down_ms) { power_event = now_ms() - power_down_ms > 1500 ? 2 : 1; power_down_ms = 0; }
            } else if (e.value == 1 || e.value == 2) {
                if (e.code == KEY_VOLUMEUP) n++;
                else if (e.code == KEY_VOLUMEDOWN) n--;
            }
        }
    return n;
}

static void open_volume_keys(void) {
    for (int i = 0; i < 16 && nkeys < 4; i++) {
        char path[64]; unsigned char bits[32] = {0};
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int t = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (t < 0) continue;
        ioctl(t, EVIOCGBIT(EV_KEY, sizeof bits), bits);
        #define HAS(k) (bits[(k) / 8] & 1 << ((k) % 8))
        if (HAS(KEY_VOLUMEUP) || HAS(KEY_VOLUMEDOWN) || HAS(KEY_POWER)) key_fd[nkeys++] = t; else close(t);
        #undef HAS
    }
}

lv_display_t *device_init(int *sw, int *sh) {
    open_volume_keys();
    loopback_up();
    char path[64]; int ok = 0;
    for (int i = 0; i < 4 && !ok; i++) { snprintf(path, sizeof path, "/dev/dri/card%d", i); ok = drm_open(path); }
    if (!ok) ok = fb_open();
    if (!ok) { fprintf(stderr, "no usable display\n"); return NULL; }
    read_display_conf();
    const char *r = getenv("TABDECK_ROTATE");
    rotate = r ? atoi(r) : cfg_rotate >= 0 ? cfg_rotate : (pw < ph ? 90 : 0);
    Wp = (rotate % 180) ? ph : pw; Hp = (rotate % 180) ? pw : ph;
    {   /* logical size: same look on every tablet; short side follows the panel between 600 and 800 */
        int sshort = cfg_short >= 480 && cfg_short <= 1000 ? cfg_short : (Hp < 600 ? 600 : Hp >= 1400 ? Hp / 2 : Hp > 900 ? 800 : Hp);
        if (Wp < Hp) sshort = sshort;             /* a portrait panel that is not rotated: just fit it */
        H = sshort; W = (int)((long long)Wp * sshort / Hp);
        if (Hp == sshort) { W = Wp; }
    }
    fprintf(stderr, "panel %dx%d rotate %d logical %dx%d\n", pw, ph, rotate, W, H);
    *sw = W; *sh = H;
    lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(d, malloc(W * H * 4), NULL, W * H * 4, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    for (int i = 0; i < 16 && touch_fd < 0; i++) {
        char name[128] = "";
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int t = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (t < 0) continue;
        ioctl(t, EVIOCGNAME(sizeof name), name);
        unsigned char ab[8] = {0};
        ioctl(t, EVIOCGBIT(EV_ABS, sizeof ab), ab);
        if (ab[ABS_MT_POSITION_X / 8] & 1 << (ABS_MT_POSITION_X % 8)) { touch_fd = t; fprintf(stderr, "touch %s (%s)\n", path, name); }
        else close(t);
    }
    if (touch_fd >= 0) {
        lv_indev_t *in = lv_indev_create();
        lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(in, read_touch);
    }
    return d;
}
#endif
