#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char ssid[33];
    int rssi;
    int auth; /* 0 = open, non-zero = secured */
} ed_wifi_ap_t;

typedef struct {
    char data_dir[64];
    char upload_dir[96];
    char apps_dir[96];
    char books_dir[96];

    void (*set_brightness)(int pct);
    int (*get_brightness)(void);
    int (*battery_pct)(void);
    void (*get_clock)(char *buf, int bufsz);
    void (*get_date)(char *buf, int bufsz);
    bool (*wifi_active)(void);
    int (*wifi_start)(void);
    void (*wifi_stop)(void);
    const char *(*wifi_ssid)(void);
    const char *(*wifi_ip)(void);
    /* station (home Wi-Fi) status for online book store */
    bool (*sta_connected)(void);
    const char *(*sta_ip)(void);
    const char *(*sta_ssid)(void);
    /* HTTP GET; returns malloc'd NUL-terminated body, sets out_len; NULL on failure */
    char *(*http_get)(const char *url, int *out_len, int timeout_ms);
    /* on-device Wi-Fi setup: synchronous scan + async connect */
    int (*sta_scan)(ed_wifi_ap_t *out, int max);
    int (*sta_connect)(const char *ssid, const char *pass);
    int (*storage_info)(uint64_t *total, uint64_t *used);
    void (*restart)(void);
    /* Returns true when the web UI queued an install/import request.
       kind: 1 = apk, 2 = txt. name is a file name inside upload_dir. */
    bool (*take_request)(char *name, int namesz, int *kind);
} ed_sys_t;

extern ed_sys_t ed_sys;

void ed_log(const char *fmt, ...);
void ed_path_join(char *out, int outsz, const char *dir, const char *name);
bool ed_file_exists(const char *path);
void ed_ensure_dirs(void);

/* ---------- persisted key/value preferences ---------- */

int ed_prefs_init(const char *file_path);
const char *ed_prefs_get(const char *key, const char *def);
int ed_prefs_get_int(const char *key, int def);
void ed_prefs_set(const char *key, const char *value);
void ed_prefs_set_int(const char *key, int value);
void ed_prefs_save(void);

#ifdef __cplusplus
}
#endif
