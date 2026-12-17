#pragma once
#include "lvgl.h"
/* Opens display and touch; writes the logical screen size to sw/sh. */
lv_display_t *device_init(int *sw, int *sh);
