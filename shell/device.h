#pragma once
#include "lvgl.h"
/* Opens display and touch; writes the logical screen size to sw/sh. */
lv_display_t *device_init(int *sw, int *sh);
/* +1 / -1 for each press of the volume up / down key since the last call. */
int device_volume_keys(void);
int device_power_key(void);
/* Finds this tablet's own sysfs files: "backlight", "backlight_max", "usb_online", "udc_state", "battery_cap",
 * "battery_status". Returns "" when the tablet has none. */
const char *device_path(const char *key);
/* A stable id and a readable name for this tablet. */
void device_identity(char *id, int idn, char *name, int namen);
/* Physical screen size, and the logical size the interface is drawn at. */
void device_geometry(int *phys_w, int *phys_h, int *rot);
/* Screen sharing: while on, a 150 ms-spaced RGB565 copy of the picture is kept ready. */
void device_share(int on);
const uint16_t *device_share_frame(int *w, int *h);   /* NULL when no new frame; valid until the next flush */
/* Positions (screen pixels) of all fingers now down; returns how many. */
int device_touches(int *xs, int *ys, int max);
