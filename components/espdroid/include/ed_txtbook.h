#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ED_TXT_MAX_BOOKS 24

typedef struct {
    char filename[128];
    char title[96];
    char author[64];
    long size;
} ed_txt_book_t;

/* Scan ed_sys.books_dir for .txt files (metadata only). */
void ed_txt_scan(void);
int ed_txt_count(void);
const ed_txt_book_t *ed_txt_get(int idx);
const ed_txt_book_t *ed_txt_find(const char *filename);

/* Open a book: loads the file into PSRAM, parses intro and chapter headings.
 * Returns false with ed_txt_last_error() set on unsupported/failed input. */
bool ed_txt_open(const char *filename);
bool ed_txt_selected(void);
const char *ed_txt_last_error(void);

const char *ed_txt_filename(void);
const char *ed_txt_book_title(void);
const char *ed_txt_book_author(void);
const char *ed_txt_book_intro(void);
long ed_txt_book_size(void);

int ed_txt_chapter_count(void);
const char *ed_txt_chapter_title(int ch);
bool ed_txt_load_chapter(int ch);
const char *ed_txt_text(void);

#ifdef __cplusplus
}
#endif
