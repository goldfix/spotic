/** @file crypto_util.c
 *  @brief SHA-256, Base64URL and percent-encoding (no heap, no I/O).
 */

#include "crypto_util.h"

#include <limits.h>
#include <string.h>

/* ------------------------------------------------------------------ SHA-256 */

typedef struct {
    uint32_t state[8];
    uint8_t block[64];
    size_t block_len;
    uint64_t total_bits;
} crypto_sha256_ctx_t;

static const uint32_t k_sha256_k[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U,
    0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU,
    0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU,
    0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU, 0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU,
    0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
    0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U, 0x19a4c116U,
    0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U,
    0xc67178f2U};

static uint32_t crypto_rotr(uint32_t value, unsigned shift)
{
    return (value >> shift) | (value << (32U - shift));
}

static void crypto_sha256_compress(crypto_sha256_ctx_t *ctx, const uint8_t *block)
{
    uint32_t w[64];
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t d;
    uint32_t e;
    uint32_t f;
    uint32_t g;
    uint32_t h;
    unsigned i;

    for (i = 0U; i < 16U; ++i) {
        w[i] = ((uint32_t)block[i * 4U] << 24) | ((uint32_t)block[i * 4U + 1U] << 16) |
               ((uint32_t)block[i * 4U + 2U] << 8) | (uint32_t)block[i * 4U + 3U];
    }
    for (i = 16U; i < 64U; ++i) {
        const uint32_t s0 = crypto_rotr(w[i - 15U], 7U) ^ crypto_rotr(w[i - 15U], 18U) ^ (w[i - 15U] >> 3);
        const uint32_t s1 = crypto_rotr(w[i - 2U], 17U) ^ crypto_rotr(w[i - 2U], 19U) ^ (w[i - 2U] >> 10);

        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    a = ctx->state[0];
    b = ctx->state[1];
    c = ctx->state[2];
    d = ctx->state[3];
    e = ctx->state[4];
    f = ctx->state[5];
    g = ctx->state[6];
    h = ctx->state[7];
    for (i = 0U; i < 64U; ++i) {
        const uint32_t big_s1 = crypto_rotr(e, 6U) ^ crypto_rotr(e, 11U) ^ crypto_rotr(e, 25U);
        const uint32_t choose = (e & f) ^ ((~e) & g);
        const uint32_t t1 = h + big_s1 + choose + k_sha256_k[i] + w[i];
        const uint32_t big_s0 = crypto_rotr(a, 2U) ^ crypto_rotr(a, 13U) ^ crypto_rotr(a, 22U);
        const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = big_s0 + majority;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static void crypto_sha256_init(crypto_sha256_ctx_t *ctx)
{
    static const uint32_t initial[8] = {0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                                        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};

    memcpy(ctx->state, initial, sizeof(initial));
    ctx->block_len = 0U;
    ctx->total_bits = 0U;
}

static void crypto_sha256_update(crypto_sha256_ctx_t *ctx, const uint8_t *data, size_t len)
{
    size_t i;

    ctx->total_bits += (uint64_t)len * 8U;
    for (i = 0U; i < len; ++i) {
        ctx->block[ctx->block_len++] = data[i];
        if (ctx->block_len == sizeof(ctx->block)) {
            crypto_sha256_compress(ctx, ctx->block);
            ctx->block_len = 0U;
        }
    }
}

static void crypto_sha256_final(crypto_sha256_ctx_t *ctx, uint8_t out[CRYPTO_SHA256_DIGEST_LEN])
{
    const uint64_t bits = ctx->total_bits;
    unsigned i;

    /* Padding: 0x80, zeros up to 56 mod 64, then the 64-bit big-endian bit length. */
    ctx->block[ctx->block_len++] = 0x80U;
    if (ctx->block_len > 56U) {
        memset(ctx->block + ctx->block_len, 0, sizeof(ctx->block) - ctx->block_len);
        crypto_sha256_compress(ctx, ctx->block);
        ctx->block_len = 0U;
    }
    memset(ctx->block + ctx->block_len, 0, 56U - ctx->block_len);
    for (i = 0U; i < 8U; ++i) {
        ctx->block[56U + i] = (uint8_t)(bits >> (56U - 8U * i));
    }
    crypto_sha256_compress(ctx, ctx->block);

    for (i = 0U; i < 8U; ++i) {
        out[i * 4U] = (uint8_t)(ctx->state[i] >> 24);
        out[i * 4U + 1U] = (uint8_t)(ctx->state[i] >> 16);
        out[i * 4U + 2U] = (uint8_t)(ctx->state[i] >> 8);
        out[i * 4U + 3U] = (uint8_t)ctx->state[i];
    }
}

void crypto_sha256(const uint8_t *data, size_t len, uint8_t out_digest[CRYPTO_SHA256_DIGEST_LEN])
{
    crypto_sha256_ctx_t ctx;

    crypto_sha256_init(&ctx);
    if (data != NULL && len > 0U) {
        crypto_sha256_update(&ctx, data, len);
    }
    crypto_sha256_final(&ctx, out_digest);
    /* The context may hold a copy of a verifier or token: do not leave it on the stack. */
    memset(&ctx, 0, sizeof(ctx));
}

/* ----------------------------------------------------------------- Base64URL */

int crypto_base64url_encode(const uint8_t *data, size_t len, char *out, size_t out_cap)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t written = 0U;
    size_t i = 0U;
    size_t needed;

    if (out == NULL || out_cap == 0U || out_cap > (size_t)INT_MAX || (data == NULL && len != 0U)) {
        return -1;
    }
    /* Unpadded length: 4 chars per full group, 2 or 3 for a trailing 1 or 2 bytes. */
    if (len > (SIZE_MAX - 3U) / 4U * 3U) {
        return -1;
    }
    needed = (len / 3U) * 4U + ((len % 3U == 0U) ? 0U : (len % 3U) + 1U);
    if (needed >= out_cap) {
        return -1;
    }

    while (len - i >= 3U) {
        const uint32_t group = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1U] << 8) | data[i + 2U];

        out[written++] = alphabet[(group >> 18) & 0x3FU];
        out[written++] = alphabet[(group >> 12) & 0x3FU];
        out[written++] = alphabet[(group >> 6) & 0x3FU];
        out[written++] = alphabet[group & 0x3FU];
        i += 3U;
    }
    if (len - i == 1U) {
        const uint32_t group = (uint32_t)data[i] << 16;

        out[written++] = alphabet[(group >> 18) & 0x3FU];
        out[written++] = alphabet[(group >> 12) & 0x3FU];
    } else if (len - i == 2U) {
        const uint32_t group = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1U] << 8);

        out[written++] = alphabet[(group >> 18) & 0x3FU];
        out[written++] = alphabet[(group >> 12) & 0x3FU];
        out[written++] = alphabet[(group >> 6) & 0x3FU];
    }
    out[written] = '\0';
    return (int)written;
}

/* ------------------------------------------------------------ percent coding */

static bool crypto_is_unreserved(unsigned char c)
{
    return (c >= (unsigned char)'A' && c <= (unsigned char)'Z') ||
           (c >= (unsigned char)'a' && c <= (unsigned char)'z') ||
           (c >= (unsigned char)'0' && c <= (unsigned char)'9') || c == (unsigned char)'-' ||
           c == (unsigned char)'.' || c == (unsigned char)'_' || c == (unsigned char)'~';
}

int crypto_url_encode(const char *input, char *out, size_t out_cap)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t written = 0U;
    size_t i;

    if (input == NULL || out == NULL || out_cap == 0U || out_cap > (size_t)INT_MAX) {
        return -1;
    }
    for (i = 0U; input[i] != '\0'; ++i) {
        const unsigned char c = (unsigned char)input[i];

        if (crypto_is_unreserved(c)) {
            if (written + 1U >= out_cap) {
                return -1;
            }
            out[written++] = (char)c;
        } else {
            if (written + 3U >= out_cap) {
                return -1;
            }
            out[written++] = '%';
            out[written++] = hex[c >> 4];
            out[written++] = hex[c & 0x0FU];
        }
    }
    out[written] = '\0';
    return (int)written;
}

static int crypto_hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

int crypto_url_decode(const char *input, size_t input_len, char *out, size_t out_cap)
{
    size_t written = 0U;
    size_t i = 0U;

    if (out == NULL || out_cap == 0U || out_cap > (size_t)INT_MAX || (input == NULL && input_len != 0U)) {
        return -1;
    }
    while (i < input_len) {
        char decoded = input[i];

        if (decoded == '%') {
            int high;
            int low;

            if (input_len - i < 3U) {
                return -1;
            }
            high = crypto_hex_value(input[i + 1U]);
            low = crypto_hex_value(input[i + 2U]);
            if (high < 0 || low < 0) {
                return -1;
            }
            decoded = (char)((high << 4) | low);
            i += 3U;
        } else {
            ++i;
        }
        if (decoded == '\0' || written + 1U >= out_cap) {
            return -1; /* NUL (raw or %00) would silently truncate the C string */
        }
        out[written++] = decoded;
    }
    out[written] = '\0';
    return (int)written;
}

bool crypto_ct_equal(const char *a, const char *b)
{
    size_t len_a;
    size_t len_b;
    size_t longest;
    size_t i;
    unsigned diff;

    if (a == NULL || b == NULL) {
        return false;
    }
    len_a = strlen(a);
    len_b = strlen(b);
    longest = (len_a > len_b) ? len_a : len_b;
    diff = (len_a != len_b) ? 1U : 0U;
    for (i = 0U; i < longest; ++i) {
        const unsigned char byte_a = (i < len_a) ? (unsigned char)a[i] : 0U;
        const unsigned char byte_b = (i < len_b) ? (unsigned char)b[i] : 0U;

        diff |= (unsigned)(byte_a ^ byte_b);
    }
    return diff == 0U;
}
