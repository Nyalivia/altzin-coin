/* json.c - small strict JSON parser for the API responses. */
#include "json.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JSON_MAX_DEPTH 32

struct json_value {
    json_type type;
    union {
        int boolean;
        struct {
            int is_integer;
            int64_t i64;
            double d;
        } number;
        char *string;
        struct {
            json_value **items;
            size_t len;
        } array;
        struct {
            char **keys;
            json_value **vals;
            size_t len;
        } object;
    } u;
};

typedef struct parser {
    const char *p;
    const char *end;
    int depth;
    char *err;
    size_t errsz;
} parser;

static void set_err(parser *ps, const char *msg) {
    if (ps->err && ps->errsz && ps->err[0] == '\0')
        snprintf(ps->err, ps->errsz, "%s", msg);
}

static void skip_ws(parser *ps) {
    while (ps->p < ps->end &&
           (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r'))
        ps->p++;
}

static json_value *new_value(json_type t) {
    json_value *v = xcalloc(1, sizeof *v);
    v->type = t;
    return v;
}

void json_free(json_value *v) {
    if (!v) return;
    switch (v->type) {
    case JSON_STRING:
        free(v->u.string);
        break;
    case JSON_ARRAY:
        for (size_t i = 0; i < v->u.array.len; i++) json_free(v->u.array.items[i]);
        free(v->u.array.items);
        break;
    case JSON_OBJECT:
        for (size_t i = 0; i < v->u.object.len; i++) {
            free(v->u.object.keys[i]);
            json_free(v->u.object.vals[i]);
        }
        free(v->u.object.keys);
        free(v->u.object.vals);
        break;
    default:
        break;
    }
    free(v);
}

static int hex4(const char *p, unsigned *out) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= (unsigned)(c - 'A' + 10);
        else
            return 0;
    }
    *out = v;
    return 1;
}

static size_t utf8_encode(unsigned cp, char out[4]) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static char *parse_string_raw(parser *ps) {
    if (ps->p >= ps->end || *ps->p != '"') {
        set_err(ps, "期望字符串");
        return NULL;
    }
    ps->p++;
    size_t cap = 32, len = 0;
    char *buf = xmalloc(cap);
    while (ps->p < ps->end) {
        unsigned char c = (unsigned char)*ps->p;
        if (c == '"') {
            ps->p++;
            buf[len] = '\0';
            return buf;
        }
        if (c < 0x20) {
            set_err(ps, "字符串中包含未转义的控制字符");
            free(buf);
            return NULL;
        }
        char tmp[4];
        size_t n = 0;
        if (c == '\\') {
            ps->p++;
            if (ps->p >= ps->end) break;
            char e = *ps->p++;
            switch (e) {
            case '"': tmp[0] = '"'; n = 1; break;
            case '\\': tmp[0] = '\\'; n = 1; break;
            case '/': tmp[0] = '/'; n = 1; break;
            case 'b': tmp[0] = '\b'; n = 1; break;
            case 'f': tmp[0] = '\f'; n = 1; break;
            case 'n': tmp[0] = '\n'; n = 1; break;
            case 'r': tmp[0] = '\r'; n = 1; break;
            case 't': tmp[0] = '\t'; n = 1; break;
            case 'u': {
                unsigned cp;
                if (ps->end - ps->p < 4 || !hex4(ps->p, &cp)) {
                    set_err(ps, "无效的 \\u 转义");
                    free(buf);
                    return NULL;
                }
                ps->p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    unsigned lo = 0;
                    if (ps->end - ps->p >= 6 && ps->p[0] == '\\' && ps->p[1] == 'u' &&
                        hex4(ps->p + 2, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        ps->p += 6;
                    } else {
                        cp = 0xFFFD;
                    }
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    cp = 0xFFFD;
                }
                n = utf8_encode(cp, tmp);
                break;
            }
            default:
                set_err(ps, "无效的转义字符");
                free(buf);
                return NULL;
            }
        } else {
            tmp[0] = (char)c;
            n = 1;
            ps->p++;
        }
        if (len + n + 1 > cap) {
            while (len + n + 1 > cap) cap *= 2;
            buf = xrealloc(buf, cap);
        }
        memcpy(buf + len, tmp, n);
        len += n;
    }
    set_err(ps, "字符串未终止");
    free(buf);
    return NULL;
}

static json_value *parse_number(parser *ps) {
    const char *start = ps->p;
    if (ps->p < ps->end && *ps->p == '-') ps->p++;
    if (ps->p >= ps->end) {
        set_err(ps, "无效的数字");
        return NULL;
    }
    if (*ps->p == '0') {
        ps->p++;
    } else if (*ps->p >= '1' && *ps->p <= '9') {
        while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') ps->p++;
    } else {
        set_err(ps, "无效的数字");
        return NULL;
    }
    if (ps->p < ps->end && *ps->p == '.') {
        ps->p++;
        if (ps->p >= ps->end || *ps->p < '0' || *ps->p > '9') {
            set_err(ps, "无效的数字");
            return NULL;
        }
        while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') ps->p++;
    }
    if (ps->p < ps->end && (*ps->p == 'e' || *ps->p == 'E')) {
        ps->p++;
        if (ps->p < ps->end && (*ps->p == '+' || *ps->p == '-')) ps->p++;
        if (ps->p >= ps->end || *ps->p < '0' || *ps->p > '9') {
            set_err(ps, "无效的数字");
            return NULL;
        }
        while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') ps->p++;
    }
    size_t n = (size_t)(ps->p - start);
    if (n >= 64) {
        set_err(ps, "数字过长");
        return NULL;
    }
    char buf[64];
    memcpy(buf, start, n);
    buf[n] = '\0';

    json_value *v = new_value(JSON_NUMBER);
    errno = 0;
    char *endp = NULL;
    long long iv = strtoll(buf, &endp, 10);
    if (errno == 0 && endp && *endp == '\0') {
        v->u.number.is_integer = 1;
        v->u.number.i64 = (int64_t)iv;
        v->u.number.d = (double)iv;
    } else {
        v->u.number.is_integer = 0;
        v->u.number.d = strtod(buf, NULL);
    }
    return v;
}

static json_value *parse_value(parser *ps);

static json_value *parse_array(parser *ps) {
    if (++ps->depth > JSON_MAX_DEPTH) {
        set_err(ps, "嵌套过深");
        return NULL;
    }
    ps->p++; /* '[' */
    json_value *v = new_value(JSON_ARRAY);
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == ']') {
        ps->p++;
        ps->depth--;
        return v;
    }
    size_t cap = 0;
    for (;;) {
        json_value *item = parse_value(ps);
        if (!item) {
            json_free(v);
            ps->depth--;
            return NULL;
        }
        if (v->u.array.len == cap) {
            cap = cap ? cap * 2 : 8;
            v->u.array.items = xrealloc(v->u.array.items, cap * sizeof *v->u.array.items);
        }
        v->u.array.items[v->u.array.len++] = item;
        skip_ws(ps);
        if (ps->p >= ps->end) {
            set_err(ps, "数组未结束");
            json_free(v);
            ps->depth--;
            return NULL;
        }
        if (*ps->p == ',') {
            ps->p++;
            continue;
        }
        if (*ps->p == ']') {
            ps->p++;
            break;
        }
        set_err(ps, "数组中出现意外字符");
        json_free(v);
        ps->depth--;
        return NULL;
    }
    ps->depth--;
    return v;
}

static json_value *parse_object(parser *ps) {
    if (++ps->depth > JSON_MAX_DEPTH) {
        set_err(ps, "嵌套过深");
        return NULL;
    }
    ps->p++; /* '{' */
    json_value *v = new_value(JSON_OBJECT);
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == '}') {
        ps->p++;
        ps->depth--;
        return v;
    }
    size_t cap = 0;
    for (;;) {
        skip_ws(ps);
        char *key = parse_string_raw(ps);
        if (!key) {
            json_free(v);
            ps->depth--;
            return NULL;
        }
        skip_ws(ps);
        if (ps->p >= ps->end || *ps->p != ':') {
            set_err(ps, "对象中缺少 ':'");
            free(key);
            json_free(v);
            ps->depth--;
            return NULL;
        }
        ps->p++;
        json_value *val = parse_value(ps);
        if (!val) {
            free(key);
            json_free(v);
            ps->depth--;
            return NULL;
        }
        if (v->u.object.len == cap) {
            cap = cap ? cap * 2 : 8;
            v->u.object.keys = xrealloc(v->u.object.keys, cap * sizeof *v->u.object.keys);
            v->u.object.vals = xrealloc(v->u.object.vals, cap * sizeof *v->u.object.vals);
        }
        v->u.object.keys[v->u.object.len] = key;
        v->u.object.vals[v->u.object.len] = val;
        v->u.object.len++;
        skip_ws(ps);
        if (ps->p >= ps->end) {
            set_err(ps, "对象未结束");
            json_free(v);
            ps->depth--;
            return NULL;
        }
        if (*ps->p == ',') {
            ps->p++;
            continue;
        }
        if (*ps->p == '}') {
            ps->p++;
            break;
        }
        set_err(ps, "对象中出现意外字符");
        json_free(v);
        ps->depth--;
        return NULL;
    }
    ps->depth--;
    return v;
}

static json_value *parse_value(parser *ps) {
    skip_ws(ps);
    if (ps->p >= ps->end) {
        set_err(ps, "意外结束");
        return NULL;
    }
    char c = *ps->p;
    if (c == '{') return parse_object(ps);
    if (c == '[') return parse_array(ps);
    if (c == '"') {
        char *s = parse_string_raw(ps);
        if (!s) return NULL;
        json_value *v = new_value(JSON_STRING);
        v->u.string = s;
        return v;
    }
    if (c == 't' && ps->end - ps->p >= 4 && memcmp(ps->p, "true", 4) == 0) {
        ps->p += 4;
        json_value *v = new_value(JSON_BOOL);
        v->u.boolean = 1;
        return v;
    }
    if (c == 'f' && ps->end - ps->p >= 5 && memcmp(ps->p, "false", 5) == 0) {
        ps->p += 5;
        json_value *v = new_value(JSON_BOOL);
        v->u.boolean = 0;
        return v;
    }
    if (c == 'n' && ps->end - ps->p >= 4 && memcmp(ps->p, "null", 4) == 0) {
        ps->p += 4;
        return new_value(JSON_NULL);
    }
    if (c == '-' || (c >= '0' && c <= '9')) return parse_number(ps);
    set_err(ps, "意外的字符");
    return NULL;
}

json_value *json_parse(const char *text, size_t len, char *errbuf, size_t errsz) {
    parser ps;
    ps.p = text;
    ps.end = text + len;
    ps.depth = 0;
    ps.err = errbuf;
    ps.errsz = errsz;
    if (errbuf && errsz) errbuf[0] = '\0';
    json_value *v = parse_value(&ps);
    if (!v) {
        if (errbuf && errsz && errbuf[0] == '\0') snprintf(errbuf, errsz, "JSON 解析失败");
        return NULL;
    }
    skip_ws(&ps);
    if (ps.p != ps.end) {
        json_free(v);
        if (errbuf && errsz) snprintf(errbuf, errsz, "JSON 之后存在多余内容");
        return NULL;
    }
    return v;
}

json_type json_type_of(const json_value *v) {
    return v ? v->type : JSON_NULL;
}

const json_value *json_object_get(const json_value *obj, const char *key) {
    if (!obj || obj->type != JSON_OBJECT || !key) return NULL;
    for (size_t i = 0; i < obj->u.object.len; i++) {
        if (strcmp(obj->u.object.keys[i], key) == 0) return obj->u.object.vals[i];
    }
    return NULL;
}

size_t json_array_len(const json_value *arr) {
    return (arr && arr->type == JSON_ARRAY) ? arr->u.array.len : 0;
}

const json_value *json_array_get(const json_value *arr, size_t idx) {
    if (!arr || arr->type != JSON_ARRAY || idx >= arr->u.array.len) return NULL;
    return arr->u.array.items[idx];
}

const char *json_string_value(const json_value *v) {
    return (v && v->type == JSON_STRING) ? v->u.string : NULL;
}

int json_bool_value(const json_value *v, int fallback) {
    if (!v || v->type != JSON_BOOL) return fallback;
    return v->u.boolean;
}

int json_int64_value(const json_value *v, int64_t *out) {
    if (!v || v->type != JSON_NUMBER) return -1;
    if (v->u.number.is_integer) {
        *out = v->u.number.i64;
        return 0;
    }
    double d = v->u.number.d;
    if (d >= -9.22e18 && d <= 9.22e18) {
        *out = (int64_t)d;
        return 0;
    }
    return -1;
}

const char *json_object_string(const json_value *obj, const char *key) {
    return json_string_value(json_object_get(obj, key));
}

int json_object_int64(const json_value *obj, const char *key, int64_t *out) {
    return json_int64_value(json_object_get(obj, key), out);
}

int json_object_is_true(const json_value *obj, const char *key) {
    return json_bool_value(json_object_get(obj, key), 0) != 0;
}
