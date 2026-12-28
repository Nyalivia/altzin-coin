/* main.c - entry point: option parsing and one-shot command dispatch. */
#include "api.h"
#include "cli.h"
#include "coin.h"
#include "http.h"
#include "miner.h"
#include "sha256.h"
#include "util.h"

#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static volatile sig_atomic_t g_signal_stop = 0;

static void on_stop_signal(int sig) {
    (void)sig;
    g_signal_stop = 1;
    miner_request_stop();
}

enum {
    OPT_DIFFICULTY = 300,
    OPT_RETRIES,
    OPT_JSON,
};

static const struct option long_options[] = {
    {"credential", required_argument, NULL, 'c'},
    {"url", required_argument, NULL, 'u'},
    {"workers", required_argument, NULL, 'w'},
    {"tokens", required_argument, NULL, 'n'},
    {"time", required_argument, NULL, 't'},
    {"config", required_argument, NULL, 'C'},
    {"difficulty", required_argument, NULL, OPT_DIFFICULTY},
    {"retries", required_argument, NULL, OPT_RETRIES},
    {"json", no_argument, NULL, OPT_JSON},
    {"quiet", no_argument, NULL, 'q'},
    {"verbose", no_argument, NULL, 'v'},
    {"version", no_argument, NULL, 'V'},
    {"help", no_argument, NULL, 'h'},
    {NULL, 0, NULL, 0},
};

static int parse_int_opt(const char *name, const char *s, long min, long max, long *out) {
    long v;
    if (parse_int_strict(s, &v) != 0 || v < min || v > max) {
        fprintf(stderr, "选项 %s 的值无效：%s（范围 %ld..%ld）\n", name, s, min, max);
        return -1;
    }
    *out = v;
    return 0;
}

int main(int argc, char **argv) {
    app_ctx app;
    memset(&app, 0, sizeof app);
    config_set_defaults(&app.cfg);

    char cfg_flag[ALTZIN_PATH_MAX] = "";
    const char *cred_flag = NULL;
    const char *url_flag = NULL;
    long workers = 0, tokens = 0, seconds = 0, difficulty = 0, retries = -1;
    int want_json = 0, want_help = 0, want_version = 0;

    int c;
    opterr = 0; /* we print our own diagnostics */
    while ((c = getopt_long(argc, argv, "c:u:w:n:t:C:qvVh", long_options, NULL)) != -1) {
        switch (c) {
        case 'c':
            cred_flag = optarg;
            break;
        case 'u':
            url_flag = optarg;
            break;
        case 'w':
            if (parse_int_opt("--workers", optarg, 1, 1024, &workers) != 0) return 2;
            break;
        case 'n':
            if (parse_int_opt("--tokens", optarg, 1, LONG_MAX, &tokens) != 0) return 2;
            break;
        case 't':
            if (parse_int_opt("--time", optarg, 1, LONG_MAX, &seconds) != 0) return 2;
            break;
        case 'C':
            snprintf(cfg_flag, sizeof cfg_flag, "%s", optarg);
            break;
        case 'q':
            g_quiet = 1;
            break;
        case 'v':
            g_verbose = 1;
            break;
        case 'V':
            want_version = 1;
            break;
        case 'h':
            want_help = 1;
            break;
        case OPT_DIFFICULTY:
            if (parse_int_opt("--difficulty", optarg, 1, 32, &difficulty) != 0) return 2;
            break;
        case OPT_RETRIES:
            if (parse_int_opt("--retries", optarg, 0, 10, &retries) != 0) return 2;
            break;
        case OPT_JSON:
            want_json = 1;
            break;
        case '?':
        default:
            if (optopt)
                fprintf(stderr, "未知选项：-%c\n", optopt);
            else
                fprintf(stderr, "未知选项：%s\n", argv[optind - 1]);
            fprintf(stderr, "运行 altzin-coin --help 查看用法。\n");
            return 2;
        }
    }
    g_json = want_json;

    if (want_help) {
        print_usage();
        return 0;
    }
    if (want_version) {
        printf("altzin-coin %s\n", ALTZIN_VERSION);
        return 0;
    }

    /* config file location */
    if (cfg_flag[0]) {
        snprintf(app.config_path, sizeof app.config_path, "%s", cfg_flag);
    } else if (config_default_path(app.config_path, sizeof app.config_path) != 0) {
        fprintf(stderr, "无法确定配置文件路径，请用 --config 指定。\n");
        return 1;
    }
    if (config_load(&app.cfg, app.config_path) != 0)
        fprintf(stderr, "警告：读取配置 %s 失败（%s），使用默认设置\n", app.config_path,
                strerror(errno));

    /* environment overrides */
    const char *env;
    if ((env = getenv("ALTZIN_COIN_CREDENTIAL")) && *env) {
        if (validate_credential(env))
            snprintf(app.cfg.credential, sizeof app.cfg.credential, "%s", env);
        else
            fprintf(stderr, "警告：环境变量 ALTZIN_COIN_CREDENTIAL 格式无效，已忽略\n");
    }
    if ((env = getenv("ALTZIN_COIN_URL")) && *env && strlen(env) < sizeof app.cfg.url)
        snprintf(app.cfg.url, sizeof app.cfg.url, "%s", env);

    /* command line overrides */
    if (url_flag && strlen(url_flag) < sizeof app.cfg.url)
        snprintf(app.cfg.url, sizeof app.cfg.url, "%s", url_flag);
    if (cred_flag) {
        if (!validate_credential(cred_flag)) {
            fprintf(stderr, "凭证格式无效。\n");
            return 2;
        }
        snprintf(app.cfg.credential, sizeof app.cfg.credential, "%s", cred_flag);
    }
    if (workers > 0) app.cfg.workers = (int)workers;
    if (difficulty > 0) app.cfg.difficulty = (int)difficulty;
    if (retries >= 0) app.cfg.retries = (int)retries;

    const char *cmd = (optind < argc) ? argv[optind] : "repl";
    int cmd_argc = argc - optind;
    char **cmd_argv = argv + optind;

    char herr[256];
    if (http_global_init(herr, sizeof herr) != 0) {
        fprintf(stderr, "%s\n", herr);
        return 1;
    }
    api_set_retries(app.cfg.retries);

    /* clean stop on Ctrl-C / SIGTERM (the REPL installs its own handler) */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_stop_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    int rc = 0;
    if (strcmp(cmd, "repl") == 0 || strcmp(cmd, "shell") == 0 || strcmp(cmd, "interactive") == 0) {
        rc = app_repl(&app);
    } else if (strcmp(cmd, "create") == 0 || strcmp(cmd, "new") == 0 ||
               strcmp(cmd, "register") == 0) {
        rc = app_create(&app);
    } else if (strcmp(cmd, "login") == 0) {
        if (cmd_argc < 2) {
            fprintf(stderr, "用法：altzin-coin login <凭证>\n");
            return 2;
        }
        rc = app_login(&app, cmd_argv[1]);
    } else if (strcmp(cmd, "logout") == 0) {
        rc = app_logout(&app);
    } else if (strcmp(cmd, "status") == 0 || strcmp(cmd, "whoami") == 0 ||
               strcmp(cmd, "info") == 0) {
        rc = app_status(&app);
    } else if (strcmp(cmd, "mine") == 0 || strcmp(cmd, "start") == 0) {
        miner_opts opts;
        memset(&opts, 0, sizeof opts);
        opts.max_tokens = tokens;
        opts.max_seconds = (double)seconds;
        opts.quiet = g_quiet;
        opts.live_progress = 1;
        if (cmd_argc >= 2) { /* `mine 8` shorthand for `mine -w 8` */
            long v;
            if (parse_int_strict(cmd_argv[1], &v) == 0 && v >= 1 && v <= 1024)
                opts.workers = (int)v;
            else {
                fprintf(stderr, "未知参数：%s\n", cmd_argv[1]);
                return 2;
            }
        }
        miner_reset_stop();
        rc = app_mine(&app, &opts);
        if (g_signal_stop) rc = 130;
    } else if (strcmp(cmd, "transfer") == 0 || strcmp(cmd, "send") == 0) {
        if (cmd_argc < 3) {
            fprintf(stderr, "用法：altzin-coin transfer <用户名> <数量>\n");
            return 2;
        }
        uint64_t v = 0;
        if (parse_u64_strict(cmd_argv[2], &v) != 0 || v == 0 || v > 1000000000ULL) {
            fprintf(stderr, "数量无效：%s\n", cmd_argv[2]);
            return 2;
        }
        rc = app_transfer(&app, cmd_argv[1], (long long)v);
    } else if (strcmp(cmd, "help") == 0) {
        print_usage();
        rc = 0;
    } else if (strcmp(cmd, "version") == 0) {
        printf("altzin-coin %s\n", ALTZIN_VERSION);
        rc = 0;
    } else {
        fprintf(stderr, "未知命令：%s\n运行 altzin-coin --help 查看用法。\n", cmd);
        return 2;
    }
    return rc;
}
