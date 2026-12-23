/* 板载硬件服务（按需启用）：电池、音频、马达、IMU、磁力计、扩展槽、状态灯
 * 开机只记录主板版本与音量偏好，不初始化任何外设；由页面显式 activate/deactivate。 */
#include "ed_hw.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "bsp/esp_mosaico.h"
#include "driver/i2c_master.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "espdroid-hw";

#define AUDIO_SR 16000
#define AUDIO_CH 2
#define AUDIO_CHUNK 512
#define RECORD_SECONDS 3
#define PI_F 3.14159265f

static ed_hw_status_t s_st;
static int s_active_masks;

static bool s_motor_inited;
static bool s_motor_ok;
static bool s_motor_on;
static int64_t s_haptic_until_ms;

static bool s_batt_inited;
static bool s_imu_inited;
static bool s_mag_inited[2];
static bool s_led_inited;
static bool s_led_supported;
static int64_t s_last_poll_ms;

static bool s_audio_inited;
static bool s_audio_ok;
static bool s_mic_ok;
static bool s_spk_open;
static esp_codec_dev_handle_t s_spk;
static esp_codec_dev_handle_t s_mic;
static QueueHandle_t s_snd_q;

/* ---------------- motor (lazy) ---------------- */

static bool ensure_motor(void)
{
    if (s_motor_inited) return s_motor_ok;
    s_motor_inited = true;
    s_motor_ok = bsp_motor_init() == ESP_OK;
    if (!s_motor_ok) ESP_LOGW(TAG, "motor unavailable");
    return s_motor_ok;
}

void ed_hw_haptic(int percent, int ms)
{
    if (!ensure_motor()) return;
    if (percent < 1) percent = 1;
    if (percent > 100) percent = 100;
    if (ms < 5) ms = 5;
    if (ms > 500) ms = 500;
    if (bsp_motor_set_strength((uint8_t)percent) != ESP_OK) return;
    s_motor_on = true;
    s_haptic_until_ms = esp_timer_get_time() / 1000 + ms;
}

/* ---------------- audio (lazy) ---------------- */

static bool open_speaker(void)
{
    if (!s_spk) return false;
    if (s_spk_open) return true;
    esp_codec_dev_sample_info_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.bits_per_sample = 16;
    fs.channel = AUDIO_CH;
    fs.sample_rate = AUDIO_SR;
    if (esp_codec_dev_open(s_spk, &fs) != 0) return false;
    esp_codec_dev_set_out_vol(s_spk, s_st.volume);
    esp_codec_dev_set_out_mute(s_spk, s_st.volume == 0);
    s_spk_open = true;
    return true;
}

static void close_speaker(void)
{
    if (s_spk && s_spk_open) {
        esp_codec_dev_close(s_spk);
        s_spk_open = false;
    }
}

static void play_silence(int ms)
{
    if (!s_spk_open) return;
    static int16_t zeros[AUDIO_CHUNK * AUDIO_CH];
    memset(zeros, 0, sizeof(zeros));
    int frames = AUDIO_SR * ms / 1000;
    while (frames > 0) {
        int n = frames > AUDIO_CHUNK ? AUDIO_CHUNK : frames;
        esp_codec_dev_write(s_spk, zeros, n * AUDIO_CH * sizeof(int16_t));
        frames -= n;
    }
}

static void play_tone(int freq, int ms, int amp)
{
    if (!s_spk_open) return;
    static int16_t buf[AUDIO_CHUNK * AUDIO_CH];
    int total = AUDIO_SR * ms / 1000;
    if (total < 1) return;
    int att = AUDIO_SR / 200;
    if (att < 1) att = 1;
    int done = 0;
    while (done < total) {
        int n = total - done;
        if (n > AUDIO_CHUNK) n = AUDIO_CHUNK;
        for (int i = 0; i < n; i++) {
            int idx = done + i;
            float v = sinf(2.0f * PI_F * (float)freq * (float)idx / (float)AUDIO_SR);
            int env = 256;
            if (idx < att) env = idx * 256 / att;
            else if (total - idx < att) env = (total - idx) * 256 / att;
            int16_t s = (int16_t)(v * (float)amp * (float)env / 256.0f);
            buf[i * 2] = s;
            buf[i * 2 + 1] = s;
        }
        esp_codec_dev_write(s_spk, buf, n * AUDIO_CH * sizeof(int16_t));
        done += n;
    }
}

static void record_and_playback(void)
{
    if (!s_mic || !s_spk) {
        s_st.audio_busy = 0;
        return;
    }
    int16_t *rec = (int16_t *)heap_caps_malloc(
        AUDIO_SR * RECORD_SECONDS * AUDIO_CH * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rec) {
        s_st.audio_busy = 0;
        return;
    }
    s_st.audio_busy = 1;
    close_speaker();
    esp_codec_dev_sample_info_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.bits_per_sample = 16;
    fs.channel = AUDIO_CH;
    fs.sample_rate = AUDIO_SR;
    if (esp_codec_dev_open(s_mic, &fs) != 0) {
        s_st.audio_busy = 0;
        heap_caps_free(rec);
        open_speaker();
        return;
    }
    esp_codec_dev_set_in_gain(s_mic, 24.0f);
    int total_frames = AUDIO_SR * RECORD_SECONDS;
    int got = 0;
    while (got < total_frames) {
        int n = total_frames - got;
        if (n > AUDIO_CHUNK) n = AUDIO_CHUNK;
        int len = n * AUDIO_CH * (int)sizeof(int16_t);
        if (esp_codec_dev_read(s_mic, rec + got * AUDIO_CH, len) != 0) break;
        got += n;
    }
    esp_codec_dev_close(s_mic);
    s_st.audio_busy = 0;
    if (open_speaker() && got > 0) {
        s_st.audio_busy = 2;
        int sent = 0;
        while (sent < got) {
            int n = got - sent;
            if (n > AUDIO_CHUNK) n = AUDIO_CHUNK;
            int len = n * AUDIO_CH * (int)sizeof(int16_t);
            if (esp_codec_dev_write(s_spk, rec + sent * AUDIO_CH, len) != 0) break;
            sent += n;
        }
        s_st.audio_busy = 0;
    }
    heap_caps_free(rec);
}

static void audio_task(void *arg)
{
    (void)arg;
    int ev = 0;
    while (xQueueReceive(s_snd_q, &ev, portMAX_DELAY) == pdTRUE) {
        if (!s_audio_ok) continue;
        if (ev == ED_SND_RECORD_PLAY) {
            record_and_playback();
            continue;
        }
        if (!s_spk_open && !open_speaker()) continue;
        switch (ev) {
        case ED_SND_TAP:
            play_tone(1100, 12, 1100);
            break;
        case ED_SND_OK:
            play_tone(660, 70, 3600);
            play_silence(12);
            play_tone(990, 110, 4200);
            play_silence(20);
            break;
        case ED_SND_ERR:
            play_tone(240, 90, 3600);
            play_silence(18);
            play_tone(180, 140, 4200);
            play_silence(20);
            break;
        case ED_SND_TEST:
            play_tone(440, 170, 4800);
            play_silence(20);
            play_tone(660, 180, 4300);
            play_silence(20);
            break;
        case ED_SND_BOOT:
            play_tone(523, 90, 3800);
            play_silence(10);
            play_tone(659, 90, 4000);
            play_silence(10);
            play_tone(784, 150, 4200);
            play_silence(20);
            break;
        default:
            break;
        }
    }
    vTaskDelete(NULL);
}

static bool ensure_audio(void)
{
    if (s_audio_inited) return s_audio_ok;
    s_audio_inited = true;
    if (bsp_audio_init(NULL) != ESP_OK) {
        ESP_LOGW(TAG, "audio init failed");
        s_audio_ok = false;
        return false;
    }
    s_spk = bsp_audio_codec_speaker_init();
    s_mic = bsp_audio_codec_microphone_init();
    s_audio_ok = s_spk != NULL && open_speaker();
    s_mic_ok = s_mic != NULL;
    if (s_audio_ok) {
        s_snd_q = xQueueCreate(8, sizeof(int));
        if (s_snd_q) xTaskCreate(audio_task, "ed_audio", 6144, NULL, 4, NULL);
    }
    s_st.audio_ok = s_audio_ok;
    s_st.mic_ok = s_mic_ok;
    if (s_audio_ok) s_active_masks |= ED_HW_AUDIO;
    ESP_LOGI(TAG, "audio lazy init: speaker=%d mic=%d", s_audio_ok, s_mic_ok);
    return s_audio_ok;
}

int ed_hw_sound(int event)
{
    bool test = (event == ED_SND_TEST || event == ED_SND_RECORD_PLAY);
    if (!test && ed_prefs_get_int("sound", 0) == 0) return 0;
    if (!ensure_audio() || !s_snd_q) return -1;
    int ev = event;
    if (xQueueSend(s_snd_q, &ev, 0) != pdTRUE) return -1;
    return 0;
}

int ed_hw_set_volume(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    s_st.volume = pct;
    ed_prefs_set_int("volume", pct);
    if (s_spk && s_spk_open) {
        esp_codec_dev_set_out_vol(s_spk, pct);
        esp_codec_dev_set_out_mute(s_spk, pct == 0);
    }
    return 0;
}

/* ---------------- polling (only active masks) ---------------- */

static void poll_battery(void)
{
    if (!s_batt_inited) return;
    bsp_battery_status_t bs;
    memset(&bs, 0, sizeof(bs));
    if (bsp_battery_read(&bs) == ESP_OK) {
        s_st.battery_ok = true;
        int pct = bs.state_of_charge;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        s_st.battery_pct = pct;
        s_st.battery_mv = bs.voltage_mv;
        s_st.battery_ma = bs.current_ma;
        s_st.battery_temp_x10 = (int)(bs.temperature_c * 10.0f);
        s_st.remaining_mah = bs.remaining_capacity_mah;
        s_st.health_pct = bs.state_of_health;
        s_st.charging = bs.current_ma > 10;
    }
}

static void poll_sensors(void)
{
    if (s_imu_inited) {
        float x, y, z;
        if (bsp_imu_get_accel(&x, &y, &z) == ESP_OK) {
            s_st.accel[0] = x;
            s_st.accel[1] = y;
            s_st.accel[2] = z;
            s_st.imu_ok = true;
        } else {
            s_st.imu_ok = false;
        }
        if (bsp_imu_get_gyro(&x, &y, &z) == ESP_OK) {
            s_st.gyro[0] = x;
            s_st.gyro[1] = y;
            s_st.gyro[2] = z;
        }
    } else {
        s_st.imu_ok = false;
    }
    int heading_src = -1;
    for (int i = 0; i < 2; i++) {
        if (!s_mag_inited[i]) {
            s_st.mag_ok[i] = false;
            continue;
        }
        struct bmm150_mag_data md;
        memset(&md, 0, sizeof(md));
        if (bsp_magnetometer_read((bsp_magnetometer_t)i, &md) == ESP_OK) {
            s_st.mag[i][0] = (float)md.x;
            s_st.mag[i][1] = (float)md.y;
            s_st.mag[i][2] = (float)md.z;
            s_st.mag_ok[i] = true;
            if (heading_src < 0) heading_src = i;
        } else {
            s_st.mag_ok[i] = false;
        }
    }
    if (heading_src >= 0) {
        float hx = s_st.mag[heading_src][0];
        float hy = s_st.mag[heading_src][1];
        if (fabsf(hx) > 0.1f || fabsf(hy) > 0.1f) {
            float deg = atan2f(hy, hx) * 57.29578f;
            if (deg < 0) deg += 360.0f;
            s_st.heading_deg = (int)(deg + 0.5f);
            if (s_st.heading_deg >= 360) s_st.heading_deg -= 360;
        }
    }
}

int ed_hw_activate(int mask)
{
    int ok = 0;
    if (mask & ED_HW_BATTERY) {
        if (!s_batt_inited) s_batt_inited = bsp_battery_init() == ESP_OK;
        if (s_batt_inited) {
            s_active_masks |= ED_HW_BATTERY;
            poll_battery();
            ok |= ED_HW_BATTERY;
        }
    }
    if (mask & ED_HW_SENSORS) {
        if (!s_imu_inited) {
            if (bsp_imu_init() == ESP_OK) {
                if (bsp_imu_start(NULL) == ESP_OK) s_imu_inited = true;
                else bsp_imu_deinit();
            }
        }
        for (int i = 0; i < 2; i++) {
            if (!s_mag_inited[i]) s_mag_inited[i] = bsp_magnetometer_init((bsp_magnetometer_t)i) == ESP_OK;
        }
        if (s_imu_inited || s_mag_inited[0] || s_mag_inited[1]) {
            s_active_masks |= ED_HW_SENSORS;
            poll_sensors();
            ok |= ED_HW_SENSORS;
        }
    }
    if (mask & ED_HW_SUBBOARD) {
        if (!s_led_inited) {
            s_led_inited = true;
            s_led_supported = bsp_led_init() == ESP_OK;
            s_st.led_supported = s_led_supported;
        }
        s_st.subboard_ok = bsp_subboard_init() == ESP_OK;
        if (s_st.subboard_ok) {
            i2c_master_bus_handle_t bus = bsp_subboard_get_i2c_bus();
            if (bus) {
                s_st.sub_left = i2c_master_probe(bus, BSP_SUBBOARD_EEPROM_ADDR_LEFT, 50) == ESP_OK;
                s_st.sub_right = i2c_master_probe(bus, BSP_SUBBOARD_EEPROM_ADDR_RIGHT, 50) == ESP_OK;
            }
        }
        s_active_masks |= ED_HW_SUBBOARD;
        ok |= ED_HW_SUBBOARD;
    }
    if (mask & ED_HW_AUDIO) {
        if (ensure_audio()) ok |= ED_HW_AUDIO;
    }
    s_st.led_on = false;
    s_last_poll_ms = esp_timer_get_time() / 1000;
    ESP_LOGI(TAG, "hw activate mask=0x%x ok=0x%x active=0x%x", mask, ok, s_active_masks);
    return ok;
}

void ed_hw_deactivate(int mask)
{
    if (mask & ED_HW_BATTERY) {
        if (s_batt_inited) {
            bsp_battery_deinit();
            s_batt_inited = false;
        }
        s_st.battery_ok = false;
        s_active_masks &= ~ED_HW_BATTERY;
    }
    if (mask & ED_HW_SENSORS) {
        if (s_imu_inited) {
            bsp_imu_deinit();
            s_imu_inited = false;
        }
        s_st.imu_ok = false;
        for (int i = 0; i < 2; i++) {
            if (s_mag_inited[i]) {
                bsp_magnetometer_deinit((bsp_magnetometer_t)i);
                s_mag_inited[i] = false;
            }
            s_st.mag_ok[i] = false;
        }
        s_active_masks &= ~ED_HW_SENSORS;
    }
    if (mask & ED_HW_SUBBOARD) {
        s_active_masks &= ~ED_HW_SUBBOARD;
    }
    if (mask & ED_HW_AUDIO) {
        close_speaker();
        s_active_masks &= ~ED_HW_AUDIO;
    }
    if (s_active_masks == 0) s_st.audio_busy = 0;
    ESP_LOGI(TAG, "hw deactivate mask=0x%x active=0x%x", mask, s_active_masks);
}

void ed_hw_tick(void)
{
    int64_t now = esp_timer_get_time() / 1000;
    if (s_motor_on && now >= s_haptic_until_ms) {
        if (s_motor_ok) bsp_motor_set_strength(0);
        s_motor_on = false;
    }
    if (!s_active_masks) return;
    int interval = (s_active_masks & ED_HW_SENSORS) ? 500 : 1500;
    if (now - s_last_poll_ms >= interval) {
        s_last_poll_ms = now;
        if (s_active_masks & ED_HW_BATTERY) poll_battery();
        if (s_active_masks & ED_HW_SENSORS) poll_sensors();
    }
}

const ed_hw_status_t *ed_hw_status(void)
{
    return &s_st;
}

void ed_hw_power_off(void)
{
    ESP_LOGI(TAG, "power off requested");
    if (s_motor_ok) bsp_motor_set_strength(0);
    close_speaker();
    bsp_power_set_shutdown(true);
    vTaskDelay(pdMS_TO_TICKS(350));
    bsp_power_enter_deep_sleep();
}

/* ---------------- boot init: no peripheral powered ---------------- */

void ed_hw_init(void)
{
    memset(&s_st, 0, sizeof(s_st));
    s_active_masks = 0;
    s_st.volume = ed_prefs_get_int("volume", 55);
    if (s_st.volume < 0) s_st.volume = 0;
    if (s_st.volume > 100) s_st.volume = 100;
    snprintf(s_st.board_rev, sizeof(s_st.board_rev), "V1.2");
    s_st.board_v1_2 = true;
    bsp_board_variant_t variant = BSP_BOARD_VARIANT_V1_2;
    if (bsp_board_variant_get(&variant) == ESP_OK) {
        s_st.board_v1_2 = variant != BSP_BOARD_VARIANT_V1_0;
        snprintf(s_st.board_rev, sizeof(s_st.board_rev), s_st.board_v1_2 ? "V1.2" : "V1.0");
    }
    ESP_LOGI(TAG, "board %s ready (peripherals stay off until requested)", s_st.board_rev);
}
