/* test_json.c - unit tests for the JSON parser. */
#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, ...)                                        \
    do {                                                        \
        if (!(cond)) {                                          \
            g_failures++;                                       \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                       \
            fputc('\n', stderr);                                \
        }                                                       \
    } while (0)

static json_value *parse_ok(const char *s) {
    char err[128];
    json_value *v = json_parse(s, strlen(s), err, sizeof err);
    CHECK(v != NULL, "parse failed for [%s]: %s", s, err);
    return v;
}

static void expect_invalid(const char *s) {
    char err[128] = "";
    json_value *v = json_parse(s, strlen(s), err, sizeof err);
    CHECK(v == NULL, "expected parse failure for [%s]", s);
    CHECK(err[0] != '\0', "missing error message for [%s]", s);
    json_free(v);
}

static void test_api_responses(void) {
    /* real shapes captured from the server */
    const char *status =
        "{\"ok\":true,\"username\":\"DemoUser123\",\"token_count\":0,"
        "\"latest_hash\":\"0000000693076ce09affc78c599cc4bea2188b5cf356597f5e5d12903e48bde1\"}";
    json_value *v = parse_ok(status);
    CHECK(json_object_is_true(v, "ok"), "ok should be true");
    CHECK(strcmp(json_object_string(v, "username"), "DemoUser123") == 0, "username");
    int64_t n = -1;
    CHECK(json_object_int64(v, "token_count", &n) == 0 && n == 0, "token_count");
    CHECK(strlen(json_object_string(v, "latest_hash")) == 64, "hash length");
    json_free(v);

    const char *submit =
        "{\"ok\":true,\"hash\":\"000000eadd27783d\",\"count\":1,"
        "\"prev_hash\":\"0000000693076ce0\",\"latest_hash\":\"000000eadd27783d\"}";
    v = parse_ok(submit);
    CHECK(json_object_int64(v, "count", &n) == 0 && n == 1, "count");
    CHECK(strcmp(json_object_string(v, "prev_hash"), "0000000693076ce0") == 0, "prev_hash");
    json_free(v);

    const char *transfer =
        "{\"ok\":true,\"moved\":[\"a\",\"b\"],\"from_count\":0,\"to_count\":2}";
    v = parse_ok(transfer);
    const json_value *arr = json_object_get(v, "moved");
    CHECK(json_type_of(arr) == JSON_ARRAY, "moved is array");
    CHECK(json_array_len(arr) == 2, "moved len");
    CHECK(strcmp(json_string_value(json_array_get(arr, 1)), "b") == 0, "moved[1]");
    CHECK(json_array_get(arr, 2) == NULL, "out of range");
    json_free(v);

    const char *err = "{\"error\":\"代币数量不足\"}";
    v = parse_ok(err);
    CHECK(json_object_string(v, "error") != NULL, "error string");
    CHECK(strcmp(json_object_string(v, "error"), "代币数量不足") == 0, "error text");
    CHECK(!json_object_is_true(v, "ok"), "missing ok is false");
    json_free(v);
}

static void test_strings_and_numbers(void) {
    json_value *v = parse_ok("{\"s\":\"a\\\"b\\\\c\\/d\\n\\t\\u4ee3\\u5e01\",\"emoji\":"
                             "\"\\ud83d\\ude00\",\"i\":-42,\"big\":12345678901234,"
                             "\"f\":-1.5e2,\"t\":true,\"f2\":false,\"nil\":null}");
    const char *s = json_object_string(v, "s");
    CHECK(s && strcmp(s, "a\"b\\c/d\n\t代币") == 0, "escapes: %s", s ? s : "(null)");
    const char *e = json_object_string(v, "emoji");
    CHECK(e && strcmp(e, "\xF0\x9F\x98\x80") == 0, "surrogate pair");
    int64_t n = 0;
    CHECK(json_object_int64(v, "i", &n) == 0 && n == -42, "negative int");
    CHECK(json_object_int64(v, "big", &n) == 0 && n == 12345678901234LL, "big int");
    CHECK(json_object_int64(v, "f", &n) == 0 && n == -150, "float to int");
    CHECK(json_bool_value(json_object_get(v, "t"), 0) == 1, "true");
    CHECK(json_bool_value(json_object_get(v, "f2"), 1) == 0, "false");
    CHECK(json_type_of(json_object_get(v, "nil")) == JSON_NULL, "null");
    CHECK(json_object_string(v, "missing") == NULL, "missing key");
    CHECK(json_object_int64(v, "s", &n) != 0, "string is not an int");
    json_free(v);

    /* whitespace and empty containers */
    v = parse_ok(" \n\t{ \"a\" : [ ] , \"b\" : { } } \r\n");
    CHECK(json_array_len(json_object_get(v, "a")) == 0, "empty array");
    CHECK(json_type_of(json_object_get(v, "b")) == JSON_OBJECT, "empty object");
    json_free(v);

    v = parse_ok("[]");
    CHECK(json_type_of(v) == JSON_ARRAY && json_array_len(v) == 0, "top-level []");
    json_free(v);

    v = parse_ok("null");
    CHECK(json_type_of(v) == JSON_NULL, "top-level null");
    json_free(v);
}

static void test_invalid(void) {
    expect_invalid("");
    expect_invalid("   ");
    expect_invalid("{");
    expect_invalid("}");
    expect_invalid("{\"a\":}");
    expect_invalid("{\"a\":1,}");
    expect_invalid("{\"a\" 1}");
    expect_invalid("{a:1}");
    expect_invalid("[");
    expect_invalid("[1,]");
    expect_invalid("[1 2]");
    expect_invalid("{} extra");
    expect_invalid("true false");
    expect_invalid("nul");
    expect_invalid("tru");
    expect_invalid("01");
    expect_invalid("1.");
    expect_invalid("1e");
    expect_invalid("-");
    expect_invalid("+1");
    expect_invalid("\"abc");
    expect_invalid("\"a\\q\"");
    expect_invalid("\"\\u12\"");
    expect_invalid("\"tab\there\"");
    expect_invalid("{\"a\":1} x");
    expect_invalid("NaN");

    /* nesting bomb must be rejected, not crash */
    char deep[200];
    int n = 0;
    for (int i = 0; i < 60; i++) deep[n++] = '[';
    for (int i = 0; i < 60; i++) deep[n++] = ']';
    deep[n] = '\0';
    expect_invalid(deep);

    /* the documented length is authoritative even with an embedded NUL */
    char err[64];
    const char nul_data[] = "{\"a\":1}\0garbage";
    json_value *v = json_parse(nul_data, 7, err, sizeof err);
    CHECK(v != NULL, "explicit length should stop after 7 bytes: %s", err);
    json_free(v);
    v = json_parse(nul_data, sizeof nul_data - 1, err, sizeof err);
    CHECK(v == NULL, "bytes after the NUL must be treated as trailing garbage");
    json_free(v);
}

int main(void) {
    test_api_responses();
    test_strings_and_numbers();
    test_invalid();
    if (g_failures == 0) {
        printf("test_json: 全部通过\n");
        return 0;
    }
    fprintf(stderr, "test_json: %d 项失败\n", g_failures);
    return 1;
}
