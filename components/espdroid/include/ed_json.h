#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct json_val json_t;

/* Parses the first complete JSON value in text[0..len). Trailing data is ignored. */
json_t *json_parse(const char *text, int len);
void json_free(json_t *v);

const json_t *json_get(const json_t *v, const char *key);
const json_t *json_at(const json_t *v, int index);
int json_count(const json_t *v);
const char *json_str(const json_t *v);
int json_int(const json_t *v, int def);
bool json_bool(const json_t *v, bool def);

#ifdef __cplusplus
}
#endif
