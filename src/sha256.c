/* sha256.c - portable SHA-256 and the mining primitives.
 *
 * The heavy lifting for mining lives here: the chain head is exactly one
 * 64-byte block, so its midstate is precomputed once and every nonce costs a
 * single compression call.
 */
#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const uint32_t sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static const uint32_t sha256_iv[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
};

#define ROTR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define CH(x, y, z) (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define BSIG0(x) (ROTR(x, 2) ^ ROTR(x, 13) ^ ROTR(x, 22))
#define BSIG1(x) (ROTR(x, 6) ^ ROTR(x, 11) ^ ROTR(x, 25))
#define SSIG0(x) (ROTR(x, 7) ^ ROTR(x, 18) ^ ((x) >> 3))
#define SSIG1(x) (ROTR(x, 17) ^ ROTR(x, 19) ^ ((x) >> 10))

static inline uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static inline void store_be64(uint8_t *p, uint64_t v) {
    for (int i = 7; i >= 0; i--) {
        p[i] = (uint8_t)v;
        v >>= 8;
    }
}

/* Eight rounds with the state variables rotated through the argument list;
 * after 8 rounds the roles are back in place. */
#define ROUND(a, b, c, d, e, f, g, h, i)                                    \
    do {                                                                    \
        uint32_t t1_ = (h) + BSIG1(e) + CH(e, f, g) + sha256_k[i] + w[i];   \
        uint32_t t2_ = BSIG0(a) + MAJ(a, b, c);                             \
        (d) += t1_;                                                         \
        (h) = t1_ + t2_;                                                    \
    } while (0)

void sha256_compress_c(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    int i;
    for (i = 0; i < 16; i++) w[i] = load_be32(block + 4 * i);
    for (i = 16; i < 64; i++)
        w[i] = w[i - 16] + SSIG0(w[i - 15]) + w[i - 7] + SSIG1(w[i - 2]);

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (i = 0; i < 64; i += 8) {
        ROUND(a, b, c, d, e, f, g, h, i + 0);
        ROUND(h, a, b, c, d, e, f, g, i + 1);
        ROUND(g, h, a, b, c, d, e, f, i + 2);
        ROUND(f, g, h, a, b, c, d, e, i + 3);
        ROUND(e, f, g, h, a, b, c, d, i + 4);
        ROUND(d, e, f, g, h, a, b, c, i + 5);
        ROUND(c, d, e, f, g, h, a, b, i + 6);
        ROUND(b, c, d, e, f, g, h, a, i + 7);
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

/* ---- streaming API ---------------------------------------------------- */

void sha256_init(sha256_ctx *ctx) {
    memcpy(ctx->state, sha256_iv, sizeof ctx->state);
    ctx->total_len = 0;
    ctx->buf_len = 0;
}

void sha256_update(sha256_ctx *ctx, const void *data, size_t len) {
    const uint8_t *p = data;
    ctx->total_len += len;
    if (ctx->buf_len > 0) {
        size_t take = SHA256_BLOCK_SIZE - ctx->buf_len;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->buf_len, p, take);
        ctx->buf_len += take;
        p += take;
        len -= take;
        if (ctx->buf_len == SHA256_BLOCK_SIZE) {
            sha256_compress_c(ctx->state, ctx->buf);
            ctx->buf_len = 0;
        }
    }
    while (len >= SHA256_BLOCK_SIZE) {
        sha256_compress_c(ctx->state, p);
        p += SHA256_BLOCK_SIZE;
        len -= SHA256_BLOCK_SIZE;
    }
    if (len > 0) {
        memcpy(ctx->buf, p, len);
        ctx->buf_len = len;
    }
}

void sha256_final(sha256_ctx *ctx, uint8_t out[SHA256_DIGEST_SIZE]) {
    uint64_t bits = ctx->total_len * 8;
    uint8_t pad[SHA256_BLOCK_SIZE];
    size_t padlen = (ctx->buf_len < 56) ? (56 - ctx->buf_len) : (120 - ctx->buf_len);
    memset(pad, 0, sizeof pad);
    pad[0] = 0x80;
    sha256_update(ctx, pad, padlen);
    uint8_t lenbe[8];
    store_be64(lenbe, bits);
    sha256_update(ctx, lenbe, 8);
    for (int i = 0; i < 8; i++) store_be32(out + 4 * i, ctx->state[i]);
}

void sha256(const void *data, size_t len, uint8_t out[SHA256_DIGEST_SIZE]) {
    sha256_ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}

void sha256_hex(const void *data, size_t len, char out_hex[65]) {
    static const char hex[] = "0123456789abcdef";
    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256(data, len, digest);
    for (int i = 0; i < SHA256_DIGEST_SIZE; i++) {
        out_hex[2 * i] = hex[digest[i] >> 4];
        out_hex[2 * i + 1] = hex[digest[i] & 0x0F];
    }
    out_hex[64] = '\0';
}

/* ---- mining primitives ------------------------------------------------ */

void sha256_midstate(const uint8_t prefix_block[SHA256_BLOCK_SIZE], uint32_t midstate[8]) {
    memcpy(midstate, sha256_iv, sizeof sha256_iv);
    sha256_compress_c(midstate, prefix_block);
}

void sha256_nonce_template(uint8_t block[SHA256_BLOCK_SIZE]) {
    memset(block, 0, SHA256_BLOCK_SIZE);
    block[20] = 0x80; /* 20 nonce bytes, then the padding marker */
    /* total message length: 64 + 20 = 84 bytes = 672 bits = 0x2A0 */
    block[62] = 0x02;
    block[63] = 0xA0;
}

void sha256_nonce_set(uint8_t block[SHA256_BLOCK_SIZE], const char nonce[20]) {
    memcpy(block, nonce, 20);
}

int sha256_words_meet(const uint32_t state[8], int zeros) {
    if (zeros <= 0) return 1;
    if (zeros > 64) return 0;
    int i = 0;
    while (zeros >= 8) {
        if (state[i] != 0) return 0;
        i++;
        zeros -= 8;
    }
    if (zeros > 0) return state[i] < (1u << (32 - 4 * zeros));
    return 1;
}

void sha256_words_to_bytes(const uint32_t state[8], uint8_t out[SHA256_DIGEST_SIZE]) {
    for (int i = 0; i < 8; i++) store_be32(out + 4 * i, state[i]);
}

int sha256_count_leading_zeros(const uint8_t hash[SHA256_DIGEST_SIZE]) {
    int n = 0;
    for (int i = 0; i < SHA256_DIGEST_SIZE; i++) {
        uint8_t b = hash[i];
        if (b == 0) {
            n += 2;
            continue;
        }
        if (b < 0x10) n += 1;
        break;
    }
    return n;
}

int sha256_meets_zeros(const uint8_t hash[SHA256_DIGEST_SIZE], int zeros) {
    return sha256_count_leading_zeros(hash) >= zeros;
}

int sha256_verify_pow(const char *input, int zeros) {
    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256(input, strlen(input), digest);
    return sha256_meets_zeros(digest, zeros) ? 1 : 0;
}

/* ---- backend dispatch ------------------------------------------------- */

static int sha256_check_c(const uint32_t midstate[8], const uint8_t block[SHA256_BLOCK_SIZE],
                          int zeros, uint8_t out[SHA256_DIGEST_SIZE]) {
    uint32_t state[8];
    memcpy(state, midstate, sizeof state);
    sha256_compress_c(state, block);
    if (out) sha256_words_to_bytes(state, out);
    return sha256_words_meet(state, zeros);
}

static const sha256_backend backend_portable = {
    "portable", sha256_compress_c, sha256_check_c
};

const sha256_backend *sha256_backend_select(void) {
    static const sha256_backend *selected = NULL;
    if (selected) return selected;

    const char *force = getenv("ALTZIN_SHA256_BACKEND");
    if (force && (strcmp(force, "portable") == 0 || strcmp(force, "c") == 0)) {
        selected = &backend_portable;
        return selected;
    }

    const sha256_backend *hw = NULL;
#if !defined(ALTZIN_NO_HW_BACKEND)
#if defined(__aarch64__) || defined(__arm__)
#if !defined(ALTZIN_ARM_BACKEND_NAME)
#if defined(__aarch64__)
#define ALTZIN_ARM_BACKEND_NAME "armv8-sha2"
#else
#define ALTZIN_ARM_BACKEND_NAME "armv7-sha2"
#endif
#endif
    static const sha256_backend backend_arm = {
        ALTZIN_ARM_BACKEND_NAME, sha256_compress_arm_neon, sha256_check_arm_neon
    };
    if (sha256_arm_neon_available()) hw = &backend_arm;
#elif defined(__x86_64__) || defined(__i386__)
    static const sha256_backend backend_x86 = {
        "sha-ni", sha256_compress_x86_shani, sha256_check_x86_shani
    };
    if (sha256_x86_shani_available()) hw = &backend_x86;
#endif
#endif /* !ALTZIN_NO_HW_BACKEND */
    selected = hw ? hw : &backend_portable;
    return selected;
}
