#pragma once
#include "lvgl.h"
#include "cJSON.h"

/* Android-like home screen for when the tablet is not connected to the PC (see launcher.c). */
void launcher_init(int w, int h);
void launcher_show(void);
void launcher_hide(void);                       /* also closes an open app */
int launcher_visible(void);
void launcher_close_app(void);                  /* before the Stream Deck UI is rebuilt */
void hud_text2(char *out, int n, int clock, int batt, int h24);
int launcher_delay_ms(void);
void hud_text(char *out, int n);                /* "14:32   85%": clock (when known) and battery */
void launcher_remember_camera(cJSON *profile); /* keeps the camera widget's Wi-Fi settings on the tablet */
