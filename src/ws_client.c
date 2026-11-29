/** @file ws_client.c
 *  @brief Self-contained RFC 6455 client: SHA-1, Base64, handshake, framing.
 *
 * The implementation deliberately avoids OpenSSL/libwebsockets: Soloist only
 * accepts plaintext loopback connections, so the only crypto primitive needed is
 * SHA-1 (for Sec-WebSocket-Accept) and Base64.
 */

#include "ws_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** RFC 6455 section 1.3 magic GUID appended to the client key. */
#define WS_ACCEPT_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

#define WS_OPCODE_CONTINUATION 0x0U
#define WS_OPCODE_TEXT 0x1U
#define WS_OPCODE_CLOSE 0x8U
#define WS_OPCODE_PING 0x9U
#define WS_OPCODE_PONG 0xAU

#define WS_SHA1_DIGEST_LEN 20U
#define WS_ACCEPT_KEY_LEN 28U
#define WS_CLIENT_KEY_LEN 24U
#define WS_MAX_CLIENT_KEY_INPUT 512U
/** Enough for realistic Upgrade/Connection values such as "keep-alive, Upgrade". */
#define WS_HEADER_VALUE_CAP 128U

/* ------------------------------------------------------------------- SHA-1 */

typedef struct {
    uint32_t state[5];
    uint64_t total_bytes;
    uint8_t block[64];
    size_t block_len;
} ws_sha1_t;

static uint32_t ws_rotl32(uint32_t value, unsigned int bits)
{
    return (value << bits) | (value >> (32U - bits));
}

static void ws_sha1_init(ws_sha1_t *ctx)
{
    ctx->state[0] = 0x67452301U;
    ctx->state[1] = 0xEFCDAB89U;
    ctx->state[2] = 0x98BADCFEU;
    ctx->state[3] = 0x10325476U;
    ctx->state[4] = 0xC3D2E1F0U;
    ctx->total_bytes = 0U;
    ctx->block_len = 0U;
    memset(ctx->block, 0, sizeof(ctx->block));
}

static void ws_sha1_process_block(ws_sha1_t *ctx, const uint8_t block[64])
{
    uint32_t w[80];
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t d;
    uint32_t e;
    size_t i;

    for (i = 0U; i < 16U; ++i) {
        const size_t offset = i * 4U;

        /* Big-endian word assembly: SHA-1 is defined on network byte order. */
        w[i] = ((uint32_t)block[offset] << 24) | ((uint32_t)block[offset + 1U] << 16) |
               ((uint32_t)block[offset + 2U] << 8) | (uint32_t)block[offset + 3U];
    }
    for (i = 16U; i < 80U; ++i) {
        w[i] = ws_rotl32(w[i - 3U] ^ w[i - 8U] ^ w[i - 14U] ^ w[i - 16U], 1U);
    }

    a = ctx->state[0];
    b = ctx->state[1];
    c = ctx->state[2];
    d = ctx->state[3];
    e = ctx->state[4];

    for (i = 0U; i < 80U; ++i) {
        uint32_t f;
        uint32_t k;
        uint32_t temp;

        if (i < 20U) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999U;
        } else if (i < 40U) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1U;
        } else if (i < 60U) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCU;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6U;
        }
        temp = ws_rotl32(a, 5U) + f + e + k + w[i];
        e = d;
        d = c;
        c = ws_rotl32(b, 30U);
        b = a;
        a = temp;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
}

static void ws_sha1_update(ws_sha1_t *ctx, const uint8_t *data, size_t len)
{
    size_t offset = 0U;

    ctx->total_bytes += (uint64_t)len;
    while (offset < len) {
        const size_t free_space = sizeof(ctx->block) - ctx->block_len;
        const size_t take = ((len - offset) < free_space) ? (len - offset) : free_space;

        memcpy(ctx->block + ctx->block_len, data + offset, take);
        ctx->block_len += take;
        offset += take;

        if (ctx->block_len == sizeof(ctx->block)) {
            ws_sha1_process_block(ctx, ctx->block);
            ctx->block_len = 0U;
        }
    }
}

static void ws_sha1_final(ws_sha1_t *ctx, uint8_t digest[WS_SHA1_DIGEST_LEN])
{
    const uint64_t bit_len = ctx->total_bytes * 8U;
    uint8_t pad[72];
    size_t pad_len;
    size_t i;

    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80U;
    /* Pad with zeros until block_len + pad_len == 56 (mod 64). */
    pad_len = (ctx->block_len < 56U) ? (56U - ctx->block_len) : (120U - ctx->block_len);
    ws_sha1_update(ctx, pad, pad_len);

    for (i = 0U; i < 8U; ++i) {
        pad[i] = (uint8_t)((bit_len >> (56U - (8U * i))) & 0xFFU);
    }
    ws_sha1_update(ctx, pad, 8U);

    for (i = 0U; i < 5U; ++i) {
        const size_t offset = i * 4U;

        digest[offset] = (uint8_t)((ctx->state[i] >> 24) & 0xFFU);
        digest[offset + 1U] = (uint8_t)((ctx->state[i] >> 16) & 0xFFU);
        digest[offset + 2U] = (uint8_t)((ctx->state[i] >> 8) & 0xFFU);
        digest[offset + 3U] = (uint8_t)(ctx->state[i] & 0xFFU);
    }
}

/* ------------------------------------------------------------------ Base64 */

static size_t ws_base64_len(size_t len)
{
    return ((len + 2U) / 3U) * 4U;
}

static int ws_base64_encode(const uint8_t *data, size_t len, char *out, size_t cap)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t in = 0U;
    size_t produced = 0U;

    if (out == NULL) {
        return -1;
    }
    if (cap < ws_base64_len(len) + 1U) {
        return -1;
    }

    while (in + 3U <= len) {
        const uint32_t triple = ((uint32_t)data[in] << 16) | ((uint32_t)data[in + 1U] << 8) |
                                (uint32_t)data[in + 2U];

        out[produced++] = alphabet[(triple >> 18) & 0x3FU];
        out[produced++] = alphabet[(triple >> 12) & 0x3FU];
        out[produced++] = alphabet[(triple >> 6) & 0x3FU];
        out[produced++] = alphabet[triple & 0x3FU];
        in += 3U;
    }

    if (in < len) {
        const size_t remaining = len - in;
        uint32_t triple = (uint32_t)data[in] << 16;

        if (remaining == 2U) {
            triple |= (uint32_t)data[in + 1U] << 8;
        }
        out[produced++] = alphabet[(triple >> 18) & 0x3FU];
        out[produced++] = alphabet[(triple >> 12) & 0x3FU];
        out[produced++] = (remaining == 2U) ? alphabet[(triple >> 6) & 0x3FU] : '=';
        out[produced++] = '=';
    }

    out[produced] = '\0';
    return 0;
}

/* --------------------------------------------------------------- utilities */

static char ws_ascii_lower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

static int ws_ascii_case_equal(const char *a, const char *b, size_t len)
{
    size_t i;

    for (i = 0U; i < len; ++i) {
        if (ws_ascii_lower(a[i]) != ws_ascii_lower(b[i])) {
            return 0;
        }
    }
    return 1;
}

/** Returns a pointer to the header value (after the colon and spaces), or NULL. */
static const char *ws_header_value(const char *head, const char *name)
{
    const char *line = strstr(head, "\r\n");
    const size_t name_len = strlen(name);

    if (line == NULL) {
        return NULL;
    }
    line += 2; /* Skip the status line. */
    while (*line != '\0') {
        const char *line_end = strstr(line, "\r\n");

        if (line_end == NULL) {
            return NULL;
        }
        if ((size_t)(line_end - line) > name_len && line[name_len] == ':' &&
            ws_ascii_case_equal(line, name, name_len)) {
            const char *value = line + name_len + 1;

            while (value < line_end && (*value == ' ' || *value == '\t')) {
                ++value;
            }
            return value;
        }
        line = line_end + 2;
    }
    return NULL;
}

static int ws_copy_header(const char *head, const char *name, char *out, size_t cap)
{
    const char *value = ws_header_value(head, name);
    const char *end = NULL;
    size_t len;

    if (value == NULL) {
        return -1;
    }
    end = strstr(value, "\r\n");
    if (end == NULL) {
        return -1;
    }
    len = (size_t)(end - value);
    while (len > 0U && (value[len - 1U] == ' ' || value[len - 1U] == '\t')) {
        --len;
    }
    if (len + 1U > cap) {
        return -1;
    }
    memcpy(out, value, len);
    out[len] = '\0';
    return 0;
}

static int ws_parse_status_code(const char *head)
{
    const char *cursor = NULL;

    if (strncmp(head, "HTTP/1.", 7) != 0) {
        return -1;
    }
    cursor = strchr(head, ' ');
    if (cursor == NULL) {
        return -1;
    }
    ++cursor;
    if (cursor[0] < '0' || cursor[0] > '9' || cursor[1] < '0' || cursor[1] > '9' ||
        cursor[2] < '0' || cursor[2] > '9') {
        return -1;
    }
    return ((int)(cursor[0] - '0') * 100) + ((int)(cursor[1] - '0') * 10) +
           (int)(cursor[2] - '0');
}

static int ws_read_http_head(spotic_socket_t sock, char *buf, size_t cap)
{
    size_t len = 0U;

    /* Deliberately one byte at a time: the context has no read buffer, and
     * Soloist may send auth_state in the same TCP segment as the 101 response.
     * Over-reading would swallow the first WebSocket frame. */
    while (len + 1U < cap) {
        uint8_t ch = 0U;

        if (platform_tcp_recv_exact(sock, &ch, 1U) != 0) {
            return -1;
        }
        buf[len++] = (char)ch;
        if (len >= 4U && memcmp(buf + len - 4U, "\r\n\r\n", 4U) == 0) {
            buf[len] = '\0';
            return 0;
        }
    }
    return -1;
}

/** Case-insensitive substring search for short ASCII needles. */
static int ws_contains_token(const char *haystack, const char *needle)
{
    const size_t hay_len = strlen(haystack);
    const size_t needle_len = strlen(needle);
    size_t i;

    for (i = 0U; i + needle_len <= hay_len; ++i) {
        if (ws_ascii_case_equal(haystack + i, needle, needle_len) != 0) {
            return 1;
        }
    }
    return 0;
}

/**
 * RFC 6455 4.2.2: the response must be 101 with `Upgrade: websocket`, a
 * `Connection` header containing "upgrade" and the matching accept hash.
 */
static int ws_validate_upgrade_response(const char *head, const char *expected_accept)
{
    char value[WS_HEADER_VALUE_CAP];

    if (ws_parse_status_code(head) != 101) {
        return -1;
    }
    if (ws_copy_header(head, "Upgrade", value, sizeof(value)) != 0 ||
        ws_contains_token(value, "websocket") == 0) {
        return -1;
    }
    if (ws_copy_header(head, "Connection", value, sizeof(value)) != 0 ||
        ws_contains_token(value, "upgrade") == 0) {
        return -1;
    }
    if (ws_copy_header(head, "Sec-WebSocket-Accept", value, sizeof(value)) != 0) {
        return -1;
    }
    return (strcmp(value, expected_accept) == 0) ? 0 : -1;
}

/* --------------------------------------------------------------- framing */

static int ws_encode_frame(uint8_t opcode, const uint8_t *payload, size_t len,
                           uint8_t **out_frame, size_t *out_frame_len)
{
    size_t length_field_len;
    size_t header_len;
    size_t total_len;
    uint8_t *frame = NULL;
    uint8_t mask[4];
    size_t i;

    if (out_frame == NULL || out_frame_len == NULL || (payload == NULL && len != 0U)) {
        return -1;
    }
    if (len > SPOTIC_MAX_WS_FRAME_BYTES) {
        return -1;
    }

    if (len <= 125U) {
        length_field_len = 0U;
    } else if (len <= 0xFFFFU) {
        length_field_len = 2U;
    } else {
        length_field_len = 8U;
    }
    header_len = 2U + length_field_len + 4U; /* Base header + extended length + mask key. */
    if (len > (SIZE_MAX - header_len)) {
        return -1;
    }
    total_len = header_len + len;

    frame = (uint8_t *)malloc(total_len);
    if (frame == NULL) {
        return -1;
    }

    frame[0] = (uint8_t)(0x80U | opcode); /* FIN set: never emit fragmented frames. */
    if (length_field_len == 0U) {
        frame[1] = (uint8_t)(0x80U | (uint8_t)len);
    } else if (length_field_len == 2U) {
        frame[1] = (uint8_t)(0x80U | 126U);
        frame[2] = (uint8_t)((len >> 8) & 0xFFU);
        frame[3] = (uint8_t)(len & 0xFFU);
    } else {
        frame[1] = (uint8_t)(0x80U | 127U);
        for (i = 0U; i < 8U; ++i) {
            frame[2U + i] = (uint8_t)(((uint64_t)len >> (56U - (8U * i))) & 0xFFU);
        }
    }

    if (platform_random_bytes(mask, sizeof(mask)) != 0) {
        free(frame);
        return -1;
    }
    memcpy(frame + header_len - 4U, mask, sizeof(mask));
    for (i = 0U; i < len; ++i) {
        frame[header_len + i] = (uint8_t)(payload[i] ^ mask[i % 4U]);
    }

    *out_frame = frame;
    *out_frame_len = total_len;
    return 0;
}

int ws_encode_text_frame(const char *text, size_t len, uint8_t **out_frame,
                         size_t *out_frame_len)
{
    return ws_encode_frame(WS_OPCODE_TEXT, (const uint8_t *)text, len, out_frame,
                           out_frame_len);
}

static int ws_send_frame(spotic_ws_t *ws, uint8_t opcode, const uint8_t *payload, size_t len)
{
    uint8_t *frame = NULL;
    size_t frame_len = 0U;
    int rc;

    if (ws == NULL || !ws->is_open) {
        return -1;
    }
    if (ws_encode_frame(opcode, payload, len, &frame, &frame_len) != 0) {
        return -1;
    }
    rc = platform_tcp_send_all(ws->sock, frame, frame_len);
    free(frame);
    return rc;
}

/**
 * Reads one frame. Control frames are validated according to RFC 6455 (FIN set,
 * payload <= 125). The returned payload is heap-allocated; the caller frees it.
 */
static int ws_read_frame(spotic_ws_t *ws, uint8_t *out_opcode, bool *out_fin,
                         uint8_t **out_payload, size_t *out_len)
{
    uint8_t header[2];
    uint8_t extended[8];
    uint64_t payload_len;
    bool fin;
    uint8_t opcode;
    uint8_t *payload = NULL;
    size_t i;

    if (ws == NULL || !ws->is_open) {
        return -1;
    }
    if (platform_tcp_recv_exact(ws->sock, header, sizeof(header)) != 0) {
        return -1;
    }
    if ((header[0] & 0x70U) != 0U) {
        return -1; /* RSV bits must be zero: no extensions were negotiated. */
    }
    if ((header[1] & 0x80U) != 0U) {
        return -1; /* RFC 6455 5.1: a client MUST fail on a masked server frame. */
    }

    fin = (header[0] & 0x80U) != 0U;
    opcode = (uint8_t)(header[0] & 0x0FU);
    payload_len = (uint64_t)(header[1] & 0x7FU);

    if (payload_len == 126U) {
        if (platform_tcp_recv_exact(ws->sock, extended, 2U) != 0) {
            return -1;
        }
        payload_len = ((uint64_t)extended[0] << 8) | (uint64_t)extended[1];
    } else if (payload_len == 127U) {
        if (platform_tcp_recv_exact(ws->sock, extended, 8U) != 0) {
            return -1;
        }
        if ((extended[0] & 0x80U) != 0U) {
            return -1; /* Negative/huge lengths are invalid. */
        }
        payload_len = 0U;
        for (i = 0U; i < 8U; ++i) {
            payload_len = (payload_len << 8) | (uint64_t)extended[i];
        }
    }

    if (payload_len > (uint64_t)SPOTIC_MAX_WS_FRAME_BYTES) {
        return -1;
    }

    payload = (uint8_t *)malloc((size_t)payload_len + 1U);
    if (payload == NULL) {
        return -1;
    }
    if (payload_len > 0U &&
        platform_tcp_recv_exact(ws->sock, payload, (size_t)payload_len) != 0) {
        free(payload);
        return -1;
    }
    payload[(size_t)payload_len] = 0U;

    if (opcode >= WS_OPCODE_CLOSE) {
        if (!fin || payload_len > 125U) {
            free(payload);
            return -1; /* Control frames must be short and never fragmented. */
        }
    }

    *out_opcode = opcode;
    *out_fin = fin;
    *out_payload = payload;
    *out_len = (size_t)payload_len;
    return 0;
}

/* ------------------------------------------------------------------- API */

int ws_compute_accept_key(const char *key, char *out, size_t out_cap)
{
    ws_sha1_t ctx;
    uint8_t digest[WS_SHA1_DIGEST_LEN];
    const size_t key_len = (key != NULL) ? strlen(key) : 0U;

    if (key == NULL || out == NULL || out_cap < (WS_ACCEPT_KEY_LEN + 1U) ||
        key_len == 0U || key_len > (size_t)WS_MAX_CLIENT_KEY_INPUT) {
        return -1;
    }

    ws_sha1_init(&ctx);
    ws_sha1_update(&ctx, (const uint8_t *)key, key_len);
    ws_sha1_update(&ctx, (const uint8_t *)WS_ACCEPT_GUID, strlen(WS_ACCEPT_GUID));
    ws_sha1_final(&ctx, digest);
    return ws_base64_encode(digest, WS_SHA1_DIGEST_LEN, out, out_cap);
}

int ws_connect(spotic_ws_t *ws, const char *host, uint16_t port, uint32_t timeout_ms)
{
    uint8_t nonce[16];
    char client_key[WS_CLIENT_KEY_LEN + 1U];
    char expected_accept[WS_ACCEPT_KEY_LEN + 1U];
    char host_header[300];
    char request[640];
    char response[SPOTIC_MAX_WS_HANDSHAKE_BYTES];
    int written;

    if (ws == NULL) {
        return -1;
    }
    ws->sock = SPOTIC_INVALID_SOCKET;
    ws->is_open = false;
    if (host == NULL || host[0] == '\0' || port == 0U) {
        return -1;
    }
    /* Defense in depth against HTTP request splitting: the header value must
     * never contain CR/LF or whitespace, even if the caller skipped its own
     * validation. */
    {
        size_t index;

        for (index = 0U; host[index] != '\0'; ++index) {
            const unsigned char c = (unsigned char)host[index];

            if (c <= 0x20U || c == 0x7FU) {
                return -1;
            }
        }
    }

    /* IPv6 literals must be bracketed inside the Host header. */
    if (strchr(host, ':') != NULL) {
        written = snprintf(host_header, sizeof(host_header), "[%s]:%u", host, (unsigned)port);
    } else {
        written = snprintf(host_header, sizeof(host_header), "%s:%u", host, (unsigned)port);
    }
    if (written <= 0 || (size_t)written >= sizeof(host_header)) {
        return -1;
    }

    if (platform_random_bytes(nonce, sizeof(nonce)) != 0) {
        return -1;
    }
    if (ws_base64_encode(nonce, sizeof(nonce), client_key, sizeof(client_key)) != 0) {
        return -1;
    }
    if (ws_compute_accept_key(client_key, expected_accept, sizeof(expected_accept)) != 0) {
        return -1;
    }
    if (platform_tcp_connect(host, port, timeout_ms, &ws->sock) != 0) {
        return -1;
    }

    written = snprintf(request, sizeof(request),
                       "GET / HTTP/1.1\r\n"
                       "Host: %s\r\n"
                       "Upgrade: websocket\r\n"
                       "Connection: Upgrade\r\n"
                       "Sec-WebSocket-Key: %s\r\n"
                       "Sec-WebSocket-Version: 13\r\n"
                       "\r\n",
                       host_header, client_key);
    if (written <= 0 || (size_t)written >= sizeof(request)) {
        ws_close(ws);
        return -1;
    }

    if (platform_tcp_send_all(ws->sock, (const uint8_t *)request, (size_t)written) != 0) {
        ws_close(ws);
        return -1;
    }
    if (ws_read_http_head(ws->sock, response, sizeof(response)) != 0 ||
        ws_validate_upgrade_response(response, expected_accept) != 0) {
        ws_close(ws);
        return -1;
    }

    ws->is_open = true;
    return 0;
}

int ws_send_text(spotic_ws_t *ws, const char *text, size_t len)
{
    if (ws == NULL || text == NULL) {
        return -1;
    }
    return ws_send_frame(ws, WS_OPCODE_TEXT, (const uint8_t *)text, len);
}

/*
 * `idle_on_control`: after a Ping/Pong with no message in progress, return 2 instead of waiting
 * for the next text frame. A persistent session polling with a short timeout must not be pushed
 * into the (longer) socket receive timeout, and so into a fatal error, by a keep-alive.
 */
static int ws_recv_message(spotic_ws_t *ws, bool idle_on_control, char **out_text, size_t *out_len)
{
    char *message = NULL;
    size_t message_len = 0U;
    bool fragmented = false;

    if (out_text != NULL) {
        *out_text = NULL; /* Never leave the caller with a dangling pointer. */
    }
    if (out_len != NULL) {
        *out_len = 0U;
    }
    if (ws == NULL || out_text == NULL || !ws->is_open) {
        return -1;
    }

    for (;;) {
        uint8_t opcode = 0U;
        bool fin = false;
        uint8_t *payload = NULL;
        size_t payload_len = 0U;

        if (ws_read_frame(ws, &opcode, &fin, &payload, &payload_len) != 0) {
            free(message);
            return -1;
        }

        if (opcode == WS_OPCODE_PING) {
            (void)ws_send_frame(ws, WS_OPCODE_PONG, payload, payload_len);
            free(payload);
            if (idle_on_control && !fragmented) {
                return 2;
            }
            continue;
        }
        if (opcode == WS_OPCODE_PONG) {
            free(payload);
            if (idle_on_control && !fragmented) {
                return 2;
            }
            continue;
        }
        if (opcode == WS_OPCODE_CLOSE) {
            free(payload);
            (void)ws_send_frame(ws, WS_OPCODE_CLOSE, NULL, 0U);
            ws->is_open = false;
            free(message);
            return 1;
        }

        if (opcode == WS_OPCODE_TEXT) {
            if (fragmented) {
                free(payload);
                free(message);
                return -1; /* A new text message while one is incomplete. */
            }
            message = (char *)payload;
            message_len = payload_len;
        } else if (opcode == WS_OPCODE_CONTINUATION) {
            uint8_t *grown = NULL;

            if (!fragmented) {
                free(payload);
                free(message);
                return -1;
            }
            if (payload_len > (size_t)SPOTIC_MAX_WS_FRAME_BYTES - message_len) {
                free(payload);
                free(message);
                return -1; /* Reassembled message would exceed the limit. */
            }
            grown = (uint8_t *)realloc(message, message_len + payload_len + 1U);
            if (grown == NULL) {
                free(payload);
                free(message);
                return -1;
            }
            memcpy(grown + message_len, payload, payload_len);
            message = (char *)grown;
            message_len += payload_len;
            free(payload);
        } else {
            free(payload);
            free(message);
            return -1; /* Binary frames are not part of the Soloist protocol. */
        }

        if (!fin) {
            fragmented = true;
            continue;
        }

        {
            char *terminated = (char *)realloc(message, message_len + 1U);

            if (terminated == NULL) {
                free(message);
                return -1;
            }
            terminated[message_len] = '\0';
            *out_text = terminated;
        }
        if (out_len != NULL) {
            *out_len = message_len;
        }
        return 0;
    }
}

int ws_recv_text(spotic_ws_t *ws, char **out_text, size_t *out_len)
{
    return ws_recv_message(ws, false, out_text, out_len);
}

int ws_recv_text_timeout(spotic_ws_t *ws, uint32_t timeout_ms, char **out_text, size_t *out_len)
{
    int ready;

    if (out_text != NULL) {
        *out_text = NULL;
    }
    if (out_len != NULL) {
        *out_len = 0U;
    }
    if (ws == NULL || out_text == NULL || !ws->is_open) {
        return -1;
    }
    /* The library keeps no read-ahead buffer, so socket readability is exactly "a frame starts". */
    ready = platform_tcp_wait_readable(ws->sock, timeout_ms);
    if (ready < 0) {
        return -1;
    }
    if (ready == 0) {
        return 2;
    }
    return ws_recv_message(ws, true, out_text, out_len);
}

void ws_close(spotic_ws_t *ws)
{
    if (ws == NULL) {
        return;
    }
    if (ws->is_open) {
        (void)ws_send_frame(ws, WS_OPCODE_CLOSE, NULL, 0U);
        ws->is_open = false;
    }
    platform_tcp_close(&ws->sock);
}
