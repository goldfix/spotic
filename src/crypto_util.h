#ifndef SPOTIC_CRYPTO_UTIL_H
#define SPOTIC_CRYPTO_UTIL_H

/**
 * @file crypto_util.h
 * @brief Small pure-C primitives for OAuth 2.0 PKCE: SHA-256, Base64URL, percent-encoding.
 *
 * No I/O, no allocation, no dependencies. Nothing here is a secret store: callers wipe
 * their own buffers (platform_secure_zero()) when the data is sensitive.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Size in bytes of a SHA-256 digest. */
#define CRYPTO_SHA256_DIGEST_LEN 32U

/** Buffer size (with terminator) that always fits the Base64URL form of `n` bytes. */
#define CRYPTO_BASE64URL_CAP(n) ((((n) + 2U) / 3U) * 4U + 1U)

/**
 * @brief Computes the SHA-256 digest (FIPS 180-4) of `data`.
 * @param data Input bytes; may be NULL only when `len` is 0.
 * @param len Number of input bytes.
 * @param out_digest Receives the 32-byte digest.
 */
void crypto_sha256(const uint8_t *data, size_t len, uint8_t out_digest[CRYPTO_SHA256_DIGEST_LEN]);

/**
 * @brief Encodes `data` as Base64URL (RFC 4648 section 5) without padding.
 * @param data Input bytes; may be NULL only when `len` is 0.
 * @param len Number of input bytes.
 * @param out Destination buffer; the result is null-terminated.
 * @param out_cap Capacity of `out` (see CRYPTO_BASE64URL_CAP()).
 * @return Number of characters written (without the terminator), -1 when `out` is too small.
 */
int crypto_base64url_encode(const uint8_t *data, size_t len, char *out, size_t out_cap);

/**
 * @brief Percent-encodes `input` (RFC 3986): only ALPHA / DIGIT / "-._~" stay unescaped.
 * @param input Null-terminated string.
 * @param out Destination buffer; the result is null-terminated.
 * @param out_cap Capacity of `out`.
 * @return Number of characters written (without the terminator), -1 when `out` is too small.
 */
int crypto_url_encode(const char *input, char *out, size_t out_cap);

/**
 * @brief Decodes the percent-escapes of `input` (RFC 3986; '+' is NOT turned into a space).
 *
 * Rejects a malformed escape ("%ZZ", a truncated "%2"), an input containing a NUL byte and a
 * decoded NUL ("%00"): the result is always a regular C string.
 *
 * @param input Encoded text (not necessarily null-terminated).
 * @param input_len Number of bytes of `input` to decode.
 * @param out Destination buffer; the result is null-terminated.
 * @param out_cap Capacity of `out`.
 * @return Number of characters written (without the terminator), -1 on malformed input or
 *         when `out` is too small.
 */
int crypto_url_decode(const char *input, size_t input_len, char *out, size_t out_cap);

/**
 * @brief Compares two null-terminated strings without an early exit on the first difference.
 *
 * The running time depends on the string lengths only, not on where they differ.
 *
 * @return true when both are non-NULL and equal.
 */
bool crypto_ct_equal(const char *a, const char *b);

#endif /* SPOTIC_CRYPTO_UTIL_H */
