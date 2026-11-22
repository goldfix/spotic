/** @file test_c_units.c
 *  @brief Dependency-free unit tests for the spotic core modules.
 *
 * Deliberately uses plain asserts via CHECK() instead of a test framework: the
 * binary must build on any C11 toolchain without extra dependencies.
 */

#include "cJSON.h"
#include "soloist_proto.h"
#include "uri_parser.h"
#include "ws_client.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned int g_checks = 0U;
static unsigned int g_failures = 0U;

#define CHECK(condition)                                                                    \
    do {                                                                                    \
        ++g_checks;                                                                         \
        if (!(condition)) {                                                                 \
            ++g_failures;                                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                     \
        }                                                                                   \
    } while (0)

/* ------------------------------------------------------------- URI parsing */

static void test_uri_valid(void)
{
    static const char *const valid_uris[] = {
        "spotify:track:4cOdK2wGLETKBW3PvgPWqT",
        "spotify:album:4aawyAB9vmqN3uQ7FjRGTy",
        "spotify:playlist:37i9dQZF1DXcBWIGoYBM5M",
        "spotify:episode:512ojhOuo1ktJprKbVcKyQ",
        "spotify:track:a",
        "spotify:track:ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",
        "spotify:track:ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789AB",
    };
    size_t i;

    for (i = 0U; i < sizeof(valid_uris) / sizeof(valid_uris[0]); ++i) {
        CHECK(spotic_validate_uri(valid_uris[i]) == 0);
    }
    CHECK(spotic_uri_type(valid_uris[0]) != NULL);
    CHECK(spotic_uri_type(valid_uris[0]) != NULL &&
          strcmp(spotic_uri_type(valid_uris[0]), "track") == 0);
    CHECK(spotic_uri_type(valid_uris[2]) != NULL &&
          strcmp(spotic_uri_type(valid_uris[2]), "playlist") == 0);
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
        "spotify:track:123:456",
        "spotify:track:abc\"injection",
        "spotify:track:abc\ninjection",
        "spotify:track:../etc/passwd",
        "spotify:track:abc def",
        "Spotify:track:4cOdK2wGLETKBW3PvgPWqT",
        "https://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT",
        "http://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT",
        "spotify:track:ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789AAA",
        "spotify:track:4cOdK2wGLETKBW3PvgPWqT/",
        "spotify:track:4cOdK2wGLETKBW3PvgPWqT;DROP",
    };
    size_t i;

    for (i = 0U; i < sizeof(invalid_uris) / sizeof(invalid_uris[0]); ++i) {
        CHECK(spotic_validate_uri(invalid_uris[i]) != 0);
    }
    CHECK(spotic_uri_type("spotify:track:") == NULL);
}

/* ---------------------------------------------------------- Soloist JSON */

static void test_command_json_play_with_uri(void)
{
    char *json = soloist_build_command_json(SOLOIST_CMD_PLAY,
                                            "spotify:track:4cOdK2wGLETKBW3PvgPWqT");
    cJSON *root = NULL;
    const cJSON *type = NULL;
    const cJSON *command = NULL;
    const cJSON *uri = NULL;

    CHECK(json != NULL);
    if (json == NULL) {
        return;
    }
    root = cJSON_Parse(json);
    CHECK(root != NULL);
    if (root == NULL) {
        free(json);
        return;
    }
    type = cJSON_GetObjectItemCaseSensitive(root, "type");
    command = cJSON_GetObjectItemCaseSensitive(root, "command");
    uri = cJSON_GetObjectItemCaseSensitive(root, "uri");
    CHECK(cJSON_IsString(type) != 0 && strcmp(type->valuestring, "command") == 0);
    CHECK(cJSON_IsString(command) != 0 && strcmp(command->valuestring, "play") == 0);
    CHECK(cJSON_IsString(uri) != 0 &&
          strcmp(uri->valuestring, "spotify:track:4cOdK2wGLETKBW3PvgPWqT") == 0);
    cJSON_Delete(root);
    free(json);
}

static void test_command_json_play_resume(void)
{
    char *json = soloist_build_command_json(SOLOIST_CMD_PLAY, NULL);
    cJSON *root = NULL;

    CHECK(json != NULL);
    if (json == NULL) {
        return;
    }
    root = cJSON_Parse(json);
    CHECK(root != NULL);
    if (root != NULL) {
        const cJSON *command = cJSON_GetObjectItemCaseSensitive(root, "command");

        CHECK(cJSON_IsString(command) != 0 && strcmp(command->valuestring, "play") == 0);
        CHECK(cJSON_GetObjectItemCaseSensitive(root, "uri") == NULL);
        cJSON_Delete(root);
    }
    free(json);
}

static void test_command_json_pause(void)
{
    char *json = soloist_build_command_json(SOLOIST_CMD_PAUSE, NULL);
    cJSON *root = NULL;

    CHECK(json != NULL);
    CHECK(strcmp(soloist_command_name(SOLOIST_CMD_PAUSE), "pause") == 0);
    CHECK(strcmp(soloist_command_name(SOLOIST_CMD_PLAY), "play") == 0);
    if (json == NULL) {
        return;
    }
    root = cJSON_Parse(json);
    CHECK(root != NULL);
    if (root != NULL) {
        const cJSON *command = cJSON_GetObjectItemCaseSensitive(root, "command");

        CHECK(cJSON_IsString(command) != 0 && strcmp(command->valuestring, "pause") == 0);
        CHECK(cJSON_GetObjectItemCaseSensitive(root, "uri") == NULL);
        cJSON_Delete(root);
    }
    free(json);
}

static void test_command_json_rejects_unknown(void)
{
    CHECK(soloist_build_command_json((soloist_cmd_type_t)99, NULL) == NULL);
    CHECK(soloist_command_name((soloist_cmd_type_t)99) == NULL);
}

/* --------------------------------------------------- RFC 6455 primitives */

static void test_accept_key_rfc_vector(void)
{
    char accept[32];

    /* RFC 6455 section 1.3 example. */
    CHECK(ws_compute_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept, sizeof(accept)) == 0);
    CHECK(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);

    CHECK(ws_compute_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept, 8U) != 0);
    CHECK(ws_compute_accept_key(NULL, accept, sizeof(accept)) != 0);
}

static void test_frame_encoding_short(void)
{
    static const char payload[] = "hello";
    uint8_t *frame = NULL;
    size_t frame_len = 0U;
    size_t i;

    CHECK(ws_encode_text_frame(payload, 5U, &frame, &frame_len) == 0);
    CHECK(frame != NULL);
    if (frame == NULL) {
        return;
    }
    CHECK(frame[0] == 0x81U);          /* FIN + text opcode. */
    CHECK((frame[1] & 0x80U) != 0U);   /* Client frames MUST be masked. */
    CHECK((size_t)(frame[1] & 0x7FU) == 5U);
    CHECK(frame_len == 2U + 4U + 5U);
    for (i = 0U; i < 5U; ++i) {
        CHECK((uint8_t)(frame[6U + i] ^ frame[2U + (i % 4U)]) == (uint8_t)payload[i]);
    }
    free(frame);
}

static void test_frame_encoding_extended_length(void)
{
    char payload[200];
    uint8_t *frame = NULL;
    size_t frame_len = 0U;

    memset(payload, 'a', sizeof(payload));
    CHECK(ws_encode_text_frame(payload, sizeof(payload), &frame, &frame_len) == 0);
    CHECK(frame != NULL);
    if (frame == NULL) {
        return;
    }
    CHECK(frame[0] == 0x81U);
    CHECK((frame[1] & 0x7FU) == 126U); /* 16-bit extended length marker. */
    CHECK(frame[2] == 0U);
    CHECK(frame[3] == 200U);
    CHECK(frame_len == 2U + 2U + 4U + sizeof(payload));
    free(frame);
}

static void test_frame_encoding_limits(void)
{
    uint8_t *frame = NULL;
    size_t frame_len = 0U;

    /* Above the hard frame limit: rejected before allocating/copying. */
    CHECK(ws_encode_text_frame(NULL, (size_t)SPOTIC_MAX_WS_FRAME_BYTES + 1U, &frame,
                               &frame_len) != 0);
    CHECK(frame == NULL);
}

/* ------------------------------------------------------------------- main */

int main(void)
{
    test_uri_valid();
    test_uri_invalid();
    test_command_json_play_with_uri();
    test_command_json_play_resume();
    test_command_json_pause();
    test_command_json_rejects_unknown();
    test_accept_key_rfc_vector();
    test_frame_encoding_short();
    test_frame_encoding_extended_length();
    test_frame_encoding_limits();

    if (g_failures == 0U) {
        printf("OK: %u checks passed\n", g_checks);
        return 0;
    }
    printf("FAILED: %u of %u checks\n", g_failures, g_checks);
    return 1;
}
