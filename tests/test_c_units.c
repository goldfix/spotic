/** @file test_c_units.c
 *  @brief Dependency-free unit tests for the spotic core modules.
 *
 * Deliberately uses a tiny CHECK() macro instead of a test framework: the binary
 * must build on any C11 toolchain without extra dependencies. Everything here is
 * socket-free; end-to-end behaviour (handshake, framing on the wire, timeouts,
 * exit codes) is covered by tests/test_cli_integration.py.
 */

#if !defined(_WIN32) && !defined(__APPLE__)
#define _POSIX_C_SOURCE 200809L /* rmdir() under -std=c11 */
#endif

#include "cJSON.h"
#include "platform.h"
#include "soloist_proto.h"
#include "uri_parser.h"
#include "ws_client.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#define TEST_RMDIR(path) _rmdir(path)
#else
#include <unistd.h>
#define TEST_RMDIR(path) rmdir(path)
#endif

static unsigned int g_checks = 0U;
static unsigned int g_failures = 0U;

#define CHECK(condition)                                                          \
    do {                                                                          \
        ++g_checks;                                                               \
        if (!(condition)) {                                                       \
            ++g_failures;                                                         \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);           \
        }                                                                         \
    } while (0)

#define CHECK_STR(actual, expected) \
    CHECK((actual) != NULL && strcmp((actual), (expected)) == 0)

/* ------------------------------------------------------------- URI parsing */

static void test_uri_valid(void)
{
    static const char *const valid_uris[] = {
        "spotify:track:4cOdK2wGLETKBW3PvgPWqT",
        "spotify:album:4aawyAB9vmqN3uQ7FjRGTy",
        "spotify:playlist:37i9dQZF1DXcBWIGoYBM5M",
        "spotify:episode:512ojhOuo1ktJprKbVcKyQ",
        "spotify:track:a",
        "spotify:track:0",
        "spotify:track:ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",
    };
    size_t i;

    for (i = 0U; i < sizeof(valid_uris) / sizeof(valid_uris[0]); ++i) {
        CHECK(spotic_validate_uri(valid_uris[i]) == 0);
    }
    CHECK_STR(spotic_uri_type(valid_uris[0]), "track");
    CHECK_STR(spotic_uri_type(valid_uris[1]), "album");
    CHECK_STR(spotic_uri_type(valid_uris[2]), "playlist");
    CHECK_STR(spotic_uri_type(valid_uris[3]), "episode");
}

static void test_uri_invalid(void)
{
    static const char *const invalid_uris[] = {
        NULL,
        "",
        "spotify:",
        "spotify:track",
        "spotify:track:",
        "spotify::4cOdK2wGLETKBW3PvgPWqT",
        "spotify:artist:0OdUWJ0sBjDrqHygGUXeCF",
        "spotify:user:foo",
        "spotify:show:512ojhOuo1ktJprKbVcKyQ",
        "spotify:tracks:4cOdK2wGLETKBW3PvgPWqT",
        "spotify:Track:4cOdK2wGLETKBW3PvgPWqT",
        "spotify:trac:4cOdK2wGLETKBW3PvgPWqT",
        "spotify:track:123:456",
        "spotify:track:abc\"injection",
        "spotify:track:abc\\injection",
        "spotify:track:abc\ninjection",
        "spotify:track:abc\rinjection",
        "spotify:track:abc\tinjection",
        "spotify:track:abc\x01injection",
        "spotify:track:../etc/passwd",
        "spotify:track:abc def",
        "spotify:track:abc-def",
        "spotify:track:abc_def",
        "spotify:track:abc\xC3\xA9",
        " spotify:track:4cOdK2wGLETKBW3PvgPWqT",
        "spotify:track:4cOdK2wGLETKBW3PvgPWqT ",
        "Spotify:track:4cOdK2wGLETKBW3PvgPWqT",
        "SPOTIFY:track:4cOdK2wGLETKBW3PvgPWqT",
        "spotify track 4cOdK2wGLETKBW3PvgPWqT",
        "https://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT",
        "http://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT",
        "open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT",
        "spotify:track:4cOdK2wGLETKBW3PvgPWqT/",
        "spotify:track:4cOdK2wGLETKBW3PvgPWqT;DROP",
        "spotify:track:4cOdK2wGLETKBW3PvgPWqT?si=abc",
    };
    size_t i;

    for (i = 0U; i < sizeof(invalid_uris) / sizeof(invalid_uris[0]); ++i) {
        CHECK(spotic_validate_uri(invalid_uris[i]) != 0);
    }
    CHECK(spotic_uri_type("spotify:track:") == NULL);
    CHECK(spotic_uri_type(NULL) == NULL);
}

static void test_uri_length_limits(void)
{
    char uri[SPOTIC_MAX_URI_LEN + 16U];
    const char prefix[] = "spotify:track:";
    const size_t prefix_len = sizeof(prefix) - 1U;

    /* Identifier boundary: 64 accepted, 65 rejected. */
    memcpy(uri, prefix, prefix_len);
    memset(uri + prefix_len, 'a', SPOTIC_MAX_URI_ID_LEN);
    uri[prefix_len + SPOTIC_MAX_URI_ID_LEN] = '\0';
    CHECK(spotic_validate_uri(uri) == 0);

    uri[prefix_len + SPOTIC_MAX_URI_ID_LEN] = 'a';
    uri[prefix_len + SPOTIC_MAX_URI_ID_LEN + 1U] = '\0';
    CHECK(spotic_validate_uri(uri) != 0);

    /* Overall length: anything >= SPOTIC_MAX_URI_LEN is rejected up front. */
    memset(uri, 'a', sizeof(uri));
    memcpy(uri, prefix, prefix_len);
    uri[SPOTIC_MAX_URI_LEN] = '\0';
    CHECK(spotic_validate_uri(uri) != 0);
    uri[SPOTIC_MAX_URI_LEN + 8U] = '\0';
    CHECK(spotic_validate_uri(uri) != 0);
}

/* ---------------------------------------------------------- Soloist JSON */

static cJSON *parse_command(const char *json)
{
    return (json != NULL) ? cJSON_Parse(json) : NULL;
}

static void test_command_json_play_with_uri(void)
{
    char *json = soloist_build_command_json(SOLOIST_CMD_PLAY,
                                            "spotify:track:4cOdK2wGLETKBW3PvgPWqT");
    cJSON *root = parse_command(json);

    CHECK(root != NULL);
    if (root != NULL) {
        CHECK(cJSON_GetArraySize(root) == 3);
        CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "type")),
                  "command");
        CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "command")),
                  "play");
        CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "uri")),
                  "spotify:track:4cOdK2wGLETKBW3PvgPWqT");
    }
    cJSON_Delete(root);
    free(json);
}

static void test_command_json_play_resume(void)
{
    char *json = soloist_build_command_json(SOLOIST_CMD_PLAY, NULL);
    cJSON *root = parse_command(json);

    CHECK(root != NULL);
    if (root != NULL) {
        CHECK(cJSON_GetArraySize(root) == 2);
        CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "command")),
                  "play");
        CHECK(cJSON_GetObjectItemCaseSensitive(root, "uri") == NULL);
    }
    cJSON_Delete(root);
    free(json);
}

static void test_command_json_pause(void)
{
    char *json = soloist_build_command_json(SOLOIST_CMD_PAUSE, NULL);
    cJSON *root = parse_command(json);

    CHECK_STR(soloist_command_name(SOLOIST_CMD_PAUSE), "pause");
    CHECK_STR(soloist_command_name(SOLOIST_CMD_PLAY), "play");
    CHECK(root != NULL);
    if (root != NULL) {
        CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "type")),
                  "command");
        CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "command")),
                  "pause");
        CHECK(cJSON_GetObjectItemCaseSensitive(root, "uri") == NULL);
    }
    cJSON_Delete(root);
    free(json);
}

static void test_command_json_rejects_unknown(void)
{
    CHECK(soloist_build_command_json((soloist_cmd_type_t)99, NULL) == NULL);
    CHECK(soloist_command_name((soloist_cmd_type_t)99) == NULL);
}

/* Defense in depth: even if validation were bypassed, the builder must emit
 * well-formed JSON that round-trips the hostile string as plain data. */
static void test_command_json_escapes_hostile_uri(void)
{
    static const char hostile[] = "spotify:track:a\"b\\c\nd\",\"command\":\"pause";
    char *json = soloist_build_command_json(SOLOIST_CMD_PLAY, hostile);
    cJSON *root = parse_command(json);

    CHECK(json != NULL);
    CHECK(json != NULL && strchr(json, '\n') == NULL);
    CHECK(root != NULL);
    if (root != NULL) {
        CHECK(cJSON_GetArraySize(root) == 3);
        CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "command")),
                  "play");
        CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "uri")),
                  hostile);
    }
    cJSON_Delete(root);
    free(json);
}

/* ------------------------------------------------------ event parsing */

static void test_event_auth_state(void)
{
    soloist_event_t ev;
    static const char ok[] =
        "{\"type\":\"auth_state\",\"logged_in\":true,\"is_active\":true,\"device_name\":\"My Speaker\"}";
    static const char out[] = "{\"type\":\"auth_state\",\"logged_in\":false}";
    static const char bad_type[] = "{\"type\":\"auth_state\",\"logged_in\":\"yes\"}";
    static const char missing[] = "{\"type\":\"auth_state\",\"is_active\":true}";

    CHECK(soloist_parse_event(ok, strlen(ok), &ev) == SOLOIST_EVENT_AUTH_STATE);
    CHECK(ev.kind == SOLOIST_EVENT_AUTH_STATE);
    CHECK(ev.auth.logged_in && ev.auth.is_active);
    CHECK_STR(ev.auth.device_name, "My Speaker");

    CHECK(soloist_parse_event(out, strlen(out), &ev) == SOLOIST_EVENT_AUTH_STATE);
    CHECK(!ev.auth.logged_in && !ev.auth.is_active);
    CHECK_STR(ev.auth.device_name, "");

    /* logged_in is mandatory and must be a boolean: anything else is malformed. */
    CHECK(soloist_parse_event(bad_type, strlen(bad_type), &ev) == SOLOIST_EVENT_INVALID);
    CHECK(soloist_parse_event(missing, strlen(missing), &ev) == SOLOIST_EVENT_INVALID);
}

static void test_event_auth_state_truncates_device_name(void)
{
    char json[SOLOIST_DEVICE_NAME_CAP * 3U];
    soloist_event_t ev;
    const char head[] = "{\"type\":\"auth_state\",\"logged_in\":true,\"device_name\":\"";
    size_t pos = sizeof(head) - 1U;

    memcpy(json, head, pos);
    memset(json + pos, 'n', SOLOIST_DEVICE_NAME_CAP * 2U);
    pos += SOLOIST_DEVICE_NAME_CAP * 2U;
    memcpy(json + pos, "\"}", 2U);
    pos += 2U;

    CHECK(soloist_parse_event(json, pos, &ev) == SOLOIST_EVENT_AUTH_STATE);
    CHECK(strlen(ev.auth.device_name) == SOLOIST_DEVICE_NAME_CAP - 1U);
}

static void test_event_command_result_and_error(void)
{
    soloist_event_t ev;
    static const char result[] = "{\"type\":\"command_result\",\"command\":\"pause\"}";
    static const char no_cmd[] = "{\"type\":\"command_result\"}";
    static const char err[] = "{\"type\":\"error\",\"message\":\"command requires authentication\"}";
    static const char err_empty[] = "{\"type\":\"error\"}";
    static const char err_ctrl[] = "{\"type\":\"error\",\"message\":\"a\\u001b[31mred\\nline\\u007f\"}";

    CHECK(soloist_parse_event(result, strlen(result), &ev) == SOLOIST_EVENT_COMMAND_RESULT);
    CHECK_STR(ev.command, "pause");

    CHECK(soloist_parse_event(no_cmd, strlen(no_cmd), &ev) == SOLOIST_EVENT_COMMAND_RESULT);
    CHECK_STR(ev.command, "");

    CHECK(soloist_parse_event(err, strlen(err), &ev) == SOLOIST_EVENT_ERROR);
    CHECK_STR(ev.message, "command requires authentication");

    CHECK(soloist_parse_event(err_empty, strlen(err_empty), &ev) == SOLOIST_EVENT_ERROR);
    CHECK(ev.message[0] != '\0');

    /* Terminal escape sequences from the server must be neutralised. */
    CHECK(soloist_parse_event(err_ctrl, strlen(err_ctrl), &ev) == SOLOIST_EVENT_ERROR);
    CHECK_STR(ev.message, "a?[31mred?line?");
}

static void test_event_error_message_truncated(void)
{
    char json[SOLOIST_MESSAGE_CAP * 2U];
    soloist_event_t ev;
    const char head[] = "{\"type\":\"error\",\"message\":\"";
    size_t pos = sizeof(head) - 1U;

    memcpy(json, head, pos);
    memset(json + pos, 'm', SOLOIST_MESSAGE_CAP + 50U);
    pos += SOLOIST_MESSAGE_CAP + 50U;
    memcpy(json + pos, "\"}", 2U);
    pos += 2U;

    CHECK(soloist_parse_event(json, pos, &ev) == SOLOIST_EVENT_ERROR);
    CHECK(strlen(ev.message) == SOLOIST_MESSAGE_CAP - 1U);
}

static void test_event_other_and_invalid(void)
{
    soloist_event_t ev;
    static const char playback[] = "{\"type\":\"playback_state\",\"status\":\"paused\"}";
    static const char unknown[] = "{\"type\":\"something_new\",\"x\":[1,2,3]}";
    static const char no_type[] = "{\"status\":\"paused\"}";
    static const char num_type[] = "{\"type\":5}";
    static const char array[] = "[1,2,3]";
    static const char scalar[] = "42";
    static const char garbage[] = "not json at all";
    static const char truncated[] = "{\"type\":\"error\",\"message\":\"cut";
    static const char embedded_nul[] = "{\"type\":\"playback_state\"}";

    CHECK(soloist_parse_event(playback, strlen(playback), &ev) == SOLOIST_EVENT_OTHER);
    CHECK(soloist_parse_event(unknown, strlen(unknown), &ev) == SOLOIST_EVENT_OTHER);
    CHECK(soloist_parse_event(no_type, strlen(no_type), &ev) == SOLOIST_EVENT_INVALID);
    CHECK(soloist_parse_event(num_type, strlen(num_type), &ev) == SOLOIST_EVENT_INVALID);
    CHECK(soloist_parse_event(array, strlen(array), &ev) == SOLOIST_EVENT_INVALID);
    CHECK(soloist_parse_event(scalar, strlen(scalar), &ev) == SOLOIST_EVENT_INVALID);
    CHECK(soloist_parse_event(garbage, strlen(garbage), &ev) == SOLOIST_EVENT_INVALID);
    CHECK(soloist_parse_event(truncated, strlen(truncated), &ev) == SOLOIST_EVENT_INVALID);
    /* A shorter length must be honoured even if more bytes follow in memory. */
    CHECK(soloist_parse_event(embedded_nul, 10U, &ev) == SOLOIST_EVENT_INVALID);

    CHECK(soloist_parse_event(NULL, 0U, &ev) == SOLOIST_EVENT_INVALID);
    CHECK(soloist_parse_event(playback, 0U, &ev) == SOLOIST_EVENT_INVALID);
    CHECK(soloist_parse_event(playback, strlen(playback), NULL) == SOLOIST_EVENT_INVALID);
}

/* cJSON's nesting limit must turn a stack-exhaustion attempt into a clean reject. */
static void test_event_deep_nesting(void)
{
    const size_t depth = 20000U;
    char *json = (char *)malloc(depth + 1U);
    soloist_event_t ev;

    CHECK(json != NULL);
    if (json == NULL) {
        return;
    }
    memset(json, '[', depth);
    json[depth] = '\0';
    CHECK(soloist_parse_event(json, depth, &ev) == SOLOIST_EVENT_INVALID);
    free(json);
}

/* --------------------------------------------------- RFC 6455 primitives */

typedef struct {
    size_t key_len; /* Length of the 'A'-repeated key, or 0 to use `key`. */
    const char *key;
    const char *accept;
} accept_vector_t;

/* Expected values computed independently with Python hashlib/base64. The
 * lengths hit every SHA-1 padding branch (total input 55, 56, 63, 64, 128 bytes). */
static void test_accept_key_vectors(void)
{
    static const accept_vector_t vectors[] = {
        {0U, "dGhlIHNhbXBsZSBub25jZQ==", "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="}, /* RFC 6455 */
        {0U, "x3JJHMbDL1EzLkh9GBhXDw==", "HSmrc0sMlYUkAGmm5OPpG2HaGWk="},
        {0U, "AQIDBAUGBwgJCgsMDQ4PEA==", "C/0nmHhBztSRGR1CwL6Tf4ZjwpY="},
        {0U, "a", "FtgH8qqfEKHvZKEZYEWkYDhlXNY="},
        {19U, NULL, "aY4PwGcVNJA8APkO5DyVUWJM+GI="},
        {20U, NULL, "/3M+5HFywElctYU7s1JYO+XV104="},
        {27U, NULL, "2BZIPevWfZOFaLG1FsacOwB6ubU="},
        {28U, NULL, "z3ycwt5uBPzmknp00S5pVy2s9vQ="},
        {92U, NULL, "quoVo5P0BXK1yKxJubjcvtUtbIE="},
    };
    size_t i;

    for (i = 0U; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
        char key[128];
        char accept[32];

        if (vectors[i].key != NULL) {
            (void)snprintf(key, sizeof(key), "%s", vectors[i].key);
        } else {
            memset(key, 'A', vectors[i].key_len);
            key[vectors[i].key_len] = '\0';
        }
        CHECK(ws_compute_accept_key(key, accept, sizeof(accept)) == 0);
        CHECK_STR(accept, vectors[i].accept);
    }
}

static void test_accept_key_argument_checks(void)
{
    char accept[32];
    char long_key[600];

    memset(long_key, 'k', sizeof(long_key) - 1U);
    long_key[sizeof(long_key) - 1U] = '\0';

    CHECK(ws_compute_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept, 28U) != 0); /* needs 29 */
    CHECK(ws_compute_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept, 29U) == 0);
    CHECK(ws_compute_accept_key(NULL, accept, sizeof(accept)) != 0);
    CHECK(ws_compute_accept_key("", accept, sizeof(accept)) != 0);
    CHECK(ws_compute_accept_key("abc", NULL, sizeof(accept)) != 0);
    CHECK(ws_compute_accept_key(long_key, accept, sizeof(accept)) != 0);
}

/* Returns the number of header bytes preceding the payload for a masked frame. */
static size_t frame_header_len(const uint8_t *frame)
{
    const unsigned int marker = frame[1] & 0x7FU;

    if (marker == 126U) {
        return 2U + 2U + 4U;
    }
    if (marker == 127U) {
        return 2U + 8U + 4U;
    }
    return 2U + 4U;
}

static void check_frame(size_t payload_len, unsigned int expected_marker, size_t expected_header)
{
    char *payload = (char *)malloc(payload_len + 1U);
    uint8_t *frame = NULL;
    size_t frame_len = 0U;
    size_t i;
    size_t header;
    const uint8_t *mask;
    bool roundtrip = true;

    CHECK(payload != NULL);
    if (payload == NULL) {
        return;
    }
    for (i = 0U; i < payload_len; ++i) {
        payload[i] = (char)('a' + (int)(i % 23U));
    }

    CHECK(ws_encode_text_frame(payload, payload_len, &frame, &frame_len) == 0);
    CHECK(frame != NULL);
    if (frame == NULL) {
        free(payload);
        return;
    }

    CHECK(frame[0] == 0x81U);        /* FIN + text opcode, no RSV bits. */
    CHECK((frame[1] & 0x80U) != 0U); /* RFC 6455 5.3: client frames are always masked. */
    CHECK((frame[1] & 0x7FU) == expected_marker || expected_marker < 126U);
    header = frame_header_len(frame);
    CHECK(header == expected_header);
    CHECK(frame_len == header + payload_len);

    if (expected_marker < 126U) {
        CHECK((size_t)(frame[1] & 0x7FU) == payload_len);
    } else if (expected_marker == 126U) {
        CHECK((((size_t)frame[2] << 8) | (size_t)frame[3]) == payload_len);
    } else {
        uint64_t decoded = 0U;

        for (i = 0U; i < 8U; ++i) {
            decoded = (decoded << 8) | (uint64_t)frame[2U + i];
        }
        CHECK(decoded == (uint64_t)payload_len);
    }

    mask = frame + header - 4U;
    for (i = 0U; i < payload_len; ++i) {
        if ((uint8_t)(frame[header + i] ^ mask[i % 4U]) != (uint8_t)payload[i]) {
            roundtrip = false;
            break;
        }
    }
    CHECK(roundtrip);

    free(frame);
    free(payload);
}

static void test_frame_encoding_lengths(void)
{
    check_frame(0U, 0U, 6U);
    check_frame(5U, 5U, 6U);
    check_frame(125U, 125U, 6U);      /* last 7-bit length */
    check_frame(126U, 126U, 8U);      /* first 16-bit length */
    check_frame(300U, 126U, 8U);
    check_frame(65535U, 126U, 8U);    /* last 16-bit length */
    check_frame(65536U, 127U, 14U);   /* first 64-bit length == SPOTIC_MAX_WS_FRAME_BYTES */
}

static void test_frame_encoding_limits_and_args(void)
{
    uint8_t *frame = NULL;
    size_t frame_len = 0U;

    CHECK(SPOTIC_MAX_WS_FRAME_BYTES == 65536U);
    CHECK(ws_encode_text_frame(NULL, (size_t)SPOTIC_MAX_WS_FRAME_BYTES + 1U, &frame,
                               &frame_len) != 0);
    CHECK(frame == NULL);
    CHECK(ws_encode_text_frame(NULL, 1U, &frame, &frame_len) != 0); /* NULL payload, len > 0 */
    CHECK(ws_encode_text_frame("x", 1U, NULL, &frame_len) != 0);
    CHECK(ws_encode_text_frame("x", 1U, &frame, NULL) != 0);
}

/* Every frame must carry a fresh mask key (RFC 6455 5.3). */
static void test_frame_mask_keys_are_fresh(void)
{
    uint8_t first_mask[4] = {0U, 0U, 0U, 0U};
    bool differs = false;
    int i;

    for (i = 0; i < 8; ++i) {
        uint8_t *frame = NULL;
        size_t frame_len = 0U;

        CHECK(ws_encode_text_frame("same payload", 12U, &frame, &frame_len) == 0);
        if (frame == NULL) {
            return;
        }
        if (i == 0) {
            memcpy(first_mask, frame + 2, 4U);
        } else if (memcmp(first_mask, frame + 2, 4U) != 0) {
            differs = true;
        }
        free(frame);
    }
    CHECK(differs);
}

static void test_ws_connect_rejects_bad_arguments(void)
{
    spotic_ws_t ws;

    ws.sock = SPOTIC_INVALID_SOCKET;
    ws.is_open = false;

    CHECK(ws_connect(NULL, "127.0.0.1", 9090U, 100U) != 0);
    CHECK(ws_connect(&ws, NULL, 9090U, 100U) != 0);
    CHECK(ws_connect(&ws, "", 9090U, 100U) != 0);
    CHECK(ws_connect(&ws, "127.0.0.1", 0U, 100U) != 0);
    /* Header-injection defence: CR/LF/space/control bytes never reach the socket. */
    CHECK(ws_connect(&ws, "127.0.0.1\r\nX-Evil: 1", 9090U, 100U) != 0);
    CHECK(ws_connect(&ws, "host name", 9090U, 100U) != 0);
    CHECK(ws_connect(&ws, "host\x01", 9090U, 100U) != 0);
    CHECK(!ws.is_open);
    CHECK(ws.sock == SPOTIC_INVALID_SOCKET);
}

static void test_ws_closed_context_is_inert(void)
{
    spotic_ws_t ws;
    char *text = (char *)0x1; /* Must be reset to NULL by ws_recv_text(). */
    size_t len = 99U;

    ws.sock = SPOTIC_INVALID_SOCKET;
    ws.is_open = false;

    CHECK(ws_send_text(&ws, "x", 1U) != 0);
    CHECK(ws_send_text(NULL, "x", 1U) != 0);
    CHECK(ws_recv_text(&ws, &text, &len) != 0);
    CHECK(text == NULL);
    CHECK(len == 0U);
    CHECK(ws_recv_text(&ws, NULL, NULL) != 0);
    ws_close(&ws); /* Idempotent and safe on a never-opened context. */
    ws_close(&ws);
    ws_close(NULL);
    CHECK(ws.sock == SPOTIC_INVALID_SOCKET);
}

/* --------------------------------------------------------------- platform */

static void test_platform_random(void)
{
    uint8_t a[32];
    uint8_t b[32];
    uint8_t zero[32];

    memset(a, 0, sizeof(a));
    memset(b, 0, sizeof(b));
    memset(zero, 0, sizeof(zero));

    CHECK(platform_random_bytes(a, sizeof(a)) == 0);
    CHECK(platform_random_bytes(b, sizeof(b)) == 0);
    CHECK(memcmp(a, zero, sizeof(a)) != 0);
    CHECK(memcmp(a, b, sizeof(a)) != 0);
    CHECK(platform_random_bytes(NULL, 0U) == 0);
    CHECK(platform_random_bytes(NULL, 4U) != 0);
}

static void test_platform_clock_and_close(void)
{
    const uint64_t t1 = platform_now_ms();
    const uint64_t t2 = platform_now_ms();
    spotic_socket_t sock = SPOTIC_INVALID_SOCKET;

    CHECK(t2 >= t1);
    platform_tcp_close(&sock);
    CHECK(sock == SPOTIC_INVALID_SOCKET);
    platform_tcp_close(NULL);
}

static void test_platform_connect_rejects_bad_arguments(void)
{
    spotic_socket_t sock = SPOTIC_INVALID_SOCKET;

    CHECK(platform_tcp_connect("127.0.0.1", 9090U, 100U, NULL) != 0);
    CHECK(platform_tcp_connect(NULL, 9090U, 100U, &sock) != 0);
    CHECK(sock == SPOTIC_INVALID_SOCKET);
    CHECK(platform_tcp_connect("", 9090U, 100U, &sock) != 0);
    CHECK(platform_tcp_connect("127.0.0.1", 0U, 100U, &sock) != 0);
    CHECK(platform_tcp_connect("127.0.0.1", 9090U, 0U, &sock) != 0);
    CHECK(platform_tcp_send_all(SPOTIC_INVALID_SOCKET, (const uint8_t *)"x", 1U) != 0);
    CHECK(platform_tcp_recv_exact(SPOTIC_INVALID_SOCKET, (uint8_t *)&sock, 1U) != 0);
}

static void make_path(char *out, size_t cap, const char *root, const char *suffix)
{
    const int written = snprintf(out, cap, "%s/%s", root, suffix);

    if (written <= 0 || (size_t)written >= cap) {
        out[0] = '\0';
    }
}

static bool write_file(const char *path, const char *content)
{
    FILE *f = fopen(path, "wb");
    bool ok;

    if (f == NULL) {
        return false;
    }
    ok = fwrite(content, 1U, strlen(content), f) == strlen(content);
    return (fclose(f) == 0) && ok;
}

/* Filesystem helpers. Scratch data lives under tmp/ (or $SPOTIC_TEST_TMPDIR) and
 * is removed again, honouring "no artifacts outside tmp/". */
static void test_platform_files_and_dirs(void)
{
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    char deep[512];
    char level_b[512];
    char level_a[512];
    char base[512];
    char file[512];
    char empty[512];
    char missing[512];
    char under_file[512];
    char buf[16];
    size_t len = 0U;

    make_path(base, sizeof(base), root, "case");
    make_path(level_a, sizeof(level_a), base, "a");
    make_path(level_b, sizeof(level_b), level_a, "b");
    make_path(deep, sizeof(deep), level_b, "c");
    make_path(file, sizeof(file), level_a, "data.txt");
    make_path(empty, sizeof(empty), level_a, "empty.txt");
    make_path(missing, sizeof(missing), level_a, "absent.txt");
    make_path(under_file, sizeof(under_file), file, "sub");

    /* mkdir -p semantics: nested creation, then idempotency. */
    CHECK(platform_ensure_dir(deep) == 0);
    CHECK(platform_ensure_dir(deep) == 0);
    CHECK(platform_ensure_dir(level_a) == 0);
    CHECK(platform_ensure_dir(NULL) != 0);
    CHECK(platform_ensure_dir("") != 0);

    /* read_file contract: 0 ok, 1 missing, -1 error/too large. */
    CHECK(write_file(file, "hello\n"));
    CHECK(platform_read_file(file, buf, sizeof(buf), &len) == 0 && len == 6U);
    CHECK(len == 6U && memcmp(buf, "hello\n", 6U) == 0);
    CHECK(platform_read_file(file, buf, 6U, &len) == 0 && len == 6U); /* exact fit */
    CHECK(platform_read_file(file, buf, 5U, &len) == -1);             /* one byte too large */
    CHECK(platform_read_file(missing, buf, sizeof(buf), &len) == 1);
    CHECK(platform_read_file(file, buf, sizeof(buf), NULL) == 0);     /* out_len optional */
    CHECK(platform_read_file(NULL, buf, sizeof(buf), &len) != 0);
    CHECK(platform_read_file(file, NULL, sizeof(buf), &len) != 0);
    CHECK(platform_read_file(file, buf, 0U, &len) != 0);
    CHECK(write_file(empty, ""));
    CHECK(platform_read_file(empty, buf, sizeof(buf), &len) == 0 && len == 0U);
    CHECK(platform_read_file(level_b, buf, sizeof(buf), &len) == -1); /* a directory is an error, not "absent" */

    /* A regular file must never be mistaken for a directory. */
    CHECK(platform_ensure_dir(file) != 0);
    CHECK(platform_ensure_dir(under_file) != 0);

    (void)remove(file);
    (void)remove(empty);
    (void)TEST_RMDIR(deep);
    (void)TEST_RMDIR(level_b);
    (void)TEST_RMDIR(level_a);
    (void)TEST_RMDIR(base);
}

/* ------------------------------------------------------------------- main */

int main(void)
{
    test_uri_valid();
    test_uri_invalid();
    test_uri_length_limits();

    test_command_json_play_with_uri();
    test_command_json_play_resume();
    test_command_json_pause();
    test_command_json_rejects_unknown();
    test_command_json_escapes_hostile_uri();

    test_event_auth_state();
    test_event_auth_state_truncates_device_name();
    test_event_command_result_and_error();
    test_event_error_message_truncated();
    test_event_other_and_invalid();
    test_event_deep_nesting();

    test_accept_key_vectors();
    test_accept_key_argument_checks();
    test_frame_encoding_lengths();
    test_frame_encoding_limits_and_args();
    test_frame_mask_keys_are_fresh();
    test_ws_connect_rejects_bad_arguments();
    test_ws_closed_context_is_inert();

    test_platform_random();
    test_platform_clock_and_close();
    test_platform_connect_rejects_bad_arguments();
    test_platform_files_and_dirs();

    if (g_failures == 0U) {
        printf("OK: %u checks passed\n", g_checks);
        return 0;
    }
    printf("FAILED: %u of %u checks\n", g_failures, g_checks);
    return 1;
}
