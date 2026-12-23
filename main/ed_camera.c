/* 官方左侧 H2 摄像头模块服务（OV3640 / SC101IOT）
 * 采集 UYVY 帧 -> PPA 裁剪/缩放/旋转为 480x480 RGB565 -> UI 预览
 * 拍照使用硬件 JPEG 编码并保存到 /nand/espdroid/photos，图库用硬件解码。 */
#include "ed_camera.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "bsp/esp_mosaico.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_jpeg_enc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "linux/videodev2.h"
#include "mosaico_module_camera.h"

static const char *TAG = "ed_camera";

#define CAM_W 480
#define CAM_H 480
#define CAM_CROP 640
#define CAM_ALIGN 128
#define CAM_BUF_BYTES (CAM_W * CAM_H * 2)
#define JPEG_QUALITY 80
#define JPEG_MAX_BYTES (256 * 1024)
#define PHOTO_MAX 64
#define CAM_FAIL_LIMIT 3
#define CAM_RETRY_MS 700

typedef struct {
    char name[24];
    int size;
} cam_photo_t;

static ed_camera_status_t s_st;
static mosaico_camera_handle_t s_cam;
static bool s_opened;
static bool s_streaming;
static ppa_client_handle_t s_ppa;
static uint16_t *s_buf[2];
static int s_write_idx;
static volatile int s_pub_idx = -1;
static uint8_t *s_jpeg_buf;
static uint8_t *s_jpeg_load;
static bool s_res_ready;

static TaskHandle_t s_task;
static SemaphoreHandle_t s_task_done;
static SemaphoreHandle_t s_photo_lock;
static volatile bool s_want_run;
static volatile bool s_preview_on;
static volatile bool s_capture_req;
static volatile bool s_flash_want;
static bool s_flash_applied;

static char s_photo_dir[128];
static cam_photo_t s_photos[PHOTO_MAX];
static int s_photo_count;

static void set_message(const char *msg)
{
    snprintf(s_st.message, sizeof(s_st.message), "%s", msg ? msg : "");
    s_st.frame_seq++;
}

static size_t align_up_size(size_t v, size_t a)
{
    return (v + a - 1U) & ~(a - 1U);
}

static uint32_t align_down_even(uint32_t v)
{
    return v & ~1U;
}

static bool has_jpg_ext(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && strcasecmp(name + n - 4, ".jpg") == 0;
}

static void scan_photos(void)
{
    if (!s_photo_lock) return;
    xSemaphoreTake(s_photo_lock, portMAX_DELAY);
    s_photo_count = 0;
    DIR *d = opendir(s_photo_dir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL && s_photo_count < PHOTO_MAX) {
            if (de->d_name[0] == '.' || !has_jpg_ext(de->d_name)) continue;
            char path[256];
            snprintf(path, sizeof(path), "%s/%s", s_photo_dir, de->d_name);
            struct stat st;
            if (stat(path, &st) != 0 || st.st_size <= 0) continue;
            snprintf(s_photos[s_photo_count].name, sizeof(s_photos[s_photo_count].name), "%s", de->d_name);
            s_photos[s_photo_count].size = (int)st.st_size;
            s_photo_count++;
        }
        closedir(d);
    }
    /* 文件名按 0001.jpg 递增，简单插入排序 */
    for (int i = 1; i < s_photo_count; i++) {
        cam_photo_t key = s_photos[i];
        int j = i - 1;
        while (j >= 0 && strcmp(s_photos[j].name, key.name) > 0) {
            s_photos[j + 1] = s_photos[j];
            j--;
        }
        s_photos[j + 1] = key;
    }
    s_st.photo_count = s_photo_count;
    if (s_photo_count > 0) {
        if (!s_st.last_photo[0] || strcmp(s_st.last_photo, s_photos[s_photo_count - 1].name) != 0) {
            snprintf(s_st.last_photo, sizeof(s_st.last_photo), "%s", s_photos[s_photo_count - 1].name);
        }
    } else {
        s_st.last_photo[0] = 0;
    }
    xSemaphoreGive(s_photo_lock);
}

static int next_photo_serial(void)
{
    int mx = 0;
    if (s_photo_lock) xSemaphoreTake(s_photo_lock, portMAX_DELAY);
    for (int i = 0; i < s_photo_count; i++) {
        int n = atoi(s_photos[i].name);
        if (n > mx) mx = n;
    }
    if (s_photo_lock) xSemaphoreGive(s_photo_lock);
    return mx + 1;
}

static void release_resources(void)
{
    if (s_buf[0]) { heap_caps_free(s_buf[0]); s_buf[0] = NULL; }
    if (s_buf[1]) { heap_caps_free(s_buf[1]); s_buf[1] = NULL; }
    if (s_jpeg_buf) { heap_caps_free(s_jpeg_buf); s_jpeg_buf = NULL; }
    if (s_jpeg_load) { heap_caps_free(s_jpeg_load); s_jpeg_load = NULL; }
    s_pub_idx = -1;
    s_write_idx = 0;
    s_res_ready = false;
}

static bool ensure_resources(void)
{
    if (!s_photo_dir[0]) {
        snprintf(s_photo_dir, sizeof(s_photo_dir), "%s/photos", ed_sys.data_dir[0] ? ed_sys.data_dir : "/nand/espdroid");
        mkdir(s_photo_dir, 0755);
    }
    if (!s_photo_lock) s_photo_lock = xSemaphoreCreateMutex();
    if (!s_task_done) s_task_done = xSemaphoreCreateBinary();
    if (!s_photo_lock || !s_task_done) {
        set_message("内存不足，无法启动摄像头");
        return false;
    }
    scan_photos();
    if (s_res_ready) return true;

    const size_t bytes = align_up_size(CAM_BUF_BYTES, CAM_ALIGN);
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    s_buf[0] = heap_caps_aligned_calloc(CAM_ALIGN, 1, bytes, caps);
    s_buf[1] = heap_caps_aligned_calloc(CAM_ALIGN, 1, bytes, caps);
    s_jpeg_buf = heap_caps_malloc(JPEG_MAX_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_jpeg_load = heap_caps_malloc(JPEG_MAX_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_buf[0] || !s_buf[1] || !s_jpeg_buf || !s_jpeg_load) {
        release_resources();
        set_message("PSRAM 不足，无法启动摄像头");
        return false;
    }
    if (!s_ppa) {
        const ppa_client_config_t ppa_config = {
            .oper_type = PPA_OPERATION_SRM,
            .max_pending_trans_num = 1,
        };
        if (ppa_register_client(&ppa_config, &s_ppa) != ESP_OK) {
            release_resources();
            set_message("PPA 初始化失败");
            return false;
        }
    }
    s_res_ready = true;
    return true;
}

static esp_err_t convert_frame(const mosaico_camera_frame_t *frame, uint16_t *dst)
{
    if (!frame || !frame->data || !dst) return ESP_ERR_INVALID_ARG;
    if (frame->pixel_format != V4L2_PIX_FMT_UYVY) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (frame->width < CAM_CROP || frame->height < CAM_CROP) {
        return ESP_ERR_INVALID_SIZE;
    }
    const uint32_t bpl = frame->bytes_per_line ? frame->bytes_per_line : frame->width * 2U;
    if ((bpl % 2U) != 0) return ESP_ERR_INVALID_SIZE;

    esp_err_t ret = esp_cache_msync((void *)frame->data, frame->size,
                                    ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    if (ret != ESP_OK) return ret;
    ret = esp_cache_msync(dst, CAM_BUF_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    if (ret != ESP_OK) return ret;

    const ppa_srm_oper_config_t operation = {
        .in = {
            .buffer = frame->data,
            .pic_w = bpl / 2U,
            .pic_h = frame->height,
            .block_w = CAM_CROP,
            .block_h = CAM_CROP,
            .block_offset_x = align_down_even((frame->width - CAM_CROP) / 2U),
            .block_offset_y = align_down_even((frame->height - CAM_CROP) / 2U),
            .srm_cm = PPA_SRM_COLOR_MODE_YUV422_UYVY,
            .yuv_range = PPA_COLOR_RANGE_LIMIT,
            .yuv_std = PPA_COLOR_CONV_STD_RGB_YUV_BT601,
        },
        .out = {
            .buffer = dst,
            .buffer_size = align_up_size(CAM_BUF_BYTES, CAM_ALIGN),
            .pic_w = CAM_W,
            .pic_h = CAM_H,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_270,
        .scale_x = (float)CAM_W / (float)CAM_CROP,
        .scale_y = (float)CAM_H / (float)CAM_CROP,
        .mirror_x = s_st.flip,
        .mirror_y = true,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    ret = ppa_do_scale_rotate_mirror(s_ppa, &operation);
    if (ret != ESP_OK) return ret;
    return esp_cache_msync(dst, CAM_BUF_BYTES,
                           ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
}

static esp_err_t encode_jpeg(const uint16_t *src, int *out_size)
{
    jpeg_enc_config_t cfg = DEFAULT_JPEG_ENC_CONFIG();
    cfg.width = CAM_W;
    cfg.height = CAM_H;
    cfg.src_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    cfg.subsampling = JPEG_SUBSAMPLE_420;
    cfg.quality = JPEG_QUALITY;

    jpeg_enc_handle_t enc = NULL;
    jpeg_error_t jr = jpeg_enc_open(&cfg, &enc);
    if (jr != JPEG_ERR_OK) return ESP_FAIL;
    jr = jpeg_enc_process(enc, (uint8_t *)src, CAM_W * CAM_H * 2, s_jpeg_buf, JPEG_MAX_BYTES, out_size);
    jpeg_enc_close(enc);
    if (jr != JPEG_ERR_OK || *out_size <= 0) return ESP_FAIL;
    return ESP_OK;
}

static esp_err_t decode_jpeg(const uint8_t *data, size_t size, uint16_t *dst, int w, int h)
{
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    jpeg_dec_handle_t dec = NULL;
    jpeg_error_t jr = jpeg_dec_open(&cfg, &dec);
    if (jr != JPEG_ERR_OK) return ESP_FAIL;

    jpeg_dec_io_t io = {
        .inbuf = (uint8_t *)data,
        .inbuf_len = (int)size,
        .inbuf_remain = 0,
        .outbuf = (uint8_t *)dst,
        .out_size = 0,
    };
    jpeg_dec_header_info_t header = {0};
    jr = jpeg_dec_parse_header(dec, &io, &header);
    if (jr != JPEG_ERR_OK) {
        jpeg_dec_close(dec);
        return ESP_FAIL;
    }
    int out_len = 0;
    jr = jpeg_dec_get_outbuf_len(dec, &out_len);
    if (jr != JPEG_ERR_OK || out_len <= 0 || (size_t)out_len > (size_t)w * (size_t)h * 2U ||
        header.width != w || header.height != h) {
        jpeg_dec_close(dec);
        return ESP_ERR_INVALID_SIZE;
    }
    io.outbuf = (uint8_t *)dst;
    jr = jpeg_dec_process(dec, &io);
    jpeg_dec_close(dec);
    return jr == JPEG_ERR_OK ? ESP_OK : ESP_FAIL;
}

static esp_err_t save_photo(const uint8_t *data, int size, char *name_out, int namesz)
{
    if (s_photo_count >= PHOTO_MAX) return ESP_ERR_NO_MEM;
    int serial = next_photo_serial();
    char name[24];
    snprintf(name, sizeof(name), "%04d.jpg", serial);
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", s_photo_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return ESP_FAIL;
    size_t w = fwrite(data, 1, (size_t)size, f);
    fflush(f);
    fclose(f);
    if (w != (size_t)size) {
        remove(path);
        return ESP_FAIL;
    }
    scan_photos();
    if (name_out && namesz > 0) snprintf(name_out, (size_t)namesz, "%s", name);
    return ESP_OK;
}

/* 手电筒模式：由相机任务串行调用，避免与 get_frame 争用驱动锁 */
static void apply_flash(bool on)
{
    if (!s_cam) return;
    if (on) {
        esp_err_t ret = mosaico_camera_flash_trigger(s_cam);
        s_flash_applied = (ret == ESP_OK);
        ESP_LOGI(TAG, "camera flash on: %s", esp_err_to_name(ret));
    } else {
        (void)mosaico_camera_flash_stop(s_cam);
        s_flash_applied = false;
        ESP_LOGI(TAG, "camera flash off");
    }
}

static void do_capture(void)
{
    s_st.capturing = true;
    s_st.frame_seq++;

    mosaico_camera_frame_t frame = {0};
    esp_err_t ret = mosaico_camera_get_frame(s_cam, &frame);
    if (ret == ESP_OK) {
        ret = convert_frame(&frame, s_buf[s_write_idx]);
        esp_err_t rr = mosaico_camera_return_frame(s_cam, &frame);
        if (ret == ESP_OK && rr != ESP_OK) ret = rr;
    }

    if (ret == ESP_OK) {
        int jpeg_size = 0;
        ret = encode_jpeg(s_buf[s_write_idx], &jpeg_size);
        if (ret == ESP_OK) {
            char name[24] = {0};
            ret = save_photo(s_jpeg_buf, jpeg_size, name, sizeof(name));
            if (ret == ESP_OK) {
                s_pub_idx = s_write_idx;
                s_write_idx ^= 1;
                set_message("照片已保存");
            } else if (ret == ESP_ERR_NO_MEM) {
                set_message("照片数量已达上限（64 张）");
            } else {
                set_message("照片保存失败");
            }
        } else {
            set_message("JPEG 编码失败");
        }
    } else {
        set_message("拍照失败，请重试");
    }
    s_st.capturing = false;
    s_st.frame_seq++;
}

static void close_camera(void)
{
    if (s_cam) {
        if (s_streaming) (void)mosaico_camera_stop_stream(s_cam);
        if (s_opened) (void)mosaico_camera_close(s_cam);
        esp_err_t ret = mosaico_camera_del(s_cam);
        if (ret == ESP_OK) {
            s_cam = NULL;
        } else {
            ESP_LOGW(TAG, "camera delete failed: %s", esp_err_to_name(ret));
        }
    }
    s_opened = false;
    s_streaming = false;
    s_flash_applied = false;
    s_st.available = false;
    s_st.streaming = false;
    s_st.frame_seq++;
}

static esp_err_t open_camera(void)
{
    s_st.starting = true;
    set_message("正在检测摄像头…");
    mosaico_camera_config_t cfg = MOSAICO_CAMERA_DEFAULT_CONFIG();
    cfg.slot = MOSAICO_MODULE_MGR_SLOT_LEFT;
    cfg.buffer_count = 2;
    cfg.frame_timeout_ms = 1000;
    cfg.discovery_timeout_ms = 1200;

    esp_err_t ret = mosaico_camera_new(&cfg, &s_cam);
    if (ret == ESP_OK) ret = mosaico_camera_open(s_cam);
    if (ret == ESP_OK) {
        s_opened = true;
        s_st.available = true;
    }
    if (ret == ESP_OK) ret = mosaico_camera_start_stream(s_cam);
    if (ret != ESP_OK) {
        const esp_err_t rr = ret;
        if (s_cam) {
            if (s_opened) (void)mosaico_camera_close(s_cam);
            (void)mosaico_camera_del(s_cam);
            s_cam = NULL;
        }
        s_opened = false;
        s_streaming = false;
        s_st.available = false;
        s_st.streaming = false;
        s_st.starting = false;
        if (rr == ESP_ERR_NOT_FOUND || rr == ESP_ERR_TIMEOUT) {
            set_message("未检测到左侧摄像头模块，请检查 H2 插槽");
        } else if (rr == ESP_ERR_NOT_SUPPORTED) {
            set_message("摄像头模块不受支持，请确认插在左侧 H2");
        } else {
            char buf[64];
            snprintf(buf, sizeof(buf), "打开摄像头失败 (%s)", esp_err_to_name(rr));
            set_message(buf);
        }
        return rr;
    }
    s_streaming = true;
    s_st.streaming = true;
    s_st.starting = false;
    s_flash_applied = false;
    if (s_flash_want) apply_flash(true);

    mosaico_camera_info_t info = {0};
    if (mosaico_camera_get_info(s_cam, &info) == ESP_OK) {
        s_st.width = (int)info.width;
        s_st.height = (int)info.height;
        s_st.fps = (int)info.frame_rate;
        if (info.width == 1024) snprintf(s_st.sensor, sizeof(s_st.sensor), "OV3640");
        else if (info.width == 1280) snprintf(s_st.sensor, sizeof(s_st.sensor), "SC101IOT");
        else snprintf(s_st.sensor, sizeof(s_st.sensor), "DVP");
        ESP_LOGI(TAG, "camera opened: %s %ux%u fps=%u", s_st.sensor, info.width, info.height,
                 info.frame_rate);
    } else {
        snprintf(s_st.sensor, sizeof(s_st.sensor), "DVP");
    }
    s_pub_idx = -1;
    s_write_idx = 0;
    set_message("预览中");
    return ESP_OK;
}

static void camera_task(void *arg)
{
    (void)arg;
    int failures = 0;
    bool restart_tried = false;
    s_st.frame_seq++;

    while (s_want_run) {
        if (!s_cam) {
            if (open_camera() != ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(CAM_RETRY_MS));
                continue;
            }
            failures = 0;
            restart_tried = false;
        }
        if (!s_want_run) break;
        if (s_flash_want != s_flash_applied) {
            apply_flash(s_flash_want);
        }
        if (s_capture_req) {
            s_capture_req = false;
            do_capture();
            continue;
        }

        mosaico_camera_frame_t frame = {0};
        esp_err_t ret = mosaico_camera_get_frame(s_cam, &frame);
        if (ret == ESP_ERR_INVALID_SIZE) continue;
        if (ret != ESP_OK) {
            failures++;
            if (failures >= CAM_FAIL_LIMIT) {
                if (!restart_tried) {
                    ESP_LOGW(TAG, "capture failed %d times, restart stream", failures);
                    if (mosaico_camera_restart(s_cam) == ESP_OK) {
                        restart_tried = true;
                        failures = 0;
                        continue;
                    }
                }
                close_camera();
                set_message("摄像头连接中断，正在重试…");
                vTaskDelay(pdMS_TO_TICKS(CAM_RETRY_MS));
            }
            continue;
        }
        failures = 0;
        restart_tried = false;

        if (!s_preview_on) {
            (void)mosaico_camera_return_frame(s_cam, &frame);
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        esp_err_t cr = convert_frame(&frame, s_buf[s_write_idx]);
        (void)mosaico_camera_return_frame(s_cam, &frame);
        if (cr == ESP_OK) {
            s_pub_idx = s_write_idx;
            s_write_idx ^= 1;
            s_st.frame_seq++;
        }
    }

    close_camera();
    release_resources();
    s_st.starting = false;
    s_st.available = false;
    s_st.streaming = false;
    s_st.capturing = false;
    s_st.message[0] = 0;
    s_st.frame_seq++;
    ESP_LOGI(TAG, "camera service stopped, frame buffers released (psram free=%u)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    s_task = NULL;
    xSemaphoreGive(s_task_done);
    vTaskDelete(NULL);
}

void ed_camera_init(void)
{
    memset(&s_st, 0, sizeof(s_st));
    s_st.flip = ed_prefs_get_int("camera_flip", 0) != 0;
    s_flash_want = ed_prefs_get_int("camera_flash", 0) != 0;
    s_st.flash = s_flash_want;
    s_flash_applied = false;
    snprintf(s_st.message, sizeof(s_st.message), "摄像头未启动");
}

const ed_camera_status_t *ed_camera_status(void)
{
    return &s_st;
}

int ed_camera_start(void)
{
    if (s_task) {
        s_want_run = true;
        s_preview_on = true;
        ed_camera_set_preview(true);
        return 0;
    }
    if (!ensure_resources()) return -1;
    s_want_run = true;
    s_preview_on = true;
    s_capture_req = false;
    s_st.capturing = false;
    s_st.frame_seq++;
    if (s_task_done) xSemaphoreTake(s_task_done, 0);
    if (xTaskCreate(camera_task, "camera", 10240, NULL, 5, &s_task) != pdPASS) {
        s_task = NULL;
        s_want_run = false;
        set_message("摄像头任务创建失败");
        return -1;
    }
    ESP_LOGI(TAG, "camera service starting");
    return 0;
}

void ed_camera_stop(void)
{
    s_want_run = false;
    s_preview_on = false;
    s_st.preview_on = false;
    s_capture_req = false;
    if (s_task && s_task_done) {
        if (xSemaphoreTake(s_task_done, pdMS_TO_TICKS(2500)) != pdTRUE) {
            ESP_LOGW(TAG, "camera stop timeout");
        }
    }
}

int ed_camera_capture(void)
{
    if (!s_task || !s_st.streaming || s_st.capturing) return -1;
    s_capture_req = true;
    s_st.capturing = true;
    s_st.frame_seq++;
    return 0;
}

void ed_camera_set_flash(bool on)
{
    s_flash_want = on;
    s_st.flash = on;
    s_st.frame_seq++;
}

void ed_camera_set_flip(bool flip)
{
    s_st.flip = flip;
    s_st.frame_seq++;
}

void ed_camera_set_preview(bool on)
{
    s_preview_on = on;
    s_st.preview_on = on;
}

bool ed_camera_get_preview(uint16_t *dst, int dst_w, int dst_h, int src_y)
{
    if (!dst || dst_w != CAM_W || dst_h <= 0 || src_y < 0 || src_y + dst_h > CAM_H) return false;
    int idx = s_pub_idx;
    if (idx < 0 || idx > 1 || !s_buf[idx]) return false;
    const uint16_t *src = s_buf[idx] + src_y * CAM_W;
    for (int r = 0; r < dst_h; r++) {
        memcpy(dst + r * dst_w, src + r * CAM_W, CAM_W * sizeof(uint16_t));
    }
    return true;
}

bool ed_camera_photo_info(int index, char *name, int namesz, int *size)
{
    if (!s_photo_lock) return false;
    bool ok = false;
    xSemaphoreTake(s_photo_lock, portMAX_DELAY);
    if (index >= 0 && index < s_photo_count) {
        if (name && namesz > 0) snprintf(name, (size_t)namesz, "%s", s_photos[index].name);
        if (size) *size = s_photos[index].size;
        ok = true;
    }
    xSemaphoreGive(s_photo_lock);
    return ok;
}

bool ed_camera_load_photo(int index, uint16_t *dst, int w, int h)
{
    if (!dst || w != CAM_W || h != CAM_H || !s_jpeg_load) return false;
    char name[24] = {0};
    int size = 0;
    if (!ed_camera_photo_info(index, name, sizeof(name), &size)) return false;
    if (size <= 0 || size > JPEG_MAX_BYTES) return false;
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", s_photo_dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t rd = fread(s_jpeg_load, 1, (size_t)size, f);
    fclose(f);
    if (rd != (size_t)size) return false;
    esp_err_t ret = decode_jpeg(s_jpeg_load, (size_t)size, dst, w, h);
    if (ret != ESP_OK) ESP_LOGW(TAG, "decode %s failed: %s", name, esp_err_to_name(ret));
    return ret == ESP_OK;
}

bool ed_camera_delete_photo(int index)
{
    char name[24] = {0};
    if (!ed_camera_photo_info(index, name, sizeof(name), NULL)) return false;
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", s_photo_dir, name);
    bool ok = remove(path) == 0;
    if (ok) {
        scan_photos();
        s_st.frame_seq++;
    }
    return ok;
}
