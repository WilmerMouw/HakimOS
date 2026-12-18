#pragma once
#include "lvgl.h"
/* Opens display and touch; writes the logical screen size to sw/sh. */
lv_display_t *device_init(int *sw, int *sh);
/* +1 / -1 for each press of the volume up / down key since the last call. */
int device_volume_keys(void);
int device_power_key(void);
/* Positions (screen pixels) of all fingers now down; returns how many. */
int device_touches(int *xs, int *ys, int max);
