#include "ed_apps.h"

#include "ed_apk.h"
#include "ed_sys.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SEED_PACKAGE "com.dragon.read"

static ed_app_t s_apps[ED_MAX_APPS];
static int s_app_count;
static bool s_inited;
static int s_generation;

int ed_apps_generation(void)
{
    return s_generation;
}

static void safe_pkg(const char *pkg, char *out, int outsz)
{
    int o = 0;
    for (const char *p = pkg ? pkg : ""; *p && o < outsz - 1; p++) {
        char c = *p;
        if (isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-') out[o++] = c;
        else out[o++] = '_';
    }
    out[o] = 0;
    if (o == 0) snprintf(out, outsz, "unknown");
}

static void app_file_path(char *out, int outsz, const char *pkg, const char *ext)
{
    char sp[96], name[128];
    safe_pkg(pkg, sp, sizeof(sp));
    snprintf(name, sizeof(name), "%s.%s", sp, ext);
    ed_path_join(out, outsz, ed_sys.apps_dir, name);
}

static int sort_cmp(const void *a, const void *b)
{
    const ed_app_t *x = (const ed_app_t *)a, *y = (const ed_app_t *)b;
    if (x->sort != y->sort) return x->sort - y->sort;
    return strcmp(x->package, y->package);
}

static void fill_seed(ed_app_t *a)
{
    memset(a, 0, sizeof(*a));
    snprintf(a->package, sizeof(a->package), "%s", SEED_PACKAGE);
    snprintf(a->label, sizeof(a->label), "%s", "番茄免费小说");
    snprintf(a->version, sizeof(a->version), "%s", "兼容版 1.0");
    snprintf(a->executor, sizeof(a->executor), "%s", "fanqie");
    snprintf(a->source, sizeof(a->source), "%s", "seed");
    a->compat = 1;
    a->min_sdk = 21;
    a->target_sdk = 33;
    a->sort = 0;
}

static bool app_find_ptr(const char *package)
{
    return package && package[0];
}

static ed_app_t *find_mut(const char *package)
{
    if (!app_find_ptr(package)) return NULL;
    for (int i = 0; i < s_app_count; i++) {
        if (strcmp(s_apps[i].package, package) == 0) return &s_apps[i];
    }
    return NULL;
}

static void save_app(const ed_app_t *a)
{
    char path[192];
    app_file_path(path, sizeof(path), a->package, "cfg");
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "package=%s\n", a->package);
    fprintf(f, "label=%s\n", a->label);
    fprintf(f, "version=%s\n", a->version);
    fprintf(f, "executor=%s\n", a->executor);
    fprintf(f, "source=%s\n", a->source);
    fprintf(f, "compat=%d\n", a->compat);
    fprintf(f, "version_code=%d\n", a->version_code);
    fprintf(f, "min_sdk=%d\n", a->min_sdk);
    fprintf(f, "target_sdk=%d\n", a->target_sdk);
    fprintf(f, "perm_count=%d\n", a->perm_count);
    fprintf(f, "activity_count=%d\n", a->activity_count);
    fprintf(f, "dex_present=%d\n", a->dex_present);
    fprintf(f, "abi=%s\n", a->abi);
    fprintf(f, "main_activity=%s\n", a->main_activity);
    fprintf(f, "apk_size=%d\n", a->apk_size);
    fprintf(f, "has_icon=%d\n", a->has_icon);
    fprintf(f, "apk_file=%s\n", a->apk_file);
    fprintf(f, "sort=%d\n", a->sort);
    fclose(f);
}

static bool load_app_file(const char *path, ed_app_t *a)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    memset(a, 0, sizeof(*a));
    a->min_sdk = 21;
    a->target_sdk = 33;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "package")) snprintf(a->package, sizeof(a->package), "%s", v);
        else if (!strcmp(k, "label")) snprintf(a->label, sizeof(a->label), "%s", v);
        else if (!strcmp(k, "version")) snprintf(a->version, sizeof(a->version), "%s", v);
        else if (!strcmp(k, "executor")) snprintf(a->executor, sizeof(a->executor), "%s", v);
        else if (!strcmp(k, "source")) snprintf(a->source, sizeof(a->source), "%s", v);
        else if (!strcmp(k, "compat")) a->compat = atoi(v);
        else if (!strcmp(k, "version_code")) a->version_code = atoi(v);
        else if (!strcmp(k, "min_sdk")) a->min_sdk = atoi(v);
        else if (!strcmp(k, "target_sdk")) a->target_sdk = atoi(v);
        else if (!strcmp(k, "perm_count")) a->perm_count = atoi(v);
        else if (!strcmp(k, "activity_count")) a->activity_count = atoi(v);
        else if (!strcmp(k, "dex_present")) a->dex_present = atoi(v);
        else if (!strcmp(k, "abi")) snprintf(a->abi, sizeof(a->abi), "%s", v);
        else if (!strcmp(k, "main_activity")) snprintf(a->main_activity, sizeof(a->main_activity), "%s", v);
        else if (!strcmp(k, "apk_size")) a->apk_size = atoi(v);
        else if (!strcmp(k, "has_icon")) a->has_icon = atoi(v);
        else if (!strcmp(k, "apk_file")) snprintf(a->apk_file, sizeof(a->apk_file), "%s", v);
        else if (!strcmp(k, "sort")) a->sort = atoi(v);
    }
    fclose(f);
    return a->package[0] != 0;
}

void ed_apps_refresh(void)
{
    s_app_count = 0;
    s_inited = false;
    const char *dirpath = ed_sys.apps_dir;
    if (dirpath[0]) {
        DIR *d = opendir(dirpath);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL && s_app_count < ED_MAX_APPS) {
                size_t len = strlen(de->d_name);
                if (len < 4 || strcmp(de->d_name + len - 4, ".cfg") != 0) continue;
                char path[256];
                ed_path_join(path, sizeof(path), dirpath, de->d_name);
                if (load_app_file(path, &s_apps[s_app_count])) {
                    s_app_count++;
                }
            }
            closedir(d);
        }
    }
    qsort(s_apps, s_app_count, sizeof(s_apps[0]), sort_cmp);
    ed_app_t *seed = find_mut(SEED_PACKAGE);
    if (!seed) {
        if (s_app_count < ED_MAX_APPS) {
            fill_seed(&s_apps[s_app_count]);
            save_app(&s_apps[s_app_count]);
            s_app_count++;
        } else {
            fill_seed(&s_apps[ED_MAX_APPS - 1]);
        }
        qsort(s_apps, s_app_count, sizeof(s_apps[0]), sort_cmp);
    }
    s_inited = true;
    s_generation++;
}

void ed_apps_init(void)
{
    if (s_inited) return;
    ed_apps_refresh();
}

int ed_apps_count(void)
{
    ed_apps_init();
    return s_app_count;
}

const ed_app_t *ed_apps_get(int index)
{
    ed_apps_init();
    if (index < 0 || index >= s_app_count) return NULL;
    return &s_apps[index];
}

const ed_app_t *ed_apps_find(const char *package)
{
    ed_apps_init();
    return find_mut(package);
}

bool ed_apps_load_icon(const char *package, uint8_t *out_icon)
{
    char path[192];
    app_file_path(path, sizeof(path), package, "icon");
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(out_icon, 1, ED_ICON_BYTES, f);
    fclose(f);
    return n == ED_ICON_BYTES;
}

static int next_sort(void)
{
    int mx = 0;
    for (int i = 0; i < s_app_count; i++) {
        if (s_apps[i].sort >= mx) mx = s_apps[i].sort + 1;
    }
    return mx;
}

int ed_apps_install_apk(const char *apk_path, char *msg, int msgsz)
{
    ed_apps_init();
    if (!apk_path) return -1;
    ed_apk_info_t *info = (ed_apk_info_t *)calloc(1, sizeof(ed_apk_info_t));
    if (!info) {
        snprintf(msg, msgsz, "内存不足，无法解析 APK");
        return -1;
    }
    char err[128] = {0};
    bool ok = ed_apk_inspect(apk_path, info, err, sizeof(err));
    if (!ok) {
        snprintf(msg, msgsz, "安装失败：%s", err[0] ? err : "APK 解析失败");
        free(info);
        return -1;
    }
    ed_app_t *a = find_mut(info->package);
    if (!a) {
        if (s_app_count >= ED_MAX_APPS) {
            snprintf(msg, msgsz, "应用数量已达上限");
            free(info);
            return -1;
        }
        a = &s_apps[s_app_count++];
        memset(a, 0, sizeof(*a));
        a->sort = next_sort();
    }
    snprintf(a->package, sizeof(a->package), "%s", info->package);
    snprintf(a->label, sizeof(a->label), "%s", info->label[0] ? info->label : info->package);
    snprintf(a->version, sizeof(a->version), "%s", info->version_name[0] ? info->version_name : "未知版本");
    snprintf(a->executor, sizeof(a->executor), "%s", info->executor);
    snprintf(a->source, sizeof(a->source), "%s", "apk");
    a->compat = info->executor[0] ? 1 : 0;
    a->version_code = info->version_code;
    a->min_sdk = info->min_sdk;
    a->target_sdk = info->target_sdk;
    a->perm_count = info->perm_count;
    a->activity_count = info->activity_count;
    a->dex_present = info->dex_present;
    snprintf(a->abi, sizeof(a->abi), "%s", info->abi);
    snprintf(a->main_activity, sizeof(a->main_activity), "%s", info->main_activity);
    a->apk_size = (int)info->apk_size;
    const char *base = strrchr(apk_path, '/');
    if (!base) base = strrchr(apk_path, '\\');
    base = base ? base + 1 : apk_path;
    snprintf(a->apk_file, sizeof(a->apk_file), "%s", base);
    if (info->has_icon) {
        char icon_path[192];
        app_file_path(icon_path, sizeof(icon_path), a->package, "icon");
        FILE *f = fopen(icon_path, "wb");
        if (f) {
            fwrite(info->icon, 1, ED_ICON_BYTES, f);
            fclose(f);
            a->has_icon = 1;
        }
    }
    save_app(a);
    qsort(s_apps, s_app_count, sizeof(s_apps[0]), sort_cmp);
    if (a->compat) {
        snprintf(msg, msgsz, "已安装 %s %s · 兼容执行器：%s", a->label, a->version, ed_apps_executor_name(a->executor));
    } else {
        snprintf(msg, msgsz, "已解析并安装 %s %s · 暂未适配执行器", a->label, a->version);
    }
    printf("[ed_apps] installed %s (%s) executor=%s icon=%d\n", a->package, a->version, a->executor, a->has_icon);
    free(info);
    return 0;
}

void ed_apps_uninstall(const char *package)
{
    ed_apps_init();
    if (!package) return;
    if (strcmp(package, SEED_PACKAGE) == 0) {
        ed_app_t *a = find_mut(package);
        if (a) {
            fill_seed(a);
            save_app(a);
        }
        return;
    }
    for (int i = 0; i < s_app_count; i++) {
        if (strcmp(s_apps[i].package, package) == 0) {
            char p[192];
            app_file_path(p, sizeof(p), package, "cfg");
            remove(p);
            app_file_path(p, sizeof(p), package, "icon");
            remove(p);
            for (int j = i; j < s_app_count - 1; j++) s_apps[j] = s_apps[j + 1];
            s_app_count--;
            break;
        }
    }
}

const char *ed_apps_executor_name(const char *executor)
{
    if (!executor) return "未适配";
    if (strcmp(executor, "fanqie") == 0) return "番茄阅读引擎";
    if (strcmp(executor, "builtin") == 0) return "系统内置";
    return "未适配";
}
