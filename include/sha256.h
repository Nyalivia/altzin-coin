/* sha256.h - SHA-256 plus the proof-of-work mining primitives.
 *
 * The mining search works on a fixed 84-byte message:
 *
 *     <64 hex chars of the previous chain head> <20 decimal digits nonce>
 *
 * The prefix is exactly one SHA-256 block, so its compression state (the
 * "midstate") is computed once per chain head.  Every nonce then needs a
 * single compression call for the 44-byte padded second block only.
 *
 * Backends: portable C everywhere, ARMv8/ARMv9 SHA-2 crypto instructions on
 * AArch64, the optional ARMv8 crypto extensions on ARMv7, Intel SHA
 * extensions (SHA-NI) on x86/x86_64.  The fastest one present is selected at
 * run time, so one binary runs on every CPU of an architecture family.
 */
#ifndef ALTZIN_SHA256_H
#define ALTZIN_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define SHA256_DIGEST_SIZE 32
#define SHA256_BLOCK_SIZE 64

/* Shared round constants (also used by the assembly-level backends). */
extern const uint32_t sha256_k[64];

typedef struct sha256_ctx {
    uint32_t state[8];
    uint64_t total_len; /* bytes fed so far */
    uint8_t buf[SHA256_BLOCK_SIZE];
    size_t buf_len;
} sha256_ctx;

void sha256_init(sha256_ctx *ctx);
void sha256_update(sha256_ctx *ctx, const void *data, size_t len);
void sha256_final(sha256_ctx *ctx, uint8_t out[SHA256_DIGEST_SIZE]);

void sha256(const void *data, size_t len, uint8_t out[SHA256_DIGEST_SIZE]);
void sha256_hex(const void *data, size_t len, char out_hex[65]);

/* ---- mining primitives ------------------------------------------------ */

/* Portable single-block compression: state <- state + compress(state, block).
 * `state` holds the 8 digest words as host integers. */
void sha256_compress_c(uint32_t state[8], const uint8_t block[SHA256_BLOCK_SIZE]);

/* Midstate after compressing the 64-byte prefix block from the SHA-256 IV. */
void sha256_midstate(const uint8_t prefix_block[SHA256_BLOCK_SIZE], uint32_t midstate[8]);

/* Fill the constant part of the 20-digit-nonce second block (0x80 marker,
 * zero padding and the 84-byte length).  Call once, then fill bytes 0..19
 * with the nonce before each hash. */
void sha256_nonce_template(uint8_t block[SHA256_BLOCK_SIZE]);

/* First 20 bytes of `block` are overwritten with the nonce digits. */
void sha256_nonce_set(uint8_t block[SHA256_BLOCK_SIZE], const char nonce[20]);

/* Does the digest value (given as words) / byte string have at least `zeros`
 * leading zero hex digits? */
int sha256_words_meet(const uint32_t state[8], int zeros);
int sha256_meets_zeros(const uint8_t hash[SHA256_DIGEST_SIZE], int zeros);
int sha256_count_leading_zeros(const uint8_t hash[SHA256_DIGEST_SIZE]);

/* Big-endian digest bytes <-> host-order words. */
void sha256_words_to_bytes(const uint32_t state[8], uint8_t out[SHA256_DIGEST_SIZE]);

/* Full verification of a PoW input string (any length). */
int sha256_verify_pow(const char *input, int zeros);

/* ---- backend dispatch ------------------------------------------------- */

typedef struct sha256_backend {
    const char *name;
    void (*compress)(uint32_t state[8], const uint8_t block[SHA256_BLOCK_SIZE]);
    int (*check)(const uint32_t midstate[8], const uint8_t block[SHA256_BLOCK_SIZE],
                 int zeros, uint8_t out[SHA256_DIGEST_SIZE]);
} sha256_backend;

/* Fastest backend for this CPU (cached).  ALTZIN_SHA256_BACKEND=portable
 * forces the portable implementation, which is useful for testing. */
const sha256_backend *sha256_backend_select(void);

/* Per-architecture backend symbols (defined in src/sha256_*.c). */
#if defined(__aarch64__) || defined(__arm__)
int sha256_arm_neon_available(void);
void sha256_compress_arm_neon(uint32_t state[8], const uint8_t block[SHA256_BLOCK_SIZE]);
int sha256_check_arm_neon(const uint32_t midstate[8], const uint8_t block[SHA256_BLOCK_SIZE],
                          int zeros, uint8_t out[SHA256_DIGEST_SIZE]);
#endif
#if defined(__x86_64__) || defined(__i386__)
int sha256_x86_shani_available(void);
void sha256_compress_x86_shani(uint32_t state[8], const uint8_t block[SHA256_BLOCK_SIZE]);
int sha256_check_x86_shani(const uint32_t midstate[8], const uint8_t block[SHA256_BLOCK_SIZE],
                           int zeros, uint8_t out[SHA256_DIGEST_SIZE]);
#endif

#endif /* ALTZIN_SHA256_H */
