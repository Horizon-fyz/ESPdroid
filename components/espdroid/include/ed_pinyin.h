#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 离线拼音候选表：输入完整音节（无声调，ü 用 v），返回按常用度排序的汉字 */
bool ed_pinyin_load(const uint8_t *data, size_t len);
int ed_pinyin_count(const char *syllable);
uint32_t ed_pinyin_at(const char *syllable, int index);

#ifdef __cplusplus
}
#endif
