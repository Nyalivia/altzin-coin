/* api.c - typed wrappers around the altzin.com coin endpoints.
 *
 * Wire protocol (as used by the site's own JavaScript):
 *   POST index.php  (application/x-www-form-urlencoded)
 *   api=create_account                       -> HTML with username/password
 *   api=get_status&ajax=1&credential=C       -> {"ok":..,"username":..,"token_count":..,"latest_hash":..}
 *   api=submit_token&ajax=1&credential=C&input=X
 *                                            -> {"ok":true,"hash":..,"count":..,"latest_hash":..}
 *   api=transfer&ajax=1&credential=C&target_username=U&count=N
 *                                            -> {"ok":true,"moved":[..],"from_count":..,"to_count":..}
 *   errors come back as {"error":"..."}
 */
#include "api.h"
#include "coin.h"
#include "http.h"
#include "json.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_api_retries = 4;

void api_set_retries(int retries) {
    if (retries < 0) retries = 0;
    if (retries > 10) retries = 10;
    g_api_retries = retries;
}

static void append_param(char *body, size_t *len, size_t cap, const char *key, const char *val) {
    size_t kl = strlen(key);
    if (*len) body[(*len)++] = '&';
    memcpy(body + *len, key, kl);
    *len += kl;
    body[(*len)++] = '=';
    size_t enc = url_encode(body + *len, cap - *len, val);
    if (enc == (size_t)-1) {
        /* Capacity was sized for the worst case, so this cannot happen. */
        body[*len] = '\0';
        return;
    }
    *len += enc;
    body[*len] = '\0';
}

static size_t calc_body_cap(const char *api, const char *credential,
                            const char *const *keys, const char *const *vals, size_t n) {
    size_t cap = 64 + strlen(api) * 3 + 24;
    if (credential) cap += strlen(credential) * 3 + 24;
    for (size_t i = 0; i < n; i++)
        cap += strlen(keys[i]) + strlen(vals[i]) * 3 + 8;
    return cap;
}

/* POSTs one API call and returns the parsed JSON object. */
static int api_post(const char *url, const char *credential, const char *api,
                    const char *const *keys, const char *const *vals, size_t n,
                    json_value **out_json, char *errbuf, size_t errsz) {
    *out_json = NULL;
    size_t cap = calc_body_cap(api, credential, keys, vals, n);
    char *body = xmalloc(cap);
    size_t len = 0;
    body[0] = '\0';
    append_param(body, &len, cap, "api", api);
    append_param(body, &len, cap, "ajax", "1");
    if (credential && *credential) append_param(body, &len, cap, "credential", credential);
    for (size_t i = 0; i < n; i++) append_param(body, &len, cap, keys[i], vals[i]);

    char *resp = NULL;
    int http_code = 0;
    char http_err[256];
    int rc = http_post_form(url, body, g_api_retries, &resp, &http_code, http_err, sizeof http_err);
    free(body);
    if (rc != 0) {
        snprintf(errbuf, errsz, "%s", http_err);
        return -1;
    }

    char jerr[128];
    json_value *root = json_parse(resp, strlen(resp), jerr, sizeof jerr);
    if (!root || json_type_of(root) != JSON_OBJECT) {
        char snip[160];
        size_t sl = strlen(resp);
        if (sl >= sizeof snip) sl = sizeof snip - 1;
        for (size_t i = 0; i < sl; i++) {
            char c = resp[i];
            snip[i] = (c == '\r' || c == '\n' || c == '\t') ? ' ' : c;
        }
        snip[sl] = '\0';
        snprintf(errbuf, errsz, "服务器响应无法解析（HTTP %d）：%s", http_code,
                 root ? "响应不是 JSON 对象" : jerr);
        if (snip[0]) {
            size_t l = strlen(errbuf);
            snprintf(errbuf + l, errsz - l, " [%.120s]", snip);
        }
        json_free(root);
        free(resp);
        return -1;
    }
    free(resp);
    *out_json = root;
    return 0;
}

/* Returns 0 when the response is {"ok":true,...}; otherwise fills errbuf with
 * the server's own error message. */
static int check_ok(const json_value *root, char *errbuf, size_t errsz) {
    const char *err = json_object_string(root, "error");
    if (err && *err) {
        snprintf(errbuf, errsz, "%s", err);
        return -1;
    }
    if (!json_object_is_true(root, "ok")) {
        snprintf(errbuf, errsz, "服务器未返回成功状态");
        return -1;
    }
    return 0;
}

static void lower_copy(char *dst, size_t dstsz, const char *src) {
    size_t i = 0;
    for (; src[i] && i + 1 < dstsz; i++) {
        char c = src[i];
        dst[i] = (c >= 'A' && c <= 'F') ? (char)(c - 'A' + 'a') : c;
    }
    dst[i] = '\0';
}

int api_get_status(const char *url, const char *credential,
                   status_info *out, char *errbuf, size_t errsz) {
    json_value *root = NULL;
    if (api_post(url, credential, "get_status", NULL, NULL, 0, &root, errbuf, errsz) != 0)
        return -1;
    if (check_ok(root, errbuf, errsz) != 0) {
        json_free(root);
        return -1;
    }
    const char *username = json_object_string(root, "username");
    const char *hash = json_object_string(root, "latest_hash");
    int64_t count = 0;
    int rc = -1;
    if (!username || !hash || !is_hex64(hash) ||
        json_object_int64(root, "token_count", &count) != 0) {
        snprintf(errbuf, errsz, "状态响应缺少必要字段");
        goto done;
    }
    memset(out, 0, sizeof *out);
    snprintf(out->username, sizeof out->username, "%s", username);
    out->token_count = (long long)count;
    lower_copy(out->latest_hash, sizeof out->latest_hash, hash);
    rc = 0;
done:
    json_free(root);
    return rc;
}

int api_submit_token(const char *url, const char *credential, const char *input,
                     submit_result *out, char *errbuf, size_t errsz) {
    const char *keys[] = {"input"};
    const char *vals[] = {input};
    json_value *root = NULL;
    if (api_post(url, credential, "submit_token", keys, vals, 1, &root, errbuf, errsz) != 0)
        return -1;
    if (check_ok(root, errbuf, errsz) != 0) {
        json_free(root);
        return -1;
    }
    const char *hash = json_object_string(root, "hash");
    const char *latest = json_object_string(root, "latest_hash");
    if (!latest || !*latest) latest = hash;
    if (!hash || !is_hex64(hash) || !latest || !is_hex64(latest)) {
        snprintf(errbuf, errsz, "提交响应格式异常");
        json_free(root);
        return -1;
    }
    memset(out, 0, sizeof *out);
    lower_copy(out->hash, sizeof out->hash, hash);
    lower_copy(out->latest_hash, sizeof out->latest_hash, latest);
    int64_t count = -1;
    json_object_int64(root, "count", &count);
    out->count = (long long)count;
    json_free(root);
    return 0;
}

int api_transfer(const char *url, const char *credential,
                 const char *target_username, long long count,
                 transfer_result *out, char *errbuf, size_t errsz) {
    char count_str[32];
    snprintf(count_str, sizeof count_str, "%lld", count);
    const char *keys[] = {"target_username", "count"};
    const char *vals[] = {target_username, count_str};
    json_value *root = NULL;
    if (api_post(url, credential, "transfer", keys, vals, 2, &root, errbuf, errsz) != 0)
        return -1;
    if (check_ok(root, errbuf, errsz) != 0) {
        json_free(root);
        return -1;
    }
    memset(out, 0, sizeof *out);
    const json_value *moved = json_object_get(root, "moved");
    out->moved = (long long)json_array_len(moved);
    if (out->moved == 0) out->moved = count;
    int64_t v = 0;
    out->from_count = json_object_int64(root, "from_count", &v) == 0 ? (long long)v : -1;
    out->to_count = json_object_int64(root, "to_count", &v) == 0 ? (long long)v : -1;
    json_free(root);
    return 0;
}

/* Finds "<label> ... <strong>value</strong>" in the HTML account page. */
static int extract_strong_after(const char *html, const char *label,
                                char *out, size_t outsz) {
    const char *p = strstr(html, label);
    if (!p) return -1;
    p += strlen(label);
    const char *open = strstr(p, "<strong>");
    if (!open || open - p > 32) return -1;
    open += 8;
    const char *close = strstr(open, "</strong>");
    if (!close) return -1;
    size_t len = (size_t)(close - open);
    if (len == 0 || len >= outsz) return -1;
    memcpy(out, open, len);
    out[len] = '\0';
    str_trim(out);
    return out[0] ? 0 : -1;
}

int api_create_account(const char *url,
                       char *username, size_t username_sz,
                       char *credential, size_t credential_sz,
                       char *errbuf, size_t errsz) {
    char *resp = NULL;
    int http_code = 0;
    char http_err[256];
    if (http_post_form(url, "api=create_account&ajax=1", g_api_retries, &resp, &http_code,
                       http_err, sizeof http_err) != 0) {
        snprintf(errbuf, errsz, "%s", http_err);
        return -1;
    }
    int rc = -1;
    if (extract_strong_after(resp, "用户名：", username, username_sz) == 0 &&
        extract_strong_after(resp, "密码：", credential, credential_sz) == 0 &&
        validate_username(username) && validate_credential(credential)) {
        rc = 0;
    } else {
        char snip[121];
        size_t sl = strlen(resp);
        if (sl > 120) sl = 120;
        for (size_t i = 0; i < sl; i++) {
            char c = resp[i];
            snip[i] = (c == '\r' || c == '\n' || c == '\t') ? ' ' : c;
        }
        snip[sl] = '\0';
        snprintf(errbuf, errsz, "创建账户失败：无法解析服务器响应%s%s",
                 sl ? "：" : "", snip);
    }
    free(resp);
    return rc;
}
