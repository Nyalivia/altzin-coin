/* cli.c - application actions (shared by one-shot commands and the REPL)
 * and the interactive command loop. */
#include "cli.h"
#include "api.h"
#include "http.h"
#include "miner.h"
#include "sha256.h"
#include "util.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------------------------------------------------------------------- */
/* helpers                                                                 */
/* ---------------------------------------------------------------------- */

static int ensure_credential(const app_ctx *app) {
    if (app->cfg.credential[0]) return 0;
    fprintf(stderr,
            "尚未登录：请先运行 `altzin-coin create` 创建账户，或 `altzin-coin login <凭证>`。\n");
    return -1;
}

static int resolved_workers(const app_ctx *app, const miner_opts *opts) {
    int w = opts && opts->workers > 0 ? opts->workers
                                      : (app->cfg.workers > 0 ? app->cfg.workers : 0);
    if (w <= 0) w = default_worker_count();
    if (w > 1024) w = 1024;
    return w;
}

/* ---------------------------------------------------------------------- */
/* actions                                                                 */
/* ---------------------------------------------------------------------- */

int app_create(app_ctx *app) {
    char username[64], cred[128], err[256];
    if (api_create_account(app->cfg.url, username, sizeof username, cred, sizeof cred,
                           err, sizeof err) != 0) {
        fprintf(stderr, "创建账户失败：%s\n", err);
        return 1;
    }
    snprintf(app->cfg.username, sizeof app->cfg.username, "%s", username);
    snprintf(app->cfg.credential, sizeof app->cfg.credential, "%s", cred);
    if (config_save(&app->cfg, app->config_path) != 0) {
        fprintf(stderr, "错误：账户已创建，但保存凭证到 %s 失败（%s）。\n", app->config_path,
                strerror(errno));
        fprintf(stderr, "用户名：%s\n凭证：%s\n请立即手动保存以上凭证！\n", username, cred);
        return 1;
    }
    if (g_json) {
        printf("{\"ok\":true,\"username\":\"%s\",\"credential\":\"%s\",\"config\":\"%s\"}\n",
               username, cred, app->config_path);
    } else {
        printf("账户已创建，凭证已保存到 %s（权限 600）\n", app->config_path);
        printf("用户名：%s\n凭证：%s\n", username, cred);
        printf("请妥善保管凭证：它是登录账户的唯一凭据，丢失无法找回。\n");
    }
    return 0;
}

int app_login(app_ctx *app, const char *credential) {
    if (!validate_credential(credential)) {
        fprintf(stderr, "凭证格式无效。\n");
        return 1;
    }
    config_t saved = app->cfg;
    snprintf(app->cfg.credential, sizeof app->cfg.credential, "%s", credential);
    app->cfg.username[0] = '\0';

    status_info st;
    char err[256];
    if (api_get_status(app->cfg.url, app->cfg.credential, &st, err, sizeof err) != 0) {
        app->cfg = saved;
        fprintf(stderr, "登录失败：%s\n", err);
        return 1;
    }
    snprintf(app->cfg.username, sizeof app->cfg.username, "%s", st.username);
    if (config_save(&app->cfg, app->config_path) != 0)
        fprintf(stderr, "警告：无法保存配置 %s（%s）\n", app->config_path, strerror(errno));

    if (g_json)
        printf("{\"ok\":true,\"username\":\"%s\",\"token_count\":%lld}\n", st.username,
               st.token_count);
    else
        printf("登录成功：用户 %s，当前代币 %lld\n", st.username, st.token_count);
    return 0;
}

int app_logout(app_ctx *app) {
    memset(app->cfg.credential, 0, sizeof app->cfg.credential);
    memset(app->cfg.username, 0, sizeof app->cfg.username);
    if (config_save(&app->cfg, app->config_path) != 0) {
        fprintf(stderr, "错误：无法写入配置 %s（%s）\n", app->config_path, strerror(errno));
        return 1;
    }
    printf("已退出登录，本地凭证已清除。\n");
    return 0;
}

int app_status(app_ctx *app) {
    if (ensure_credential(app) != 0) return 1;
    status_info st;
    char err[256];
    if (api_get_status(app->cfg.url, app->cfg.credential, &st, err, sizeof err) != 0) {
        fprintf(stderr, "获取状态失败：%s\n", err);
        return 1;
    }
    if (st.username[0] && strcmp(app->cfg.username, st.username) != 0) {
        snprintf(app->cfg.username, sizeof app->cfg.username, "%s", st.username);
        (void)config_save(&app->cfg, app->config_path); /* best effort cache update */
    }
    if (g_json) {
        printf("{\"ok\":true,\"username\":\"%s\",\"token_count\":%lld,\"latest_hash\":\"%s\"}\n",
               st.username, st.token_count, st.latest_hash);
    } else {
        printf("用户：%s\n", st.username);
        printf("代币：%lld\n", st.token_count);
        printf("链头：%s\n", st.latest_hash);
    }
    return 0;
}

int app_transfer(app_ctx *app, const char *target, long long count) {
    if (ensure_credential(app) != 0) return 1;
    if (!validate_username(target)) {
        fprintf(stderr, "目标用户名无效：%s\n", target ? target : "(空)");
        return 1;
    }
    if (count <= 0) {
        fprintf(stderr, "转账数量必须大于 0\n");
        return 1;
    }
    transfer_result tr;
    char err[256];
    if (api_transfer(app->cfg.url, app->cfg.credential, target, count, &tr, err, sizeof err) != 0) {
        fprintf(stderr, "转账失败：%s\n", err);
        return 1;
    }
    if (g_json) {
        printf("{\"ok\":true,\"target\":\"%s\",\"moved\":%lld,\"from_count\":%lld,\"to_count\":%lld}\n",
               target, tr.moved, tr.from_count, tr.to_count);
    } else {
        printf("已向 %s 发送 %lld 个代币", target, tr.moved);
        if (tr.from_count >= 0) printf("，剩余 %lld 个", tr.from_count);
        printf("\n");
    }
    return 0;
}

int app_mine(app_ctx *app, const miner_opts *opts) {
    if (ensure_credential(app) != 0) return 1;
    miner_stats st;
    char err[256];
    int rc = miner_run(&app->cfg, opts, &st, err, sizeof err);
    if (rc != 0) fprintf(stderr, "挖矿中止：%s\n", err);
    if (g_json) {
        printf("{\"event\":\"done\",\"ok\":%s,\"tokens_mined\":%lld,\"tries\":%llu,"
               "\"seconds\":%.3f,\"restarts\":%d,\"submit_failures\":%d}\n",
               rc == 0 ? "true" : "false", st.tokens_mined, (unsigned long long)st.tries,
               st.elapsed, st.restarts, st.submit_failures);
    } else if (!opts->quiet) {
        printf("挖矿结束：本次挖到 %lld 个代币，共尝试 %llu 次，用时 %.1f 秒\n", st.tokens_mined,
               (unsigned long long)st.tries, st.elapsed);
    }
    return rc == 0 ? 0 : 1;
}

/* ---------------------------------------------------------------------- */
/* background mining for the REPL                                          */
/* ---------------------------------------------------------------------- */

static pthread_t g_mine_thread;
static int g_mine_active = 0;
static miner_opts g_mine_opts;
static miner_stats g_mine_stats;
static int g_mine_rc = 0;
static char g_mine_err[256];
static _Atomic int g_mine_has_result = 0;

static void *mine_bg_main(void *argp) {
    app_ctx *app = argp; /* config is frozen while mining is active */
    g_mine_rc = miner_run(&app->cfg, &g_mine_opts, &g_mine_stats, g_mine_err, sizeof g_mine_err);
    atomic_store(&g_mine_has_result, 1);
    return NULL;
}

int app_mine_background_start(app_ctx *app, const miner_opts *opts) {
    if (ensure_credential(app) != 0) return 1;
    if (app_mine_active()) {
        printf("挖矿已经在进行中（mine status 查看进度，mine stop 停止）。\n");
        return 1;
    }
    g_mine_opts = *opts;
    g_mine_opts.live_progress = 0;
    if (g_mine_opts.workers <= 0) g_mine_opts.workers = app->cfg.workers;
    g_mine_rc = 0;
    g_mine_err[0] = '\0';
    atomic_store(&g_mine_has_result, 0);
    miner_reset_stop(); /* no stale stop request from a previous run */
    if (pthread_create(&g_mine_thread, NULL, mine_bg_main, app) != 0) {
        fprintf(stderr, "无法创建挖矿线程\n");
        return 1;
    }
    g_mine_active = 1;
    /* wait briefly until the thread published its initial progress so an
     * immediate "mine status" shows real values */
    for (int i = 0; i < 100; i++) {
        miner_progress p;
        miner_get_progress(&p);
        if (p.running || atomic_load(&g_mine_has_result)) break;
        sleep_ms(10);
    }
    printf("已开始后台挖矿（线程 %d，难度 %d 个前导 0）。mine status 查看进度，mine stop 停止。\n",
           resolved_workers(app, &g_mine_opts), app->cfg.difficulty);
    return 0;
}

static void mine_finish(void) {
    if (g_mine_rc != 0)
        fprintf(stderr, "[mine] 挖矿中止：%s\n", g_mine_err[0] ? g_mine_err : "未知错误");
    else
        printf("[mine] 挖矿已结束：本次挖到 %lld 个代币，尝试 %llu 次，用时 %.1f 秒\n",
               g_mine_stats.tokens_mined, (unsigned long long)g_mine_stats.tries,
               g_mine_stats.elapsed);
}

static void mine_reap_if_done(void) {
    if (!g_mine_active || !atomic_load(&g_mine_has_result)) return;
    pthread_join(g_mine_thread, NULL);
    g_mine_active = 0;
    mine_finish();
}

int app_mine_active(void) {
    mine_reap_if_done();
    return g_mine_active;
}

void app_mine_request_stop(void) {
    if (g_mine_active) miner_request_stop();
}

int app_mine_join(void) {
    if (!g_mine_active) return 0;
    miner_request_stop();
    pthread_join(g_mine_thread, NULL);
    g_mine_active = 0;
    mine_finish();
    return g_mine_rc == 0 ? 0 : 1;
}

/* ---------------------------------------------------------------------- */
/* config display                                                          */
/* ---------------------------------------------------------------------- */

void app_show_config(const app_ctx *app) {
    miner_progress p;
    miner_get_progress(&p);
    printf("配置文件：%s\n", app->config_path);
    printf("API 地址：%s\n", app->cfg.url);
    if (app->cfg.credential[0])
        printf("凭证：已设置（%zu 个字符）\n", strlen(app->cfg.credential));
    else
        printf("凭证：未设置\n");
    printf("用户名：%s\n", app->cfg.username[0] ? app->cfg.username : "(未知)");
    printf("默认线程：%s（%d）\n", app->cfg.workers > 0 ? "配置指定" : "自动",
           resolved_workers(app, NULL));
    printf("难度：%d 个前导 0\n", app->cfg.difficulty);
    printf("网络重试：%d 次\n", app->cfg.retries);
    printf("SHA-256 后端：%s\n", sha256_backend_select()->name);
}

/* ---------------------------------------------------------------------- */
/* REPL                                                                    */
/* ---------------------------------------------------------------------- */

static volatile sig_atomic_t g_repl_interrupted = 0;

static void repl_on_signal(int sig) {
    (void)sig;
    g_repl_interrupted = 1;
}

static const char *REPL_HELP =
    "可用命令：\n"
    "  create                          创建新账户并保存凭证\n"
    "  login <凭证>                    保存并验证凭证\n"
    "  logout                          清除本地凭证\n"
    "  status                          查看账户状态（用户、代币数、链头）\n"
    "  mine [线程数] [-n 个数] [-t 秒]  开始后台挖矿（例：mine 8 -n 1）\n"
    "  mine stop                       停止挖矿\n"
    "  mine status                     查看挖矿进度\n"
    "  transfer <用户名> <数量>        转账（别名 send）\n"
    "  config                          显示当前配置\n"
    "  help                            显示本帮助\n"
    "  quit / exit                     退出\n";

static void repl_print_mine_status(void) {
    miner_progress p;
    miner_get_progress(&p);
    if (!g_mine_active && !p.running) {
        printf("挖矿状态：未运行\n");
        return;
    }
    char rate[32];
    if (p.hashrate >= 1e6)
        snprintf(rate, sizeof rate, "%.2f MH/s", p.hashrate / 1e6);
    else if (p.hashrate >= 1e3)
        snprintf(rate, sizeof rate, "%.2f kH/s", p.hashrate / 1e3);
    else
        snprintf(rate, sizeof rate, "%.0f H/s", p.hashrate);
    printf("挖矿状态：%s  后端：%s  线程：%d  难度：%d\n", p.running ? "运行中" : "停止中",
           p.backend, p.workers, p.difficulty);
    printf("当前链头：%s\n", p.prefix[0] ? p.prefix : "(未知)");
    printf("本次已挖：%lld 个代币  已尝试：%llu 次  已用时：%.1f 秒  速率：%s\n", p.tokens_mined,
           (unsigned long long)p.tries, p.elapsed, rate);
}

static void repl_cmd_mine(app_ctx *app, int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "stop") == 0) {
        if (!g_mine_active) {
            printf("当前没有在挖矿。\n");
            return;
        }
        app_mine_join();
        return;
    }
    if (argc >= 2 && strcmp(argv[1], "status") == 0) {
        mine_reap_if_done();
        repl_print_mine_status();
        return;
    }
    miner_opts opts;
    memset(&opts, 0, sizeof opts);
    opts.quiet = g_quiet;
    long v;
    int i = 1;
    if (i < argc && strcmp(argv[i], "start") == 0) i++; /* mine start [线程数] */
    for (; i < argc; i++) {
        if ((strcmp(argv[i], "-w") == 0 || strcmp(argv[i], "--workers") == 0)) {
            if (i + 1 >= argc || parse_int_strict(argv[++i], &v) != 0 || v < 1 || v > 1024) {
                printf("用法：mine [线程数] [-w 线程数] [-n 个数] [-t 秒]\n");
                return;
            }
            opts.workers = (int)v;
        } else if (strcmp(argv[i], "-n") == 0 || strcmp(argv[i], "--tokens") == 0) {
            if (i + 1 >= argc || parse_int_strict(argv[++i], &v) != 0 || v < 1) {
                printf("用法：mine [线程数] [-w 线程数] [-n 个数] [-t 秒]\n");
                return;
            }
            opts.max_tokens = (long long)v;
        } else if (strcmp(argv[i], "-t") == 0 || strcmp(argv[i], "--time") == 0) {
            if (i + 1 >= argc || parse_int_strict(argv[++i], &v) != 0 || v < 1) {
                printf("用法：mine [线程数] [-w 线程数] [-n 个数] [-t 秒]\n");
                return;
            }
            opts.max_seconds = (double)v;
        } else if (argv[i][0] != '-' && parse_int_strict(argv[i], &v) == 0 && v >= 1 &&
                   v <= 1024 && opts.workers == 0) {
            opts.workers = (int)v; /* bare thread count: mine 8 */
        } else {
            printf("用法：mine [线程数] [-w 线程数] [-n 个数] [-t 秒]\n");
            return;
        }
    }
    app_mine_background_start(app, &opts);
}

static int repl_transfer(app_ctx *app, int argc, char **argv) {
    if (argc < 3) {
        printf("用法：transfer <用户名> <数量>\n");
        return 1;
    }
    uint64_t v = 0;
    if (parse_u64_strict(argv[2], &v) != 0 || v == 0 || v > 1000000000ULL) {
        printf("数量无效：%s\n", argv[2]);
        return 1;
    }
    return app_transfer(app, argv[1], (long long)v);
}

int app_repl(app_ctx *app) {
    int interactive = isatty(STDIN_FILENO) && isatty(STDOUT_FILENO);

    struct sigaction sa, old_int, old_term;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = repl_on_signal; /* no SA_RESTART: interrupt fgets() */
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, &old_int);
    sigaction(SIGTERM, &sa, &old_term);

    if (interactive) {
        printf("altzin-coin %s 交互模式（输入 help 查看命令，quit 退出）\n", ALTZIN_VERSION);
    }

    char line[4096];
    int exit_code = 0;
    for (;;) {
        mine_reap_if_done();
        if (g_repl_interrupted) {
            g_repl_interrupted = 0;
            if (g_mine_active) {
                printf("\n[中断] 正在停止挖矿…\n");
                app_mine_join();
            } else {
                printf("\n");
            }
        }
        if (interactive) {
            printf("%s", app->cfg.credential[0] ? "altzin> " : "altzin(未登录)> ");
            fflush(stdout);
        }
        clearerr(stdin);
        errno = 0;
        if (!fgets(line, sizeof line, stdin)) {
            if (errno == EINTR) continue; /* signal: handled at the top */
            if (interactive) printf("\n");
            break; /* EOF */
        }
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        char *args[16];
        int argc = split_args(line, args, 16);
        if (argc == 0) continue;

        const char *cmd = args[0];
        if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
            fputs(REPL_HELP, stdout);
        } else if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0 || strcmp(cmd, "q") == 0) {
            break;
        } else if (strcmp(cmd, "create") == 0) {
            if (app_mine_active())
                printf("请先停止挖矿（mine stop）再创建账户。\n");
            else
                app_create(app);
        } else if (strcmp(cmd, "login") == 0) {
            if (argc < 2)
                printf("用法：login <凭证>\n");
            else if (app_mine_active())
                printf("请先停止挖矿（mine stop）再切换账户。\n");
            else
                app_login(app, args[1]);
        } else if (strcmp(cmd, "logout") == 0) {
            if (app_mine_active())
                printf("请先停止挖矿（mine stop）再退出登录。\n");
            else
                app_logout(app);
        } else if (strcmp(cmd, "status") == 0 || strcmp(cmd, "st") == 0) {
            app_status(app);
        } else if (strcmp(cmd, "transfer") == 0 || strcmp(cmd, "send") == 0) {
            repl_transfer(app, argc, args);
        } else if (strcmp(cmd, "mine") == 0 || strcmp(cmd, "start") == 0) {
            if (strcmp(cmd, "start") == 0) {
                miner_opts o;
                memset(&o, 0, sizeof o);
                o.quiet = g_quiet;
                app_mine_background_start(app, &o);
            } else {
                repl_cmd_mine(app, argc, args);
            }
        } else if (strcmp(cmd, "config") == 0) {
            app_show_config(app);
        } else {
            printf("未知命令：%s（输入 help 查看帮助）\n", cmd);
            exit_code = exit_code ? exit_code : 0;
        }
    }

    if (g_mine_active) {
        printf("正在停止后台挖矿…\n");
        app_mine_join();
    }
    sigaction(SIGINT, &old_int, NULL);
    sigaction(SIGTERM, &old_term, NULL);
    return exit_code;
}

/* ---------------------------------------------------------------------- */
/* usage                                                                   */
/* ---------------------------------------------------------------------- */

void print_usage(void) {
    fputs(
        "altzin-coin - altzin.com 代币系统的命令行客户端（C 语言）\n"
        "\n"
        "用法：\n"
        "  altzin-coin [全局选项] [命令 [参数...]]\n"
        "  不带命令时进入交互模式（与 `altzin-coin repl` 相同）。\n"
        "\n"
        "命令：\n"
        "  create                     创建新账户并保存凭证\n"
        "  login <凭证>               保存并验证凭证\n"
        "  logout                     清除本地凭证\n"
        "  status                     查看账户状态（用户、代币数、链头）\n"
        "  mine [选项]                挖矿：-w 线程数  -n 挖到 N 个后停止  -t 秒数后停止\n"
        "  transfer <用户名> <数量>   向目标账户转账\n"
        "  repl                       进入交互模式（输入 help 查看交互命令）\n"
        "  help                       显示本帮助\n"
        "\n"
        "全局选项：\n"
        "  -c, --credential <凭证>    本次使用指定凭证（不写入配置）\n"
        "  -u, --url <地址>           API 地址（默认 https://www.altzin.com/coin/index.php）\n"
        "  -w, --workers <N>          挖矿线程数（默认：CPU 核数）\n"
        "  -n, --tokens <K>           挖矿：挖到 K 个代币后停止\n"
        "  -t, --time <秒>            挖矿：运行指定秒数后停止\n"
        "  -C, --config <路径>        配置文件路径（默认 ~/.config/altzin-coin/config）\n"
        "      --difficulty <N>       PoW 需要的前导 0 个数（默认 6，与服务端规则一致）\n"
        "      --retries <N>          网络临时失败的重试次数（默认 4）\n"
        "      --json                 以 JSON 输出结果（便于脚本处理）\n"
        "  -q, --quiet                安静模式（不显示进度）\n"
        "  -v, --verbose              输出诊断信息\n"
        "  -V, --version              显示版本\n"
        "  -h, --help                 显示本帮助\n"
        "\n"
        "环境变量：ALTZIN_COIN_CONFIG、ALTZIN_COIN_CREDENTIAL、ALTZIN_COIN_URL、\n"
        "          ALTZIN_SHA256_BACKEND=portable（强制使用可移植 SHA-256 实现）\n",
        stdout);
}
