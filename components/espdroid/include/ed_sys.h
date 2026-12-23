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

/* 板载硬件实时状态（主循环周期刷新，只读快照） */
typedef struct {
    bool battery_ok;
    bool charging;
    int battery_pct;
    int battery_mv;
    int battery_ma;
    int battery_temp_x10;
    int remaining_mah;
    int health_pct;
    bool imu_ok;
    float accel[3];
    float gyro[3];
    bool mag_ok[2];
    float mag[2][3];
    int heading_deg;
    bool audio_ok;
    bool mic_ok;
    int audio_busy; /* 0 idle, 1 recording, 2 playback */
    int volume;
    bool subboard_ok;
    bool sub_left;
    bool sub_right;
    bool led_supported;
    bool led_on;
    bool board_v1_2;
    char board_rev[12];
} ed_hw_status_t;

/* 左侧 H2 摄像头模块实时状态（设备端由 main/ed_camera.c 提供，主机为模拟桩） */
typedef struct {
    bool available;
    bool starting;
    bool streaming;
    bool capturing;
    bool flash;
    bool flip;
    bool preview_on;
    int width, height;
    int fps;
    int photo_count;
    uint32_t frame_seq;
    char sensor[16];
    char message[96];
    char last_photo[24];
} ed_camera_status_t;

#define ED_SND_TAP 1
#define ED_SND_OK 2
#define ED_SND_ERR 3
#define ED_SND_TEST 4
#define ED_SND_RECORD_PLAY 5
#define ED_SND_BOOT 6

/* 按需启用的硬件模块掩码（避免开机默认初始化/轮询增加功耗） */
#define ED_HW_BATTERY 1
#define ED_HW_SENSORS 2
#define ED_HW_SUBBOARD 4
#define ED_HW_AUDIO 8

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
    /* HTTP GET; returns reusable internal NUL-terminated body (valid until next call, do NOT free),
       sets out_len; NULL on failure */
    char *(*http_get)(const char *url, int *out_len, int timeout_ms);
    /* on-device Wi-Fi setup: synchronous scan + async connect */
    int (*sta_scan)(ed_wifi_ap_t *out, int max);
    int (*sta_connect)(const char *ssid, const char *pass);
    /* onboard peripherals: battery / IMU / mag / audio / motor */
    const ed_hw_status_t *(*hw_status)(void);
    int (*hw_activate)(int mask);
    void (*hw_deactivate)(int mask);
    void (*haptic)(int percent, int ms);
    int (*sound_play)(int event);
    int (*set_volume)(int pct);
    void (*power_off)(void);
    int (*storage_info)(uint64_t *total, uint64_t *used);
    void (*restart)(void);
    /* Returns true when the web UI queued an install/import request.
       kind: 1 = apk, 2 = txt. name is a file name inside upload_dir. */
    bool (*take_request)(char *name, int namesz, int *kind);

    /* left-slot camera module (DVP), optional on host */
    const ed_camera_status_t *(*camera_status)(void);
    int (*camera_start)(void);
    void (*camera_stop)(void);
    int (*camera_capture)(void);
    void (*camera_set_flash)(bool on);
    void (*camera_set_flip)(bool flip);
    void (*camera_set_preview)(bool on);
    bool (*camera_get_preview)(uint16_t *dst, int dst_w, int dst_h, int src_y);
    bool (*camera_photo_info)(int index, char *name, int namesz, int *size);
    bool (*camera_load_photo)(int index, uint16_t *dst, int w, int h);
    bool (*camera_delete_photo)(int index);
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
