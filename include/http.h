/* http.h - minimal HTTPS client (libcurl) with retry and keep-alive. */
#ifndef ALTZIN_HTTP_H
#define ALTZIN_HTTP_H

#include <stddef.h>

/* One-time process init / cleanup.  Returns 0 on success. */
int http_global_init(char *errbuf, size_t errsz);
void http_global_cleanup(void);

/* POST an application/x-www-form-urlencoded body.
 *
 * `retries` is the number of extra attempts after a transient failure
 * (transport error, HTTP 429 or 5xx); retries use exponential backoff with
 * jitter.  Connections are kept alive and reused per thread.
 *
 * On HTTP 2xx: returns 0, *resp_body receives a malloc'ed NUL-terminated
 * body (caller frees) and *http_code (may be NULL) the status code.
 * On failure: returns -1 and fills errbuf.  *http_code is then 0 when no
 * HTTP response was received. */
int http_post_form(const char *url, const char *body, int retries,
                   char **resp_body, int *http_code, char *errbuf, size_t errsz);

#endif /* ALTZIN_HTTP_H */
