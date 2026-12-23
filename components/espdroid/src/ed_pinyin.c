#include "ed_pinyin.h"

#include <string.h>

static const uint8_t *s_data;
static size_t s_len;
static int s_count;
static int s_chars_off;

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool ed_pinyin_load(const uint8_t *data, size_t len)
{
    s_data = NULL;
    s_len = 0;
    s_count = 0;
    if (!data || len < 8 || memcmp(data, "EDPY", 4) != 0) return false;
    int n = (int)rd16(data + 4);
    int chars_off = 8 + n * 16;
    if (n <= 0 || n > 512 || (size_t)chars_off > len) return false;
    s_data = data;
    s_len = len;
    s_count = n;
    s_chars_off = chars_off;
    return true;
}

static const uint8_t *find_syllable(const char *syl)
{
    if (!s_data || !syl || !syl[0] || strlen(syl) > 7) return NULL;
    int lo = 0, hi = s_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        const uint8_t *e = s_data + 8 + mid * 16;
        int cmp = strcmp((const char *)e, syl);
        if (cmp == 0) return e;
        if (cmp < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

int ed_pinyin_count(const char *syllable)
{
    const uint8_t *e = find_syllable(syllable);
    if (!e) return 0;
    return (int)rd16(e + 12);
}

uint32_t ed_pinyin_at(const char *syllable, int index)
{
    const uint8_t *e = find_syllable(syllable);
    if (!e) return 0;
    int cnt = (int)rd16(e + 12);
    if (index < 0 || index >= cnt) return 0;
    uint32_t off = rd32(e + 8);
    size_t pos = (size_t)s_chars_off + (size_t)(off + (uint32_t)index) * 2U;
    if (pos + 2U > s_len) return 0;
    return (uint32_t)rd16(s_data + pos);
}
