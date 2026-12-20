#include "ed_sys.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define ed_mkdir(p) _mkdir(p)
#else
#define ed_mkdir(p) mkdir((p), 0755)
#endif

#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif

ed_sys_t ed_sys;

void ed_log(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
#ifdef ESP_PLATFORM
    printf("[espdroid] %s\n", buf);
#else
    printf("[espdroid] %s\n", buf);
#endif
}

void ed_path_join(char *out, int outsz, const char *dir, const char *name)
{
    if (!dir || !dir[0]) {
        snprintf(out, outsz, "%s", name ? name : "");
    } else if (name && name[0]) {
        size_t n = strlen(dir);
        if (dir[n - 1] == '/') snprintf(out, outsz, "%s%s", dir, name);
        else snprintf(out, outsz, "%s/%s", dir, name);
    } else {
        snprintf(out, outsz, "%s", dir);
    }
}

bool ed_file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

void ed_ensure_dirs(void)
{
    if (ed_sys.data_dir[0]) ed_mkdir(ed_sys.data_dir);
    if (ed_sys.apps_dir[0]) ed_mkdir(ed_sys.apps_dir);
    if (ed_sys.upload_dir[0]) ed_mkdir(ed_sys.upload_dir);
    if (ed_sys.books_dir[0]) ed_mkdir(ed_sys.books_dir);
}

#define PREFS_MAX 64
#define PREFS_KEY 40
#define PREFS_VAL 160

typedef struct {
    char key[PREFS_KEY];
    char val[PREFS_VAL];
} pref_entry_t;

static pref_entry_t s_prefs[PREFS_MAX];
static int s_pref_count;
static char s_pref_path[160];

static pref_entry_t *pref_find(const char *key)
{
    for (int i = 0; i < s_pref_count; i++) {
        if (strcmp(s_prefs[i].key, key) == 0) return &s_prefs[i];
    }
    return NULL;
}

int ed_prefs_init(const char *file_path)
{
    snprintf(s_pref_path, sizeof(s_pref_path), "%s", file_path);
    s_pref_count = 0;
    FILE *f = fopen(file_path, "rb");
    if (!f) return 0;
    char line[PREFS_KEY + PREFS_VAL + 8];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        if (s_pref_count >= PREFS_MAX) break;
        snprintf(s_prefs[s_pref_count].key, PREFS_KEY, "%s", line);
        snprintf(s_prefs[s_pref_count].val, PREFS_VAL, "%s", eq + 1);
        s_pref_count++;
    }
    fclose(f);
    return s_pref_count;
}

void ed_prefs_save(void)
{
    if (!s_pref_path[0]) return;
    FILE *f = fopen(s_pref_path, "wb");
    if (!f) return;
    for (int i = 0; i < s_pref_count; i++) {
        fprintf(f, "%s=%s\n", s_prefs[i].key, s_prefs[i].val);
    }
    fclose(f);
}

const char *ed_prefs_get(const char *key, const char *def)
{
    pref_entry_t *e = pref_find(key);
    return e ? e->val : def;
}

int ed_prefs_get_int(const char *key, int def)
{
    const char *v = ed_prefs_get(key, NULL);
    return v ? atoi(v) : def;
}

void ed_prefs_set(const char *key, const char *value)
{
    if (!key || !value) return;
    pref_entry_t *e = pref_find(key);
    if (e) {
        snprintf(e->val, PREFS_VAL, "%s", value);
    } else {
        if (s_pref_count >= PREFS_MAX) return;
        e = &s_prefs[s_pref_count++];
        snprintf(e->key, PREFS_KEY, "%s", key);
        snprintf(e->val, PREFS_VAL, "%s", value);
    }
    ed_prefs_save();
}

void ed_prefs_set_int(const char *key, int value)
{
    char buf[24];
    snprintf(buf, sizeof(buf), "%d", value);
    ed_prefs_set(key, buf);
}
