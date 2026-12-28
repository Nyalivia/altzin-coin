/* http.c - HTTPS POST client on libcurl: per-thread handles, keep-alive,
 * timeouts and retry with exponential backoff for transient failures. */
#include "http.h"
#include "coin.h"
#include "util.h"

#include <curl/curl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HTTP_MAX_RESPONSE (4u * 1024u * 1024u)
#define HTTP_CONNECT_TIMEOUT 10L
#define HTTP_TOTAL_TIMEOUT 30L

typedef struct resp_buf {
    char *data;
    size_t len;
    size_t cap;
    int overflow;
} resp_buf;

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    resp_buf *rb = userdata;
    size_t n = size * nmemb;
    if (n > HTTP_MAX_RESPONSE || rb->len + n > HTTP_MAX_RESPONSE) {
        rb->overflow = 1;
        return 0;
    }
    if (rb->len + n + 1 > rb->cap) {
        size_t cap = rb->cap ? rb->cap : 1024;
        while (cap < rb->len + n + 1) cap *= 2;
        rb->data = xrealloc(rb->data, cap);
        rb->cap = cap;
    }
    memcpy(rb->data + rb->len, ptr, n);
    rb->len += n;
    rb->data[rb->len] = '\0';
    return n;
}

/* One easy handle per thread (handles and their connection caches must not
 * be shared).  Worker threads exit together with their handle. */
static pthread_key_t g_curl_key;
static pthread_once_t g_key_once = PTHREAD_ONCE_INIT;

static void curl_key_dtor(void *p) { curl_easy_cleanup((CURL *)p); }
static void make_key(void) { pthread_key_create(&g_curl_key, curl_key_dtor); }

static CURL *thread_curl(void) {
    pthread_once(&g_key_once, make_key);
    CURL *h = pthread_getspecific(g_curl_key);
    if (!h) {
        h = curl_easy_init();
        if (!h) return NULL;
        pthread_setspecific(g_curl_key, h);
    }
    return h;
}

int http_global_init(char *errbuf, size_t errsz) {
    CURLcode rc = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (rc != CURLE_OK) {
        if (errbuf && errsz)
            snprintf(errbuf, errsz, "无法初始化 libcurl：%s", curl_easy_strerror(rc));
        return -1;
    }
    return 0;
}

void http_global_cleanup(void) {
    /* curl_global_cleanup() must not run while easy handles still exist
     * (the main thread's handle lives until exit), and the OS reclaims
     * everything on exit anyway, so there is nothing to do here. */
}

int http_post_form(const char *url, const char *body, int retries,
                   char **resp_body, int *http_code, char *errbuf, size_t errsz) {
    if (resp_body) *resp_body = NULL;
    if (http_code) *http_code = 0;
    if (!errbuf || errsz == 0) return -1;
    errbuf[0] = '\0';

    CURL *h = thread_curl();
    if (!h) {
        snprintf(errbuf, errsz, "无法初始化 HTTP 客户端");
        return -1;
    }
    if (retries < 0) retries = 0;
    if (retries > 10) retries = 10;

    size_t body_len = strlen(body);
    for (int attempt = 0;; attempt++) {
        resp_buf rb;
        memset(&rb, 0, sizeof rb);
        char curl_err[CURL_ERROR_SIZE];
        curl_err[0] = '\0';

        struct curl_slist *hdrs = NULL;
        hdrs = curl_slist_append(hdrs, "Content-Type: application/x-www-form-urlencoded");
        hdrs = curl_slist_append(hdrs, "Accept: application/json, text/html");
        hdrs = curl_slist_append(hdrs, "Expect:"); /* no 100-continue round trip */

        curl_easy_reset(h); /* keeps the connection cache (keep-alive) */
        curl_easy_setopt(h, CURLOPT_URL, url);
        curl_easy_setopt(h, CURLOPT_POST, 1L);
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, body);
        curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)body_len);
        curl_easy_setopt(h, CURLOPT_HTTPHEADER, hdrs);
        curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, write_cb);
        curl_easy_setopt(h, CURLOPT_WRITEDATA, &rb);
        curl_easy_setopt(h, CURLOPT_ERRORBUFFER, curl_err);
        curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, HTTP_CONNECT_TIMEOUT);
        curl_easy_setopt(h, CURLOPT_TIMEOUT, HTTP_TOTAL_TIMEOUT);
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 15L);
        curl_easy_setopt(h, CURLOPT_TCP_KEEPALIVE, 1L);
        curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(h, CURLOPT_USERAGENT, "altzin-coin/" ALTZIN_VERSION);
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "http,https");
#else
        curl_easy_setopt(h, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
        curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);

        CURLcode rc = curl_easy_perform(h);
        long code = 0;
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
        curl_slist_free_all(hdrs);

        if (rc == CURLE_OK && code >= 200 && code < 300) {
            if (http_code) *http_code = (int)code;
            if (!rb.data) rb.data = xstrdup("");
            if (resp_body)
                *resp_body = rb.data;
            else
                free(rb.data);
            return 0;
        }

        int transient = (rc != CURLE_OK) || code == 429 || code >= 500;
        if (rc != CURLE_OK && rb.overflow) transient = 0; /* not worth retrying */
        if (!transient || attempt >= retries) {
            if (rc != CURLE_OK) {
                if (rb.overflow)
                    snprintf(errbuf, errsz, "服务器响应过大");
                else
                    snprintf(errbuf, errsz, "网络错误：%s",
                             curl_err[0] ? curl_err : curl_easy_strerror(rc));
            } else {
                snprintf(errbuf, errsz, "HTTP 错误：%ld", code);
            }
            free(rb.data);
            return -1;
        }

        if (g_verbose) {
            if (rc != CURLE_OK)
                fprintf(stderr, "[http] 暂时性失败（%s），重试 %d/%d\n",
                        curl_err[0] ? curl_err : curl_easy_strerror(rc), attempt + 1, retries);
            else
                fprintf(stderr, "[http] 暂时性失败（HTTP %ld），重试 %d/%d\n", code, attempt + 1, retries);
        }
        free(rb.data);

        int delay = 300 << (attempt > 4 ? 4 : attempt);
        if (delay > 5000) delay = 5000;
        delay += (int)(random_u64() % 200); /* jitter against thundering herds */
        sleep_ms(delay);
    }
}
