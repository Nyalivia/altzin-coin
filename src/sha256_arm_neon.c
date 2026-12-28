/* sha256_arm_neon.c - SHA-256 compression with the ARMv8 SHA-2 instructions.
 *
 * One source serves two targets:
 *   - AArch64 (ARMv8-A / ARMv9-A), compiled with -march=armv8-a+crypto
 *     (or -march=armv9-a, where the extension is mandatory).
 *   - ARMv7-A with the optional ARMv8 crypto extension (Cortex-A7/A15/A53
 *     variants that implement it), compiled with -mfpu=crypto-neon-fp-armv8.
 *
 * The extension is probed at run time through getauxval(), so CPUs without
 * it simply keep using the portable backend.
 */
#include "sha256.h"

#if defined(__aarch64__) || defined(__arm__)

#include <arm_neon.h>
#include <string.h>
#include <sys/auxv.h>

#ifndef AT_HWCAP2
#define AT_HWCAP2 26
#endif
#ifndef HWCAP_SHA2 /* AArch64 HWCAP: SHA256 instructions */
#define HWCAP_SHA2 (1UL << 6)
#endif
#ifndef HWCAP_NEON /* ARMv7 HWCAP */
#define HWCAP_NEON (1UL << 12)
#endif
#ifndef HWCAP2_SHA2 /* ARMv7 HWCAP2: ARMv8 crypto extensions */
#define HWCAP2_SHA2 (1UL << 3)
#endif

#if !defined(__ARM_FEATURE_SHA2) && !defined(__ARM_FEATURE_CRYPTO)
#error "compile sha256_arm_neon.c with crypto extensions (-march=armv8-a+crypto or -mfpu=crypto-neon-fp-armv8)"
#endif

/* Message schedule update for the next group of four words. */
#define SCHED(dst, a, b, c)                       \
    do {                                          \
        (dst) = vsha256su0q_u32((dst), (a));      \
        (dst) = vsha256su1q_u32((dst), (b), (c)); \
    } while (0)

/* Four SHA-256 rounds; the message words W+K come from kptr (4 words). */
#define ROUNDS4(w)                                        \
    do {                                                  \
        uint32x4_t kw_ = vaddq_u32((w), vld1q_u32(kptr)); \
        kptr += 4;                                        \
        uint32x4_t tmp_ = vsha256hq_u32(abcd, efgh, kw_); \
        efgh = vsha256h2q_u32(efgh, abcd, kw_);           \
        abcd = tmp_;                                      \
    } while (0)

static void arm_compress_state(uint32_t state[8], const uint8_t block[64]) {
    const uint32_t *kptr = sha256_k;
    uint32x4_t abcd = vld1q_u32(state);
    uint32x4_t efgh = vld1q_u32(state + 4);
    uint32x4_t abcd0 = abcd;
    uint32x4_t efgh0 = efgh;
    /* big-endian message words */
    uint32x4_t w0 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block)));
    uint32x4_t w1 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 16)));
    uint32x4_t w2 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 32)));
    uint32x4_t w3 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 48)));

    for (int t = 0; t < 4; t++) {
        ROUNDS4(w0);
        SCHED(w0, w1, w2, w3);
        ROUNDS4(w1);
        SCHED(w1, w2, w3, w0);
        ROUNDS4(w2);
        SCHED(w2, w3, w0, w1);
        ROUNDS4(w3);
        if (t < 3) SCHED(w3, w0, w1, w2);
    }
    vst1q_u32(state, vaddq_u32(abcd, abcd0));
    vst1q_u32(state + 4, vaddq_u32(efgh, efgh0));
}

void sha256_compress_arm_neon(uint32_t state[8], const uint8_t block[SHA256_BLOCK_SIZE]) {
    arm_compress_state(state, block);
}

int sha256_check_arm_neon(const uint32_t midstate[8], const uint8_t block[SHA256_BLOCK_SIZE],
                          int zeros, uint8_t out[SHA256_DIGEST_SIZE]) {
    uint32_t state[8];
    memcpy(state, midstate, sizeof state);
    arm_compress_state(state, block);
    if (out) sha256_words_to_bytes(state, out);
    return sha256_words_meet(state, zeros);
}

int sha256_arm_neon_available(void) {
#if defined(__aarch64__)
    return (getauxval(AT_HWCAP) & HWCAP_SHA2) != 0;
#else
    return (getauxval(AT_HWCAP) & HWCAP_NEON) != 0 &&
           (getauxval(AT_HWCAP2) & HWCAP2_SHA2) != 0;
#endif
}

#endif /* __aarch64__ || __arm__ */
