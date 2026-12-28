/* cli.h - application actions shared by the one-shot commands and the REPL. */
#ifndef ALTZIN_CLI_H
#define ALTZIN_CLI_H

#include <limits.h>

#include "coin.h"
#include "miner.h"

#define ALTZIN_PATH_MAX 1024

typedef struct app_ctx {
    config_t cfg;
    char config_path[ALTZIN_PATH_MAX];
} app_ctx;

/* Each action returns a process exit code (0 = success). */
int app_create(app_ctx *app);
int app_login(app_ctx *app, const char *credential);
int app_logout(app_ctx *app);
int app_status(app_ctx *app);
int app_mine(app_ctx *app, const miner_opts *opts);
int app_mine_background_start(app_ctx *app, const miner_opts *opts);
void app_mine_request_stop(void);
int app_mine_active(void);
int app_mine_join(void);
int app_transfer(app_ctx *app, const char *target, long long count);
void app_show_config(const app_ctx *app);

/* Interactive command loop (reads stdin, writes stdout). */
int app_repl(app_ctx *app);

/* Shared output helpers. */
void print_usage(void);

#endif /* ALTZIN_CLI_H */
