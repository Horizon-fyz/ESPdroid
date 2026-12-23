#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ed_apps.h"
#include "ed_gfx.h"
#include "ed_sys.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ED_SCREEN_W 480
#define ED_SCREEN_H 480
#define ED_STATUS_H 30
#define ED_NAV_H 38
#define ED_CONTENT_Y ED_STATUS_H
#define ED_CONTENT_H (ED_SCREEN_H - ED_STATUS_H - ED_NAV_H)
#define ED_CONTENT_BOTTOM (ED_STATUS_H + ED_CONTENT_H)

typedef enum {
    ED_TOUCH_DOWN = 0,
    ED_TOUCH_MOVE = 1,
    ED_TOUCH_UP = 2,
} ed_touch_phase_t;

typedef struct {
    const char *id;
    void (*enter)(const ed_app_t *app, const char *arg);
    void (*exit)(void);
    void (*draw)(ed_canvas_t *cv);
    void (*touch)(int x, int y, int phase);
    void (*tick)(uint32_t dt_ms);
    bool (*back)(void); /* true = handled inside app, false = go home */
} ed_app_ui_t;

/* screens implemented in separate files */
extern const ed_app_ui_t ed_ui_fanqie;
extern const ed_app_ui_t ed_ui_manager;
extern const ed_app_ui_t ed_ui_wireless;
extern const ed_app_ui_t ed_ui_settings;
extern const ed_app_ui_t ed_ui_hardware;
extern const ed_app_ui_t ed_ui_camera;
extern const ed_app_ui_t ed_ui_unsupported;
void ed_ui_launcher_enter(void);
void ed_ui_launcher_exit(void);
void ed_ui_launcher_draw(ed_canvas_t *cv);
void ed_ui_launcher_touch(int x, int y, int phase);
void ed_ui_launcher_refresh(void);
void ed_ui_launcher_tick(uint32_t dt_ms);

void ed_ui_init(void);
void ed_ui_touch(int x, int y, int phase);
void ed_ui_key_back(void);
void ed_ui_key_home(void);
void ed_ui_key_recents(void);
void ed_ui_tick(uint32_t dt_ms);
void ed_ui_render(ed_canvas_t *cv);
bool ed_ui_dirty(void);
void ed_ui_invalidate(void);

void ed_ui_launch(const char *ui_id, const ed_app_t *app, const char *arg);
void ed_ui_home(void);
const ed_app_t *ed_ui_current_app(void);
const char *ed_ui_current_arg(void);
void ed_ui_toast(const char *fmt, ...);
void ed_ui_busy_show(const char *title, const char *detail);
void ed_ui_busy_hide(void);
bool ed_ui_busy(void);

void ed_ui_draw_boot(ed_canvas_t *cv, int progress_pct, const char *status);

/* deferred APK install from local UI or web upload */
void ed_ui_request_install(const char *file_name);
bool ed_ui_has_pending_install(void);
void ed_ui_process_pending_install(void);

/* deferred online (Wi-Fi) tasks: main loop renders a loading frame, then runs the request */
#define ED_NET_SEARCH 1
#define ED_NET_OPEN_BOOK 2
#define ED_NET_MORE 3
#define ED_NET_CHAPTER 4
#define ED_NET_WIFI_SCAN 5
void ed_ui_request_net(int kind, const char *arg, int num);
bool ed_ui_has_pending_net(void);
void ed_ui_process_pending_net(void);
/* notice from ed_online.c back into the fanqie screen */
void ed_fanqie_net_done(int kind, int ok);
/* notice for on-device Wi-Fi scan */
void ed_wireless_net_done(int ok);
const ed_wifi_ap_t *ed_ui_scan_aps(int *count);
int ed_ui_scan_result(void);

/* search request queued from the device web page */
void ed_ui_request_web_search(const char *keyword);
bool ed_ui_has_pending_web_search(void);
void ed_ui_process_pending_web_search(void);

/* shared small helpers for screens */
bool ed_hit(int x, int y, int rx, int ry, int rw, int rh);
void ed_draw_cover(ed_canvas_t *cv, int x, int y, int w, int h, int r, uint32_t c_top,
                   uint32_t c_bottom, const char *title, const char *author, bool big);
int ed_draw_wrapped(ed_canvas_t *cv, int x, int y, int maxw, const ed_font_t *f, ed_color_t color,
                    const char *str, int max_lines, int line_h);

#ifdef __cplusplus
}
#endif
