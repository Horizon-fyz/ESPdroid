#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ED_ICON_SIZE 96
#define ED_ICON_BYTES (ED_ICON_SIZE * ED_ICON_SIZE * 2 + ED_ICON_SIZE * ED_ICON_SIZE / 2)

typedef struct {
    char package[96];
    char version_name[48];
    int version_code;
    int min_sdk;
    int target_sdk;
    int compile_sdk;
    char label[128];
    uint32_t label_ref;
    char icon_path[192];
    uint32_t icon_ref;
    char main_activity[192];
    int activity_count;
    int perm_count;
    char perms[24][64];
} ed_manifest_t;

typedef struct {
    char package[96];
    char label[128];
    char version_name[48];
    int version_code;
    int min_sdk;
    int target_sdk;
    char main_activity[192];
    int activity_count;
    int perm_count;
    int dex_present;
    char abi[32];
    uint32_t apk_size;
    char executor[24];
    bool has_icon;
    uint8_t icon[ED_ICON_BYTES]; /* 96x96 RGB565 + 96x48 alpha4bpp when has_icon */
    char icon_source[192];
} ed_apk_info_t;

/* Parse an APK: binary AndroidManifest.xml, resources.arsc lookup for label/icon,
 * launcher icon extraction (PNG/JPEG) and compat executor resolution. */
bool ed_apk_inspect(const char *path, ed_apk_info_t *info, char *err, size_t errsz);

#ifdef __cplusplus
}
#endif
