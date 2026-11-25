#ifndef SPOTIC_ENDPOINT_H
#define SPOTIC_ENDPOINT_H

/**
 * @file endpoint.h
 * @brief Parsing and validation of Soloist's WebSocket endpoint (`ws.addr` / `ws.port`).
 *
 * Pure helpers shared by the playback commands (endpoint discovery) and the
 * daemon lifecycle commands (readiness polling). Everything read from the
 * environment, the command line or the discovery files is untrusted.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Longest accepted host name / address literal. */
#define ENDPOINT_MAX_ADDR_LEN 253U

/** Capacity of endpoint_t::addr, including the terminator. */
#define ENDPOINT_ADDR_CAP (ENDPOINT_MAX_ADDR_LEN + 1U)

/** Capacity of the buffer used to read a single discovery file. */
#define ENDPOINT_FILE_CAP 256U

/** A resolved WebSocket endpoint. */
typedef struct {
    char addr[ENDPOINT_ADDR_CAP];
    uint16_t port;
} endpoint_t;

/**
 * @brief Strict unsigned decimal parser: digits only, no sign, no whitespace.
 * @param text Null-terminated text (may be NULL).
 * @param max_value Inclusive upper bound.
 * @param out_value Receives the value on success.
 * @return true when `text` is a non-empty digit string not exceeding `max_value`.
 */
bool endpoint_parse_uint(const char *text, unsigned long max_value, unsigned long *out_value);

/**
 * @brief Accepts a host name or IPv4/IPv6 literal (letters, digits, '.', ':', '-').
 *
 * Blocks whitespace, quotes and control characters before the value reaches
 * getaddrinfo() or the HTTP Host header.
 *
 * @param addr Null-terminated text (may be NULL).
 * @return true when non-empty, at most ENDPOINT_MAX_ADDR_LEN long and made of allowed characters.
 */
bool endpoint_validate_addr(const char *addr);

/**
 * @brief Parses a TCP port in [1, 65535].
 * @return true on success.
 */
bool endpoint_parse_port(const char *text, uint16_t *out_port);

/**
 * @brief Rewrites a wildcard *bind* address to the matching loopback address.
 *
 * `ws.addr` holds the address Soloist bound to; connecting to `0.0.0.0` or `::`
 * fails on some systems, so they become `127.0.0.1` and `::1`. Other values are untouched.
 *
 * @param addr In/out address buffer.
 * @param cap Capacity of `addr`.
 */
void endpoint_map_wildcard(char *addr, size_t cap);

/**
 * @brief Reads a single-line discovery file and trims surrounding whitespace.
 * @param path File path.
 * @param out Destination buffer.
 * @param cap Capacity of `out`.
 * @return 0 when a non-empty value was read, 1 when the file is absent,
 *         -1 on I/O error, empty content or a value that does not fit.
 */
int endpoint_read_value(const char *path, char *out, size_t cap);

/**
 * @brief Loads and validates `<data_dir>/ws.addr` and `<data_dir>/ws.port` together.
 *
 * The address is validated and wildcard binds are mapped to loopback.
 *
 * @param data_dir Soloist data directory.
 * @param out Receives the endpoint on success.
 * @return 0 on success, 1 when either file is absent (Soloist not listening),
 *         -1 when a file is unreadable or holds an invalid value.
 */
int endpoint_load(const char *data_dir, endpoint_t *out);

#endif /* SPOTIC_ENDPOINT_H */
