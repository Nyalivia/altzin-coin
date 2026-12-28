/* config.c - configuration / credential store. */
#include "coin.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_json = 0;
int g_quiet = 0;
int g_verbose = 0;

void config_set_defaults(config_t *cfg) {
    memset(cfg, 0, sizeof *cfg);
    snprintf(cfg->url, sizeof cfg->url, "%s", ALTZIN_DEFAULT_URL);
    cfg->workers = 0;
    cfg->difficulty = ALTZIN_DEFAULT_DIFFICULTY;
    cfg->retries = 4;
}

int config_default_path(char *buf, size_t bufsz) {
    const char *env = getenv("ALTZIN_COIN_CONFIG");
    if (env && *env) {
        int n = snprintf(buf, bufsz, "%s", env);
        return (n < 0 || (size_t)n >= bufsz) ? -1 : 0;
    }
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    int n;
    if (xdg && *xdg)
        n = snprintf(buf, bufsz, "%s/altzin-coin/config", xdg);
    else if (home && *home)
        n = snprintf(buf, bufsz, "%s/.config/altzin-coin/config", home);
    else
        return -1;
    return (n < 0 || (size_t)n >= bufsz) ? -1 : 0;
}

static void parse_line(config_t *cfg, char *line, int lineno, const char *path) {
    str_trim(line);
    if (line[0] == '\0' || line[0] == '#') return;
    char *eq = strchr(line, '=');
    if (!eq) {
        fprintf(stderr, "警告：%s 第 %d 行格式无效，已忽略\n", path, lineno);
        return;
    }
    *eq = '\0';
    char *key = str_trim(line);
    char *val = str_trim(eq + 1);
    long num;
    if (strcmp(key, "url") == 0) {
        if (*val && strlen(val) < sizeof cfg->url)
            snprintf(cfg->url, sizeof cfg->url, "%s", val);
        else
            fprintf(stderr, "警告：%s 第 %d 行 url 无效，已忽略\n", path, lineno);
    } else if (strcmp(key, "credential") == 0) {
        if (strlen(val) < sizeof cfg->credential)
            snprintf(cfg->credential, sizeof cfg->credential, "%s", val);
    } else if (strcmp(key, "username") == 0) {
        if (strlen(val) < sizeof cfg->username)
            snprintf(cfg->username, sizeof cfg->username, "%s", val);
    } else if (strcmp(key, "workers") == 0) {
        if (parse_int_strict(val, &num) == 0 && num >= 0 && num <= 1024)
            cfg->workers = (int)num;
        else
            fprintf(stderr, "警告：%s 第 %d 行 workers 无效，已忽略\n", path, lineno);
    } else if (strcmp(key, "difficulty") == 0) {
        if (parse_int_strict(val, &num) == 0 && num >= 1 && num <= 32)
            cfg->difficulty = (int)num;
        else
            fprintf(stderr, "警告：%s 第 %d 行 difficulty 无效，已忽略\n", path, lineno);
    } else if (strcmp(key, "retries") == 0) {
        if (parse_int_strict(val, &num) == 0 && num >= 0 && num <= 100)
            cfg->retries = (int)num;
        else
            fprintf(stderr, "警告：%s 第 %d 行 retries 无效，已忽略\n", path, lineno);
    }
    /* Unknown keys are ignored for forward compatibility. */
}

int config_load(config_t *cfg, const char *path) {
    size_t len = 0;
    char *text = read_file_all(path, &len);
    if (!text) {
        if (errno == ENOENT) return 0; /* first run: defaults are fine */
        return -1;
    }
    int lineno = 0;
    char *save = NULL;
    for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        lineno++;
        size_t l = strlen(line);
        if (l > 0 && line[l - 1] == '\r') line[l - 1] = '\0';
        parse_line(cfg, line, lineno, path);
    }
    (void)len;
    free(text);
    return 0;
}

int config_save(const config_t *cfg, const char *path) {
    char dir[1200];
    if (snprintf(dir, sizeof dir, "%s", path) >= (int)sizeof dir) {
        errno = ENAMETOOLONG;
        return -1;
    }
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) {
        *slash = '\0';
        if (mkdir_p(dir, 0700) != 0) return -1;
    }

    char buf[2048];
    int n = snprintf(buf, sizeof buf,
                     "# altzin-coin 配置文件（含登录凭证，请勿分享）\n"
                     "url=%s\n"
                     "credential=%s\n"
                     "username=%s\n"
                     "workers=%d\n"
                     "difficulty=%d\n"
                     "retries=%d\n",
                     cfg->url, cfg->credential, cfg->username, cfg->workers,
                     cfg->difficulty, cfg->retries);
    if (n < 0 || (size_t)n >= sizeof buf) {
        errno = EOVERFLOW;
        return -1;
    }
    return write_file_atomic(path, buf, (size_t)n, 0600);
}
