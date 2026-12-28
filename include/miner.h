/* miner.h - multi-threaded proof-of-work mining loop. */
#ifndef ALTZIN_MINER_H
#define ALTZIN_MINER_H

#include <stddef.h>
#include <stdint.h>

#include "coin.h"

typedef struct miner_opts {
    int workers;          /* mining threads; 0 = config/auto */
    long long max_tokens; /* stop after this many tokens (0 = unlimited) */
    double max_seconds;   /* stop after this many seconds (0 = unlimited) */
    int quiet;            /* no progress output */
    int live_progress;    /* draw a live status line (foreground TTY) */
} miner_opts;

typedef struct miner_stats {
    long long tokens_mined; /* tokens found and accepted in this run */
    uint64_t tries;         /* hash attempts in this run */
    double elapsed;         /* wall time of the run in seconds */
    int restarts;           /* times the chain head moved under us */
    int submit_failures;    /* submissions rejected (stale head etc.) */
} miner_stats;

/* Live snapshot of the running miner for "mine status" style output. */
typedef struct miner_progress {
    int running;
    int workers;
    long long tokens_mined;
    uint64_t tries;
    double elapsed;
    double hashrate;    /* hashes per second */
    int difficulty;
    char prefix[65];    /* chain head being mined */
    char backend[32];   /* backend name */
} miner_progress;

/* Runs the mining loop in the calling thread until stopped, max_tokens or
 * max_seconds is reached.  Returns 0 on a clean stop and -1 on a fatal
 * error (errbuf filled).  SIGINT/SIGTERM trigger a clean stop only if the
 * caller's signal handler calls miner_request_stop(). */
int miner_run(const config_t *cfg, const miner_opts *opts,
              miner_stats *stats, char *errbuf, size_t errsz);

/* Async-signal-safe: asks any running miner to stop. */
void miner_request_stop(void);

/* Clears a previous stop request.  Call before starting a new miner_run()
 * (miner_run itself no longer resets the flag: a stop issued right after
 * the mining thread was created must not be lost to a startup race). */
void miner_reset_stop(void);

/* True while a miner_run() is in progress. */
int miner_is_running(void);

/* Fills *out with a consistent snapshot (zeroed when not running). */
void miner_get_progress(miner_progress *out);

#endif /* ALTZIN_MINER_H */
