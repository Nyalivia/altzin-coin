/* api.h - typed wrappers around the altzin.com coin endpoints.
 *
 * Every function returns 0 on success.  On failure it returns -1 and writes a
 * human-readable message (server message quoted verbatim when there is one)
 * to errbuf.
 */
#ifndef ALTZIN_API_H
#define ALTZIN_API_H

#include <stddef.h>

typedef struct status_info {
    char username[64];
    long long token_count;
    char latest_hash[65];
} status_info;

typedef struct submit_result {
    char hash[65];
    char latest_hash[65];
    long long count; /* token count after the submission */
} submit_result;

typedef struct transfer_result {
    long long moved;
    long long from_count;
    long long to_count;
} transfer_result;

/* Number of extra attempts for transient network failures (default 4). */
void api_set_retries(int retries);

int api_get_status(const char *url, const char *credential,
                   status_info *out, char *errbuf, size_t errsz);

int api_submit_token(const char *url, const char *credential, const char *input,
                     submit_result *out, char *errbuf, size_t errsz);

int api_transfer(const char *url, const char *credential,
                 const char *target_username, long long count,
                 transfer_result *out, char *errbuf, size_t errsz);

/* Creates a fresh account.  Outputs the server-generated username and the
 * secret credential. */
int api_create_account(const char *url,
                       char *username, size_t username_sz,
                       char *credential, size_t credential_sz,
                       char *errbuf, size_t errsz);

#endif /* ALTZIN_API_H */
