/** @file spotify_common.c
 *  @brief Status codes, terminal-safe text copies and defensive JSON access for the Web API plane.
 */

#include "spotify_common.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* Length of the UTF-8 sequence announced by `lead` (1 for ASCII and for invalid lead bytes). */
static size_t spotify_utf8_len(unsigned char lead)
{
    if (lead >= 0xF0U && lead <= 0xF4U) {
        return 4U;
    }
    if (lead >= 0xE0U) {
        return (lead <= 0xEFU) ? 3U : 1U;
    }
    if (lead >= 0xC2U) {
        return 2U;
    }
    return 1U;
}

void spotify_sanitize_copy(char *out, size_t cap, const char *in)
{
    size_t written = 0U;
    size_t i = 0U;

    if (out == NULL || cap == 0U) {
        return;
    }
    if (in != NULL) {
        while (in[i] != '\0' && written + 1U < cap) {
            const unsigned char c = (unsigned char)in[i];
            const size_t seq = spotify_utf8_len(c);

            if (c < 0x20U || c == 0x7FU) {
                out[written++] = '?';
                ++i;
            } else if (c == 0xC2U && (unsigned char)in[i + 1U] >= 0x80U &&
                       (unsigned char)in[i + 1U] <= 0x9FU) {
                /* C1 control (U+0080..U+009F): some terminals still act on them (e.g. CSI = U+009B). */
                out[written++] = '?';
                i += 2U;
            } else if (seq == 1U) {
                out[written++] = (c < 0x80U) ? (char)c : '?'; /* stray byte: not valid UTF-8 */
                ++i;
            } else {
                size_t k;
                bool complete = (written + seq < cap);

                for (k = 1U; complete && k < seq; ++k) {
                    complete = (((unsigned char)in[i + k] & 0xC0U) == 0x80U);
                }
                if (!complete) {
                    /* Truncated or malformed sequence: never emit half a character. */
                    if (written + seq >= cap) {
                        break;
                    }
                    out[written++] = '?';
                    ++i;
                } else {
                    memcpy(out + written, in + i, seq);
                    written += seq;
                    i += seq;
                }
            }
        }
    }
    out[written] = '\0';
}

cJSON *spotify_json_parse(const char *json, size_t len)
{
    unsigned depth = 0U;
    bool in_string = false;
    size_t i;

    if (json == NULL || len == 0U) {
        return NULL;
    }
    /* cJSON recurses up to 1000 levels; a hostile server does not get to use that much stack. */
    for (i = 0U; i < len; ++i) {
        const char c = json[i];

        if (in_string) {
            if (c == '\\') {
                ++i;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '{' || c == '[') {
            if (++depth > SPOTIFY_JSON_MAX_DEPTH) {
                return NULL;
            }
        } else if ((c == '}' || c == ']') && depth > 0U) {
            --depth;
        }
    }
    return cJSON_ParseWithLength(json, len);
}

bool spotify_json_copy_string(const cJSON *object, const char *key, char *out, size_t cap)
{
    const cJSON *item;

    if (out == NULL || cap == 0U) {
        return false;
    }
    out[0] = '\0';
    if (object == NULL || key == NULL) {
        return false;
    }
    item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsString(item) || item->valuestring == NULL) {
        return false;
    }
    spotify_sanitize_copy(out, cap, item->valuestring);
    return true;
}

bool spotify_json_get_u32(const cJSON *object, const char *key, uint32_t *out)
{
    const cJSON *item;

    if (object == NULL || key == NULL || out == NULL) {
        return false;
    }
    item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsNumber(item) || !isfinite(item->valuedouble) || item->valuedouble < 0.0) {
        return false;
    }
    *out = (item->valuedouble >= 4294967295.0) ? UINT32_MAX : (uint32_t)item->valuedouble;
    return true;
}

const cJSON *spotify_json_object(const cJSON *object, const char *key)
{
    const cJSON *item;

    if (object == NULL || key == NULL) {
        return NULL;
    }
    item = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsObject(item) ? item : NULL;
}

const cJSON *spotify_json_array(const cJSON *object, const char *key)
{
    const cJSON *item;

    if (object == NULL || key == NULL) {
        return NULL;
    }
    item = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsArray(item) ? item : NULL;
}

void spotify_format_wait(char *out, size_t cap, uint32_t seconds)
{
    if (out == NULL || cap == 0U) {
        return;
    }
    if (seconds < 60U) {
        (void)snprintf(out, cap, "%us", (unsigned)seconds);
    } else if (seconds < 3600U) {
        (void)snprintf(out, cap, "%um %us", (unsigned)(seconds / 60U), (unsigned)(seconds % 60U));
    } else {
        (void)snprintf(out, cap, "%uh %um", (unsigned)(seconds / 3600U), (unsigned)((seconds % 3600U) / 60U));
    }
}

void spotify_set_error(char *err, size_t err_cap, const char *message)
{
    size_t i = 0U;

    if (err == NULL || err_cap == 0U) {
        return;
    }
    /* Untrusted text is sanitized where it is put into a message; here only stray control bytes are
     * neutralized, keeping '\n' because our own messages may span lines (Development Mode hint). */
    if (message != NULL) {
        for (; message[i] != '\0' && i + 1U < err_cap; ++i) {
            const unsigned char c = (unsigned char)message[i];

            err[i] = ((c < 0x20U && c != (unsigned char)'\n') || c == 0x7FU) ? '?' : (char)c;
        }
    }
    err[i] = '\0';
}
