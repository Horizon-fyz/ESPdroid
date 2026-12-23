#pragma once

#include "ed_sys.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 左侧 H2 DVP 摄像头服务：OV3640 / SC101IOT，实时预览 + JPEG 拍照 + 图库 */
void ed_camera_init(void);
const ed_camera_status_t *ed_camera_status(void);
int ed_camera_start(void);
void ed_camera_stop(void);
int ed_camera_capture(void);
void ed_camera_set_flash(bool on);
void ed_camera_set_flip(bool flip);
void ed_camera_set_preview(bool on);
bool ed_camera_get_preview(uint16_t *dst, int dst_w, int dst_h, int src_y);
bool ed_camera_photo_info(int index, char *name, int namesz, int *size);
bool ed_camera_load_photo(int index, uint16_t *dst, int w, int h);
bool ed_camera_delete_photo(int index);

#ifdef __cplusplus
}
#endif
