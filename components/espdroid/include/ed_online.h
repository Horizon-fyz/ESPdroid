#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char id[24];
    char title[64];
    char author[48];
    char category[32];
    char intro[200];
    char score[12];
    int chapter_total;
} ed_online_meta_t;

typedef struct {
    char id[24];
    char title[64];
    char author[48];
    char category[32];
    char intro[200];
    char score[12];
    int chapter_total;
    int last_chapter;
    int last_page;
} ed_online_book_t;

typedef struct {
    char item_id[24];
    char title[120];
    bool locked;
    bool loaded;
} ed_online_chapter_t;

void ed_online_init(void);
bool ed_online_online(void);
const char *ed_online_last_error(void);
void ed_online_colors(const char *id, uint32_t *top, uint32_t *bottom);

/* -------- search / 书城 -------- */
bool ed_online_search(const char *keyword);
const char *ed_online_keyword(void);
int ed_online_result_count(void);
const ed_online_meta_t *ed_online_result(int i);

/* -------- shelf / 收藏书架 -------- */
int ed_online_shelf_count(void);
const ed_online_book_t *ed_online_shelf_get(int i);
int ed_online_shelf_find(const char *id);
int ed_online_shelf_add(const ed_online_meta_t *m);
void ed_online_shelf_set_progress(const char *id, int chapter, int page);
void ed_online_shelf_clear_progress(void);

/* -------- selected book catalog -------- */
bool ed_online_select(const char *id);
const ed_online_book_t *ed_online_cur(void);
int ed_online_cat_count(void);
const ed_online_chapter_t *ed_online_cat_get(int idx);
bool ed_online_cat_has_more(void);
int ed_online_cat_next_page(void);
bool ed_online_fetch_catalog_page(int page);

/* -------- chapter text -------- */
bool ed_online_load_chapter_cached(const char *id, int chapter);
bool ed_online_load_chapter(const char *id, int chapter);
const char *ed_online_text(void);
const char *ed_online_text_title(void);

/* -------- optional fanqie cookie -------- */
const char *ed_online_cookie(void);
bool ed_online_set_cookie(const char *cookie);

#ifdef __cplusplus
}
#endif
