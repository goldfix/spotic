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
#include "crypto_util.h"
#include "endpoint.h"
#include "http_client.h"
#include "library_store.h"
#include "platform.h"
#include "soloist_install.h"
#include "soloist_proto.h"
#include "spotify_api.h"
#include "spotify_auth.h"
#include "spotify_common.h"
#include "uri_parser.h"
#include "ws_client.h"

#include <stdbool.h>
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
        "spotify:artist:4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:station:artist:4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:station:track:0DiWol3AO6WpXZgp0goxAV",
        "spotify:station:artist:a",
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
    CHECK_STR(spotic_uri_type(valid_uris[4]), "artist");
    CHECK_STR(spotic_uri_type(valid_uris[5]), "station:artist");
    CHECK_STR(spotic_uri_type(valid_uris[6]), "station:track");
    CHECK_STR(spotic_uri_type(valid_uris[7]), "station:artist");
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
        "spotify:user:foo",
        "spotify:show:512ojhOuo1ktJprKbVcKyQ",
        "spotify:station:4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:station:album:4m2880jivSbbyEGAKfITCa",
        "spotify:station:playlist:37i9dQZF1DXcBWIGoYBM5M",
        "spotify:station:episode:512ojhOuo1ktJprKbVcKyQ",
        "spotify:station:show:4rOoJ6Egrf8K2IrywzwOMk",
        "spotify:station:station:4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:station:artist",
        "spotify:station:artist:",
        "spotify:station:track:",
        "spotify:station:",
        "spotify:station::4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:station:artist:abc:def",
        "spotify:station:artist:track:4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:artist:abc:def",
        "spotify:artist:",
        "spotify:STATION:artist:4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:station:ARTIST:4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:station:artist:abc\"def",
        "spotify:station:artist:abc def",
        "spotify:station:artist:abc\ndef",
        "spotify:station:track:abc_def",
        "spotify:station:track:abc-def",
        "spotify:stationartist:4tZwfgrHOc3mvqYlEYSvVi",
        "spotify:artist4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi",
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
    /* validate and type share one parser: they agree on every rejected input. */
    for (i = 0U; i < sizeof(invalid_uris) / sizeof(invalid_uris[0]); ++i) {
        CHECK(spotic_uri_type(invalid_uris[i]) == NULL);
    }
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

    /* Radio URIs: the longest valid one is 23 + 64 = 87 bytes; 65 id characters are refused. */
    {
        const char station[] = "spotify:station:artist:";
        const size_t station_len = sizeof(station) - 1U;

        memcpy(uri, station, station_len);
        memset(uri + station_len, 'a', SPOTIC_MAX_URI_ID_LEN);
        uri[station_len + SPOTIC_MAX_URI_ID_LEN] = '\0';
        CHECK(strlen(uri) == 87U && spotic_validate_uri(uri) == 0);
        CHECK_STR(spotic_uri_type(uri), "station:artist");
        uri[station_len + SPOTIC_MAX_URI_ID_LEN] = 'a';
        uri[station_len + SPOTIC_MAX_URI_ID_LEN + 1U] = '\0';
        CHECK(spotic_validate_uri(uri) != 0 && spotic_uri_type(uri) == NULL);
    }
}

static void test_build_station_uri(void)
{
    static const char artist_station[] = "spotify:station:artist:4tZwfgrHOc3mvqYlEYSvVi";
    static const char track_station[] = "spotify:station:track:0DiWol3AO6WpXZgp0goxAV";
    char buf[SPOTIC_MAX_URI_LEN];
    char exact[sizeof(artist_station)];
    char tiny[sizeof(artist_station) - 1U];
    char long_input[SPOTIC_MAX_URI_LEN + 8U];
    static const char *const bad_seeds[] = {"album", "playlist", "episode", "show", "station", "", "ARTIST", "artist:", NULL};
    static const char *const bad_inputs[] = {NULL,
                                              "",
                                              "abc:def",
                                              "abc\"def",
                                              "a b",
                                              "../me",
                                              "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi",
                                              "spotify:track:0DiWol3AO6WpXZgp0goxAV",
                                              "spotify:artist:",
                                              "spotify:artist:abc:def",
                                              "spotify:station:artist:4tZwfgrHOc3mvqYlEYSvVi",
                                              "SPOTIFY:artist:4tZwfgrHOc3mvqYlEYSvVi"};
    size_t i;

    /* Bare ids and matching URIs give the same canonical, playable station URI. */
    CHECK(spotic_build_station_uri("artist", "4tZwfgrHOc3mvqYlEYSvVi", buf, sizeof(buf)) == 0);
    CHECK_STR(buf, artist_station);
    CHECK(spotic_validate_uri(buf) == 0);
    CHECK(spotic_build_station_uri("artist", "spotify:artist:4tZwfgrHOc3mvqYlEYSvVi", buf, sizeof(buf)) == 0);
    CHECK_STR(buf, artist_station);
    CHECK(spotic_build_station_uri("track", "0DiWol3AO6WpXZgp0goxAV", buf, sizeof(buf)) == 0);
    CHECK_STR(buf, track_station);
    CHECK_STR(spotic_uri_type(buf), "station:track");
    CHECK(spotic_build_station_uri("track", "spotify:track:0DiWol3AO6WpXZgp0goxAV", buf, sizeof(buf)) == 0);
    CHECK_STR(buf, track_station);

    /* Exact capacity (string + NUL) works, one byte less does not. */
    CHECK(spotic_build_station_uri("artist", "4tZwfgrHOc3mvqYlEYSvVi", exact, sizeof(exact)) == 0);
    CHECK_STR(exact, artist_station);
    memset(tiny, 'S', sizeof(tiny));
    CHECK(spotic_build_station_uri("artist", "4tZwfgrHOc3mvqYlEYSvVi", tiny, sizeof(tiny)) == -1);
    CHECK(tiny[0] == 'S' && tiny[sizeof(tiny) - 1U] == 'S');  /* not even partially written */

    /* Failures leave the destination untouched. */
    for (i = 0U; i < sizeof(bad_seeds) / sizeof(bad_seeds[0]); ++i) {
        (void)snprintf(buf, sizeof(buf), "%s", "keep");
        CHECK(spotic_build_station_uri(bad_seeds[i], "4tZwfgrHOc3mvqYlEYSvVi", buf, sizeof(buf)) == -1);
        CHECK_STR(buf, "keep");
    }
    for (i = 0U; i < sizeof(bad_inputs) / sizeof(bad_inputs[0]); ++i) {
        (void)snprintf(buf, sizeof(buf), "%s", "keep");
        CHECK(spotic_build_station_uri("artist", bad_inputs[i], buf, sizeof(buf)) == -1);
        CHECK_STR(buf, "keep");
    }
    (void)snprintf(buf, sizeof(buf), "%s", "keep");
    CHECK(spotic_build_station_uri("track", "spotify:artist:4tZwfgrHOc3mvqYlEYSvVi", buf, sizeof(buf)) == -1);
    CHECK_STR(buf, "keep");
    memset(long_input, 'a', sizeof(long_input));
    long_input[SPOTIC_MAX_URI_ID_LEN + 1U] = '\0';  /* 65 characters */
    CHECK(spotic_build_station_uri("artist", long_input, buf, sizeof(buf)) == -1);
    CHECK_STR(buf, "keep");
    long_input[SPOTIC_MAX_URI_ID_LEN] = '\0';  /* 64 characters: the longest id, 87-byte result */
    CHECK(spotic_build_station_uri("artist", long_input, buf, sizeof(buf)) == 0);
    CHECK(strlen(buf) == 87U && spotic_validate_uri(buf) == 0);
    CHECK(spotic_build_station_uri("artist", "4tZwfgrHOc3mvqYlEYSvVi", buf, 0U) == -1);
    CHECK(spotic_build_station_uri("artist", "4tZwfgrHOc3mvqYlEYSvVi", NULL, sizeof(buf)) == -1);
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

    CHECK(soloist_parse_event(playback, strlen(playback), &ev) == SOLOIST_EVENT_PLAYBACK_STATE);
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

/* ------------------------------------------------------ Iteration 2 modules */

static const char *g_self_path = NULL; /* argv[0]: the tests re-run this binary as a child */

/* Child modes: this very executable doubles as a portable helper program, so the
 * process tests need neither a shell nor any external tool. */
static int tui_child_main(const char *mode);

static int child_main(int argc, char **argv)
{
    char line[128];

    if (argc < 2 || strncmp(argv[1], "--child-", 8U) != 0) {
        return -1;
    }
    if (strcmp(argv[1], "--child-echo") == 0) {
        fputs("hello-out\n", stdout);
        (void)fflush(stdout);
        fputs("hello-err\n", stderr);
        return 7;
    }
    if (strcmp(argv[1], "--child-cat") == 0) {
        if (fgets(line, (int)sizeof(line), stdin) == NULL) {
            return 2;
        }
        printf("got:%s", line);
        return 0;
    }
    if (strcmp(argv[1], "--child-sleep") == 0) {
        platform_sleep_ms(30000U);
        return 0;
    }
    if (strcmp(argv[1], "--child-exit3") == 0) {
        fputs("child-log-line\n", stdout);
        return 3;
    }
    if (strcmp(argv[1], "--child-args") == 0) {
        int i;

        for (i = 2; i < argc; ++i) {
            printf("[%s]", argv[i]);
        }
        return 0;
    }
    {
        const int rc = tui_child_main(argv[1]);

        if (rc >= 0) {
            return rc;
        }
    }
    return 99;
}

static spotic_pid_t current_pid(void)
{
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return getpid();
#endif
}

static void test_event_playback_state(void)
{
    soloist_event_t ev;
    static const char playing[] = "{\"type\":\"playback_state\",\"status\":\"playing\",\"volume\":5}";
    static const char no_status[] = "{\"type\":\"playback_state\"}";
    static const char escape[] = "{\"type\":\"playback_state\",\"status\":\"pl\\u001b[31may\"}";
    static const char numeric[] = "{\"type\":\"playback_state\",\"status\":7}";
    static const char long_status[] =
        "{\"type\":\"playback_state\",\"status\":\"abcdefghijklmnopqrstuvwxyz\"}";
    char *json = NULL;

    CHECK(soloist_parse_event(playing, strlen(playing), &ev) == SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK_STR(ev.playback_status, "playing");
    CHECK(soloist_parse_event(no_status, strlen(no_status), &ev) == SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(ev.playback_status[0] == '\0');
    CHECK(soloist_parse_event(numeric, strlen(numeric), &ev) == SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(ev.playback_status[0] == '\0');
    CHECK(soloist_parse_event(escape, strlen(escape), &ev) == SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(strchr(ev.playback_status, 0x1B) == NULL);
    CHECK(soloist_parse_event(long_status, strlen(long_status), &ev) ==
          SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(strlen(ev.playback_status) == SOLOIST_STATUS_CAP - 1U);

    CHECK_STR(soloist_command_name(SOLOIST_CMD_GET_STATE), "get_state");
    json = soloist_build_command_json(SOLOIST_CMD_GET_STATE, NULL);
    CHECK(json != NULL && strcmp(json, "{\"type\":\"command\",\"command\":\"get_state\"}") == 0);
    free(json);

    CHECK_STR(soloist_command_name(SOLOIST_CMD_GET_AUTH_STATE), "get_auth_state");
    json = soloist_build_command_json(SOLOIST_CMD_GET_AUTH_STATE, NULL);
    CHECK(json != NULL && strcmp(json, "{\"type\":\"command\",\"command\":\"get_auth_state\"}") == 0);
    free(json);

    {
        soloist_auth_state_t already = {true, false, "x"};
        spotic_ws_t idle;

        memset(&idle, 0, sizeof(idle));
        idle.sock = SPOTIC_INVALID_SOCKET;
        /* No socket traffic when the session is already logged in; bad arguments are rejected. */
        CHECK(soloist_wait_logged_in(NULL, &already, 0U) == SOLOIST_ERR_PROTOCOL);
        CHECK(soloist_wait_logged_in(&idle, NULL, 0U) == SOLOIST_ERR_PROTOCOL);
        CHECK(soloist_wait_logged_in(&idle, &already, SOLOIST_LOGIN_GRACE_MS) == SOLOIST_OK);
    }
}

static void test_endpoint_helpers(void)
{
    unsigned long value = 0UL;
    uint16_t port = 0U;
    char addr[32];
    char big[ENDPOINT_MAX_ADDR_LEN + 2U];

    CHECK(endpoint_parse_uint("0", 10UL, &value) && value == 0UL);
    CHECK(endpoint_parse_uint("10", 10UL, &value) && value == 10UL);
    CHECK(!endpoint_parse_uint("11", 10UL, &value));
    CHECK(!endpoint_parse_uint("", 10UL, &value));
    CHECK(!endpoint_parse_uint("+1", 10UL, &value));
    CHECK(!endpoint_parse_uint("-1", 10UL, &value));
    CHECK(!endpoint_parse_uint(" 1", 10UL, &value));
    CHECK(!endpoint_parse_uint("1x", 10UL, &value));
    CHECK(!endpoint_parse_uint(NULL, 10UL, &value));
    CHECK(!endpoint_parse_uint("1", 10UL, NULL));
    CHECK(!endpoint_parse_uint("99999999999999999999999", 4294967295UL, &value)); /* no wraparound */
    CHECK(!endpoint_parse_uint("9999999999", 2147483647UL, &value)); /* 32-bit wrap would give 1410065407 */
    CHECK(endpoint_parse_uint("2147483647", 2147483647UL, &value) && value == 2147483647UL);
    CHECK(!endpoint_parse_uint("2147483648", 2147483647UL, &value));
    CHECK(endpoint_parse_uint("4294967295", 4294967295UL, &value) && value == 4294967295UL);
    CHECK(!endpoint_parse_uint("4294967296", 4294967295UL, &value));
    CHECK(endpoint_parse_uint("0", 0UL, &value) && !endpoint_parse_uint("1", 0UL, &value));

    CHECK(endpoint_parse_port("1", &port) && port == 1U);
    CHECK(endpoint_parse_port("65535", &port) && port == 65535U);
    CHECK(!endpoint_parse_port("0", &port));
    CHECK(!endpoint_parse_port("65536", &port));
    CHECK(!endpoint_parse_port("08x", &port));
    CHECK(!endpoint_parse_port(NULL, &port));

    CHECK(endpoint_validate_addr("127.0.0.1"));
    CHECK(endpoint_validate_addr("::1"));
    CHECK(endpoint_validate_addr("my-host.example"));
    CHECK(!endpoint_validate_addr(""));
    CHECK(!endpoint_validate_addr(NULL));
    CHECK(!endpoint_validate_addr("host name"));
    CHECK(!endpoint_validate_addr("host\r\nX: y"));
    CHECK(!endpoint_validate_addr("a/b"));
    memset(big, 'a', sizeof(big));
    big[ENDPOINT_MAX_ADDR_LEN] = '\0';
    CHECK(endpoint_validate_addr(big));
    big[ENDPOINT_MAX_ADDR_LEN] = 'a';
    big[ENDPOINT_MAX_ADDR_LEN + 1U] = '\0';
    CHECK(!endpoint_validate_addr(big));

    (void)snprintf(addr, sizeof(addr), "%s", "0.0.0.0");
    endpoint_map_wildcard(addr, sizeof(addr));
    CHECK_STR(addr, "127.0.0.1");
    (void)snprintf(addr, sizeof(addr), "%s", "::");
    endpoint_map_wildcard(addr, sizeof(addr));
    CHECK_STR(addr, "::1");
    (void)snprintf(addr, sizeof(addr), "%s", "10.0.0.1");
    endpoint_map_wildcard(addr, sizeof(addr));
    CHECK_STR(addr, "10.0.0.1");
    (void)snprintf(addr, 8U, "%s", "0.0.0.0"); /* loopback literal would not fit: untouched */
    endpoint_map_wildcard(addr, 8U);
    CHECK_STR(addr, "0.0.0.0");
    endpoint_map_wildcard(NULL, 0U); /* must not crash */
}

static void test_endpoint_files(void)
{
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    char dir[SPOTIC_PATH_CAP];
    char addr_file[SPOTIC_PATH_CAP];
    char port_file[SPOTIC_PATH_CAP];
    char value[32];
    endpoint_t ep;

    CHECK(platform_path_join(dir, sizeof(dir), root, "endpoint") == 0);
    CHECK(platform_path_join(addr_file, sizeof(addr_file), dir, "ws.addr") == 0);
    CHECK(platform_path_join(port_file, sizeof(port_file), dir, "ws.port") == 0);
    CHECK(platform_ensure_dir(dir) == 0);

    CHECK(endpoint_load(dir, &ep) == 1); /* nothing published yet */
    CHECK(write_file(addr_file, "  127.0.0.1\r\n"));
    CHECK(endpoint_load(dir, &ep) == 1); /* port still missing */
    CHECK(write_file(port_file, "51092\n"));
    CHECK(endpoint_load(dir, &ep) == 0 && ep.port == 51092U);
    CHECK_STR(ep.addr, "127.0.0.1");

    CHECK(write_file(addr_file, "0.0.0.0"));
    CHECK(endpoint_load(dir, &ep) == 0);
    CHECK_STR(ep.addr, "127.0.0.1");
    CHECK(write_file(addr_file, "bad host"));
    CHECK(endpoint_load(dir, &ep) == -1);
    CHECK(write_file(addr_file, "127.0.0.1"));
    CHECK(write_file(port_file, "99999"));
    CHECK(endpoint_load(dir, &ep) == -1);
    CHECK(write_file(port_file, ""));
    CHECK(endpoint_load(dir, &ep) == -1);
    CHECK(endpoint_load(NULL, &ep) == -1);
    CHECK(endpoint_load(dir, NULL) == -1);

    CHECK(write_file(addr_file, "  \n"));
    CHECK(endpoint_read_value(addr_file, value, sizeof(value)) == -1);
    CHECK(write_file(addr_file, "12345678"));
    CHECK(endpoint_read_value(addr_file, value, 8U) == -1);  /* needs room for the terminator */
    CHECK(endpoint_read_value(addr_file, value, 9U) == 0);

    {
        /* An embedded NUL must not shorten the value into something that validates. */
        static const char with_nul[] = {'9', '0', '9', '0', '\0', 'x', '\n'};
        FILE *file = fopen(port_file, "wb");

        CHECK(file != NULL);
        if (file != NULL) {
            CHECK(fwrite(with_nul, 1U, sizeof(with_nul), file) == sizeof(with_nul));
            (void)fclose(file);
        }
        CHECK(endpoint_read_value(port_file, value, sizeof(value)) == -1);
        CHECK(write_file(port_file, "9090"));
        CHECK(endpoint_load(dir, &ep) == 0 && ep.port == 9090U);
    }

    (void)platform_remove_dir_recursive(dir);
}

static void test_soloist_install_helpers(void)
{
    soloist_asset_info_t asset;
    char path[64];
    char small[8];
    size_t url_len;
    size_t name_len;

    CHECK(soloist_get_platform_asset(NULL) == -1);
    if (soloist_get_platform_asset(&asset) == 0) {
        url_len = strlen(asset.url);
        name_len = strlen(asset.archive_name);
        CHECK(strncmp(asset.url, "https://soloist-builds.spotifycdn.com/soloist_release_", 54U) == 0);
        CHECK(url_len > name_len && strcmp(asset.url + (url_len - name_len), asset.archive_name) == 0);
        CHECK(asset.is_zip == (name_len > 4U && strcmp(asset.archive_name + name_len - 4U, ".zip") == 0));
        CHECK(asset.is_zip || strstr(asset.archive_name, ".tar.gz") != NULL);
#if defined(_WIN32)
        CHECK(asset.is_zip && strcmp(asset.binary_name, "soloist.exe") == 0);
#else
        CHECK(!asset.is_zip && strcmp(asset.binary_name, "soloist") == 0);
#endif
    }

    CHECK(soloist_get_binary_path("base", path, sizeof(path)) == 0);
#if defined(_WIN32)
    CHECK_STR(path, "base\\soloist.exe");
#else
    CHECK_STR(path, "base/soloist");
#endif
    CHECK(soloist_get_binary_path("base/", path, sizeof(path)) == 0); /* no doubled separator */
    CHECK(strstr(path, "//") == NULL);
    CHECK(soloist_get_binary_path("base", small, sizeof(small)) == -1); /* does not fit */
    CHECK(soloist_get_binary_path(NULL, path, sizeof(path)) == -1);
    CHECK(soloist_get_binary_path("base", NULL, 8U) == -1);
    CHECK(soloist_get_binary_path("", path, sizeof(path)) == -1);

    CHECK(soloist_validate_download_url("https://example.com/a.zip") == 0);
    CHECK(soloist_validate_download_url("http://127.0.0.1:8000/a.zip") == 0);
    CHECK(soloist_validate_download_url("http://localhost:8000/a.zip") == 0);
    CHECK(soloist_validate_download_url("http://example.com/a.zip") == -1);
    CHECK(soloist_validate_download_url("http://127.0.0.1/a.zip") == -1);     /* port required */
    CHECK(soloist_validate_download_url("http://127.0.0.1.evil.com/a") == -1);
    CHECK(soloist_validate_download_url("ftp://example.com/a") == -1);
    CHECK(soloist_validate_download_url("file:///etc/passwd") == -1);
    CHECK(soloist_validate_download_url("-o/etc/passwd") == -1);
    CHECK(soloist_validate_download_url("https://example.com/a b") == -1);
    CHECK(soloist_validate_download_url("https://example.com/a\nb") == -1);
    CHECK(soloist_validate_download_url("https://example.com/a\"b") == -1);
    CHECK(soloist_validate_download_url("") == -1);
    CHECK(soloist_validate_download_url(NULL) == -1);
}

static void test_platform_paths_and_zero(void)
{
    char out[16];
    unsigned char secret[8];
    size_t i;
    bool all_zero = true;

    CHECK(platform_path_join(out, sizeof(out), "a", "b") == 0);
    CHECK(out[0] == 'a' && out[1] == SPOTIC_PATH_SEP && out[2] == 'b' && out[3] == '\0');
    CHECK(platform_path_join(out, sizeof(out), "a/", "b") == 0 && strcmp(out, "a/b") == 0);
    CHECK(platform_path_join(out, sizeof(out), "a\\", "b") == 0 && strcmp(out, "a\\b") == 0);
    CHECK(platform_path_join(out, 4U, "a", "bcd") == -1);  /* "a?bcd" needs 6 bytes */
    CHECK(platform_path_join(out, 5U, "a", "bc") == 0);    /* exact fit: "a?bc\0" */
    CHECK(platform_path_join(out, 4U, "a", "bc") == -1);   /* one byte short */
    CHECK(platform_path_join(out, sizeof(out), "", "b") == -1);
    CHECK(platform_path_join(NULL, sizeof(out), "a", "b") == -1);
    CHECK(platform_path_join(out, 0U, "a", "b") == -1);
    CHECK(platform_path_join(out, sizeof(out), NULL, "b") == -1);
    CHECK(platform_path_join(out, sizeof(out), "a", NULL) == -1);

    memset(secret, 0xA5, sizeof(secret));
    platform_secure_zero(secret, sizeof(secret));
    for (i = 0U; i < sizeof(secret); ++i) {
        all_zero = all_zero && secret[i] == 0U;
    }
    CHECK(all_zero);
    memset(secret, 0xA5, sizeof(secret));
    platform_secure_zero(secret, 3U);
    CHECK(secret[2] == 0U && secret[3] == 0xA5U); /* exactly len bytes */
    platform_secure_zero(NULL, 0U);               /* must not crash */
    platform_secure_zero(NULL, 4U);
}

typedef struct {
    unsigned files;
    unsigned dirs;
    unsigned links;
    bool stop_after_first;
} list_count_t;

static int count_entry(const char *name, platform_entry_kind_t kind, void *ctx)
{
    list_count_t *count = (list_count_t *)ctx;

    CHECK(strcmp(name, ".") != 0 && strcmp(name, "..") != 0);
    if (kind == PLATFORM_ENTRY_DIR) {
        ++count->dirs;
    } else if (kind == PLATFORM_ENTRY_LINK) {
        ++count->links;
    } else {
        ++count->files;
    }
    return count->stop_after_first ? 1 : 0;
}

static void test_platform_fs_helpers(void)
{
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    char base[SPOTIC_PATH_CAP];
    char nested[SPOTIC_PATH_CAP];
    char file_a[SPOTIC_PATH_CAP];
    char file_b[SPOTIC_PATH_CAP];
    char file_c[SPOTIC_PATH_CAP];
    char missing[SPOTIC_PATH_CAP];
    char installed[SPOTIC_PATH_CAP];
    char sub[SPOTIC_PATH_CAP];
    char buf[16];
    size_t len = 0U;
    list_count_t count;

    CHECK(platform_path_join(base, sizeof(base), root, "fs2") == 0);
    CHECK(platform_path_join(sub, sizeof(sub), base, "sub") == 0);
    CHECK(platform_path_join(nested, sizeof(nested), sub, "deeper") == 0);
    CHECK(platform_path_join(file_a, sizeof(file_a), base, "a.txt") == 0);
    CHECK(platform_path_join(file_b, sizeof(file_b), sub, "b.txt") == 0);
    CHECK(platform_path_join(file_c, sizeof(file_c), nested, "c.txt") == 0);
    CHECK(platform_path_join(missing, sizeof(missing), base, "nope.txt") == 0);
    CHECK(platform_path_join(installed, sizeof(installed), base, "installed.bin") == 0);

    (void)platform_remove_dir_recursive(base);
    CHECK(platform_ensure_dir(nested) == 0);
    CHECK(write_file(file_a, "A"));
    CHECK(write_file(file_b, "B"));
    CHECK(write_file(file_c, "C"));

    /* file_exists: regular files only. */
    CHECK(platform_file_exists(file_a));
    CHECK(!platform_file_exists(missing));
    CHECK(!platform_file_exists(base)); /* a directory is not a file */
    CHECK(!platform_file_exists(NULL));
    CHECK(!platform_file_exists(""));

    /* list_dir: counts, early stop, missing and invalid arguments. */
    memset(&count, 0, sizeof(count));
    CHECK(platform_list_dir(base, count_entry, &count) == 0);
    CHECK(count.files == 1U && count.dirs == 1U && count.links == 0U);
    memset(&count, 0, sizeof(count));
    count.stop_after_first = true;
    CHECK(platform_list_dir(base, count_entry, &count) == 0);
    CHECK(count.files + count.dirs == 1U);
    CHECK(platform_list_dir(missing, count_entry, &count) == 1);
    CHECK(platform_list_dir(base, NULL, &count) == -1);
    CHECK(platform_list_dir(NULL, count_entry, &count) == -1);

    /* install_executable: replaces an existing destination, source disappears. */
    CHECK(write_file(installed, "old"));
    CHECK(platform_install_executable(file_a, installed) == 0);
    CHECK(!platform_file_exists(file_a));
    CHECK(platform_read_file(installed, buf, sizeof(buf), &len) == 0 && len == 1U && buf[0] == 'A');
    CHECK(platform_install_executable(missing, installed) == -1);
    CHECK(platform_read_file(installed, buf, sizeof(buf), &len) == 0 && len == 1U); /* untouched */
    CHECK(platform_install_executable(sub, installed) == -1); /* not a regular file */
    CHECK(platform_read_file(installed, buf, sizeof(buf), &len) == 0 && len == 1U);
    CHECK(platform_install_executable(NULL, installed) == -1);
    CHECK(platform_install_executable(installed, NULL) == -1);

    /* remove_file: idempotent. */
    CHECK(platform_remove_file(installed) == 0);
    CHECK(!platform_file_exists(installed));
    CHECK(platform_remove_file(installed) == 0);
    CHECK(platform_remove_file(NULL) == -1);
    CHECK(platform_remove_file("") == -1);

    /* remove_dir_recursive: nested content, then idempotent on a missing dir. */
    CHECK(platform_remove_dir_recursive(base) == 0);
    CHECK(platform_list_dir(base, count_entry, &count) == 1);
    CHECK(platform_remove_dir_recursive(base) == 0);
    CHECK(platform_remove_dir_recursive(NULL) == -1);
    CHECK(platform_remove_dir_recursive("") == -1);
}

static void test_platform_system_tool_path(void)
{
    char path[SPOTIC_PATH_CAP];
    char tiny[4];

    CHECK(platform_system_tool_path("tar", path, sizeof(path)) == 0);
#if defined(_WIN32)
    CHECK(strstr(path, "\\tar.exe") != NULL && path[1] == ':'); /* absolute, never relative */
#else
    CHECK_STR(path, "tar");
#endif
    CHECK(platform_system_tool_path("curl", tiny, sizeof(tiny)) == -1);
    CHECK(platform_system_tool_path("", path, sizeof(path)) == -1);
    CHECK(platform_system_tool_path(NULL, path, sizeof(path)) == -1);
    CHECK(platform_system_tool_path("tar", NULL, 8U) == -1);
}

static void test_platform_exec_sync(void)
{
    char capture[256];
    char tiny[6];
    const char *echo_argv[] = {g_self_path, "--child-echo", NULL};
    const char *cat_argv[] = {g_self_path, "--child-cat", NULL};
    const char *sleep_argv[] = {g_self_path, "--child-sleep", NULL};
    const char *args_argv[] = {g_self_path, "--child-args", "plain", "with space", "q\"uote",
                               "trail\\", "", NULL};
    const char *missing_argv[] = {"this-program-does-not-exist-spotic", NULL};
    const char *no_program[] = {NULL};
    int code = -1;
    uint64_t started;

    /* Exit code propagation and merged stdout+stderr capture. */
    CHECK(platform_exec_sync(echo_argv, NULL, 10000U, &code, capture, sizeof(capture)) == 0);
    CHECK(code == 7);
    CHECK(strstr(capture, "hello-out") != NULL && strstr(capture, "hello-err") != NULL);

    /* Capture is optional and always truncated + terminated. */
    code = -1;
    CHECK(platform_exec_sync(echo_argv, NULL, 10000U, &code, NULL, 0U) == 0 && code == 7);
    CHECK(platform_exec_sync(echo_argv, NULL, 10000U, &code, tiny, sizeof(tiny)) == 0);
    CHECK(strlen(tiny) == sizeof(tiny) - 1U);

    /* stdin delivery. */
    CHECK(platform_exec_sync(cat_argv, "secret-line\n", 10000U, &code, capture, sizeof(capture)) == 0);
    CHECK(code == 0 && strstr(capture, "got:secret-line") != NULL);

    /* Arguments with spaces, quotes, trailing backslashes and empty strings survive intact. */
    CHECK(platform_exec_sync(args_argv, NULL, 10000U, &code, capture, sizeof(capture)) == 0);
    CHECK(code == 0);
    CHECK_STR(capture, "[plain][with space][q\"uote][trail\\][]");

    /* Timeout kills the child and reports failure promptly. */
    started = platform_now_ms();
    CHECK(platform_exec_sync(sleep_argv, NULL, 300U, &code, capture, sizeof(capture)) == -1);
    CHECK(platform_now_ms() - started < 15000U);

    /* Spawn failures and bad arguments. */
    CHECK(platform_exec_sync(missing_argv, NULL, 2000U, &code, capture, sizeof(capture)) == -1);
    CHECK(platform_exec_sync(no_program, NULL, 2000U, &code, NULL, 0U) == -1);
    CHECK(platform_exec_sync(NULL, NULL, 2000U, &code, NULL, 0U) == -1);
    CHECK(platform_exec_sync(echo_argv, NULL, 2000U, NULL, NULL, 0U) == -1);
}

static void test_platform_children(void)
{
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    char dir[SPOTIC_PATH_CAP];
    char log_path[SPOTIC_PATH_CAP];
    char buf[64];
    size_t len = 0U;
    const char *sleep_argv[] = {g_self_path, "--child-sleep", NULL};
    const char *exit_argv[] = {g_self_path, "--child-exit3", NULL};
    const char *missing_argv[] = {"this-program-does-not-exist-spotic", NULL};
    spotic_child_t child;
    int code = -1;
    int polled = 0;
    unsigned attempts;

    CHECK(platform_path_join(dir, sizeof(dir), root, "children") == 0);
    CHECK(platform_path_join(log_path, sizeof(log_path), dir, "child.log") == 0);
    CHECK(platform_ensure_dir(dir) == 0);

    /* A child that exits: poll reports the code once, output lands in the log. */
    CHECK(platform_spawn_child(exit_argv, log_path, false, &child) == 0);
    CHECK(child.pid != SPOTIC_INVALID_PID);
    for (attempts = 0U; attempts < 200U && polled == 0; ++attempts) {
        polled = platform_child_poll(&child, &code);
        if (polled == 0) {
            platform_sleep_ms(25U);
        }
    }
    CHECK(polled == 1 && code == 3);
    CHECK(child.pid == SPOTIC_INVALID_PID);
    CHECK(platform_child_poll(&child, &code) == -1); /* already reaped */
    CHECK(platform_read_file(log_path, buf, sizeof(buf) - 1U, &len) == 0);
    buf[len] = '\0';
    CHECK(strstr(buf, "child-log-line") != NULL);
    platform_child_terminate_and_close(&child, 100U); /* no-op on a reaped child */

    /* A long-running child can be terminated (supervised and detached flavours). */
    CHECK(platform_spawn_child(sleep_argv, log_path, true, &child) == 0);
    CHECK(platform_child_poll(&child, &code) == 0); /* still running */
    platform_child_terminate_and_close(&child, 500U);
    CHECK(child.pid == SPOTIC_INVALID_PID);

    CHECK(platform_spawn_child(sleep_argv, log_path, false, &child) == 0);
    CHECK(child.pid != SPOTIC_INVALID_PID);
#if defined(_WIN32) || defined(__linux__)
    {
        /* The pid guard: a live process is only "soloist" when its image says so. */
        const spotic_pid_t pid = child.pid;

        CHECK(platform_pid_is_soloist(pid, "test_c_units"));
        CHECK(platform_pid_is_soloist(pid, "TEST_C_UNITS")); /* case-insensitive */
        CHECK(!platform_pid_is_soloist(pid, "soloist"));
        CHECK(platform_pid_stop(pid, 2000U) == 0);
        CHECK(!platform_pid_is_soloist(pid, "test_c_units")); /* gone */
    }
#endif
    platform_child_terminate_and_close(&child, 100U);

    /* Spawn failures. */
    CHECK(platform_spawn_child(missing_argv, log_path, false, &child) == -1);
    CHECK(platform_spawn_child(NULL, log_path, false, &child) == -1);
    CHECK(platform_spawn_child(sleep_argv, NULL, false, &child) == -1);
    CHECK(platform_spawn_child(sleep_argv, log_path, false, NULL) == -1);
    CHECK(platform_child_poll(NULL, &code) == -1);
    platform_child_terminate_and_close(NULL, 10U); /* must not crash */
    platform_child_detach(NULL);

    /* pid guard argument checks and our own process. */
    CHECK(platform_pid_is_soloist(current_pid(), "test_c_units"));
    CHECK(!platform_pid_is_soloist(current_pid(), ""));
    CHECK(!platform_pid_is_soloist(current_pid(), NULL));
    CHECK(!platform_pid_is_soloist(SPOTIC_INVALID_PID, "test_c_units"));
    CHECK(platform_pid_stop(SPOTIC_INVALID_PID, 100U) == -1);

    CHECK(!platform_stop_requested());
    (void)platform_remove_dir_recursive(dir);
}

typedef struct {
    spotic_pid_t wanted;
    bool found;
    char image[SPOTIC_PATH_CAP];
    unsigned visited;
} proc_search_t;

static int find_process(spotic_pid_t pid, const char *image_path, void *ctx)
{
    proc_search_t *search = (proc_search_t *)ctx;

    ++search->visited;
    CHECK(pid != current_pid()); /* the caller is never listed */
    if (pid == search->wanted) {
        search->found = true;
        (void)snprintf(search->image, sizeof(search->image), "%s", image_path);
    }
    return 0;
}

static void test_platform_list_processes_and_paths(void)
{
    const char *sleep_argv[] = {g_self_path, "--child-sleep", NULL};
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    char log_path[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    spotic_child_t child;
    proc_search_t search;

    CHECK(platform_path_join(dir, sizeof(dir), root, "procs") == 0);
    CHECK(platform_path_join(log_path, sizeof(log_path), dir, "child.log") == 0);
    CHECK(platform_ensure_dir(dir) == 0);

    /* Argument checks. */
    CHECK(platform_list_processes(NULL, find_process, &search) == -1);
    CHECK(platform_list_processes("", find_process, &search) == -1);
    CHECK(platform_list_processes("x", NULL, &search) == -1);

#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__)
    CHECK(platform_spawn_child(sleep_argv, log_path, false, &child) == 0);
    memset(&search, 0, sizeof(search));
    search.wanted = child.pid;
    CHECK(platform_list_processes("test_c_units", find_process, &search) == 0);
    CHECK(search.found);
    CHECK(platform_same_file_path(search.image, g_self_path)); /* the running image is our binary */
    platform_child_terminate_and_close(&child, 500U);

    /* A terminated process disappears from the list. */
    memset(&search, 0, sizeof(search));
    search.wanted = SPOTIC_INVALID_PID;
    CHECK(platform_list_processes("no-such-process-name-spotic", find_process, &search) == 0);
    CHECK(search.visited == 0U);
#else
    (void)sleep_argv;
    (void)child;
#endif

    /* Path comparison: normalization, relative vs absolute, never-matching cases. */
    CHECK(platform_same_file_path(g_self_path, g_self_path));
    CHECK(!platform_same_file_path(g_self_path, log_path));
    CHECK(!platform_same_file_path(g_self_path, "no/such/file.exe"));
    CHECK(!platform_same_file_path("no/such/file.exe", "no/such/file.exe")); /* unresolvable: no match */
    CHECK(!platform_same_file_path(NULL, g_self_path));
    CHECK(!platform_same_file_path(g_self_path, NULL));
    CHECK(!platform_same_file_path("", g_self_path));
#if defined(_WIN32)
    {
        char swapped[SPOTIC_PATH_CAP];
        size_t i;

        (void)snprintf(swapped, sizeof(swapped), "%s", g_self_path);
        for (i = 0U; swapped[i] != '\0'; ++i) {
            swapped[i] = (swapped[i] == '\\') ? '/' : (char)toupper((unsigned char)swapped[i]);
        }
        CHECK(platform_same_file_path(swapped, g_self_path)); /* slashes and letter case are irrelevant */
    }
#endif
    (void)platform_remove_dir_recursive(dir);
}

/* ------------------------------------------------------------------- main */

/* ---------------------------------------------------- Iteration 3: crypto_util */

static void sha256_hex(const uint8_t *data, size_t len, char out[65])
{
    uint8_t digest[CRYPTO_SHA256_DIGEST_LEN];
    size_t i;

    crypto_sha256(data, len, digest);
    for (i = 0U; i < sizeof(digest); ++i) {
        (void)snprintf(out + i * 2U, 3U, "%02x", (unsigned)digest[i]);
    }
}

static void test_crypto_sha256_vectors(void)
{
    char hex[65];
    uint8_t block[130];
    const char *const two_blocks = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    static const struct {
        size_t len;
        const char *digest;
    } k_a_runs[] = {
        {55U, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"},
        {56U, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"},
        {57U, "f13b2d724659eb3bf47f2dd6af1accc87b81f09f59f2b75e5c0bed6589dfe8c6"},
        {63U, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34"},
        {64U, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"},
        {65U, "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0"},
        {119U, "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb"},
        {120U, "2f3d335432c70b580af0e8e1b3674a7c020d683aa5f73aaaedfdc55af904c21c"},
        {128U, "6836cf13bac400e9105071cd6af47084dfacad4e5e302c94bfed24e013afb73e"},
    };
    size_t i;

    /* FIPS 180-4 / NIST examples. */
    sha256_hex(NULL, 0U, hex);
    CHECK_STR(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    sha256_hex((const uint8_t *)"abc", 3U, hex);
    CHECK_STR(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    sha256_hex((const uint8_t *)two_blocks, strlen(two_blocks), hex);
    CHECK_STR(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    /* Padding boundaries around 55/56 and 63/64 bytes (the length field spills into a new block). */
    memset(block, 'a', sizeof(block));
    for (i = 0U; i < sizeof(k_a_runs) / sizeof(k_a_runs[0]); ++i) {
        sha256_hex(block, k_a_runs[i].len, hex);
        CHECK_STR(hex, k_a_runs[i].digest);
    }

    /* One million 'a' (NIST long message): many blocks, streamed through one call. */
    {
        uint8_t *million = (uint8_t *)malloc(1000000U);

        CHECK(million != NULL);
        if (million != NULL) {
            memset(million, 'a', 1000000U);
            sha256_hex(million, 1000000U, hex);
            CHECK_STR(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
            free(million);
        }
    }
}

static void test_crypto_base64url(void)
{
    char out[64];
    static const uint8_t special[] = {0xfbU, 0xffU, 0xfeU};
    static const uint8_t two_special[] = {0xfbU, 0xffU};
    uint8_t digest[CRYPTO_SHA256_DIGEST_LEN];
    const char *const verifier = "dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk";

    /* RFC 4648 section 10 vectors, minus the padding. */
    CHECK(crypto_base64url_encode((const uint8_t *)"", 0U, out, sizeof(out)) == 0 && out[0] == '\0');
    CHECK(crypto_base64url_encode((const uint8_t *)"f", 1U, out, sizeof(out)) == 2);
    CHECK_STR(out, "Zg");
    CHECK(crypto_base64url_encode((const uint8_t *)"fo", 2U, out, sizeof(out)) == 3);
    CHECK_STR(out, "Zm8");
    CHECK(crypto_base64url_encode((const uint8_t *)"foo", 3U, out, sizeof(out)) == 4);
    CHECK_STR(out, "Zm9v");
    CHECK(crypto_base64url_encode((const uint8_t *)"foobar", 6U, out, sizeof(out)) == 8);
    CHECK_STR(out, "Zm9vYmFy");

    /* URL-safe alphabet: '+' and '/' become '-' and '_', and no '=' padding is ever emitted. */
    CHECK(crypto_base64url_encode(special, sizeof(special), out, sizeof(out)) == 4);
    CHECK_STR(out, "-__-");
    CHECK(crypto_base64url_encode(two_special, sizeof(two_special), out, sizeof(out)) == 3);
    CHECK_STR(out, "-_8");
    CHECK(strchr(out, '=') == NULL && strchr(out, '+') == NULL && strchr(out, '/') == NULL);

    /* Capacity: the terminator must fit too. */
    CHECK(crypto_base64url_encode((const uint8_t *)"foo", 3U, out, 4U) == -1);
    CHECK(crypto_base64url_encode((const uint8_t *)"foo", 3U, out, 5U) == 4);
    CHECK(crypto_base64url_encode((const uint8_t *)"foo", 3U, NULL, 8U) == -1);
    CHECK(crypto_base64url_encode((const uint8_t *)"foo", 3U, out, 0U) == -1);
    CHECK(crypto_base64url_encode(NULL, 3U, out, sizeof(out)) == -1);
    CHECK(CRYPTO_BASE64URL_CAP(32U) == 45U);

    /* RFC 7636 appendix B: S256 challenge of the sample verifier. */
    crypto_sha256((const uint8_t *)verifier, strlen(verifier), digest);
    CHECK(crypto_base64url_encode(digest, sizeof(digest), out, sizeof(out)) == 43);
    CHECK_STR(out, "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
}

static void test_crypto_url_coding(void)
{
    char out[64];
    static const char encoded_nul[] = "a%00b";

    /* Encoding: only unreserved characters survive, everything else is %XX in upper case. */
    CHECK(crypto_url_encode("AZaz09-._~", out, sizeof(out)) == 10);
    CHECK_STR(out, "AZaz09-._~");
    CHECK(crypto_url_encode("http://127.0.0.1:8888/callback", out, sizeof(out)) > 0);
    CHECK_STR(out, "http%3A%2F%2F127.0.0.1%3A8888%2Fcallback");
    CHECK(crypto_url_encode("user-library-read user-follow-read", out, sizeof(out)) > 0);
    CHECK_STR(out, "user-library-read%20user-follow-read");
    CHECK(crypto_url_encode("a+b&c=d\"\xC3\xA9", out, sizeof(out)) > 0);
    CHECK_STR(out, "a%2Bb%26c%3Dd%22%C3%A9");
    CHECK(crypto_url_encode("", out, sizeof(out)) == 0 && out[0] == '\0');
    CHECK(crypto_url_encode("a b", out, 5U) == -1);  /* "a%20b" needs 5 + terminator */
    CHECK(crypto_url_encode("a b", out, 6U) == 5);
    CHECK(crypto_url_encode("abc", out, 3U) == -1);  /* no room for the terminator */
    CHECK(crypto_url_encode(NULL, out, sizeof(out)) == -1);
    CHECK(crypto_url_encode("a", NULL, 8U) == -1);
    CHECK(crypto_url_encode("a", out, 0U) == -1);

    /* Decoding. */
    CHECK(crypto_url_decode("a%20b%2fc%2Fd", 13U, out, sizeof(out)) == 7);
    CHECK_STR(out, "a b/c/d");
    CHECK(crypto_url_decode("plain", 5U, out, sizeof(out)) == 5);
    CHECK_STR(out, "plain");
    CHECK(crypto_url_decode("a+b", 3U, out, sizeof(out)) == 3);  /* '+' is not a space here */
    CHECK_STR(out, "a+b");
    CHECK(crypto_url_decode("abcdef", 3U, out, sizeof(out)) == 3);  /* honours the explicit length */
    CHECK_STR(out, "abc");
    CHECK(crypto_url_decode("", 0U, out, sizeof(out)) == 0 && out[0] == '\0');
    CHECK(crypto_url_decode("%C3%A9", 6U, out, sizeof(out)) == 2);
    CHECK((unsigned char)out[0] == 0xC3U && (unsigned char)out[1] == 0xA9U);

    /* Malformed or hostile input is rejected as a whole. */
    CHECK(crypto_url_decode("%ZZ", 3U, out, sizeof(out)) == -1);
    CHECK(crypto_url_decode("%2", 2U, out, sizeof(out)) == -1);
    CHECK(crypto_url_decode("%", 1U, out, sizeof(out)) == -1);
    CHECK(crypto_url_decode("%2G", 3U, out, sizeof(out)) == -1);
    CHECK(crypto_url_decode(encoded_nul, 5U, out, sizeof(out)) == -1);  /* %00 */
    CHECK(crypto_url_decode("a\0b", 3U, out, sizeof(out)) == -1);       /* raw NUL inside the length */
    CHECK(crypto_url_decode("abcd", 4U, out, 4U) == -1);                /* terminator does not fit */
    CHECK(crypto_url_decode("abc", 3U, out, 4U) == 3);
    CHECK(crypto_url_decode(NULL, 1U, out, sizeof(out)) == -1);
    CHECK(crypto_url_decode("a", 1U, NULL, 8U) == -1);
    CHECK(crypto_url_decode("a", 1U, out, 0U) == -1);

    /* Round trip of every byte value except NUL. */
    {
        char raw[256];
        char enc[1024];
        char dec[256];
        unsigned value;

        for (value = 1U; value < 256U; ++value) {
            raw[value - 1U] = (char)value;
        }
        raw[255] = '\0';
        CHECK(crypto_url_encode(raw, enc, sizeof(enc)) > 0);
        CHECK(crypto_url_decode(enc, strlen(enc), dec, sizeof(dec)) == 255);
        CHECK(memcmp(raw, dec, 256U) == 0);
    }
}

static void test_crypto_ct_equal(void)
{
    CHECK(crypto_ct_equal("", ""));
    CHECK(crypto_ct_equal("state-123", "state-123"));
    CHECK(!crypto_ct_equal("state-123", "state-124"));
    CHECK(!crypto_ct_equal("state-123", "state-12"));
    CHECK(!crypto_ct_equal("state-12", "state-123"));
    CHECK(!crypto_ct_equal("", "x"));
    CHECK(!crypto_ct_equal("abc", "ABC"));
    CHECK(!crypto_ct_equal(NULL, "a"));
    CHECK(!crypto_ct_equal("a", NULL));
    CHECK(!crypto_ct_equal(NULL, NULL));
}

/* -------------------------------------------- Iteration 3: entity id parsing */

static void test_extract_entity_id(void)
{
    static const struct {
        const char *type;
        const char *id;
    } k_entities[] = {
        {"album", "4aawyAB9vmqN3uQ7FjRGTy"},
        {"playlist", "37i9dQZF1DXcBWIGoYBM5M"},
        {"artist", "0OdUWJ0sBjDrqHygGUXeCF"},
        {"show", "38bS44xjbVVZ3No3ByF1dJ"},
        {"track", "4cOdK2wGLETKBW3PvgPWqT"},
        {"episode", "512ojhOuo1ktJprKbVcKyQ"},
    };
    char out[SPOTIC_MAX_URI_ID_LEN + 1U];
    char uri[160];
    char long_id[80];
    size_t i;

    for (i = 0U; i < sizeof(k_entities) / sizeof(k_entities[0]); ++i) {
        /* Raw id and canonical URI give the same result. */
        CHECK(spotic_extract_entity_id(k_entities[i].id, k_entities[i].type, out, sizeof(out)) == 0);
        CHECK_STR(out, k_entities[i].id);
        (void)snprintf(uri, sizeof(uri), "spotify:%s:%s", k_entities[i].type, k_entities[i].id);
        out[0] = '\0';
        CHECK(spotic_extract_entity_id(uri, k_entities[i].type, out, sizeof(out)) == 0);
        CHECK_STR(out, k_entities[i].id);
    }

    /* Wrong entity type: a track URI is not an album. */
    CHECK(spotic_extract_entity_id("spotify:track:4cOdK2wGLETKBW3PvgPWqT", "album", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("spotify:episode:512ojhOuo1ktJprKbVcKyQ", "show", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("spotify:albumx:4aawyAB9vmqN3uQ7FjRGTy", "album", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("spotify:album:", "album", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("spotify:album", "album", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("spotify:album:abc:def", "album", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("Spotify:album:4aawyAB9vmqN3uQ7FjRGTy", "album", out, sizeof(out)) == -1);

    /* Anything that is not plain Base62 must never reach a request path. */
    CHECK(spotic_extract_entity_id("", "album", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("../me/player", "album", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("abc/def", "album", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("id?foo=1", "playlist", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("id#frag", "playlist", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("a b", "show", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("a\"b", "show", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("ab%2Fcd", "show", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("ab\r\ncd", "artist", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("https://open.spotify.com/album/4aawyAB9vmqN3uQ7FjRGTy", "album", out, sizeof(out)) == -1);

    /* Length: 64 characters pass, 65 do not; the output buffer must hold the terminator. */
    memset(long_id, 'A', 64U);
    long_id[64] = '\0';
    CHECK(spotic_extract_entity_id(long_id, "artist", out, sizeof(out)) == 0);
    CHECK(strlen(out) == 64U);
    long_id[64] = 'A';
    long_id[65] = '\0';
    CHECK(spotic_extract_entity_id(long_id, "artist", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("abcd", "album", out, 4U) == -1);
    CHECK(spotic_extract_entity_id("abcd", "album", out, 5U) == 0);

    /* Failure leaves the output untouched. */
    (void)snprintf(out, sizeof(out), "%s", "keep");
    CHECK(spotic_extract_entity_id("../x", "album", out, sizeof(out)) == -1);
    CHECK_STR(out, "keep");

    /* Programming errors: unknown type, NULL arguments, empty buffer. */
    CHECK(spotic_extract_entity_id("abc", "user", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("abc", "", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id(NULL, "album", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("abc", NULL, out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("abc", "album", NULL, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("abc", "album", out, 0U) == -1);

    /* Playback validation and entity ids are separate: artists are playable now, shows are not, and a
     * station URI is never a Web API entity (drill-downs must keep refusing it). */
    CHECK(spotic_validate_uri("spotify:artist:0OdUWJ0sBjDrqHygGUXeCF") == 0);
    CHECK(spotic_validate_uri("spotify:show:38bS44xjbVVZ3No3ByF1dJ") == -1);
    CHECK(spotic_extract_entity_id("spotify:station:artist:4tZwfgrHOc3mvqYlEYSvVi", "artist", out, sizeof(out)) == -1);
    CHECK(spotic_extract_entity_id("spotify:station:track:0DiWol3AO6WpXZgp0goxAV", "track", out, sizeof(out)) == -1);
}

/* ------------------------------------- Iteration 3: loopback server, atomic file */

static void test_platform_unix_time(void)
{
    const int64_t first = platform_unix_time_s();
    const int64_t second = platform_unix_time_s();

    CHECK(first > 1700000000);  /* after November 2023 */
    CHECK(first < 4102444800);  /* before year 2100 */
    CHECK(second >= first);
}

static void test_platform_write_file_atomic(void)
{
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    char dir[512];
    char file[512];
    char tmp_file[512];
    char missing_dir_file[512];
    char big_path[SPOTIC_PATH_CAP + 16U];
    char buf[64];
    size_t len = 0U;
    static const unsigned char binary[] = {'a', 0U, 'b', 13U, 10U, 0xFFU};

    make_path(dir, sizeof(dir), root, "atomic");
    make_path(file, sizeof(file), dir, "web_auth.json");
    make_path(tmp_file, sizeof(tmp_file), dir, "web_auth.json.tmp");
    make_path(missing_dir_file, sizeof(missing_dir_file), dir, "nope/x.json");
    CHECK(platform_ensure_dir(dir) == 0);
    (void)platform_remove_file(file);
    (void)platform_remove_file(tmp_file);

    /* Create, then replace; no temporary file is ever left behind. */
    CHECK(platform_write_file_atomic(file, "first", 5U, true) == 0);
    CHECK(platform_read_file(file, buf, sizeof(buf), &len) == 0 && len == 5U && memcmp(buf, "first", 5U) == 0);
    CHECK(!platform_file_exists(tmp_file));
    CHECK(platform_write_file_atomic(file, "second-longer", 13U, true) == 0);
    CHECK(platform_read_file(file, buf, sizeof(buf), &len) == 0 && len == 13U);
    CHECK(platform_write_file_atomic(file, "x", 1U, false) == 0);
    CHECK(platform_read_file(file, buf, sizeof(buf), &len) == 0 && len == 1U && buf[0] == 'x');
    CHECK(!platform_file_exists(tmp_file));

    /* Binary safe, and an empty file is valid. */
    CHECK(platform_write_file_atomic(file, binary, sizeof(binary), true) == 0);
    CHECK(platform_read_file(file, buf, sizeof(buf), &len) == 0 && len == sizeof(binary));
    CHECK(memcmp(buf, binary, sizeof(binary)) == 0);
    CHECK(platform_write_file_atomic(file, NULL, 0U, true) == 0);
    CHECK(platform_read_file(file, buf, sizeof(buf), &len) == 0 && len == 0U);

    /* A stale temporary file from a crashed run is overwritten, not trusted. */
    CHECK(write_file(tmp_file, "stale garbage that is longer than the new content"));
    CHECK(platform_write_file_atomic(file, "fresh", 5U, true) == 0);
    CHECK(platform_read_file(file, buf, sizeof(buf), &len) == 0 && len == 5U && memcmp(buf, "fresh", 5U) == 0);
    CHECK(!platform_file_exists(tmp_file));

    /* Failure keeps the old content: the parent directory is missing, or the path is invalid. */
    CHECK(platform_write_file_atomic(missing_dir_file, "z", 1U, true) == -1);
    CHECK(platform_write_file_atomic(NULL, "z", 1U, true) == -1);
    CHECK(platform_write_file_atomic("", "z", 1U, true) == -1);
    CHECK(platform_write_file_atomic(file, NULL, 3U, true) == -1);
    memset(big_path, 'p', sizeof(big_path) - 1U);
    big_path[sizeof(big_path) - 1U] = '\0';
    CHECK(platform_write_file_atomic(big_path, "z", 1U, true) == -1);
    CHECK(platform_read_file(file, buf, sizeof(buf), &len) == 0 && len == 5U && memcmp(buf, "fresh", 5U) == 0);

    (void)platform_remove_file(file);
    (void)platform_remove_file(tmp_file);
    (void)TEST_RMDIR(dir);
}

static void test_platform_loopback_server(void)
{
    spotic_socket_t listener = SPOTIC_INVALID_SOCKET;
    spotic_socket_t second = SPOTIC_INVALID_SOCKET;
    spotic_socket_t client = SPOTIC_INVALID_SOCKET;
    spotic_socket_t accepted = SPOTIC_INVALID_SOCKET;
    uint8_t buf[32];
    uint16_t port = 0U;
    uint16_t candidate;
    int received;
    uint64_t started;

    CHECK(platform_net_init() == 0);

    /* Invalid arguments. */
    CHECK(platform_tcp_listen_loopback(40000U, NULL) == -1);
    CHECK(platform_tcp_listen_loopback(0U, &listener) == -1);
    CHECK(listener == SPOTIC_INVALID_SOCKET);
    CHECK(platform_tcp_accept(SPOTIC_INVALID_SOCKET, 10U, 10U, &accepted) == -1);
    CHECK(platform_tcp_accept(SPOTIC_INVALID_SOCKET, 10U, 10U, NULL) == -1);
    CHECK(platform_tcp_recv_some(SPOTIC_INVALID_SOCKET, buf, sizeof(buf)) == -1);

    /* Find a free port in a private range (the OS may hand some of them to other programs). */
    for (candidate = 47200U; candidate < 47260U && port == 0U; ++candidate) {
        if (platform_tcp_listen_loopback(candidate, &listener) == 0) {
            port = candidate;
        }
    }
    CHECK(port != 0U);
    if (port == 0U) {
        platform_net_cleanup();
        return;
    }

    /* The same port cannot be bound twice (this is what auth-login reports as "port in use"). */
    CHECK(platform_tcp_listen_loopback(port, &second) == -1);
    CHECK(second == SPOTIC_INVALID_SOCKET);

    /* Nobody connected: the wait ends with a timeout, after about the requested time. */
    started = platform_now_ms();
    CHECK(platform_tcp_accept(listener, 150U, 500U, &accepted) == 1);
    CHECK(accepted == SPOTIC_INVALID_SOCKET);
    CHECK(platform_now_ms() - started >= 100U);
    CHECK(platform_tcp_accept(listener, 0U, 500U, &accepted) == 1);
    CHECK(platform_tcp_accept(listener, 10U, 0U, &accepted) == -1);

    /* A loopback client connects, sends part of a request and the server reads it back. */
    CHECK(platform_tcp_connect("127.0.0.1", port, 2000U, &client) == 0);
    CHECK(platform_tcp_accept(listener, 2000U, 500U, &accepted) == 0);
    CHECK(accepted != SPOTIC_INVALID_SOCKET);
    CHECK(platform_tcp_send_all(client, (const uint8_t *)"GET /x", 6U) == 0);
    received = platform_tcp_recv_some(accepted, buf, sizeof(buf));
    CHECK(received == 6 && memcmp(buf, "GET /x", 6U) == 0);
    CHECK(platform_tcp_send_all(accepted, (const uint8_t *)"ok", 2U) == 0);
    CHECK(platform_tcp_recv_exact(client, buf, 2U) == 0 && memcmp(buf, "ok", 2U) == 0);

    /* The per-client receive timeout turns a silent peer into an error, not a hang. */
    started = platform_now_ms();
    CHECK(platform_tcp_recv_some(accepted, buf, sizeof(buf)) == -1);
    CHECK(platform_now_ms() - started < 5000U);

    /* A clean close is reported as 0 (EOF), distinct from an error. */
    platform_tcp_close(&client);
    CHECK(platform_tcp_recv_some(accepted, buf, sizeof(buf)) == 0);
    CHECK(platform_tcp_recv_some(accepted, NULL, sizeof(buf)) == -1);
    CHECK(platform_tcp_recv_some(accepted, buf, 0U) == -1);

    platform_tcp_close(&accepted);
    platform_tcp_close(&listener);

    /* Once closed the port can be bound again. */
    CHECK(platform_tcp_listen_loopback(port, &listener) == 0);
    platform_tcp_close(&listener);
    platform_net_cleanup();
}

/* ------------------------------------------------ Iteration 3: http_client helpers */

static void test_http_validate_url(void)
{
    char long_url[SPOTIC_MAX_URL_LEN + 64U];

    /* The two production origins. */
    CHECK(http_validate_url("https://api.spotify.com/v1/me/albums?limit=20&offset=0", false) == 0);
    CHECK(http_validate_url("https://accounts.spotify.com/api/token", false) == 0);
    CHECK(http_validate_url("https://accounts.spotify.com/authorize?client_id=x", false) == 0);
    CHECK(http_validate_url("https://api.spotify.com/", false) == 0);

    /* Wrong scheme, host or shape. */
    CHECK(http_validate_url("http://api.spotify.com/v1/me", false) == -1);
    CHECK(http_validate_url("http://api.spotify.com/v1/me", true) == -1);  /* plain http only on loopback */
    CHECK(http_validate_url("https://evil.com/v1/me", false) == -1);
    CHECK(http_validate_url("https://api.spotify.com.evil.com/v1/me", false) == -1);
    CHECK(http_validate_url("https://evil.com/api.spotify.com/", false) == -1);
    CHECK(http_validate_url("https://evilapi.spotify.com/", false) == -1);
    CHECK(http_validate_url("https://spotify.com/", false) == -1);
    CHECK(http_validate_url("https://API.SPOTIFY.COM/v1/me", false) == -1);
    CHECK(http_validate_url("https://api.spotify.com", false) == -1);  /* no path */
    CHECK(http_validate_url("https://api.spotify.com?x=/v1", false) == -1);
    CHECK(http_validate_url("https://api.spotify.com:443/v1/me", false) == -1);
    CHECK(http_validate_url("https://api.spotify.com:8443/v1/me", false) == -1);
    CHECK(http_validate_url("file:///etc/passwd", false) == -1);
    CHECK(http_validate_url("ftp://api.spotify.com/", false) == -1);
    CHECK(http_validate_url("//api.spotify.com/v1", false) == -1);
    CHECK(http_validate_url("api.spotify.com/v1", false) == -1);

    /* Credentials in the authority, in any position. */
    CHECK(http_validate_url("https://user:pass@api.spotify.com/v1/me", false) == -1);
    CHECK(http_validate_url("https://user@api.spotify.com/v1/me", false) == -1);
    CHECK(http_validate_url("https://evil.com@api.spotify.com/v1/me", false) == -1);
    CHECK(http_validate_url("https://api.spotify.com@evil.com/v1/me", false) == -1);

    /* Control characters, whitespace, non-ASCII, backslash and fragments. */
    CHECK(http_validate_url("https://api.spotify.com/v1/me\r\nHost: evil.com", false) == -1);
    CHECK(http_validate_url("https://api.spotify.com/v1/me x", false) == -1);
    CHECK(http_validate_url(" https://api.spotify.com/v1/me", false) == -1);
    CHECK(http_validate_url("https://api.spotify.com/v1/me\t", false) == -1);
    CHECK(http_validate_url("https://api.spotify.com/v1/m\xC3\xA9", false) == -1);
    CHECK(http_validate_url("https://api.spotify.com\\@evil.com/", false) == -1);
    CHECK(http_validate_url("https://api.spotify.com/v1/me#frag", false) == -1);

    /* Loopback http: only when explicitly enabled, only with a valid port. */
    CHECK(http_validate_url("http://127.0.0.1:8080/v1/me/albums", true) == 0);
    CHECK(http_validate_url("http://localhost:9/api/token", true) == 0);
    CHECK(http_validate_url("http://127.0.0.1:65535/", true) == 0);
    CHECK(http_validate_url("http://127.0.0.1:8080/v1/me/albums", false) == -1);
    CHECK(http_validate_url("http://localhost:8080/v1/me", false) == -1);
    CHECK(http_validate_url("https://127.0.0.1:8080/v1/me", true) == -1);  /* https allows spotify hosts only */
    CHECK(http_validate_url("http://127.0.0.1/v1/me", true) == -1);         /* port is mandatory */
    CHECK(http_validate_url("http://127.0.0.1:/v1/me", true) == -1);
    CHECK(http_validate_url("http://127.0.0.1:0/v1/me", true) == -1);
    CHECK(http_validate_url("http://127.0.0.1:65536/v1/me", true) == -1);
    CHECK(http_validate_url("http://127.0.0.1:80a/v1/me", true) == -1);
    CHECK(http_validate_url("http://127.0.0.1:123456/v1/me", true) == -1);
    CHECK(http_validate_url("http://127.0.0.2:8080/v1/me", true) == -1);
    CHECK(http_validate_url("http://127.0.0.1.evil.com:8080/v1/me", true) == -1);
    CHECK(http_validate_url("http://localhost.evil.com:8080/v1/me", true) == -1);
    CHECK(http_validate_url("http://evil.com:8080/v1/me", true) == -1);
    CHECK(http_validate_url("http://[::1]:8080/v1/me", true) == -1);
    CHECK(http_validate_url("http://user@127.0.0.1:8080/v1/me", true) == -1);
    CHECK(http_validate_url("http://127.0.0.1:8080", true) == -1);

    /* Degenerate input and the length limit. */
    CHECK(http_validate_url(NULL, false) == -1);
    CHECK(http_validate_url("", false) == -1);
    memset(long_url, 'a', sizeof(long_url) - 1U);
    long_url[sizeof(long_url) - 1U] = '\0';
    memcpy(long_url, "https://api.spotify.com/", 24U);
    CHECK(http_validate_url(long_url, false) == -1);
    long_url[SPOTIC_MAX_URL_LEN - 1U] = '\0';
    CHECK(http_validate_url(long_url, false) == 0);
}

static void test_http_retry_after(void)
{
    uint32_t seconds = 99U;

    CHECK(http_parse_retry_after_header("Retry-After: 5", 14U, &seconds) && seconds == 5U);
    CHECK(http_parse_retry_after_header("retry-after: 120\r\n", 18U, &seconds) && seconds == 120U);
    CHECK(http_parse_retry_after_header("RETRY-AFTER:17", 14U, &seconds) && seconds == 17U);
    CHECK(http_parse_retry_after_header("Retry-After:\t  0 \r\n", 19U, &seconds) && seconds == 0U);
    CHECK(http_parse_retry_after_header("Retry-After: 007", 16U, &seconds) && seconds == 7U);

    /* Huge values saturate at the documented maximum instead of wrapping to something small. */
    CHECK(http_parse_retry_after_header("Retry-After: 86400", 18U, &seconds) && seconds == SPOTIC_MAX_RETRY_AFTER_S);
    CHECK(http_parse_retry_after_header("Retry-After: 86401", 18U, &seconds) && seconds == SPOTIC_MAX_RETRY_AFTER_S);
    CHECK(http_parse_retry_after_header("Retry-After: 4294967297", 23U, &seconds) &&
          seconds == SPOTIC_MAX_RETRY_AFTER_S);
    CHECK(http_parse_retry_after_header("Retry-After: 99999999999999999999999", 35U, &seconds) &&
          seconds == SPOTIC_MAX_RETRY_AFTER_S);

    /* Anything that is not plain integer seconds is refused, leaving the output alone. */
    seconds = 42U;
    CHECK(!http_parse_retry_after_header("Retry-After: Wed, 21 Oct 2026 07:28:00 GMT", 42U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-After: -5", 15U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-After: +5", 15U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-After: 1.5", 16U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-After: 5s", 15U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-After: 5 6", 16U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-After:", 12U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-After:   \r\n", 17U, &seconds));
    CHECK(!http_parse_retry_after_header("X-Retry-After: 5", 16U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-After 5", 13U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-Afte: 5", 13U, &seconds));
    CHECK(!http_parse_retry_after_header("Content-Length: 5", 17U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-After: 5\0", 15U, &seconds));  /* embedded NUL */
    CHECK(!http_parse_retry_after_header("Retry-After: 5", 0U, &seconds));
    CHECK(!http_parse_retry_after_header(NULL, 5U, &seconds));
    CHECK(!http_parse_retry_after_header("Retry-After: 5", 14U, NULL));
    CHECK(seconds == 42U);

    /* The length bounds the parse: the trailing bytes are not looked at. */
    CHECK(http_parse_retry_after_header("Retry-After: 5999", 14U, &seconds) && seconds == 5U);
}

static void test_format_wait(void)
{
    char out[32];
    char tiny[4];

    spotify_format_wait(out, sizeof(out), 0U);
    CHECK_STR(out, "0s");
    spotify_format_wait(out, sizeof(out), 59U);
    CHECK_STR(out, "59s");
    spotify_format_wait(out, sizeof(out), 60U);
    CHECK_STR(out, "1m 0s");
    spotify_format_wait(out, sizeof(out), 125U);
    CHECK_STR(out, "2m 5s");
    spotify_format_wait(out, sizeof(out), 3599U);
    CHECK_STR(out, "59m 59s");
    spotify_format_wait(out, sizeof(out), 3600U);
    CHECK_STR(out, "1h 0m");
    spotify_format_wait(out, sizeof(out), 17098U);
    CHECK_STR(out, "4h 44m");
    spotify_format_wait(out, sizeof(out), SPOTIC_MAX_RETRY_AFTER_S);
    CHECK_STR(out, "24h 0m");
    memset(tiny, 'x', sizeof(tiny));
    spotify_format_wait(tiny, sizeof(tiny), 17098U); /* cut, but always terminated */
    CHECK(tiny[3] == '\0' && strcmp(tiny, "4h ") == 0);
    spotify_format_wait(NULL, 5U, 5U);
    spotify_format_wait(out, 0U, 5U);
}

static void test_http_client_rejects_bad_requests(void)
{
    http_request_t req;
    http_response_t resp;
    char err[128];
    http_response_t cleared;

    memset(&req, 0, sizeof(req));
    memset(&resp, 0xA5, sizeof(resp));
    memset(&cleared, 0, sizeof(cleared));

    /* Before init nothing is sent and the response is left in a safe, empty state. */
    req.url = "https://api.spotify.com/v1/me/albums";
    req.timeout_ms = 1000U;
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    CHECK(memcmp(&resp, &cleared, sizeof(resp)) == 0);
    CHECK(err[0] != '\0');

    CHECK(http_client_global_init() == 0);
    CHECK(http_client_global_init() == 0);  /* idempotent */

    /* Every rejection happens before any connection is attempted. */
    CHECK(http_client_perform(NULL, &resp, err, sizeof(err)) == -1);
    CHECK(http_client_perform(&req, NULL, err, sizeof(err)) == -1);
    req.url = "https://evil.com/v1/me";
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    CHECK(strstr(err, "origin") != NULL);
    req.url = "http://127.0.0.1:9/v1/me"; /* loopback http without the explicit permission */
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    req.url = "https://api.spotify.com/v1/me";
    req.timeout_ms = 0U;
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    req.timeout_ms = 600001U;
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    req.timeout_ms = 1000U;
    req.bearer_token = "has space";
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    req.bearer_token = "bad\r\nX-Injected: 1";
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    CHECK(strstr(err, "bad") == NULL);  /* the token is never echoed back */
    req.bearer_token = "";
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    req.bearer_token = NULL;
    req.method = HTTP_METHOD_POST;  /* no content type, no body */
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    req.content_type = "application/x-www-form-urlencoded\r\nX: y";
    req.body = "a=b";
    req.body_len = 3U;
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    req.content_type = "application/x-www-form-urlencoded";
    req.body_len = 64U * 1024U + 1U;
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    req.method = (http_method_t)7;
    CHECK(http_client_perform(&req, &resp, err, sizeof(err)) == -1);
    CHECK(http_client_perform(&req, &resp, NULL, 0U) == -1);  /* the message buffer is optional */

    http_response_free(&resp);  /* idempotent on an empty response */
    http_response_free(NULL);
    http_client_global_cleanup();
    http_client_global_cleanup();
}

/* A string literal followed by its exact length (without the terminator). */
#define LIT(s) (s), (sizeof(s) - 1U)

/* ----------------------------------------- Iteration 3: spotify_common / spotify_auth */

static void set_env_var(const char *name, const char *value)
{
#if defined(_WIN32)
    (void)_putenv_s(name, (value != NULL) ? value : "");
#else
    if (value == NULL || value[0] == '\0') {
        (void)unsetenv(name);
    } else {
        (void)setenv(name, value, 1);
    }
#endif
}

static void test_spotify_sanitize_and_json(void)
{
    char out[64];
    char small[4];
    char deep[512];
    cJSON *parsed;
    const cJSON *object;
    uint32_t number = 7U;
    size_t i;

    /* Terminal escape injection: every control byte becomes '?'. */
    spotify_sanitize_copy(out, sizeof(out), "\x1b[31mRED\x07 x\r\ny\x7f");
    CHECK_STR(out, "?[31mRED? x??y?");
    spotify_sanitize_copy(out, sizeof(out), "plain text");
    CHECK_STR(out, "plain text");
    spotify_sanitize_copy(out, sizeof(out), "caf\xC3\xA9 \xE2\x82\xAC");  /* UTF-8 passes through */
    CHECK_STR(out, "caf\xC3\xA9 \xE2\x82\xAC");
    spotify_sanitize_copy(out, sizeof(out), "a\xC2\x9B" "31m");  /* C1 CSI */
    CHECK_STR(out, "a?31m");
    spotify_sanitize_copy(out, sizeof(out), "a\xFF" "b");  /* stray byte */
    CHECK_STR(out, "a?b");
    spotify_sanitize_copy(out, sizeof(out), "a\xC3");  /* truncated sequence at the end */
    CHECK(out[0] == 'a' && out[1] == '?' && out[2] == '\0');
    spotify_sanitize_copy(out, sizeof(out), NULL);
    CHECK_STR(out, "");
    spotify_sanitize_copy(out, sizeof(out), "");
    CHECK_STR(out, "");

    /* Truncation always leaves a terminated string and never half a character. */
    spotify_sanitize_copy(small, sizeof(small), "abcdef");
    CHECK_STR(small, "abc");
    spotify_sanitize_copy(small, sizeof(small), "ab\xC3\xA9");  /* needs 2 + 2 bytes: does not fit */
    CHECK_STR(small, "ab");
    spotify_sanitize_copy(small, 1U, "abc");
    CHECK_STR(small, "");
    spotify_sanitize_copy(NULL, 4U, "abc");  /* must not crash */
    spotify_sanitize_copy(small, 0U, "abc");

    /* JSON nesting is bounded well below cJSON's own 1000-level limit. */
    for (i = 0U; i < SPOTIFY_JSON_MAX_DEPTH; ++i) {
        deep[i] = '[';
        deep[SPOTIFY_JSON_MAX_DEPTH + i] = ']';
    }
    parsed = spotify_json_parse(deep, SPOTIFY_JSON_MAX_DEPTH * 2U);
    CHECK(parsed != NULL);
    cJSON_Delete(parsed);
    for (i = 0U; i < SPOTIFY_JSON_MAX_DEPTH + 1U; ++i) {
        deep[i] = '[';
        deep[SPOTIFY_JSON_MAX_DEPTH + 1U + i] = ']';
    }
    CHECK(spotify_json_parse(deep, (SPOTIFY_JSON_MAX_DEPTH + 1U) * 2U) == NULL);
    parsed = spotify_json_parse(LIT("{\"a\":\"[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[\\\"[[[[\"}"));
    CHECK(parsed != NULL);  /* brackets inside strings (and escaped quotes) are not nesting */
    cJSON_Delete(parsed);
    CHECK(spotify_json_parse(LIT("{broken")) == NULL);
    CHECK(spotify_json_parse(NULL, 5U) == NULL);
    CHECK(spotify_json_parse("{}", 0U) == NULL);

    /* Typed accessors tolerate any shape. */
    parsed = spotify_json_parse(LIT("{\"s\":\"v\\u001b\",\"n\":12,\"neg\":-1,\"big\":1e20,\"o\":{},\"a\":[],\"z\":null}"));
    CHECK(parsed != NULL);
    if (parsed != NULL) {
        CHECK(spotify_json_copy_string(parsed, "s", out, sizeof(out)) && strcmp(out, "v?") == 0);
        CHECK(!spotify_json_copy_string(parsed, "n", out, sizeof(out)) && out[0] == '\0');
        CHECK(!spotify_json_copy_string(parsed, "missing", out, sizeof(out)));
        CHECK(!spotify_json_copy_string(NULL, "s", out, sizeof(out)));
        CHECK(spotify_json_get_u32(parsed, "n", &number) && number == 12U);
        CHECK(!spotify_json_get_u32(parsed, "neg", &number) && number == 12U);
        CHECK(spotify_json_get_u32(parsed, "big", &number) && number == UINT32_MAX);
        CHECK(!spotify_json_get_u32(parsed, "s", &number));
        CHECK(!spotify_json_get_u32(parsed, "z", &number));
        CHECK(!spotify_json_get_u32(NULL, "n", &number));
        object = spotify_json_object(parsed, "o");
        CHECK(object != NULL);
        CHECK(spotify_json_object(parsed, "a") == NULL && spotify_json_object(parsed, "n") == NULL);
        CHECK(spotify_json_array(parsed, "a") != NULL && spotify_json_array(parsed, "o") == NULL);
        CHECK(spotify_json_object(NULL, "o") == NULL && spotify_json_array(NULL, "a") == NULL);
        cJSON_Delete(parsed);
    }

    spotify_set_error(out, sizeof(out), "bad\x1b[0m");
    CHECK_STR(out, "bad?[0m");
    spotify_set_error(NULL, 0U, "ignored");  /* the message buffer is optional */
}

static void test_spotify_config_and_client_id(void)
{
    spotify_config_t cfg;
    char err[SPOTIFY_ERR_CAP];
    char masked[32];
    char long_id[160];

    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    set_env_var("SPOTIC_WEB_API_URL", NULL);

    /* Production defaults: HTTPS only, no loopback exception. */
    CHECK(spotify_config_init(&cfg, "some/dir", 5000U, err, sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(cfg.accounts_url, "https://accounts.spotify.com");
    CHECK_STR(cfg.api_url, "https://api.spotify.com");
    CHECK_STR(cfg.data_dir, "some/dir");
    CHECK(!cfg.allow_loopback_http && cfg.timeout_ms == 5000U);

    /* Test overrides: loopback http and the Spotify origins are fine, trailing '/' is dropped. */
    set_env_var("SPOTIC_WEB_API_URL", "http://127.0.0.1:5555/");
    set_env_var("SPOTIC_ACCOUNTS_URL", "http://localhost:5556");
    CHECK(spotify_config_init(&cfg, "d", 1000U, err, sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(cfg.api_url, "http://127.0.0.1:5555");
    CHECK_STR(cfg.accounts_url, "http://localhost:5556");
    CHECK(cfg.allow_loopback_http);
    set_env_var("SPOTIC_WEB_API_URL", "https://api.spotify.com");
    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    CHECK(spotify_config_init(&cfg, "d", 1000U, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(!cfg.allow_loopback_http);  /* an https override does not unlock plain http */

    /* Unsafe overrides are a usage error that names the variable. */
    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    set_env_var("SPOTIC_WEB_API_URL", "http://evil.com:80");
    CHECK(spotify_config_init(&cfg, "d", 1000U, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(strstr(err, "SPOTIC_WEB_API_URL") != NULL);
    set_env_var("SPOTIC_WEB_API_URL", "https://evil.com");
    CHECK(spotify_config_init(&cfg, "d", 1000U, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    set_env_var("SPOTIC_WEB_API_URL", "http://127.0.0.1:5555/v1");  /* a path is not an origin */
    CHECK(spotify_config_init(&cfg, "d", 1000U, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    set_env_var("SPOTIC_WEB_API_URL", "http://127.0.0.1:5555?x=1");
    CHECK(spotify_config_init(&cfg, "d", 1000U, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    set_env_var("SPOTIC_WEB_API_URL", "http://127.0.0.1");  /* the port is mandatory */
    CHECK(spotify_config_init(&cfg, "d", 1000U, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    set_env_var("SPOTIC_WEB_API_URL", "http://user@127.0.0.1:5555");
    CHECK(spotify_config_init(&cfg, "d", 1000U, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    set_env_var("SPOTIC_WEB_API_URL", NULL);
    set_env_var("SPOTIC_ACCOUNTS_URL", "file:///x");
    CHECK(spotify_config_init(&cfg, "d", 1000U, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(strstr(err, "SPOTIC_ACCOUNTS_URL") != NULL);
    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    CHECK(spotify_config_init(&cfg, "", 1000U, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_config_init(NULL, "d", 1000U, err, sizeof(err)) == SPOTIFY_ERR_USAGE);

    /* Client ids. */
    CHECK(spotify_client_id_valid("4f8c9d0e1a2b3c4d5e6f7a8b9c0d1e2f"));
    CHECK(spotify_client_id_valid("a"));
    CHECK(spotify_client_id_valid("id-with_punct.~"));
    CHECK(!spotify_client_id_valid(""));
    CHECK(!spotify_client_id_valid(NULL));
    CHECK(!spotify_client_id_valid("has space"));
    CHECK(!spotify_client_id_valid("tab\there"));
    CHECK(!spotify_client_id_valid("new\nline"));
    CHECK(!spotify_client_id_valid("caf\xC3\xA9"));
    memset(long_id, 'a', 128U);
    long_id[128] = '\0';
    CHECK(spotify_client_id_valid(long_id));
    long_id[128] = 'a';
    long_id[129] = '\0';
    CHECK(!spotify_client_id_valid(long_id));

    spotify_mask_client_id("4f8c9d0e1a2b3c4d5e6f7a8b9c0d1e2f", masked, sizeof(masked));
    CHECK_STR(masked, "4f8c9d...");
    spotify_mask_client_id("abc", masked, sizeof(masked));
    CHECK_STR(masked, "abc");
    spotify_mask_client_id("abcdef", masked, sizeof(masked));
    CHECK_STR(masked, "abcdef");
    spotify_mask_client_id("abcdefg", masked, 8U);  /* too small for "abcdef..." */
    CHECK_STR(masked, "");
    spotify_mask_client_id(NULL, masked, sizeof(masked));
    CHECK_STR(masked, "");
}

static void fill_credentials(spotify_credentials_t *creds)
{
    memset(creds, 0, sizeof(*creds));
    (void)snprintf(creds->client_id, sizeof(creds->client_id), "%s", "client-123");
    (void)snprintf(creds->access_token, sizeof(creds->access_token), "%s", "ACCESS.token-1");
    (void)snprintf(creds->refresh_token, sizeof(creds->refresh_token), "%s", "REFRESH.token-1");
    creds->expires_at = 1795705200;
    (void)snprintf(creds->scope, sizeof(creds->scope), "%s", "user-library-read user-follow-read");
}

static void test_spotify_credentials_json_and_tokens(void)
{
    spotify_credentials_t creds;
    spotify_credentials_t parsed;
    spotify_credentials_t before;
    char err[SPOTIFY_ERR_CAP];
    char error_code[64];
    char description[128];
    size_t len = 0U;
    char *json;
    static const char refresh_rotated[] =
        "{\"access_token\":\"NEW.access\",\"token_type\":\"Bearer\",\"expires_in\":3600,"
        "\"refresh_token\":\"NEW.refresh\",\"scope\":\"user-library-read\"}";
    static const char refresh_plain[] =
        "{\"access_token\":\"NEW.access\",\"token_type\":\"Bearer\",\"expires_in\":3600}";

    /* On-disk document: round trip and strict validation. */
    fill_credentials(&creds);
    json = spotify_credentials_to_json(&creds, &len);
    CHECK(json != NULL && len == strlen(json));
    if (json != NULL) {
        CHECK(strstr(json, "\"version\":1") != NULL && strstr(json, "\"expires_at\":1795705200") != NULL);
        memset(&parsed, 0, sizeof(parsed));
        CHECK(spotify_credentials_from_json(json, len, &parsed) == SPOTIFY_OK);
        CHECK(memcmp(&parsed, &creds, sizeof(creds)) == 0);
        free(json);
    }
    memset(&parsed, 0, sizeof(parsed));
    CHECK(spotify_credentials_from_json(LIT("{\"version\":2,\"client_id\":\"c\",\"access_token\":\"a\","
                                        "\"refresh_token\":\"r\",\"expires_at\":1}"), &parsed) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_credentials_from_json(LIT("{\"client_id\":\"c\",\"access_token\":\"a\",\"refresh_token\":\"r\","
                                        "\"expires_at\":1}"), &parsed) == SPOTIFY_ERR_PROTOCOL);  /* no version */
    CHECK(spotify_credentials_from_json(LIT("{\"version\":1,\"client_id\":\"c\",\"access_token\":\"\","
                                        "\"refresh_token\":\"r\",\"expires_at\":1}"), &parsed) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_credentials_from_json(LIT("{\"version\":1,\"client_id\":\"c\",\"access_token\":\"a b\","
                                        "\"refresh_token\":\"r\",\"expires_at\":1}"), &parsed) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_credentials_from_json(LIT("{\"version\":1,\"client_id\":\"c\",\"access_token\":\"a\","
                                        "\"refresh_token\":\"r\",\"expires_at\":\"soon\"}"), &parsed) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_credentials_from_json(LIT("{\"version\":1,\"client_id\":\"c\",\"access_token\":\"a\","
                                        "\"refresh_token\":\"r\",\"expires_at\":-5}"), &parsed) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_credentials_from_json(LIT("[1,2]"), &parsed) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_credentials_from_json(LIT("{broken"), &parsed) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_credentials_from_json(NULL, 0U, &parsed) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_credentials_from_json(LIT("{}"), NULL) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_credentials_to_json(NULL, &len) == NULL);

    /* Validity with the 60 s refresh margin. */
    creds.expires_at = 10000;
    CHECK(spotify_credentials_token_valid(&creds, 9000));
    CHECK(spotify_credentials_token_valid(&creds, 9939));
    CHECK(!spotify_credentials_token_valid(&creds, 9940));  /* now + 60 >= expires_at */
    CHECK(!spotify_credentials_token_valid(&creds, 10000));
    CHECK(!spotify_credentials_token_valid(NULL, 0));
    creds.access_token[0] = '\0';
    CHECK(!spotify_credentials_token_valid(&creds, 0));

    /* Initial exchange: everything required. */
    memset(&creds, 0, sizeof(creds));
    (void)snprintf(creds.client_id, sizeof(creds.client_id), "%s", "client-123");
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"AT\",\"refresh_token\":\"RT\",\"expires_in\":3600,"
                                       "\"scope\":\"a b\",\"token_type\":\"Bearer\"}"), 1000, true, &creds,
                                       err, sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(creds.access_token, "AT");
    CHECK_STR(creds.refresh_token, "RT");
    CHECK(creds.expires_at == 4600);
    CHECK_STR(creds.scope, "a b");
    CHECK_STR(creds.client_id, "client-123");

    /* Refresh without rotation keeps the old refresh token; with rotation replaces it. */
    fill_credentials(&creds);
    CHECK(spotify_parse_token_response(refresh_plain, strlen(refresh_plain), 2000, false, &creds, err, sizeof(err)) ==
          SPOTIFY_OK);
    CHECK_STR(creds.access_token, "NEW.access");
    CHECK_STR(creds.refresh_token, "REFRESH.token-1");
    CHECK(creds.expires_at == 5600);
    CHECK_STR(creds.scope, "user-library-read user-follow-read");  /* no scope in the answer: unchanged */
    CHECK(spotify_parse_token_response(refresh_rotated, strlen(refresh_rotated), 2000, false, &creds, err,
                                       sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(creds.refresh_token, "NEW.refresh");
    CHECK_STR(creds.scope, "user-library-read");

    /* An empty or null refresh_token also means "not rotated". */
    fill_credentials(&creds);
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"A2\",\"expires_in\":60,\"refresh_token\":\"\"}"), 0,
                                       false, &creds, err, sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(creds.refresh_token, "REFRESH.token-1");
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"A3\",\"expires_in\":60,\"refresh_token\":null}"), 0,
                                       false, &creds, err, sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(creds.refresh_token, "REFRESH.token-1");

    /* Rejections never modify the credentials. */
    fill_credentials(&creds);
    before = creds;
    CHECK(spotify_parse_token_response(refresh_plain, strlen(refresh_plain), 0, true, &creds, err, sizeof(err)) ==
          SPOTIFY_ERR_PROTOCOL);  /* the initial exchange must carry a refresh token */
    CHECK(strstr(err, "refresh_token") != NULL);
    CHECK(spotify_parse_token_response(LIT("{\"expires_in\":3600,\"refresh_token\":\"r\"}"), 0, true, &creds, err,
                                       sizeof(err)) == SPOTIFY_ERR_PROTOCOL);  /* no access_token */
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"\",\"expires_in\":3600,\"refresh_token\":\"r\"}"), 0,
                                       true, &creds, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"a b\",\"expires_in\":3600,\"refresh_token\":\"r\"}"),
                                       0, true, &creds, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"a\",\"refresh_token\":\"r\"}"), 0, true, &creds, err,
                                       sizeof(err)) == SPOTIFY_ERR_PROTOCOL);  /* no expires_in */
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"a\",\"expires_in\":0,\"refresh_token\":\"r\"}"), 0,
                                       true, &creds, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"a\",\"expires_in\":-5,\"refresh_token\":\"r\"}"), 0,
                                       true, &creds, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"a\",\"expires_in\":\"3600\",\"refresh_token\":\"r\"}"),
                                       0, true, &creds, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"a\",\"expires_in\":1e12,\"refresh_token\":\"r\"}"), 0,
                                       true, &creds, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_token_response(LIT("{\"access_token\":\"a\",\"expires_in\":60,\"refresh_token\":5}"), 0, false,
                                       &creds, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_token_response(LIT("not json"), 0, true, &creds, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_token_response(LIT("[]"), 0, true, &creds, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_token_response(NULL, 0U, 0, true, &creds, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_token_response(refresh_rotated, strlen(refresh_rotated), 0, false, NULL, err, sizeof(err)) ==
          SPOTIFY_ERR_PROTOCOL);
    CHECK(memcmp(&before, &creds, sizeof(creds)) == 0);
    {
        /* A refresh with nothing to refresh from: neither stored nor returned. */
        spotify_credentials_t empty;

        memset(&empty, 0, sizeof(empty));
        CHECK(spotify_parse_token_response(refresh_plain, strlen(refresh_plain), 0, false, &empty, err, sizeof(err)) ==
              SPOTIFY_ERR_PROTOCOL);
    }

    /* A token longer than the buffer is refused, not truncated. */
    {
        char huge[SPOTIFY_TOKEN_CAP + 64U];
        char document[SPOTIFY_TOKEN_CAP + 160U];

        memset(huge, 'T', sizeof(huge) - 1U);
        huge[sizeof(huge) - 1U] = '\0';
        (void)snprintf(document, sizeof(document), "{\"access_token\":\"%s\",\"expires_in\":60,\"refresh_token\":\"r\"}", huge);
        CHECK(spotify_parse_token_response(document, strlen(document), 0, true, &creds, err, sizeof(err)) ==
              SPOTIFY_ERR_PROTOCOL);
    }

    /* OAuth error bodies. */
    CHECK(spotify_parse_oauth_error(LIT("{\"error\":\"invalid_grant\",\"error_description\":\"Refresh token revoked\"}"),
                                    error_code, sizeof(error_code), description, sizeof(description)));
    CHECK_STR(error_code, "invalid_grant");
    CHECK_STR(description, "Refresh token revoked");
    CHECK(spotify_parse_oauth_error(LIT("{\"error\":\"x\\u001b[0m\"}"), error_code, sizeof(error_code), description,
                                    sizeof(description)));
    CHECK_STR(error_code, "x?[0m");
    CHECK_STR(description, "");
    CHECK(!spotify_parse_oauth_error(LIT("{\"error\":{\"status\":400}}"), error_code, sizeof(error_code), description,
                                     sizeof(description)));  /* the Web API error shape is not an OAuth error */
    CHECK(!spotify_parse_oauth_error(LIT("<html>"), error_code, sizeof(error_code), description, sizeof(description)));
    CHECK(!spotify_parse_oauth_error(NULL, 0U, error_code, sizeof(error_code), NULL, 0U));
    spotify_credentials_wipe(&creds);
    CHECK(creds.access_token[0] == '\0' && creds.expires_at == 0);
    spotify_credentials_wipe(NULL);
}

static void test_spotify_callback_parser(void)
{
    spotify_callback_t cb;
    char request[1024];
    char big_code[700];

    /* The redirect Spotify sends. */
    CHECK(spotify_parse_callback_request(LIT("GET /callback?code=abc&state=xyz HTTP/1.1\r\nHost: 127.0.0.1:8888\r\n\r\n"),
                                         &cb) == SPOTIFY_CALLBACK_RESULT);
    CHECK_STR(cb.code, "abc");
    CHECK_STR(cb.state, "xyz");
    CHECK_STR(cb.error, "");

    /* Percent-encoding, HTTP/1.0, bare-LF line ends and parameter order. */
    (void)snprintf(request, sizeof(request), "GET /callback?state=a%%2Bb%%2Fc&code=AQ%%20D-_x~ HTTP/1.0\r\n\r\n");
    CHECK(spotify_parse_callback_request(request, strlen(request), &cb) == SPOTIFY_CALLBACK_RESULT);
    CHECK_STR(cb.state, "a+b/c");
    CHECK_STR(cb.code, "AQ D-_x~");
    (void)snprintf(request, sizeof(request), "GET /callback?code=c1&state=s1 HTTP/1.1\nHost: x\n\n");
    CHECK(spotify_parse_callback_request(request, strlen(request), &cb) == SPOTIFY_CALLBACK_RESULT);
    CHECK_STR(cb.code, "c1");

    /* Denial: the error text is sanitized for display. */
    (void)snprintf(request, sizeof(request),
                   "GET /callback?error=access_denied&error_description=User%%20said%%20no%%1B%%5B31m&state=s HTTP/1.1\r\n\r\n");
    CHECK(spotify_parse_callback_request(request, strlen(request), &cb) == SPOTIFY_CALLBACK_RESULT);
    CHECK_STR(cb.error, "access_denied");
    CHECK_STR(cb.error_description, "User said no?[31m");
    CHECK_STR(cb.state, "s");

    /* The callback path without parameters is still a RESULT (the caller then fails the state check). */
    CHECK(spotify_parse_callback_request(LIT("GET /callback HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_RESULT);
    CHECK_STR(cb.state, "");
    CHECK(spotify_parse_callback_request(LIT("GET /callback? HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_RESULT);
    CHECK(spotify_parse_callback_request(LIT("GET /callback?code&state= HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_RESULT);
    CHECK_STR(cb.code, "");
    CHECK(spotify_parse_callback_request(LIT("GET /callback?code=a&code=b&state=s HTTP/1.1\r\n\r\n"), &cb) ==
          SPOTIFY_CALLBACK_RESULT);
    CHECK_STR(cb.code, "a");  /* the first occurrence wins */
    CHECK(spotify_parse_callback_request(LIT("GET /callback?x=1&unknown_param_with_a_very_long_name_here=2&code=c HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_RESULT);
    CHECK_STR(cb.code, "c");

    /* Other paths are recognised but never treated as the callback. */
    CHECK(spotify_parse_callback_request(LIT("GET /favicon.ico HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_OTHER_PATH);
    CHECK(spotify_parse_callback_request(LIT("GET / HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_OTHER_PATH);
    CHECK(spotify_parse_callback_request(LIT("GET /callbackx?code=a HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_OTHER_PATH);
    CHECK(spotify_parse_callback_request(LIT("GET /callback/?code=a HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_OTHER_PATH);
    CHECK(spotify_parse_callback_request(LIT("GET /Callback?code=a HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_OTHER_PATH);
    CHECK_STR(cb.code, "");

    /* Malformed requests. */
    CHECK(spotify_parse_callback_request(LIT("POST /callback?code=a HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("get /callback HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET /callback HTTP/2.0\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET /callback HTTP/1.1 extra\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET /callback\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET callback HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET  HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET /callback HTTP/1.1"), &cb) == SPOTIFY_CALLBACK_MALFORMED);  /* no line end */
    CHECK(spotify_parse_callback_request(LIT("garbage\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET /callback?code=a\x01 HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET /callback?code=%ZZ HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET /callback?code=%2 HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET /callback?code=a%00b HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK_STR(cb.code, "");  /* a rejected query leaves nothing behind */
    CHECK(spotify_parse_callback_request(LIT("GET /callback?code=a\0b HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET /callback?state=%41 HTTP/1.1\r\n\r\n"), &cb) == SPOTIFY_CALLBACK_RESULT);
    CHECK_STR(cb.state, "A");
    CHECK(spotify_parse_callback_request(NULL, 10U, &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request("GET /callback HTTP/1.1\r\n\r\n", 0U, &cb) == SPOTIFY_CALLBACK_MALFORMED);
    CHECK(spotify_parse_callback_request(LIT("GET /callback HTTP/1.1\r\n\r\n"), NULL) == SPOTIFY_CALLBACK_MALFORMED);

    /* Values longer than the buffers are rejected, not truncated. */
    memset(big_code, 'c', sizeof(big_code) - 1U);
    big_code[sizeof(big_code) - 1U] = '\0';
    (void)snprintf(request, sizeof(request), "GET /callback?code=%s&state=s HTTP/1.1\r\n\r\n", big_code);
    CHECK(spotify_parse_callback_request(request, strlen(request), &cb) == SPOTIFY_CALLBACK_MALFORMED);
    (void)snprintf(request, sizeof(request), "GET /callback?state=%s HTTP/1.1\r\n\r\n", big_code);
    CHECK(spotify_parse_callback_request(request, strlen(request), &cb) == SPOTIFY_CALLBACK_MALFORMED);
}

static void test_spotify_credentials_storage(void)
{
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_credentials_t loaded;
    char err[SPOTIFY_ERR_CAP];
    char dir[512];
    char file[512];
    char tmp_file[512];
    char *big;

    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    set_env_var("SPOTIC_WEB_API_URL", NULL);
    make_path(dir, sizeof(dir), root, "webauth");
    make_path(file, sizeof(file), dir, "web_auth.json");
    make_path(tmp_file, sizeof(tmp_file), dir, "web_auth.json.tmp");
    (void)platform_remove_file(file);
    (void)platform_remove_file(tmp_file);
    CHECK(spotify_config_init(&cfg, dir, 1000U, err, sizeof(err)) == SPOTIFY_OK);
    fill_credentials(&creds);

    /* Missing file: not logged in (exit 3 material), with a hint. */
    CHECK(spotify_credentials_load(&cfg, &loaded, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "auth-login") != NULL);

    /* Save creates the directory and the file; load returns identical data. */
    CHECK(spotify_credentials_save(&cfg, &creds, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(platform_file_exists(file) && !platform_file_exists(tmp_file));
    memset(&loaded, 0, sizeof(loaded));
    CHECK(spotify_credentials_load(&cfg, &loaded, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(memcmp(&loaded, &creds, sizeof(creds)) == 0);

    /* Soloist's own files in the same directory are never touched by logout. */
    {
        char other[512];

        make_path(other, sizeof(other), dir, "soloist.pid");
        CHECK(write_file(other, "123\n"));
        CHECK(spotify_credentials_delete(&cfg, err, sizeof(err)) == SPOTIFY_OK);
        CHECK(!platform_file_exists(file));
        CHECK(platform_file_exists(other));
        CHECK(spotify_credentials_delete(&cfg, err, sizeof(err)) == SPOTIFY_OK);  /* idempotent */
        CHECK(platform_remove_file(other) == 0);
    }

    /* Corrupt or hostile files are reported as unreadable and never crash. */
    CHECK(write_file(file, "{not json"));
    CHECK(spotify_credentials_load(&cfg, &loaded, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "unreadable") != NULL);
    CHECK(write_file(file, "{\"version\":1}"));
    CHECK(spotify_credentials_load(&cfg, &loaded, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(write_file(file, ""));
    CHECK(spotify_credentials_load(&cfg, &loaded, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    big = (char *)malloc(SPOTIFY_AUTH_FILE_MAX_BYTES + 2U);
    CHECK(big != NULL);
    if (big != NULL) {
        memset(big, ' ', SPOTIFY_AUTH_FILE_MAX_BYTES + 1U);
        big[SPOTIFY_AUTH_FILE_MAX_BYTES + 1U] = '\0';
        CHECK(write_file(file, big));  /* one byte over the 64 KiB cap */
        CHECK(spotify_credentials_load(&cfg, &loaded, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
        free(big);
    }
    CHECK(spotify_credentials_delete(&cfg, err, sizeof(err)) == SPOTIFY_OK);
    (void)TEST_RMDIR(dir);
}

static void test_spotify_login_flow(void)
{
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    spotify_config_t cfg;
    spotify_login_t login;
    spotify_login_t second;
    char err[SPOTIFY_ERR_CAP];
    char dir[512];
    char file[512];
    char request[512];
    char reply[256];
    uint8_t digest[CRYPTO_SHA256_DIGEST_LEN];
    char challenge[CRYPTO_BASE64URL_CAP(CRYPTO_SHA256_DIGEST_LEN)];
    char expected[160];
    spotic_socket_t client = SPOTIC_INVALID_SOCKET;
    uint16_t port = 0U;
    uint16_t candidate;
    int got;

    CHECK(platform_net_init() == 0);
    make_path(dir, sizeof(dir), root, "login");
    make_path(file, sizeof(file), dir, "web_auth.json");
    /* The token endpoint is a closed loopback port: every exchange attempt fails fast. */
    set_env_var("SPOTIC_ACCOUNTS_URL", "http://127.0.0.1:9");
    set_env_var("SPOTIC_WEB_API_URL", NULL);
    CHECK(spotify_config_init(&cfg, dir, 2000U, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(http_client_global_init() == 0);

    /* Invalid input is refused before anything is bound. */
    CHECK(spotify_login_begin(&cfg, "has space", 47300U, &login, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(login.listener == SPOTIC_INVALID_SOCKET);
    CHECK(spotify_login_begin(&cfg, "", 47300U, &login, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_login_begin(&cfg, "client-1", 0U, &login, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_login_begin(NULL, "client-1", 47300U, &login, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_login_wait(&cfg, &login, 100U, err, sizeof(err)) == SPOTIFY_ERR_USAGE);  /* nothing is listening */
    spotify_login_end(&login);
    spotify_login_end(NULL);

    for (candidate = 47300U; candidate < 47360U && port == 0U; ++candidate) {
        if (spotify_login_begin(&cfg, "client-1", candidate, &login, err, sizeof(err)) == SPOTIFY_OK) {
            port = candidate;
        }
    }
    CHECK(port != 0U);
    if (port == 0U) {
        http_client_global_cleanup();
        platform_net_cleanup();
        return;
    }

    /* PKCE material and URL. */
    CHECK(strlen(login.code_verifier) == 64U && strlen(login.state) == 32U);
    CHECK(strspn(login.code_verifier, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == 64U);
    crypto_sha256((const uint8_t *)login.code_verifier, strlen(login.code_verifier), digest);
    CHECK(crypto_base64url_encode(digest, sizeof(digest), challenge, sizeof(challenge)) == 43);
    (void)snprintf(expected, sizeof(expected), "code_challenge_method=S256&code_challenge=%s&state=%s&scope=", challenge, login.state);
    CHECK(strncmp(login.authorize_url, "http://127.0.0.1:9/authorize?client_id=client-1&response_type=code", 63U) == 0);
    CHECK(strstr(login.authorize_url, expected) != NULL);
    (void)snprintf(expected, sizeof(expected), "redirect_uri=http%%3A%%2F%%2F127.0.0.1%%3A%u%%2Fcallback&", (unsigned)port);
    CHECK(strstr(login.authorize_url, expected) != NULL);
    CHECK(strstr(login.authorize_url, "scope=user-library-read%20playlist-read-private%20playlist-read-collaborative"
                                      "%20user-follow-read%20user-read-playback-position") != NULL);
    CHECK(strstr(login.authorize_url, login.code_verifier) == NULL);  /* the verifier never leaves the process */
    CHECK_STR(login.redirect_uri + strlen(login.redirect_uri) - 9U, "/callback");

    /* A second login on the same port reports the bind failure and the way out. */
    CHECK(spotify_login_begin(&cfg, "client-2", port, &second, err, sizeof(err)) == SPOTIFY_ERR_NETWORK);
    CHECK(strstr(err, "--redirect-port") != NULL);
    CHECK(second.listener == SPOTIC_INVALID_SOCKET);

    /* Wrong state: aborted with a 400 page, and no credentials are written. */
    (void)snprintf(request, sizeof(request), "GET /callback?code=abc&state=WRONG HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK(platform_tcp_connect("127.0.0.1", port, 2000U, &client) == 0);
    CHECK(platform_tcp_send_all(client, (const uint8_t *)request, strlen(request)) == 0);
    CHECK(spotify_login_wait(&cfg, &login, 3000U, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "state") != NULL);
    got = platform_tcp_recv_some(client, (uint8_t *)reply, sizeof(reply) - 1U);
    CHECK(got > 12);
    if (got > 12) {
        reply[got] = '\0';
        CHECK(strncmp(reply, "HTTP/1.1 400", 12U) == 0);
    }
    platform_tcp_close(&client);
    CHECK(!platform_file_exists(file));

    /* A missing state is a mismatch too. */
    CHECK(platform_tcp_connect("127.0.0.1", port, 2000U, &client) == 0);
    (void)snprintf(request, sizeof(request), "GET /callback?code=abc HTTP/1.1\r\n\r\n");
    CHECK(platform_tcp_send_all(client, (const uint8_t *)request, strlen(request)) == 0);
    CHECK(spotify_login_wait(&cfg, &login, 3000U, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    platform_tcp_close(&client);

    /* The user denied access (state is right): reported with Spotify's reason, 200 page. */
    (void)snprintf(request, sizeof(request),
                   "GET /callback?error=access_denied&error_description=User%%20denied&state=%s HTTP/1.1\r\n\r\n", login.state);
    CHECK(platform_tcp_connect("127.0.0.1", port, 2000U, &client) == 0);
    CHECK(platform_tcp_send_all(client, (const uint8_t *)request, strlen(request)) == 0);
    CHECK(spotify_login_wait(&cfg, &login, 3000U, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "access_denied") != NULL && strstr(err, "User denied") != NULL);
    got = platform_tcp_recv_some(client, (uint8_t *)reply, sizeof(reply) - 1U);
    CHECK(got > 12 && strncmp(reply, "HTTP/1.1 200", 12U) == 0);
    platform_tcp_close(&client);

    /* Right state but no code. */
    (void)snprintf(request, sizeof(request), "GET /callback?state=%s HTTP/1.1\r\n\r\n", login.state);
    CHECK(platform_tcp_connect("127.0.0.1", port, 2000U, &client) == 0);
    CHECK(platform_tcp_send_all(client, (const uint8_t *)request, strlen(request)) == 0);
    CHECK(spotify_login_wait(&cfg, &login, 3000U, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "code") != NULL);
    platform_tcp_close(&client);

    /* A favicon request and a malformed one are answered and ignored: the wait ends on its own timeout. */
    {
        spotic_socket_t favicon = SPOTIC_INVALID_SOCKET;
        spotic_socket_t junk = SPOTIC_INVALID_SOCKET;
        char favicon_reply[64];

        CHECK(platform_tcp_connect("127.0.0.1", port, 2000U, &favicon) == 0);
        CHECK(platform_tcp_connect("127.0.0.1", port, 2000U, &junk) == 0);
        (void)snprintf(request, sizeof(request), "GET /favicon.ico HTTP/1.1\r\n\r\n");
        CHECK(platform_tcp_send_all(favicon, (const uint8_t *)request, strlen(request)) == 0);
        (void)snprintf(request, sizeof(request), "POST /callback HTTP/1.1\r\n\r\n");
        CHECK(platform_tcp_send_all(junk, (const uint8_t *)request, strlen(request)) == 0);
        CHECK(spotify_login_wait(&cfg, &login, 400U, err, sizeof(err)) == SPOTIFY_ERR_NETWORK);
        CHECK(strstr(err, "timed out") != NULL);
        got = platform_tcp_recv_some(favicon, (uint8_t *)favicon_reply, sizeof(favicon_reply) - 1U);
        CHECK(got > 12 && strncmp(favicon_reply, "HTTP/1.1 404", 12U) == 0);
        got = platform_tcp_recv_some(junk, (uint8_t *)favicon_reply, sizeof(favicon_reply) - 1U);
        CHECK(got > 12 && strncmp(favicon_reply, "HTTP/1.1 400", 12U) == 0);
        platform_tcp_close(&favicon);
        platform_tcp_close(&junk);
    }

    /* A connection that never sends anything does not hang the wait past its deadline. */
    CHECK(platform_tcp_connect("127.0.0.1", port, 2000U, &client) == 0);
    {
        const uint64_t started = platform_now_ms();

        CHECK(spotify_login_wait(&cfg, &login, 500U, err, sizeof(err)) == SPOTIFY_ERR_NETWORK);
        CHECK(platform_now_ms() - started < 6000U);
    }
    platform_tcp_close(&client);

    /* A good callback reaches the token endpoint; here it is unreachable: network failure, nothing stored. */
    (void)snprintf(request, sizeof(request), "GET /callback?code=GOODCODE&state=%s HTTP/1.1\r\n\r\n", login.state);
    CHECK(platform_tcp_connect("127.0.0.1", port, 2000U, &client) == 0);
    CHECK(platform_tcp_send_all(client, (const uint8_t *)request, strlen(request)) == 0);
    CHECK(spotify_login_wait(&cfg, &login, 3000U, err, sizeof(err)) == SPOTIFY_ERR_NETWORK);
    CHECK(strstr(err, "accounts service") != NULL);
    CHECK(strstr(err, "GOODCODE") == NULL && strstr(err, login.code_verifier) == NULL);
    got = platform_tcp_recv_some(client, (uint8_t *)reply, sizeof(reply) - 1U);
    CHECK(got > 12 && strncmp(reply, "HTTP/1.1 200", 12U) == 0);
    platform_tcp_close(&client);
    CHECK(!platform_file_exists(file));

    /* Ending the login wipes the verifier and releases the port. */
    spotify_login_end(&login);
    CHECK(login.listener == SPOTIC_INVALID_SOCKET && login.code_verifier[0] == '\0' && login.state[0] == '\0');
    CHECK(spotify_login_begin(&cfg, "client-1", port, &second, err, sizeof(err)) == SPOTIFY_OK);
    spotify_login_end(&second);

    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    (void)TEST_RMDIR(dir);
    http_client_global_cleanup();
    platform_net_cleanup();
}

/* --------------------------------------------- Iteration 3: spotify_api parsers */

#define SAMPLE_ALBUM_ID "4m2880jivSbbyEGAKfITCa"
#define SAMPLE_TRACK_ID "4cOdK2wGLETKBW3PvgPWqT"

static void test_spotify_parse_albums_and_artist_albums(void)
{
    spotify_album_page_t page;
    char err[SPOTIFY_ERR_CAP];
    static const char saved[] =
        "{\"limit\":2,\"offset\":0,\"total\":48,\"next\":\"https://api.spotify.com/v1/me/albums?offset=2&limit=2\","
        "\"items\":["
        "{\"added_at\":\"2026-03-15T10:00:00Z\",\"album\":{\"id\":\"" SAMPLE_ALBUM_ID "\","
        "\"uri\":\"spotify:album:" SAMPLE_ALBUM_ID "\",\"name\":\"Random Access Memories\","
        "\"album_type\":\"album\",\"release_date\":\"2013-05-17\",\"total_tracks\":13,"
        "\"artists\":[{\"id\":\"4tZwfgrHOc3mvqYlEYSvVi\",\"name\":\"Daft Punk\"},{\"name\":\"Pharrell\"}]}},"
        "{\"album\":{\"id\":\"2noRn2Aes5aoNVsU6iWThc\",\"name\":\"Discovery\",\"artists\":[]}},"
        "{\"album\":null},{\"added_at\":\"x\"},"
        "{\"album\":{\"id\":\"bad/id\",\"uri\":\"spotify:album:also/bad\",\"name\":\"Injected\"}},"
        "{\"album\":{\"id\":\"1\",\"uri\":\"spotify:track:" SAMPLE_TRACK_ID "\",\"name\":\"Wrong type\"}}"
        "]}";

    /* Saved albums: wrapper unwrapped, removed 2026 fields not needed, bad entries skipped. */
    CHECK(spotify_parse_albums_json(saved, strlen(saved), 0U, 2U, &page, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(page.items != NULL && page.info.count == 3U && page.info.fetched == 6U);
    if (page.items != NULL && page.info.count == 3U) {
        CHECK_STR(page.items[0].id, SAMPLE_ALBUM_ID);
        CHECK_STR(page.items[0].uri, "spotify:album:" SAMPLE_ALBUM_ID);
        CHECK_STR(page.items[0].name, "Random Access Memories");
        CHECK_STR(page.items[0].artists, "Daft Punk, Pharrell");
        CHECK_STR(page.items[0].release_date, "2013-05-17");
        CHECK_STR(page.items[0].album_type, "album");
        CHECK(page.items[0].total_tracks == 13U);
        /* Only an id: the URI is derived from it. */
        CHECK_STR(page.items[1].uri, "spotify:album:2noRn2Aes5aoNVsU6iWThc");
        CHECK_STR(page.items[1].name, "Discovery");
        CHECK_STR(page.items[1].artists, "");
        CHECK(page.items[1].total_tracks == 0U && page.items[1].release_date[0] == '\0');
        /* A mismatching URI type falls back to the (valid) id. */
        CHECK_STR(page.items[2].uri, "spotify:album:1");
    }
    CHECK(!page.info.is_cursor && page.info.limit == 2U && page.info.offset == 0U && page.info.total == 48U);
    CHECK(page.info.has_next && page.info.next_offset == 6U);  /* offset + what was fetched, not the limit */
    spotify_album_page_free(&page);
    CHECK(page.items == NULL && page.info.count == 0U);
    spotify_album_page_free(&page);  /* idempotent */
    spotify_album_page_free(NULL);

    /* Last page: nothing more, even though the request asked for more. */
    CHECK(spotify_parse_albums_json(LIT("{\"total\":3,\"offset\":2,\"next\":null,\"items\":[{\"album\":{\"id\":\"a1\"}}]}"),
                                    2U, 20U, &page, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(page.info.count == 1U && !page.info.has_next && page.info.offset == 2U && page.info.total == 3U);
    spotify_album_page_free(&page);

    /* An empty list is fine; "next" cannot invent a page when nothing came back. */
    CHECK(spotify_parse_albums_json(LIT("{\"total\":0,\"next\":\"https://x/\",\"items\":[]}"), 0U, 20U, &page, err,
                                    sizeof(err)) == SPOTIFY_OK);
    CHECK(page.items == NULL && page.info.count == 0U && !page.info.has_next);
    spotify_album_page_free(&page);

    /* Artist albums are plain simplified albums (no wrapper). */
    CHECK(spotify_parse_artist_albums_json(LIT("{\"total\":15,\"limit\":10,\"offset\":0,\"items\":["
                                               "{\"id\":\"" SAMPLE_ALBUM_ID "\",\"name\":\"RAM\",\"album_type\":\"single\","
                                               "\"artists\":[{\"name\":\"Daft Punk\"}],\"total_tracks\":1}]}"),
                                           0U, 10U, &page, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(page.info.count == 1U && page.info.has_next && page.info.next_offset == 1U);
    CHECK(page.items != NULL && strcmp(page.items[0].album_type, "single") == 0);
    spotify_album_page_free(&page);

    /* Hostile text is neutralized. */
    CHECK(spotify_parse_albums_json(LIT("{\"items\":[{\"album\":{\"id\":\"a1\",\"name\":\"\\u001b[31mRED\\u0007\","
                                         "\"artists\":[{\"name\":\"x\\u001b]0;pwn\\u0007\"}]}}],\"total\":1}"),
                                    0U, 20U, &page, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(page.items != NULL && strcmp(page.items[0].name, "?[31mRED?") == 0);
    CHECK(page.items != NULL && strcmp(page.items[0].artists, "x?]0;pwn?") == 0);
    spotify_album_page_free(&page);

    /* Wrong documents are protocol errors and leave an empty page. */
    CHECK(spotify_parse_albums_json(LIT("{broken"), 0U, 20U, &page, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(page.items == NULL && page.info.count == 0U);
    CHECK(spotify_parse_albums_json(LIT("[]"), 0U, 20U, &page, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_albums_json(LIT("{\"total\":1}"), 0U, 20U, &page, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "item list") != NULL);
    CHECK(spotify_parse_albums_json(LIT("{\"items\":{}}"), 0U, 20U, &page, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_albums_json(NULL, 0U, 0U, 20U, &page, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_albums_json(LIT("{\"items\":[]}"), 0U, 20U, NULL, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    {
        char deep[SPOTIFY_JSON_MAX_DEPTH * 2U + 64U];
        size_t i;
        size_t used = 0U;

        used += (size_t)snprintf(deep + used, sizeof(deep) - used, "{\"items\":[");
        for (i = 0U; i < SPOTIFY_JSON_MAX_DEPTH + 2U; ++i) {
            deep[used++] = '[';
        }
        for (i = 0U; i < SPOTIFY_JSON_MAX_DEPTH + 2U; ++i) {
            deep[used++] = ']';
        }
        used += (size_t)snprintf(deep + used, sizeof(deep) - used, "]}");
        CHECK(spotify_parse_albums_json(deep, used, 0U, 20U, &page, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    }
    CHECK(page.items == NULL);

    /* A server that sends more than a page cannot make us allocate more than SPOTIFY_MAX_PAGE_ITEMS. */
    {
        char *big = (char *)malloc(16384U);
        size_t used = 0U;
        unsigned i;

        CHECK(big != NULL);
        if (big != NULL) {
            used += (size_t)snprintf(big, 16384U, "{\"total\":500,\"items\":[");
            for (i = 0U; i < 80U; ++i) {
                used += (size_t)snprintf(big + used, 16384U - used, "%s{\"id\":\"a%u\",\"name\":\"n%u\"}", i ? "," : "", i, i);
            }
            used += (size_t)snprintf(big + used, 16384U - used, "]}");
            CHECK(spotify_parse_artist_albums_json(big, used, 0U, 10U, &page, err, sizeof(err)) == SPOTIFY_OK);
            CHECK(page.info.count == SPOTIFY_MAX_PAGE_ITEMS && page.info.fetched == SPOTIFY_MAX_PAGE_ITEMS);
            CHECK(page.info.next_offset == SPOTIFY_MAX_PAGE_ITEMS);
            spotify_album_page_free(&page);
            free(big);
        }
    }
}

static void test_spotify_parse_playlists(void)
{
    spotify_playlist_page_t page;
    char err[SPOTIFY_ERR_CAP];
    static const char json[] =
        "{\"limit\":20,\"offset\":0,\"total\":12,"
        "\"next\":\"http://127.0.0.1:1/v1/users/evil/playlists?offset=20\",\"items\":["
        "{\"id\":\"3cEYpjA9oz9GiPac4AsH4n\",\"uri\":\"spotify:playlist:3cEYpjA9oz9GiPac4AsH4n\","
        "\"name\":\"Late Night Coding\",\"owner\":{\"id\":\"mario\",\"display_name\":\"Mario R.\"},"
        "\"public\":false,\"collaborative\":true,\"items\":{\"total\":45,\"href\":\"x\"}},"
        "{\"id\":\"37i9dQZF1DXcBWIGoYBM5M\",\"name\":\"Today's Top Hits\",\"owner\":{\"id\":\"spotify\"},"
        "\"public\":true,\"collaborative\":false},"
        "{\"id\":\"37i9dQZF1DX0XUsuxWHRQd\",\"name\":\"Null items\",\"owner\":{\"id\":\"x\",\"display_name\":\"\"},"
        "\"public\":null,\"items\":null},"
        "{\"id\":\"1111111111111111111111\",\"name\":\"Old schema\",\"tracks\":{\"total\":9}},"
        "null,{\"name\":\"no id\"}]}";

    CHECK(spotify_parse_playlists_json(json, strlen(json), 0U, 20U, &page, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(page.items != NULL && page.info.count == 4U && page.info.fetched == 6U);
    if (page.items != NULL && page.info.count == 4U) {
        CHECK_STR(page.items[0].name, "Late Night Coding");
        CHECK_STR(page.items[0].owner, "Mario R.");
        CHECK(page.items[0].total_items == 45U && !page.items[0].items_restricted);
        CHECK(!page.items[0].is_public && page.items[0].collaborative);
        CHECK_STR(page.items[0].uri, "spotify:playlist:3cEYpjA9oz9GiPac4AsH4n");

        /* No "items" object: restricted (Development Mode), and the owner falls back to the id. */
        CHECK(page.items[1].items_restricted && page.items[1].total_items == 0U);
        CHECK_STR(page.items[1].owner, "spotify");
        CHECK(page.items[1].is_public && !page.items[1].collaborative);
        CHECK_STR(page.items[1].name, "Today's Top Hits");
        CHECK(page.items[2].items_restricted);  /* items: null */
        CHECK_STR(page.items[2].owner, "x");     /* empty display name falls back too */
        CHECK(!page.items[2].is_public);          /* public: null is not true */
        CHECK(page.items[3].items_restricted && page.items[3].total_items == 0U);  /* pre-2026 "tracks" is ignored */
    }
    /* The server's broken "next" is only a hint; the request for the next page is ours to build. */
    CHECK(page.info.has_next && page.info.next_offset == 6U && page.info.total == 12U);
    spotify_playlist_page_free(&page);

    CHECK(spotify_parse_playlists_json(LIT("{\"total\":2,\"offset\":0,\"next\":null,\"items\":["
                                            "{\"id\":\"37i9dQZF1DX0XUsuxWHRQd\",\"name\":\"a\"},"
                                            "{\"id\":\"37i9dQZF1DX0XUsuxWHRQe\",\"name\":\"b\"}]}"),
                                       0U, 20U, &page, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(!page.info.has_next);  /* offset + fetched == total */
    spotify_playlist_page_free(&page);
    CHECK(spotify_parse_playlists_json(LIT("{\"total\":50,\"next\":null,\"items\":[{\"id\":\"p1\",\"name\":\"a\"}]}"), 20U,
                                       20U, &page, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(page.info.has_next && page.info.next_offset == 21U);  /* the total says there is more even if next is null */
    spotify_playlist_page_free(&page);
}

static void test_spotify_parse_artists_and_shows(void)
{
    spotify_artist_page_t artists;
    spotify_show_page_t shows;
    char err[SPOTIFY_ERR_CAP];
    static const char following[] =
        "{\"artists\":{\"limit\":20,\"total\":15,\"cursors\":{\"after\":\"0OdUWJ0sBjDrqHygGUXeCF\"},"
        "\"next\":\"https://api.spotify.com/v1/me/following?type=artist&after=0OdUWJ0sBjDrqHygGUXeCF&limit=20\","
        "\"items\":[{\"id\":\"0OdUWJ0sBjDrqHygGUXeCF\",\"uri\":\"spotify:artist:0OdUWJ0sBjDrqHygGUXeCF\","
        "\"name\":\"Band of Horses\",\"genres\":[\"indie rock\",\"indie folk\"]},"
        "{\"id\":\"0gxyHStUsqpMadRV0Di1Qt\",\"name\":\"Rick Astley\"},{\"name\":\"no id\"}]}}";

    CHECK(spotify_parse_artists_json(following, strlen(following), 20U, &artists, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(artists.items != NULL && artists.info.count == 2U);
    CHECK(artists.info.is_cursor && artists.info.limit == 20U && artists.info.total == 15U);
    CHECK(artists.info.has_next && strcmp(artists.info.next_after, "0OdUWJ0sBjDrqHygGUXeCF") == 0);
    if (artists.items != NULL && artists.info.count == 2U) {
        CHECK_STR(artists.items[0].name, "Band of Horses");
        CHECK_STR(artists.items[0].genres, "indie rock, indie folk");
        CHECK_STR(artists.items[1].uri, "spotify:artist:0gxyHStUsqpMadRV0Di1Qt");
        CHECK_STR(artists.items[1].genres, "");  /* genres are often empty since 2026 */
    }
    spotify_artist_page_free(&artists);

    /* The end of the list: a null (or empty, or absent) cursor means no next page. */
    CHECK(spotify_parse_artists_json(LIT("{\"artists\":{\"total\":1,\"cursors\":{\"after\":null},\"items\":[{\"id\":\"a1\"}]}}"),
                                     20U, &artists, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(artists.info.count == 1U && !artists.info.has_next && artists.info.next_after[0] == '\0');
    spotify_artist_page_free(&artists);
    CHECK(spotify_parse_artists_json(LIT("{\"artists\":{\"total\":1,\"cursors\":{\"after\":\"\"},\"items\":[{\"id\":\"a1\"}]}}"),
                                     20U, &artists, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(!artists.info.has_next);
    spotify_artist_page_free(&artists);
    CHECK(spotify_parse_artists_json(LIT("{\"artists\":{\"items\":[{\"id\":\"a1\"}]}}"), 20U, &artists, err, sizeof(err)) ==
          SPOTIFY_OK);
    CHECK(!artists.info.has_next && artists.info.total == 1U);
    spotify_artist_page_free(&artists);
    CHECK(spotify_parse_artists_json(LIT("{\"artists\":{\"cursors\":{\"after\":null},\"items\":[]}}"), 20U, &artists, err,
                                     sizeof(err)) == SPOTIFY_OK);
    CHECK(artists.items == NULL && artists.info.count == 0U);
    spotify_artist_page_free(&artists);

    /* A cursor that is not an artist id is refused: it would end up in the next request URL. */
    CHECK(spotify_parse_artists_json(LIT("{\"artists\":{\"cursors\":{\"after\":\"x/../y\"},\"items\":[{\"id\":\"a1\"}]}}"),
                                     20U, &artists, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(artists.items == NULL);
    /* The followed-artists payload is nested under "artists"; a flat one is not accepted. */
    CHECK(spotify_parse_artists_json(LIT("{\"items\":[{\"id\":\"a1\"}],\"total\":1}"), 20U, &artists, err, sizeof(err)) ==
          SPOTIFY_ERR_PROTOCOL);

    /* Shows: `publisher` is gone since February 2026 and nothing depends on it. */
    CHECK(spotify_parse_shows_json(LIT("{\"limit\":20,\"offset\":0,\"total\":1,\"next\":null,\"items\":[{\"added_at\":\"x\","
                                        "\"show\":{\"id\":\"38bS44xjbVVZ3No3ByF1dJ\","
                                        "\"uri\":\"spotify:show:38bS44xjbVVZ3No3ByF1dJ\",\"name\":\"Low Level FM\","
                                        "\"description\":\"Deep dives into C,\\u001b[2J kernels.\",\"total_episodes\":42}},"
                                        "{\"show\":null}]}"),
                                   0U, 20U, &shows, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(shows.items != NULL && shows.info.count == 1U && shows.info.fetched == 2U && !shows.info.has_next);
    if (shows.items != NULL && shows.info.count == 1U) {
        CHECK_STR(shows.items[0].name, "Low Level FM");
        CHECK_STR(shows.items[0].uri, "spotify:show:38bS44xjbVVZ3No3ByF1dJ");
        CHECK(shows.items[0].total_episodes == 42U);
        CHECK_STR(shows.items[0].description, "Deep dives into C,?[2J kernels.");
    }
    spotify_show_page_free(&shows);

    /* A long description is truncated, never overflowed. */
    {
        char document[1024];
        char text[600];

        memset(text, 'd', sizeof(text) - 1U);
        text[sizeof(text) - 1U] = '\0';
        (void)snprintf(document, sizeof(document),
                       "{\"total\":1,\"items\":[{\"show\":{\"id\":\"s1\",\"name\":\"n\",\"description\":\"%s\"}}]}", text);
        CHECK(spotify_parse_shows_json(document, strlen(document), 0U, 20U, &shows, err, sizeof(err)) == SPOTIFY_OK);
        CHECK(shows.items != NULL && strlen(shows.items[0].description) == SPOTIFY_SUBTITLE_CAP - 1U);
        spotify_show_page_free(&shows);
    }
}

static void test_spotify_parse_tracks_items_episodes(void)
{
    spotify_track_page_t tracks;
    spotify_playlist_item_page_t entries;
    spotify_episode_page_t episodes;
    spotify_show_page_t shows;
    spotify_playlist_page_t playlists;
    spotify_artist_page_t artists;
    char err[SPOTIFY_ERR_CAP];
    static const char playlist_items[] =
        "{\"limit\":20,\"offset\":0,\"total\":6,\"next\":null,\"items\":["
        "{\"added_at\":\"a\",\"is_local\":false,\"item\":{\"type\":\"track\",\"id\":\"" SAMPLE_TRACK_ID "\","
        "\"uri\":\"spotify:track:" SAMPLE_TRACK_ID "\",\"name\":\"Never Gonna Give You Up\",\"duration_ms\":213573,"
        "\"explicit\":false,\"artists\":[{\"id\":\"0gxyHStUsqpMadRV0Di1Qt\",\"name\":\"Rick Astley\"}]}},"
        "{\"added_at\":\"b\",\"is_local\":false,\"item\":null},"
        "{\"added_at\":\"c\",\"is_local\":false,\"item\":{\"type\":\"episode\",\"id\":\"512ojhOuo1ktJprKbVcKyQ\","
        "\"uri\":\"spotify:episode:512ojhOuo1ktJprKbVcKyQ\",\"name\":\"Systems Programming in C11\","
        "\"duration_ms\":2745000,\"show\":{\"id\":\"38bS44xjbVVZ3No3ByF1dJ\",\"name\":\"Low Level FM\"}}},"
        "null,"
        "{\"is_local\":true,\"item\":{\"type\":\"track\",\"uri\":\"spotify:local:a:b:My+Song:200\",\"name\":\"My Song\","
        "\"duration_ms\":200000,\"artists\":[{\"name\":\"Me\"}]}},"
        "{\"track\":{\"type\":\"track\",\"id\":\"7ouMYWpwJ422jRcDASZB7P\",\"name\":\"Old schema\"}}"
        "]}";

    /* The 2026 playlist-items contract: items[].item, null skipped, track and episode mixed. */
    CHECK(spotify_parse_playlist_items_json(playlist_items, strlen(playlist_items), 0U, 20U, &entries, err,
                                            sizeof(err)) == SPOTIFY_OK);
    CHECK(entries.items != NULL && entries.info.count == 4U && entries.info.fetched == 6U);
    CHECK(!entries.info.has_next);  /* offset + fetched == total */
    if (entries.items != NULL && entries.info.count == 4U) {
        CHECK_STR(entries.items[0].item_type, "track");
        CHECK_STR(entries.items[0].uri, "spotify:track:" SAMPLE_TRACK_ID);
        CHECK_STR(entries.items[0].name, "Never Gonna Give You Up");
        CHECK_STR(entries.items[0].subtitle, "Rick Astley");
        CHECK(entries.items[0].duration_ms == 213573U && !entries.items[0].is_local);
        CHECK_STR(entries.items[1].item_type, "episode");
        CHECK_STR(entries.items[1].uri, "spotify:episode:512ojhOuo1ktJprKbVcKyQ");
        CHECK_STR(entries.items[1].subtitle, "Low Level FM");
        CHECK(entries.items[1].duration_ms == 2745000U);
        /* A local file has no Spotify URI: listed, but never offered for playback. */
        CHECK(entries.items[2].is_local && entries.items[2].uri[0] == '\0' && entries.items[2].id[0] == '\0');
        CHECK_STR(entries.items[2].name, "My Song");
        CHECK_STR(entries.items[2].subtitle, "Me");
        /* "track" is only a fallback for a pre-2026 mock when "item" is absent. */
        CHECK_STR(entries.items[3].uri, "spotify:track:7ouMYWpwJ422jRcDASZB7P");
    }
    spotify_playlist_item_page_free(&entries);

    /* "item" wins over "track" when both are present. */
    CHECK(spotify_parse_playlist_items_json(LIT("{\"total\":1,\"items\":[{\"item\":{\"type\":\"track\",\"id\":\"new1\",\"name\":\"N\"},"
                                                  "\"track\":{\"type\":\"track\",\"id\":\"old1\",\"name\":\"O\"}}]}"),
                                             0U, 20U, &entries, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(entries.items != NULL && strcmp(entries.items[0].id, "new1") == 0);
    spotify_playlist_item_page_free(&entries);

    /* An unknown content type with a playable URI is kept as "unknown"; one without is dropped. */
    CHECK(spotify_parse_playlist_items_json(LIT("{\"total\":3,\"items\":["
                                                  "{\"item\":{\"type\":\"chapter\",\"uri\":\"spotify:track:" SAMPLE_TRACK_ID "\","
                                                  "\"name\":\"Odd\"}},"
                                                  "{\"item\":{\"type\":\"chapter\",\"uri\":\"spotify:chapter:zzz\",\"name\":\"Odd2\"}},"
                                                  "{\"item\":{\"name\":\"no type no uri\"}}]}"),
                                             0U, 20U, &entries, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(entries.info.count == 1U && entries.items != NULL);
    CHECK(entries.items != NULL && strcmp(entries.items[0].item_type, "unknown") == 0);
    CHECK(entries.items != NULL && strcmp(entries.items[0].id, SAMPLE_TRACK_ID) == 0);
    spotify_playlist_item_page_free(&entries);

    /* The fallback keeps any playable URI, radio ones included; the id is always the last segment. */
    CHECK(spotify_parse_playlist_items_json(LIT("{\"total\":1,\"items\":[{\"item\":{\"type\":\"chapter\","
                                                  "\"uri\":\"spotify:station:artist:" SAMPLE_TRACK_ID "\",\"name\":\"Radio\"}}]}"),
                                             0U, 20U, &entries, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(entries.info.count == 1U && entries.items != NULL);
    CHECK(entries.items != NULL && strcmp(entries.items[0].id, SAMPLE_TRACK_ID) == 0);
    CHECK(entries.items != NULL && strcmp(entries.items[0].uri, "spotify:station:artist:" SAMPLE_TRACK_ID) == 0);
    spotify_playlist_item_page_free(&entries);

    /* Items with a bad id are dropped, not fatal. */
    CHECK(spotify_parse_playlist_items_json(LIT("{\"total\":2,\"items\":[{\"item\":{\"type\":\"track\",\"id\":\"../x\",\"name\":\"bad\"}},"
                                                  "{\"item\":{\"type\":\"episode\",\"uri\":\"spotify:track:" SAMPLE_TRACK_ID "\"}}]}"),
                                             0U, 20U, &entries, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(entries.info.count == 0U && entries.info.fetched == 2U && entries.items != NULL);
    spotify_playlist_item_page_free(&entries);

    /* Album tracks. */
    CHECK(spotify_parse_album_tracks_json(LIT("{\"total\":13,\"offset\":0,\"next\":\"https://x\",\"items\":["
                                                "{\"id\":\"0dEIca2nhcxDUV8C5QkPYb\",\"uri\":\"spotify:track:0dEIca2nhcxDUV8C5QkPYb\","
                                                "\"name\":\"Give Life Back to Music\",\"duration_ms\":275000,\"track_number\":1,"
                                                "\"disc_number\":1,\"explicit\":true,\"artists\":[{\"name\":\"Daft Punk\"}]},"
                                                "{\"id\":\"3ctALmweZBapfBdFiIVpji\",\"name\":\"The Game of Love\"}]}"),
                                           0U, 3U, &tracks, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(tracks.items != NULL && tracks.info.count == 2U && tracks.info.has_next && tracks.info.next_offset == 2U);
    if (tracks.items != NULL && tracks.info.count == 2U) {
        CHECK(tracks.items[0].duration_ms == 275000U && tracks.items[0].track_number == 1U);
        CHECK(tracks.items[0].disc_number == 1U && tracks.items[0].is_explicit);
        CHECK_STR(tracks.items[0].artists, "Daft Punk");
        CHECK(!tracks.items[1].is_explicit && tracks.items[1].duration_ms == 0U);
    }
    spotify_track_page_free(&tracks);

    /* Show episodes, with and without the optional resume point. */
    CHECK(spotify_parse_show_episodes_json(LIT("{\"total\":2,\"items\":[{\"id\":\"512ojhOuo1ktJprKbVcKyQ\","
                                                 "\"name\":\"Ep 1\",\"release_date\":\"2026-04-12\",\"duration_ms\":2745000,"
                                                 "\"resume_point\":{\"fully_played\":true,\"resume_position_ms\":1234}},"
                                                 "{\"id\":\"6ouMYWpwJ422jRcDASZB7P\",\"name\":\"Ep 2\",\"release_date\":\"2026-04-13\"}]}"),
                                            0U, 20U, &episodes, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(episodes.items != NULL && episodes.info.count == 2U && !episodes.info.has_next);
    if (episodes.items != NULL && episodes.info.count == 2U) {
        CHECK_STR(episodes.items[0].uri, "spotify:episode:512ojhOuo1ktJprKbVcKyQ");
        CHECK(episodes.items[0].fully_played && episodes.items[0].resume_position_ms == 1234U);
        CHECK_STR(episodes.items[0].release_date, "2026-04-12");
        CHECK(!episodes.items[1].fully_played && episodes.items[1].resume_position_ms == 0U);
    }
    spotify_episode_page_free(&episodes);
    CHECK(spotify_parse_show_episodes_json(LIT("nope"), 0U, 20U, &episodes, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_playlist_items_json(LIT("{\"items\":\"x\"}"), 0U, 20U, &entries, err, sizeof(err)) ==
          SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_album_tracks_json(LIT("{}"), 0U, 20U, &tracks, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_shows_json(LIT("{}"), 0U, 20U, &shows, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_playlists_json(LIT("{}"), 0U, 20U, &playlists, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_artists_json(LIT("{}"), 20U, &artists, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
}

static void test_spotify_api_error_and_arguments(void)
{
    char message[SPOTIFY_ERR_CAP];
    char err[SPOTIFY_ERR_CAP];
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_album_page_t albums;
    spotify_playlist_page_t playlists;
    spotify_artist_page_t artists;
    spotify_show_page_t shows;
    spotify_track_page_t tracks;
    spotify_playlist_item_page_t entries;
    spotify_episode_page_t episodes;

    /* Error bodies of the Web API and of the accounts service. */
    CHECK(spotify_parse_api_error(LIT("{\"error\":{\"status\":403,\"message\":\"Forbidden \\u001b[0m\"}}"), message,
                                  sizeof(message)));
    CHECK_STR(message, "Forbidden ?[0m");
    CHECK(spotify_parse_api_error(LIT("{\"error\":\"invalid_grant\",\"error_description\":\"Refresh token revoked\"}"), message,
                                  sizeof(message)));
    CHECK_STR(message, "invalid_grant: Refresh token revoked");
    CHECK(spotify_parse_api_error(LIT("{\"error\":\"invalid_client\"}"), message, sizeof(message)));
    CHECK_STR(message, "invalid_client");
    CHECK(!spotify_parse_api_error(LIT("{\"error\":{\"status\":500}}"), message, sizeof(message)) && message[0] == '\0');
    CHECK(!spotify_parse_api_error(LIT("<html>Bad gateway</html>"), message, sizeof(message)));
    CHECK(!spotify_parse_api_error(NULL, 0U, message, sizeof(message)));
    CHECK(!spotify_parse_api_error(LIT("{}"), NULL, 0U));

    /* Invalid arguments are rejected before any network activity: HTTP is not even initialized here,
     * so a request that was attempted would fail with a NETWORK status instead. */
    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    set_env_var("SPOTIC_WEB_API_URL", NULL);
    CHECK(spotify_config_init(&cfg, "tmp/unit-fs/api-args", 1000U, err, sizeof(err)) == SPOTIFY_OK);
    fill_credentials(&creds);

    CHECK(spotify_api_get_albums(&cfg, &creds, 0U, 0U, &albums, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(strstr(err, "1 and 50") != NULL);
    CHECK(spotify_api_get_albums(&cfg, &creds, 51U, 0U, &albums, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_albums(&cfg, &creds, 20U, SPOTIFY_MAX_OFFSET + 1U, &albums, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(strstr(err, "--offset") != NULL);
    CHECK(spotify_api_get_playlists(&cfg, &creds, 0U, 0U, &playlists, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_shows(&cfg, &creds, 51U, 0U, &shows, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_artists(&cfg, &creds, 0U, NULL, &artists, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_artists(&cfg, &creds, 20U, "not/an/id", &artists, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_artists(&cfg, &creds, 20U, "spotify:artist:0OdUWJ0sBjDrqHygGUXeCF", &artists, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);  /* the cursor is an id, not a URI */
    CHECK(spotify_api_get_artists(&cfg, &creds, 20U, "", &artists, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_album_tracks(&cfg, &creds, "../me/player", 20U, 0U, &tracks, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(strstr(err, "album") != NULL);
    CHECK(spotify_api_get_album_tracks(&cfg, &creds, "spotify:track:" SAMPLE_TRACK_ID, 20U, 0U, &tracks, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_album_tracks(&cfg, &creds, NULL, 20U, 0U, &tracks, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_playlist_items(&cfg, &creds, "id?foo=1", 20U, 0U, &entries, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_playlist_items(&cfg, &creds, "spotify:album:4aawyAB9vmqN3uQ7FjRGTy", 20U, 0U, &entries, err,
                                         sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_playlist_items(&cfg, &creds, "37i9dQZF1DXcBWIGoYBM5M", 0U, 0U, &entries, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_artist_albums(&cfg, &creds, "0OdUWJ0sBjDrqHygGUXeCF", 11U, 0U, SPOTIFY_ALBUM_GROUPS_ALL, &albums, err,
                                        sizeof(err)) == SPOTIFY_ERR_USAGE);  /* Spotify's 2026 cap for this endpoint */
    CHECK(strstr(err, "1 and 10") != NULL);
    CHECK(spotify_api_get_artist_albums(&cfg, &creds, "spotify:album:4aawyAB9vmqN3uQ7FjRGTy", 10U, 0U,
                                        SPOTIFY_ALBUM_GROUPS_ALL, &albums, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_show_episodes(&cfg, &creds, "spotify:episode:512ojhOuo1ktJprKbVcKyQ", 20U, 0U, &episodes, err,
                                        sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_show_episodes(&cfg, &creds, "a b", 20U, 0U, &episodes, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_albums(NULL, &creds, 20U, 0U, &albums, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_albums(&cfg, NULL, 20U, 0U, &albums, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_get_albums(&cfg, &creds, 20U, 0U, NULL, err, sizeof(err)) == SPOTIFY_ERR_USAGE);

    /* Valid arguments do reach the (uninitialized) HTTP layer, which fails as a network error. */
    CHECK(spotify_api_get_albums(&cfg, &creds, 20U, 0U, &albums, err, sizeof(err)) == SPOTIFY_ERR_NETWORK);
    CHECK(albums.items == NULL);
    CHECK(spotify_api_get_artist_albums(&cfg, &creds, "spotify:artist:0OdUWJ0sBjDrqHygGUXeCF", 10U, 0U,
                                        SPOTIFY_ALBUM_GROUPS_OWN, &albums, err, sizeof(err)) == SPOTIFY_ERR_NETWORK);
    spotify_credentials_wipe(&creds);
}

/* ------------------------------------------- Iteration 3.1: controls and search */

static void test_platform_arg_utf8(int argc, char **argv)
{
    char out[1024];
    char fake_storage[2][8] = {"prog", "abc"};
    char *fake_argv[2] = {fake_storage[0], fake_storage[1]};

    /* The real command line converts to something non-empty (a wide-to-UTF-8 round trip on Windows). */
    CHECK(platform_arg_utf8(argc, argv, 0, out, sizeof(out)) == 0 && out[0] != '\0');
    /* Invalid requests are refused, never guessed. */
    CHECK(platform_arg_utf8(argc, argv, -1, out, sizeof(out)) == -1);
    CHECK(platform_arg_utf8(argc, argv, argc, out, sizeof(out)) == -1);
    CHECK(platform_arg_utf8(argc, NULL, 0, out, sizeof(out)) == -1);
    CHECK(platform_arg_utf8(argc, argv, 0, NULL, sizeof(out)) == -1);
    CHECK(platform_arg_utf8(argc, argv, 0, out, 0U) == -1);
    CHECK(platform_arg_utf8(argc, argv, 0, out, 1U) == -1);  /* does not fit: no truncation */
    /* An argv that does not match the process command line falls back to a bounded copy. */
    CHECK(platform_arg_utf8(2, fake_argv, 1, out, sizeof(out)) == 0 && strcmp(out, "abc") == 0);
    CHECK(platform_arg_utf8(2, fake_argv, 1, out, 3U) == -1);
    CHECK(platform_arg_utf8(2, fake_argv, 1, out, 4U) == 0 && strcmp(out, "abc") == 0);
}

static void test_soloist_control_commands(void)
{
    static const soloist_cmd_type_t toggles[] = {SOLOIST_CMD_SET_SHUFFLE, SOLOIST_CMD_SET_REPEAT_CONTEXT,
                                                 SOLOIST_CMD_SET_REPEAT_TRACK};
    static const char *const toggle_names[] = {"set_shuffle", "set_repeat_context", "set_repeat_track"};
    static const soloist_cmd_type_t plain[] = {SOLOIST_CMD_SKIP_NEXT, SOLOIST_CMD_SKIP_PREV};
    static const char *const plain_names[] = {"skip_next", "skip_prev"};
    size_t i;

    for (i = 0U; i < 2U; ++i) {
        char *json = soloist_build_command_json(plain[i], NULL);
        cJSON *root = parse_command(json);

        CHECK_STR(soloist_command_name(plain[i]), plain_names[i]);
        CHECK(root != NULL);
        if (root != NULL) {
            CHECK(cJSON_GetArraySize(root) == 2);
            CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "type")), "command");
            CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "command")), plain_names[i]);
        }
        cJSON_Delete(root);
        free(json);
    }

    for (i = 0U; i < 3U; ++i) {
        unsigned int flag;

        CHECK_STR(soloist_command_name(toggles[i]), toggle_names[i]);
        /* Without its flag a SET_* command would be rejected by Soloist: the plain builder refuses it. */
        CHECK(soloist_build_command_json(toggles[i], NULL) == NULL);
        CHECK(soloist_build_command_json(toggles[i], "spotify:track:" "4cOdK2wGLETKBW3PvgPWqT") == NULL);
        for (flag = 0U; flag < 2U; ++flag) {
            char *json = soloist_build_toggle_json(toggles[i], flag != 0U);
            cJSON *root = parse_command(json);
            const cJSON *enabled = (root != NULL) ? cJSON_GetObjectItemCaseSensitive(root, "enabled") : NULL;

            CHECK(root != NULL);
            if (root != NULL) {
                CHECK(cJSON_GetArraySize(root) == 3);
                CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "command")), toggle_names[i]);
                CHECK(cJSON_IsBool(enabled));  /* a JSON boolean, never 0/1 or a string */
                CHECK(cJSON_IsTrue(enabled) == (flag != 0U));
            }
            cJSON_Delete(root);
            free(json);
        }
    }
    /* The toggle builder serves only the SET_* commands. */
    CHECK(soloist_build_toggle_json(SOLOIST_CMD_PLAY, true) == NULL);
    CHECK(soloist_build_toggle_json(SOLOIST_CMD_SKIP_NEXT, true) == NULL);
    CHECK(soloist_build_toggle_json(SOLOIST_CMD_GET_STATE, false) == NULL);
    CHECK(soloist_build_toggle_json((soloist_cmd_type_t)99, true) == NULL);
}

static void test_soloist_argument_parsers(void)
{
    static const char *const on_values[] = {"on", "true", "1"};
    static const char *const off_values[] = {"off", "false", "0"};
    static const char *const bad_switch[] = {"", "ON", "On", "yes", "no", " on", "on ", "2", "-1", "tru", "offf"};
    static const char *const bad_repeat[] = {"", "Off", "CONTEXT", "all", "one", "track ", " track", "1", "none"};
    bool flag = false;
    soloist_repeat_t mode = SOLOIST_REPEAT_TRACK;
    size_t i;

    for (i = 0U; i < 3U; ++i) {
        flag = false;
        CHECK(soloist_parse_switch(on_values[i], &flag) && flag);
        flag = true;
        CHECK(soloist_parse_switch(off_values[i], &flag) && !flag);
    }
    flag = true;
    for (i = 0U; i < sizeof(bad_switch) / sizeof(bad_switch[0]); ++i) {
        CHECK(!soloist_parse_switch(bad_switch[i], &flag));
    }
    CHECK(flag);  /* never modified by a rejected value */
    CHECK(!soloist_parse_switch(NULL, &flag));
    CHECK(!soloist_parse_switch("on", NULL));

    CHECK(soloist_parse_repeat("off", &mode) && mode == SOLOIST_REPEAT_OFF);
    CHECK(soloist_parse_repeat("context", &mode) && mode == SOLOIST_REPEAT_CONTEXT);
    CHECK(soloist_parse_repeat("track", &mode) && mode == SOLOIST_REPEAT_TRACK);
    mode = SOLOIST_REPEAT_CONTEXT;
    for (i = 0U; i < sizeof(bad_repeat) / sizeof(bad_repeat[0]); ++i) {
        CHECK(!soloist_parse_repeat(bad_repeat[i], &mode));
    }
    CHECK(mode == SOLOIST_REPEAT_CONTEXT);
    CHECK(!soloist_parse_repeat(NULL, &mode));
    CHECK(!soloist_parse_repeat("off", NULL));

    CHECK_STR(soloist_repeat_name(SOLOIST_REPEAT_OFF), "off");
    CHECK_STR(soloist_repeat_name(SOLOIST_REPEAT_CONTEXT), "context");
    CHECK_STR(soloist_repeat_name(SOLOIST_REPEAT_TRACK), "track");
    CHECK(soloist_repeat_name((soloist_repeat_t)7) == NULL);
}

static void test_spotify_search_helpers(void)
{
    uint32_t mask = 0x77U;
    char query[SPOTIFY_SEARCH_QUERY_MAX + 8U];
    static const char *const bad_types[] = {"",       ",",         "track,",      ",track",  "track,,album",
                                            "Track",  "tracks",    "track, album", " track", "audiobook",
                                            "track;album", "all",  "track\n"};
    size_t i;

    CHECK(spotify_parse_search_types("track", &mask) && mask == SPOTIFY_SEARCH_TRACK);
    CHECK(spotify_parse_search_types("album,track", &mask) && mask == (SPOTIFY_SEARCH_TRACK | SPOTIFY_SEARCH_ALBUM));
    CHECK(spotify_parse_search_types("track,track", &mask) && mask == SPOTIFY_SEARCH_TRACK);
    CHECK(spotify_parse_search_types("episode,show,playlist,artist,album,track", &mask) &&
          mask == SPOTIFY_SEARCH_ALL_TYPES);
    CHECK(spotify_parse_search_types("show", &mask) && mask == SPOTIFY_SEARCH_SHOW);
    CHECK(spotify_parse_search_types("episode", &mask) && mask == SPOTIFY_SEARCH_EPISODE);
    CHECK(spotify_parse_search_types("playlist,artist", &mask) &&
          mask == (SPOTIFY_SEARCH_PLAYLIST | SPOTIFY_SEARCH_ARTIST));
    mask = 0x77U;
    for (i = 0U; i < sizeof(bad_types) / sizeof(bad_types[0]); ++i) {
        CHECK(!spotify_parse_search_types(bad_types[i], &mask));
    }
    CHECK(mask == 0x77U);  /* untouched by a rejected list */
    CHECK(!spotify_parse_search_types(NULL, &mask));
    CHECK(!spotify_parse_search_types("track", NULL));
    CHECK_STR(spotify_search_type_name(SPOTIFY_SEARCH_TRACK), "track");
    CHECK_STR(spotify_search_type_name(SPOTIFY_SEARCH_PLAYLIST), "playlist");
    CHECK_STR(spotify_search_type_name(SPOTIFY_SEARCH_EPISODE), "episode");
    CHECK(spotify_search_type_name(0U) == NULL);
    CHECK(spotify_search_type_name(SPOTIFY_SEARCH_TRACK | SPOTIFY_SEARCH_ALBUM) == NULL);  /* one bit only */
    CHECK(spotify_search_type_name(0x40U) == NULL);

    CHECK(spotify_search_query_valid("daft punk"));
    CHECK(spotify_search_query_valid("a"));
    CHECK(spotify_search_query_valid("  x "));
    CHECK(spotify_search_query_valid("artist:Miles track:\"So What\" year:1959-1960"));
    CHECK(spotify_search_query_valid("caf\xC3\xA9 \xE2\x80\x94 \xE6\x97\xA5\xE6\x9C\xAC"));
    CHECK(!spotify_search_query_valid(NULL));
    CHECK(!spotify_search_query_valid(""));
    CHECK(!spotify_search_query_valid("   "));
    CHECK(!spotify_search_query_valid("tab\there"));
    CHECK(!spotify_search_query_valid("new\nline"));
    CHECK(!spotify_search_query_valid("esc\x1b[31m"));
    CHECK(!spotify_search_query_valid("del\x7f"));
    memset(query, 'a', sizeof(query));
    query[SPOTIFY_SEARCH_QUERY_MAX] = '\0';
    CHECK(spotify_search_query_valid(query));  /* exactly the maximum */
    query[SPOTIFY_SEARCH_QUERY_MAX] = 'a';
    query[SPOTIFY_SEARCH_QUERY_MAX + 1U] = '\0';
    CHECK(!spotify_search_query_valid(query));  /* one byte too many */
}

#define SEARCH_ARTIST_ID "0gxyHStUsqpMadRV0Di1Qt"
#define SEARCH_PLAYLIST_ID "37i9dQZF1DXcBWIGoYBM5M"
#define SEARCH_SHOW_ID "38bS44xjbVVZ3No3ByF1dJ"
#define SEARCH_EPISODE_ID "512ojhOuo1ktJprKbVcKyQ"

static void test_spotify_parse_search(void)
{
    static const char full[] =
        "{\"tracks\":{\"limit\":2,\"offset\":0,\"total\":50,\"next\":\"https://api.spotify.com/v1/search?offset=2\","
        "\"items\":[{\"id\":\"" SAMPLE_TRACK_ID "\",\"uri\":\"spotify:track:" SAMPLE_TRACK_ID "\","
        "\"name\":\"\\u001b[31mOne More Time\",\"duration_ms\":320357,\"explicit\":true,"
        "\"artists\":[{\"name\":\"Daft Punk\"}],\"album\":{\"id\":\"" SAMPLE_ALBUM_ID "\",\"name\":\"Discovery\"}},"
        "null]},"
        "\"albums\":{\"limit\":2,\"offset\":0,\"total\":2,\"next\":null,\"items\":["
        "{\"id\":\"" SAMPLE_ALBUM_ID "\",\"uri\":\"spotify:album:" SAMPLE_ALBUM_ID "\",\"name\":\"Discovery\","
        "\"album_type\":\"album\",\"release_date\":\"2001-03-07\",\"total_tracks\":14,"
        "\"artists\":[{\"name\":\"Daft Punk\"}]},null]},"
        "\"artists\":{\"limit\":2,\"offset\":0,\"total\":1,\"next\":null,\"items\":["
        "{\"id\":\"" SEARCH_ARTIST_ID "\",\"uri\":\"spotify:artist:" SEARCH_ARTIST_ID "\",\"name\":\"Daft Punk\"}]},"
        "\"playlists\":{\"limit\":2,\"offset\":0,\"total\":2,\"next\":null,\"items\":["
        "null,{\"id\":\"" SEARCH_PLAYLIST_ID "\",\"name\":\"Daft Punk Essentials\",\"owner\":{\"display_name\":\"Me\"}}]},"
        "\"shows\":{\"limit\":2,\"offset\":0,\"total\":1,\"next\":null,\"items\":["
        "{\"id\":\"" SEARCH_SHOW_ID "\",\"uri\":\"spotify:show:" SEARCH_SHOW_ID "\",\"name\":\"Low Level FM\","
        "\"total_episodes\":42,\"description\":\"d\"}]},"
        "\"episodes\":{\"limit\":2,\"offset\":0,\"total\":1,\"next\":null,\"items\":["
        "{\"id\":\"" SEARCH_EPISODE_ID "\",\"name\":\"Systems\",\"duration_ms\":1000,\"release_date\":\"2026-01-02\"}]}}";
    spotify_search_result_t result;
    char err[SPOTIFY_ERR_CAP];

    CHECK(spotify_parse_search_json(full, strlen(full), SPOTIFY_SEARCH_ALL_TYPES, 0U, 2U, &result, err, sizeof(err)) ==
          SPOTIFY_OK);
    CHECK(result.types == SPOTIFY_SEARCH_ALL_TYPES && result.limit == 2U && result.offset == 0U);
    CHECK(result.tracks.items != NULL && result.tracks.info.count == 1U && result.tracks.info.fetched == 2U);
    CHECK(result.tracks.info.total == 50U && result.tracks.info.has_next && result.tracks.info.next_offset == 2U);
    if (result.tracks.items != NULL && result.tracks.info.count == 1U) {
        CHECK_STR(result.tracks.items[0].uri, "spotify:track:" SAMPLE_TRACK_ID);
        CHECK_STR(result.tracks.items[0].name, "?[31mOne More Time");  /* escape sequence neutralized */
        CHECK_STR(result.tracks.items[0].artists, "Daft Punk");
        CHECK_STR(result.tracks.items[0].album, "Discovery");
        CHECK(result.tracks.items[0].is_explicit && result.tracks.items[0].duration_ms == 320357U);
    }
    CHECK(result.albums.items != NULL && result.albums.info.count == 1U && result.albums.info.fetched == 2U);
    CHECK(!result.albums.info.has_next);  /* offset 0 + 2 fetched == total 2 */
    CHECK(result.artists.items != NULL && result.artists.info.count == 1U && !result.artists.info.is_cursor);
    if (result.artists.items != NULL && result.artists.info.count == 1U) {
        CHECK_STR(result.artists.items[0].uri, "spotify:artist:" SEARCH_ARTIST_ID);
    }
    CHECK(result.playlists.items != NULL && result.playlists.info.count == 1U && result.playlists.info.fetched == 2U);
    if (result.playlists.items != NULL && result.playlists.info.count == 1U) {
        /* The id alone is enough: the canonical URI is derived from it. */
        CHECK_STR(result.playlists.items[0].uri, "spotify:playlist:" SEARCH_PLAYLIST_ID);
        CHECK_STR(result.playlists.items[0].owner, "Me");
    }
    CHECK(result.shows.items != NULL && result.shows.info.count == 1U);
    if (result.shows.items != NULL && result.shows.info.count == 1U) {
        CHECK_STR(result.shows.items[0].uri, "spotify:show:" SEARCH_SHOW_ID);  /* plain objects, not wrapped in "show" */
        CHECK(result.shows.items[0].total_episodes == 42U);
    }
    CHECK(result.episodes.items != NULL && result.episodes.info.count == 1U);
    if (result.episodes.items != NULL && result.episodes.info.count == 1U) {
        CHECK_STR(result.episodes.items[0].uri, "spotify:episode:" SEARCH_EPISODE_ID);
    }
    spotify_search_result_free(&result);
    CHECK(result.tracks.items == NULL && result.types == 0U);
    spotify_search_result_free(&result);  /* idempotent */
    spotify_search_result_free(NULL);

    /* Only the requested types are parsed, even when the answer holds more. */
    CHECK(spotify_parse_search_json(full, strlen(full), SPOTIFY_SEARCH_ALBUM, 0U, 2U, &result, err, sizeof(err)) ==
          SPOTIFY_OK);
    CHECK(result.albums.info.count == 1U && result.tracks.items == NULL && result.tracks.info.count == 0U);
    CHECK(result.artists.items == NULL && result.shows.items == NULL && result.episodes.items == NULL);
    spotify_search_result_free(&result);

    /* A requested type that Spotify left out is an empty page, not an error. */
    {
        static const char only_tracks[] = "{\"tracks\":{\"limit\":5,\"offset\":0,\"total\":0,\"items\":[]}}";

        CHECK(spotify_parse_search_json(only_tracks, sizeof(only_tracks) - 1U, SPOTIFY_SEARCH_TRACK | SPOTIFY_SEARCH_ALBUM,
                                        0U, 5U, &result, err, sizeof(err)) == SPOTIFY_OK);
        CHECK(result.tracks.info.count == 0U && result.tracks.items == NULL && result.albums.items == NULL);
        CHECK(result.albums.info.limit == 5U && result.albums.info.offset == 0U && result.albums.info.total == 0U);
        spotify_search_result_free(&result);
    }

    /* Nothing usable at all: malformed, wrong shape, or none of the requested sections. */
    CHECK(spotify_parse_search_json(LIT("{broken"), SPOTIFY_SEARCH_TRACK, 0U, 5U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_PROTOCOL);
    CHECK(result.tracks.items == NULL);
    CHECK(spotify_parse_search_json(LIT("[]"), SPOTIFY_SEARCH_TRACK, 0U, 5U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_search_json(LIT("{}"), SPOTIFY_SEARCH_TRACK, 0U, 5U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "no search results") != NULL);
    CHECK(spotify_parse_search_json(LIT("{\"albums\":{\"items\":[]}}"), SPOTIFY_SEARCH_TRACK, 0U, 5U, &result, err,
                                    sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_search_json(LIT("{\"tracks\":{\"items\":\"x\"}}"), SPOTIFY_SEARCH_TRACK, 0U, 5U, &result, err,
                                    sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(result.tracks.items == NULL);
    CHECK(spotify_parse_search_json(LIT("{}"), SPOTIFY_SEARCH_TRACK, 0U, 5U, NULL, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    /* A failure in a later section releases what the earlier ones allocated. */
    CHECK(spotify_parse_search_json(LIT("{\"tracks\":{\"total\":1,\"items\":[{\"id\":\"" SAMPLE_TRACK_ID "\"}]},"
                                        "\"albums\":{\"items\":{}}}"),
                                    SPOTIFY_SEARCH_TRACK | SPOTIFY_SEARCH_ALBUM, 0U, 5U, &result, err,
                                    sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(result.tracks.items == NULL && result.albums.items == NULL);

    /* Spotify never serves a search past offset 1000: a "next" hint beyond it is dropped. */
    {
        static const char at_edge[] = "{\"tracks\":{\"total\":5000,\"next\":\"x\",\"items\":[{\"id\":\"" SAMPLE_TRACK_ID "\"}]}}";

        CHECK(spotify_parse_search_json(at_edge, sizeof(at_edge) - 1U, SPOTIFY_SEARCH_TRACK, 999U, 1U, &result, err,
                                        sizeof(err)) == SPOTIFY_OK);
        CHECK(result.tracks.info.has_next && result.tracks.info.next_offset == 1000U);  /* offset 1000 is still valid */
        spotify_search_result_free(&result);
        CHECK(spotify_parse_search_json(at_edge, sizeof(at_edge) - 1U, SPOTIFY_SEARCH_TRACK, 1000U, 1U, &result, err,
                                        sizeof(err)) == SPOTIFY_OK);
        CHECK(!result.tracks.info.has_next && result.tracks.info.next_offset == 1001U);
        spotify_search_result_free(&result);
    }

    /* The shared next page is offset + limit, offered only while it is a valid --offset (<= 1000). */
    {
        static const char short_page[] = "{\"tracks\":{\"total\":5000,\"next\":\"x\",\"items\":[{\"id\":\"" SAMPLE_TRACK_ID
                                         "\"},null]},\"albums\":{\"total\":0,\"items\":[]}}";

        CHECK(spotify_parse_search_json(short_page, sizeof(short_page) - 1U, SPOTIFY_SEARCH_TRACK | SPOTIFY_SEARCH_ALBUM,
                                        0U, 5U, &result, err, sizeof(err)) == SPOTIFY_OK);
        CHECK(result.fetched == 2U && result.has_next && result.next_offset == 5U);  /* limit, not the 2 fetched */
        spotify_search_result_free(&result);
        CHECK(result.fetched == 0U && !result.has_next && result.next_offset == 0U);
        /* 995 + 2 fetched would still be a valid section offset, but 995 + 5 is the one the CLI prints. */
        CHECK(spotify_parse_search_json(short_page, sizeof(short_page) - 1U, SPOTIFY_SEARCH_TRACK, 995U, 5U, &result, err,
                                        sizeof(err)) == SPOTIFY_OK);
        CHECK(result.has_next && result.next_offset == 1000U);
        spotify_search_result_free(&result);
        CHECK(spotify_parse_search_json(short_page, sizeof(short_page) - 1U, SPOTIFY_SEARCH_TRACK, 996U, 5U, &result, err,
                                        sizeof(err)) == SPOTIFY_OK);
        CHECK(result.tracks.info.has_next);  /* the section itself could go on (996 + 2 fetched) ... */
        CHECK(!result.has_next && result.next_offset == 0U);  /* ... but --offset 1001 would be rejected */
        spotify_search_result_free(&result);
        /* Nothing fetched anywhere: no next page, fetched stays 0 (the "No results" case). */
        CHECK(spotify_parse_search_json(LIT("{\"albums\":{\"total\":0,\"items\":[]}}"), SPOTIFY_SEARCH_ALBUM, 0U, 5U,
                                        &result, err, sizeof(err)) == SPOTIFY_OK);
        CHECK(result.fetched == 0U && !result.has_next);
        spotify_search_result_free(&result);
    }
}

static void test_spotify_search_arguments(void)
{
    char err[SPOTIFY_ERR_CAP];
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_search_result_t result;

    /* As in the other argument tests: HTTP is not initialized, so only a request that passed validation
     * can fail with a NETWORK status. */
    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    set_env_var("SPOTIC_WEB_API_URL", NULL);
    CHECK(spotify_config_init(&cfg, "tmp/unit-fs/api-args", 1000U, err, sizeof(err)) == SPOTIFY_OK);
    fill_credentials(&creds);

    CHECK(spotify_api_search(&cfg, &creds, "", SPOTIFY_SEARCH_ALL_TYPES, 5U, 0U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    CHECK(strstr(err, "query") != NULL);
    CHECK(spotify_api_search(&cfg, &creds, "  ", SPOTIFY_SEARCH_ALL_TYPES, 5U, 0U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_search(&cfg, &creds, "a\nb", SPOTIFY_SEARCH_ALL_TYPES, 5U, 0U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_search(&cfg, &creds, "x", 0U, 5U, 0U, &result, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_search(&cfg, &creds, "x", 0x40U, 5U, 0U, &result, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_search(&cfg, &creds, "x", SPOTIFY_SEARCH_ALL_TYPES | 0x40U, 5U, 0U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_search(&cfg, &creds, "x", SPOTIFY_SEARCH_ALL_TYPES, 0U, 0U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    CHECK(strstr(err, "1 and 10") != NULL);  /* Spotify's 2026 cap: not the 50 of the library views */
    CHECK(spotify_api_search(&cfg, &creds, "x", SPOTIFY_SEARCH_ALL_TYPES, 11U, 0U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_search(&cfg, &creds, "x", SPOTIFY_SEARCH_ALL_TYPES, 5U, SPOTIFY_SEARCH_MAX_OFFSET + 1U, &result,
                            err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(strstr(err, "0 and 1000") != NULL);
    CHECK(spotify_api_search(NULL, &creds, "x", SPOTIFY_SEARCH_ALL_TYPES, 5U, 0U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_search(&cfg, NULL, "x", SPOTIFY_SEARCH_ALL_TYPES, 5U, 0U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);
    CHECK(spotify_api_search(&cfg, &creds, "x", SPOTIFY_SEARCH_ALL_TYPES, 5U, 0U, NULL, err, sizeof(err)) ==
          SPOTIFY_ERR_USAGE);

    /* A valid request does reach the (uninitialized) HTTP layer. */
    CHECK(spotify_api_search(&cfg, &creds, "daft punk", SPOTIFY_SEARCH_ALL_TYPES, 5U, 0U, &result, err, sizeof(err)) ==
          SPOTIFY_ERR_NETWORK);
    CHECK(result.tracks.items == NULL);
    CHECK(spotify_api_search(&cfg, &creds, "x", SPOTIFY_SEARCH_TRACK, SPOTIFY_SEARCH_MAX_LIMIT,
                            SPOTIFY_SEARCH_MAX_OFFSET, &result, err, sizeof(err)) == SPOTIFY_ERR_NETWORK);
    spotify_credentials_wipe(&creds);
}

/* ===================================================================== */
/* Iteration 4.1: Soloist live events, threads, terminal layer, renderer  */
/* ===================================================================== */

#include "platform_thread.h"
#include "platform_tui.h"
#include "tui_modal.h"
#include "tui_app.h"
#include "tui_render.h"
#include "tui_panels.h"
#include "tui_screen.h"
#include "tui_soloist.h"
#include "tui_views.h"
#include "tui_web.h"
#include "web_cache.h"

/** The lifetime of the detail lists (web_cache_ttl_s(), the same for every kind today). */
#define TEST_LIST_TTL_MS ((uint64_t)WEB_CACHE_TTL_S * 1000U)

static bool is_valid_utf8(const char *text)
{
    const uint8_t *p = (const uint8_t *)text;
    size_t left = strlen(text);

    while (left > 0U) {
        uint32_t cp = 0U;
        const int used = platform_utf8_decode(p, left, &cp);

        if (used <= 0) {
            return false;
        }
        p += used;
        left -= (size_t)used;
    }
    return true;
}

/* ------------------------------------------------ platform primitives */

static void test_utf8_codec(void)
{
    static const uint32_t samples[] = {0x24U, 0x7FU, 0x80U, 0xA2U, 0x7FFU, 0x800U, 0x20ACU, 0xFFFFU, 0x10000U, 0x10348U, 0x10FFFFU};
    char enc[4];
    uint32_t cp = 0U;
    size_t i;

    for (i = 0U; i < sizeof(samples) / sizeof(samples[0]); ++i) {
        const size_t n = platform_utf8_encode(samples[i], enc);

        CHECK(n >= 1U && n <= 4U);
        CHECK(platform_utf8_decode((const uint8_t *)enc, n, &cp) == (int)n && cp == samples[i]);
        /* every strict prefix is "incomplete", never an error */
        if (n > 1U) {
            CHECK(platform_utf8_decode((const uint8_t *)enc, n - 1U, &cp) == 0);
        }
    }
    CHECK(platform_utf8_encode(0xD800U, enc) == 0U);
    CHECK(platform_utf8_encode(0xDFFFU, enc) == 0U);
    CHECK(platform_utf8_encode(0x110000U, enc) == 0U);

    /* Strictness: stray continuation, overlong forms, surrogates, beyond U+10FFFF, bad lead bytes. */
    CHECK(platform_utf8_decode((const uint8_t *)"\x80", 1U, &cp) == -1);
    CHECK(platform_utf8_decode((const uint8_t *)"\xC0\x80", 2U, &cp) == -1);
    CHECK(platform_utf8_decode((const uint8_t *)"\xC1\xBF", 2U, &cp) == -1);
    CHECK(platform_utf8_decode((const uint8_t *)"\xE0\x80\x80", 3U, &cp) == -1);
    CHECK(platform_utf8_decode((const uint8_t *)"\xE0\x9F\xBF", 3U, &cp) == -1);
    CHECK(platform_utf8_decode((const uint8_t *)"\xED\xA0\x80", 3U, &cp) == -1);
    CHECK(platform_utf8_decode((const uint8_t *)"\xF0\x8F\xBF\xBF", 4U, &cp) == -1);
    CHECK(platform_utf8_decode((const uint8_t *)"\xF4\x90\x80\x80", 4U, &cp) == -1);
    CHECK(platform_utf8_decode((const uint8_t *)"\xF5\x80\x80\x80", 4U, &cp) == -1);
    CHECK(platform_utf8_decode((const uint8_t *)"\xFF", 1U, &cp) == -1);
    CHECK(platform_utf8_decode((const uint8_t *)"\xE3\x41\x80", 3U, &cp) == -1); /* broken continuation */
    CHECK(platform_utf8_decode((const uint8_t *)"\xE0\x80", 2U, &cp) == -1);     /* invalid already at byte 2 */
    CHECK(platform_utf8_decode(NULL, 1U, &cp) == 0);
    CHECK(platform_utf8_decode((const uint8_t *)"a", 0U, &cp) == 0);
    CHECK(platform_utf8_decode((const uint8_t *)"a", 1U, NULL) == 0);
}

static void test_unix_time_ms(void)
{
    const uint64_t ms = platform_unix_time_ms();
    const int64_t s = platform_unix_time_s();

    CHECK(ms > 1700000000000ULL); /* after Nov 2023 */
    CHECK(s > 0 && (uint64_t)s * 1000U <= ms + 2000U && ms <= (uint64_t)s * 1000U + 3000U);
}

typedef struct {
    platform_mutex_t mutex;
    platform_cond_t cond;
    unsigned counter;
    bool flag;
    bool woken;
    uint64_t woke_at;
} thread_shared_t;

static void thread_count_worker(void *arg)
{
    thread_shared_t *shared = (thread_shared_t *)arg;
    unsigned i;

    for (i = 0U; i < 5000U; ++i) {
        platform_mutex_lock(&shared->mutex);
        ++shared->counter;
        platform_mutex_unlock(&shared->mutex);
    }
}

static void thread_wait_worker(void *arg)
{
    thread_shared_t *shared = (thread_shared_t *)arg;
    const uint64_t deadline = platform_now_ms() + 5000U;

    platform_mutex_lock(&shared->mutex);
    while (!shared->flag && platform_now_ms() < deadline) {
        (void)platform_cond_wait_ms(&shared->cond, &shared->mutex, 100U);
    }
    shared->woken = shared->flag;
    shared->woke_at = platform_now_ms();
    platform_mutex_unlock(&shared->mutex);
}

static void test_platform_thread(void)
{
    thread_shared_t shared;
    platform_thread_t a;
    platform_thread_t b;
    uint64_t started;
    uint64_t signalled;
    int rc = 0;
    int attempt;

    memset(&shared, 0, sizeof(shared));
    CHECK(platform_mutex_init(&shared.mutex) == 0);
    CHECK(platform_cond_init(&shared.cond) == 0);

    /* Two workers, one counter protected by the mutex: no update is lost. */
    CHECK(platform_thread_create(&a, thread_count_worker, &shared) == 0);
    CHECK(platform_thread_create(&b, thread_count_worker, &shared) == 0);
    CHECK(platform_thread_join(&a) == 0);
    CHECK(platform_thread_join(&b) == 0);
    CHECK(shared.counter == 10000U);
    CHECK(platform_thread_join(&a) == -1); /* already joined */

    /* A timed wait nobody signals ends with 1 after about the requested time. */
    started = platform_now_ms();
    platform_mutex_lock(&shared.mutex);
    for (attempt = 0; attempt < 5 && rc == 0; ++attempt) { /* a spurious wake-up returns 0: wait again */
        rc = platform_cond_wait_ms(&shared.cond, &shared.mutex, 120U);
    }
    platform_mutex_unlock(&shared.mutex);
    CHECK(rc == 1);
    CHECK(platform_now_ms() - started >= 100U);

    /* A waiter is woken by the signal long before its own timeout. */
    shared.flag = false;
    shared.woken = false;
    CHECK(platform_thread_create(&a, thread_wait_worker, &shared) == 0);
    platform_sleep_ms(80U);
    signalled = platform_now_ms();
    platform_mutex_lock(&shared.mutex);
    shared.flag = true;
    platform_cond_broadcast(&shared.cond);
    platform_mutex_unlock(&shared.mutex);
    CHECK(platform_thread_join(&a) == 0);
    CHECK(shared.woken);
    CHECK(shared.woke_at >= signalled && shared.woke_at - signalled < 2000U);

    /* Bad arguments. */
    CHECK(platform_thread_create(NULL, thread_count_worker, &shared) == -1);
    CHECK(platform_thread_create(&a, NULL, &shared) == -1);
    CHECK(platform_thread_join(&a) == -1);
    CHECK(platform_thread_join(NULL) == -1);
    CHECK(platform_mutex_init(NULL) == -1);
    CHECK(platform_cond_init(NULL) == -1);
    CHECK(platform_cond_wait_ms(NULL, &shared.mutex, 1U) == -1);
    CHECK(platform_cond_wait_ms(&shared.cond, NULL, 1U) == -1);
    platform_mutex_destroy(NULL);
    platform_cond_destroy(NULL);

    platform_cond_destroy(&shared.cond);
    platform_mutex_destroy(&shared.mutex);
}

/* Two connected loopback sockets (`client` and the accepted `server` side). */
static bool open_loopback_pair(spotic_socket_t *listener, spotic_socket_t *client, spotic_socket_t *server,
                               uint32_t client_timeout_ms, uint16_t *out_port)
{
    uint16_t port = 0U;
    uint16_t candidate;

    *listener = SPOTIC_INVALID_SOCKET;
    *client = SPOTIC_INVALID_SOCKET;
    *server = SPOTIC_INVALID_SOCKET;
    for (candidate = 47300U; candidate < 47360U && port == 0U; ++candidate) {
        if (platform_tcp_listen_loopback(candidate, listener) == 0) {
            port = candidate;
        }
    }
    if (port == 0U) {
        return false;
    }
    if (out_port != NULL) {
        *out_port = port;
    }
    if (platform_tcp_connect("127.0.0.1", port, client_timeout_ms, client) != 0) {
        platform_tcp_close(listener);
        return false;
    }
    if (platform_tcp_accept(*listener, 2000U, 3000U, server) != 0) {
        platform_tcp_close(client);
        platform_tcp_close(listener);
        return false;
    }
    return true;
}

static void test_tcp_wait_readable(void)
{
    spotic_socket_t listener;
    spotic_socket_t client;
    spotic_socket_t server;
    uint8_t buf[8];
    uint64_t started;

    CHECK(platform_net_init() == 0);
    CHECK(platform_tcp_wait_readable(SPOTIC_INVALID_SOCKET, 10U) == -1);
    if (!open_loopback_pair(&listener, &client, &server, 2000U, NULL)) {
        CHECK(false);
        platform_net_cleanup();
        return;
    }

    started = platform_now_ms();
    CHECK(platform_tcp_wait_readable(client, 120U) == 0); /* nothing yet: times out */
    CHECK(platform_now_ms() - started >= 80U);
    CHECK(platform_tcp_wait_readable(client, 0U) == 0);

    CHECK(platform_tcp_send_all(server, (const uint8_t *)"x", 1U) == 0);
    CHECK(platform_tcp_wait_readable(client, 2000U) == 1);
    CHECK(platform_tcp_recv_exact(client, buf, 1U) == 0);
    CHECK(platform_tcp_wait_readable(client, 0U) == 0); /* consumed */

    platform_tcp_close(&server);                          /* EOF counts as readable: recv() reports it */
    CHECK(platform_tcp_wait_readable(client, 2000U) == 1);
    CHECK(platform_tcp_recv_some(client, buf, sizeof(buf)) == 0);

    platform_tcp_close(&client);
    platform_tcp_close(&listener);
    platform_net_cleanup();
}

/* ------------------------------------------- ws_recv_text_timeout / soloist_poll_event */

typedef struct {
    spotic_socket_t listener;
    platform_mutex_t mutex;
    platform_cond_t cond;
    int step;
    char received[2][200];
    int received_count;
} ws_srv_t;

static bool ws_srv_wait(ws_srv_t *s, int step)
{
    const uint64_t deadline = platform_now_ms() + 15000U;
    bool ok;

    platform_mutex_lock(&s->mutex);
    while (s->step < step && platform_now_ms() < deadline) {
        (void)platform_cond_wait_ms(&s->cond, &s->mutex, 50U);
    }
    ok = (s->step >= step);
    platform_mutex_unlock(&s->mutex);
    return ok;
}

static void ws_srv_go(ws_srv_t *s, int step)
{
    platform_mutex_lock(&s->mutex);
    s->step = step;
    platform_cond_broadcast(&s->cond);
    platform_mutex_unlock(&s->mutex);
}

static void ws_srv_send(spotic_socket_t conn, uint8_t opcode, const char *payload)
{
    uint8_t frame[160];
    const size_t len = strlen(payload);

    frame[0] = opcode;
    frame[1] = (uint8_t)len;
    memcpy(frame + 2, payload, len);
    (void)platform_tcp_send_all(conn, frame, len + 2U);
}

/* Reads one client text frame (masked, short), skipping the control frames before it. */
static bool ws_srv_read_text(spotic_socket_t conn, char *out, size_t cap)
{
    int guard;

    for (guard = 0; guard < 8; ++guard) {
        uint8_t head[2];
        uint8_t mask[4];
        uint8_t payload[160];
        size_t len;
        size_t i;

        if (platform_tcp_recv_exact(conn, head, 2U) != 0) {
            return false;
        }
        len = (size_t)(head[1] & 0x7FU);
        if ((head[1] & 0x80U) == 0U || len >= 126U || platform_tcp_recv_exact(conn, mask, 4U) != 0 ||
            (len > 0U && platform_tcp_recv_exact(conn, payload, len) != 0)) {
            return false;
        }
        if ((head[0] & 0x0FU) != 0x1U) {
            continue; /* the Pong that answered our Ping */
        }
        for (i = 0U; i < len && i + 1U < cap; ++i) {
            out[i] = (char)(payload[i] ^ mask[i % 4U]);
        }
        out[(len < cap) ? len : cap - 1U] = '\0';
        return true;
    }
    return false;
}

/* Reads the client's HTTP Upgrade request and answers 101. Returns false (connection unusable) on any problem. */
static bool ws_srv_handshake(spotic_socket_t conn)
{
    char request[2048];
    size_t used = 0U;
    const char *key;
    char key_copy[64];
    char accept[64];
    char response[256];
    size_t key_len;
    int n;

    request[0] = '\0';
    while (used + 1U < sizeof(request)) {
        const int got = platform_tcp_recv_some(conn, (uint8_t *)request + used, sizeof(request) - 1U - used);

        if (got <= 0) {
            break;
        }
        used += (size_t)got;
        request[used] = '\0';
        if (strstr(request, "\r\n\r\n") != NULL) {
            break;
        }
    }
    key = strstr(request, "Sec-WebSocket-Key: ");
    if (used == 0U || key == NULL) {
        return false;
    }
    key += strlen("Sec-WebSocket-Key: ");
    key_len = strcspn(key, "\r\n");
    if (key_len >= sizeof(key_copy)) {
        return false;
    }
    memcpy(key_copy, key, key_len);
    key_copy[key_len] = '\0';
    if (ws_compute_accept_key(key_copy, accept, sizeof(accept)) != 0) {
        return false;
    }
    n = snprintf(response, sizeof(response),
                 "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Accept: %s\r\n\r\n",
                 accept);
    return n > 0 && platform_tcp_send_all(conn, (const uint8_t *)response, (size_t)n) == 0;
}

static void ws_srv_thread(void *arg)
{
    ws_srv_t *s = (ws_srv_t *)arg;
    spotic_socket_t conn = SPOTIC_INVALID_SOCKET;

    if (platform_tcp_accept(s->listener, 5000U, 3000U, &conn) != 0) {
        return;
    }
    if (!ws_srv_handshake(conn)) {
        platform_tcp_close(&conn);
        return;
    }

    if (ws_srv_wait(s, 1)) {
        ws_srv_send(conn, 0x89U, ""); /* Ping */
    }
    if (ws_srv_wait(s, 2)) {
        ws_srv_send(conn, 0x81U, "{\"type\":\"playback_changed\",\"status\":\"paused\"}");
    }
    if (ws_srv_wait(s, 3)) {
        ws_srv_send(conn, 0x81U, "{\"type\":\"volume_changed\",\"volume\":42}");
    }
    if (ws_srv_wait(s, 4)) {
        int i;

        for (i = 0; i < 2; ++i) {
            if (ws_srv_read_text(conn, s->received[i], sizeof(s->received[i]))) {
                platform_mutex_lock(&s->mutex);
                ++s->received_count;
                platform_mutex_unlock(&s->mutex);
            }
        }
    }
    if (ws_srv_wait(s, 5)) {
        ws_srv_send(conn, 0x88U, ""); /* Close */
    }
    (void)ws_srv_wait(s, 6);
    platform_tcp_close(&conn);
}

static void test_ws_recv_timeout_and_poll(void)
{
    ws_srv_t srv;
    platform_thread_t thread;
    spotic_ws_t ws;
    soloist_event_t ev;
    char *text = NULL;
    size_t len = 0U;
    uint16_t port = 0U;
    uint16_t candidate;
    uint64_t started;
    int waited;

    memset(&srv, 0, sizeof(srv));
    srv.listener = SPOTIC_INVALID_SOCKET;
    CHECK(platform_net_init() == 0);
    CHECK(platform_mutex_init(&srv.mutex) == 0 && platform_cond_init(&srv.cond) == 0);
    for (candidate = 47400U; candidate < 47460U && port == 0U; ++candidate) {
        if (platform_tcp_listen_loopback(candidate, &srv.listener) == 0) {
            port = candidate;
        }
    }
    CHECK(port != 0U);
    if (port == 0U) {
        platform_net_cleanup();
        return;
    }
    CHECK(platform_thread_create(&thread, ws_srv_thread, &srv) == 0);
    memset(&ws, 0, sizeof(ws));
    CHECK(ws_connect(&ws, "127.0.0.1", port, 3000U) == 0);

    /* Nothing sent yet: the wait times out (2) and the output is cleared. */
    text = (char *)0x1;
    started = platform_now_ms();
    CHECK(ws_recv_text_timeout(&ws, 120U, &text, &len) == 2);
    CHECK(text == NULL && len == 0U);
    CHECK(platform_now_ms() - started >= 80U);
    CHECK(soloist_poll_event(&ws, 30U, &ev) == SOLOIST_IDLE && ev.kind == SOLOIST_EVENT_INVALID);

    /* A keep-alive Ping is answered and reported as "nothing yet" without a long wait. */
    ws_srv_go(&srv, 1);
    started = platform_now_ms();
    CHECK(ws_recv_text_timeout(&ws, 3000U, &text, &len) == 2);
    CHECK(text == NULL && platform_now_ms() - started < 2500U);

    /* A text message arrives (0). */
    ws_srv_go(&srv, 2);
    CHECK(ws_recv_text_timeout(&ws, 3000U, &text, &len) == 0);
    CHECK(text != NULL && strcmp(text, "{\"type\":\"playback_changed\",\"status\":\"paused\"}") == 0);
    CHECK(len == strlen(text));
    free(text);
    text = NULL;

    /* soloist_poll_event parses it. */
    ws_srv_go(&srv, 3);
    CHECK(soloist_poll_event(&ws, 3000U, &ev) == SOLOIST_OK);
    CHECK(ev.kind == SOLOIST_EVENT_VOLUME_CHANGED && (ev.fields & SOLOIST_FIELD_VOLUME) != 0U);
    CHECK(ev.playback.volume == 42U);
    CHECK(soloist_poll_event(&ws, 30U, &ev) == SOLOIST_IDLE);

    /* Commands go out without waiting for any reply. */
    CHECK(soloist_send_command(&ws, SOLOIST_CMD_SKIP_NEXT, NULL) == SOLOIST_OK);
    CHECK(soloist_send_toggle(&ws, SOLOIST_CMD_SET_SHUFFLE, true) == SOLOIST_OK);
    CHECK(soloist_send_command(&ws, SOLOIST_CMD_SET_SHUFFLE, NULL) == SOLOIST_ERR_PROTOCOL);
    CHECK(soloist_send_toggle(&ws, SOLOIST_CMD_PLAY, true) == SOLOIST_ERR_PROTOCOL);
    CHECK(soloist_send_command(NULL, SOLOIST_CMD_PAUSE, NULL) == SOLOIST_ERR_PROTOCOL);
    ws_srv_go(&srv, 4);
    for (waited = 0; waited < 300; ++waited) {
        int count;

        platform_mutex_lock(&srv.mutex);
        count = srv.received_count;
        platform_mutex_unlock(&srv.mutex);
        if (count >= 2) {
            break;
        }
        platform_sleep_ms(10U);
    }
    platform_mutex_lock(&srv.mutex);
    CHECK(srv.received_count == 2);
    CHECK_STR(srv.received[0], "{\"type\":\"command\",\"command\":\"skip_next\"}");
    CHECK_STR(srv.received[1], "{\"type\":\"command\",\"command\":\"set_shuffle\",\"enabled\":true}");
    platform_mutex_unlock(&srv.mutex);

    /* The server's Close: 1 from the raw call, an I/O error from the protocol layer, then -1. */
    ws_srv_go(&srv, 5);
    CHECK(soloist_poll_event(&ws, 3000U, &ev) == SOLOIST_ERR_IO);
    CHECK(ev.kind == SOLOIST_EVENT_INVALID);
    CHECK(ws_recv_text_timeout(&ws, 10U, &text, &len) == -1 && text == NULL);
    CHECK(!ws.is_open && soloist_send_command(&ws, SOLOIST_CMD_PAUSE, NULL) == SOLOIST_ERR_IO);

    ws_srv_go(&srv, 6);
    ws_close(&ws);
    CHECK(platform_thread_join(&thread) == 0);
    platform_tcp_close(&srv.listener);
    platform_cond_destroy(&srv.cond);
    platform_mutex_destroy(&srv.mutex);

    /* Argument checks. */
    CHECK(ws_recv_text_timeout(NULL, 10U, &text, &len) == -1);
    CHECK(ws_recv_text_timeout(&ws, 10U, NULL, &len) == -1);
    CHECK(soloist_poll_event(NULL, 10U, &ev) == SOLOIST_ERR_PROTOCOL);
    CHECK(soloist_poll_event(&ws, 10U, NULL) == SOLOIST_ERR_PROTOCOL);
    platform_net_cleanup();
}

static void test_ws_recv_timeout_raw_failures(void)
{
    spotic_socket_t listener;
    spotic_socket_t client;
    spotic_socket_t server;
    spotic_ws_t ws;
    char *text = NULL;
    size_t len = 0U;
    uint64_t started;
    static const uint8_t partial[] = {0x81U, 0x05U, 'a', 'b'}; /* promises 5 bytes, delivers 2 */

    CHECK(platform_net_init() == 0);
    if (!open_loopback_pair(&listener, &client, &server, 400U, NULL)) {
        CHECK(false);
        platform_net_cleanup();
        return;
    }
    memset(&ws, 0, sizeof(ws));
    ws.sock = client;
    ws.is_open = true;

    /* A frame that starts and never completes ends with the socket's receive timeout: a fatal -1. */
    CHECK(platform_tcp_send_all(server, partial, sizeof(partial)) == 0);
    started = platform_now_ms();
    CHECK(ws_recv_text_timeout(&ws, 2000U, &text, &len) == -1 && text == NULL);
    CHECK(platform_now_ms() - started < 5000U);

    /* A peer that closes: readable, then the read fails. */
    platform_tcp_close(&server);
    CHECK(ws_recv_text_timeout(&ws, 2000U, &text, &len) == -1 && text == NULL && len == 0U);

    ws.is_open = false;
    platform_tcp_close(&client);
    platform_tcp_close(&listener);
    platform_net_cleanup();
}

/* ---------------------------------------------------- Soloist live events */

#define STATE_JSON                                                                                            \
    "{\"type\":\"playback_state\",\"status\":\"playing\","                                                  \
    "\"item\":{\"uri\":\"spotify:track:2JRo0gjbX4GrCqBYdRohoo\",\"entity_type\":\"track\","                  \
    "\"decorations\":{\"identity\":{\"name\":\"My Song\"},"                                                  \
    "\"parent\":{\"entity\":{\"uri\":\"spotify:album:4aawyAB9vmqN3uQ7FjRGTy\",\"entity_type\":\"album\","    \
    "\"decorations\":{\"identity\":{\"name\":\"Album Name\"}}}},"                                            \
    "\"creators\":[{\"entity\":{\"uri\":\"spotify:artist:a\",\"entity_type\":\"artist\","                    \
    "\"decorations\":{\"identity\":{\"name\":\"Artist One\"}}}},"                                            \
    "{\"entity\":{\"entity_type\":\"artist\",\"decorations\":{\"identity\":{\"name\":\"Artist Two\"}}}}],"   \
    "\"playback\":{\"duration_ms\":210000,\"content_ratings\":[]}}},"                                        \
    "\"context\":{\"uri\":\"spotify:playlist:37i9dQZF1DXcBWIGoYBM5M\",\"entity_type\":\"playlist\","         \
    "\"decorations\":{\"identity\":{\"name\":\"Today's Top Hits\"}}},"                                       \
    "\"position\":{\"position_ms\":45000,\"timestamp_ms\":1747654321000,\"speed\":1.0},"                    \
    "\"volume\":65,\"is_active\":true,"                                                                      \
    "\"options\":{\"shuffle\":true,\"repeat\":\"context\",\"playback_speed\":1.0,\"modes\":{}}}"

static soloist_event_kind_t parse_text(const char *json, soloist_event_t *ev)
{
    return soloist_parse_event(json, strlen(json), ev);
}

static void test_event_live_playback_state(void)
{
    soloist_event_t ev;
    static const char state[] = STATE_JSON;

    CHECK(parse_text(state, &ev) == SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(ev.fields == (SOLOIST_FIELD_STATUS | SOLOIST_FIELD_ITEM | SOLOIST_FIELD_CONTEXT | SOLOIST_FIELD_POSITION |
                        SOLOIST_FIELD_SHUFFLE | SOLOIST_FIELD_REPEAT | SOLOIST_FIELD_VOLUME));
    CHECK_STR(ev.playback_status, "playing"); /* the field the CLI already used */
    CHECK_STR(ev.playback.status, "playing");
    CHECK(ev.playback.has_track);
    CHECK_STR(ev.playback.track_uri, "spotify:track:2JRo0gjbX4GrCqBYdRohoo");
    CHECK_STR(ev.playback.title, "My Song");
    CHECK_STR(ev.playback.artist, "Artist One, Artist Two");
    CHECK_STR(ev.playback.album, "Album Name");
    CHECK(ev.playback.duration_ms == 210000U);
    CHECK_STR(ev.playback.context_uri, "spotify:playlist:37i9dQZF1DXcBWIGoYBM5M");
    CHECK_STR(ev.playback.context_name, "Today's Top Hits");
    CHECK(ev.playback.has_position && ev.playback.position_ms == 45000U && ev.playback.speed_milli == 1000U);
    CHECK(ev.position_timestamp_ms == 1747654321000ULL);
    CHECK(ev.playback.shuffle && ev.playback.repeat == SOLOIST_REPEAT_CONTEXT);
    CHECK(ev.playback.volume == 65U);

    /* Repeat: the three documented values; anything else is not reported. */
    CHECK(parse_text("{\"type\":\"playback_state\",\"options\":{\"shuffle\":false,\"repeat\":\"off\"}}", &ev) ==
          SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK((ev.fields & (SOLOIST_FIELD_SHUFFLE | SOLOIST_FIELD_REPEAT)) == (SOLOIST_FIELD_SHUFFLE | SOLOIST_FIELD_REPEAT));
    CHECK(!ev.playback.shuffle && ev.playback.repeat == SOLOIST_REPEAT_OFF);
    CHECK(parse_text("{\"type\":\"playback_state\",\"options\":{\"repeat\":\"track\"}}", &ev) ==
          SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(ev.fields == SOLOIST_FIELD_REPEAT && ev.playback.repeat == SOLOIST_REPEAT_TRACK);
    CHECK(parse_text("{\"type\":\"playback_state\",\"options\":{\"repeat\":\"all\",\"shuffle\":\"yes\"}}", &ev) ==
          SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(ev.fields == 0U);

    /* Nothing playing: the snapshot carries only a status; an item with no URI is "no track". */
    CHECK(parse_text("{\"type\":\"playback_state\",\"status\":\"idle\"}", &ev) == SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(ev.fields == SOLOIST_FIELD_STATUS && !ev.playback.has_track);
    CHECK(parse_text("{\"type\":\"playback_state\",\"item\":{\"uri\":\"\",\"entity_type\":\"\",\"decorations\":{}}}", &ev) ==
          SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(ev.fields == SOLOIST_FIELD_ITEM && !ev.playback.has_track && ev.playback.title[0] == '\0');
    CHECK(parse_text("{\"type\":\"playback_state\",\"item\":null,\"position\":{},\"volume\":\"x\"}", &ev) ==
          SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(ev.fields == 0U);

    /* Episode: the show (parent) stands in for the artist when there are no creators. */
    CHECK(parse_text("{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:episode:512ojhOuo1ktJprKbVcKyQ\","
                     "\"entity_type\":\"episode\",\"decorations\":{\"identity\":{\"name\":\"Ep 1\"},"
                     "\"parent\":{\"entity\":{\"entity_type\":\"show\",\"decorations\":{\"identity\":{\"name\":\"The Show\"}}}},"
                     "\"playback\":{\"duration_ms\":3600000}}}}",
                     &ev) == SOLOIST_EVENT_TRACK_CHANGED);
    CHECK_STR(ev.playback.artist, "The Show");
    CHECK_STR(ev.playback.album, "The Show");
    CHECK(ev.playback.duration_ms == 3600000U);

    /* A track without creators (or with unnamed ones) has an empty artist. */
    CHECK(parse_text("{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:x\",\"entity_type\":\"track\","
                     "\"decorations\":{\"creators\":[{\"entity\":{}},{},5]}}}",
                     &ev) == SOLOIST_EVENT_TRACK_CHANGED);
    CHECK(ev.playback.has_track && ev.playback.artist[0] == '\0' && ev.playback.title[0] == '\0');
}

static void test_event_live_granular(void)
{
    soloist_event_t ev;

    CHECK(parse_text("{\"type\":\"playback_changed\",\"status\":\"paused\"}", &ev) == SOLOIST_EVENT_PLAYBACK_CHANGED);
    CHECK(ev.fields == SOLOIST_FIELD_STATUS);
    CHECK_STR(ev.playback.status, "paused");

    CHECK(parse_text("{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:abc\",\"entity_type\":\"track\","
                     "\"decorations\":{\"identity\":{\"name\":\"T\"}}}}",
                     &ev) == SOLOIST_EVENT_TRACK_CHANGED);
    CHECK(ev.fields == SOLOIST_FIELD_ITEM && ev.playback.has_track);

    CHECK(parse_text("{\"type\":\"position_sync\",\"position\":{\"position_ms\":1500,\"timestamp_ms\":1747654321000,"
                     "\"speed\":0.5}}",
                     &ev) == SOLOIST_EVENT_POSITION_SYNC);
    CHECK(ev.fields == SOLOIST_FIELD_POSITION && ev.playback.position_ms == 1500U && ev.playback.speed_milli == 500U);
    CHECK(ev.position_timestamp_ms == 1747654321000ULL);
    /* Speed 0 = not advancing; a missing speed means real time; a negative one means stopped. */
    CHECK(parse_text("{\"type\":\"position_sync\",\"position\":{\"position_ms\":1,\"speed\":0.0}}", &ev) ==
          SOLOIST_EVENT_POSITION_SYNC);
    CHECK(ev.playback.speed_milli == 0U && ev.position_timestamp_ms == 0U);
    CHECK(parse_text("{\"type\":\"position_sync\",\"position\":{\"position_ms\":1}}", &ev) == SOLOIST_EVENT_POSITION_SYNC);
    CHECK(ev.playback.speed_milli == 1000U);
    CHECK(parse_text("{\"type\":\"position_sync\",\"position\":{\"position_ms\":1,\"speed\":-2}}", &ev) ==
          SOLOIST_EVENT_POSITION_SYNC);
    CHECK(ev.playback.speed_milli == 0U);
    CHECK(parse_text("{\"type\":\"position_sync\",\"position\":{\"position_ms\":1,\"speed\":1e30}}", &ev) ==
          SOLOIST_EVENT_POSITION_SYNC);
    CHECK(ev.playback.speed_milli == 100000U);
    CHECK(parse_text("{\"type\":\"position_sync\",\"position\":{\"position_ms\":1e30}}", &ev) == SOLOIST_EVENT_POSITION_SYNC);
    CHECK(ev.playback.position_ms == UINT32_MAX);

    CHECK(parse_text("{\"type\":\"options_changed\",\"options\":{\"shuffle\":true,\"repeat\":\"track\"}}", &ev) ==
          SOLOIST_EVENT_OPTIONS_CHANGED);
    CHECK(ev.playback.shuffle && ev.playback.repeat == SOLOIST_REPEAT_TRACK);

    CHECK(parse_text("{\"type\":\"context_changed\",\"context\":{\"uri\":\"spotify:album:x\",\"entity_type\":\"album\","
                     "\"decorations\":{\"identity\":{\"name\":\"Alb\"}}}}",
                     &ev) == SOLOIST_EVENT_CONTEXT_CHANGED);
    CHECK_STR(ev.playback.context_uri, "spotify:album:x");
    CHECK_STR(ev.playback.context_name, "Alb");

    CHECK(parse_text("{\"type\":\"volume_changed\",\"volume\":42}", &ev) == SOLOIST_EVENT_VOLUME_CHANGED);
    CHECK(ev.playback.volume == 42U);
    CHECK(parse_text("{\"type\":\"volume_changed\",\"volume\":250}", &ev) == SOLOIST_EVENT_VOLUME_CHANGED);
    CHECK(ev.playback.volume == 100U);

    /* A granular event without the part it exists to carry is malformed, not a silent no-op. */
    CHECK(parse_text("{\"type\":\"playback_changed\"}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"playback_changed\",\"status\":5}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"track_changed\"}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"track_changed\",\"item\":\"x\"}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"position_sync\"}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"position_sync\",\"position\":{}}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"position_sync\",\"position\":{\"position_ms\":-5}}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"position_sync\",\"position\":{\"position_ms\":\"7\"}}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"options_changed\"}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"options_changed\",\"options\":{}}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"context_changed\"}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"volume_changed\"}", &ev) == SOLOIST_EVENT_INVALID);
    CHECK(parse_text("{\"type\":\"volume_changed\",\"volume\":-1}", &ev) == SOLOIST_EVENT_INVALID);
    /* Events spotic does not model stay "other". */
    CHECK(parse_text("{\"type\":\"queue_changed\",\"previous\":[],\"upcoming\":[]}", &ev) == SOLOIST_EVENT_OTHER);
    CHECK(parse_text("{\"type\":\"device_changed\",\"is_active\":true}", &ev) == SOLOIST_EVENT_OTHER);
}

static void test_event_live_sanitizing(void)
{
    soloist_event_t ev;
    char json[8192];
    size_t i;
    size_t pos;

    /* ESC, DEL and C1 (U+009B is CSI for some terminals) never survive in any text field. */
    CHECK(parse_text("{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:a\\u001bb\",\"entity_type\":\"track\","
                     "\"decorations\":{\"identity\":{\"name\":\"\\u001b[31mRed\\u009b1;2H\\u007f\"},"
                     "\"parent\":{\"entity\":{\"decorations\":{\"identity\":{\"name\":\"Al\\u0085bum\"}}}},"
                     "\"creators\":[{\"entity\":{\"decorations\":{\"identity\":{\"name\":\"A\\nB\"}}}}]}}}",
                     &ev) == SOLOIST_EVENT_TRACK_CHANGED);
    CHECK_STR(ev.playback.title, "?[31mRed?1;2H?");
    CHECK_STR(ev.playback.album, "Al?bum");
    CHECK_STR(ev.playback.artist, "A?B");
    CHECK_STR(ev.playback.track_uri, "spotify:track:a?b");
    for (i = 0U; i < strlen(ev.playback.title); ++i) {
        CHECK((unsigned char)ev.playback.title[i] >= 0x20U && (unsigned char)ev.playback.title[i] != 0x7FU);
    }
    /* Valid non-ASCII text is kept. */
    CHECK(parse_text("{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:a\",\"decorations\":{\"identity\":"
                     "{\"name\":\"\\u30b5\\u30b6\\u30f3 caf\\u00e9\"}}}}",
                     &ev) == SOLOIST_EVENT_TRACK_CHANGED);
    CHECK_STR(ev.playback.title, "\xE3\x82\xB5\xE3\x82\xB6\xE3\x83\xB3 caf\xC3\xA9");
    /* Raw bytes that are not UTF-8 in the frame become '?'. */
    CHECK(parse_text("{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:a\",\"decorations\":{\"identity\":"
                     "{\"name\":\"a\xFF" "b\xC3\"}}}}",
                     &ev) == SOLOIST_EVENT_TRACK_CHANGED);
    CHECK_STR(ev.playback.title, "a?b?");

    /* A long title is cut on a character boundary: 2-byte characters, odd capacity. */
    pos = (size_t)snprintf(json, sizeof(json),
                           "{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:a\",\"decorations\":"
                           "{\"identity\":{\"name\":\"");
    for (i = 0U; i < 200U; ++i) {
        memcpy(json + pos, "\xC3\xA9", 2U);
        pos += 2U;
    }
    pos += (size_t)snprintf(json + pos, sizeof(json) - pos, "\"}}}}");
    CHECK(soloist_parse_event(json, pos, &ev) == SOLOIST_EVENT_TRACK_CHANGED);
    CHECK(strlen(ev.playback.title) == 254U && is_valid_utf8(ev.playback.title));
    /* ... and 3-byte characters (the capacity is a multiple of 3 minus 1). */
    pos = (size_t)snprintf(json, sizeof(json),
                           "{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:a\",\"decorations\":"
                           "{\"identity\":{\"name\":\"");
    for (i = 0U; i < 100U; ++i) {
        memcpy(json + pos, "\xE3\x82\xB5", 3U);
        pos += 3U;
    }
    pos += (size_t)snprintf(json + pos, sizeof(json) - pos, "\"}}}}");
    CHECK(soloist_parse_event(json, pos, &ev) == SOLOIST_EVENT_TRACK_CHANGED);
    CHECK(strlen(ev.playback.title) == 255U && is_valid_utf8(ev.playback.title));

    /* Many creators: whole names only, the joined text stays within its capacity. */
    pos = (size_t)snprintf(json, sizeof(json),
                           "{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:a\",\"decorations\":{\"creators\":[");
    for (i = 0U; i < 40U; ++i) {
        pos += (size_t)snprintf(json + pos, sizeof(json) - pos,
                                "%s{\"entity\":{\"decorations\":{\"identity\":{\"name\":\"Performer Number %02u\"}}}}",
                                (i == 0U) ? "" : ",", (unsigned)i);
    }
    pos += (size_t)snprintf(json + pos, sizeof(json) - pos, "]}}}");
    CHECK(soloist_parse_event(json, pos, &ev) == SOLOIST_EVENT_TRACK_CHANGED);
    CHECK(strlen(ev.playback.artist) < SOLOIST_ARTIST_CAP);
    CHECK(strncmp(ev.playback.artist, "Performer Number 00, Performer Number 01", 40U) == 0);
    CHECK(strstr(ev.playback.artist, "Number 11") != NULL && strstr(ev.playback.artist, "Number 12") == NULL);
    CHECK(ev.playback.artist[strlen(ev.playback.artist) - 1U] >= '0'); /* no dangling ", " */
}

static void apply(soloist_playback_t *state, const char *json, uint64_t now_ms, uint64_t unix_ms, bool expect_changed,
                  int line)
{
    soloist_event_t ev;
    const bool changed = (parse_text(json, &ev) != SOLOIST_EVENT_INVALID) &&
                         soloist_playback_apply_event(state, &ev, now_ms, unix_ms);

    ++g_checks;
    if (changed != expect_changed) {
        ++g_failures;
        printf("FAIL %s:%d: apply(%s) changed=%d expected=%d\n", __FILE__, line, json, (int)changed,
               (int)expect_changed);
    }
}

static void test_playback_apply_and_position(void)
{
    soloist_playback_t st;
    soloist_event_t ev;
    static const char state_json[] = STATE_JSON;

    memset(&st, 0, sizeof(st));
    CHECK(soloist_playback_position_at(&st, 1000U) == 0U);
    CHECK(soloist_playback_position_at(NULL, 1000U) == 0U);

    /* Full snapshot: everything lands in the state, the anchor is the local time of arrival. */
    apply(&st, state_json, 1000U, 0U, true, __LINE__);
    CHECK_STR(st.status, "playing");
    CHECK_STR(st.title, "My Song");
    CHECK_STR(st.artist, "Artist One, Artist Two");
    CHECK_STR(st.album, "Album Name");
    CHECK_STR(st.context_name, "Today's Top Hits");
    CHECK(st.duration_ms == 210000U && st.has_options && st.shuffle && st.repeat == SOLOIST_REPEAT_CONTEXT);
    CHECK(st.has_volume && st.volume == 65U);
    CHECK(st.position_updated_ms == 1000U);
    CHECK(soloist_playback_position_at(&st, 1000U) == 45000U);
    CHECK(soloist_playback_position_at(&st, 3500U) == 47500U);   /* playing: advances */
    CHECK(soloist_playback_position_at(&st, 500U) == 45000U);    /* a clock that went back never rewinds */
    CHECK(soloist_playback_position_at(&st, 4000000000U) == 210000U); /* clamped to the duration */

    /* position_sync touches only the position. */
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":100000,\"speed\":1.0}}", 5000U, 0U, true,
          __LINE__);
    CHECK_STR(st.title, "My Song");
    CHECK_STR(st.artist, "Artist One, Artist Two");
    CHECK(st.shuffle && st.repeat == SOLOIST_REPEAT_CONTEXT && st.volume == 65U && st.duration_ms == 210000U);
    CHECK(soloist_playback_position_at(&st, 6000U) == 101000U);
    /* The same anchor again changes nothing observable (only the anchor time moves). */
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":100000,\"speed\":1.0}}", 6000U, 0U, false,
          __LINE__);
    CHECK(st.position_updated_ms == 6000U);

    /* Pause: the position freezes where it was, and stays there. */
    apply(&st, "{\"type\":\"playback_changed\",\"status\":\"paused\"}", 8000U, 0U, true, __LINE__);
    CHECK_STR(st.status, "paused");
    CHECK(st.position_ms == 102000U);
    CHECK(soloist_playback_position_at(&st, 8000U) == 102000U);
    CHECK(soloist_playback_position_at(&st, 99999U) == 102000U);
    /* Same status again: nothing changed. */
    apply(&st, "{\"type\":\"playback_changed\",\"status\":\"paused\"}", 9000U, 0U, false, __LINE__);
    /* Resume, then buffering freezes it again; idle too. */
    apply(&st, "{\"type\":\"playback_changed\",\"status\":\"playing\"}", 20000U, 0U, true, __LINE__);
    CHECK(soloist_playback_position_at(&st, 21000U) == 103000U);
    apply(&st, "{\"type\":\"playback_changed\",\"status\":\"buffering\"}", 22000U, 0U, true, __LINE__);
    CHECK(st.position_ms == 104000U && soloist_playback_position_at(&st, 30000U) == 104000U);
    apply(&st, "{\"type\":\"playback_changed\",\"status\":\"idle\"}", 23000U, 0U, true, __LINE__);
    CHECK(soloist_playback_position_at(&st, 30000U) == 104000U);
    /* A speed of 0 stops it even while "playing". */
    apply(&st, "{\"type\":\"playback_changed\",\"status\":\"playing\"}", 24000U, 0U, true, __LINE__);
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":104000,\"speed\":0}}", 24000U, 0U, true,
          __LINE__);
    CHECK(soloist_playback_position_at(&st, 30000U) == 104000U);

    /* A new track starts over (status and options stay) and an empty item clears the track. */
    apply(&st,
          "{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:n\",\"entity_type\":\"track\","
          "\"decorations\":{\"identity\":{\"name\":\"Next\"},\"playback\":{\"duration_ms\":180000}}}}",
          30000U, 0U, true, __LINE__);
    CHECK_STR(st.title, "Next");
    CHECK(st.artist[0] == '\0' && st.album[0] == '\0' && st.duration_ms == 180000U);
    CHECK(st.position_ms == 0U && st.shuffle && st.has_options);
    CHECK_STR(st.context_name, "Today's Top Hits");
    apply(&st, "{\"type\":\"track_changed\",\"item\":{\"uri\":\"\",\"entity_type\":\"\"}}", 31000U, 0U, true, __LINE__);
    CHECK(!st.has_track && st.title[0] == '\0' && st.track_uri[0] == '\0' && st.duration_ms == 0U);

    /* options_changed / context_changed / volume_changed set only their own fields. */
    apply(&st, "{\"type\":\"options_changed\",\"options\":{\"shuffle\":false,\"repeat\":\"track\"}}", 32000U, 0U, true,
          __LINE__);
    CHECK(!st.shuffle && st.repeat == SOLOIST_REPEAT_TRACK && st.volume == 65U);
    apply(&st, "{\"type\":\"options_changed\",\"options\":{\"shuffle\":false}}", 32000U, 0U, false, __LINE__);
    CHECK(st.repeat == SOLOIST_REPEAT_TRACK); /* repeat not mentioned: kept */
    apply(&st, "{\"type\":\"volume_changed\",\"volume\":10}", 32000U, 0U, true, __LINE__);
    CHECK(st.volume == 10U && !st.shuffle);
    apply(&st, "{\"type\":\"context_changed\",\"context\":{\"uri\":\"spotify:album:z\",\"decorations\":{\"identity\":"
               "{\"name\":\"Z\"}}}}",
          32000U, 0U, true, __LINE__);
    CHECK_STR(st.context_uri, "spotify:album:z");

    /* A snapshot without item or context clears them; one with them replaces them. */
    apply(&st, "{\"type\":\"playback_state\",\"status\":\"idle\"}", 33000U, 0U, true, __LINE__);
    CHECK(!st.has_track && st.context_uri[0] == '\0' && st.context_name[0] == '\0');
    CHECK(st.volume == 10U && st.repeat == SOLOIST_REPEAT_TRACK); /* fields it did not carry survive */

    /* A snapshot that switches track without a position restarts it; one with the same track keeps it. */
    apply(&st, state_json, 40000U, 0U, true, __LINE__);
    CHECK(st.position_ms == 45000U);
    apply(&st,
          "{\"type\":\"playback_state\",\"status\":\"playing\",\"item\":{\"uri\":\"spotify:track:2JRo0gjbX4GrCqBYdRohoo\","
          "\"decorations\":{\"identity\":{\"name\":\"My Song\"}}}}",
          41000U, 0U, true, __LINE__);
    CHECK(st.position_ms == 46000U && st.position_updated_ms == 41000U); /* re-anchored by the status, not reset */
    apply(&st,
          "{\"type\":\"playback_state\",\"status\":\"playing\",\"item\":{\"uri\":\"spotify:track:other\","
          "\"decorations\":{\"identity\":{\"name\":\"Other\"}}}}",
          42000U, 0U, true, __LINE__);
    CHECK(st.position_ms == 0U && st.position_updated_ms == 42000U);
    CHECK(soloist_playback_position_at(&st, 43000U) == 1000U);
    /* track_changed restarts even the same track (repeat track, prev on the first seconds). */
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":90000,\"speed\":1}}", 44000U, 0U, true, __LINE__);
    apply(&st,
          "{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:other\","
          "\"decorations\":{\"identity\":{\"name\":\"Other\"}}}}",
          45000U, 0U, true, __LINE__);
    CHECK(st.position_ms == 0U && st.position_updated_ms == 45000U);

    /* Events that do not describe playback never change the state. */
    {
        soloist_playback_t before = st;

        CHECK(parse_text("{\"type\":\"auth_state\",\"logged_in\":true}", &ev) == SOLOIST_EVENT_AUTH_STATE);
        CHECK(!soloist_playback_apply_event(&st, &ev, 1U, 0U));
        CHECK(parse_text("{\"type\":\"command_result\",\"command\":\"play\"}", &ev) == SOLOIST_EVENT_COMMAND_RESULT);
        CHECK(!soloist_playback_apply_event(&st, &ev, 1U, 0U));
        CHECK(parse_text("{\"type\":\"queue_changed\"}", &ev) == SOLOIST_EVENT_OTHER);
        CHECK(!soloist_playback_apply_event(&st, &ev, 1U, 0U));
        CHECK(parse_text("nonsense", &ev) == SOLOIST_EVENT_INVALID);
        CHECK(!soloist_playback_apply_event(&st, &ev, 1U, 0U));
        CHECK(!soloist_playback_apply_event(NULL, &ev, 1U, 0U));
        CHECK(!soloist_playback_apply_event(&st, NULL, 1U, 0U));
        CHECK(strcmp(st.status, before.status) == 0 && st.volume == before.volume && st.position_ms == before.position_ms &&
              st.position_updated_ms == before.position_updated_ms);
    }
}

static void test_playback_position_latency(void)
{
    soloist_playback_t st;
    const uint64_t unix_now = 1747654400000ULL;

    memset(&st, 0, sizeof(st));
    /* The anchor is stamped with the server clock: its age is added so the display does not lag. */
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":1000,\"timestamp_ms\":1747654399750,\"speed\":1}}",
          100U, unix_now, true, __LINE__);
    CHECK(st.position_ms == 1250U);
    /* Half speed: half the elapsed time. */
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":1000,\"timestamp_ms\":1747654399600,\"speed\":0.5}}",
          100U, unix_now, true, __LINE__);
    CHECK(st.position_ms == 1200U);
    /* Not applied: a stamp in the future, older than the limit, a stopped position, no local wall clock, no stamp. */
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":1000,\"timestamp_ms\":1747654400500,\"speed\":1}}",
          100U, unix_now, true, __LINE__);
    CHECK(st.position_ms == 1000U);
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":2000,\"timestamp_ms\":1747654380000,\"speed\":1}}",
          100U, unix_now, true, __LINE__);
    CHECK(st.position_ms == 2000U);
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":3000,\"timestamp_ms\":1747654399000,\"speed\":0}}",
          100U, unix_now, true, __LINE__);
    CHECK(st.position_ms == 3000U);
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":4000,\"timestamp_ms\":1747654399000,\"speed\":1}}",
          100U, 0U, true, __LINE__);
    CHECK(st.position_ms == 4000U);
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":5000,\"speed\":1}}", 100U, unix_now, true,
          __LINE__);
    CHECK(st.position_ms == 5000U);
    /* The limit itself is still corrected (10 s), one millisecond more is not. */
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":0,\"timestamp_ms\":1747654390000,\"speed\":1}}",
          100U, unix_now, true, __LINE__);
    CHECK(st.position_ms == 10000U);
    apply(&st, "{\"type\":\"position_sync\",\"position\":{\"position_ms\":0,\"timestamp_ms\":1747654389999,\"speed\":1}}",
          100U, unix_now, true, __LINE__);
    CHECK(st.position_ms == 0U);
}

/* ------------------------------------------------------- key decoder */

static int decode_str(const char *bytes, size_t len, bool elapsed, tui_input_event_t *ev, size_t *consumed)
{
    return platform_tui_decode_bytes((const uint8_t *)bytes, len, elapsed, ev, consumed);
}

#define EXPECT_KEY(bytes, expected_kind, expected_len)                                      \
    do {                                                                                    \
        tui_input_event_t ev_;                                                              \
        size_t used_ = 99U;                                                                 \
        const int rc_ = decode_str((bytes), sizeof(bytes) - 1U, false, &ev_, &used_);       \
        CHECK(rc_ == 1 && ev_.kind == (expected_kind) && used_ == (size_t)(expected_len)); \
    } while (0)

#define EXPECT_DROP(bytes, expected_used)                                                   \
    do {                                                                                    \
        tui_input_event_t ev_;                                                              \
        size_t used_ = 99U;                                                                 \
        const int rc_ = decode_str((bytes), sizeof(bytes) - 1U, false, &ev_, &used_);       \
        CHECK(rc_ == -1 && used_ == (size_t)(expected_used) && ev_.kind == TUI_KEY_NONE);  \
    } while (0)

#define EXPECT_WAIT(bytes)                                                                  \
    do {                                                                                    \
        tui_input_event_t ev_;                                                              \
        size_t used_ = 99U;                                                                 \
        const int rc_ = decode_str((bytes), sizeof(bytes) - 1U, false, &ev_, &used_);       \
        CHECK(rc_ == 0 && used_ == 0U);                                                     \
    } while (0)

static void test_tui_decoder(void)
{
    tui_input_event_t ev;
    size_t used = 0U;
    uint32_t seed = 12345U;
    unsigned round;

    /* Arrows, both introducers. */
    EXPECT_KEY("\x1b[A", TUI_KEY_UP, 3);
    EXPECT_KEY("\x1b[B", TUI_KEY_DOWN, 3);
    EXPECT_KEY("\x1b[C", TUI_KEY_RIGHT, 3);
    EXPECT_KEY("\x1b[D", TUI_KEY_LEFT, 3);
    EXPECT_KEY("\x1bOA", TUI_KEY_UP, 3);
    EXPECT_KEY("\x1bOB", TUI_KEY_DOWN, 3);
    EXPECT_KEY("\x1bOC", TUI_KEY_RIGHT, 3);
    EXPECT_KEY("\x1bOD", TUI_KEY_LEFT, 3);
    /* Paging, home/end/delete and their variants. */
    EXPECT_KEY("\x1b[5~", TUI_KEY_PGUP, 4);
    EXPECT_KEY("\x1b[6~", TUI_KEY_PGDN, 4);
    EXPECT_KEY("\x1b[H", TUI_KEY_HOME, 3);
    EXPECT_KEY("\x1b[F", TUI_KEY_END, 3);
    EXPECT_KEY("\x1bOH", TUI_KEY_HOME, 3);
    EXPECT_KEY("\x1bOF", TUI_KEY_END, 3);
    EXPECT_KEY("\x1b[1~", TUI_KEY_HOME, 4);
    EXPECT_KEY("\x1b[7~", TUI_KEY_HOME, 4);
    EXPECT_KEY("\x1b[4~", TUI_KEY_END, 4);
    EXPECT_KEY("\x1b[8~", TUI_KEY_END, 4);
    EXPECT_KEY("\x1b[3~", TUI_KEY_DELETE, 4);
    /* F1 in every spelling. */
    EXPECT_KEY("\x1bOP", TUI_KEY_F1, 3);
    EXPECT_KEY("\x1b[11~", TUI_KEY_F1, 5);
    EXPECT_KEY("\x1b[[A", TUI_KEY_F1, 4);
    EXPECT_KEY("\x1b[1;2P", TUI_KEY_F1, 6);
    /* Modifiers are ignored: the key is still the key. */
    EXPECT_KEY("\x1b[1;5A", TUI_KEY_UP, 6);
    EXPECT_KEY("\x1b[1;3D", TUI_KEY_LEFT, 6);
    EXPECT_KEY("\x1b[5;2~", TUI_KEY_PGUP, 6);
    /* Plain keys. */
    EXPECT_KEY("\t", TUI_KEY_TAB, 1);
    EXPECT_KEY("\r", TUI_KEY_ENTER, 1);
    EXPECT_KEY("\n", TUI_KEY_ENTER, 1);
    EXPECT_KEY("\x7f", TUI_KEY_BACKSPACE, 1);
    EXPECT_KEY("\x08", TUI_KEY_BACKSPACE, 1);
    EXPECT_KEY(" ", TUI_KEY_SPACE, 1);
    EXPECT_KEY("\x03", TUI_KEY_CTRL_C, 1);
    EXPECT_KEY("\x1bx", TUI_KEY_ESC, 1); /* Alt+x: the Esc is reported, x comes next */

    /* Characters: ASCII and UTF-8 of every length. */
    CHECK(decode_str("a", 1U, false, &ev, &used) == 1 && ev.kind == TUI_KEY_CHAR && used == 1U);
    CHECK(ev.utf8_len == 1U && strcmp(ev.utf8, "a") == 0);
    CHECK(decode_str("\xC3\xA8", 2U, false, &ev, &used) == 1 && ev.kind == TUI_KEY_CHAR && used == 2U);
    CHECK(ev.utf8_len == 2U && strcmp(ev.utf8, "\xC3\xA8") == 0);
    CHECK(decode_str("\xE3\x82\xB5x", 4U, false, &ev, &used) == 1 && used == 3U && ev.utf8_len == 3U);
    CHECK(strcmp(ev.utf8, "\xE3\x82\xB5") == 0); /* only the first character, the rest stays in the buffer */
    CHECK(decode_str("\xF0\x9F\x8E\xB5", 4U, false, &ev, &used) == 1 && used == 4U && ev.utf8_len == 4U);

    /* A lone Esc is ambiguous until the wait expires. */
    CHECK(decode_str("\x1b", 1U, false, &ev, &used) == 0 && used == 0U);
    CHECK(decode_str("\x1b", 1U, true, &ev, &used) == 1 && ev.kind == TUI_KEY_ESC && used == 1U);
    /* Incomplete sequences wait; once the wait expired the Esc is reported and the rest is read next. */
    EXPECT_WAIT("\x1b[");
    EXPECT_WAIT("\x1b[1");
    EXPECT_WAIT("\x1b[1;");
    EXPECT_WAIT("\x1bO");
    EXPECT_WAIT("\x1b[[");
    EXPECT_WAIT("\xE3\x82");
    EXPECT_WAIT("\xF0\x9F\x8E");
    CHECK(decode_str("\x1b[1;", 4U, true, &ev, &used) == 1 && ev.kind == TUI_KEY_ESC && used == 1U);
    CHECK(decode_str("\x1bO", 2U, true, &ev, &used) == 1 && ev.kind == TUI_KEY_ESC && used == 1U);
    CHECK(decode_str("\xE3\x82", 2U, true, &ev, &used) == -1 && used == 1U);

    /* Unknown or malformed input is discarded, never turned into a key. */
    EXPECT_DROP("\x01", 1);
    EXPECT_DROP("\x1f", 1);
    EXPECT_DROP("\x80", 1);
    EXPECT_DROP("\xFF", 1);
    EXPECT_DROP("\xC0\x80", 1);
    EXPECT_DROP("\xE0\x80\x80", 1);
    EXPECT_DROP("\xED\xA0\x80", 1);
    EXPECT_DROP("\xF4\x90\x80\x80", 1);
    EXPECT_DROP("\xC2\x9B", 1); /* C1 CSI: some terminals act on it */
    EXPECT_DROP("\xE3\x41\x80", 1);
    EXPECT_DROP("\x1b[99~", 5);
    EXPECT_DROP("\x1b[?25h", 6);
    EXPECT_DROP("\x1b[2~", 4);
    EXPECT_DROP("\x1b[[B", 4);
    EXPECT_DROP("\x1bOZ", 3);
    EXPECT_DROP("\x1b[\x1b[A", 2); /* a new sequence starts inside the broken one */
    {
        char garbage[48];

        memset(garbage, '1', sizeof(garbage));
        garbage[0] = '\x1b';
        garbage[1] = '[';
        CHECK(decode_str(garbage, sizeof(garbage), false, &ev, &used) == -1 && used >= 1U && used <= sizeof(garbage));
    }

    /* Degenerate calls. */
    CHECK(decode_str("a", 0U, false, &ev, &used) == 0 && used == 0U);
    CHECK(platform_tui_decode_bytes(NULL, 3U, false, &ev, &used) == 0);
    CHECK(platform_tui_decode_bytes((const uint8_t *)"a", 1U, false, NULL, &used) == -1);
    CHECK(platform_tui_decode_bytes((const uint8_t *)"a", 1U, false, &ev, NULL) == -1);

    /* Random bytes: always terminates, always makes progress, and with the wait expired never asks for more. */
    for (round = 0U; round < 2000U; ++round) {
        uint8_t buf[16];
        size_t len = 1U + (round % 16U);
        size_t offset = 0U;
        size_t i;
        size_t steps = 0U;

        for (i = 0U; i < len; ++i) {
            seed = seed * 1664525U + 1013904223U;
            /* Biased towards the interesting bytes: ESC, '[', 'O', digits, ';', '~', UTF-8 leads/continuations. */
            switch ((seed >> 24) % 8U) {
            case 0U:
                buf[i] = 0x1BU;
                break;
            case 1U:
                buf[i] = (uint8_t)"[O;~A1"[(seed >> 16) % 6U];
                break;
            case 2U:
                buf[i] = (uint8_t)(0x80U + ((seed >> 8) % 0x80U));
                break;
            default:
                buf[i] = (uint8_t)(seed >> 16);
                break;
            }
        }
        while (offset < len) {
            const int rc = platform_tui_decode_bytes(buf + offset, len - offset, true, &ev, &used);

            CHECK(rc != 0 && used >= 1U && used <= len - offset);
            if (rc == 1) {
                CHECK(ev.kind != TUI_KEY_NONE);
                if (ev.kind == TUI_KEY_CHAR) {
                    CHECK(ev.utf8_len >= 1U && ev.utf8_len <= 4U && strlen(ev.utf8) == ev.utf8_len && is_valid_utf8(ev.utf8));
                    CHECK((unsigned char)ev.utf8[0] >= 0x21U && (unsigned char)ev.utf8[0] != 0x7FU);
                }
            } else {
                CHECK(ev.kind == TUI_KEY_NONE);
            }
            offset += (rc == 0 || used == 0U) ? len : used;
            if (++steps > 64U) {
                CHECK(false); /* no progress */
                break;
            }
        }
    }

    /* Without a TTY nothing is entered, and leaving is harmless and repeatable. */
    platform_tui_leave();
    platform_tui_leave();
    CHECK(platform_tui_poll_event(0U, NULL) == -1);
    CHECK(platform_tui_poll_event(0U, &ev) == -1); /* not entered: never reads the terminal */
}

/* ------------------------------------------------------- renderer */

static const tui_style_t k_plain = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, 0U};

static const tui_cell_t *cell_at(const tui_screen_t *scr, unsigned x, unsigned y)
{
    return &scr->back[(size_t)y * scr->cols + x];
}

static bool cell_is(const tui_screen_t *scr, unsigned x, unsigned y, const char *text, unsigned width)
{
    const tui_cell_t *c = cell_at(scr, x, y);

    return c->width == width && c->utf8_len == strlen(text) && memcmp(c->utf8, text, c->utf8_len) == 0;
}

static bool cell_is_blank(const tui_screen_t *scr, unsigned x, unsigned y)
{
    return cell_is(scr, x, y, " ", 1U);
}

static bool cell_is_continuation(const tui_screen_t *scr, unsigned x, unsigned y)
{
    const tui_cell_t *c = cell_at(scr, x, y);

    return c->width == 0U && c->utf8_len == 0U;
}

static void test_tui_widths(void)
{
    CHECK(tui_codepoint_width('a') == 1U);
    CHECK(tui_codepoint_width(0xE8U) == 1U);       /* e grave */
    CHECK(tui_codepoint_width(0x2026U) == 1U);     /* the ellipsis itself */
    CHECK(tui_codepoint_width(0x30B5U) == 2U);     /* katakana */
    CHECK(tui_codepoint_width(0x30FCU) == 2U);     /* the long-vowel mark in the spec's example */
    CHECK(tui_codepoint_width(0x3042U) == 2U);     /* hiragana */
    CHECK(tui_codepoint_width(0x6F22U) == 2U);     /* CJK ideograph */
    CHECK(tui_codepoint_width(0xD55CU) == 2U);     /* hangul syllable */
    CHECK(tui_codepoint_width(0x3000U) == 2U);     /* ideographic space */
    CHECK(tui_codepoint_width(0xFF21U) == 2U);     /* fullwidth A */
    CHECK(tui_codepoint_width(0xFF71U) == 1U);     /* halfwidth katakana */
    CHECK(tui_codepoint_width(0x1F600U) == 2U);    /* emoji */
    CHECK(tui_codepoint_width(0x20000U) == 2U);    /* CJK extension B */
    CHECK(tui_codepoint_width(0x0301U) == 0U);     /* combining acute */
    CHECK(tui_codepoint_width(0x200DU) == 0U);     /* zero-width joiner */
    CHECK(tui_codepoint_width(0xFE0FU) == 0U);     /* variation selector */
    CHECK(tui_codepoint_width(0x1100U) == 2U);     /* Hangul initial jamo */
    CHECK(tui_codepoint_width(0x1161U) == 0U);     /* ... the medial one combines with it */
    CHECK(tui_codepoint_width(0x1BU) == 0U);
    CHECK(tui_codepoint_width(0x7FU) == 0U);
    CHECK(tui_codepoint_width(0x9BU) == 0U);
    CHECK(tui_codepoint_width(0U) == 0U);

    CHECK(tui_display_width(NULL) == 0U);
    CHECK(tui_display_width("") == 0U);
    CHECK(tui_display_width("abc") == 3U);
    CHECK(tui_display_width("caf\xC3\xA9") == 4U);
    CHECK(tui_display_width("\xE3\x82\xB5\xE3\x82\xB6\xE3\x83\xB3\xE3\x82\xAA\xE3\x83\xBC\xE3\x83\xAB\xE3\x82\xB9\xE3\x82\xBF\xE3\x83\xBC\xE3\x82\xBA") == 20U);
    CHECK(tui_display_width("e\xCC\x81") == 1U);             /* combining mark: no extra column */
    CHECK(tui_display_width("a\x1b[31m") == 6U);             /* ESC is drawn as '?' */
    CHECK(tui_display_width("a\xC2\x9B") == 2U);             /* so is C1 */
    CHECK(tui_display_width("\xFF") == 1U);
    CHECK(tui_display_width("\xE3\x82") == 1U);              /* a truncated character is one '?' */
    CHECK(tui_display_width("a\tb") == 3U);
}

static void test_tui_put_text(void)
{
    tui_screen_t scr;
    static const char katakana[] =
        "\xE3\x82\xB5\xE3\x82\xB6\xE3\x83\xB3\xE3\x82\xAA\xE3\x83\xBC\xE3\x83\xAB\xE3\x82\xB9\xE3\x82\xBF\xE3\x83\xBC\xE3\x82\xBA";
    unsigned x;

    CHECK(tui_screen_init(&scr, 20U, 4U) == 0);
    CHECK(scr.cols == 20U && scr.rows == 4U && scr.full_redraw);

    /* Plain text, cut by max_cols, cut with an ellipsis, exact fit without one. */
    CHECK(tui_screen_put_text(&scr, 2U, 1U, 20U, "Hello", k_plain, false) == 5U);
    CHECK(cell_is(&scr, 2U, 1U, "H", 1U) && cell_is(&scr, 6U, 1U, "o", 1U) && cell_is_blank(&scr, 7U, 1U));
    tui_screen_clear(&scr, k_plain);
    CHECK(tui_screen_put_text(&scr, 0U, 0U, 3U, "Hello", k_plain, false) == 3U);
    CHECK(cell_is(&scr, 2U, 0U, "l", 1U) && cell_is_blank(&scr, 3U, 0U));
    CHECK(tui_screen_put_text(&scr, 0U, 1U, 3U, "Hello", k_plain, true) == 3U);
    CHECK(cell_is(&scr, 1U, 1U, "e", 1U) && cell_is(&scr, 2U, 1U, "\xE2\x80\xA6", 1U) && cell_is_blank(&scr, 3U, 1U));
    CHECK(tui_screen_put_text(&scr, 0U, 2U, 3U, "abc", k_plain, true) == 3U); /* fits exactly: no ellipsis */
    CHECK(cell_is(&scr, 2U, 2U, "c", 1U));
    CHECK(tui_screen_put_text(&scr, 0U, 3U, 1U, "abc", k_plain, true) == 1U); /* only room for the ellipsis */
    CHECK(cell_is(&scr, 0U, 3U, "\xE2\x80\xA6", 1U));
    /* The grid edge limits the width as well. */
    tui_screen_clear(&scr, k_plain);
    CHECK(tui_screen_put_text(&scr, 18U, 0U, 50U, "xyz", k_plain, false) == 2U);
    CHECK(cell_is(&scr, 19U, 0U, "y", 1U));
    CHECK(tui_screen_put_text(&scr, 18U, 0U, 50U, "xyz", k_plain, true) == 2U);
    CHECK(cell_is(&scr, 18U, 0U, "x", 1U) && cell_is(&scr, 19U, 0U, "\xE2\x80\xA6", 1U));
    /* Outside, empty or unusable. */
    CHECK(tui_screen_put_text(&scr, 20U, 0U, 5U, "a", k_plain, false) == 0U);
    CHECK(tui_screen_put_text(&scr, 0U, 4U, 5U, "a", k_plain, false) == 0U);
    CHECK(tui_screen_put_text(&scr, 0U, 0U, 0U, "a", k_plain, false) == 0U);
    CHECK(tui_screen_put_text(&scr, 0U, 0U, 5U, NULL, k_plain, false) == 0U);
    CHECK(tui_screen_put_text(NULL, 0U, 0U, 5U, "a", k_plain, false) == 0U);
    CHECK(tui_screen_put_text(&scr, 0U, 0U, 5U, "", k_plain, true) == 0U);

    /* The spec's example: ten katakana (20 columns) in 5 columns with an ellipsis. */
    tui_screen_clear(&scr, k_plain);
    CHECK(tui_screen_put_text(&scr, 0U, 0U, 5U, katakana, k_plain, true) == 5U);
    CHECK(cell_is(&scr, 0U, 0U, "\xE3\x82\xB5", 2U) && cell_is_continuation(&scr, 1U, 0U));
    CHECK(cell_is(&scr, 2U, 0U, "\xE3\x82\xB6", 2U) && cell_is_continuation(&scr, 3U, 0U));
    CHECK(cell_is(&scr, 4U, 0U, "\xE2\x80\xA6", 1U));
    for (x = 5U; x < scr.cols; ++x) {
        CHECK(cell_is_blank(&scr, x, 0U)); /* nothing leaked past max_cols */
    }
    /* Without an ellipsis, a wide character that does not fit is simply not drawn. */
    tui_screen_clear(&scr, k_plain);
    CHECK(tui_screen_put_text(&scr, 0U, 0U, 5U, katakana, k_plain, false) == 4U);
    CHECK(cell_is_blank(&scr, 4U, 0U));
    tui_screen_clear(&scr, k_plain);
    CHECK(tui_screen_put_text(&scr, 0U, 0U, 1U, katakana, k_plain, false) == 0U); /* never half a character */
    CHECK(cell_is_blank(&scr, 0U, 0U));
    CHECK(tui_screen_put_text(&scr, 19U, 1U, 5U, katakana, k_plain, false) == 0U);
    CHECK(cell_is_blank(&scr, 19U, 1U));
    CHECK(tui_screen_put_text(&scr, 0U, 2U, 20U, katakana, k_plain, false) == 20U); /* fits whole in 20 columns */
    CHECK(cell_is(&scr, 18U, 2U, "\xE3\x82\xBA", 2U) && cell_is_continuation(&scr, 19U, 2U));

    /* Drawing over half of a wide character blanks the other half. */
    tui_screen_clear(&scr, k_plain);
    (void)tui_screen_put_text(&scr, 0U, 0U, 20U, "\xE3\x82\xB5", k_plain, false);
    (void)tui_screen_put_text(&scr, 1U, 0U, 20U, "x", k_plain, false);
    CHECK(cell_is_blank(&scr, 0U, 0U) && cell_is(&scr, 1U, 0U, "x", 1U));
    tui_screen_clear(&scr, k_plain);
    (void)tui_screen_put_text(&scr, 0U, 0U, 20U, "\xE3\x82\xB5", k_plain, false);
    (void)tui_screen_put_text(&scr, 0U, 0U, 20U, "x", k_plain, false);
    CHECK(cell_is(&scr, 0U, 0U, "x", 1U) && cell_is_blank(&scr, 1U, 0U));
    tui_screen_clear(&scr, k_plain);
    (void)tui_screen_put_text(&scr, 0U, 0U, 20U, "\xE3\x82\xB5\xE3\x82\xB6", k_plain, false);
    (void)tui_screen_put_text(&scr, 1U, 0U, 20U, "\xE6\xBC\xA2", k_plain, false); /* wide over the seam of two wide ones */
    CHECK(cell_is_blank(&scr, 0U, 0U) && cell_is(&scr, 1U, 0U, "\xE6\xBC\xA2", 2U) && cell_is_continuation(&scr, 2U, 0U));
    CHECK(cell_is_blank(&scr, 3U, 0U));

    /* Sanitising: no escape sequence can reach a cell. */
    tui_screen_clear(&scr, k_plain);
    CHECK(tui_screen_put_text(&scr, 0U, 0U, 20U, "a\x1b[31m\x7f\xC2\x9B\xFF", k_plain, false) == 9U);
    CHECK(cell_is(&scr, 0U, 0U, "a", 1U) && cell_is(&scr, 1U, 0U, "?", 1U) && cell_is(&scr, 2U, 0U, "[", 1U));
    for (x = 0U; x < scr.cols; ++x) {
        const tui_cell_t *c = cell_at(&scr, x, 0U);
        unsigned i;

        for (i = 0U; i < c->utf8_len; ++i) {
            CHECK((unsigned char)c->utf8[i] >= 0x20U && (unsigned char)c->utf8[i] != 0x7FU);
        }
        CHECK(c->utf8_len <= 4U);
    }
    /* A combining mark is dropped, not given a cell. */
    tui_screen_clear(&scr, k_plain);
    CHECK(tui_screen_put_text(&scr, 0U, 0U, 20U, "e\xCC\x81x", k_plain, false) == 2U);
    CHECK(cell_is(&scr, 0U, 0U, "e", 1U) && cell_is(&scr, 1U, 0U, "x", 1U));

    tui_screen_free(&scr);
    tui_screen_free(&scr); /* a freed screen can be freed again */
    tui_screen_free(NULL);
}

static void test_tui_shapes_and_init(void)
{
    tui_screen_t scr;

    CHECK(tui_screen_init(&scr, 0U, 5U) == -1);
    CHECK(tui_screen_init(&scr, 5U, 0U) == -1);
    CHECK(tui_screen_init(&scr, TUI_MAX_COLS + 1U, 5U) == -1);
    CHECK(tui_screen_init(&scr, 5U, TUI_MAX_ROWS + 1U) == -1);
    CHECK(tui_screen_init(NULL, 5U, 5U) == -1);
    CHECK(tui_screen_init(&scr, TUI_MAX_COLS, TUI_MAX_ROWS) == 0);
    tui_screen_free(&scr);

    CHECK(tui_screen_init(&scr, 8U, 5U) == 0);
    tui_screen_box(&scr, 0U, 0U, 8U, 5U, k_plain, true);
    CHECK(cell_is(&scr, 0U, 0U, "\xE2\x95\xAD", 1U) && cell_is(&scr, 7U, 0U, "\xE2\x95\xAE", 1U));
    CHECK(cell_is(&scr, 0U, 4U, "\xE2\x95\xB0", 1U) && cell_is(&scr, 7U, 4U, "\xE2\x95\xAF", 1U));
    CHECK(cell_is(&scr, 3U, 0U, "\xE2\x94\x80", 1U) && cell_is(&scr, 3U, 4U, "\xE2\x94\x80", 1U));
    CHECK(cell_is(&scr, 0U, 2U, "\xE2\x94\x82", 1U) && cell_is(&scr, 7U, 2U, "\xE2\x94\x82", 1U));
    CHECK(cell_is_blank(&scr, 3U, 2U));

    scr.ascii_borders = true;
    tui_screen_clear(&scr, k_plain);
    tui_screen_box(&scr, 1U, 1U, 4U, 3U, k_plain, false);
    CHECK(cell_is(&scr, 1U, 1U, "+", 1U) && cell_is(&scr, 4U, 3U, "+", 1U) && cell_is(&scr, 2U, 1U, "-", 1U) &&
          cell_is(&scr, 1U, 2U, "|", 1U) && cell_is_blank(&scr, 2U, 2U));
    tui_screen_hline(&scr, 0U, 0U, 3U, k_plain);
    tui_screen_vline(&scr, 0U, 0U, 3U, k_plain);
    CHECK(cell_is(&scr, 2U, 0U, "-", 1U) && cell_is(&scr, 0U, 2U, "|", 1U));

    /* Anything that sticks out is clipped, nothing crashes. */
    tui_screen_box(&scr, 6U, 3U, 10U, 10U, k_plain, true);
    tui_screen_hline(&scr, 5U, 0U, 100U, k_plain);
    tui_screen_vline(&scr, 0U, 3U, 100U, k_plain);
    tui_screen_hline(&scr, 0U, 99U, 3U, k_plain);
    tui_screen_vline(&scr, 99U, 0U, 3U, k_plain);
    tui_screen_box(&scr, 0U, 0U, 1U, 5U, k_plain, true); /* smaller than 2 x 2: ignored */
    tui_screen_box(&scr, 99U, 99U, 4U, 4U, k_plain, true);
    /* Huge sizes or coordinates must not wrap around onto the visible grid. */
    tui_screen_clear(&scr, k_plain);
    tui_screen_hline(&scr, UINT32_MAX, 1U, 5U, k_plain);
    tui_screen_vline(&scr, 1U, UINT32_MAX, 5U, k_plain);
    tui_screen_hline(&scr, 2U, 1U, UINT32_MAX, k_plain);
    CHECK(cell_is_blank(&scr, 0U, 1U) && cell_is_blank(&scr, 1U, 1U) && cell_is(&scr, 7U, 1U, "-", 1U));
    tui_screen_clear(&scr, k_plain);
    tui_screen_box(&scr, 5U, 1U, UINT32_MAX, UINT32_MAX, k_plain, true);
    CHECK(cell_is(&scr, 5U, 1U, "+", 1U) && cell_is(&scr, 7U, 1U, "-", 1U) && cell_is(&scr, 5U, 4U, "|", 1U));
    CHECK(cell_is_blank(&scr, 3U, 1U) && cell_is_blank(&scr, 4U, 2U) && cell_is_blank(&scr, 0U, 0U));

    /* Resize: new size, blank, repaint requested; an invalid size changes nothing. */
    CHECK(tui_screen_resize(&scr, 0U, 3U) == -1 && scr.cols == 8U && scr.rows == 5U);
    scr.full_redraw = false;
    CHECK(tui_screen_resize(&scr, 12U, 3U) == 0 && scr.cols == 12U && scr.rows == 3U && scr.full_redraw);
    CHECK(cell_is_blank(&scr, 11U, 2U));
    CHECK(tui_screen_resize(NULL, 3U, 3U) == -1);
    tui_screen_free(&scr);

    /* NO_COLOR: set and non-empty disables colour; empty or unset does not. */
    set_env_var("NO_COLOR", "1");
    CHECK(tui_screen_init(&scr, 4U, 2U) == 0 && scr.no_color);
    tui_screen_free(&scr);
    set_env_var("NO_COLOR", "");
    CHECK(tui_screen_init(&scr, 4U, 2U) == 0 && !scr.no_color);
    tui_screen_free(&scr);
    set_env_var("NO_COLOR", NULL);
    CHECK(tui_screen_init(&scr, 4U, 2U) == 0 && !scr.no_color);
    tui_screen_free(&scr);
}

static bool out_is(const tui_screen_t *scr, const char *expected)
{
    return scr->out_len == strlen(expected) && memcmp(scr->out_buf, expected, scr->out_len) == 0;
}

static bool out_has(const tui_screen_t *scr, const char *needle)
{
    size_t i;
    const size_t n = strlen(needle);

    for (i = 0U; i + n <= scr->out_len; ++i) {
        if (memcmp(scr->out_buf + i, needle, n) == 0) {
            return true;
        }
    }
    return false;
}

static void test_tui_diff(void)
{
    tui_screen_t scr;
    const tui_style_t green = {TUI_COLOR_GREEN, TUI_COLOR_DEFAULT, 0U};
    const tui_style_t bold_green = {TUI_COLOR_GREEN, TUI_COLOR_DEFAULT, TUI_ATTR_BOLD};
    const tui_style_t gray_on_blue = {TUI_COLOR_GRAY, TUI_COLOR_BLUE, TUI_ATTR_UNDERLINE | TUI_ATTR_REVERSE};

    set_env_var("NO_COLOR", NULL);
    CHECK(tui_screen_init(&scr, 10U, 3U) == 0);
    CHECK(tui_screen_build_diff(NULL) == -1);

    /* First frame: reset + clear; a blank screen paints nothing more. */
    CHECK(tui_screen_build_diff(&scr) == 0);
    CHECK(out_is(&scr, "\x1b[0m\x1b[2J") && !scr.full_redraw);
    /* An identical frame costs nothing. */
    CHECK(tui_screen_build_diff(&scr) == 0 && scr.out_len == 0U);

    /* One cell: one cursor move and the character, nothing else. */
    (void)tui_screen_put_text(&scr, 3U, 1U, 10U, "X", k_plain, false);
    CHECK(tui_screen_build_diff(&scr) == 0);
    CHECK(out_is(&scr, "\x1b[2;4HX"));
    CHECK(tui_screen_build_diff(&scr) == 0 && scr.out_len == 0U);
    /* Writing the same character again is not a change. */
    (void)tui_screen_put_text(&scr, 3U, 1U, 10U, "X", k_plain, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && scr.out_len == 0U);

    /* Adjacent cells share one cursor move; separated ones need two. */
    (void)tui_screen_put_text(&scr, 0U, 0U, 10U, "ab", k_plain, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[1;1Hab"));
    (void)tui_screen_put_text(&scr, 0U, 0U, 10U, "AB", k_plain, false);
    (void)tui_screen_put_text(&scr, 5U, 0U, 10U, "Z", k_plain, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[1;1HAB\x1b[1;6HZ"));
    /* The end of a row and the start of the next are not adjacent for the cursor. */
    (void)tui_screen_put_text(&scr, 9U, 0U, 10U, "r", k_plain, false);
    (void)tui_screen_put_text(&scr, 0U, 1U, 10U, "n", k_plain, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[1;10Hr\x1b[2;1Hn"));

    /* A style: emitted when it changes, reset at the end; reused across neighbours. */
    (void)tui_screen_put_text(&scr, 0U, 2U, 10U, "go", green, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[3;1H\x1b[0;32mgo\x1b[0m"));
    (void)tui_screen_put_text(&scr, 0U, 2U, 10U, "g", bold_green, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[3;1H\x1b[0;1;32mg\x1b[0m"));
    (void)tui_screen_put_text(&scr, 0U, 2U, 10U, "q", gray_on_blue, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[3;1H\x1b[0;4;7;90;44mq\x1b[0m"));
    /* Back to the default style: the plain cell is repainted with a reset first. */
    (void)tui_screen_put_text(&scr, 0U, 2U, 10U, "q", k_plain, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[3;1Hq"));
    /* Only the style differs: the cell is still repainted. */
    (void)tui_screen_put_text(&scr, 0U, 2U, 10U, "q", green, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_has(&scr, "\x1b[0;32mq"));

    /* NO_COLOR: colours are never emitted, attributes still are, and colour-only changes cost nothing. */
    scr.no_color = true;
    tui_screen_clear(&scr, k_plain);
    CHECK(tui_screen_build_diff(&scr) == 0);
    (void)tui_screen_put_text(&scr, 0U, 0U, 10U, "mono", bold_green, false);
    (void)tui_screen_put_text(&scr, 0U, 1U, 10U, "mono", gray_on_blue, false);
    CHECK(tui_screen_build_diff(&scr) == 0);
    CHECK(out_has(&scr, "\x1b[0;1m") && out_has(&scr, "\x1b[0;4;7m"));
    CHECK(!out_has(&scr, "32") && !out_has(&scr, "90") && !out_has(&scr, "44"));
    (void)tui_screen_put_text(&scr, 0U, 0U, 10U, "mono", (tui_style_t){TUI_COLOR_RED, TUI_COLOR_DEFAULT, TUI_ATTR_BOLD},
                              false);
    CHECK(tui_screen_build_diff(&scr) == 0 && scr.out_len == 0U);

    /* Wide characters: the first half carries the character, the second is never emitted on its own. */
    scr.no_color = false;
    tui_screen_clear(&scr, k_plain);
    CHECK(tui_screen_build_diff(&scr) == 0);
    (void)tui_screen_put_text(&scr, 0U, 0U, 10U, "\xE3\x82\xB5", k_plain, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[1;1H\xE3\x82\xB5"));
    (void)tui_screen_put_text(&scr, 0U, 0U, 10U, "x", k_plain, false); /* narrow over wide: the freed half is repainted */
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[1;1Hx "));
    (void)tui_screen_put_text(&scr, 0U, 0U, 10U, "\xE3\x82\xB5", k_plain, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[1;1H\xE3\x82\xB5"));
    (void)tui_screen_put_text(&scr, 1U, 0U, 10U, "y", k_plain, false); /* narrow over the right half */
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[1;1H y"));

    /* After a resize everything is repainted: clear, then the non-blank cells only. */
    CHECK(tui_screen_resize(&scr, 6U, 2U) == 0);
    (void)tui_screen_put_text(&scr, 1U, 1U, 5U, "ok", green, false);
    CHECK(tui_screen_build_diff(&scr) == 0);
    CHECK(out_is(&scr, "\x1b[0m\x1b[2J\x1b[2;2H\x1b[0;32mok\x1b[0m"));
    CHECK(tui_screen_build_diff(&scr) == 0 && scr.out_len == 0U);
    /* A blank cell with a background is not "blank" for the repaint. */
    tui_screen_clear(&scr, (tui_style_t){TUI_COLOR_DEFAULT, TUI_COLOR_BLUE, 0U});
    scr.full_redraw = true;
    CHECK(tui_screen_build_diff(&scr) == 0 && out_has(&scr, "\x1b[0;44m "));

    /* A frame with no changes needs no write at all. */
    CHECK(tui_screen_build_diff(&scr) == 0 && scr.out_len == 0U);
    CHECK(tui_screen_present(&scr) == 0);
    tui_screen_free(&scr);

    /* After a wide character the cursor is placed explicitly: terminals disagree on emoji widths. */
    CHECK(tui_screen_init(&scr, 10U, 2U) == 0);
    CHECK(tui_screen_build_diff(&scr) == 0);
    (void)tui_screen_put_text(&scr, 0U, 0U, 10U, "\xE3\x82\xB5" "ab", k_plain, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[1;1H\xE3\x82\xB5\x1b[1;3Hab"));

    /* Styles outside the enum or with unknown attribute bits are emitted as their known part only. */
    (void)tui_screen_put_text(&scr, 0U, 1U, 10U, "k", (tui_style_t){(tui_color_t)77, (tui_color_t)200, 0xF0U}, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[2;1Hk"));
    (void)tui_screen_put_text(&scr, 0U, 1U, 10U, "k", (tui_style_t){(tui_color_t)99, TUI_COLOR_DEFAULT, 0x80U}, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && scr.out_len == 0U); /* nothing visible changed */
    (void)tui_screen_put_text(&scr, 0U, 1U, 10U, "k", (tui_style_t){(tui_color_t)99, TUI_COLOR_GRAY, 0x81U}, false);
    CHECK(tui_screen_build_diff(&scr) == 0 && out_is(&scr, "\x1b[2;1H\x1b[0;1;100mk\x1b[0m"));
    tui_screen_free(&scr);
}

static void test_tui_word_wrap(void)
{
    char lines[6][64];
    unsigned n;
    unsigned i;
    static const char katakana[] =
        "\xE3\x82\xB5\xE3\x82\xB6\xE3\x83\xB3\xE3\x82\xAA\xE3\x83\xBC\xE3\x83\xAB\xE3\x82\xB9\xE3\x82\xBF\xE3\x83\xBC\xE3\x82\xBA";
    static const char podcast[] =
        "In this episode we talk about the long history of the programming language C, its standard "
        "library, the strange corners of undefined behaviour and why people keep using it fifty years later.";

    /* Short text: one line. */
    n = tui_word_wrap("Hello world", 20U, 3U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 1U && strcmp(lines[0], "Hello world") == 0);
    /* A word break at the last fitting position. */
    n = tui_word_wrap("The quick brown fox jumps over the lazy dog", 10U, 6U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 5U);
    CHECK_STR(lines[0], "The quick");
    CHECK_STR(lines[1], "brown fox");
    CHECK_STR(lines[2], "jumps over");
    CHECK_STR(lines[3], "the lazy");
    CHECK_STR(lines[4], "dog");
    /* Too many lines: the last one ends with an ellipsis and still fits. */
    n = tui_word_wrap("The quick brown fox jumps over the lazy dog", 10U, 3U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 3U);
    CHECK_STR(lines[0], "The quick");
    CHECK_STR(lines[2], "jumps ove\xE2\x80\xA6");
    CHECK(tui_display_width(lines[2]) == 10U);
    /* An exactly fitting last line is not an overflow. */
    n = tui_word_wrap("The quick brown fox jumps over the lazy dog", 10U, 5U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 5U && strcmp(lines[4], "dog") == 0);
    n = tui_word_wrap("one two three", 20U, 1U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 1U && strcmp(lines[0], "one two three") == 0);
    n = tui_word_wrap("one two three", 7U, 1U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 1U && strcmp(lines[0], "one tw\xE2\x80\xA6") == 0);

    /* A long description in three lines of 40 columns. */
    n = tui_word_wrap(podcast, 40U, 3U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 3U);
    for (i = 0U; i < n; ++i) {
        CHECK(tui_display_width(lines[i]) <= 40U && is_valid_utf8(lines[i]));
    }
    CHECK(strstr(lines[2], "\xE2\x80\xA6") != NULL);
    CHECK(strncmp(lines[0], "In this episode we talk about the long", 38U) == 0);

    /* A word longer than a line is cut between characters. */
    n = tui_word_wrap("Supercalifragilistic", 8U, 5U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 3U);
    CHECK_STR(lines[0], "Supercal");
    CHECK_STR(lines[1], "ifragili");
    CHECK_STR(lines[2], "stic");
    n = tui_word_wrap("a Supercalifragilistic b", 8U, 5U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 4U && strcmp(lines[0], "a") == 0 && strcmp(lines[1], "Supercal") == 0 && strcmp(lines[3], "stic b") == 0);
    /* The same for wide characters, never inside a UTF-8 sequence. */
    n = tui_word_wrap(katakana, 8U, 5U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 3U);
    for (i = 0U; i < n; ++i) {
        CHECK(tui_display_width(lines[i]) <= 8U && is_valid_utf8(lines[i]));
    }
    CHECK_STR(lines[0], "\xE3\x82\xB5\xE3\x82\xB6\xE3\x83\xB3\xE3\x82\xAA");
    n = tui_word_wrap(katakana, 7U, 5U, &lines[0][0], sizeof(lines[0])); /* odd width: 3 characters per line */
    CHECK(n == 4U && tui_display_width(lines[0]) == 6U && is_valid_utf8(lines[3]));
    /* Nothing can be drawn in a single column, and that must not loop. */
    n = tui_word_wrap("\xE3\x82\xB5\xE3\x82\xB6", 1U, 3U, &lines[0][0], sizeof(lines[0]));
    CHECK(n <= 3U);

    /* Whitespace runs collapse; control characters and bad bytes are replaced. */
    n = tui_word_wrap("  a \t\n  b  ", 20U, 2U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 1U && strcmp(lines[0], "a b") == 0);
    n = tui_word_wrap("a\x1b[31mz \xFF" "b", 20U, 2U, &lines[0][0], sizeof(lines[0]));
    CHECK(n == 1U && strcmp(lines[0], "a?[31mz ?b") == 0);

    /* Degenerate input. */
    CHECK(tui_word_wrap("", 10U, 2U, &lines[0][0], sizeof(lines[0])) == 0U);
    CHECK(tui_word_wrap("   \t ", 10U, 2U, &lines[0][0], sizeof(lines[0])) == 0U);
    CHECK(tui_word_wrap(NULL, 10U, 2U, &lines[0][0], sizeof(lines[0])) == 0U);
    CHECK(tui_word_wrap("a", 0U, 2U, &lines[0][0], sizeof(lines[0])) == 0U);
    CHECK(tui_word_wrap("a", 10U, 0U, &lines[0][0], sizeof(lines[0])) == 0U);
    CHECK(tui_word_wrap("a", 10U, 2U, NULL, 64U) == 0U);
    CHECK(tui_word_wrap("a", 10U, 2U, &lines[0][0], 4U) == 0U);
    /* A small row capacity limits the bytes as well as the columns. */
    {
        char tight[3][8];

        n = tui_word_wrap("abcdefghij klmnop", 20U, 3U, &tight[0][0], sizeof(tight[0]));
        CHECK(n == 3U && strlen(tight[0]) < sizeof(tight[0]) && strlen(tight[1]) < sizeof(tight[1]));
        CHECK(strstr(tight[2], "\xE2\x80\xA6") != NULL || strlen(tight[2]) > 0U);
    }
}

/* Child programs for the stop/TTY checks: the process-wide stop flag must not leak into this binary. */
static int tui_child_main(const char *mode)
{
    if (strcmp(mode, "--child-request-stop") == 0) {
        if (platform_stop_requested()) {
            return 12;
        }
        platform_request_stop();
        return platform_stop_requested() ? 11 : 13;
    }
    if (strcmp(mode, "--child-tui-no-tty") == 0) {
        /* The harness gives the child pipes: entering must fail and leave the terminal alone. */
        const int rc = platform_tui_enter();

        platform_tui_leave();
        return (rc == -1 && !platform_tui_is_tty()) ? 11 : 12;
    }
    return -1;
}

static void test_tui_child_modes(void)
{
    const char *stop_argv[] = {g_self_path, "--child-request-stop", NULL};
    const char *tty_argv[] = {g_self_path, "--child-tui-no-tty", NULL};
    char capture[64];
    int code = -1;

    CHECK(platform_exec_sync(stop_argv, NULL, 10000U, &code, capture, sizeof(capture)) == 0 && code == 11);
    code = -1;
    CHECK(platform_exec_sync(tty_argv, NULL, 10000U, &code, capture, sizeof(capture)) == 0 && code == 11);
    CHECK(!platform_stop_requested()); /* this process was not touched */
}

static void run_iteration_4_1_tests(void)
{
    test_utf8_codec();
    test_unix_time_ms();
    test_platform_thread();
    test_tcp_wait_readable();
    test_ws_recv_timeout_and_poll();
    test_ws_recv_timeout_raw_failures();
    test_event_live_playback_state();
    test_event_live_granular();
    test_event_live_sanitizing();
    test_playback_apply_and_position();
    test_playback_position_latency();
    test_tui_decoder();
    test_tui_widths();
    test_tui_put_text();
    test_tui_shapes_and_init();
    test_tui_diff();
    test_tui_word_wrap();
    test_tui_child_modes();
}

/* ================================================================== Iteration 4.2 */

static tui_input_event_t key_of(tui_key_kind_t kind)
{
    tui_input_event_t ev;

    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    return ev;
}

static tui_input_event_t key_char(char c)
{
    tui_input_event_t ev = key_of(TUI_KEY_CHAR);

    ev.utf8[0] = c;
    ev.utf8_len = 1U;
    return ev;
}

/** Presses a key; returns true when a command came out (in *cmd). */
static bool press(tui_app_t *app, tui_input_event_t ev, tui_scmd_t *cmd)
{
    return tui_app_handle_key(app, &ev, cmd);
}

/** A test app whose artists are in the order of the library: what most tests were written for. The real default is A-Z
 * (see test_artists_default_a_z); the tests of the order itself ask for it with a key. */
static void v43_app_init(tui_app_t *app, unsigned cols, unsigned rows, bool ascii)
{
    tui_app_init(app, cols, rows, ascii);
    app->views.artists_sorted = false;
}

static bool press_none(tui_app_t *app, tui_input_event_t ev)
{
    tui_scmd_t cmd;

    return !press(app, ev, &cmd) && cmd.kind == TUI_SCMD_PLAY_URI && cmd.uri[0] == '\0';
}

static void app_set_state(tui_app_t *app, const char *status, bool shuffle, soloist_repeat_t repeat)
{
    snprintf(app->snap.playback.status, sizeof(app->snap.playback.status), "%s", status);
    app->snap.playback.shuffle = shuffle;
    app->snap.playback.repeat = repeat;
}

static void test_tui_repeat_plan_and_ascii_mode(void)
{
    soloist_cmd_type_t first;
    soloist_cmd_type_t second;
    bool first_on = true;
    bool second_on = false;

    /* The flag that is switched off always goes first (documented order, as in `spotic repeat`). */
    CHECK(tui_repeat_plan(SOLOIST_REPEAT_OFF, &first, &first_on, &second, &second_on));
    CHECK(first == SOLOIST_CMD_SET_REPEAT_TRACK && !first_on && second == SOLOIST_CMD_SET_REPEAT_CONTEXT && !second_on);
    CHECK(tui_repeat_plan(SOLOIST_REPEAT_CONTEXT, &first, &first_on, &second, &second_on));
    CHECK(first == SOLOIST_CMD_SET_REPEAT_TRACK && !first_on && second == SOLOIST_CMD_SET_REPEAT_CONTEXT && second_on);
    CHECK(tui_repeat_plan(SOLOIST_REPEAT_TRACK, &first, &first_on, &second, &second_on));
    CHECK(first == SOLOIST_CMD_SET_REPEAT_CONTEXT && !first_on && second == SOLOIST_CMD_SET_REPEAT_TRACK && second_on);
    CHECK(!tui_repeat_plan((soloist_repeat_t)7, &first, &first_on, &second, &second_on));

    /* ASCII mode: explicit switch first, then TERM, then the POSIX locale. */
    CHECK(!tui_ascii_mode(NULL, NULL, NULL, NULL, NULL, false));                      /* nothing set: UTF-8 (Termux) */
    CHECK(tui_ascii_mode("1", NULL, "en_US.UTF-8", NULL, NULL, false));               /* forced */
    CHECK(!tui_ascii_mode("0", "linux", "C", NULL, NULL, false));                     /* forced UTF-8 wins */
    CHECK(tui_ascii_mode("yes", NULL, NULL, NULL, NULL, true));
    CHECK(tui_ascii_mode(NULL, "linux", NULL, NULL, NULL, true));
    CHECK(tui_ascii_mode(NULL, "dumb", "en_US.UTF-8", NULL, NULL, false));
    CHECK(!tui_ascii_mode(NULL, "xterm-256color", "en_US.UTF-8", NULL, NULL, false));
    CHECK(tui_ascii_mode(NULL, "xterm", "C", NULL, NULL, false));                     /* a C locale cannot show UTF-8 */
    CHECK(tui_ascii_mode(NULL, "xterm", NULL, NULL, "POSIX", false));
    CHECK(!tui_ascii_mode(NULL, "xterm", NULL, NULL, "it_IT.utf8", false));
    CHECK(!tui_ascii_mode(NULL, "xterm", NULL, NULL, "it_IT.UTF-8", false));
    CHECK(tui_ascii_mode(NULL, "xterm", NULL, NULL, "it_IT.ISO-8859-1", false));
    CHECK(!tui_ascii_mode(NULL, "xterm", "C.UTF-8", "C", "C", false));                /* LC_ALL decides */
    CHECK(tui_ascii_mode(NULL, "xterm", "", "C", "en_US.UTF-8", false));              /* empty LC_ALL: LC_CTYPE decides */
    CHECK(!tui_ascii_mode(NULL, "xterm", "", "", "en_US.UTF-8", false));
    CHECK(!tui_ascii_mode(NULL, "xterm", "C", NULL, NULL, true));                     /* Windows ignores the locale */
    CHECK(tui_ascii_mode(NULL, "xterm", NULL, NULL, "xUTF-", false));               /* a truncated name never reads past the end */
}

static void test_tui_key_map(void)
{
    tui_app_t app;
    tui_scmd_t cmd;
    const char *sections = "aApPcCrR";
    const tui_section_t expected[] = {TUI_SECTION_ARTISTS, TUI_SECTION_ARTISTS, TUI_SECTION_PLAYLISTS,
                                      TUI_SECTION_PLAYLISTS, TUI_SECTION_PODCASTS, TUI_SECTION_PODCASTS,
                                      TUI_SECTION_RADIO, TUI_SECTION_RADIO};
    size_t i;

    v43_app_init(&app, 80U, 24U, false);
    CHECK(app.section == TUI_SECTION_ARTISTS && app.focus == TUI_FOCUS_LEFT && app.views.nav[0].level == 1U);
    CHECK(!app.help_open && !app.should_quit && app.dirty);

    /* Tab swaps the focus both ways. */
    CHECK(press_none(&app, key_of(TUI_KEY_TAB)) && app.focus == TUI_FOCUS_RIGHT);
    CHECK(press_none(&app, key_of(TUI_KEY_TAB)) && app.focus == TUI_FOCUS_LEFT);

    /* A/P/C/R (either case) select the section and bring the focus back to the left. */
    for (i = 0U; i < 8U; ++i) {
        app.focus = TUI_FOCUS_RIGHT;
        app.views.nav[0].level = 3U; /* a deeper level must be left behind by choosing the section again */
        app.views.nav[1].level = 2U;
        app.views.nav[2].level = 2U;
        app.dirty = false;
        app.section = (expected[i] == TUI_SECTION_PLAYLISTS) ? TUI_SECTION_PODCASTS : TUI_SECTION_PLAYLISTS; /* coming from elsewhere */
        CHECK(press_none(&app, key_char(sections[i])));
        CHECK(app.section == expected[i] && app.focus == TUI_FOCUS_LEFT && tui_views_nav(&app.views, expected[i])->level == 1U && app.dirty);
    }
    /* F and / (either case) open the search on top of the section, which does not change. */
    CHECK(press_none(&app, key_char('f')) && app.search.mode == TUI_SEARCH_INPUT && app.section == expected[7]);
    tui_search_close(&app.search);
    CHECK(press_none(&app, key_char('/')) && app.search.mode == TUI_SEARCH_INPUT && app.section == expected[7]);
    tui_search_close(&app.search);
    CHECK(press_none(&app, key_char('F')) && app.search.mode == TUI_SEARCH_INPUT && app.section == expected[7]);
    tui_search_close(&app.search);
    CHECK(press_none(&app, key_char('r')) && app.section == TUI_SECTION_RADIO);

    /* Keys without a meaning change nothing. */
    app.section = TUI_SECTION_PLAYLISTS;
    CHECK(press_none(&app, key_char('z')) && press_none(&app, key_of(TUI_KEY_ENTER)) && press_none(&app, key_of(TUI_KEY_UP)));
    CHECK(press_none(&app, key_of(TUI_KEY_PGDN)) && press_none(&app, key_of(TUI_KEY_BACKSPACE)));
    {
        tui_input_event_t multibyte = key_of(TUI_KEY_CHAR);

        memcpy(multibyte.utf8, "\xC3\xA9", 3U); /* a multi-byte character is never a command letter */
        multibyte.utf8_len = 2U;
        CHECK(press_none(&app, multibyte));
    }
    CHECK(app.section == TUI_SECTION_PLAYLISTS && !app.should_quit && !app.help_open);

    /* Esc at level 1 does nothing and never quits; Q / Ctrl+C do. */
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && !app.should_quit);
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && !app.should_quit);
    CHECK(press_none(&app, key_char('q')) && app.should_quit);
    v43_app_init(&app, 80U, 24U, false);
    CHECK(press_none(&app, key_char('Q')) && app.should_quit);
    v43_app_init(&app, 80U, 24U, false);
    CHECK(press_none(&app, key_of(TUI_KEY_CTRL_C)) && app.should_quit);

    /* Space: pause only while "playing", resume in every other state (never a stop). */
    v43_app_init(&app, 80U, 24U, false);
    app_set_state(&app, "playing", false, SOLOIST_REPEAT_OFF);
    CHECK(press(&app, key_of(TUI_KEY_SPACE), &cmd) && cmd.kind == TUI_SCMD_PAUSE);
    {
        const char *others[] = {"paused", "idle", "buffering", ""};

        for (i = 0U; i < 4U; ++i) {
            app_set_state(&app, others[i], false, SOLOIST_REPEAT_OFF);
            CHECK(press(&app, key_of(TUI_KEY_SPACE), &cmd) && cmd.kind == TUI_SCMD_PLAY_RESUME);
        }
    }

    /* Left / Right: previous / next track. */
    CHECK(press(&app, key_of(TUI_KEY_LEFT), &cmd) && cmd.kind == TUI_SCMD_SKIP_PREV);
    CHECK(press(&app, key_of(TUI_KEY_RIGHT), &cmd) && cmd.kind == TUI_SCMD_SKIP_NEXT);

    /* S flips the *reported* shuffle; T walks off > context > track > off. */
    app_set_state(&app, "paused", false, SOLOIST_REPEAT_OFF);
    CHECK(press(&app, key_char('s'), &cmd) && cmd.kind == TUI_SCMD_SET_SHUFFLE && cmd.enabled);
    app_set_state(&app, "paused", true, SOLOIST_REPEAT_OFF);
    CHECK(press(&app, key_char('S'), &cmd) && cmd.kind == TUI_SCMD_SET_SHUFFLE && !cmd.enabled);
    app_set_state(&app, "paused", false, SOLOIST_REPEAT_OFF);
    CHECK(press(&app, key_char('t'), &cmd) && cmd.kind == TUI_SCMD_SET_REPEAT && cmd.repeat == SOLOIST_REPEAT_CONTEXT);
    app_set_state(&app, "paused", false, SOLOIST_REPEAT_CONTEXT);
    CHECK(press(&app, key_char('T'), &cmd) && cmd.kind == TUI_SCMD_SET_REPEAT && cmd.repeat == SOLOIST_REPEAT_TRACK);
    app_set_state(&app, "paused", false, SOLOIST_REPEAT_TRACK);
    CHECK(press(&app, key_char('t'), &cmd) && cmd.kind == TUI_SCMD_SET_REPEAT && cmd.repeat == SOLOIST_REPEAT_OFF);

    /* A resize only asks for a redraw. */
    app.dirty = false;
    CHECK(press_none(&app, key_of(TUI_KEY_RESIZE)) && app.dirty);
}

static void test_tui_help_popup(void)
{
    tui_app_t app;
    tui_scmd_t cmd;
    unsigned x;
    unsigned y;
    unsigned w;
    unsigned h;
    unsigned content;
    unsigned i;

    /* Geometry: min(cols - 4, 84) x min(rows - 4, 24), centred; the text area loses 3 rows. */
    tui_help_geometry(120U, 40U, &x, &y, &w, &h, &content);
    CHECK(w == 84U && h == 24U && x == 18U && y == 8U && content == 21U);
    tui_help_geometry(60U, 16U, &x, &y, &w, &h, &content);
    CHECK(w == 56U && h == 12U && x == 2U && y == 2U && content == 9U);
    tui_help_geometry(2U, 2U, &x, &y, &w, &h, &content); /* degenerate sizes stay sane */
    CHECK(w >= 1U && h >= 1U && content >= 1U);

    /* The text is fixed, plain ASCII and narrow enough for the smallest terminal. */
    CHECK(tui_help_line_count() >= 20U && tui_help_line(tui_help_line_count()) == NULL);
    for (i = 0U; i < tui_help_line_count(); ++i) {
        const char *line = tui_help_line(i);
        const char *p;

        CHECK(line != NULL && tui_display_width(line) <= 50U);
        for (p = line; *p != '\0'; ++p) {
            CHECK((unsigned char)*p >= 0x20U && (unsigned char)*p < 0x7FU);
        }
    }
    CHECK_STR(tui_help_line(0U), "Sections");

    /* Every key of the map is documented. */
    {
        static const char *const must_mention[] = {"Space", "Left", "Right", "Shuffle", "Repeat", "Tab", "PgUp/PgDn",
                                                    "Enter", "Esc", "F1", "Quit", "Artists", "Playlists", "Podcasts",
                                                    "Radio", "Search"};
        size_t m;

        for (m = 0U; m < sizeof(must_mention) / sizeof(must_mention[0]); ++m) {
            bool found = false;

            for (i = 0U; i < tui_help_line_count() && !found; ++i) {
                found = strstr(tui_help_line(i), must_mention[m]) != NULL;
            }
            CHECK(found);
        }
    }

    /* Open with H or F1, close with H, F1 or Esc; the scroll restarts at the top. */
    v43_app_init(&app, 60U, 16U, false);
    CHECK(tui_app_help_max_scroll(&app) == tui_help_line_count() - 9U);
    CHECK(press_none(&app, key_char('h')) && app.help_open);
    CHECK(press_none(&app, key_of(TUI_KEY_DOWN)) && app.help_scroll == 1U);
    CHECK(press_none(&app, key_char('H')) && !app.help_open);
    CHECK(press_none(&app, key_of(TUI_KEY_F1)) && app.help_open && app.help_scroll == 0U);
    CHECK(press_none(&app, key_of(TUI_KEY_F1)) && !app.help_open);
    CHECK(press_none(&app, key_of(TUI_KEY_F1)) && app.help_open);
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && !app.help_open && !app.should_quit);

    /* While it is open nothing underneath reacts, playback keys included. */
    app.section = TUI_SECTION_ARTISTS;
    CHECK(press_none(&app, key_char('h')) && app.help_open);
    CHECK(press_none(&app, key_char('p')) && press_none(&app, key_char('r')) && press_none(&app, key_char('f')));
    CHECK(press_none(&app, key_of(TUI_KEY_TAB)) && app.focus == TUI_FOCUS_LEFT);
    CHECK(press_none(&app, key_of(TUI_KEY_SPACE)) && press_none(&app, key_of(TUI_KEY_LEFT)) &&
          press_none(&app, key_of(TUI_KEY_RIGHT)) && press_none(&app, key_char('s')) && press_none(&app, key_char('t')));
    CHECK(app.section == TUI_SECTION_ARTISTS && app.help_open);

    /* Scrolling is clamped to 0..max (9 text rows here: 24 lines, page = 8). */
    {
        const unsigned max_scroll = tui_app_help_max_scroll(&app);

        CHECK(max_scroll == tui_help_line_count() - 9U);
        CHECK(press_none(&app, key_of(TUI_KEY_UP)) && app.help_scroll == 0U);
        CHECK(press_none(&app, key_of(TUI_KEY_DOWN)) && press_none(&app, key_of(TUI_KEY_DOWN)) &&
              press_none(&app, key_of(TUI_KEY_DOWN)) && app.help_scroll == 3U);
        CHECK(press_none(&app, key_of(TUI_KEY_UP)) && app.help_scroll == 2U);
        CHECK(press_none(&app, key_of(TUI_KEY_PGDN)) && app.help_scroll == 10U);
        {
            unsigned pages;

            for (pages = 0U; pages < 8U && app.help_scroll < max_scroll; ++pages) { /* the text is several pages long */
                CHECK(press_none(&app, key_of(TUI_KEY_PGDN)));
            }
            CHECK(app.help_scroll == max_scroll);
        }
        CHECK(press_none(&app, key_of(TUI_KEY_PGDN)) && press_none(&app, key_of(TUI_KEY_DOWN)) && app.help_scroll == max_scroll);
        CHECK(press_none(&app, key_of(TUI_KEY_PGUP)) && app.help_scroll == max_scroll - 8U);
        CHECK(press_none(&app, key_of(TUI_KEY_HOME)) && app.help_scroll == 0U);
        CHECK(press_none(&app, key_of(TUI_KEY_PGUP)) && app.help_scroll == 0U);
        CHECK(press_none(&app, key_of(TUI_KEY_END)) && app.help_scroll == max_scroll);

        /* A bigger terminal shows more text and clamps an old scroll position. */
        tui_app_resize(&app, 120U, 40U);
        CHECK(tui_app_help_max_scroll(&app) == tui_help_line_count() - 21U && app.help_scroll == tui_app_help_max_scroll(&app));
        tui_app_resize(&app, 60U, 16U);
        CHECK(tui_app_help_max_scroll(&app) == max_scroll);
    }

    /* Q still quits from inside Help, Ctrl+C too. */
    CHECK(press_none(&app, key_char('q')) && app.should_quit);
    v43_app_init(&app, 60U, 16U, false);
    app.help_open = true;
    CHECK(press_none(&app, key_of(TUI_KEY_CTRL_C)) && app.should_quit);
    CHECK(!press(&app, key_char('q'), &cmd));
}

static void test_tui_app_sync_and_tick(void)
{
    tui_app_t app;
    tui_soloist_snapshot_t snap;
    soloist_event_t ev;

    memset(&snap, 0, sizeof(snap));
    v43_app_init(&app, 80U, 24U, false);

    /* Same version: nothing copied, nothing dirty. */
    app.dirty = false;
    CHECK(!tui_app_sync(&app, &snap, 1000U) && !app.dirty);

    snap.version = 3U;
    snap.connected = true;
    snap.logged_in = true;
    CHECK(soloist_parse_event(STATE_JSON, strlen(STATE_JSON), &ev) == SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(soloist_playback_apply_event(&snap.playback, &ev, 1000U, 0U));
    CHECK(tui_app_sync(&app, &snap, 1000U) && app.dirty && app.snap.connected);
    CHECK_STR(app.snap.playback.title, "My Song");
    CHECK(!tui_app_toast_active(&app, 1000U));

    /* An error raises a toast that lasts TUI_TOAST_MS, even when the same text comes again. */
    snap.version = 4U;
    snap.error_seq = 1U;
    snprintf(snap.last_error, sizeof(snap.last_error), "%s", "command requires authentication");
    CHECK(tui_app_sync(&app, &snap, 2000U));
    CHECK_STR(app.toast, "command requires authentication");
    CHECK(tui_app_toast_active(&app, 2000U) && tui_app_toast_active(&app, 2000U + TUI_TOAST_MS - 1U));
    CHECK(!tui_app_toast_active(&app, 2000U + TUI_TOAST_MS));
    snap.version = 5U;
    snap.error_seq = 2U;
    CHECK(tui_app_sync(&app, &snap, 9000U) && tui_app_toast_active(&app, 9500U));
    snap.version = 6U; /* a change without a new error keeps the old toast untouched */
    CHECK(tui_app_sync(&app, &snap, 9100U) && app.toast_until_ms == 9000U + TUI_TOAST_MS);
    app.toast_until_ms = 0U;

    /* The counter: elapsed seconds advance only while playing; a frame is due once per second. */
    tui_app_mark_drawn(&app, 1000U);
    CHECK(!app.dirty && app.drawn_second == 45U && tui_app_elapsed_second(&app, 1000U) == 45U);
    tui_app_tick(&app, 1400U);
    CHECK(!app.dirty);
    tui_app_tick(&app, 2000U);
    CHECK(app.dirty && tui_app_elapsed_second(&app, 2000U) == 46U);
    tui_app_mark_drawn(&app, 2000U);
    snprintf(app.snap.playback.status, sizeof(app.snap.playback.status), "%s", "paused");
    app.snap.playback.position_ms = 46000U; /* frozen */
    app.snap.playback.position_updated_ms = 2000U;
    tui_app_tick(&app, 60000U);
    CHECK(!app.dirty);

    /* A toast that expires needs one more frame, to erase it. */
    app.toast_until_ms = 61000U;
    tui_app_mark_drawn(&app, 60000U);
    CHECK(app.drawn_toast);
    tui_app_tick(&app, 60500U);
    CHECK(!app.dirty);
    tui_app_tick(&app, 61000U);
    CHECK(app.dirty);
    tui_app_mark_drawn(&app, 61000U);
    CHECK(!app.drawn_toast && !app.dirty);
}

/** Text of one row of the back grid (wide-character halves are skipped). */
static void row_text(const tui_screen_t *scr, unsigned y, char *out, size_t cap)
{
    size_t used = 0U;
    unsigned x;

    for (x = 0U; x < scr->cols; ++x) {
        const tui_cell_t *c = cell_at(scr, x, y);

        if (c->utf8_len == 0U || used + c->utf8_len + 1U > cap) {
            continue;
        }
        memcpy(out + used, c->utf8, c->utf8_len);
        used += c->utf8_len;
    }
    out[used] = '\0';
}

static bool row_has(const tui_screen_t *scr, unsigned y, const char *needle)
{
    char row[2048];

    row_text(scr, y, row, sizeof(row));
    return strstr(row, needle) != NULL;
}

static void app_with_song(tui_app_t *app, unsigned cols, unsigned rows, bool ascii)
{
    soloist_event_t ev;

    v43_app_init(app, cols, rows, ascii);
    CHECK(soloist_parse_event(STATE_JSON, strlen(STATE_JSON), &ev) == SOLOIST_EVENT_PLAYBACK_STATE);
    CHECK(soloist_playback_apply_event(&app->snap.playback, &ev, 1000U, 0U));
    app->snap.connected = true;
    app->snap.logged_in = true;
}

static void test_tui_layout_text_and_now_playing(void)
{
    tui_layout_t lay;
    tui_app_t app;
    char out[1024];
    char small[8];
    unsigned width;

    /* Geometry. */
    CHECK(!tui_layout_compute(59U, 16U, &lay) && !tui_layout_compute(60U, 15U, &lay));
    CHECK(tui_layout_compute(60U, 16U, &lay));
    CHECK(lay.left_w == 23U && lay.divider_x == 24U && lay.right_x == 25U && lay.right_w == 34U);
    CHECK(lay.header_y == 1U && lay.header_sep_y == 4U && lay.body_y == 5U && lay.body_h == 8U);
    CHECK(lay.footer_sep_y == 13U && lay.footer_y == 14U);
    CHECK(tui_layout_compute(100U, 24U, &lay) && lay.left_w == 25U && lay.right_w == 72U);
    CHECK(tui_layout_compute(120U, 30U, &lay) && lay.left_w == 30U && lay.body_h == 22U);
    CHECK(tui_layout_compute(512U, 256U, &lay) && lay.left_w == 30U && lay.right_w == 479U);

    /* tui_fit_text. */
    CHECK(tui_fit_text("Hello", 5U, out, sizeof(out)) == 5U && strcmp(out, "Hello") == 0);
    CHECK(tui_fit_text("Hello", 4U, out, sizeof(out)) == 4U && strcmp(out, "Hel\xE2\x80\xA6") == 0);
    CHECK(tui_fit_text("Hello", 1U, out, sizeof(out)) == 1U && strcmp(out, "\xE2\x80\xA6") == 0);
    CHECK(tui_fit_text("Hello", 0U, out, sizeof(out)) == 0U && out[0] == '\0');
    CHECK(tui_fit_text("", 5U, out, sizeof(out)) == 0U && out[0] == '\0');
    CHECK(tui_fit_text(NULL, 5U, out, sizeof(out)) == 0U);
    CHECK(tui_fit_text("Hello", 9U, out, 0U) == 0U);
    /* Wide characters are never split: 20 columns of katakana cut to 7 give 3 characters (6) + the ellipsis. */
    CHECK(tui_fit_text("\xE3\x82\xB5\xE3\x82\xB6\xE3\x83\xB3\xE3\x82\xAA\xE3\x83\xBC\xE3\x83\xAB\xE3\x82\xB9\xE3\x82\xBF",
                       7U, out, sizeof(out)) == 7U);
    CHECK(tui_display_width(out) == 7U && is_valid_utf8(out));
    CHECK(tui_fit_text("\xE3\x82\xB5\xE3\x82\xB6\xE3\x83\xB3\xE3\x82\xAA", 6U, out, sizeof(out)) == 5U);
    CHECK(strcmp(out, "\xE3\x82\xB5\xE3\x82\xB6\xE2\x80\xA6") == 0);
    /* Bad bytes and controls are copied as '?', the buffer limit is respected. */
    CHECK(tui_fit_text("a\xFF" "b\x1b" "c", 3U, out, sizeof(out)) == 3U && strcmp(out, "a?\xE2\x80\xA6") == 0);
    CHECK(tui_fit_text("abcdefghijklmnop", 10U, small, sizeof(small)) <= 10U && strlen(small) < sizeof(small) &&
          is_valid_utf8(small));
    /* A cut needs 4 bytes (ellipsis + terminator): a smaller buffer gets an empty text, never an overflow. */
    {
        char tiny[8];

        memset(tiny, 'X', sizeof(tiny));
        CHECK(tui_fit_text("Hello", 3U, tiny, 3U) == 0U && tiny[0] == '\0' && tiny[3] == 'X');
        memset(tiny, 'X', sizeof(tiny));
        CHECK(tui_fit_text("Hello", 3U, tiny, 4U) == 1U && strcmp(tiny, "\xE2\x80\xA6") == 0 && tiny[4] == 'X');
        memset(tiny, 'X', sizeof(tiny));
        CHECK(tui_fit_text("Hi", 3U, tiny, 3U) == 2U && strcmp(tiny, "Hi") == 0 && tiny[3] == 'X');
    }

    /* Footer: three tiers, each fits the inside of a terminal of that width. */
    CHECK(strstr(tui_footer_text(104U), "Play/Pause(Space)") != NULL && strstr(tui_footer_text(104U), "(Y)Sync") != NULL);
    /* Left/Right change the track in every tier (they are not a back/forward navigation). */
    CHECK(strstr(tui_footer_text(104U), "(\xE2\x86\x90/\xE2\x86\x92)Track") != NULL && strstr(tui_footer_text(104U), "Back") == NULL);
    CHECK(strstr(tui_footer_text(80U), "(Space)Play/Pause") != NULL && strstr(tui_footer_text(103U), "(Q)uit") != NULL);
    CHECK(strstr(tui_footer_text(60U), "(Space)Play|") != NULL && strstr(tui_footer_text(79U), "(Q)uit") != NULL);
    CHECK(strcmp(tui_footer_text(104U), tui_footer_text(500U)) == 0 && strcmp(tui_footer_text(104U), tui_footer_text(103U)) != 0);
    /* The row has a one-column margin on each side of the inner width. */
    CHECK(tui_display_width(tui_footer_text(104U)) <= 101U && tui_display_width(tui_footer_text(80U)) <= 77U &&
          tui_display_width(tui_footer_text(60U)) <= 57U && tui_display_width(tui_footer_text(79U)) <= 76U);

    /* Now Playing: the exact format, playing and paused. */
    app_with_song(&app, 80U, 24U, false);
    CHECK(tui_format_now_playing(&app, 1000U, 100U, out, sizeof(out)) == tui_display_width(out));
    CHECK_STR(out, "00:45 | My Song - Artist One, Artist Two | 03:30 | \xE2\x96\xB6 | SHF:ON | RPT:CTX");
    (void)tui_format_now_playing(&app, 3000U, 100U, out, sizeof(out));
    CHECK(strncmp(out, "00:47 | My Song", 15U) == 0);
    snprintf(app.snap.playback.status, sizeof(app.snap.playback.status), "%s", "paused");
    app.snap.playback.shuffle = false;
    app.snap.playback.repeat = SOLOIST_REPEAT_TRACK;
    app.snap.playback.position_ms = 45000U;
    app.snap.playback.position_updated_ms = 1000U;
    (void)tui_format_now_playing(&app, 90000U, 100U, out, sizeof(out)); /* frozen while paused */
    CHECK_STR(out, "00:45 | My Song - Artist One, Artist Two | 03:30 | \xE2\x8F\xB8 | SHF:OFF | RPT:TRK");
    CHECK(strstr(out, "\xE2\x96\xA0") == NULL); /* never a stop square */
    app.snap.playback.repeat = SOLOIST_REPEAT_OFF;
    (void)tui_format_now_playing(&app, 90000U, 100U, out, sizeof(out));
    CHECK(strstr(out, "RPT:OFF") != NULL);

    /* ASCII mode swaps the icons. */
    app.ascii = true;
    (void)tui_format_now_playing(&app, 1000U, 100U, out, sizeof(out));
    CHECK_STR(out, "00:45 | My Song - Artist One, Artist Two | 03:30 | || | SHF:OFF | RPT:OFF");
    snprintf(app.snap.playback.status, sizeof(app.snap.playback.status), "%s", "playing");
    (void)tui_format_now_playing(&app, 1000U, 100U, out, sizeof(out));
    CHECK_STR(out, "00:45 | My Song - Artist One, Artist Two | 03:30 | > | SHF:OFF | RPT:OFF");
    app.ascii = false;

    /* No track: placeholders; any non-playing status shows the pause icon. */
    v43_app_init(&app, 80U, 24U, false);
    (void)tui_format_now_playing(&app, 5000U, 100U, out, sizeof(out));
    CHECK_STR(out, "00:00 | No Song | 00:00 | \xE2\x8F\xB8 | SHF:OFF | RPT:OFF");
    app_set_state(&app, "buffering", true, SOLOIST_REPEAT_CONTEXT);
    (void)tui_format_now_playing(&app, 5000U, 100U, out, sizeof(out));
    CHECK_STR(out, "00:00 | No Song | 00:00 | \xE2\x8F\xB8 | SHF:ON | RPT:CTX");

    /* One hour or more switches to H:MM:SS. */
    app_with_song(&app, 80U, 24U, false);
    app.snap.playback.duration_ms = 3700000U;
    app.snap.playback.position_ms = 3661000U;
    app.snap.playback.position_updated_ms = 1000U;
    (void)tui_format_now_playing(&app, 1000U, 100U, out, sizeof(out));
    CHECK(strncmp(out, "1:01:01 | My Song - Artist One, Artist Two | 1:01:40 |", 52U) == 0);

    /* The artist follows the title; without one, or without a title, only what is known is shown. */
    app_with_song(&app, 80U, 24U, false);
    app.snap.playback.artist[0] = '\0';
    (void)tui_format_now_playing(&app, 1000U, 100U, out, sizeof(out));
    CHECK(strncmp(out, "00:45 | My Song | 03:30", 23U) == 0 && strstr(out, " - ") == NULL);
    app_with_song(&app, 80U, 24U, false);
    app.snap.playback.title[0] = '\0';
    (void)tui_format_now_playing(&app, 1000U, 100U, out, sizeof(out));
    CHECK(strncmp(out, "00:45 | Unknown - Artist One, Artist Two | 03:30", 47U) == 0);
    /* A narrow line cuts the artist first: the title stays whole while the cut text is long enough. */
    app_with_song(&app, 80U, 24U, false);
    (void)tui_format_now_playing(&app, 1000U, 55U, out, sizeof(out));
    CHECK(strstr(out, "My Song - Art") != NULL && strstr(out, "\xE2\x80\xA6") != NULL && strstr(out, "Two") == NULL);

    /* A long title is cut with "...", the times, the icon and both badges stay whole at every width. */
    app_with_song(&app, 80U, 24U, false);
    memset(app.snap.playback.title, 'x', 200U);
    app.snap.playback.title[200] = '\0';
    for (width = 40U; width <= 130U; ++width) {
        const unsigned used = tui_format_now_playing(&app, 1000U, width, out, sizeof(out));

        CHECK(used <= width && used == tui_display_width(out));
        CHECK(strstr(out, "SHF:ON") != NULL && strstr(out, "RPT:CTX") != NULL && strstr(out, "\xE2\x96\xB6") != NULL);
        CHECK(strstr(out, "03:30") != NULL && strncmp(out, "00:45", 5U) == 0 && strstr(out, "\xE2\x80\xA6") != NULL);
        CHECK(strlen(out) >= 20U && strcmp(out + strlen(out) - 7U, "RPT:CTX") == 0);
    }
    /* The compact form (no spaces around the bars) keeps a few title columns at the minimum width. */
    CHECK(tui_format_now_playing(&app, 1000U, 34U, out, sizeof(out)) <= 34U && strstr(out, " | ") == NULL);
    CHECK(strstr(out, "xx") != NULL || strstr(out, "x\xE2\x80\xA6") != NULL);
    CHECK(tui_format_now_playing(&app, 1000U, 100U, out, sizeof(out)) <= 100U && strstr(out, " | ") != NULL);
    /* Even with no room at all the badges survive and nothing overflows the buffer. */
    (void)tui_format_now_playing(&app, 1000U, 5U, out, sizeof(out));
    CHECK(strstr(out, "RPT:CTX") != NULL && strstr(out, "xxx") == NULL);
    CHECK(tui_format_now_playing(&app, 1000U, 100U, small, sizeof(small)) < 8U);
    CHECK(tui_format_now_playing(&app, 1000U, 100U, out, 0U) == 0U);

    /* Hostile titles never put a control byte on screen. */
    snprintf(app.snap.playback.title, sizeof(app.snap.playback.title), "%s", "A\x1b[2Jb");
    (void)tui_format_now_playing(&app, 1000U, 100U, out, sizeof(out));
    {
        tui_screen_t scr;

        CHECK(tui_screen_init(&scr, 100U, 3U) == 0);
        (void)tui_screen_put_text(&scr, 0U, 0U, 100U, out, k_plain, false);
        CHECK(row_has(&scr, 0U, "A?[2Jb") && !row_has(&scr, 0U, "\x1b"));
        tui_screen_free(&scr);
    }
}

static void check_frame_borders(const tui_screen_t *scr)
{
    unsigned y;

    CHECK(cell_is(scr, 0U, 0U, "\xE2\x95\xAD", 1U) && cell_is(scr, scr->cols - 1U, 0U, "\xE2\x95\xAE", 1U));
    CHECK(cell_is(scr, 0U, scr->rows - 1U, "\xE2\x95\xB0", 1U) && cell_is(scr, scr->cols - 1U, scr->rows - 1U, "\xE2\x95\xAF", 1U));
    for (y = 1U; y + 1U < scr->rows; ++y) {
        CHECK(!cell_is_blank(scr, 0U, y) && !cell_is_blank(scr, scr->cols - 1U, y));
    }
}

static void test_tui_render(void)
{
    static const unsigned sizes[][2] = {{120U, 30U}, {80U, 24U}, {60U, 16U}, {104U, 20U}, {200U, 60U}};
    tui_app_t app;
    tui_screen_t scr;
    tui_layout_t lay;
    char row[2048];
    size_t s;

    for (s = 0U; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
        const unsigned cols = sizes[s][0];
        const unsigned rows = sizes[s][1];

        app_with_song(&app, cols, rows, false);
        CHECK(tui_screen_init(&scr, cols, rows) == 0);
        CHECK(tui_layout_compute(cols, rows, &lay));
        tui_render(&app, &scr, 1000U);
        check_frame_borders(&scr);

        /* Menu, section title, Now Playing and footer are where the layout says. */
        CHECK(row_has(&scr, 1U, "(F)ind / (G)o To:") && row_has(&scr, 2U, "(A)rtist - (P)laylist") &&
              row_has(&scr, 3U, "Pod(C)ast - (R)adio"));
        row_text(&scr, 1U, row, sizeof(row));
        CHECK(strstr(row, "\xE2\x94\x82 Artists") != NULL);
        CHECK(row_has(&scr, 2U, "00:45") && row_has(&scr, 2U, "SHF:ON") && row_has(&scr, 2U, "RPT:CTX") && row_has(&scr, 2U, "\xE2\x96\xB6"));
        CHECK(row_has(&scr, lay.footer_y, "(H)elp"));
        CHECK(cell_is(&scr, 0U, lay.header_sep_y, "\xE2\x94\x9C", 1U) && cell_is(&scr, cols - 1U, lay.header_sep_y, "\xE2\x94\xA4", 1U));
        CHECK(cell_is(&scr, lay.divider_x, 0U, "\xE2\x94\xAC", 1U) && cell_is(&scr, lay.divider_x, lay.header_sep_y, "\xE2\x94\xBC", 1U));
        CHECK(cell_is(&scr, lay.divider_x, lay.footer_sep_y, "\xE2\x94\xB4", 1U) && cell_is(&scr, lay.divider_x, 2U, "\xE2\x94\x82", 1U));
        /* Nothing arrived yet: the left title and a loading note in each panel. */
        CHECK(row_has(&scr, lay.body_y, "Artists") && row_has(&scr, lay.body_y, "No items in local library."));
        /* The Now Playing line never leaves the right-hand column. */
        CHECK(cell_is(&scr, lay.divider_x, 2U, "\xE2\x94\x82", 1U) && cell_is(&scr, cols - 1U, 2U, "\xE2\x94\x82", 1U));
        CHECK(tui_screen_build_diff(&scr) == 0 && scr.out_len > 0U);
        tui_screen_free(&scr);
    }

    /* The wide footer only appears from 104 columns. */
    app_with_song(&app, 104U, 20U, false);
    CHECK(tui_screen_init(&scr, 104U, 20U) == 0);
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 18U, "Play/Pause(Space)") && row_has(&scr, 18U, "Rpt(T)") && row_has(&scr, 18U, "(Y)Sync"));
    tui_screen_free(&scr);
    app_with_song(&app, 80U, 24U, false);
    CHECK(tui_screen_init(&scr, 80U, 24U) == 0);
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 22U, "(Space)Play/Pause") && row_has(&scr, 22U, "(Q)uit"));

    /* The active section is highlighted (reverse + green) and only it. */
    CHECK(cell_at(&scr, 2U, 2U)->style.attr == TUI_ATTR_REVERSE && cell_at(&scr, 2U, 2U)->style.fg == TUI_COLOR_GREEN);
    CHECK(cell_at(&scr, 9U, 2U)->style.attr == TUI_ATTR_REVERSE); /* "(A)rtist" is 8 cells, from column 2 */
    CHECK(cell_at(&scr, 10U, 2U)->style.attr == TUI_ATTR_NONE && cell_at(&scr, 13U, 2U)->style.attr == TUI_ATTR_NONE);
    CHECK(cell_at(&scr, 2U, 1U)->style.attr == TUI_ATTR_NONE && cell_at(&scr, 2U, 3U)->style.attr == TUI_ATTR_NONE);
    app.section = TUI_SECTION_PLAYLISTS;
    tui_render(&app, &scr, 1000U);
    CHECK(cell_at(&scr, 2U, 2U)->style.attr == TUI_ATTR_NONE && cell_at(&scr, 13U, 2U)->style.attr == TUI_ATTR_REVERSE);
    CHECK(cell_at(&scr, 22U, 2U)->style.attr == TUI_ATTR_REVERSE && cell_at(&scr, 12U, 2U)->style.attr == TUI_ATTR_NONE);
    CHECK(row_has(&scr, 1U, "\xE2\x94\x82 Playlists"));
    app.section = TUI_SECTION_PODCASTS;
    tui_render(&app, &scr, 1000U);
    CHECK(cell_at(&scr, 2U, 3U)->style.attr == TUI_ATTR_REVERSE && cell_at(&scr, 10U, 3U)->style.attr == TUI_ATTR_REVERSE);
    CHECK(cell_at(&scr, 11U, 3U)->style.attr == TUI_ATTR_NONE);
    app.section = TUI_SECTION_RADIO;
    tui_render(&app, &scr, 1000U);
    CHECK(cell_at(&scr, 14U, 3U)->style.attr == TUI_ATTR_REVERSE && cell_at(&scr, 2U, 3U)->style.attr == TUI_ATTR_NONE);
    /* An open search highlights "(F)ind" and nothing else of the menu; the popup of G highlights "(G)o To:". */
    tui_search_open(&app.search);
    tui_render(&app, &scr, 1000U);
    CHECK(cell_at(&scr, 2U, 1U)->style.attr == TUI_ATTR_REVERSE && cell_at(&scr, 7U, 1U)->style.attr == TUI_ATTR_REVERSE);
    CHECK(cell_at(&scr, 8U, 1U)->style.attr == TUI_ATTR_NONE && cell_at(&scr, 11U, 1U)->style.attr == TUI_ATTR_NONE);
    CHECK(cell_at(&scr, 14U, 3U)->style.attr == TUI_ATTR_NONE && cell_at(&scr, 2U, 2U)->style.attr == TUI_ATTR_NONE);
    CHECK(row_has(&scr, 1U, "Search: [") && row_has(&scr, 5U, "Type a search and press Enter"));
    tui_search_close(&app.search);

    /* The panel that has the focus has the green title. */
    app.section = TUI_SECTION_ARTISTS;
    app.focus = TUI_FOCUS_LEFT;
    tui_render(&app, &scr, 1000U);
    CHECK(tui_layout_compute(80U, 24U, &lay));
    CHECK(cell_at(&scr, 2U, lay.body_y)->style.fg == TUI_COLOR_GREEN && (cell_at(&scr, 2U, lay.body_y)->style.attr & TUI_ATTR_BOLD) != 0U);
    app.focus = TUI_FOCUS_RIGHT;
    tui_render(&app, &scr, 1000U);
    CHECK(cell_at(&scr, 2U, lay.body_y)->style.fg == TUI_COLOR_DEFAULT && (cell_at(&scr, 2U, lay.body_y)->style.attr & TUI_ATTR_DIM) != 0U);

    /* Status messages in the third header row: toast first, then connection problems. */
    app.snap.connected = true;
    CHECK(!row_has(&scr, 3U, "disconnected"));
    app.snap.connected = false;
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 3U, "Soloist disconnected - reconnecting..."));
    app.snap.connected = true;
    app.snap.logged_in = false;
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 3U, "Soloist is not logged in") && !row_has(&scr, 3U, "disconnected"));
    tui_app_set_toast(&app, "boom \x1b[31m", 1000U);
    tui_render(&app, &scr, 1500U);
    CHECK(row_has(&scr, 3U, "boom ?[31m") && !row_has(&scr, 3U, "not logged in"));
    tui_render(&app, &scr, 1000U + TUI_TOAST_MS);
    CHECK(!row_has(&scr, 3U, "boom") && row_has(&scr, 3U, "not logged in"));

    /* The Help popup is drawn over the frame and scrolls. */
    app.help_open = true;
    app.help_scroll = 0U;
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 2U, "\xE2\x95\xAD") && row_has(&scr, 2U, " Help ") && row_has(&scr, 3U, "Sections"));
    CHECK(row_has(&scr, 20U, "scroll") && row_has(&scr, 20U, "Esc/H/F1 close"));
    CHECK(row_has(&scr, 21U, "\xE2\x95\xB0"));
    app.help_scroll = tui_app_help_max_scroll(&app);
    tui_render(&app, &scr, 1000U);
    CHECK(!row_has(&scr, 3U, "Sections") && row_has(&scr, 19U, "Quit"));
    app.help_scroll = 999U; /* an out-of-range value is clamped at draw time */
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 19U, "Quit"));
    tui_screen_free(&scr);

    /* Too small: a single notice, no frame. */
    app_with_song(&app, 50U, 12U, false);
    CHECK(tui_screen_init(&scr, 50U, 12U) == 0);
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 6U, "Terminal too small (min 60x16)") && cell_is_blank(&scr, 0U, 0U));
    CHECK(tui_screen_build_diff(&scr) == 0);
    tui_screen_free(&scr);
    CHECK(tui_screen_init(&scr, 59U, 40U) == 0);
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 20U, "Terminal too small (min 60x16)"));
    tui_screen_free(&scr);
    CHECK(tui_screen_init(&scr, 12U, 2U) == 0); /* narrower than the notice: clipped, never outside */
    tui_render(&app, &scr, 1000U);
    CHECK(tui_screen_build_diff(&scr) == 0);
    tui_screen_free(&scr);
    CHECK(tui_screen_init(&scr, 1U, 1U) == 0);
    tui_render(&app, &scr, 1000U);
    tui_screen_free(&scr);
}

static void test_tui_render_ascii(void)
{
    tui_app_t app;
    tui_screen_t scr;
    tui_layout_t lay;
    unsigned y;
    unsigned x;
    bool all_ascii = true;

    app_with_song(&app, 80U, 24U, true);
    app.help_open = true;
    CHECK(tui_screen_init(&scr, 80U, 24U) == 0);
    tui_render(&app, &scr, 1000U);
    for (y = 0U; y < scr.rows; ++y) {
        for (x = 0U; x < scr.cols; ++x) {
            all_ascii = all_ascii && cell_at(&scr, x, y)->utf8_len == 1U && (unsigned char)cell_at(&scr, x, y)->utf8[0] < 0x80U;
        }
    }
    CHECK(all_ascii && scr.ascii_borders);
    CHECK(cell_is(&scr, 0U, 0U, "+", 1U) && row_has(&scr, 2U, "+"));
    app.help_open = false;
    tui_render(&app, &scr, 1000U);
    CHECK(tui_layout_compute(80U, 24U, &lay));
    CHECK(row_has(&scr, 2U, " > | SHF:ON") && row_has(&scr, lay.footer_y, "(Y)Sync") && row_has(&scr, lay.footer_y, "(</>)Track"));
    app_set_state(&app, "paused", true, SOLOIST_REPEAT_CONTEXT);
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 2U, " || | SHF:ON"));
    tui_screen_free(&scr);

    /* UTF-8 mode on the same data really uses the glyphs. */
    app.ascii = false;
    CHECK(tui_screen_init(&scr, 80U, 24U) == 0);
    tui_render(&app, &scr, 1000U);
    CHECK(!scr.ascii_borders && row_has(&scr, 2U, "\xE2\x8F\xB8") && row_has(&scr, lay.footer_y, "(Space)Play/Pause"));
    tui_screen_free(&scr);
}

/* ---------------------------------------------------- the Soloist worker thread */

typedef struct {
    spotic_socket_t listener;
    platform_mutex_t mutex;
    int max_connections;
    int connections;
    bool stop;
    bool drop_now;       /* close the current connection */
    bool refuse_shuffle; /* answer set_shuffle with an `error` event */
    bool refuse_repeat_track; /* answer set_repeat_track with an `error` event */
    bool mute_repeat_track;   /* never answer set_repeat_track */
    bool unauthenticated;
    bool push_auth;      /* send a logged-in auth_state spontaneously */
    bool shuffle;        /* what the fake Soloist reports in options_changed */
    char repeat[12];
    char received[24][128];
    int received_count;
} wk_srv_t;

#define WK_STATE_A                                                                                            \
    "{\"type\":\"playback_state\",\"status\":\"paused\","                                                       \
    "\"item\":{\"uri\":\"spotify:track:2JRo0gjbX4GrCqBYdRohoo\",\"entity_type\":\"track\","                       \
    "\"decorations\":{\"identity\":{\"name\":\"Song A\"},\"playback\":{\"duration_ms\":200000}}},"              \
    "\"position\":{\"position_ms\":1000,\"timestamp_ms\":0,\"speed\":0.0},\"volume\":50,\"is_active\":true,"    \
    "\"options\":{\"shuffle\":false,\"repeat\":\"off\"}}"

#define WK_TRACK_B                                                                                            \
    "{\"type\":\"track_changed\",\"item\":{\"uri\":\"spotify:track:4cOdK2wGLETKBW3PvgPWqT\","                    \
    "\"entity_type\":\"track\",\"decorations\":{\"identity\":{\"name\":\"Song B\"},"                            \
    "\"playback\":{\"duration_ms\":180000}}}}"

/** Sends one unmasked server text frame of any length up to 64 KiB. */
static void wk_send(spotic_socket_t conn, const char *payload)
{
    uint8_t frame[1024];
    const size_t len = strlen(payload);
    size_t head;

    frame[0] = 0x81U;
    if (len < 126U) {
        frame[1] = (uint8_t)len;
        head = 2U;
    } else {
        frame[1] = 126U;
        frame[2] = (uint8_t)(len >> 8);
        frame[3] = (uint8_t)(len & 0xFFU);
        head = 4U;
    }
    memcpy(frame + head, payload, len);
    (void)platform_tcp_send_all(conn, frame, head + len);
}

static void wk_send_ack(spotic_socket_t conn, const char *command)
{
    char text[96];

    snprintf(text, sizeof(text), "{\"type\":\"command_result\",\"command\":\"%s\"}", command);
    wk_send(conn, text);
}

/** options_changed with the fake Soloist's current shuffle and repeat (the state a real one keeps). */
static void wk_send_options(wk_srv_t *s, spotic_socket_t conn)
{
    char text[160];

    platform_mutex_lock(&s->mutex);
    snprintf(text, sizeof(text), "{\"type\":\"options_changed\",\"options\":{\"shuffle\":%s,\"repeat\":\"%s\"}}",
             s->shuffle ? "true" : "false", s->repeat);
    platform_mutex_unlock(&s->mutex);
    wk_send(conn, text);
}

static void wk_send_auth(spotic_socket_t conn, bool logged_in)
{
    wk_send(conn, logged_in ? "{\"type\":\"auth_state\",\"logged_in\":true,\"is_active\":true,\"device_name\":\"worker-test\"}"
                            : "{\"type\":\"auth_state\",\"logged_in\":false,\"is_active\":false,\"device_name\":\"worker-test\"}");
}

static void wk_serve(wk_srv_t *s, spotic_socket_t conn)
{
    bool logged_in;

    platform_mutex_lock(&s->mutex);
    logged_in = !s->unauthenticated;
    platform_mutex_unlock(&s->mutex);
    wk_send_auth(conn, logged_in);

    for (;;) {
        bool stop;
        bool drop;
        bool refuse;
        bool refuse_repeat;
        bool mute_repeat;
        bool push;
        char text[160];

        platform_mutex_lock(&s->mutex);
        stop = s->stop;
        drop = s->drop_now;
        refuse = s->refuse_shuffle;
        refuse_repeat = s->refuse_repeat_track;
        mute_repeat = s->mute_repeat_track;
        push = s->push_auth;
        s->drop_now = false;
        s->push_auth = false;
        platform_mutex_unlock(&s->mutex);
        if (stop || drop) {
            return;
        }
        if (push) {
            wk_send_auth(conn, true);
        }
        if (platform_tcp_wait_readable(conn, 30U) != 1) {
            continue;
        }
        if (!ws_srv_read_text(conn, text, sizeof(text))) {
            return; /* the client closed */
        }
        platform_mutex_lock(&s->mutex);
        if (s->received_count < 24) {
            snprintf(s->received[s->received_count++], sizeof(s->received[0]), "%s", text);
        }
        logged_in = !s->unauthenticated;
        /* Read again now that the command is here: the flags taken before the wait may be stale (the test sets
         * one and posts the command right after, while this loop is still in its 30 ms wait). */
        refuse = s->refuse_shuffle;
        refuse_repeat = s->refuse_repeat_track;
        mute_repeat = s->mute_repeat_track;
        platform_mutex_unlock(&s->mutex);

        if (strstr(text, "\"get_auth_state\"") != NULL) {
            wk_send_auth(conn, logged_in);
        } else if (strstr(text, "\"get_state\"") != NULL) {
            wk_send(conn, WK_STATE_A);
        } else if (strstr(text, "\"skip_next\"") != NULL) {
            wk_send_ack(conn, "skip_next");
            wk_send(conn, WK_TRACK_B);
        } else if (strstr(text, "\"play\"") != NULL) {
            wk_send_ack(conn, "play");
            wk_send(conn, "{\"type\":\"playback_changed\",\"status\":\"playing\"}");
        } else if (strstr(text, "\"pause\"") != NULL) {
            wk_send_ack(conn, "pause");
            wk_send(conn, "{\"type\":\"playback_changed\",\"status\":\"paused\"}");
        } else if (strstr(text, "\"set_shuffle\"") != NULL) {
            if (refuse) {
                wk_send(conn, "{\"type\":\"error\",\"message\":\"shuffle refused for the test\"}");
            } else {
                platform_mutex_lock(&s->mutex);
                s->shuffle = strstr(text, "true") != NULL;
                platform_mutex_unlock(&s->mutex);
                wk_send_ack(conn, "set_shuffle");
                wk_send_options(s, conn);
            }
        } else if (strstr(text, "\"set_repeat_track\"") != NULL || strstr(text, "\"set_repeat_context\"") != NULL) {
            const bool is_track = strstr(text, "\"set_repeat_track\"") != NULL;
            const bool enabled = strstr(text, "true") != NULL;
            const char *mine = is_track ? "track" : "context";

            if (is_track && mute_repeat) {
                continue;
            }
            if (is_track && refuse_repeat) {
                wk_send(conn, "{\"type\":\"error\",\"message\":\"repeat refused for the test\"}");
                continue;
            }
            platform_mutex_lock(&s->mutex);
            if (enabled) {
                snprintf(s->repeat, sizeof(s->repeat), "%s", mine);
            } else if (strcmp(s->repeat, mine) == 0) {
                snprintf(s->repeat, sizeof(s->repeat), "%s", "off");
            }
            platform_mutex_unlock(&s->mutex);
            wk_send_ack(conn, is_track ? "set_repeat_track" : "set_repeat_context");
            wk_send_options(s, conn);
        }
    }
}

static void wk_thread(void *arg)
{
    wk_srv_t *s = (wk_srv_t *)arg;

    for (;;) {
        spotic_socket_t conn = SPOTIC_INVALID_SOCKET;
        bool done;
        int rc;

        platform_mutex_lock(&s->mutex);
        done = s->stop || s->connections >= s->max_connections;
        platform_mutex_unlock(&s->mutex);
        if (done) {
            return;
        }
        rc = platform_tcp_accept(s->listener, 100U, 3000U, &conn);
        if (rc == 1) {
            continue;
        }
        if (rc != 0) {
            return;
        }
        platform_mutex_lock(&s->mutex);
        ++s->connections;
        s->shuffle = false;
        snprintf(s->repeat, sizeof(s->repeat), "%s", "off");
        platform_mutex_unlock(&s->mutex);
        if (ws_srv_handshake(conn)) {
            wk_serve(s, conn);
        }
        platform_tcp_close(&conn);
    }
}

typedef bool (*wk_pred_t)(const tui_soloist_snapshot_t *snap);

static bool wk_wait(tui_soloist_t *w, wk_pred_t pred, tui_soloist_snapshot_t *out)
{
    const uint64_t deadline = platform_now_ms() + 8000U;

    for (;;) {
        tui_soloist_snapshot(w, out);
        if (pred(out)) {
            return true;
        }
        if (platform_now_ms() >= deadline) {
            return false;
        }
        platform_sleep_ms(15U);
    }
}

static bool wk_is_song_a(const tui_soloist_snapshot_t *s) { return s->connected && strcmp(s->playback.title, "Song A") == 0; }
static bool wk_is_song_b(const tui_soloist_snapshot_t *s) { return strcmp(s->playback.title, "Song B") == 0; }
static bool wk_is_shuffle(const tui_soloist_snapshot_t *s) { return s->playback.shuffle; }
static bool wk_is_repeat_context(const tui_soloist_snapshot_t *s) { return s->playback.repeat == SOLOIST_REPEAT_CONTEXT; }
static bool wk_is_repeat_track(const tui_soloist_snapshot_t *s) { return s->playback.repeat == SOLOIST_REPEAT_TRACK; }
static bool wk_is_playing(const tui_soloist_snapshot_t *s) { return strcmp(s->playback.status, "playing") == 0; }
static bool wk_has_error(const tui_soloist_snapshot_t *s) { return s->error_seq >= 1U; }
static bool wk_is_logged_in(const tui_soloist_snapshot_t *s) { return s->connected && s->logged_in; }
static bool wk_is_connected_logged_out(const tui_soloist_snapshot_t *s) { return s->connected && !s->logged_in && s->error_seq >= 1U; }

static int wk_index_of(wk_srv_t *s, const char *needle, int from)
{
    int i;
    int found = -1;

    platform_mutex_lock(&s->mutex);
    for (i = from; i < s->received_count && found < 0; ++i) {
        if (strstr(s->received[i], needle) != NULL) {
            found = i;
        }
    }
    platform_mutex_unlock(&s->mutex);
    return found;
}

/** Waits until the fake Soloist has received a frame containing `needle`. */
static bool wk_wait_received(wk_srv_t *s, const char *needle)
{
    const uint64_t deadline = platform_now_ms() + 8000U;

    while (wk_index_of(s, needle, 0) < 0) {
        if (platform_now_ms() >= deadline) {
            return false;
        }
        platform_sleep_ms(15U);
    }
    return true;
}

static tui_scmd_t wk_cmd(tui_scmd_kind_t kind)
{
    tui_scmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = kind;
    return cmd;
}

static bool wk_start_server(wk_srv_t *srv, platform_thread_t *thread, uint16_t *port, int max_connections)
{
    uint16_t candidate;

    memset(srv, 0, sizeof(*srv));
    srv->listener = SPOTIC_INVALID_SOCKET;
    srv->max_connections = max_connections;
    if (platform_mutex_init(&srv->mutex) != 0) {
        return false;
    }
    for (candidate = 47500U; candidate < 47560U; ++candidate) {
        if (platform_tcp_listen_loopback(candidate, &srv->listener) == 0) {
            *port = candidate;
            return platform_thread_create(thread, wk_thread, srv) == 0;
        }
    }
    return false;
}

static void wk_stop_server(wk_srv_t *srv, platform_thread_t *thread)
{
    platform_mutex_lock(&srv->mutex);
    srv->stop = true;
    platform_mutex_unlock(&srv->mutex);
    (void)platform_thread_join(thread);
    platform_tcp_close(&srv->listener);
    platform_mutex_destroy(&srv->mutex);
}

static void test_tui_soloist_worker(void)
{
    wk_srv_t srv;
    platform_thread_t thread;
    tui_soloist_t worker;
    tui_soloist_config_t config;
    tui_soloist_snapshot_t snap;
    tui_scmd_t cmd;
    uint16_t port = 0U;
    uint64_t version_before;
    uint64_t stop_started;
    int first;
    int second;

    CHECK(platform_net_init() == 0);
    CHECK(wk_start_server(&srv, &thread, &port, 2));
    memset(&config, 0, sizeof(config));
    snprintf(config.endpoint.addr, sizeof(config.endpoint.addr), "%s", "127.0.0.1");
    config.endpoint.port = port;
    config.timeout_ms = 2000U;

    /* Nothing runs before the start: posting is refused and a snapshot is empty. */
    memset(&worker, 0, sizeof(worker));
    cmd = wk_cmd(TUI_SCMD_PAUSE);
    CHECK(tui_soloist_post(&worker, &cmd) == -1);
    tui_soloist_stop(&worker); /* safe on a worker that never started */

    CHECK(tui_soloist_start(&worker, &config) == 0);

    /* Connects, reads the login and asks for the state by itself. */
    CHECK(wk_wait(&worker, wk_is_song_a, &snap));
    CHECK(snap.connected && snap.logged_in && snap.version > 0U);
    CHECK_STR(snap.playback.status, "paused");
    CHECK(snap.playback.duration_ms == 200000U && !snap.playback.shuffle && snap.playback.repeat == SOLOIST_REPEAT_OFF);
    CHECK(wk_index_of(&srv, "\"get_state\"", 0) >= 0);
    CHECK(tui_soloist_post(&worker, &(tui_scmd_t){.kind = (tui_scmd_kind_t)99}) == -1); /* an unknown kind */

    /* Commands travel to Soloist, events come back into the snapshot. */
    cmd = wk_cmd(TUI_SCMD_SKIP_NEXT);
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    CHECK(wk_wait(&worker, wk_is_song_b, &snap));
    CHECK(snap.playback.duration_ms == 180000U && snap.error_seq == 0U);
    CHECK(wk_index_of(&srv, "{\"type\":\"command\",\"command\":\"skip_next\"}", 0) >= 0);

    cmd = wk_cmd(TUI_SCMD_PLAY_RESUME);
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    CHECK(wk_wait(&worker, wk_is_playing, &snap));
    CHECK(wk_index_of(&srv, "{\"type\":\"command\",\"command\":\"play\"}", 0) >= 0);
    cmd = wk_cmd(TUI_SCMD_SKIP_PREV);
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    cmd = wk_cmd(TUI_SCMD_PAUSE);
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    cmd = wk_cmd(TUI_SCMD_GET_STATE);
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    CHECK(wk_wait(&worker, wk_is_song_a, &snap)); /* the snapshot reply is applied */
    first = wk_index_of(&srv, "\"skip_prev\"", 0);
    second = wk_index_of(&srv, "\"pause\"", 0);
    CHECK(first >= 0 && second > first); /* queue order is preserved */

    cmd = wk_cmd(TUI_SCMD_PLAY_URI);
    snprintf(cmd.uri, sizeof(cmd.uri), "%s", "spotify:album:4aawyAB9vmqN3uQ7FjRGTy");
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    CHECK(wk_wait_received(&srv, "\"play\",\"uri\":\"spotify:album:4aawyAB9vmqN3uQ7FjRGTy\""));

    /* An invalid URI never reaches the wire: it becomes an error shown to the user. */
    cmd = wk_cmd(TUI_SCMD_PLAY_URI);
    snprintf(cmd.uri, sizeof(cmd.uri), "%s", "https://example.com/x\"}");
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    CHECK(wk_wait(&worker, wk_has_error, &snap));
    CHECK(strstr(snap.last_error, "invalid") != NULL);
    CHECK(wk_index_of(&srv, "example.com", 0) < 0);
    /* A URI without a terminator inside its buffer is refused before it is queued. */
    cmd = wk_cmd(TUI_SCMD_PLAY_URI);
    memset(cmd.uri, 'a', sizeof(cmd.uri));
    CHECK(tui_soloist_post(&worker, &cmd) == -1);

    /* Shuffle on, then repeat: the two-step sequence goes out in order, each step acknowledged. */
    cmd = wk_cmd(TUI_SCMD_SET_SHUFFLE);
    cmd.enabled = true;
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    CHECK(wk_wait(&worker, wk_is_shuffle, &snap));
    CHECK(wk_index_of(&srv, "\"set_shuffle\",\"enabled\":true", 0) >= 0);

    cmd = wk_cmd(TUI_SCMD_SET_REPEAT);
    cmd.repeat = SOLOIST_REPEAT_CONTEXT;
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    CHECK(wk_wait(&worker, wk_is_repeat_context, &snap));
    first = wk_index_of(&srv, "\"set_repeat_track\",\"enabled\":false", 0);
    second = wk_index_of(&srv, "\"set_repeat_context\",\"enabled\":true", 0);
    CHECK(first >= 0 && second > first);
    CHECK(snap.playback.shuffle); /* events that arrived while waiting for the acknowledgement were not lost */

    cmd = wk_cmd(TUI_SCMD_SET_REPEAT);
    cmd.repeat = SOLOIST_REPEAT_TRACK;
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    CHECK(wk_wait(&worker, wk_is_repeat_track, &snap));
    first = wk_index_of(&srv, "\"set_repeat_context\",\"enabled\":false", second);
    second = wk_index_of(&srv, "\"set_repeat_track\",\"enabled\":true", first);
    CHECK(first >= 0 && second > first);

    /* The first repeat command is refused: the second one must not be sent (the sequence stops there). */
    platform_mutex_lock(&srv.mutex);
    srv.refuse_repeat_track = true;
    platform_mutex_unlock(&srv.mutex);
    tui_soloist_snapshot(&worker, &snap);
    first = (int)snap.error_seq;
    second = wk_index_of(&srv, "\"set_repeat_context\",\"enabled\":false", 0); /* sent by the earlier requests */
    cmd = wk_cmd(TUI_SCMD_SET_REPEAT);
    cmd.repeat = SOLOIST_REPEAT_OFF; /* off = track false, then context false */
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    {
        const uint64_t deadline = platform_now_ms() + 8000U;

        do {
            platform_sleep_ms(15U);
            tui_soloist_snapshot(&worker, &snap);
        } while ((int)snap.error_seq == first && platform_now_ms() < deadline);
    }
    CHECK((int)snap.error_seq == first + 1 && strcmp(snap.last_error, "repeat refused for the test") == 0);
    platform_sleep_ms(200U); /* a wrongly sent second command would have arrived by now */
    CHECK(snap.playback.repeat == SOLOIST_REPEAT_TRACK);
    {
        int refused_at = wk_index_of(&srv, "\"set_repeat_track\",\"enabled\":false", 0);
        int last_refused = refused_at;

        while (refused_at >= 0) { /* the last track-false frame is the refused one */
            last_refused = refused_at;
            refused_at = wk_index_of(&srv, "\"set_repeat_track\",\"enabled\":false", last_refused + 1);
        }
        CHECK(last_refused > second);
        CHECK(wk_index_of(&srv, "\"set_repeat_context\",\"enabled\":false", last_refused + 1) < 0);
    }
    platform_mutex_lock(&srv.mutex);
    srv.refuse_repeat_track = false;
    platform_mutex_unlock(&srv.mutex);

    /* Soloist refuses a command: the text reaches the snapshot, a new error is a new sequence number. */
    platform_mutex_lock(&srv.mutex);
    srv.refuse_shuffle = true;
    platform_mutex_unlock(&srv.mutex);
    tui_soloist_snapshot(&worker, &snap);
    version_before = snap.version;
    first = (int)snap.error_seq;
    cmd = wk_cmd(TUI_SCMD_SET_SHUFFLE);
    cmd.enabled = false;
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    {
        const uint64_t deadline = platform_now_ms() + 8000U;

        do {
            platform_sleep_ms(15U);
            tui_soloist_snapshot(&worker, &snap);
        } while ((int)snap.error_seq == first && platform_now_ms() < deadline);
    }
    CHECK((int)snap.error_seq == first + 1 && strcmp(snap.last_error, "shuffle refused for the test") == 0);
    CHECK(snap.version > version_before && snap.connected && snap.playback.shuffle); /* nothing else changed */

    /* The socket drops: the worker reconnects by itself, asks for the state again and keeps working. */
    platform_mutex_lock(&srv.mutex);
    srv.drop_now = true;
    srv.refuse_shuffle = false;
    platform_mutex_unlock(&srv.mutex);
    {
        const uint64_t deadline = platform_now_ms() + 10000U;
        int connections;

        do {
            platform_sleep_ms(20U);
            platform_mutex_lock(&srv.mutex);
            connections = srv.connections;
            platform_mutex_unlock(&srv.mutex);
        } while (connections < 2 && platform_now_ms() < deadline);
        CHECK(connections == 2);
    }
    CHECK(wk_wait(&worker, wk_is_logged_in, &snap));
    cmd = wk_cmd(TUI_SCMD_SKIP_NEXT);
    {
        const uint64_t deadline = platform_now_ms() + 8000U;

        while (tui_soloist_post(&worker, &cmd) != 0 && platform_now_ms() < deadline) {
            platform_sleep_ms(15U); /* refused while the session is still being re-opened */
        }
    }
    CHECK(wk_wait(&worker, wk_is_song_b, &snap));

    /* Stopping is prompt and repeatable; posting afterwards is refused. */
    stop_started = platform_now_ms();
    tui_soloist_stop(&worker);
    CHECK(platform_now_ms() - stop_started < 3000U);
    tui_soloist_stop(&worker);
    cmd = wk_cmd(TUI_SCMD_PAUSE);
    CHECK(tui_soloist_post(&worker, &cmd) == -1);

    wk_stop_server(&srv, &thread);
    platform_net_cleanup();
}

/* With a data directory the worker follows ws.addr / ws.port on every (re)connect: a daemon restarted on another
 * port is found again. The configured endpoint is only the fallback. */
static void test_tui_soloist_worker_follows_discovery_files(void)
{
    wk_srv_t srv;
    platform_thread_t thread;
    tui_soloist_t worker;
    tui_soloist_config_t config;
    tui_soloist_snapshot_t snap;
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    char dir[512];
    char file[512];
    char port_text[16];
    uint16_t port = 0U;

    CHECK(platform_net_init() == 0);
    CHECK(wk_start_server(&srv, &thread, &port, 1));
    make_path(dir, sizeof(dir), root, "worker-discovery");
    CHECK(platform_ensure_dir(dir) == 0);
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)port);
    make_path(file, sizeof(file), dir, "ws.addr");
    CHECK(write_file(file, "127.0.0.1\n"));
    make_path(file, sizeof(file), dir, "ws.port");
    CHECK(write_file(file, port_text));

    memset(&config, 0, sizeof(config));
    snprintf(config.endpoint.addr, sizeof(config.endpoint.addr), "%s", "127.0.0.1");
    config.endpoint.port = 1U; /* wrong on purpose: only the files lead to the server */
    config.timeout_ms = 2000U;
    snprintf(config.data_dir, sizeof(config.data_dir), "%s", dir);
    CHECK(tui_soloist_start(&worker, &config) == 0);
    CHECK(wk_wait(&worker, wk_is_song_a, &snap));
    tui_soloist_stop(&worker);
    wk_stop_server(&srv, &thread);

    (void)remove(file);
    make_path(file, sizeof(file), dir, "ws.addr");
    (void)remove(file);
    (void)TEST_RMDIR(dir);
    platform_net_cleanup();
}

static void test_tui_soloist_worker_unreachable_and_unpaired(void)
{
    wk_srv_t srv;
    platform_thread_t thread;
    tui_soloist_t worker;
    tui_soloist_config_t config;
    tui_soloist_snapshot_t snap;
    tui_scmd_t cmd;
    uint16_t port = 0U;
    uint64_t started;

    CHECK(platform_net_init() == 0);

    /* Nobody listens: the worker keeps trying quietly and stops promptly. */
    memset(&config, 0, sizeof(config));
    snprintf(config.endpoint.addr, sizeof(config.endpoint.addr), "%s", "127.0.0.1");
    config.endpoint.port = 1U;
    config.timeout_ms = 500U;
    CHECK(tui_soloist_start(&worker, &config) == 0);
    platform_sleep_ms(300U);
    tui_soloist_snapshot(&worker, &snap);
    CHECK(!snap.connected && !snap.logged_in && snap.playback.title[0] == '\0');
    cmd = wk_cmd(TUI_SCMD_PAUSE);
    CHECK(tui_soloist_post(&worker, &cmd) == -1); /* a command for a dead session would be stale */
    started = platform_now_ms();
    tui_soloist_stop(&worker);
    CHECK(platform_now_ms() - started < 3000U);

    /* A Soloist that is not logged in: connected, flagged, error shown; it recovers when the login arrives. */
    CHECK(wk_start_server(&srv, &thread, &port, 1));
    platform_mutex_lock(&srv.mutex);
    srv.unauthenticated = true;
    platform_mutex_unlock(&srv.mutex);
    config.endpoint.port = port;
    config.timeout_ms = 2000U;
    CHECK(tui_soloist_start(&worker, &config) == 0);
    CHECK(wk_wait(&worker, wk_is_connected_logged_out, &snap));
    CHECK_STR(snap.last_error, "Soloist is not logged in");
    CHECK(snap.playback.title[0] == '\0');
    platform_mutex_lock(&srv.mutex);
    srv.unauthenticated = false;
    srv.push_auth = true;
    platform_mutex_unlock(&srv.mutex);
    CHECK(wk_wait(&worker, wk_is_song_a, &snap) && snap.logged_in); /* auth_state -> get_state -> snapshot */
    tui_soloist_stop(&worker);
    wk_stop_server(&srv, &thread);
    platform_net_cleanup();
}

/* Soloist never answers the first repeat command: after the acknowledgement timeout the user is told, the second
 * command is never sent and the session is opened again (a silent Soloist is treated as a broken connection). */
static void test_tui_soloist_worker_repeat_without_answer(void)
{
    wk_srv_t srv;
    platform_thread_t thread;
    tui_soloist_t worker;
    tui_soloist_config_t config;
    tui_soloist_snapshot_t snap;
    tui_scmd_t cmd;
    uint16_t port = 0U;
    int connections = 0;

    CHECK(platform_net_init() == 0);
    CHECK(wk_start_server(&srv, &thread, &port, 2));
    platform_mutex_lock(&srv.mutex);
    srv.mute_repeat_track = true;
    platform_mutex_unlock(&srv.mutex);
    memset(&config, 0, sizeof(config));
    snprintf(config.endpoint.addr, sizeof(config.endpoint.addr), "%s", "127.0.0.1");
    config.endpoint.port = port;
    config.timeout_ms = 2000U;
    CHECK(tui_soloist_start(&worker, &config) == 0);
    CHECK(wk_wait(&worker, wk_is_song_a, &snap));

    cmd = wk_cmd(TUI_SCMD_SET_REPEAT);
    cmd.repeat = SOLOIST_REPEAT_CONTEXT; /* track false (never answered), then context true */
    CHECK(tui_soloist_post(&worker, &cmd) == 0);
    CHECK(wk_wait(&worker, wk_has_error, &snap));
    CHECK(strstr(snap.last_error, "did not answer") != NULL);
    {
        const uint64_t deadline = platform_now_ms() + 10000U;

        do {
            platform_sleep_ms(20U);
            platform_mutex_lock(&srv.mutex);
            connections = srv.connections;
            platform_mutex_unlock(&srv.mutex);
        } while (connections < 2 && platform_now_ms() < deadline);
    }
    CHECK(connections == 2);
    CHECK(wk_wait(&worker, wk_is_logged_in, &snap));
    CHECK(wk_index_of(&srv, "\"set_repeat_track\",\"enabled\":false", 0) >= 0);
    CHECK(wk_index_of(&srv, "\"set_repeat_context\"", 0) < 0);
    tui_soloist_stop(&worker);
    wk_stop_server(&srv, &thread);
    platform_net_cleanup();
}

static void run_iteration_4_2_tests(void)
{
    test_tui_repeat_plan_and_ascii_mode();
    test_tui_key_map();
    test_tui_help_popup();
    test_tui_app_sync_and_tick();
    test_tui_layout_text_and_now_playing();
    test_tui_render();
    test_tui_render_ascii();
    test_tui_soloist_worker();
    test_tui_soloist_worker_follows_discovery_files();
    test_tui_soloist_worker_unreachable_and_unpaired();
    test_tui_soloist_worker_repeat_without_answer();
}

/* ================================================================================================
 * Iteration 4.3: cache, views (navigation state machine), panels and the Web API worker
 * ================================================================================================ */

#define V43_URI_CAP 160U

static void v43_id(tui_web_kind_t kind, unsigned index, char *out, size_t cap)
{
    const char *prefix = "Ar";

    switch (kind) {
    case TUI_WEB_ARTIST_ALBUMS:
        prefix = "Al";
        break;
    case TUI_WEB_ALBUM_TRACKS:
    case TUI_WEB_PLAYLIST_ITEMS:
        prefix = "Tr";
        break;
    case TUI_WEB_PLAYLISTS:
        prefix = "Pl";
        break;
    case TUI_WEB_SHOWS:
        prefix = "Sh";
        break;
    case TUI_WEB_SHOW_EPISODES:
        prefix = "Ep";
        break;
    case TUI_WEB_ARTISTS:
    case TUI_WEB_KIND_COUNT:
    default:
        break;
    }
    (void)snprintf(out, cap, "%s%020u", prefix, index);
}

/** 0: albums already in table order (default); 1: shuffled types and years (see v43_item()). */
static unsigned v43_album_mode;

/** Writes item `i` of a generated list of `kind` into `out` (one element). */
static void v43_item(tui_web_kind_t kind, void *out, unsigned i)
{
    char id[SPOTIFY_ID_CAP];

    v43_id(kind, i, id, sizeof(id));
    switch (kind) {
    case TUI_WEB_ARTISTS: {
        spotify_artist_t *a = (spotify_artist_t *)out;

        memset(a, 0, sizeof(*a));
        (void)snprintf(a->id, sizeof(a->id), "%s", id);
        (void)snprintf(a->uri, sizeof(a->uri), "spotify:artist:%s", id);
        (void)snprintf(a->name, sizeof(a->name), "Artist %u", i);
        if (i % 2U == 0U) {
            (void)snprintf(a->genres, sizeof(a->genres), "%s", "rock, pop");
        }
        break;
    }
    case TUI_WEB_ARTIST_ALBUMS: {
        spotify_album_t *a = (spotify_album_t *)out;

        memset(a, 0, sizeof(*a));
        (void)snprintf(a->id, sizeof(a->id), "%s", id);
        (void)snprintf(a->uri, sizeof(a->uri), "spotify:album:%s", id);
        (void)snprintf(a->name, sizeof(a->name), "Album %u", i);
        if (v43_album_mode == 0U) {
            /* Already in the order of the table (every album is an "album", newer first): the list does not move
             * when its series completes, so the tests may keep naming the albums by their position. */
            (void)snprintf(a->release_date, sizeof(a->release_date), "%04u-01-01", 3000U - i);
            (void)snprintf(a->album_type, sizeof(a->album_type), "%s", "album");
        } else { /* shuffled: the years go up and the types cycle */
            (void)snprintf(a->release_date, sizeof(a->release_date), "20%02u-01-01", 10U + i % 15U);
            (void)snprintf(a->album_type, sizeof(a->album_type), "%s",
                           (i % 3U == 0U) ? "album" : ((i % 3U == 1U) ? "single" : "compilation"));
        }
        a->total_tracks = 8U + i;
        break;
    }
    case TUI_WEB_ALBUM_TRACKS: {
        spotify_track_t *t = (spotify_track_t *)out;

        memset(t, 0, sizeof(*t));
        (void)snprintf(t->id, sizeof(t->id), "%s", id);
        (void)snprintf(t->uri, sizeof(t->uri), "spotify:track:%s", id);
        (void)snprintf(t->name, sizeof(t->name), "Track %u", i);
        t->duration_ms = 200000U + i * 1000U;
        break;
    }
    case TUI_WEB_PLAYLISTS: {
        spotify_playlist_t *p = (spotify_playlist_t *)out;

        memset(p, 0, sizeof(*p));
        (void)snprintf(p->id, sizeof(p->id), "%s", id);
        (void)snprintf(p->uri, sizeof(p->uri), "spotify:playlist:%s", id);
        (void)snprintf(p->name, sizeof(p->name), "Playlist %u", i);
        p->items_restricted = (i % 3U == 2U); /* not owned: the items are hidden, as in Development Mode */
        (void)snprintf(p->owner, sizeof(p->owner), "%s", p->items_restricted ? "Spotify" : "Me");
        break;
    }
    case TUI_WEB_PLAYLIST_ITEMS: {
        spotify_playlist_item_t *e = (spotify_playlist_item_t *)out;

        memset(e, 0, sizeof(*e));
        (void)snprintf(e->item_type, sizeof(e->item_type), "%s", "track");
        if (i == 0U) { /* a local file has neither id nor uri */
            e->is_local = true;
            (void)snprintf(e->name, sizeof(e->name), "%s", "Local song");
        } else {
            (void)snprintf(e->id, sizeof(e->id), "%s", id);
            (void)snprintf(e->uri, sizeof(e->uri), "spotify:track:%s", id);
            (void)snprintf(e->name, sizeof(e->name), "Song %u", i);
            (void)snprintf(e->subtitle, sizeof(e->subtitle), "Band %u", i);
        }
        e->duration_ms = 180000U + i * 1000U;
        break;
    }
    case TUI_WEB_SHOWS: {
        spotify_show_t *s = (spotify_show_t *)out;

        memset(s, 0, sizeof(*s));
        (void)snprintf(s->id, sizeof(s->id), "%s", id);
        (void)snprintf(s->uri, sizeof(s->uri), "spotify:show:%s", id);
        (void)snprintf(s->name, sizeof(s->name), "Show %u", i);
        (void)snprintf(s->description, sizeof(s->description), "%s",
                       (i % 2U == 0U)
                           ? "A long description of the show that keeps going on and on, so that it needs several "
                             "lines at any width we draw it: more words, more words, more words, more words, "
                             "more words, more words and a few more."
                           : "Short text.");
        break;
    }
    case TUI_WEB_SHOW_EPISODES: {
        spotify_episode_t *e = (spotify_episode_t *)out;

        memset(e, 0, sizeof(*e));
        (void)snprintf(e->id, sizeof(e->id), "%s", id);
        (void)snprintf(e->uri, sizeof(e->uri), "spotify:episode:%s", id);
        (void)snprintf(e->name, sizeof(e->name), "Episode %u", i);
        (void)snprintf(e->release_date, sizeof(e->release_date), "2026-04-%02u", 1U + i % 28U);
        e->duration_ms = 1800000U;
        e->fully_played = (i % 2U == 0U);
        break;
    }
    case TUI_WEB_KIND_COUNT:
    default:
        break;
    }
}

/** Index in the outbox of the pending request for (kind, id), or -1. */
static int v43_find(const tui_views_t *v, tui_web_kind_t kind, const char *id)
{
    unsigned i;

    for (i = 0U; i < v->outbox_count; ++i) {
        if (v->outbox[i].kind == kind && strcmp(v->outbox[i].id, id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/** Removes the pending request for (kind, id) from the outbox. */
static bool v43_take(tui_views_t *v, tui_web_kind_t kind, const char *id, tui_web_request_t *out)
{
    const int at = v43_find(v, kind, id);

    if (at < 0) {
        return false;
    }
    *out = v->outbox[at];
    memmove(&v->outbox[at], &v->outbox[at + 1], (size_t)(v->outbox_count - (unsigned)at - 1U) * sizeof(v->outbox[0]));
    --v->outbox_count;
    return true;
}

/** Fills the page of `res` that matches `kind` (the union members share the info-then-items layout). */
static void v43_set_page(tui_web_result_t *res, const spotify_page_info_t *info, void *items)
{
    switch (res->kind) {
    case TUI_WEB_ARTISTS:
        res->page.artists.info = *info;
        res->page.artists.items = (spotify_artist_t *)items;
        break;
    case TUI_WEB_ARTIST_ALBUMS:
        res->page.albums.info = *info;
        res->page.albums.items = (spotify_album_t *)items;
        break;
    case TUI_WEB_ALBUM_TRACKS:
        res->page.tracks.info = *info;
        res->page.tracks.items = (spotify_track_t *)items;
        break;
    case TUI_WEB_PLAYLISTS:
        res->page.playlists.info = *info;
        res->page.playlists.items = (spotify_playlist_t *)items;
        break;
    case TUI_WEB_PLAYLIST_ITEMS:
        res->page.items.info = *info;
        res->page.items.items = (spotify_playlist_item_t *)items;
        break;
    case TUI_WEB_SHOWS:
        res->page.shows.info = *info;
        res->page.shows.items = (spotify_show_t *)items;
        break;
    case TUI_WEB_SHOW_EPISODES:
        res->page.episodes.info = *info;
        res->page.episodes.items = (spotify_episode_t *)items;
        break;
    case TUI_WEB_KIND_COUNT:
    default:
        break;
    }
}

/**
 * Puts generated items first .. first + n - 1 into the local library (the root lists are the library since
 * Iteration 5.1) and shows them, the way a finished sync does.
 */
static bool v43_feed_library(tui_app_t *app, tui_web_kind_t kind, unsigned first, unsigned n)
{
    unsigned i;

    for (i = 0U; i < n; ++i) {
        union {
            spotify_artist_t a;
            spotify_playlist_t p;
            spotify_show_t s;
        } item;

        v43_item(kind, &item, first + i);
        if ((kind == TUI_WEB_ARTISTS && library_store_add_artist(&app->library, &item.a) != 0) ||
            (kind == TUI_WEB_PLAYLISTS && library_store_add_playlist(&app->library, &item.p) != 0) ||
            (kind == TUI_WEB_SHOWS && library_store_add_podcast(&app->library, &item.s) != 0)) {
            return false;
        }
    }
    tui_views_load_library(&app->views, &app->library, app->now_ms);
    return true;
}

/** Answers the pending request of (kind, id) with items first .. first + n - 1 (the root lists: see above). */
/** The `total` every page of v43_feed() reports (a test that makes a list change sets another one for one page). */
#define V43_DEFAULT_TOTAL 10000U
static uint32_t g_v43_total = 0U;
static bool g_v43_has_total = true; /* false: the pages come without a `total` */

static bool v43_feed(tui_app_t *app, tui_web_kind_t kind, const char *id, unsigned first, unsigned n, bool has_next)
{
    tui_web_request_t req;
    tui_web_result_t res;
    spotify_page_info_t info;
    const size_t elem = tui_web_item_size(kind);
    unsigned char *items;
    unsigned i;
    bool applied;

    if ((kind == TUI_WEB_ARTISTS || kind == TUI_WEB_PLAYLISTS || kind == TUI_WEB_SHOWS) && id[0] == '\0') {
        return v43_feed_library(app, kind, first, n);
    }
    if (!v43_take(&app->views, kind, id, &req)) {
        return false;
    }
    items = (unsigned char *)calloc((n > 0U) ? n : 1U, elem);
    if (items == NULL) {
        return false;
    }
    for (i = 0U; i < n; ++i) {
        v43_item(kind, items + (size_t)i * elem, first + i);
    }
    memset(&info, 0, sizeof(info));
    info.count = n;
    info.fetched = n;
    info.has_next = has_next;
    info.next_offset = first + n;
    info.offset = req.offset;
    info.total = (g_v43_total != 0U) ? g_v43_total : V43_DEFAULT_TOTAL;
    info.has_total = g_v43_has_total;
    if (kind == TUI_WEB_ARTISTS && has_next) {
        v43_id(TUI_WEB_ARTISTS, first + n - 1U, info.next_after, sizeof(info.next_after));
    }
    memset(&res, 0, sizeof(res));
    res.request_id = req.request_id;
    res.kind = kind;
    (void)snprintf(res.id, sizeof(res.id), "%s", id);
    res.offset = req.offset;
    res.status = SPOTIFY_OK;
    v43_set_page(&res, &info, items);
    applied = tui_views_apply_result(&app->views, app->section, &res, app->now_ms);
    free(items);
    return applied;
}

/** Answers the pending request of (kind, id) with a failure. */
static bool v43_fail(tui_app_t *app, tui_web_kind_t kind, const char *id, spotify_status_t status, long http,
                     uint32_t retry_after, const char *message)
{
    tui_web_request_t req;
    tui_web_result_t res;

    if (!v43_take(&app->views, kind, id, &req)) {
        return false;
    }
    memset(&res, 0, sizeof(res));
    res.request_id = req.request_id;
    res.kind = kind;
    (void)snprintf(res.id, sizeof(res.id), "%s", id);
    res.status = status;
    res.http_status = http;
    res.retry_after_s = retry_after;
    (void)snprintf(res.error, sizeof(res.error), "%s", message);
    return tui_views_apply_result(&app->views, app->section, &res, app->now_ms);
}

/** Presses a key; returns true (and the URI) when it asked for playback. */
static bool v43_key(tui_app_t *app, tui_input_event_t ev, char *uri, size_t cap)
{
    tui_scmd_t cmd;
    const bool play = tui_app_handle_key(app, &ev, &cmd);

    if (play) {
        CHECK(cmd.kind == TUI_SCMD_PLAY_URI);
        (void)snprintf(uri, cap, "%s", cmd.uri);
    } else if (cap > 0U) {
        uri[0] = '\0';
    }
    return play;
}

static void v43_tap(tui_app_t *app, tui_key_kind_t kind)
{
    char uri[V43_URI_CAP];

    (void)v43_key(app, key_of(kind), uri, sizeof(uri));
}

static void v43_ch(tui_app_t *app, char c)
{
    char uri[V43_URI_CAP];

    (void)v43_key(app, key_char(c), uri, sizeof(uri));
}

/** Presses Enter and returns the URI to play ("" when nothing is played). */
static const char *v43_enter(tui_app_t *app)
{
    static char uri[V43_URI_CAP];

    (void)v43_key(app, key_of(TUI_KEY_ENTER), uri, sizeof(uri));
    return uri;
}

/** Enter must not ask for playback. */
static bool v43_enter_none(tui_app_t *app)
{
    return v43_enter(app)[0] == '\0';
}

static bool v43_uri_is(const char *uri, const char *prefix, tui_web_kind_t kind, unsigned index)
{
    char id[SPOTIFY_ID_CAP];
    char expected[V43_URI_CAP];

    v43_id(kind, index, id, sizeof(id));
    (void)snprintf(expected, sizeof(expected), "%s%s", prefix, id);
    return strcmp(uri, expected) == 0;
}

static bool any_row_has(const tui_screen_t *scr, const char *needle)
{
    unsigned y;

    for (y = 0U; y < scr->rows; ++y) {
        if (row_has(scr, y, needle)) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------------------------- cache */

static void test_v43_cache(void)
{
    tui_cache_t cache;
    tui_dataset_t *ds;
    char id[SPOTIFY_ID_CAP];
    char id_a[SPOTIFY_ID_CAP];
    char id_b[SPOTIFY_ID_CAP];
    unsigned i;
    spotify_artist_t *many;

    memset(&cache, 0, sizeof(cache));
    CHECK(tui_cache_create(&cache, TUI_WEB_ARTISTS, "", 0U) != NULL);
    CHECK(tui_cache_create(&cache, TUI_WEB_PLAYLISTS, "", 0U) != NULL);
    CHECK(tui_cache_create(&cache, TUI_WEB_SHOWS, "", 0U) != NULL);
    for (i = 0U; i < 40U; ++i) {
        v43_id(TUI_WEB_ALBUM_TRACKS, i, id, sizeof(id));
        CHECK(tui_cache_create(&cache, TUI_WEB_ALBUM_TRACKS, id, 0U) != NULL);
    }
    /* 32 detail lists plus the three root lists; the root lists are never pushed out. */
    CHECK(tui_cache_count(&cache) == TUI_CACHE_DETAIL_CAP + TUI_CACHE_ROOT_CAP);
    CHECK(tui_cache_peek(&cache, TUI_WEB_ARTISTS, "") != NULL && tui_cache_peek(&cache, TUI_WEB_PLAYLISTS, "") != NULL &&
          tui_cache_peek(&cache, TUI_WEB_SHOWS, "") != NULL);
    /* The oldest detail lists went first. */
    v43_id(TUI_WEB_ALBUM_TRACKS, 0U, id_a, sizeof(id_a));
    v43_id(TUI_WEB_ALBUM_TRACKS, 7U, id_b, sizeof(id_b));
    CHECK(tui_cache_peek(&cache, TUI_WEB_ALBUM_TRACKS, id_a) == NULL && tui_cache_peek(&cache, TUI_WEB_ALBUM_TRACKS, id_b) == NULL);
    v43_id(TUI_WEB_ALBUM_TRACKS, 8U, id_a, sizeof(id_a));
    v43_id(TUI_WEB_ALBUM_TRACKS, 39U, id_b, sizeof(id_b));
    CHECK(tui_cache_peek(&cache, TUI_WEB_ALBUM_TRACKS, id_a) != NULL && tui_cache_peek(&cache, TUI_WEB_ALBUM_TRACKS, id_b) != NULL);

    /* Using a list protects it: the next one to go is the oldest unused. */
    CHECK(tui_cache_get(&cache, TUI_WEB_ALBUM_TRACKS, id_a) != NULL);
    v43_id(TUI_WEB_ALBUM_TRACKS, 40U, id, sizeof(id));
    CHECK(tui_cache_create(&cache, TUI_WEB_ALBUM_TRACKS, id, 0U) != NULL);
    v43_id(TUI_WEB_ALBUM_TRACKS, 9U, id_b, sizeof(id_b));
    CHECK(tui_cache_peek(&cache, TUI_WEB_ALBUM_TRACKS, id_a) != NULL && tui_cache_peek(&cache, TUI_WEB_ALBUM_TRACKS, id_b) == NULL);

    /* The same key is replaced, never duplicated. */
    ds = tui_cache_peek(&cache, TUI_WEB_ALBUM_TRACKS, id_a);
    ds->state = TUI_DS_READY;
    CHECK(tui_cache_create(&cache, TUI_WEB_ALBUM_TRACKS, id_a, 5U) != NULL);
    CHECK(tui_cache_count(&cache) == TUI_CACHE_DETAIL_CAP + TUI_CACHE_ROOT_CAP);
    CHECK(tui_cache_peek(&cache, TUI_WEB_ALBUM_TRACKS, id_a)->state == TUI_DS_LOADING);
    CHECK(tui_cache_create(&cache, TUI_WEB_ALBUM_TRACKS, "an-id-that-is-far-too-long-for-a-spotify-identifier-0123456789012345678901234", 0U) == NULL);

    /* A list is fresh while loading, and for the TTL once ready; a failed one never is. */
    ds = tui_cache_peek(&cache, TUI_WEB_ALBUM_TRACKS, id_a);
    CHECK(tui_cache_fresh(ds, 123456789U)); /* LOADING */
    ds->state = TUI_DS_READY;
    ds->loaded_at_ms = 1000U;
    CHECK(tui_cache_fresh(ds, 1000U) && tui_cache_fresh(ds, 1000U + TEST_LIST_TTL_MS - 1U));
    CHECK(!tui_cache_fresh(ds, 1000U + TEST_LIST_TTL_MS) && !tui_cache_fresh(ds, 1000U + 10U * TEST_LIST_TTL_MS));
    CHECK(tui_cache_fresh(ds, 5U)); /* a clock that went backwards never expires anything */
    ds->state = TUI_DS_ERROR;
    CHECK(!tui_cache_fresh(ds, 1000U));
    /* A root list is the local library: fresh whatever its state and age. */
    ds = tui_cache_peek(&cache, TUI_WEB_ARTISTS, "");
    ds->state = TUI_DS_READY;
    ds->loaded_at_ms = 1000U;
    CHECK(tui_cache_fresh(ds, 1000U) && tui_cache_fresh(ds, 1000U + TEST_LIST_TTL_MS) &&
          tui_cache_fresh(ds, 1000U + 100U * TEST_LIST_TTL_MS));

    /* Appending grows the list and stops at TUI_LIST_MAX_ITEMS. */
    many = (spotify_artist_t *)calloc(1500U, sizeof(*many));
    CHECK(many != NULL);
    if (many != NULL) {
        for (i = 0U; i < 1500U; ++i) {
            v43_item(TUI_WEB_ARTISTS, &many[i], i);
        }
        ds = tui_cache_create(&cache, TUI_WEB_ARTISTS, "", 0U);
        CHECK(ds != NULL && tui_dataset_append(ds, many, 1500U) == 0 && ds->count == 1500U);
        CHECK(tui_dataset_append(ds, many, 1500U) == 0 && ds->count == TUI_LIST_MAX_ITEMS);
        CHECK(tui_dataset_append(ds, many, 10U) == 0 && ds->count == TUI_LIST_MAX_ITEMS);
        CHECK(strcmp(((const spotify_artist_t *)(const void *)ds->items)[1500].name, "Artist 0") == 0);
        free(many);
    }
    tui_cache_free(&cache);
    CHECK(tui_cache_count(&cache) == 0U);
}

/* ------------------------------------------------------------------- artists: three levels */

static void test_v43_artists_drill_down(void)
{
    tui_app_t app;
    const tui_nav_t *nav;
    tui_panel_desc_t desc;
    char title[256];
    char a3[SPOTIFY_ID_CAP];
    char al0[SPOTIFY_ID_CAP];
    char al1[SPOTIFY_ID_CAP];

    v43_app_init(&app, 80U, 24U, false);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    v43_id(TUI_WEB_ARTISTS, 3U, a3, sizeof(a3));
    v43_id(TUI_WEB_ARTIST_ALBUMS, 0U, al0, sizeof(al0));
    v43_id(TUI_WEB_ARTIST_ALBUMS, 1U, al1, sizeof(al1));

    /* The app starts on Artists with the (empty) local library: nothing is requested from Spotify. */
    CHECK(app.views.outbox_count == 0U && v43_find(&app.views, TUI_WEB_ARTISTS, "") < 0);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 5U, false));
    CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT) == 5U && tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT) == 5U);
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Artists");

    /* Level 1: both panels share one cursor, whichever has the focus. */
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 2U && nav->cur[0][TUI_FOCUS_RIGHT].selected == 2U);
    v43_tap(&app, TUI_KEY_TAB);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(app.focus == TUI_FOCUS_RIGHT && nav->cur[0][TUI_FOCUS_LEFT].selected == 3U && nav->cur[0][TUI_FOCUS_RIGHT].selected == 3U);

    /* Enter from the right panel opens level 2 for the selected artist; the focus follows to the albums. */
    CHECK(v43_enter_none(&app));
    CHECK(nav->level == 2U && nav->open_idx[0] == 3U && strcmp(nav->open_id[0], a3) == 0 && app.focus == TUI_FOCUS_RIGHT);
    CHECK(app.views.outbox_count == 1U && v43_find(&app.views, TUI_WEB_ARTIST_ALBUMS, a3) == 0);
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Artist 3 / Albums");
    CHECK(tui_views_panel(&app.views, app.section, TUI_FOCUS_LEFT, &desc) && desc.kind == TUI_WEB_ARTISTS);
    CHECK(tui_views_panel(&app.views, app.section, TUI_FOCUS_RIGHT, &desc) && desc.kind == TUI_WEB_ARTIST_ALBUMS && desc.play_all);
    CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT) == 1U); /* just "Play all" while loading */
    /* "Play all" is row 0 and needs no data: it works before the albums arrive. */
    CHECK(v43_uri_is(v43_enter(&app), "spotify:artist:", TUI_WEB_ARTISTS, 3U));

    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, a3, 0U, 4U, false));
    CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT) == 5U);
    /* Moving the cursor on the left (without Enter) changes nothing on the right; Esc will undo it. */
    v43_tap(&app, TUI_KEY_TAB);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(nav->cur[1][TUI_FOCUS_LEFT].selected == 4U && nav->open_idx[0] == 3U && tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT) == 5U);
    v43_tap(&app, TUI_KEY_TAB);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(nav->cur[1][TUI_FOCUS_RIGHT].selected == 1U);
    CHECK(v43_enter_none(&app));
    CHECK(nav->level == 3U && nav->open_idx[1] == 0U && strcmp(nav->open_id[1], al0) == 0 && app.focus == TUI_FOCUS_RIGHT);
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Artist 3 / Album 0 / Tracks");
    CHECK(tui_views_panel(&app.views, app.section, TUI_FOCUS_LEFT, &desc) && desc.kind == TUI_WEB_ARTIST_ALBUMS && strcmp(desc.title, "Albums") == 0);
    CHECK(tui_views_panel(&app.views, app.section, TUI_FOCUS_RIGHT, &desc) && desc.kind == TUI_WEB_ALBUM_TRACKS && desc.play_all &&
          strcmp(desc.id, al0) == 0);
    CHECK(nav->cur[2][TUI_FOCUS_LEFT].selected == 0U && v43_find(&app.views, TUI_WEB_ALBUM_TRACKS, al0) >= 0);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:album:", TUI_WEB_ARTIST_ALBUMS, 0U));
    CHECK(v43_feed(&app, TUI_WEB_ALBUM_TRACKS, al0, 0U, 6U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:track:", TUI_WEB_ALBUM_TRACKS, 1U));

    /* Another album chosen on the left loads its tracks without going back to level 2. */
    v43_tap(&app, TUI_KEY_TAB);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(app.focus == TUI_FOCUS_LEFT && nav->cur[2][TUI_FOCUS_LEFT].selected == 1U);
    CHECK(v43_enter_none(&app));
    CHECK(nav->level == 3U && nav->open_idx[1] == 1U && strcmp(nav->open_id[1], al1) == 0 && app.focus == TUI_FOCUS_RIGHT);
    CHECK(v43_find(&app.views, TUI_WEB_ALBUM_TRACKS, al1) >= 0);
    CHECK(nav->cur[2][TUI_FOCUS_RIGHT].selected == 0U);

    /* Esc: level 3 -> 2 gives the artists back to the left panel with the same artist selected. */
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 2U && app.focus == TUI_FOCUS_RIGHT);
    CHECK(tui_views_panel(&app.views, app.section, TUI_FOCUS_LEFT, &desc) && desc.kind == TUI_WEB_ARTISTS && strcmp(desc.title, "Artists") == 0);
    CHECK(nav->cur[1][TUI_FOCUS_LEFT].selected == 3U); /* the opened artist, not where the cursor wandered */
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Artist 3 / Albums");
    /* Level 2 -> 1 keeps the artist selected in both panels. */
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 1U && app.focus == TUI_FOCUS_LEFT && nav->cur[0][TUI_FOCUS_LEFT].selected == 3U && nav->cur[0][TUI_FOCUS_RIGHT].selected == 3U);
    /* At level 1 Esc does nothing (and never quits). */
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 1U && !app.should_quit);

    /* Only one artist's albums download at a time: the "appears on" series of artist 3 (an empty page ends it) must
     * come first, or artist 4 would be refused. */
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, a3, 0U, 0U, false));
    CHECK(tui_cache_peek(&app.views.cache, TUI_WEB_ARTIST_ALBUMS, a3)->inflight_id == 0U);

    /* Another artist chosen on the left at level 2 loads its albums and stays at level 2. */
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    CHECK(nav->level == 2U && nav->open_idx[0] == 4U);
    /* Artist 3 is whole and in memory, but artist 4 is still downloading: artist 3 waits too. */
    v43_tap(&app, TUI_KEY_TAB);
    v43_tap(&app, TUI_KEY_UP);
    CHECK(v43_enter_none(&app));
    CHECK(nav->level == 2U && nav->open_idx[0] == 4U && strstr(app.toast, "still downloading") != NULL);
    tui_app_free(&app);
}

/* ------------------------------------------------------------- review: eviction and Esc from level 3 */

/** Level 3 of Artists: opening many albums from the left must never evict the albums list on screen. */
static void test_v43_visible_lists_survive_eviction(void)
{
    tui_app_t app;
    const tui_nav_t *nav;
    char a0[SPOTIFY_ID_CAP];
    char al[SPOTIFY_ID_CAP];
    unsigned i;

    v43_app_init(&app, 80U, 24U, false);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    v43_id(TUI_WEB_ARTISTS, 0U, a0, sizeof(a0));
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 3U, false));
    CHECK(v43_enter_none(&app)); /* level 2: albums of artist 0 */
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, a0, 0U, 40U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app)); /* level 3: album 0 */
    v43_id(TUI_WEB_ARTIST_ALBUMS, 0U, al, sizeof(al));
    CHECK(nav->level == 3U && v43_feed(&app, TUI_WEB_ALBUM_TRACKS, al, 0U, 2U, false));
    for (i = 1U; i < 38U; ++i) { /* more albums than TUI_CACHE_DETAIL_CAP, all chosen on the left */
        v43_tap(&app, TUI_KEY_TAB);
        v43_tap(&app, TUI_KEY_DOWN);
        CHECK(v43_enter_none(&app));
        v43_id(TUI_WEB_ARTIST_ALBUMS, i, al, sizeof(al));
        CHECK(nav->level == 3U && strcmp(nav->open_id[1], al) == 0);
        CHECK(v43_feed(&app, TUI_WEB_ALBUM_TRACKS, al, 0U, 2U, false));
        CHECK(tui_cache_peek(&app.views.cache, TUI_WEB_ARTIST_ALBUMS, a0) != NULL);
    }
    CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT) == 40U);
    CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT) == 3U);

    /* Esc to level 2 puts the right cursor on the album that was open (row 0 is "Play all"). */
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 2U && nav->cur[1][TUI_FOCUS_RIGHT].selected == 38U);
    CHECK(nav->cur[1][TUI_FOCUS_RIGHT].scroll_top <= 37U &&
          37U - nav->cur[1][TUI_FOCUS_RIGHT].scroll_top < tui_views_viewport_lines(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT));

    /* A move redraws only when something moved: at the top of the list Up changes nothing. */
    app.dirty = false;
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(app.dirty && nav->cur[1][TUI_FOCUS_RIGHT].selected == 39U);
    for (i = 0U; i < 10U; ++i) {
        v43_tap(&app, TUI_KEY_PGUP);
    }
    CHECK(nav->cur[1][TUI_FOCUS_RIGHT].selected == 0U && nav->cur[1][TUI_FOCUS_RIGHT].scroll_top == 0U);
    app.dirty = false;
    v43_tap(&app, TUI_KEY_UP);
    CHECK(!app.dirty);
    tui_app_free(&app);
}

/* ------------------------------------------------------------------------ cursor and paging */

static void test_v43_cursor_and_paging(void)
{
    tui_app_t app;
    const tui_nav_t *nav;
    unsigned lines;
    unsigned i;

    /* Nothing loaded, one item, many items: the cursor never leaves the list. */
    v43_app_init(&app, 80U, 24U, false);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    lines = tui_views_viewport_lines(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT);
    CHECK(lines == 14U); /* 16 body rows minus the title and the blank line */
    CHECK(tui_views_viewport_lines(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT) == 14U);
    CHECK(tui_views_viewport_lines(&app.views, (tui_section_t)99, TUI_FOCUS_LEFT) == 0U); /* not a section */
    v43_tap(&app, TUI_KEY_UP);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_PGUP);
    v43_tap(&app, TUI_KEY_PGDN);
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 0U && nav->cur[0][TUI_FOCUS_LEFT].scroll_top == 0U);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 1U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_PGDN);
    v43_tap(&app, TUI_KEY_UP);
    v43_tap(&app, TUI_KEY_PGUP);
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 0U);
    tui_app_free(&app);

    v43_app_init(&app, 80U, 24U, false);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 100U, false));
    for (i = 0U; i < 12U; ++i) {
        const size_t sel = nav->cur[0][TUI_FOCUS_LEFT].selected;

        v43_tap(&app, TUI_KEY_PGDN);
        CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == (sel + 14U < 99U ? sel + 14U : 99U));
        CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected >= nav->cur[0][TUI_FOCUS_LEFT].scroll_top &&
              nav->cur[0][TUI_FOCUS_LEFT].selected < nav->cur[0][TUI_FOCUS_LEFT].scroll_top + 14U);
    }
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 99U);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 99U);
    for (i = 0U; i < 12U; ++i) {
        v43_tap(&app, TUI_KEY_PGUP);
        CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected >= nav->cur[0][TUI_FOCUS_LEFT].scroll_top &&
              nav->cur[0][TUI_FOCUS_LEFT].selected < nav->cur[0][TUI_FOCUS_LEFT].scroll_top + 14U);
    }
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 0U && nav->cur[0][TUI_FOCUS_LEFT].scroll_top == 0U);
    v43_tap(&app, TUI_KEY_UP);
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 0U);
    tui_app_free(&app);

}

/* --------------------------------------------------- stale answers, expiry, errors and retries */

/** Opens level 2 of the first show: its episodes are requested (and pending). `id` receives the show id. */
static void v43_open_first_show(tui_app_t *app, char *id, size_t cap)
{
    tui_app_init(app, 80U, 24U, false);
    v43_ch(app, 'c');
    CHECK(v43_feed(app, TUI_WEB_SHOWS, "", 0U, 3U, false));
    CHECK(v43_enter_none(app));
    v43_id(TUI_WEB_SHOWS, 0U, id, cap);
}

static void test_v43_stale_expiry_and_errors(void)
{
    tui_app_t app;
    tui_web_request_t req;
    tui_web_result_t res;
    const tui_dataset_t *ds;
    uint64_t first_id;
    char text[TUI_VIEWS_NOTICE_CAP];
    char id[SPOTIFY_ID_CAP];
    int at;

    /* An answer with an unknown request_id is dropped; the right one is applied. */
    v43_open_first_show(&app, id, sizeof(id));
    CHECK(tui_views_take_request(&app.views, &req));
    first_id = req.request_id;
    memset(&res, 0, sizeof(res));
    res.kind = TUI_WEB_SHOW_EPISODES;
    (void)snprintf(res.id, sizeof(res.id), "%s", id);
    res.status = SPOTIFY_OK;
    res.request_id = first_id + 50U;
    CHECK(!tui_views_apply_result(&app.views, app.section, &res, 0U));
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_SHOW_EPISODES, id);
    CHECK(ds != NULL && ds->state == TUI_DS_LOADING && ds->inflight_id == first_id);
    res.request_id = first_id;
    CHECK(tui_views_apply_result(&app.views, app.section, &res, 0U));
    CHECK(ds->state == TUI_DS_READY && ds->count == 0U && ds->inflight_id == 0U);
    CHECK(!tui_views_apply_result(&app.views, app.section, &res, 0U)); /* the same answer twice */
    tui_app_free(&app);

    /* Cached lists are reused within the TTL and requested again after it; the old answer is then ignored. */
    v43_open_first_show(&app, id, sizeof(id));
    first_id = app.views.outbox[0].request_id;
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, id, 0U, 3U, false));
    app.now_ms = TEST_LIST_TTL_MS - 1U;
    v43_tap(&app, TUI_KEY_ESC);
    app.views.outbox_count = 0U;
    CHECK(v43_enter_none(&app));
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, id) < 0); /* a hit: no network */
    CHECK(tui_views_rows(&app.views, TUI_SECTION_PODCASTS, TUI_FOCUS_RIGHT) == 3U); /* shown at once */
    app.now_ms = TEST_LIST_TTL_MS;
    v43_tap(&app, TUI_KEY_ESC);
    app.views.outbox_count = 0U;
    CHECK(v43_enter_none(&app));
    at = v43_find(&app.views, TUI_WEB_SHOW_EPISODES, id);
    CHECK(at >= 0 && app.views.outbox[at].request_id > first_id);
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_SHOW_EPISODES, id);
    CHECK(ds->state == TUI_DS_LOADING && ds->count == 0U);
    memset(&res, 0, sizeof(res));
    res.kind = TUI_WEB_SHOW_EPISODES;
    (void)snprintf(res.id, sizeof(res.id), "%s", id);
    res.status = SPOTIFY_OK;
    res.request_id = first_id;
    CHECK(!tui_views_apply_result(&app.views, app.section, &res, app.now_ms));
    tui_app_free(&app);

    /* The root lists are the library: they never expire and are never requested. */
    v43_app_init(&app, 80U, 24U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 3U, false));
    app.now_ms = 10U * TEST_LIST_TTL_MS;
    v43_ch(&app, 'p');
    v43_ch(&app, 'a');
    CHECK(app.views.outbox_count == 0U && tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT) == 3U);
    tui_app_free(&app);

    /* A failed first page shows the error; Enter asks again (new request id, error cleared). */
    v43_open_first_show(&app, id, sizeof(id));
    first_id = app.views.outbox[0].request_id;
    CHECK(v43_fail(&app, TUI_WEB_SHOW_EPISODES, id, SPOTIFY_ERR_PROTOCOL, 429L, 7U, "Spotify Web API rate limit exceeded (HTTP 429). Retry after 7s."));
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_SHOW_EPISODES, id);
    CHECK(ds->state == TUI_DS_ERROR && strstr(ds->error, "Retry after 7s") != NULL);
    CHECK(app.views.outbox_count == 0U); /* a failure never re-requests by itself */
    CHECK(v43_enter_none(&app));
    at = v43_find(&app.views, TUI_WEB_SHOW_EPISODES, id);
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_SHOW_EPISODES, id);
    CHECK(at >= 0 && app.views.outbox[at].request_id > first_id && ds->state == TUI_DS_LOADING && ds->error[0] == '\0');
    tui_app_free(&app);

    /* A later page that fails keeps what is loaded, tells the user, and is retried on the next move. */
    v43_open_first_show(&app, id, sizeof(id));
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, id, 0U, 4U, true));
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, id) >= 0);
    CHECK(v43_fail(&app, TUI_WEB_SHOW_EPISODES, id, SPOTIFY_ERR_NETWORK, 0L, 0U, "cannot reach the Spotify Web API: timeout"));
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_SHOW_EPISODES, id);
    CHECK(ds->state == TUI_DS_READY && ds->count == 4U && ds->has_next && ds->inflight_id == 0U && !ds->loading_more);
    CHECK(app.views.outbox_count == 0U);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "timeout") != NULL);
    CHECK(!tui_views_take_notice(&app.views, text, sizeof(text)));
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, id) >= 0);
    tui_app_free(&app);

    /* A page without items ends the list, even when it claims there is more (no endless requests). */
    v43_open_first_show(&app, id, sizeof(id));
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, id, 0U, 0U, true));
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_SHOW_EPISODES, id);
    CHECK(ds->state == TUI_DS_READY && !ds->has_next && app.views.outbox_count == 0U);
    tui_app_free(&app);

    /* A request the worker cannot take turns into an error in its panel. */
    v43_open_first_show(&app, id, sizeof(id));
    CHECK(tui_views_take_request(&app.views, &req));
    tui_views_request_failed(&app.views, &req);
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_SHOW_EPISODES, id);
    CHECK(ds->state == TUI_DS_ERROR && strstr(ds->error, "busy") != NULL && ds->inflight_id == 0U);
    tui_app_free(&app);
}

/* ---------------------------------------------------------------------------------- playlists */

static void test_v43_playlists(void)
{
    tui_app_t app;
    const tui_nav_t *nav;
    tui_panel_desc_t desc;
    const tui_dataset_t *ds;
    char id[SPOTIFY_ID_CAP];
    char title[256];

    v43_app_init(&app, 80U, 24U, false);
    nav = tui_views_nav(&app.views, TUI_SECTION_PLAYLISTS);
    v43_ch(&app, 'p');
    CHECK(app.section == TUI_SECTION_PLAYLISTS && v43_find(&app.views, TUI_WEB_PLAYLISTS, "") < 0); /* the library: no request */
    CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 6U, false)); /* every third one (2 and 5) is not readable */

    /* A restricted playlist: no items are requested, "Play all" is still there and plays the playlist. */
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    app.views.outbox_count = 0U;
    CHECK(v43_enter_none(&app));
    CHECK(nav->level == 2U && nav->open_restricted && app.focus == TUI_FOCUS_RIGHT);
    CHECK(app.views.outbox_count == 0U);
    CHECK(tui_views_panel(&app.views, app.section, TUI_FOCUS_RIGHT, &desc) && desc.play_all && desc.kind == TUI_WEB_PLAYLIST_ITEMS);
    CHECK(tui_views_rows(&app.views, TUI_SECTION_PLAYLISTS, TUI_FOCUS_RIGHT) == 1U);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(nav->cur[1][TUI_FOCUS_RIGHT].selected == 0U);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:playlist:", TUI_WEB_PLAYLISTS, 2U));
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Playlist 2 / Tracks");
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 1U);

    /* A readable playlist: items are requested; a local file is not played, a track is. */
    v43_tap(&app, TUI_KEY_UP);
    v43_tap(&app, TUI_KEY_UP);
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 0U);
    CHECK(v43_enter_none(&app));
    CHECK(nav->level == 2U && !nav->open_restricted);
    v43_id(TUI_WEB_PLAYLISTS, 0U, id, sizeof(id));
    CHECK(v43_find(&app.views, TUI_WEB_PLAYLIST_ITEMS, id) >= 0);
    CHECK(v43_feed(&app, TUI_WEB_PLAYLIST_ITEMS, id, 0U, 3U, false));
    v43_tap(&app, TUI_KEY_DOWN); /* the local file */
    CHECK(v43_enter_none(&app));
    CHECK(strstr(app.toast, "Local files") != NULL && tui_app_toast_active(&app, app.now_ms));
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:track:", TUI_WEB_PLAYLIST_ITEMS, 1U));

    /* HTTP 403 on the items: a courtesy state, not an error, and "Play all" still works. */
    v43_tap(&app, TUI_KEY_ESC);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_PLAYLISTS, 1U, id, sizeof(id));
    CHECK(v43_fail(&app, TUI_WEB_PLAYLIST_ITEMS, id, SPOTIFY_ERR_PROTOCOL, 403L, 0U, "Spotify Web API denied access to this playlist's items (HTTP 403)."));
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_PLAYLIST_ITEMS, id);
    CHECK(ds->play_only && ds->state == TUI_DS_READY && ds->error[0] == '\0' && !ds->has_next);
    CHECK(tui_views_rows(&app.views, TUI_SECTION_PLAYLISTS, TUI_FOCUS_RIGHT) == 1U);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:playlist:", TUI_WEB_PLAYLISTS, 1U));
    tui_app_free(&app);
}

/* ----------------------------------------------------------------------- podcasts and radio */

static void test_v43_podcasts_and_radio(void)
{
    tui_app_t app;
    const tui_nav_t *nav;
    tui_panel_desc_t desc;
    char id[SPOTIFY_ID_CAP];
    char title[256];

    v43_app_init(&app, 80U, 24U, false);
    nav = tui_views_nav(&app.views, TUI_SECTION_PODCASTS);
    v43_ch(&app, 'c');
    CHECK(v43_feed(&app, TUI_WEB_SHOWS, "", 0U, 4U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_SHOWS, 1U, id, sizeof(id));
    CHECK(nav->level == 2U && strcmp(nav->open_id[0], id) == 0 && v43_find(&app.views, TUI_WEB_SHOW_EPISODES, id) >= 0);
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Show 1 / Episodes");
    /* Episodes have no "Play all" (a show is not playable): row 0 is the first episode. */
    CHECK(tui_views_panel(&app.views, app.section, TUI_FOCUS_RIGHT, &desc) && !desc.play_all && desc.kind == TUI_WEB_SHOW_EPISODES);
    CHECK(v43_enter_none(&app)); /* nothing loaded yet */
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, id, 0U, 3U, false));
    CHECK(tui_views_rows(&app.views, TUI_SECTION_PODCASTS, TUI_FOCUS_RIGHT) == 3U);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:episode:", TUI_WEB_SHOW_EPISODES, 0U));
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:episode:", TUI_WEB_SHOW_EPISODES, 1U));
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 1U && nav->cur[0][TUI_FOCUS_LEFT].selected == 1U);

    /* Radio: Enter starts the station of the artist and stays on the list. */
    v43_ch(&app, 'r');
    nav = tui_views_nav(&app.views, TUI_SECTION_RADIO);
    CHECK(app.section == TUI_SECTION_RADIO && v43_find(&app.views, TUI_WEB_ARTISTS, "") < 0); /* the library: no request */
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 5U, false));
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Radio Artists");
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:station:artist:", TUI_WEB_ARTISTS, 2U));
    v43_id(TUI_WEB_ARTISTS, 2U, id, sizeof(id));
    CHECK(nav->level == 1U && strcmp(app.views.radio_id, id) == 0 && app.focus == TUI_FOCUS_LEFT);
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Radio / Artist 2");
    CHECK(app.views.outbox_count == 0U); /* no drill-down, no request */
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 1U && !app.should_quit);
    /* From the right panel as well, and the choice survives a trip to another section. */
    v43_ch(&app, 'a');
    v43_ch(&app, 'r');
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Radio / Artist 2");
    v43_tap(&app, TUI_KEY_TAB);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:station:artist:", TUI_WEB_ARTISTS, 3U));
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Radio / Artist 3");
    tui_app_free(&app);
}

/* --------------------------------------------------------------------------- panels: text */

static void test_v43_panels_text(void)
{
    spotify_playlist_t pl;
    spotify_playlist_item_t it;
    spotify_episode_t ep;
    spotify_artist_t ar;
    spotify_album_t al;
    spotify_track_t tr;
    char out[48];
    unsigned widths[4];
    unsigned count;
    unsigned cw;
    unsigned k;

    /* The marker of a row survives the cut of its text. */
    v43_item(TUI_WEB_PLAYLISTS, &pl, 2U);
    (void)snprintf(pl.owner, sizeof(pl.owner), "%s", "A very long owner name indeed");
    memset(out, 'X', sizeof(out));
    tui_panels_cell(TUI_WEB_PLAYLISTS, &pl, 1U, 24U, out, 32U);
    CHECK(tui_display_width(out) <= 24U && strstr(out, "[play only]") != NULL && strstr(out, "\xE2\x80\xA6") != NULL && out[32] == 'X');
    v43_item(TUI_WEB_PLAYLISTS, &pl, 0U);
    tui_panels_cell(TUI_WEB_PLAYLISTS, &pl, 1U, 24U, out, sizeof(out));
    CHECK_STR(out, "Me");
    v43_item(TUI_WEB_SHOW_EPISODES, &ep, 0U);
    (void)snprintf(ep.name, sizeof(ep.name), "%s", "An episode with a really long title");
    tui_panels_cell(TUI_WEB_SHOW_EPISODES, &ep, 0U, 24U, out, sizeof(out));
    CHECK(tui_display_width(out) <= 24U && strstr(out, " [played]") != NULL);
    ep.fully_played = false;
    tui_panels_cell(TUI_WEB_SHOW_EPISODES, &ep, 0U, 40U, out, sizeof(out));
    CHECK(strstr(out, "[played]") == NULL);
    tui_panels_cell(TUI_WEB_SHOW_EPISODES, &ep, 1U, 10U, out, sizeof(out));
    CHECK_STR(out, "2026-04-01");
    tui_panels_cell(TUI_WEB_SHOW_EPISODES, &ep, 2U, 8U, out, sizeof(out));
    CHECK_STR(out, "30:00");
    v43_item(TUI_WEB_PLAYLIST_ITEMS, &it, 0U);
    tui_panels_cell(TUI_WEB_PLAYLIST_ITEMS, &it, 0U, 30U, out, sizeof(out));
    CHECK_STR(out, "Local song (local)");
    tui_panels_cell(TUI_WEB_PLAYLIST_ITEMS, &it, 1U, 10U, out, sizeof(out));
    CHECK_STR(out, "n/a");
    /* Genres, years and durations. */
    v43_item(TUI_WEB_ARTISTS, &ar, 1U);
    tui_panels_cell(TUI_WEB_ARTISTS, &ar, 1U, 20U, out, sizeof(out));
    CHECK_STR(out, "n/a");
    (void)snprintf(ar.genres, sizeof(ar.genres), "%s", "rock, pop, jazz");
    tui_panels_cell(TUI_WEB_ARTISTS, &ar, 1U, 20U, out, sizeof(out));
    CHECK_STR(out, "rock / pop / jazz");
    v43_item(TUI_WEB_ARTIST_ALBUMS, &al, 3U);
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 3U, 4U, out, sizeof(out));
    CHECK_STR(out, "2997");
    al.release_date[0] = '\0';
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 3U, 4U, out, sizeof(out));
    CHECK_STR(out, "n/a");
    /* Type and number of tracks (album 3 is an "album" of 11 tracks). */
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 0U, 20U, out, sizeof(out));
    CHECK_STR(out, "Album 3");
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 1U, 7U, out, sizeof(out));
    CHECK_STR(out, "Album");
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 2U, 6U, out, sizeof(out));
    CHECK_STR(out, "11");
    (void)snprintf(al.album_type, sizeof(al.album_type), "%s", "single");
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 1U, 7U, out, sizeof(out));
    CHECK_STR(out, "Single");
    (void)snprintf(al.album_type, sizeof(al.album_type), "%s", "compilation");
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 1U, 7U, out, sizeof(out));
    CHECK_STR(out, "Compil.");
    (void)snprintf(al.album_type, sizeof(al.album_type), "%s", "appears_on"); /* a value Spotify may add: shown as it is */
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 1U, 7U, out, sizeof(out));
    CHECK_STR(out, "appear\xE2\x80\xA6");
    al.album_type[0] = '\0';
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 1U, 7U, out, sizeof(out));
    CHECK_STR(out, "n/a");
    al.total_tracks = 0U;
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 2U, 6U, out, sizeof(out));
    CHECK_STR(out, "n/a");
    al.total_tracks = 1234U;
    tui_panels_cell(TUI_WEB_ARTIST_ALBUMS, &al, 2U, 6U, out, sizeof(out));
    CHECK_STR(out, "1234");
    v43_item(TUI_WEB_ALBUM_TRACKS, &tr, 0U);
    tui_panels_cell(TUI_WEB_ALBUM_TRACKS, &tr, 1U, 8U, out, sizeof(out));
    CHECK_STR(out, "03:20");
    tr.duration_ms = 3723000U;
    tui_panels_cell(TUI_WEB_ALBUM_TRACKS, &tr, 1U, 8U, out, sizeof(out));
    CHECK_STR(out, "1:02:03");
    CHECK(tui_panels_header(TUI_WEB_ARTISTS, 1U) != NULL && strcmp(tui_panels_header(TUI_WEB_SHOW_EPISODES, 2U), "Duration") == 0);
    CHECK(tui_panels_header(TUI_WEB_ARTISTS, 2U) == NULL && tui_panels_header(TUI_WEB_KIND_COUNT, 0U) == NULL);
    CHECK_STR(tui_panels_header(TUI_WEB_ARTIST_ALBUMS, 0U), "Title");
    CHECK_STR(tui_panels_header(TUI_WEB_ARTIST_ALBUMS, 1U), "Type");
    CHECK_STR(tui_panels_header(TUI_WEB_ARTIST_ALBUMS, 2U), "Tracks");
    CHECK_STR(tui_panels_header(TUI_WEB_ARTIST_ALBUMS, 3U), "Year");
    CHECK(tui_panels_header(TUI_WEB_ARTIST_ALBUMS, 4U) == NULL);

    /* Columns always fit the panel, whatever the kind and the width. */
    for (k = 0U; k < (unsigned)TUI_WEB_KIND_COUNT; ++k) {
        for (cw = 30U; cw <= 140U; cw += 5U) {
            unsigned used;
            unsigned c;

            unsigned shown = 0U;

            tui_panels_columns((tui_web_kind_t)k, cw, widths, &count);
            CHECK(count >= 2U && count <= 4U && ((tui_web_kind_t)k == TUI_WEB_ARTIST_ALBUMS) == (count == 4U));
            used = 0U;
            for (c = 0U; c < count; ++c) {
                /* Only the albums may hide a column (never the title). */
                CHECK(widths[c] >= 1U || ((tui_web_kind_t)k == TUI_WEB_ARTIST_ALBUMS && c >= 1U && c <= 2U));
                if (widths[c] > 0U) {
                    used += widths[c] + ((shown > 0U) ? TUI_TABLE_GAP : 0U);
                    ++shown;
                }
            }
            CHECK(used <= cw);
        }
    }
    /* The albums: all four columns when they fit with a title of 10, then Tracks goes, then Type. */
    tui_panels_columns(TUI_WEB_ARTIST_ALBUMS, 60U, widths, &count);
    CHECK(count == 4U && widths[1] == 7U && widths[2] == 6U && widths[3] == 4U && widths[0] == 60U - 23U);
    tui_panels_columns(TUI_WEB_ARTIST_ALBUMS, 33U, widths, &count);
    CHECK(widths[0] == 10U && widths[1] == 7U && widths[2] == 6U && widths[3] == 4U);
    tui_panels_columns(TUI_WEB_ARTIST_ALBUMS, 32U, widths, &count);
    CHECK(widths[0] == 17U && widths[1] == 7U && widths[2] == 0U && widths[3] == 4U);
    tui_panels_columns(TUI_WEB_ARTIST_ALBUMS, 25U, widths, &count);
    CHECK(widths[0] == 10U && widths[1] == 7U && widths[2] == 0U && widths[3] == 4U);
    tui_panels_columns(TUI_WEB_ARTIST_ALBUMS, 24U, widths, &count);
    CHECK(widths[0] == 18U && widths[1] == 0U && widths[2] == 0U && widths[3] == 4U);
    tui_panels_columns(TUI_WEB_ARTIST_ALBUMS, 3U, widths, &count);
    CHECK(widths[0] == 1U && widths[1] == 0U && widths[2] == 0U);
}

/* -------------------------------------------------------------------- panels: what is drawn */

/** The albums of an artist at several widths: Tracks goes first, then Type, the Title and the Year stay. */
static void test_album_columns_render(void)
{
    static const unsigned sizes[] = {60U, 70U, 80U, 100U, 120U};
    size_t s;

    for (s = 0U; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
        tui_app_t app;
        tui_screen_t scr;
        tui_layout_t lay;
        char id[SPOTIFY_ID_CAP];
        unsigned content;
        unsigned hy;

        v43_album_mode = 1U; /* sorted: Album 3, Album 0 | Album 1 (a single) | Album 2 (a compilation) */
        app_with_song(&app, sizes[s], 30U, false);
        CHECK(tui_layout_compute(sizes[s], 30U, &lay) && tui_screen_init(&scr, sizes[s], 30U) == 0);
        content = lay.right_w - 2U;
        CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 6U, false));
        v43_tap(&app, TUI_KEY_DOWN);
        CHECK(v43_enter_none(&app));
        v43_id(TUI_WEB_ARTISTS, 1U, id, sizeof(id));
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, id, 0U, 4U, false));
        tui_render(&app, &scr, 1000U);
        hy = lay.body_y + 2U;
        CHECK(row_has(&scr, hy, "Title") && row_has(&scr, hy, "Year") && row_has(&scr, hy + 2U, "2013"));
        CHECK(row_has(&scr, hy, "Tracks") == (content >= 33U) && row_has(&scr, hy + 2U, "11") == (content >= 33U));
        CHECK(row_has(&scr, hy, "Type") == (content >= 25U));
        /* Whatever is hidden, the Year stays flush with the right edge (a hidden column takes no room). */
        CHECK(cell_is(&scr, lay.right_x + 1U + content - 4U, hy, "Y", 1U) && cell_is(&scr, lay.right_x + 1U + content - 4U, hy + 2U, "2", 1U));
        CHECK(row_has(&scr, hy + 5U, "Single") == (content >= 25U) && row_has(&scr, hy + 7U, "Compil.") == (content >= 25U));
        tui_screen_free(&scr);
        tui_app_free(&app);
        v43_album_mode = 0U;
    }
}


static void test_v43_render(void)
{
    tui_app_t app;
    tui_screen_t scr;
    tui_layout_t lay;
    char row[1024];
    char id[SPOTIFY_ID_CAP];
    unsigned y;

    /* Level 1 of Artists: left names, a header, a rule, ND-like "n/a" and the green selection. */
    app_with_song(&app, 100U, 30U, false);
    CHECK(tui_layout_compute(100U, 30U, &lay) && tui_screen_init(&scr, 100U, 30U) == 0);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 6U, false));
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, lay.body_y, "Artists") && row_has(&scr, lay.body_y, "Artist") && row_has(&scr, lay.body_y, "Genre"));
    CHECK(row_has(&scr, lay.body_y + 1U, "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80"));
    CHECK(row_has(&scr, lay.body_y + 2U, "Artist 0") && row_has(&scr, lay.body_y + 2U, "rock / pop"));
    CHECK(row_has(&scr, lay.body_y + 3U, "Artist 1") && row_has(&scr, lay.body_y + 3U, "n/a"));
    CHECK(cell_at(&scr, 2U, lay.body_y + 2U)->style.attr == TUI_ATTR_REVERSE); /* focused left panel: reverse */
    CHECK(cell_at(&scr, lay.right_x + 1U, lay.body_y + 2U)->style.fg == TUI_COLOR_GREEN); /* the same row, right panel */
    CHECK(cell_at(&scr, 2U, lay.body_y + 3U)->style.fg == TUI_COLOR_DEFAULT);
    row_text(&scr, 1U, row, sizeof(row));
    CHECK(strstr(row, "\xE2\x94\x82 Artists") != NULL);

    /* Level 2: the title names the artist, "Play all" is the first line, then the table. */
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_ARTISTS, 1U, id, sizeof(id));
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, id, 0U, 4U, false));
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 1U, "Artist 1 / Albums"));
    CHECK(row_has(&scr, lay.body_y, "Play all \xE2\x96\xB6") && cell_at(&scr, lay.right_x + 1U, lay.body_y)->style.attr == TUI_ATTR_REVERSE);
    CHECK(row_has(&scr, lay.body_y + 2U, "Title") && row_has(&scr, lay.body_y + 2U, "Year"));
    CHECK(row_has(&scr, lay.body_y + 4U, "Album 0") && row_has(&scr, lay.body_y + 4U, "3000"));
    CHECK(row_has(&scr, lay.body_y + 2U, "Type") && row_has(&scr, lay.body_y + 2U, "Tracks"));
    CHECK(row_has(&scr, lay.body_y + 4U, "8") && row_has(&scr, lay.body_y + 5U, "Album 1") && row_has(&scr, lay.body_y + 5U, "9"));
    CHECK(row_has(&scr, lay.body_y + 3U, "\xE2\x94\x80\xE2\x94\x80"));
    CHECK(row_has(&scr, lay.body_y + 3U, "Artist 1") || row_has(&scr, lay.body_y + 2U, "Artist 1")); /* the opened artist stays listed */
    v43_tap(&app, TUI_KEY_DOWN);
    tui_render(&app, &scr, 1000U);
    CHECK(cell_at(&scr, lay.right_x + 1U, lay.body_y + 4U)->style.attr == TUI_ATTR_REVERSE);
    CHECK(cell_at(&scr, lay.right_x + 1U, lay.body_y)->style.attr != TUI_ATTR_REVERSE);

    /* Level 3: tracks with MM:SS durations and the albums on the left. */
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_ARTIST_ALBUMS, 0U, id, sizeof(id));
    CHECK(v43_feed(&app, TUI_WEB_ALBUM_TRACKS, id, 0U, 3U, false));
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 1U, "Artist 1 / Album 0 / Tracks"));
    CHECK(row_has(&scr, lay.body_y, "Albums") && row_has(&scr, lay.body_y + 2U, "Album 0"));
    CHECK(row_has(&scr, lay.body_y + 2U, "Duration") && row_has(&scr, lay.body_y + 4U, "Track 0") && row_has(&scr, lay.body_y + 4U, "03:20"));
    tui_screen_free(&scr);

    /* Playlists: the owner column, the "[play only]" marker and the courtesy notice of a restricted one. */
    app_with_song(&app, 100U, 30U, false);
    CHECK(tui_screen_init(&scr, 100U, 30U) == 0);
    v43_ch(&app, 'p');
    CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 4U, false));
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 1U, "Playlists") && any_row_has(&scr, "Owner / Notes") && any_row_has(&scr, "Spotify [play only]") && any_row_has(&scr, "Me"));
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 1U, "Playlist 2 / Tracks") && row_has(&scr, lay.body_y, "Play all"));
    CHECK(any_row_has(&scr, "Track list not available for this playlist") && any_row_has(&scr, "Select \"Play all\" and press Enter"));
    CHECK(!any_row_has(&scr, "Loading..."));
    tui_screen_free(&scr);

    /* Playlist items and episodes carry their markers; shows wrap their description and end it with "…". */
    app_with_song(&app, 100U, 30U, false);
    CHECK(tui_screen_init(&scr, 100U, 30U) == 0);
    v43_ch(&app, 'p');
    CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 2U, false));
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_PLAYLISTS, 0U, id, sizeof(id));
    CHECK(v43_feed(&app, TUI_WEB_PLAYLIST_ITEMS, id, 0U, 3U, false));
    tui_render(&app, &scr, 1000U);
    CHECK(any_row_has(&scr, "Local song (local)") && any_row_has(&scr, "Band 1") && any_row_has(&scr, "03:01"));
    v43_ch(&app, 'c');
    CHECK(v43_feed(&app, TUI_WEB_SHOWS, "", 0U, 4U, false));
    tui_render(&app, &scr, 1000U);
    CHECK(any_row_has(&scr, "Show 0") && any_row_has(&scr, "Short text.") && any_row_has(&scr, "A long description of the show"));
    CHECK(any_row_has(&scr, "\xE2\x80\xA6")); /* the long description is cut after three lines */
    CHECK(tui_panels_row_height(TUI_WEB_SHOWS, &(spotify_show_t){.description = "Short."}, 70U, 30U) == 2U);
    {
        spotify_show_t longer;

        v43_item(TUI_WEB_SHOWS, &longer, 0U);
        CHECK(tui_panels_row_height(TUI_WEB_SHOWS, &longer, 70U, 30U) == 4U); /* 3 lines + the blank one from 30 rows up */
        CHECK(tui_panels_row_height(TUI_WEB_SHOWS, &longer, 70U, 24U) == 3U);
        CHECK(tui_panels_row_height(TUI_WEB_ARTISTS, &longer, 70U, 30U) == 1U);
    }
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_SHOWS, 0U, id, sizeof(id));
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, id, 0U, 3U, false));
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 1U, "Show 0 / Episodes") && !any_row_has(&scr, "Play all"));
    CHECK(any_row_has(&scr, "Episode 0 [played]") && any_row_has(&scr, "2026-04-02") && any_row_has(&scr, "30:00"));
    tui_screen_free(&scr);

    /* Radio marks the station in both panels. */
    app_with_song(&app, 100U, 30U, false);
    CHECK(tui_screen_init(&scr, 100U, 30U) == 0);
    v43_ch(&app, 'r');
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 4U, false) || tui_cache_peek(&app.views.cache, TUI_WEB_ARTISTS, "")->count == 4U);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:station:artist:", TUI_WEB_ARTISTS, 1U));
    v43_tap(&app, TUI_KEY_DOWN);
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, 1U, "Radio / Artist 1"));
    CHECK(row_has(&scr, lay.body_y + 3U, "\xE2\x96\xB6 Artist 1") && cell_at(&scr, 4U, lay.body_y + 3U)->style.fg == TUI_COLOR_GREEN);
    CHECK(cell_at(&scr, lay.right_x + 1U, lay.body_y + 3U)->utf8_len > 0U && cell_at(&scr, lay.right_x + 1U, lay.body_y + 3U)->style.fg == TUI_COLOR_GREEN);
    for (y = lay.body_y + 2U; y < lay.body_y + 6U; ++y) { /* only that row carries the marker */
        if (y != lay.body_y + 3U) {
            CHECK(!row_has(&scr, y, "\xE2\x96\xB6 Artist"));
        }
    }
    tui_screen_free(&scr);

    /* ASCII mode swaps the glyph and keeps the text. */
    app_with_song(&app, 100U, 30U, true);
    CHECK(tui_screen_init(&scr, 100U, 30U) == 0);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 3U, false));
    CHECK(v43_enter_none(&app));
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, lay.body_y, "Play all >") && !any_row_has(&scr, "\xE2\x96\xB6"));
    tui_screen_free(&scr);

    /* Status texts: an empty library (it was never synced), loading, an error with its hint, an empty list. */
    app_with_song(&app, 100U, 30U, false);
    CHECK(tui_screen_init(&scr, 100U, 30U) == 0);
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, lay.body_y + 2U, "No items in") && !any_row_has(&scr, "Nothing here."));
    CHECK(row_has(&scr, lay.body_y, "No items in local library.") && row_has(&scr, lay.body_y + 1U, "Press Y to sync from Spotify."));
    tui_app_free(&app);
    app_with_song(&app, 100U, 30U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 3U, false));
    CHECK(v43_enter_none(&app)); /* level 2: the albums of the first artist are requested */
    tui_render(&app, &scr, 1000U);
    CHECK(any_row_has(&scr, "Loading...") && !any_row_has(&scr, "No items in local library."));
    {
        char artist0[SPOTIFY_ID_CAP];

        v43_id(TUI_WEB_ARTISTS, 0U, artist0, sizeof(artist0));
        CHECK(v43_fail(&app, TUI_WEB_ARTIST_ALBUMS, artist0, SPOTIFY_ERR_PROTOCOL, 429L, 9U, "Spotify Web API rate limit exceeded (HTTP 429). Retry after 9s."));
        tui_render(&app, &scr, 1000U);
        CHECK(any_row_has(&scr, "rate limit exceeded") && any_row_has(&scr, "Press Enter to retry") && !any_row_has(&scr, "Loading..."));
        tui_app_free(&app);
        app_with_song(&app, 100U, 30U, false);
        CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 3U, false));
        CHECK(v43_enter_none(&app));
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist0, 0U, 0U, false));
        tui_render(&app, &scr, 1000U);
        CHECK(any_row_has(&scr, "Loading...")); /* no album of its own yet: the ones it appears on are still to come */
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist0, 0U, 0U, false));
        tui_render(&app, &scr, 1000U);
        CHECK(any_row_has(&scr, "Nothing here.") && !any_row_has(&scr, "Loading..."));
    }

    /* Whatever a hostile name contains, no control character reaches the screen. */
    tui_app_free(&app);
    app_with_song(&app, 100U, 30U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 2U, false));
    (void)snprintf(((spotify_artist_t *)(void *)tui_cache_peek(&app.views.cache, TUI_WEB_ARTISTS, "")->items)[0].name, SPOTIFY_NAME_CAP, "%s",
                   "\x1b[31mRED\x07");
    tui_render(&app, &scr, 1000U);
    for (y = 0U; y < scr.rows; ++y) {
        row_text(&scr, y, row, sizeof(row));
        CHECK(strchr(row, '\x1b') == NULL && strchr(row, '\x07') == NULL);
    }
    CHECK(any_row_has(&scr, "?[31mRED?"));
    tui_screen_free(&scr);
    tui_app_free(&app);
}

/* ------------------------------------------------------ variable row heights (the shows table) */

static void test_v43_shows_scrolling(void)
{
    tui_app_t app;
    const tui_nav_t *nav;
    unsigned i;
    unsigned lines;

    v43_app_init(&app, 80U, 24U, false);
    nav = tui_views_nav(&app.views, TUI_SECTION_PODCASTS);
    v43_ch(&app, 'c');
    CHECK(v43_feed(&app, TUI_WEB_SHOWS, "", 0U, 12U, false));
    lines = tui_views_viewport_lines(&app.views, TUI_SECTION_PODCASTS, TUI_FOCUS_RIGHT);
    CHECK(lines == 14U);
    /* Odd shows take 2 lines (1 + the blank one), even ones 3 (2 + blank) at 24 rows. The selected show is
     * always fully inside the viewport, and the left list (1 line each) scrolls on its own. */
    for (i = 0U; i < 11U; ++i) {
        size_t top;
        size_t j;
        unsigned used = 0U;
        const tui_cursor_t *right = &nav->cur[0][TUI_FOCUS_RIGHT];

        v43_tap(&app, TUI_KEY_DOWN);
        top = right->scroll_top;
        CHECK(right->selected == i + 1U && top <= right->selected);
        for (j = top; j <= right->selected; ++j) {
            used += tui_panels_row_height(TUI_WEB_SHOWS, ((const spotify_show_t *)(const void *)tui_cache_peek(&app.views.cache, TUI_WEB_SHOWS, "")->items) + j,
                                          app.views.cols > 80U ? 70U : 52U, app.views.rows);
        }
        CHECK(used - 1U <= lines); /* the blank line after the last visible show may be cut */
        CHECK(top == 0U || used - 1U + tui_panels_row_height(TUI_WEB_SHOWS, ((const spotify_show_t *)(const void *)tui_cache_peek(&app.views.cache, TUI_WEB_SHOWS, "")->items) + (top - 1U), 52U, 24U) > lines);
    }
    CHECK(nav->cur[0][TUI_FOCUS_RIGHT].scroll_top > 0U && nav->cur[0][TUI_FOCUS_LEFT].scroll_top == 0U);
    tui_app_free(&app);
}

/* ------------------------------------------------------------------ the Web API worker thread */

typedef struct {
    const char *prefix;       /* matches the start of the request path */
    int status;
    const char *body;
    const char *extra_header; /* complete header lines, or "" */
    unsigned delay_ms;
    int hits;
} hs_route_t;

typedef struct {
    spotic_socket_t listener;
    platform_mutex_t mutex;
    platform_thread_t thread;
    bool stop;
    hs_route_t routes[8];
    size_t route_count;
    char last_auth[96];
    uint16_t port;
} hs_srv_t;

static void hs_answer(hs_srv_t *s, spotic_socket_t conn, const char *request)
{
    char path[160] = "";
    char response[2048];
    const char *line;
    const hs_route_t *route = NULL;
    hs_route_t *hit = NULL;
    size_t i;
    unsigned delay = 0U;
    int status = 404;
    const char *body = "{\"error\":{\"status\":404,\"message\":\"not found\"}}";
    const char *extra = "";
    int len;

    if (strncmp(request, "GET ", 4U) == 0) {
        (void)sscanf(request + 4, "%159s", path);
    }
    platform_mutex_lock(&s->mutex);
    line = strstr(request, "Authorization: ");
    if (line != NULL) {
        (void)sscanf(line + 15, "%95[^\r\n]", s->last_auth);
    }
    for (i = 0U; i < s->route_count; ++i) {
        if (strncmp(path, s->routes[i].prefix, strlen(s->routes[i].prefix)) == 0) {
            route = &s->routes[i];
            hit = &s->routes[i];
            ++hit->hits;
            break;
        }
    }
    if (route != NULL) {
        status = route->status;
        body = route->body;
        extra = route->extra_header;
        delay = route->delay_ms;
    }
    platform_mutex_unlock(&s->mutex);
    if (delay > 0U) {
        platform_sleep_ms(delay);
    }
    len = snprintf(response, sizeof(response),
                   "HTTP/1.1 %d X\r\nContent-Type: application/json\r\nContent-Length: %u\r\n%sConnection: close\r\n\r\n%s", status,
                   (unsigned)strlen(body), extra, body);
    if (len > 0 && (size_t)len < sizeof(response)) {
        (void)platform_tcp_send_all(conn, (const uint8_t *)response, (size_t)len);
    }
}

static void hs_thread(void *arg)
{
    hs_srv_t *s = (hs_srv_t *)arg;

    for (;;) {
        spotic_socket_t conn = SPOTIC_INVALID_SOCKET;
        char request[2048];
        size_t used = 0U;
        bool stop;
        int rc;

        platform_mutex_lock(&s->mutex);
        stop = s->stop;
        platform_mutex_unlock(&s->mutex);
        if (stop) {
            break;
        }
        rc = platform_tcp_accept(s->listener, 100U, 1500U, &conn);
        if (rc == 1) {
            continue;
        }
        if (rc < 0) {
            break;
        }
        while (used < sizeof(request) - 1U) {
            const int n = platform_tcp_recv_some(conn, (uint8_t *)request + used, sizeof(request) - 1U - used);

            if (n <= 0) {
                break;
            }
            used += (size_t)n;
            request[used] = '\0';
            if (strstr(request, "\r\n\r\n") != NULL) {
                break;
            }
        }
        request[used] = '\0';
        hs_answer(s, conn, request);
        platform_tcp_close(&conn);
    }
}

static bool hs_start(hs_srv_t *s)
{
    uint16_t candidate;

    s->listener = SPOTIC_INVALID_SOCKET;
    if (platform_mutex_init(&s->mutex) != 0) {
        return false;
    }
    for (candidate = 47600U; candidate < 47660U; ++candidate) {
        if (platform_tcp_listen_loopback(candidate, &s->listener) == 0) {
            s->port = candidate;
            return platform_thread_create(&s->thread, hs_thread, s) == 0;
        }
    }
    return false;
}

static void hs_stop(hs_srv_t *s)
{
    platform_mutex_lock(&s->mutex);
    s->stop = true;
    platform_mutex_unlock(&s->mutex);
    (void)platform_thread_join(&s->thread);
    platform_tcp_close(&s->listener);
    platform_mutex_destroy(&s->mutex);
}

static int hs_hits(hs_srv_t *s, size_t route)
{
    int hits;

    platform_mutex_lock(&s->mutex);
    hits = s->routes[route].hits;
    platform_mutex_unlock(&s->mutex);
    return hits;
}

static bool v43_wait_result(tui_web_t *w, tui_web_result_t *out, uint32_t timeout_ms)
{
    const uint64_t deadline = platform_now_ms() + timeout_ms;

    while (!tui_web_take_result(w, out)) {
        if (platform_now_ms() >= deadline) {
            return false;
        }
        platform_sleep_ms(10U);
    }
    return true;
}

static tui_web_request_t v43_request(tui_web_kind_t kind, uint64_t request_id, const char *id)
{
    tui_web_request_t req;

    memset(&req, 0, sizeof(req));
    req.kind = kind;
    req.request_id = request_id;
    (void)snprintf(req.id, sizeof(req.id), "%s", id);
    return req;
}

static void test_v43_web_worker(void)
{
    static const char k_artists[] =
        "{\"artists\":{\"limit\":50,\"total\":2,\"cursors\":{\"after\":null},\"items\":["
        "{\"id\":\"ArtA\",\"uri\":\"spotify:artist:ArtA\",\"name\":\"Artist A\",\"genres\":[\"rock\"]},"
        "{\"id\":\"ArtB\",\"uri\":\"spotify:artist:ArtB\",\"name\":\"Artist B\",\"genres\":[]}]}}";
    static const char k_forbidden[] = "{\"error\":{\"status\":403,\"message\":\"Forbidden\"}}";
    static const char k_limited[] = "{\"error\":{\"status\":429,\"message\":\"API rate limit exceeded\"}}";
    static const char k_slow[] = "{\"limit\":50,\"offset\":0,\"total\":0,\"next\":null,\"items\":[]}";
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    hs_srv_t srv;
    spotify_config_t cfg;
    spotify_credentials_t creds;
    tui_web_t worker;
    tui_web_t idle;
    tui_web_result_t res;
    tui_web_request_t req;
    char err[SPOTIFY_ERR_CAP];
    char dir[512];
    char file[512];
    char url[64];
    const spotify_page_info_t *info = NULL;
    const void *items = NULL;
    uint64_t t0;

    CHECK(platform_net_init() == 0);
    CHECK(http_client_global_init() == 0);
    memset(&srv, 0, sizeof(srv));
    srv.routes[0] = (hs_route_t){"/v1/me/following", 200, k_artists, "", 0U, 0};
    srv.routes[1] = (hs_route_t){"/v1/playlists/Pl1/items", 403, k_forbidden, "", 0U, 0};
    srv.routes[2] = (hs_route_t){"/v1/me/shows", 429, k_limited, "Retry-After: 7\r\n", 0U, 0};
    srv.routes[3] = (hs_route_t){"/v1/me/playlists", 200, k_slow, "", 2500U, 0};
    srv.route_count = 4U;
    CHECK(hs_start(&srv));
    (void)snprintf(url, sizeof(url), "http://127.0.0.1:%u", (unsigned)srv.port);
    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    set_env_var("SPOTIC_WEB_API_URL", url);
    make_path(dir, sizeof(dir), root, "tui-web");
    make_path(file, sizeof(file), dir, "web_auth.json");
    (void)platform_remove_file(file);
    CHECK(spotify_config_init(&cfg, dir, 8000U, err, sizeof(err)) == SPOTIFY_OK && cfg.allow_loopback_http);
    fill_credentials(&creds);
    (void)snprintf(creds.access_token, sizeof(creds.access_token), "%s", "AT-TEST");
    creds.expires_at = (int64_t)time(NULL) + 3600;
    CHECK(spotify_credentials_save(&cfg, &creds, err, sizeof(err)) == SPOTIFY_OK);

    /* Nothing runs before the start: posting is refused, stopping is harmless. */
    memset(&idle, 0, sizeof(idle));
    req = v43_request(TUI_WEB_ARTISTS, 1U, "");
    CHECK(tui_web_post(&idle, &req) == -1 && !tui_web_take_result(&idle, &res));
    tui_web_stop(&idle);

    CHECK(tui_web_start(&worker, &cfg, 0U) == 0);
    CHECK(tui_web_post(&worker, &(tui_web_request_t){.kind = TUI_WEB_KIND_COUNT}) == -1); /* an unknown kind */
    req = v43_request(TUI_WEB_ARTISTS, 1U, "");
    memset(req.id, 'a', sizeof(req.id)); /* an id without a terminator */
    CHECK(tui_web_post(&worker, &req) == -1);

    /* Answers come back in order, each with its own request_id. */
    req = v43_request(TUI_WEB_ARTISTS, 11U, "");
    CHECK(tui_web_post(&worker, &req) == 0);
    req = v43_request(TUI_WEB_PLAYLIST_ITEMS, 12U, "Pl1");
    CHECK(tui_web_post(&worker, &req) == 0);
    req = v43_request(TUI_WEB_SHOWS, 13U, "");
    CHECK(tui_web_post(&worker, &req) == 0);
    req = v43_request(TUI_WEB_SHOWS, 14U, "");
    CHECK(tui_web_post(&worker, &req) == 0);

    CHECK(v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 11U && res.kind == TUI_WEB_ARTISTS && res.status == SPOTIFY_OK);
    CHECK(tui_web_result_page(&res, &info, &items) && info->count == 2U && !info->has_next);
    CHECK_STR(((const spotify_artist_t *)items)[0].name, "Artist A");
    platform_mutex_lock(&srv.mutex);
    CHECK_STR(srv.last_auth, "Bearer AT-TEST");
    platform_mutex_unlock(&srv.mutex);
    tui_web_result_free(&res);
    tui_web_result_free(&res); /* idempotent */

    CHECK(v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 12U && res.kind == TUI_WEB_PLAYLIST_ITEMS && res.status == SPOTIFY_ERR_PROTOCOL && res.http_status == 403L);
    CHECK(!tui_web_result_page(&res, &info, &items));
    tui_web_result_free(&res);

    CHECK(v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 13U && res.http_status == 429L && res.retry_after_s == 7U && strstr(res.error, "Retry after 7s") != NULL);
    tui_web_result_free(&res);

    /* After a 429 the worker stays quiet: the next request is answered without touching the server. */
    CHECK(v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 14U && res.http_status == 429L && res.retry_after_s >= 1U && res.retry_after_s <= 7U);
    CHECK(strstr(res.error, "rate limit") != NULL);
    CHECK(hs_hits(&srv, 2U) == 1);
    tui_web_result_free(&res);
    CHECK(!tui_web_take_result(&worker, &res));

    /* Stopping aborts the request in flight instead of waiting for the slow answer. */
    tui_web_stop(&worker);
    CHECK(tui_web_start(&worker, &cfg, 0U) == 0);
    req = v43_request(TUI_WEB_PLAYLISTS, 21U, "");
    CHECK(tui_web_post(&worker, &req) == 0);
    {
        const uint64_t deadline = platform_now_ms() + 5000U;

        while (hs_hits(&srv, 3U) == 0 && platform_now_ms() < deadline) {
            platform_sleep_ms(10U);
        }
    }
    CHECK(hs_hits(&srv, 3U) == 1);
    t0 = platform_now_ms();
    tui_web_stop(&worker);
    CHECK(platform_now_ms() - t0 < 2200U); /* the server would have kept it waiting for 2.5 s */
    tui_web_stop(&worker);                 /* idempotent */

    /* Without a usable login every request fails cleanly and nothing is sent. */
    make_path(dir, sizeof(dir), root, "tui-web-nologin");
    make_path(file, sizeof(file), dir, "web_auth.json");
    (void)platform_remove_file(file);
    CHECK(spotify_config_init(&cfg, dir, 8000U, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(tui_web_start(&worker, &cfg, 0U) == 0);
    req = v43_request(TUI_WEB_ARTISTS, 31U, "");
    CHECK(tui_web_post(&worker, &req) == 0);
    CHECK(v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 31U && res.status == SPOTIFY_ERR_PROTOCOL && strstr(res.error, "auth-login") != NULL);
    CHECK(hs_hits(&srv, 0U) == 1); /* only the request of the first worker */
    tui_web_result_free(&res);
    tui_web_stop(&worker);
    (void)platform_remove_dir_recursive(dir);
    make_path(dir, sizeof(dir), root, "tui-web");
    (void)platform_remove_dir_recursive(dir);

    hs_stop(&srv);
    set_env_var("SPOTIC_WEB_API_URL", NULL);
    http_client_global_cleanup();
    platform_net_cleanup();
}

/** Pacing of the Web API worker: a pause between two requests, none for the first or for a local answer, and a stop ends it. */
static void test_web_pacing(void)
{
    static const char k_artists[] = "{\"artists\":{\"limit\":50,\"total\":0,\"cursors\":{\"after\":null},\"items\":[]}}";
    static const char k_limited[] = "{\"error\":{\"status\":429,\"message\":\"API rate limit exceeded\"}}";
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    hs_srv_t srv;
    spotify_config_t cfg;
    spotify_credentials_t creds;
    tui_web_t worker;
    tui_web_result_t res;
    tui_web_request_t req;
    char err[SPOTIFY_ERR_CAP];
    char dir[512];
    char file[512];
    char url[64];
    uint64_t t0;
    unsigned i;

    CHECK(TUI_WEB_MIN_GAP_MS >= 10000U && TUI_WEB_MIN_GAP_MS <= TUI_WEB_MIN_GAP_MAX_MS); /* what the user asked for */
    CHECK(platform_net_init() == 0);
    CHECK(http_client_global_init() == 0);
    memset(&srv, 0, sizeof(srv));
    srv.routes[0] = (hs_route_t){"/v1/me/following", 200, k_artists, "", 0U, 0};
    srv.routes[1] = (hs_route_t){"/v1/me/shows", 429, k_limited, "Retry-After: 30\r\n", 0U, 0};
    srv.routes[2] = (hs_route_t){"/v1/me/playlists", 429, k_limited, "Retry-After: 3600\r\n", 0U, 0};
    srv.route_count = 3U;
    CHECK(hs_start(&srv));
    (void)snprintf(url, sizeof(url), "http://127.0.0.1:%u", (unsigned)srv.port);
    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    set_env_var("SPOTIC_WEB_API_URL", url);
    make_path(dir, sizeof(dir), root, "tui-web-pace");
    make_path(file, sizeof(file), dir, "web_auth.json");
    (void)platform_remove_file(file);
    CHECK(spotify_config_init(&cfg, dir, 8000U, err, sizeof(err)) == SPOTIFY_OK);
    fill_credentials(&creds);
    (void)snprintf(creds.access_token, sizeof(creds.access_token), "%s", "AT-TEST");
    creds.expires_at = (int64_t)time(NULL) + 3600;
    CHECK(spotify_credentials_save(&cfg, &creds, err, sizeof(err)) == SPOTIFY_OK);

    /* Four requests posted together leave the worker at least 3 pauses apart; the first one is not delayed. */
    CHECK(tui_web_start(&worker, &cfg, 300U) == 0);
    t0 = platform_now_ms();
    for (i = 0U; i < 4U; ++i) {
        req = v43_request(TUI_WEB_ARTISTS, 1U + i, "");
        CHECK(tui_web_post(&worker, &req) == 0);
    }
    CHECK(v43_wait_result(&worker, &res, 8000U) && res.request_id == 1U && res.status == SPOTIFY_OK);
    CHECK(platform_now_ms() - t0 < 290U); /* a pause is never added before the first call */
    tui_web_result_free(&res);
    for (i = 2U; i <= 4U; ++i) {
        CHECK(v43_wait_result(&worker, &res, 8000U) && res.request_id == i && res.status == SPOTIFY_OK);
        tui_web_result_free(&res);
    }
    CHECK(platform_now_ms() - t0 >= 900U && hs_hits(&srv, 0U) == 4);
    tui_web_stop(&worker);

    /* A request after a long pause goes out at once, and the pause counts from the end of the previous one. */
    CHECK(tui_web_start(&worker, &cfg, 300U) == 0);
    req = v43_request(TUI_WEB_ARTISTS, 11U, "");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    tui_web_result_free(&res);
    platform_sleep_ms(400U);
    t0 = platform_now_ms();
    req = v43_request(TUI_WEB_ARTISTS, 12U, "");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U) && res.status == SPOTIFY_OK);
    CHECK(platform_now_ms() - t0 < 290U);
    tui_web_result_free(&res);
    tui_web_stop(&worker);

    /* A 429 starts the Retry-After silence: the answers given from then on are local and are not paced. */
    CHECK(tui_web_start(&worker, &cfg, 2000U) == 0);
    req = v43_request(TUI_WEB_SHOWS, 21U, "");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U) && res.http_status == 429L);
    tui_web_result_free(&res);
    t0 = platform_now_ms();
    for (i = 0U; i < 3U; ++i) {
        req = v43_request(TUI_WEB_ARTISTS, 22U + i, "");
        CHECK(tui_web_post(&worker, &req) == 0);
    }
    for (i = 0U; i < 3U; ++i) {
        CHECK(v43_wait_result(&worker, &res, 8000U) && res.http_status == 429L && strstr(res.error, "waiting") != NULL);
        tui_web_result_free(&res);
    }
    CHECK(platform_now_ms() - t0 < 1500U && hs_hits(&srv, 1U) == 1 && hs_hits(&srv, 0U) == 6);
    tui_web_stop(&worker);

    /* A long Retry-After is obeyed whole, for every kind of request (it used to be cut to 5 minutes). */
    CHECK(tui_web_start(&worker, &cfg, 0U) == 0);
    req = v43_request(TUI_WEB_PLAYLISTS, 41U, "");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    CHECK(res.http_status == 429L && res.retry_after_s == 3600U);
    CHECK(strstr(res.error, "Retry after 3600s (about 1h 0m)") != NULL);
    tui_web_result_free(&res);
    platform_sleep_ms(1100U); /* the answers below must count the time already gone */
    for (i = 0U; i < 2U; ++i) {
        req = v43_request((i == 0U) ? TUI_WEB_ARTISTS : TUI_WEB_PLAYLISTS, 42U + i, "");
        CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
        CHECK(res.http_status == 429L && res.retry_after_s >= 3590U && res.retry_after_s <= 3599U);
        CHECK(strstr(res.error, "waiting 59m ") != NULL);
        tui_web_result_free(&res);
    }
    CHECK(hs_hits(&srv, 2U) == 1 && hs_hits(&srv, 0U) == 6);
    tui_web_stop(&worker);

    /* A longer pause than the maximum is cut to it. */
    CHECK(tui_web_start(&worker, &cfg, 4000000U) == 0 && worker.min_gap_ms == TUI_WEB_MIN_GAP_MAX_MS);
    tui_web_stop(&worker);

    /* Quitting during a pause does not wait for it. */
    CHECK(tui_web_start(&worker, &cfg, TUI_WEB_MIN_GAP_MAX_MS) == 0);
    req = v43_request(TUI_WEB_ARTISTS, 31U, "");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    tui_web_result_free(&res);
    req = v43_request(TUI_WEB_ARTISTS, 32U, "");
    CHECK(tui_web_post(&worker, &req) == 0);
    platform_sleep_ms(200U); /* the worker is now in its pause */
    t0 = platform_now_ms();
    tui_web_stop(&worker);
    CHECK(platform_now_ms() - t0 < 3000U && hs_hits(&srv, 0U) == 7);

    (void)platform_remove_dir_recursive(dir);
    hs_stop(&srv);
    set_env_var("SPOTIC_WEB_API_URL", NULL);
    http_client_global_cleanup();
    platform_net_cleanup();
}

static void run_iteration_4_3_tests(void)
{
    test_v43_cache();
    test_v43_artists_drill_down();
    test_v43_visible_lists_survive_eviction();
    test_v43_cursor_and_paging();
    test_v43_stale_expiry_and_errors();
    test_v43_playlists();
    test_v43_podcasts_and_radio();
    test_v43_panels_text();
    test_v43_render();
    test_v43_shows_scrolling();
    test_v43_web_worker();
    test_web_pacing();
}

/* ================================================================== Iteration 4.4: search */

/** Types `text` (UTF-8; a blank is the Space key) through the key map, as the user would. */
static void v44_type(tui_app_t *app, const char *text)
{
    size_t i = 0U;

    while (text[i] != '\0') {
        tui_input_event_t ev;
        tui_scmd_t cmd;
        const unsigned char lead = (unsigned char)text[i];
        size_t n = 1U;

        if (text[i] == ' ') {
            ev = key_of(TUI_KEY_SPACE);
        } else {
            if (lead >= 0xF0U) {
                n = 4U;
            } else if (lead >= 0xE0U) {
                n = 3U;
            } else if (lead >= 0xC0U) {
                n = 2U;
            }
            ev = key_of(TUI_KEY_CHAR);
            memcpy(ev.utf8, text + i, n);
            ev.utf8_len = (uint8_t)n;
        }
        (void)tui_app_handle_key(app, &ev, &cmd);
        i += n;
    }
}

static tui_input_event_t v44_utf8(const char *bytes)
{
    tui_input_event_t ev = key_of(TUI_KEY_CHAR);

    ev.utf8_len = (uint8_t)strlen(bytes);
    memcpy(ev.utf8, bytes, ev.utf8_len);
    return ev;
}

/** The search page of `counts[type]` items from index `first` on, built like the 4.3 lists (+ the search-only ids). */
static bool v44_feed_search(tui_app_t *app, const unsigned counts[TUI_SEARCH_TYPES], unsigned first, bool has_next)
{
    tui_web_request_t req;
    tui_web_result_t res;
    spotify_search_result_t *r = &res.page.search;
    unsigned i;
    bool applied;

    if (!v43_take(&app->views, TUI_WEB_SEARCH, "", &req)) {
        return false;
    }
    memset(&res, 0, sizeof(res));
    res.request_id = req.request_id;
    res.kind = TUI_WEB_SEARCH;
    res.status = SPOTIFY_OK;
    r->tracks.items = (spotify_track_t *)calloc(counts[TUI_SR_TRACKS] + 1U, sizeof(spotify_track_t));
    r->artists.items = (spotify_artist_t *)calloc(counts[TUI_SR_ARTISTS] + 1U, sizeof(spotify_artist_t));
    r->albums.items = (spotify_album_t *)calloc(counts[TUI_SR_ALBUMS] + 1U, sizeof(spotify_album_t));
    r->playlists.items = (spotify_playlist_t *)calloc(counts[TUI_SR_PLAYLISTS] + 1U, sizeof(spotify_playlist_t));
    r->shows.items = (spotify_show_t *)calloc(counts[TUI_SR_SHOWS] + 1U, sizeof(spotify_show_t));
    r->episodes.items = (spotify_episode_t *)calloc(counts[TUI_SR_EPISODES] + 1U, sizeof(spotify_episode_t));
    if (r->tracks.items == NULL || r->artists.items == NULL || r->albums.items == NULL || r->playlists.items == NULL ||
        r->shows.items == NULL || r->episodes.items == NULL) {
        tui_web_result_free(&res);
        return false;
    }
    for (i = 0U; i < counts[TUI_SR_TRACKS]; ++i) {
        spotify_track_t *t = &r->tracks.items[i];

        v43_item(TUI_WEB_ALBUM_TRACKS, t, first + i);
        v43_id(TUI_WEB_ARTIST_ALBUMS, first + i, t->album_id, sizeof(t->album_id));
        v43_id(TUI_WEB_ARTISTS, first + i, t->artist_id, sizeof(t->artist_id));
        (void)snprintf(t->album, sizeof(t->album), "Album %u", first + i);
        (void)snprintf(t->artist_name, sizeof(t->artist_name), "Artist %u", first + i);
        (void)snprintf(t->artists, sizeof(t->artists), "Artist %u, Guest", first + i);
    }
    for (i = 0U; i < counts[TUI_SR_ARTISTS]; ++i) {
        v43_item(TUI_WEB_ARTISTS, &r->artists.items[i], first + i);
    }
    for (i = 0U; i < counts[TUI_SR_ALBUMS]; ++i) {
        spotify_album_t *a = &r->albums.items[i];

        v43_item(TUI_WEB_ARTIST_ALBUMS, a, first + i);
        v43_id(TUI_WEB_ARTISTS, first + i, a->artist_id, sizeof(a->artist_id));
        (void)snprintf(a->artist_name, sizeof(a->artist_name), "Artist %u", first + i);
        (void)snprintf(a->artists, sizeof(a->artists), "Artist %u", first + i);
    }
    for (i = 0U; i < counts[TUI_SR_PLAYLISTS]; ++i) {
        v43_item(TUI_WEB_PLAYLISTS, &r->playlists.items[i], first + i);
    }
    for (i = 0U; i < counts[TUI_SR_SHOWS]; ++i) {
        v43_item(TUI_WEB_SHOWS, &r->shows.items[i], first + i);
    }
    for (i = 0U; i < counts[TUI_SR_EPISODES]; ++i) {
        v43_item(TUI_WEB_SHOW_EPISODES, &r->episodes.items[i], first + i);
    }
    r->tracks.info.count = counts[TUI_SR_TRACKS];
    r->artists.info.count = counts[TUI_SR_ARTISTS];
    r->albums.info.count = counts[TUI_SR_ALBUMS];
    r->playlists.info.count = counts[TUI_SR_PLAYLISTS];
    r->shows.info.count = counts[TUI_SR_SHOWS];
    r->episodes.info.count = counts[TUI_SR_EPISODES];
    r->has_next = has_next;
    r->next_offset = first + 5U;
    applied = tui_search_apply_result(&app->search, &res);
    tui_web_result_free(&res);
    return applied;
}

/** Opens the box, types `query` and presses Enter. The request stays in the outbox. */
static void v44_search(tui_app_t *app, const char *query)
{
    tui_web_request_t stale;

    while (v43_take(&app->views, TUI_WEB_SEARCH, "", &stale)) { /* an earlier search nobody answered */
    }
    v43_ch(app, 'f');
    v44_type(app, query);
    v43_tap(app, TUI_KEY_ENTER);
}

static const unsigned k_v44_five[TUI_SEARCH_TYPES] = {5U, 5U, 5U, 5U, 5U, 5U};
static const unsigned k_v44_two[TUI_SEARCH_TYPES] = {2U, 2U, 2U, 2U, 2U, 2U};

/** Line number of the selected row of `s` (the item or "Load more" line that carries it). */
static bool v44_selected_line(const tui_search_t *s, size_t *line)
{
    size_t i;
    tui_search_line_t ln;

    for (i = 0U; tui_search_line(s, i, &ln); ++i) {
        if ((ln.kind == TUI_SL_ITEM || ln.kind == TUI_SL_MORE) && ln.row == s->selected) {
            *line = i;
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------------------- editing */

static void test_v44_editing(void)
{
    tui_search_t s;
    tui_input_event_t ev;
    size_t i;

    tui_search_init(&s);
    CHECK(!tui_search_active(&s) && s.mode == TUI_SEARCH_OFF);
    tui_search_open(&s);
    CHECK(s.mode == TUI_SEARCH_INPUT && s.text[0] == '\0' && s.cursor == 0U);

    /* ASCII, 2-byte, 3-byte and 4-byte characters go in at the cursor. */
    ev = key_char('a');
    CHECK(tui_search_edit(&s, &ev));
    ev = key_of(TUI_KEY_SPACE);
    CHECK(tui_search_edit(&s, &ev));
    ev = v44_utf8("\xC3\xA9");
    CHECK(tui_search_edit(&s, &ev));
    ev = v44_utf8("\xE3\x82\xB5");
    CHECK(tui_search_edit(&s, &ev));
    ev = v44_utf8("\xF0\x9F\x98\x80");
    CHECK(tui_search_edit(&s, &ev));
    CHECK_STR(s.text, "a \xC3\xA9\xE3\x82\xB5\xF0\x9F\x98\x80");
    CHECK(s.cursor == strlen(s.text) && s.cursor == 11U);

    /* Backspace removes one whole character, whatever its width: the text is always valid UTF-8. */
    ev = key_of(TUI_KEY_BACKSPACE);
    CHECK(tui_search_edit(&s, &ev));
    CHECK_STR(s.text, "a \xC3\xA9\xE3\x82\xB5");
    CHECK(tui_search_edit(&s, &ev));
    CHECK_STR(s.text, "a \xC3\xA9"); /* the 3-byte character left in one go, no orphan byte */
    CHECK(tui_search_edit(&s, &ev));
    CHECK_STR(s.text, "a ");
    CHECK(tui_search_edit(&s, &ev) && tui_search_edit(&s, &ev));
    CHECK(s.text[0] == '\0' && s.cursor == 0U && !tui_search_edit(&s, &ev));

    /* Left and Right walk character boundaries, Home and End the ends; nothing changes at an end. */
    (void)snprintf(s.text, sizeof(s.text), "%s", "a\xC3\xA9\xE3\x82\xB5\xF0\x9F\x98\x80z");
    s.cursor = strlen(s.text);
    ev = key_of(TUI_KEY_LEFT);
    CHECK(tui_search_edit(&s, &ev) && s.cursor == 10U); /* before z */
    CHECK(tui_search_edit(&s, &ev) && s.cursor == 6U);  /* before the emoji */
    CHECK(tui_search_edit(&s, &ev) && s.cursor == 3U);  /* before the 3-byte character */
    CHECK(tui_search_edit(&s, &ev) && s.cursor == 1U);  /* before the 2-byte one */
    CHECK(tui_search_edit(&s, &ev) && s.cursor == 0U && !tui_search_edit(&s, &ev));
    ev = key_of(TUI_KEY_RIGHT);
    CHECK(tui_search_edit(&s, &ev) && s.cursor == 1U && tui_search_edit(&s, &ev) && s.cursor == 3U);
    ev = key_of(TUI_KEY_END);
    CHECK(tui_search_edit(&s, &ev) && s.cursor == 11U && !tui_search_edit(&s, &ev));
    ev = key_of(TUI_KEY_RIGHT);
    CHECK(!tui_search_edit(&s, &ev));
    ev = key_of(TUI_KEY_HOME);
    CHECK(tui_search_edit(&s, &ev) && s.cursor == 0U && !tui_search_edit(&s, &ev));

    /* Delete removes the character under the cursor, again whole; Backspace works in the middle too. */
    ev = key_of(TUI_KEY_DELETE);
    CHECK(tui_search_edit(&s, &ev));
    CHECK_STR(s.text, "\xC3\xA9\xE3\x82\xB5\xF0\x9F\x98\x80z");
    CHECK(tui_search_edit(&s, &ev));
    CHECK_STR(s.text, "\xE3\x82\xB5\xF0\x9F\x98\x80z");
    s.cursor = 3U;
    ev = key_of(TUI_KEY_BACKSPACE);
    CHECK(tui_search_edit(&s, &ev));
    CHECK_STR(s.text, "\xF0\x9F\x98\x80z");
    ev = key_char('X');
    CHECK(tui_search_edit(&s, &ev)); /* inserted at the cursor (0), not appended */
    CHECK_STR(s.text, "X\xF0\x9F\x98\x80z");
    s.cursor = strlen(s.text);
    ev = key_of(TUI_KEY_DELETE);
    CHECK(!tui_search_edit(&s, &ev));

    /* Keys that are not editing keys are ignored; so is a character that is not printable. */
    ev = key_of(TUI_KEY_UP);
    CHECK(!tui_search_edit(&s, &ev));
    ev = key_of(TUI_KEY_TAB);
    CHECK(!tui_search_edit(&s, &ev));
    ev = key_of(TUI_KEY_CHAR);
    CHECK(!tui_search_edit(&s, &ev)); /* an empty character */
    ev = key_char('\x01');
    CHECK(!tui_search_edit(&s, &ev));

    /* The limit is in bytes; a character that does not fit is refused whole, never cut. */
    s.text[0] = '\0';
    s.cursor = 0U;
    ev = key_char('a');
    for (i = 0U; i < SPOTIFY_SEARCH_QUERY_MAX - 1U; ++i) {
        CHECK(tui_search_edit(&s, &ev));
    }
    CHECK(strlen(s.text) == SPOTIFY_SEARCH_QUERY_MAX - 1U);
    ev = v44_utf8("\xC3\xA9");
    CHECK(!tui_search_edit(&s, &ev) && strlen(s.text) == SPOTIFY_SEARCH_QUERY_MAX - 1U);
    ev = key_char('b');
    CHECK(tui_search_edit(&s, &ev) && strlen(s.text) == SPOTIFY_SEARCH_QUERY_MAX);
    ev = key_char('c');
    CHECK(!tui_search_edit(&s, &ev) && strlen(s.text) == SPOTIFY_SEARCH_QUERY_MAX);
    ev = key_of(TUI_KEY_SPACE);
    CHECK(!tui_search_edit(&s, &ev));
    CHECK(spotify_search_query_valid(s.text)); /* what fits is always a query the API accepts */
    s.text[0] = '\0';
    s.cursor = 0U;
    ev = key_char('a');
    for (i = 0U; i < SPOTIFY_SEARCH_QUERY_MAX - 2U; ++i) {
        CHECK(tui_search_edit(&s, &ev));
    }
    ev = v44_utf8("\xC3\xA9");
    CHECK(tui_search_edit(&s, &ev) && strlen(s.text) == SPOTIFY_SEARCH_QUERY_MAX);
    ev = v44_utf8("\xE3\x82\xB5");
    CHECK(!tui_search_edit(&s, &ev) && strlen(s.text) == SPOTIFY_SEARCH_QUERY_MAX);
    tui_search_free(&s);

    /* The length of a character never runs past the terminator, even for a cut sequence. */
    CHECK(tui_text_char_len("", 0U) == 0U && tui_text_char_len("a", 1U) == 0U);
    CHECK(tui_text_char_len("a\xC3\xA9", 1U) == 2U && tui_text_char_len("\xF0\x9F\x98\x80", 0U) == 4U);
    CHECK(tui_text_char_len("a\xE3\x82", 1U) == 2U && tui_text_char_len("\xF0", 0U) == 1U);
}

/* ------------------------------------------------------------- the keyboard while typing */

static void test_v44_typing_keys(void)
{
    tui_app_t app;
    tui_scmd_t cmd;
    tui_input_event_t ev;
    const char *letters = "apqstrhfcQSTH/";
    size_t i;

    v43_app_init(&app, 80U, 24U, false);
    app.views.outbox_count = 0U; /* the request of the start list is not part of this test */
    app.section = TUI_SECTION_PLAYLISTS;
    app_set_state(&app, "playing", false, SOLOIST_REPEAT_OFF);
    CHECK(press_none(&app, key_char('f')) && app.search.mode == TUI_SEARCH_INPUT && app.section == TUI_SECTION_PLAYLISTS);

    /* Every shortcut is text now: no command, no quit, no section change. */
    for (i = 0U; letters[i] != '\0'; ++i) {
        CHECK(press_none(&app, key_char(letters[i])) && !app.should_quit);
    }
    CHECK(press_none(&app, key_of(TUI_KEY_SPACE)) && !app.should_quit);
    CHECK_STR(app.search.text, "apqstrhfcQSTH/ ");
    CHECK(app.section == TUI_SECTION_PLAYLISTS && app.search.mode == TUI_SEARCH_INPUT && !app.help_open);

    /* Left and Right edit the text, they do not skip tracks. */
    ev = key_of(TUI_KEY_LEFT);
    CHECK(!press(&app, ev, &cmd) && cmd.kind != TUI_SCMD_SKIP_PREV && app.search.cursor == strlen(app.search.text) - 1U);
    ev = key_of(TUI_KEY_RIGHT);
    CHECK(!press(&app, ev, &cmd) && cmd.kind != TUI_SCMD_SKIP_NEXT && app.search.cursor == strlen(app.search.text));

    /* Navigation keys do nothing at all: neither the focus nor the cursors move, the text is untouched. */
    app.focus = TUI_FOCUS_LEFT;
    CHECK(press_none(&app, key_of(TUI_KEY_TAB)) && app.focus == TUI_FOCUS_LEFT);
    CHECK(press_none(&app, key_of(TUI_KEY_UP)) && press_none(&app, key_of(TUI_KEY_DOWN)) &&
          press_none(&app, key_of(TUI_KEY_PGUP)) && press_none(&app, key_of(TUI_KEY_PGDN)));
    CHECK_STR(app.search.text, "apqstrhfcQSTH/ ");
    CHECK(tui_views_nav(&app.views, TUI_SECTION_PLAYLISTS)->cur[0][TUI_FOCUS_LEFT].selected == 0U);

    /* Ctrl+C always quits; Help opens with F1 and gives the box back untouched. */
    CHECK(press_none(&app, key_of(TUI_KEY_F1)) && app.help_open);
    CHECK(press_none(&app, key_char('h')) && !app.help_open && app.search.mode == TUI_SEARCH_INPUT);
    CHECK_STR(app.search.text, "apqstrhfcQSTH/ ");
    CHECK(press_none(&app, key_of(TUI_KEY_F1)) && press_none(&app, key_of(TUI_KEY_ESC)) && !app.help_open &&
          app.search.mode == TUI_SEARCH_INPUT);
    CHECK(press_none(&app, key_of(TUI_KEY_CTRL_C)) && app.should_quit);
    app.should_quit = false;

    /* Enter on a text that is not a query asks for one and sends nothing. */
    app.search.text[0] = '\0';
    app.search.cursor = 0U;
    app.toast_until_ms = 0U;
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && app.search.mode == TUI_SEARCH_INPUT && app.views.outbox_count == 0U);
    CHECK(tui_app_toast_active(&app, app.now_ms) && strstr(app.toast, "Type something") != NULL);
    v44_type(&app, "   ");
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && app.search.mode == TUI_SEARCH_INPUT && app.views.outbox_count == 0U);
    CHECK(app.search.state == TUI_SEARCH_IDLE && app.search.inflight_id == 0U);

    /* Esc closes the search, forgets the text and leaves the focus on the left panel. */
    app.focus = TUI_FOCUS_RIGHT;
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && app.search.mode == TUI_SEARCH_OFF && app.focus == TUI_FOCUS_LEFT);
    CHECK(app.search.text[0] == '\0' && app.section == TUI_SECTION_PLAYLISTS && !app.should_quit);
    CHECK(press_none(&app, key_char('q')) && app.should_quit); /* outside the box Q quits again */
    tui_app_free(&app);
}

/* ---------------------------------------------------------------------- the results list */

static void test_v44_results_navigation(void)
{
    tui_app_t app;
    tui_search_t *s;
    size_t line;
    size_t last_row;
    uint64_t old_id;
    unsigned step;

    v43_app_init(&app, 80U, 24U, false);
    s = &app.search;
    v44_search(&app, "daft punk");
    CHECK(s->mode == TUI_SEARCH_RESULTS && s->state == TUI_SEARCH_LOADING && s->inflight_id != 0U);
    CHECK(v43_find(&app.views, TUI_WEB_SEARCH, "") == 0);
    CHECK(app.views.outbox[0].kind == TUI_WEB_SEARCH && app.views.outbox[0].offset == 0U &&
          strcmp(app.views.outbox[0].query, "daft punk") == 0 && app.views.outbox[0].request_id == s->inflight_id);

    /* While the first page loads there is nothing to select and Enter does nothing. */
    CHECK(tui_search_rows(s) == 0U && tui_search_enter(s).kind == TUI_SA_NONE);
    CHECK(press_none(&app, key_of(TUI_KEY_DOWN)) && press_none(&app, key_of(TUI_KEY_ENTER)) && app.views.outbox_count == 1U);
    old_id = s->inflight_id;

    CHECK(v44_feed_search(&app, k_v44_five, 0U, true));
    CHECK(s->state == TUI_SEARCH_READY && s->has_next && s->next_offset == 5U);
    last_row = tui_search_rows(s) - 1U;
    CHECK(tui_search_rows(s) == 31U && last_row == 30U && tui_search_line_count(s) == 6U * 7U + 1U);
    CHECK(s->viewport == 16U);

    /* A line is a heading, five items and a blank, six times; the "Load more" row comes last. */
    {
        tui_search_line_t ln;

        CHECK(tui_search_line(s, 0U, &ln) && ln.kind == TUI_SL_HEADING && ln.type == TUI_SR_TRACKS);
        CHECK(tui_search_line(s, 1U, &ln) && ln.kind == TUI_SL_ITEM && ln.type == TUI_SR_TRACKS && ln.index == 0U && ln.row == 0U);
        CHECK(tui_search_line(s, 5U, &ln) && ln.kind == TUI_SL_ITEM && ln.index == 4U && ln.row == 4U);
        CHECK(tui_search_line(s, 6U, &ln) && ln.kind == TUI_SL_BLANK);
        CHECK(tui_search_line(s, 7U, &ln) && ln.kind == TUI_SL_HEADING && ln.type == TUI_SR_ARTISTS);
        CHECK(tui_search_line(s, 8U, &ln) && ln.kind == TUI_SL_ITEM && ln.type == TUI_SR_ARTISTS && ln.row == 5U);
        CHECK(tui_search_line(s, 42U, &ln) && ln.kind == TUI_SL_MORE && ln.row == 30U);
        CHECK(!tui_search_line(s, 43U, &ln));
    }

    /* Down walks every selectable row, never lands on a heading or a blank, and keeps the row (and the heading of
     * its section) in view. */
    CHECK(s->selected == 0U && v44_selected_line(s, &line) && line == 1U && s->scroll_top == 0U);
    for (step = 1U; step <= last_row; ++step) {
        tui_search_line_t ln;

        CHECK(press_none(&app, key_of(TUI_KEY_DOWN)) && s->selected == step);
        CHECK(v44_selected_line(s, &line));
        CHECK(tui_search_line(s, line, &ln) && (ln.kind == TUI_SL_ITEM || ln.kind == TUI_SL_MORE));
        CHECK(line >= s->scroll_top && line < s->scroll_top + s->viewport);
        if (ln.kind == TUI_SL_ITEM && ln.index == 0U) {
            CHECK(line - 1U >= s->scroll_top); /* the first result of a section keeps its heading visible */
        }
    }
    CHECK(press_none(&app, key_of(TUI_KEY_DOWN)) && s->selected == last_row);
    CHECK(s->scroll_top + s->viewport == tui_search_line_count(s)); /* no blank space under the last line */
    for (step = (unsigned)last_row; step > 0U; --step) {
        CHECK(press_none(&app, key_of(TUI_KEY_UP)) && s->selected == step - 1U);
        CHECK(v44_selected_line(s, &line) && line >= s->scroll_top && line < s->scroll_top + s->viewport);
    }
    CHECK(s->selected == 0U && s->scroll_top == 0U);
    CHECK(press_none(&app, key_of(TUI_KEY_UP)) && s->selected == 0U);

    /* PgDn and PgUp move by a page of rows (viewport - 1) and stop at the ends. */
    CHECK(press_none(&app, key_of(TUI_KEY_PGDN)) && s->selected == 15U);
    CHECK(v44_selected_line(s, &line) && line >= s->scroll_top && line < s->scroll_top + s->viewport);
    CHECK(press_none(&app, key_of(TUI_KEY_PGDN)) && press_none(&app, key_of(TUI_KEY_PGDN)) && s->selected == last_row);
    CHECK(press_none(&app, key_of(TUI_KEY_PGUP)) && s->selected == last_row - 15U);
    CHECK(press_none(&app, key_of(TUI_KEY_PGUP)) && press_none(&app, key_of(TUI_KEY_PGUP)) && s->selected == 0U);

    /* Tab has nowhere to go; Enter on "Load more" asks for the next page and Down/Up still work while it loads. */
    app.focus = TUI_FOCUS_LEFT;
    CHECK(press_none(&app, key_of(TUI_KEY_TAB)) && app.focus == TUI_FOCUS_LEFT && s->mode == TUI_SEARCH_RESULTS);
    s->selected = last_row;
    tui_search_resize(s, 80U, 24U);
    CHECK(tui_search_enter(s).kind == TUI_SA_MORE);
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && s->loading_more && s->inflight_id != 0U);
    CHECK(v43_find(&app.views, TUI_WEB_SEARCH, "") == 0 && app.views.outbox[0].offset == 5U &&
          strcmp(app.views.outbox[0].query, "daft punk") == 0);
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && app.views.outbox_count == 1U); /* not asked twice */
    CHECK(press_none(&app, key_of(TUI_KEY_UP)) && s->selected == last_row - 1U);

    /* The next page is appended to every type; the old answer (a stale request id) is ignored. */
    CHECK(v44_feed_search(&app, k_v44_five, 5U, false));
    CHECK(s->count[TUI_SR_TRACKS] == 10U && s->count[TUI_SR_EPISODES] == 10U && !s->has_next && !s->loading_more);
    CHECK(tui_search_rows(s) == 60U && tui_search_line_count(s) == 6U * 12U);
    CHECK(((const spotify_track_t *)tui_search_item(s, TUI_SR_TRACKS, 7U))->name[6] == '7');
    {
        tui_web_result_t stale;

        memset(&stale, 0, sizeof(stale));
        stale.kind = TUI_WEB_SEARCH;
        stale.request_id = old_id;
        CHECK(!tui_search_apply_result(s, &stale));
    }

    /* F and / go back to the box with the text, keeping what was found; Enter sends the query afresh. */
    v43_ch(&app, 'f');
    CHECK(s->mode == TUI_SEARCH_INPUT && strcmp(s->text, "daft punk") == 0 && s->cursor == 9U && s->count[TUI_SR_TRACKS] == 10U);
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(s->mode == TUI_SEARCH_OFF && s->count[TUI_SR_TRACKS] == 0U && s->text[0] == '\0' && app.focus == TUI_FOCUS_LEFT);
    v44_search(&app, "again");
    CHECK(v44_feed_search(&app, k_v44_two, 0U, false));
    v43_ch(&app, '/');
    CHECK(s->mode == TUI_SEARCH_INPUT && strcmp(s->text, "again") == 0);
    v43_tap(&app, TUI_KEY_BACKSPACE);
    v44_type(&app, "!");
    v43_tap(&app, TUI_KEY_ENTER);
    CHECK(s->mode == TUI_SEARCH_RESULTS && s->state == TUI_SEARCH_LOADING && tui_search_rows(s) == 0U);
    CHECK(v43_find(&app.views, TUI_WEB_SEARCH, "") == 0 && strcmp(app.views.outbox[0].query, "agai!") == 0);

    /* The answer of the query before is dropped while the new one is awaited. */
    {
        tui_web_result_t stale;

        memset(&stale, 0, sizeof(stale));
        stale.kind = TUI_WEB_SEARCH;
        stale.request_id = s->inflight_id - 1U;
        stale.status = SPOTIFY_OK;
        CHECK(!tui_search_apply_result(s, &stale) && s->state == TUI_SEARCH_LOADING);
    }

    /* Esc while loading drops the answer that was on its way. */
    old_id = s->inflight_id;
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(s->mode == TUI_SEARCH_OFF && s->inflight_id == 0U);
    {
        tui_web_result_t late;

        memset(&late, 0, sizeof(late));
        late.kind = TUI_WEB_SEARCH;
        late.request_id = old_id;
        late.status = SPOTIFY_OK;
        CHECK(!tui_search_apply_result(s, &late));
    }

    /* A, P, C and R close the search and choose their section, the focus on the left panel. */
    app.focus = TUI_FOCUS_RIGHT;
    v43_ch(&app, 'p');
    CHECK(s->mode == TUI_SEARCH_OFF && s->count[TUI_SR_TRACKS] == 0U && app.section == TUI_SECTION_PLAYLISTS && app.focus == TUI_FOCUS_LEFT);
    v44_search(&app, "daft punk");
    CHECK(v44_feed_search(&app, k_v44_five, 0U, false));
    v43_ch(&app, 'c');
    CHECK(s->mode == TUI_SEARCH_OFF && app.section == TUI_SECTION_PODCASTS);
    v44_search(&app, "daft punk");
    CHECK(v44_feed_search(&app, k_v44_five, 0U, false));
    v43_ch(&app, 'A');
    CHECK(s->mode == TUI_SEARCH_OFF && app.section == TUI_SECTION_ARTISTS);
    v44_search(&app, "daft punk");
    CHECK(v44_feed_search(&app, k_v44_five, 0U, false));
    v43_ch(&app, 'r');
    CHECK(s->mode == TUI_SEARCH_OFF && app.section == TUI_SECTION_RADIO);
    v43_ch(&app, 'a');
    CHECK(s->mode == TUI_SEARCH_OFF && app.section == TUI_SECTION_ARTISTS);
    v44_search(&app, "daft punk");
    CHECK(v44_feed_search(&app, k_v44_five, 0U, true));
    tui_app_free(&app);
}

/* ---------------------------------------------------------------------- what Enter does */

static void test_v44_enter_actions(void)
{
    tui_search_t s;
    tui_app_t app;
    tui_search_action_t act;
    char id[SPOTIFY_ID_CAP];
    char other[SPOTIFY_ID_CAP];
    spotify_track_t *track;
    spotify_album_t *album;

    v43_app_init(&app, 80U, 24U, false);
    v44_search(&app, "q");
    CHECK(v44_feed_search(&app, k_v44_two, 0U, true));
    s = app.search; /* a copy: tui_search_enter() only reads (the lists are shared, nothing is freed here) */

    /* Track: open its album under its artist with the cursor on the track. */
    s.selected = 1U;
    act = tui_search_enter(&s);
    v43_id(TUI_WEB_ARTIST_ALBUMS, 1U, id, sizeof(id));
    v43_id(TUI_WEB_ARTISTS, 1U, other, sizeof(other));
    CHECK(act.kind == TUI_SA_OPEN && act.target.kind == TUI_OPEN_ALBUM && strcmp(act.target.id, id) == 0 &&
          strcmp(act.target.artist_id, other) == 0 && strcmp(act.target.name, "Album 1") == 0 &&
          strcmp(act.target.artist_name, "Artist 1") == 0);
    v43_id(TUI_WEB_ALBUM_TRACKS, 1U, id, sizeof(id));
    CHECK(strcmp(act.target.want_id, id) == 0);
    /* Artist: its albums. */
    s.selected = 2U;
    act = tui_search_enter(&s);
    v43_id(TUI_WEB_ARTISTS, 0U, id, sizeof(id));
    CHECK(act.kind == TUI_SA_OPEN && act.target.kind == TUI_OPEN_ARTIST && strcmp(act.target.id, id) == 0 &&
          strcmp(act.target.name, "Artist 0") == 0 && act.target.want_id[0] == '\0');
    /* Album: the album under its artist, no cursor request. */
    s.selected = 4U;
    act = tui_search_enter(&s);
    CHECK(act.kind == TUI_SA_OPEN && act.target.kind == TUI_OPEN_ALBUM && strcmp(act.target.name, "Album 0") == 0 &&
          strcmp(act.target.artist_name, "Artist 0") == 0 && act.target.want_id[0] == '\0');
    /* Playlist (the second one is not readable), podcast, and episode (its podcast must be asked for). */
    s.selected = 7U;
    act = tui_search_enter(&s);
    CHECK(act.kind == TUI_SA_OPEN && act.target.kind == TUI_OPEN_PLAYLIST && !act.target.restricted &&
          strcmp(act.target.name, "Playlist 1") == 0);
    s.selected = 8U;
    act = tui_search_enter(&s);
    CHECK(act.kind == TUI_SA_OPEN && act.target.kind == TUI_OPEN_SHOW && strcmp(act.target.name, "Show 0") == 0);
    s.selected = 11U;
    act = tui_search_enter(&s);
    v43_id(TUI_WEB_SHOW_EPISODES, 1U, id, sizeof(id));
    CHECK(act.kind == TUI_SA_LOOKUP && strcmp(act.id, id) == 0);
    /* The row after the last item is "Load more". */
    s.selected = 12U;
    CHECK(tui_search_rows(&s) == 13U && tui_search_enter(&s).kind == TUI_SA_MORE);

    /* Without the ids that say where an item lives, Enter plays it instead. */
    track = (spotify_track_t *)(void *)app.search.items[TUI_SR_TRACKS];
    album = (spotify_album_t *)(void *)app.search.items[TUI_SR_ALBUMS];
    track[0].album_id[0] = '\0';
    album[0].artist_id[0] = '\0';
    s.selected = 0U;
    act = tui_search_enter(&s);
    v43_id(TUI_WEB_ALBUM_TRACKS, 0U, id, sizeof(id));
    CHECK(act.kind == TUI_SA_PLAY && strlen(act.uri) == strlen("spotify:track:") + strlen(id) && strstr(act.uri, "spotify:track:") == act.uri &&
          strstr(act.uri, id) != NULL);
    s.selected = 4U;
    act = tui_search_enter(&s);
    v43_id(TUI_WEB_ARTIST_ALBUMS, 0U, id, sizeof(id));
    CHECK(act.kind == TUI_SA_PLAY && strstr(act.uri, "spotify:album:") == act.uri && strstr(act.uri, id) != NULL);
    {
        tui_scmd_t cmd;

        app.search.selected = 0U;
        CHECK(press(&app, key_of(TUI_KEY_ENTER), &cmd) && cmd.kind == TUI_SCMD_PLAY_URI && strstr(cmd.uri, "spotify:track:") == cmd.uri);
        CHECK(app.search.mode == TUI_SEARCH_RESULTS); /* playing leaves the search where it is */
    }

    /* A failed first page offers a retry; nothing is selectable while loading. */
    s.state = TUI_SEARCH_ERROR;
    CHECK(tui_search_enter(&s).kind == TUI_SA_RETRY);
    s.state = TUI_SEARCH_LOADING;
    CHECK(tui_search_enter(&s).kind == TUI_SA_NONE);
    s.mode = TUI_SEARCH_INPUT;
    s.state = TUI_SEARCH_READY;
    CHECK(tui_search_enter(&s).kind == TUI_SA_NONE);
    tui_app_free(&app);
}

/* ------------------------------------------------------------ opening a result in the library */

static const tui_nav_t *v44_nav(const tui_app_t *app, tui_section_t section)
{
    return tui_views_nav(&app->views, section);
}

static void test_v44_open_results(void)
{
    tui_app_t app;
    tui_web_request_t req;
    tui_web_result_t res;
    char artist[SPOTIFY_ID_CAP];
    char album[SPOTIFY_ID_CAP];
    char track[SPOTIFY_ID_CAP];
    char title[256];
    const tui_nav_t *nav;
    unsigned counts[TUI_SEARCH_TYPES] = {3U, 0U, 0U, 0U, 0U, 0U};

    /* A track: its album under its artist, opened at level 3 with the cursor on the track; Enter again plays it. */
    app_with_song(&app, 100U, 30U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 6U, false));
    v44_search(&app, "song");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    v43_id(TUI_WEB_ARTISTS, 2U, artist, sizeof(artist));
    v43_id(TUI_WEB_ARTIST_ALBUMS, 2U, album, sizeof(album));
    v43_id(TUI_WEB_ALBUM_TRACKS, 2U, track, sizeof(track));
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    nav = v44_nav(&app, TUI_SECTION_ARTISTS);
    CHECK(app.search.mode == TUI_SEARCH_OFF && app.section == TUI_SECTION_ARTISTS && app.focus == TUI_FOCUS_RIGHT);
    CHECK(nav->level == 3U && strcmp(nav->open_id[0], artist) == 0 && strcmp(nav->open_id[1], album) == 0);
    CHECK(nav->open_idx[0] == 2U && nav->open_idx[1] == TUI_IDX_NONE); /* the artist is followed, the album not listed yet */
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Artist 2 / Album 2 / Tracks");
    CHECK(v43_find(&app.views, TUI_WEB_ARTIST_ALBUMS, artist) >= 0 && v43_find(&app.views, TUI_WEB_ALBUM_TRACKS, album) >= 0);
    CHECK(strcmp(nav->want_id, track) == 0);
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 0U, 5U, false));
    CHECK(nav->open_idx[1] == 2U && nav->cur[2][TUI_FOCUS_LEFT].selected == 2U); /* found when its list arrived */
    CHECK(v43_feed(&app, TUI_WEB_ALBUM_TRACKS, album, 0U, 6U, false));
    CHECK(nav->want_id[0] == '\0' && nav->cur[2][TUI_FOCUS_RIGHT].selected == 3U); /* row 0 is "Play all": track 2 is row 3 */
    CHECK(v43_uri_is(v43_enter(&app), "spotify:track:", TUI_WEB_ALBUM_TRACKS, 2U));
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 2U && nav->cur[1][TUI_FOCUS_LEFT].selected == 2U && nav->cur[1][TUI_FOCUS_RIGHT].selected == 3U);
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 1U && nav->cur[0][TUI_FOCUS_LEFT].selected == 2U);
    tui_app_free(&app);

    /* The cursor goes on the track once it shows up, even on a later page; the user moving first cancels it. */
    v43_app_init(&app, 100U, 30U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 6U, false));
    v44_search(&app, "song");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_ARTIST_ALBUMS, 2U, album, sizeof(album));
    v43_id(TUI_WEB_ARTISTS, 2U, artist, sizeof(artist));
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 0U, 5U, false));
    nav = v44_nav(&app, TUI_SECTION_ARTISTS);
    /* The first page fills the panel and does not hold the track: nothing but the wish asks for the next one. */
    CHECK(v43_feed(&app, TUI_WEB_ALBUM_TRACKS, album, 10U, 30U, true));
    CHECK(nav->want_id[0] != '\0' && nav->cur[2][TUI_FOCUS_RIGHT].selected == 0U);
    CHECK(v43_find(&app.views, TUI_WEB_ALBUM_TRACKS, album) >= 0); /* the next page was asked for on its own */
    CHECK(v43_feed(&app, TUI_WEB_ALBUM_TRACKS, album, 0U, 5U, false));
    CHECK(nav->want_id[0] == '\0' && nav->cur[2][TUI_FOCUS_RIGHT].selected == 33U); /* track 2 sits at index 32 */
    v43_tap(&app, TUI_KEY_ESC);
    tui_app_free(&app);

    v43_app_init(&app, 100U, 30U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 6U, false));
    v44_search(&app, "song");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    nav = v44_nav(&app, TUI_SECTION_ARTISTS);
    v43_id(TUI_WEB_ARTIST_ALBUMS, 2U, album, sizeof(album));
    CHECK(v43_feed(&app, TUI_WEB_ALBUM_TRACKS, album, 0U, 2U, true) && nav->want_id[0] != '\0');
    v43_tap(&app, TUI_KEY_DOWN); /* the user takes the cursor: it must not jump later */
    CHECK(nav->want_id[0] == '\0');
    CHECK(v43_feed(&app, TUI_WEB_ALBUM_TRACKS, album, 2U, 4U, false) && nav->cur[2][TUI_FOCUS_RIGHT].selected == 1U);
    tui_app_free(&app);

    /* A track that never turns up (the list ends without it) leaves the cursor on "Play all". */
    v43_app_init(&app, 100U, 30U, false);
    v44_search(&app, "song");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_ARTIST_ALBUMS, 2U, album, sizeof(album));
    nav = v44_nav(&app, TUI_SECTION_ARTISTS);
    CHECK(v43_feed(&app, TUI_WEB_ALBUM_TRACKS, album, 10U, 2U, false)); /* tracks 10 and 11 only */
    CHECK(nav->want_id[0] == '\0' && nav->cur[2][TUI_FOCUS_RIGHT].selected == 0U);
    tui_app_free(&app);

    /* An artist that is not followed: level 2 with nothing highlighted on the left; Esc keeps the list where it was. */
    v43_app_init(&app, 100U, 30U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 2U, false)); /* only artists 0 and 1 are followed */
    v43_tap(&app, TUI_KEY_DOWN);
    counts[TUI_SR_TRACKS] = 0U;
    counts[TUI_SR_ARTISTS] = 4U;
    v44_search(&app, "band");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    nav = v44_nav(&app, TUI_SECTION_ARTISTS);
    v43_id(TUI_WEB_ARTISTS, 3U, artist, sizeof(artist));
    CHECK(nav->level == 2U && nav->open_idx[0] == TUI_IDX_NONE && strcmp(nav->open_id[0], artist) == 0 && app.focus == TUI_FOCUS_RIGHT);
    CHECK(nav->cur[1][TUI_FOCUS_LEFT].selected == 1U); /* the cursor stays where the list had it */
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Artist 3 / Albums");
    CHECK(v43_find(&app.views, TUI_WEB_ARTIST_ALBUMS, artist) >= 0);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:artist:", TUI_WEB_ARTISTS, 3U)); /* "Play all" */
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 1U && app.focus == TUI_FOCUS_LEFT && nav->cur[0][TUI_FOCUS_LEFT].selected == 1U);
    tui_app_free(&app);

    /* Its list shows up later with the artist in it: the highlight appears by itself. */
    v43_app_init(&app, 100U, 30U, false);
    v44_search(&app, "band");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    nav = v44_nav(&app, TUI_SECTION_ARTISTS);
    CHECK(nav->level == 2U && nav->open_idx[0] == TUI_IDX_NONE);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 4U, false));
    CHECK(nav->open_idx[0] == 1U && nav->cur[1][TUI_FOCUS_LEFT].selected == 1U);
    tui_app_free(&app);

    /* A playlist the user cannot read is opened play-only, without asking for its items. */
    v43_app_init(&app, 100U, 30U, false);
    memset(counts, 0, sizeof(counts));
    counts[TUI_SR_PLAYLISTS] = 3U;
    v44_search(&app, "mix");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    nav = v44_nav(&app, TUI_SECTION_PLAYLISTS);
    CHECK(app.section == TUI_SECTION_PLAYLISTS && nav->level == 2U && nav->open_restricted && app.search.mode == TUI_SEARCH_OFF);
    CHECK(v43_find(&app.views, TUI_WEB_PLAYLIST_ITEMS, nav->open_id[0]) < 0);
    CHECK(v43_uri_is(v43_enter(&app), "spotify:playlist:", TUI_WEB_PLAYLISTS, 2U));
    tui_app_free(&app);

    /* A readable playlist and a podcast ask for their lists. */
    v43_app_init(&app, 100U, 30U, false);
    v44_search(&app, "mix");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    CHECK(v43_enter_none(&app));
    nav = v44_nav(&app, TUI_SECTION_PLAYLISTS);
    CHECK(nav->level == 2U && !nav->open_restricted && v43_find(&app.views, TUI_WEB_PLAYLIST_ITEMS, nav->open_id[0]) >= 0);
    tui_app_free(&app);

    v43_app_init(&app, 100U, 30U, false);
    memset(counts, 0, sizeof(counts));
    counts[TUI_SR_SHOWS] = 2U;
    v44_search(&app, "pod");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    nav = v44_nav(&app, TUI_SECTION_PODCASTS);
    v43_id(TUI_WEB_SHOWS, 1U, artist, sizeof(artist));
    CHECK(app.section == TUI_SECTION_PODCASTS && nav->level == 2U && strcmp(nav->open_id[0], artist) == 0);
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, artist) >= 0);
    tui_views_title(&app.views, app.section, title, sizeof(title));
    CHECK_STR(title, "Show 1 / Episodes");
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 1U);
    tui_app_free(&app);

    /* An episode: its podcast is asked for first; the search stays open meanwhile. */
    v43_app_init(&app, 100U, 30U, false);
    memset(counts, 0, sizeof(counts));
    counts[TUI_SR_EPISODES] = 3U;
    v44_search(&app, "talk");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    CHECK(app.search.mode == TUI_SEARCH_RESULTS && app.search.lookup_id != 0U && v43_find(&app.views, TUI_WEB_EPISODE_SHOW, "") < 0);
    CHECK(app.views.outbox_count >= 1U);
    {
        char ep[SPOTIFY_ID_CAP];
        int at = -1;
        unsigned i;

        v43_id(TUI_WEB_SHOW_EPISODES, 1U, ep, sizeof(ep));
        for (i = 0U; i < app.views.outbox_count; ++i) {
            if (app.views.outbox[i].kind == TUI_WEB_EPISODE_SHOW) {
                at = (int)i;
            }
        }
        CHECK(at >= 0 && strcmp(app.views.outbox[at].id, ep) == 0 && app.views.outbox[at].request_id == app.search.lookup_id);
        req = app.views.outbox[at];
        CHECK(tui_app_toast_active(&app, app.now_ms) && strstr(app.toast, "podcast") != NULL);

        /* A second Enter on another episode replaces the first lookup: the old answer is dropped. */
        v43_tap(&app, TUI_KEY_DOWN);
        CHECK(v43_enter_none(&app) && app.search.lookup_id != req.request_id);
        memset(&res, 0, sizeof(res));
        res.kind = TUI_WEB_EPISODE_SHOW;
        res.request_id = req.request_id;
        res.status = SPOTIFY_OK;
        (void)snprintf(res.page.episode_show.show_id, sizeof(res.page.episode_show.show_id), "%s", "ShowZ");
        (void)snprintf(res.page.episode_show.show_name, sizeof(res.page.episode_show.show_name), "%s", "Old answer");
        {
            tui_open_target_t target;

            CHECK(!tui_search_take_lookup(&app.search, &res, &target));
            CHECK(app.search.mode == TUI_SEARCH_RESULTS);

            /* The right answer opens the podcast with the cursor on the episode, and closes the search. */
            res.request_id = app.search.lookup_id;
            (void)snprintf(res.page.episode_show.show_name, sizeof(res.page.episode_show.show_name), "%s", "The Show");
            CHECK(tui_search_take_lookup(&app.search, &res, &target));
            CHECK(target.kind == TUI_OPEN_SHOW && strcmp(target.id, "ShowZ") == 0 && strcmp(target.name, "The Show") == 0);
            v43_id(TUI_WEB_SHOW_EPISODES, 2U, ep, sizeof(ep));
            CHECK(strcmp(target.want_id, ep) == 0);
            CHECK(!tui_search_take_lookup(&app.search, &res, &target)); /* answered once only */
        }
    }
    tui_app_free(&app);

    /* A lookup that fails says why and leaves the search as it is; closing the search forgets the lookup. */
    v43_app_init(&app, 100U, 30U, false);
    v44_search(&app, "talk");
    CHECK(v44_feed_search(&app, counts, 0U, false));
    CHECK(v43_enter_none(&app) && app.search.lookup_id != 0U);
    memset(&res, 0, sizeof(res));
    res.kind = TUI_WEB_EPISODE_SHOW;
    res.request_id = app.search.lookup_id;
    res.status = SPOTIFY_ERR_PROTOCOL;
    (void)snprintf(res.error, sizeof(res.error), "%s", "Spotify returned an episode without a usable show");
    {
        tui_open_target_t target;
        char note[TUI_SEARCH_NOTICE_CAP];

        CHECK(!tui_search_take_lookup(&app.search, &res, &target));
        CHECK(tui_search_take_notice(&app.search, note, sizeof(note)) && strstr(note, "without a usable show") != NULL);
        CHECK(!tui_search_take_notice(&app.search, note, sizeof(note)));
        CHECK(app.search.mode == TUI_SEARCH_RESULTS && app.section == TUI_SECTION_ARTISTS);
    }
    CHECK(v43_enter_none(&app) && app.search.lookup_id != 0U);
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(app.search.lookup_id == 0U);
    tui_app_free(&app);
}

/* ---------------------------------------------------------------- errors and the busy worker */

static void test_v44_errors(void)
{
    tui_app_t app;
    tui_web_request_t req;
    tui_web_result_t res;
    char note[TUI_SEARCH_NOTICE_CAP];
    uint64_t first_id;

    /* A failed first page shows its error; Enter asks again with a new id. */
    v43_app_init(&app, 80U, 24U, false);
    app.views.outbox_count = 0U; /* the request of the start list is not part of this story */
    v44_search(&app, "oops");
    first_id = app.search.inflight_id;
    CHECK(v43_take(&app.views, TUI_WEB_SEARCH, "", &req));
    memset(&res, 0, sizeof(res));
    res.kind = TUI_WEB_SEARCH;
    res.request_id = first_id;
    res.status = SPOTIFY_ERR_PROTOCOL;
    res.http_status = 429L;
    (void)snprintf(res.error, sizeof(res.error), "%s", "Spotify Web API rate limit exceeded (HTTP 429). Retry after 7s.");
    CHECK(tui_search_apply_result(&app.search, &res) && app.search.state == TUI_SEARCH_ERROR);
    CHECK(strstr(app.search.error, "Retry after 7s") != NULL && app.views.outbox_count == 0U);
    CHECK(v43_enter_none(&app) && app.search.state == TUI_SEARCH_LOADING && app.search.inflight_id > first_id);
    CHECK(v43_find(&app.views, TUI_WEB_SEARCH, "") == 0 && strcmp(app.views.outbox[0].query, "oops") == 0 && app.views.outbox[0].offset == 0U);

    /* A failed later page keeps what was loaded, tells the user, and "Load more" tries again. */
    CHECK(v44_feed_search(&app, k_v44_two, 0U, true));
    app.search.selected = 12U;
    CHECK(v43_enter_none(&app) && app.search.loading_more);
    CHECK(v43_take(&app.views, TUI_WEB_SEARCH, "", &req) && req.offset == 5U);
    memset(&res, 0, sizeof(res));
    res.kind = TUI_WEB_SEARCH;
    res.request_id = req.request_id;
    res.status = SPOTIFY_ERR_PROTOCOL;
    (void)snprintf(res.error, sizeof(res.error), "%s", "the connection dropped");
    CHECK(tui_search_apply_result(&app.search, &res));
    CHECK(app.search.state == TUI_SEARCH_READY && app.search.has_next && app.search.count[TUI_SR_TRACKS] == 2U && !app.search.loading_more);
    CHECK(tui_search_take_notice(&app.search, note, sizeof(note)) && strcmp(note, "the connection dropped") == 0);
    CHECK(tui_search_enter(&app.search).kind == TUI_SA_MORE);

    /* A page without any item ends the results, whatever it claims: no endless "Load more". */
    CHECK(v43_enter_none(&app));
    {
        const unsigned none[TUI_SEARCH_TYPES] = {0U, 0U, 0U, 0U, 0U, 0U};

        CHECK(v44_feed_search(&app, none, 5U, true));
        CHECK(!app.search.has_next && tui_search_rows(&app.search) == 12U);
    }

    /* The worker cannot take a request: the search says so instead of waiting for ever. */
    tui_app_free(&app);
    v43_app_init(&app, 80U, 24U, false);
    app.views.outbox_count = 0U;
    v44_search(&app, "busy");
    CHECK(v43_take(&app.views, TUI_WEB_SEARCH, "", &req));
    tui_search_request_failed(&app.search, &req);
    CHECK(app.search.state == TUI_SEARCH_ERROR && strstr(app.search.error, "busy") != NULL && app.search.inflight_id == 0U);
    /* A full outbox is the same thing. */
    while (app.views.outbox_count < TUI_VIEWS_OUTBOX_CAP) {
        CHECK(tui_views_push_request(&app.views, &req));
    }
    CHECK(v43_enter_none(&app) && app.search.state == TUI_SEARCH_ERROR);
    tui_app_free(&app);

    /* No results at all. */
    v43_app_init(&app, 80U, 24U, false);
    v44_search(&app, "zzz");
    {
        const unsigned none[TUI_SEARCH_TYPES] = {0U, 0U, 0U, 0U, 0U, 0U};

        CHECK(v44_feed_search(&app, none, 0U, false));
    }
    CHECK(app.search.state == TUI_SEARCH_READY && tui_search_rows(&app.search) == 0U && tui_search_line_count(&app.search) == 0U);
    CHECK(tui_search_enter(&app.search).kind == TUI_SA_NONE && press_none(&app, key_of(TUI_KEY_DOWN)) && press_none(&app, key_of(TUI_KEY_PGDN)));
    tui_app_free(&app);
}

/* ----------------------------------------------------------------------------- the toast */

static void test_v44_toast_dismissed_by_a_key(void)
{
    tui_app_t app;

    v43_app_init(&app, 80U, 24U, false);
    tui_app_set_toast(&app, "Something happened", 1000U);
    app.now_ms = 1500U;
    CHECK(tui_app_toast_active(&app, 1500U));
    app.dirty = false;
    {
        tui_input_event_t ev = key_of(TUI_KEY_RESIZE);
        tui_scmd_t cmd;

        (void)tui_app_handle_key(&app, &ev, &cmd);
        CHECK(tui_app_toast_active(&app, 1500U)); /* a resize is not a key press */
    }
    CHECK(press_none(&app, key_of(TUI_KEY_DOWN)));
    CHECK(!tui_app_toast_active(&app, 1500U) && app.dirty);
    /* A key that raises a message shows the new one. */
    tui_app_set_toast(&app, "Old", 1000U);
    CHECK(press_none(&app, key_char('f')) && press_none(&app, key_of(TUI_KEY_ENTER)));
    CHECK(tui_app_toast_active(&app, app.now_ms) && strstr(app.toast, "Type something") != NULL);
    tui_app_free(&app);
}

/* ------------------------------------------------------------------------------ the picture */

static void test_v44_render(void)
{
    static const struct {
        unsigned cols;
        unsigned rows;
    } k_sizes[] = {{120U, 30U}, {80U, 24U}, {60U, 16U}};
    tui_app_t app;
    tui_screen_t scr;
    tui_layout_t lay;
    char row[2048];
    size_t k;
    unsigned y;
    const char *long_query =
        "\xE3\x82\xB5\xE3\x83\xB3\xE3\x83\x97\xE3\x83\xAB query with a rather long text to find "
        "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xBC\xD0\xB5\xD1\x80 caf\xC3\xA9 and more words that do not fit the box";

    for (k = 0U; k < sizeof(k_sizes) / sizeof(k_sizes[0]); ++k) {
        const unsigned cols = k_sizes[k].cols;
        const unsigned rows = k_sizes[k].rows;

        app_with_song(&app, cols, rows, false);
        CHECK(tui_layout_compute(cols, rows, &lay) && tui_screen_init(&scr, cols, rows) == 0);
        CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 6U, false));

        /* The box: label, brackets, the cursor cell, the section underneath still on the left, Now Playing in row 2. */
        v43_ch(&app, 'f');
        v44_type(&app, long_query);
        tui_render(&app, &scr, 1000U);
        CHECK(row_has(&scr, 1U, "Search: [ ") && row_has(&scr, 1U, " ]"));
        CHECK(row_has(&scr, 1U, "the box")); /* the end of the text shows: the box scrolled with the cursor */
        CHECK(row_has(&scr, 2U, "My") && row_has(&scr, lay.body_y, "Artists") && row_has(&scr, lay.body_y + 2U, "Artist 0"));
        CHECK(row_has(&scr, lay.body_y, "Type a search and press Enter"));
        {
            bool cursor_seen = false;
            unsigned x;

            for (x = lay.right_x; x < cols - 1U; ++x) {
                cursor_seen = cursor_seen || (cell_at(&scr, x, 1U)->style.attr == TUI_ATTR_REVERSE);
            }
            CHECK(cursor_seen);
        }
        CHECK(cell_at(&scr, 2U, 1U)->style.attr == TUI_ATTR_REVERSE); /* "(F)ind" lit */
        CHECK(cell_at(&scr, 2U, lay.body_y + 2U)->style.attr != TUI_ATTR_REVERSE); /* the left list is not focused */
        row_text(&scr, rows - 2U, row, sizeof(row));
        CHECK(strstr(row, "(Enter)Search") != NULL && strstr(row, "(Q)uit") == NULL);

        /* Results: every section with its headings, the selected row lit. */
        tui_search_close(&app.search);
        v44_search(&app, "sample");
        tui_render(&app, &scr, 1000U);
        CHECK(row_has(&scr, lay.body_y, "Searching..."));
        CHECK(v44_feed_search(&app, k_v44_five, 0U, true));
        tui_render(&app, &scr, 1000U);
        CHECK(row_has(&scr, lay.body_y, "Tracks") && row_has(&scr, lay.body_y, "Artist") && row_has(&scr, lay.body_y, "Duration"));
        CHECK(row_has(&scr, lay.body_y + 1U, "Track 0") && row_has(&scr, lay.body_y + 1U, "03:20"));
        CHECK(cols < 80U || row_has(&scr, lay.body_y + 1U, "Artist 0, Guest"));
        CHECK(cell_at(&scr, lay.right_x + 1U, lay.body_y + 1U)->style.attr == TUI_ATTR_REVERSE);
        if (lay.body_h >= 15U) {
            CHECK(row_has(&scr, lay.body_y + 7U, "Artists") && row_has(&scr, lay.body_y + 7U, "Genre"));
            CHECK(row_has(&scr, lay.body_y + 8U, "Artist 0") && row_has(&scr, lay.body_y + 8U, "rock / pop"));
            CHECK(row_has(&scr, lay.body_y + 14U, "Albums") && row_has(&scr, lay.body_y + 14U, "Year"));
        }
        /* Down to the end: the last section and the "Load more" row are reachable and lit. */
        for (y = 0U; y < 40U; ++y) {
            v43_tap(&app, TUI_KEY_DOWN);
        }
        tui_render(&app, &scr, 1000U);
        CHECK(any_row_has(&scr, "[ Load more results ]") && any_row_has(&scr, "Episodes"));
        CHECK(app.search.selected == tui_search_rows(&app.search) - 1U);
        {
            bool lit = false;

            for (y = lay.body_y; y < lay.body_y + lay.body_h; ++y) {
                if (row_has(&scr, y, "[ Load more results ]")) {
                    lit = (cell_at(&scr, lay.right_x + 1U, y)->style.attr == TUI_ATTR_REVERSE);
                }
            }
            CHECK(lit);
        }
        /* Up to the top again: the heading of the first section is back. */
        for (y = 0U; y < 40U; ++y) {
            v43_tap(&app, TUI_KEY_UP);
        }
        tui_render(&app, &scr, 1000U);
        CHECK(row_has(&scr, lay.body_y, "Tracks"));

        /* No results; and a failure with its hint. */
        tui_search_close(&app.search);
        v44_search(&app, "\xE3\x82\xB5\xE3\x83\xB3 nothing");
        {
            const unsigned none[TUI_SEARCH_TYPES] = {0U, 0U, 0U, 0U, 0U, 0U};

            CHECK(v44_feed_search(&app, none, 0U, false));
        }
        tui_render(&app, &scr, 1000U);
        CHECK(row_has(&scr, lay.body_y, "No results for \"") && row_has(&scr, lay.body_y, "nothing"));
        tui_search_close(&app.search);
        v44_search(&app, long_query);
        {
            const unsigned none[TUI_SEARCH_TYPES] = {0U, 0U, 0U, 0U, 0U, 0U};

            CHECK(v44_feed_search(&app, none, 0U, false));
        }
        tui_render(&app, &scr, 1000U);
        CHECK(row_has(&scr, lay.body_y, "No results for \"") && row_has(&scr, lay.body_y, "\xE2\x80\xA6\".")); /* the query is cut, not the end */
        tui_search_close(&app.search);
        v44_search(&app, "bad");
        app.search.state = TUI_SEARCH_ERROR;
        (void)snprintf(app.search.error, sizeof(app.search.error), "%s", "Spotify Web API rate limit exceeded (HTTP 429). Retry after 7s.");
        app.search.inflight_id = 0U;
        tui_render(&app, &scr, 1000U);
        CHECK(row_has(&scr, lay.body_y, "rate limit") && any_row_has(&scr, "Press Enter to retry"));

        /* Hostile names never reach the grid as control characters. */
        tui_search_close(&app.search);
        v44_search(&app, "evil");
        CHECK(v44_feed_search(&app, k_v44_two, 0U, false));
        {
            spotify_track_t *t = (spotify_track_t *)(void *)app.search.items[TUI_SR_TRACKS];

            (void)snprintf(t[0].name, sizeof(t[0].name), "%s", "\x1b[31mRED\x07 track");
        }
        tui_render(&app, &scr, 1000U);
        for (y = 0U; y < rows; ++y) {
            unsigned x;

            for (x = 0U; x < cols; ++x) {
                CHECK(cell_at(&scr, x, y)->utf8[0] != '\x1b' && cell_at(&scr, x, y)->utf8[0] != '\x07');
            }
        }
        tui_screen_free(&scr);
        tui_app_free(&app);
    }

    /* ASCII mode: the footer folds its arrows, nothing but ASCII is added by the search. */
    app_with_song(&app, 80U, 24U, true);
    CHECK(tui_screen_init(&scr, 80U, 24U) == 0);
    v43_ch(&app, 'f');
    v44_type(&app, "plain");
    tui_render(&app, &scr, 1000U);
    row_text(&scr, 22U, row, sizeof(row));
    CHECK(strstr(row, "(</>)Edit") != NULL);
    tui_screen_free(&scr);
    tui_app_free(&app);

    /* The footers fit from the narrowest terminal up. */
    CHECK(tui_display_width(tui_search_footer_text(60U)) <= 56U && tui_display_width(tui_search_footer_text(70U)) <= 66U);
    CHECK(tui_display_width(tui_search_footer_text(120U)) <= 116U);
}

/* ---------------------------------------------------------- resizing with every state open */

static void test_v44_resize_everywhere(void)
{
    tui_app_t app;
    tui_screen_t scr;
    unsigned cols;
    unsigned rows;
    unsigned mode;

    for (mode = 0U; mode < 4U; ++mode) {
        app_with_song(&app, 120U, 30U, false);
        CHECK(tui_screen_init(&scr, 120U, 30U) == 0);
        CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 30U, true));
        if (mode == 1U || mode == 3U) { /* a search with many results, the cursor far down */
            v44_search(&app, "resize me");
            CHECK(v44_feed_search(&app, k_v44_five, 0U, true));
            {
                unsigned i;

                for (i = 0U; i < 25U; ++i) {
                    v43_tap(&app, TUI_KEY_DOWN);
                }
            }
        }
        if (mode == 2U) { /* Artists, level 3, the cursor far down in the tracks */
            char a[SPOTIFY_ID_CAP];
            char al[SPOTIFY_ID_CAP];
            unsigned i;

            CHECK(v43_enter_none(&app));
            v43_id(TUI_WEB_ARTISTS, 0U, a, sizeof(a));
            CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, a, 0U, 10U, false));
            v43_tap(&app, TUI_KEY_DOWN);
            CHECK(v43_enter_none(&app));
            v43_id(TUI_WEB_ARTIST_ALBUMS, 0U, al, sizeof(al));
            CHECK(v43_feed(&app, TUI_WEB_ALBUM_TRACKS, al, 0U, 40U, false));
            for (i = 0U; i < 30U; ++i) {
                v43_tap(&app, TUI_KEY_DOWN);
            }
        }
        if (mode == 3U) { /* Help over the search */
            v43_tap(&app, TUI_KEY_F1);
            v43_tap(&app, TUI_KEY_END);
        }
        for (rows = 40U; rows >= 16U; rows -= 3U) {
            for (cols = 130U; cols >= 60U; cols -= 11U) {
                size_t line;

                tui_app_resize(&app, cols, rows);
                CHECK(tui_screen_resize(&scr, cols, rows) == 0);
                tui_render(&app, &scr, 1000U);
                CHECK(app.help_scroll <= tui_app_help_max_scroll(&app));
                if (app.search.mode == TUI_SEARCH_RESULTS) {
                    const tui_search_t *s = &app.search;

                    CHECK(s->scroll_top < tui_search_line_count(s) || tui_search_line_count(s) == 0U);
                    CHECK(v44_selected_line(s, &line) && line >= s->scroll_top && line < s->scroll_top + s->viewport);
                    CHECK(s->scroll_top + s->viewport <= tui_search_line_count(s) || s->scroll_top == 0U);
                }
                {
                    const tui_nav_t *nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
                    const tui_cursor_t *cur = &nav->cur[nav->level - 1U][TUI_FOCUS_RIGHT];
                    const size_t rows_now = tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT);

                    CHECK(rows_now == 0U || cur->selected < rows_now);
                    CHECK(cur->scroll_top <= (rows_now > 0U ? rows_now : 1U));
                }
            }
        }
        tui_screen_free(&scr);
        tui_app_free(&app);
    }
    /* Too small a terminal draws the notice only, search open or not. */
    app_with_song(&app, 40U, 10U, false);
    CHECK(tui_screen_init(&scr, 40U, 10U) == 0);
    v43_ch(&app, 'f');
    tui_render(&app, &scr, 1000U);
    CHECK(any_row_has(&scr, "Terminal too small"));
    tui_search_resize(&app.search, 40U, 10U);
    CHECK(app.search.viewport == 0U);
    tui_screen_free(&scr);
    tui_app_free(&app);
}

/* ------------------------------------------------------------------------- the API pieces */

static void test_v44_parsers(void)
{
    static const char k_search[] =
        "{\"tracks\":{\"limit\":5,\"offset\":0,\"total\":2,\"next\":null,\"items\":["
        "{\"id\":\"Tr1\",\"uri\":\"spotify:track:Tr1\",\"name\":\"One\",\"duration_ms\":1000,"
        "\"artists\":[{\"id\":\"ArTrack\",\"name\":\"Track Artist\"}],"
        "\"album\":{\"id\":\"Al1\",\"name\":\"Alb\",\"artists\":[{\"id\":\"ArAlbum\",\"name\":\"Album Artist\"},{\"id\":\"ArTwo\",\"name\":\"Two\"}]}},"
        "{\"id\":\"Tr2\",\"uri\":\"spotify:track:Tr2\",\"name\":\"Two\",\"duration_ms\":1000,"
        "\"artists\":[{\"id\":\"ArTrack\",\"name\":\"Track Artist\"}],\"album\":{\"id\":\"Al!bad\",\"name\":\"Alb\",\"artists\":[]}},"
        "{\"id\":\"Tr3\",\"uri\":\"spotify:track:Tr3\",\"name\":\"Three\",\"duration_ms\":1000,\"artists\":[{\"id\":\"not base62!\",\"name\":\"X\"}]}"
        "]},\"albums\":{\"limit\":5,\"offset\":0,\"total\":1,\"next\":null,\"items\":["
        "{\"id\":\"Al2\",\"uri\":\"spotify:album:Al2\",\"name\":\"Alb2\",\"release_date\":\"2020-01-01\","
        "\"artists\":[{\"id\":\"ArAlbum2\",\"name\":\"Who\"}]},"
        "{\"id\":\"Al3\",\"uri\":\"spotify:album:Al3\",\"name\":\"Alb3\",\"release_date\":\"2020\",\"artists\":[]}]}}";
    static const char k_episode[] =
        "{\"id\":\"Ep1\",\"uri\":\"spotify:episode:Ep1\",\"name\":\"E\",\"show\":{\"id\":\"Sh1\",\"uri\":\"spotify:show:Sh1\",\"name\":\"The Show\"}}";
    static const char k_no_show[] = "{\"id\":\"Ep1\",\"uri\":\"spotify:episode:Ep1\",\"name\":\"E\"}";
    static const char k_bad_show[] =
        "{\"id\":\"Ep1\",\"uri\":\"spotify:episode:Ep1\",\"show\":{\"id\":\"no good!\",\"name\":\"S\"}}";
    spotify_search_result_t result;
    spotify_episode_show_t show;
    char err[SPOTIFY_ERR_CAP];

    CHECK(spotify_parse_search_json(k_search, strlen(k_search), SPOTIFY_SEARCH_TRACK | SPOTIFY_SEARCH_ALBUM, 0U, 5U, &result, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(result.tracks.info.count == 3U && result.albums.info.count == 2U);
    /* The artist of a track is the first artist of its album, so its albums list holds the album. */
    CHECK_STR(result.tracks.items[0].album_id, "Al1");
    CHECK_STR(result.tracks.items[0].artist_id, "ArAlbum");
    CHECK_STR(result.tracks.items[0].artist_name, "Album Artist");
    CHECK_STR(result.tracks.items[0].album, "Alb");
    /* An album without a usable id loses it, and the artist falls back to the track's own. */
    CHECK(result.tracks.items[1].album_id[0] == '\0');
    CHECK_STR(result.tracks.items[1].artist_id, "ArTrack");
    CHECK_STR(result.tracks.items[1].artist_name, "Track Artist");
    /* An artist id that is not Base62 is never kept. */
    CHECK(result.tracks.items[2].artist_id[0] == '\0' && result.tracks.items[2].artist_name[0] == '\0' && result.tracks.items[2].album_id[0] == '\0');
    CHECK_STR(result.albums.items[0].artist_id, "ArAlbum2");
    CHECK_STR(result.albums.items[0].artist_name, "Who");
    CHECK(result.albums.items[1].artist_id[0] == '\0');
    spotify_search_result_free(&result);

    CHECK(spotify_parse_episode_show_json(k_episode, strlen(k_episode), &show, err, sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(show.show_id, "Sh1");
    CHECK_STR(show.show_name, "The Show");
    CHECK(spotify_parse_episode_show_json(k_no_show, strlen(k_no_show), &show, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(show.show_id[0] == '\0' && strstr(err, "without a usable show") != NULL);
    CHECK(spotify_parse_episode_show_json(k_bad_show, strlen(k_bad_show), &show, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_episode_show_json("{broken", 7U, &show, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_episode_show_json("[]", 2U, &show, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_episode_show_json(k_episode, strlen(k_episode), NULL, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
}

/* -------------------------------------------------------------------------- the worker */

static void test_v44_web_worker(void)
{
    static const char k_search[] =
        "{\"tracks\":{\"limit\":5,\"offset\":0,\"total\":1,\"next\":null,\"items\":["
        "{\"id\":\"Tr1\",\"uri\":\"spotify:track:Tr1\",\"name\":\"T\",\"duration_ms\":1000,"
        "\"artists\":[{\"id\":\"Ar1\",\"name\":\"A\"}],\"album\":{\"id\":\"Al1\",\"name\":\"Alb\"}}]}}";
    static const char k_episode[] =
        "{\"id\":\"Ep1\",\"uri\":\"spotify:episode:Ep1\",\"name\":\"E\",\"show\":{\"id\":\"Sh1\",\"uri\":\"spotify:show:Sh1\",\"name\":\"The Show\"}}";
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    hs_srv_t srv;
    spotify_config_t cfg;
    spotify_credentials_t creds;
    tui_web_t worker;
    tui_web_result_t res;
    tui_web_request_t req;
    char err[SPOTIFY_ERR_CAP];
    char dir[512];
    char file[512];
    char url[64];
    const spotify_page_info_t *info = NULL;
    const void *items = NULL;

    CHECK(platform_net_init() == 0);
    CHECK(http_client_global_init() == 0);
    memset(&srv, 0, sizeof(srv));
    /* The query is percent-encoded as one value: "&type=x" inside it cannot become a parameter. */
    srv.routes[0] = (hs_route_t){"/v1/search?q=a%20b%26type%3Dx%26limit%3D1000&type=", 200, k_search, "", 0U, 0};
    srv.routes[1] = (hs_route_t){"/v1/episodes/Ep1", 200, k_episode, "", 0U, 0};
    srv.route_count = 2U;
    CHECK(hs_start(&srv));
    (void)snprintf(url, sizeof(url), "http://127.0.0.1:%u", (unsigned)srv.port);
    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    set_env_var("SPOTIC_WEB_API_URL", url);
    make_path(dir, sizeof(dir), root, "tui-web-search");
    make_path(file, sizeof(file), dir, "web_auth.json");
    (void)platform_remove_file(file);
    CHECK(spotify_config_init(&cfg, dir, 8000U, err, sizeof(err)) == SPOTIFY_OK && cfg.allow_loopback_http);
    fill_credentials(&creds);
    (void)snprintf(creds.access_token, sizeof(creds.access_token), "%s", "AT-TEST");
    creds.expires_at = (int64_t)time(NULL) + 3600;
    CHECK(spotify_credentials_save(&cfg, &creds, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(tui_web_start(&worker, &cfg, 0U) == 0);

    /* A query without a terminator is refused before it is queued. */
    req = v43_request(TUI_WEB_SEARCH, 1U, "");
    memset(req.query, 'a', sizeof(req.query));
    CHECK(tui_web_post(&worker, &req) == -1);

    req = v43_request(TUI_WEB_SEARCH, 2U, "");
    (void)snprintf(req.query, sizeof(req.query), "%s", "a b&type=x&limit=1000");
    CHECK(tui_web_post(&worker, &req) == 0);
    CHECK(v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 2U && res.kind == TUI_WEB_SEARCH && res.status == SPOTIFY_OK);
    CHECK(res.page.search.tracks.info.count == 1U && res.page.search.limit == SPOTIFY_SEARCH_DEFAULT_LIMIT && res.page.search.offset == 0U);
    CHECK_STR(res.page.search.tracks.items[0].album_id, "Al1");
    CHECK(!tui_web_result_page(&res, &info, &items)); /* a search is six lists, not one */
    tui_web_result_free(&res);
    tui_web_result_free(&res); /* idempotent */
    CHECK(hs_hits(&srv, 0U) == 1);

    /* A query the API refuses never leaves the machine. */
    req = v43_request(TUI_WEB_SEARCH, 3U, "");
    (void)snprintf(req.query, sizeof(req.query), "%s", "bad\x01query");
    CHECK(tui_web_post(&worker, &req) == 0);
    CHECK(v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 3U && res.status == SPOTIFY_ERR_USAGE && strstr(res.error, "invalid search query") != NULL);
    tui_web_result_free(&res);
    req = v43_request(TUI_WEB_SEARCH, 4U, "");
    (void)snprintf(req.query, sizeof(req.query), "%s", "   ");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U) && res.status == SPOTIFY_ERR_USAGE);
    tui_web_result_free(&res);
    CHECK(hs_hits(&srv, 0U) == 1);

    /* The show of an episode. */
    req = v43_request(TUI_WEB_EPISODE_SHOW, 5U, "Ep1");
    CHECK(tui_web_post(&worker, &req) == 0);
    CHECK(v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 5U && res.kind == TUI_WEB_EPISODE_SHOW && res.status == SPOTIFY_OK);
    CHECK_STR(res.page.episode_show.show_id, "Sh1");
    CHECK_STR(res.page.episode_show.show_name, "The Show");
    tui_web_result_free(&res);
    req = v43_request(TUI_WEB_EPISODE_SHOW, 6U, "not an id!");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 6U && res.status == SPOTIFY_ERR_USAGE);
    tui_web_result_free(&res);
    CHECK(hs_hits(&srv, 1U) == 1);

    tui_web_stop(&worker);
    (void)platform_remove_dir_recursive(dir);
    hs_stop(&srv);
    set_env_var("SPOTIC_WEB_API_URL", NULL);
    http_client_global_cleanup();
    platform_net_cleanup();
}

/* --------------------------------------------------------------- artist order */

/** Names of the artists list as the panels show them, in the order they are stored. */
static void vao_names(const tui_app_t *app, char *out, size_t cap)
{
    const tui_dataset_t *ds = tui_cache_peek(&app->views.cache, TUI_WEB_ARTISTS, "");
    size_t i;
    size_t used = 0U;

    out[0] = '\0';
    for (i = 0U; ds != NULL && i < ds->count; ++i) {
        const spotify_artist_t *a = (const spotify_artist_t *)(const void *)(ds->items + i * sizeof(*a));
        const int n = snprintf(out + used, cap - used, "%s%s", i == 0U ? "" : ",", a->name + 7); /* "Artist " is 7 bytes */

        if (n < 0 || (size_t)n >= cap - used) {
            break;
        }
        used += (size_t)n;
    }
}

/* The default: the artists are A-Z from the first screen, in Artists and in Radio, and a library that grows keeps them so. */
static void test_artists_default_a_z(void)
{
    tui_app_t app;
    char names[256];
    char title[64];
    tui_panel_desc_t desc;
    const tui_nav_t *nav;

    tui_app_init(&app, 80U, 24U, false);
    CHECK(app.views.artists_sorted);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 12U, false));
    vao_names(&app, names, sizeof(names));
    CHECK_STR(names, "0,1,10,11,2,3,4,5,6,7,8,9"); /* text order: "Artist 10" before "Artist 2" */
    tui_views_title(&app.views, TUI_SECTION_ARTISTS, title, sizeof(title));
    CHECK_STR(title, "Artists (A-Z)");
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 12U, 3U, false)); /* a sync adds artists: they take their place */
    vao_names(&app, names, sizeof(names));
    CHECK_STR(names, "0,1,10,11,12,13,14,2,3,4,5,6,7,8,9");
    CHECK(press_none(&app, key_char('r')) && app.section == TUI_SECTION_RADIO); /* only selects: the list is shared */
    CHECK(tui_views_panel(&app.views, TUI_SECTION_RADIO, TUI_FOCUS_LEFT, &desc) && strcmp(desc.title, "Artists (A-Z)") == 0);
    CHECK(press_none(&app, key_char('a')) && app.section == TUI_SECTION_ARTISTS && app.views.artists_sorted);
    CHECK(press_none(&app, key_char('a')) && !app.views.artists_sorted); /* A again: the order of the library */
    vao_names(&app, names, sizeof(names));
    CHECK_STR(names, "0,1,2,3,4,5,6,7,8,9,10,11,12,13,14");
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    CHECK(nav->level == 1U);
    tui_app_free(&app);
}

static void test_artist_order(void)
{
    tui_app_t app;
    char names[256];
    const tui_nav_t *nav;
    tui_panel_desc_t desc;
    unsigned step;

    /* The first press of A (already in Artists) sorts A-Z, the cursor follows its artist, the second restores Spotify's order. */
    v43_app_init(&app, 80U, 24U, false);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 12U, false));
    vao_names(&app, names, sizeof(names));
    CHECK_STR(names, "0,1,2,3,4,5,6,7,8,9,10,11");
    CHECK(tui_views_panel(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT, &desc) && strcmp(desc.title, "Artists") == 0);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN); /* on "Artist 3" */
    app.dirty = false;
    CHECK(press_none(&app, key_char('a')) && app.dirty && app.views.artists_sorted && app.section == TUI_SECTION_ARTISTS);
    vao_names(&app, names, sizeof(names));
    CHECK_STR(names, "0,1,10,11,2,3,4,5,6,7,8,9"); /* text order: "Artist 10" comes before "Artist 2" */
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 5U && nav->cur[0][TUI_FOCUS_RIGHT].selected == 5U);
    CHECK(tui_views_panel(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT, &desc) && strcmp(desc.title, "Artists (A-Z)") == 0);
    {
        char title[64];

        tui_views_title(&app.views, TUI_SECTION_ARTISTS, title, sizeof(title));
        CHECK_STR(title, "Artists (A-Z)");
    }
    CHECK(press_none(&app, key_char('A')) && !app.views.artists_sorted);
    vao_names(&app, names, sizeof(names));
    CHECK_STR(names, "0,1,2,3,4,5,6,7,8,9,10,11");
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 3U);
    tui_app_free(&app);

    /* Case is ignored, a tie keeps Spotify's order, non-ASCII letters follow "z". */
    {
        static const char *const k_names[] = {"bravo", "Alpha", "\xC3\x89lair", "alpha", "Zulu"};
        tui_dataset_t *ds;
        size_t i;

        v43_app_init(&app, 80U, 24U, false);
        CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 5U, false));
        ds = tui_cache_peek(&app.views.cache, TUI_WEB_ARTISTS, "");
        for (i = 0U; ds != NULL && i < 5U; ++i) {
            spotify_artist_t *a = (spotify_artist_t *)(void *)(ds->items + i * sizeof(*a));

            (void)snprintf(a->name, sizeof(a->name), "%s", k_names[i]);
        }
        CHECK(press_none(&app, key_char('a')));
        CHECK(ds != NULL && strcmp(((spotify_artist_t *)(void *)ds->items)[0].name, "Alpha") == 0 &&
              strcmp(((spotify_artist_t *)(void *)ds->items)[1].name, "alpha") == 0 &&
              strcmp(((spotify_artist_t *)(void *)ds->items)[2].name, "bravo") == 0 &&
              strcmp(((spotify_artist_t *)(void *)ds->items)[3].name, "Zulu") == 0 &&
              strcmp(((spotify_artist_t *)(void *)ds->items)[4].name, "\xC3\x89lair") == 0);
        CHECK(press_none(&app, key_char('a')) && strcmp(((spotify_artist_t *)(void *)ds->items)[0].name, "bravo") == 0 &&
              strcmp(((spotify_artist_t *)(void *)ds->items)[4].name, "Zulu") == 0);
        tui_app_free(&app);
    }

    /* Artists added later (a sync) land in the chosen order, whichever section is on screen, with no request. */
    v43_app_init(&app, 80U, 24U, false);
    CHECK(press_none(&app, key_char('a')) && app.views.artists_sorted); /* sorted before anything arrived */
    CHECK(press_none(&app, key_char('p')) && app.section == TUI_SECTION_PLAYLISTS);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 12U, false)); /* the library grows while Playlists is on screen */
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 12U, 3U, false));
    vao_names(&app, names, sizeof(names));
    CHECK_STR(names, "0,1,10,11,12,13,14,2,3,4,5,6,7,8,9");
    CHECK(app.views.outbox_count == 0U);
    CHECK(press_none(&app, key_char('a')) && app.section == TUI_SECTION_ARTISTS && app.views.artists_sorted); /* from elsewhere: only selects */
    tui_app_free(&app);

    /* Radio shares the list: R already in Radio changes the order for both, and every cursor into the list follows. */
    v43_app_init(&app, 80U, 24U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 12U, false));
    CHECK(press_none(&app, key_char('r')) && app.section == TUI_SECTION_RADIO && !app.views.artists_sorted);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN); /* "Artist 4" */
    CHECK(press_none(&app, key_char('r')) && app.views.artists_sorted && app.section == TUI_SECTION_RADIO);
    nav = tui_views_nav(&app.views, TUI_SECTION_RADIO);
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 6U && nav->cur[0][TUI_FOCUS_RIGHT].selected == 6U);
    CHECK(tui_views_panel(&app.views, TUI_SECTION_RADIO, TUI_FOCUS_LEFT, &desc) && strcmp(desc.title, "Artists (A-Z)") == 0);
    CHECK(press_none(&app, key_char('a')) && app.section == TUI_SECTION_ARTISTS && app.views.artists_sorted); /* the order is kept */
    CHECK(press_none(&app, key_char('r')) && app.section == TUI_SECTION_RADIO && app.views.artists_sorted);
    tui_app_free(&app);

    /* An artist opened at level 2 stays the opened one, whatever the order. */
    v43_app_init(&app, 80U, 24U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 12U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN); /* "Artist 2" */
    v43_tap(&app, TUI_KEY_ENTER);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    CHECK(nav->level == 2U && nav->open_idx[0] == 2U);
    CHECK(tui_views_toggle_artist_order(&app.views, TUI_SECTION_ARTISTS));
    CHECK(nav->open_idx[0] == 4U && nav->cur[1][TUI_FOCUS_LEFT].selected == 4U); /* 0,1,10,11,2 */
    {
        const tui_dataset_t *ds = tui_cache_peek(&app.views.cache, TUI_WEB_ARTISTS, "");

        CHECK(nav->level == 2U && ds != NULL && strcmp(nav->open_id[0], ((const spotify_artist_t *)(const void *)ds->items)[4].id) == 0);
    }
    CHECK(tui_views_toggle_artist_order(&app.views, TUI_SECTION_ARTISTS) && nav->open_idx[0] == 2U);
    /* At level 2 the key A goes up to level 1, as before (nothing is re-sorted). */
    CHECK(press_none(&app, key_char('a')) && nav->level == 1U && !app.views.artists_sorted);
    tui_app_free(&app);

    /* The search results take the keys A and R as they always did: they close the search and select the section. */
    v43_app_init(&app, 80U, 24U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 12U, false));
    tui_search_open(&app.search);
    app.search.mode = TUI_SEARCH_RESULTS;
    CHECK(press_none(&app, key_char('a')) && !app.views.artists_sorted && app.search.mode == TUI_SEARCH_OFF);
    CHECK(press_none(&app, key_char('r')) && app.section == TUI_SECTION_RADIO);
    tui_search_open(&app.search);
    app.search.mode = TUI_SEARCH_RESULTS;
    CHECK(press_none(&app, key_char('r')) && !app.views.artists_sorted && app.search.mode == TUI_SEARCH_OFF);
    tui_app_free(&app);

    /* In a long list the artist stays on screen after the change, about the middle of the panel. */
    v43_app_init(&app, 80U, 24U, false);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 60U, false));
    CHECK(press_none(&app, key_char('r')));
    for (step = 0U; step < 40U; ++step) {
        v43_tap(&app, TUI_KEY_DOWN);
    }
    nav = tui_views_nav(&app.views, TUI_SECTION_RADIO);
    CHECK(press_none(&app, key_char('r')) && app.views.artists_sorted);
    {
        const size_t sel = nav->cur[0][TUI_FOCUS_LEFT].selected;
        const size_t top = nav->cur[0][TUI_FOCUS_LEFT].scroll_top;
        const size_t lines = tui_views_viewport_lines(&app.views, TUI_SECTION_RADIO, TUI_FOCUS_LEFT);

        CHECK(sel >= top && sel < top + lines && sel - top == lines / 2U);
    }
    tui_app_free(&app);

    /* The Help says how to change the order. */
    {
        unsigned found = 0U;

        for (step = 0U; step < tui_help_line_count(); ++step) {
            found += (strstr(tui_help_line(step), "A-Z") != NULL) ? 1U : 0U;
        }
        CHECK(found == 2U);
    }
}

static void run_iteration_4_4_tests(void)
{
    test_v44_editing();
    test_v44_typing_keys();
    test_v44_results_navigation();
    test_v44_enter_actions();
    test_v44_open_results();
    test_v44_errors();
    test_v44_toast_dismissed_by_a_key();
    test_v44_render();
    test_v44_resize_everywhere();
    test_v44_parsers();
    test_v44_web_worker();
    test_artists_default_a_z();
    test_artist_order();
}

/* ------------------------------------------------- Iteration 5.1: library_store */

#define LIB51_ARTIST_A "4tZwfgrHOc3mvqYlEYSvVi"
#define LIB51_ARTIST_B "1uNFoZAHBGtllmzznpCI3s"
#define LIB51_PLAYLIST_A "37i9dQZF1DXcBWIGoYBM5M"
#define LIB51_PLAYLIST_B "37i9dQZEVXbMDoHDwVN2tF"
#define LIB51_SHOW_A "4rOoJ6Egrf8K2IrywzwOMk"
#define LIB51_SHOW_B "2MAi0BvDc6GTFvKFPXnkCL"

static spotify_artist_t lib51_artist(const char *id, const char *name, const char *genres)
{
    spotify_artist_t a;

    memset(&a, 0, sizeof(a));
    (void)snprintf(a.id, sizeof(a.id), "%s", id);
    (void)snprintf(a.uri, sizeof(a.uri), "spotify:artist:%s", id);
    (void)snprintf(a.name, sizeof(a.name), "%s", name);
    (void)snprintf(a.genres, sizeof(a.genres), "%s", genres);
    return a;
}

static spotify_playlist_t lib51_playlist(const char *id, const char *name, const char *owner, uint32_t total)
{
    spotify_playlist_t p;

    memset(&p, 0, sizeof(p));
    (void)snprintf(p.id, sizeof(p.id), "%s", id);
    (void)snprintf(p.uri, sizeof(p.uri), "spotify:playlist:%s", id);
    (void)snprintf(p.name, sizeof(p.name), "%s", name);
    (void)snprintf(p.owner, sizeof(p.owner), "%s", owner);
    p.total_items = total;
    return p;
}

static spotify_show_t lib51_show(const char *id, const char *name, uint32_t episodes, const char *description)
{
    spotify_show_t s;

    memset(&s, 0, sizeof(s));
    (void)snprintf(s.id, sizeof(s.id), "%s", id);
    (void)snprintf(s.uri, sizeof(s.uri), "spotify:show:%s", id);
    (void)snprintf(s.name, sizeof(s.name), "%s", name);
    s.total_episodes = episodes;
    (void)snprintf(s.description, sizeof(s.description), "%s", description);
    return s;
}

/** Parses a document made of the three arrays; returns the status and leaves the library in `lib`. */
static spotify_status_t lib51_parse(const char *artists, const char *playlists, const char *podcasts,
                                    library_store_t *lib, char *err, size_t err_cap)
{
    char doc[8192];

    (void)snprintf(doc, sizeof(doc), "{\"version\":1,\"artists\":%s,\"playlists\":%s,\"podcasts\":%s}", artists,
                   playlists, podcasts);
    return library_store_from_json(doc, strlen(doc), lib, err, err_cap);
}

static void test_library_codec(void)
{
    library_store_t lib;
    library_store_t again;
    char err[SPOTIFY_ERR_CAP];
    char *json;
    size_t len = 0U;

    library_store_init(&again);
    /* A complete document: every field, the defaults of the optional ones, the URI rebuilt from the id. */
    CHECK(lib51_parse("[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"Daft Punk\",\"genres\":\"electro, french house\"},"
                      "{\"id\":\"" LIB51_ARTIST_B "\",\"name\":\"Plain\",\"uri\":\"spotify:artist:evil\"}]",
                      "[{\"id\":\"" LIB51_PLAYLIST_A "\",\"name\":\"Hits\",\"owner\":\"Spotify\",\"total_items\":50,"
                      "\"play_only\":true,\"public\":true,\"collaborative\":false},"
                      "{\"id\":\"" LIB51_PLAYLIST_B "\",\"name\":\"Bare\"}]",
                      "[{\"id\":\"" LIB51_SHOW_A "\",\"name\":\"Pod\",\"total_episodes\":120,\"description\":\"Weekly\"}]",
                      &lib, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(lib.artist_count == 2U && lib.playlist_count == 2U && lib.podcast_count == 1U);
    CHECK_STR(lib.artists[0].name, "Daft Punk");
    CHECK_STR(lib.artists[0].genres, "electro, french house");
    CHECK_STR(lib.artists[0].uri, "spotify:artist:" LIB51_ARTIST_A);
    CHECK_STR(lib.artists[1].uri, "spotify:artist:" LIB51_ARTIST_B); /* the uri on disk is never trusted */
    CHECK_STR(lib.artists[1].genres, "");
    CHECK_STR(lib.playlists[0].owner, "Spotify");
    CHECK(lib.playlists[0].total_items == 50U && lib.playlists[0].items_restricted && lib.playlists[0].is_public);
    CHECK(!lib.playlists[0].collaborative);
    CHECK_STR(lib.playlists[1].owner, "");
    CHECK(lib.playlists[1].total_items == 0U && !lib.playlists[1].items_restricted && !lib.playlists[1].is_public);
    CHECK_STR(lib.playlists[0].uri, "spotify:playlist:" LIB51_PLAYLIST_A);
    CHECK(lib.podcasts[0].total_episodes == 120U);
    CHECK_STR(lib.podcasts[0].description, "Weekly");
    CHECK_STR(lib.podcasts[0].uri, "spotify:show:" LIB51_SHOW_A);

    /* Serialize -> parse keeps everything, and the text is indented for a human. */
    json = library_store_to_json(&lib, &len);
    CHECK(json != NULL && len == strlen(json));
    CHECK(json != NULL && strstr(json, "\n\t") != NULL && strstr(json, "\"version\":") != NULL);
    CHECK(json != NULL && strstr(json, "\"uri\"") == NULL && strstr(json, "uid") == NULL);
    CHECK(json != NULL && library_store_from_json(json, len, &again, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(again.artist_count == 2U && again.playlist_count == 2U && again.podcast_count == 1U);
    CHECK_STR(again.artists[0].genres, "electro, french house");
    CHECK(again.playlists[0].items_restricted && again.playlists[0].is_public && !again.playlists[0].collaborative);
    CHECK(again.playlists[0].total_items == 50U && again.podcasts[0].total_episodes == 120U);
    CHECK_STR(again.podcasts[0].description, "Weekly");
    library_store_free(&again);
    free(json);
    library_store_free(&lib);
    library_store_free(&lib); /* idempotent */

    /* Empty lists are a valid library. */
    CHECK(lib51_parse("[]", "[]", "[]", &lib, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(lib.artist_count == 0U && lib.playlist_count == 0U && lib.podcast_count == 0U);
    json = library_store_to_json(&lib, &len);
    CHECK(json != NULL && library_store_from_json(json, len, &again, err, sizeof(err)) == SPOTIFY_OK);
    library_store_free(&again);
    free(json);
    library_store_free(&lib);
}

static void test_library_rejects_corrupt(void)
{
    static const char *const bad_artists[] = {
        "[1]",                                                      /* not an object */
        "[\"" LIB51_ARTIST_A "\"]",                                 /* a bare string */
        "[{\"name\":\"No id\"}]",                                   /* no id */
        "[{\"id\":\"\",\"name\":\"Empty id\"}]",                    /* empty id */
        "[{\"id\":5,\"name\":\"Number id\"}]",                      /* id of another type */
        "[{\"id\":\"a b\",\"name\":\"Space\"}]",                    /* not Base62 */
        "[{\"id\":\"../me\",\"name\":\"Path\"}]",                   /* path traversal */
        "[{\"id\":\"spotify:artist:" LIB51_ARTIST_A "\",\"name\":\"Uri\"}]", /* a URI instead of the bare id */
        "[{\"id\":\"" LIB51_ARTIST_A "?x=1\",\"name\":\"Query\"}]", /* a query */
        "[{\"id\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\",\"name\":\"Long\"}]", /* 65 */
        "[{\"id\":\"" LIB51_ARTIST_A "\"}]",                        /* no name */
        "[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"\"}]",          /* empty name */
        "[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":7}]",             /* name of another type */
        "[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"X\",\"genres\":5}]", /* optional member of another type */
        "[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"Fine\"},{\"id\":\"!\",\"name\":\"Second is bad\"}]",
        "{}",                                                       /* not an array */
        "null",
    };
    static const char *const bad_playlists[] = {
        "[{\"id\":\"" LIB51_PLAYLIST_A "\",\"name\":\"P\",\"total_items\":\"abc\"}]",
        "[{\"id\":\"" LIB51_PLAYLIST_A "\",\"name\":\"P\",\"total_items\":-1}]",
        "[{\"id\":\"" LIB51_PLAYLIST_A "\",\"name\":\"P\",\"play_only\":\"yes\"}]",
        "[{\"id\":\"" LIB51_PLAYLIST_A "\",\"name\":\"P\",\"public\":1}]",
        "[{\"id\":\"" LIB51_PLAYLIST_A "\",\"name\":\"P\",\"owner\":[]}]",
    };
    static const char *const bad_documents[] = {
        "",
        "{",
        "[]",
        "null",
        "\"text\"",
        "{\"artists\":[],\"playlists\":[],\"podcasts\":[]}",                            /* no version */
        "{\"version\":0,\"artists\":[],\"playlists\":[],\"podcasts\":[]}",
        "{\"version\":2,\"artists\":[],\"playlists\":[],\"podcasts\":[]}",
        "{\"version\":\"1\",\"artists\":[],\"playlists\":[],\"podcasts\":[]}",
        "{\"version\":1,\"playlists\":[],\"podcasts\":[]}",                             /* no artists */
        "{\"version\":1,\"artists\":[],\"podcasts\":[]}",                               /* no playlists */
        "{\"version\":1,\"artists\":[],\"playlists\":[]}",                              /* no podcasts */
        "{\"version\":1,\"artists\":{},\"playlists\":[],\"podcasts\":[]}",
    };
    library_store_t lib;
    char err[SPOTIFY_ERR_CAP];
    char deep[256];
    size_t i;

    for (i = 0U; i < sizeof(bad_artists) / sizeof(bad_artists[0]); ++i) {
        err[0] = '\0';
        CHECK(lib51_parse(bad_artists[i], "[]", "[]", &lib, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
        CHECK(lib.artist_count == 0U && lib.artists == NULL && err[0] != '\0');
    }
    for (i = 0U; i < sizeof(bad_playlists) / sizeof(bad_playlists[0]); ++i) {
        CHECK(lib51_parse("[]", bad_playlists[i], "[]", &lib, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
        CHECK(lib.playlist_count == 0U && lib.playlists == NULL);
    }
    /* The same rules hold for the podcasts (and a show id is checked as a show id). */
    CHECK(lib51_parse("[]", "[]", "[{\"id\":\"x y\",\"name\":\"S\"}]", &lib, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(lib51_parse("[]", "[]", "[{\"id\":\"" LIB51_SHOW_A "\",\"name\":\"S\",\"total_episodes\":\"7\"}]", &lib, err,
                      sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(lib51_parse("[]", "[]", "[{\"id\":\"" LIB51_SHOW_A "\",\"name\":\"S\",\"description\":{}}]", &lib, err,
                      sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    for (i = 0U; i < sizeof(bad_documents) / sizeof(bad_documents[0]); ++i) {
        CHECK(library_store_from_json(bad_documents[i], strlen(bad_documents[i]), &lib, err, sizeof(err)) ==
              SPOTIFY_ERR_PROTOCOL);
        CHECK(lib.artists == NULL && lib.artist_count == 0U);
    }
    CHECK(library_store_from_json(NULL, 0U, &lib, NULL, 0U) == SPOTIFY_ERR_PROTOCOL); /* no err buffer at all */

    /* The message says where: the array and the index. */
    CHECK(lib51_parse("[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"Fine\"},{\"id\":\"!\",\"name\":\"Bad\"}]", "[]", "[]",
                      &lib, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "artists[1]") != NULL);

    /* Nesting beyond the JSON limit is refused by the bounded parser. */
    memset(deep, '[', 40U);
    memset(deep + 40, ']', 40U);
    deep[80] = '\0';
    CHECK(lib51_parse(deep, "[]", "[]", &lib, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
}

/** A document with `count` artists of ids `a0`, `a1`... (heap, the caller frees it). */
static char *lib51_many(size_t count, size_t *len)
{
    const size_t cap = count * 48U + 128U;
    char *doc = (char *)malloc(cap);
    size_t used;
    size_t i;

    if (doc == NULL) {
        return NULL;
    }
    used = (size_t)snprintf(doc, cap, "{\"version\":1,\"artists\":[");
    for (i = 0U; i < count; ++i) {
        used += (size_t)snprintf(doc + used, cap - used, "%s{\"id\":\"a%u\",\"name\":\"n%u\"}", i > 0U ? "," : "",
                                 (unsigned)i, (unsigned)i);
    }
    used += (size_t)snprintf(doc + used, cap - used, "],\"playlists\":[],\"podcasts\":[]}");
    *len = used;
    return doc;
}

static void test_library_limits_and_text(void)
{
    library_store_t lib;
    char err[SPOTIFY_ERR_CAP];
    size_t len = 0U;
    char *doc = lib51_many(LIBRARY_MAX_ITEMS, &len);

    library_store_init(&lib);
    /* Exactly the cap is fine, one more is refused (no silent truncation of the user's data). */
    CHECK(doc != NULL && library_store_from_json(doc, len, &lib, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(lib.artist_count == LIBRARY_MAX_ITEMS);
    library_store_free(&lib);
    free(doc);
    doc = lib51_many(LIBRARY_MAX_ITEMS + 1U, &len);
    CHECK(doc != NULL && library_store_from_json(doc, len, &lib, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(lib.artist_count == 0U && strstr(err, "more than") != NULL);
    free(doc);

    /* Terminal control characters in any text field never reach the screen. */
    CHECK(lib51_parse("[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"\\u001b[31mRed\\u0007\",\"genres\":\"g\\u009bx\"}]",
                      "[{\"id\":\"" LIB51_PLAYLIST_A "\",\"name\":\"a\\nb\",\"owner\":\"\\u001b]0;t\\u0007\"}]",
                      "[{\"id\":\"" LIB51_SHOW_A "\",\"name\":\"S\",\"description\":\"d\\r\\u007fe\"}]", &lib, err,
                      sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(lib.artists[0].name, "?[31mRed?");
    CHECK_STR(lib.artists[0].genres, "g?x");
    CHECK_STR(lib.playlists[0].name, "a?b");
    CHECK_STR(lib.playlists[0].owner, "?]0;t?");
    CHECK_STR(lib.podcasts[0].description, "d??e");
    library_store_free(&lib);
}

static void test_library_duplicates_and_remove(void)
{
    library_store_t lib;
    library_store_t copy;
    char err[SPOTIFY_ERR_CAP];
    spotify_artist_t extra = lib51_artist(LIB51_ARTIST_B, "Extra", "");

    /* An id twice in one list is a damaged file: it is named, and nothing is loaded. */
    CHECK(lib51_parse("[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"One\"},{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"Two\"}]",
                      "[]", "[]", &lib, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "artists[1]") != NULL && strstr(err, "duplicate id " LIB51_ARTIST_A) != NULL);
    CHECK(lib.artist_count == 0U && lib.artists == NULL);
    CHECK(lib51_parse("[]", "[{\"id\":\"" LIB51_PLAYLIST_A "\",\"name\":\"P\"},{\"id\":\"" LIB51_PLAYLIST_A "\",\"name\":\"P\"}]",
                      "[]", &lib, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "playlists[1]") != NULL);
    CHECK(lib51_parse("[]", "[]", "[{\"id\":\"" LIB51_SHOW_A "\",\"name\":\"S\"},{\"id\":\"" LIB51_SHOW_A "\",\"name\":\"T\"}]",
                      &lib, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(strstr(err, "podcasts[1]") != NULL);

    /* The same id in two different lists is not a duplicate (they are different kinds). */
    CHECK(lib51_parse("[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"One\"},{\"id\":\"" LIB51_ARTIST_B "\",\"name\":\"Two\"}]",
                      "[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"P\"}]", "[{\"id\":\"" LIB51_SHOW_A "\",\"name\":\"S\"}]",
                      &lib, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(lib.artist_count == 2U && lib.playlist_count == 1U && lib.podcast_count == 1U);

    /* A copy does not share memory. */
    CHECK(library_store_clone(&copy, &lib));
    CHECK(copy.artist_count == 2U && copy.artists != lib.artists);
    (void)snprintf(copy.artists[0].name, sizeof(copy.artists[0].name), "%s", "Changed");
    CHECK_STR(lib.artists[0].name, "One");

    /* Removing by id keeps the order of the others; an unknown or empty id removes nothing. */
    CHECK(!library_store_remove_artist(&lib, "nothere"));
    CHECK(!library_store_remove_artist(&lib, ""));
    CHECK(library_store_remove_artist(&lib, LIB51_ARTIST_A));
    CHECK(lib.artist_count == 1U && strcmp(lib.artists[0].id, LIB51_ARTIST_B) == 0);
    CHECK(!library_store_remove_artist(&lib, LIB51_ARTIST_A));
    CHECK(library_store_add_artist(&lib, &extra) == LIBRARY_ADD_PRESENT && lib.artist_count == 1U);
    CHECK(library_store_remove_playlist(&lib, LIB51_ARTIST_A) && lib.playlist_count == 0U);
    CHECK(!library_store_remove_playlist(&lib, LIB51_ARTIST_A));
    CHECK(library_store_remove_podcast(&lib, LIB51_SHOW_A) && lib.podcast_count == 0U);
    CHECK(!library_store_remove_podcast(&lib, LIB51_SHOW_A));
    CHECK(copy.artist_count == 2U && copy.playlist_count == 1U); /* the copy is untouched */

    library_store_free(&copy);
    library_store_free(&lib);
}

static void test_library_merge(void)
{
    library_store_t lib;
    library_merge_stats_t stats;
    spotify_artist_t artists[3];
    spotify_playlist_t playlists[2];
    spotify_show_t shows[2];
    spotify_artist_t dup[2];
    char err[SPOTIFY_ERR_CAP];
    size_t i;

    CHECK(lib51_parse("[{\"id\":\"" LIB51_ARTIST_A "\",\"name\":\"Local name\",\"genres\":\"jazz\"}]",
                      "[{\"id\":\"" LIB51_PLAYLIST_A "\",\"name\":\"Old\",\"owner\":\"me\",\"total_items\":5}]",
                      "[{\"id\":\"" LIB51_SHOW_A "\",\"name\":\"Old show\",\"total_episodes\":3,\"description\":\"old\"}]",
                      &lib, err, sizeof(err)) == SPOTIFY_OK);

    /* New ids are appended in the order given; the local-only entry stays; a changed name is refreshed;
     * an empty remote `genres` never wipes the local one. */
    artists[0] = lib51_artist(LIB51_ARTIST_A, "Remote name", "");
    artists[1] = lib51_artist(LIB51_ARTIST_B, "Second", "pop");
    artists[2] = lib51_artist("zzzz", "Third", "");
    memset(&stats, 0, sizeof(stats));
    CHECK(library_store_merge_artists(&lib, artists, 3U, &stats));
    CHECK(stats.artists_added == 2U && stats.artists_updated == 1U && stats.artists_skipped == 0U);
    CHECK(lib.artist_count == 3U);
    CHECK_STR(lib.artists[0].name, "Remote name");
    CHECK_STR(lib.artists[0].genres, "jazz");
    CHECK_STR(lib.artists[1].id, LIB51_ARTIST_B);
    CHECK_STR(lib.artists[2].id, "zzzz");

    /* The same data again changes nothing: no add, no update, so no write to disk. */
    memset(&stats, 0, sizeof(stats));
    CHECK(!library_store_merge_artists(&lib, artists, 3U, &stats));
    CHECK(stats.artists_added == 0U && stats.artists_updated == 0U && lib.artist_count == 3U);
    CHECK(!library_store_merge_artists(&lib, artists, 0U, NULL));

    /* A real genre replaces the old one. */
    artists[0] = lib51_artist(LIB51_ARTIST_A, "Remote name", "bebop");
    CHECK(library_store_merge_artists(&lib, artists, 1U, NULL));
    CHECK_STR(lib.artists[0].genres, "bebop");

    /* Playlists: numbers and flags follow the remote value, an empty owner does not wipe. */
    playlists[0] = lib51_playlist(LIB51_PLAYLIST_A, "New", "", 9U);
    playlists[0].items_restricted = true;
    playlists[0].collaborative = true;
    playlists[1] = lib51_playlist(LIB51_PLAYLIST_B, "Other", "Spotify", 1U);
    memset(&stats, 0, sizeof(stats));
    CHECK(library_store_merge_playlists(&lib, playlists, 2U, &stats));
    CHECK(stats.playlists_added == 1U && stats.playlists_updated == 1U);
    CHECK_STR(lib.playlists[0].name, "New");
    CHECK_STR(lib.playlists[0].owner, "me");
    CHECK(lib.playlists[0].total_items == 9U && lib.playlists[0].items_restricted && lib.playlists[0].collaborative);
    CHECK(!library_store_merge_playlists(&lib, playlists, 2U, NULL));
    playlists[0].total_items = 10U; /* only the count changed */
    CHECK(library_store_merge_playlists(&lib, playlists, 1U, NULL) && lib.playlists[0].total_items == 10U);

    /* Podcasts. */
    shows[0] = lib51_show(LIB51_SHOW_A, "Old show", 4U, "");
    shows[1] = lib51_show(LIB51_SHOW_B, "Fresh", 1U, "text");
    memset(&stats, 0, sizeof(stats));
    CHECK(library_store_merge_podcasts(&lib, shows, 2U, &stats));
    CHECK(stats.podcasts_added == 1U && stats.podcasts_updated == 1U);
    CHECK(lib.podcasts[0].total_episodes == 4U);
    CHECK_STR(lib.podcasts[0].description, "old");
    CHECK(!library_store_merge_podcasts(&lib, shows, 2U, NULL));

    library_store_free(&lib);
    library_store_init(&lib);
    artists[0] = lib51_artist(LIB51_ARTIST_A, "Renamed", "");
    CHECK(library_store_add_artist(&lib, &artists[0]) == LIBRARY_ADD_NEW);
    CHECK_STR(lib.artists[0].name, "Renamed");

    /* The same new id twice in one batch is added once; an item without id is ignored. */
    dup[0] = lib51_artist(LIB51_ARTIST_B, "B", "");
    dup[1] = lib51_artist(LIB51_ARTIST_B, "B", "");
    memset(&stats, 0, sizeof(stats));
    CHECK(library_store_merge_artists(&lib, dup, 2U, &stats) && stats.artists_added == 1U && lib.artist_count == 2U);
    dup[0] = lib51_artist("", "No id", "");
    CHECK(!library_store_merge_artists(&lib, dup, 1U, NULL) && lib.artist_count == 2U);

    /* The cap: the excess is counted, never silently lost, and nothing existing is dropped. */
    library_store_free(&lib);
    library_store_init(&lib);
    for (i = 0U; i < LIBRARY_MAX_ITEMS; ++i) {
        char id[16];

        (void)snprintf(id, sizeof(id), "id%u", (unsigned)i);
        dup[0] = lib51_artist(id, "n", "");
        CHECK(library_store_add_artist(&lib, &dup[0]) == 0);
    }
    CHECK(lib.artist_count == LIBRARY_MAX_ITEMS);
    dup[0] = lib51_artist("overflow1", "x", "");
    dup[1] = lib51_artist("id0", "renamed", "");
    memset(&stats, 0, sizeof(stats));
    CHECK(library_store_merge_artists(&lib, dup, 2U, &stats));
    CHECK(stats.artists_skipped == 1U && stats.artists_updated == 1U && stats.artists_added == 0U);
    CHECK(lib.artist_count == LIBRARY_MAX_ITEMS && strcmp(lib.artists[0].name, "renamed") == 0);
    CHECK(library_store_add_artist(&lib, &dup[0]) == LIBRARY_ADD_FAILED);
    library_store_free(&lib);
}

static void test_library_add(void)
{
    library_store_t lib;
    spotify_playlist_t p = lib51_playlist(LIB51_PLAYLIST_A, "P", "o", 1U);
    spotify_show_t s = lib51_show(LIB51_SHOW_A, "S", 1U, "d");
    spotify_artist_t a = lib51_artist(LIB51_ARTIST_A, "A", "g");

    library_store_init(&lib);
    CHECK(library_store_add_artist(&lib, &a) == LIBRARY_ADD_NEW && lib.artist_count == 1U);
    /* Already listed: nothing changes, not even the name. */
    (void)snprintf(a.name, sizeof(a.name), "%s", "A2");
    CHECK(library_store_add_artist(&lib, &a) == LIBRARY_ADD_PRESENT && lib.artist_count == 1U);
    CHECK_STR(lib.artists[0].name, "A");
    CHECK(library_store_add_playlist(&lib, &p) == LIBRARY_ADD_NEW && lib.playlist_count == 1U);
    p.total_items = 2U;
    CHECK(library_store_add_playlist(&lib, &p) == LIBRARY_ADD_PRESENT && lib.playlists[0].total_items == 1U);
    CHECK(library_store_add_podcast(&lib, &s) == LIBRARY_ADD_NEW && lib.podcast_count == 1U);
    CHECK(library_store_add_podcast(&lib, &s) == LIBRARY_ADD_PRESENT && lib.podcast_count == 1U);
    a.id[0] = '\0';
    CHECK(library_store_add_artist(&lib, &a) == LIBRARY_ADD_FAILED && lib.artist_count == 1U);
    library_store_free(&lib);
}

static void test_library_sort_names(void)
{
    static const char *const names[] = {"banana", "Apple", "cherry", "apple", "\xC3\x84rger", "Zed"};
    library_store_t lib;
    size_t i;

    CHECK(library_name_cmp("abc", "ABC") == 0 && library_name_cmp("abc", "abd") < 0 && library_name_cmp("b", "A") > 0);
    CHECK(library_name_cmp("", "a") < 0 && library_name_cmp("a", "ab") < 0 && library_name_cmp("z", "\xC3\x84") < 0);
    library_store_init(&lib);
    CHECK(library_store_sort_names(&lib)); /* empty */
    for (i = 0U; i < sizeof(names) / sizeof(names[0]); ++i) {
        char id[32];
        spotify_playlist_t p;
        spotify_show_t s;
        spotify_artist_t a;

        (void)snprintf(id, sizeof(id), "id%02uxxxxxxxxxxxxxxxxxx", (unsigned)i);
        p = lib51_playlist(id, names[i], "o", (uint32_t)i);
        s = lib51_show(id, names[i], (uint32_t)i, "d");
        a = lib51_artist(id, names[i], "g");
        CHECK(library_store_add_playlist(&lib, &p) == LIBRARY_ADD_NEW);
        CHECK(library_store_add_podcast(&lib, &s) == LIBRARY_ADD_NEW);
        CHECK(library_store_add_artist(&lib, &a) == LIBRARY_ADD_NEW);
        if (i == 0U) {
            CHECK(library_store_sort_names(&lib)); /* one entry */
            CHECK_STR(lib.playlists[0].name, "banana");
        }
    }
    CHECK(library_store_sort_names(&lib));
    /* Order: Apple, apple (equal: the one added first), banana, cherry, Zed, then the accented one after z. */
    CHECK_STR(lib.playlists[0].name, "Apple");
    CHECK_STR(lib.playlists[1].name, "apple");
    CHECK_STR(lib.playlists[2].name, "banana");
    CHECK_STR(lib.playlists[3].name, "cherry");
    CHECK_STR(lib.playlists[4].name, "Zed");
    CHECK_STR(lib.playlists[5].name, "\xC3\x84rger");
    /* The whole entry moves with its name. */
    CHECK_STR(lib.playlists[0].id, "id01xxxxxxxxxxxxxxxxxx");
    CHECK(lib.playlists[0].total_items == 1U && lib.playlists[2].total_items == 0U);
    CHECK_STR(lib.podcasts[1].name, "apple");
    CHECK_STR(lib.podcasts[1].id, "id03xxxxxxxxxxxxxxxxxx");
    CHECK(lib.podcasts[3].total_episodes == 2U);
    CHECK_STR(lib.podcasts[5].name, "\xC3\x84rger");
    /* The artists keep the order of the file. */
    CHECK_STR(lib.artists[0].name, "banana");
    CHECK_STR(lib.artists[5].name, "Zed");
    library_store_free(&lib);
    /* Two entries are enough to need the sort. */
    library_store_init(&lib);
    {
        spotify_playlist_t p1 = lib51_playlist("id00xxxxxxxxxxxxxxxxxx", "b", "o", 1U);
        spotify_playlist_t p2 = lib51_playlist("id01xxxxxxxxxxxxxxxxxx", "a", "o", 2U);

        CHECK(library_store_add_playlist(&lib, &p1) == LIBRARY_ADD_NEW);
        CHECK(library_store_add_playlist(&lib, &p2) == LIBRARY_ADD_NEW);
        CHECK(library_store_sort_names(&lib));
        CHECK_STR(lib.playlists[0].name, "a");
        CHECK_STR(lib.playlists[1].name, "b");
    }
    library_store_free(&lib);
}

static bool lib51_read(const char *path, char *buf, size_t cap, size_t *len)
{
    return platform_read_file(path, buf, cap, len) == 0;
}

static void test_library_disk(void)
{
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    char base[512];
    char dir[512];
    char lib_path[512];
    char bak_path[512];
    char long_dir[SPOTIC_PATH_CAP + 16U];
    char first[4096];
    char second[4096];
    char read_back[4096];
    size_t first_len = 0U;
    size_t second_len = 0U;
    size_t len = 0U;
    library_store_t lib;
    library_store_t loaded;
    char err[SPOTIFY_ERR_CAP];
    bool existed = true;
    spotify_artist_t a = lib51_artist(LIB51_ARTIST_A, "First", "");
    spotify_artist_t b = lib51_artist(LIB51_ARTIST_B, "Second", "");

    make_path(base, sizeof(base), root, "lib51");
    make_path(dir, sizeof(dir), base, "spotic");
    make_path(lib_path, sizeof(lib_path), dir, "library.json");
    make_path(bak_path, sizeof(bak_path), dir, "library.json.bak");
    (void)platform_remove_dir_recursive(base);

    /* No file (not even the directory): a valid empty library, and nothing is created by the load. */
    CHECK(library_store_load(dir, &loaded, &existed, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(!existed && loaded.artist_count == 0U && loaded.playlist_count == 0U && loaded.podcast_count == 0U);
    CHECK(!platform_file_exists(lib_path) && !platform_file_exists(dir));
    library_store_free(&loaded);

    /* The first save creates the directory and the file, and there is nothing to back up yet. */
    library_store_init(&lib);
    CHECK(library_store_add_artist(&lib, &a) == 0);
    CHECK(library_store_save(dir, &lib, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(platform_file_exists(lib_path) && !platform_file_exists(bak_path));
    CHECK(lib51_read(lib_path, first, sizeof(first), &first_len) && first_len > 0U);
    CHECK(library_store_load(dir, &loaded, &existed, err, sizeof(err)) == SPOTIFY_OK && existed);
    CHECK(loaded.artist_count == 1U && strcmp(loaded.artists[0].name, "First") == 0);
    library_store_free(&loaded);

    /* The second save keeps the previous content, byte for byte, in .bak. */
    CHECK(library_store_add_artist(&lib, &b) == 0);
    CHECK(library_store_save(dir, &lib, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(lib51_read(bak_path, read_back, sizeof(read_back), &len) && len == first_len && memcmp(read_back, first, len) == 0);
    CHECK(lib51_read(lib_path, second, sizeof(second) - 1U, &second_len) && second_len > first_len);
    second[second_len] = '\0';
    CHECK(strstr(second, "Second") != NULL);
    {
        char tmp_path[520];

        (void)snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", lib_path);
        CHECK(!platform_file_exists(tmp_path)); /* nothing is left behind by the atomic write */
    }

    /* A third save moves the second content into .bak. */
    CHECK(library_store_remove_artist(&lib, lib.artists[0].id));
    CHECK(library_store_save(dir, &lib, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(lib51_read(bak_path, read_back, sizeof(read_back), &len) && len == second_len && memcmp(read_back, second, len) == 0);
    library_store_free(&lib);

    /* A damaged file is an error and is left alone (the load never rewrites). */
    CHECK(write_file(lib_path, "{\"version\":1,\"artists\":[{\"id\":\"bad id\",\"name\":\"x\"}],\"playlists\":[],\"podcasts\":[]}"));
    CHECK(library_store_load(dir, &loaded, &existed, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(existed && loaded.artist_count == 0U && strstr(err, "artists[0]") != NULL);
    CHECK(lib51_read(lib_path, read_back, sizeof(read_back), &len) && len == strlen("{\"version\":1,\"artists\":[{\"id\":\"bad id\",\"name\":\"x\"}],\"playlists\":[],\"podcasts\":[]}"));
    CHECK(write_file(lib_path, ""));
    CHECK(library_store_load(dir, &loaded, &existed, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);

    /* A file over the 4 MiB cap is corrupt, not read. */
    {
        char *big = (char *)malloc(LIBRARY_FILE_MAX_BYTES + 2U);

        CHECK(big != NULL);
        if (big != NULL) {
            memset(big, ' ', LIBRARY_FILE_MAX_BYTES + 1U);
            big[LIBRARY_FILE_MAX_BYTES + 1U] = '\0';
            CHECK(write_file(lib_path, big));
            CHECK(library_store_load(dir, &loaded, &existed, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
            free(big);
        }
    }

    /* A save whose backup cannot be written leaves library.json exactly as it was. */
    library_store_init(&lib);
    CHECK(library_store_add_artist(&lib, &a) == 0);
    CHECK(write_file(lib_path, "keep me"));
    CHECK(platform_remove_file(bak_path) == 0);
    CHECK(platform_ensure_dir(bak_path) == 0); /* a directory where the backup file should go */
    CHECK(library_store_save(dir, &lib, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL && strstr(err, ".bak") != NULL);
    CHECK(lib51_read(lib_path, read_back, sizeof(read_back), &len) && len == 7U && memcmp(read_back, "keep me", 7U) == 0);
    library_store_free(&lib);

    /* Bad directories. */
    memset(long_dir, 'd', sizeof(long_dir) - 1U);
    long_dir[sizeof(long_dir) - 1U] = '\0';
    library_store_init(&lib);
    CHECK(library_store_save(long_dir, &lib, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(library_store_save("", &lib, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(library_store_save(NULL, &lib, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(library_store_load(long_dir, &loaded, &existed, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    CHECK(library_store_load("", &loaded, NULL, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
    library_store_free(&lib);

    (void)platform_remove_dir_recursive(base);
}

/* ---- 5.1 tests end ---- */

/* ------------------------------------------- Iteration 5.1: library in the views, sync, modal */

#define S51_BUF_CAP (256U * 1024U)

/** Answers the pending request (it must be of kind `expect`) with items first .. first + n - 1 of that kind. */
static bool s51_answer(tui_app_t *app, tui_web_kind_t expect, unsigned first, unsigned n, bool has_next,
                       const char *suffix)
{
    tui_web_request_t req;
    tui_web_result_t res;
    spotify_page_info_t info;
    const size_t elem = tui_web_item_size(expect);
    unsigned char *items;
    unsigned i;
    bool applied;

    if (!tui_views_take_request(&app->views, &req)) {
        return false;
    }
    CHECK(req.kind == expect);
    items = (unsigned char *)calloc((n > 0U) ? n : 1U, elem);
    if (items == NULL) {
        return false;
    }
    for (i = 0U; i < n; ++i) {
        void *item = items + (size_t)i * elem;
        char *name = (expect == TUI_WEB_ARTISTS)     ? ((spotify_artist_t *)item)->name
                     : (expect == TUI_WEB_PLAYLISTS) ? ((spotify_playlist_t *)item)->name
                                                     : ((spotify_show_t *)item)->name;
        char renamed[SPOTIFY_NAME_CAP];

        v43_item(expect, item, first + i);
        if (suffix != NULL) {
            (void)snprintf(renamed, sizeof(renamed), "%s%s", name, suffix);
            (void)snprintf(name, SPOTIFY_NAME_CAP, "%s", renamed);
        }
    }
    memset(&info, 0, sizeof(info));
    info.count = n;
    info.fetched = n;
    info.has_next = has_next;
    info.next_offset = first + n;
    if (expect == TUI_WEB_ARTISTS && has_next) {
        v43_id(TUI_WEB_ARTISTS, first + n - 1U, info.next_after, sizeof(info.next_after));
    }
    memset(&res, 0, sizeof(res));
    res.request_id = req.request_id;
    res.kind = expect;
    res.status = SPOTIFY_OK;
    v43_set_page(&res, &info, items);
    applied = tui_app_apply_result(app, &res);
    free(items);
    return applied;
}

/** Answers the pending request with a failure. */
static bool s51_fail(tui_app_t *app, spotify_status_t status, long http, uint32_t retry_after, const char *message)
{
    tui_web_request_t req;
    tui_web_result_t res;

    if (!tui_views_take_request(&app->views, &req)) {
        return false;
    }
    memset(&res, 0, sizeof(res));
    res.request_id = req.request_id;
    res.kind = req.kind;
    res.status = status;
    res.http_status = http;
    res.retry_after_s = retry_after;
    (void)snprintf(res.error, sizeof(res.error), "%s", message);
    return tui_app_apply_result(app, &res);
}

static bool s51_y(tui_app_t *app)
{
    return press_none(app, key_char('y'));
}

/** Empty scratch directory `name` under the test root. */
static void s51_dir(char *out, size_t cap, const char *name)
{
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    char base[512];

    make_path(base, sizeof(base), root, "sync51");
    make_path(out, cap, base, name);
    (void)platform_remove_dir_recursive(out);
}

/** Reads a file into a freshly allocated, terminated buffer (NULL when absent). */
static char *s51_read(const char *path, size_t *len)
{
    char *buf = (char *)malloc(S51_BUF_CAP);
    size_t got = 0U;

    if (buf == NULL || platform_read_file(path, buf, S51_BUF_CAP - 1U, &got) != 0) {
        free(buf);
        return NULL;
    }
    buf[got] = '\0';
    if (len != NULL) {
        *len = got;
    }
    return buf;
}

static void s51_set_empty_library(tui_app_t *app, const char *dir)
{
    library_store_t lib;

    library_store_init(&lib);
    tui_app_set_library(app, &lib, dir);
}

static void test_v51_library_in_views(void)
{
    tui_app_t app;
    library_store_t lib;
    const tui_dataset_t *ds;
    spotify_artist_t a;
    size_t k;

    /* The start screen asks for nothing and every root list is ready, empty and never requested. */
    v43_app_init(&app, 80U, 24U, false);
    CHECK(app.views.outbox_count == 0U);
    for (k = 0U; k < 3U; ++k) {
        static const tui_web_kind_t kinds[3] = {TUI_WEB_ARTISTS, TUI_WEB_PLAYLISTS, TUI_WEB_SHOWS};

        ds = tui_cache_peek(&app.views.cache, kinds[k], "");
        CHECK(ds != NULL && ds->state == TUI_DS_READY && ds->count == 0U && !ds->has_next && ds->inflight_id == 0U);
    }
    v43_ch(&app, 'p');
    v43_ch(&app, 'c');
    v43_ch(&app, 'r');
    v43_ch(&app, 'a');
    CHECK(app.views.outbox_count == 0U); /* choosing a section never fetches a root list */
    tui_app_free(&app);

    /* A loaded library shows at once, with the fields the panels need; the local library is the source. */
    v43_app_init(&app, 80U, 24U, false);
    library_store_init(&lib);
    a = lib51_artist("Ar00000000000000000000", "Local", "g");
    CHECK(library_store_add_artist(&lib, &a) == 0);
    {
        spotify_playlist_t p = lib51_playlist("Pl00000000000000000007", "Mix", "me", 12U);

        p.items_restricted = true;
        CHECK(library_store_add_playlist(&lib, &p) == 0);
    }
    tui_app_set_library(&app, &lib, NULL);
    CHECK(lib.artist_count == 0U && lib.artists == NULL); /* moved: the caller's copy is empty */
    CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT) == 1U);
    CHECK(tui_views_rows(&app.views, TUI_SECTION_PLAYLISTS, TUI_FOCUS_LEFT) == 1U);
    CHECK(tui_views_rows(&app.views, TUI_SECTION_PODCASTS, TUI_FOCUS_LEFT) == 0U);
    CHECK(app.views.outbox_count == 0U && app.dirty);
    /* Whatever the age of the clock, the root lists stay (no TTL) and nothing is requested. */
    app.now_ms = 1000U * TEST_LIST_TTL_MS;
    v43_ch(&app, 'p');
    v43_ch(&app, 'a');
    CHECK(app.views.outbox_count == 0U && tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT) == 1U);
    /* Handing over a second library frees the first. */
    library_store_init(&lib);
    tui_app_set_library(&app, &lib, NULL);
    CHECK(tui_views_rows(&app.views, TUI_SECTION_PLAYLISTS, TUI_FOCUS_LEFT) == 1U); /* the lists follow what sync loads */
    tui_app_free(&app);
}

static void test_v51_sync_flow(void)
{
    tui_app_t app;
    char dir[512];
    char lib_path[512];
    char bak_path[512];
    char *first_text;
    char *bak_text;
    char *later_text;
    library_store_t disk;
    char err[SPOTIFY_ERR_CAP];
    spotify_artist_t local_only = lib51_artist("Local0000000000000000", "Local only", "keep");
    size_t first_len = 0U;

    s51_dir(dir, sizeof(dir), "flow");
    make_path(lib_path, sizeof(lib_path), dir, "library.json");
    make_path(bak_path, sizeof(bak_path), dir, "library.json.bak");
    v43_app_init(&app, 100U, 30U, false);
    s51_set_empty_library(&app, dir);
    CHECK(library_store_add_artist(&app.library, &local_only) == 0);
    tui_views_load_library(&app.views, &app.library, 0U);

    /* Y asks for the artists first, one page at a time; the modal is up. */
    CHECK(!tui_library_sync_active(&app) && s51_y(&app));
    CHECK(tui_library_sync_active(&app) && app.views.outbox_count == 1U);
    CHECK(app.views.outbox[0].kind == TUI_WEB_ARTISTS && app.views.outbox[0].offset == 0U && app.views.outbox[0].after[0] == '\0');
    CHECK(app.views.outbox[0].request_id == app.sync.inflight_id);
    {
        char text[96];

        tui_library_sync_text(&app, text, sizeof(text));
        CHECK_STR(text, "Fetching Artists... (0 loaded)");
    }
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 50U, true, NULL));
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].kind == TUI_WEB_ARTISTS);
    {
        char last[SPOTIFY_ID_CAP];
        char text[96];

        v43_id(TUI_WEB_ARTISTS, 49U, last, sizeof(last));
        CHECK_STR(app.views.outbox[0].after, last); /* the cursor of the next page */
        tui_library_sync_text(&app, text, sizeof(text));
        CHECK_STR(text, "Fetching Artists... (50 loaded)");
    }
    CHECK(tui_cache_peek(&app.views.cache, TUI_WEB_ARTISTS, "")->count == 1U); /* nothing is shown before the end */
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 50U, 10U, false, NULL));
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].kind == TUI_WEB_PLAYLISTS && app.views.outbox[0].offset == 0U &&
          app.views.outbox[0].after[0] == '\0');
    CHECK(s51_answer(&app, TUI_WEB_PLAYLISTS, 0U, 50U, true, NULL));
    CHECK(app.views.outbox[0].kind == TUI_WEB_PLAYLISTS && app.views.outbox[0].offset == 50U);
    CHECK(s51_answer(&app, TUI_WEB_PLAYLISTS, 50U, 5U, false, NULL));
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].kind == TUI_WEB_SHOWS && app.views.outbox[0].offset == 0U);
    CHECK(!platform_file_exists(lib_path)); /* still nothing on disk */
    CHECK(s51_answer(&app, TUI_WEB_SHOWS, 0U, 3U, false, NULL));

    /* The last page commits: merged, saved, shown, summarised; the local-only entry is kept. */
    CHECK(!tui_library_sync_active(&app) && app.views.outbox_count == 0U);
    CHECK(app.library.artist_count == 61U && app.library.playlist_count == 55U && app.library.podcast_count == 3U);
    CHECK_STR(app.library.artists[0].name, "Local only");
    CHECK_STR(app.toast, "Sync complete: +60 artists, +55 playlists, +3 podcasts");
    CHECK(tui_app_toast_active(&app, app.now_ms));
    CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT) == 61U &&
          tui_views_rows(&app.views, TUI_SECTION_PLAYLISTS, TUI_FOCUS_LEFT) == 55U &&
          tui_views_rows(&app.views, TUI_SECTION_PODCASTS, TUI_FOCUS_LEFT) == 3U);
    CHECK(platform_file_exists(lib_path) && !platform_file_exists(bak_path)); /* the first write has nothing to back up */
    CHECK(library_store_load(dir, &disk, NULL, err, sizeof(err)) == SPOTIFY_OK && disk.artist_count == 61U &&
          disk.playlist_count == 55U && disk.podcast_count == 3U);
    library_store_free(&disk);
    first_text = s51_read(lib_path, &first_len);
    CHECK(first_text != NULL && first_len > 0U);

    /* A second sync with a renamed artist rewrites the file and keeps the previous one as .bak. */
    CHECK(s51_y(&app));
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 3U, false, " (renamed)"));
    CHECK(s51_answer(&app, TUI_WEB_PLAYLISTS, 0U, 0U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_SHOWS, 0U, 0U, false, NULL));
    CHECK(!tui_library_sync_active(&app) && app.library.artist_count == 61U);
    CHECK_STR(app.toast, "Sync complete: 3 updated");
    bak_text = s51_read(bak_path, NULL);
    CHECK(bak_text != NULL && first_text != NULL && strcmp(bak_text, first_text) == 0);
    later_text = s51_read(lib_path, NULL);
    CHECK(later_text != NULL && first_text != NULL && strcmp(later_text, first_text) != 0 && strstr(later_text, "(renamed)") != NULL);
    {
        const tui_dataset_t *ds = tui_cache_peek(&app.views.cache, TUI_WEB_ARTISTS, "");

        CHECK(ds != NULL && ds->count == 61U && strcmp(((const spotify_artist_t *)(const void *)ds->items)[1].name, "Artist 0 (renamed)") == 0);
    }

    /* Nothing new: no write at all (the file and its backup stay as they are). */
    CHECK(s51_y(&app));
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 3U, false, " (renamed)"));
    CHECK(s51_answer(&app, TUI_WEB_PLAYLISTS, 0U, 0U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_SHOWS, 0U, 0U, false, NULL));
    CHECK_STR(app.toast, "Sync complete: library is up to date");
    free(bak_text);
    bak_text = s51_read(bak_path, NULL);
    CHECK(bak_text != NULL && first_text != NULL && strcmp(bak_text, first_text) == 0); /* not rotated again */
    free(first_text);
    free(bak_text);
    free(later_text);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(dir);
}

static void test_v51_sync_failures(void)
{
    tui_app_t app;
    char dir[512];
    char lib_path[512];
    char *before;
    char *after;
    spotify_artist_t a = lib51_artist("Local0000000000000000", "Local only", "keep");

    s51_dir(dir, sizeof(dir), "fail");
    make_path(lib_path, sizeof(lib_path), dir, "library.json");
    v43_app_init(&app, 100U, 30U, false);
    s51_set_empty_library(&app, dir);
    CHECK(library_store_add_artist(&app.library, &a) == 0);
    CHECK(library_store_save(dir, &app.library, NULL, 0U) == SPOTIFY_OK);
    tui_views_load_library(&app.views, &app.library, 0U);
    before = s51_read(lib_path, NULL);
    CHECK(before != NULL);

    /* A 429 while the playlists are fetched: nothing changes anywhere, the message says when to retry. */
    CHECK(s51_y(&app));
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 5U, false, NULL));
    CHECK(s51_fail(&app, SPOTIFY_ERR_PROTOCOL, 429L, 7U, "Spotify Web API rate limit exceeded (HTTP 429). Retry after 7s."));
    CHECK(!tui_library_sync_active(&app) && app.views.outbox_count == 0U);
    CHECK(strstr(app.toast, "Retry after 7s") != NULL && app.library.artist_count == 1U);
    CHECK(app.sync.staged.artist_count == 0U && app.sync.staged.artists == NULL); /* what was fetched is dropped */
    after = s51_read(lib_path, NULL);
    CHECK(after != NULL && before != NULL && strcmp(before, after) == 0);
    free(after);
    CHECK(!tui_library_sync_active(&app) && tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT) == 1U);

    /* A failure in the last phase (the podcasts) must not write the artists and playlists that did arrive. */
    CHECK(s51_y(&app));
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 5U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_PLAYLISTS, 0U, 5U, false, NULL));
    CHECK(s51_fail(&app, SPOTIFY_ERR_NETWORK, 0L, 0U, "cannot reach the Spotify Web API: timeout"));
    CHECK(!tui_library_sync_active(&app) && strstr(app.toast, "timeout") != NULL);
    CHECK(app.library.artist_count == 1U && app.library.playlist_count == 0U);
    after = s51_read(lib_path, NULL);
    CHECK(after != NULL && before != NULL && strcmp(before, after) == 0);
    free(after);

    /* The worker could not take the request, and a full outbox: the sync ends with a message. */
    CHECK(s51_y(&app));
    {
        tui_web_request_t req;

        CHECK(tui_views_take_request(&app.views, &req));
        tui_app_request_not_sent(&app, &req);
    }
    CHECK(!tui_library_sync_active(&app) && strstr(app.toast, "busy") != NULL);
    {
        unsigned i;

        for (i = 0U; i < TUI_VIEWS_OUTBOX_CAP; ++i) {
            tui_web_request_t filler;

            memset(&filler, 0, sizeof(filler));
            filler.kind = TUI_WEB_ARTIST_ALBUMS;
            CHECK(tui_views_push_request(&app.views, &filler));
        }
    }
    CHECK(s51_y(&app));
    CHECK(!tui_library_sync_active(&app) && strstr(app.toast, "Too many") != NULL);
    app.views.outbox_count = 0U;

    /* An answer that is not the awaited page is not taken by the sync. */
    CHECK(s51_y(&app));
    {
        tui_web_result_t res;

        memset(&res, 0, sizeof(res));
        res.kind = TUI_WEB_ARTISTS;
        res.status = SPOTIFY_OK;
        res.request_id = app.sync.inflight_id + 99U;
        CHECK(!tui_app_apply_result(&app, &res) && tui_library_sync_active(&app) && app.sync.staged.artist_count == 0U);
    }
    tui_app_free(&app); /* quitting in the middle frees what was fetched; nothing is written */
    after = s51_read(lib_path, NULL);
    CHECK(after != NULL && before != NULL && strcmp(before, after) == 0);
    free(after);
    free(before);

    /* A library that cannot be saved is neither replaced in memory nor on screen. */
    v43_app_init(&app, 100U, 30U, false);
    s51_set_empty_library(&app, lib_path); /* "directory" is the library file itself: creating it fails */
    CHECK(s51_y(&app));
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 2U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_PLAYLISTS, 0U, 0U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_SHOWS, 0U, 0U, false, NULL));
    CHECK(!tui_library_sync_active(&app) && strstr(app.toast, "Sync failed") != NULL);
    CHECK(app.library.artist_count == 0U && tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT) == 0U);
    tui_app_free(&app);

    /* No directory at all (unit tests, never the real program): the merge works in memory only. */
    v43_app_init(&app, 100U, 30U, false);
    s51_set_empty_library(&app, NULL);
    CHECK(s51_y(&app));
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 2U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_PLAYLISTS, 0U, 0U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_SHOWS, 0U, 0U, false, NULL));
    CHECK(app.library.artist_count == 2U && tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT) == 2U);
    tui_app_free(&app);

    /* A page without items ends its list even when it claims there is more (no endless requests). */
    v43_app_init(&app, 100U, 30U, false);
    s51_set_empty_library(&app, NULL);
    CHECK(s51_y(&app));
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 0U, true, NULL));
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].kind == TUI_WEB_PLAYLISTS);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(dir);
}

static void test_v51_sync_cap(void)
{
    tui_app_t app;
    unsigned i;
    spotify_artist_t a;

    v43_app_init(&app, 100U, 30U, false);
    s51_set_empty_library(&app, NULL);
    for (i = 0U; i < LIBRARY_MAX_ITEMS - 1U; ++i) {
        char id[SPOTIFY_ID_CAP];

        (void)snprintf(id, sizeof(id), "id%u", i);
        a = lib51_artist(id, "n", "");
        CHECK(library_store_add_artist(&app.library, &a) == 0);
    }
    /* 1999 known + 5 new ones from Spotify: one fits, four are reported as not added. */
    CHECK(s51_y(&app));
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 5U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_PLAYLISTS, 0U, 0U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_SHOWS, 0U, 0U, false, NULL));
    CHECK(app.library.artist_count == LIBRARY_MAX_ITEMS);
    CHECK_STR(app.toast, "Sync complete: +1 artists (limit 2000 reached, 4 not added)");
    tui_app_free(&app);
}

static void test_v51_keys_while_syncing(void)
{
    tui_app_t app;
    tui_scmd_t cmd;
    tui_input_event_t resize = key_of(TUI_KEY_RESIZE);

    v43_app_init(&app, 100U, 30U, false);
    s51_set_empty_library(&app, NULL);
    CHECK(s51_y(&app));
    CHECK(app.views.outbox_count == 1U);

    /* Only Q, Ctrl+C and a resize are taken; everything else waits for the end of the sync. */
    CHECK(press_none(&app, key_char('y')) && app.views.outbox_count == 1U); /* not a second sync */
    CHECK(press_none(&app, key_char('p')) && app.section == TUI_SECTION_ARTISTS);
    CHECK(press_none(&app, key_char('h')) && !app.help_open);
    CHECK(press_none(&app, key_of(TUI_KEY_F1)) && !app.help_open);
    CHECK(press_none(&app, key_char('f')) && app.search.mode == TUI_SEARCH_OFF);
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && press_none(&app, key_of(TUI_KEY_DOWN)) && press_none(&app, key_of(TUI_KEY_ENTER)));
    CHECK(press_none(&app, key_of(TUI_KEY_TAB)) && app.focus == TUI_FOCUS_LEFT);
    CHECK(press_none(&app, key_of(TUI_KEY_SPACE)) && press_none(&app, key_of(TUI_KEY_LEFT)) && press_none(&app, key_of(TUI_KEY_RIGHT)));
    CHECK(press_none(&app, key_char('s')) && press_none(&app, key_char('t')));
    CHECK(tui_library_sync_active(&app) && !app.should_quit);
    app.dirty = false;
    CHECK(!tui_app_handle_key(&app, &resize, &cmd) && app.dirty && tui_library_sync_active(&app));

    /* Q quits, with the sync dropped and nothing written. */
    CHECK(press_none(&app, key_char('q')) && app.should_quit);
    tui_app_free(&app);

    v43_app_init(&app, 100U, 30U, false);
    s51_set_empty_library(&app, NULL);
    CHECK(s51_y(&app) && press_none(&app, key_of(TUI_KEY_CTRL_C)) && app.should_quit);
    tui_app_free(&app);

    /* Y works from every section and level; Y is text in the search box and closes the results. */
    v43_app_init(&app, 100U, 30U, false);
    s51_set_empty_library(&app, NULL);
    {
        static const char keys[4] = {'a', 'p', 'c', 'r'};
        unsigned i;

        for (i = 0U; i < 4U; ++i) {
            v43_ch(&app, keys[i]);
            CHECK(s51_y(&app) && tui_library_sync_active(&app));
            app.views.outbox_count = 0U;
            app.sync.phase = TUI_SYNC_IDLE; /* abandon it: the next section starts its own */
        }
    }
    v43_ch(&app, 'f');
    CHECK(app.search.mode == TUI_SEARCH_INPUT);
    CHECK(s51_y(&app) && !tui_library_sync_active(&app) && strcmp(app.search.text, "y") == 0);
    v43_tap(&app, TUI_KEY_ESC);
    v44_search(&app, "daft");
    CHECK(app.search.mode == TUI_SEARCH_RESULTS);
    CHECK(s51_y(&app) && tui_library_sync_active(&app) && app.search.mode == TUI_SEARCH_OFF);
    tui_app_free(&app);

    /* With Help open Y does nothing. */
    v43_app_init(&app, 100U, 30U, false);
    v43_ch(&app, 'h');
    CHECK(app.help_open && s51_y(&app) && !tui_library_sync_active(&app) && app.views.outbox_count == 0U);
    tui_app_free(&app);
}

static void test_v51_sync_refreshes_views(void)
{
    tui_app_t app;
    const tui_nav_t *nav;
    const tui_dataset_t *ds;
    char opened[SPOTIFY_ID_CAP];
    char names[256];
    size_t name_at;

    /* The A-Z order survives a sync and the cursor stays on the artist it was on. */
    v43_app_init(&app, 80U, 24U, false);
    s51_set_empty_library(&app, NULL);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 12U, false));
    CHECK(press_none(&app, key_char('a')) && app.views.artists_sorted);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_ARTISTS, "");
    CHECK(ds != NULL);
    (void)snprintf(names, sizeof(names), "%s", ((const spotify_artist_t *)(const void *)ds->items)[nav->cur[0][TUI_FOCUS_LEFT].selected].name);
    CHECK(s51_y(&app));
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 12U, 3U, false, NULL)); /* three more artists */
    CHECK(s51_answer(&app, TUI_WEB_PLAYLISTS, 0U, 0U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_SHOWS, 0U, 0U, false, NULL));
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_ARTISTS, "");
    name_at = nav->cur[0][TUI_FOCUS_LEFT].selected;
    CHECK(ds != NULL && ds->count == 15U && app.views.artists_sorted);
    CHECK(strcmp(((const spotify_artist_t *)(const void *)ds->items)[name_at].name, names) == 0);
    CHECK(strcmp(((const spotify_artist_t *)(const void *)ds->items)[0].name, "Artist 0") == 0 &&
          strcmp(((const spotify_artist_t *)(const void *)ds->items)[1].name, "Artist 1") == 0 &&
          strcmp(((const spotify_artist_t *)(const void *)ds->items)[2].name, "Artist 10") == 0);
    tui_app_free(&app);

    /* An opened playlist keeps its place when the list grows. */
    v43_app_init(&app, 80U, 24U, false);
    s51_set_empty_library(&app, NULL);
    v43_ch(&app, 'p');
    CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 2U, false));
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    nav = tui_views_nav(&app.views, TUI_SECTION_PLAYLISTS);
    (void)snprintf(opened, sizeof(opened), "%s", nav->open_id[0]);
    CHECK(nav->level == 2U && nav->open_idx[0] == 1U);
    app.views.outbox_count = 0U; /* the items of the playlist are not what this test answers */
    CHECK(s51_y(&app));
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 0U, false, NULL));
    CHECK(s51_answer(&app, TUI_WEB_PLAYLISTS, 0U, 4U, false, NULL)); /* two known, two new */
    CHECK(s51_answer(&app, TUI_WEB_SHOWS, 0U, 0U, false, NULL));
    CHECK(nav->level == 2U && nav->open_idx[0] == 1U && strcmp(nav->open_id[0], opened) == 0);
    CHECK(tui_views_rows(&app.views, TUI_SECTION_PLAYLISTS, TUI_FOCUS_LEFT) == 4U);
    tui_app_free(&app);

    /* An entity opened from the search that was not in the library is found as soon as a sync adds it. */
    v43_app_init(&app, 80U, 24U, false);
    s51_set_empty_library(&app, NULL);
    {
        tui_open_target_t target;
        tui_focus_t focus = TUI_FOCUS_LEFT;
        char id[SPOTIFY_ID_CAP];

        v43_id(TUI_WEB_ARTISTS, 2U, id, sizeof(id));
        memset(&target, 0, sizeof(target));
        target.kind = TUI_OPEN_ARTIST;
        (void)snprintf(target.id, sizeof(target.id), "%s", id);
        (void)snprintf(target.name, sizeof(target.name), "%s", "Artist 2");
        (void)tui_views_open(&app.views, &target, &focus, 0U);
        nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
        CHECK(nav->level == 2U && nav->open_idx[0] == TUI_IDX_NONE);
        CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 5U, false));
        CHECK(nav->open_idx[0] == 2U && nav->cur[1][TUI_FOCUS_LEFT].selected == 2U);
    }
    tui_app_free(&app);
}

static void test_v51_preload_margin(void)
{
    tui_app_t app;
    char id[SPOTIFY_ID_CAP];
    unsigned i;

    /* A detail list asks for its next page only when the cursor gets within TUI_PRELOAD_MARGIN of what is loaded
     * (the root lists are the library and have no pages). */
    v43_app_init(&app, 80U, 24U, false);
    s51_set_empty_library(&app, NULL);
    v43_ch(&app, 'c');
    CHECK(v43_feed(&app, TUI_WEB_SHOWS, "", 0U, 2U, false));
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_SHOWS, 0U, id, sizeof(id));
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, id, 0U, 50U, true));
    CHECK(app.views.outbox_count == 0U);
    for (i = 0U; i < 46U; ++i) {
        v43_tap(&app, TUI_KEY_DOWN);
    }
    CHECK(tui_views_nav(&app.views, TUI_SECTION_PODCASTS)->cur[1][TUI_FOCUS_RIGHT].selected == 46U);
    CHECK(app.views.outbox_count == 0U); /* 46 + 3 < 50 */
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].kind == TUI_WEB_SHOW_EPISODES && app.views.outbox[0].offset == 50U);
    tui_app_free(&app);
}

static void test_v51_play_only_404(void)
{
    tui_app_t app;
    const tui_dataset_t *ds;
    char id[SPOTIFY_ID_CAP];
    char uri[V43_URI_CAP];
    long statuses[3] = {403L, 404L, 500L};
    unsigned i;

    for (i = 0U; i < 3U; ++i) {
        v43_app_init(&app, 80U, 24U, false);
        s51_set_empty_library(&app, NULL);
        v43_ch(&app, 'p');
        CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 2U, false));
        CHECK(v43_enter_none(&app));
        v43_id(TUI_WEB_PLAYLISTS, 0U, id, sizeof(id));
        CHECK(v43_fail(&app, TUI_WEB_PLAYLIST_ITEMS, id, SPOTIFY_ERR_PROTOCOL, statuses[i], 0U, "denied"));
        ds = tui_cache_peek(&app.views.cache, TUI_WEB_PLAYLIST_ITEMS, id);
        CHECK(ds != NULL);
        if (statuses[i] == 500L) {
            CHECK(ds != NULL && !ds->play_only && ds->state == TUI_DS_ERROR); /* a real failure stays one */
        } else {
            CHECK(ds != NULL && ds->play_only && ds->state == TUI_DS_READY && ds->error[0] == '\0' && !ds->has_next);
            CHECK(tui_views_rows(&app.views, TUI_SECTION_PLAYLISTS, TUI_FOCUS_RIGHT) == 1U);
            CHECK(v43_key(&app, key_of(TUI_KEY_ENTER), uri, sizeof(uri)) && v43_uri_is(uri, "spotify:playlist:", TUI_WEB_PLAYLISTS, 0U));
        }
        tui_app_free(&app);
    }
    /* The 404 of any other list is an error, not a play-only state. */
    v43_app_init(&app, 80U, 24U, false);
    s51_set_empty_library(&app, NULL);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 2U, false));
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_ARTISTS, 0U, id, sizeof(id));
    CHECK(v43_fail(&app, TUI_WEB_ARTIST_ALBUMS, id, SPOTIFY_ERR_PROTOCOL, 404L, 0U, "not found"));
    ds = tui_cache_peek(&app.views.cache, TUI_WEB_ARTIST_ALBUMS, id);
    CHECK(ds != NULL && !ds->play_only && ds->state == TUI_DS_ERROR);
    tui_app_free(&app);
}

static void test_v51_render(void)
{
    static const unsigned sizes[3][2] = {{120U, 30U}, {80U, 24U}, {60U, 16U}};
    static const bool modes[2] = {false, true};
    tui_app_t app;
    tui_screen_t scr;
    unsigned s;
    unsigned m;
    unsigned cols;

    for (m = 0U; m < 2U; ++m) {
        for (s = 0U; s < 3U; ++s) {
            unsigned y;
            unsigned hint_rows = 0U;

            cols = sizes[s][0];
            app_with_song(&app, cols, sizes[s][1], modes[m]);
            CHECK(s51_y(&app));
            CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 50U, true, NULL));
            CHECK(tui_screen_init(&scr, cols, sizes[s][1]) == 0);
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "Syncing Library") && any_row_has(&scr, "Fetching Artists... (50 loaded)"));
            CHECK(any_row_has(&scr, "Press Q or Ctrl+C to quit"));
            for (y = 0U; y < scr.rows; ++y) {
                hint_rows += row_has(&scr, y, "Press Q or Ctrl+C to quit") ? 1U : 0U;
            }
            CHECK(hint_rows == 1U);
            tui_screen_free(&scr);
            tui_app_free(&app);
        }
    }
    /* A finished sync takes the box away. */
    app_with_song(&app, 80U, 24U, false);
    CHECK(s51_y(&app));
    CHECK(tui_screen_init(&scr, 80U, 24U) == 0);
    CHECK(s51_answer(&app, TUI_WEB_ARTISTS, 0U, 1U, false, NULL) && s51_answer(&app, TUI_WEB_PLAYLISTS, 0U, 0U, false, NULL) &&
          s51_answer(&app, TUI_WEB_SHOWS, 0U, 0U, false, NULL));
    tui_render(&app, &scr, 1000U);
    CHECK(!any_row_has(&scr, "Syncing Library") && any_row_has(&scr, "Sync complete: +1 artists"));
    tui_screen_free(&scr);
    tui_app_free(&app);

    /* The restricted-playlist notice. */
    app_with_song(&app, 100U, 30U, false);
    s51_set_empty_library(&app, NULL);
    v43_ch(&app, 'p');
    CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 3U, false));
    CHECK(tui_screen_init(&scr, 100U, 30U) == 0);
    {
        char id[SPOTIFY_ID_CAP];

        CHECK(v43_enter_none(&app));
        v43_id(TUI_WEB_PLAYLISTS, 0U, id, sizeof(id));
        CHECK(v43_fail(&app, TUI_WEB_PLAYLIST_ITEMS, id, SPOTIFY_ERR_PROTOCOL, 404L, 0U, "not found"));
    }
    tui_render(&app, &scr, 1000U);
    CHECK(any_row_has(&scr, "Track list not available for this playlist (Spotify API restriction).") &&
          any_row_has(&scr, "Select \"Play all\" and press Enter to play it anyway.") && !any_row_has(&scr, "not found"));
    tui_screen_free(&scr);
    tui_app_free(&app);
}

static void test_v51_footer_and_help(void)
{
    static const unsigned widths[] = {60U, 61U, 79U, 80U, 103U, 104U, 200U};
    tui_app_t app;
    tui_screen_t scr;
    tui_layout_t lay;
    unsigned i;
    unsigned lines_with_sync = 0U;

    memset(&lay, 0, sizeof(lay));

    for (i = 0U; i < sizeof(widths) / sizeof(widths[0]); ++i) {
        CHECK(tui_display_width(tui_footer_text(widths[i])) <= widths[i] - 4U);
        CHECK(strstr(tui_footer_text(widths[i]), "(Y)Sync") != NULL && strstr(tui_footer_text(widths[i]), "(H)elp") != NULL);
    }
    /* Drawn in full (not cut) at the narrowest size of each tier, in UTF-8 and in ASCII. */
    for (i = 0U; i < 2U; ++i) {
        app_with_song(&app, 60U, 16U, i == 1U);
        CHECK(tui_screen_init(&scr, 60U, 16U) == 0 && tui_layout_compute(60U, 16U, &lay));
        tui_render(&app, &scr, 1000U);
        CHECK(row_has(&scr, lay.footer_y, "(Y)Sync") && row_has(&scr, lay.footer_y, "(Q)uit"));
        tui_screen_free(&scr);
        tui_app_free(&app);
        app_with_song(&app, 80U, 24U, i == 1U);
        CHECK(tui_screen_init(&scr, 80U, 24U) == 0 && tui_layout_compute(80U, 24U, &lay));
        tui_render(&app, &scr, 1000U);
        CHECK(row_has(&scr, lay.footer_y, "(Y)Sync") && row_has(&scr, lay.footer_y, "(Q)uit"));
        tui_screen_free(&scr);
        tui_app_free(&app);
        app_with_song(&app, 104U, 24U, i == 1U);
        CHECK(tui_screen_init(&scr, 104U, 24U) == 0 && tui_layout_compute(104U, 24U, &lay));
        tui_render(&app, &scr, 1000U);
        CHECK(row_has(&scr, lay.footer_y, "(Y)Sync") && row_has(&scr, lay.footer_y, "(H)elp"));
        tui_screen_free(&scr);
        tui_app_free(&app);
    }
    /* The search footer stays as it was: Y is text while typing. */
    CHECK(strstr(tui_search_footer_text(80U), "(Y)") == NULL);
    /* The Help names the key, and every line still fits 50 columns. */
    for (i = 0U; i < tui_help_line_count(); ++i) {
        CHECK(tui_display_width(tui_help_line(i)) <= 50U);
        lines_with_sync += (strstr(tui_help_line(i), "Y         Sync") != NULL) ? 1U : 0U;
    }
    CHECK(lines_with_sync == 1U);
}

/* ---- 5.1 app tests end ---- */

static void run_iteration_5_1_tests(void)
{
    test_library_codec();
    test_library_rejects_corrupt();
    test_library_limits_and_text();
    test_library_duplicates_and_remove();
    test_library_merge();
    test_library_add();
    test_library_sort_names();
    test_album_columns_render();
    test_library_disk();
    test_v51_library_in_views();
    test_v51_sync_flow();
    test_v51_sync_failures();
    test_v51_sync_cap();
    test_v51_keys_while_syncing();
    test_v51_sync_refreshes_views();
    test_v51_preload_margin();
    test_v51_play_only_404();
    test_v51_render();
    test_v51_footer_and_help();
}

/* =============================================================== Iteration 5.2 */

static void test_web_url_parser(void)
{
    char id[SPOTIC_MAX_URI_ID_LEN + 1U];
    const char *type = NULL;
    static const struct {
        const char *url;
        const char *type;
        const char *id;
    } good[] = {
        {"https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi", "artist", "4tZwfgrHOc3mvqYlEYSvVi"},
        {"https://open.spotify.com/intl-it/artist/4tZwfgrHOc3mvqYlEYSvVi?si=abc123", "artist", "4tZwfgrHOc3mvqYlEYSvVi"},
        {"https://open.spotify.com/intl-pt-BR/playlist/37i9dQZF1DXcBWIGoYBM5M/?si=xyz&pt=1", "playlist", "37i9dQZF1DXcBWIGoYBM5M"},
        {"https://open.spotify.com/show/4rOoJ6Egrf8K2IrywzwOMk#top", "show", "4rOoJ6Egrf8K2IrywzwOMk"},
        {"https://open.spotify.com/show/4rOoJ6Egrf8K2IrywzwOMk/", "show", "4rOoJ6Egrf8K2IrywzwOMk"},
        {"https://open.spotify.com/show/4rOoJ6Egrf8K2IrywzwOMk/#x", "show", "4rOoJ6Egrf8K2IrywzwOMk"},
        {"https://open.spotify.com/intl-en_US/artist/a", "artist", "a"},
        {"https://open.spotify.com/intl-it/artist/x?", "artist", "x"},
        {"https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi?x=1/y", "artist", "4tZwfgrHOc3mvqYlEYSvVi"},
    };
    static const char *const bad[] = {
        "spotify:artist:4tZwfgrHOc3mvqYlEYSvVi",
        "http://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "HTTPS://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://OPEN.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com.evil.com/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com:443/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://user@open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://evil.com/https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com/track/0DiWol3AO6WpXZgp0goxAV",
        "https://open.spotify.com/album/4m2880jivSbbyEGAKfITCa",
        "https://open.spotify.com/episode/4m2880jivSbbyEGAKfITCa",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi/discography",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi//",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi.",
        "https://open.spotify.com/intl-/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com/intl-i/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com/intl-aaaaaaaaaaaaaaaaa/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com/intl-it!/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com/intl-it",
        "https://open.spotify.com/intl-it/",
        "https://open.spotify.com/it/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com/user/someone/playlist/37i9dQZF1DXcBWIGoYBM5M",
        "https://open.spotify.com/artist/bad-id!",
        "https://open.spotify.com/artist/",
        "https://open.spotify.com/artist",
        "https://open.spotify.com/artist/?si=1",
        "https://open.spotify.com/",
        "https://open.spotify.com",
        "https://spotify.link/abc123",
        " https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi ",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi?si=a b",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi?si=a\tb",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi\n",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi#a\x7f",
        "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi?si=\x1b[31m",
        "",
    };
    char url[SPOTIC_MAX_WEB_URL_LEN + 8U];
    size_t i;
    size_t n;

    for (i = 0U; i < sizeof(good) / sizeof(good[0]); ++i) {
        memset(id, 'Z', sizeof(id));
        type = NULL;
        CHECK(spotic_parse_web_url(good[i].url, &type, id, sizeof(id)) == 0);
        CHECK(type != NULL && strcmp(type, good[i].type) == 0);
        CHECK_STR(id, good[i].id);
        CHECK(spotic_parse_web_url(good[i].url, NULL, id, sizeof(id)) == 0); /* the type is optional */
    }
    for (i = 0U; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        memset(id, 'Z', sizeof(id));
        type = (const char *)id;
        CHECK(spotic_parse_web_url(bad[i], &type, id, sizeof(id)) == -1);
        CHECK(id[0] == 'Z' && id[sizeof(id) - 1U] == 'Z'); /* untouched on failure */
        CHECK(type == (const char *)id);
    }

    /* NULL arguments and a zero capacity. */
    CHECK(spotic_parse_web_url(NULL, &type, id, sizeof(id)) == -1);
    CHECK(spotic_parse_web_url(good[0].url, &type, NULL, sizeof(id)) == -1);
    CHECK(spotic_parse_web_url(good[0].url, &type, id, 0U) == -1);

    /* Capacity: the id plus its terminator must fit; a failure leaves the buffer alone (canary bytes). */
    {
        char tight[23];
        char small[22];

        memset(tight, 'Q', sizeof(tight));
        CHECK(spotic_parse_web_url(good[0].url, &type, tight, sizeof(tight)) == 0 && strcmp(tight, "4tZwfgrHOc3mvqYlEYSvVi") == 0);
        memset(small, 'Q', sizeof(small));
        CHECK(spotic_parse_web_url(good[0].url, &type, small, sizeof(small)) == -1);
        CHECK(small[0] == 'Q' && small[sizeof(small) - 1U] == 'Q');
    }

    /* The id is at most 64 characters. */
    {
        char big_id[SPOTIC_MAX_URI_ID_LEN + 1U];

        n = (size_t)snprintf(url, sizeof(url), "https://open.spotify.com/show/");
        memset(url + n, 'a', SPOTIC_MAX_URI_ID_LEN);
        url[n + SPOTIC_MAX_URI_ID_LEN] = '\0';
        CHECK(spotic_parse_web_url(url, &type, big_id, sizeof(big_id)) == 0 && strlen(big_id) == SPOTIC_MAX_URI_ID_LEN);
        url[n + SPOTIC_MAX_URI_ID_LEN] = 'a';
        url[n + SPOTIC_MAX_URI_ID_LEN + 1U] = '\0';
        CHECK(spotic_parse_web_url(url, &type, id, sizeof(id)) == -1);
    }

    /* The whole URL is at most SPOTIC_MAX_WEB_URL_LEN bytes (a long query is fine up to there). */
    n = (size_t)snprintf(url, sizeof(url), "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi?si=");
    memset(url + n, 'x', SPOTIC_MAX_WEB_URL_LEN - n);
    url[SPOTIC_MAX_WEB_URL_LEN] = '\0';
    CHECK(strlen(url) == SPOTIC_MAX_WEB_URL_LEN);
    CHECK(spotic_parse_web_url(url, &type, id, sizeof(id)) == 0);
    url[SPOTIC_MAX_WEB_URL_LEN] = 'x';
    url[SPOTIC_MAX_WEB_URL_LEN + 1U] = '\0';
    CHECK(spotic_parse_web_url(url, &type, id, sizeof(id)) == -1);
}

static void test_entity_parsers(void)
{
    static const char k_artist[] =
        "{\"id\":\"4tZwfgrHOc3mvqYlEYSvVi\",\"uri\":\"spotify:artist:4tZwfgrHOc3mvqYlEYSvVi\",\"name\":\"Daft\\u001b[31m Punk\","
        "\"genres\":[\"electro\",\"house\"],\"followers\":{\"total\":3}}";
    static const char k_playlist[] =
        "{\"id\":\"37i9dQZF1DXcBWIGoYBM5M\",\"name\":\"Hits\",\"owner\":{\"id\":\"spotify\",\"display_name\":\"Spotify\"},"
        "\"items\":{\"total\":50},\"public\":true,\"collaborative\":false}";
    static const char k_playlist_hidden[] = "{\"id\":\"37i9dQZF1DXcBWIGoYBM5M\",\"name\":\"Mix\",\"owner\":{\"id\":\"spotify\"}}";
    static const char k_show[] =
        "{\"id\":\"4rOoJ6Egrf8K2IrywzwOMk\",\"name\":\"Pod\",\"description\":\"About\",\"total_episodes\":12}";
    spotify_artist_t a;
    spotify_playlist_t p;
    spotify_show_t s;
    char err[SPOTIFY_ERR_CAP];

    CHECK(spotify_parse_artist_json(k_artist, sizeof(k_artist) - 1U, &a, err, sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(a.id, "4tZwfgrHOc3mvqYlEYSvVi");
    CHECK_STR(a.uri, "spotify:artist:4tZwfgrHOc3mvqYlEYSvVi");
    CHECK_STR(a.name, "Daft?[31m Punk"); /* control bytes never survive */
    CHECK_STR(a.genres, "electro, house");

    CHECK(spotify_parse_playlist_json(k_playlist, sizeof(k_playlist) - 1U, &p, err, sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(p.name, "Hits");
    CHECK_STR(p.owner, "Spotify");
    CHECK(p.total_items == 50U && !p.items_restricted && p.is_public && !p.collaborative);
    CHECK(spotify_parse_playlist_json(k_playlist_hidden, sizeof(k_playlist_hidden) - 1U, &p, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(p.items_restricted && p.total_items == 0U); /* no `items`: play only */
    CHECK_STR(p.owner, "spotify");

    CHECK(spotify_parse_show_json(k_show, sizeof(k_show) - 1U, &s, err, sizeof(err)) == SPOTIFY_OK);
    CHECK_STR(s.id, "4rOoJ6Egrf8K2IrywzwOMk");
    CHECK_STR(s.description, "About");
    CHECK(s.total_episodes == 12U);

    /* No usable id (missing, not Base62, wrong type), not an object, not JSON: nothing is returned. */
    CHECK(spotify_parse_artist_json("{\"name\":\"x\"}", 12U, &a, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL && a.id[0] == '\0');
    CHECK(strstr(err, "artist") != NULL);
    CHECK(spotify_parse_artist_json("{\"id\":\"bad id!\",\"name\":\"x\"}", 27U, &a, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_playlist_json("{\"id\":7}", 8U, &p, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL && p.id[0] == '\0');
    CHECK(spotify_parse_show_json("[]", 2U, &s, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL);
    CHECK(spotify_parse_show_json("nope", 4U, &s, err, sizeof(err)) == SPOTIFY_ERR_PROTOCOL && s.name[0] == '\0');
    CHECK(spotify_parse_show_json(k_show, sizeof(k_show) - 1U, NULL, err, sizeof(err)) == SPOTIFY_ERR_USAGE);
}

static void test_v52_web_worker(void)
{
    static const char k_artist[] =
        "{\"id\":\"ArtA\",\"uri\":\"spotify:artist:ArtA\",\"name\":\"Artist A\",\"genres\":[\"rock\"]}";
    static const char k_playlist[] =
        "{\"id\":\"PlOwn\",\"name\":\"Mine\",\"owner\":{\"id\":\"me\",\"display_name\":\"Me\"},\"items\":{\"total\":9}}";
    static const char k_playlist_hidden[] = "{\"id\":\"PlOth\",\"name\":\"Theirs\",\"owner\":{\"id\":\"them\"}}";
    static const char k_show[] = "{\"id\":\"ShowA\",\"name\":\"A Show\",\"description\":\"d\",\"total_episodes\":4}";
    static const char k_not_found[] = "{\"error\":{\"status\":404,\"message\":\"Resource not found\"}}";
    static const char k_forbidden[] = "{\"error\":{\"status\":403,\"message\":\"Forbidden\"}}";
    static const char k_limited[] = "{\"error\":{\"status\":429,\"message\":\"API rate limit exceeded\"}}";
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";
    hs_srv_t srv;
    spotify_config_t cfg;
    spotify_credentials_t creds;
    tui_web_t worker;
    tui_web_result_t res;
    tui_web_request_t req;
    char err[SPOTIFY_ERR_CAP];
    char dir[512];
    char file[512];
    char url[64];
    const spotify_page_info_t *info = NULL;
    const void *items = NULL;

    CHECK(platform_net_init() == 0);
    CHECK(http_client_global_init() == 0);
    memset(&srv, 0, sizeof(srv));
    srv.routes[0] = (hs_route_t){"/v1/artists/ArtA", 200, k_artist, "", 0U, 0};
    srv.routes[1] = (hs_route_t){"/v1/playlists/PlOwn", 200, k_playlist, "", 0U, 0};
    srv.routes[2] = (hs_route_t){"/v1/playlists/PlOth", 200, k_playlist_hidden, "", 0U, 0};
    srv.routes[3] = (hs_route_t){"/v1/shows/ShowA", 200, k_show, "", 0U, 0};
    srv.routes[4] = (hs_route_t){"/v1/playlists/Gone", 404, k_not_found, "", 0U, 0};
    srv.routes[5] = (hs_route_t){"/v1/playlists/Forb", 403, k_forbidden, "", 0U, 0};
    srv.routes[6] = (hs_route_t){"/v1/shows/Rate", 429, k_limited, "Retry-After: 7\r\n", 0U, 0};
    srv.route_count = 7U;
    CHECK(hs_start(&srv));
    (void)snprintf(url, sizeof(url), "http://127.0.0.1:%u", (unsigned)srv.port);
    set_env_var("SPOTIC_ACCOUNTS_URL", NULL);
    set_env_var("SPOTIC_WEB_API_URL", url);
    make_path(dir, sizeof(dir), root, "tui-web-entity");
    make_path(file, sizeof(file), dir, "web_auth.json");
    (void)platform_remove_file(file);
    CHECK(spotify_config_init(&cfg, dir, 8000U, err, sizeof(err)) == SPOTIFY_OK && cfg.allow_loopback_http);
    fill_credentials(&creds);
    (void)snprintf(creds.access_token, sizeof(creds.access_token), "%s", "AT-TEST");
    creds.expires_at = platform_unix_time_s() + 3600;
    CHECK(spotify_credentials_save(&cfg, &creds, err, sizeof(err)) == SPOTIFY_OK);
    CHECK(tui_web_start(&worker, &cfg, 0U) == 0);

    memset(&res, 0, sizeof(res));
    req = v43_request(TUI_WEB_GET_ARTIST, 1U, "ArtA");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 1U && res.kind == TUI_WEB_GET_ARTIST && res.status == SPOTIFY_OK);
    CHECK_STR(res.page.artist.name, "Artist A");
    CHECK(!tui_web_result_page(&res, &info, &items)); /* one entity, not a list */
    CHECK(tui_web_item_size(TUI_WEB_GET_ARTIST) == 0U);
    tui_web_result_free(&res);
    tui_web_result_free(&res);

    req = v43_request(TUI_WEB_GET_PLAYLIST, 2U, "PlOwn");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 2U && res.kind == TUI_WEB_GET_PLAYLIST && res.status == SPOTIFY_OK);
    CHECK_STR(res.page.playlist.name, "Mine");
    CHECK(res.page.playlist.total_items == 9U && !res.page.playlist.items_restricted);
    tui_web_result_free(&res);
    req = v43_request(TUI_WEB_GET_PLAYLIST, 3U, "PlOth");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    CHECK(res.status == SPOTIFY_OK && res.page.playlist.items_restricted);
    tui_web_result_free(&res);

    req = v43_request(TUI_WEB_GET_SHOW, 4U, "ShowA");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 4U && res.kind == TUI_WEB_GET_SHOW && res.status == SPOTIFY_OK);
    CHECK_STR(res.page.show.name, "A Show");
    CHECK(res.page.show.total_episodes == 4U);
    tui_web_result_free(&res);

    /* 404 and 403 carry their HTTP status (the Add dialog then asks for a name); 429 carries Retry-After. */
    req = v43_request(TUI_WEB_GET_PLAYLIST, 5U, "Gone");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 5U && res.status != SPOTIFY_OK && res.http_status == 404L && res.error[0] != '\0');
    tui_web_result_free(&res);
    req = v43_request(TUI_WEB_GET_PLAYLIST, 6U, "Forb");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 6U && res.status != SPOTIFY_OK && res.http_status == 403L);
    tui_web_result_free(&res);
    /* Only a Base62 id is ever put in a path: nothing else reaches the server. */
    {
        const int hits_before = hs_hits(&srv, 0U);

        req = v43_request(TUI_WEB_GET_ARTIST, 8U, "../me/following");
        CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
        CHECK(res.request_id == 8U && res.status == SPOTIFY_ERR_USAGE);
        tui_web_result_free(&res);
        CHECK(hs_hits(&srv, 0U) == hits_before);
    }
    req = v43_request(TUI_WEB_GET_SHOW, 9U, "Rate");
    CHECK(tui_web_post(&worker, &req) == 0 && v43_wait_result(&worker, &res, 8000U));
    CHECK(res.request_id == 9U && res.http_status == 429L && res.retry_after_s == 7U);
    tui_web_result_free(&res);

    CHECK(hs_hits(&srv, 0U) == 1 && hs_hits(&srv, 1U) == 1 && hs_hits(&srv, 3U) == 1);

    tui_web_stop(&worker);
    (void)platform_remove_dir_recursive(dir);
    hs_stop(&srv);
    set_env_var("SPOTIC_WEB_API_URL", NULL);
    http_client_global_cleanup();
    platform_net_cleanup();
}

/* ---- text input ---- */

static void test_text_edit(void)
{
    char buf[24];
    size_t cur = 0U;
    tui_input_event_t ev;
    size_t i;

    /* Characters of every width go in at the cursor; the cursor always lands on a character boundary. */
    memset(buf, 'Z', sizeof(buf));
    buf[0] = '\0';
    ev = key_char('a');
    CHECK(tui_text_edit(buf, 15U, &cur, &ev));
    ev = v44_utf8("\xC3\xA9");
    CHECK(tui_text_edit(buf, 15U, &cur, &ev));
    ev = v44_utf8("\xE6\xBC\xA2");
    CHECK(tui_text_edit(buf, 15U, &cur, &ev));
    ev = v44_utf8("\xF0\x9F\x98\x80");
    CHECK(tui_text_edit(buf, 15U, &cur, &ev));
    CHECK_STR(buf, "a\xC3\xA9\xE6\xBC\xA2\xF0\x9F\x98\x80");
    CHECK(cur == 10U);
    ev = key_of(TUI_KEY_LEFT);
    CHECK(tui_text_edit(buf, 15U, &cur, &ev) && cur == 6U); /* over the 4-byte emoji */
    CHECK(tui_text_edit(buf, 15U, &cur, &ev) && cur == 3U); /* over the 3-byte character */
    ev = key_of(TUI_KEY_BACKSPACE);
    CHECK(tui_text_edit(buf, 15U, &cur, &ev) && cur == 1U); /* the 2-byte e acute goes whole */
    CHECK_STR(buf, "a\xE6\xBC\xA2\xF0\x9F\x98\x80");
    ev = key_of(TUI_KEY_DELETE);
    CHECK(tui_text_edit(buf, 15U, &cur, &ev) && cur == 1U);
    CHECK_STR(buf, "a\xF0\x9F\x98\x80");
    ev = key_of(TUI_KEY_HOME);
    CHECK(tui_text_edit(buf, 15U, &cur, &ev) && cur == 0U && !tui_text_edit(buf, 15U, &cur, &ev));
    ev = key_of(TUI_KEY_LEFT);
    CHECK(!tui_text_edit(buf, 15U, &cur, &ev));
    ev = key_of(TUI_KEY_BACKSPACE);
    CHECK(!tui_text_edit(buf, 15U, &cur, &ev));
    ev = key_of(TUI_KEY_END);
    CHECK(tui_text_edit(buf, 15U, &cur, &ev) && cur == 5U && !tui_text_edit(buf, 15U, &cur, &ev));
    ev = key_of(TUI_KEY_RIGHT);
    CHECK(!tui_text_edit(buf, 15U, &cur, &ev));
    ev = key_of(TUI_KEY_DELETE);
    CHECK(!tui_text_edit(buf, 15U, &cur, &ev));

    /* The byte limit is never passed and a character is never cut to fit. */
    memset(buf, 'Z', sizeof(buf));
    (void)snprintf(buf, sizeof(buf), "%s", "abcd");
    cur = 4U;
    ev = v44_utf8("\xC3\xA9");
    CHECK(!tui_text_edit(buf, 5U, &cur, &ev) && cur == 4U); /* 4 + 2 > 5 */
    CHECK_STR(buf, "abcd");
    ev = key_char('e');
    CHECK(tui_text_edit(buf, 5U, &cur, &ev) && !tui_text_edit(buf, 5U, &cur, &ev));
    CHECK_STR(buf, "abcde");
    ev = key_of(TUI_KEY_SPACE);
    CHECK(!tui_text_edit(buf, 5U, &cur, &ev));
    CHECK(buf[6] == 'Z' && buf[7] == 'Z'); /* nothing was written past the terminator */

    /* Controls and keys that are not editing keys do nothing; Space inserts. */
    ev = key_char('\x01');
    CHECK(!tui_text_edit(buf, 23U, &cur, &ev));
    ev = key_of(TUI_KEY_ENTER);
    CHECK(!tui_text_edit(buf, 23U, &cur, &ev));
    ev = key_of(TUI_KEY_TAB);
    CHECK(!tui_text_edit(buf, 23U, &cur, &ev));
    ev = key_of(TUI_KEY_SPACE);
    cur = 2U;
    CHECK(tui_text_edit(buf, 23U, &cur, &ev) && cur == 3U);
    CHECK_STR(buf, "ab cde");

    /* A cursor past the end is brought back before anything happens. */
    cur = 99U;
    ev = key_char('x');
    CHECK(tui_text_edit(buf, 23U, &cur, &ev) && cur == 7U);
    CHECK_STR(buf, "ab cdex");

    /* The URL field holds a long address whole. */
    {
        static char url[SPOTIC_MAX_WEB_URL_LEN + 8U];

        url[0] = '\0';
        cur = 0U;
        ev = key_char('u');
        for (i = 0U; i < SPOTIC_MAX_WEB_URL_LEN + 5U; ++i) {
            (void)tui_text_edit(url, SPOTIC_MAX_WEB_URL_LEN, &cur, &ev);
        }
        CHECK(strlen(url) == SPOTIC_MAX_WEB_URL_LEN && cur == SPOTIC_MAX_WEB_URL_LEN);
    }
    CHECK(tui_text_char_len("", 0U) == 0U && tui_text_char_len("a\xE3\x82", 1U) == 2U);
}

/** The cell at (x, y) of the back grid holds exactly `glyph`. */
static bool s52_cell_is(const tui_screen_t *scr, unsigned x, unsigned y, const char *glyph)
{
    const tui_cell_t *c = cell_at(scr, x, y);

    return c->utf8_len == strlen(glyph) && memcmp(c->utf8, glyph, c->utf8_len) == 0;
}

static void test_text_field_draw(void)
{
    tui_screen_t scr;
    unsigned x;
    bool reverse_seen = false;
    const char *wide = "aaaaaaaa\xE6\xBC\xA2";

    CHECK(tui_screen_init(&scr, 30U, 3U) == 0);

    /* A wide character under the cursor at the right edge is shown whole, both columns, highlighted. */
    tui_text_field_draw(&scr, 0U, 0U, 12U, wide, 8U, true, NULL); /* 8 columns inside */
    CHECK(s52_cell_is(&scr, 0U, 0U, "[") && s52_cell_is(&scr, 10U, 0U, " ") && s52_cell_is(&scr, 11U, 0U, "]"));
    for (x = 2U; x < 10U; ++x) {
        if (s52_cell_is(&scr, x, 0U, "\xE6\xBC\xA2")) {
            CHECK(cell_at(&scr, x, 0U)->width == 2U && cell_at(&scr, x, 0U)->style.attr == TUI_ATTR_REVERSE);
            CHECK(x + 2U <= 10U); /* both columns are inside the box */
            reverse_seen = true;
        }
    }
    CHECK(reverse_seen);

    /* At the end of the text the cursor is a highlighted blank, always inside. */
    tui_screen_clear(&scr, (tui_style_t){TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_NONE});
    tui_text_field_draw(&scr, 0U, 0U, 12U, "abcdefghijklmnop", 16U, true, NULL);
    CHECK(cell_at(&scr, 9U, 0U)->style.attr == TUI_ATTR_REVERSE && s52_cell_is(&scr, 8U, 0U, "p"));
    CHECK(s52_cell_is(&scr, 2U, 0U, "j")); /* scrolled: 7 characters and the cursor fit */

    /* A combining mark under the cursor still gets a visible (blank) cursor cell. */
    tui_screen_clear(&scr, (tui_style_t){TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_NONE});
    tui_text_field_draw(&scr, 0U, 0U, 12U, "\xCC\x81" "abc", 0U, true, NULL);
    CHECK(cell_at(&scr, 2U, 0U)->style.attr == TUI_ATTR_REVERSE && cell_is(&scr, 2U, 0U, " ", 1U));

    /* Unfocused: no cursor; an empty field shows its placeholder; a long text is cut with an ellipsis. */
    tui_screen_clear(&scr, (tui_style_t){TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_NONE});
    tui_text_field_draw(&scr, 0U, 0U, 20U, "", 0U, false, "(optional)");
    CHECK(s52_cell_is(&scr, 2U, 0U, "(") && cell_at(&scr, 2U, 0U)->style.attr == TUI_ATTR_DIM);
    tui_text_field_draw(&scr, 0U, 1U, 12U, "abcdefghijklmnop", 3U, false, NULL);
    CHECK(s52_cell_is(&scr, 2U, 1U, "a") && s52_cell_is(&scr, 9U, 1U, "\xE2\x80\xA6") && cell_at(&scr, 5U, 1U)->style.attr == TUI_ATTR_NONE);

    /* Too narrow for a box: nothing is drawn. */
    tui_screen_clear(&scr, (tui_style_t){TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_NONE});
    tui_text_field_draw(&scr, 0U, 2U, 4U, "abc", 1U, true, NULL);
    CHECK(s52_cell_is(&scr, 0U, 2U, " ") && s52_cell_is(&scr, 3U, 2U, " "));
    tui_screen_free(&scr);
}

/* ---- the dialogs (pure) ---- */

static tui_modal_act_t modal_press(tui_modal_t *m, tui_input_event_t ev)
{
    bool changed = false;

    return tui_modal_key(m, &ev, &changed);
}

static void modal_type(tui_modal_t *m, const char *text)
{
    size_t i;

    for (i = 0U; text[i] != '\0'; ++i) {
        CHECK(modal_press(m, (text[i] == ' ') ? key_of(TUI_KEY_SPACE) : key_char(text[i])) == TUI_MODAL_ACT_NONE);
    }
}

#define S52_ARTIST_URL "https://open.spotify.com/intl-it/artist/4tZwfgrHOc3mvqYlEYSvVi?si=abc"

static void test_modal_add_state(void)
{
    tui_modal_t m;
    char id[SPOTIFY_ID_CAP];
    char name[SPOTIFY_NAME_CAP];
    bool changed = false;
    tui_input_event_t zev;

    tui_modal_open_add(&m, TUI_SECTION_RADIO); /* Radio has no list of its own */
    CHECK(m.kind == TUI_MODAL_NONE);
    tui_modal_open_add(&m, TUI_SECTION_ARTISTS);
    CHECK(m.kind == TUI_MODAL_ADD && m.add.field == TUI_ADD_FIELD_URL && m.add.url[0] == '\0');
    CHECK_STR(tui_modal_add_title(TUI_SECTION_ARTISTS), "Add Artist");
    CHECK_STR(tui_modal_add_title(TUI_SECTION_PLAYLISTS), "Add Playlist");
    CHECK_STR(tui_modal_add_title(TUI_SECTION_PODCASTS), "Add Podcast");

    /* Every letter is text, whatever shortcut it is outside the dialog. */
    modal_type(&m, "qshtyxdapcrf/ ");
    CHECK_STR(m.add.url, "qshtyxdapcrf/ ");
    CHECK(modal_press(&m, key_of(TUI_KEY_F1)) == TUI_MODAL_ACT_NONE && m.kind == TUI_MODAL_ADD);
    CHECK(modal_press(&m, key_of(TUI_KEY_LEFT)) == TUI_MODAL_ACT_NONE && m.add.url_cursor == 13U);
    CHECK(modal_press(&m, key_of(TUI_KEY_PGDN)) == TUI_MODAL_ACT_NONE);
    CHECK(modal_press(&m, key_of(TUI_KEY_ESC)) == TUI_MODAL_ACT_CANCEL);

    /* Tab, Up and Down move between the two fields; editing goes to the focused one. */
    tui_modal_open_add(&m, TUI_SECTION_ARTISTS);
    CHECK(modal_press(&m, key_of(TUI_KEY_TAB)) == TUI_MODAL_ACT_NONE && m.add.field == TUI_ADD_FIELD_NAME);
    modal_type(&m, "Daft");
    CHECK_STR(m.add.name, "Daft");
    CHECK(m.add.url[0] == '\0');
    (void)modal_press(&m, key_of(TUI_KEY_UP));
    CHECK(m.add.field == TUI_ADD_FIELD_URL);
    (void)modal_press(&m, key_of(TUI_KEY_DOWN));
    CHECK(m.add.field == TUI_ADD_FIELD_NAME);
    (void)modal_press(&m, key_of(TUI_KEY_TAB));

    /* Submitting: the address is checked before anything else. */
    modal_type(&m, "spotify:artist:4tZwfgrHOc3mvqYlEYSvVi");
    CHECK(modal_press(&m, key_of(TUI_KEY_ENTER)) == TUI_MODAL_ACT_SUBMIT);
    CHECK(tui_modal_add_submit(&m.add, id, sizeof(id), name, sizeof(name)) == TUI_ADD_STEP_INVALID);
    CHECK_STR(m.add.error, "Invalid URL. Expected https://open.spotify.com/<type>/<id>");
    CHECK(m.add.field == TUI_ADD_FIELD_URL);
    (void)modal_press(&m, key_of(TUI_KEY_ESC));

    tui_modal_open_add(&m, TUI_SECTION_ARTISTS);
    modal_type(&m, "https://open.spotify.com/intl-it/playlist/37i9dQZF1DXcBWIGoYBM5M");
    CHECK(tui_modal_add_submit(&m.add, id, sizeof(id), name, sizeof(name)) == TUI_ADD_STEP_INVALID);
    CHECK_STR(m.add.error, "That is a playlist URL. Switch to Playlists to add it.");
    tui_modal_open_add(&m, TUI_SECTION_PLAYLISTS);
    modal_type(&m, "https://open.spotify.com/show/4rOoJ6Egrf8K2IrywzwOMk");
    CHECK(tui_modal_add_submit(&m.add, id, sizeof(id), name, sizeof(name)) == TUI_ADD_STEP_INVALID);
    CHECK_STR(m.add.error, "That is a podcast URL. Switch to Podcasts to add it.");
    tui_modal_open_add(&m, TUI_SECTION_PODCASTS);
    modal_type(&m, "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi");
    CHECK(tui_modal_add_submit(&m.add, id, sizeof(id), name, sizeof(name)) == TUI_ADD_STEP_INVALID);
    CHECK_STR(m.add.error, "That is an artist URL. Switch to Artists to add it.");

    /* A valid address with no name asks Spotify; spaces around the address and the name are trimmed. */
    tui_modal_open_add(&m, TUI_SECTION_ARTISTS);
    modal_type(&m, "  " S52_ARTIST_URL "  \t");
    CHECK(tui_modal_add_submit(&m.add, id, sizeof(id), name, sizeof(name)) == TUI_ADD_STEP_LOOKUP);
    CHECK_STR(id, "4tZwfgrHOc3mvqYlEYSvVi");
    CHECK(name[0] == '\0' && m.add.error[0] == '\0');
    modal_type(&m, "x"); /* the URL field is still the focused one */
    (void)modal_press(&m, key_of(TUI_KEY_BACKSPACE));
    (void)modal_press(&m, key_of(TUI_KEY_TAB));
    modal_type(&m, "  Daft Punk \t ");
    CHECK(tui_modal_add_submit(&m.add, id, sizeof(id), name, sizeof(name)) == TUI_ADD_STEP_SAVE);
    CHECK_STR(name, "Daft Punk");

    /* While the answer is awaited only Esc does anything; the answer is then matched to the request. */
    tui_modal_add_lookup_sent(&m.add, 77U);
    CHECK(m.add.lookup_inflight && m.add.inflight_id == 77U);
    CHECK(modal_press(&m, key_of(TUI_KEY_ENTER)) == TUI_MODAL_ACT_NONE);
    CHECK(modal_press(&m, key_of(TUI_KEY_TAB)) == TUI_MODAL_ACT_NONE && m.add.field == TUI_ADD_FIELD_NAME);
    zev = key_char('z');
    (void)tui_modal_key(&m, &zev, &changed);
    CHECK(!changed && strstr(m.add.name, "z") == NULL);
    CHECK(modal_press(&m, key_of(TUI_KEY_ESC)) == TUI_MODAL_ACT_CANCEL);
    tui_modal_close(&m);
    CHECK(m.kind == TUI_MODAL_NONE && !m.add.lookup_inflight && m.add.inflight_id == 0U);

    /* Spotify hid it (403 or 404): a name is required, the flag is for playlists only, editing the URL forgets it. */
    tui_modal_open_add(&m, TUI_SECTION_PLAYLISTS);
    modal_type(&m, "https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M");
    CHECK(tui_modal_add_submit(&m.add, id, sizeof(id), name, sizeof(name)) == TUI_ADD_STEP_LOOKUP);
    tui_modal_add_lookup_sent(&m.add, 5U);
    tui_modal_add_hidden(&m.add, id, 404L);
    CHECK(!m.add.lookup_inflight && m.add.inflight_id == 0U && m.add.name_required && m.add.force_play_only);
    CHECK(m.add.field == TUI_ADD_FIELD_NAME && strstr(m.add.error, "HTTP 404") != NULL);
    CHECK(tui_modal_add_submit(&m.add, id, sizeof(id), name, sizeof(name)) == TUI_ADD_STEP_INVALID); /* still no name */
    CHECK_STR(m.add.error, "Spotify hides this item. Enter a name to save it.");
    CHECK(m.add.field == TUI_ADD_FIELD_NAME);
    modal_type(&m, "Mix");
    CHECK(tui_modal_add_submit(&m.add, id, sizeof(id), name, sizeof(name)) == TUI_ADD_STEP_SAVE && m.add.force_play_only);
    (void)modal_press(&m, key_of(TUI_KEY_TAB));
    (void)modal_press(&m, key_of(TUI_KEY_BACKSPACE));
    CHECK(!m.add.name_required && !m.add.force_play_only && m.add.pending_id[0] == '\0' && m.add.error[0] == '\0');
    tui_modal_open_add(&m, TUI_SECTION_ARTISTS);
    modal_type(&m, S52_ARTIST_URL);
    tui_modal_add_hidden(&m.add, "4tZwfgrHOc3mvqYlEYSvVi", 403L);
    CHECK(m.add.name_required && !m.add.force_play_only && strstr(m.add.error, "HTTP 403") != NULL);
    tui_modal_add_failed(&m.add, "network down");
    CHECK_STR(m.add.error, "network down");
    CHECK(!m.add.lookup_inflight);

    /* Moving the cursor in the URL keeps what was learned of it. */
    (void)modal_press(&m, key_of(TUI_KEY_TAB)); /* focus the URL again (hidden() put it on the name) */
    (void)modal_press(&m, key_of(TUI_KEY_LEFT));
    (void)modal_press(&m, key_of(TUI_KEY_HOME));
    CHECK(m.add.name_required);

    /* A long address (more than the 200 bytes of the search box) is held whole. */
    tui_modal_open_add(&m, TUI_SECTION_ARTISTS);
    modal_type(&m, "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi?si=");
    {
        size_t i;

        for (i = 0U; i < 400U; ++i) {
            (void)modal_press(&m, key_char('k'));
        }
    }
    CHECK(strlen(m.add.url) > 450U);
    CHECK(tui_modal_add_submit(&m.add, id, sizeof(id), name, sizeof(name)) == TUI_ADD_STEP_LOOKUP);
    CHECK_STR(id, "4tZwfgrHOc3mvqYlEYSvVi");

    /* A name is held to its own limit. */
    tui_modal_open_add(&m, TUI_SECTION_ARTISTS);
    (void)modal_press(&m, key_of(TUI_KEY_TAB));
    {
        size_t i;

        for (i = 0U; i < 300U; ++i) {
            (void)modal_press(&m, key_char('n'));
        }
    }
    CHECK(strlen(m.add.name) == TUI_MODAL_NAME_MAX);
}

static void test_modal_delete_state(void)
{
    tui_modal_t m;
    static const char *const ignored[] = {"q", "Q", "s", "x", "d", "a", "h", "j"};
    size_t i;

    tui_modal_open_delete(&m, TUI_SECTION_PLAYLISTS, "37i9dQZF1DXcBWIGoYBM5M", "Hits");
    CHECK(m.kind == TUI_MODAL_DELETE && m.del.section == TUI_SECTION_PLAYLISTS);
    CHECK_STR(m.del.id, "37i9dQZF1DXcBWIGoYBM5M");
    CHECK_STR(m.del.name, "Hits");
    for (i = 0U; i < sizeof(ignored) / sizeof(ignored[0]); ++i) {
        CHECK(modal_press(&m, key_char(ignored[i][0])) == TUI_MODAL_ACT_NONE);
    }
    CHECK(modal_press(&m, key_of(TUI_KEY_SPACE)) == TUI_MODAL_ACT_NONE);
    CHECK(modal_press(&m, key_of(TUI_KEY_LEFT)) == TUI_MODAL_ACT_NONE);
    CHECK(modal_press(&m, key_of(TUI_KEY_F1)) == TUI_MODAL_ACT_NONE);
    CHECK(modal_press(&m, key_of(TUI_KEY_TAB)) == TUI_MODAL_ACT_NONE);
    CHECK(modal_press(&m, key_char('y')) == TUI_MODAL_ACT_CONFIRM);
    CHECK(modal_press(&m, key_char('Y')) == TUI_MODAL_ACT_CONFIRM);
    CHECK(modal_press(&m, key_of(TUI_KEY_ENTER)) == TUI_MODAL_ACT_CONFIRM);
    CHECK(modal_press(&m, key_char('n')) == TUI_MODAL_ACT_CANCEL);
    CHECK(modal_press(&m, key_char('N')) == TUI_MODAL_ACT_CANCEL);
    CHECK(modal_press(&m, key_of(TUI_KEY_ESC)) == TUI_MODAL_ACT_CANCEL);
    tui_modal_close(&m);
    CHECK(m.kind == TUI_MODAL_NONE && modal_press(&m, key_of(TUI_KEY_ENTER)) == TUI_MODAL_ACT_NONE);

    /* The footers fit the narrowest terminal (cols - 4 columns at 60). */
    CHECK(tui_display_width(tui_modal_footer_text(TUI_MODAL_ADD)) <= 56U);
    CHECK(tui_display_width(tui_modal_footer_text(TUI_MODAL_DELETE)) <= 56U);
}

/* ---- the dialogs inside the app ---- */

typedef struct {
    char dir[512];
    char file[600];
    char bak[600];
} s52_disk_t;

/** An app with `n` artists, playlists and podcasts in the library and a scratch directory to save into. */
static void s52_app(tui_app_t *app, s52_disk_t *disk, const char *name, unsigned n)
{
    app_with_song(app, 100U, 30U, false);
    s51_dir(disk->dir, sizeof(disk->dir), name);
    make_path(disk->file, sizeof(disk->file), disk->dir, "library.json");
    make_path(disk->bak, sizeof(disk->bak), disk->dir, "library.json.bak");
    s51_set_empty_library(app, disk->dir);
    CHECK(v43_feed(app, TUI_WEB_ARTISTS, "", 0U, n, false));
    CHECK(v43_feed(app, TUI_WEB_PLAYLISTS, "", 0U, n, false));
    CHECK(v43_feed(app, TUI_WEB_SHOWS, "", 0U, n, false));
}

/** A key that must neither command Soloist nor quit. */
static bool s52_quiet(tui_app_t *app, tui_input_event_t ev)
{
    tui_scmd_t cmd;
    const bool command = press(app, ev, &cmd);

    return !command && !app->should_quit;
}

static void s52_type(tui_app_t *app, const char *text)
{
    size_t i;

    for (i = 0U; text[i] != '\0'; ++i) {
        CHECK(s52_quiet(app, (text[i] == ' ') ? key_of(TUI_KEY_SPACE) : key_char(text[i])));
    }
}

static void s52_url(char *out, size_t cap, const char *type, tui_web_kind_t kind, unsigned index)
{
    char id[SPOTIFY_ID_CAP];

    v43_id(kind, index, id, sizeof(id));
    (void)snprintf(out, cap, "https://open.spotify.com/intl-it/%s/%s?si=abc123", type, id);
}

/** Takes the lookup the Add dialog queued, if any. */
static bool s52_take(tui_app_t *app, tui_web_kind_t kind, tui_web_request_t *req)
{
    return tui_views_take_request(&app->views, req) && req->kind == kind;
}

/** Answers `req` as Spotify would for entity `index` (or with `status` / `http` when it fails). */
static bool s52_answer52(tui_app_t *app, const tui_web_request_t *req, unsigned index, spotify_status_t status, long http)
{
    tui_web_result_t res;

    memset(&res, 0, sizeof(res));
    res.request_id = req->request_id;
    res.kind = req->kind;
    (void)snprintf(res.id, sizeof(res.id), "%s", req->id);
    res.status = status;
    if (status != SPOTIFY_OK) {
        res.http_status = http;
        (void)snprintf(res.error, sizeof(res.error), "%s", "Spotify said no");
        return tui_app_apply_result(app, &res);
    }
    if (req->kind == TUI_WEB_GET_ARTIST) {
        v43_item(TUI_WEB_ARTISTS, &res.page.artist, index);
    } else if (req->kind == TUI_WEB_GET_PLAYLIST) {
        v43_item(TUI_WEB_PLAYLISTS, &res.page.playlist, index);
    } else {
        v43_item(TUI_WEB_SHOWS, &res.page.show, index);
    }
    return tui_app_apply_result(app, &res);
}

static size_t s52_names(const tui_app_t *app, tui_web_kind_t kind, char *out, size_t cap)
{
    const tui_dataset_t *ds = tui_cache_peek(&app->views.cache, kind, "");
    size_t i;
    size_t used = 0U;

    out[0] = '\0';
    for (i = 0U; ds != NULL && i < ds->count; ++i) {
        const char *name = tui_panels_item_name(kind, ds->items + i * tui_web_item_size(kind));
        const int n = snprintf(out + used, cap - used, "%s%s", i == 0U ? "" : ",", name);

        if (n < 0 || (size_t)n >= cap - used) {
            break;
        }
        used += (size_t)n;
    }
    return (ds != NULL) ? ds->count : 0U;
}

static const tui_nav_t *s52_nav(const tui_app_t *app, tui_section_t section)
{
    return tui_views_nav(&app->views, section);
}

static void test_v52_add_opens_and_isolates_keys(void)
{
    tui_app_t app;
    s52_disk_t disk;
    tui_scmd_t cmd;
    tui_input_event_t ev;
    static const char k_text[] = "qshtyxdapcrf/ ";

    s52_app(&app, &disk, "add_keys", 3U);

    /* D opens the dialog of the section shown, in all three library sections. */
    CHECK(s52_quiet(&app, key_char('d')) && app.modal.kind == TUI_MODAL_ADD && app.modal.add.section == TUI_SECTION_ARTISTS);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)) && app.modal.kind == TUI_MODAL_NONE);
    v43_ch(&app, 'p');
    CHECK(s52_quiet(&app, key_char('D')) && app.modal.kind == TUI_MODAL_ADD && app.modal.add.section == TUI_SECTION_PLAYLISTS);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)));
    v43_ch(&app, 'c');
    CHECK(s52_quiet(&app, key_char('d')) && app.modal.add.section == TUI_SECTION_PODCASTS);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)));

    /* In Radio there is nothing to add to: a hint, no dialog. */
    v43_ch(&app, 'r');
    CHECK(s52_quiet(&app, key_char('d')) && app.modal.kind == TUI_MODAL_NONE);
    CHECK(tui_app_toast_active(&app, app.now_ms) && strcmp(app.toast, "Switch to Artists (A) to add artists.") == 0);
    v43_ch(&app, 'a');

    /* With Help open D does nothing; Help cannot be opened from inside the dialog. */
    v43_ch(&app, 'h');
    CHECK(app.help_open && s52_quiet(&app, key_char('d')) && app.modal.kind == TUI_MODAL_NONE);
    v43_ch(&app, 'h');
    CHECK(!app.help_open);
    CHECK(s52_quiet(&app, key_char('d')));
    CHECK(s52_quiet(&app, key_of(TUI_KEY_F1)) && !app.help_open && app.modal.kind == TUI_MODAL_ADD);

    /* Every shortcut is text; nothing reaches Soloist, the sections, the search or the sync. */
    s52_type(&app, k_text);
    CHECK_STR(app.modal.add.url, k_text);
    CHECK(app.section == TUI_SECTION_ARTISTS && app.search.mode == TUI_SEARCH_OFF && !tui_library_sync_active(&app));
    CHECK(app.views.outbox_count == 0U && !app.help_open);
    ev = key_of(TUI_KEY_SPACE);
    CHECK(!press(&app, ev, &cmd)); /* Space does not play or pause */
    ev = key_of(TUI_KEY_RIGHT);
    CHECK(!press(&app, ev, &cmd)); /* nor do the arrows skip tracks */
    ev = key_of(TUI_KEY_LEFT);
    CHECK(!press(&app, ev, &cmd));
    CHECK(app.modal.kind == TUI_MODAL_ADD);

    /* Ctrl+C still quits. */
    ev = key_of(TUI_KEY_CTRL_C);
    CHECK(!press(&app, ev, &cmd) && app.should_quit);
    tui_app_free(&app);

    /* Esc closes it; and while a sync runs D does nothing. */
    s52_app(&app, &disk, "add_sync", 2U);
    CHECK(s51_y(&app) && tui_library_sync_active(&app));
    CHECK(s52_quiet(&app, key_char('d')) && app.modal.kind == TUI_MODAL_NONE);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(disk.dir);
}

static void test_v52_add_by_url(void)
{
    tui_app_t app;
    s52_disk_t disk;
    tui_web_request_t req;
    char url[256];
    char names[512];
    char id[SPOTIFY_ID_CAP];
    char *saved;
    const tui_nav_t *nav;

    s52_app(&app, &disk, "add_url", 3U);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);

    /* A wrong address stays in the dialog with a message, and asks for nothing. */
    CHECK(s52_quiet(&app, key_char('d')));
    s52_type(&app, "spotify:artist:4tZwfgrHOc3mvqYlEYSvVi");
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && app.modal.kind == TUI_MODAL_ADD);
    CHECK(strstr(app.modal.add.error, "Invalid URL") != NULL && app.views.outbox_count == 0U && !app.modal.add.lookup_inflight);
    s52_url(url, sizeof(url), "playlist", TUI_WEB_PLAYLISTS, 1U);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)) && s52_quiet(&app, key_char('d')));
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && strstr(app.modal.add.error, "That is a playlist URL. Switch to Playlists") != NULL);
    CHECK(app.views.outbox_count == 0U && app.library.artist_count == 3U);

    /* Esc while the lookup is in flight: the late answer finds nobody and changes nothing. */
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)) && s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "artist", TUI_WEB_ARTISTS, 7U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && app.modal.add.lookup_inflight);
    CHECK(app.views.outbox_count == 1U && s52_take(&app, TUI_WEB_GET_ARTIST, &req));
    v43_id(TUI_WEB_ARTISTS, 7U, id, sizeof(id));
    CHECK_STR(req.id, id);
    {
        tui_web_request_t other = req; /* an answer to some other request while this one is awaited */

        other.request_id = req.request_id + 100U;
        CHECK(!s52_answer52(&app, &other, 7U, SPOTIFY_OK, 0L) && app.modal.add.lookup_inflight && app.library.artist_count == 3U);
    }
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)) && app.modal.kind == TUI_MODAL_NONE);
    CHECK(!s52_answer52(&app, &req, 7U, SPOTIFY_OK, 0L));
    CHECK(app.library.artist_count == 3U && !platform_file_exists(disk.file));

    /* The answer saves the artist: library, list, cursor, toast and file. */
    CHECK(s52_quiet(&app, key_char('d')));
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && s52_take(&app, TUI_WEB_GET_ARTIST, &req));
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER))); /* a second Enter while waiting asks for nothing more */
    CHECK(app.views.outbox_count == 0U);
    CHECK(s52_answer52(&app, &req, 7U, SPOTIFY_OK, 0L));
    CHECK(app.modal.kind == TUI_MODAL_NONE && app.library.artist_count == 4U);
    CHECK(tui_app_toast_active(&app, app.now_ms) && strcmp(app.toast, "Added \"Artist 7\" to Artists") == 0);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 4U && strcmp(names, "Artist 0,Artist 1,Artist 2,Artist 7") == 0);
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 3U && nav->cur[0][TUI_FOCUS_RIGHT].selected == 3U); /* on the new one */
    saved = s51_read(disk.file, NULL);
    CHECK(saved != NULL && strstr(saved, id) != NULL && strstr(saved, "Artist 7") != NULL);
    free(saved);
    CHECK(!platform_file_exists(disk.bak)); /* there was no file to back up the first time */

    /* A second save keeps the first one as the backup. */
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "artist", TUI_WEB_ARTISTS, 8U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && s52_take(&app, TUI_WEB_GET_ARTIST, &req));
    CHECK(s52_answer52(&app, &req, 8U, SPOTIFY_OK, 0L) && app.library.artist_count == 5U);
    saved = s51_read(disk.bak, NULL);
    CHECK(saved != NULL && strstr(saved, "Artist 7") != NULL && strstr(saved, "Artist 8") == NULL);
    free(saved);

    /* A typed name saves at once: no request at all, and the address is not asked of Spotify. */
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "artist", TUI_WEB_ARTISTS, 9U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_TAB)));
    s52_type(&app, "My Own Name");
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)));
    CHECK(app.views.outbox_count == 0U && app.modal.kind == TUI_MODAL_NONE && app.library.artist_count == 6U);
    CHECK_STR(app.library.artists[5].name, "My Own Name");
    CHECK(strcmp(app.toast, "Added \"My Own Name\" to Artists") == 0);
    v43_id(TUI_WEB_ARTISTS, 9U, id, sizeof(id));
    CHECK_STR(app.library.artists[5].id, id);
    (void)snprintf(url, sizeof(url), "spotify:artist:%s", id);
    CHECK_STR(app.library.artists[5].uri, url);

    /* An id that is already listed changes nothing, says so, and puts the cursor on it. */
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "artist", TUI_WEB_ARTISTS, 1U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_TAB)));
    s52_type(&app, "Another Name");
    saved = s51_read(disk.file, NULL);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)));
    CHECK(app.modal.kind == TUI_MODAL_NONE && app.library.artist_count == 6U);
    CHECK(strcmp(app.toast, "\"Another Name\" is already in Artists.") == 0);
    CHECK_STR(app.library.artists[1].name, "Artist 1");
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 1U);
    {
        char *again = s51_read(disk.file, NULL);

        CHECK(saved != NULL && again != NULL && strcmp(saved, again) == 0); /* not even rewritten */
        free(again);
    }
    free(saved);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(disk.dir);
}

static void test_v52_add_hidden_and_failures(void)
{
    tui_app_t app;
    s52_disk_t disk;
    tui_web_request_t req;
    char url[256];
    char id[SPOTIFY_ID_CAP];
    char *saved;
    unsigned n;

    s52_app(&app, &disk, "add_hidden", 3U);

    /* A hidden playlist (404): the dialog asks for a name, then saves it as play-only. */
    v43_ch(&app, 'p');
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "playlist", TUI_WEB_PLAYLISTS, 50U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && s52_take(&app, TUI_WEB_GET_PLAYLIST, &req));
    CHECK(s52_answer52(&app, &req, 0U, SPOTIFY_ERR_PROTOCOL, 404L));
    CHECK(app.modal.kind == TUI_MODAL_ADD && app.modal.add.name_required && app.modal.add.force_play_only);
    CHECK(app.modal.add.field == TUI_ADD_FIELD_NAME && strstr(app.modal.add.error, "HTTP 404") != NULL && !app.modal.add.lookup_inflight);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER))); /* still without a name: refused, nothing is asked again */
    CHECK(strstr(app.modal.add.error, "Spotify hides this item. Enter a name to save it.") != NULL && app.views.outbox_count == 0U);
    s52_type(&app, "Today's Top Hits");
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && app.modal.kind == TUI_MODAL_NONE);
    CHECK(app.library.playlist_count == 4U && app.views.outbox_count == 0U);
    v43_id(TUI_WEB_PLAYLISTS, 50U, id, sizeof(id));
    CHECK_STR(app.library.playlists[3].id, id);
    CHECK_STR(app.library.playlists[3].name, "Today's Top Hits");
    CHECK(app.library.playlists[3].items_restricted);
    saved = s51_read(disk.file, NULL);
    CHECK(saved != NULL && strstr(saved, "\"play_only\":\ttrue") != NULL);
    free(saved);

    /* The new playlist opens as a play-only one: its items are never asked. */
    CHECK(tui_views_find_root(&app.views, TUI_SECTION_PLAYLISTS, id, &(size_t){0U}));

    /* 403 does the same; an artist whose lookup is refused is saved without the flag. */
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "playlist", TUI_WEB_PLAYLISTS, 51U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && s52_take(&app, TUI_WEB_GET_PLAYLIST, &req));
    CHECK(s52_answer52(&app, &req, 0U, SPOTIFY_ERR_PROTOCOL, 403L) && strstr(app.modal.add.error, "HTTP 403") != NULL);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)));
    v43_ch(&app, 'a');
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "artist", TUI_WEB_ARTISTS, 60U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && s52_take(&app, TUI_WEB_GET_ARTIST, &req));
    CHECK(s52_answer52(&app, &req, 0U, SPOTIFY_ERR_PROTOCOL, 404L) && !app.modal.add.force_play_only);
    s52_type(&app, "Hidden Artist");
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && app.library.artist_count == 4U);

    /* Editing the address forgets what was learned: the next Enter asks Spotify again. */
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "artist", TUI_WEB_ARTISTS, 61U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && s52_take(&app, TUI_WEB_GET_ARTIST, &req));
    CHECK(s52_answer52(&app, &req, 0U, SPOTIFY_ERR_PROTOCOL, 404L) && app.modal.add.name_required);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_TAB)) && s52_quiet(&app, key_of(TUI_KEY_BACKSPACE)) && !app.modal.add.name_required);
    s52_type(&app, "1"); /* back to a valid id, after the edit */
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && app.modal.add.lookup_inflight && s52_take(&app, TUI_WEB_GET_ARTIST, &req));

    /* Any other failure shows its text and lets the user try again. */
    CHECK(s52_answer52(&app, &req, 0U, SPOTIFY_ERR_NETWORK, 0L));
    CHECK(app.modal.kind == TUI_MODAL_ADD && !app.modal.add.lookup_inflight && !app.modal.add.name_required);
    CHECK_STR(app.modal.add.error, "Spotify said no");
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && app.modal.add.lookup_inflight && s52_take(&app, TUI_WEB_GET_ARTIST, &req));
    CHECK(s52_answer52(&app, &req, 0U, SPOTIFY_ERR_PROTOCOL, 429L) && strstr(app.modal.add.error, "Spotify said no") != NULL);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)));

    /* The worker could not take the request: the dialog says so and stays. */
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "artist", TUI_WEB_ARTISTS, 62U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && s52_take(&app, TUI_WEB_GET_ARTIST, &req));
    tui_app_request_not_sent(&app, &req);
    CHECK(app.modal.kind == TUI_MODAL_ADD && !app.modal.add.lookup_inflight && strstr(app.modal.add.error, "busy") != NULL);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)));

    /* The outbox is full: refused with a message, no lookup in flight. */
    CHECK(s52_quiet(&app, key_char('d')));
    s52_type(&app, url);
    for (n = 0U; n < TUI_VIEWS_OUTBOX_CAP; ++n) {
        memset(&req, 0, sizeof(req));
        req.kind = TUI_WEB_SEARCH;
        CHECK(tui_views_push_request(&app.views, &req));
    }
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && !app.modal.add.lookup_inflight && strstr(app.modal.add.error, "Too many") != NULL);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)));
    tui_app_free(&app);

    /* An add at level 2 (the albums of an artist on screen) does not move the level-1 cursor of the list. */
    s52_app(&app, &disk, "add_level2", 4U);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app) && s52_nav(&app, TUI_SECTION_ARTISTS)->level == 2U);
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "artist", TUI_WEB_ARTISTS, 80U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_TAB)));
    s52_type(&app, "Late Comer");
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && app.library.artist_count == 5U);
    CHECK(s52_nav(&app, TUI_SECTION_ARTISTS)->level == 2U && s52_nav(&app, TUI_SECTION_ARTISTS)->cur[0][TUI_FOCUS_LEFT].selected == 1U);
    tui_app_free(&app);

    /* A podcast, 200: saved with what Spotify said. */
    s52_app(&app, &disk, "add_show", 2U);
    v43_ch(&app, 'c');
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "show", TUI_WEB_SHOWS, 5U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && s52_take(&app, TUI_WEB_GET_SHOW, &req));
    CHECK(s52_answer52(&app, &req, 5U, SPOTIFY_OK, 0L));
    CHECK(app.library.podcast_count == 3U && strcmp(app.toast, "Added \"Show 5\" to Podcasts") == 0);
    CHECK(tui_views_nav(&app.views, TUI_SECTION_PODCASTS)->cur[0][TUI_FOCUS_LEFT].selected == 2U);
    tui_app_free(&app);

    /* A save that fails keeps the dialog open and the library as it was. */
    s52_app(&app, &disk, "add_save_fails", 2U);
    (void)platform_remove_dir_recursive(disk.dir);
    CHECK(platform_write_file_atomic(disk.dir, "not a directory", 15U, false) == 0); /* a file where the directory should be */
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "artist", TUI_WEB_ARTISTS, 70U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_TAB)));
    s52_type(&app, "Nope");
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)));
    CHECK(app.modal.kind == TUI_MODAL_ADD && strstr(app.modal.add.error, "Library not saved") != NULL);
    CHECK(app.library.artist_count == 2U && tui_cache_peek(&app.views.cache, TUI_WEB_ARTISTS, "")->count == 2U);
    tui_app_free(&app);
    (void)platform_remove_file(disk.dir);

    /* The limit: a full list refuses a new entry, in the dialog. */
    s52_app(&app, &disk, "add_limit", 1U);
    CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 1U, LIBRARY_MAX_ITEMS - 1U, false));
    CHECK(app.library.artist_count == LIBRARY_MAX_ITEMS);
    CHECK(s52_quiet(&app, key_char('d')));
    s52_url(url, sizeof(url), "artist", TUI_WEB_ARTISTS, 5000U);
    s52_type(&app, url);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_TAB)));
    s52_type(&app, "One too many");
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)));
    CHECK(app.modal.kind == TUI_MODAL_ADD && strcmp(app.modal.add.error, "Local library limit (2000) reached.") == 0);
    CHECK(app.library.artist_count == LIBRARY_MAX_ITEMS && !platform_file_exists(disk.file));
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(disk.dir);
}

static void test_v52_quick_add_from_search(void)
{
    tui_app_t app;
    s52_disk_t disk;
    char names[512];
    char *saved;
    unsigned step;

    s52_app(&app, &disk, "quick_add", 2U);
    CHECK(s52_quiet(&app, key_char('f')));
    s52_type(&app, "dd"); /* D in the box is text */
    CHECK_STR(app.search.text, "dd");
    CHECK(app.modal.kind == TUI_MODAL_NONE);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && app.search.state == TUI_SEARCH_LOADING);
    CHECK(s52_quiet(&app, key_char('d'))); /* nothing to save yet: ignored, silently */
    CHECK(!tui_app_toast_active(&app, app.now_ms) && app.library.artist_count == 2U);
    CHECK(v44_feed_search(&app, k_v44_two, 40U, true));
    CHECK(app.search.mode == TUI_SEARCH_RESULTS);

    /* A track is not for the library. */
    CHECK(s52_quiet(&app, key_char('d')) && strcmp(app.toast, "Only artists, playlists and podcasts can be added to the library.") == 0);
    CHECK(app.library.artist_count == 2U && !platform_file_exists(disk.file) && app.modal.kind == TUI_MODAL_NONE);

    /* Rows: tracks 0-1, artists 2-3, albums 4-5, playlists 6-7, shows 8-9, episodes 10-11, "Load more" 12. */
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(s52_quiet(&app, key_char('d')) && strcmp(app.toast, "Added \"Artist 40\" to Artists") == 0);
    CHECK(app.library.artist_count == 3U && app.search.mode == TUI_SEARCH_RESULTS); /* the results stay open */
    saved = s51_read(disk.file, NULL);
    CHECK(saved != NULL && strstr(saved, "Artist 40") != NULL);
    free(saved);
    CHECK(s52_quiet(&app, key_char('D')) && strcmp(app.toast, "\"Artist 40\" is already in Artists.") == 0 && app.library.artist_count == 3U);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(s52_quiet(&app, key_char('d')) && app.library.artist_count == 4U);
    for (step = 0U; step < 2U; ++step) { /* the two albums */
        v43_tap(&app, TUI_KEY_DOWN);
        CHECK(s52_quiet(&app, key_char('d')) && strncmp(app.toast, "Only artists", 12U) == 0);
    }
    v43_tap(&app, TUI_KEY_DOWN); /* Playlist 40 */
    CHECK(s52_quiet(&app, key_char('d')) && app.library.playlist_count == 3U && strcmp(app.toast, "Added \"Playlist 40\" to Playlists") == 0);
    v43_tap(&app, TUI_KEY_DOWN); /* Playlist 41: the search says its items are hidden, but a search always does */
    CHECK(s52_quiet(&app, key_char('d')) && app.library.playlist_count == 4U);
    CHECK(!app.library.playlists[2].items_restricted && !app.library.playlists[3].items_restricted);
    v43_tap(&app, TUI_KEY_DOWN); /* Show 40 */
    CHECK(s52_quiet(&app, key_char('d')) && app.library.podcast_count == 3U && strcmp(app.toast, "Added \"Show 40\" to Podcasts") == 0);
    for (step = 0U; step < 3U; ++step) { /* Show 41 (not saved), the episodes */
        v43_tap(&app, TUI_KEY_DOWN);
    }
    CHECK(s52_quiet(&app, key_char('d')) && strncmp(app.toast, "Only artists", 12U) == 0 && app.library.podcast_count == 3U);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN); /* "Load more" */
    CHECK(s52_quiet(&app, key_char('d')) && strncmp(app.toast, "Only artists", 12U) == 0);
    CHECK(app.search.mode == TUI_SEARCH_RESULTS);

    /* Closing the search shows the new entries in their lists (the file holds them all). */
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)) && app.search.mode == TUI_SEARCH_OFF);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 4U && strcmp(names, "Artist 0,Artist 1,Artist 40,Artist 41") == 0);
    saved = s51_read(disk.file, NULL);
    CHECK(saved != NULL && strstr(saved, "Playlist 41") != NULL && strstr(saved, "Show 40") != NULL);
    CHECK(saved != NULL && strstr(saved, "\"play_only\":\ttrue") == NULL); /* none of the saved playlists is play-only */
    free(saved);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(disk.dir);
}

static void test_v52_delete_flow(void)
{
    tui_app_t app;
    s52_disk_t disk;
    char names[512];
    char *saved;
    char *later;
    tui_scmd_t cmd;
    tui_input_event_t ev;

    s52_app(&app, &disk, "delete", 6U);

    /* X on Artist 2: a confirmation, that nothing but Y, Enter, N and Esc answers. */
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.kind == TUI_MODAL_DELETE);
    CHECK_STR(app.modal.del.name, "Artist 2");
    CHECK(app.modal.del.section == TUI_SECTION_ARTISTS);
    CHECK(s52_quiet(&app, key_char('q')) && s52_quiet(&app, key_char('Q')) && s52_quiet(&app, key_char('s')) &&
          s52_quiet(&app, key_char('d')) && s52_quiet(&app, key_char('x')) && s52_quiet(&app, key_of(TUI_KEY_SPACE)));
    CHECK(s52_quiet(&app, key_of(TUI_KEY_DOWN)) && s52_quiet(&app, key_of(TUI_KEY_RIGHT)) && s52_quiet(&app, key_of(TUI_KEY_F1)));
    CHECK(app.modal.kind == TUI_MODAL_DELETE && !app.help_open && app.library.artist_count == 6U);
    CHECK(s52_quiet(&app, key_char('n')) && app.modal.kind == TUI_MODAL_NONE && app.library.artist_count == 6U);
    CHECK(s52_quiet(&app, key_char('x')) && s52_quiet(&app, key_of(TUI_KEY_ESC)) && app.modal.kind == TUI_MODAL_NONE);
    CHECK(!platform_file_exists(disk.file) && app.library.artist_count == 6U);

    /* Y removes it: library, list, file; the cursor stays where it was (on the next one). Y is not the sync. */
    CHECK(s52_quiet(&app, key_char('x')) && s52_quiet(&app, key_char('y')));
    CHECK(app.modal.kind == TUI_MODAL_NONE && !tui_library_sync_active(&app) && app.views.outbox_count == 0U);
    CHECK(app.library.artist_count == 5U && strcmp(app.toast, "Removed \"Artist 2\" from local library.") == 0);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 5U && strcmp(names, "Artist 0,Artist 1,Artist 3,Artist 4,Artist 5") == 0);
    CHECK(s52_nav(&app, TUI_SECTION_ARTISTS)->cur[0][TUI_FOCUS_LEFT].selected == 2U);
    CHECK(s52_nav(&app, TUI_SECTION_ARTISTS)->cur[0][TUI_FOCUS_RIGHT].selected == 2U);
    saved = s51_read(disk.file, NULL);
    CHECK(saved != NULL && strstr(saved, "Artist 2") == NULL && strstr(saved, "Artist 3") != NULL);
    free(saved);
    CHECK(!platform_file_exists(disk.bak)); /* nothing was on disk before this first write */

    /* Enter confirms too, and the second write keeps the first as the backup. */
    CHECK(s52_quiet(&app, key_char('X')) && s52_quiet(&app, key_of(TUI_KEY_ENTER)) && app.library.artist_count == 4U);
    saved = s51_read(disk.bak, NULL);
    CHECK(saved != NULL && strstr(saved, "Artist 3") != NULL && strstr(saved, "Artist 4") != NULL);
    free(saved);
    saved = s51_read(disk.file, NULL);
    CHECK(saved != NULL && strstr(saved, "Artist 3") == NULL);
    free(saved);

    /* The last row: the cursor moves up with the end of the list; the first row, too. */
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(s52_nav(&app, TUI_SECTION_ARTISTS)->cur[0][TUI_FOCUS_LEFT].selected == 3U);
    CHECK(s52_quiet(&app, key_char('x')) && s52_quiet(&app, key_char('y')) && app.library.artist_count == 3U);
    CHECK(s52_nav(&app, TUI_SECTION_ARTISTS)->cur[0][TUI_FOCUS_LEFT].selected == 2U);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 3U && strcmp(names, "Artist 0,Artist 1,Artist 4") == 0);
    later = s51_read(disk.file, NULL);
    CHECK(later != NULL && strstr(later, "Artist 5") == NULL);
    free(later);

    /* Playlists and podcasts the same way. */
    v43_ch(&app, 'p');
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.del.section == TUI_SECTION_PLAYLISTS && s52_quiet(&app, key_char('y')));
    CHECK(app.library.playlist_count == 5U && app.library.playlists[0].id[0] != '\0' && strcmp(app.library.playlists[0].name, "Playlist 1") == 0);
    v43_ch(&app, 'c');
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.del.section == TUI_SECTION_PODCASTS && s52_quiet(&app, key_of(TUI_KEY_ENTER)));
    CHECK(app.library.podcast_count == 5U && strcmp(app.library.podcasts[0].name, "Show 1") == 0);

    /* Not in Radio (a hint), not while Help or the search is up, not on an empty list. */
    v43_ch(&app, 'r');
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.kind == TUI_MODAL_NONE && strcmp(app.toast, "Switch to Artists (A) to remove artists.") == 0);
    v43_ch(&app, 'a');
    v43_ch(&app, 'h');
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.kind == TUI_MODAL_NONE);
    v43_ch(&app, 'h');
    CHECK(s52_quiet(&app, key_char('f')) && s52_quiet(&app, key_char('x')) && strcmp(app.search.text, "x") == 0 && app.modal.kind == TUI_MODAL_NONE);
    v44_search(&app, "q");
    CHECK(v44_feed_search(&app, k_v44_two, 40U, false));
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.kind == TUI_MODAL_NONE && app.library.artist_count == 3U);
    CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)));
    tui_app_free(&app);

    s52_app(&app, &disk, "delete_empty", 0U);
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.kind == TUI_MODAL_NONE);
    tui_app_free(&app);

    /* A save that fails removes nothing and says why. */
    s52_app(&app, &disk, "delete_save_fails", 3U);
    (void)platform_remove_dir_recursive(disk.dir);
    CHECK(platform_write_file_atomic(disk.dir, "not a directory", 15U, false) == 0);
    CHECK(s52_quiet(&app, key_char('x')) && s52_quiet(&app, key_char('y')));
    CHECK(app.modal.kind == TUI_MODAL_NONE && app.library.artist_count == 3U && strstr(app.toast, "Library not saved") != NULL);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 3U && strcmp(names, "Artist 0,Artist 1,Artist 2") == 0);
    ev = key_of(TUI_KEY_CTRL_C);
    CHECK(s52_quiet(&app, key_char('x')) && !press(&app, ev, &cmd) && app.should_quit); /* Ctrl+C quits from the dialog */
    tui_app_free(&app);
    (void)platform_remove_file(disk.dir);

    /* The last entry of a list: an empty list, a cursor at 0. */
    s52_app(&app, &disk, "delete_last", 1U);
    CHECK(s52_quiet(&app, key_char('x')) && s52_quiet(&app, key_char('y')) && app.library.artist_count == 0U);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 0U);
    CHECK(s52_nav(&app, TUI_SECTION_ARTISTS)->cur[0][TUI_FOCUS_LEFT].selected == 0U);
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.kind == TUI_MODAL_NONE);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(disk.dir);
}

static void test_v52_delete_levels_and_indices(void)
{
    tui_app_t app;
    s52_disk_t disk;
    char names[512];
    char id[SPOTIFY_ID_CAP];
    const tui_nav_t *nav;
    unsigned i;

    s52_app(&app, &disk, "delete_levels", 6U);
    nav = s52_nav(&app, TUI_SECTION_ARTISTS);

    /* Open Artist 3 (level 2, focus on the right), then take the focus back to the list on the left. */
    for (i = 0U; i < 3U; ++i) {
        v43_tap(&app, TUI_KEY_DOWN);
    }
    v43_id(TUI_WEB_ARTISTS, 3U, id, sizeof(id));
    CHECK(v43_enter_none(&app) && nav->level == 2U && app.focus == TUI_FOCUS_RIGHT && nav->open_idx[0] == 3U);
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, id, 0U, 3U, false));

    /* The right panel shows albums: X there is ignored. */
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.kind == TUI_MODAL_NONE);
    v43_tap(&app, TUI_KEY_TAB);
    CHECK(app.focus == TUI_FOCUS_LEFT);

    /* X on the left removes the row under the left cursor (here the one after the opened artist). */
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(nav->cur[1][TUI_FOCUS_LEFT].selected == 4U);
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.kind == TUI_MODAL_DELETE && strcmp(app.modal.del.name, "Artist 4") == 0);
    CHECK(s52_quiet(&app, key_char('y')));
    CHECK(nav->level == 2U && nav->open_idx[0] == 3U && strcmp(nav->open_id[0], id) == 0 && app.focus == TUI_FOCUS_LEFT);
    CHECK(nav->cur[1][TUI_FOCUS_LEFT].selected == 4U); /* the row now holds Artist 5 */
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 5U && strcmp(names, "Artist 0,Artist 1,Artist 2,Artist 3,Artist 5") == 0);

    /* An artist before the opened one: the opened one keeps its identity and moves up a row. */
    v43_tap(&app, TUI_KEY_PGUP);
    CHECK(nav->cur[1][TUI_FOCUS_LEFT].selected == 0U);
    CHECK(s52_quiet(&app, key_char('x')) && s52_quiet(&app, key_char('y')));
    CHECK(nav->level == 2U && nav->open_idx[0] == 2U && strcmp(nav->open_id[0], id) == 0);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 4U && strcmp(names, "Artist 1,Artist 2,Artist 3,Artist 5") == 0);

    /* Level 3 (an album opened): X is ignored. */
    v43_tap(&app, TUI_KEY_TAB);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app) && nav->level == 3U);
    CHECK(s52_quiet(&app, key_char('x')) && app.modal.kind == TUI_MODAL_NONE);
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 2U);

    /* The opened artist itself: back to the list, focus on the left, the row holds the next artist. */
    v43_tap(&app, TUI_KEY_TAB);
    CHECK(app.focus == TUI_FOCUS_LEFT);
    for (i = 0U; i < 10U && nav->cur[1][TUI_FOCUS_LEFT].selected > 2U; ++i) {
        v43_tap(&app, TUI_KEY_UP);
    }
    for (i = 0U; i < 10U && nav->cur[1][TUI_FOCUS_LEFT].selected < 2U; ++i) {
        v43_tap(&app, TUI_KEY_DOWN);
    }
    CHECK(s52_quiet(&app, key_char('x')) && strcmp(app.modal.del.id, id) == 0);
    CHECK(s52_quiet(&app, key_char('y')));
    CHECK(nav->level == 1U && app.focus == TUI_FOCUS_LEFT && nav->open_id[0][0] == '\0' && nav->open_idx[0] == TUI_IDX_NONE);
    CHECK(nav->cur[0][TUI_FOCUS_LEFT].selected == 2U && nav->cur[0][TUI_FOCUS_RIGHT].selected == 2U);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 3U && strcmp(names, "Artist 1,Artist 2,Artist 5") == 0);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(disk.dir);
}

static void test_v52_delete_keeps_order_and_radio(void)
{
    tui_app_t app;
    s52_disk_t disk;
    char names[512];
    char id[SPOTIFY_ID_CAP];
    char *saved;
    const tui_nav_t *radio;
    const tui_nav_t *artists;
    spotify_artist_t extra;
    unsigned i;

    s52_app(&app, &disk, "delete_radio", 5U);
    /* The library order differs from the A-Z order: Zed first, then Artist 0..4. */
    memset(&extra, 0, sizeof(extra));
    (void)snprintf(extra.id, sizeof(extra.id), "%s", "Zed0000000000000000001");
    (void)snprintf(extra.uri, sizeof(extra.uri), "%s", "spotify:artist:Zed0000000000000000001");
    (void)snprintf(extra.name, sizeof(extra.name), "%s", "Aardvark");
    CHECK(library_store_add_artist(&app.library, &extra) == LIBRARY_ADD_NEW);
    (void)snprintf(extra.id, sizeof(extra.id), "%s", "Zeb0000000000000000001");
    (void)snprintf(extra.uri, sizeof(extra.uri), "%s", "spotify:artist:Zeb0000000000000000001");
    (void)snprintf(extra.name, sizeof(extra.name), "%s", "Zebra");
    CHECK(library_store_add_artist(&app.library, &extra) == LIBRARY_ADD_NEW);
    tui_views_load_library(&app.views, &app.library, 0U);
    radio = s52_nav(&app, TUI_SECTION_RADIO);
    artists = s52_nav(&app, TUI_SECTION_ARTISTS);

    /* A-Z on: Aardvark first; the cursor stays on Artist 0 and the next Down is Artist 1. */
    v43_ch(&app, 'a');
    CHECK(app.views.artists_sorted);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 7U && strcmp(names, "Aardvark,Artist 0,Artist 1,Artist 2,Artist 3,Artist 4,Zebra") == 0);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(artists->cur[0][TUI_FOCUS_LEFT].selected == 2U);

    /* Radio, started from Artist 3, with its own cursor on Artist 4. */
    v43_ch(&app, 'r');
    CHECK(radio->cur[0][TUI_FOCUS_LEFT].selected == 1U);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_id(TUI_WEB_ARTISTS, 3U, id, sizeof(id));
    CHECK(!v43_enter_none(&app) && strcmp(app.views.radio_id, id) == 0);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(radio->cur[0][TUI_FOCUS_LEFT].selected == 5U);

    /* Remove Artist 1 from the sorted Artists list: the order stays A-Z and Radio keeps its artist. */
    v43_ch(&app, 'a');
    CHECK(s52_quiet(&app, key_char('x')) && strcmp(app.modal.del.name, "Artist 1") == 0 && s52_quiet(&app, key_char('y')));
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 6U && strcmp(names, "Aardvark,Artist 0,Artist 2,Artist 3,Artist 4,Zebra") == 0);
    CHECK(radio->cur[0][TUI_FOCUS_LEFT].selected == 4U); /* still Artist 4 (the number alone, unshifted, would be Zebra) */
    CHECK(strcmp(app.views.radio_id, id) == 0);
    saved = s51_read(disk.file, NULL);
    CHECK(saved != NULL && strstr(saved, "Artist 1\"") == NULL);
    free(saved);

    /* Back to Spotify's order: the library order minus the removed one (the positions followed the removal). */
    v43_ch(&app, 'a');
    CHECK(!app.views.artists_sorted);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 6U && strcmp(names, "Artist 0,Artist 2,Artist 3,Artist 4,Aardvark,Zebra") == 0);

    /* A refresh from the library (what a sync does) leaves everything where it is. */
    tui_views_load_library(&app.views, &app.library, 0U);
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 6U && strcmp(names, "Artist 0,Artist 2,Artist 3,Artist 4,Aardvark,Zebra") == 0);

    /* Removing the artist whose radio plays forgets the mark (Soloist is not touched). */
    v43_ch(&app, 'a');
    CHECK(app.views.artists_sorted);
    for (i = 0U; i < 10U && artists->cur[0][TUI_FOCUS_LEFT].selected != 3U; ++i) {
        v43_tap(&app, (artists->cur[0][TUI_FOCUS_LEFT].selected < 3U) ? TUI_KEY_DOWN : TUI_KEY_UP);
    }
    CHECK(s52_quiet(&app, key_char('x')) && strcmp(app.modal.del.id, id) == 0 && s52_quiet(&app, key_char('y')));
    CHECK(app.views.radio_id[0] == '\0' && app.views.radio_name[0] == '\0');
    CHECK(s52_names(&app, TUI_WEB_ARTISTS, names, sizeof(names)) == 5U && strcmp(names, "Aardvark,Artist 0,Artist 2,Artist 4,Zebra") == 0);
    CHECK(radio->cur[0][TUI_FOCUS_LEFT].selected == 3U); /* Artist 4 followed its row */
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(disk.dir);
}

/* ---- drawing ---- */

static void test_v52_render(void)
{
    static const unsigned sizes[3][2] = {{120U, 30U}, {80U, 24U}, {60U, 16U}};
    static const bool modes[2] = {false, true};
    tui_app_t app;
    tui_screen_t scr;
    unsigned m;
    unsigned s;
    unsigned y;
    char long_url[400];

    for (m = 0U; m < 2U; ++m) {
        for (s = 0U; s < 3U; ++s) {
            const unsigned cols = sizes[s][0];
            const unsigned rows = sizes[s][1];

            app_with_song(&app, cols, rows, modes[m]);
            s51_set_empty_library(&app, NULL);
            CHECK(v43_feed(&app, TUI_WEB_ARTISTS, "", 0U, 3U, false));
            CHECK(tui_screen_init(&scr, cols, rows) == 0);

            /* The empty Add dialog: title, both labels, the placeholder and the hint, the footer of the dialog. */
            CHECK(s52_quiet(&app, key_char('d')));
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "Add Artist") && any_row_has(&scr, "URL:") && any_row_has(&scr, "Name:"));
            CHECK(any_row_has(&scr, "(optional - auto-fetched if empty)"));
            CHECK(any_row_has(&scr, "Enter: Save   Tab: Switch field   Esc: Cancel"));
            CHECK(any_row_has(&scr, "(Enter)Save | (Tab)Field | (Esc)Cancel | Ctrl+C Quit"));
            CHECK(!any_row_has(&scr, "(Space)Play"));

            /* A long address scrolls so that its end and the cursor show. */
            (void)snprintf(long_url, sizeof(long_url), "%s", "https://open.spotify.com/intl-it/artist/4tZwfgrHOc3mvqYlEYSvVi?si=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaZEND");
            s52_type(&app, long_url);
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "ZEND") && !any_row_has(&scr, "https://open"));
            for (y = 0U; y < rows; ++y) {
                CHECK(!row_has(&scr, y, "ZENDZ"));
            }

            /* An error wraps into the dialog. */
            CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)) && s52_quiet(&app, key_char('d')));
            s52_type(&app, "spotify:artist:x");
            CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && !app.modal.add.lookup_inflight);
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "Invalid URL. Expected"));

            /* A wide character at the right edge keeps its cursor cell. */
            CHECK(s52_quiet(&app, key_of(TUI_KEY_TAB)));
            s52_type(&app, "x");
            {
                tui_input_event_t ev = v44_utf8("\xE6\xBC\xA2");
                size_t i;

                for (i = 0U; i < 60U; ++i) {
                    CHECK(s52_quiet(&app, ev));
                }
                ev = key_of(TUI_KEY_LEFT);
                CHECK(s52_quiet(&app, ev));
            }
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "\xE6\xBC\xA2"));

            /* Waiting for Spotify. */
            CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)) && s52_quiet(&app, key_char('d')));
            s52_type(&app, "https://open.spotify.com/artist/4tZwfgrHOc3mvqYlEYSvVi");
            CHECK(s52_quiet(&app, key_of(TUI_KEY_ENTER)) && app.modal.add.lookup_inflight);
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "Fetching details from Spotify..."));
            CHECK(s52_quiet(&app, key_of(TUI_KEY_ESC)));

            /* The Delete dialog, with a name that is far too long for it. */
            tui_render(&app, &scr, 1000U);
            CHECK(!any_row_has(&scr, "Add Artist"));
            CHECK(s52_quiet(&app, key_char('x')));
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "Remove from Local Library") && any_row_has(&scr, "Remove \"Artist 0\" from local library?"));
            CHECK(any_row_has(&scr, "(If still on Spotify, Y sync re-adds it)") && any_row_has(&scr, "[Y] Yes, remove    [N] Cancel"));
            CHECK(any_row_has(&scr, "(Y/Enter)Confirm remove | (N/Esc)Cancel"));
            (void)snprintf(app.modal.del.name, sizeof(app.modal.del.name), "%s",
                           "A name that goes on and on and on and on and on and on and on and on and on");
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "\" from local library?") && any_row_has(&scr, "\xE2\x80\xA6"));
            tui_screen_free(&scr);
            tui_app_free(&app);
        }
    }
}

static void test_v52_help_and_footer(void)
{
    unsigned i;
    bool d = false;
    bool x = false;

    for (i = 0U; i < tui_help_line_count(); ++i) {
        const char *line = tui_help_line(i);

        d = d || strstr(line, "  D         Add by web URL") != NULL;
        x = x || strstr(line, "  X         Remove item from local library") != NULL;
        CHECK(strlen(line) <= 50U);
    }
    CHECK(d && x);
    CHECK(tui_display_width(tui_modal_footer_text(TUI_MODAL_ADD)) <= 56U && tui_display_width(tui_modal_footer_text(TUI_MODAL_DELETE)) <= 56U);
}

static void run_iteration_5_2_tests(void)
{
    test_web_url_parser();
    test_entity_parsers();
    test_v52_web_worker();
    test_text_edit();
    test_text_field_draw();
    test_modal_add_state();
    test_modal_delete_state();
    test_v52_add_opens_and_isolates_keys();
    test_v52_add_by_url();
    test_v52_add_hidden_and_failures();
    test_v52_quick_add_from_search();
    test_v52_delete_flow();
    test_v52_delete_levels_and_indices();
    test_v52_delete_keeps_order_and_radio();
    test_v52_render();
    test_v52_help_and_footer();
}

/* -------------------------------------------------------------------- Iteration 5.3: albums grouped by type, newest first */

static void s53_album(spotify_album_t *a, unsigned n, const char *name, const char *type, const char *date)
{
    memset(a, 0, sizeof(*a));
    v43_id(TUI_WEB_ARTIST_ALBUMS, n, a->id, sizeof(a->id));
    (void)snprintf(a->uri, sizeof(a->uri), "spotify:album:%s", a->id);
    (void)snprintf(a->name, sizeof(a->name), "%s", name);
    (void)snprintf(a->album_type, sizeof(a->album_type), "%s", type);
    (void)snprintf(a->release_date, sizeof(a->release_date), "%s", date);
    a->total_tracks = 10U;
}

/** Answers the pending albums request of `artist` with `n` of `items`; `*req_out` (optional) is the request answered. */
static bool s53_answer(tui_app_t *app, const char *artist, const spotify_album_t *items, unsigned n, bool has_next,
                       tui_web_request_t *req_out)
{
    tui_web_request_t req;
    tui_web_result_t res;
    spotify_page_info_t info;
    spotify_album_t *copy;
    bool applied;

    if (!v43_take(&app->views, TUI_WEB_ARTIST_ALBUMS, artist, &req)) {
        return false;
    }
    if (req_out != NULL) {
        *req_out = req;
    }
    copy = (spotify_album_t *)calloc((n > 0U) ? n : 1U, sizeof(*copy));
    if (copy == NULL) {
        return false;
    }
    if (n > 0U) {
        memcpy(copy, items, (size_t)n * sizeof(*copy));
    }
    memset(&info, 0, sizeof(info));
    info.count = n;
    info.fetched = n;
    info.has_next = has_next;
    info.next_offset = req.offset + n;
    memset(&res, 0, sizeof(res));
    res.request_id = req.request_id;
    res.kind = TUI_WEB_ARTIST_ALBUMS;
    (void)snprintf(res.id, sizeof(res.id), "%s", artist);
    res.offset = req.offset;
    res.status = SPOTIFY_OK;
    v43_set_page(&res, &info, copy);
    applied = tui_views_apply_result(&app->views, app->section, &res, app->now_ms);
    free(copy);
    return applied;
}

/** Opens artist 0 of Artists (three followed artists): its first albums request is queued. */
static void s53_open_artist(tui_app_t *app, unsigned cols, unsigned rows, char *artist, size_t cap)
{
    app_with_song(app, cols, rows, false);
    CHECK(v43_feed(app, TUI_WEB_ARTISTS, "", 0U, 3U, false));
    CHECK(v43_enter_none(app));
    v43_id(TUI_WEB_ARTISTS, 0U, artist, cap);
}

static const tui_dataset_t *s53_ds(const tui_app_t *app, const char *artist)
{
    return tui_cache_peek(&app->views.cache, TUI_WEB_ARTIST_ALBUMS, artist);
}

static const spotify_album_t *s53_list(const tui_dataset_t *ds)
{
    return (const spotify_album_t *)(const void *)ds->items;
}

/** The order of the table: Albums, Singles, Compilations, the ones the artist appears on; newest first inside each. */
static void test_v53_group_order(void)
{
    static const char *const k_expected[] = {"A-new", "A-new2", "A-year", "A-old", "A-nodate",
                                             "S-new", "S-old",  "C",      "X2",    "X1"};
    tui_app_t app;
    tui_screen_t scr;
    tui_layout_t lay;
    char artist[SPOTIFY_ID_CAP];
    spotify_album_t own[8];
    spotify_album_t on[2];
    const tui_dataset_t *ds;
    tui_web_request_t req;
    unsigned r0;
    unsigned i;

    s53_open_artist(&app, 100U, 30U, artist, sizeof(artist));
    CHECK(tui_layout_compute(100U, 30U, &lay) && tui_screen_init(&scr, 100U, 30U) == 0);
    s53_album(&own[0], 0U, "A-old", "album", "2001-03-04");
    s53_album(&own[1], 1U, "S-new", "single", "2020-01-01");
    s53_album(&own[2], 2U, "A-new", "album", "2019-05-01");
    s53_album(&own[3], 3U, "C", "compilation", "2015-06-06");
    s53_album(&own[4], 4U, "A-new2", "album", "2019-05-01"); /* the same day as A-new: Spotify's order stays */
    s53_album(&own[5], 5U, "A-year", "album", "2019");       /* the year alone comes after a full date of that year */
    s53_album(&own[6], 6U, "S-old", "single", "2005-02-02");
    s53_album(&own[7], 7U, "A-nodate", "album", "");          /* no date: last of its group */
    s53_album(&on[0], 8U, "X1", "album", "2022-01-01");
    s53_album(&on[1], 9U, "X2", "single", "2023-01-01");      /* appears on: one group whatever the type */

    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_OWN && app.views.outbox[0].offset == 0U);
    CHECK(s53_answer(&app, artist, own, 8U, false, &req) && req.groups == SPOTIFY_ALBUM_GROUPS_OWN);
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 8U && ds->state == TUI_DS_READY && ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON &&
          app.views.outbox[0].offset == 0U && strcmp(app.views.outbox[0].id, artist) == 0);
    for (i = 0U; i < 8U; ++i) {
        CHECK_STR(s53_list(ds)[i].name, k_expected[i]);
        CHECK(!s53_list(ds)[i].appears_on);
    }
    CHECK(s53_answer(&app, artist, on, 2U, false, &req) && req.groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 10U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL && app.views.outbox_count == 0U);
    for (i = 0U; i < 10U; ++i) {
        CHECK_STR(s53_list(ds)[i].name, k_expected[i]);
        CHECK(s53_list(ds)[i].appears_on == (i >= 8U));
        /* a separator before the first single, the compilation and the first album of the "appears on" series */
        CHECK(tui_views_starts_group(ds, i) == (i == 5U || i == 7U || i == 8U));
    }
    CHECK(!tui_views_starts_group(ds, 10U) && !tui_views_starts_group(ds, SIZE_MAX)); /* out of range */

    /* The table: a line (not an album) between the groups, none at the top and none inside a group. */
    tui_render(&app, &scr, 1000U);
    r0 = lay.body_y + 4U;
    for (i = 0U; i < 5U; ++i) {
        CHECK(row_has(&scr, r0 + i, k_expected[i]));
    }
    CHECK(row_has(&scr, r0 + 5U, "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80") && !row_has(&scr, r0 + 5U, "S-new"));
    CHECK(row_has(&scr, r0 + 6U, "S-new") && row_has(&scr, r0 + 7U, "S-old"));
    CHECK(row_has(&scr, r0 + 8U, "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80") && row_has(&scr, r0 + 9U, "Compil."));
    CHECK(row_has(&scr, r0 + 10U, "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80") && row_has(&scr, r0 + 11U, "X2") && row_has(&scr, r0 + 12U, "X1"));
    CHECK(!row_has(&scr, r0 + 1U, "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80") && !row_has(&scr, r0, "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80"));

    /* Level 3: the left panel lists the albums in the same order, without separators; Enter opens the first one. */
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    CHECK(app.views.nav[0].level == 3U && app.views.nav[0].open_idx[1] == 0U);
    {
        char first[SPOTIFY_ID_CAP];

        v43_id(TUI_WEB_ARTIST_ALBUMS, 2U, first, sizeof(first)); /* A-new */
        CHECK(strcmp(app.views.nav[0].open_id[1], first) == 0);
    }
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, lay.body_y + 2U, "A-new") && row_has(&scr, lay.body_y + 7U, "S-new") && row_has(&scr, lay.body_y + 9U, "C"));
    CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_LEFT) == 10U);
    tui_screen_free(&scr);
    tui_app_free(&app);
}

/** Pages are staged: nothing shows until the own albums are complete; Esc and Enter go on after a failure. */
static void test_v53_series_flow(void)
{
    tui_app_t app;
    tui_screen_t scr;
    char artist[SPOTIFY_ID_CAP];
    char text[TUI_VIEWS_NOTICE_CAP];
    const tui_dataset_t *ds;
    unsigned p;

    /* Pages of the own series are asked one after the other; the list stays empty (and says how far it got). */
    s53_open_artist(&app, 100U, 30U, artist, sizeof(artist));
    CHECK(tui_screen_init(&scr, 100U, 30U) == 0);
    tui_render(&app, &scr, 1000U);
    CHECK(any_row_has(&scr, "Loading...") && !any_row_has(&scr, "Loading albums")); /* nothing staged yet: no count */
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 0U, 10U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->state == TUI_DS_LOADING && ds->count == 0U && ds->stage_count == 10U);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_OWN && app.views.outbox[0].offset == 10U);
    CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT) == 1U); /* only "Play all" */
    tui_render(&app, &scr, 1000U);
    CHECK(any_row_has(&scr, "Loading albums... 10") && !any_row_has(&scr, "Album 0"));
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 10U, 5U, false));
    ds = s53_ds(&app, artist);
    CHECK(ds->state == TUI_DS_READY && ds->count == 15U && ds->stage_count == 0U && ds->stage == NULL);
    CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT) == 16U);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    tui_render(&app, &scr, 1000U);
    CHECK(any_row_has(&scr, "Album 14") && any_row_has(&scr, "Loading...")); /* the rest is still on its way */

    /* The series that the artist appears on stops at TUI_ALBUMS_APPEARS_MAX albums, whatever Spotify says; while it
     * arrives the panel says what is loading (the artist's own albums are already on screen) and how many came in. */
    for (p = 0U; p < TUI_ALBUMS_APPEARS_MAX / 10U; ++p) {
        CHECK(app.views.outbox_count == 1U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON &&
              app.views.outbox[0].offset == p * 10U);
        {
            char want[40];

            if (p == 0U) {
                (void)snprintf(want, sizeof(want), "%s", "Loading..."); /* nothing of this series yet: no count */
            } else {
                (void)snprintf(want, sizeof(want), "Loading appearances... %u", (unsigned)(p * 10U));
            }
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, want));
        }
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, p * 10U, 10U, true)); /* next_offset = first + 10 */
    }
    ds = s53_ds(&app, artist);
    CHECK(ds->count == 15U + TUI_ALBUMS_APPEARS_MAX && app.views.outbox_count == 0U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL);
    CHECK(!s53_list(ds)[14].appears_on && s53_list(ds)[15].appears_on && s53_list(ds)[ds->count - 1U].appears_on);
    /* Albums of its own and albums it appears on are different groups even when both are "album": a line between them. */
    CHECK(tui_views_starts_group(ds, 15U) && !tui_views_starts_group(ds, 16U));
    tui_screen_free(&scr);
    tui_app_free(&app);

    /* A page that fails keeps the pages before it: Esc and Enter ask for the same page again and go on. */
    s53_open_artist(&app, 100U, 30U, artist, sizeof(artist));
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 0U, 10U, true));
    CHECK(v43_fail(&app, TUI_WEB_ARTIST_ALBUMS, artist, SPOTIFY_ERR_PROTOCOL, 500L, 0U, "Spotify answered HTTP 500."));
    ds = s53_ds(&app, artist);
    CHECK(ds->state == TUI_DS_ERROR && ds->count == 0U && ds->stage_count == 10U && app.views.outbox_count == 0U);
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(v43_enter_none(&app));
    ds = s53_ds(&app, artist);
    CHECK(ds->state == TUI_DS_LOADING && ds->stage_count == 10U);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_OWN && app.views.outbox[0].offset == 10U);
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 10U, 4U, false));
    ds = s53_ds(&app, artist);
    CHECK(ds->state == TUI_DS_READY && ds->count == 14U);
    tui_app_free(&app);

    /* The worker refusing the request (queue full) is a failure of the same kind. */
    s53_open_artist(&app, 100U, 30U, artist, sizeof(artist));
    {
        tui_web_request_t req;

        CHECK(v43_take(&app.views, TUI_WEB_ARTIST_ALBUMS, artist, &req));
        tui_views_request_failed(&app.views, &req);
    }
    ds = s53_ds(&app, artist);
    CHECK(ds->state == TUI_DS_ERROR && strstr(ds->error, "busy") != NULL && ds->inflight_id == 0U);
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(v43_enter_none(&app));
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 0U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_OWN);
    tui_app_free(&app);

    /* The worker refusing the request of the "appears on" series: the list stays, the series ends with a notice. */
    s53_open_artist(&app, 100U, 30U, artist, sizeof(artist));
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 0U, 15U, false));
    {
        tui_web_request_t req;

        CHECK(v43_take(&app.views, TUI_WEB_ARTIST_ALBUMS, artist, &req) && req.groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
        tui_views_request_failed(&app.views, &req);
    }
    ds = s53_ds(&app, artist);
    CHECK(ds->state == TUI_DS_READY && ds->count == 15U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL && ds->inflight_id == 0U);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "busy") != NULL);
    tui_app_free(&app);

    /* A failure of the "appears on" series keeps the list and what that series had already brought. */
    s53_open_artist(&app, 100U, 30U, artist, sizeof(artist));
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 0U, 15U, false));
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 100U, 10U, true));
    CHECK(v43_fail(&app, TUI_WEB_ARTIST_ALBUMS, artist, SPOTIFY_ERR_NETWORK, 0L, 0U, "network is gone"));
    ds = s53_ds(&app, artist);
    CHECK(ds->state == TUI_DS_READY && ds->count == 25U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL && app.views.outbox_count == 0U);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "network is gone") != NULL);
    tui_app_free(&app);

    /* The own series is cut at TUI_LIST_MAX_ITEMS; a page without items ends a series even when it says "more". */
    s53_open_artist(&app, 100U, 30U, artist, sizeof(artist));
    for (p = 0U; p < TUI_LIST_MAX_ITEMS / 10U; ++p) {
        CHECK(app.views.outbox_count == 1U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_OWN);
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, p * 10U, 10U, true));
    }
    ds = s53_ds(&app, artist);
    CHECK(ds->count == TUI_LIST_MAX_ITEMS && app.views.outbox_count == 1U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 100U, 0U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds->count == TUI_LIST_MAX_ITEMS && app.views.outbox_count == 0U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL);
    tui_app_free(&app);

    s53_open_artist(&app, 100U, 30U, artist, sizeof(artist));
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 0U, 0U, true));
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    tui_app_free(&app);
}

/** With groups in the table the cursor stays on screen: every row is reachable, the separators included in the count. */
static void test_v53_cursor_with_separators(void)
{
    static const unsigned sizes[][2] = {{80U, 24U}, {100U, 30U}, {60U, 16U}};
    size_t s;

    for (s = 0U; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
        tui_app_t app;
        tui_screen_t scr;
        tui_layout_t lay;
        char artist[SPOTIFY_ID_CAP];
        unsigned step;
        unsigned y;
        bool seen;

        v43_album_mode = 1U; /* 14 albums, 13 singles and 13 compilations: two separators */
        s53_open_artist(&app, sizes[s][0], sizes[s][1], artist, sizeof(artist));
        CHECK(tui_layout_compute(sizes[s][0], sizes[s][1], &lay) && tui_screen_init(&scr, sizes[s][0], sizes[s][1]) == 0);
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 0U, 40U, false));
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 100U, 0U, false));
        CHECK(tui_views_rows(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT) == 41U);
        for (step = 0U; step < 44U; ++step) {
            const tui_nav_t *nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);

            if (step > 0U) {
                v43_tap(&app, (step < 41U) ? TUI_KEY_DOWN : TUI_KEY_UP);
            }
            tui_render(&app, &scr, 1000U);
            seen = false;
            for (y = lay.body_y; y < lay.body_y + lay.body_h; ++y) { /* the lit row of the right panel (or the "Play all" one) */
                seen = seen || cell_at(&scr, lay.right_x + 1U, y)->style.attr == TUI_ATTR_REVERSE;
            }
            CHECK(seen);
            CHECK(nav->cur[1][TUI_FOCUS_RIGHT].selected <= 40U);
            /* "Play all", a blank line, the header and its rule come first: a group line never opens the table. */
            CHECK(!row_has(&scr, lay.body_y + 4U, "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80"));
        }
        CHECK(tui_views_nav(&app.views, TUI_SECTION_ARTISTS)->cur[1][TUI_FOCUS_RIGHT].selected == 37U);
        /* Page Down and Page Up cross the separators too and land on the first and the last row. */
        for (step = 0U; step < 60U; ++step) {
            v43_tap(&app, TUI_KEY_PGDN);
        }
        CHECK(tui_views_nav(&app.views, TUI_SECTION_ARTISTS)->cur[1][TUI_FOCUS_RIGHT].selected == 40U);
        tui_render(&app, &scr, 1000U);
        seen = false;
        for (y = lay.body_y; y < lay.body_y + lay.body_h; ++y) {
            seen = seen || cell_at(&scr, lay.right_x + 1U, y)->style.attr == TUI_ATTR_REVERSE;
        }
        CHECK(seen);
        for (step = 0U; step < 60U; ++step) {
            v43_tap(&app, TUI_KEY_PGUP);
        }
        CHECK(tui_views_nav(&app.views, TUI_SECTION_ARTISTS)->cur[1][TUI_FOCUS_RIGHT].selected == 0U);
        tui_screen_free(&scr);
        tui_app_free(&app);
        v43_album_mode = 0U;
    }
}

/** Whatever the height of the terminal, the last album row that is drawn is a whole one (the separator included). */
static void test_v53_viewport_edge(void)
{
    unsigned rows;

    for (rows = 16U; rows <= 40U; ++rows) {
        tui_app_t app;
        tui_screen_t scr;
        tui_layout_t lay;
        char artist[SPOTIFY_ID_CAP];
        unsigned step;
        unsigned y;
        unsigned albums_seen;

        v43_album_mode = 1U;
        s53_open_artist(&app, 100U, rows, artist, sizeof(artist));
        CHECK(tui_layout_compute(100U, rows, &lay) && tui_screen_init(&scr, 100U, rows) == 0);
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 0U, 40U, false));
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 100U, 0U, false));
        for (step = 0U; step < 4U; ++step) {
            if (step > 0U) {
                v43_tap(&app, TUI_KEY_PGDN);
            }
            tui_render(&app, &scr, 1000U);
            albums_seen = 0U;
            for (y = lay.body_y; y < lay.body_y + lay.body_h; ++y) {
                albums_seen += row_has(&scr, y, "Album ") ? 1U : 0U;
            }
            CHECK(albums_seen >= 1U);
            CHECK(!row_has(&scr, lay.body_y + lay.body_h, "Album ")); /* nothing on the border under the panels */
        }
        tui_screen_free(&scr);
        tui_app_free(&app);
        v43_album_mode = 0U;
    }
}

static void run_iteration_5_3_tests(void)
{
    test_v53_viewport_edge();
    test_v53_group_order();
    test_v53_series_flow();
    test_v53_cursor_with_separators();
}

/* ===================================================================================================
 * Iteration 5.5: the lists downloaded from Spotify are kept on disk (web_cache.*) and tui_views reads them back.
 * ================================================================================================= */

#define W55_LIST "Al00000000000000000000"
#define W55_HEAD(kind) "{\"version\":1,\"kind\":\"" kind "\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"total\":100,\"complete\":true,"
/** The same for a partial list: not complete, the next page is given by the test. */
#define W55_PART(kind) "{\"version\":1,\"kind\":\"" kind "\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"total\":100,\"complete\":false,"

/** Parses `json` as the cache file of the list (kind, W55_LIST). A refused document must leave `out` empty. */
static bool w55_parse(tui_web_kind_t kind, const char *json)
{
    web_cache_list_t list;
    char err[128];
    const bool ok = web_cache_from_json(json, strlen(json), kind, W55_LIST, &list, err, sizeof(err)) == SPOTIFY_OK;

    if (!ok) {
        CHECK(list.items == NULL && list.count == 0U && err[0] != '\0');
    }
    web_cache_list_free(&list);
    return ok;
}

/** A fresh scratch directory `base` and, below it, the cache directory `dir` (not created: web_cache_save() does). */
static void w55_dirs(const char *name, char *base, size_t base_cap, char *dir, size_t dir_cap)
{
    const char *env_root = getenv("SPOTIC_TEST_TMPDIR");
    const char *root = (env_root != NULL && env_root[0] != '\0') ? env_root : "tmp/unit-fs";

    make_path(base, base_cap, root, name);
    (void)platform_remove_dir_recursive(base);
    CHECK(platform_ensure_dir(base) == 0);
    CHECK(web_cache_dir_path(base, dir, dir_cap));
}

/** Saves `n` generated items of `kind` as the list `id`. */
static void w55_save(const char *dir, tui_web_kind_t kind, const char *id, int64_t fetched, bool has_next, uint32_t next,
                     unsigned n)
{
    const size_t elem = tui_web_item_size(kind);
    unsigned char *items = (unsigned char *)calloc((n > 0U) ? n : 1U, elem);
    web_cache_list_t list;
    unsigned i;

    CHECK(items != NULL);
    if (items == NULL) {
        return;
    }
    for (i = 0U; i < n; ++i) {
        v43_item(kind, items + (size_t)i * elem, i);
    }
    memset(&list, 0, sizeof(list));
    list.fetched_at = fetched;
    list.has_next = has_next;
    list.next_offset = next;
    list.series = (kind == TUI_WEB_ARTIST_ALBUMS && has_next) ? WEB_CACHE_SERIES_OWN : WEB_CACHE_SERIES_NONE;
    list.total = has_next ? V43_DEFAULT_TOTAL : n; /* what v43_feed() reports for the pages that follow */
    list.complete = !has_next;
    list.items = items;
    list.count = n;
    CHECK(web_cache_save(dir, kind, id, &list, NULL, 0U) == SPOTIFY_OK);
    free(items);
}

/** True when the list is on disk and valid; `*out` holds it (free it). */
static bool w55_load(const char *dir, tui_web_kind_t kind, const char *id, web_cache_list_t *out)
{
    bool existed = false;

    return web_cache_load(dir, kind, id, out, &existed, NULL, 0U) == SPOTIFY_OK && existed;
}

static void test_w55_codec(void)
{
    static const tui_web_kind_t kinds[4] = {TUI_WEB_ARTIST_ALBUMS, TUI_WEB_ALBUM_TRACKS, TUI_WEB_PLAYLIST_ITEMS,
                                            TUI_WEB_SHOW_EPISODES};
    unsigned k;

    CHECK(web_cache_ttl_s(TUI_WEB_ARTIST_ALBUMS) == 604800U && web_cache_ttl_s(TUI_WEB_ALBUM_TRACKS) == 604800U &&
          web_cache_ttl_s(TUI_WEB_PLAYLIST_ITEMS) == 604800U && web_cache_ttl_s(TUI_WEB_SHOW_EPISODES) == 604800U);
    CHECK(web_cache_ttl_s(TUI_WEB_ARTISTS) == 0U && web_cache_ttl_s(TUI_WEB_SEARCH) == 0U && web_cache_ttl_s(TUI_WEB_GET_ARTIST) == 0U);
    CHECK(!web_cache_kind_ok(TUI_WEB_PLAYLISTS) && !web_cache_kind_ok(TUI_WEB_SHOWS) && !web_cache_kind_ok(TUI_WEB_KIND_COUNT));
    CHECK(TEST_LIST_TTL_MS == 604800000ULL);

    /* Every field of every kind survives a round trip (the items are compared byte for byte). */
    for (k = 0U; k < 4U; ++k) {
        const tui_web_kind_t kind = kinds[k];
        const size_t elem = tui_web_item_size(kind);
        unsigned char *items = (unsigned char *)calloc(4U, elem);
        web_cache_list_t in;
        web_cache_list_t out;
        char *json;
        size_t len = 0U;
        unsigned i;
        char id[SPOTIFY_ID_CAP];

        CHECK(items != NULL);
        if (items == NULL) {
            continue;
        }
        for (i = 0U; i < 4U; ++i) {
            v43_item(kind, items + (size_t)i * elem, i);
        }
        if (kind == TUI_WEB_ARTIST_ALBUMS) {
            spotify_album_t *a = (spotify_album_t *)(void *)items;

            a[1].appears_on = true;
            (void)snprintf(a[1].artists, sizeof(a[1].artists), "%s", "Band A, Band B");
            v43_id(TUI_WEB_ARTISTS, 7U, a[1].artist_id, sizeof(a[1].artist_id));
            (void)snprintf(a[1].artist_name, sizeof(a[1].artist_name), "%s", "Band A");
        } else if (kind == TUI_WEB_ALBUM_TRACKS) {
            spotify_track_t *t = (spotify_track_t *)(void *)items;

            t[1].is_explicit = true;
            t[1].track_number = 3U;
            t[1].disc_number = 2U;
            (void)snprintf(t[1].artists, sizeof(t[1].artists), "%s", "Band A, Band B");
            (void)snprintf(t[1].album, sizeof(t[1].album), "%s", "An Album");
            v43_id(TUI_WEB_ARTIST_ALBUMS, 3U, t[1].album_id, sizeof(t[1].album_id));
            v43_id(TUI_WEB_ARTISTS, 7U, t[1].artist_id, sizeof(t[1].artist_id));
            (void)snprintf(t[1].artist_name, sizeof(t[1].artist_name), "%s", "Band A");
        } else if (kind == TUI_WEB_PLAYLIST_ITEMS) {
            spotify_playlist_item_t *e = (spotify_playlist_item_t *)(void *)items; /* [0] is a local file */

            (void)snprintf(e[2].item_type, sizeof(e[2].item_type), "%s", "episode");
            (void)snprintf(e[2].uri, sizeof(e[2].uri), "spotify:episode:%s", e[2].id);
            (void)snprintf(e[3].item_type, sizeof(e[3].item_type), "%s", "unknown");
        } else {
            spotify_episode_t *e = (spotify_episode_t *)(void *)items;

            e[1].resume_position_ms = 65000U;
            e[1].fully_played = true;
        }
        v43_id(kind, 9U, id, sizeof(id));
        in.fetched_at = 1700000000;
        memset(&in, 0, sizeof(in));
        in.fetched_at = 1700000000;
        in.has_next = true;
        in.next_offset = 4U;
        in.total = 40U;
        in.complete = false;
        if (kind == TUI_WEB_ARTIST_ALBUMS) {
            in.series = WEB_CACHE_SERIES_APPEARS_ON;
            in.appears_total = 60U;
        }
        in.items = items;
        in.count = 4U;
        json = web_cache_to_json(kind, id, &in, &len);
        CHECK(json != NULL && len == strlen(json));
        if (json != NULL) {
            CHECK(web_cache_from_json(json, len, kind, id, &out, NULL, 0U) == SPOTIFY_OK);
            CHECK(out.count == 4U && out.fetched_at == 1700000000 && out.has_next && out.next_offset == 4U);
            CHECK(out.total == 40U && !out.complete);
            CHECK(out.series == ((kind == TUI_WEB_ARTIST_ALBUMS) ? WEB_CACHE_SERIES_APPEARS_ON : WEB_CACHE_SERIES_NONE));
            CHECK(out.appears_total == ((kind == TUI_WEB_ARTIST_ALBUMS) ? 60U : 0U));
            CHECK(out.items != NULL && memcmp(out.items, items, 4U * elem) == 0);
            web_cache_list_free(&out);
            CHECK(web_cache_from_json(json, len, kind, "Other", &out, NULL, 0U) != SPOTIFY_OK && out.items == NULL); /* another list's file */
            free(json);
        }
        free(items);
    }

    /* What is written is refused when it cannot be read back. */
    {
        spotify_episode_t one[2];
        web_cache_list_t l;
        spotify_album_t *many;

        memset(one, 0, sizeof(one));
        memset(&l, 0, sizeof(l));
        v43_item(TUI_WEB_SHOW_EPISODES, &one[0], 0U);
        l.fetched_at = 5;
        l.has_next = false;
        l.next_offset = 0U;
        l.total = 1U;
        l.complete = true;
        l.items = one;
        l.count = 1U;
        CHECK(web_cache_to_json(TUI_WEB_ARTISTS, W55_LIST, &l, NULL) == NULL);   /* a root list is the library */
        CHECK(web_cache_to_json(TUI_WEB_SEARCH, W55_LIST, &l, NULL) == NULL);
        CHECK(web_cache_to_json(TUI_WEB_SHOW_EPISODES, "../evil", &l, NULL) == NULL);
        CHECK(web_cache_to_json(TUI_WEB_SHOW_EPISODES, "", &l, NULL) == NULL);
        CHECK(web_cache_to_json(TUI_WEB_SHOW_EPISODES, "a b", &l, NULL) == NULL);
        l.fetched_at = -1;
        CHECK(web_cache_to_json(TUI_WEB_SHOW_EPISODES, W55_LIST, &l, NULL) == NULL);
        l.fetched_at = 5;
        l.items = NULL;
        CHECK(web_cache_to_json(TUI_WEB_SHOW_EPISODES, W55_LIST, &l, NULL) == NULL); /* a count with no items */
        l.count = 0U;
        {
            char *json = web_cache_to_json(TUI_WEB_SHOW_EPISODES, W55_LIST, &l, NULL); /* an empty list is a list */

            CHECK(json != NULL);
            CHECK(json != NULL && w55_parse(TUI_WEB_SHOW_EPISODES, json)); /* and it reads back, empty */
            free(json);
        }
        many = (spotify_album_t *)calloc(WEB_CACHE_MAX_ITEMS + 1U, sizeof(*many));
        CHECK(many != NULL);
        if (many != NULL) {
            size_t i;

            for (i = 0U; i < WEB_CACHE_MAX_ITEMS + 1U; ++i) {
                v43_item(TUI_WEB_ARTIST_ALBUMS, &many[i], (unsigned)i);
            }
            l.items = many;
            l.count = WEB_CACHE_MAX_ITEMS;
            {
                char *json = web_cache_to_json(TUI_WEB_ARTIST_ALBUMS, W55_LIST, &l, NULL);

                CHECK(json != NULL);
                free(json);
            }
            l.count = WEB_CACHE_MAX_ITEMS + 1U;
            CHECK(web_cache_to_json(TUI_WEB_ARTIST_ALBUMS, W55_LIST, &l, NULL) == NULL);
            free(many);
        }
    }
}

static void test_w55_refuses_bad_files(void)
{
    const tui_web_kind_t a = TUI_WEB_ARTIST_ALBUMS;

    /* The accepted side first: the smallest document, then what is tolerated. */
    CHECK(w55_parse(a, W55_HEAD("albums") "\"items\":[]}"));
    CHECK(w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"AA\"}]}"));
    CHECK(w55_parse(a, W55_HEAD("albums") "\"extra\":[1,2],\"items\":[{\"id\":\"AA\",\"unknown\":{\"x\":1}}]}"));
    CHECK(w55_parse(a, W55_PART("albums") "\"series\":\"own\",\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}"));
    CHECK(w55_parse(a, W55_PART("albums") "\"items\":[{\"id\":\"AA\"}]}")); /* cut short, not resumable */

    /* Not a cache file of this list. */
    CHECK(!w55_parse(a, "{"));
    CHECK(!w55_parse(a, "[]"));
    CHECK(!w55_parse(a, "null"));
    CHECK(!w55_parse(a, ""));
    CHECK(!w55_parse(a, "{\"version\":2,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1,\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":\"1\",\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1,\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1,\"items\":[]}"));
    CHECK(!w55_parse(a, W55_HEAD("tracks") "\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"Other\",\"fetched_at\":1,\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":-1,\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":\"now\",\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1e13,\"items\":[]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"has_next\":1,\"items\":[]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"next_offset\":-5,\"items\":[]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":{}}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":null}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"other\":[]}"));

    /* A damaged item makes the whole file unusable (nothing is half trusted). */
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[1]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[null]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"AA\"},{}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"\"}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":5}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"spotify:album:AA\"}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"a:b\"}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"a b\"}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"../x\"}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"AA\",\"name\":5}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"AA\",\"artists\":[\"x\"]}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"AA\",\"total_tracks\":-1}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"AA\",\"total_tracks\":\"3\"}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"AA\",\"appears_on\":\"yes\"}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"AA\",\"artist_id\":\"x y\"}]}"));
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"items\":[{\"id\":\"AA\",\"artist_id\":\"spotify:artist:AA\"}]}"));

    /* The tracks, the playlist items and the episodes have their own rules. */
    CHECK(w55_parse(TUI_WEB_ALBUM_TRACKS, W55_HEAD("tracks") "\"items\":[{\"id\":\"AA\",\"album_id\":\"BB\"}]}"));
    CHECK(!w55_parse(TUI_WEB_ALBUM_TRACKS, W55_HEAD("tracks") "\"items\":[{\"name\":\"no id\"}]}"));
    CHECK(!w55_parse(TUI_WEB_ALBUM_TRACKS, W55_HEAD("tracks") "\"items\":[{\"id\":\"AA\",\"album_id\":\"b:b\"}]}"));
    CHECK(!w55_parse(TUI_WEB_ALBUM_TRACKS, W55_HEAD("tracks") "\"items\":[{\"id\":\"AA\",\"is_explicit\":0}]}"));
    CHECK(!w55_parse(TUI_WEB_ALBUM_TRACKS, W55_HEAD("tracks") "\"items\":[{\"id\":\"AA\",\"duration_ms\":\"1\"}]}"));
    CHECK(w55_parse(TUI_WEB_SHOW_EPISODES, W55_HEAD("episodes") "\"items\":[{\"id\":\"AA\",\"fully_played\":true}]}"));
    CHECK(!w55_parse(TUI_WEB_SHOW_EPISODES, W55_HEAD("episodes") "\"items\":[{\"id\":\"AA\",\"fully_played\":\"no\"}]}"));
    CHECK(!w55_parse(TUI_WEB_SHOW_EPISODES, W55_HEAD("episodes") "\"items\":[{}]}"));
    CHECK(w55_parse(TUI_WEB_SHOW_EPISODES, W55_HEAD("episodes") "\"items\":[]}"));
    CHECK(!w55_parse(TUI_WEB_SHOW_EPISODES, W55_HEAD("tracks") "\"items\":[]}"));

    CHECK(w55_parse(TUI_WEB_PLAYLIST_ITEMS, W55_HEAD("items") "\"items\":[{\"item_type\":\"track\",\"is_local\":true,\"name\":\"x\"}]}"));
    CHECK(w55_parse(TUI_WEB_PLAYLIST_ITEMS, W55_HEAD("items") "\"items\":[{\"item_type\":\"episode\",\"uri\":\"spotify:episode:AA\"}]}"));
    CHECK(w55_parse(TUI_WEB_PLAYLIST_ITEMS, W55_HEAD("items") "\"items\":[{\"item_type\":\"unknown\",\"uri\":\"spotify:track:AA\"}]}"));
    CHECK(!w55_parse(TUI_WEB_PLAYLIST_ITEMS, W55_HEAD("items") "\"items\":[{\"name\":\"no type\"}]}"));
    CHECK(!w55_parse(TUI_WEB_PLAYLIST_ITEMS, W55_HEAD("items") "\"items\":[{\"item_type\":\"video\"}]}"));
    CHECK(!w55_parse(TUI_WEB_PLAYLIST_ITEMS, W55_HEAD("items") "\"items\":[{\"item_type\":\"track\",\"uri\":\"http://x.example/a\"}]}"));
    CHECK(!w55_parse(TUI_WEB_PLAYLIST_ITEMS, W55_HEAD("items") "\"items\":[{\"item_type\":\"track\",\"uri\":5}]}"));
    CHECK(!w55_parse(TUI_WEB_PLAYLIST_ITEMS, W55_HEAD("items") "\"items\":[{\"item_type\":\"track\",\"uri\":\"spotify:track:a:b\"}]}"));
    CHECK(!w55_parse(TUI_WEB_PLAYLIST_ITEMS, W55_HEAD("items") "\"items\":[{\"item_type\":\"track\",\"is_local\":1}]}"));

    /* What the file says is not trusted: the terminal never sees an escape sequence, and a URI is rebuilt from the id. */
    {
        web_cache_list_t l;
        const char *json = W55_HEAD("albums") "\"items\":[{\"id\":\"AA\",\"name\":\"\\u001b[31mRed\\u0007\",\"uri\":\"spotify:artist:ZZ\"}]}";
        const spotify_album_t *al;

        CHECK(web_cache_from_json(json, strlen(json), TUI_WEB_ARTIST_ALBUMS, W55_LIST, &l, NULL, 0U) == SPOTIFY_OK && l.count == 1U);
        al = (const spotify_album_t *)l.items;
        CHECK(al != NULL && strchr(al->name, '\x1b') == NULL && strchr(al->name, '\a') == NULL && strstr(al->name, "Red") != NULL);
        CHECK(al != NULL && strcmp(al->uri, "spotify:album:AA") == 0 && strcmp(al->id, "AA") == 0);
        web_cache_list_free(&l);
    }
    {
        web_cache_list_t l;
        const char *json = W55_HEAD("items") "\"items\":[{\"item_type\":\"track\",\"uri\":\"spotify:track:Xy9\"}]}";

        CHECK(web_cache_from_json(json, strlen(json), TUI_WEB_PLAYLIST_ITEMS, W55_LIST, &l, NULL, 0U) == SPOTIFY_OK && l.count == 1U);
        CHECK(l.items != NULL && strcmp(((const spotify_playlist_item_t *)l.items)->id, "Xy9") == 0);
        web_cache_list_free(&l);
    }

    /* The limit of a list: 2000 items are read, 2001 are not, and a full list never claims a next page. */
    {
        const size_t cap = (WEB_CACHE_MAX_ITEMS + 1U) * 12U + 256U;
        char *json = (char *)malloc(cap);
        size_t used;
        size_t i;
        web_cache_list_t l;

        CHECK(json != NULL);
        if (json != NULL) {
            for (i = WEB_CACHE_MAX_ITEMS; i <= WEB_CACHE_MAX_ITEMS + 1U; ++i) {
                size_t n;

                used = (size_t)snprintf(json, cap, "%s", W55_PART("albums") "\"series\":\"own\",\"has_next\":true,\"next_offset\":2000,\"items\":[");
                for (n = 0U; n < i; ++n) {
                    used += (size_t)snprintf(json + used, cap - used, "%s{\"id\":\"A\"}", (n == 0U) ? "" : ",");
                }
                (void)snprintf(json + used, cap - used, "]}");
                if (i == WEB_CACHE_MAX_ITEMS) {
                    CHECK(web_cache_from_json(json, strlen(json), TUI_WEB_ARTIST_ALBUMS, W55_LIST, &l, NULL, 0U) == SPOTIFY_OK);
                    CHECK(l.count == WEB_CACHE_MAX_ITEMS && !l.has_next);
                    web_cache_list_free(&l);
                } else {
                    CHECK(web_cache_from_json(json, strlen(json), TUI_WEB_ARTIST_ALBUMS, W55_LIST, &l, NULL, 0U) != SPOTIFY_OK);
                    CHECK(l.items == NULL && l.count == 0U);
                }
            }
            free(json);
        }
    }
}

static void test_w55_disk(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char path[SPOTIC_PATH_CAP];
    char tmp_path[SPOTIC_PATH_CAP];
    char other[SPOTIC_PATH_CAP];
    char id[SPOTIFY_ID_CAP];
    char id2[SPOTIFY_ID_CAP];
    web_cache_list_t l;
    bool existed = true;
    char *big;
    unsigned i;

    w55_dirs("w55_disk", base, sizeof(base), dir, sizeof(dir));
    v43_id(TUI_WEB_ALBUM_TRACKS, 1U, id, sizeof(id));
    v43_id(TUI_WEB_ALBUM_TRACKS, 2U, id2, sizeof(id2));

    /* No file: not an error, and nothing is created by looking. */
    CHECK(web_cache_load(dir, TUI_WEB_ALBUM_TRACKS, id, &l, &existed, NULL, 0U) == SPOTIFY_OK && !existed);
    CHECK(l.items == NULL && l.count == 0U && !platform_file_exists(dir));

    /* Save, read back; the directory is created, the file is where the name says, no temporary file is left. */
    w55_save(dir, TUI_WEB_ALBUM_TRACKS, id, 1700000000, true, 3U, 3U);
    CHECK(snprintf(path, sizeof(path), "%s/tracks_%s.json", dir, id) > 0 && platform_file_exists(path));
    CHECK(snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path) > 0 && !platform_file_exists(tmp_path));
    CHECK(w55_load(dir, TUI_WEB_ALBUM_TRACKS, id, &l) && l.count == 3U && l.has_next && l.next_offset == 3U && l.fetched_at == 1700000000);
    CHECK(l.items != NULL && strcmp(((const spotify_track_t *)l.items)[2].name, "Track 2") == 0);
    web_cache_list_free(&l);
    CHECK(web_cache_load(dir, TUI_WEB_ALBUM_TRACKS, id2, &l, &existed, NULL, 0U) == SPOTIFY_OK && !existed); /* another list */
    CHECK(web_cache_load(dir, TUI_WEB_SHOW_EPISODES, id, &l, &existed, NULL, 0U) == SPOTIFY_OK && !existed); /* another kind */

    /* Saving again replaces the file. */
    w55_save(dir, TUI_WEB_ALBUM_TRACKS, id, 1700000500, false, 0U, 1U);
    CHECK(w55_load(dir, TUI_WEB_ALBUM_TRACKS, id, &l) && l.count == 1U && !l.has_next && l.fetched_at == 1700000500);
    web_cache_list_free(&l);

    /* A damaged file is refused (and says so), an oversized one too; neither is ever rewritten by a load. */
    CHECK(write_file(path, "{\"version\":1,"));
    CHECK(web_cache_load(dir, TUI_WEB_ALBUM_TRACKS, id, &l, &existed, NULL, 0U) == SPOTIFY_ERR_PROTOCOL && existed && l.items == NULL);
    big = (char *)malloc(WEB_CACHE_FILE_MAX_BYTES + 1U);
    CHECK(big != NULL);
    if (big != NULL) {
        memset(big, ' ', WEB_CACHE_FILE_MAX_BYTES + 1U);
        big[WEB_CACHE_FILE_MAX_BYTES] = '\0';
        CHECK(write_file(path, big));
        CHECK(web_cache_load(dir, TUI_WEB_ALBUM_TRACKS, id, &l, &existed, NULL, 0U) == SPOTIFY_ERR_PROTOCOL && existed);
        free(big);
    }
    /* A file copied under the name of another list says it is about the first one: refused. */
    w55_save(dir, TUI_WEB_ALBUM_TRACKS, id2, 1700000000, false, 0U, 2U);
    CHECK(snprintf(other, sizeof(other), "%s/tracks_%s.json", dir, id2) > 0);
    {
        char text[4096];
        size_t len = 0U;

        CHECK(platform_read_file(other, text, sizeof(text) - 1U, &len) == 0);
        text[len] = '\0';
        CHECK(write_file(path, text));
    }
    CHECK(web_cache_load(dir, TUI_WEB_ALBUM_TRACKS, id, &l, &existed, NULL, 0U) == SPOTIFY_ERR_PROTOCOL && existed);

    /* An id that is not Base62 never becomes a path. */
    {
        web_cache_list_t empty;

        memset(&empty, 0, sizeof(empty));
        CHECK(web_cache_save(dir, TUI_WEB_ALBUM_TRACKS, "../evil", &empty, NULL, 0U) == SPOTIFY_ERR_USAGE);
        CHECK(web_cache_save(dir, TUI_WEB_ALBUM_TRACKS, "a/b", &empty, NULL, 0U) == SPOTIFY_ERR_USAGE);
        CHECK(web_cache_save(dir, TUI_WEB_ARTISTS, id, &empty, NULL, 0U) == SPOTIFY_ERR_USAGE);
        CHECK(web_cache_save("", TUI_WEB_ALBUM_TRACKS, id, &empty, NULL, 0U) == SPOTIFY_ERR_USAGE);
        CHECK(web_cache_load(dir, TUI_WEB_ALBUM_TRACKS, "../evil", &l, &existed, NULL, 0U) == SPOTIFY_ERR_USAGE);
        CHECK(web_cache_load(NULL, TUI_WEB_ALBUM_TRACKS, id, &l, &existed, NULL, 0U) == SPOTIFY_ERR_USAGE);
    }
    CHECK(!web_cache_dir_path("", dir, sizeof(dir)) && !web_cache_dir_path(NULL, dir, sizeof(dir)));
    CHECK(!web_cache_dir_path(base, dir, 8U));
    CHECK(web_cache_dir_path(base, dir, sizeof(dir)) && strstr(dir, "webcache") != NULL);

    /* Too many files: the oldest go (a damaged file first), the one just written never does; files whose name is
     * not one of ours are neither counted nor removed. */
    (void)platform_remove_dir_recursive(dir);
    make_path(path, sizeof(path), dir, "episodes_Junk.json");
    CHECK(platform_ensure_dir(dir) == 0 && write_file(path, "not json"));
    {
        static const char *const foreign[] = {"notes.json", "episodes_a-b.json", "tracks_.json", "TRACKS_abc.json",
                                              "items_abc.json.tmp", "albumsxabc.json"};

        for (i = 0U; i < sizeof(foreign) / sizeof(foreign[0]); ++i) {
            make_path(other, sizeof(other), dir, foreign[i]);
            CHECK(write_file(other, "{}"));
        }
    }
    for (i = 0U; i < WEB_CACHE_MAX_FILES; ++i) { /* with the junk file: WEB_CACHE_MAX_FILES + 1 files at the last save */
        char eid[SPOTIFY_ID_CAP];

        v43_id(TUI_WEB_SHOW_EPISODES, i, eid, sizeof(eid));
        w55_save(dir, TUI_WEB_SHOW_EPISODES, eid, (i == WEB_CACHE_MAX_FILES - 1U) ? 1 : (int64_t)(1000U + i), false, 0U, 1U);
    }
    CHECK(!platform_file_exists(path));
    {
        unsigned present = 0U;

        for (i = 0U; i < WEB_CACHE_MAX_FILES; ++i) {
            char eid[SPOTIFY_ID_CAP];

            v43_id(TUI_WEB_SHOW_EPISODES, i, eid, sizeof(eid));
            if (w55_load(dir, TUI_WEB_SHOW_EPISODES, eid, &l)) {
                ++present;
                web_cache_list_free(&l);
            }
        }
        CHECK(present == WEB_CACHE_KEEP_FILES);
    }
    {
        char eid[SPOTIFY_ID_CAP];
        const unsigned removed = WEB_CACHE_MAX_FILES + 1U - WEB_CACHE_KEEP_FILES; /* the junk file and the oldest lists */

        v43_id(TUI_WEB_SHOW_EPISODES, WEB_CACHE_MAX_FILES - 1U, eid, sizeof(eid));
        CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, eid, &l) && l.fetched_at == 1); /* the newest save, dated oldest, stays */
        web_cache_list_free(&l);
        v43_id(TUI_WEB_SHOW_EPISODES, 0U, eid, sizeof(eid));
        CHECK(!w55_load(dir, TUI_WEB_SHOW_EPISODES, eid, &l));
        v43_id(TUI_WEB_SHOW_EPISODES, removed - 2U, eid, sizeof(eid)); /* the last removed: the junk file took one place */
        CHECK(!w55_load(dir, TUI_WEB_SHOW_EPISODES, eid, &l));
        v43_id(TUI_WEB_SHOW_EPISODES, removed - 1U, eid, sizeof(eid));
        CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, eid, &l));
        web_cache_list_free(&l);
    }
    {
        static const char *const foreign[] = {"notes.json", "episodes_a-b.json", "tracks_.json", "TRACKS_abc.json",
                                              "items_abc.json.tmp", "albumsxabc.json"};

        for (i = 0U; i < sizeof(foreign) / sizeof(foreign[0]); ++i) {
            make_path(other, sizeof(other), dir, foreign[i]);
            CHECK(platform_file_exists(other));
        }
    }
    (void)platform_remove_dir_recursive(base);
}

/* ------------------------------------------------------------------------ views */

/** Starts an app on Podcasts with three shows (the library), cache directory `dir`, and Enter on the first one. */
static void w55_open_show(tui_app_t *app, const char *dir, char *show, size_t cap)
{
    tui_app_init(app, 80U, 24U, false);
    tui_views_set_cache_dir(&app->views, dir);
    v43_ch(app, 'c');
    CHECK(v43_feed(app, TUI_WEB_SHOWS, "", 0U, 3U, false));
    CHECK(v43_enter_none(app));
    v43_id(TUI_WEB_SHOWS, 0U, show, cap);
}

/** The same on Artists: the albums of artist 0 are requested (unless a copy on disk answers). */
static void w55_open_artist(tui_app_t *app, const char *dir, char *artist, size_t cap)
{
    app_with_song(app, 100U, 30U, false);
    tui_views_set_cache_dir(&app->views, dir);
    CHECK(v43_feed(app, TUI_WEB_ARTISTS, "", 0U, 3U, false));
    CHECK(v43_enter_none(app));
    v43_id(TUI_WEB_ARTISTS, 0U, artist, cap);
}

static const tui_dataset_t *w55_ds(const tui_app_t *app, tui_web_kind_t kind, const char *id)
{
    return tui_cache_peek(&app->views.cache, kind, id);
}

static void test_w55_views_cycle(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char show[SPOTIFY_ID_CAP];
    tui_app_t app;
    web_cache_list_t l;
    const tui_dataset_t *ds;
    int64_t first_fetched;
    const int64_t now_s = platform_unix_time_s();

    w55_dirs("w55_cycle", base, sizeof(base), dir, sizeof(dir));

    /* First time: nothing on disk, so the page is requested; every page that arrives is saved, whole list or not. */
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show) >= 0);
    CHECK(!w55_load(dir, TUI_WEB_SHOW_EPISODES, show, &l));
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, show, 0U, 3U, true));
    CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, show, &l) && l.count == 3U && l.has_next && l.next_offset == 3U);
    first_fetched = l.fetched_at;
    CHECK(first_fetched >= now_s - 5 && first_fetched <= now_s + 60);
    web_cache_list_free(&l);
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, show, 3U, 2U, false)); /* the viewport is not full: the next page was asked */
    CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, show, &l) && l.count == 5U && !l.has_next && l.fetched_at == first_fetched);
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* Another run: the list comes from disk, with no request, and says how old it is. */
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show) < 0 && app.views.outbox_count == 0U);
    ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
    CHECK(ds != NULL && ds->state == TUI_DS_READY && ds->count == 5U && !ds->has_next && !ds->stale && ds->fetched_s == first_fetched);
    CHECK(ds != NULL && ds->aged_ms < 120000U && tui_cache_fresh(ds, app.now_ms));
    CHECK(ds != NULL && strcmp(((const spotify_episode_t *)(const void *)ds->items)[4].name, "Episode 4") == 0);
    CHECK(ds != NULL && ds->items != NULL && ds->capacity >= ds->count);
    tui_app_free(&app);

    /* A list that is only partly on disk goes on from its next page when the cursor gets there. */
    w55_save(dir, TUI_WEB_SHOW_EPISODES, show, now_s - 100, true, 3U, 3U);
    w55_open_show(&app, dir, show, sizeof(show));
    ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
    CHECK(ds != NULL && ds->count == 3U && ds->has_next && ds->next_offset == 3U);
    CHECK(ds != NULL && ds->aged_ms >= 99000U && ds->aged_ms < 200000U); /* it was 100 s old when it was read */
    {
        const int at = v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show);

        CHECK(at >= 0 && app.views.outbox[at].offset == 3U);
    }
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, show, 3U, 2U, false));
    CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, show, &l) && l.count == 5U && !l.has_next && l.fetched_at == now_s - 100); /* still dated by the first page */
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* No cache directory: nothing is read and nothing is written. */
    (void)platform_remove_dir_recursive(dir);
    v43_app_init(&app, 80U, 24U, false);
    v43_ch(&app, 'c');
    CHECK(v43_feed(&app, TUI_WEB_SHOWS, "", 0U, 3U, false));
    CHECK(v43_enter_none(&app));
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show) >= 0 && app.views.cache_dir[0] == '\0');
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, show, 0U, 2U, false));
    CHECK(!platform_file_exists(dir));
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

/** True when opening the show finds the list on disk (no request); the file is dated `delta` seconds from now. */
static bool w55_hit(const char *dir, int64_t delta)
{
    tui_app_t app;
    char show[SPOTIFY_ID_CAP];
    bool hit;

    v43_id(TUI_WEB_SHOWS, 0U, show, sizeof(show));
    w55_save(dir, TUI_WEB_SHOW_EPISODES, show, platform_unix_time_s() + delta, false, 0U, 2U);
    w55_open_show(&app, dir, show, sizeof(show));
    hit = v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show) < 0;
    if (hit) {
        const tui_dataset_t *ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);

        CHECK(ds != NULL && ds->state == TUI_DS_READY && ds->count == 2U);
    }
    tui_app_free(&app);
    return hit;
}

static void test_w55_ttl(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char show[SPOTIFY_ID_CAP];
    tui_app_t app;
    const int64_t ttl = (int64_t)WEB_CACHE_TTL_S;

    w55_dirs("w55_ttl", base, sizeof(base), dir, sizeof(dir));
    CHECK(w55_hit(dir, -5));
    CHECK(w55_hit(dir, -(ttl - 30)));  /* almost a week old: still good */
    CHECK(!w55_hit(dir, -ttl));        /* a week: asked again (the read happens after the write, so it is at least a week) */
    CHECK(!w55_hit(dir, -ttl - 3600));
    CHECK(w55_hit(dir, 60));           /* the clock a little behind the one that wrote it */
    CHECK(!w55_hit(dir, 2 * 3600));    /* dated in the future: not believed */

    /* A damaged file is just a miss. */
    v43_id(TUI_WEB_SHOWS, 0U, show, sizeof(show));
    {
        char path[SPOTIC_PATH_CAP];

        CHECK(snprintf(path, sizeof(path), "%s/episodes_%s.json", dir, show) > 0 && write_file(path, "{\"version\":1"));
        w55_open_show(&app, dir, show, sizeof(show));
        CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show) >= 0);
        tui_app_free(&app);
    }

    /* The TTL counts the age the copy had when it was read. */
    {
        tui_dataset_t *ds;
        tui_cache_t cache;

        memset(&cache, 0, sizeof(cache));
        ds = tui_cache_create(&cache, TUI_WEB_SHOW_EPISODES, "Ab", 1000U);
        CHECK(ds != NULL);
        if (ds != NULL) {
            ds->state = TUI_DS_READY;
            ds->aged_ms = TEST_LIST_TTL_MS - 500U;
            CHECK(tui_cache_fresh(ds, 1000U) && tui_cache_fresh(ds, 1499U) && !tui_cache_fresh(ds, 1500U));
            ds->aged_ms = 0U;
            CHECK(tui_cache_fresh(ds, 1000U + TEST_LIST_TTL_MS - 1U) && !tui_cache_fresh(ds, 1000U + TEST_LIST_TTL_MS));
            CHECK(tui_cache_fresh(ds, 10U)); /* a clock that went back is not an age */
            ds->stale = true;
            CHECK(!tui_cache_fresh(ds, 1000U));
        }
        tui_cache_free(&cache);
    }
    (void)platform_remove_dir_recursive(base);
}

static void test_w55_stale_copy(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char show[SPOTIFY_ID_CAP];
    char text[TUI_VIEWS_NOTICE_CAP];
    tui_app_t app;
    web_cache_list_t l;
    const tui_dataset_t *ds;
    const int64_t now_s = platform_unix_time_s();
    const int64_t old = now_s - (int64_t)WEB_CACHE_TTL_S - 3 * 86400;

    w55_dirs("w55_stale", base, sizeof(base), dir, sizeof(dir));
    v43_id(TUI_WEB_SHOWS, 0U, show, sizeof(show));
    w55_save(dir, TUI_WEB_SHOW_EPISODES, show, old, false, 0U, 4U);

    /* The copy is a week old: Spotify is asked. When it cannot answer, the copy is shown with a notice. */
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show) >= 0);
    CHECK(v43_fail(&app, TUI_WEB_SHOW_EPISODES, show, SPOTIFY_ERR_PROTOCOL, 429L, 4000U, "Spotify rate limit reached: waiting 1h 6m."));
    ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
    CHECK(ds != NULL && ds->state == TUI_DS_READY && ds->stale && ds->count == 4U && !ds->has_next && ds->error[0] == '\0');
    CHECK(ds != NULL && ds->fetched_s == old && !tui_cache_fresh(ds, app.now_ms));
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)));
    CHECK(strstr(text, "copy saved 10 days ago") != NULL && strstr(text, "rate limit") != NULL);
    CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, show, &l) && l.fetched_at == old && l.count == 4U); /* the file is as it was */
    web_cache_list_free(&l);
    CHECK(app.views.outbox_count == 0U);

    /* Going back and opening it again asks once more, and a good answer replaces the file and the stale mark. */
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(v43_enter_none(&app));
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show) >= 0);
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, show, 0U, 2U, false));
    ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
    CHECK(ds != NULL && !ds->stale && ds->count == 2U && tui_cache_fresh(ds, app.now_ms));
    CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, show, &l) && l.fetched_at >= now_s - 5 && l.count == 2U);
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* A failure of the worker itself (queue full) also falls back to the copy. */
    w55_save(dir, TUI_WEB_SHOW_EPISODES, show, old, false, 0U, 4U);
    v43_app_init(&app, 80U, 24U, false);
    tui_views_set_cache_dir(&app.views, dir);
    v43_ch(&app, 'c');
    CHECK(v43_feed(&app, TUI_WEB_SHOWS, "", 0U, 3U, false));
    CHECK(v43_enter_none(&app));
    {
        tui_web_request_t req;

        CHECK(v43_take(&app.views, TUI_WEB_SHOW_EPISODES, show, &req));
        tui_views_request_failed(&app.views, &req);
    }
    ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
    CHECK(ds != NULL && ds->stale && ds->count == 4U && !ds->has_next);
    tui_app_free(&app);

    /* ... and so does a list that cannot even be asked for, because the outbox is full. */
    v43_app_init(&app, 80U, 24U, false);
    tui_views_set_cache_dir(&app.views, dir);
    v43_ch(&app, 'c');
    CHECK(v43_feed(&app, TUI_WEB_SHOWS, "", 0U, 3U, false));
    app.views.outbox_count = TUI_VIEWS_OUTBOX_CAP;
    CHECK(v43_enter_none(&app));
    ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
    CHECK(ds != NULL && ds->stale && ds->count == 4U);
    app.views.outbox_count = 0U;
    tui_app_free(&app);

    /* Without a copy the failure is the error panel it always was, and no file appears. */
    (void)platform_remove_dir_recursive(dir);
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_fail(&app, TUI_WEB_SHOW_EPISODES, show, SPOTIFY_ERR_NETWORK, 0L, 0U, "no network"));
    ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
    CHECK(ds != NULL && ds->state == TUI_DS_ERROR && !ds->stale && ds->count == 0U && strcmp(ds->error, "no network") == 0);
    CHECK(!platform_file_exists(dir));
    tui_app_free(&app);

    /* A damaged copy is no copy. */
    {
        char path[SPOTIC_PATH_CAP];

        CHECK(platform_ensure_dir(dir) == 0);
        CHECK(snprintf(path, sizeof(path), "%s/episodes_%s.json", dir, show) > 0 && write_file(path, "oops"));
        w55_open_show(&app, dir, show, sizeof(show));
        CHECK(v43_fail(&app, TUI_WEB_SHOW_EPISODES, show, SPOTIFY_ERR_NETWORK, 0L, 0U, "no network"));
        ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
        CHECK(ds != NULL && ds->state == TUI_DS_ERROR && !ds->stale);
        tui_app_free(&app);
    }
    (void)platform_remove_dir_recursive(base);
}

/** The right cursor of `section` is on the item `index` of its list (after "Play all" when there is one). */
static bool w55_right_on(const tui_app_t *app, tui_section_t section, size_t index)
{
    const tui_nav_t *nav = tui_views_nav(&app->views, section);
    tui_panel_desc_t desc;

    return tui_views_panel(&app->views, section, TUI_FOCUS_RIGHT, &desc) &&
           nav->cur[nav->level - 1U][TUI_FOCUS_RIGHT].selected == index + (desc.play_all ? 1U : 0U);
}

/** Opens `target` as the search does, in an app with an empty library and the cache directory `dir`. */
static void w55_open_target(tui_app_t *app, const char *dir, const tui_open_target_t *target)
{
    tui_focus_t focus = TUI_FOCUS_LEFT;

    tui_app_init(app, 80U, 24U, false);
    s51_set_empty_library(app, NULL);
    tui_views_set_cache_dir(&app->views, dir);
    (void)tui_views_open(&app->views, target, &focus, app->now_ms);
}

static void test_w55_search_opens_a_copy(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char text[TUI_VIEWS_NOTICE_CAP];
    tui_open_target_t target;
    tui_app_t app;
    const tui_nav_t *nav;
    const int64_t now_s = platform_unix_time_s();
    const int64_t old = now_s - (int64_t)WEB_CACHE_TTL_S - 86400;
    int round;

    w55_dirs("w55_search", base, sizeof(base), dir, sizeof(dir));

    /* A track found by the search: the albums of its artist and the tracks of its album are on disk. Both appear at
     * once, with the album highlighted on the left and the track under the cursor on the right; nothing is asked. */
    memset(&target, 0, sizeof(target));
    target.kind = TUI_OPEN_ALBUM;
    v43_id(TUI_WEB_ARTIST_ALBUMS, 2U, target.id, sizeof(target.id));
    (void)snprintf(target.name, sizeof(target.name), "%s", "Album 2");
    v43_id(TUI_WEB_ARTISTS, 0U, target.artist_id, sizeof(target.artist_id));
    (void)snprintf(target.artist_name, sizeof(target.artist_name), "%s", "Artist 0");
    v43_id(TUI_WEB_ALBUM_TRACKS, 3U, target.want_id, sizeof(target.want_id));
    w55_save(dir, TUI_WEB_ARTIST_ALBUMS, target.artist_id, now_s - 60, false, 0U, 5U);
    w55_save(dir, TUI_WEB_ALBUM_TRACKS, target.id, now_s - 60, false, 0U, 6U);
    w55_open_target(&app, dir, &target);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    CHECK(app.views.outbox_count == 0U && nav->level == 3U);
    CHECK(nav->open_idx[1] == 2U && nav->cur[2][TUI_FOCUS_LEFT].selected == 2U);
    CHECK(w55_right_on(&app, TUI_SECTION_ARTISTS, 3U) && nav->want_id[0] == '\0');
    tui_app_free(&app);

    /* An episode whose show has only an expired copy, and Spotify cannot be asked: the copy is shown, with the
     * episode under the cursor, whether the request failed (round 0) or the worker refused it (round 1). */
    memset(&target, 0, sizeof(target));
    target.kind = TUI_OPEN_SHOW;
    v43_id(TUI_WEB_SHOWS, 1U, target.id, sizeof(target.id));
    (void)snprintf(target.name, sizeof(target.name), "%s", "Show 1");
    v43_id(TUI_WEB_SHOW_EPISODES, 2U, target.want_id, sizeof(target.want_id));
    w55_save(dir, TUI_WEB_SHOW_EPISODES, target.id, old, false, 0U, 4U);
    for (round = 0; round < 2; ++round) {
        w55_open_target(&app, dir, &target);
        if (round == 0) {
            CHECK(v43_fail(&app, TUI_WEB_SHOW_EPISODES, target.id, SPOTIFY_ERR_PROTOCOL, 429L, 60U, "rate limited"));
        } else {
            tui_web_request_t req;

            CHECK(v43_take(&app.views, TUI_WEB_SHOW_EPISODES, target.id, &req));
            tui_views_request_failed(&app.views, &req);
        }
        nav = tui_views_nav(&app.views, TUI_SECTION_PODCASTS);
        CHECK(w55_ds(&app, TUI_WEB_SHOW_EPISODES, target.id) != NULL && w55_ds(&app, TUI_WEB_SHOW_EPISODES, target.id)->stale);
        CHECK(w55_right_on(&app, TUI_SECTION_PODCASTS, 2U) && nav->want_id[0] == '\0');
        tui_app_free(&app);
    }

    /* A copy that is a few seconds old and a reload that fails: "less than a minute", not "0 min". */
    w55_save(dir, TUI_WEB_SHOW_EPISODES, target.id, now_s - 5, false, 0U, 4U);
    target.want_id[0] = '\0';
    w55_open_target(&app, dir, &target);
    CHECK(app.views.outbox_count == 0U);
    app.section = TUI_SECTION_PODCASTS;
    v43_ch(&app, 'e');
    CHECK(v43_fail(&app, TUI_WEB_SHOW_EPISODES, target.id, SPOTIFY_ERR_NETWORK, 0L, 0U, "no network"));
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)));
    CHECK(strstr(text, "Showing the copy saved less than a minute ago. no network") != NULL);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

/** Answers the albums request of `artist` (at most 4 albums, no next page) while the outbox is full. */
static bool w55_answer_outbox_full(tui_app_t *app, const char *artist, const spotify_album_t *items, unsigned n)
{
    tui_web_request_t req;
    tui_web_result_t res;
    spotify_page_info_t info;
    spotify_album_t copy[4];
    bool applied;

    if (n > 4U || !v43_take(&app->views, TUI_WEB_ARTIST_ALBUMS, artist, &req)) {
        return false;
    }
    memcpy(copy, items, (size_t)n * sizeof(copy[0]));
    memset(&info, 0, sizeof(info));
    info.count = n;
    info.fetched = n;
    info.next_offset = req.offset + n;
    memset(&res, 0, sizeof(res));
    res.request_id = req.request_id;
    res.kind = TUI_WEB_ARTIST_ALBUMS;
    (void)snprintf(res.id, sizeof(res.id), "%s", artist);
    res.status = SPOTIFY_OK;
    v43_set_page(&res, &info, copy);
    app->views.outbox_count = TUI_VIEWS_OUTBOX_CAP;
    applied = tui_views_apply_result(&app->views, app->section, &res, app->now_ms);
    app->views.outbox_count = 0U;
    return applied;
}

static void test_w55_albums(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char artist[SPOTIFY_ID_CAP];
    char text[TUI_VIEWS_NOTICE_CAP];
    spotify_album_t own[3];
    spotify_album_t appears[2];
    tui_app_t app;
    web_cache_list_t l;
    const tui_dataset_t *ds;
    char first_ids[5][SPOTIFY_ID_CAP];
    unsigned i;

    w55_dirs("w55_albums", base, sizeof(base), dir, sizeof(dir));
    s53_album(&own[0], 0U, "First", "album", "2020-01-01");
    s53_album(&own[1], 1U, "Second", "single", "2021-01-01");
    s53_album(&own[2], 2U, "Third", "album", "2022-01-01");
    s53_album(&appears[0], 3U, "Guest A", "album", "2019-01-01");
    s53_album(&appears[1], 4U, "Guest B", "album", "2018-01-01");

    /* These pages do not carry Spotify's total, so nothing is written while the list is half there (a half list could
     * not be checked when it is resumed: test_x56_albums_saved_and_resumed); the own series first, then "appears on". */
    w55_open_artist(&app, dir, artist, sizeof(artist));
    CHECK(v43_find(&app.views, TUI_WEB_ARTIST_ALBUMS, artist) >= 0);
    CHECK(s53_answer(&app, artist, own, 3U, false, NULL));
    CHECK(!w55_load(dir, TUI_WEB_ARTIST_ALBUMS, artist, &l));
    CHECK(s53_answer(&app, artist, appears, 2U, false, NULL));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 5U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL);
    for (i = 0U; ds != NULL && i < 5U; ++i) {
        (void)snprintf(first_ids[i], sizeof(first_ids[i]), "%s", s53_list(ds)[i].id);
    }
    CHECK(w55_load(dir, TUI_WEB_ARTIST_ALBUMS, artist, &l) && l.count == 5U && !l.has_next);
    {
        const spotify_album_t *saved = (const spotify_album_t *)l.items;

        CHECK(saved != NULL && !saved[0].appears_on && saved[3].appears_on && saved[4].appears_on); /* the groups are kept */
    }
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* Next run: the same list in the same order, with no request at all. */
    w55_open_artist(&app, dir, artist, sizeof(artist));
    CHECK(app.views.outbox_count == 0U);
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 5U && ds->state == TUI_DS_READY && ds->series == SPOTIFY_ALBUM_GROUPS_ALL && !ds->has_next);
    for (i = 0U; ds != NULL && i < 5U; ++i) {
        CHECK(strcmp(s53_list(ds)[i].id, first_ids[i]) == 0);
    }
    CHECK(ds != NULL && s53_list(ds)[3].appears_on && tui_views_starts_group(ds, 3U) && !tui_views_starts_group(ds, 4U));
    tui_app_free(&app);

    /* A file of albums that stopped in the first series is resumed: its pages are staged and the next one is asked. */
    w55_save(dir, TUI_WEB_ARTIST_ALBUMS, artist, platform_unix_time_s(), true, 5U, 3U);
    w55_open_artist(&app, dir, artist, sizeof(artist));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 0U && ds->stage_count == 3U && ds->state == TUI_DS_LOADING && !ds->has_next &&
          ds->series == SPOTIFY_ALBUM_GROUPS_OWN && app.views.outbox_count == 1U && app.views.outbox[0].offset == 5U);
    tui_app_free(&app);

    /* When the second series cannot even be asked for, the own albums are shown with a notice (no total: nothing saved). */
    (void)platform_remove_dir_recursive(dir);
    w55_open_artist(&app, dir, artist, sizeof(artist));
    CHECK(w55_answer_outbox_full(&app, artist, own, 3U));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->state == TUI_DS_READY && ds->count == 3U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "Too many pending") != NULL);
    CHECK(!platform_file_exists(dir));
    tui_app_free(&app);

    /* An "appears on" series that fails leaves the list on screen; without a total it is not on disk either. */
    (void)platform_remove_dir_recursive(dir);
    w55_open_artist(&app, dir, artist, sizeof(artist));
    CHECK(s53_answer(&app, artist, own, 3U, false, NULL));
    CHECK(v43_fail(&app, TUI_WEB_ARTIST_ALBUMS, artist, SPOTIFY_ERR_NETWORK, 0L, 0U, "no network"));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->state == TUI_DS_READY && ds->count == 3U);
    CHECK(!platform_file_exists(dir));
    tui_app_free(&app);

    /* A failed first page shows the old copy, however old; a failed later page of the own series does too. */
    w55_save(dir, TUI_WEB_ARTIST_ALBUMS, artist, platform_unix_time_s() - (int64_t)WEB_CACHE_TTL_S - 100, false, 0U, 5U);
    w55_open_artist(&app, dir, artist, sizeof(artist));
    CHECK(v43_find(&app.views, TUI_WEB_ARTIST_ALBUMS, artist) >= 0);
    CHECK(s53_answer(&app, artist, own, 2U, true, NULL));   /* a first page, and the next one is asked */
    CHECK(v43_fail(&app, TUI_WEB_ARTIST_ALBUMS, artist, SPOTIFY_ERR_NETWORK, 0L, 0U, "no network"));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->state == TUI_DS_READY && ds->stale && ds->count == 5U && ds->stage == NULL && ds->stage_count == 0U);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "no network") != NULL);
    CHECK(app.views.outbox_count == 0U);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

static void test_w55_not_saved(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char id[SPOTIFY_ID_CAP];
    tui_app_t app;

    w55_dirs("w55_nosave", base, sizeof(base), dir, sizeof(dir));

    /* A playlist that cannot be listed is a state of the run, not a list: no file. */
    v43_app_init(&app, 80U, 24U, false);
    tui_views_set_cache_dir(&app.views, dir);
    v43_ch(&app, 'p');
    CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 2U, false));
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_PLAYLISTS, 0U, id, sizeof(id));
    CHECK(v43_fail(&app, TUI_WEB_PLAYLIST_ITEMS, id, SPOTIFY_ERR_PROTOCOL, 403L, 0U, "forbidden"));
    CHECK(!platform_file_exists(dir));
    tui_app_free(&app);

    /* The playlist items are saved page by page like any other list, with their local files. */
    v43_app_init(&app, 80U, 24U, false);
    tui_views_set_cache_dir(&app.views, dir);
    v43_ch(&app, 'p');
    CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 2U, false));
    CHECK(v43_enter_none(&app));
    CHECK(v43_feed(&app, TUI_WEB_PLAYLIST_ITEMS, id, 0U, 4U, false));
    {
        web_cache_list_t l;

        CHECK(w55_load(dir, TUI_WEB_PLAYLIST_ITEMS, id, &l) && l.count == 4U);
        CHECK(l.items != NULL && ((const spotify_playlist_item_t *)l.items)[0].is_local && ((const spotify_playlist_item_t *)l.items)[0].id[0] == '\0');
        web_cache_list_free(&l);
    }
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

static void test_w55_reload_key(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char show[SPOTIFY_ID_CAP];
    char text[TUI_VIEWS_NOTICE_CAP];
    tui_app_t app;
    web_cache_list_t l;
    const tui_dataset_t *ds;
    const int64_t now_s = platform_unix_time_s();
    const int64_t old = now_s - 100000;

    w55_dirs("w55_reload", base, sizeof(base), dir, sizeof(dir));
    v43_id(TUI_WEB_SHOWS, 0U, show, sizeof(show));
    w55_save(dir, TUI_WEB_SHOW_EPISODES, show, old, false, 0U, 5U);

    /* E asks Spotify although the copy is good; the file keeps the old list until the new one is whole. */
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(app.views.outbox_count == 0U && w55_ds(&app, TUI_WEB_SHOW_EPISODES, show)->count == 5U);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(tui_views_nav(&app.views, TUI_SECTION_PODCASTS)->cur[1][TUI_FOCUS_RIGHT].selected == 2U);
    v43_ch(&app, 'e');
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show) >= 0 && app.views.outbox_count == 1U);
    ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
    CHECK(ds != NULL && ds->state == TUI_DS_LOADING && ds->count == 0U && ds->defer_save && !ds->stale);
    CHECK(tui_views_nav(&app.views, TUI_SECTION_PODCASTS)->cur[1][TUI_FOCUS_RIGHT].selected == 0U);

    /* E again while it loads does not send a second request. */
    v43_ch(&app, 'e');
    CHECK(app.views.outbox_count == 1U && app.toast[0] != '\0' && strstr(app.toast, "still loading") != NULL);

    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, show, 0U, 2U, true));
    CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, show, &l) && l.count == 5U && l.fetched_at == old); /* not yet */
    web_cache_list_free(&l);
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, show, 2U, 1U, false));
    ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
    CHECK(ds != NULL && ds->count == 3U && !ds->defer_save);
    CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, show, &l) && l.count == 3U && l.fetched_at >= now_s - 5);
    web_cache_list_free(&l);

    /* When Spotify cannot answer the reload the old copy is what is shown, and it stays on disk. */
    w55_save(dir, TUI_WEB_SHOW_EPISODES, show, old, false, 0U, 5U);
    v43_ch(&app, 'e');
    CHECK(v43_fail(&app, TUI_WEB_SHOW_EPISODES, show, SPOTIFY_ERR_PROTOCOL, 429L, 60U, "rate limited"));
    ds = w55_ds(&app, TUI_WEB_SHOW_EPISODES, show);
    CHECK(ds != NULL && ds->stale && ds->count == 5U);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "rate limited") != NULL);
    CHECK(strstr(text, "saved 27 h ago") != NULL);
    CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, show, &l) && l.count == 5U && l.fetched_at == old);
    web_cache_list_free(&l);

    /* A reload that stops half way (the app is closed) leaves the old copy. */
    v43_ch(&app, 'e');
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, show, 0U, 1U, true));
    CHECK(w55_load(dir, TUI_WEB_SHOW_EPISODES, show, &l) && l.count == 5U && l.fetched_at == old);
    web_cache_list_free(&l);

    /* At level 1 the lists are the library: only a message. */
    app.views.outbox_count = 0U;
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(tui_views_nav(&app.views, TUI_SECTION_PODCASTS)->level == 1U);
    v43_ch(&app, 'e');
    CHECK(app.views.outbox_count == 0U && strstr(app.toast, "Nothing to reload") != NULL);
    v43_ch(&app, 'r'); /* Radio: the same */
    v43_ch(&app, 'e');
    CHECK(app.views.outbox_count == 0U && strstr(app.toast, "Nothing to reload") != NULL);
    tui_app_free(&app);

    /* While the search box has the focus E is text; with results on screen it does nothing. */
    v43_app_init(&app, 80U, 24U, false);
    v43_ch(&app, 'f');
    v43_ch(&app, 'e');
    CHECK(strcmp(app.search.text, "e") == 0 && app.views.outbox_count == 0U);
    tui_app_free(&app);

    /* With search results on screen E leaves the library alone. */
    w55_open_show(&app, dir, show, sizeof(show));
    app.views.outbox_count = 0U;
    v44_search(&app, "daft punk");
    CHECK(app.views.outbox_count == 1U);
    v43_ch(&app, 'e');
    CHECK(app.views.outbox_count == 1U && v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show) < 0);
    tui_app_free(&app);

    /* A playlist whose items cannot be listed has nothing to reload. */
    v43_app_init(&app, 80U, 24U, false);
    v43_ch(&app, 'p');
    CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 3U, false)); /* the third one is restricted */
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app));
    v43_ch(&app, 'e');
    CHECK(app.views.outbox_count == 0U && strstr(app.toast, "cannot be listed") != NULL);
    tui_app_free(&app);

    /* ... nor one that turned out not to be readable while the screen was open (HTTP 403). */
    {
        char pid[SPOTIFY_ID_CAP];

        v43_app_init(&app, 80U, 24U, false);
        v43_ch(&app, 'p');
        CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 3U, false));
        CHECK(v43_enter_none(&app)); /* the first playlist is readable as far as the library knows */
        v43_id(TUI_WEB_PLAYLISTS, 0U, pid, sizeof(pid));
        CHECK(v43_fail(&app, TUI_WEB_PLAYLIST_ITEMS, pid, SPOTIFY_ERR_PROTOCOL, 403L, 0U, "forbidden"));
        v43_ch(&app, 'e');
        CHECK(app.views.outbox_count == 0U && strstr(app.toast, "cannot be listed") != NULL);
        tui_app_free(&app);
    }

    /* It also works with no cache directory (nothing on disk to protect). */
    v43_app_init(&app, 80U, 24U, false);
    v43_ch(&app, 'c');
    CHECK(v43_feed(&app, TUI_WEB_SHOWS, "", 0U, 3U, false));
    CHECK(v43_enter_none(&app));
    CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, show, 0U, 2U, false));
    v43_ch(&app, 'e');
    CHECK(v43_find(&app.views, TUI_WEB_SHOW_EPISODES, show) >= 0);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

static void run_iteration_5_5_tests(void)
{
    test_w55_codec();
    test_w55_refuses_bad_files();
    test_w55_disk();
    test_w55_views_cycle();
    test_w55_ttl();
    test_w55_stale_copy();
    test_w55_albums();
    test_w55_not_saved();
    test_w55_reload_key();
    test_w55_search_opens_a_copy();
}

/* ------------------------------------------------------------------------------------------------------------
 * Iteration 5.6: the lists are saved page by page, every page's `total` is checked against the first one.
 * ------------------------------------------------------------------------------------------------------------ */

/** w55_save() with every field of the file chosen. */
static void x56_save(const char *dir, tui_web_kind_t kind, const char *id, int64_t fetched, bool has_next, uint32_t next, unsigned n,
                     uint32_t total, bool complete)
{
    const size_t elem = tui_web_item_size(kind);
    unsigned char *items = (unsigned char *)calloc((n > 0U) ? n : 1U, elem);
    web_cache_list_t list;
    unsigned i;

    CHECK(items != NULL);
    if (items == NULL) {
        return;
    }
    for (i = 0U; i < n; ++i) {
        v43_item(kind, items + (size_t)i * elem, i);
    }
    memset(&list, 0, sizeof(list));
    list.fetched_at = fetched;
    list.has_next = has_next;
    list.next_offset = next;
    list.total = total;
    list.complete = complete;
    list.items = items;
    list.count = n;
    CHECK(web_cache_save(dir, kind, id, &list, NULL, 0U) == SPOTIFY_OK);
    free(items);
}

/** The file of the episodes of `show` in `dir`. */
static void x56_path(const char *dir, const char *show, char *path, size_t cap)
{
    CHECK(snprintf(path, cap, "%s/episodes_%s.json", dir, show) > 0);
}

static void test_x56_codec(void)
{
    const tui_web_kind_t a = TUI_WEB_ARTIST_ALBUMS;
    spotify_episode_t one;
    web_cache_list_t l;

    /* The two members that make a file trustworthy are required. */
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"complete\":true,\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"total\":0,\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"items\":[]}")); /* a file of 5.5 */
    CHECK(w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"total\":0,\"complete\":true,\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"total\":\"7\",\"complete\":true,\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"total\":-1,\"complete\":true,\"items\":[]}"));
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"total\":7,\"complete\":1,\"items\":[]}"));

    /* A list is either whole or has a next page, never both. */
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"series\":\"own\",\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}"));
    CHECK(!w55_parse(TUI_WEB_SHOW_EPISODES, W55_HEAD("episodes") "\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}"));
    CHECK(w55_parse(TUI_WEB_SHOW_EPISODES, W55_PART("episodes") "\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}"));
    /* A partial list must say where it goes on, and that place must follow its items and be inside the total. */
    CHECK(w55_parse(a, W55_PART("albums") "\"series\":\"own\",\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}"));
    CHECK(w55_parse(a, W55_PART("albums") "\"series\":\"own\",\"has_next\":true,\"next_offset\":99,\"items\":[{\"id\":\"AA\"}]}")); /* items were skipped */
    CHECK(!w55_parse(a, W55_PART("albums") "\"series\":\"own\",\"has_next\":true,\"next_offset\":100,\"items\":[{\"id\":\"AA\"}]}")); /* the total */
    CHECK(!w55_parse(a, W55_PART("albums") "\"series\":\"own\",\"has_next\":true,\"next_offset\":0,\"items\":[{\"id\":\"AA\"}]}"));   /* would repeat */
    CHECK(!w55_parse(a, W55_PART("albums") "\"series\":\"own\",\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"},{\"id\":\"BB\"}]}"));
    CHECK(!w55_parse(a, W55_PART("albums") "\"series\":\"own\",\"has_next\":true,\"next_offset\":5,\"items\":[]}")); /* would skip the first ones */
    CHECK(!w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"total\":0,\"complete\":false,"
                        "\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}"));

    /* The albums of an artist say which of the two series a partial list stopped in. */
    CHECK(!w55_parse(a, W55_PART("albums") "\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}")); /* no series */
    CHECK(!w55_parse(a, W55_PART("albums") "\"series\":\"third\",\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}"));
    CHECK(!w55_parse(a, W55_PART("albums") "\"series\":7,\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}"));
    CHECK(!w55_parse(a, W55_PART("albums") "\"series\":\"own\",\"has_next\":true,\"next_offset\":1,"
                        "\"items\":[{\"id\":\"AA\",\"appears_on\":true}]}")); /* nothing "appears on" in the first series */
    CHECK(w55_parse(a, W55_PART("albums") "\"series\":\"appears_on\",\"appears_total\":50,\"has_next\":true,\"next_offset\":1,"
                       "\"items\":[{\"id\":\"AA\"},{\"id\":\"BB\",\"appears_on\":true}]}"));
    CHECK(!w55_parse(a, W55_PART("albums") "\"series\":\"appears_on\",\"appears_total\":50,\"has_next\":true,\"next_offset\":0,"
                        "\"items\":[{\"id\":\"AA\"},{\"id\":\"BB\",\"appears_on\":true}]}")); /* would repeat the one it has */
    CHECK(!w55_parse(a, W55_PART("albums") "\"series\":\"appears_on\",\"appears_total\":50,\"has_next\":true,\"next_offset\":50,"
                        "\"items\":[{\"id\":\"AA\"},{\"id\":\"BB\",\"appears_on\":true}]}")); /* the total of that series */
    CHECK(w55_parse(a, W55_PART("albums") "\"series\":\"appears_on\",\"has_next\":true,\"next_offset\":0,\"items\":[{\"id\":\"AA\"}]}"));
    CHECK(!w55_parse(a, W55_PART("albums") "\"series\":\"appears_on\",\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}"));
    CHECK(w55_parse(a, "{\"version\":1,\"kind\":\"albums\",\"id\":\"" W55_LIST "\",\"fetched_at\":1000,\"total\":0,\"complete\":false,"
                       "\"series\":\"appears_on\",\"appears_total\":5,\"has_next\":true,\"next_offset\":1,"
                       "\"items\":[{\"id\":\"BB\",\"appears_on\":true}]}")); /* an artist with no album of its own */
    CHECK(!w55_parse(a, W55_HEAD("albums") "\"appears_total\":\"x\",\"items\":[]}"));
    CHECK(w55_parse(a, W55_HEAD("albums") "\"series\":\"own\",\"items\":[]}")); /* only means something while partial: ignored */
    CHECK(w55_parse(TUI_WEB_SHOW_EPISODES, W55_PART("episodes") "\"series\":\"own\",\"has_next\":true,\"next_offset\":1,\"items\":[{\"id\":\"AA\"}]}"));

    /* What is written must be readable back: the same rules apply when saving. */
    memset(&one, 0, sizeof(one));
    v43_item(TUI_WEB_SHOW_EPISODES, &one, 0U);
    memset(&l, 0, sizeof(l));
    l.fetched_at = 5;
    l.items = &one;
    l.count = 1U;
    l.total = 1U;
    l.complete = true;
    {
        char *json = web_cache_to_json(TUI_WEB_SHOW_EPISODES, W55_LIST, &l, NULL);

        CHECK(json != NULL && strstr(json, "\"total\":1") != NULL && strstr(json, "\"complete\":true") != NULL);
        free(json);
    }
    l.has_next = true;
    l.next_offset = 1U;
    CHECK(web_cache_to_json(TUI_WEB_SHOW_EPISODES, W55_LIST, &l, NULL) == NULL); /* complete and a next page */
    l.complete = false;
    l.total = 0U;
    CHECK(web_cache_to_json(TUI_WEB_SHOW_EPISODES, W55_LIST, &l, NULL) == NULL); /* a next page and no total */
    l.total = 9U;
    {
        char *json = web_cache_to_json(TUI_WEB_SHOW_EPISODES, W55_LIST, &l, NULL);

        CHECK(json != NULL && strstr(json, "\"complete\":false") != NULL && strstr(json, "series") == NULL &&
              strstr(json, "appears_total") == NULL);
        free(json);
    }
    l.series = WEB_CACHE_SERIES_OWN;
    CHECK(web_cache_to_json(TUI_WEB_SHOW_EPISODES, W55_LIST, &l, NULL) == NULL); /* a series is for the albums only */
    l.series = WEB_CACHE_SERIES_NONE;
    l.appears_total = 1U;
    CHECK(web_cache_to_json(TUI_WEB_SHOW_EPISODES, W55_LIST, &l, NULL) == NULL);
    {
        spotify_album_t album;
        web_cache_list_t al;
        char *json;

        memset(&album, 0, sizeof(album));
        v43_item(TUI_WEB_ARTIST_ALBUMS, &album, 0U);
        memset(&al, 0, sizeof(al));
        al.fetched_at = 5;
        al.items = &album;
        al.count = 1U;
        al.total = 3U;
        al.has_next = true;
        al.next_offset = 1U;
        CHECK(web_cache_to_json(TUI_WEB_ARTIST_ALBUMS, W55_LIST, &al, NULL) == NULL); /* partial albums say their series */
        al.series = WEB_CACHE_SERIES_OWN;
        json = web_cache_to_json(TUI_WEB_ARTIST_ALBUMS, W55_LIST, &al, NULL);
        CHECK(json != NULL && strstr(json, "\"series\":\"own\"") != NULL && strstr(json, "\"appears_total\":0") != NULL);
        free(json);
        al.has_next = false;
        al.complete = true;
        CHECK(web_cache_to_json(TUI_WEB_ARTIST_ALBUMS, W55_LIST, &al, NULL) == NULL); /* a whole list has no series */
        al.series = WEB_CACHE_SERIES_NONE;
        al.appears_total = 7U;
        json = web_cache_to_json(TUI_WEB_ARTIST_ALBUMS, W55_LIST, &al, NULL);
        CHECK(json != NULL && strstr(json, "\"appears_total\":7") != NULL && strstr(json, "series") == NULL);
        free(json);
    }
}

static void test_x56_flags_of_saved_lists(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char path[SPOTIC_PATH_CAP];
    char show[SPOTIFY_ID_CAP];
    tui_app_t app;
    web_cache_list_t l;
    const tui_dataset_t *ds;
    const tui_web_kind_t kind = TUI_WEB_SHOW_EPISODES;

    w55_dirs("x56_flags", base, sizeof(base), dir, sizeof(dir));

    /* Page by page: partial with the total of the first page, then whole. */
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_feed(&app, kind, show, 0U, 3U, true));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->has_total && ds->total == V43_DEFAULT_TOTAL && !ds->truncated && ds->restarts == 0U);
    CHECK(w55_load(dir, kind, show, &l) && l.count == 3U && l.has_next && !l.complete && l.total == V43_DEFAULT_TOTAL &&
          l.next_offset == 3U);
    web_cache_list_free(&l);
    CHECK(v43_feed(&app, kind, show, 3U, 2U, false));
    CHECK(w55_load(dir, kind, show, &l) && l.count == 5U && !l.has_next && l.complete && l.total == V43_DEFAULT_TOTAL);
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* The cap: Spotify has more than the 2000 taken, so the file is final and never complete. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_flags", base, sizeof(base), dir, sizeof(dir));
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_feed(&app, kind, show, 0U, TUI_LIST_MAX_ITEMS, true));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->count == TUI_LIST_MAX_ITEMS && !ds->has_next && ds->truncated);
    CHECK(w55_load(dir, kind, show, &l) && l.count == TUI_LIST_MAX_ITEMS && !l.has_next && !l.complete);
    web_cache_list_free(&l);
    tui_app_free(&app);
    w55_open_show(&app, dir, show, sizeof(show)); /* next run: shown as it is, nothing more is asked */
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->state == TUI_DS_READY && ds->count == TUI_LIST_MAX_ITEMS && !ds->has_next && ds->truncated &&
          app.views.outbox_count == 0U);
    tui_app_free(&app);

    /* An empty page that Spotify says is not the last one ends the list, which is then not complete either. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_flags", base, sizeof(base), dir, sizeof(dir));
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_feed(&app, kind, show, 0U, 2U, true));
    CHECK(v43_feed(&app, kind, show, 2U, 0U, true));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && !ds->has_next && ds->truncated && ds->count == 2U);
    CHECK(w55_load(dir, kind, show, &l) && l.count == 2U && !l.has_next && !l.complete);
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* Without Spotify's total a half list could not be checked later: only the whole list is kept. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_flags", base, sizeof(base), dir, sizeof(dir));
    g_v43_has_total = false;
    w55_open_show(&app, dir, show, sizeof(show));
    x56_path(dir, show, path, sizeof(path));
    CHECK(v43_feed(&app, kind, show, 0U, 2U, true));
    CHECK(!platform_file_exists(path));
    CHECK(v43_feed(&app, kind, show, 2U, 2U, false));
    CHECK(w55_load(dir, kind, show, &l) && l.count == 4U && l.complete && l.total == 4U);
    web_cache_list_free(&l);
    tui_app_free(&app);
    g_v43_has_total = true;

    /* A file of the previous version (no total, no complete) is a damaged file: the list is asked again. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_flags", base, sizeof(base), dir, sizeof(dir));
    v43_id(TUI_WEB_SHOWS, 0U, show, sizeof(show));
    CHECK(platform_ensure_dir(dir) == 0);
    x56_path(dir, show, path, sizeof(path));
    {
        char json[512];

        (void)snprintf(json, sizeof(json),
                       "{\"version\":1,\"kind\":\"episodes\",\"id\":\"%s\",\"fetched_at\":%lld,\"has_next\":false,\"next_offset\":0,"
                       "\"items\":[]}",
                       show, (long long)platform_unix_time_s());
        CHECK(write_file(path, json));
    }
    w55_open_show(&app, dir, show, sizeof(show));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->state == TUI_DS_LOADING && v43_find(&app.views, kind, show) >= 0);
    CHECK(v43_feed(&app, kind, show, 0U, 2U, false));
    CHECK(w55_load(dir, kind, show, &l) && l.count == 2U && l.complete);
    web_cache_list_free(&l);
    tui_app_free(&app);
}

static void test_x56_total_changed(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char show[SPOTIFY_ID_CAP];
    char text[TUI_VIEWS_NOTICE_CAP];
    tui_app_t app;
    web_cache_list_t l;
    const tui_dataset_t *ds;
    const tui_web_kind_t kind = TUI_WEB_SHOW_EPISODES;

    w55_dirs("x56_changed", base, sizeof(base), dir, sizeof(dir));

    /* A page whose total is not the one of the first page: what is here is dropped and asked again from zero. */
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_feed(&app, kind, show, 0U, 2U, true));
    g_v43_total = V43_DEFAULT_TOTAL + 5U;
    CHECK(v43_feed(&app, kind, show, 2U, 2U, true));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->count == 0U && ds->state == TUI_DS_LOADING && ds->restarts == 1U && !ds->has_total && !ds->has_next);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 0U && ds->inflight_id == app.views.outbox[0].request_id);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "changed on Spotify") != NULL);
    CHECK(w55_load(dir, kind, show, &l) && l.count == 2U && l.total == V43_DEFAULT_TOTAL); /* the file waits for the first new page */
    web_cache_list_free(&l);
    CHECK(v43_feed(&app, kind, show, 0U, 2U, true)); /* the new first page sets the new base */
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->count == 2U && ds->total == V43_DEFAULT_TOTAL + 5U && ds->has_total && ds->restarts == 1U);
    CHECK(w55_load(dir, kind, show, &l) && l.count == 2U && l.total == V43_DEFAULT_TOTAL + 5U);
    web_cache_list_free(&l);
    CHECK(v43_feed(&app, kind, show, 2U, 3U, false)); /* and the rest agrees with it */
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->count == 5U && ds->state == TUI_DS_READY && !ds->has_next && app.views.outbox_count == 0U);
    CHECK(w55_load(dir, kind, show, &l) && l.count == 5U && l.complete);
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* Two restarts at most: the third change is an error that says why, and nothing is shown. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_changed", base, sizeof(base), dir, sizeof(dir));
    w55_open_show(&app, dir, show, sizeof(show));
    g_v43_total = 100U;
    CHECK(v43_feed(&app, kind, show, 0U, 2U, true));
    g_v43_total = 101U;
    CHECK(v43_feed(&app, kind, show, 2U, 2U, true)); /* restart 1 */
    CHECK(v43_feed(&app, kind, show, 0U, 2U, true));
    g_v43_total = 102U;
    CHECK(v43_feed(&app, kind, show, 2U, 2U, true)); /* restart 2 */
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->restarts == 2U && ds->state == TUI_DS_LOADING && app.views.outbox_count == 1U);
    CHECK(v43_feed(&app, kind, show, 0U, 2U, true));
    g_v43_total = 103U;
    CHECK(v43_feed(&app, kind, show, 2U, 2U, true)); /* no third restart */
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->state == TUI_DS_ERROR && ds->count == 0U && !ds->has_next && app.views.outbox_count == 0U);
    CHECK(ds != NULL && strstr(ds->error, "kept changing") != NULL);
    CHECK(w55_load(dir, kind, show, &l) && !l.complete && l.total == 102U); /* what was saved is left as it is */
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* The same check on a list resumed from disk: the first page after the resume is compared with the file. */
    g_v43_total = 0U;
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_changed", base, sizeof(base), dir, sizeof(dir));
    v43_id(TUI_WEB_SHOWS, 0U, show, sizeof(show));
    w55_save(dir, kind, show, platform_unix_time_s() - 100, true, 3U, 3U);
    w55_open_show(&app, dir, show, sizeof(show));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->state == TUI_DS_READY && ds->count == 3U && ds->has_next && ds->has_total && ds->total == V43_DEFAULT_TOTAL);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 3U);
    g_v43_total = V43_DEFAULT_TOTAL - 1U;
    CHECK(v43_feed(&app, kind, show, 3U, 2U, false));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->count == 0U && ds->state == TUI_DS_LOADING && ds->restarts == 1U);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 0U);
    g_v43_total = 0U;
    tui_app_free(&app);

    /* ... and one that agrees goes on from where it stopped, with the date of its first page. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_changed", base, sizeof(base), dir, sizeof(dir));
    w55_save(dir, kind, show, platform_unix_time_s() - 100, true, 3U, 3U);
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_feed(&app, kind, show, 3U, 2U, false));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->count == 5U && ds->restarts == 0U && !ds->has_next);
    CHECK(w55_load(dir, kind, show, &l) && l.count == 5U && l.complete && l.fetched_at <= platform_unix_time_s() - 99);
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* A page that does not say its total (the parser then makes one up) is not compared with the first page's, and a
     * first page that did not say it leaves nothing to compare with. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_changed", base, sizeof(base), dir, sizeof(dir));
    v43_id(TUI_WEB_SHOWS, 0U, show, sizeof(show));
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_feed(&app, kind, show, 0U, 2U, true));
    g_v43_has_total = false;
    g_v43_total = 7U;
    CHECK(v43_feed(&app, kind, show, 2U, 2U, true));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->count == 4U && ds->restarts == 0U && ds->has_next);
    g_v43_has_total = true;
    g_v43_total = 0U;
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_changed", base, sizeof(base), dir, sizeof(dir));
    w55_open_show(&app, dir, show, sizeof(show));
    g_v43_has_total = false;
    CHECK(v43_feed(&app, kind, show, 0U, 2U, true));
    g_v43_has_total = true;
    g_v43_total = 7U;
    CHECK(v43_feed(&app, kind, show, 2U, 2U, true));
    g_v43_total = 0U;
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->count == 4U && ds->restarts == 0U && !ds->has_total);
    tui_app_free(&app);

    /* E: a list that changes under a forced reload leaves the old file alone until the new one is whole. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_changed", base, sizeof(base), dir, sizeof(dir));
    {
        const int64_t old = platform_unix_time_s() - 100000;

        x56_save(dir, kind, show, old, false, 0U, 5U, 5U, true);
        w55_open_show(&app, dir, show, sizeof(show));
        v43_ch(&app, 'e');
        CHECK(v43_feed(&app, kind, show, 0U, 2U, true));
        g_v43_total = 77U;
        CHECK(v43_feed(&app, kind, show, 2U, 2U, true));
        ds = w55_ds(&app, kind, show);
        CHECK(ds != NULL && ds->restarts == 1U && ds->defer_save && ds->state == TUI_DS_LOADING);
        CHECK(w55_load(dir, kind, show, &l) && l.count == 5U && l.fetched_at == old && l.complete);
        web_cache_list_free(&l);
        g_v43_total = 0U;
        tui_app_free(&app);
    }
}

static void test_x56_incomplete_copies_are_not_shown(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char show[SPOTIFY_ID_CAP];
    tui_app_t app;
    web_cache_list_t l;
    const tui_dataset_t *ds;
    const tui_web_kind_t kind = TUI_WEB_SHOW_EPISODES;
    const int64_t expired = platform_unix_time_s() - (int64_t)WEB_CACHE_TTL_S - 3600;

    w55_dirs("x56_stale", base, sizeof(base), dir, sizeof(dir));
    v43_id(TUI_WEB_SHOWS, 0U, show, sizeof(show));

    /* An expired half list is not resumed and, when Spotify cannot answer, not shown either: the panel says why. */
    x56_save(dir, kind, show, expired, true, 3U, 3U, 50U, false);
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_find(&app.views, kind, show) >= 0);
    CHECK(v43_fail(&app, kind, show, SPOTIFY_ERR_PROTOCOL, 429L, 60U, "Spotify rate limit reached."));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->state == TUI_DS_ERROR && ds->count == 0U && !ds->stale);
    CHECK(ds != NULL && strstr(ds->error, "rate limit") != NULL && strstr(ds->error, "incomplete") != NULL);
    CHECK(w55_load(dir, kind, show, &l) && l.has_next && l.count == 3U); /* the copy stays for the next download */
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* A list that was cut short (the cap) is final: it is what is shown, like any whole copy. */
    x56_save(dir, kind, show, expired, false, 0U, 4U, 3000U, false);
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_fail(&app, kind, show, SPOTIFY_ERR_PROTOCOL, 429L, 60U, "Spotify rate limit reached."));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && ds->stale && ds->count == 4U && !ds->has_next && ds->truncated);
    tui_app_free(&app);

    /* Nothing about a partial copy changes the error when the first page of a list without a copy fails. */
    (void)platform_remove_dir_recursive(dir);
    w55_open_show(&app, dir, show, sizeof(show));
    CHECK(v43_fail(&app, kind, show, SPOTIFY_ERR_NETWORK, 0L, 0U, "no network"));
    ds = w55_ds(&app, kind, show);
    CHECK(ds != NULL && strcmp(ds->error, "no network") == 0);
    tui_app_free(&app);
}

/* ------------------------------------------------ Iteration 5.6: the albums of an artist, in two series */

/** Albums of the list in `l` that the artist only appears on. */
static size_t x56_appears(const web_cache_list_t *l)
{
    const spotify_album_t *a = (const spotify_album_t *)l->items;
    size_t n = 0U;
    size_t i;

    for (i = 0U; i < l->count; ++i) {
        n += a[i].appears_on ? 1U : 0U;
    }
    return n;
}

static void test_x56_albums_saved_and_resumed(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char artist[SPOTIFY_ID_CAP];
    tui_app_t app;
    web_cache_list_t l;
    const tui_dataset_t *ds;
    const tui_web_kind_t k = TUI_WEB_ARTIST_ALBUMS;

    w55_dirs("x56_albums", base, sizeof(base), dir, sizeof(dir));

    /* The own series, page by page: the pages are staged (nothing is shown) and every one is kept on disk. */
    w55_open_artist(&app, dir, artist, sizeof(artist));
    g_v43_total = 5U;
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->stage_count == 2U && ds->count == 0U && ds->series == SPOTIFY_ALBUM_GROUPS_OWN && ds->has_total && ds->total == 5U);
    CHECK(w55_load(dir, k, artist, &l) && l.count == 2U && l.has_next && l.series == WEB_CACHE_SERIES_OWN && l.next_offset == 2U &&
          l.total == 5U && !l.complete && l.appears_total == 0U);
    web_cache_list_free(&l);
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    CHECK(w55_load(dir, k, artist, &l) && l.count == 4U && l.has_next && l.next_offset == 4U);
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* Next run: it goes on from the fourth album, with what it has, and asks for the page that follows. */
    w55_open_artist(&app, dir, artist, sizeof(artist));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->stage_count == 4U && ds->count == 0U && ds->series == SPOTIFY_ALBUM_GROUPS_OWN && ds->state == TUI_DS_LOADING);
    CHECK(ds != NULL && ds->has_total && ds->total == 5U && ds->restarts == 0U);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 4U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_OWN);
    CHECK(v43_feed(&app, k, artist, 4U, 1U, false));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 5U && ds->stage_count == 0U && ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON && ds->state == TUI_DS_READY);
    CHECK(ds != NULL && ds->own_has_total && ds->own_total == 5U);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 0U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    /* the own albums, sorted, are on disk while the second series is not asked yet */
    CHECK(w55_load(dir, k, artist, &l) && l.count == 5U && l.has_next && l.series == WEB_CACHE_SERIES_APPEARS_ON && l.next_offset == 0U &&
          l.appears_total == 0U && l.total == 5U && x56_appears(&l) == 0U);
    web_cache_list_free(&l);
    g_v43_total = 3U; /* the total of the second series is its own */
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    CHECK(w55_load(dir, k, artist, &l) && l.count == 7U && l.has_next && l.series == WEB_CACHE_SERIES_APPEARS_ON && l.next_offset == 2U &&
          l.appears_total == 3U && l.total == 5U && x56_appears(&l) == 2U);
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* ... and it goes on in the second series too: the own albums are shown at once, the others are staged. */
    w55_open_artist(&app, dir, artist, sizeof(artist));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 5U && ds->stage_count == 2U && ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON && ds->state == TUI_DS_READY);
    CHECK(ds != NULL && ds->has_total && ds->total == 3U && ds->own_total == 5U);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 2U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    CHECK(v43_feed(&app, k, artist, 2U, 1U, false));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 8U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL && ds->state == TUI_DS_READY && !ds->truncated);
    CHECK(ds != NULL && s53_list(ds)[5].appears_on && s53_list(ds)[7].appears_on && !s53_list(ds)[4].appears_on);
    CHECK(w55_load(dir, k, artist, &l) && l.count == 8U && !l.has_next && l.complete && l.series == WEB_CACHE_SERIES_NONE &&
          l.total == 5U && l.appears_total == 3U && x56_appears(&l) == 3U);
    web_cache_list_free(&l);
    tui_app_free(&app);

    /* A whole list is used as it is: nothing is asked. */
    w55_open_artist(&app, dir, artist, sizeof(artist));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 8U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL && app.views.outbox_count == 0U);
    tui_app_free(&app);
    g_v43_total = 0U;

    /* A series that Spotify cuts short (an empty page that says there is more) makes the list final but not complete. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_albums", base, sizeof(base), dir, sizeof(dir));
    w55_open_artist(&app, dir, artist, sizeof(artist));
    g_v43_total = 9U;
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    CHECK(v43_feed(&app, k, artist, 2U, 0U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->truncated && ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON && ds->count == 2U);
    CHECK(v43_feed(&app, k, artist, 0U, 1U, false));
    CHECK(w55_load(dir, k, artist, &l) && l.count == 3U && !l.has_next && !l.complete && l.series == WEB_CACHE_SERIES_NONE);
    web_cache_list_free(&l);
    tui_app_free(&app);
    g_v43_total = 0U;

    /* An expired half list is neither resumed nor shown when Spotify says no: the panel says why. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_albums", base, sizeof(base), dir, sizeof(dir));
    w55_open_artist(&app, dir, artist, sizeof(artist));
    tui_app_free(&app);
    w55_save(dir, k, artist, platform_unix_time_s() - (int64_t)WEB_CACHE_TTL_S - 3600, true, 5U, 3U);
    w55_open_artist(&app, dir, artist, sizeof(artist));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->stage_count == 0U && ds->state == TUI_DS_LOADING && app.views.outbox_count == 1U && app.views.outbox[0].offset == 0U);
    CHECK(v43_fail(&app, k, artist, SPOTIFY_ERR_PROTOCOL, 429L, 60U, "Spotify rate limit reached."));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->state == TUI_DS_ERROR && ds->count == 0U && !ds->stale);
    CHECK(ds != NULL && strstr(ds->error, "rate limit") != NULL && strstr(ds->error, "incomplete") != NULL);
    tui_app_free(&app);
}

static void test_x56_albums_total_changed(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char artist[SPOTIFY_ID_CAP];
    char text[TUI_VIEWS_NOTICE_CAP];
    tui_app_t app;
    const tui_dataset_t *ds;
    const tui_web_kind_t k = TUI_WEB_ARTIST_ALBUMS;

    w55_dirs("x56_albums_changed", base, sizeof(base), dir, sizeof(dir));

    /* The own series: a page with another total starts the series again; the third time is an error. */
    w55_open_artist(&app, dir, artist, sizeof(artist));
    g_v43_total = 5U;
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    g_v43_total = 6U;
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->stage_count == 0U && ds->restarts == 1U && ds->state == TUI_DS_LOADING && !ds->has_total);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 0U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_OWN);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "changed on Spotify") != NULL);
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    g_v43_total = 7U;
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->restarts == 2U && ds->stage_count == 0U && app.views.outbox_count == 1U);
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    g_v43_total = 8U;
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->state == TUI_DS_ERROR && ds->stage_count == 0U && ds->count == 0U && app.views.outbox_count == 0U);
    CHECK(ds != NULL && strstr(ds->error, "kept changing") != NULL);
    v43_tap(&app, TUI_KEY_ESC); /* Esc and Enter ask again, and the list may start over twice once more */
    CHECK(v43_enter_none(&app));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->restarts == 0U && ds->state == TUI_DS_LOADING && app.views.outbox_count == 1U && app.views.outbox[0].offset == 0U);
    tui_app_free(&app);

    /* A page that fails after some were staged: the panel offers to go on from them, and the file is not "the saved copy". */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_albums_changed", base, sizeof(base), dir, sizeof(dir));
    w55_open_artist(&app, dir, artist, sizeof(artist));
    g_v43_total = 5U;
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    CHECK(v43_fail(&app, k, artist, SPOTIFY_ERR_NETWORK, 0L, 0U, "no network"));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->state == TUI_DS_ERROR && ds->stage_count == 2U && !ds->stale && strcmp(ds->error, "no network") == 0);
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(v43_enter_none(&app));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->state == TUI_DS_LOADING && ds->stage_count == 2U && app.views.outbox_count == 1U && app.views.outbox[0].offset == 2U);
    tui_app_free(&app);

    /* The second series starts again alone: the own albums stay, and after the third time they are the list. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_albums_changed", base, sizeof(base), dir, sizeof(dir));
    w55_open_artist(&app, dir, artist, sizeof(artist));
    g_v43_total = 3U;
    CHECK(v43_feed(&app, k, artist, 0U, 3U, false));
    g_v43_total = 4U;
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    g_v43_total = 5U;
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 3U && ds->stage_count == 0U && ds->restarts == 1U && ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 0U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    g_v43_total = 6U;
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->restarts == 2U && ds->count == 3U && app.views.outbox_count == 1U);
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    g_v43_total = 7U;
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 3U && ds->stage_count == 0U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL && ds->state == TUI_DS_READY);
    CHECK(app.views.outbox_count == 0U);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "kept changing") != NULL);
    tui_app_free(&app);
    g_v43_total = 0U;
}

static void test_x56_albums_reload(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char artist[SPOTIFY_ID_CAP];
    char text[TUI_VIEWS_NOTICE_CAP];
    tui_app_t app;
    tui_screen_t scr;
    web_cache_list_t l;
    const tui_dataset_t *ds;
    const tui_web_kind_t k = TUI_WEB_ARTIST_ALBUMS;
    int64_t old_date;

    w55_dirs("x56_albums_reload", base, sizeof(base), dir, sizeof(dir));
    v43_id(TUI_WEB_ARTISTS, 0U, artist, sizeof(artist));
    old_date = platform_unix_time_s() - 3600;
    w55_save(dir, k, artist, old_date, false, 0U, 5U); /* a whole list, an hour old: what the screen shows */
    w55_open_artist(&app, dir, artist, sizeof(artist));
    CHECK(tui_screen_init(&scr, 100U, 30U) == 0);
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == 5U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL && app.views.outbox_count == 0U);

    /* E: the list on screen stays, the new one is staged (both series) and the file is not touched meanwhile. */
    v43_ch(&app, 'e');
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->reloading && ds->count == 5U && ds->state == TUI_DS_READY && ds->defer_save && ds->loading_more);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 0U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_OWN);
    tui_render(&app, &scr, 1000U);
    CHECK(any_row_has(&scr, "Reloading...") && !any_row_has(&scr, "Loading"));
    CHECK(any_row_has(&scr, "Album 0")); /* the old list is still there */
    CHECK(v43_feed(&app, k, artist, 100U, 4U, false));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->reloading && ds->count == 5U && ds->stage_count == 4U && ds->stage_own == 4U &&
          ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    tui_render(&app, &scr, 1000U);
    CHECK(any_row_has(&scr, "Reloading... 4"));
    CHECK(w55_load(dir, k, artist, &l) && l.count == 5U && l.fetched_at == old_date && l.complete);
    web_cache_list_free(&l);
    CHECK(v43_feed(&app, k, artist, 0U, 2U, false));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && !ds->reloading && ds->count == 6U && ds->stage_count == 0U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL &&
          !ds->defer_save && !ds->stale && ds->aged_ms == 0U);
    CHECK(ds != NULL && s53_list(ds)[4].appears_on && s53_list(ds)[5].appears_on && !s53_list(ds)[3].appears_on); /* one sort, both series */
    CHECK(w55_load(dir, k, artist, &l) && l.count == 6U && l.complete && !l.has_next && l.appears_total == 10000U);
    CHECK(l.fetched_at >= platform_unix_time_s() - 5); /* dated by the first page of the new list, not of the old one */
    web_cache_list_free(&l);

    /* A reload that fails leaves the list as it was, with the reason. */
    v43_ch(&app, 'e');
    CHECK(v43_fail(&app, k, artist, SPOTIFY_ERR_PROTOCOL, 429L, 60U, "Spotify rate limit reached."));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && !ds->reloading && ds->count == 6U && ds->state == TUI_DS_READY && !ds->defer_save && ds->stage_count == 0U);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "not reloaded") != NULL && strstr(text, "rate limit") != NULL);
    CHECK(w55_load(dir, k, artist, &l) && l.count == 6U && l.complete);
    web_cache_list_free(&l);
    tui_render(&app, &scr, 1000U);
    CHECK(!any_row_has(&scr, "Reloading") && any_row_has(&scr, "Album 100"));

    /* ... also when it is the second series that fails. */
    v43_ch(&app, 'e');
    CHECK(v43_feed(&app, k, artist, 100U, 2U, false));
    CHECK(v43_fail(&app, k, artist, SPOTIFY_ERR_NETWORK, 0L, 0U, "no network"));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && !ds->reloading && ds->count == 6U && ds->stage_count == 0U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "no network") != NULL);

    /* ... and when the list keeps changing under it. */
    v43_ch(&app, 'e');
    g_v43_total = 5U;
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    g_v43_total = 6U;
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    g_v43_total = 7U;
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    g_v43_total = 8U;
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && !ds->reloading && ds->count == 6U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL && app.views.outbox_count == 0U);
    CHECK(tui_views_take_notice(&app.views, text, sizeof(text)) && strstr(text, "kept changing") != NULL);
    g_v43_total = 0U;
    CHECK(w55_load(dir, k, artist, &l) && l.count == 6U && l.complete); /* the list of the first reload */
    web_cache_list_free(&l);

    /* The second series of a reload starts again alone and keeps the first one that is staged. */
    v43_ch(&app, 'e');
    g_v43_total = 4U;
    CHECK(v43_feed(&app, k, artist, 0U, 3U, false));
    g_v43_total = 5U;
    CHECK(v43_feed(&app, k, artist, 0U, 2U, true));
    g_v43_total = 6U;
    CHECK(v43_feed(&app, k, artist, 2U, 2U, true));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->reloading && ds->stage_count == 3U && ds->stage_own == 3U && ds->restarts == 1U &&
          ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON && ds->count == 6U);
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].offset == 0U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    CHECK(v43_feed(&app, k, artist, 0U, 2U, false));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && !ds->reloading && ds->count == 5U && ds->series == SPOTIFY_ALBUM_GROUPS_ALL); /* 3 own and 2 more */
    g_v43_total = 0U;

    tui_screen_free(&scr);
    tui_app_free(&app);
}

static void test_x56_albums_reload_of_a_stale_copy(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char artist[SPOTIFY_ID_CAP];
    tui_app_t app;
    const tui_dataset_t *ds;
    const tui_web_kind_t k = TUI_WEB_ARTIST_ALBUMS;

    w55_dirs("x56_albums_stale", base, sizeof(base), dir, sizeof(dir));
    v43_id(TUI_WEB_ARTISTS, 0U, artist, sizeof(artist));
    w55_save(dir, k, artist, platform_unix_time_s() - (int64_t)WEB_CACHE_TTL_S - 3600, false, 0U, 4U);
    w55_open_artist(&app, dir, artist, sizeof(artist));
    CHECK(v43_fail(&app, k, artist, SPOTIFY_ERR_PROTOCOL, 429L, 60U, "Spotify rate limit reached."));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->stale && ds->count == 4U && ds->state == TUI_DS_READY && ds->aged_ms > 0U);
    v43_ch(&app, 'e'); /* the copy stays on screen while Spotify is asked again */
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->reloading && ds->stale && ds->count == 4U);
    /* Esc and Enter on the same artist meanwhile: the reload goes on, nothing else is asked. */
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(v43_enter_none(&app));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->reloading && ds->stale && ds->count == 4U && app.views.outbox_count == 1U);
    CHECK(v43_feed(&app, k, artist, 0U, 2U, false));
    CHECK(v43_feed(&app, k, artist, 0U, 1U, false));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && !ds->reloading && !ds->stale && ds->aged_ms == 0U && ds->count == 3U && tui_cache_fresh(ds, app.now_ms));
    tui_app_free(&app);
}

/* A reload replaces the albums: the indices into the old list are found again by id (or dropped when the album is gone). */
static void test_x56_albums_reload_replaces_the_indices(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char artist[SPOTIFY_ID_CAP];
    char album[SPOTIFY_ID_CAP];
    tui_app_t app;
    web_cache_list_t l;
    const tui_dataset_t *ds;
    const tui_nav_t *nav;
    const tui_web_kind_t k = TUI_WEB_ARTIST_ALBUMS;
    unsigned i;

    w55_dirs("x56_reload_idx", base, sizeof(base), dir, sizeof(dir));
    v43_id(TUI_WEB_ARTISTS, 0U, artist, sizeof(artist));
    w55_save(dir, k, artist, platform_unix_time_s() - 3600, false, 0U, 5U); /* Album 0 .. Album 4 */

    /* E, then Album 2 is opened while the new list loads; the new one has no Album 0, so Album 2 moves up a row. */
    w55_open_artist(&app, dir, artist, sizeof(artist));
    v43_ch(&app, 'e');
    for (i = 0U; i < 3U; ++i) {
        v43_tap(&app, TUI_KEY_DOWN);
    }
    CHECK(v43_enter_none(&app));
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    v43_id(k, 2U, album, sizeof(album));
    CHECK(nav->level == 3U && nav->open_idx[1] == 2U && strcmp(nav->open_id[1], album) == 0);
    CHECK(v43_feed(&app, k, artist, 1U, 4U, false));
    CHECK(v43_feed(&app, k, artist, 200U, 1U, false));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && !ds->reloading && ds->count == 5U);
    CHECK(nav->open_idx[1] == 1U && ds != NULL && strcmp(s53_list(ds)[1].id, album) == 0);
    CHECK(nav->cur[2][TUI_FOCUS_LEFT].selected == 1U && nav->cur[1][TUI_FOCUS_RIGHT].selected == 2U);
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 2U && nav->cur[1][TUI_FOCUS_RIGHT].selected == 2U);

    /* At level 2 the table starts again from the top. */
    v43_ch(&app, 'e');
    for (i = 0U; i < 4U; ++i) {
        v43_tap(&app, TUI_KEY_DOWN);
    }
    CHECK(nav->cur[1][TUI_FOCUS_RIGHT].selected == 4U);
    CHECK(v43_feed(&app, k, artist, 1U, 4U, false));
    CHECK(v43_feed(&app, k, artist, 200U, 1U, false));
    CHECK(nav->level == 2U && nav->cur[1][TUI_FOCUS_RIGHT].selected == 0U);

    /* The album open at level 3 is not in the new list: it stays open with no row of its own, and Esc still works. */
    v43_ch(&app, 'e');
    v43_tap(&app, TUI_KEY_DOWN);
    v43_tap(&app, TUI_KEY_DOWN);
    CHECK(v43_enter_none(&app)); /* Album 2 */
    CHECK(nav->level == 3U && nav->open_idx[1] == 1U && nav->cur[2][TUI_FOCUS_LEFT].selected == 1U);
    CHECK(v43_feed(&app, k, artist, 3U, 3U, false));
    CHECK(v43_feed(&app, k, artist, 200U, 1U, false));
    CHECK(nav->level == 3U && nav->open_idx[1] == TUI_IDX_NONE && nav->cur[2][TUI_FOCUS_LEFT].selected == 0U);
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(nav->level == 2U && nav->cur[1][TUI_FOCUS_RIGHT].selected == 0U);
    tui_app_free(&app);

    /* The "appears on" albums that do not fit the 2000 cap are left out: the list is final but not complete. */
    (void)platform_remove_dir_recursive(base);
    w55_dirs("x56_reload_idx", base, sizeof(base), dir, sizeof(dir));
    w55_open_artist(&app, dir, artist, sizeof(artist));
    CHECK(v43_feed(&app, k, artist, 0U, TUI_LIST_MAX_ITEMS - 5U, false));
    CHECK(v43_feed(&app, k, artist, 2500U, 10U, false));
    ds = s53_ds(&app, artist);
    CHECK(ds != NULL && ds->count == TUI_LIST_MAX_ITEMS && ds->truncated && ds->series == SPOTIFY_ALBUM_GROUPS_ALL);
    CHECK(w55_load(dir, k, artist, &l) && l.count == TUI_LIST_MAX_ITEMS && !l.complete && !l.has_next);
    web_cache_list_free(&l);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

static void run_iteration_5_6_tests(void)
{
    test_x56_codec();
    test_x56_flags_of_saved_lists();
    test_x56_total_changed();
    test_x56_incomplete_copies_are_not_shown();
    test_x56_albums_saved_and_resumed();
    test_x56_albums_total_changed();
    test_x56_albums_reload();
    test_x56_albums_reload_of_a_stale_copy();
    test_x56_albums_reload_replaces_the_indices();
}

/* A page asked for while the cursor sits on the last row takes a row of the viewport for "Loading...": the cursor must
 * stay visible (tui_pump() fixes the scroll after the request, not before). */
static void test_loading_row_keeps_the_cursor_visible(void)
{
    tui_app_t app;
    const tui_nav_t *nav;
    char id[SPOTIFY_ID_CAP];
    unsigned i;

    v43_app_init(&app, 80U, 24U, false);
    v43_ch(&app, 'p');
    CHECK(v43_feed(&app, TUI_WEB_PLAYLISTS, "", 0U, 2U, false));
    CHECK(v43_enter_none(&app));
    v43_id(TUI_WEB_PLAYLISTS, 0U, id, sizeof(id));
    CHECK(v43_feed(&app, TUI_WEB_PLAYLIST_ITEMS, id, 0U, 20U, true)); /* twenty rows, more to come */
    nav = tui_views_nav(&app.views, TUI_SECTION_PLAYLISTS);
    CHECK(nav->level == 2U && app.focus == TUI_FOCUS_RIGHT && app.views.outbox_count == 0U);
    CHECK(tui_views_viewport_lines(&app.views, TUI_SECTION_PLAYLISTS, TUI_FOCUS_RIGHT) == 12U); /* "Play all" takes two */
    for (i = 0U; i < 20U; ++i) {
        size_t sel_item;
        size_t top;
        unsigned lines;

        v43_tap(&app, TUI_KEY_DOWN);
        sel_item = nav->cur[1][TUI_FOCUS_RIGHT].selected - 1U; /* row 0 of the panel is "Play all" */
        top = nav->cur[1][TUI_FOCUS_RIGHT].scroll_top;
        lines = tui_views_viewport_lines(&app.views, TUI_SECTION_PLAYLISTS, TUI_FOCUS_RIGHT);
        CHECK(sel_item >= top && sel_item < top + lines); /* the cursor is always on a drawn row */
    }
    CHECK(app.views.outbox_count == 1U); /* the next page was asked for near the end */
    CHECK(tui_views_viewport_lines(&app.views, TUI_SECTION_PLAYLISTS, TUI_FOCUS_RIGHT) == 11U); /* one row less */
    tui_app_free(&app);
}

/* Only one artist's albums download at a time: a second artist is refused with a notice that names the first one, and
 * it opens once the first one is whole (its "appears on" series too). */
static void test_one_artist_download_at_a_time(void)
{
    tui_app_t app;
    char first[SPOTIFY_ID_CAP];
    char second[SPOTIFY_ID_CAP];
    char name[SPOTIFY_NAME_CAP];
    const tui_nav_t *nav;

    s53_open_artist(&app, 100U, 30U, first, sizeof(first));
    (void)snprintf(name, sizeof(name), "%s", s53_ds(&app, first)->name);
    CHECK(name[0] != '\0' && s53_ds(&app, first)->inflight_id != 0U);
    v43_tap(&app, TUI_KEY_ESC);
    v43_tap(&app, TUI_KEY_DOWN);
    v43_id(TUI_WEB_ARTISTS, 1U, second, sizeof(second));
    CHECK(v43_enter_none(&app));
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    CHECK(nav->level == 1U && s53_ds(&app, second) == NULL && app.views.outbox_count == 1U);
    CHECK(strstr(app.toast, "still downloading") != NULL && strstr(app.toast, name) != NULL);
    CHECK(tui_views_albums_busy(&app.views, second) && !tui_views_albums_busy(&app.views, first));

    /* Its own albums are not enough: the "appears on" series is still to come, and the second artist keeps waiting. */
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, first, 0U, 2U, false));
    CHECK(app.views.outbox_count == 1U && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
    CHECK(v43_enter_none(&app) && nav->level == 1U && s53_ds(&app, second) == NULL);
    CHECK(tui_views_albums_busy(&app.views, second));
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, first, 0U, 0U, false)); /* an empty page ends the series */
    CHECK(app.views.outbox_count == 0U && s53_ds(&app, first)->inflight_id == 0U && !tui_views_albums_busy(&app.views, second));

    /* Now the second artist opens and asks for its own albums. */
    CHECK(v43_enter_none(&app));
    CHECK(nav->level == 2U && s53_ds(&app, second) != NULL && app.views.outbox_count == 1U);
    CHECK(strcmp(app.views.outbox[0].id, second) == 0 && app.views.outbox[0].groups == SPOTIFY_ALBUM_GROUPS_OWN);

    /* The artist that is open already keeps its level (it is not "another" artist). */
    v43_tap(&app, TUI_KEY_ESC);
    CHECK(v43_enter_none(&app));
    CHECK(nav->level == 2U && nav->open_idx[0] == 1U && app.views.outbox_count == 1U);
    /* A copy already here is refused too, although it would not ask Spotify: nothing else opens meanwhile. */
    v43_tap(&app, TUI_KEY_ESC);
    v43_tap(&app, TUI_KEY_UP);
    CHECK(v43_enter_none(&app));
    CHECK(nav->level == 1U && s53_ds(&app, first)->state == TUI_DS_READY && strstr(app.toast, "still downloading") != NULL);
    CHECK(app.views.outbox_count == 1U && strcmp(app.views.outbox[0].id, second) == 0);

    /* An artist with no name, or with one too long for the notice, is described plainly instead of half-named. */
    {
        tui_dataset_t *busy = tui_cache_peek(&app.views.cache, TUI_WEB_ARTIST_ALBUMS, second);

        CHECK(busy != NULL && busy->inflight_id != 0U);
        busy->name[0] = '\0';
        CHECK(tui_views_albums_busy(&app.views, first) && strstr(app.views.notice, "Another artist's albums") != NULL);
        (void)snprintf(busy->name, sizeof(busy->name), "%*s", (int)sizeof(busy->name) - 1, "x"); /* 255 bytes: no room */
        CHECK(tui_views_albums_busy(&app.views, first) && strstr(app.views.notice, "Another artist's albums") != NULL);
    }
    tui_app_free(&app);
}

/* While pages are still coming, "Loading..." keeps the last row of the right panel, even when the albums fill it: the
 * viewport leaves that row out, so the cursor never sits under it. */
static void test_loading_row_is_kept_at_the_bottom(void)
{
    tui_app_t app;
    tui_screen_t scr;
    tui_layout_t lay;
    char artist[SPOTIFY_ID_CAP];
    unsigned p;
    unsigned lines_loading;
    unsigned lines_done;
    unsigned bottom;

    s53_open_artist(&app, 100U, 30U, artist, sizeof(artist));
    CHECK(tui_screen_init(&scr, 100U, 30U) == 0);
    CHECK(tui_layout_compute(100U, 30U, &lay));
    for (p = 0U; p < 4U; ++p) { /* 40 own albums: more than the panel holds */
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, p * 10U, 10U, p < 3U));
    }
    /* The own series is whole and shown; the "appears on" series is in flight. */
    CHECK(s53_ds(&app, artist)->count == 40U && s53_ds(&app, artist)->loading_more);
    bottom = lay.body_y + lay.body_h - 1U;
    lines_loading = tui_views_viewport_lines(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT);
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, bottom, "Loading..."));
    CHECK(any_row_has(&scr, "Album 0")); /* the albums are there, above the row */

    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 40U, 0U, false));
    lines_done = tui_views_viewport_lines(&app.views, TUI_SECTION_ARTISTS, TUI_FOCUS_RIGHT);
    CHECK(lines_done == lines_loading + 1U);
    tui_render(&app, &scr, 1000U);
    CHECK(!row_has(&scr, bottom, "Loading"));
    tui_screen_free(&scr);
    tui_app_free(&app);
}

/* The left panel of the albums (level 3) keeps its last row for "Loading..." too, as the right panel does. */
static void test_loading_row_of_the_left_panel(void)
{
    tui_app_t app;
    tui_screen_t scr;
    tui_layout_t lay;
    const tui_nav_t *nav;
    char artist[SPOTIFY_ID_CAP];
    unsigned p;

    s53_open_artist(&app, 100U, 30U, artist, sizeof(artist));
    CHECK(tui_screen_init(&scr, 100U, 30U) == 0);
    CHECK(tui_layout_compute(100U, 30U, &lay));
    for (p = 0U; p < 4U; ++p) {
        CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, p * 10U, 10U, p < 3U));
    }
    v43_tap(&app, TUI_KEY_DOWN); /* "Play all" is row 0 of the right panel: the first album */
    CHECK(v43_enter_none(&app));
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    CHECK(nav->level == 3U);
    tui_render(&app, &scr, 1000U);
    CHECK(row_has(&scr, lay.body_y + lay.body_h - 1U, "Loading..."));
    CHECK(v43_feed(&app, TUI_WEB_ARTIST_ALBUMS, artist, 40U, 0U, false));
    tui_render(&app, &scr, 1000U);
    CHECK(!row_has(&scr, lay.body_y + lay.body_h - 1U, "Loading"));
    tui_screen_free(&scr);
    tui_app_free(&app);
}

/* The search obeys the same rule: an artist found there waits while another artist's albums download. */
static void test_one_artist_search_is_refused(void)
{
    tui_app_t app;
    char busy[SPOTIFY_ID_CAP];
    char second[SPOTIFY_ID_CAP];

    s53_open_artist(&app, 100U, 30U, busy, sizeof(busy)); /* artist 0 downloads */
    v44_search(&app, "q");
    CHECK(v44_feed_search(&app, k_v44_two, 0U, true));
    app.search.selected = 3U; /* the flat list: two tracks, then artist 0 (index 2) and artist 1 (index 3) */
    v43_id(TUI_WEB_ARTISTS, 1U, second, sizeof(second));
    v43_tap(&app, TUI_KEY_ENTER);
    CHECK(strstr(app.views.notice, "still downloading") != NULL && tui_search_active(&app.search)); /* the loop moves it to the toast */
    CHECK(tui_cache_peek(&app.views.cache, TUI_WEB_ARTIST_ALBUMS, second) == NULL);
    CHECK(app.views.outbox_count == 1U && strcmp(app.views.outbox[0].id, busy) == 0);
    tui_app_free(&app);
}

/* =============================================================================================== Iteration 5.7 */
/* The local search: the index of the saved lists, the popup and what Enter does. */

static void y57_album(spotify_album_t *a, const char *id, const char *name, const char *artists, const char *date,
                      bool appears)
{
    memset(a, 0, sizeof(*a));
    (void)snprintf(a->id, sizeof(a->id), "%s", id);
    (void)snprintf(a->uri, sizeof(a->uri), "spotify:album:%s", id);
    (void)snprintf(a->name, sizeof(a->name), "%s", name);
    (void)snprintf(a->artists, sizeof(a->artists), "%s", artists);
    (void)snprintf(a->release_date, sizeof(a->release_date), "%s", date);
    (void)snprintf(a->album_type, sizeof(a->album_type), "%s", "album");
    a->total_tracks = 10U;
    a->appears_on = appears;
}

static void y57_track(spotify_track_t *t, const char *id, const char *name, const char *artists)
{
    memset(t, 0, sizeof(*t));
    (void)snprintf(t->id, sizeof(t->id), "%s", id);
    (void)snprintf(t->uri, sizeof(t->uri), "spotify:track:%s", id);
    (void)snprintf(t->name, sizeof(t->name), "%s", name);
    (void)snprintf(t->artists, sizeof(t->artists), "%s", artists);
    t->duration_ms = 200000U;
}

static void y57_item(spotify_playlist_item_t *e, const char *type, const char *id, const char *name, const char *artists)
{
    memset(e, 0, sizeof(*e));
    (void)snprintf(e->item_type, sizeof(e->item_type), "%s", type);
    (void)snprintf(e->name, sizeof(e->name), "%s", name);
    (void)snprintf(e->subtitle, sizeof(e->subtitle), "%s", artists);
    if (id[0] != '\0') {
        (void)snprintf(e->id, sizeof(e->id), "%s", id);
        (void)snprintf(e->uri, sizeof(e->uri), "spotify:%s:%s", type, id);
    } else {
        e->is_local = true;
    }
    e->duration_ms = 100000U;
}

static void y57_episode(spotify_episode_t *e, const char *id, const char *name, const char *date)
{
    memset(e, 0, sizeof(*e));
    (void)snprintf(e->id, sizeof(e->id), "%s", id);
    (void)snprintf(e->uri, sizeof(e->uri), "spotify:episode:%s", id);
    (void)snprintf(e->name, sizeof(e->name), "%s", name);
    (void)snprintf(e->release_date, sizeof(e->release_date), "%s", date);
    e->duration_ms = 1000000U;
}

/** Saves `count` elements of `items` as the list (`kind`, `id`), dated `fetched`. */
static void y57_save(const char *dir, tui_web_kind_t kind, const char *id, const void *items, size_t count, int64_t fetched)
{
    web_cache_list_t list;

    memset(&list, 0, sizeof(list));
    list.fetched_at = fetched;
    list.total = (uint32_t)count;
    list.complete = true;
    list.items = (void *)items;
    list.count = count;
    CHECK(web_cache_save(dir, kind, id, &list, NULL, 0U) == SPOTIFY_OK);
}

/** The library of the tests: two artists, two playlists (one hidden), one podcast. */
static void y57_library(library_store_t *lib)
{
    spotify_artist_t a;
    spotify_playlist_t p;
    spotify_show_t s;

    library_store_init(lib);
    memset(&a, 0, sizeof(a));
    (void)snprintf(a.id, sizeof(a.id), "%s", "ArBeatles");
    (void)snprintf(a.uri, sizeof(a.uri), "%s", "spotify:artist:ArBeatles");
    (void)snprintf(a.name, sizeof(a.name), "%s", "The Beatles");
    (void)snprintf(a.genres, sizeof(a.genres), "%s", "rock");
    CHECK(library_store_add_artist(lib, &a) == LIBRARY_ADD_NEW);
    (void)snprintf(a.id, sizeof(a.id), "%s", "ArZed");
    (void)snprintf(a.uri, sizeof(a.uri), "%s", "spotify:artist:ArZed");
    (void)snprintf(a.name, sizeof(a.name), "%s", "Z\xC3\xA9" "d Band"); /* Zéd Band */
    a.genres[0] = '\0';
    CHECK(library_store_add_artist(lib, &a) == LIBRARY_ADD_NEW);
    memset(&p, 0, sizeof(p));
    (void)snprintf(p.id, sizeof(p.id), "%s", "PlRoad");
    (void)snprintf(p.uri, sizeof(p.uri), "%s", "spotify:playlist:PlRoad");
    (void)snprintf(p.name, sizeof(p.name), "%s", "Road Trip");
    (void)snprintf(p.owner, sizeof(p.owner), "%s", "Me");
    CHECK(library_store_add_playlist(lib, &p) == LIBRARY_ADD_NEW);
    (void)snprintf(p.id, sizeof(p.id), "%s", "PlHid");
    (void)snprintf(p.uri, sizeof(p.uri), "%s", "spotify:playlist:PlHid");
    (void)snprintf(p.name, sizeof(p.name), "%s", "Hidden Mix");
    p.items_restricted = true;
    CHECK(library_store_add_playlist(lib, &p) == LIBRARY_ADD_NEW);
    memset(&s, 0, sizeof(s));
    (void)snprintf(s.id, sizeof(s.id), "%s", "ShCook");
    (void)snprintf(s.uri, sizeof(s.uri), "%s", "spotify:show:ShCook");
    (void)snprintf(s.name, sizeof(s.name), "%s", "Cooking Show");
    CHECK(library_store_add_podcast(lib, &s) == LIBRARY_ADD_NEW);
}

/** The saved lists of the tests (see test_y57_index() for what they hold); `fetched` dates every file. */
static void y57_files(const char *dir, int64_t fetched)
{
    spotify_album_t al[3];
    spotify_track_t tr[2];
    spotify_playlist_item_t it[4];
    spotify_episode_t ep[2];

    y57_album(&al[0], "AlAbbey", "Abbey Road", "The Beatles", "1969-09-26", false);
    y57_album(&al[1], "AlHelp", "Help!", "The Beatles", "1965-08-06", false);
    y57_album(&al[2], "AlLove", "Love Songs", "Various", "", true);
    y57_save(dir, TUI_WEB_ARTIST_ALBUMS, "ArBeatles", al, 3U, fetched);
    y57_album(&al[0], "AlAbbey", "Abbey Road", "The Beatles", "1969-09-26", true); /* also listed under Zed Band */
    y57_save(dir, TUI_WEB_ARTIST_ALBUMS, "ArZed", al, 1U, fetched);
    /* An artist the library does not know: its own album names it, also for the album before it that it only
     * appears on (whose first artist is somebody else). */
    y57_album(&al[0], "AlGuest", "Guest Spot", "Other Act, Ghost Act", "2001", true);
    (void)snprintf(al[0].artist_id, sizeof(al[0].artist_id), "%s", "ArOther");
    (void)snprintf(al[0].artist_name, sizeof(al[0].artist_name), "%s", "Other Act");
    y57_album(&al[1], "AlGhost", "Ghost Album", "", "", false);
    (void)snprintf(al[1].artist_id, sizeof(al[1].artist_id), "%s", "ArGhost");
    (void)snprintf(al[1].artist_name, sizeof(al[1].artist_name), "%s", "Ghost Act");
    y57_save(dir, TUI_WEB_ARTIST_ALBUMS, "ArGhost", al, 2U, fetched);
    y57_track(&tr[0], "TrCome", "Come Together", "The Beatles");
    y57_track(&tr[1], "TrSun", "Here Comes the Sun", "The Beatles");
    y57_save(dir, TUI_WEB_ALBUM_TRACKS, "AlAbbey", tr, 2U, fetched);
    y57_track(&tr[0], "TrOrph", "Lonely Song", "Nobody");
    y57_save(dir, TUI_WEB_ALBUM_TRACKS, "AlOrphan", tr, 1U, fetched); /* an album no saved artist lists */
    y57_item(&it[0], "track", "TrCome", "Come Together", "The Beatles");
    y57_item(&it[1], "episode", "EpTalk", "Road Talk", "Some Show");
    y57_item(&it[2], "track", "", "Local Song", "");
    y57_item(&it[3], "unknown", "", "Weird", ""); /* an item of another kind has no playable URI */
    y57_save(dir, TUI_WEB_PLAYLIST_ITEMS, "PlRoad", it, 4U, fetched);
    y57_episode(&ep[0], "EpPasta", "Pasta l\xC3\xA0", "2024-01-02"); /* Pasta là */
    y57_episode(&ep[1], "EpEgg", "Egg Basics", "2024-02-03");
    y57_save(dir, TUI_WEB_SHOW_EPISODES, "ShCook", ep, 2U, fetched);
}

/** Looks for `query` and returns how many hits came out (`hits` holds them). */
static size_t y57_find(const li_index_t *idx, const char *query, li_hit_t *hits, size_t max)
{
    return li_index_search(idx, query, hits, max);
}

static bool y57_has(const li_hit_t *hits, size_t n, li_type_t type, li_place_t place, const char *name)
{
    size_t i;

    for (i = 0U; i < n; ++i) {
        if (hits[i].type == type && hits[i].place == place && strcmp(hits[i].name, name) == 0) {
            return true;
        }
    }
    return false;
}

static void test_y57_fold(void)
{
    char out[64];
    char tiny[6];

    CHECK(li_fold("Hello WORLD 123", out, sizeof(out)) == 15U && strcmp(out, "hello world 123") == 0);
    (void)li_fold("Beyonc\xC3\xA9", out, sizeof(out));
    CHECK(strcmp(out, "beyonce") == 0);
    (void)li_fold("\xC3\x80\xC3\x89\xC3\x8E\xC3\x95\xC3\x9C \xC3\xA0\xC3\xA8\xC3\xAC\xC3\xB2\xC3\xB9", out, sizeof(out));
    CHECK(strcmp(out, "aeiou aeiou") == 0);
    (void)li_fold("Stra\xC3\x9F" "e \xC3\x86sir \xC5\x92uvre \xC3\x98l", out, sizeof(out));
    CHECK(strcmp(out, "strasse aesir oeuvre ol") == 0);
    (void)li_fold("\xC5\x81\xC3\xB3" "d\xC5\xBA \xC4\x8C" "apek \xC5\x9E" "ahin", out, sizeof(out)); /* Łódź Čapek Şahin */
    CHECK(strcmp(out, "lodz capek sahin") == 0);
    (void)li_fold("e\xCC\x81" "a\xCC\x88", out, sizeof(out)); /* e + combining acute, a + combining diaeresis */
    CHECK(strcmp(out, "ea") == 0);
    (void)li_fold("\xD0\x9F\xD0\xA0\xD0\x98\xD0\x92\xD0\x95\xD0\xA2 \xCE\x91\xCE\x92\xCE\x93", out, sizeof(out));
    CHECK(strcmp(out, "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xCE\xB1\xCE\xB2\xCE\xB3") == 0);
    /* The ends of the ranges: Cyrillic \u0401 \u0410 \u042F, Greek \u0391 \u03A9, and what lies just outside. */
    (void)li_fold("\xD0\x81\xD0\x90\xD0\xAF \xCE\x91\xCE\xA9 \xCE\x90\xD0\xB0", out, sizeof(out));
    CHECK(strcmp(out, "\xD1\x91\xD0\xB0\xD1\x8F \xCE\xB1\xCF\x89 \xCE\x90\xD0\xB0") == 0);
    (void)li_fold("\xE3\x82\xB5\xE3\x83\xB3", out, sizeof(out)); /* other scripts pass through */
    CHECK(strcmp(out, "\xE3\x82\xB5\xE3\x83\xB3") == 0);
    (void)li_fold("", out, sizeof(out));
    CHECK(out[0] == '\0' && li_fold(NULL, out, sizeof(out)) == 0U && out[0] == '\0');
    /* A small buffer is always terminated and never cuts a character in half. */
    memset(tiny, 'X', sizeof(tiny));
    CHECK(li_fold("abcdefghij", tiny, sizeof(tiny)) == 5U && strcmp(tiny, "abcde") == 0);
    memset(tiny, 'X', sizeof(tiny));
    CHECK(li_fold("ab\xE3\x82\xB5" "cd", tiny, 4U) == 2U && strcmp(tiny, "ab") == 0 && tiny[4] == 'X' && tiny[5] == 'X');
    CHECK(li_fold("abc", tiny, 0U) == 0U && tiny[0] == 'a');
}

static void test_y57_index(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char path[SPOTIC_PATH_CAP];
    library_store_t lib;
    li_index_t idx;
    li_hit_t hits[LI_MAX_WORDS * 8U];
    size_t n;
    size_t before;
    size_t i;

    w55_dirs("y57_index", base, sizeof(base), dir, sizeof(dir));
    y57_library(&lib);
    y57_files(dir, platform_unix_time_s() - 100 * 86400); /* every copy is long expired: it counts all the same */

    /* Nothing built yet: a zeroed index finds nothing. */
    memset(&idx, 0, sizeof(idx));
    CHECK(!li_index_ready(&idx) && y57_find(&idx, "abbey", hits, 8U) == 0U);
    CHECK(li_index_build(&idx, &lib, dir) && li_index_ready(&idx) && !idx.truncated);
    /* 2 artists + 2 playlists + 1 podcast, 6 albums, 3 tracks, 3 items (Come Together, Road Talk, Local Song), 2 episodes */
    CHECK(idx.count == 5U + 6U + 3U + 3U + 2U);
    n = y57_find(&idx, "ghost album", hits, 16U);
    CHECK(n == 1U && strcmp(hits[0].parent_id, "ArGhost") == 0 && strcmp(hits[0].parent_name, "Ghost Act") == 0);
    CHECK(hits[0].context[0] == '\0' && !hits[0].appears_on);
    n = y57_find(&idx, "guest spot", hits, 16U); /* an album it only appears on: the artist is named by its own one */
    CHECK(n == 1U && strcmp(hits[0].parent_id, "ArGhost") == 0 && strcmp(hits[0].parent_name, "Ghost Act") == 0);
    CHECK(hits[0].appears_on && strcmp(hits[0].context, "Other Act, Ghost Act / 2001 (appears on Ghost Act)") == 0);

    /* Anywhere in the name or in the context, without case, in any order. */
    n = y57_find(&idx, "ABBEY", hits, 16U);
    CHECK(n == 4U); /* the two places of the album, then the two tracks that name it as their album */
    CHECK(hits[0].type == LI_ALBUM && hits[1].type == LI_ALBUM && hits[2].type == LI_TRACK && hits[3].type == LI_TRACK);
    CHECK(y57_has(hits, n, LI_ALBUM, LI_IN_ARTIST, "Abbey Road") && y57_has(hits, n, LI_TRACK, LI_IN_ALBUM, "Come Together"));
    CHECK(hits[0].parent_id[0] != '\0' && hits[1].parent_id[0] != '\0' && strcmp(hits[0].parent_id, hits[1].parent_id) != 0);
    for (i = 0U; i < 2U; ++i) { /* the album of the artist itself, and the one listed because the artist appears on it */
        if (strcmp(hits[i].parent_id, "ArZed") == 0) {
            CHECK(hits[i].appears_on && strstr(hits[i].context, "appears on Z\xC3\xA9" "d Band") != NULL);
            CHECK(strcmp(hits[i].parent_name, "Z\xC3\xA9" "d Band") == 0);
        } else {
            CHECK(strcmp(hits[i].parent_id, "ArBeatles") == 0 && !hits[i].appears_on);
            CHECK(strcmp(hits[i].context, "The Beatles / 1969") == 0 && strcmp(hits[i].parent_name, "The Beatles") == 0);
            CHECK(strcmp(hits[i].id, "AlAbbey") == 0);
        }
    }
    n = y57_find(&idx, "bbe", hits, 16U); /* inside a word */
    CHECK(n == 4U);
    n = y57_find(&idx, "road abbey", hits, 16U); /* any order */
    CHECK(n == 4U);
    n = y57_find(&idx, "abbey sun", hits, 16U); /* every word must be there */
    CHECK(n == 1U && strcmp(hits[0].name, "Here Comes the Sun") == 0);
    n = y57_find(&idx, "  ", hits, 16U);
    CHECK(n == 0U);
    n = y57_find(&idx, "", hits, 16U);
    CHECK(n == 0U);
    n = y57_find(&idx, "nothing like this", hits, 16U);
    CHECK(n == 0U);

    /* Accents and case do not matter, on either side. */
    n = y57_find(&idx, "zed BAND", hits, 16U);
    CHECK(n >= 1U && hits[0].type == LI_ARTIST && strcmp(hits[0].id, "ArZed") == 0 && hits[0].place == LI_IN_LIBRARY);
    n = y57_find(&idx, "Z\xC3\x89" "D", hits, 16U);
    CHECK(n >= 1U && strcmp(hits[0].id, "ArZed") == 0);
    n = y57_find(&idx, "pasta la", hits, 16U);
    CHECK(n == 1U && hits[0].type == LI_EPISODE && hits[0].place == LI_IN_SHOW && strcmp(hits[0].id, "EpPasta") == 0);
    CHECK(strcmp(hits[0].parent_id, "ShCook") == 0 && strcmp(hits[0].parent_name, "Cooking Show") == 0);
    CHECK(strcmp(hits[0].context, "Cooking Show / 2024-01-02") == 0 && strcmp(hits[0].name, "Pasta l\xC3\xA0") == 0);
    n = y57_find(&idx, "PASTA L\xC3\x80", hits, 16U);
    CHECK(n == 1U);

    /* Names that start with the first word come first, then the others; each group by type. */
    n = y57_find(&idx, "come", hits, 16U);
    CHECK(n == 3U && hits[0].type == LI_TRACK && hits[1].type == LI_TRACK && strcmp(hits[0].name, "Come Together") == 0 &&
          strcmp(hits[1].name, "Come Together") == 0 && strcmp(hits[2].name, "Here Comes the Sun") == 0);
    CHECK(hits[0].place != hits[1].place); /* the same song in two places: one row each */
    CHECK((hits[0].place == LI_IN_ALBUM && hits[1].place == LI_IN_PLAYLIST) ||
          (hits[0].place == LI_IN_PLAYLIST && hits[1].place == LI_IN_ALBUM));
    n = y57_find(&idx, "beatles", hits, 16U); /* nothing starts with it: artist, albums, tracks in type order */
    CHECK(n >= 6U && hits[0].type == LI_ARTIST && strcmp(hits[0].id, "ArBeatles") == 0);
    for (i = 1U; i < n; ++i) {
        CHECK(hits[i - 1U].type <= hits[i].type);
    }
    n = y57_find(&idx, "road", hits, 16U); /* "Road Trip" starts with it; "Abbey Road" and the others only contain it */
    CHECK(n >= 3U && hits[0].type == LI_PLAYLIST && strcmp(hits[0].name, "Road Trip") == 0 && hits[0].place == LI_IN_LIBRARY);
    CHECK(strcmp(hits[0].context, "Me") == 0 && !hits[0].restricted);

    /* The track of an album is tied to the artist the album is saved under (the artist's own copy wins). */
    n = y57_find(&idx, "together", hits, 16U);
    CHECK(n == 2U);
    for (i = 0U; i < n; ++i) {
        if (hits[i].place == LI_IN_ALBUM) {
            CHECK(strcmp(hits[i].id, "TrCome") == 0 && strcmp(hits[i].parent_id, "AlAbbey") == 0);
            CHECK(strcmp(hits[i].parent_name, "Abbey Road") == 0 && strcmp(hits[i].artist_id, "ArBeatles") == 0);
            CHECK(strcmp(hits[i].artist_name, "The Beatles") == 0 && strcmp(hits[i].context, "The Beatles / Abbey Road") == 0);
        } else {
            CHECK(hits[i].place == LI_IN_PLAYLIST && strcmp(hits[i].parent_id, "PlRoad") == 0);
            CHECK(strcmp(hits[i].parent_name, "Road Trip") == 0 && hits[i].artist_id[0] == '\0');
            CHECK(strcmp(hits[i].context, "The Beatles / Road Trip") == 0);
        }
    }
    n = y57_find(&idx, "lonely", hits, 16U); /* its album is in no list of albums: no artist to show it under */
    CHECK(n == 1U && hits[0].place == LI_IN_ALBUM && hits[0].artist_id[0] == '\0' && hits[0].artist_name[0] == '\0');
    CHECK(strcmp(hits[0].parent_id, "AlOrphan") == 0 && strcmp(hits[0].context, "Nobody") == 0);

    /* Playlist items: tracks, episodes and local files count, other kinds do not. */
    n = y57_find(&idx, "local song", hits, 16U);
    CHECK(n == 1U && hits[0].type == LI_TRACK && hits[0].place == LI_IN_PLAYLIST && hits[0].id[0] == '\0');
    n = y57_find(&idx, "road talk", hits, 16U);
    CHECK(n == 1U && hits[0].type == LI_EPISODE && hits[0].place == LI_IN_PLAYLIST && strcmp(hits[0].id, "EpTalk") == 0);
    CHECK(y57_find(&idx, "weird", hits, 16U) == 0U);
    /* The library: a playlist whose items are hidden, a podcast, an album that only lists the artist. */
    n = y57_find(&idx, "hidden", hits, 16U);
    CHECK(n == 1U && hits[0].type == LI_PLAYLIST && hits[0].restricted && strcmp(hits[0].id, "PlHid") == 0);
    n = y57_find(&idx, "cooking", hits, 16U);
    CHECK(n >= 1U && hits[0].type == LI_PODCAST && strcmp(hits[0].id, "ShCook") == 0);
    n = y57_find(&idx, "love songs", hits, 16U);
    CHECK(n == 1U && hits[0].appears_on && strcmp(hits[0].parent_id, "ArBeatles") == 0);
    CHECK(strcmp(hits[0].context, "Various (appears on The Beatles)") == 0);
    n = y57_find(&idx, "rock", hits, 16U); /* the genres of an artist are its context */
    CHECK(n == 1U && hits[0].type == LI_ARTIST);

    /* A hit does not depend on the index: it is a copy. */
    n = y57_find(&idx, "come together", hits, 16U);
    CHECK(n == 2U);
    li_index_free(&idx);
    CHECK(!li_index_ready(&idx) && idx.count == 0U && strcmp(hits[0].name, "Come Together") == 0);
    li_index_free(&idx);
    CHECK(y57_find(&idx, "come", hits, 16U) == 0U);

    /* A limit smaller than the matches keeps the best ones; the rest of the order is the same. */
    CHECK(li_index_build(&idx, &lib, dir));
    CHECK(y57_find(&idx, "come", hits, 2U) == 2U && strcmp(hits[0].name, "Come Together") == 0);
    CHECK(y57_find(&idx, "come", hits, 0U) == 0U && y57_find(&idx, "come", hits, 100000U) == 0U);
    CHECK(li_index_search(&idx, NULL, hits, 4U) == 0U && li_index_search(&idx, "come", NULL, 4U) == 0U);
    before = idx.count;
    li_index_free(&idx);

    /* A damaged file, a foreign one and a name that is not a list are skipped; the others count. */
    make_path(path, sizeof(path), dir, "albums_ArBad.json");
    CHECK(write_file(path, "{ this is not json"));
    make_path(path, sizeof(path), dir, "notes.txt");
    CHECK(write_file(path, "albums_ArBeatles.json"));
    make_path(path, sizeof(path), dir, "albums_Ar-Bad.json");
    CHECK(write_file(path, "{}"));
    CHECK(li_index_build(&idx, &lib, dir) && idx.count == before && !idx.truncated);
    li_index_free(&idx);

    /* No cache directory, one that does not exist, none at all: the library alone is indexed. */
    CHECK(li_index_build(&idx, &lib, NULL) && idx.count == 5U);
    CHECK(li_index_build(&idx, &lib, "") && idx.count == 5U);
    make_path(path, sizeof(path), base, "nowhere");
    CHECK(li_index_build(&idx, &lib, path) && idx.count == 5U && y57_find(&idx, "cooking", hits, 4U) == 1U);
    CHECK(li_index_build(&idx, NULL, NULL) && li_index_ready(&idx) && idx.count == 0U && y57_find(&idx, "a", hits, 4U) == 0U);
    CHECK(!li_index_build(NULL, &lib, dir));
    li_index_free(&idx);
    library_store_free(&lib);
    (void)platform_remove_dir_recursive(base);
}

static void test_y57_index_many(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    spotify_album_t *al = (spotify_album_t *)calloc(300U, sizeof(*al));
    li_index_t idx;
    li_hit_t *hits = (li_hit_t *)malloc(300U * sizeof(*hits));
    unsigned i;
    size_t n;

    CHECK(al != NULL && hits != NULL);
    if (al == NULL || hits == NULL) {
        free(al);
        free(hits);
        return;
    }
    w55_dirs("y57_many", base, sizeof(base), dir, sizeof(dir));
    for (i = 0U; i < 300U; ++i) {
        char id[SPOTIFY_ID_CAP];
        char name[SPOTIFY_NAME_CAP];

        (void)snprintf(id, sizeof(id), "AlMany%u", i);
        (void)snprintf(name, sizeof(name), "%s %u", (i % 2U == 0U) ? "Mass" : "The Mass", i);
        y57_album(&al[i], id, name, "Crowd", "2000-01-01", false);
    }
    y57_save(dir, TUI_WEB_ARTIST_ALBUMS, "ArCrowd", al, 300U, platform_unix_time_s());
    memset(&idx, 0, sizeof(idx));
    CHECK(li_index_build(&idx, NULL, dir) && idx.count == 300U);
    n = li_index_search(&idx, "mass", hits, 200U);
    CHECK(n == 200U);
    for (i = 0U; i < 150U; ++i) {
        CHECK(strncmp(hits[i].name, "Mass", 4U) == 0); /* the 150 whose name starts with it first */
    }
    CHECK(strncmp(hits[150].name, "The Mass", 8U) == 0);
    n = li_index_search(&idx, "mass", hits, 300U);
    CHECK(n == 300U);
    n = li_index_search(&idx, "mass 29", hits, 300U); /* 29, 129, 229 and 290..299 */
    CHECK(n == 3U + 10U);
    li_index_free(&idx);
    free(al);
    free(hits);
    (void)platform_remove_dir_recursive(base);
}

static int y57_visit(tui_web_kind_t kind, const char *id, void *ctx)
{
    unsigned *seen = (unsigned *)ctx;

    (void)id;
    seen[kind] += 1U;
    return 0;
}

static int y57_visit_first(tui_web_kind_t kind, const char *id, void *ctx)
{
    (void)kind;
    (void)id;
    ++*(unsigned *)ctx;
    return 1;
}

static void test_y57_cache_visit(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    char path[SPOTIC_PATH_CAP];
    unsigned seen[TUI_WEB_KIND_COUNT];
    unsigned stopped = 0U;

    w55_dirs("y57_visit", base, sizeof(base), dir, sizeof(dir));
    memset(seen, 0, sizeof(seen));
    CHECK(web_cache_visit(dir, y57_visit, seen) == SPOTIFY_OK && seen[TUI_WEB_ARTIST_ALBUMS] == 0U); /* no directory yet */
    y57_files(dir, platform_unix_time_s());
    make_path(path, sizeof(path), dir, "albums_Bad Id.json");
    CHECK(write_file(path, "{}"));
    make_path(path, sizeof(path), dir, "readme.txt");
    CHECK(write_file(path, "x"));
    make_path(path, sizeof(path), dir, "tracks_AlAbbey.json.tmp");
    CHECK(write_file(path, "x"));
    memset(seen, 0, sizeof(seen));
    CHECK(web_cache_visit(dir, y57_visit, seen) == SPOTIFY_OK);
    CHECK(seen[TUI_WEB_ARTIST_ALBUMS] == 3U && seen[TUI_WEB_ALBUM_TRACKS] == 2U && seen[TUI_WEB_PLAYLIST_ITEMS] == 1U &&
          seen[TUI_WEB_SHOW_EPISODES] == 1U && seen[TUI_WEB_ARTISTS] == 0U && seen[TUI_WEB_SEARCH] == 0U);
    CHECK(web_cache_visit(dir, y57_visit_first, &stopped) == SPOTIFY_OK && stopped == 1U); /* a non-zero return stops */
    CHECK(web_cache_visit("", y57_visit, seen) == SPOTIFY_ERR_USAGE && web_cache_visit(NULL, y57_visit, seen) == SPOTIFY_ERR_USAGE);
    CHECK(web_cache_visit(dir, NULL, seen) == SPOTIFY_ERR_USAGE);
    (void)platform_remove_dir_recursive(base);
}

/** An app with the library and the saved lists of the tests, a roomy terminal and the key that opens the popup ready to press. */
static void y57_app(tui_app_t *app, const char *dir, int64_t fetched, unsigned cols, unsigned rows, bool ascii)
{
    library_store_t lib;

    y57_files(dir, fetched);
    y57_library(&lib);
    v43_app_init(app, cols, rows, ascii);
    tui_app_set_library(app, &lib, NULL);
    tui_views_set_cache_dir(&app->views, dir);
}

static tui_input_event_t key_utf8(const char *text)
{
    tui_input_event_t ev = key_of(TUI_KEY_CHAR);

    ev.utf8_len = (uint8_t)strlen(text);
    memcpy(ev.utf8, text, ev.utf8_len);
    return ev;
}

/** Types `text` into the popup, one key at a time (a space is the Space key). */
static void y57_type(tui_app_t *app, const char *text)
{
    size_t i;

    for (i = 0U; text[i] != '\0'; ++i) {
        if (text[i] == ' ') {
            CHECK(press_none(app, key_of(TUI_KEY_SPACE)));
        } else {
            CHECK(press_none(app, key_char(text[i])));
        }
    }
}

static void test_y57_popup(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    tui_app_t app;
    tui_scmd_t cmd;
    tui_input_event_t ev;
    size_t i;

    w55_dirs("y57_popup", base, sizeof(base), dir, sizeof(dir));
    y57_app(&app, dir, platform_unix_time_s() - 30 * 86400, 100U, 30U, false);

    /* G opens the popup; there is no index yet, so it waits for the loop (which draws "Indexing..." first). */
    CHECK(!app.quick.open && !tui_views_index_ready(&app.views));
    CHECK(press_none(&app, key_char('g')));
    CHECK(app.quick.open && app.quick.indexing && !tui_views_index_ready(&app.views) && app.dirty);
    CHECK(app.quick.count == 0U && app.quick.text[0] == '\0');
    CHECK(tui_app_pump_index(&app) && tui_views_index_ready(&app.views) && !app.quick.indexing);
    CHECK(!tui_app_pump_index(&app)); /* nothing to do any more */
    CHECK(app.quick.open && app.quick.count == 0U); /* an empty query has no results */

    /* Every printable key is text: no shortcut fires (Q does not quit, H is not Help, Y does not sync). */
    y57_type(&app, "qhsytxdaprcef/");
    CHECK(!app.should_quit && !app.help_open && !tui_library_sync_active(&app) && app.modal.kind == TUI_MODAL_NONE);
    CHECK(app.section == TUI_SECTION_ARTISTS && strcmp(app.quick.text, "qhsytxdaprcef/") == 0 && app.quick.count == 0U);
    for (i = 0U; i < 14U; ++i) {
        CHECK(press_none(&app, key_of(TUI_KEY_BACKSPACE)));
    }
    CHECK(app.quick.text[0] == '\0' && app.quick.count == 0U);

    /* The results follow the text, key by key. */
    y57_type(&app, "ab");
    CHECK(app.quick.count == 4U && strcmp(app.quick.text, "ab") == 0); /* two albums + two tracks that name Abbey Road */
    y57_type(&app, "bey");
    CHECK(app.quick.count == 4U);
    y57_type(&app, "x");
    CHECK(app.quick.count == 0U);
    CHECK(press_none(&app, key_of(TUI_KEY_BACKSPACE)) && app.quick.count == 4U);
    for (i = 0U; i < 5U; ++i) {
        CHECK(press_none(&app, key_of(TUI_KEY_BACKSPACE)));
    }
    CHECK(app.quick.text[0] == '\0' && app.quick.count == 0U);
    ev = key_utf8("\xC3\xA8"); /* è */
    CHECK(press_none(&app, ev) && app.quick.count > 0U); /* "e" in a name: found without the accent */
    CHECK(press_none(&app, key_of(TUI_KEY_BACKSPACE)) && app.quick.count == 0U);

    /* Selection: Up and Down stay inside the list, Tab does nothing. */
    y57_type(&app, "abbey");
    CHECK(app.quick.selected == 0U);
    CHECK(press_none(&app, key_of(TUI_KEY_UP)) && app.quick.selected == 0U);
    CHECK(press_none(&app, key_of(TUI_KEY_DOWN)) && app.quick.selected == 1U);
    CHECK(press_none(&app, key_of(TUI_KEY_LEFT)) && app.quick.selected == 1U); /* moving the text cursor keeps the results */
    CHECK(press_none(&app, key_of(TUI_KEY_PGDN)) && app.quick.selected == 3U);
    CHECK(press_none(&app, key_of(TUI_KEY_DOWN)) && app.quick.selected == 3U);
    CHECK(press_none(&app, key_of(TUI_KEY_PGUP)) && app.quick.selected == 0U);
    CHECK(press_none(&app, key_of(TUI_KEY_TAB)) && app.quick.open);
    CHECK(press_none(&app, key_of(TUI_KEY_LEFT)) && press_none(&app, key_of(TUI_KEY_HOME)) && press_none(&app, key_of(TUI_KEY_END)));

    /* F1 opens Help over the popup; the popup is still there afterwards. */
    CHECK(press_none(&app, key_of(TUI_KEY_F1)) && app.help_open && app.quick.open);
    CHECK(press_none(&app, key_char('g')) && press_none(&app, key_of(TUI_KEY_DOWN)) && app.quick.selected == 0U);
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && !app.help_open && app.quick.open && strcmp(app.quick.text, "abbey") == 0);

    /* Esc closes it and forgets the text; the index stays for the next time. */
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && !app.quick.open && app.quick.text[0] == '\0' && app.quick.count == 0U);
    CHECK(tui_views_index_ready(&app.views) && app.section == TUI_SECTION_ARTISTS);
    CHECK(press_none(&app, key_char('g')) && app.quick.open && !app.quick.indexing); /* no waiting this time */
    CHECK(app.quick.count == 0U);
    y57_type(&app, "abbey");
    CHECK(app.quick.count == 4U);
    /* A list saved while the popup is open does not take the index away from it (it is never built again under the
     * popup): the drop waits for the popup to close. */
    tui_views_index_drop(&app.views);
    CHECK(tui_views_index_ready(&app.views) && app.views.index_stale);
    y57_type(&app, "x");
    CHECK(!app.quick.indexing && app.quick.count == 0U && !tui_app_pump_index(&app)); /* searched at once */
    CHECK(press_none(&app, key_of(TUI_KEY_BACKSPACE)) && app.quick.count == 4U);
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && !tui_views_index_ready(&app.views) && !app.views.index_stale);
    /* The next G builds it again, and Enter waits for it (there is nothing to go to yet). */
    CHECK(press_none(&app, key_char('g')) && app.quick.indexing);
    y57_type(&app, "abbey");
    CHECK(app.quick.indexing && app.quick.count == 0U);
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && app.quick.open && app.section == TUI_SECTION_ARTISTS); /* not yet */
    CHECK(tui_app_pump_index(&app) && app.quick.count == 4U && !app.quick.indexing);
    for (i = 0U; i < 5U; ++i) {
        CHECK(press_none(&app, key_of(TUI_KEY_BACKSPACE)));
    }
    CHECK(app.quick.text[0] == '\0' && app.quick.count == 0U);

    /* Ctrl+C still quits. */
    CHECK(press_none(&app, key_of(TUI_KEY_CTRL_C)) && app.should_quit);
    app.should_quit = false;
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)));

    /* G is a letter where text is typed, and what Y is with the search results open. */
    CHECK(press_none(&app, key_char('g')) && app.quick.open);
    CHECK(press_none(&app, key_char('g')) && app.quick.open && strcmp(app.quick.text, "g") == 0); /* text in the popup */
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && !app.quick.open);
    CHECK(press_none(&app, key_char('f')) && app.search.mode == TUI_SEARCH_INPUT);
    CHECK(press_none(&app, key_char('g')) && app.search.mode == TUI_SEARCH_INPUT && !app.quick.open); /* a letter in the box */
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && app.search.mode == TUI_SEARCH_OFF);
    app.search.mode = TUI_SEARCH_RESULTS; /* with results on screen, like Y: the search closes and the popup opens */
    CHECK(press_none(&app, key_char('g')) && app.search.mode == TUI_SEARCH_OFF && app.quick.open);
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && !app.quick.open);
    CHECK(press_none(&app, key_char('d')) && app.modal.kind == TUI_MODAL_ADD);
    CHECK(press_none(&app, key_char('g')) && !app.quick.open && app.modal.kind == TUI_MODAL_ADD); /* text in the dialog */
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && app.modal.kind == TUI_MODAL_NONE);
    CHECK(press_none(&app, key_of(TUI_KEY_F1)) && press_none(&app, key_char('g')) && !app.quick.open);
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && !app.help_open);
    (void)cmd;
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

static void test_y57_enter(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    tui_app_t app;
    tui_scmd_t cmd;
    const tui_nav_t *nav;
    char toast[TUI_SOLOIST_ERROR_CAP];

    w55_dirs("y57_enter", base, sizeof(base), dir, sizeof(dir));
    y57_app(&app, dir, platform_unix_time_s() - 30 * 86400, 100U, 30U, false); /* copies a month old: past the TTL */

    /* A track of an album: the album opens under its artist with the cursor on the track, and nothing is asked of
     * Spotify although the copies are expired. It does not play. */
    CHECK(press_none(&app, key_char('g')) && tui_app_pump_index(&app));
    y57_type(&app, "come together");
    CHECK(app.quick.count == 2U);
    if (app.quick.hits[app.quick.selected].place != LI_IN_ALBUM) {
        CHECK(press_none(&app, key_of(TUI_KEY_DOWN)));
    }
    CHECK(app.quick.hits[app.quick.selected].place == LI_IN_ALBUM);
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)));
    CHECK(!app.quick.open && app.section == TUI_SECTION_ARTISTS && app.focus == TUI_FOCUS_RIGHT);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    CHECK(nav->level == 3U && strcmp(nav->open_id[0], "ArBeatles") == 0 && strcmp(nav->open_id[1], "AlAbbey") == 0);
    CHECK(app.views.outbox_count == 0U && nav->open_idx[0] == 0U && nav->open_idx[1] == 0U);
    CHECK(w55_right_on(&app, TUI_SECTION_ARTISTS, 0U));
    {
        const tui_dataset_t *tracks = w55_ds(&app, TUI_WEB_ALBUM_TRACKS, "AlAbbey");

        CHECK(tracks != NULL && tracks->state == TUI_DS_READY && tracks->count == 2U && !tracks->has_next);
    }

    /* The same song in the playlist: Playlists, level 2, cursor on the song. */
    CHECK(press_none(&app, key_char('g')) && !app.quick.indexing); /* the index is still there */
    y57_type(&app, "come together");
    if (app.quick.hits[app.quick.selected].place != LI_IN_PLAYLIST) {
        CHECK(press_none(&app, key_of(TUI_KEY_DOWN)));
    }
    CHECK(app.quick.hits[app.quick.selected].place == LI_IN_PLAYLIST);
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && !app.quick.open && app.section == TUI_SECTION_PLAYLISTS);
    nav = tui_views_nav(&app.views, TUI_SECTION_PLAYLISTS);
    CHECK(nav->level == 2U && strcmp(nav->open_id[0], "PlRoad") == 0 && app.views.outbox_count == 0U);
    CHECK(w55_right_on(&app, TUI_SECTION_PLAYLISTS, 0U));

    /* An episode of a show, a hidden playlist, an artist, a podcast. */
    CHECK(press_none(&app, key_char('g')));
    y57_type(&app, "egg");
    CHECK(app.quick.count == 1U && press_none(&app, key_of(TUI_KEY_ENTER)) && app.section == TUI_SECTION_PODCASTS);
    nav = tui_views_nav(&app.views, TUI_SECTION_PODCASTS);
    CHECK(nav->level == 2U && strcmp(nav->open_id[0], "ShCook") == 0 && app.views.outbox_count == 0U);
    CHECK(w55_right_on(&app, TUI_SECTION_PODCASTS, 1U));
    CHECK(press_none(&app, key_char('g')));
    y57_type(&app, "hidden");
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && app.section == TUI_SECTION_PLAYLISTS);
    nav = tui_views_nav(&app.views, TUI_SECTION_PLAYLISTS);
    CHECK(nav->level == 2U && strcmp(nav->open_id[0], "PlHid") == 0 && nav->open_restricted && app.views.outbox_count == 0U);
    CHECK(press_none(&app, key_char('g')));
    y57_type(&app, "zed");
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && app.section == TUI_SECTION_ARTISTS);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    CHECK(nav->level == 2U && strcmp(nav->open_id[0], "ArZed") == 0 && app.views.outbox_count == 0U);
    CHECK(w55_ds(&app, TUI_WEB_ARTIST_ALBUMS, "ArZed") != NULL && w55_ds(&app, TUI_WEB_ARTIST_ALBUMS, "ArZed")->count == 1U);

    /* An album listed under an artist the artist only appears on, found by its other place. */
    CHECK(press_none(&app, key_char('g')));
    y57_type(&app, "love songs");
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && app.section == TUI_SECTION_ARTISTS);
    nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
    CHECK(nav->level == 3U && strcmp(nav->open_id[0], "ArBeatles") == 0 && strcmp(nav->open_id[1], "AlLove") == 0);

    /* A track whose album no saved artist lists: it plays, a message says why, and nothing opens. */
    CHECK(press_none(&app, key_char('g')));
    y57_type(&app, "lonely");
    CHECK(app.quick.count == 1U);
    CHECK(press(&app, key_of(TUI_KEY_ENTER), &cmd) && cmd.kind == TUI_SCMD_PLAY_URI && strcmp(cmd.uri, "spotify:track:TrOrph") == 0);
    CHECK(!app.quick.open && app.section == TUI_SECTION_ARTISTS && nav->level == 3U);
    (void)snprintf(toast, sizeof(toast), "%s", app.toast);
    CHECK(app.toast_until_ms != 0U && strstr(toast, "Artist of this album not found") != NULL);

    /* Enter with no result does nothing; the popup stays. */
    CHECK(press_none(&app, key_char('g')));
    y57_type(&app, "zzzz");
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && app.quick.open);
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && !app.quick.open);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

static void test_y57_index_is_dropped(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    tui_app_t app;
    library_store_t lib;
    spotify_artist_t extra;
    tui_focus_t focus = TUI_FOCUS_LEFT;

    w55_dirs("y57_drop", base, sizeof(base), dir, sizeof(dir));
    y57_app(&app, dir, platform_unix_time_s(), 100U, 30U, false);

    /* A change of the library drops the index... */
    CHECK(tui_views_index_build(&app.views) && tui_views_index_ready(&app.views));
    library_store_init(&lib);
    memset(&extra, 0, sizeof(extra));
    (void)snprintf(extra.id, sizeof(extra.id), "%s", "ArNew");
    (void)snprintf(extra.name, sizeof(extra.name), "%s", "New Band");
    CHECK(library_store_clone(&lib, &app.library) && library_store_add_artist(&lib, &extra) == LIBRARY_ADD_NEW);
    tui_views_load_library(&app.views, &lib, 0U);
    CHECK(!tui_views_index_ready(&app.views));
    CHECK(tui_views_index_build(&app.views));
    {
        li_hit_t hit;

        CHECK(li_index_search(&app.views.index, "new band", &hit, 1U) == 1U && hit.type == LI_ARTIST);
    }
    /* ... so does removing an entry... */
    CHECK(tui_views_remove_root_item(&app.views, TUI_SECTION_ARTISTS, 0U, &focus) && !tui_views_index_ready(&app.views));
    /* ... and so does a list that is saved (a page arrived). */
    CHECK(tui_views_index_build(&app.views));
    {
        tui_open_target_t target;

        memset(&target, 0, sizeof(target));
        target.kind = TUI_OPEN_SHOW;
        (void)snprintf(target.id, sizeof(target.id), "%s", "ShFresh"); /* no copy on disk: the first page is asked */
        (void)snprintf(target.name, sizeof(target.name), "%s", "Fresh");
        (void)tui_views_open(&app.views, &target, &focus, 0U);
        CHECK(tui_views_index_ready(&app.views) && app.views.outbox_count == 1U); /* asking is not saving */
        CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, "ShFresh", 0U, 2U, false));
        CHECK(!tui_views_index_ready(&app.views));

        /* A save that fails changed nothing on disk: the index stays. */
        {
            char file[SPOTIC_PATH_CAP];
            char keep[SPOTIC_PATH_CAP];

            CHECK(tui_views_index_build(&app.views));
            (void)snprintf(file, sizeof(file), "%s/not_a_dir", base);
            CHECK(platform_write_file_atomic(file, "x", 1U, true) == 0);
            (void)snprintf(keep, sizeof(keep), "%s", app.views.cache_dir);
            (void)snprintf(app.views.cache_dir, sizeof(app.views.cache_dir), "%s", file);
            (void)snprintf(target.id, sizeof(target.id), "%s", "ShOther");
            (void)tui_views_open(&app.views, &target, &focus, 0U);
            CHECK(v43_feed(&app, TUI_WEB_SHOW_EPISODES, "ShOther", 0U, 2U, false));
            CHECK(tui_views_index_ready(&app.views));
            (void)snprintf(app.views.cache_dir, sizeof(app.views.cache_dir), "%s", keep);
        }
    }
    CHECK(tui_views_index_build(&app.views) && tui_views_index_ready(&app.views));
    tui_views_index_drop(&app.views);
    tui_views_index_drop(&app.views);
    CHECK(!tui_views_index_ready(&app.views));

    /* Held (the popup is open): a drop waits for the release; a build meanwhile reads the files as they are now, so
     * a drop that came before it is no reason to drop the new index at the release. */
    tui_views_index_hold(&app.views, true);
    CHECK(tui_views_index_build(&app.views));
    tui_views_index_drop(&app.views);
    CHECK(tui_views_index_ready(&app.views));
    tui_views_index_hold(&app.views, false);
    CHECK(!tui_views_index_ready(&app.views));
    tui_views_index_hold(&app.views, true);
    tui_views_index_drop(&app.views);
    CHECK(tui_views_index_build(&app.views));
    tui_views_index_hold(&app.views, false);
    CHECK(tui_views_index_ready(&app.views));
    tui_views_index_hold(&app.views, false); /* releasing twice changes nothing */
    CHECK(tui_views_index_ready(&app.views));
    library_store_free(&lib);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

/** A copy that is older than its TTL is asked of Spotify by a normal open and used by the local one. */
static void test_y57_old_copies(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    tui_open_target_t target;
    tui_app_t app;
    const int64_t old = platform_unix_time_s() - (int64_t)WEB_CACHE_TTL_S - 5 * 86400;
    int round;

    w55_dirs("y57_old", base, sizeof(base), dir, sizeof(dir));
    y57_files(dir, old);
    for (round = 0; round < 2; ++round) {
        const bool local = (round == 1);
        const tui_nav_t *nav;

        memset(&target, 0, sizeof(target));
        target.kind = TUI_OPEN_ALBUM;
        target.local = local;
        (void)snprintf(target.id, sizeof(target.id), "%s", "AlAbbey");
        (void)snprintf(target.name, sizeof(target.name), "%s", "Abbey Road");
        (void)snprintf(target.artist_id, sizeof(target.artist_id), "%s", "ArBeatles");
        (void)snprintf(target.artist_name, sizeof(target.artist_name), "%s", "The Beatles");
        (void)snprintf(target.want_id, sizeof(target.want_id), "%s", "TrSun");
        w55_open_target(&app, dir, &target);
        nav = tui_views_nav(&app.views, TUI_SECTION_ARTISTS);
        CHECK(nav->level == 3U);
        if (local) {
            const tui_dataset_t *tracks = w55_ds(&app, TUI_WEB_ALBUM_TRACKS, "AlAbbey");
            const tui_dataset_t *albums = w55_ds(&app, TUI_WEB_ARTIST_ALBUMS, "ArBeatles");

            CHECK(app.views.outbox_count == 0U && !app.views.open_any_age);
            CHECK(tracks != NULL && tracks->state == TUI_DS_READY && tracks->count == 2U && !tracks->stale);
            CHECK(albums != NULL && albums->state == TUI_DS_READY && albums->count == 3U);
            CHECK(w55_right_on(&app, TUI_SECTION_ARTISTS, 1U)); /* the cursor is on the wanted track */
        } else {
            CHECK(app.views.outbox_count == 2U); /* both copies are too old: Spotify is asked, as ever */
        }
        tui_app_free(&app);
    }
    /* A copy already in memory and expired is used as it is (the files are gone: only the memory can answer). */
    target.local = true;
    w55_open_target(&app, dir, &target);
    CHECK(app.views.outbox_count == 0U);
    (void)platform_remove_dir_recursive(dir);
    {
        tui_focus_t focus = TUI_FOCUS_LEFT;

        (void)tui_views_open(&app.views, &target, &focus, app.now_ms + (uint64_t)WEB_CACHE_TTL_S * 1000U + 2000U);
        CHECK(app.views.outbox_count == 0U && !app.views.open_any_age);
        target.local = false;
        (void)tui_views_open(&app.views, &target, &focus, app.now_ms + (uint64_t)WEB_CACHE_TTL_S * 1000U + 3000U);
        CHECK(app.views.outbox_count == 2U); /* a normal open of an expired list asks again */
    }
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

/** While another artist's albums download the local search will not open an artist or an album: it says so. */
static void test_y57_one_artist_at_a_time(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    tui_app_t app;
    tui_open_target_t target;
    tui_focus_t focus = TUI_FOCUS_LEFT;

    w55_dirs("y57_busy", base, sizeof(base), dir, sizeof(dir));
    y57_app(&app, dir, platform_unix_time_s(), 100U, 30U, false);
    memset(&target, 0, sizeof(target));
    target.kind = TUI_OPEN_ARTIST;
    (void)snprintf(target.id, sizeof(target.id), "%s", "ArSlow"); /* no copy: its albums are asked, and not answered */
    (void)snprintf(target.name, sizeof(target.name), "%s", "Slow Band");
    app.section = tui_views_open(&app.views, &target, &focus, 0U);
    CHECK(app.views.outbox_count == 1U && app.section == TUI_SECTION_ARTISTS);
    app.views.outbox_count = 0U;
    app.section = TUI_SECTION_PLAYLISTS;
    CHECK(press_none(&app, key_char('g')) && tui_app_pump_index(&app));
    y57_type(&app, "help");
    CHECK(app.quick.count == 1U && app.quick.hits[0].place == LI_IN_ARTIST);
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)));
    CHECK(app.quick.open && app.section == TUI_SECTION_PLAYLISTS && app.views.outbox_count == 0U); /* nothing changed */
    CHECK(app.toast_until_ms != 0U && strstr(app.toast, "Slow Band") != NULL && strstr(app.toast, "still downloading") != NULL);
    /* The albums of the same artist can be opened again, and what is not an artist is not affected. */
    CHECK(press_none(&app, key_of(TUI_KEY_ESC)) && press_none(&app, key_char('g')));
    y57_type(&app, "cooking");
    CHECK(press_none(&app, key_of(TUI_KEY_ENTER)) && !app.quick.open && app.section == TUI_SECTION_PODCASTS);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

static void test_y57_popup_list(void)
{
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    spotify_album_t *al = (spotify_album_t *)calloc(300U, sizeof(*al));
    tui_app_t app;
    unsigned i;
    unsigned x;
    unsigned y;
    unsigned w;
    unsigned h;
    unsigned rows;
    tui_scmd_t cmd;

    CHECK(al != NULL);
    if (al == NULL) {
        return;
    }
    w55_dirs("y57_list", base, sizeof(base), dir, sizeof(dir));
    for (i = 0U; i < 300U; ++i) {
        char id[SPOTIFY_ID_CAP];
        char name[SPOTIFY_NAME_CAP];

        (void)snprintf(id, sizeof(id), "AlMany%u", i);
        (void)snprintf(name, sizeof(name), "Mass %u", i);
        y57_album(&al[i], id, name, "Crowd", "2000-01-01", false);
    }
    y57_save(dir, TUI_WEB_ARTIST_ALBUMS, "ArCrowd", al, 300U, platform_unix_time_s());
    free(al);
    v43_app_init(&app, 80U, 24U, false);
    s51_set_empty_library(&app, NULL);
    tui_views_set_cache_dir(&app.views, dir);
    CHECK(press_none(&app, key_char('g')) && tui_app_pump_index(&app));
    y57_type(&app, "mass");
    CHECK(app.quick.count == TUI_QUICK_MAX_HITS); /* 300 match, 200 are kept */
    tui_quick_geometry(80U, 24U, &x, &y, &w, &h, &rows);
    CHECK(w == 76U && h == 20U && rows == 15U && x == 2U && y == 2U && app.quick.viewport == rows);
    {
        unsigned bx;
        unsigned by;
        unsigned bw;
        unsigned bh;
        unsigned brows;

        tui_quick_geometry(200U, 60U, &bx, &by, &bw, &bh, &brows); /* a big terminal: the popup does not grow past 100 x 24 */
        CHECK(bw == 100U && bh == 24U && brows == 19U && bx == 50U && by == 18U);
        tui_quick_geometry(60U, 16U, &bx, &by, &bw, &bh, &brows);
        CHECK(bw == 56U && bh == 12U && brows == 7U && bx == 2U && by == 2U);
        tui_quick_geometry(105U, 29U, &bx, &by, &bw, &bh, &brows); /* the very edge of both limits */
        CHECK(bw == 100U && bh == 24U && bx == 2U && by == 2U);
        tui_quick_geometry(104U, 28U, &bx, &by, &bw, &bh, &brows);
        CHECK(bw == 100U && bh == 24U && bx == 2U && by == 2U);
        tui_quick_geometry(103U, 27U, &bx, &by, &bw, &bh, &brows);
        CHECK(bw == 99U && bh == 23U && bx == 2U && by == 2U);
    }
    for (i = 0U; i < 500U; ++i) {
        (void)press(&app, key_of(TUI_KEY_DOWN), &cmd);
        CHECK(app.quick.selected >= app.quick.scroll_top && app.quick.selected < app.quick.scroll_top + app.quick.viewport);
    }
    CHECK(app.quick.selected == TUI_QUICK_MAX_HITS - 1U);
    for (i = 0U; i < 500U; ++i) {
        (void)press(&app, key_of(TUI_KEY_PGUP), &cmd);
        CHECK(app.quick.selected >= app.quick.scroll_top && app.quick.selected < app.quick.scroll_top + app.quick.viewport);
    }
    CHECK(app.quick.selected == 0U && app.quick.scroll_top == 0U);
    CHECK(press_none(&app, key_of(TUI_KEY_PGDN)) && app.quick.selected == rows - 1U && app.quick.scroll_top == 0U);
    CHECK(press_none(&app, key_of(TUI_KEY_PGDN)) && app.quick.selected == 2U * (rows - 1U));
    /* A smaller terminal keeps the selection in view. */
    tui_app_resize(&app, 60U, 16U);
    tui_quick_geometry(60U, 16U, &x, &y, &w, &h, &rows);
    CHECK(rows == 7U && app.quick.viewport == rows);
    CHECK(app.quick.selected >= app.quick.scroll_top && app.quick.selected < app.quick.scroll_top + app.quick.viewport);
    tui_app_free(&app);
    (void)platform_remove_dir_recursive(base);
}

static void test_y57_render(void)
{
    static const unsigned sizes[3][2] = {{120U, 30U}, {80U, 24U}, {60U, 16U}};
    char base[SPOTIC_PATH_CAP];
    char dir[SPOTIC_PATH_CAP];
    unsigned s;
    int ascii;

    w55_dirs("y57_render", base, sizeof(base), dir, sizeof(dir));
    for (ascii = 0; ascii < 2; ++ascii) {
        for (s = 0U; s < 3U; ++s) {
            tui_app_t app;
            tui_screen_t scr;

            y57_app(&app, dir, platform_unix_time_s(), sizes[s][0], sizes[s][1], ascii != 0);
            CHECK(tui_screen_init(&scr, sizes[s][0], sizes[s][1]) == 0);
            CHECK(press_none(&app, key_char('g')));
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "Find in saved lists") && any_row_has(&scr, "Indexing the saved lists..."));
            /* The menu lights "(G)o To:" (and only it: not "(F)ind", not the section underneath). */
            CHECK(cell_at(&scr, 11U, 1U)->style.attr == TUI_ATTR_REVERSE && cell_at(&scr, 18U, 1U)->style.attr == TUI_ATTR_REVERSE);
            CHECK(cell_at(&scr, 19U, 1U)->style.attr == TUI_ATTR_NONE && cell_at(&scr, 2U, 1U)->style.attr == TUI_ATTR_NONE);
            CHECK(cell_at(&scr, 2U, 2U)->style.attr == TUI_ATTR_NONE || sizes[s][0] < 100U); /* (the popup covers it when narrow) */
            CHECK(tui_app_pump_index(&app));
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "Type to search everything saved") && !any_row_has(&scr, "Indexing"));
            y57_type(&app, "abbey");
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "Find: ") && any_row_has(&scr, "4 results") && any_row_has(&scr, "[Album]"));
            CHECK(any_row_has(&scr, "Abbey Road") && any_row_has(&scr, "[Track]") && any_row_has(&scr, "Come Together"));
            CHECK(any_row_has(&scr, ascii ? "Abbey Road - The Beatles" : "Abbey Road \xE2\x80\x94 The Beatles") || sizes[s][0] < 70U);
            CHECK(any_row_has(&scr, "Go to") && any_row_has(&scr, "Close"));
            y57_type(&app, "zzz");
            tui_render(&app, &scr, 1000U);
            CHECK(any_row_has(&scr, "No results for \"abbeyzzz\""));
            CHECK(press_none(&app, key_of(TUI_KEY_ESC)));
            tui_render(&app, &scr, 1000U);
            CHECK(!any_row_has(&scr, "Find in saved lists"));
            tui_screen_free(&scr);
            tui_app_free(&app);
        }
    }
    /* One result reads "1 result"; a long name is cut, never overflows the box. */
    {
        tui_app_t app;
        tui_screen_t scr;

        y57_app(&app, dir, platform_unix_time_s(), 80U, 24U, false);
        CHECK(tui_screen_init(&scr, 80U, 24U) == 0);
        CHECK(press_none(&app, key_char('g')) && tui_app_pump_index(&app));
        y57_type(&app, "lonely");
        tui_render(&app, &scr, 1000U);
        CHECK(any_row_has(&scr, "1 result") && !any_row_has(&scr, "1 results"));
        tui_screen_free(&scr);
        tui_app_free(&app);
    }
    (void)platform_remove_dir_recursive(base);
}

static void test_y57_key_decoding(void)
{
    EXPECT_DROP("\x06", 1); /* Ctrl+F is no key of ours: terminals keep it for their own search */
    EXPECT_DROP("\x07", 1); /* the other control keys are dropped too */
}

static void run_iteration_5_7_tests(void)
{
    test_y57_fold();
    test_y57_index();
    test_y57_index_many();
    test_y57_cache_visit();
    test_y57_popup();
    test_y57_enter();
    test_y57_index_is_dropped();
    test_y57_old_copies();
    test_y57_one_artist_at_a_time();
    test_y57_popup_list();
    test_y57_render();
    test_y57_key_decoding();
}

int main(int argc, char **argv)
{
    const int child_rc = child_main(argc, argv);

    if (child_rc >= 0) {
        return child_rc; /* re-executed as a helper program by the process tests */
    }
    g_self_path = argv[0];

    run_iteration_4_1_tests();
    run_iteration_4_2_tests();
    run_iteration_4_3_tests();
    run_iteration_4_4_tests();
    run_iteration_5_1_tests();
    run_iteration_5_2_tests();
    run_iteration_5_3_tests();
    run_iteration_5_5_tests();
    run_iteration_5_6_tests();
    run_iteration_5_7_tests();
    test_one_artist_download_at_a_time();
    test_loading_row_is_kept_at_the_bottom();
    test_loading_row_of_the_left_panel();
    test_loading_row_keeps_the_cursor_visible();
    test_one_artist_search_is_refused();
    test_uri_valid();
    test_uri_invalid();
    test_uri_length_limits();
    test_build_station_uri();

    test_command_json_play_with_uri();
    test_command_json_play_resume();
    test_command_json_pause();
    test_command_json_rejects_unknown();
    test_command_json_escapes_hostile_uri();
    test_platform_arg_utf8(argc, argv);
    test_soloist_control_commands();
    test_soloist_argument_parsers();

    test_event_auth_state();
    test_event_auth_state_truncates_device_name();
    test_event_command_result_and_error();
    test_event_error_message_truncated();
    test_event_other_and_invalid();
    test_event_playback_state();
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

    test_endpoint_helpers();
    test_endpoint_files();
    test_soloist_install_helpers();
    test_platform_paths_and_zero();
    test_platform_fs_helpers();
    test_platform_system_tool_path();
    test_platform_exec_sync();
    test_platform_children();
    test_platform_list_processes_and_paths();

    test_crypto_sha256_vectors();
    test_crypto_base64url();
    test_crypto_url_coding();
    test_crypto_ct_equal();
    test_extract_entity_id();
    test_platform_unix_time();
    test_platform_write_file_atomic();
    test_platform_loopback_server();

    test_http_validate_url();
    test_http_retry_after();
    test_format_wait();
    test_http_client_rejects_bad_requests();

    test_spotify_sanitize_and_json();
    test_spotify_config_and_client_id();
    test_spotify_credentials_json_and_tokens();
    test_spotify_callback_parser();
    test_spotify_credentials_storage();
    test_spotify_login_flow();

    test_spotify_parse_albums_and_artist_albums();
    test_spotify_parse_playlists();
    test_spotify_parse_artists_and_shows();
    test_spotify_parse_tracks_items_episodes();
    test_spotify_api_error_and_arguments();
    test_spotify_search_helpers();
    test_spotify_parse_search();
    test_spotify_search_arguments();

    if (g_failures == 0U) {
        printf("OK: %u checks passed\n", g_checks);
        return 0;
    }
    printf("FAILED: %u of %u checks\n", g_failures, g_checks);
    return 1;
}
