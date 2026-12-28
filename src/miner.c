/* miner.c - multi-threaded proof-of-work mining loop.
 *
 * One "round" mines on the current global chain head:
 *
 *   1. GET status  -> prefix = latest_hash, midstate = compress(prefix)
 *   2. N worker threads grab 20-digit decimal nonce chunks atomically and
 *      test single-block hashes against the difficulty
 *   3. the main thread watches the workers, prints progress, and polls the
 *      chain head once per second; if somebody else advanced the chain we
 *      cancel the round and start over on the new head
 *   4. a candidate is re-verified with the portable SHA-256 and submitted;
 *      a rejected submission (stale head) just starts the next round
 *
 * Worker threads never touch the network.  All network calls happen on the
 * thread that called miner_run().
 */
#include "miner.h"
#include "api.h"
#include "sha256.h"
#include "util.h"

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NONCE_CHUNK 4096u
#define HEAD_POLL_INTERVAL 1.0
#define PROGRESS_INTERVAL 0.2
#define MAX_CONSECUTIVE_FAILURES 5

typedef struct round_ctx {
    uint32_t midstate[8];
    int zeros;
    char prefix[65];
    _Atomic uint64_t next_nonce;
    _Atomic int cancel;
    _Atomic int found;
    _Atomic uint64_t tries;
    char found_input[85]; /* prefix (64) + nonce (20) + NUL */
} round_ctx;

typedef struct worker_arg {
    round_ctx *ctx;
    const sha256_backend *backend;
} worker_arg;

static _Atomic int g_stop = 0;
static _Atomic int g_running = 0;

static pthread_mutex_t g_progress_lock = PTHREAD_MUTEX_INITIALIZER;
static miner_progress g_progress;

void miner_request_stop(void) { atomic_store_explicit(&g_stop, 1, memory_order_relaxed); }

void miner_reset_stop(void) { atomic_store_explicit(&g_stop, 0, memory_order_relaxed); }

int miner_is_running(void) { return atomic_load_explicit(&g_running, memory_order_relaxed); }

void miner_get_progress(miner_progress *out) {
    pthread_mutex_lock(&g_progress_lock);
    *out = g_progress;
    pthread_mutex_unlock(&g_progress_lock);
}

static void progress_set(const miner_progress *p) {
    pthread_mutex_lock(&g_progress_lock);
    g_progress = *p;
    pthread_mutex_unlock(&g_progress_lock);
}

static void format_rate(double v, char *out, size_t n) {
    if (v >= 1e9)
        snprintf(out, n, "%.2f GH/s", v / 1e9);
    else if (v >= 1e6)
        snprintf(out, n, "%.2f MH/s", v / 1e6);
    else if (v >= 1e3)
        snprintf(out, n, "%.2f kH/s", v / 1e3);
    else
        snprintf(out, n, "%.0f H/s", v);
}

static void *worker_main(void *argp) {
    worker_arg *wa = argp;
    round_ctx *ctx = wa->ctx;
    const sha256_backend *be = wa->backend;

    /* Keep signals on the thread that runs miner_run(). */
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &set, NULL);

    uint8_t block[SHA256_BLOCK_SIZE];
    sha256_nonce_template(block);
    char nonce[21];

    while (!atomic_load_explicit(&ctx->cancel, memory_order_relaxed) &&
           !atomic_load_explicit(&ctx->found, memory_order_relaxed)) {
        uint64_t base =
            atomic_fetch_add_explicit(&ctx->next_nonce, NONCE_CHUNK, memory_order_relaxed);
        int hit = 0;
        uint64_t done = NONCE_CHUNK;
        for (uint64_t i = 0; i < NONCE_CHUNK; i++) {
            uint64_t n = base + i;
            format_nonce20(nonce, n);
            sha256_nonce_set(block, nonce);
            if (be->check(ctx->midstate, block, ctx->zeros, NULL)) {
                if (atomic_exchange_explicit(&ctx->found, 1, memory_order_acq_rel) == 0) {
                    memcpy(ctx->found_input, ctx->prefix, 64);
                    memcpy(ctx->found_input + 64, nonce, 20);
                    ctx->found_input[84] = '\0';
                }
                done = i + 1;
                hit = 1;
                break;
            }
        }
        atomic_fetch_add_explicit(&ctx->tries, done, memory_order_relaxed);
        if (hit) break;
    }
    return NULL;
}

int miner_run(const config_t *cfg, const miner_opts *opts,
              miner_stats *stats, char *errbuf, size_t errsz) {
    if (errbuf && errsz) errbuf[0] = '\0';
    memset(stats, 0, sizeof *stats);

    const sha256_backend *be = sha256_backend_select();
    int workers = opts->workers > 0 ? opts->workers
                                    : (cfg->workers > 0 ? cfg->workers : default_worker_count());
    if (workers < 1) workers = 1;
    if (workers > 1024) workers = 1024;
    int zeros = cfg->difficulty;
    if (zeros < 1) zeros = 1;
    if (zeros > 32) zeros = 32;

    int live = opts->live_progress && !opts->quiet && isatty(STDERR_FILENO);
    double t_start = now_monotonic();
    uint64_t total_tries = 0;
    long long tokens = 0;
    int restarts = 0, submit_failures = 0, consecutive_failures = 0;
    int rc = 0;

    pthread_t *tids = xmalloc((size_t)workers * sizeof *tids);
    worker_arg *args = xmalloc((size_t)workers * sizeof *args);

    atomic_store_explicit(&g_running, 1, memory_order_relaxed);

    miner_progress prog;
    memset(&prog, 0, sizeof prog);
    prog.running = 1;
    prog.workers = workers;
    prog.difficulty = zeros;
    snprintf(prog.backend, sizeof prog.backend, "%s", be->name);
    progress_set(&prog);

    while (!atomic_load_explicit(&g_stop, memory_order_relaxed)) {
        if (opts->max_tokens > 0 && tokens >= opts->max_tokens) break;
        if (opts->max_seconds > 0 && now_monotonic() - t_start >= opts->max_seconds) break;

        /* ---- 1. sync with the global chain head ---- */
        status_info st;
        char aerr[256];
        if (api_get_status(cfg->url, cfg->credential, &st, aerr, sizeof aerr) != 0) {
            if (atomic_load_explicit(&g_stop, memory_order_relaxed)) break;
            consecutive_failures++;
            if (consecutive_failures >= MAX_CONSECUTIVE_FAILURES) {
                snprintf(errbuf, errsz, "获取状态失败：%s", aerr);
                rc = -1;
                goto finish;
            }
            if (!opts->quiet) fprintf(stderr, "[mine] 获取状态失败：%s（稍后重试）\n", aerr);
            for (int k = 0; k < 20 && !atomic_load_explicit(&g_stop, memory_order_relaxed); k++)
                sleep_ms(100 * consecutive_failures);
            continue;
        }
        consecutive_failures = 0;

        /* ---- 2. prepare the round ---- */
        round_ctx ctx;
        memset(&ctx, 0, sizeof ctx);
        ctx.zeros = zeros;
        memcpy(ctx.prefix, st.latest_hash, 65);
        uint8_t prefix_block[SHA256_BLOCK_SIZE];
        for (int i = 0; i < 64; i++) prefix_block[i] = (uint8_t)st.latest_hash[i];
        sha256_midstate(prefix_block, ctx.midstate);
        /* random start spreads nonce spaces of different clients */
        atomic_init(&ctx.next_nonce, random_u64() & ~(uint64_t)(NONCE_CHUNK - 1));
        atomic_init(&ctx.cancel, 0);
        atomic_init(&ctx.found, 0);
        atomic_init(&ctx.tries, 0);

        int spawned = 0;
        for (int i = 0; i < workers; i++) {
            args[i].ctx = &ctx;
            args[i].backend = be;
            if (pthread_create(&tids[i], NULL, worker_main, &args[i]) != 0) break;
            spawned++;
        }
        if (spawned == 0) {
            snprintf(errbuf, errsz, "无法创建挖矿线程");
            rc = -1;
            goto finish;
        }

        snprintf(prog.prefix, sizeof prog.prefix, "%s", ctx.prefix);
        progress_set(&prog);

        /* ---- 3. wait for a candidate, a head change, or a stop ---- */
        double round_start = now_monotonic();
        double last_progress = round_start;
        double last_poll = round_start;
        double last_rate_t = round_start;
        uint64_t last_rate_tries = 0;
        double rate = 0.0;
        int head_changed = 0, budget_done = 0;

        for (;;) {
            if (atomic_load_explicit(&g_stop, memory_order_relaxed)) break;
            if (atomic_load_explicit(&ctx.found, memory_order_relaxed)) break;

            double now = now_monotonic();
            if (opts->max_seconds > 0 && now - t_start >= opts->max_seconds) {
                budget_done = 1;
                break;
            }
            uint64_t rtries = atomic_load_explicit(&ctx.tries, memory_order_relaxed);

            if (now - last_rate_t >= 0.5) {
                rate = (double)(rtries - last_rate_tries) / (now - last_rate_t);
                last_rate_t = now;
                last_rate_tries = rtries;
            } else if (last_rate_t == round_start) {
                /* first progress line before the first 0.5 s sample: average */
                double dt = now - round_start;
                rate = dt > 0.001 ? (double)rtries / dt : 0.0;
            }
            if (now - last_progress >= (live ? PROGRESS_INTERVAL : 1.0)) {
                last_progress = now;
                prog.tokens_mined = tokens;
                prog.tries = total_tries + rtries;
                prog.elapsed = now - t_start;
                prog.hashrate = rate;
                progress_set(&prog);

                if (live) {
                    char rate_s[32];
                    format_rate(rate, rate_s, sizeof rate_s);
                    fprintf(stderr,
                            "\r挖矿中 | %s | 线程 %d | 已尝试 %llu | 本轮 %.1fs | 本次代币 %lld\033[K",
                            rate_s, spawned, (unsigned long long)(total_tries + rtries),
                            now - round_start, tokens);
                    fflush(stderr);
                }
            }

            if (now - last_poll >= HEAD_POLL_INTERVAL) {
                last_poll = now;
                status_info st2;
                char perr[160];
                if (api_get_status(cfg->url, cfg->credential, &st2, perr, sizeof perr) == 0) {
                    if (strcmp(st2.latest_hash, ctx.prefix) != 0) {
                        head_changed = 1;
                        break;
                    }
                }
                /* A failed poll is not fatal: keep mining, a stale submit
                 * will be rejected and handled below. */
            }
            sleep_ms(50);
        }

        /* ---- 4. stop the workers of this round ---- */
        atomic_store_explicit(&ctx.cancel, 1, memory_order_relaxed);
        for (int i = 0; i < spawned; i++) pthread_join(tids[i], NULL);
        uint64_t rtries = atomic_load_explicit(&ctx.tries, memory_order_relaxed);
        total_tries += rtries;

        if (budget_done) break;
        if (atomic_load_explicit(&g_stop, memory_order_relaxed) &&
            !atomic_load_explicit(&ctx.found, memory_order_relaxed))
            break;
        if (head_changed) {
            restarts++;
            if (live) {
                fprintf(stderr, "\r\033[K");
                fflush(stderr);
            }
            if (!opts->quiet) fprintf(stderr, "[mine] 链头已变化，切换到新链头继续挖矿\n");
            continue;
        }
        if (!atomic_load_explicit(&ctx.found, memory_order_relaxed)) continue;

        /* ---- 5. re-verify locally, then submit ---- */
        char input[85];
        memcpy(input, ctx.found_input, sizeof input);
        uint8_t digest[SHA256_DIGEST_SIZE];
        sha256(input, 84, digest);
        if (strncmp(input, ctx.prefix, 64) != 0 || !sha256_meets_zeros(digest, zeros)) {
            submit_failures++;
            if (live) {
                fprintf(stderr, "\r\033[K");
                fflush(stderr);
            }
            if (!opts->quiet) fprintf(stderr, "[mine] 候选未通过本地校验，丢弃并重新开始\n");
            continue;
        }

        submit_result sr;
        char serr[256];
        if (api_submit_token(cfg->url, cfg->credential, input, &sr, serr, sizeof serr) == 0) {
            tokens++;
            progress_set(&prog);
            if (live) fprintf(stderr, "\r\033[K");
            if (g_json) {
                printf("{\"event\":\"token\",\"hash\":\"%s\",\"input\":\"%s\","
                       "\"token_count\":%lld,\"tries\":%llu,\"seconds\":%.3f}\n",
                       sr.hash, input, sr.count, (unsigned long long)rtries,
                       now_monotonic() - round_start);
                fflush(stdout);
            } else if (!opts->quiet) {
                printf("✔ 挖到代币 #%lld  hash=%s  (尝试 %llu 次, 用时 %.1fs)\n",
                       sr.count, sr.hash, (unsigned long long)rtries,
                       now_monotonic() - round_start);
                fflush(stdout);
            }
            if (live) fflush(stderr);
            continue; /* fetch fresh status (new head) and go again */
        }
        submit_failures++;
        if (live) fprintf(stderr, "\r\033[K");
        if (!opts->quiet) fprintf(stderr, "[mine] 提交被拒绝：%s（同步链头后重试）\n", serr);
        /* loop continues: the next get_status will resync the head */
    }

finish:
    stats->tokens_mined = tokens;
    stats->tries = total_tries;
    stats->elapsed = now_monotonic() - t_start;
    stats->restarts = restarts;
    stats->submit_failures = submit_failures;

    prog.running = 0;
    prog.tokens_mined = tokens;
    prog.tries = total_tries;
    prog.elapsed = stats->elapsed;
    progress_set(&prog);

    atomic_store_explicit(&g_running, 0, memory_order_relaxed);
    if (live) {
        fprintf(stderr, "\r\033[K");
        fflush(stderr);
    }
    free(args);
    free(tids);
    return rc;
}
