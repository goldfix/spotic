/** @file endpoint.c
 *  @brief Endpoint parsing helpers (see endpoint.h).
 */

#include "endpoint.h"

#include "platform.h"

#include <stdio.h>
#include <string.h>

static bool endpoint_is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool endpoint_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool endpoint_parse_uint(const char *text, unsigned long max_value, unsigned long *out_value)
{
    unsigned long value = 0UL;
    size_t i;

    if (text == NULL || text[0] == '\0' || out_value == NULL) {
        return false;
    }
    for (i = 0U; text[i] != '\0'; ++i) {
        const unsigned long digit = (unsigned long)(text[i] - '0');

        if (!endpoint_is_digit(text[i])) {
            return false;
        }
        /* Bound check *before* the multiplication: unsigned long is only 32 bits
         * on Windows, so value * 10 could wrap around to an in-range number. */
        if (digit > max_value || value > (max_value - digit) / 10UL) {
            return false;
        }
        value = (value * 10UL) + digit;
    }
    *out_value = value;
    return true;
}

bool endpoint_validate_addr(const char *addr)
{
    size_t len;
    size_t i;

    if (addr == NULL) {
        return false;
    }
    len = strlen(addr);
    if (len == 0U || len > (size_t)ENDPOINT_MAX_ADDR_LEN) {
        return false;
    }
    for (i = 0U; i < len; ++i) {
        const char c = addr[i];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || endpoint_is_digit(c) ||
              c == '.' || c == ':' || c == '-')) {
            return false;
        }
    }
    return true;
}

bool endpoint_parse_port(const char *text, uint16_t *out_port)
{
    unsigned long value = 0UL;

    if (out_port == NULL || !endpoint_parse_uint(text, 65535UL, &value) || value == 0UL) {
        return false;
    }
    *out_port = (uint16_t)value;
    return true;
}

void endpoint_map_wildcard(char *addr, size_t cap)
{
    const char *loopback = NULL;

    if (addr == NULL) {
        return;
    }
    if (strcmp(addr, "0.0.0.0") == 0) {
        loopback = "127.0.0.1";
    } else if (strcmp(addr, "::") == 0) {
        loopback = "::1";
    }
    if (loopback != NULL && strlen(loopback) < cap) {
        memcpy(addr, loopback, strlen(loopback) + 1U);
    }
}

int endpoint_read_value(const char *path, char *out, size_t cap)
{
    char buffer[ENDPOINT_FILE_CAP];
    size_t len = 0U;
    size_t start = 0U;
    const int rc = platform_read_file(path, buffer, sizeof(buffer) - 1U, &len);

    if (rc != 0) {
        return (rc == 1) ? 1 : -1;
    }
    while (len > 0U && endpoint_is_space(buffer[len - 1U])) {
        --len;
    }
    while (start < len && endpoint_is_space(buffer[start])) {
        ++start;
    }
    len -= start;
    /* An embedded NUL would make the value look shorter (and valid) to every C string check. */
    if (len == 0U || len >= cap || memchr(buffer + start, '\0', len) != NULL) {
        return -1;
    }
    memcpy(out, buffer + start, len);
    out[len] = '\0';
    return 0;
}

int endpoint_load(const char *data_dir, endpoint_t *out)
{
    char path[SPOTIC_PATH_CAP];
    char value[ENDPOINT_ADDR_CAP];
    endpoint_t loaded;
    int rc;

    if (data_dir == NULL || out == NULL) {
        return -1;
    }
    memset(&loaded, 0, sizeof(loaded));

    if (platform_path_join(path, sizeof(path), data_dir, "ws.addr") != 0) {
        return -1;
    }
    rc = endpoint_read_value(path, value, sizeof(value));
    if (rc != 0) {
        return rc;
    }
    if (!endpoint_validate_addr(value)) {
        return -1;
    }
    memcpy(loaded.addr, value, strlen(value) + 1U);
    endpoint_map_wildcard(loaded.addr, sizeof(loaded.addr));

    if (platform_path_join(path, sizeof(path), data_dir, "ws.port") != 0) {
        return -1;
    }
    rc = endpoint_read_value(path, value, sizeof(value));
    if (rc != 0) {
        return rc;
    }
    if (!endpoint_parse_port(value, &loaded.port)) {
        return -1;
    }
    *out = loaded;
    return 0;
}
