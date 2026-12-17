/* tabdeck shell: draws the profile it receives from the host agent with LVGL. */
#include "lvgl.h"
#include "cJSON.h"
#include "ws.h"
#include "sound.h"
#include <stdio.h>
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
#define MAX_P 8
typedef struct {
    lv_obj_t *obj, *card, *value, *label;
    char type[16], action[160], state[32], label_state[32];
    int step;
} widget_t;
static widget_t W[MAX_W]; static int nW;
static lv_obj_t *pages[MAX_P], *tabs[MAX_P], *status;
static int nP, page, SW = 1280, SH = 800;
static cJSON *values;

#define COL_BG     0x0b0b0d
#define COL_CARD   0x18181b
#define COL_TEXT   0xfafafa
#define COL_DIM    0x8b8b94
#define COL_ACCENT 0x3b82f6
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

static void on_event(lv_event_t *e) {
    widget_t *w = lv_event_get_user_data(e);
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "type", "action");
    cJSON_AddStringToObject(m, "action", w->action);
    if (!strcmp(w->type, "slider")) cJSON_AddNumberToObject(m, "value", lv_slider_get_value(w->obj));
    if (!strcmp(w->type, "knob"))   cJSON_AddNumberToObject(m, "value", lv_arc_get_value(w->obj));
    char *s = cJSON_PrintUnformatted(m);
    ws_send(s);
    cJSON_free(s); cJSON_Delete(m);
}

static void on_feel(lv_event_t *e) {
    widget_t *w = lv_event_get_user_data(e);
    if (!strcmp(w->type, "button")) { sound_play(SOUND_CLICK); return; }
    int v = !strcmp(w->type, "slider") ? lv_slider_get_value(w->obj) : lv_arc_get_value(w->obj);
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED && v / 5 != w->step) sound_play(SOUND_TICK);
    w->step = v / 5;
}

static void show_page(int p) {
    if (p < 0 || p >= nP) p = 0;
    page = p;
    for (int i = 0; i < nP; i++) {
        if (i == p) lv_obj_remove_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(tabs[i], lv_color_hex(i == p ? COL_ACCENT : COL_CARD), 0);
    }
}
static void on_tab(lv_event_t *e) { sound_play(SOUND_TAB); show_page((int)(intptr_t)lv_event_get_user_data(e)); }

static void refresh(void) {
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
            if (n < 0) {
                lv_obj_add_state(w->obj, LV_STATE_DISABLED);
                lv_obj_set_style_opa(w->card, LV_OPA_40, 0);
                lv_label_set_text(w->value, "");
                n = 0;
            } else {
                lv_obj_remove_state(w->obj, LV_STATE_DISABLED);
                lv_obj_set_style_opa(w->card, LV_OPA_COVER, 0);
                lv_label_set_text_fmt(w->value, "%d%%", n);
            }
            if (held) continue;
            if (!strcmp(w->type, "slider")) lv_slider_set_value(w->obj, n, LV_ANIM_OFF);
            else if (!strcmp(w->type, "knob")) lv_arc_set_value(w->obj, n);
        } else if (cJSON_IsBool(v)) {
            lv_obj_set_style_bg_color(w->card, lv_color_hex(cJSON_IsTrue(v) ? COL_ALERT : COL_CARD), 0);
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

static void add_widget(lv_obj_t *parent, cJSON *it, int cols, int rows, int aw, int ah, int gap) {
    if (nW == MAX_W) return;
    widget_t *w = &W[nW++];
    memset(w, 0, sizeof *w);
    snprintf(w->type, sizeof w->type, "%s", str(it, "type"));
    snprintf(w->action, sizeof w->action, "%s", str(it, "action"));
    snprintf(w->state, sizeof w->state, "%s", str(it, "state"));
    snprintf(w->label_state, sizeof w->label_state, "%s", str(it, "label_state"));
    int gx = num(it, "x", 0), gy = num(it, "y", 0), gw = num(it, "w", 1), gh = num(it, "h", 1);
    int x = gx * aw / cols, y = gy * ah / rows;
    int iw = (gx + gw) * aw / cols - x - gap, ih = (gy + gh) * ah / rows - y - gap;

    int is_btn = !strcmp(w->type, "button");
    lv_obj_t *card = is_btn ? lv_button_create(parent) : lv_obj_create(parent);
    w->card = card;
    plain(card, 18);
    lv_obj_set_pos(card, x + gap / 2, y + gap / 2);
    lv_obj_set_size(card, iw, ih);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
    w->label = text(card, str(it, "label"), &lv_font_montserrat_20, is_btn ? COL_TEXT : COL_DIM);
    lv_label_set_long_mode(w->label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(w->label, iw - 16);
    lv_obj_set_height(w->label, 26);
    lv_obj_set_style_text_align(w->label, LV_TEXT_ALIGN_CENTER, 0);
    w->value = text(card, "", &lv_font_montserrat_48, COL_TEXT);

    if (is_btn) {
        w->obj = card;
        lv_obj_set_style_bg_color(card, lv_color_hex(COL_ACCENT), LV_STATE_PRESSED);
        for (size_t k = 0; k < sizeof ICONS / sizeof *ICONS; k++)
            if (!strcmp(ICONS[k].name, str(it, "icon"))) lv_label_set_text(w->value, ICONS[k].symbol);
        lv_obj_align(w->value, LV_ALIGN_CENTER, 0, -18);
        lv_obj_align(w->label, LV_ALIGN_CENTER, 0, 38);
        lv_obj_add_event_cb(card, on_event, LV_EVENT_CLICKED, w);
        lv_obj_add_event_cb(card, on_feel, LV_EVENT_PRESSED, w);
        w->value = lv_obj_get_child(card, 1);
    } else if (!strcmp(w->type, "slider")) {
        lv_obj_align(w->label, LV_ALIGN_TOP_MID, 0, 12);
        w->obj = lv_slider_create(card);
        lv_obj_set_size(w->obj, iw * 2 / 5, ih - 138);
        lv_obj_align(w->obj, LV_ALIGN_TOP_MID, 0, 54);
        lv_obj_set_style_radius(w->obj, 16, LV_PART_MAIN);
        lv_obj_set_style_radius(w->obj, 16, LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(w->obj, LV_OPA_TRANSP, LV_PART_KNOB);
        lv_obj_set_style_bg_color(w->obj, lv_color_hex(COL_ACCENT), LV_PART_MAIN);
        lv_obj_set_style_bg_color(w->obj, lv_color_hex(COL_ACCENT), LV_PART_INDICATOR);
        lv_obj_set_ext_click_area(w->obj, iw / 4);
        lv_obj_align(w->value, LV_ALIGN_BOTTOM_MID, 0, -12);
        lv_obj_add_event_cb(w->obj, on_event, LV_EVENT_VALUE_CHANGED, w);
        lv_obj_add_event_cb(w->obj, on_feel, LV_EVENT_PRESSED, w);
        lv_obj_add_event_cb(w->obj, on_feel, LV_EVENT_VALUE_CHANGED, w);
    } else {
        lv_obj_align(w->label, LV_ALIGN_TOP_MID, 0, 12);
        w->obj = lv_arc_create(card);
        int d = (iw < ih ? iw : ih) * 3 / 4;
        lv_obj_set_size(w->obj, d, d);
        lv_obj_center(w->obj);
        lv_obj_set_style_arc_width(w->obj, d / 12, LV_PART_MAIN);
        lv_obj_set_style_arc_width(w->obj, d / 12, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(w->obj, lv_color_hex(COL_ACCENT), LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(w->obj, lv_color_hex(0x27272a), LV_PART_MAIN);
        lv_obj_set_style_bg_color(w->obj, lv_color_hex(COL_TEXT), LV_PART_KNOB);
        lv_obj_center(w->value);
        lv_obj_add_event_cb(w->obj, on_event, LV_EVENT_VALUE_CHANGED, w);
        lv_obj_add_event_cb(w->obj, on_feel, LV_EVENT_PRESSED, w);
        lv_obj_add_event_cb(w->obj, on_feel, LV_EVENT_VALUE_CHANGED, w);
    }
}

#ifdef __linux__
static int sound_level;
static int osd_unsent;
#endif
static void build_ui(cJSON *profile) {
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    nW = nP = 0; status = NULL;
    cJSON *snd = cJSON_GetObjectItem(profile, "sounds");
    int snd_on = !cJSON_IsFalse(cJSON_GetObjectItem(snd, "enabled"));
    sound_config(snd_on, num(snd, "volume", 50));
#ifdef __linux__
    if (!osd_unsent) sound_level = snd_on ? num(snd, "volume", 50) : 0;
#endif
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    int gap = SW / 100, bar = 64, status_w = 210;
    cJSON *list = cJSON_GetObjectItem(profile, "pages"), *p;
    int count = cJSON_GetArraySize(list);
    if (count > MAX_P) count = MAX_P;
    int tw = count ? (SW - status_w - gap) / count : 0;
    cJSON_ArrayForEach(p, list) {
        if (nP == MAX_P) break;
        int i = nP++;
        tabs[i] = lv_button_create(scr);
        plain(tabs[i], 14);
        lv_obj_set_pos(tabs[i], gap + i * tw, gap);
        lv_obj_set_size(tabs[i], tw - gap, bar - gap);
        lv_obj_center(text(tabs[i], str(p, "title"), &lv_font_montserrat_20, COL_TEXT));
        lv_obj_add_event_cb(tabs[i], on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        pages[i] = lv_obj_create(scr);
        plain(pages[i], 0);
        lv_obj_set_style_bg_opa(pages[i], LV_OPA_TRANSP, 0);
        lv_obj_set_pos(pages[i], gap / 2, bar);
        lv_obj_set_size(pages[i], SW - gap, SH - bar - gap / 2);
        cJSON *grid = cJSON_GetObjectItem(p, "grid"), *it;
        int cols = num(grid, "cols", 12), rows = num(grid, "rows", 8);
        if (cols < 1) cols = 1;
        if (rows < 1) rows = 1;
        cJSON_ArrayForEach(it, cJSON_GetObjectItem(p, "widgets"))
            add_widget(pages[i], it, cols, rows, SW - gap, SH - bar - gap / 2, gap);
    }
    status = text(scr, "", &lv_font_montserrat_20, COL_DIM);
    lv_obj_align(status, LV_ALIGN_TOP_RIGHT, -gap * 2, gap + 14);
    if (nP) show_page(page);
    refresh();
}

#ifdef __linux__
/* Volume keys set how loud the touch sounds are; the PC stores the result in the profile. */
static lv_obj_t *osd;
static uint32_t osd_at;
static void volume_keys(void) {
    int n = device_volume_keys();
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

static void pump(int ms) {
    uint32_t t0 = lv_tick_get();
    static uint32_t last_try;
    static int shown = -1;
    static char msg[65536];
    do {
        if (!ws_connected() && (last_try == 0 || lv_tick_elaps(last_try) > 1000)) {
            last_try = lv_tick_get();
            ws_connect("127.0.0.1", 8787);
        }
        while (ws_poll(msg, sizeof msg)) {
            cJSON *m = cJSON_Parse(msg);
            if (m && !strcmp(str(m, "type"), "profile")) {
                build_ui(cJSON_GetObjectItem(m, "profile"));
                shown = -1;
            } else if (m && !strcmp(str(m, "type"), "state")) {
                cJSON_Delete(values);
                values = cJSON_DetachItemFromObject(m, "values");
                refresh();
            }
            cJSON_Delete(m);
        }
        if (status && shown != ws_connected()) {
            shown = ws_connected();
            lv_label_set_text(status, shown ? "verbonden" : "geen verbinding");
        }
#ifdef __linux__
        volume_keys();
#endif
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
        else if (!strcmp(argv[i], "--page") && i + 1 < argc) page = atoi(argv[++i]);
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
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
    lv_obj_center(text(scr, "Wachten op de pc...", &lv_font_montserrat_28, COL_DIM));
    if (test) return selftest(test);
    if (shot) { pump(3000); save_bmp(shot); return 0; }
    for (;;) pump(1000);
}
