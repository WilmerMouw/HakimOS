/* launcher.c - the Android-like home screen HakimOS shows when the tablet is not connected to the PC.
 * Lives on lv_layer_top() so it survives the Stream Deck UI being rebuilt; apps are opened full screen
 * with a back button. The camera app's Wi-Fi name / password / address are remembered on the data partition
 * (copied from the camera widget whenever the PC sends the profile), so it works with the cable unplugged.
 */
#include "launcher.h"
#include "extras.h"
#include "i18n.h"
#include "device.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
void launcher_init(int w, int h) { (void)w; (void)h; }
void launcher_show(void) {}
void launcher_hide(void) {}
int launcher_visible(void) { return 0; }
void launcher_close_app(void) {}
void launcher_remember_camera(cJSON *profile) { (void)profile; }
void hud_text(char *out, int n) { if (n > 0) out[0] = 0; }
void hud_text2(char *out, int n, int clock, int batt, int h24) { (void)clock; (void)batt; (void)h24; if (n > 0) out[0] = 0; }
int launcher_delay_ms(void) { return 4000; }
#else
#include <sys/mount.h>
#include <time.h>
#include <unistd.h>

#define CONF "/mnt/tabdata/cam.conf"
#define LCONF "/mnt/tabdata/launcher.json"
static lv_obj_t *root, *home, *appv, *appbody, *clock_l, *apptitle, *bat_l;
static int SW_, SH_;
static lv_timer_t *clock_t_;

/* ---------- camera settings ---------- */
typedef struct { char ssid[64], pass[128], url[160]; int fps; } cam_conf;
static void conf_defaults(cam_conf *c) {
    snprintf(c->ssid, sizeof c->ssid, "Spotter_2264A-KG3384"); c->pass[0] = 0;
    snprintf(c->url, sizeof c->url, "rtsp://192.168.11.123/1/h264major"); c->fps = 15;
}
static void conf_load(cam_conf *c) {
    conf_defaults(c);
    FILE *f = fopen(CONF, "r"); if (!f) return;
    char l[200]; int n = 0;
    while (fgets(l, sizeof l, f)) {
        l[strcspn(l, "\r\n")] = 0;
        if (n == 0 && l[0]) snprintf(c->ssid, sizeof c->ssid, "%s", l);
        else if (n == 1) snprintf(c->pass, sizeof c->pass, "%s", l);
        else if (n == 2 && l[0]) snprintf(c->url, sizeof c->url, "%s", l);
        else if (n == 3 && atoi(l) > 0) c->fps = atoi(l);
        n++;
    }
    fclose(f);
}
void launcher_remember_camera(cJSON *profile) {
    cJSON *pg, *w; cam_conf nw; conf_defaults(&nw); int found = 0;
    cJSON_ArrayForEach(pg, cJSON_GetObjectItem(profile, "pages")) {
        cJSON_ArrayForEach(w, cJSON_GetObjectItem(pg, "widgets")) {
            cJSON *t = cJSON_GetObjectItem(w, "type");
            if (!cJSON_IsString(t) || strcmp(t->valuestring, "camera")) continue;
            cJSON *s = cJSON_GetObjectItem(w, "ssid"), *p = cJSON_GetObjectItem(w, "pass"), *u = cJSON_GetObjectItem(w, "url"), *fp = cJSON_GetObjectItem(w, "fps");
            if (cJSON_IsString(s) && s->valuestring[0]) snprintf(nw.ssid, sizeof nw.ssid, "%s", s->valuestring);
            if (cJSON_IsString(p)) snprintf(nw.pass, sizeof nw.pass, "%s", p->valuestring);
            if (cJSON_IsString(u) && u->valuestring[0]) snprintf(nw.url, sizeof nw.url, "%s", u->valuestring);
            if (cJSON_IsNumber(fp) && fp->valueint > 0) nw.fps = fp->valueint;
            found = 1; break;
        }
        if (found) break;
    }
    int cam_dirty = 0, l_dirty = 0;
    if (found) { cam_conf old; conf_load(&old); cam_dirty = strcmp(old.ssid, nw.ssid) || strcmp(old.pass, nw.pass) || strcmp(old.url, nw.url) || old.fps != nw.fps; }
    cJSON *lc = cJSON_GetObjectItem(profile, "launcher");
    char *ltxt = lc ? cJSON_PrintUnformatted(lc) : strdup("{}");
    { char old[4096] = ""; FILE *f = fopen(LCONF, "r"); if (f) { size_t n = fread(old, 1, sizeof old - 1, f); old[n] = 0; fclose(f); } l_dirty = strcmp(old, ltxt) != 0; }
    if (cam_dirty || l_dirty) {
        mount(NULL, "/mnt/tabdata", NULL, MS_REMOUNT, NULL);                       /* the data partition is read-only normally */
        if (cam_dirty) { FILE *f = fopen(CONF, "w"); if (f) { fprintf(f, "%s\n%s\n%s\n%d\n", nw.ssid, nw.pass, nw.url, nw.fps); fclose(f); } }
        if (l_dirty && strlen(ltxt) < 4000) { FILE *f = fopen(LCONF, "w"); if (f) { fputs(ltxt, f); fclose(f); } }
        sync();
        mount("/dev/block/mmcblk0p26", "/mnt/tabdata", "ext4", MS_REMOUNT | MS_RDONLY, NULL);
    }
    free(ltxt);
}

/* ---------- clock + battery ---------- */
static int read_int(const char *path, int def) {
    FILE *f = fopen(path, "r"); int v = def; if (f) { if (fscanf(f, "%d", &v) != 1) v = def; fclose(f); } return v;
}
static void battery_text(char *out, int n) {
    int cap = (*device_path("battery_cap") ? read_int(device_path("battery_cap"), -1) : -1);
    if (cap < 0) { out[0] = 0; return; }
    char st[24] = ""; FILE *f = *device_path("battery_status") ? fopen(device_path("battery_status"), "r") : NULL;
    if (f) { if (fscanf(f, "%23s", st) != 1) st[0] = 0; fclose(f); }
    const char *sym = cap > 85 ? LV_SYMBOL_BATTERY_FULL : cap > 60 ? LV_SYMBOL_BATTERY_3 : cap > 35 ? LV_SYMBOL_BATTERY_2 : cap > 12 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
    snprintf(out, n, "%s%s %d%%", !strcmp(st, "Charging") ? LV_SYMBOL_CHARGE " " : "", sym, cap);
}
void hud_text2(char *out, int n, int clock, int batt, int h24) {
    char b[48] = ""; if (batt) battery_text(b, sizeof b);
    time_t now = time(NULL); char t[24] = "";
    if (clock && now >= 1700000000) {
        struct tm tmv; localtime_r(&now, &tmv);
        if (h24) snprintf(t, sizeof t, "%02d:%02d%s", tmv.tm_hour, tmv.tm_min, b[0] ? "   " : "");
        else snprintf(t, sizeof t, "%d:%02d %s%s", tmv.tm_hour % 12 ? tmv.tm_hour % 12 : 12, tmv.tm_min, tmv.tm_hour < 12 ? "AM" : "PM", b[0] ? "   " : "");
    }
    snprintf(out, n, "%s%s", t, b);
}
void hud_text(char *out, int n) { hud_text2(out, n, 1, 1, 1); }

/* ---------- launcher settings (profile.launcher, kept on the tablet) ---------- */
static cJSON *lconf;
static void lconf_load(void) {
    if (lconf) { cJSON_Delete(lconf); lconf = NULL; }
    FILE *f = fopen(LCONF, "r"); if (!f) return;
    char buf[4096]; size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0;
    lconf = cJSON_Parse(buf);
}
static const char *lstr(cJSON *o, const char *k, const char *def) { cJSON *v = cJSON_GetObjectItem(o, k); return cJSON_IsString(v) && v->valuestring[0] ? v->valuestring : def; }
static int lnum(cJSON *o, const char *k, int def) { cJSON *v = cJSON_GetObjectItem(o, k); return cJSON_IsNumber(v) ? v->valueint : def; }
static int lbool(cJSON *o, const char *k, int def) { cJSON *v = cJSON_GetObjectItem(o, k); return cJSON_IsBool(v) ? cJSON_IsTrue(v) : def; }
static uint32_t lcol(cJSON *o, const char *k, uint32_t def) { const char *c = lstr(o, k, ""); return c[0] == '#' && strlen(c) == 7 ? (uint32_t)strtoul(c + 1, NULL, 16) : def; }
int launcher_delay_ms(void) { if (!lconf) lconf_load(); int s = lnum(lconf, "delaySec", 4); return (s < 2 ? 2 : s > 60 ? 60 : s) * 1000; }

/* ---------- UI helpers ---------- */
static lv_obj_t *lbl(lv_obj_t *p, const char *s, const lv_font_t *f, uint32_t col) {
    lv_obj_t *l = lv_label_create(p); lv_label_set_text(l, s);
    lv_obj_set_style_text_font(l, f, 0); lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE); return l;
}
static void bare(lv_obj_t *o) {
    lv_obj_remove_style_all(o); lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
}

void launcher_close_app(void) {
    if (!appbody) return;
    lv_obj_delete(appbody); appbody = NULL;
    extras_reset();                                   /* stops the camera daemon link / Bluetooth timer, frees their buffers */
    if (appv) lv_obj_add_flag(appv, LV_OBJ_FLAG_HIDDEN);
    if (home) lv_obj_remove_flag(home, LV_OBJ_FLAG_HIDDEN);
}
static void on_back(lv_event_t *e) { (void)e; launcher_close_app(); }

static void open_app(int id) {
    if (appbody || !appv) return;
    int top = 64, w = SW_, h = SH_ - top;
    lv_obj_add_flag(home, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(appv, LV_OBJ_FLAG_HIDDEN);
    { cJSON *ap = cJSON_GetObjectItem(cJSON_GetObjectItem(lconf, "apps"), id == 0 ? "lahoux" : "bluetooth"); lv_label_set_text(apptitle, lstr(ap, "name", id == 0 ? "Lahoux" : "Bluetooth")); }
    appbody = lv_obj_create(appv); bare(appbody);
    lv_obj_set_pos(appbody, 0, top); lv_obj_set_size(appbody, w, h);
    lv_obj_set_style_bg_color(appbody, lv_color_hex(0x000000), 0); lv_obj_set_style_bg_opa(appbody, LV_OPA_COVER, 0);
    if (id == 0) { cam_conf c; conf_load(&c); extras_camera(appbody, w, h, c.ssid, c.pass, c.url, c.fps);
        if (!c.pass[0]) { lv_obj_t *hnt = lbl(appbody, "Vul het wifi-wachtwoord van de camera één keer in via de Studio (tabblad Camera) terwijl de tablet met de pc verbonden is.", &lv_font_montserrat_16, 0x9ca3af);
            lv_obj_set_width(hnt, w - 40); lv_obj_align(hnt, LV_ALIGN_BOTTOM_LEFT, 20, -16); } }
    else extras_bluetooth(appbody, w, h);
    lv_obj_move_foreground(appbody);
}
static void on_tile(lv_event_t *e) { open_app((int)(intptr_t)lv_event_get_user_data(e)); }

static void tile(lv_obj_t *p, int x, int y, int sz, int rad, const char *symbol, const char *name, uint32_t c1, uint32_t c2, int id) {
    lv_obj_t *t = lv_obj_create(p); bare(t);
    lv_obj_set_pos(t, x, y); lv_obj_set_size(t, sz, sz);
    lv_obj_set_style_radius(t, rad, 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(c1), 0); lv_obj_set_style_bg_grad_color(t, lv_color_hex(c2), 0);
    lv_obj_set_style_bg_grad_dir(t, LV_GRAD_DIR_VER, 0); lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(t, 28, 0); lv_obj_set_style_shadow_color(t, lv_color_hex(c2), 0); lv_obj_set_style_shadow_opa(t, 110, 0); lv_obj_set_style_shadow_offset_y(t, 8, 0);
    lv_obj_set_style_border_width(t, 2, 0); lv_obj_set_style_border_color(t, lv_color_hex(0xffffff), 0); lv_obj_set_style_border_opa(t, 40, 0);
    lv_obj_set_style_transform_pivot_x(t, sz / 2, 0); lv_obj_set_style_transform_pivot_y(t, sz / 2, 0);
    lv_obj_set_style_transform_scale(t, 236, LV_STATE_PRESSED);
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(t, on_tile, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    lv_obj_center(lbl(t, symbol, &lv_font_montserrat_48, 0xffffff));
    lv_obj_t *n = lbl(p, name, &lv_font_montserrat_20, 0xe5e7eb);
    lv_obj_set_width(n, sz); lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_pos(n, x, y + sz + 12);
}

static void clock_tick(lv_timer_t *t) {
    (void)t; time_t now = time(NULL);
    char b[48]; battery_text(b, sizeof b); if (bat_l) lv_label_set_text(bat_l, b);
    if (!clock_l) return;
    if (lv_obj_get_user_data(clock_l) || now < 1700000000) { lv_label_set_text(clock_l, lstr(lconf, "title", "HakimOS")); return; }       /* clock never set or hidden: show the name */       /* clock never set (no RTC): show the name */
    struct tm tmv; localtime_r(&now, &tmv); char c[16]; snprintf(c, sizeof c, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    lv_label_set_text(clock_l, c);
}

static void build_home(void) {
    int w = SW_, h = SH_;
    lv_obj_clean(home); clock_l = bat_l = NULL;
    lconf_load();
    lv_obj_set_style_bg_color(root, lv_color_hex(lcol(lconf, "bg1", 0x131a2b)), 0);
    lv_obj_set_style_bg_grad_color(root, lv_color_hex(lcol(lconf, "bg2", 0x04060a)), 0);
    lv_obj_t *glow = lv_obj_create(home); bare(glow); lv_obj_set_size(glow, 40, 40); lv_obj_set_pos(glow, w / 2 - 20, h + 10);
    lv_obj_set_style_bg_opa(glow, 0, 0); lv_obj_set_style_shadow_width(glow, 380, 0); lv_obj_set_style_shadow_spread(glow, 120, 0);
    lv_obj_set_style_shadow_color(glow, lv_color_hex(lcol(lconf, "glow", 0x2f6bff)), 0); lv_obj_set_style_shadow_opa(glow, lbool(lconf, "showGlow", 1) ? 70 : 0, 0);
    int show_clock = lbool(lconf, "showClock", 1);
    clock_l = lbl(home, lstr(lconf, "title", "HakimOS"), &lv_font_montserrat_48, lcol(lconf, "textColor", 0xffffff)); lv_obj_set_pos(clock_l, 48, 36);
    if (!show_clock) lv_obj_set_user_data(clock_l, (void *)1);
    if (lbool(lconf, "showBattery", 1)) { bat_l = lbl(home, "", &lv_font_montserrat_28, 0xcbd5e1); lv_obj_align(bat_l, LV_ALIGN_TOP_RIGHT, -48, 44); }
    lv_obj_t *sub = lbl(home, lstr(lconf, "subtitle", "Los van de pc"), &lv_font_montserrat_20, 0x8b93a7); lv_obj_set_pos(sub, 52, 98);
    int sz = lnum(lconf, "tileSize", 150); if (sz < 100) sz = 100; if (sz > 220) sz = 220;
    int rad = lnum(lconf, "tileRadius", 38); if (rad < 0) rad = 0; if (rad > sz / 2) rad = sz / 2;
    cJSON *apps = cJSON_GetObjectItem(lconf, "apps"), *a1 = cJSON_GetObjectItem(apps, "lahoux"), *a2 = cJSON_GetObjectItem(apps, "bluetooth");
    int x = 64;
    if (!lbool(a1, "hide", 0)) { tile(home, x, 190, sz, rad, LV_SYMBOL_EYE_OPEN, lstr(a1, "name", "Lahoux"), lcol(a1, "c1", 0xff9d3c), lcol(a1, "c2", 0xe5311f), 0); x += sz + 40; }
    if (!lbool(a2, "hide", 0)) tile(home, x, 190, sz, rad, LV_SYMBOL_BLUETOOTH, lstr(a2, "name", "Bluetooth"), lcol(a2, "c1", 0x4aa3ff), lcol(a2, "c2", 0x2f47e8), 1);
    lv_obj_t *hint = lbl(home, lstr(lconf, "hint", "Sluit de tablet aan op je pc om weer als Stream Deck te werken."), &lv_font_montserrat_16, 0x6b7280);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -28);
}

void launcher_init(int w, int h) {
    SW_ = w; SH_ = h;
    root = lv_obj_create(lv_layer_top()); bare(root);
    lv_obj_set_size(root, w, h); lv_obj_set_pos(root, 0, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(0x131a2b), 0); lv_obj_set_style_bg_grad_color(root, lv_color_hex(0x04060a), 0);
    lv_obj_set_style_bg_grad_dir(root, LV_GRAD_DIR_VER, 0); lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);                     /* swallow touches: nothing below may react */

    home = lv_obj_create(root); bare(home); lv_obj_set_size(home, w, h);
    appv = lv_obj_create(root); bare(appv); lv_obj_set_size(appv, w, h); lv_obj_add_flag(appv, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *bar = lv_obj_create(appv); bare(bar); lv_obj_set_size(bar, w, 64);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x0b0f19), 0); lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_t *back = lv_button_create(bar); lv_obj_remove_style_all(back); lv_obj_set_size(back, 120, 64); lv_obj_set_pos(back, 0, 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x2a3350), LV_STATE_PRESSED); lv_obj_set_style_bg_opa(back, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lbl(back, LV_SYMBOL_LEFT "  Home", &lv_font_montserrat_20, 0xffffff));
    apptitle = lbl(bar, "", &lv_font_montserrat_20, 0x9ca3af); lv_obj_align(apptitle, LV_ALIGN_RIGHT_MID, -24, 0);

    clock_t_ = lv_timer_create(clock_tick, 10000, NULL); clock_tick(NULL);
}
void launcher_show(void) { if (!root) return; build_home(); lv_obj_remove_flag(root, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(root); clock_tick(NULL); }
void launcher_hide(void) { if (!root) return; launcher_close_app(); lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN); }
int launcher_visible(void) { return root && !lv_obj_has_flag(root, LV_OBJ_FLAG_HIDDEN); }
#endif
