/* test_util.c - unit tests for helpers and the config store. */
#include "coin.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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

static void test_url_encode(void) {
    char buf[128];
    size_t n = url_encode(buf, sizeof buf, "a b&c=中");
    CHECK(n == strlen(buf), "length mismatch");
    CHECK(strcmp(buf, "a%20b%26c%3D%E4%B8%AD") == 0, "got %s", buf);

    url_encode(buf, sizeof buf, "AZaz09-._~");
    CHECK(strcmp(buf, "AZaz09-._~") == 0, "unreserved changed: %s", buf);

    /* too small buffer must fail cleanly */
    char tiny[3];
    CHECK(url_encode(tiny, sizeof tiny, "abc") == (size_t)-1, "should not fit");
    CHECK(url_encode(tiny, sizeof tiny, "ab") == 2 && strcmp(tiny, "ab") == 0, "exact fit");
    CHECK(url_encode(tiny, sizeof tiny, "") == 0 && tiny[0] == '\0', "empty encodes to empty");
}

static void test_parsers(void) {
    uint64_t u = 0;
    CHECK(parse_u64_strict("0", &u) == 0 && u == 0, "0");
    CHECK(parse_u64_strict("18446744073709551615", &u) == 0 && u == UINT64_MAX, "UINT64_MAX");
    CHECK(parse_u64_strict("18446744073709551616", &u) != 0, "overflow");
    CHECK(parse_u64_strict("", &u) != 0, "empty");
    CHECK(parse_u64_strict(" 1", &u) != 0, "leading space");
    CHECK(parse_u64_strict("1 ", &u) != 0, "trailing space");
    CHECK(parse_u64_strict("1a", &u) != 0, "letters");
    CHECK(parse_u64_strict("-1", &u) != 0, "negative");
    CHECK(parse_u64_strict("+1", &u) != 0, "plus");

    long v = 0;
    CHECK(parse_int_strict("-5", &v) == 0 && v == -5, "-5");
    CHECK(parse_int_strict("+7", &v) == 0 && v == 7, "+7");
    CHECK(parse_int_strict("x", &v) != 0, "x");
    CHECK(parse_int_strict("-", &v) != 0, "dash");
    CHECK(parse_int_strict("", &v) != 0, "empty");

    CHECK(validate_username("abc123XYZ"), "normal username");
    CHECK(!validate_username(""), "empty username");
    CHECK(!validate_username("a b"), "space in username");
    CHECK(!validate_username("a\tb"), "tab in username");
    CHECK(!validate_username("中文"), "non-ascii username");
    char longname[80];
    memset(longname, 'a', sizeof longname - 1);
    longname[sizeof longname - 1] = '\0';
    CHECK(!validate_username(longname), "65+ char username");
    CHECK(validate_credential("DEMOcred123"), "normal credential");
    CHECK(!validate_credential("bad cred"), "space in credential");

    char h64[66];
    memset(h64, 'a', 65);
    h64[64] = '\0';
    CHECK(is_hex64(h64), "64 hex");
    h64[63] = 'g';
    CHECK(!is_hex64(h64), "non-hex");
    h64[63] = 'f';
    h64[64] = 'a';
    h64[65] = '\0';
    CHECK(!is_hex64(h64), "65 chars");
}

static void test_format_nonce20(void) {
    char buf[21];
    format_nonce20(buf, 0);
    CHECK(strcmp(buf, "00000000000000000000") == 0, "zero: %s", buf);
    format_nonce20(buf, 42);
    CHECK(strcmp(buf, "00000000000000000042") == 0, "42: %s", buf);
    format_nonce20(buf, UINT64_MAX);
    CHECK(strcmp(buf, "18446744073709551615") == 0, "max: %s", buf);
    CHECK(strlen(buf) == 20, "length must be fixed at 20");
    CHECK(strtoull(buf, NULL, 10) == UINT64_MAX, "round-trip max");
}

static void test_split_args(void) {
    char line[] = "  a \"b c\" 'd e'  f ";
    char *argv[8];
    int argc = split_args(line, argv, 8);
    CHECK(argc == 4, "argc=%d", argc);
    CHECK(strcmp(argv[0], "a") == 0, "argv0=%s", argv[0]);
    CHECK(strcmp(argv[1], "b c") == 0, "argv1=%s", argv[1]);
    CHECK(strcmp(argv[2], "d e") == 0, "argv2=%s", argv[2]);
    CHECK(strcmp(argv[3], "f") == 0, "argv3=%s", argv[3]);

    char line2[] = "\"\" x";
    argc = split_args(line2, argv, 8);
    CHECK(argc == 2 && argv[0][0] == '\0' && strcmp(argv[1], "x") == 0, "empty quoted arg");

    char line3[] = "   ";
    CHECK(split_args(line3, argv, 8) == 0, "blank line");

    char line4[] = "\"unterminated";
    argc = split_args(line4, argv, 8);
    CHECK(argc == 1 && strcmp(argv[0], "unterminated") == 0, "unterminated quote tolerated");
}

static void test_trim_and_dirs(void) {
    char s[] = "  hello world \t\n";
    CHECK(strcmp(str_trim(s), "hello world") == 0, "trim");

    char tmpl[] = "/tmp/altzin-test-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL, "mkdtemp failed");
    if (!dir) return;

    char dir2[512];
    snprintf(dir2, sizeof dir2, "%s/x/y/z", dir);
    CHECK(mkdir_p(dir2, 0700) == 0, "mkdir_p: %s", strerror(errno));
    CHECK(mkdir_p(dir2, 0700) == 0, "mkdir_p on existing dir must succeed");
    struct stat st;
    CHECK(stat(dir2, &st) == 0 && S_ISDIR(st.st_mode), "nested dir exists");

    /* atomic write / read round trip + permissions */
    char fpath[512];
    snprintf(fpath, sizeof fpath, "%s/x/y/z/conf", dir);
    const char *data = "hello\nworld\n";
    CHECK(write_file_atomic(fpath, data, strlen(data), 0600) == 0, "atomic write");
    CHECK(stat(fpath, &st) == 0 && (st.st_mode & 0777) == 0600, "mode 0600, got %o",
          (unsigned)(st.st_mode & 0777));
    size_t len = 0;
    char *back = read_file_all(fpath, &len);
    CHECK(back != NULL && len == strlen(data) && memcmp(back, data, len) == 0, "read back");
    free(back);
    /* overwrite keeps working (no leftover temp files) */
    CHECK(write_file_atomic(fpath, "v2", 2, 0600) == 0, "atomic overwrite");
    back = read_file_all(fpath, &len);
    CHECK(back != NULL && len == 2 && memcmp(back, "v2", 2) == 0, "read back v2");
    free(back);

    CHECK(read_file_all("/nonexistent/altzin/nope", NULL) == NULL, "missing file returns NULL");
}

static void test_config(void) {
    char tmpl[] = "/tmp/altzin-cfg-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL, "mkdtemp failed");
    if (!dir) return;
    char path[512];
    snprintf(path, sizeof path, "%s/sub/altzin-coin/config", dir);

    config_t cfg;
    config_set_defaults(&cfg);
    CHECK(strcmp(cfg.url, ALTZIN_DEFAULT_URL) == 0, "default url");
    CHECK(cfg.difficulty == ALTZIN_DEFAULT_DIFFICULTY, "default difficulty");
    CHECK(cfg.workers == 0 && cfg.credential[0] == '\0', "default empty");

    /* missing file: defaults stay, return 0 */
    CHECK(config_load(&cfg, path) == 0, "load missing");
    CHECK(cfg.difficulty == ALTZIN_DEFAULT_DIFFICULTY && cfg.credential[0] == '\0',
          "defaults after missing load");

    snprintf(cfg.credential, sizeof cfg.credential, "%s", "DEMOcred123");
    snprintf(cfg.username, sizeof cfg.username, "%s", "DemoUser123");
    cfg.workers = 8;
    cfg.difficulty = 5;
    cfg.retries = 2;
    snprintf(cfg.url, sizeof cfg.url, "%s", "http://127.0.0.1:8080/coin/index.php");
    CHECK(config_save(&cfg, path) == 0, "save: %s", strerror(errno));

    struct stat st;
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600, "config mode 0600, got %o",
          (unsigned)(st.st_mode & 0777));

    config_t back;
    config_set_defaults(&back);
    CHECK(config_load(&back, path) == 0, "load");
    CHECK(strcmp(back.credential, "DEMOcred123") == 0, "credential round trip");
    CHECK(strcmp(back.username, "DemoUser123") == 0, "username round trip");
    CHECK(back.workers == 8 && back.difficulty == 5 && back.retries == 2, "numbers round trip");
    CHECK(strcmp(back.url, "http://127.0.0.1:8080/coin/index.php") == 0, "url round trip");

    /* tolerate CRLF, comments, unknown keys and malformed lines */
    char *text = "credential=abc\r\n# comment\nunknown=1\nworkers=not-a-number\ndifficulty=7\n";
    CHECK(write_file_atomic(path, text, strlen(text), 0600) == 0, "write alt config");
    config_t alt;
    config_set_defaults(&alt);
    CHECK(config_load(&alt, path) == 0, "load alt config");
    CHECK(strcmp(alt.credential, "abc") == 0, "crlf credential");
    CHECK(alt.workers == 0, "bad number keeps default");
    CHECK(alt.difficulty == 7, "difficulty parsed after bad line");
}

int main(void) {
    test_url_encode();
    test_parsers();
    test_format_nonce20();
    test_split_args();
    test_trim_and_dirs();
    test_config();
    if (g_failures == 0) {
        printf("test_util: 全部通过\n");
        return 0;
    }
    fprintf(stderr, "test_util: %d 项失败\n", g_failures);
    return 1;
}
