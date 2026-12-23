#include "ed_assets.h"

#include "ed_gfx.h"
#include "ed_pinyin.h"
#include "ed_sys.h"

bool ed_assets_init(const ed_assets_t *a)
{
    if (!a) return false;
    bool ok = ed_fonts_init(a->font16, a->font16_len, a->font20, a->font20_len, a->font24, a->font24_len);
    if (a->icons) ed_icons_load(a->icons, a->icons_len);
    if (a->appicons) ed_appicons_load(a->appicons, a->appicons_len);
    bool py = a->pinyin ? ed_pinyin_load(a->pinyin, a->pinyin_len) : false;
    ed_log("assets: fonts=%d icons=%d pinyin=%d", ok ? 1 : 0, ed_font_get(20) ? 1 : 0, py ? 1 : 0);
    return ok;
}
