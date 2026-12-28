/* coin.h - program-wide constants, configuration and global options. */
#ifndef ALTZIN_COIN_H
#define ALTZIN_COIN_H

#include <stddef.h>

#define ALTZIN_VERSION "1.0.0"
#define ALTZIN_DEFAULT_URL "https://www.altzin.com/coin/index.php"
#define ALTZIN_DEFAULT_DIFFICULTY 6
#define ALTZIN_MAX_USERNAME 64
#define ALTZIN_MAX_CREDENTIAL 128
#define ALTZIN_HASH_HEX_LEN 64

typedef struct config {
    char url[256];
    char credential[ALTZIN_MAX_CREDENTIAL]; /* secret token, may be empty */
    char username[ALTZIN_MAX_USERNAME];     /* informational cache */
    int workers;    /* mining threads; 0 = auto */
    int difficulty; /* required leading hex zeros of the PoW digest */
    int retries;    /* extra attempts on transient network failures */
} config_t;

void config_set_defaults(config_t *cfg);

/* Default config path: $ALTZIN_COIN_CONFIG, else
 * $XDG_CONFIG_HOME/altzin-coin/config, else ~/.config/altzin-coin/config. */
int config_default_path(char *buf, size_t bufsz);

/* Returns 0 on success (a missing file just leaves the defaults in place). */
int config_load(config_t *cfg, const char *path);
int config_save(const config_t *cfg, const char *path);

/* Process-wide options set from command line flags. */
extern int g_json;    /* machine readable output where supported */
extern int g_quiet;   /* suppress non-essential output */
extern int g_verbose; /* diagnostics on stderr */

#endif /* ALTZIN_COIN_H */
