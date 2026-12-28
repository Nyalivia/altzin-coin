/* test_sha256.c - known-answer, midstate and backend self tests.
 *
 * Builds without any external dependency and runs on every architecture:
 *   ./tests/test_sha256 [--quiet] [--bench [seconds]]
 */
#include "sha256.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;
static int g_quiet = 0;

#define CHECK(cond, ...)                                      \
    do {                                                      \
        if (!(cond)) {                                        \
            g_failures++;                                     \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                     \
            fputc('\n', stderr);                              \
        }                                                     \
    } while (0)

static void check_vector(const char *msg, const char *expect_hex) {
    char hex[65];
    sha256_hex(msg, strlen(msg), hex);
    CHECK(strcmp(hex, expect_hex) == 0, "sha256(\"%.20s...\") = %s, want %s", msg, hex, expect_hex);
}

static void test_vectors(void) {
    char hex[65];

    sha256_hex("", 0, hex);
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0,
          "empty: %s", hex);

    check_vector("abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    check_vector("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
                 "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    check_vector("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmn"
                 "hijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu",
                 "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");

    /* one million 'a' - exercises multi-block streaming updates */
    char *big = xmalloc(1000000);
    memset(big, 'a', 1000000);
    sha256_hex(big, 1000000, hex);
    CHECK(strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") == 0,
          "million a: %s", hex);
    free(big);
}

static void test_streaming(void) {
    /* feed data in odd chunk sizes and compare with the one-shot digest */
    uint8_t buf[300];
    for (size_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)(i * 37 + 11);
    for (size_t len = 0; len <= sizeof buf; len++) {
        uint8_t want[32], got[32];
        sha256(buf, len, want);
        sha256_ctx ctx;
        sha256_init(&ctx);
        size_t off = 0, step = (len % 7) + 1;
        while (off < len) {
            size_t n = (len - off < step) ? (len - off) : step;
            sha256_update(&ctx, buf + off, n);
            off += n;
            step = (step * 3) % 11 + 1;
        }
        sha256_final(&ctx, got);
        CHECK(memcmp(want, got, 32) == 0, "streaming mismatch at len=%zu", len);
    }
}

static void test_meets_zeros(void) {
    uint8_t h[32];
    memset(h, 0, sizeof h);
    CHECK(sha256_count_leading_zeros(h) == 64, "all zero digest should be 64");
    CHECK(sha256_meets_zeros(h, 64), "all zero should meet 64");

    memset(h, 0, sizeof h);
    h[0] = 0x00;
    h[1] = 0x00;
    h[2] = 0x00;
    h[3] = 0x0F;
    CHECK(sha256_count_leading_zeros(h) == 7, "0x0000000f -> 7, got %d", sha256_count_leading_zeros(h));
    CHECK(sha256_meets_zeros(h, 6), "should meet 6");
    CHECK(!sha256_meets_zeros(h, 8), "should not meet 8");

    h[3] = 0x10;
    CHECK(sha256_count_leading_zeros(h) == 6, "0x10 -> 6, got %d", sha256_count_leading_zeros(h));
    h[0] = 0x80;
    CHECK(sha256_count_leading_zeros(h) == 0, "0x80.. -> 0");

    /* words_meet must agree with the byte-based check */
    for (int t = 0; t < 2000; t++) {
        uint32_t st[8];
        for (int i = 0; i < 8; i++) st[i] = (uint32_t)random_u64();
        if (t % 3 == 0) {
            st[0] = (uint32_t)(random_u64() & 0xFFFF);
            if (t % 2 == 0) st[0] = 0;
        }
        uint8_t bytes[32];
        sha256_words_to_bytes(st, bytes);
        int zeros = sha256_count_leading_zeros(bytes);
        for (int z = 1; z <= 8; z++) {
            int a = sha256_words_meet(st, z);
            int b = (zeros >= z);
            CHECK(a == b, "words_meet disagree z=%d (zeros=%d)", z, zeros);
        }
    }
    (void)0;
}

static void test_midstate_nonce(void) {
    /* sha256(prefix || nonce20) must equal compress(midstate, nonce block) */
    for (int t = 0; t < 400; t++) {
        char prefix[65];
        for (int i = 0; i < 64; i++) prefix[i] = "0123456789abcdef"[random_u64() & 15];
        prefix[64] = '\0';

        uint8_t prefix_block[64];
        memcpy(prefix_block, prefix, 64);
        uint32_t mid[8];
        sha256_midstate(prefix_block, mid);

        char nonce[21];
        format_nonce20(nonce, t == 0 ? 0 : (t == 1 ? UINT64_MAX : random_u64()));

        char input[85];
        memcpy(input, prefix, 64);
        memcpy(input + 64, nonce, 20);
        input[84] = '\0';

        uint8_t want[32];
        sha256(input, 84, want);

        uint8_t block[64];
        sha256_nonce_template(block);
        sha256_nonce_set(block, nonce);
        uint32_t st[8];
        memcpy(st, mid, sizeof st);
        sha256_compress_c(st, block);
        uint8_t got[32];
        sha256_words_to_bytes(st, got);
        CHECK(memcmp(want, got, 32) == 0, "midstate/nonce digest mismatch at t=%d", t);
    }

    /* sha256_verify_pow finds and validates a 1-zero PoW */
    char prefix[65];
    memset(prefix, '0', 64);
    prefix[64] = '\0';
    char input[85];
    int found = 0;
    for (uint64_t n = 0; n < 1000; n++) {
        char nonce[21];
        format_nonce20(nonce, n);
        memcpy(input, prefix, 64);
        memcpy(input + 64, nonce, 20);
        input[84] = '\0';
        if (sha256_verify_pow(input, 1)) {
            found = 1;
            break;
        }
    }
    CHECK(found, "no 1-zero PoW found in 1000 tries (unexpected)");
}

static void test_backend(void) {
    const sha256_backend *be = sha256_backend_select();
    if (strcmp(be->name, "portable") == 0) return;

    for (int t = 0; t < 3000; t++) {
        uint8_t block[64];
        for (int i = 0; i < 64; i += 8) {
            uint64_t r = random_u64();
            memcpy(block + i, &r, 8);
        }
        uint32_t st_c[8], st_b[8];
        for (int i = 0; i < 8; i++) st_c[i] = (uint32_t)random_u64();
        memcpy(st_b, st_c, sizeof st_c);

        sha256_compress_c(st_c, block);
        be->compress(st_b, block);
        CHECK(memcmp(st_c, st_b, sizeof st_c) == 0, "backend compress mismatch t=%d", t);

        /* check() must agree with the portable implementation */
        uint32_t mid[8];
        for (int i = 0; i < 8; i++) mid[i] = (uint32_t)random_u64();
        if (t % 5 == 0) mid[0] = 0; /* sometimes close to satisfying the target */
        char nonce[21];
        format_nonce20(nonce, random_u64());
        uint8_t blk[64];
        sha256_nonce_template(blk);
        sha256_nonce_set(blk, nonce);

        uint32_t st_ref[8];
        memcpy(st_ref, mid, sizeof st_ref);
        sha256_compress_c(st_ref, blk);
        uint8_t out_c[32], out_b[32];
        sha256_words_to_bytes(st_ref, out_c);
        int zc = sha256_meets_zeros(out_c, 6) ? 1 : 0;

        int zb = be->check(mid, blk, 6, out_b);
        CHECK(zb == zc, "backend check mismatch t=%d", t);
        CHECK(memcmp(out_c, out_b, 32) == 0, "backend check digest mismatch t=%d", t);
    }

    /* a guaranteed hit: mine at difficulty 1 with the portable reference,
     * then the backend must recognise it too */
    uint8_t block[64];
    sha256_nonce_template(block);
    uint32_t mid[8] = {0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u,
                       0x55555555u, 0x66666666u, 0x77777777u, 0x88888888u};
    char nonce[21];
    int hit = 0;
    for (uint64_t n = 0; n < 100000; n++) {
        format_nonce20(nonce, n);
        sha256_nonce_set(block, nonce);
        uint32_t st[8];
        memcpy(st, mid, sizeof st);
        sha256_compress_c(st, block);
        uint8_t d[32];
        sha256_words_to_bytes(st, d);
        if (sha256_meets_zeros(d, 2)) {
            hit = 1;
            CHECK(be->check(mid, block, 2, NULL) == 1, "backend missed a known hit (n=%llu)",
                  (unsigned long long)n);
            break;
        }
    }
    CHECK(hit, "no 2-zero hit found in 100000 tries");
}

static void bench(void) {
    const sha256_backend *be = sha256_backend_select();
    uint32_t mid[8] = {0x12345678u, 0x9abcdef0u, 0x0fedcba9u, 0x87654321u,
                       0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u};
    uint8_t block[64];
    char nonce[21];
    sha256_nonce_template(block);
    const int batch = 200000;
    uint64_t total = 0;
    double t0 = now_monotonic();
    do {
        for (int i = 0; i < batch; i++) {
            format_nonce20(nonce, total + (uint64_t)i);
            sha256_nonce_set(block, nonce);
            be->check(mid, block, 6, NULL);
        }
        total += (uint64_t)batch;
    } while (now_monotonic() - t0 < 1.0);
    double dt = now_monotonic() - t0;
    printf("benchmark: backend=%s  %.2f MHash/s (single thread)\n", be->name,
           (double)total / dt / 1e6);
}

int main(int argc, char **argv) {
    double bench_seconds = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--quiet") == 0) {
            g_quiet = 1;
        } else if (strcmp(argv[i], "--bench") == 0) {
            bench_seconds = -1;
            if (i + 1 < argc && argv[i + 1][0] != '-') bench_seconds = atof(argv[++i]);
        }
    }

    const sha256_backend *be = sha256_backend_select();
    if (bench_seconds != 0) {
        bench();
        return 0;
    }

    if (g_quiet)
        printf("backend=%s\n", be->name);
    else
        printf("SHA-256 backend: %s\n", be->name);

    test_vectors();
    test_streaming();
    test_meets_zeros();
    test_midstate_nonce();
    test_backend();

    if (g_failures == 0) {
        if (!g_quiet) printf("test_sha256: 全部通过\n");
        return 0;
    }
    fprintf(stderr, "test_sha256: %d 项失败\n", g_failures);
    return 1;
}
