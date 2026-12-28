/* util.h - small POSIX helpers shared across the client. */
#ifndef ALTZIN_UTIL_H
#define ALTZIN_UTIL_H

#include <stddef.h>
#include <stdint.h>

/* Allocation wrappers: abort on out-of-memory (a CLI cannot continue). */
void *xmalloc(size_t n);
void *xcalloc(size_t count, size_t size);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);

/* Strict parsers: the whole string must be a valid number, no spaces. */
int parse_u64_strict(const char *s, uint64_t *out);
int parse_int_strict(const char *s, long *out);

/* Usernames are server generated [A-Za-z0-9]; credentials likewise.  Both
 * are accepted as printable, non-space ASCII of bounded length. */
int validate_username(const char *s);
int validate_credential(const char *s);
int is_hex64(const char *s);

/* Percent-encode src for application/x-www-form-urlencoded.
 * Returns encoded length (excluding NUL) or (size_t)-1 if dst is too small. */
size_t url_encode(char *dst, size_t dstsz, const char *src);

/* mkdir -p (mode applied to newly created components). */
int mkdir_p(const char *path, int mode);

/* Write a file atomically: temp file in the same directory, fchmod, fsync,
 * rename.  Never leaves a partially written file behind. */
int write_file_atomic(const char *path, const char *data, size_t len, int mode);

/* Read the whole file into a malloc'ed NUL-terminated buffer (NULL on error). */
char *read_file_all(const char *path, size_t *len_out);

/* Monotonic clock in seconds (never jumps backwards). */
double now_monotonic(void);

/* Sleep for ms milliseconds, restarting on EINTR (unless interrupted). */
void sleep_ms(int ms);

/* Random 64-bit value (getrandom with a clock/pid fallback). */
uint64_t random_u64(void);

/* Number of usable CPUs (>= 1). */
int default_worker_count(void);

/* Format v as exactly 20 decimal digits + NUL (fits any uint64_t).
 * Fixed width keeps the mining block layout constant between iterations. */
void format_nonce20(char out[21], uint64_t v);

/* Strip leading/trailing ASCII whitespace in place; returns s. */
char *str_trim(char *s);

/* Split a line into whitespace separated arguments honouring "double" and
 * 'single' quotes.  Modifies line in place.  Returns argument count. */
int split_args(char *line, char **argv, int maxargs);

#endif /* ALTZIN_UTIL_H */
