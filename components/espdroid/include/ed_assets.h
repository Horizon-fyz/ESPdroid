#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const uint8_t *font16;
    size_t font16_len;
    const uint8_t *font20;
    size_t font20_len;
    const uint8_t *font24;
    size_t font24_len;
    const uint8_t *icons;
    size_t icons_len;
    const uint8_t *appicons;
    size_t appicons_len;
    const uint8_t *pinyin;
    size_t pinyin_len;
} ed_assets_t;

bool ed_assets_init(const ed_assets_t *a);

#ifdef __cplusplus
}
#endif
