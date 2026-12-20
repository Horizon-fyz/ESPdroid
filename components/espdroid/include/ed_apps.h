#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char package[96];
    char label[64];
    char version[48];
    char executor[24];
    char source[16];
    int compat;
    int version_code;
    int min_sdk;
    int target_sdk;
    int perm_count;
    int activity_count;
    int dex_present;
    char abi[32];
    char main_activity[160];
    int apk_size;
    int has_icon;
    char apk_file[96];
    int sort;
} ed_app_t;

#define ED_MAX_APPS 24

void ed_apps_init(void);
void ed_apps_refresh(void);
int ed_apps_generation(void);
int ed_apps_count(void);
const ed_app_t *ed_apps_get(int index);
const ed_app_t *ed_apps_find(const char *package);
bool ed_apps_load_icon(const char *package, uint8_t *out_icon);
int ed_apps_install_apk(const char *apk_path, char *msg, int msgsz);
void ed_apps_uninstall(const char *package);
const char *ed_apps_executor_name(const char *executor);

#ifdef __cplusplus
}
#endif
