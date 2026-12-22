#pragma once
#include "lvgl.h"
#include "cJSON.h"

/* Widgets that live entirely on the tablet: animated weather, small games, the Hakim mascot and the intro. */
void extras_reset(void);                                   /* before the UI is rebuilt */
void extras_weather(lv_obj_t *card, int w, int h, const char *state_prefix);
void extras_mirror(lv_obj_t *card, int w, int h, int monitor, int fps);   /* PC screen on the tablet */
void extras_selfcam(lv_obj_t *card, int w, int h, int rear, int mirror, int fps);   /* tablet's own camera */
void extras_camera(lv_obj_t *card, int w, int h, const char *ssid, const char *pass, const char *url, int fps);   /* Lahoux thermal camera */
void extras_mirror_at(lv_obj_t *card, int x0, int y0, int w, int h, int monitor, int fps, int quiet);
int extras_mirror_rect(lv_obj_t *card, int *x, int *y, int *w, int *h);   /* where the monitor sits in the picture */
void extras_draw(lv_obj_t *card, int w, int h, int monitor);                             /* finger drawing on the PC */
void extras_bluetooth(lv_obj_t *card, int w, int h);        /* pair and play PC sound on Bluetooth earbuds */
void extras_music(lv_obj_t *card, int w, int h, const char *state_prefix);
void extras_cover(const char *b64);                        /* 128x128 RGB565 from the PC, empty = none */
void extras_worldmap(lv_obj_t *card, int w, int h, const char *state_prefix);
void extras_toast(const char *text);                       /* short message at the bottom of the screen */
void extras_ui(int toast_ms, int toast_top);               /* how long and where toasts show */
void extras_clipboard(lv_obj_t *card, int w, int h, cJSON *opt);        /* clipboard history of the PC */
void extras_audioout(lv_obj_t *card, int w, int h, cJSON *opt);         /* choose the PC's sound output */
void extras_values(cJSON *values);                         /* new data from the PC */
void extras_game(lv_obj_t *card, const char *game, int w, int h, uint32_t accent, uint32_t text);
void extras_profile(cJSON *profile, int sw, int sh);       /* hakim + intro settings */
void extras_page(int page);                                /* page changed */
void extras_poke(void);                                    /* the user pressed something */
void extras_listen(int on);                                /* the book comes up while the PC listens to a command */
void extras_say(const char *text, const char *b64, int i, int n, int ms);   /* ... and gives an answer: text + 16 kHz speech, in n parts */
void extras_tick(void);                                    /* once per frame */
