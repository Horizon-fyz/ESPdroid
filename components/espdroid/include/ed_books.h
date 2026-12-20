#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int id;
    uint32_t color_top;
    uint32_t color_bottom;
    char title[48];
    char author[32];
    char category[32];
    char intro[160];
    int chapter_count;
} ed_book_t;

bool ed_books_init(const uint8_t *blob, size_t len);
int ed_books_count(void);
const ed_book_t *ed_books_get(int index);
/* Returns true on success; title/text point into the book blob and are NOT NUL terminated. */
bool ed_books_chapter(int book_index, int chapter, const char **title, int *title_len,
                      const char **text, int *text_len);

#ifdef __cplusplus
}
#endif
