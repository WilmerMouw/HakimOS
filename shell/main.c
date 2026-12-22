#include <dirent.h>
#include <fcntl.h>
/* tabdeck shell: draws the profile it receives from the host agent with LVGL. */
#include "lvgl.h"
#include "cJSON.h"
#include "ws.h"
#include "sound.h"
#include "extras.h"
#include "launcher.h"
#include "i18n.h"
#ifdef __linux__
#include "share.h"
#endif
#include <math.h>
#include <stdio.h>
#ifdef __linux__
#include <sys/time.h>
#endif
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define sleep_ms(ms) Sleep(ms)
#else
#include "device.h"
#include <signal.h>
#include <unistd.h>
#define sleep_ms(ms) usleep((ms) * 1000)
#endif

#define MAX_W 128
#define MAX_P 16
typedef struct {
    lv_obj_t *obj, *card, *value, *label, *meter, *led;
    uint32_t bg;
    int target, shown, peak;
    uint32_t peak_at;
    char type[16], action[160], state[64], label_state[32], unit[12];
    int max;
    int step;
    int confirm, cooldown, silent, snap, hide_empty, muted, mute_prev;
    uint32_t last_fire;
    char done[64], confirm_text[64], long_action[160];
} widget_t;
static widget_t W[MAX_W]; static int nW;
static lv_obj_t *pages[MAX_P], *tabs[MAX_P], *status, *tabstrip;
static int nP, page, SW = 1280, SH = 800;
/* look and behaviour settings from the profile's "ui" block */
static int page_forced, start_page, idle_min, dim_sec = 0, dim_level = 20, ui_clock = 1, ui_batt = 1, ui_stat = 1, ui_24h = 1, ui_small, tab_flat;
static uint32_t tab_base[MAX_P];
static int screen_on = 1, bright = 78;       /* bright: percent of the backlight's range */
#ifdef __linux__
static void set_backlight(int on);
#endif
static uint32_t page_bg[MAX_P];
static cJSON *values;

/* Theme colours; replaced by the profile's "theme" on every rebuild. */
static uint32_t COL_BG, COL_CARD, COL_TEXT, COL_DIM, COL_ACCENT;
static int RADIUS, GAP, STYLE = 4, ANIM = 1;   /* STYLE: 0 flat, 1 soft, 2 glass, 3 neon, 4 console (mixing desk) */
#define COL_ALERT  0xdc2626

static const struct { const char *name, *symbol; } ICONS[] = {
    {"play", LV_SYMBOL_PLAY}, {"pause", LV_SYMBOL_PAUSE}, {"prev", LV_SYMBOL_PREV}, {"next", LV_SYMBOL_NEXT},
    {"stop", LV_SYMBOL_STOP}, {"mute", LV_SYMBOL_MUTE}, {"volume", LV_SYMBOL_VOLUME_MAX}, {"audio", LV_SYMBOL_AUDIO},
    {"home", LV_SYMBOL_HOME}, {"settings", LV_SYMBOL_SETTINGS}, {"copy", LV_SYMBOL_COPY}, {"paste", LV_SYMBOL_PASTE},
    {"cut", LV_SYMBOL_CUT}, {"edit", LV_SYMBOL_EDIT}, {"folder", LV_SYMBOL_DIRECTORY}, {"image", LV_SYMBOL_IMAGE},
    {"power", LV_SYMBOL_POWER}, {"list", LV_SYMBOL_LIST}, {"eye", LV_SYMBOL_EYE_OPEN}, {"video", LV_SYMBOL_VIDEO},
    {"refresh", LV_SYMBOL_REFRESH}, {"left", LV_SYMBOL_LEFT}, {"close", LV_SYMBOL_CLOSE}, {"keyboard", LV_SYMBOL_KEYBOARD},
    {"loop", LV_SYMBOL_LOOP}, {"save", LV_SYMBOL_SAVE}, {"plus", LV_SYMBOL_PLUS}, {"minus", LV_SYMBOL_MINUS},
};

static const char *str(cJSON *o, const char *k) {
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsString(v) ? v->valuestring : "";
}
static int num(cJSON *o, const char *k, int def) {
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsNumber(v) ? v->valueint : def;
}

static uint32_t color(cJSON *o, const char *k, uint32_t def) {
    const char *c = str(o, k);
    return c[0] == '#' && strlen(c) == 7 ? (uint32_t)strtoul(c + 1, NULL, 16) : def;
}
static uint32_t mix(uint32_t a, uint32_t b, int pct) {   /* pct of a, rest b */
    uint32_t r = 0;
    for (int sh = 0; sh < 24; sh += 8)
        r |= ((((a >> sh & 255) * pct + (b >> sh & 255) * (100 - pct)) / 100) << sh);
    return r;
}

/* Pictures received from the PC: PNG files kept in memory, decoded by LVGL. */
#define MAX_I 128
static struct { char id[17]; lv_image_dsc_t dsc; int w; } images[MAX_I];
static int nI;
static void add_image(const char *id, const char *b64) {
    if (strlen(id) != 16 || nI == MAX_I) return;
    for (int i = 0; i < nI; i++) if (!strcmp(images[i].id, id)) return;
    uint8_t *out = malloc(strlen(b64) * 3 / 4 + 3);
    if (!out) return;
    int n = 0, bits = 0; unsigned acc = 0;
    for (const char *p = b64; *p && *p != '='; p++) {
        int v = *p >= 'A' && *p <= 'Z' ? *p - 'A' : *p >= 'a' && *p <= 'z' ? *p - 'a' + 26
              : *p >= '0' && *p <= '9' ? *p - '0' + 52 : *p == '+' ? 62 : *p == '/' ? 63 : -1;
        if (v < 0) continue;
        acc = acc << 6 | v; bits += 6;
        if (bits >= 8) { bits -= 8; out[n++] = acc >> bits; }
    }
    if (n < 24) { free(out); return; }
    strcpy(images[nI].id, id);
    lv_image_dsc_t *d = &images[nI].dsc;
    memset(d, 0, sizeof *d);
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = LV_COLOR_FORMAT_RAW_ALPHA;
    d->header.w = images[nI].w = out[18] << 8 | out[19];
    d->header.h = out[22] << 8 | out[23];
    d->data = out; d->data_size = n;
    nI++;
}

static void show_page(int p);
static lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *f, uint32_t color);
static void plain(lv_obj_t *o, int radius);
static void do_action(widget_t *w, const char *action);
/* A button with action "slider.mute:<state>" mutes (0) or restores the slider that shows that state. */
static void mute_paint(const char *state) {
    for (int i = 0; i < nW; i++) {
        widget_t *b = &W[i];
        if (strcmp(b->type, "button") || strncmp(b->action, "slider.mute:", 12) || strcmp(b->action + 12, state)) continue;
        int m = 0;
        for (int k = 0; k < nW; k++) if (!strcmp(W[k].type, "slider") && !strcmp(W[k].state, state)) m = W[k].muted;
        lv_obj_set_style_bg_color(b->card, lv_color_hex(m ? COL_ALERT : b->bg), 0);
    }
}
static void slider_mute(const char *state, widget_t *btn) {
    (void)btn;
    for (int i = 0; i < nW; i++) {
        widget_t *s = &W[i];
        if (strcmp(s->type, "slider") || strcmp(s->state, state) || lv_obj_has_state(s->obj, LV_STATE_DISABLED)) continue;
        if (!s->muted) { int v = lv_slider_get_value(s->obj); s->mute_prev = v > 0 ? v : 50; lv_slider_set_value(s->obj, 0, LV_ANIM_OFF); s->muted = 1; }
        else { lv_slider_set_value(s->obj, s->mute_prev, LV_ANIM_OFF); s->muted = 0; }
        lv_label_set_text_fmt(s->value, "%d%s", lv_slider_get_value(s->obj), s->unit);
        do_action(s, s->action);
    }
    mute_paint(state);
}
static void do_action(widget_t *w, const char *action) {
    if (!strncmp(action, "page:", 5)) { show_page(atoi(action + 5) - 1); return; }
    if (!strncmp(action, "slider.mute:", 12)) { slider_mute(action + 12, w); return; }   /* local: toggles one slider between 0 and its old level */   /* local jump: no PC needed */
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "type", "action");
    cJSON_AddStringToObject(m, "action", action);
    if (!strcmp(w->type, "slider")) {
        int v = lv_slider_get_value(w->obj);
        if (w->snap > 1) { v = (v + w->snap / 2) / w->snap * w->snap; if (v != lv_slider_get_value(w->obj)) lv_slider_set_value(w->obj, v, LV_ANIM_OFF); }
        cJSON_AddNumberToObject(m, "value", v);
    }
    if (!strcmp(w->type, "knob")) {
        int v = lv_arc_get_value(w->obj);
        if (w->snap > 1) { v = (v + w->snap / 2) / w->snap * w->snap; if (v != lv_arc_get_value(w->obj)) lv_arc_set_value(w->obj, v); }
        cJSON_AddNumberToObject(m, "value", v);
    }
    char *s = cJSON_PrintUnformatted(m);
    ws_send(s);
    cJSON_free(s); cJSON_Delete(m);
    if (w->done[0]) extras_toast(w->done);
}
static lv_obj_t *confirm_dlg; static widget_t *confirm_w; static char confirm_action[160];
static void confirm_close(lv_event_t *e) { (void)e; if (confirm_dlg) lv_obj_delete(confirm_dlg); confirm_dlg = NULL; }
static void confirm_yes(lv_event_t *e) { (void)e; widget_t *w = confirm_w; char a[160]; snprintf(a, sizeof a, "%s", confirm_action); confirm_close(NULL); if (w) do_action(w, a); }
static void ask_confirm(widget_t *w, const char *action) {
    if (confirm_dlg) return;
    confirm_w = w; snprintf(confirm_action, sizeof confirm_action, "%s", action);
    confirm_dlg = lv_obj_create(lv_layer_top());
    plain(confirm_dlg, 0);
    lv_obj_set_size(confirm_dlg, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(confirm_dlg, lv_color_hex(0), 0); lv_obj_set_style_bg_opa(confirm_dlg, 200, 0);
    lv_obj_t *card = lv_obj_create(confirm_dlg);
    plain(card, 24); lv_obj_set_size(card, 560, 260); lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x27272a), 0);
    lv_obj_t *t = text(card, w->confirm_text[0] ? w->confirm_text : "Weet je het zeker?", &lv_font_montserrat_28, 0xfafafa);
    lv_obj_set_width(t, 500); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP); lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 30);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *b = lv_button_create(card);
        plain(b, 16); lv_obj_set_size(b, 220, 80); lv_obj_align(b, LV_ALIGN_BOTTOM_MID, i ? 125 : -125, -26);
        lv_obj_set_style_bg_color(b, lv_color_hex(i ? 0x2563eb : 0x3f3f46), 0);
        lv_obj_center(text(b, i ? "Ja" : "Nee", &lv_font_montserrat_20, 0xfafafa));
        lv_obj_add_event_cb(b, i ? confirm_yes : confirm_close, LV_EVENT_CLICKED, NULL);
    }
}
static void on_event(lv_event_t *e) {
    widget_t *w = lv_event_get_user_data(e);
    int is_btn = !strcmp(w->type, "button");
    if (is_btn && w->cooldown > 0 && w->last_fire && lv_tick_elaps(w->last_fire) < (uint32_t)w->cooldown) return;
    if (is_btn) w->last_fire = lv_tick_get() | 1;
    if (is_btn && w->confirm) { ask_confirm(w, w->action); return; }
    do_action(w, w->action);
}
static void on_long(lv_event_t *e) {
    widget_t *w = lv_event_get_user_data(e);
    if (!w->long_action[0]) return;
    if (!w->silent) sound_play(SOUND_CLICK);
    if (w->confirm) ask_confirm(w, w->long_action); else do_action(w, w->long_action);
}

static void on_feel(lv_event_t *e) {
    extras_poke();
    widget_t *w = lv_event_get_user_data(e);
    if (!strcmp(w->type, "button")) { if (!w->silent) sound_play(SOUND_CLICK); return; }
    int v = !strcmp(w->type, "slider") ? lv_slider_get_value(w->obj) : lv_arc_get_value(w->obj);
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED && v / 5 != w->step && !w->silent) sound_play(SOUND_TICK);
    w->step = v / 5;
}

static void skin_colors(lv_obj_t *o, uint32_t base, int active, uint32_t accent);
static void tab_paint(int i, int active) {
    if (!tabs[i]) return;
    skin_colors(tabs[i], tab_base[i] ? tab_base[i] : COL_CARD, active, COL_ACCENT);
    if (tab_flat) lv_obj_set_style_bg_opa(tabs[i], active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
}
static void show_page(int p) {
    if (p < 0 || p >= nP) p = 0;
    page = p;
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(page_bg[p]), 0);
    extras_page(p);
    if (ws_connected()) { char vm[48]; snprintf(vm, sizeof vm, "{\"type\":\"view\",\"page\":%d}", p); ws_send(vm); }
    for (int i = 0; i < nP; i++) {
        if (i == p) { lv_obj_remove_flag(pages[i], LV_OBJ_FLAG_HIDDEN); if (ANIM) lv_obj_fade_in(pages[i], 170, 0); }
        else lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
        tab_paint(i, i == p);
    }
    if (tabs[p]) lv_obj_scroll_to_view(tabs[p], LV_ANIM_ON);
}
static void on_tab(lv_event_t *e) { sound_play(SOUND_TAB); show_page((int)(intptr_t)lv_event_get_user_data(e)); }

static void refresh(void) {
    extras_values(values);
    for (int i = 0; i < nW; i++) {
        widget_t *w = &W[i];
        if (w->label_state[0]) {
            const char *name = str(values, w->label_state);
            lv_label_set_text(w->label, *name ? name : "leeg");
        }
        if (!w->state[0]) continue;
        cJSON *v = cJSON_GetObjectItem(values, w->state);
        if (cJSON_IsNumber(v)) {
            int n = v->valueint, held = lv_obj_has_state(w->obj, LV_STATE_PRESSED);
            if (w->hide_empty) { if (n < 0) lv_obj_add_flag(w->card, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(w->card, LV_OBJ_FLAG_HIDDEN); }
            if (n > 0 && w->muted && !held) { w->muted = 0; mute_paint(w->state); }
            if (n < 0) {
                lv_obj_add_state(w->obj, LV_STATE_DISABLED);
                lv_obj_set_style_opa(w->card, LV_OPA_40, 0);
                lv_label_set_text(w->value, "");
                n = 0;
            } else {
                lv_obj_remove_state(w->obj, LV_STATE_DISABLED);
                lv_obj_set_style_opa(w->card, LV_OPA_COVER, 0);
                lv_label_set_text_fmt(w->value, "%d%s", n, w->unit);
            }
            if (held) continue;
            if (!strcmp(w->type, "slider")) lv_slider_set_value(w->obj, n, LV_ANIM_OFF);
            else if (!strcmp(w->type, "knob")) lv_arc_set_value(w->obj, n);
            else if (!strcmp(w->type, "gauge")) lv_bar_set_value(w->obj, n, LV_ANIM_OFF);
        } else if (cJSON_IsString(v) && (!strcmp(w->type, "text") || !strcmp(w->type, "gauge"))) {
            lv_label_set_text(w->value, v->valuestring);
        } else if (cJSON_IsBool(v)) {
            lv_obj_set_style_bg_color(w->card, lv_color_hex(cJSON_IsTrue(v) ? COL_ALERT : w->bg), 0);
        }
    }
}

static lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *f, uint32_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static void plain(lv_obj_t *o, int radius) {
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
}

/* Premium look: gradients, soft shadows, glass or neon edges, and a springy press. */
static lv_style_t st_trans, st_press;
static lv_style_transition_dsc_t tr_dsc;
static const lv_style_prop_t tr_props[] = { LV_STYLE_TRANSFORM_SCALE_X, LV_STYLE_TRANSFORM_SCALE_Y, LV_STYLE_SHADOW_WIDTH, 0 };
static void skin_init(void) {
    static int done;
    if (done) return;
    done = 1;
    lv_style_transition_dsc_init(&tr_dsc, tr_props, lv_anim_path_ease_out, 140, 0, NULL);
    lv_style_init(&st_trans); lv_style_set_transition(&st_trans, &tr_dsc);
    lv_style_set_transform_pivot_x(&st_trans, LV_PCT(50)); lv_style_set_transform_pivot_y(&st_trans, LV_PCT(50));
    lv_style_init(&st_press); lv_style_set_transform_scale_x(&st_press, 238); lv_style_set_transform_scale_y(&st_press, 238);
}
static void skin_colors(lv_obj_t *o, uint32_t base, int active, uint32_t accent) {
    uint32_t top = active ? accent : base;
    if (STYLE == 0) { lv_obj_set_style_bg_color(o, lv_color_hex(top), 0); lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_NONE, 0); return; }
    uint32_t hi = mix(0xffffff, top, STYLE == 2 ? 14 : STYLE == 4 ? 7 : 10), lo = mix(0x000000, top, STYLE == 3 ? 0 : STYLE == 4 ? 55 : 20);
    if (STYLE == 3) { lv_obj_set_style_bg_color(o, lv_color_hex(top), 0); lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_NONE, 0); return; }
    lv_obj_set_style_bg_color(o, lv_color_hex(hi), 0);
    lv_obj_set_style_bg_grad_color(o, lv_color_hex(lo), 0);
    lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, 0);
}
static void skin(lv_obj_t *o, uint32_t base, uint32_t accent, int pressable) {
    skin_init();
    skin_colors(o, base, 0, accent);
    switch (STYLE) {
    case 4:   /* brushed-metal desk panel: dark bevel edge, inner highlight, deep shadow */
        lv_obj_set_style_border_width(o, 2, 0); lv_obj_set_style_border_color(o, lv_color_hex(mix(0xffffff, base, 13)), 0); lv_obj_set_style_border_opa(o, 150, 0);
        lv_obj_set_style_border_side(o, LV_BORDER_SIDE_FULL, 0);
        lv_obj_set_style_outline_width(o, 1, 0); lv_obj_set_style_outline_color(o, lv_color_hex(0x000000), 0); lv_obj_set_style_outline_opa(o, 220, 0);
        lv_obj_set_style_shadow_width(o, 26, 0); lv_obj_set_style_shadow_offset_y(o, 8, 0); lv_obj_set_style_shadow_color(o, lv_color_hex(0x000000), 0); lv_obj_set_style_shadow_opa(o, 170, 0);
        break;
    case 1:
        lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_border_color(o, lv_color_hex(mix(0xffffff, base, 16)), 0); lv_obj_set_style_border_opa(o, 110, 0);
        lv_obj_set_style_shadow_width(o, 22, 0); lv_obj_set_style_shadow_offset_y(o, 6, 0); lv_obj_set_style_shadow_color(o, lv_color_hex(0x000000), 0); lv_obj_set_style_shadow_opa(o, 110, 0);
        break;
    case 2:
        lv_obj_set_style_bg_opa(o, 205, 0);
        lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_border_color(o, lv_color_hex(0xffffff), 0); lv_obj_set_style_border_opa(o, 55, 0);
        lv_obj_set_style_shadow_width(o, 16, 0); lv_obj_set_style_shadow_offset_y(o, 4, 0); lv_obj_set_style_shadow_color(o, lv_color_hex(0x000000), 0); lv_obj_set_style_shadow_opa(o, 70, 0);
        break;
    case 3:
        lv_obj_set_style_border_width(o, 2, 0); lv_obj_set_style_border_color(o, lv_color_hex(accent), 0); lv_obj_set_style_border_opa(o, 170, 0);
        lv_obj_set_style_shadow_width(o, 18, 0); lv_obj_set_style_shadow_color(o, lv_color_hex(accent), 0); lv_obj_set_style_shadow_opa(o, 80, 0);
        break;
    }
    if (pressable && ANIM) { lv_obj_add_style(o, &st_trans, 0); lv_obj_add_style(o, &st_press, LV_STATE_PRESSED); }
}

static const char *symbol_of(const char *name) {
    for (size_t k = 0; k < sizeof ICONS / sizeof *ICONS; k++)
        if (!strcmp(ICONS[k].name, name)) return ICONS[k].symbol;
    return NULL;
}

/* The widget's picture or symbol, if it has one. Returns the object and its height. */
static lv_obj_t *make_icon(lv_obj_t *card, cJSON *it, int def_size, int max_size, int *h) {
    int size = num(it, "iconSize", def_size);
    if (size > max_size) size = max_size;
    if (size < 16) size = 16;
    for (int i = 0; i < nI; i++)
        if (!strcmp(images[i].id, str(it, "image")) && images[i].w > 0) {
            lv_obj_t *box = lv_obj_create(card);
            plain(box, 0);
            lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
            lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_size(box, size, size);
            lv_obj_t *img = lv_image_create(box);
            lv_image_set_src(img, &images[i].dsc);
            lv_image_set_scale(img, size * 256 / images[i].w);
            lv_obj_center(img);
            *h = size;
            return box;
        }
    const char *sym = symbol_of(str(it, "icon"));
    if (!sym) { *h = 0; return NULL; }
    const lv_font_t *f = size >= 40 ? &lv_font_montserrat_48 : size >= 26 ? &lv_font_montserrat_28 : &lv_font_montserrat_20;
    lv_obj_t *l = text(card, sym, f, color(it, "iconColor", COL_TEXT));
    *h = lv_font_get_line_height(f);
    return l;
}

/* LED level meter like a mixing desk: coloured segments, blue at the bottom up to red, with a falling peak mark. */
static uint32_t led_col(int k, int n) {
    static const uint32_t stop[] = { 0x1f4dff, 0x14b8ff, 0x1fd65f, 0xf6dd0b, 0xff8a1c, 0xff2b2b };
    int pos = k * 1000 / (n > 1 ? n - 1 : 1), seg = pos * 5 / 1000, t = (pos * 5 - seg * 1000) * 100 / 1000;
    if (seg > 4) return stop[5];
    return mix(stop[seg + 1], stop[seg], t);
}
static void led_paint(lv_layer_t *layer, const lv_area_t *ca, int shown, int peak) {
    lv_area_t c = *ca;
    int cw = lv_area_get_width(&c), ch = lv_area_get_height(&c), hor = cw > ch, pad = 4, gp = 2;
    int len = (hor ? cw : ch) - 2 * pad;
    int n = len / 9; if (n < 4) n = 4;
    int sl = (len - (n - 1) * gp) / n; if (sl < 2) sl = 2;
    int lit = (shown * n + 50) / 100, pk = (peak * n + 50) / 100;
    for (int k = 0; k < n; k++) {
        lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
        d.radius = 2; d.bg_color = lv_color_hex(led_col(k, n));
        int on = k < lit || (k == pk - 1 && pk > lit);
        d.bg_opa = on ? 255 : 38;
        lv_area_t a;
        if (hor) { a.x1 = c.x1 + pad + k * (sl + gp); a.x2 = a.x1 + sl - 1; a.y1 = c.y1 + pad; a.y2 = c.y2 - pad; }
        else { a.y2 = c.y2 - pad - k * (sl + gp); a.y1 = a.y2 - sl + 1; a.x1 = c.x1 + pad; a.x2 = c.x2 - pad; }
        lv_draw_rect(layer, &d, &a);
    }
}
static void meter_draw(lv_event_t *e) {
    lv_obj_t *o = lv_event_get_target(e);
    widget_t *w = lv_obj_get_user_data(o);
    if (!w) return;
    lv_area_t c; lv_obj_get_coords(o, &c);
    led_paint(lv_event_get_layer(e), &c, w->shown, w->peak);
}
/* gauge bar drawn as LED segments in a dark housing */
static void gauge_draw(lv_event_t *e) {
    lv_obj_t *o = lv_event_get_target(e);
    lv_area_t c; lv_obj_get_coords(o, &c);
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.radius = 5; d.bg_color = lv_color_hex(0x050507); d.border_width = 1; d.border_color = lv_color_hex(0x2c2c32);
    lv_draw_rect(lv_event_get_layer(e), &d, &c);
    int mx = lv_bar_get_max_value(o), v = lv_bar_get_value(o);
    led_paint(lv_event_get_layer(e), &c, mx > 0 ? v * 100 / mx : 0, 0);
}

/* A real rotary knob: scale ticks, a ribbed metal cap with a bright pointer. */
static void knob_pre(lv_event_t *e) {
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c; lv_obj_get_coords(o, &c);
    float cx = (c.x1 + c.x2) / 2.0f, cy = (c.y1 + c.y2) / 2.0f, R = lv_area_get_width(&c) / 2.0f;
    int a0 = lv_arc_get_bg_angle_start(o), a1 = lv_arc_get_bg_angle_end(o), sweep = ((a1 - a0) % 360 + 360) % 360;
    for (int i = 0; i <= 10; i++) {
        float a = (a0 + sweep * i / 10.0f) * 3.14159265f / 180.0f, ca = cosf(a), sa = sinf(a);
        lv_draw_line_dsc_t l; lv_draw_line_dsc_init(&l);
        l.color = lv_color_hex(i % 5 == 0 ? 0xb4b7c2 : 0x6d707a); l.width = i % 5 == 0 ? 2 : 1;
        l.p1.x = cx + ca * R * 0.86f; l.p1.y = cy + sa * R * 0.86f;
        l.p2.x = cx + ca * R * (i % 5 == 0 ? 0.74f : 0.80f); l.p2.y = cy + sa * R * (i % 5 == 0 ? 0.74f : 0.80f);
        lv_draw_line(layer, &l);
    }
}
static void knob_post(lv_event_t *e) {
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c; lv_obj_get_coords(o, &c);
    float cx = (c.x1 + c.x2) / 2.0f, cy = (c.y1 + c.y2) / 2.0f, R = lv_area_get_width(&c) / 2.0f, r = R * 0.62f;
    int a0 = lv_arc_get_bg_angle_start(o), a1 = lv_arc_get_bg_angle_end(o), sweep = ((a1 - a0) % 360 + 360) % 360;
    int mn = lv_arc_get_min_value(o), mx = lv_arc_get_max_value(o), v = lv_arc_get_value(o);
    float ang = (a0 + sweep * (float)(v - mn) / (mx > mn ? mx - mn : 1)) * 3.14159265f / 180.0f;
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    lv_area_t a = { (int32_t)(cx - r), (int32_t)(cy - r), (int32_t)(cx + r), (int32_t)(cy + r) };
    int jog = R > 110;
    d.radius = LV_RADIUS_CIRCLE; d.bg_color = lv_color_hex(0x0a0a0c); d.border_width = 0;
    d.shadow_width = 16; d.shadow_offset_y = 6; d.shadow_color = lv_color_hex(0x000000); d.shadow_opa = 200;
    lv_draw_rect(layer, &d, &a);
    for (int i = 0; i < 36; i++) {                                  /* grip ribs round the rim */
        float t = i * 6.2831853f / 36.0f;
        lv_draw_line_dsc_t l; lv_draw_line_dsc_init(&l);
        l.color = lv_color_hex(jog ? (i % 2 ? 0x1b1c21 : 0x34353c) : (i % 2 ? 0x15161a : 0x2e3037)); l.width = 2;
        l.p1.x = cx + cosf(t) * r * 0.90f; l.p1.y = cy + sinf(t) * r * 0.90f;
        l.p2.x = cx + cosf(t) * r * 0.99f; l.p2.y = cy + sinf(t) * r * 0.99f;
        lv_draw_line(layer, &l);
    }
    lv_draw_rect_dsc_init(&d);
    float r2 = r * 0.84f;
    lv_area_t b = { (int32_t)(cx - r2), (int32_t)(cy - r2), (int32_t)(cx + r2), (int32_t)(cy + r2) };
    d.radius = LV_RADIUS_CIRCLE; d.bg_color = lv_color_hex(jog ? 0xe3e5ea : 0x3b3d45); d.bg_grad.dir = LV_GRAD_DIR_VER;
    d.bg_grad.stops_count = 2; d.bg_grad.stops[0].color = lv_color_hex(jog ? 0xe3e5ea : 0x3b3d45); d.bg_grad.stops[0].frac = 0; d.bg_grad.stops[0].opa = LV_OPA_COVER; d.bg_grad.stops[1].opa = LV_OPA_COVER;
    d.bg_grad.stops[1].color = lv_color_hex(jog ? 0x80838d : 0x0e0f12); d.bg_grad.stops[1].frac = 255;
    d.border_width = 1; d.border_color = lv_color_hex(0x0a0a0c);
    lv_draw_rect(layer, &d, &b);
    if (jog) {   /* red centre label like the platter of a turntable */
        float r3 = r2 * 0.34f;
        lv_draw_rect_dsc_t rd; lv_draw_rect_dsc_init(&rd);
        lv_area_t ra = { (int32_t)(cx - r3 * 1.45f), (int32_t)(cy - r3 * 1.45f), (int32_t)(cx + r3 * 1.45f), (int32_t)(cy + r3 * 1.45f) };
        rd.radius = LV_RADIUS_CIRCLE; rd.bg_color = lv_color_hex(0x15161a); rd.border_width = 0;
        lv_draw_rect(layer, &rd, &ra);
        lv_area_t rb = { (int32_t)(cx - r3), (int32_t)(cy - r3), (int32_t)(cx + r3), (int32_t)(cy + r3) };
        rd.bg_color = lv_color_hex(0xe5452b);
        lv_draw_rect(layer, &rd, &rb);
    }
    lv_draw_line_dsc_t l; lv_draw_line_dsc_init(&l);
    l.width = 4; l.color = lv_color_hex(jog ? 0x15161a : 0xf4f4f6); l.round_start = l.round_end = 1;
    l.p1.x = cx + cosf(ang) * r2 * (jog ? 0.55f : 0.30f); l.p1.y = cy + sinf(ang) * r2 * (jog ? 0.55f : 0.30f);
    l.p2.x = cx + cosf(ang) * r2 * 0.92f; l.p2.y = cy + sinf(ang) * r2 * 0.92f;
    lv_draw_line(layer, &l);
}

/* Grab the cap anywhere and turn it: the value follows the finger's angle around the centre. */
static void knob_turn(lv_event_t *e) {
    lv_obj_t *o = lv_event_get_target(e);
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t pt; lv_indev_get_point(in, &pt);
    lv_area_t c; lv_obj_get_coords(o, &c);
    float dx = pt.x - (c.x1 + c.x2) / 2.0f, dy = pt.y - (c.y1 + c.y2) / 2.0f;
    if (dx * dx + dy * dy < 16) return;
    int a0 = lv_arc_get_bg_angle_start(o), a1 = lv_arc_get_bg_angle_end(o), sweep = ((a1 - a0) % 360 + 360) % 360;
    float ang = atan2f(dy, dx) * 180.0f / 3.14159265f;
    float rel = fmodf(ang - a0 + 720.0f, 360.0f);
    if (rel > sweep) rel = rel > sweep + (360 - sweep) / 2.0f ? 0 : (float)sweep;   /* in the gap: stick to the nearest end */
    int mn = lv_arc_get_min_value(o), mx = lv_arc_get_max_value(o);
    int v = mn + (int)(rel * (mx - mn) / sweep + 0.5f);
    if (v != lv_arc_get_value(o)) { lv_arc_set_value(o, v); lv_obj_send_event(o, LV_EVENT_VALUE_CHANGED, NULL); }
}

static lv_obj_t *make_meter(widget_t *w, lv_obj_t *card, int cw, int ch) {
    lv_obj_t *b = lv_obj_create(card);
    lv_obj_set_size(b, cw, ch);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x050507), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x2c2c32), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(b, w);
    lv_obj_add_event_cb(b, meter_draw, LV_EVENT_DRAW_MAIN, NULL);
    return b;
}

/* A real fader: scale marks beside the groove and a ribbed cap with a light centre line. */
static void fader_pre(lv_event_t *e) {
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c; lv_obj_get_coords(o, &c);
    int h = lv_area_get_height(&c), cx = (c.x1 + c.x2) / 2;
    for (int i = 0; i <= 20; i++) {
        int y = c.y2 - h * i / 20, major = i % 5 == 0;
        for (int side = -1; side <= 1; side += 2) {
            lv_draw_line_dsc_t l; lv_draw_line_dsc_init(&l);
            l.color = lv_color_hex(major ? 0xb4b7c2 : 0x6d707a); l.width = major ? 2 : 1;
            int x0 = cx + side * 12, x1 = cx + side * (major ? 26 : 20);
            l.p1.x = x0; l.p1.y = y; l.p2.x = x1; l.p2.y = y;
            lv_draw_line(layer, &l);
        }
    }
}
static void fader_post(lv_event_t *e) {
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c; lv_obj_get_coords(o, &c);
    int h = lv_area_get_height(&c), cx = (c.x1 + c.x2) / 2;
    int range = lv_slider_get_max_value(o) - lv_slider_get_min_value(o);
    int cy = c.y2 - h * (lv_slider_get_value(o) - lv_slider_get_min_value(o)) / (range ? range : 1);
    static const int off[] = { -10, -6, -2, 2, 6, 10 };
    for (int i = 0; i < 6; i++) {
        lv_draw_line_dsc_t l; lv_draw_line_dsc_init(&l);
        l.width = 2; l.color = lv_color_hex(0x050506);
        l.p1.x = cx - 24; l.p2.x = cx + 24; l.p1.y = l.p2.y = cy + off[i];
        lv_draw_line(layer, &l);
        l.width = 1; l.color = lv_color_hex(0x4a4c56);
        l.p1.y = l.p2.y = cy + off[i] + 2;
        lv_draw_line(layer, &l);
    }
    lv_draw_line_dsc_t l; lv_draw_line_dsc_init(&l);
    l.width = 3; l.color = lv_color_hex(0xf4f4f6);
    l.p1.x = cx - 24; l.p2.x = cx + 24; l.p1.y = l.p2.y = cy;
    lv_draw_line(layer, &l);
}

static void led_event(lv_event_t *e) {
    widget_t *w = lv_event_get_user_data(e);
    int on = lv_event_get_code(e) == LV_EVENT_PRESSED;
    lv_obj_set_style_bg_opa(w->led, on ? 255 : 70, 0);
    lv_obj_set_style_shadow_width(w->led, on ? 18 : 0, 0);
    lv_obj_set_style_shadow_opa(w->led, 200, 0);
}

static void add_widget0(lv_obj_t *parent, cJSON *it, int cols, int rows, int aw, int ah, int gap) {
    if (nW == MAX_W) return;
    widget_t *w = &W[nW++];
    memset(w, 0, sizeof *w);
    snprintf(w->type, sizeof w->type, "%s", str(it, "type"));
    snprintf(w->action, sizeof w->action, "%s", str(it, "action"));
    snprintf(w->state, sizeof w->state, "%s", str(it, "state"));
    snprintf(w->label_state, sizeof w->label_state, "%s", str(it, "label_state"));
    { cJSON *u = cJSON_GetObjectItem(it, "unit"); snprintf(w->unit, sizeof w->unit, "%s", cJSON_IsString(u) ? u->valuestring : "%"); }
    w->max = num(it, "max", 100);
    if (w->max < 1) w->max = 100;
    int gx = num(it, "x", 0), gy = num(it, "y", 0), gw = num(it, "w", 1), gh = num(it, "h", 1);
    int x = gx * aw / cols, y = gy * ah / rows;
    int iw = (gx + gw) * aw / cols - x - gap, ih = (gy + gh) * ah / rows - y - gap;

    int is_btn = !strcmp(w->type, "button");
    int show_label = !cJSON_IsTrue(cJSON_GetObjectItem(it, "hideLabel"));
    int show_value = !cJSON_IsTrue(cJSON_GetObjectItem(it, "hideValue"));
    cJSON *mf = cJSON_GetObjectItem(it, "meter");
    const char *stt = str(it, "state");
    int levelled = !strcmp(stt, "volume") || !strcmp(stt, "mic") || !strncmp(stt, "app", 3);
    int meter = !is_btn && (cJSON_IsTrue(mf) || (levelled && !strcmp(w->type, "slider") && !cJSON_IsFalse(mf)));
    uint32_t accent = is_btn ? COL_ACCENT : color(it, "color", COL_ACCENT);
    w->bg = color(it, is_btn ? "color" : "bg", COL_CARD);
    const char *ts = str(it, "textSize");
    const lv_font_t *font = *ts == 's' ? &lv_font_montserrat_16 : *ts == 'l' ? &lv_font_montserrat_28 : &lv_font_montserrat_20;
    int lh = lv_font_get_line_height(font);

    lv_obj_t *card = is_btn ? lv_button_create(parent) : lv_obj_create(parent);
    w->card = card;
    plain(card, RADIUS);
    lv_obj_set_pos(card, x + gap / 2, y + gap / 2);
    lv_obj_set_size(card, iw, ih);
    lv_obj_set_style_bg_color(card, lv_color_hex(w->bg), 0);
    skin(card, w->bg, accent, is_btn);
    if (STYLE == 4 && is_btn) {   /* backlit rubber pad, like the performance pads of a DJ controller */
        uint32_t dark = 0x0d0f15;
        lv_obj_set_style_radius(card, RADIUS < 14 ? RADIUS : 14, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(mix(accent, dark, 46)), 0);
        lv_obj_set_style_bg_grad_color(card, lv_color_hex(mix(accent, dark, 22)), 0);
        lv_obj_set_style_bg_grad_dir(card, LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_border_width(card, 2, 0); lv_obj_set_style_border_color(card, lv_color_hex(mix(accent, 0xffffff, 70)), 0); lv_obj_set_style_border_opa(card, 110, 0);
        lv_obj_set_style_shadow_width(card, 22, 0); lv_obj_set_style_shadow_offset_y(card, 0, 0);
        lv_obj_set_style_shadow_color(card, lv_color_hex(accent), 0); lv_obj_set_style_shadow_opa(card, 80, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(mix(accent, 0xffffff, 80)), LV_STATE_PRESSED);
        lv_obj_set_style_bg_grad_color(card, lv_color_hex(mix(accent, dark, 62)), LV_STATE_PRESSED);
        lv_obj_set_style_shadow_width(card, 44, LV_STATE_PRESSED); lv_obj_set_style_shadow_opa(card, 220, LV_STATE_PRESSED);
    }
    w->label = text(card, str(it, "label"), font, is_btn ? COL_TEXT : COL_DIM);
    lv_label_set_long_mode(w->label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(w->label, iw > 20 ? iw - 16 : iw);
    lv_obj_set_height(w->label, lh);
    lv_obj_set_style_text_align(w->label, LV_TEXT_ALIGN_CENTER, 0);
    if (!show_label) lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
    w->value = text(card, "", &lv_font_montserrat_48, COL_TEXT);
    if (!show_value) lv_obj_add_flag(w->value, LV_OBJ_FLAG_HIDDEN);

    if (!strcmp(w->type, "weather")) {
        lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->value, LV_OBJ_FLAG_HIDDEN);
        w->obj = card;
        extras_weather(card, iw, ih, w->state);
        return;
    }
    if (!strcmp(w->type, "worldmap")) {
        lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->value, LV_OBJ_FLAG_HIDDEN);
        w->obj = card;
        extras_worldmap(card, iw, ih, w->state);
        return;
    }
    if (!strcmp(w->type, "music")) {
        lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->value, LV_OBJ_FLAG_HIDDEN);
        w->obj = card;
        extras_music(card, iw, ih, w->state);
        return;
    }
    if (!strcmp(w->type, "draw")) {
        lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->value, LV_OBJ_FLAG_HIDDEN);
        w->obj = card;
        extras_draw(card, iw, ih, num(it, "monitor", 1));
        return;
    }
    if (!strcmp(w->type, "mirror")) {
        lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->value, LV_OBJ_FLAG_HIDDEN);
        w->obj = card;
        extras_mirror(card, iw, ih, num(it, "monitor", 1), num(it, "fps", 30));
        return;
    }
    if (!strcmp(w->type, "camera")) {
        lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->value, LV_OBJ_FLAG_HIDDEN);
        w->obj = card;
        if (!strncmp(str(it, "source"), "tablet", 6)) { extras_selfcam(card, iw, ih, !strcmp(str(it, "source"), "tablet-rear"), num(it, "mirror", 1), num(it, "fps", 15)); return; }
        extras_camera(card, iw, ih, str(it, "ssid")[0] ? str(it, "ssid") : "Spotter_2264A-KG3384", str(it, "pass"),
                      str(it, "url")[0] ? str(it, "url") : "rtsp://192.168.11.123/1/h264major", num(it, "fps", 15));
        return;
    }
    if (!strcmp(w->type, "clipboard") || !strcmp(w->type, "audioout")) {
        lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->value, LV_OBJ_FLAG_HIDDEN);
        w->obj = card;
        if (!strcmp(w->type, "clipboard")) extras_clipboard(card, iw, ih, it); else extras_audioout(card, iw, ih, it);
        return;
    }
    if (!strcmp(w->type, "bluetooth")) {
        lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->value, LV_OBJ_FLAG_HIDDEN);
        w->obj = card;
        extras_bluetooth(card, iw, ih);
        return;
    }
    if (!strcmp(w->type, "game")) {
        lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->value, LV_OBJ_FLAG_HIDDEN);
        w->obj = card;
        extras_game(card, str(it, "game"), iw, ih, accent, COL_TEXT);
        return;
    }
    int icon_h = 0;
    int room = ih - (show_label ? lh + 12 : 0) - 16;
    if (room > iw - 16) room = iw - 16;
    lv_obj_t *icon = make_icon(card, it, is_btn ? 48 : 36, is_btn ? room : ih / 3, &icon_h);

    if (is_btn) {
        w->obj = card;
        lv_obj_set_style_bg_color(card, lv_color_hex(mix(0xffffff, w->bg, 18)), LV_STATE_PRESSED);
        int total = icon_h + (show_label ? lh + (icon ? 10 : 0) : 0), top = -total / 2;
        if (icon) lv_obj_align(icon, LV_ALIGN_CENTER, 0, top + icon_h / 2);
        lv_obj_align(w->label, LV_ALIGN_CENTER, 0, top + total - lh / 2);
        lv_obj_add_event_cb(card, on_event, LV_EVENT_CLICKED, w);
        lv_obj_add_event_cb(card, on_feel, LV_EVENT_PRESSED, w);
        return;
    }

    int top = 12;
    if (icon) { lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, top); top += icon_h + 6; }
    if (show_label) { lv_obj_align(w->label, LV_ALIGN_TOP_MID, 0, top); top += lh + 10; }
    int bottom = show_value ? 68 : 16;
    int space = ih - top - bottom;
    if (space < 30) space = 30;

    if (!strcmp(w->type, "slider")) {
        int flat = iw > ih * 13 / 10, fader = 0;
        w->obj = lv_slider_create(card);
        if (flat) {
            int th = space - (meter ? 20 : 0);
            if (th > 56) th = 56;
            if (th < 18) th = 18;
            int y0 = top + (space - th - (meter ? 20 : 0)) / 2;
            lv_obj_set_size(w->obj, iw - 40, th);
            lv_obj_align(w->obj, LV_ALIGN_TOP_MID, 0, y0);
            if (meter) {
                w->meter = make_meter(w, card, iw - 40, 12);
                lv_obj_align(w->meter, LV_ALIGN_TOP_MID, 0, y0 + th + 10);
            }
        } else {
            /* vertical fader: slim groove, wide cap, LED meter beside it */
            int capw = iw > 170 ? 56 : 44, mw = meter ? (iw > 170 ? 30 : 22) : 0, mg = meter ? 12 : 0;
            if (capw + mg + mw > iw - 10) capw = iw - 10 - mg - mw;
            if (capw < 30) capw = 30;
            fader = capw;
            int total = capw + mg + mw;
            lv_obj_set_size(w->obj, 12, space - 30 > 40 ? space - 30 : 40);
            lv_obj_align(w->obj, LV_ALIGN_TOP_MID, -total / 2 + capw / 2, top + 15);
            if (meter) {
                w->meter = make_meter(w, card, mw, space);
                lv_obj_align(w->meter, LV_ALIGN_TOP_MID, total / 2 - mw / 2, top);
            }
        }
        lv_obj_set_style_radius(w->obj, RADIUS < 16 ? RADIUS : 16, LV_PART_MAIN);
        lv_obj_set_style_radius(w->obj, RADIUS < 16 ? RADIUS : 16, LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(w->obj, LV_OPA_TRANSP, LV_PART_KNOB);
        lv_obj_set_style_bg_color(w->obj, lv_color_hex(accent), LV_PART_MAIN);
        lv_obj_set_style_bg_color(w->obj, lv_color_hex(accent), LV_PART_INDICATOR);
        lv_obj_set_ext_click_area(w->obj, iw / 6);
        if (fader) {
            int pw = (fader - 12) / 2;
            lv_obj_set_style_radius(w->obj, 6, LV_PART_MAIN);
            lv_obj_set_style_bg_color(w->obj, lv_color_hex(0x040405), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(w->obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_border_width(w->obj, 1, LV_PART_MAIN);
            lv_obj_set_style_border_color(w->obj, lv_color_hex(0x34343a), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(w->obj, 70, LV_PART_INDICATOR);
            lv_obj_set_style_bg_grad_dir(w->obj, LV_GRAD_DIR_NONE, LV_PART_INDICATOR);
            lv_obj_set_style_bg_opa(w->obj, LV_OPA_COVER, LV_PART_KNOB);
            lv_obj_set_style_bg_color(w->obj, lv_color_hex(0x4a4c55), LV_PART_KNOB);
            lv_obj_set_style_bg_grad_color(w->obj, lv_color_hex(0x121316), LV_PART_KNOB);
            lv_obj_set_style_bg_grad_dir(w->obj, LV_GRAD_DIR_VER, LV_PART_KNOB);
            lv_obj_set_style_radius(w->obj, 5, LV_PART_KNOB);
            lv_obj_set_style_border_width(w->obj, 1, LV_PART_KNOB);
            lv_obj_set_style_border_color(w->obj, lv_color_hex(0x0a0a0c), LV_PART_KNOB);
            lv_obj_set_style_shadow_width(w->obj, 14, LV_PART_KNOB);
            lv_obj_set_style_shadow_offset_y(w->obj, 5, LV_PART_KNOB);
            lv_obj_set_style_shadow_opa(w->obj, 200, LV_PART_KNOB);
            lv_obj_set_style_shadow_color(w->obj, lv_color_hex(0x000000), LV_PART_KNOB);
            lv_obj_set_style_pad_left(w->obj, pw, LV_PART_KNOB);
            lv_obj_set_style_pad_right(w->obj, pw, LV_PART_KNOB);
            lv_obj_set_style_pad_top(w->obj, 9, LV_PART_KNOB);
            lv_obj_set_style_pad_bottom(w->obj, 9, LV_PART_KNOB);
            lv_obj_add_event_cb(w->obj, fader_pre, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
            lv_obj_add_event_cb(w->obj, fader_post, LV_EVENT_DRAW_POST, NULL);
        }
        lv_obj_align(w->value, LV_ALIGN_BOTTOM_MID, 0, -12);
    } else if (!strcmp(w->type, "gauge") || !strcmp(w->type, "text")) {
        lv_obj_set_style_text_font(w->value, ih < 150 ? &lv_font_montserrat_28 : &lv_font_montserrat_48, 0);
        lv_label_set_long_mode(w->value, LV_LABEL_LONG_DOT);
        lv_obj_set_width(w->value, iw > 24 ? iw - 16 : iw);
        lv_obj_set_style_text_align(w->value, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(w->value, lv_color_hex(accent), 0);
        lv_obj_align(w->value, LV_ALIGN_CENTER, 0, show_label ? 10 : 0);
        if (w->type[0] == 'g') {
            w->obj = lv_bar_create(card);
            lv_bar_set_range(w->obj, 0, w->max);
            lv_obj_set_size(w->obj, iw > 60 ? iw - 40 : iw - 10, 12);
            lv_obj_align(w->obj, LV_ALIGN_BOTTOM_MID, 0, -16);
            lv_obj_set_style_radius(w->obj, 6, LV_PART_MAIN);
            lv_obj_set_style_radius(w->obj, 6, LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(w->obj, lv_color_hex(accent), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(w->obj, 50, LV_PART_MAIN);
            lv_obj_set_style_bg_color(w->obj, lv_color_hex(accent), LV_PART_INDICATOR);
            if (STYLE == 4) {
                lv_obj_set_style_bg_opa(w->obj, 0, LV_PART_MAIN); lv_obj_set_style_bg_opa(w->obj, 0, LV_PART_INDICATOR);
                lv_obj_set_height(w->obj, 18);
                lv_obj_add_event_cb(w->obj, gauge_draw, LV_EVENT_DRAW_MAIN_END, NULL);
            }
        } else {
            w->obj = card;
        }
        return;
    } else {
        w->obj = lv_arc_create(card);
        int avail_h = ih - top - 16, avail_w = iw - (meter ? 56 : 24);
        if (STYLE == 4 && show_value) avail_h -= 34;
        int d = avail_w < avail_h ? avail_w : avail_h;
        if (d < 40) d = 40;
        lv_obj_set_size(w->obj, d, d);
        lv_obj_align(w->obj, LV_ALIGN_TOP_MID, meter ? -14 : 0, top + (avail_h - d) / 2);
        lv_obj_set_style_arc_width(w->obj, d / 12, LV_PART_MAIN);
        lv_obj_set_style_arc_width(w->obj, d / 12, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(w->obj, lv_color_hex(accent), LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(w->obj, lv_color_hex(mix(accent, w->bg, 18)), LV_PART_MAIN);
        lv_obj_set_style_bg_color(w->obj, lv_color_hex(COL_TEXT), LV_PART_KNOB);
        if (STYLE == 4) {
            lv_obj_set_style_bg_opa(w->obj, 0, LV_PART_KNOB);
            lv_obj_set_style_arc_width(w->obj, d / 22 > 6 ? d / 22 : 6, LV_PART_MAIN);
            lv_obj_set_style_arc_width(w->obj, d / 22 > 6 ? d / 22 : 6, LV_PART_INDICATOR);
            lv_obj_set_style_arc_color(w->obj, lv_color_hex(0x050507), LV_PART_MAIN);
            lv_obj_set_style_arc_opa(w->obj, 255, LV_PART_MAIN);
            lv_obj_add_event_cb(w->obj, knob_pre, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
            lv_obj_add_event_cb(w->obj, knob_post, LV_EVENT_DRAW_POST, NULL);
            lv_obj_add_event_cb(w->obj, knob_turn, LV_EVENT_PRESSING, NULL);
            lv_obj_add_event_cb(w->obj, knob_turn, LV_EVENT_PRESSED, NULL);
        }
        if (STYLE == 4) lv_obj_align(w->value, LV_ALIGN_BOTTOM_MID, 0, -8); else lv_obj_align_to(w->value, w->obj, LV_ALIGN_CENTER, -30, 0);
        if (meter) {
            w->meter = make_meter(w, card, 20, avail_h - 20);
            lv_obj_align(w->meter, LV_ALIGN_TOP_RIGHT, -16, top + 10);
        }
    }
    lv_obj_add_event_cb(w->obj, on_event, LV_EVENT_VALUE_CHANGED, w);
    lv_obj_add_event_cb(w->obj, on_feel, LV_EVENT_PRESSED, w);
    lv_obj_add_event_cb(w->obj, on_feel, LV_EVENT_VALUE_CHANGED, w);
}

static int style_code(const char *s) { return !strcmp(s, "flat") ? 0 : !strcmp(s, "soft") ? 1 : !strcmp(s, "glass") ? 2 : !strcmp(s, "neon") ? 3 : 4; }
static int yes(cJSON *o, const char *k) { return cJSON_IsTrue(cJSON_GetObjectItem(o, k)); }

/* Per-widget look and behaviour options from the profile (all optional). */
static void style_post(widget_t *w, cJSON *it) {
    lv_obj_t *c = w->card;
    if (!c) return;
    int is_btn = !strcmp(w->type, "button");
    w->confirm = yes(it, "confirm"); w->cooldown = num(it, "cooldown", 0); w->silent = yes(it, "silent"); w->hide_empty = yes(it, "hideEmpty"); w->snap = num(it, "step", 0);
    snprintf(w->done, sizeof w->done, "%s", str(it, "doneText"));
    snprintf(w->confirm_text, sizeof w->confirm_text, "%s", str(it, "confirmText"));
    snprintf(w->long_action, sizeof w->long_action, "%s", str(it, "longAction"));
    if (w->long_action[0]) lv_obj_add_event_cb(c, on_long, LV_EVENT_LONG_PRESSED, w);
    if (yes(it, "hidden")) lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    int op = num(it, "opacity", 100);
    if (op < 100) lv_obj_set_style_bg_opa(c, op <= 0 ? 0 : op * 255 / 100, 0);
    int bw = num(it, "border", -1);
    const char *bc = str(it, "borderColor");
    if (bw < 0 && bc[0]) bw = 2;
    if (bw >= 0) { lv_obj_set_style_border_width(c, bw, 0); lv_obj_set_style_border_opa(c, 255, 0); }
    if (bc[0]) lv_obj_set_style_border_color(c, lv_color_hex(color(it, "borderColor", 0xffffff)), 0);
    int rd = num(it, "radius", -1);
    if (rd >= 0) lv_obj_set_style_radius(c, rd, 0);
    if (yes(it, "glow")) {
        lv_obj_set_style_shadow_width(c, 34, 0); lv_obj_set_style_shadow_spread(c, 3, 0); lv_obj_set_style_shadow_offset_y(c, 0, 0);
        lv_obj_set_style_shadow_color(c, lv_color_hex(color(it, "glowColor", COL_ACCENT)), 0); lv_obj_set_style_shadow_opa(c, 210, 0);
    }
    if (str(it, "color2")[0]) {
        lv_obj_set_style_bg_grad_color(c, lv_color_hex(color(it, "color2", w->bg)), 0);
        lv_obj_set_style_bg_grad_dir(c, yes(it, "gradH") ? LV_GRAD_DIR_HOR : LV_GRAD_DIR_VER, 0);
    }
    if (str(it, "pressColor")[0]) { lv_obj_set_style_bg_color(c, lv_color_hex(color(it, "pressColor", w->bg)), LV_STATE_PRESSED); lv_obj_set_style_bg_grad_color(c, lv_color_hex(color(it, "pressColor", w->bg)), LV_STATE_PRESSED); }
    int ps = num(it, "pressScale", -1);
    if (ps >= 0) {
        int sc = 256 * (100 - (ps > 40 ? 40 : ps)) / 100;
        lv_obj_set_style_transform_pivot_x(c, LV_PCT(50), 0); lv_obj_set_style_transform_pivot_y(c, LV_PCT(50), 0);
        lv_obj_set_style_transform_scale_x(c, sc, LV_STATE_PRESSED); lv_obj_set_style_transform_scale_y(c, sc, LV_STATE_PRESSED);
    }
    if (w->label && !lv_obj_has_flag(w->label, LV_OBJ_FLAG_HIDDEN)) {
        if (str(it, "textColor")[0]) lv_obj_set_style_text_color(w->label, lv_color_hex(color(it, "textColor", COL_TEXT)), 0);
        if (yes(it, "upper")) {
            char b[128]; snprintf(b, sizeof b, "%s", str(it, "label"));
            for (char *q = b; *q; q++) if (*q >= 'a' && *q <= 'z') *q -= 32;
            lv_label_set_text(w->label, b);
        }
        const char *lp = str(it, "labelPos");
        if (is_btn && *lp == 't') lv_obj_align(w->label, LV_ALIGN_TOP_MID, 0, 12);
        else if (is_btn && *lp == 'b') lv_obj_align(w->label, LV_ALIGN_BOTTOM_MID, 0, -12);
    }
    if (w->value && !lv_obj_has_flag(w->value, LV_OBJ_FLAG_HIDDEN)) {
        if (str(it, "valueColor")[0]) lv_obj_set_style_text_color(w->value, lv_color_hex(color(it, "valueColor", COL_TEXT)), 0);
        const char *vs = str(it, "valueSize");
        if (*vs) lv_obj_set_style_text_font(w->value, *vs == 's' ? &lv_font_montserrat_20 : *vs == 'm' ? &lv_font_montserrat_28 : &lv_font_montserrat_48, 0);
    }
}

static void add_widget(lv_obj_t *parent, cJSON *it, int cols, int rows, int aw, int ah, int gap) {
    int saved = STYLE, idx = nW;
    if (str(it, "look")[0]) STYLE = style_code(str(it, "look"));
    add_widget0(parent, it, cols, rows, aw, ah, gap);
    STYLE = saved;
    if (nW > idx) style_post(&W[idx], it);
}

/* Meters jump up at once and fall back smoothly. */
static void animate_meters(void) {
    static uint32_t last;
    if (lv_tick_elaps(last) < 33) return;
    last = lv_tick_get();
    for (int i = 0; i < nW; i++) {
        widget_t *w = &W[i];
        if (!w->meter) continue;
        int next = w->target > w->shown ? w->target : w->shown - 6;
        if (next < w->target) next = w->target;
        int pk = w->peak;
        if (next >= pk) { pk = next; w->peak_at = lv_tick_get(); }
        else if (lv_tick_elaps(w->peak_at) > 700) pk -= 3;
        if (pk < next) pk = next;
        if (next == w->shown && pk == w->peak) continue;
        w->shown = next; w->peak = pk;
        lv_obj_invalidate(w->meter);
    }
}

#ifdef __linux__
static int sound_level;
static int osd_unsent;
#endif
/* The cable is out: drop the Stream Deck UI (its widgets talk to the PC) before the home screen takes over. */
static void teardown_ui(void) {
    launcher_close_app();
    extras_reset();
    lv_obj_clean(lv_screen_active());
    nW = nP = 0; status = NULL; tabstrip = NULL;
}

static void update_status(void) {
    if (!status) return;
    char h[96], b[160]; hud_text2(h, sizeof h, ui_clock, ui_batt, ui_24h);
    const char *conn = ws_connected() ? "verbonden" : "geen verbinding";
    if (ui_stat && h[0]) snprintf(b, sizeof b, "%s\n%s", h, conn); else if (ui_stat) snprintf(b, sizeof b, "%s", conn); else snprintf(b, sizeof b, "%s", h);
    lv_label_set_text(status, b);
}

/* The voice helper: a small microphone in the top bar while it waits for "he Hakim" (grey), blue with a glowing screen edge and
   a banner while it listens to a command. Lives on the top layer, so it is visible on every page. */
static lv_obj_t *hk_mic, *hk_part[3], *hk_edge, *hk_pill, *hk_dot;
static int hk_state = -1, hk_x, hk_y;
static lv_obj_t *hk_box(lv_obj_t *par, int x, int y, int w, int h, int r) {
    lv_obj_t *o = lv_obj_create(par); lv_obj_remove_style_all(o); lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h); lv_obj_set_style_radius(o, r, 0); return o;
}
static void hk_pulse(void *o, int32_t v) { lv_obj_set_style_bg_opa(o, v, 0); }
static void hakim_show(int st) {
    if (!hk_mic) {
        hk_mic = hk_box(lv_layer_top(), 0, 0, 18, 24, 0);
        hk_part[0] = hk_box(hk_mic, 5, 0, 8, 14, 4); hk_part[1] = hk_box(hk_mic, 8, 16, 2, 5, 0); hk_part[2] = hk_box(hk_mic, 4, 21, 10, 2, 0);
        hk_edge = hk_box(lv_layer_top(), 0, 0, SW, SH, 0);
        lv_obj_set_style_border_width(hk_edge, 5, 0); lv_obj_set_style_border_color(hk_edge, lv_color_hex(0x3b82f6), 0); lv_obj_set_style_border_opa(hk_edge, 255, 0);
        hk_pill = hk_box(lv_layer_top(), 0, 0, 290, 60, 30); lv_obj_align(hk_pill, LV_ALIGN_BOTTOM_MID, 0, -40);
        lv_obj_set_style_bg_color(hk_pill, lv_color_hex(0x1d4ed8), 0); lv_obj_set_style_bg_opa(hk_pill, 255, 0);
        hk_dot = hk_box(hk_pill, 26, 21, 18, 18, 9); lv_obj_set_style_bg_color(hk_dot, lv_color_white(), 0);
        lv_obj_t *l = lv_label_create(hk_pill); lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0); lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_label_set_text(l, "Hakim luistert..."); lv_obj_align(l, LV_ALIGN_LEFT_MID, 62, 0);
    }
    lv_obj_set_pos(hk_mic, hk_x, hk_y);
    if (st == hk_state) return;
    hk_state = st;
    for (int i = 0; i < 3; i++) { lv_obj_set_style_bg_opa(hk_part[i], 255, 0); lv_obj_set_style_bg_color(hk_part[i], lv_color_hex(st == 2 ? 0x60a5fa : 0x9ca3af), 0); }
    if (st > 0) lv_obj_remove_flag(hk_mic, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(hk_mic, LV_OBJ_FLAG_HIDDEN);
    if (st == 2) {
        lv_obj_remove_flag(hk_edge, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(hk_pill, LV_OBJ_FLAG_HIDDEN);
        lv_anim_t a; lv_anim_init(&a); lv_anim_set_var(&a, hk_dot); lv_anim_set_exec_cb(&a, hk_pulse); lv_anim_set_values(&a, 255, 60);
        lv_anim_set_duration(&a, 450); lv_anim_set_playback_duration(&a, 450); lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE); lv_anim_start(&a);
    } else {
        lv_anim_delete(hk_dot, hk_pulse); lv_obj_add_flag(hk_edge, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(hk_pill, LV_OBJ_FLAG_HIDDEN);
    }
}

int g_en;
static void build_ui(cJSON *profile) {
    { cJSON *lg = cJSON_GetObjectItem(profile, "lang"); g_en = cJSON_IsString(lg) && !strcmp(lg->valuestring, "en"); }
    lv_obj_t *scr = lv_screen_active();
    launcher_close_app();
    extras_reset();
    lv_obj_clean(scr);
    nW = nP = 0; status = NULL;
    cJSON *snd = cJSON_GetObjectItem(profile, "sounds");
    int snd_on = !cJSON_IsFalse(cJSON_GetObjectItem(snd, "enabled"));
    sound_config(snd_on, num(snd, "volume", 50));
    bright = num(profile, "brightness", 78);
    if (bright < 0) bright = 0;
    if (bright > 100) bright = 100;
#ifdef __linux__
    if (screen_on) set_backlight(1);
#endif
#ifdef __linux__
    if (!osd_unsent) sound_level = snd_on ? num(snd, "volume", 50) : 0;
#endif
    cJSON *theme = cJSON_GetObjectItem(profile, "theme");
    COL_BG = color(theme, "bg", 0x0b0b0d);
    COL_CARD = color(theme, "card", 0x18181b);
    COL_TEXT = color(theme, "text", 0xfafafa);
    COL_ACCENT = color(theme, "accent", 0x3b82f6);
    COL_DIM = mix(COL_TEXT, COL_CARD, 58);
    RADIUS = num(theme, "radius", 18);
    { const char *st = str(theme, "style"); STYLE = !strcmp(st, "flat") ? 0 : !strcmp(st, "glass") ? 2 : !strcmp(st, "neon") ? 3 : !strcmp(st, "soft") ? 1 : 4; }
    ANIM = !cJSON_IsFalse(cJSON_GetObjectItem(theme, "anim"));
    GAP = num(theme, "gap", 12);
    if (RADIUS < 0) RADIUS = 0;
    if (GAP < 0) GAP = 0;
    if (GAP > 60) GAP = 60;
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    if (STYLE == 4) {   /* matte black desk surface with a glow along the bottom edge, like a controller's underlight */
        lv_obj_set_style_bg_color(scr, lv_color_hex(mix(0xffffff, COL_BG, 7)), 0);
        lv_obj_set_style_bg_grad_color(scr, lv_color_hex(mix(0x000000, COL_BG, 50)), 0);
        lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);
    }
    {   /* wallpaper behind everything */
        const char *bg = str(theme, "bgImage");
        for (int i = 0; i < nI && *bg; i++) if (!strcmp(images[i].id, bg) && images[i].w > 0) {
            lv_obj_t *im = lv_image_create(scr);
            lv_image_set_src(im, &images[i].dsc);
            lv_image_set_scale(im, SW * 256 / images[i].w);
            lv_image_set_inner_align(im, LV_IMAGE_ALIGN_TOP_LEFT);
            lv_obj_set_pos(im, 0, 0);
            lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE);
            break;
        }
    }
    if (STYLE == 4) {
        lv_obj_t *gl = lv_obj_create(scr);
        lv_obj_remove_style_all(gl);
        lv_obj_set_size(gl, SW - 80, 4);
        lv_obj_align(gl, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_color(gl, lv_color_hex(COL_ACCENT), 0); lv_obj_set_style_bg_opa(gl, 220, 0); lv_obj_set_style_radius(gl, 2, 0);
        lv_obj_set_style_shadow_color(gl, lv_color_hex(COL_ACCENT), 0); lv_obj_set_style_shadow_width(gl, 36, 0); lv_obj_set_style_shadow_opa(gl, 170, 0);
        lv_obj_remove_flag(gl, LV_OBJ_FLAG_CLICKABLE);
    }
    int gap = GAP;
    cJSON *ui = cJSON_GetObjectItem(profile, "ui");
    int bar = num(ui, "tabHeight", 64);
    if (bar < 40) bar = 40;
    if (bar > 110) bar = 110;
    int tab_bottom = !strcmp(str(ui, "tabPos"), "bottom");
    tab_flat = !strcmp(str(ui, "tabStyle"), "flat");
    const char *tfs = str(ui, "tabFont");
    const lv_font_t *tab_font = *tfs == 's' ? &lv_font_montserrat_16 : *tfs == 'l' ? &lv_font_montserrat_28 : &lv_font_montserrat_20;
    ui_clock = !cJSON_IsFalse(cJSON_GetObjectItem(ui, "showClock")); ui_batt = !cJSON_IsFalse(cJSON_GetObjectItem(ui, "showBattery"));
    ui_stat = !cJSON_IsFalse(cJSON_GetObjectItem(ui, "showStatus")); ui_24h = !cJSON_IsFalse(cJSON_GetObjectItem(ui, "clock24"));
    ui_small = !strcmp(str(ui, "statusSize"), "s");
    idle_min = num(ui, "idleReturnMin", 0); dim_sec = num(ui, "dimAfterSec", 0); dim_level = num(ui, "dimLevel", 20);
    extras_ui(num(ui, "toastSec", 6) * 1000, !strcmp(str(ui, "toastPos"), "top"));
    int status_w = (ui_clock || ui_batt || ui_stat) ? (ui_small ? 170 : 210) : 0;
    cJSON *list = cJSON_GetObjectItem(profile, "pages"), *p;
    int count = cJSON_GetArraySize(list), shown_tabs = 0;
    if (count > MAX_P) count = MAX_P;
    { int k = 0; cJSON_ArrayForEach(p, list) { if (k++ < count && !cJSON_IsTrue(cJSON_GetObjectItem(p, "hideTab"))) shown_tabs++; } }
    int avail = SW - status_w - gap, tw = shown_tabs ? avail / shown_tabs : 0;
    if (tw < 130) tw = 130;                              /* many tabs: the bar scrolls sideways */
    hk_x = SW - (status_w ? status_w : 34) + 6; hk_y = (tab_bottom ? SH - bar : 0) + bar / 2 + 1;
    int ty = tab_bottom ? SH - bar : 0, py = tab_bottom ? gap / 2 : bar, tx = 0;
    tabstrip = lv_obj_create(scr);
    plain(tabstrip, 0);
    lv_obj_set_style_bg_opa(tabstrip, LV_OPA_TRANSP, 0);
    lv_obj_set_pos(tabstrip, 0, ty);
    lv_obj_set_size(tabstrip, avail + gap, bar);
    lv_obj_add_flag(tabstrip, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(tabstrip, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(tabstrip, LV_SCROLLBAR_MODE_OFF);
    if (shown_tabs == 0) lv_obj_add_flag(tabstrip, LV_OBJ_FLAG_HIDDEN);
    int s_style = STYLE, s_radius = RADIUS;
    cJSON_ArrayForEach(p, list) {
        if (nP == MAX_P) break;
        int i = nP++;
        tabs[i] = NULL; tab_base[i] = 0;
        if (!cJSON_IsTrue(cJSON_GetObjectItem(p, "hideTab"))) {
            tab_base[i] = color(p, "tabColor", 0);
            tabs[i] = lv_button_create(tabstrip);
            plain(tabs[i], RADIUS < 26 ? RADIUS : 26);
            skin(tabs[i], tab_base[i] ? tab_base[i] : COL_CARD, COL_ACCENT, 1);
            if (tab_flat) { lv_obj_set_style_border_width(tabs[i], 0, 0); lv_obj_set_style_shadow_width(tabs[i], 0, 0); }
            lv_obj_set_pos(tabs[i], gap + tx * tw, gap);
            lv_obj_set_size(tabs[i], tw - gap, bar - gap);
            char tt[96]; const char *sym = symbol_of(str(p, "tabIcon"));
            if (sym) snprintf(tt, sizeof tt, "%s  %s", sym, str(p, "title")); else snprintf(tt, sizeof tt, "%s", str(p, "title"));
            lv_obj_t *tl = text(tabs[i], tt, tab_font, color(p, "tabTextColor", COL_TEXT));
            lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT); lv_obj_set_width(tl, tw - gap - 12); lv_obj_set_style_text_align(tl, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_center(tl);
            lv_obj_add_event_cb(tabs[i], on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
            tx++;
        }
        pages[i] = lv_obj_create(scr);
        plain(pages[i], 0);
        lv_obj_set_style_bg_opa(pages[i], LV_OPA_TRANSP, 0);
        lv_obj_set_pos(pages[i], gap / 2, py);
        lv_obj_set_size(pages[i], SW - gap, SH - bar - gap / 2);
        cJSON *grid = cJSON_GetObjectItem(p, "grid"), *it;
        cJSON *pt = cJSON_GetObjectItem(p, "theme");
        uint32_t s_card = COL_CARD, s_text = COL_TEXT, s_acc = COL_ACCENT, s_dim = COL_DIM;
        page_bg[i] = color(pt, "bg", COL_BG);
        if (pt) {
            COL_CARD = color(pt, "card", COL_CARD); COL_TEXT = color(pt, "text", COL_TEXT);
            COL_ACCENT = color(pt, "accent", COL_ACCENT); COL_DIM = mix(COL_TEXT, COL_CARD, 58);
        }
        int pgap = num(p, "gap", gap);
        if (pgap < 0) pgap = 0;
        if (pgap > 60) pgap = 60;
        if (str(p, "look")[0]) STYLE = style_code(str(p, "look"));
        if (num(p, "radius", -1) >= 0) RADIUS = num(p, "radius", RADIUS);
        int cols = num(grid, "cols", 12), rows = num(grid, "rows", 8);
        if (cols < 1) cols = 1;
        if (rows < 1) rows = 1;
        cJSON_ArrayForEach(it, cJSON_GetObjectItem(p, "widgets"))
            add_widget(pages[i], it, cols, rows, SW - gap, SH - bar - gap / 2, pgap);
        STYLE = s_style; RADIUS = s_radius;
        COL_CARD = s_card; COL_TEXT = s_text; COL_ACCENT = s_acc; COL_DIM = s_dim;
    }
    status = text(scr, "", ui_small ? &lv_font_montserrat_16 : &lv_font_montserrat_20, COL_DIM);
    lv_obj_set_style_text_align(status, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(status, LV_ALIGN_TOP_RIGHT, -gap * 2, ty + gap + 2);
    if (!status_w) lv_obj_add_flag(status, LV_OBJ_FLAG_HIDDEN);
    update_status();
    { static int first = 1; start_page = num(ui, "startPage", 1) - 1; if (start_page < 0 || start_page >= nP) start_page = 0; if (first) { if (!page_forced) page = start_page; first = 0; } }
    extras_profile(profile, SW, SH);
    if (nP) show_page(page);
    refresh();
}

#ifdef __linux__
/* Volume keys set how loud the touch sounds are; the PC stores the result in the profile. */
static lv_obj_t *osd;
static uint32_t osd_at;
static lv_obj_t *off_dialog;
static void close_dialog(lv_event_t *e) { (void)e; if (off_dialog) lv_obj_delete(off_dialog); off_dialog = NULL; }
static void power_off(lv_event_t *e) {
    (void)e;
    int fd = open(device_path("backlight"), O_WRONLY);
    if (fd >= 0) { write(fd, "0", 1); close(fd); }
    if (system("mount -o remount,rw /mnt/tabdata 2>/dev/null")) {}
    { FILE *fl = fopen("/mnt/tabdata/off", "w"); if (fl) fclose(fl); }   /* with a cable in, the boot script stays dark until the power key */
    sync();
    system("reboot -p");
}
static void ask_power_off(void) {
    if (off_dialog) return;
    off_dialog = lv_obj_create(lv_layer_top());
    plain(off_dialog, 0);
    lv_obj_set_size(off_dialog, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(off_dialog, lv_color_hex(0), 0);
    lv_obj_set_style_bg_opa(off_dialog, 200, 0);
    lv_obj_t *card = lv_obj_create(off_dialog);
    plain(card, 24);
    lv_obj_set_size(card, 520, 260);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x27272a), 0);
    lv_obj_t *t = text(card, "Tablet uitzetten?", &lv_font_montserrat_28, 0xfafafa);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 34);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *b = lv_button_create(card);
        plain(b, 16);
        lv_obj_set_size(b, 210, 80);
        lv_obj_align(b, LV_ALIGN_BOTTOM_MID, i ? 115 : -115, -28);
        lv_obj_set_style_bg_color(b, lv_color_hex(i ? 0xdc2626 : 0x3f3f46), 0);
        lv_obj_t *l = text(b, i ? "Uitzetten" : "Annuleren", &lv_font_montserrat_20, 0xfafafa);
        lv_obj_center(l);
        lv_obj_add_event_cb(b, i ? power_off : close_dialog, LV_EVENT_CLICKED, NULL);
    }
}
static void set_backlight(int on) {
    char v[8];
    static int mx;
    if (!mx) { FILE *mf = fopen(device_path("backlight_max"), "r"); if (!mf || fscanf(mf, "%d", &mx) != 1 || mx < 2) mx = 255; if (mf) fclose(mf); }
    int n = snprintf(v, sizeof v, "%d", on ? mx / 25 + bright * (mx - mx / 25) / 100 : 0);
    int fd = open(device_path("backlight"), O_WRONLY);
    if (fd >= 0) { write(fd, v, n); close(fd); }
}
static void set_screen(int on) {
    /* really off: the panel itself is powered down (not just dark), and the loop below stops drawing and ignores touches */
    if (!on) set_backlight(0);
    { int bf = open("/sys/class/graphics/fb0/blank", O_WRONLY); if (bf >= 0) { if (write(bf, on ? "0" : "4", 1) < 0) {} close(bf); } }
    if (on) { set_backlight(1); lv_obj_invalidate(lv_screen_active()); lv_display_trigger_activity(NULL); }
    screen_on = on;
}

static void volume_keys(void) {
    int n = device_volume_keys();
    int pw = device_power_key();
    if (pw == 2) { if (!screen_on) set_screen(1); ask_power_off(); }
    else if (pw == 1) set_screen(!screen_on);
    else if (n && !screen_on) set_screen(1);
    if (n) {
        sound_level += n * 10;
        if (sound_level < 0) sound_level = 0;
        if (sound_level > 100) sound_level = 100;
        sound_config(1, sound_level);
        sound_play(SOUND_CLICK);
        if (osd) lv_obj_delete(osd);
        osd = lv_obj_create(lv_layer_top());
        plain(osd, 18);
        lv_obj_set_size(osd, 420, 110);
        lv_obj_align(osd, LV_ALIGN_BOTTOM_MID, 0, -40);
        lv_obj_set_style_bg_color(osd, lv_color_hex(0x27272a), 0);
        lv_obj_t *l = text(osd, "", &lv_font_montserrat_20, COL_TEXT);
        if (sound_level) lv_label_set_text_fmt(l, LV_SYMBOL_VOLUME_MAX "  Knopgeluid  %d%%", sound_level);
        else lv_label_set_text(l, LV_SYMBOL_MUTE "  Knopgeluid uit");
        lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 22);
        lv_obj_t *b = lv_bar_create(osd);
        lv_obj_set_size(b, 340, 14);
        lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, -26);
        lv_obj_set_style_bg_color(b, lv_color_hex(COL_ACCENT), LV_PART_INDICATOR);
        lv_bar_set_value(b, sound_level, LV_ANIM_OFF);
        osd_at = lv_tick_get();
        osd_unsent = 1;
    }
    if (osd_unsent && lv_tick_elaps(osd_at) > 700 && ws_connected()) {
        char msg[96];
        snprintf(msg, sizeof msg, "{\"type\":\"action\",\"action\":\"sound.volume\",\"value\":%d}", sound_level);
        ws_send(msg);
        osd_unsent = 0;
    }
    if (osd && lv_tick_elaps(osd_at) > 1600) { lv_obj_delete(osd); osd = NULL; }
}
#endif

/* Tells the PC which tablet this is; the PC remembers it and restores the layout. */
static void send_hello(void) {
    char id[48], nm[64], msg[200];
#ifdef __linux__
    device_identity(id, sizeof id, nm, sizeof nm);
#else
    snprintf(id, sizeof id, "desktop"); snprintf(nm, sizeof nm, "Desktop");
#endif
    snprintf(msg, sizeof msg, "{\"type\":\"hello\",\"id\":\"%s\",\"name\":\"%s\",\"w\":%d,\"h\":%d}", id, nm, SW, SH);
    ws_send(msg);
}

/* Is the PC really there? The socket alone lies: unplugging the cable can leave it looking open for a long time,
 * so the tablet's own USB power input has to say there is a cable too. */
static int usb_online(void) {
#ifdef __linux__
    static uint32_t last; static int on = 1;
    if (last == 0 || lv_tick_elaps(last) > 400) {
        last = lv_tick_get() | 1;
        int pw = 1, cfg = 1; FILE *f;
        /* the UDC state goes stale when the cable is pulled; the charger input reports it reliably */
        {   /* any USB or mains input that has power (names differ per tablet; several may exist) */
            DIR *d = opendir("/sys/class/power_supply"); struct dirent *e; int seen = 0; pw = 0;
            while (d && (e = readdir(d))) {
                char pa[200], ty[24] = ""; int v = 0;
                snprintf(pa, sizeof pa, "/sys/class/power_supply/%s/type", e->d_name);
                if ((f = fopen(pa, "r"))) { if (fscanf(f, "%23s", ty) != 1) ty[0] = 0; fclose(f); }
                if (strncmp(ty, "USB", 3) && strcmp(ty, "Mains")) continue;
                snprintf(pa, sizeof pa, "/sys/class/power_supply/%s/online", e->d_name);
                if ((f = fopen(pa, "r"))) { seen = 1; if (fscanf(f, "%d", &v) == 1 && v) pw = 1; fclose(f); }
            }
            if (d) closedir(d);
            if (!seen) pw = 1;
        }
        if (*device_path("udc_state") && (f = fopen(device_path("udc_state"), "r"))) { char st[32] = ""; if (fscanf(f, "%31s", st) == 1) cfg = !strcmp(st, "configured"); fclose(f); }
        if (!cfg && (f = fopen("/sys/class/android_usb/android0/state", "r"))) {   /* older Qualcomm gadget driver */
            char st[32] = ""; if (fscanf(f, "%31s", st) == 1) cfg = !strcmp(st, "CONFIGURED"); fclose(f);
        }
        on = pw && cfg;
    }
    return on;
#else
    return 1;
#endif
}
static int pc_up(void) {
    if (ws_connected() && !usb_online()) ws_close();
    return ws_connected();
}

static void pump(int ms) {
    uint32_t t0 = lv_tick_get();
    static uint32_t last_try;
    static int shown = -1;
    static char msg[65536];
    do {
        if (!pc_up() && usb_online() && (last_try == 0 || lv_tick_elaps(last_try) > 1000)) {
            last_try = lv_tick_get();
            int port = 8787;
#ifdef __linux__
            { FILE *pf = fopen("/tmp/ws_port", "r"); if (pf) { int v = 0; if (fscanf(pf, "%d", &v) == 1 && v > 0) port = v; fclose(pf); } }   /* test hook: pretend the PC is gone */
#endif
            ws_connect("127.0.0.1", port);
        }
        while (ws_poll(msg, sizeof msg)) {
            cJSON *m = cJSON_Parse(msg);
            if (m && !strcmp(str(m, "type"), "profile")) {
                launcher_remember_camera(cJSON_GetObjectItem(m, "profile"));
                build_ui(cJSON_GetObjectItem(m, "profile"));
                shown = -1;
            } else if (m && !strcmp(str(m, "type"), "image")) {
                add_image(str(m, "id"), str(m, "data"));
            } else if (m && !strcmp(str(m, "type"), "bgchunk")) {
                static char *acc; static size_t alen;
                if (num(m, "i", 0) == 0) { free(acc); acc = NULL; alen = 0; }
                const char *d = str(m, "data"); size_t dl = strlen(d);
                char *na = realloc(acc, alen + dl + 1);
                if (na) {
                    acc = na; memcpy(acc + alen, d, dl); alen += dl; acc[alen] = 0;
                    if (num(m, "i", 0) + 1 >= num(m, "n", 1)) { add_image(str(m, "id"), acc); free(acc); acc = NULL; alen = 0; }
                }
            } else if (m && !strcmp(str(m, "type"), "time")) {
#ifdef __linux__
                long t = (long)num(m, "t", 0); struct timeval tv; gettimeofday(&tv, NULL);
                if (t > 1700000000 && labs(t - (long)tv.tv_sec) > 2) { tv.tv_sec = t; tv.tv_usec = 0; settimeofday(&tv, NULL); }
#endif
                update_status();
            } else if (m && !strcmp(str(m, "type"), "cover")) {
                extras_cover(str(m, "data"));
            } else if (m && !strcmp(str(m, "type"), "levels")) {
                cJSON *lv = cJSON_GetObjectItem(m, "values");
                for (int i = 0; i < nW; i++)
                    if (W[i].meter) W[i].target = num(lv, W[i].state, 0);
            } else if (m && !strcmp(str(m, "type"), "page")) {
                int i = num(m, "index", -1);
                if (i >= 0 && i < nP) show_page(i);
            } else if (m && !strcmp(str(m, "type"), "state")) {
                cJSON_Delete(values);
                values = cJSON_DetachItemFromObject(m, "values");
                {   /* a command the PC just ran: show how it went (not for the very first state) */
                    static double last_seq = -1; double sq = cJSON_GetNumberValue(cJSON_GetObjectItem(values, "cmd.seq"));
                    if (last_seq >= 0 && sq > last_seq) extras_toast(str(values, "cmd.msg"));
                    last_seq = sq;
                }
                hakim_show(pc_up() ? num(values, "hakim", 0) : 0);
                refresh();
            }
            cJSON_Delete(m);
        }
#ifdef __linux__
        share_tick(pc_up() && values && cJSON_GetNumberValue(cJSON_GetObjectItem(values, "share")) == 1);
        {   /* start page after a quiet period, and dim the screen */
            uint32_t idle = lv_display_get_inactive_time(NULL);
            static int dimmed;
            if (idle_min > 0 && nP && page != start_page && idle > (uint32_t)idle_min * 60000u) show_page(start_page);
            if (dim_sec > 0 && screen_on && !dimmed && idle > (uint32_t)dim_sec * 1000u) { int sv = bright; bright = dim_level < 1 ? 1 : dim_level; set_backlight(1); bright = sv; dimmed = 1; }
            else if (dimmed && (idle < 400 || dim_sec <= 0)) { set_backlight(screen_on); dimmed = 0; }
        }
#endif
        {   static uint32_t hud_t; if (!hud_t || lv_tick_elaps(hud_t) > 10000) { hud_t = lv_tick_get() | 1; update_status(); } }
        {   /* cable out for a few seconds: Android-like home screen; PC back: Stream Deck again */
            static uint32_t down_since;
            if (!pc_up() && hk_state > 0) hakim_show(0);
            if (pc_up()) { down_since = 0; if (launcher_visible()) launcher_hide(); }
            else {
                if (!down_since) down_since = lv_tick_get() | 1;
                if (!launcher_visible() && lv_tick_elaps(down_since) > (uint32_t)launcher_delay_ms()) { teardown_ui(); launcher_show(); }
            }
        }
        if (shown != pc_up() && (status || ws_connected() || shown == -1)) {
            shown = pc_up();
            if (shown) { send_hello(); if (nP) show_page(page); }
            update_status();
        }
#ifdef __linux__
        volume_keys();
#endif
#ifdef __linux__
        if (!screen_on) { sleep_ms(100); continue; }   /* screen off: no drawing, no touch, no animation until the power key */
#endif
        animate_meters();
        extras_tick();
        lv_timer_handler();
        sleep_ms(5);
    } while ((int)lv_tick_elaps(t0) < ms);
}

static void save_bmp(const char *path) {
    lv_draw_buf_t *s = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_ARGB8888);
    if (!s) return;
    int w = s->header.w, h = s->header.h;
    unsigned int hd[13] = {54 + w * h * 4, 0, 54, 40, w, (unsigned)-h, 1 | 32 << 16, 0, w * h * 4, 0, 0, 0, 0};
    FILE *f = fopen(path, "wb");
    fwrite("BM", 1, 2, f); fwrite(hd, 4, 13, f);
    for (int y = 0; y < h; y++) fwrite(s->data + y * s->header.stride, 4, w, f);
    fclose(f); lv_draw_buf_destroy(s);
}

static int fails;
static void check(int ok, const char *what) { printf("%s  %s\n", ok ? "PASS" : "FAIL", what); if (!ok) fails++; }
static widget_t *find(const char *type, const char *state) {
    for (int i = 0; i < nW; i++) if (!strcmp(W[i].type, type) && !strcmp(W[i].state, state)) return &W[i];
    return NULL;
}
static int val(const char *k) {
    cJSON *v = cJSON_GetObjectItem(values, k);
    return cJSON_IsBool(v) ? cJSON_IsTrue(v) : num(values, k, -999);
}
static int selftest(const char *agent) {
    pump(2500);
    check(ws_connected() && nP == 4, "receives the profile with 4 pages");
    check(val("volume") >= 0, "receives volume state");
    widget_t *s = find("slider", "volume"), *k = find("knob", "volume"), *b = find("button", "muted");
    if (!s || !k || !b || val("volume") < 0) return 1;
    int v0 = val("volume"), m0 = val("muted");
    lv_slider_set_value(s->obj, 23, LV_ANIM_OFF);
    lv_obj_send_event(s->obj, LV_EVENT_VALUE_CHANGED, NULL);
    pump(900);
    check(val("volume") == 23, "slider changes system volume");
    check(lv_arc_get_value(k->obj) == 23, "knob on another page follows");
    lv_obj_send_event(b->obj, LV_EVENT_CLICKED, NULL);
    pump(900);
    check(val("muted") == !m0, "mute toggles");
    lv_obj_send_event(b->obj, LV_EVENT_CLICKED, NULL);
    pump(900);
    check(val("muted") == m0, "mute toggles back");
    widget_t *mb = find("button", "mic_muted");
    if (val("mic") >= 0) {
        int mm = val("mic_muted");
        lv_obj_send_event(mb->obj, LV_EVENT_CLICKED, NULL);
        pump(900);
        check(val("mic_muted") == !mm, "mic mute toggles");
        lv_obj_send_event(mb->obj, LV_EVENT_CLICKED, NULL);
        pump(900);
        check(val("mic_muted") == mm, "mic mute toggles back");
    } else printf("SKIP  no microphone on this PC\n");
    int a0 = val("app0");
    if (a0 >= 0) {
        widget_t *as = find("slider", "app0");
        int t = a0 == 61 ? 62 : 61;
        lv_slider_set_value(as->obj, t, LV_ANIM_OFF);
        lv_obj_send_event(as->obj, LV_EVENT_VALUE_CHANGED, NULL);
        pump(900);
        check(val("app0") == t, "per-app slider changes that program's volume");
        lv_slider_set_value(as->obj, a0, LV_ANIM_OFF);
        lv_obj_send_event(as->obj, LV_EVENT_VALUE_CHANGED, NULL);
        pump(900);
        check(val("app0") == a0, "per-app volume restored");
    } else printf("SKIP  no program is playing audio\n");
    show_page(2);
    check(!lv_obj_has_flag(pages[2], LV_OBJ_FLAG_HIDDEN) && lv_obj_has_flag(pages[0], LV_OBJ_FLAG_HIDDEN), "tabs switch pages");
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "%s --set %d", agent, v0);
    system(cmd);
    pump(900);
    check(val("volume") == v0 && lv_slider_get_value(s->obj) == v0, "change on the PC shows up, volume restored");
    return fails != 0;
}

int main(int argc, char **argv) {
    const char *shot = NULL, *test = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &SW, &SH);
        else if (!strcmp(argv[i], "--page") && i + 1 < argc) { page = atoi(argv[++i]); page_forced = 1; }
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--selftest") && i + 1 < argc) test = argv[++i];
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    lv_init();
#ifdef _WIN32
    lv_display_t *d = lv_windows_create_display(L"tabdeck", SW, SH, 100, false, true);
    if (!d) return 2;
    lv_windows_acquire_pointer_indev(d);
#else
    signal(SIGPIPE, SIG_IGN);
    if (!device_init(&SW, &SH)) return 2;
    sound_init();
#endif
    values = cJSON_CreateObject();
    launcher_init(SW, SH);
    COL_BG = 0x0b0b0d; COL_DIM = 0x8b8b94;
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
    lv_obj_center(text(scr, "Wachten op de pc...", &lv_font_montserrat_28, COL_DIM));
    if (test) return selftest(test);
    if (shot) { pump(3000); save_bmp(shot); return 0; }
    for (;;) pump(1000);
}
