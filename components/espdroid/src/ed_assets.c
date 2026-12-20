#include "ed_assets.h"

#include "ed_books.h"
#include "ed_gfx.h"
#include "ed_sys.h"

bool ed_assets_init(const ed_assets_t *a)
{
    if (!a) return false;
    bool ok = ed_fonts_init(a->font16, a->font16_len, a->font20, a->font20_len, a->font24, a->font24_len);
    if (a->icons) ed_icons_load(a->icons, a->icons_len);
    if (a->appicons) ed_appicons_load(a->appicons, a->appicons_len);
    if (a->books) ed_books_init(a->books, a->books_len);
    ed_log("assets: fonts=%d books=%d icons=%d", ok ? 1 : 0, ed_books_count(), ed_font_get(20) ? 1 : 0);
    return ok;
}
