#include "extras.h"
#include "i18n.h"
#include "sound.h"
#include "ws.h"
#include "device.h"
#include "land_data.h"
#include <math.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int rnd(int n) { return n > 0 ? rand() % n : 0; }
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

static int visible(lv_obj_t *o) {
    for (; o; o = lv_obj_get_parent(o)) if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    return 1;
}

static lv_obj_t *shape(lv_obj_t *parent, int w, int h, int radius, uint32_t color, int opa) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    lv_obj_set_size(o, w, h);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const char *s, const lv_font_t *f, uint32_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static uint32_t tick_ms(void) { return lv_tick_get(); }

/* ------------------------------------------------------------------ weather */

#define NP 48
#define MAXCL 6
enum { K_CLEAR, K_CLOUD, K_FOG, K_RAIN, K_SNOW, K_STORM };
typedef struct {
    lv_obj_t *card, *p[NP], *ic[10], *ibolt, *city, *temp, *cond, *fc, *flash, *bolt;
    int icx, icy, icS;
    int x[NP], y[NP], v[NP], s[NP];
    int kind, day, w, h;
    int ncl, cbase, cw[MAXCL], chh[MAXCL], cy[MAXCL], cspd[MAXCL], cph[MAXCL];   /* drifting clouds: 4 round parts each */
    int sx, sy, sr;                                                              /* sun / moon centre and size */
    uint32_t flash_at, flash_end, last, shoot_at, rt[4];
    int rx[4];
    char prefix[48];
} weather_t;
static weather_t *WX[2];
static int nWX;

static int kind_of(int code) {
    if (code <= 1) return K_CLEAR;
    if (code <= 3) return K_CLOUD;
    if (code == 45 || code == 48) return K_FOG;
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return K_RAIN;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return K_SNOW;
    if (code >= 95) return K_STORM;
    return K_CLOUD;
}

static void wx_part(lv_obj_t *o, int px, int py, int pw, int ph, int r, uint32_t col, int opa) {
    lv_obj_set_size(o, pw, ph);
    lv_obj_set_style_radius(o, r, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(col), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    lv_obj_set_pos(o, px, py);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
}
/* One cloud = a flat base and three round puffs, all the same solid colour so overlaps stay clean. */
static void wx_cloud_add(weather_t *x, int cw, int ch, int y, int spd, uint32_t col) {
    if (x->ncl >= MAXCL) return;
    int c = x->ncl++;
    x->cw[c] = cw; x->chh[c] = ch; x->cy[c] = y; x->cspd[c] = spd; x->cph[c] = rnd(x->w + cw * 2);
    for (int j = 0; j < 4; j++) wx_part(x->p[x->cbase + c * 4 + j], 0, 0, 10, 10, 5, col, 255);
}
static void wx_cloud_move(weather_t *x, int c, uint32_t now) {
    int cw = x->cw[c], ch = x->chh[c], span = x->w + cw * 2;
    int ax = (int)(((uint32_t)x->cph[c] + (now / 10) * (uint32_t)x->cspd[c] / 100) % (uint32_t)span) - cw;
    int ay = x->cy[c] + (lv_trigo_sin((int)(now / 40 + c * 70) % 360) * ch / 14 >> 15);
    lv_obj_t **q = &x->p[x->cbase + c * 4];
    lv_obj_set_size(q[0], cw, ch * 55 / 100);               lv_obj_set_style_radius(q[0], ch, 0);       lv_obj_set_pos(q[0], ax, ay + ch * 45 / 100);
    lv_obj_set_size(q[1], ch * 80 / 100, ch * 80 / 100);    lv_obj_set_style_radius(q[1], ch, 0);       lv_obj_set_pos(q[1], ax + cw * 12 / 100, ay + ch * 18 / 100);
    lv_obj_set_size(q[2], ch, ch);                          lv_obj_set_style_radius(q[2], ch, 0);       lv_obj_set_pos(q[2], ax + cw * 48 / 100, ay + ch * 6 / 100);
    lv_obj_set_size(q[3], ch * 115 / 100, ch * 115 / 100);  lv_obj_set_style_radius(q[3], ch, 0);       lv_obj_set_pos(q[3], ax + cw * 26 / 100, ay - ch * 14 / 100);
}

/* The weather icon under the temperature, like the Stream Deck key: sun, moon, cloud, rain, storm, snow, fog. */
static void wx_cloud4(lv_obj_t **q, int ax, int ay, int cw, int ch, uint32_t col) {
    int pos[4][4] = { { 0, 45, cw, ch * 55 / 100 }, { cw * 12 / 100, 18, ch * 80 / 100, ch * 80 / 100 }, { cw * 48 / 100, 6, ch, ch }, { cw * 26 / 100, -14, ch * 115 / 100, ch * 115 / 100 } };
    for (int j = 0; j < 4; j++) wx_part(q[j], ax + pos[j][0], ay + (j ? ch * pos[j][1] / 100 : ch * pos[j][1] / 100), pos[j][2], pos[j][3], ch, col, 255);
}
static void wx_icon(weather_t *x) {
    int S = x->icS, cx = x->icx, cy = x->icy, d = x->day;
    for (int i = 0; i < 10; i++) lv_obj_add_flag(x->ic[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(x->ibolt, LV_OBJ_FLAG_HIDDEN);
    switch (x->kind) {
    case K_CLEAR:
        if (d) {
            wx_part(x->ic[0], cx - S * 4 / 10, cy - S * 4 / 10, S * 8 / 10, S * 8 / 10, S, 0xffd93b, 255);
            for (int k = 0; k < 8; k++) wx_part(x->ic[1 + k], cx, cy, S / 7 + 2, S / 7 + 2, S, 0xfff3b0, 255);
        } else {
            wx_part(x->ic[0], cx - S * 4 / 10, cy - S * 4 / 10, S * 8 / 10, S * 8 / 10, S, 0xeef2f8, 255);
            wx_part(x->ic[1], cx - S * 12 / 100, cy - S * 18 / 100, S * 20 / 100, S * 20 / 100, S, 0xcfd7e6, 255);
            wx_part(x->ic[2], cx + S * 8 / 100, cy + S * 8 / 100, S * 14 / 100, S * 14 / 100, S, 0xd9e0ec, 255);
        }
        break;
    case K_CLOUD:
        wx_cloud4(&x->ic[0], cx - S * 5 / 10, cy - S * 55 / 100, S * 11 / 10, S * 6 / 10, d ? 0x9fb3cf : 0x55627a);
        wx_cloud4(&x->ic[4], cx - S * 9 / 10, cy - S * 30 / 100, S * 17 / 10, S * 8 / 10, d ? 0xf4f8ff : 0xaab6ca);
        break;
    case K_RAIN: case K_STORM: case K_SNOW:
        wx_cloud4(&x->ic[0], cx - S * 85 / 100, cy - S * 65 / 100, S * 17 / 10, S * 8 / 10, x->kind == K_SNOW ? (d ? 0xe9f0fa : 0xaab6ca) : (d ? 0xa9b8cc : 0x66738a));
        if (x->kind == K_STORM) { lv_obj_remove_flag(x->ibolt, LV_OBJ_FLAG_HIDDEN); lv_obj_set_pos(x->ibolt, cx - 8, cy - S * 5 / 100); }
        else for (int k = 0; k < 3; k++) {
            if (x->kind == K_SNOW) wx_part(x->ic[4 + k], cx, cy, S / 6 + 2, S / 6 + 2, S, 0xffffff, 255);
            else wx_part(x->ic[4 + k], cx, cy, 3, S * 22 / 100 + 4, 1, 0x7fb6ff, 255);
        }
        break;
    case K_FOG:
        for (int k = 0; k < 3; k++) wx_part(x->ic[k], cx - S * (9 - k * 2) / 10, cy - S * 3 / 10 + k * S * 3 / 10, S * (18 - k * 4) / 10, S / 8 + 2, S, 0xe5e9ef, 230);
        break;
    }
}

static void wx_style(weather_t *x) {
    int w = x->w, h = x->h, d = x->day;
    uint32_t top, bot;
    switch (x->kind) {
    case K_CLEAR: top = d ? 0x1565d8 : 0x050816; bot = d ? 0x6fb7ff : 0x1c2a58; break;
    case K_CLOUD: top = d ? 0x46689a : 0x0d1424; bot = d ? 0x9fb6d3 : 0x28334b; break;
    case K_FOG:   top = d ? 0x5a616d : 0x1c2028; bot = d ? 0xa3a9b3 : 0x3a404b; break;
    case K_RAIN:  top = d ? 0x263649 : 0x080e1a; bot = d ? 0x52677f : 0x1b2638; break;
    case K_SNOW:  top = d ? 0x3a4d69 : 0x0e1626; bot = d ? 0x93a8c4 : 0x303f58; break;
    default:      top = d ? 0x1a1630 : 0x0a0714; bot = d ? 0x3c3358 : 0x211a38; break;
    }
    lv_obj_set_style_bg_color(x->card, lv_color_hex(top), 0);
    lv_obj_set_style_bg_grad_color(x->card, lv_color_hex(bot), 0);
    lv_obj_set_style_bg_grad_dir(x->card, LV_GRAD_DIR_VER, 0);
    for (int i = 0; i < NP; i++) {
        lv_obj_add_flag(x->p[i], LV_OBJ_FLAG_HIDDEN);
        x->x[i] = rnd(w); x->y[i] = rnd(h); x->v[i] = 1; x->s[i] = rnd(1000);
    }
    lv_obj_add_flag(x->bolt, LV_OBJ_FLAG_HIDDEN);
    wx_icon(x);
    x->ncl = 0; x->cbase = 0; x->shoot_at = tick_ms() + 3000 + rnd(5000);
    for (int i = 0; i < 4; i++) x->rt[i] = 0;
    uint32_t light = d ? 0xa9bcd8 : 0x3b4659, mid = d ? 0x91a7c7 : 0x2f394d, dark = d ? 0x5d6c85 : 0x2c3547;
    switch (x->kind) {
    case K_CLEAR:
        if (d) {                                       /* sun: pulsing glow, bright core, ring of sparkles */
            x->sr = h / 6; x->sx = w * 78 / 100; x->sy = h * 30 / 100;
            int r = x->sr;
            wx_part(x->p[0], x->sx - r * 2, x->sy - r * 2, r * 4, r * 4, r * 2, 0xfff1a8, 40);
            wx_part(x->p[1], x->sx - r * 14 / 10, x->sy - r * 14 / 10, r * 28 / 10, r * 28 / 10, r * 2, 0xffe27a, 70);
            wx_part(x->p[2], x->sx - r * 8 / 10, x->sy - r * 8 / 10, r * 16 / 10, r * 16 / 10, r * 2, 0xffd93b, 255);
            for (int k = 0; k < 12; k++) wx_part(x->p[3 + k], 0, 0, r / 4 + 2, r / 4 + 2, r, 0xfff6c4, 220);
            x->cbase = 16;
            wx_cloud_add(x, w / 3, h / 9, h * 62 / 100, 5, 0xc9d8ee);
            wx_cloud_add(x, w / 4, h / 11, h * 40 / 100, 3, 0xb4c8e6);
        } else {                                       /* night: crescent moon, twinkling stars, a shooting star now and then */
            int dm = h / 4; x->sx = w * 78 / 100; x->sy = h * 22 / 100; x->sr = dm;
            wx_part(x->p[0], x->sx - dm * 8 / 10, x->sy - dm * 8 / 10, dm * 16 / 10, dm * 16 / 10, dm, 0x8aa0d8, 30);
            wx_part(x->p[1], x->sx - dm / 2, x->sy - dm / 2, dm, dm, dm, 0xf3f6fb, 255);
            wx_part(x->p[2], x->sx - dm * 20 / 100, x->sy - dm * 25 / 100, dm * 24 / 100, dm * 24 / 100, dm, 0xd3dae8, 255);   /* craters */
            wx_part(x->p[32], x->sx + dm * 8 / 100, x->sy + dm * 10 / 100, dm * 16 / 100, dm * 16 / 100, dm, 0xdde3ef, 255);
            wx_part(x->p[33], x->sx - dm * 28 / 100, x->sy + dm * 14 / 100, dm * 14 / 100, dm * 14 / 100, dm, 0xdde3ef, 255);
            for (int k = 0; k < 28; k++) { int s = 2 + rnd(2); wx_part(x->p[3 + k], x->x[3 + k], x->y[3 + k] * 7 / 10, s, s, 2, 0xffffff, 200); }
            wx_part(x->p[31], -50, -50, 46, 2, 1, 0xffffff, 0);
        }
        break;
    case K_CLOUD:
        wx_cloud_add(x, w * 45 / 100, h / 5, h * 6 / 100, 9, light);
        wx_cloud_add(x, w * 38 / 100, h / 6, h * 30 / 100, 6, mid);
        wx_cloud_add(x, w * 50 / 100, h / 5, h * 52 / 100, 4, light);
        wx_cloud_add(x, w * 30 / 100, h / 7, h * 70 / 100, 8, mid);
        break;
    case K_FOG:
        for (int i = 0; i < 6; i++) { x->y[i] = h * 8 / 100 + i * h * 15 / 100; x->v[i] = 8 + rnd(10); wx_part(x->p[i], 0, x->y[i], w * 7 / 10, h / 9, h / 18, 0xeceff3, 70); x->x[i] = rnd(w); }
        break;
    case K_RAIN: case K_STORM:
        x->cbase = 0;
        wx_cloud_add(x, w * 50 / 100, h / 5, -h / 20, 7, d ? 0x7d8da3 : 0x3a455a);
        wx_cloud_add(x, w * 42 / 100, h / 5, h * 4 / 100, 5, dark);
        wx_cloud_add(x, w * 46 / 100, h / 6, h * 10 / 100, 9, d ? 0x93a3b9 : 0x465269);
        for (int i = 12; i < 44; i++) {
            x->v[i] = 8 + rnd(9);
            wx_part(x->p[i], x->x[i], x->y[i], 3, 12 + x->v[i], 1, x->kind == K_STORM ? 0xb4c6ff : 0xa5ccff, 120 + rnd(100));
        }
        for (int i = 44; i < 48; i++) wx_part(x->p[i], 0, h, 4, 3, 2, 0xdbeafe, 0);
        x->flash_at = tick_ms() + 2500 + rnd(4000);
        break;
    case K_SNOW:
        wx_cloud_add(x, w * 55 / 100, h / 5, -h / 20, 5, d ? 0xe3ebf6 : 0x5b6780);
        wx_cloud_add(x, w * 40 / 100, h / 6, h * 5 / 100, 8, d ? 0xcdd9ea : 0x465269);
        for (int i = 8; i < 48; i++) { int s = 3 + rnd(6); x->s[i] = s; x->v[i] = 1 + rnd(3); wx_part(x->p[i], x->x[i], x->y[i], s, s, s, 0xffffff, 150 + rnd(100)); }
        break;
    }
}

void extras_weather(lv_obj_t *card, int w, int h, const char *prefix) {
    if (nWX >= 2) return;
    weather_t *x = calloc(1, sizeof *x);
    WX[nWX++] = x;
    x->card = card; x->w = w; x->h = h; x->day = 1; x->kind = K_CLOUD;
    snprintf(x->prefix, sizeof x->prefix, "%s", prefix);
    lv_obj_set_style_clip_corner(card, true, 0);
    for (int i = 0; i < NP; i++) { x->p[i] = shape(card, 4, 4, 2, 0xffffff, 255); lv_obj_remove_flag(x->p[i], LV_OBJ_FLAG_CLICKABLE); }
    x->flash = shape(card, w, h, 0, 0xffffff, 255);
    lv_obj_set_style_opa(x->flash, 0, 0);
    for (int i = 0; i < 10; i++) { x->ic[i] = shape(card, 4, 4, 2, 0xffffff, 255); lv_obj_remove_flag(x->ic[i], LV_OBJ_FLAG_CLICKABLE); }
    x->ibolt = label(card, LV_SYMBOL_CHARGE, &lv_font_montserrat_28, 0xfde047);
    x->icS = (w < h ? w : h) * 15 / 100; x->icx = w / 2; x->icy = h * 70 / 100;
    x->bolt = label(card, LV_SYMBOL_CHARGE, &lv_font_montserrat_48, 0xfde047);
    lv_obj_set_pos(x->bolt, w * 70 / 100, h * 30 / 100);
    lv_obj_add_flag(x->bolt, LV_OBJ_FLAG_HIDDEN);
    const lv_font_t *big = h >= 200 ? &lv_font_montserrat_48 : &lv_font_montserrat_28;
    x->city = label(card, "", &lv_font_montserrat_20, 0xffffff);
    x->temp = label(card, "--", big, 0xffffff);
    x->cond = label(card, "Weer laden...", &lv_font_montserrat_20, 0xffffff);
    x->fc = label(card, "", &lv_font_montserrat_16, 0xffffff);
    lv_obj_set_style_text_align(x->city, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(x->temp, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(x->cond, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(x->city, w - 16); lv_obj_set_width(x->temp, w - 16); lv_obj_set_width(x->cond, w - 16);
    lv_label_set_long_mode(x->city, LV_LABEL_LONG_DOT);
    lv_obj_align(x->city, LV_ALIGN_TOP_MID, 0, h >= 200 ? 14 : 6);
    lv_obj_align(x->temp, LV_ALIGN_CENTER, 0, -h / 7);
    if (h >= 300) lv_obj_align(x->cond, LV_ALIGN_TOP_MID, 0, h * 70 / 100 + (w < h ? w : h) * 15 / 100 + 18); else lv_obj_add_flag(x->cond, LV_OBJ_FLAG_HIDDEN);
    if (h < 260) lv_obj_add_flag(x->fc, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_align(x->fc, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(x->fc, w - 24);
    lv_label_set_long_mode(x->fc, LV_LABEL_LONG_DOT);
    lv_obj_align(x->fc, LV_ALIGN_BOTTOM_MID, 0, -10);
    wx_style(x);
}

static const char *vstr(cJSON *v, const char *prefix, const char *key, const char *def) {
    char k[80];
    snprintf(k, sizeof k, "%s.%s", prefix, key);
    cJSON *i = cJSON_GetObjectItem(v, k);
    return cJSON_IsString(i) ? i->valuestring : def;
}
static double vdbl(cJSON *v, const char *prefix, const char *key, double def) {
    char k[80];
    snprintf(k, sizeof k, "%s.%s", prefix, key);
    cJSON *i = cJSON_GetObjectItem(v, k);
    return cJSON_IsNumber(i) ? i->valuedouble : def;
}
static int vnum(cJSON *v, const char *prefix, const char *key, int def) {
    char k[80];
    snprintf(k, sizeof k, "%s.%s", prefix, key);
    cJSON *i = cJSON_GetObjectItem(v, k);
    return cJSON_IsNumber(i) ? i->valueint : def;
}

static void music_values(cJSON *values);
static void map_values(cJSON *values);
static void clip_values(cJSON *values);
static void ao_values(cJSON *values);
void extras_values(cJSON *values) {
    clip_values(values);
    ao_values(values);
    music_values(values);
    map_values(values);
    for (int n = 0; n < nWX; n++) {
        weather_t *x = WX[n];
        lv_label_set_text(x->city, vstr(values, x->prefix, "city", ""));
        { const char *tv = vstr(values, x->prefix, "temp", "--"); char tb[24]; double tn;
          if (sscanf(tv, "%lf", &tn) == 1) snprintf(tb, sizeof tb, "%d\xC2\xB0", (int)(tn < 0 ? tn - 0.5 : tn + 0.5)); else snprintf(tb, sizeof tb, "%s", tv);
          lv_label_set_text(x->temp, tb); }
        lv_label_set_text(x->cond, vstr(values, x->prefix, "cond", "Weer laden..."));
        { char fc[200]; int wind = vnum(values, x->prefix, "wind", -1);
          if (wind >= 0) snprintf(fc, sizeof fc, "Wind %d km/u   %s", wind, vstr(values, x->prefix, "forecast", "")); else snprintf(fc, sizeof fc, "%s", vstr(values, x->prefix, "forecast", ""));
          lv_label_set_text(x->fc, fc); }
        int code = vnum(values, x->prefix, "code", 3), day = vnum(values, x->prefix, "is_day", 1);
        if (getenv("TABDECK_WX_CODE")) { code = atoi(getenv("TABDECK_WX_CODE")); day = getenv("TABDECK_WX_NIGHT") ? 0 : 1; }   /* look at one kind of weather without waiting for it */
        int kind = kind_of(code);
        if (kind != x->kind || day != x->day) { x->kind = kind; x->day = day; wx_style(x); }
    }
}

static void wx_tick(weather_t *x) {
    uint32_t now = tick_ms();
    if (now - x->last < 33) return;
    x->last = now;
    int w = x->w, h = x->h;
    for (int c = 0; c < x->ncl; c++) wx_cloud_move(x, c, now);
    {   /* icon animation */
        int S = x->icS, cx = x->icx, cy = x->icy;
        if (x->kind == K_CLEAR && x->day) {
            for (int k = 0; k < 8; k++) {
                int a = (int)(now / 40 + k * 45) % 360, rr = S * 62 / 100 + (lv_trigo_sin((int)(now / 7 + k * 60) % 360) * S / 14 >> 15);
                lv_obj_set_pos(x->ic[1 + k], cx + (lv_trigo_cos(a) * rr >> 15) - (S / 14 + 1), cy + (lv_trigo_sin(a) * rr >> 15) - (S / 14 + 1));
            }
        } else if (x->kind == K_RAIN) {
            for (int k = 0; k < 3; k++) { int len = S * 5 / 10; lv_obj_set_pos(x->ic[4 + k], cx - S * 5 / 10 + k * S * 5 / 10, cy + S * 25 / 100 + (int)((now / 6 + k * 90) % (uint32_t)len)); }
        } else if (x->kind == K_SNOW) {
            for (int k = 0; k < 3; k++) { int len = S * 6 / 10; lv_obj_set_pos(x->ic[4 + k], cx - S * 5 / 10 + k * S * 5 / 10 + (lv_trigo_sin((int)(now / 9 + k * 120) % 360) * S / 12 >> 15), cy + S * 20 / 100 + (int)((now / 14 + k * 140) % (uint32_t)len)); }
        } else if (x->kind == K_STORM) {
            lv_obj_set_style_opa(x->ibolt, 150 + (lv_trigo_sin((int)(now / 4) % 360) + 32768) * 105 / 65536, 0);
        }
    }
    switch (x->kind) {
    case K_CLEAR:
        if (x->day) {
            int r = x->sr, s = lv_trigo_sin((int)(now / 14) % 360);
            lv_obj_set_style_bg_opa(x->p[0], 30 + (s + 32768) * 30 / 65536, 0);
            lv_obj_set_style_bg_opa(x->p[1], 55 + (s + 32768) * 40 / 65536, 0);
            for (int k = 0; k < 12; k++) {
                int a = (int)(now / 55 + k * 30) % 360, rr = r * 14 / 10 + (lv_trigo_sin((int)(now / 9 + k * 53) % 360) * r / 7 >> 15);
                int px = x->sx + (lv_trigo_cos(a) * rr >> 15), py = x->sy + (lv_trigo_sin(a) * rr >> 15), d = r / 4 + 2;
                lv_obj_set_pos(x->p[3 + k], px - d / 2, py - d / 2);
                lv_obj_set_style_bg_opa(x->p[3 + k], 90 + (lv_trigo_sin((int)(now / 6 + k * 41) % 360) + 32768) * 150 / 65536, 0);
            }
        } else {
            for (int k = 3; k < 31; k++) lv_obj_set_style_bg_opa(x->p[k], 40 + (lv_trigo_sin((int)(now / 5 + x->s[k]) % 360) + 32768) * 215 / 65536, 0);
            lv_obj_t *st = x->p[31];                        /* shooting star */
            if (now >= x->shoot_at) {
                uint32_t t = now - x->shoot_at;
                if (t < 700) {
                    lv_obj_set_pos(st, w / 6 + (int)(t * w / 900), h / 10 + (int)(t * h / 2400));
                    lv_obj_set_style_bg_opa(st, 255 - (int)(t * 255 / 700), 0);
                } else { lv_obj_set_style_bg_opa(st, 0, 0); x->shoot_at = now + 5000 + rnd(9000); }
            }
        }
        break;
    case K_FOG:
        for (int i = 0; i < 6; i++) {
            x->x[i] += (i & 1) ? -x->v[i] / 8 - 1 : x->v[i] / 8 + 1;
            if (x->x[i] > w) x->x[i] = -w * 7 / 10;
            if (x->x[i] < -w * 7 / 10) x->x[i] = w;
            lv_obj_set_x(x->p[i], x->x[i]);
            lv_obj_set_style_bg_opa(x->p[i], 45 + (lv_trigo_sin((int)(now / 20 + i * 60) % 360) + 32768) * 55 / 65536, 0);
        }
        break;
    case K_RAIN: case K_STORM:
        for (int i = 12; i < 44; i++) {
            x->y[i] += x->v[i];
            x->x[i] -= 2;
            if (x->y[i] > h - 8) {
                for (int r = 0; r < 4; r++) if (now - x->rt[r] > 420) { x->rt[r] = now; x->rx[r] = x->x[i]; break; }
                x->y[i] = -30 - rnd(60); x->x[i] = rnd(w + 60);
            }
            lv_obj_set_pos(x->p[i], x->x[i], x->y[i]);
        }
        for (int r = 0; r < 4; r++) {                       /* splash rings where drops land */
            uint32_t t = now - x->rt[r];
            lv_obj_t *o = x->p[44 + r];
            if (x->rt[r] && t < 420) {
                int ww = 6 + (int)(t * 30 / 420);
                lv_obj_set_size(o, ww, 4 + ww / 6);
                lv_obj_set_pos(o, x->rx[r] - ww / 2, h - 10);
                lv_obj_set_style_bg_opa(o, 150 - (int)(t * 150 / 420), 0);
            } else lv_obj_set_style_bg_opa(o, 0, 0);
        }
        if (x->kind == K_STORM) {
            if (now >= x->flash_at) { x->flash_end = now + 260; x->flash_at = now + 2500 + rnd(5000); x->sx = w * 45 / 100 + rnd(w / 3); }
            uint32_t t = x->flash_end > now ? x->flash_end - now : 0;
            int on = t > 0 && ((t > 190) || (t > 120 && t < 160) || (t > 0 && t < 70));
            lv_obj_set_style_opa(x->flash, on ? 140 : 0, 0);
            if (t > 0) { lv_obj_remove_flag(x->bolt, LV_OBJ_FLAG_HIDDEN); lv_obj_set_x(x->bolt, x->sx); lv_obj_set_y(x->bolt, h * 25 / 100); }
            else lv_obj_add_flag(x->bolt, LV_OBJ_FLAG_HIDDEN);
        }
        break;
    case K_SNOW:
        for (int i = 8; i < 48; i++) {
            x->y[i] += x->v[i];
            int sway = (lv_trigo_sin((int)(now / 14 + x->s[i] * 7) % 360) * (6 + x->s[i] % 8) >> 15) / 3;
            if (x->y[i] > h) { x->y[i] = -10; x->x[i] = rnd(w); }
            lv_obj_set_pos(x->p[i], x->x[i] + sway, x->y[i]);
        }
        break;
    default: break;
    }
    if (x->kind != K_STORM) lv_obj_set_style_opa(x->flash, 0, 0);
}

/* -------------------------------------------------------------------- games */

typedef struct game game_t;
struct game {
    lv_obj_t *card, *c[12], *msg;
    lv_timer_t *t;
    int kind, w, h, n, a, b;
    int board[9], seen[12], face[12];
    uint32_t t0, best;
    uint32_t accent, text;
};
static game_t *GAMES[8];
static int nGAMES;

static void game_timer(game_t *g, lv_timer_cb_t cb, int ms, int repeat) {
    if (g->t) lv_timer_delete(g->t);
    g->t = lv_timer_create(cb, ms, g);
    lv_timer_set_repeat_count(g->t, repeat);
}

/* dice */
static const int PIPS[7] = { 0, 0x010, 0x101, 0x111, 0x145, 0x155, 0x16D };
static void dice_show(game_t *g, int v) {
    for (int i = 0; i < 9; i++) {
        if (PIPS[v] >> i & 1) lv_obj_remove_flag(g->c[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(g->c[i], LV_OBJ_FLAG_HIDDEN);
    }
}
static void dice_step(lv_timer_t *t) {
    game_t *g = lv_timer_get_user_data(t);
    g->n++;
    dice_show(g, 1 + rnd(6));
    sound_play(SOUND_TICK);
    if (g->n >= 9) { g->t = NULL; dice_show(g, g->a = 1 + rnd(6)); sound_play(SOUND_CLICK); }
}
static void dice_click(lv_event_t *e) {
    game_t *g = lv_event_get_user_data(e);
    g->n = 0;
    game_timer(g, dice_step, 70, 9);
}

/* coin */
static void coin_set(game_t *g, int heads) {
    lv_label_set_text(g->msg, heads ? "KOP" : "MUNT");
    lv_obj_center(g->msg);
}
static void coin_step(lv_timer_t *t) {
    game_t *g = lv_timer_get_user_data(t);
    g->n++;
    int w = g->w < g->h ? g->w : g->h;
    int d = w * 7 / 10;
    int phase = g->n % 4;                                  /* squash the coin to look like it spins */
    lv_obj_set_width(g->c[0], phase == 1 || phase == 3 ? d / 4 : d);
    lv_obj_center(g->c[0]);
    coin_set(g, g->n % 2);
    sound_play(SOUND_TICK);
    if (g->n >= 11) { g->t = NULL; lv_obj_set_width(g->c[0], d); lv_obj_center(g->c[0]); coin_set(g, g->a = rnd(2)); sound_play(SOUND_CLICK); }
}
static void coin_click(lv_event_t *e) {
    game_t *g = lv_event_get_user_data(e);
    g->n = 0;
    game_timer(g, coin_step, 90, 11);
}

/* reaction time */
static void react_paint(game_t *g, uint32_t bg, const char *a, const char *b) {
    lv_obj_set_style_bg_color(g->card, lv_color_hex(bg), 0);
    lv_label_set_text(g->msg, a);
    lv_label_set_text(g->c[0], b);
    lv_obj_set_width(g->c[0], g->w - 20);
    lv_label_set_long_mode(g->c[0], LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(g->c[0], LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(g->msg);
    lv_obj_align(g->c[0], LV_ALIGN_BOTTOM_MID, 0, -14);
}
static void react_go(lv_timer_t *t) {
    game_t *g = lv_timer_get_user_data(t);
    g->t = NULL; g->n = 2; g->t0 = tick_ms();
    react_paint(g, 0x16a34a, "NU!", "tik!");
    sound_play(SOUND_TAB);
}
static void react_click(lv_event_t *e) {
    game_t *g = lv_event_get_user_data(e);
    char s[64];
    if (g->n == 1) {                                       /* too early */
        if (g->t) { lv_timer_delete(g->t); g->t = NULL; }
        g->n = 0;
        react_paint(g, 0xb91c1c, "Te vroeg!", "tik om opnieuw te proberen");
    } else if (g->n == 2) {
        uint32_t ms = tick_ms() - g->t0;
        if (!g->best || ms < g->best) g->best = ms;
        g->n = 0;
        snprintf(s, sizeof s, "%u ms", (unsigned)ms);
        char b[64];
        snprintf(b, sizeof b, "beste: %u ms - tik om opnieuw", (unsigned)g->best);
        react_paint(g, 0x1d4ed8, s, b);
        sound_play(SOUND_CLICK);
    } else {
        g->n = 1;
        react_paint(g, 0xb91c1c, "Wacht...", "tik als het groen wordt");
        game_timer(g, react_go, 1200 + rnd(3500), 1);
    }
}

/* tic tac toe */
static const int LINES[8][3] = { {0,1,2},{3,4,5},{6,7,8},{0,3,6},{1,4,7},{2,5,8},{0,4,8},{2,4,6} };
static int ttt_winner(game_t *g) {
    for (int i = 0; i < 8; i++) {
        int a = g->board[LINES[i][0]];
        if (a && a == g->board[LINES[i][1]] && a == g->board[LINES[i][2]]) return a;
    }
    for (int i = 0; i < 9; i++) if (!g->board[i]) return 0;
    return 3;
}
static int ttt_find(game_t *g, int who) {
    for (int i = 0; i < 8; i++) {
        int n = 0, e = -1;
        for (int k = 0; k < 3; k++) { int v = g->board[LINES[i][k]]; if (v == who) n++; else if (!v) e = LINES[i][k]; }
        if (n == 2 && e >= 0) return e;
    }
    return -1;
}
static void ttt_draw(game_t *g) {
    for (int i = 0; i < 9; i++) lv_label_set_text(lv_obj_get_child(g->c[i], 0), g->board[i] == 1 ? "X" : g->board[i] == 2 ? "O" : "");
}
static void ttt_click(lv_event_t *e) {
    game_t *g = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_target_obj(e);
    int cell = -1;
    for (int i = 0; i < 9; i++) if (g->c[i] == t) cell = i;
    if (cell < 0) return;
    if (g->n) {                                            /* finished: start again */
        memset(g->board, 0, sizeof g->board); g->n = 0;
        lv_obj_add_flag(g->msg, LV_OBJ_FLAG_HIDDEN); ttt_draw(g); return;
    }
    if (g->board[cell]) return;
    g->board[cell] = 1;
    sound_play(SOUND_CLICK);
    int w = ttt_winner(g);
    if (!w) {
        int m = ttt_find(g, 2);
        if (m < 0) m = ttt_find(g, 1);
        if (m < 0 && !g->board[4]) m = 4;
        if (m < 0) { int c[4] = {0,2,6,8}, s = rnd(4); for (int k = 0; k < 4 && m < 0; k++) if (!g->board[c[(s + k) % 4]]) m = c[(s + k) % 4]; }
        if (m < 0) for (int k = 0; k < 9 && m < 0; k++) if (!g->board[k]) m = k;
        if (m >= 0) g->board[m] = 2;
        w = ttt_winner(g);
    }
    ttt_draw(g);
    if (w) {
        g->n = 1;
        lv_label_set_text(g->msg, w == 1 ? "Jij wint! (tik voor nieuw spel)" : w == 2 ? "Computer wint (tik voor nieuw spel)" : "Gelijkspel (tik voor nieuw spel)");
        lv_obj_remove_flag(g->msg, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(g->msg, LV_ALIGN_BOTTOM_MID, 0, -4);
    }
}

/* memory */
static const char *FACES[6] = { LV_SYMBOL_AUDIO, LV_SYMBOL_VIDEO, LV_SYMBOL_HOME, LV_SYMBOL_SETTINGS, LV_SYMBOL_BELL, LV_SYMBOL_EYE_OPEN };
static void mem_paint(game_t *g, int i) {
    int open = g->seen[i];
    lv_label_set_text(lv_obj_get_child(g->c[i], 0), open ? FACES[g->face[i]] : "?");
    lv_obj_set_style_bg_color(g->c[i], lv_color_hex(open == 2 ? 0x15803d : open == 1 ? g->accent : 0x3f3f46), 0);
}
static void mem_hide(lv_timer_t *t) {
    game_t *g = lv_timer_get_user_data(t);
    g->t = NULL;
    for (int i = 0; i < 12; i++) if (g->seen[i] == 1) { g->seen[i] = 0; mem_paint(g, i); }
    g->a = -1;
}
static void mem_click(lv_event_t *e) {
    game_t *g = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_target_obj(e);
    int i = -1;
    for (int k = 0; k < 12; k++) if (g->c[k] == t) i = k;
    if (i < 0 || g->t) return;
    if (g->n < 0) {                                        /* finished: new game */
        for (int k = 0; k < 12; k++) { g->face[k] = k / 2; g->seen[k] = 0; }
        for (int k = 11; k > 0; k--) { int j = rnd(k + 1), x = g->face[k]; g->face[k] = g->face[j]; g->face[j] = x; }
        g->n = 0; g->a = -1; g->b = 0;
        for (int k = 0; k < 12; k++) mem_paint(g, k);
        lv_label_set_text(g->msg, "Memory"); return;
    }
    if (g->seen[i]) return;
    g->seen[i] = 1; mem_paint(g, i);
    sound_play(SOUND_TICK);
    if (g->a < 0) { g->a = i; return; }
    g->b++;
    if (g->face[g->a] == g->face[i]) {
        g->seen[g->a] = g->seen[i] = 2; mem_paint(g, g->a); mem_paint(g, i); g->a = -1;
        int done = 1; for (int k = 0; k < 12; k++) if (g->seen[k] != 2) done = 0;
        sound_play(SOUND_CLICK);
        if (done) { char s[64]; snprintf(s, sizeof s, "Gelukt in %d zetten! Tik voor een nieuw spel", g->b); lv_label_set_text(g->msg, s); g->n = -1; }
    } else {
        game_timer(g, mem_hide, 800, 1);
    }
}

void extras_game(lv_obj_t *card, const char *kind, int w, int h, uint32_t accent, uint32_t text) {
    if (nGAMES >= 8) return;
    static int seeded;
    if (!seeded) { srand(tick_ms()); seeded = 1; }
    game_t *g = calloc(1, sizeof *g);
    GAMES[nGAMES++] = g;
    g->card = card; g->w = w; g->h = h; g->accent = accent; g->text = text; g->a = -1;
    int m = imin(w, h);
    if (!strcmp(kind, "dice")) {
        g->kind = 1;
        int s = m * 7 / 10, cell = s / 3, dot = imax(6, cell / 2 - 2);
        lv_obj_t *face = shape(card, s, s, s / 6, 0xf4f4f5, 255);
        lv_obj_center(face);
        for (int i = 0; i < 9; i++) {
            g->c[i] = shape(face, dot, dot, dot, 0x18181b, 255);
            lv_obj_set_pos(g->c[i], (i % 3) * cell + (cell - dot) / 2 + (s - cell * 3) / 2, (i / 3) * cell + (cell - dot) / 2 + (s - cell * 3) / 2);
        }
        g->a = 1 + rnd(6);
        dice_show(g, g->a);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(card, dice_click, LV_EVENT_CLICKED, g);
    } else if (!strcmp(kind, "coin")) {
        g->kind = 2;
        int d = m * 7 / 10;
        g->c[0] = shape(card, d, d, d, 0xeab308, 255);
        lv_obj_center(g->c[0]);
        lv_obj_set_style_border_width(g->c[0], 6, 0);
        lv_obj_set_style_border_color(g->c[0], lv_color_hex(0xca8a04), 0);
        g->msg = label(g->c[0], "KOP", d > 140 ? &lv_font_montserrat_28 : &lv_font_montserrat_20, 0x422006);
        lv_obj_center(g->msg);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(card, coin_click, LV_EVENT_CLICKED, g);
    } else if (!strcmp(kind, "reaction")) {
        g->kind = 3;
        g->msg = label(card, "", h > 150 ? &lv_font_montserrat_48 : &lv_font_montserrat_28, 0xffffff);
        g->c[0] = label(card, "", &lv_font_montserrat_16, 0xe4e4e7);
        react_paint(g, 0x1d4ed8, "Reactietest", "tik om te starten");
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(card, react_click, LV_EVENT_CLICKED, g);
    } else if (!strcmp(kind, "tictactoe")) {
        g->kind = 4;
        int cs = (imin(w, h - 24) - 16) / 3, ox = (w - cs * 3) / 2, oy = 8;
        for (int i = 0; i < 9; i++) {
            g->c[i] = lv_button_create(card);
            lv_obj_set_style_border_width(g->c[i], 0, 0);
            lv_obj_set_style_shadow_width(g->c[i], 0, 0);
            lv_obj_set_style_radius(g->c[i], 10, 0);
            lv_obj_set_style_bg_color(g->c[i], lv_color_hex(0x3f3f46), 0);
            lv_obj_set_size(g->c[i], cs - 6, cs - 6);
            lv_obj_set_pos(g->c[i], ox + (i % 3) * cs + 3, oy + (i / 3) * cs + 3);
            lv_obj_t *l = label(g->c[i], "", cs > 70 ? &lv_font_montserrat_48 : &lv_font_montserrat_28, i % 2 ? accent : text);
            lv_obj_center(l);
            lv_obj_add_event_cb(g->c[i], ttt_click, LV_EVENT_CLICKED, g);
        }
        g->msg = label(card, "", &lv_font_montserrat_16, text);
        lv_obj_add_flag(g->msg, LV_OBJ_FLAG_HIDDEN);
    } else if (!strcmp(kind, "memory")) {
        g->kind = 5;
        int cw = (w - 16) / 4, ch = (h - 36) / 3;
        for (int k = 0; k < 12; k++) g->face[k] = k / 2;
        for (int k = 11; k > 0; k--) { int j = rnd(k + 1), x = g->face[k]; g->face[k] = g->face[j]; g->face[j] = x; }
        for (int i = 0; i < 12; i++) {
            g->c[i] = lv_button_create(card);
            lv_obj_set_style_border_width(g->c[i], 0, 0);
            lv_obj_set_style_shadow_width(g->c[i], 0, 0);
            lv_obj_set_style_radius(g->c[i], 10, 0);
            lv_obj_set_size(g->c[i], cw - 6, ch - 6);
            lv_obj_set_pos(g->c[i], 8 + (i % 4) * cw + 3, 28 + (i / 4) * ch + 3);
            lv_obj_t *l = label(g->c[i], "?", cw > 90 ? &lv_font_montserrat_28 : &lv_font_montserrat_20, 0xffffff);
            lv_obj_center(l);
            lv_obj_add_event_cb(g->c[i], mem_click, LV_EVENT_CLICKED, g);
            mem_paint(g, i);
        }
        g->msg = label(card, "Memory", &lv_font_montserrat_16, text);
        lv_obj_align(g->msg, LV_ALIGN_TOP_MID, 0, 6);
    }
}

/* ------------------------------------------------------- PC screen mirror */

#ifndef _WIN32
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct {
    lv_obj_t *card, *img, *info;
    lv_image_dsc_t dsc;
    uint8_t *buf[2];
    int show, w, h, fps, mon, fd;
    size_t have;
    uint8_t hdr[12];
    int hdrn, rx, ry, rw, rh, x0, y0, quiet;   /* rx..rh: where the monitor sits in the picture */
    uint32_t last_try, t0, frames;
    uint8_t *part; int pmode, prow, pn; size_t plen, phave;   /* partial frames: only the rows that changed */
    int port, tl, tn; char req[720], txt[200];   /* camera: other port, own request line, status text from the daemon */
} mirror_t;
static mirror_t *MR[8];
static int nMR;

static void mr_close(mirror_t *m) {
    if (m->fd >= 0) close(m->fd);
    m->fd = -1; m->have = 0; m->hdrn = 0; m->pmode = 0;
}

static void mr_open(mirror_t *m) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return;
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(m->port ? m->port : getenv("TABDECK_MIRROR_PORT") ? atoi(getenv("TABDECK_MIRROR_PORT")) : 8790);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) { close(fd); return; }
    char req[720];
    int n = m->port ? snprintf(req, sizeof req, "%s", m->req) : snprintf(req, sizeof req, "MIRROR %d %d %d %d P\n", m->w, m->h, m->fps, m->mon);
    if (send(fd, req, n, 0) != n) { close(fd); return; }
    int big = 1 << 20;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &big, sizeof big);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    m->fd = fd; m->have = 0; m->hdrn = 0; m->t0 = tick_ms(); m->frames = 0;
}

static void mr_tick(mirror_t *m) {
    size_t size = (size_t)m->w * m->h * 2;
    if (!visible(m->card)) { if (m->fd >= 0) mr_close(m); return; }
    if (m->fd < 0) {
        if (tick_ms() - m->last_try < 1500) return;
        m->last_try = tick_ms();
        mr_open(m);
        if (m->fd < 0) return;
    }
    int back = 1 - m->show;
    for (int round = 0; round < 64; round++) {
        ssize_t n;
        if (m->hdrn < 12) {
            n = recv(m->fd, m->hdr + m->hdrn, 12 - m->hdrn, 0);
            if (n > 0) {
                m->hdrn += (int)n;
                if (m->hdrn == 12) {
                    uint32_t len; uint16_t r[4];
                    memcpy(&len, m->hdr, 4); memcpy(r, m->hdr + 4, 8);
                    if (len & 0x80000000u) { m->tl = (int)(len & 0xffff); if (m->tl > (int)sizeof m->txt - 1) m->tl = sizeof m->txt - 1; m->tn = 0; if (m->tl == 0) m->hdrn = 0; continue; }
                    if (len & 0x40000000u) {                     /* partial picture: rows prow .. prow + pn */
                        size_t pl = len & 0x3fffffffu;
                        if (!r[1] || r[0] + r[1] > m->h || pl != (size_t)r[1] * m->w * 2) { mr_close(m); return; }
                        m->prow = r[0]; m->pn = r[1]; m->plen = pl; m->phave = 0; m->pmode = 1;
                        continue;
                    }
                    if (len != size) { mr_close(m); return; }
                    m->rx = r[0]; m->ry = r[1]; m->rw = r[2]; m->rh = r[3];
                }
                continue;
            }
        } else if (m->tl > 0) {                              /* status text from the camera daemon */
            n = recv(m->fd, m->txt + m->tn, m->tl - m->tn, 0);
            if (n > 0) {
                m->tn += (int)n;
                if (m->tn == m->tl) { m->txt[m->tl] = 0; lv_label_set_text(m->info, m->txt); m->tl = 0; m->tn = 0; m->hdrn = 0; }
                continue;
            }
        } else if (m->pmode) {
            n = recv(m->fd, m->part + m->phave, m->plen - m->phave, 0);
            if (n > 0) {
                m->phave += (size_t)n;
                if (m->phave == m->plen) {
                    memcpy(m->buf[m->show] + (size_t)m->prow * m->w * 2, m->part, m->plen);
                    lv_image_cache_drop(&m->dsc);
                    lv_area_t o; lv_obj_get_coords(m->img, &o);               /* invalidate wants screen coordinates */
                    lv_area_t a = { o.x1, o.y1 + m->prow, o.x2, o.y1 + m->prow + m->pn - 1 };
                    lv_obj_invalidate_area(m->img, &a);
                    m->pmode = 0; m->hdrn = 0; m->frames++;
                    { uint32_t dt = tick_ms() - m->t0; if (dt > 1500) { if (!m->quiet && !m->port) { unsigned f = (unsigned)(m->frames * 1000 / dt); if (f) lv_label_set_text_fmt(m->info, "%u fps", f); else lv_label_set_text(m->info, "stilstaand beeld"); } m->t0 = tick_ms(); m->frames = 0; } }
                }
                continue;
            }
        } else {
            n = recv(m->fd, m->buf[back] + m->have, size - m->have, 0);
            if (n > 0) {
                m->have += (size_t)n;
                if (m->have == size) {                      /* whole frame: show it */
                    m->show = back; back = 1 - back;
                    m->have = 0; m->hdrn = 0; m->frames++;
                    m->dsc.data = m->buf[m->show];
                    lv_image_cache_drop(&m->dsc);
                    lv_obj_invalidate(m->img);
                    uint32_t dt = tick_ms() - m->t0;
                    if (m->port && m->frames == 1 && m->info) lv_label_set_text(m->info, "");
                    if (dt > 1500) { if (!m->quiet && !m->port) { unsigned f = (unsigned)(m->frames * 1000 / dt); if (f) lv_label_set_text_fmt(m->info, "%u fps", f); else lv_label_set_text(m->info, "stilstaand beeld"); } m->t0 = tick_ms(); m->frames = 0; }
                }
                continue;
            }
        }
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) mr_close(m);
        return;
    }
}

/* Where the monitor sits inside a mirror picture, in card pixels (0 if no frame yet). */
int extras_mirror_rect(lv_obj_t *card, int *x, int *y, int *w, int *h) {
    for (int i = 0; i < nMR; i++) if (MR[i]->card == card && MR[i]->rw > 0) {
        *x = MR[i]->x0 + MR[i]->rx; *y = MR[i]->y0 + MR[i]->ry; *w = MR[i]->rw; *h = MR[i]->rh;
        return 1;
    }
    return 0;
}

static mirror_t *mirror_make(lv_obj_t *card, int x0, int y0, int w, int h, int monitor, int fps, int quiet) {
    if (nMR >= 8 || w < 64 || h < 64) return NULL;
    mirror_t *m = calloc(1, sizeof *m);
    MR[nMR++] = m;
    m->card = card; m->fd = -1; m->w = w; m->h = h; m->x0 = x0; m->y0 = y0; m->quiet = quiet; m->mon = monitor < 1 ? 1 : monitor; m->fps = fps < 1 ? 15 : fps > 60 ? 60 : fps;
    m->part = malloc((size_t)w * h * 2);
    m->buf[0] = calloc(1, (size_t)w * h * 2); m->buf[1] = calloc(1, (size_t)w * h * 2);
    m->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    m->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    m->dsc.header.w = w; m->dsc.header.h = h; m->dsc.header.stride = w * 2;
    m->dsc.data_size = (uint32_t)w * h * 2;
    m->dsc.data = m->buf[0];
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_set_style_clip_corner(card, true, 0);
    m->img = lv_image_create(card);
    lv_image_set_src(m->img, &m->dsc);
    lv_obj_set_pos(m->img, x0, y0);
    lv_obj_remove_flag(m->img, LV_OBJ_FLAG_CLICKABLE);
    m->info = label(card, quiet ? "" : "tweede scherm wordt gestart...", &lv_font_montserrat_16, 0x9ca3af);
    lv_obj_align(m->info, LV_ALIGN_TOP_RIGHT, -8, 6);
    return m;
}
void extras_mirror_at(lv_obj_t *card, int x0, int y0, int w, int h, int monitor, int fps, int quiet) { mirror_make(card, x0, y0, w, h, monitor, fps, quiet); }

/* Thermal camera (Lahoux): the daemon on 127.0.0.1:8793 joins the camera's Wi-Fi and decodes its stream. */
void extras_camera(lv_obj_t *card, int w, int h, const char *ssid, const char *pass, const char *url, int fps) {
    mirror_t *m = mirror_make(card, 0, 0, w, h, 1, fps, 0); if (!m) return;
    m->port = 8793;
    snprintf(m->req, sizeof m->req, "CAM\t%d\t%d\t%d\t%s\t%s\t%s\n", w, h, m->fps, ssid, pass, url);
    lv_label_set_text(m->info, "camera wordt gestart...");
    lv_obj_align(m->info, LV_ALIGN_TOP_LEFT, 12, 8);
}

/* The tablet's own camera (tabcamd on 127.0.0.1:8795): front or rear, optionally mirrored like a mirror. */
void extras_selfcam(lv_obj_t *card, int w, int h, int rear, int mirror, int fps) {
    mirror_t *m = mirror_make(card, 0, 0, w, h, 1, fps, 0); if (!m) return;
    m->port = 8795;
    snprintf(m->req, sizeof m->req, "SELF\t%d\t%d\t%d\t%s\t%d\n", w, h, m->fps, rear ? "rear" : "front", mirror ? 1 : 0);
    lv_label_set_text(m->info, "camera wordt gestart...");
    lv_obj_align(m->info, LV_ALIGN_TOP_LEFT, 12, 8);
}

void extras_mirror(lv_obj_t *card, int w, int h, int monitor, int fps) { extras_mirror_at(card, 0, 0, w, h, monitor, fps, 0); }

static void mirror_tick(void) { for (int i = 0; i < nMR; i++) mr_tick(MR[i]); }
static void mirror_reset(void) {
    for (int i = 0; i < nMR; i++) { mr_close(MR[i]); free(MR[i]->buf[0]); free(MR[i]->buf[1]); free(MR[i]->part); free(MR[i]); MR[i] = NULL; }
    nMR = 0;
}
#else
void extras_camera(lv_obj_t *card, int w, int h, const char *ssid, const char *pass, const char *url, int fps) { (void)card; (void)w; (void)h; (void)ssid; (void)pass; (void)url; (void)fps; }
void extras_selfcam(lv_obj_t *card, int w, int h, int rear, int mirror, int fps) { (void)card; (void)w; (void)h; (void)rear; (void)mirror; (void)fps; }
void extras_mirror(lv_obj_t *card, int w, int h, int monitor, int fps) { (void)card; (void)w; (void)h; (void)monitor; (void)fps; }
void extras_mirror_at(lv_obj_t *card, int x0, int y0, int w, int h, int monitor, int fps, int quiet) { (void)card; (void)x0; (void)y0; (void)w; (void)h; (void)monitor; (void)fps; (void)quiet; }
int extras_mirror_rect(lv_obj_t *card, int *x, int *y, int *w, int *h) { (void)card; (void)x; (void)y; (void)w; (void)h; return 0; }
static void mirror_tick(void) {}
static void mirror_reset(void) {}
#endif

/* ------------------------------------------------------- world map + planes */

typedef struct {
    lv_obj_t *card, *info;
    char prefix[40];
    lv_image_dsc_t dsc;
    uint16_t *land, *view;
    int w, h, have;
    double lat0, lon0, rad;
    char planes_sig[32];
    int nplanes;
} map_t;
static map_t *MP[2];
static int nMP;

#define C565(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))

static void mp_ring(map_t *m, int n, const int16_t *pts, double k, double cx, uint16_t col) {
    double lat0 = m->lat0, lon0 = m->lon0, c = cos(lat0 * M_PI / 180.0);
    double *px = malloc(sizeof(double) * 2 * n), *xs = malloc(sizeof(double) * (n + 1));
    if (!px || !xs) { free(px); free(xs); return; }
    double ymin = 1e9, ymax = -1e9;
    for (int i = 0; i < n; i++) {
        px[2 * i] = cx + (pts[2 * i] / 100.0 - lon0) * c * k;
        px[2 * i + 1] = m->h / 2.0 - (pts[2 * i + 1] / 100.0 - lat0) * k;
        if (px[2 * i + 1] < ymin) ymin = px[2 * i + 1];
        if (px[2 * i + 1] > ymax) ymax = px[2 * i + 1];
    }
    int y0 = ymin < 0 ? 0 : (int)ymin, y1 = ymax >= m->h ? m->h - 1 : (int)ymax;
    for (int y = y0; y <= y1; y++) {
        double yc = y + 0.5; int cnt = 0;
        for (int i = 0, j = n - 1; i < n; j = i++) {
            double ya = px[2 * j + 1], yb = px[2 * i + 1];
            if ((ya <= yc && yb > yc) || (yb <= yc && ya > yc)) {
                double x = px[2 * j] + (yc - ya) / (yb - ya) * (px[2 * i] - px[2 * j]);
                int p = cnt++;
                while (p > 0 && xs[p - 1] > x) { xs[p] = xs[p - 1]; p--; }
                xs[p] = x;
            }
        }
        for (int i = 0; i + 1 < cnt; i += 2) {
            int a = (int)(xs[i] + 0.5), b = (int)(xs[i + 1] + 0.5);
            if (a < 0) a = 0;
            if (b > m->w) b = m->w;
            for (int x = a; x < b; x++) m->land[y * m->w + x] = col;
        }
    }
    free(px); free(xs);
}

static void mp_dot(map_t *m, int x, int y, int r, uint16_t col) {
    for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++) {
        int xx = x + dx, yy = y + dy;
        if (dx * dx + dy * dy <= r * r + 1 && xx >= 0 && yy >= 0 && xx < m->w && yy < m->h) m->view[yy * m->w + xx] = col;
    }
}

static void mp_base(map_t *m) {
    double rdeg = m->rad / 60.0;
    double k = (m->w < m->h ? m->w : m->h) / (2.0 * rdeg * 1.12);
    for (int i = 0; i < m->w * m->h; i++) m->land[i] = C565(14, 30, 52);
    const int16_t *p = LAND;
    for (int r = 0; r < LAND_RINGS; r++) {
        int hole = p[0], n = p[1];
        mp_ring(m, n, p + 2, k, m->w / 2.0, hole ? C565(14, 30, 52) : C565(44, 66, 54));
        p += 2 + 2 * n;
    }
    /* range ring: this is how far the data reaches */
    double c = cos(m->lat0 * M_PI / 180.0); (void)c;
    int R = (int)(rdeg * k);
    for (int a = 0; a < 720; a++) {
        double t = a * M_PI / 360.0;
        int x = m->w / 2 + (int)(R * cos(t)), y = m->h / 2 + (int)(R * sin(t));
        if (x >= 0 && y >= 0 && x < m->w && y < m->h) m->land[y * m->w + x] = C565(90, 120, 160);
    }
    m->have = 1;
}

static void mp_planes(map_t *m, const char *s) {
    memcpy(m->view, m->land, (size_t)m->w * m->h * 2);
    double rdeg = m->rad / 60.0, k = (m->w < m->h ? m->w : m->h) / (2.0 * rdeg * 1.12), c = cos(m->lat0 * M_PI / 180.0);
    int n = 0;
    while (*s) {
        double lat, lon; int trk;
        if (sscanf(s, "%lf,%lf,%d", &lat, &lon, &trk) != 3) break;
        int x = (int)(m->w / 2.0 + (lon - m->lon0) * c * k), y = (int)(m->h / 2.0 - (lat - m->lat0) * k);
        mp_dot(m, x, y, 3, C565(255, 204, 0));
        if (trk >= 0) {                                 /* short tail pointing the way it flies */
            double t = trk * M_PI / 180.0;
            for (int i = 4; i < 13; i++) mp_dot(m, x + (int)(sin(t) * i), y - (int)(cos(t) * i), 1, C565(255, 204, 0));
        }
        n++;
        const char *nx = strchr(s, ';');
        if (!nx) break;
        s = nx + 1;
    }
    m->nplanes = n;
    lv_image_cache_drop(&m->dsc);
    lv_obj_invalidate(m->card);
}

void extras_worldmap(lv_obj_t *card, int w, int h, const char *prefix) {
    if (nMP >= 2 || w < 100 || h < 100) return;
    map_t *m = calloc(1, sizeof *m);
    MP[nMP++] = m;
    m->card = card; m->w = w; m->h = h;
    snprintf(m->prefix, sizeof m->prefix, "%s", prefix);
    m->land = calloc((size_t)w * h, 2); m->view = calloc((size_t)w * h, 2);
    if (!m->land || !m->view) return;
    m->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    m->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    m->dsc.header.w = w; m->dsc.header.h = h; m->dsc.header.stride = w * 2;
    m->dsc.data_size = (uint32_t)w * h * 2;
    m->dsc.data = (const uint8_t *)m->view;
    for (int i = 0; i < w * h; i++) m->view[i] = C565(14, 30, 52);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_set_style_clip_corner(card, true, 0);
    lv_obj_t *img = lv_image_create(card);
    lv_image_set_src(img, &m->dsc);
    lv_obj_set_pos(img, 0, 0);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE);
    m->info = label(card, "kaart wordt geladen...", &lv_font_montserrat_16, 0xffffff);
    lv_obj_set_style_bg_color(m->info, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(m->info, 130, 0);
    lv_obj_set_style_pad_all(m->info, 6, 0);
    lv_obj_align(m->info, LV_ALIGN_TOP_LEFT, 8, 8);
}

static void map_values(cJSON *values) {
    for (int i = 0; i < nMP; i++) {
        map_t *m = MP[i];
        if (!m->land) continue;
        double lat = vdbl(values, m->prefix, "lat", 1000), lon = vdbl(values, m->prefix, "lon", 0), r = vdbl(values, m->prefix, "r", 150);
        if (lat > 900) continue;                         /* no data yet */
        if (!m->have || lat != m->lat0 || lon != m->lon0 || r != m->rad) {
            m->lat0 = lat; m->lon0 = lon; m->rad = r < 10 ? 10 : r;
            mp_base(m); m->planes_sig[0] = 0;
        }
        const char *pl = vstr(values, m->prefix, "planes", "");
        char sig[32]; snprintf(sig, sizeof sig, "%zu:%u", strlen(pl), (unsigned)(strlen(pl) > 8 ? (unsigned char)pl[strlen(pl) / 2] * 977u + (unsigned char)pl[strlen(pl) - 3] : 0));
        if (strcmp(sig, m->planes_sig)) { snprintf(m->planes_sig, sizeof m->planes_sig, "%s", sig); mp_planes(m, pl); }
        lv_label_set_text_fmt(m->info, "%d vliegtuigen  %s", m->nplanes, vstr(values, m->prefix, "status", ""));
    }
}
static void map_reset(void) {
    for (int i = 0; i < nMP; i++) { free(MP[i]->land); free(MP[i]->view); free(MP[i]); MP[i] = NULL; }
    nMP = 0;
}

/* ------------------------------------------------ music with cover art */

typedef struct {
    lv_obj_t *card, *bg, *cover, *title, *artist, *play;
    char prefix[40];
    lv_image_dsc_t bdsc, cdsc;          /* background and cover, already scaled to size (no GPU scaling) */
    uint16_t *bpx, *cpx;
    int has, w, h, cs;
} music_t;
static music_t *MU[2];
static int nMU;
static uint8_t cover_px[128 * 128 * 2];   /* last cover received, kept across UI rebuilds */
static int cover_has;

static void mu_press(lv_event_t *e) {
    char m[96];
    snprintf(m, sizeof m, "{\"type\":\"action\",\"action\":\"%s\"}", (const char *)lv_event_get_user_data(e));
    ws_send(m);
}

static void mu_button(lv_obj_t *parent, const char *sym, const char *action, int w) {
    lv_obj_t *b = shape(parent, w, 56, 28, 0x000000, 110);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = label(b, sym, &lv_font_montserrat_16, 0xffffff);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, mu_press, LV_EVENT_CLICKED, (void *)action);
}

/* bilinear scale of the 128x128 cover into dst (dw x dh); shade 0..256 darkens */
static void mu_scale(uint16_t *dst, int dw, int dh, int shade) {
    const uint16_t *src = (const uint16_t *)cover_px;
    for (int y = 0; y < dh; y++) {
        int fy = (y * 127 * 256) / (dh > 1 ? dh - 1 : 1), y0 = fy >> 8, y1 = y0 < 127 ? y0 + 1 : y0, wy = fy & 255;
        for (int x = 0; x < dw; x++) {
            int fx = (x * 127 * 256) / (dw > 1 ? dw - 1 : 1), x0 = fx >> 8, x1 = x0 < 127 ? x0 + 1 : x0, wx = fx & 255;
            uint16_t p[4] = { src[y0 * 128 + x0], src[y0 * 128 + x1], src[y1 * 128 + x0], src[y1 * 128 + x1] };
            int wgt[4] = { (256 - wx) * (256 - wy), wx * (256 - wy), (256 - wx) * wy, wx * wy };
            int r = 0, g = 0, bl = 0;
            for (int i = 0; i < 4; i++) { r += (p[i] >> 11) * wgt[i]; g += ((p[i] >> 5) & 63) * wgt[i]; bl += (p[i] & 31) * wgt[i]; }
            r = (r >> 16) * shade >> 8; g = (g >> 16) * shade >> 8; bl = (bl >> 16) * shade >> 8;
            dst[y * dw + x] = (uint16_t)(r << 11 | g << 5 | bl);
        }
    }
}

static void mu_apply(music_t *m) {
    if (m->has) {
        mu_scale(m->bpx, m->w, m->h, 110);
        mu_scale(m->cpx, m->cs, m->cs, 256);
        lv_image_cache_drop(&m->bdsc); lv_image_cache_drop(&m->cdsc);
        lv_obj_remove_flag(m->bg, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(m->cover, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(m->bg); lv_obj_invalidate(m->cover);
    } else {
        lv_obj_add_flag(m->bg, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(m->cover, LV_OBJ_FLAG_HIDDEN);
    }
}

void extras_cover(const char *b64) {
    int n = 0, bits = 0; unsigned acc = 0;
    for (const char *p = b64; *p && *p != '='; p++) {
        int v = *p >= 'A' && *p <= 'Z' ? *p - 'A' : *p >= 'a' && *p <= 'z' ? *p - 'a' + 26
              : *p >= '0' && *p <= '9' ? *p - '0' + 52 : *p == '+' ? 62 : *p == '/' ? 63 : -1;
        if (v < 0) continue;
        acc = acc << 6 | v; bits += 6;
        if (bits >= 8) { bits -= 8; if (n < (int)sizeof cover_px) cover_px[n] = acc >> bits; n++; }
    }
    cover_has = n == (int)sizeof cover_px;
    for (int i = 0; i < nMU; i++) { MU[i]->has = cover_has; mu_apply(MU[i]); }
}

static void mu_image(lv_image_dsc_t *d, uint16_t *px, int w, int h) {
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = LV_COLOR_FORMAT_RGB565;
    d->header.w = w; d->header.h = h; d->header.stride = w * 2;
    d->data_size = (uint32_t)w * h * 2;
    d->data = (const uint8_t *)px;
}

void extras_music(lv_obj_t *card, int w, int h, const char *prefix) {
    if (nMU >= 2 || w < 100 || h < 100) return;
    music_t *m = calloc(1, sizeof *m);
    MU[nMU++] = m;
    m->card = card; m->w = w; m->h = h;
    snprintf(m->prefix, sizeof m->prefix, "%s", prefix);
    m->cs = imin(h - 120, w / 2 - 30);
    if (m->cs < 64) m->cs = 64;
    m->bpx = calloc((size_t)w * h, 2); m->cpx = calloc((size_t)m->cs * m->cs, 2);
    if (!m->bpx || !m->cpx) return;
    mu_image(&m->bdsc, m->bpx, w, h);
    mu_image(&m->cdsc, m->cpx, m->cs, m->cs);
    m->has = cover_has;
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_set_style_clip_corner(card, true, 0);
    m->bg = lv_image_create(card);
    lv_image_set_src(m->bg, &m->bdsc);
    lv_obj_set_pos(m->bg, 0, 0);
    lv_obj_remove_flag(m->bg, LV_OBJ_FLAG_CLICKABLE);
    m->cover = lv_image_create(card);
    lv_image_set_src(m->cover, &m->cdsc);
    lv_obj_set_pos(m->cover, 20, 20);
    int tx = 20 + m->cs + 20, tw = w - tx - 16;
    if (tw < 80) { tx = 16; tw = w - 32; }
    m->title = label(card, "", &lv_font_montserrat_16, 0xffffff);
    lv_label_set_long_mode(m->title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(m->title, tw);
    lv_obj_set_pos(m->title, tx, 24);
    m->artist = label(card, "", &lv_font_montserrat_16, 0xc7c7cc);
    lv_label_set_long_mode(m->artist, LV_LABEL_LONG_DOT);
    lv_obj_set_width(m->artist, tw);
    lv_obj_set_pos(m->artist, tx, 52);
    int bw = imin(70, (tw - 16) / 3);
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(row, 0, 0); lv_obj_set_style_border_width(row, 0, 0); lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_size(row, bw * 3 + 16, 56);
    lv_obj_set_pos(row, tx, h - 76);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 8, 0);
    mu_button(row, LV_SYMBOL_PREV, "keys:media_prev", bw);
    mu_button(row, LV_SYMBOL_PLAY, "keys:media_play", bw);
    m->play = lv_obj_get_child(lv_obj_get_child(row, 1), 0);
    mu_button(row, LV_SYMBOL_NEXT, "keys:media_next", bw);
    mu_apply(m);
}

static void music_values(cJSON *values) {
    for (int i = 0; i < nMU; i++) {
        music_t *m = MU[i];
        lv_label_set_text(m->title, vstr(values, m->prefix, "title", "Niets aan het spelen"));
        lv_label_set_text(m->artist, vstr(values, m->prefix, "artist", ""));
        lv_label_set_text(m->play, vnum(values, m->prefix, "playing", 0) ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    }
}
static void music_reset(void) {
    for (int i = 0; i < nMU; i++) { free(MU[i]->bpx); free(MU[i]->cpx); free(MU[i]); MU[i] = NULL; }
    nMU = 0;
}

/* ------------------------------------------------ drawing on the PC screen */

#ifndef _WIN32
static const uint32_t PEN[] = { 0xff3b30, 0xffcc00, 0x34c759, 0x0a84ff, 0xffffff, 0xbf5af2 };
typedef struct { lv_obj_t *card, *msg; uint32_t color; int size, prev_n, was_down, blocked, mon; uint32_t last; } draw_t;
static draw_t *DR;

#define DR_HINT "1 vinger tekent - 2 vingers wissen - houd stil voor een nette vorm"
static void dr_color(lv_event_t *e) {
    if (!DR) return;
    DR->color = PEN[(intptr_t)lv_event_get_user_data(e)];
    lv_label_set_text(DR->msg, DR_HINT);
}
static void dr_size(lv_event_t *e) {
    (void)e;
    if (!DR) return;
    DR->size = DR->size >= 24 ? 4 : DR->size + 8;
}
static void dr_undo(lv_event_t *e) { (void)e; ws_send("{\"type\":\"draw\",\"op\":\"undo\"}"); }
static void dr_clear(lv_event_t *e) { (void)e; ws_send("{\"type\":\"draw\",\"op\":\"clear\"}"); }

static lv_obj_t *dr_button(lv_obj_t *card, const char *text, int w, int h, lv_event_cb_t cb) {
    lv_obj_t *s = shape(card, w, h, 10, 0x3a3a3e, 255);
    lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s, cb, LV_EVENT_CLICKED, NULL);
    label(s, text, &lv_font_montserrat_16, 0xffffff);
    lv_obj_center(lv_obj_get_child(s, 0));
    return s;
}

#define DR_BAR 60
void extras_draw(lv_obj_t *card, int w, int h, int monitor) {
    if (DR) return;
    DR = calloc(1, sizeof *DR);
    DR->card = card; DR->color = PEN[0]; DR->size = 12; DR->mon = monitor < 1 ? 1 : monitor;
    lv_obj_set_style_pad_all(card, 0, 0);
    /* the main monitor as the background, so you see exactly where you draw */
    extras_mirror_at(card, 0, DR_BAR, w, h - DR_BAR, monitor, 20, 1);
    DR->msg = label(card, DR_HINT, &lv_font_montserrat_16, 0xd1d5db);
    lv_obj_set_style_bg_color(DR->msg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(DR->msg, 150, 0);
    lv_obj_align(DR->msg, LV_ALIGN_BOTTOM_MID, 0, -8);
    int bw = imin(44, (w - 300) / 6);
    for (int i = 0; i < 6; i++) {
        lv_obj_t *b = shape(card, bw, bw, bw / 2, PEN[i], 255);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(b, 10 + i * (bw + 8), 8);
        lv_obj_add_event_cb(b, dr_color, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    lv_obj_align(dr_button(card, "dikte", 80, bw, dr_size), LV_ALIGN_TOP_RIGHT, -10, 8);
    lv_obj_align(dr_button(card, "terug", 80, bw, dr_undo), LV_ALIGN_TOP_RIGHT, -100, 8);
    lv_obj_align(dr_button(card, "wis", 70, bw, dr_clear), LV_ALIGN_TOP_RIGHT, -190, 8);
}

static void draw_tick(void) {
    if (!DR) return;
    int xs[10], ys[10], n = 0;
    if (visible(DR->card)) n = device_touches(xs, ys, 10);
    lv_area_t a; lv_obj_get_coords(DR->card, &a);
    int top = a.y1 + DR_BAR;                               /* colour strip is not a drawing area */
    uint32_t now = tick_ms();
    if (n == 0) {
        if (DR->was_down) { ws_send("{\"type\":\"draw\",\"n\":0}"); DR->was_down = 0; }
        DR->prev_n = 0; DR->blocked = 0;
        return;
    }
    if (n >= 2) {                                          /* two (or more) fingers: wipe, once */
        if (DR->prev_n < 2 && !DR->blocked) ws_send("{\"type\":\"draw\",\"op\":\"clear\"}");
        DR->prev_n = n; DR->blocked = 1;
        if (DR->was_down) { ws_send("{\"type\":\"draw\",\"n\":0}"); DR->was_down = 0; }
        return;
    }
    if (DR->blocked || ys[0] < top) { DR->prev_n = 1; return; }
    if (now - DR->last < 12) return;
    DR->last = now;
    int rx, ry, rw, rh;                                    /* the monitor's place inside the picture */
    if (!extras_mirror_rect(DR->card, &rx, &ry, &rw, &rh)) { rx = a.x1; ry = top; rw = a.x2 - a.x1 + 1; rh = a.y2 - top + 1; }
    else { rx += a.x1; ry += a.y1; }
    float fx = (float)(xs[0] - rx) / rw, fy = (float)(ys[0] - ry) / rh;
    if (fx < 0) fx = 0; if (fx > 1) fx = 1; if (fy < 0) fy = 0; if (fy > 1) fy = 1;
    char m[120];
    snprintf(m, sizeof m, "{\"type\":\"draw\",\"n\":1,\"x\":%.4f,\"y\":%.4f,\"c\":\"%06x\",\"s\":%d,\"m\":%d}", fx, fy, (unsigned)DR->color, DR->size, DR->mon);
    ws_send(m);
    DR->prev_n = 1; DR->was_down = 1;
}
static void draw_reset(void) { free(DR); DR = NULL; }
#else
void extras_draw(lv_obj_t *card, int w, int h, int monitor) { (void)card; (void)w; (void)h; (void)monitor; }
static void draw_tick(void) {}
static void draw_reset(void) {}
#endif

/* ------------------------------------------------- Hakim (the living book) */

typedef struct { lv_obj_t *root, *eyeL, *eyeR, *pupL, *pupR, *mouth, *footL, *footR, *zz; int s; } hak_t;

static void hak_build(hak_t *h, lv_obj_t *parent, int s) {
    h->s = s;
    h->root = shape(parent, s, s * 14 / 10, 0, 0, 0);
    lv_obj_set_style_bg_opa(h->root, 0, 0);
    h->footL = shape(h->root, s * 22 / 100, s * 14 / 100, s / 14, 0x4a2410, 255);
    h->footR = shape(h->root, s * 22 / 100, s * 14 / 100, s / 14, 0x4a2410, 255);
    lv_obj_set_pos(h->footL, s * 14 / 100, s * 123 / 100);
    lv_obj_set_pos(h->footR, s * 62 / 100, s * 123 / 100);
    lv_obj_t *body = shape(h->root, s, s * 125 / 100, s / 12, 0x8b4a1f, 255);
    lv_obj_t *spine = shape(body, s * 13 / 100, s * 125 / 100, s / 14, 0x5c2e12, 255);
    lv_obj_t *pages = shape(body, s * 9 / 100, s * 105 / 100, s / 30, 0xfef3c7, 255);
    lv_obj_t *plate = shape(body, s * 50 / 100, s * 9 / 100, s / 20, 0xfacc15, 255);
    lv_obj_set_pos(spine, 0, 0);
    lv_obj_set_pos(pages, s * 91 / 100, s * 10 / 100);
    lv_obj_set_pos(plate, s * 27 / 100, s * 9 / 100);
    int e = s * 24 / 100, p = s * 11 / 100;
    h->eyeL = shape(body, e, e, e, 0xffffff, 255);
    h->eyeR = shape(body, e, e, e, 0xffffff, 255);
    lv_obj_set_pos(h->eyeL, s * 22 / 100, s * 32 / 100);
    lv_obj_set_pos(h->eyeR, s * 54 / 100, s * 32 / 100);
    h->pupL = shape(h->eyeL, p, p, p, 0x111111, 255);
    h->pupR = shape(h->eyeR, p, p, p, 0x111111, 255);
    lv_obj_center(h->pupL); lv_obj_center(h->pupR);
    h->mouth = shape(body, s * 30 / 100, s * 7 / 100, s / 20, 0x2b1408, 255);
    lv_obj_set_pos(h->mouth, s * 35 / 100, s * 78 / 100);
    h->zz = label(h->root, "z", &lv_font_montserrat_20, 0xffffff);
    lv_obj_set_pos(h->zz, s, 0);
    lv_obj_add_flag(h->zz, LV_OBJ_FLAG_HIDDEN);
}

static void hak_eyes(hak_t *h, int open) {                 /* 0 = closed */
    int e = h->s * 24 / 100;
    int eh = open ? e : imax(3, e / 8);
    lv_obj_set_height(h->eyeL, eh); lv_obj_set_height(h->eyeR, eh);
    if (open) { lv_obj_remove_flag(h->pupL, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(h->pupR, LV_OBJ_FLAG_HIDDEN); }
    else { lv_obj_add_flag(h->pupL, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(h->pupR, LV_OBJ_FLAG_HIDDEN); }
    lv_obj_set_y(h->eyeL, h->s * 32 / 100 + (e - eh) / 2); lv_obj_set_y(h->eyeR, h->s * 32 / 100 + (e - eh) / 2);
}

static hak_t HK;
static int hk_on, hk_made, hk_page, SWd = 1280, SHd = 800;
static int hk_size = 100, hk_walk = 1, hk_jump = 1, hk_sleep = 1, hk_react = 1, hk_free;
static int hk_pages[8], hk_npages;
static enum { H_IDLE, H_WALK, H_JUMP, H_SLEEP, H_WAVE } hk_mode;
static int hk_x, hk_y, hk_dir = 1, hk_tx, hk_t, hk_next;
static uint32_t hk_last, hk_blink;
static lv_obj_t *hk_parent;

static int hv_mode;
static int hk_visible_here(void) {
    if (!hk_on || hv_mode) return 0;                       /* the talking one is on screen */
    if (!hk_npages) return 1;
    for (int i = 0; i < hk_npages; i++) if (hk_pages[i] == hk_page) return 1;
    return 0;
}
static int hk_floor(void) { return hk_free ? SHd / 2 : SHd - HK.s * 14 / 10 - HK.s * 3 / 100 - 4; }

static void hk_choose(void) {
    int r = rnd(100);
    hk_t = 0;
    hk_next = 60 + rnd(150);
    if (hk_sleep && r < 14) { hk_mode = H_SLEEP; hk_next = 200 + rnd(200); hak_eyes(&HK, 0); lv_obj_remove_flag(HK.zz, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_add_flag(HK.zz, LV_OBJ_FLAG_HIDDEN);
    hak_eyes(&HK, 1);
    if (hk_walk && r < 62) { hk_mode = H_WALK; hk_tx = rnd(SWd - HK.s); hk_next = 400; }
    else if (hk_jump && r < 80) hk_mode = H_JUMP;
    else if (r < 92) { hk_mode = H_WAVE; hk_next = 50; }
    else hk_mode = H_IDLE;
}

static void hk_apply_config(void) {
    if (!hk_made) return;
    lv_obj_set_pos(HK.root, hk_x, hk_y);
    if (hk_visible_here()) lv_obj_remove_flag(HK.root, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(HK.root, LV_OBJ_FLAG_HIDDEN);
}

static void hk_click(lv_event_t *e) {
    (void)e;
    if (hk_mode == H_SLEEP) { hak_eyes(&HK, 1); lv_obj_add_flag(HK.zz, LV_OBJ_FLAG_HIDDEN); }
    hk_mode = H_JUMP; hk_t = 0; hk_next = 40;
    sound_play(SOUND_CLICK);
}

void extras_poke(void) {
    if (!hk_on || !hk_react || !hk_made || !hk_visible_here() || hk_mode == H_SLEEP) return;
    hk_mode = H_JUMP; hk_t = 0; hk_next = 40;
}

static void hk_tick(void) {
    uint32_t now = tick_ms();
    if (now - hk_last < 33) return;
    hk_last = now;
    if (!hk_visible_here()) return;
    int fl = hk_floor();
    hk_t++;
    if (hk_t >= hk_next) hk_choose();
    int dy = 0;
    switch (hk_mode) {
    case H_WALK: {
        int sp = imax(2, HK.s / 25);
        hk_dir = hk_tx > hk_x ? 1 : -1;
        if (abs(hk_tx - hk_x) <= sp) { hk_mode = H_IDLE; hk_t = 0; hk_next = 30 + rnd(60); }
        else hk_x += hk_dir * sp;
        dy = ((hk_t / 3) % 2) ? -HK.s / 25 : 0;
        lv_obj_set_y(HK.footL, HK.s * 123 / 100 + ((hk_t / 3) % 2 ? -HK.s / 12 : 0));
        lv_obj_set_y(HK.footR, HK.s * 123 / 100 + ((hk_t / 3) % 2 ? 0 : -HK.s / 12));
        if (hk_free && rnd(40) == 0) hk_y = imax(60, imin(SHd - HK.s * 2, hk_y + rnd(61) - 30));
        break; }
    case H_JUMP: {
        int tt = hk_t * 33 / 10;                           /* 0..~300 */
        int jump = HK.s * 8 / 10;
        dy = -(jump * 4 * tt * (300 - tt)) / (300 * 300);
        if (tt >= 300) { hk_mode = H_IDLE; hk_t = 0; hk_next = 30; dy = 0; }
        lv_obj_set_height(HK.mouth, HK.s * 12 / 100);
        break; }
    case H_WAVE:
        lv_obj_set_x(HK.pupL, (hk_t / 4) % 2 ? 2 : -2); lv_obj_set_x(HK.pupR, (hk_t / 4) % 2 ? 2 : -2);
        dy = (hk_t / 5) % 2 ? -3 : 0;
        break;
    case H_SLEEP:
        lv_obj_set_pos(HK.zz, HK.s + ((hk_t / 15) % 3) * 4, -((hk_t / 8) % 12));
        break;
    default:
        break;
    }
    if (hk_mode != H_JUMP) lv_obj_set_height(HK.mouth, HK.s * 7 / 100);
    if (hk_mode != H_WALK) { lv_obj_set_y(HK.footL, HK.s * 123 / 100); lv_obj_set_y(HK.footR, HK.s * 123 / 100); }
    if (hk_mode != H_WAVE) { lv_obj_center(HK.pupL); lv_obj_center(HK.pupR); }
    if (hk_mode != H_SLEEP && now - hk_blink > 3200) {
        hk_blink = now + rnd(2500);
        hak_eyes(&HK, 0);
    } else if (hk_mode != H_SLEEP && now > hk_blink && now - hk_blink < 200 && lv_obj_get_height(HK.eyeL) < HK.s * 24 / 100) {
        hak_eyes(&HK, 1);
    }
    if (hk_x < 0) hk_x = 0;
    if (hk_x > SWd - HK.s) hk_x = SWd - HK.s;
    hk_y = hk_free ? hk_y : fl;
    lv_obj_set_pos(HK.root, hk_x, hk_y + dy);
}

/* ------------------------------------------------- Hakim listens and answers: he rises at the bottom with a speech bubble */

static hak_t HV;
static lv_obj_t *hv_bub, *hv_tip, *hv_txt;
static int hv_y;                                           /* 0 = below the screen, 1000 = fully up */
static uint32_t hv_until, hv_last, hv_t0;
enum { V_OFF, V_LISTEN, V_THINK, V_SAY, V_LEAVE };

static void hv_text(const char *t) {
    lv_label_set_text(hv_txt, t);
    lv_point_t p; lv_text_get_size(&p, T(t), &lv_font_montserrat_28, 0, 0, 520, LV_TEXT_FLAG_NONE);
    int w = imax(110, p.x + 48), h = imax(76, p.y + 36);
    lv_obj_set_width(hv_txt, p.x + 2); lv_obj_center(hv_txt);
    lv_obj_set_size(hv_bub, w, h);
}
static void hv_build(void) {
    int s = SHd * 24 / 100;
    hv_bub = shape(lv_layer_top(), 200, 76, 24, 0xffffff, 255);
    hv_tip = shape(lv_layer_top(), 26, 26, 4, 0xffffff, 255);
    lv_obj_set_style_transform_pivot_x(hv_tip, 13, 0); lv_obj_set_style_transform_pivot_y(hv_tip, 13, 0); lv_obj_set_style_transform_rotation(hv_tip, 450, 0);
    hv_txt = label(hv_bub, "", &lv_font_montserrat_28, 0x18181b); lv_label_set_long_mode(hv_txt, LV_LABEL_LONG_WRAP);
    hak_build(&HV, lv_layer_top(), s);
}
static void hv_go(int mode) {
    if (!HV.root) hv_build();
    if (hv_mode == V_OFF) { hv_y = 0; if (hk_made) lv_obj_add_flag(HK.root, LV_OBJ_FLAG_HIDDEN); }
    hv_mode = mode; hv_t0 = tick_ms();
    lv_obj_remove_flag(HV.root, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(hv_bub, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(hv_tip, LV_OBJ_FLAG_HIDDEN);
}
void extras_listen(int on) {
    if (on) { hv_go(V_LISTEN); hv_text("Ik luister..."); }
    else if (hv_mode == V_LISTEN) { hv_go(V_THINK); hv_until = tick_ms() + 1800; }   /* the answer follows, or he leaves */
}
void extras_say(const char *text, const char *b64, int i, int n, int ms) {
    static uint8_t *pcm; static int len, bits; static unsigned acc;
    if (i == 0) { free(pcm); pcm = NULL; len = bits = 0; acc = 0; }
    size_t bl = strlen(b64);
    if (bl) {
        uint8_t *np = realloc(pcm, len + bl * 3 / 4 + 4); if (!np) return;
        pcm = np;
        for (const char *p = b64; *p && *p != '='; p++) {
            int v = *p >= 'A' && *p <= 'Z' ? *p - 'A' : *p >= 'a' && *p <= 'z' ? *p - 'a' + 26 : *p >= '0' && *p <= '9' ? *p - '0' + 52 : *p == '+' ? 62 : *p == '/' ? 63 : -1;
            if (v < 0) continue;
            acc = (acc << 6 | v) & 0xffffff; bits += 6;
            if (bits >= 8) { bits -= 8; pcm[len++] = acc >> bits; }
        }
    }
    if (i + 1 < n) return;
    hv_go(V_SAY); hv_text(text);
    hv_until = tick_ms() + imax(2600, ms + 1200);
    if (pcm) { sound_say((short *)pcm, len / 2); pcm = NULL; }
}
static void hv_tick(void) {
    uint32_t now = tick_ms(); if (now - hv_last < 33) return;
    hv_last = now;
    if ((hv_mode == V_THINK || hv_mode == V_SAY) && (int32_t)(now - hv_until) > 0) hv_go(V_LEAVE);
    int s = HV.s, t = (int)(now - hv_t0), goal = hv_mode == V_LEAVE ? 0 : 1000, d = goal - hv_y;
    hv_y += d / 4 + (d > 0 ? 12 : d < 0 ? -12 : 0); if (hv_y > 1000) hv_y = 1000;
    if (hv_y <= 0) {
        hv_mode = V_OFF; hv_y = 0;
        lv_obj_add_flag(HV.root, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(hv_bub, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(hv_tip, LV_OBJ_FLAG_HIDDEN);
        hk_apply_config(); return;
    }
    int x = SWd / 2 - s * 9 / 5, full = s * 14 / 10 + 14, y = SHd - full * hv_y / 1000;
    int talk = hv_mode == V_SAY ? sound_talk() : 0;
    if (hv_mode == V_LISTEN) y += (t / 250) % 2 ? -3 : 0;                             /* breathes */
    if (talk > 25) y -= 3;
    lv_obj_set_pos(HV.root, x, y);
    int bh = lv_obj_get_style_height(hv_bub, 0), by = y + s * 45 / 100 - bh / 2;
    if (by + bh > SHd - 12 && hv_mode != V_LEAVE && hv_y == 1000) by = SHd - 12 - bh;
    lv_obj_set_pos(hv_bub, x + s + 34, by); lv_obj_set_pos(hv_tip, x + s + 22, y + s * 45 / 100 - 13);
    lv_obj_set_height(HV.mouth, imax(3, s * (5 + (hv_mode == V_SAY ? talk * 16 / 100 : 2)) / 100));
    int px = 0, py = 0, e = s * 24 / 100, blink = (now % 3100) < 140;
    if (hv_mode == V_THINK) { px = ((t / 300) % 2 ? 1 : -1) * e / 5; py = -e / 6; } else if (hv_mode == V_SAY) px = e / 8;
    hak_eyes(&HV, !blink);
    lv_obj_align(HV.pupL, LV_ALIGN_CENTER, px, py); lv_obj_align(HV.pupR, LV_ALIGN_CENTER, px, py);
}

/* ------------------------------------------------------------------- intro */

static lv_obj_t *intro_ov, *intro_txt;
static hak_t intro_h;
static uint32_t intro_t0;
static int intro_done, intro_on = 1;

static void intro_click(lv_event_t *e) { (void)e; intro_t0 = tick_ms() - 4000; }

static void intro_tick(void) {
    uint32_t t = tick_ms() - intro_t0;
    if (t > 3600) { lv_obj_delete(intro_ov); intro_ov = NULL; return; }
    int base = SHd / 2 - intro_h.s * 7 / 10;
    int rise = t < 700 ? (int)(700 - t) * SHd / 7 / 700 : 0;
    lv_obj_set_pos(intro_h.root, SWd / 2 - intro_h.s / 2, base + rise - 40);
    lv_obj_set_style_opa(intro_h.root, t < 500 ? (int)(t * 255 / 500) : 255, 0);
    hak_eyes(&intro_h, t > 900 && !(t > 1500 && t < 1620));
    lv_obj_set_height(intro_h.mouth, t > 1700 ? intro_h.s * 12 / 100 : intro_h.s * 7 / 100);
    int up = t > 1900 ? imin(255, (int)(t - 1900) * 255 / 500) : 0;
    lv_obj_set_style_opa(intro_txt, up, 0);
    lv_obj_set_style_opa(intro_ov, t > 3200 ? imax(0, 255 - (int)(t - 3200) * 255 / 400) : 255, 0);
}

/* ------------------------------------------------------------------ shared */

void extras_profile(cJSON *profile, int sw, int sh) {
    SWd = sw; SHd = sh;
    cJSON *h = cJSON_GetObjectItem(profile, "hakim");
#define FLAG(k, d) (cJSON_IsFalse(cJSON_GetObjectItem(h, k)) ? 0 : cJSON_IsTrue(cJSON_GetObjectItem(h, k)) ? 1 : (d))
    hk_on = cJSON_IsTrue(cJSON_GetObjectItem(h, "enabled"));
    hk_walk = FLAG("walk", 1); hk_jump = FLAG("jump", 1); hk_sleep = FLAG("sleep", 1); hk_react = FLAG("react", 1);
    hk_free = cJSON_IsString(cJSON_GetObjectItem(h, "where")) && !strcmp(cJSON_GetObjectItem(h, "where")->valuestring, "everywhere");
#undef FLAG
    cJSON *sz = cJSON_GetObjectItem(h, "size");
    int size = cJSON_IsNumber(sz) ? sz->valueint : 100;
    if (size < 40) size = 40;
    if (size > 200) size = 200;
    hk_npages = 0;
    cJSON *pg, *list = cJSON_GetObjectItem(h, "pages");
    cJSON_ArrayForEach(pg, list) if (cJSON_IsNumber(pg) && hk_npages < 8) hk_pages[hk_npages++] = pg->valueint;
    if (hk_made && (size != hk_size)) { lv_obj_delete(HK.root); hk_made = 0; }
    hk_size = size;
    if (hk_on && !hk_made) {
        hk_parent = lv_layer_top();
        hak_build(&HK, hk_parent, imax(40, 70 * size / 100));
        lv_obj_add_flag(HK.root, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(HK.root, hk_click, LV_EVENT_CLICKED, NULL);
        hk_x = SWd / 3; hk_y = hk_floor(); hk_made = 1; hk_t = 0; hk_next = 30; hk_mode = H_IDLE;
    }
    hk_apply_config();
    cJSON *in = cJSON_GetObjectItem(profile, "intro");
    intro_on = !cJSON_IsFalse(cJSON_GetObjectItem(in, "enabled"));
    if (intro_on && !intro_done) {
        intro_done = 1;
        intro_ov = shape(lv_layer_top(), SWd, SHd, 0, 0x0b0b0d, 255);
        lv_obj_add_flag(intro_ov, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(intro_ov, intro_click, LV_EVENT_CLICKED, NULL);
        hak_build(&intro_h, intro_ov, SHd * 28 / 100);
        intro_txt = label(intro_ov, "HakimOS", &lv_font_montserrat_48, 0xfacc15);
        lv_obj_align(intro_txt, LV_ALIGN_BOTTOM_MID, 0, -SHd / 9);
        intro_t0 = tick_ms();
    }
}

void extras_page(int page) { hk_page = page; hk_apply_config(); }


#ifndef _WIN32
/* ------------------------------------------------ Bluetooth earbuds (talks to btaudiod on 127.0.0.1:8792) */
#include <pthread.h>
#include <netinet/in.h>
#include <sys/time.h>

typedef struct { lv_obj_t *card, *title, *status, *list, *hint; lv_timer_t *t; char snap[2048]; int w, h; } bt_t;
static bt_t *BT;
static volatile int bt_busy;
static char bt_note[96];

static int bt_cmd(const char *cmd, char *out, int max, int wait_s) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = { 0 }; a.sin_family = AF_INET; a.sin_port = htons(8792); a.sin_addr.s_addr = htonl(0x7f000001);
    struct timeval tv = { wait_s, 0 }; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(s, (struct sockaddr *)&a, sizeof a) < 0) { close(s); if (out) out[0] = 0; return -1; }
    char l[160]; snprintf(l, sizeof l, "%s\n", cmd); if (write(s, l, strlen(l)) < 0) { close(s); return -1; }
    int n = 0; while (out && n < max - 1) { int r = read(s, out + n, max - 1 - n); if (r <= 0) break; n += r; }
    if (out) out[n] = 0; close(s); return n;
}
static void *bt_worker(void *arg) {         /* "pair <addr> <type>" then "play <addr>", off the UI thread */
    char *c = arg, a[24] = "", type[4] = "0", paired[4] = "0"; char buf[64];
    sscanf(c, "%23s %3s %3s", a, type, paired);
    if (paired[0] != '1') {
        snprintf(bt_note, sizeof bt_note, "Koppelen...");
        char cmd[96]; snprintf(cmd, sizeof cmd, "pair %s %s", a, type);
        bt_cmd(cmd, buf, sizeof buf, 40);
        if (strncmp(buf, "OK", 2)) { snprintf(bt_note, sizeof bt_note, "Koppelen mislukt. Zet de oortjes in koppelmodus."); free(c); bt_busy = 0; return NULL; }
    }
    snprintf(bt_note, sizeof bt_note, "Verbinden...");
    char cmd[64]; snprintf(cmd, sizeof cmd, "play %s", a); bt_cmd(cmd, buf, sizeof buf, 5);
    bt_note[0] = 0; free(c); bt_busy = 0; return NULL;
}
static void bt_run(const char *args) {
    if (bt_busy) return;
    bt_busy = 1; pthread_t t; char *c = strdup(args);
    if (pthread_create(&t, NULL, bt_worker, c)) { free(c); bt_busy = 0; return; }
    pthread_detach(t);
}
static void bt_row_cb(lv_event_t *e) { bt_run((const char *)lv_event_get_user_data(e)); }
static void bt_scan_cb(lv_event_t *e) { (void)e; char b[32]; bt_cmd("scan", b, sizeof b, 2); }
static void bt_stop_cb(lv_event_t *e) { (void)e; char b[32]; bt_cmd("stop", b, sizeof b, 3); }

static lv_obj_t *bt_button(lv_obj_t *parent, const char *txt, lv_event_cb_t cb, int w) {
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, 46);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2b3a67), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = label(b, txt, &lv_font_montserrat_16, 0xffffff); lv_obj_center(l);
    return b;
}
static void bt_poll(lv_timer_t *t) {
    bt_t *b = lv_timer_get_user_data(t);
    if (!visible(b->card)) return;
    if (bt_busy) { lv_label_set_text(b->status, bt_note[0] ? bt_note : "Bezig..."); return; }
    char buf[2400], st[160];
    if (bt_cmd("list", buf, sizeof buf, 1) < 0) { lv_label_set_text(b->status, "Bluetooth-dienst draait niet"); return; }
    if (bt_cmd("status", st, sizeof st, 1) > 0) { char *nl = strchr(st, '\n'); if (nl) *nl = 0; lv_label_set_text(b->status, !strncmp(st, "STATUS ", 7) ? st + 7 : st); }
    if (!strcmp(buf, b->snap)) return;
    snprintf(b->snap, sizeof b->snap, "%s", buf);
    lv_obj_clean(b->list);
    int shown = 0;
    for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
        char a[24], name[64]; int type, rssi, audio, paired, conn;
        if (sscanf(line, "DEV %23s %d %d %d %d %d %63[^\n]", a, &type, &rssi, &audio, &paired, &conn, name) != 7) continue;
        if (!(type == 0 && (audio || paired))) continue;          /* earbuds and speakers are classic Bluetooth audio devices */
        char *args = malloc(40); snprintf(args, 40, "%s %d %d", a, type, paired);
        lv_obj_t *r = lv_button_create(b->list);
        lv_obj_set_size(r, lv_pct(100), 54); lv_obj_set_style_radius(r, 12, 0);
        lv_obj_set_style_bg_color(r, lv_color_hex(conn ? 0x1d5a3a : (paired ? 0x2a2f3a : 0x222a40)), 0);
        lv_obj_add_event_cb(r, bt_row_cb, LV_EVENT_CLICKED, args);
        for (char *q = name; *q; q++) if ((unsigned char)q[0] == 0xE2 && (unsigned char)q[1] == 0x80 && ((unsigned char)q[2] == 0x99 || (unsigned char)q[2] == 0x98)) { q[0] = '\''; memmove(q + 1, q + 3, strlen(q + 3) + 1); }
        char tx[120]; snprintf(tx, sizeof tx, "%s%s", strcmp(name, "-") ? name : "Bluetooth-apparaat", conn ? "   (verbonden)" : (paired ? "   (gekoppeld)" : ""));
        lv_obj_t *l = label(r, tx, &lv_font_montserrat_16, 0xffffff); lv_obj_align(l, LV_ALIGN_LEFT_MID, 8, 0);
        shown++;
    }
    if (shown) lv_obj_add_flag(b->hint, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(b->hint, LV_OBJ_FLAG_HIDDEN);
}
void extras_bluetooth(lv_obj_t *card, int w, int h) {
    if (BT || w < 200 || h < 200) return;
    bt_t *b = calloc(1, sizeof *b); BT = b; b->card = card; b->w = w; b->h = h;
    lv_obj_set_style_pad_all(card, 14, 0);
    b->title = label(card, "Bluetooth-oortjes", &lv_font_montserrat_20, 0xffffff); lv_obj_set_pos(b->title, 0, 0);
    lv_obj_t *bs = bt_button(card, "Zoeken", bt_scan_cb, 110); lv_obj_align(bs, LV_ALIGN_TOP_RIGHT, -120, -6);
    lv_obj_t *bx = bt_button(card, "Stop", bt_stop_cb, 100); lv_obj_align(bx, LV_ALIGN_TOP_RIGHT, 0, -6);
    b->status = label(card, "...", &lv_font_montserrat_14, 0xc7c7cc); lv_obj_set_pos(b->status, 0, 34);
    lv_label_set_long_mode(b->status, LV_LABEL_LONG_DOT); lv_obj_set_width(b->status, w - 40);
    b->list = lv_obj_create(card);
    lv_obj_set_size(b->list, w - 28, h - 100); lv_obj_set_pos(b->list, 0, 64);
    lv_obj_set_style_bg_opa(b->list, 0, 0); lv_obj_set_style_border_width(b->list, 0, 0); lv_obj_set_style_pad_all(b->list, 0, 0);
    lv_obj_set_flex_flow(b->list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(b->list, 8, 0);
    b->hint = label(card, "Zet je oortjes in koppelmodus en druk op Zoeken.\nTik daarna op je oortjes om te koppelen en af te spelen.\nHet geluid van je pc gaat dan naar de oortjes.", &lv_font_montserrat_14, 0x8b8b94);
    lv_obj_set_pos(b->hint, 0, 90); lv_label_set_long_mode(b->hint, LV_LABEL_LONG_WRAP); lv_obj_set_width(b->hint, w - 40);
    b->t = lv_timer_create(bt_poll, 1000, b);
}
static void bt_reset(void) { if (BT) { if (BT->t) lv_timer_delete(BT->t); free(BT); BT = NULL; } }
#else
void extras_bluetooth(lv_obj_t *card, int w, int h) { (void)card; (void)w; (void)h; }
static void bt_reset(void) {}
#endif


/* ---------- toast, clipboard history and sound output picker ---------- */
static lv_obj_t *toast_o;
static int toast_ms = 6500, toast_top;
void extras_ui(int ms, int top) { toast_ms = ms < 1000 ? 1000 : ms > 30000 ? 30000 : ms; toast_top = top; }
static void toast_done(lv_timer_t *t) { (void)t; if (toast_o) { lv_obj_delete(toast_o); toast_o = NULL; } }
void extras_toast(const char *text) {
    if (!text || !text[0]) return;
    if (toast_o) { lv_obj_delete(toast_o); toast_o = NULL; }
    toast_o = lv_obj_create(lv_layer_top());
    lv_obj_remove_flag(toast_o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(toast_o, 0, 0); lv_obj_set_style_radius(toast_o, 16, 0);
    lv_obj_set_style_bg_color(toast_o, lv_color_hex(0x27272a), 0); lv_obj_set_style_bg_opa(toast_o, 240, 0);
    lv_obj_set_style_pad_all(toast_o, 16, 0); lv_obj_set_style_shadow_width(toast_o, 24, 0); lv_obj_set_style_shadow_opa(toast_o, 120, 0);
    lv_obj_set_width(toast_o, 760); lv_obj_set_height(toast_o, LV_SIZE_CONTENT);
    lv_obj_t *l = label(toast_o, text, &lv_font_montserrat_20, 0xffffff); lv_obj_set_width(l, 728); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    if (toast_top) lv_obj_align(toast_o, LV_ALIGN_TOP_MID, 0, 80); else lv_obj_align(toast_o, LV_ALIGN_BOTTOM_MID, 0, -40);
    lv_timer_t *t = lv_timer_create(toast_done, toast_ms, NULL); lv_timer_set_repeat_count(t, 1);
}

typedef struct { lv_obj_t *card, *list, *hint; unsigned snap; int rowh, maxn; const lv_font_t *font; uint32_t c_row, c_act; char hide[96]; } listw_t;
static void list_opts(listw_t *c, cJSON *opt, uint32_t def_act) {
    cJSON *v; c->rowh = 54; c->maxn = 20; c->font = &lv_font_montserrat_16; c->c_row = 0x2a2f3a; c->c_act = def_act; c->hide[0] = 0;
    if ((v = cJSON_GetObjectItem(opt, "rowH")) && cJSON_IsNumber(v)) c->rowh = v->valueint < 34 ? 34 : v->valueint > 110 ? 110 : v->valueint;
    if ((v = cJSON_GetObjectItem(opt, "max")) && cJSON_IsNumber(v)) c->maxn = v->valueint < 1 ? 1 : v->valueint > 20 ? 20 : v->valueint;
    if ((v = cJSON_GetObjectItem(opt, "textSize")) && cJSON_IsString(v)) c->font = v->valuestring[0] == 's' ? &lv_font_montserrat_14 : v->valuestring[0] == 'l' ? &lv_font_montserrat_20 : &lv_font_montserrat_16;
    if ((v = cJSON_GetObjectItem(opt, "rowColor")) && cJSON_IsString(v) && v->valuestring[0] == '#') c->c_row = (uint32_t)strtoul(v->valuestring + 1, NULL, 16);
    if ((v = cJSON_GetObjectItem(opt, "activeColor")) && cJSON_IsString(v) && v->valuestring[0] == '#') c->c_act = (uint32_t)strtoul(v->valuestring + 1, NULL, 16);
    if ((v = cJSON_GetObjectItem(opt, "hide")) && cJSON_IsString(v)) snprintf(c->hide, sizeof c->hide, "%s", v->valuestring);
}
static int hidden_by(const char *list, const char *name) {
    char b[96]; snprintf(b, sizeof b, "%s", list);
    for (char *t = strtok(b, ";"); t; t = strtok(NULL, ";")) { while (*t == ' ') t++; if (*t && strstr(name, t)) return 1; }
    return 0;
}
static listw_t *CLIPW, *AOW;

static void send_act(const char *action, int value) {
    char m[96]; snprintf(m, sizeof m, "{\"type\":\"action\",\"action\":\"%s\",\"value\":%d}", action, value); ws_send(m);
}
static lv_obj_t *list_make(lv_obj_t *card, int w, int h, int top, const char *title) {
    lv_obj_set_style_pad_all(card, 14, 0);
    lv_obj_t *t = label(card, title, &lv_font_montserrat_20, 0xffffff); lv_obj_set_pos(t, 0, 0);
    lv_obj_t *list = lv_obj_create(card);
    lv_obj_set_size(list, w - 28, h - top - 28); lv_obj_set_pos(list, 0, top);
    lv_obj_set_style_bg_opa(list, 0, 0); lv_obj_set_style_border_width(list, 0, 0); lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(list, 8, 0);
    return list;
}
static lv_obj_t *list_row(listw_t *c, const char *text, uint32_t bg, lv_event_cb_t cb, int idx) {
    lv_obj_t *list = c->list;
    lv_obj_t *r = lv_button_create(list);
    lv_obj_set_size(r, lv_pct(100), c->rowh); lv_obj_set_style_radius(r, 12, 0); lv_obj_set_style_bg_color(r, lv_color_hex(bg), 0);
    lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
    lv_obj_t *l = label(r, text, c->font, 0xffffff);
    lv_obj_set_width(l, lv_pct(96)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_align(l, LV_ALIGN_LEFT_MID, 8, 0);
    return r;
}
static unsigned hash_str(unsigned h, const char *s) { for (; *s; s++) h = h * 33 + (unsigned char)*s; return h; }

static void clip_row_cb(lv_event_t *e) { send_act("clip.copy", (int)(intptr_t)lv_event_get_user_data(e)); extras_toast("Gekopieerd naar het klembord van de pc"); }
static void clip_clear_cb(lv_event_t *e) { (void)e; send_act("clip.clear", 0); if (CLIPW) { lv_obj_clean(CLIPW->list); lv_obj_remove_flag(CLIPW->hint, LV_OBJ_FLAG_HIDDEN); CLIPW->snap = 0; } }
void extras_clipboard(lv_obj_t *card, int w, int h, cJSON *opt) {
    if (CLIPW || w < 200 || h < 150) return;
    listw_t *c = calloc(1, sizeof *c); CLIPW = c; c->card = card; list_opts(c, opt, 0x23304a);
    { cJSON *t = cJSON_GetObjectItem(opt, "title"); c->list = list_make(card, w, h, 50, cJSON_IsString(t) && t->valuestring[0] ? t->valuestring : "Klembord"); }
    lv_obj_t *b = lv_button_create(card); lv_obj_set_size(b, 100, 40); lv_obj_align(b, LV_ALIGN_TOP_RIGHT, 0, -6);
    lv_obj_set_style_radius(b, 10, 0); lv_obj_set_style_bg_color(b, lv_color_hex(0x3a2a2a), 0);
    lv_obj_add_event_cb(b, clip_clear_cb, LV_EVENT_CLICKED, NULL); lv_obj_center(label(b, "Wis", &lv_font_montserrat_16, 0xffffff));
    c->hint = label(card, "Alles wat je op de pc kopieert verschijnt hier.\nTik op een regel om hem weer op het klembord te zetten.", &lv_font_montserrat_16, 0x8b8b94);
    lv_obj_set_pos(c->hint, 0, 60); lv_label_set_long_mode(c->hint, LV_LABEL_LONG_WRAP); lv_obj_set_width(c->hint, w - 40);
}
static void clip_values(cJSON *values) {
    if (!CLIPW || !values) return;
    int n = (int)(cJSON_GetNumberValue(cJSON_GetObjectItem(values, "clip.n"))); if (n < 0) n = 0; if (n > 20) n = 20;
    unsigned hs = (unsigned)n + 1; char key[16];
    if (n > CLIPW->maxn) n = CLIPW->maxn;
    for (int i = 0; i < n; i++) { snprintf(key, sizeof key, "clip.%d", i); cJSON *it = cJSON_GetObjectItem(values, key); if (cJSON_IsString(it)) hs = hash_str(hs, it->valuestring); }
    if (hs == CLIPW->snap) return;
    CLIPW->snap = hs; lv_obj_clean(CLIPW->list);
    for (int i = 0; i < n; i++) {
        snprintf(key, sizeof key, "clip.%d", i); cJSON *it = cJSON_GetObjectItem(values, key); if (!cJSON_IsString(it)) continue;
        char tx[260]; size_t k = 0; const char *s = it->valuestring;
        for (; s[k] && k < 220; k++) tx[k] = (s[k] == '\n' || s[k] == '\r' || s[k] == '\t') ? ' ' : s[k];
        while (k > 0 && ((unsigned char)s[k] & 0xC0) == 0x80 && s[k]) k--;     /* do not cut a UTF-8 character in half */
        tx[k] = 0;
        list_row(CLIPW, tx, i == 0 ? CLIPW->c_act : CLIPW->c_row, clip_row_cb, i);
    }
    if (n) lv_obj_add_flag(CLIPW->hint, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(CLIPW->hint, LV_OBJ_FLAG_HIDDEN);
}

static void ao_row_cb(lv_event_t *e) { send_act("aout.set", (int)(intptr_t)lv_event_get_user_data(e)); }
void extras_audioout(lv_obj_t *card, int w, int h, cJSON *opt) {
    if (AOW || w < 200 || h < 150) return;
    listw_t *c = calloc(1, sizeof *c); AOW = c; c->card = card; list_opts(c, opt, 0x1d5a3a);
    { cJSON *t = cJSON_GetObjectItem(opt, "title"); c->list = list_make(card, w, h, 50, cJSON_IsString(t) && t->valuestring[0] ? t->valuestring : "Geluid van de pc komt uit"); }
    c->hint = label(card, "Apparaten laden...", &lv_font_montserrat_16, 0x8b8b94); lv_obj_set_pos(c->hint, 0, 60);
}
static void ao_values(cJSON *values) {
    if (!AOW || !values) return;
    int n = (int)(cJSON_GetNumberValue(cJSON_GetObjectItem(values, "aout.n"))); if (n < 0) n = 0; if (n > 12) n = 12;
    int def = (int)(cJSON_GetNumberValue(cJSON_GetObjectItem(values, "aout.def")));
    unsigned hs = (unsigned)n * 7 + (unsigned)def + 1; char key[16];
    for (int i = 0; i < n; i++) { snprintf(key, sizeof key, "aout.%d", i); cJSON *it = cJSON_GetObjectItem(values, key); if (cJSON_IsString(it)) hs = hash_str(hs, it->valuestring); }
    if (hs == AOW->snap) return;
    AOW->snap = hs; lv_obj_clean(AOW->list);
    for (int i = 0; i < n; i++) {
        snprintf(key, sizeof key, "aout.%d", i); cJSON *it = cJSON_GetObjectItem(values, key); if (!cJSON_IsString(it)) continue;
        if (AOW->hide[0] && i != def && hidden_by(AOW->hide, it->valuestring)) continue;
        char tx[200]; snprintf(tx, sizeof tx, "%s%s", it->valuestring, i == def ? "   (actief)" : "");
        list_row(AOW, tx, i == def ? AOW->c_act : AOW->c_row, ao_row_cb, i);
    }
    if (n) lv_obj_add_flag(AOW->hint, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(AOW->hint, LV_OBJ_FLAG_HIDDEN);
}
static void lists_reset(void) { free(CLIPW); CLIPW = NULL; free(AOW); AOW = NULL; }

void extras_reset(void) {
    lists_reset();
    for (int i = 0; i < nGAMES; i++) { if (GAMES[i]->t) lv_timer_delete(GAMES[i]->t); free(GAMES[i]); GAMES[i] = NULL; }
    nGAMES = 0;
    for (int i = 0; i < nWX; i++) { free(WX[i]); WX[i] = NULL; }
    nWX = 0;
    mirror_reset();
    draw_reset();
    music_reset();
    map_reset();
    bt_reset();
}

void extras_tick(void) {
    for (int i = 0; i < nWX; i++) if (visible(WX[i]->card)) wx_tick(WX[i]);
    mirror_tick();
    draw_tick();
    if (hk_made) hk_tick();
    if (hv_mode) hv_tick();
    if (intro_ov) intro_tick();
}
