#pragma once

#include <stdbool.h>

#include "ed_sys.h"

#ifdef __cplusplus
extern "C" {
#endif

int ed_wifi_start_ap(void);
void ed_wifi_stop_ap(void);
bool ed_wifi_active(void);
const char *ed_wifi_ssid(void);
const char *ed_wifi_ip(void);
bool ed_wifi_take_request(char *name, int namesz, int *kind);

/* station (home Wi-Fi) for the online book store */
void ed_wifi_boot(void);
int ed_wifi_sta_connect(const char *ssid, const char *pass);
bool ed_wifi_sta_connected(void);
const char *ed_wifi_sta_ip(void);
const char *ed_wifi_sta_ssid(void);
char *ed_wifi_http_get(const char *url, int *out_len, int timeout_ms);
int ed_wifi_scan(ed_wifi_ap_t *out, int max);
int ed_wifi_scan_device(ed_wifi_ap_t *out, int max);

#ifdef __cplusplus
}
#endif
