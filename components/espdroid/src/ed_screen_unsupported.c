/* 未适配 APK — 已解析安装但缺少兼容执行器 */
#include "ed_ui.h"

#include "ed_apk.h"
#include "ed_apps.h"
#include "ed_sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

#define U_HEADER_BOTTOM (ED_CONTENT_Y + 58)
#define U_BTN_Y 398
#define U_BTN_H 40

static uint8_t *s_icon;

static uint8_t *unsupported_icon_ensure(void)
{
    if (!s_icon) {
#ifdef ESP_PLATFORM
        s_icon = (uint8_t *)heap_caps_malloc(ED_ICON_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        s_icon = (uint8_t *)malloc(ED_ICON_BYTES);
#endif
    }
    return s_icon;
}

static void unsupported_exit(void)
{
    if (!s_icon) return;
#ifdef ESP_PLATFORM
    heap_caps_free(s_icon);
#else
    free(s_icon);
#endif
    s_icon = NULL;
}

static void draw_unsupported(ed_canvas_t *cv)
{
    const ed_app_t *a = ed_ui_current_app();
    const ed_font_t *t16 = ed_font_get(16), *t20 = ed_font_get(20), *t24 = ed_font_get(24);
    ed_fill(cv, ed_rgb(0xF3F4F7));
    ed_canvas_set_clip(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H);
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, 58, ed_rgb(0xFFFFFF));
    ed_fill_rect(cv, 0, U_HEADER_BOTTOM - 1, ED_SCREEN_W, 1, ed_rgb(0xE8EAEE));
    ed_text_draw(cv, 20, ED_CONTENT_Y + 14, t20, ed_rgb(0x1D1D22), "兼容运行");
    ed_text_draw_right(cv, 460, ED_CONTENT_Y + 19, t16, ed_rgb(0x8A8A94), "ESP-Droid 兼容层");

    if (!a) {
        ed_text_draw_center(cv, 240, 220, t20, ed_rgb(0x8A8A94), "没有可运行的应用");
        return;
    }
    /* app identity */
    int y = U_HEADER_BOTTOM + 8;
    uint8_t *ibuf = a->has_icon ? unsupported_icon_ensure() : NULL;
    if (ibuf && ed_apps_load_icon(a->package, ibuf)) {
        ed_appicon_draw_raw(cv, ibuf, 24, y, 56);
    } else {
        ed_appicon_draw(cv, "apk", 24, y, 56);
    }
    ed_text_draw_ellipsis(cv, 94, y + 2, t24, ed_rgb(0x1D1D22), a->label, 360);
    ed_text_draw_ellipsis(cv, 94, y + 32, t16, ed_rgb(0x8A8A94), a->package, 360);

    /* warning card */
    y = U_HEADER_BOTTOM + 76;
    ed_fill_round_rect(cv, 16, y, 448, 140, 18, ed_rgb(0xFFFFFF));
    ed_fill_round_rect(cv, 32, y + 14, 36, 36, 10, ed_rgb(0xFFF0E8));
    ed_icon_draw_center(cv, "info", 50, y + 32, 24, ed_rgb(0xFF5A2E), 255);
    ed_text_draw(cv, 78, y + 20, t20, ed_rgb(0x1D1D22), "暂未适配该应用的执行器");
    ed_draw_wrapped(cv, 32, y + 64, 416, t16, ed_rgb(0x5A5A64),
                    "APK 已成功解析并安装，但它的 Android 代码无法在 ESP32-S31 上直接运行。ESP-Droid 通过等效兼容执行器提供应用功能，目前仅适配了番茄免费小说。",
                    3, 23);

    /* parsed info card */
    y = U_HEADER_BOTTOM + 222;
    ed_fill_round_rect(cv, 16, y, 448, 88, 18, ed_rgb(0xFFFFFF));
    ed_text_draw(cv, 32, y + 6, t20, ed_rgb(0x1D1D22), "已解析信息");
    char ver[80];
    snprintf(ver, sizeof(ver), "%s (%d)", a->version, a->version_code);
    char sdk[48];
    snprintf(sdk, sizeof(sdk), "%d / %d", a->min_sdk, a->target_sdk);
    char pc[48];
    snprintf(pc, sizeof(pc), "%d 项 / %d 个", a->perm_count, a->activity_count);
    char abi[48];
    snprintf(abi, sizeof(abi), "%.20s", a->abi[0] ? a->abi : "未知");
    ed_text_draw(cv, 32, y + 36, t16, ed_rgb(0x8A8A94), "版本");
    ed_text_draw_ellipsis(cv, 92, y + 36, t16, ed_rgb(0x1D1D22), ver, 132);
    ed_text_draw(cv, 244, y + 36, t16, ed_rgb(0x8A8A94), "SDK");
    ed_text_draw_ellipsis(cv, 300, y + 36, t16, ed_rgb(0x1D1D22), sdk, 132);
    ed_text_draw(cv, 32, y + 60, t16, ed_rgb(0x8A8A94), "权限");
    ed_text_draw_ellipsis(cv, 92, y + 60, t16, ed_rgb(0x1D1D22), pc, 132);
    ed_text_draw(cv, 244, y + 60, t16, ed_rgb(0x8A8A94), "ABI");
    ed_text_draw_ellipsis(cv, 300, y + 60, t16, ed_rgb(0x1D1D22), abi, 132);

    /* button */
    ed_fill_round_rect(cv, 16, U_BTN_Y, 448, U_BTN_H, 20, ed_rgb(0xFF5A2E));
    ed_text_draw_center(cv, 240, U_BTN_Y + (U_BTN_H - t20->line_height) / 2, t20, ed_rgb(0xFFFFFF), "返回桌面");
}

static void unsupported_touch(int x, int y, int phase)
{
    (void)x;
    if (phase != ED_TOUCH_UP) return;
    if (y >= U_BTN_Y && y < U_BTN_Y + U_BTN_H) {
        ed_ui_home();
    }
}

const ed_app_ui_t ed_ui_unsupported = {
    .id = "unsupported",
    .enter = NULL,
    .exit = unsupported_exit,
    .draw = draw_unsupported,
    .touch = unsupported_touch,
    .tick = NULL,
    .back = NULL,
};
