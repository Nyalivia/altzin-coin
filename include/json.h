/* json.h - tiny, strict JSON parser for the API responses. */
#ifndef ALTZIN_JSON_H
#define ALTZIN_JSON_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    JSON_NULL,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} json_type;

typedef struct json_value json_value;

/* Parses exactly one JSON value.  Returns NULL on error and writes a short
 * description to errbuf. */
json_value *json_parse(const char *text, size_t len, char *errbuf, size_t errsz);
void json_free(json_value *v);

json_type json_type_of(const json_value *v);

/* Object / array accessors return NULL / 0 when the type does not match. */
const json_value *json_object_get(const json_value *obj, const char *key);
size_t json_array_len(const json_value *arr);
const json_value *json_array_get(const json_value *arr, size_t idx);

/* Typed shortcuts. */
const char *json_string_value(const json_value *v);
int json_bool_value(const json_value *v, int fallback);
int json_int64_value(const json_value *v, int64_t *out);

/* Convenience lookups on an object value. */
const char *json_object_string(const json_value *obj, const char *key);
int json_object_int64(const json_value *obj, const char *key, int64_t *out);
int json_object_is_true(const json_value *obj, const char *key);

#endif /* ALTZIN_JSON_H */
