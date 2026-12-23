/* The Minecraft keyboard on the tablet. The PC sends each modpack's shortcuts (from options.txt, mods included) in the widget.
 * A key with one shortcut is blue, a key shared by two or more is red. Tap a key to see its shortcuts; tap one to press it. */
#include "lvgl.h"
#include "cJSON.h"
#include "ws.h"
#include "mckeys.h"
#include <stdio.h>
#include <string.h>

typedef struct { const char *label, *raw; } cap_t;
static const char *SPECIAL[][2] = {
    {"Esc", "key.keyboard.escape"}, {"Bksp", "key.keyboard.backspace"}, {"Tab", "key.keyboard.tab"}, {"Caps", "key.keyboard.caps.lock"},
    {"Enter", "key.keyboard.enter"}, {"Shift", "key.keyboard.left.shift"}, {"Ctrl", "key.keyboard.left.control"}, {"Alt", "key.keyboard.left.alt"},
    {"Spatie", "key.keyboard.space"}, {"<", "key.keyboard.left"}, {"v", "key.keyboard.down"}, {"^", "key.keyboard.up"}, {">", "key.keyboard.right"},
    {"`", "key.keyboard.grave.accent"}, {"-", "key.keyboard.minus"}, {"=", "key.keyboard.equal"}, {"[", "key.keyboard.left.bracket"},
    {"]", "key.keyboard.right.bracket"}, {"\\", "key.keyboard.backslash"}, {";", "key.keyboard.semicolon"}, {"'", "key.keyboard.apostrophe"},
    {",", "key.keyboard.comma"}, {".", "key.keyboard.period"}, {"/", "key.keyboard.slash"},
};
/* the keyboard, row by row (labels as the keys show them) */
static const char *ROWS[6][16] = {
    {"Esc", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12", 0},
    {"`", "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=", "Bksp", 0},
    {"Tab", "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "[", "]", "\\", 0},
    {"Caps", "A", "S", "D", "F", "G", "H", "J", "K", "L", ";", "'", "Enter", 0},
    {"Shift", "Z", "X", "C", "V", "B", "N", "M", ",", ".", "/", "Shift", 0},
    {"Ctrl", "Alt", "Spatie", "Alt", "Ctrl", "<", "v", "^", ">", 0},
};
static const int ROWN[6] = {13, 14, 14, 13, 12, 9};

/* the raw key name Minecraft writes in options.txt for a key cap */
static void raw_of(const char *label, char *out, size_t n) {
    size_t l = strlen(label);
    if (l == 1 && ((label[0] >= 'A' && label[0] <= 'Z') || (label[0] >= '0' && label[0] <= '9'))) { snprintf(out, n, "key.keyboard.%c", label[0] >= 'A' ? label[0] + 32 : label[0]); return; }
    if (l >= 2 && label[0] == 'F' && label[1] >= '0' && label[1] <= '9') { snprintf(out, n, "key.keyboard.f%s", label + 1); return; }
    for (size_t i = 0; i < sizeof SPECIAL / sizeof SPECIAL[0]; i++)
        if (!strcmp(SPECIAL[i][0], label)) { snprintf(out, n, "%s", SPECIAL[i][1]); return; }
    snprintf(out, n, "-");
}

/* width of a key cap in half units: a letter 2, a wide key (Shift, Enter...) 3, the space bar 8 */
static int units(const char *label) {
    if (!strcmp(label, "Spatie")) return 8;
    return strlen(label) > 2 ? 3 : 2;
}

static lv_obj_t *ov, *detail, *head;
static cJSON *binds;   /* a copy: the message it came in is freed after the call */
static void send_action(const char *a) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "type", "action");
    cJSON_AddStringToObject(m, "action", a);
    char *s = cJSON_PrintUnformatted(m);
    ws_send(s);
    cJSON_free(s); cJSON_Delete(m);
}
static void close_cb(lv_event_t *e) { (void)e; if (ov) lv_obj_delete(ov); ov = NULL; }
static void press_cb(lv_event_t *e) {
    const char *token = lv_event_get_user_data(e) ? (const char *)lv_event_get_user_data(e) : NULL;
    if (token && *token) { char a[80]; snprintf(a, sizeof a, "keys:%s", token); send_action(a); }
}
static void show_key(const char *raw, const char *label) {
    lv_obj_clean(detail);
    int n = 0;
    cJSON *b;
    cJSON_ArrayForEach(b, binds) {
        cJSON *k = cJSON_GetObjectItem(b, "key");
        if (!cJSON_IsString(k) || strcmp(k->valuestring, raw)) continue;
        n++;
        cJSON *lab = cJSON_GetObjectItem(b, "label"), *mod = cJSON_GetObjectItem(b, "mod"), *act = cJSON_GetObjectItem(b, "action");
        cJSON *tok = cJSON_GetObjectItem(b, "token");
        char txt[200];
        snprintf(txt, sizeof txt, "%s  %s  %s", cJSON_IsString(mod) ? mod->valuestring : "", cJSON_IsString(act) ? act->valuestring : "", cJSON_IsString(lab) ? lab->valuestring : "");
        lv_obj_t *r = lv_button_create(detail);
        lv_obj_set_size(r, LV_PCT(100), 48);
        lv_obj_set_style_bg_color(r, lv_color_hex(0x2a2a36), 0);
        lv_obj_t *t = lv_label_create(r);
        lv_label_set_text(t, txt);
        lv_obj_set_style_text_font(t, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(t, lv_color_hex(0xffffff), 0);
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
        lv_obj_set_width(t, LV_PCT(100));
        lv_obj_add_event_cb(r, press_cb, LV_EVENT_CLICKED, cJSON_IsString(tok) ? (void *)tok->valuestring : NULL);
    }
    if (!n) {
        lv_obj_t *t = lv_label_create(detail);
        lv_label_set_text_fmt(t, "Geen sneltoets op %s.", label);
        lv_obj_set_style_text_font(t, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(t, lv_color_hex(0xc7c7cc), 0);
    }
}
static void cap_cb(lv_event_t *e) {
    const char *label = lv_event_get_user_data(e);
    char raw[80];
    raw_of(label, raw, sizeof raw);
    show_key(raw, label);
}

void mc_open(const char *title, cJSON *b) {
    if (ov) return;
    if (binds) cJSON_Delete(binds);
    binds = b ? cJSON_Duplicate(b, 1) : cJSON_CreateArray();
    lv_obj_t *scr = lv_layer_top();
    int W = lv_display_get_horizontal_resolution(NULL), H = lv_display_get_vertical_resolution(NULL);
    ov = lv_obj_create(scr);
    lv_obj_set_size(ov, W, H);
    lv_obj_set_style_bg_color(ov, lv_color_hex(0x101018), 0);
    lv_obj_set_style_pad_all(ov, 16, 0);
    lv_obj_set_style_radius(ov, 0, 0);
    lv_obj_set_flex_flow(ov, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(ov, 10, 0);

    head = lv_obj_create(ov);
    lv_obj_set_size(head, LV_PCT(100), 56);
    lv_obj_set_style_bg_opa(head, 0, 0); lv_obj_set_style_border_width(head, 0, 0); lv_obj_set_style_pad_all(head, 0, 0);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *tl = lv_label_create(head);
    lv_label_set_text_fmt(tl, "Toetsenbord: %s", title && *title ? title : "Minecraft");
    lv_obj_set_style_text_font(tl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(tl, lv_color_hex(0xffffff), 0);
    lv_obj_t *x = lv_button_create(head);
    lv_obj_set_size(x, 120, 48);
    lv_obj_add_event_cb(x, close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *xl = lv_label_create(x);
    lv_label_set_text(xl, "Sluiten");
    lv_obj_set_style_text_font(xl, &lv_font_montserrat_16, 0);

    int W_ = W - 32;
    lv_obj_t *kb = lv_obj_create(ov);
    lv_obj_set_size(kb, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(kb, 0, 0); lv_obj_set_style_border_width(kb, 0, 0); lv_obj_set_style_pad_all(kb, 0, 0);
    lv_obj_set_flex_flow(kb, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(kb, 6, 0);
    for (int r = 0; r < 6; r++) {
        lv_obj_t *row = lv_obj_create(kb);
        lv_obj_set_size(row, LV_PCT(100), 50);
        lv_obj_set_style_bg_opa(row, 0, 0); lv_obj_set_style_border_width(row, 0, 0); lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, 6, 0);
        int sum = 0;
        for (int c = 0; c < ROWN[r]; c++) sum += units(ROWS[r][c]);
        int unit = (W_ - 6 * (ROWN[r] - 1)) / sum;   /* one half unit in px; a row always fits the screen */
        for (int c = 0; c < ROWN[r]; c++) {
            const char *label = ROWS[r][c];
            char raw[80];
            raw_of(label, raw, sizeof raw);
            int n = 0;
            cJSON *b2;
            cJSON_ArrayForEach(b2, binds) { cJSON *k = cJSON_GetObjectItem(b2, "key"); if (cJSON_IsString(k) && !strcmp(k->valuestring, raw)) n++; }
            lv_obj_t *cap = lv_button_create(row);
            lv_obj_set_size(cap, unit * units(label), 48);
            lv_obj_set_style_bg_color(cap, lv_color_hex(n == 0 ? 0x2a2a36 : n == 1 ? 0x2d6cdf : 0xc23b3b), 0);
            lv_obj_t *t = lv_label_create(cap);
            if (n > 1) lv_label_set_text_fmt(t, "%s ·%d", label, n); else lv_label_set_text(t, label);
            lv_obj_set_style_text_font(t, &lv_font_montserrat_16, 0);
            lv_obj_set_style_text_color(t, lv_color_hex(0xffffff), 0);
            lv_obj_add_event_cb(cap, cap_cb, LV_EVENT_CLICKED, (void *)label);
        }
    }
    detail = lv_obj_create(ov);
    lv_obj_set_size(detail, LV_PCT(100), H - 56 - 6 * 56 - 110);
    lv_obj_set_style_bg_opa(detail, 0, 0); lv_obj_set_style_border_width(detail, 0, 0); lv_obj_set_style_pad_all(detail, 0, 0);
    lv_obj_set_flex_flow(detail, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(detail, 6, 0);
    lv_obj_set_scroll_dir(detail, LV_DIR_VER);
    lv_obj_t *hint = lv_label_create(detail);
    lv_label_set_text(hint, "Tik op een toets om de sneltoetsen te zien. Blauw: een sneltoets. Rood: twee of meer delen de toets.");
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0xc7c7cc), 0);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(hint, LV_PCT(100));
}
