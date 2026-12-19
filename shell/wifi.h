#pragma once
#include <stdint.h>
typedef struct { char ssid[33]; uint8_t bssid[6]; uint32_t freq; int dbm; int secure; /* 0 open, 1 WPA, 2 WPA2 */ } wifi_ap;
int wifi_scan(wifi_ap *out, int max);                         /* count, or <0 (see wifi_error) */
int wifi_connect(const char *ssid, const char *pass, const char *ip); /* 0 = connected; sets a static IP /24 */
int wifi_connected(void);
void wifi_down(void);
const char *wifi_error(void);
