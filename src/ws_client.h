#ifndef SPOTIC_WS_CLIENT_H
#define SPOTIC_WS_CLIENT_H

/**
 * @file ws_client.h
 * @brief Minimal RFC 6455 WebSocket client (plaintext ws:// only).
 *
 * Only what Soloist needs is implemented: HTTP Upgrade handshake, masked text
 * frames, unmasked server frames, Ping/Pong and Close handling. TLS is
 * intentionally absent because Soloist exposes a loopback-only endpoint.
 */

#include "platform.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Hard limit for a single inbound frame/payload (DoS protection). */
#define SPOTIC_MAX_WS_FRAME_BYTES 65536U

/** Maximum size accepted for the HTTP Upgrade response head. */
#define SPOTIC_MAX_WS_HANDSHAKE_BYTES 4096U

typedef struct {
    spotic_socket_t sock;
    bool is_open;
} spotic_ws_t;

/**
 * @brief Connects to `host`:`port` and performs the RFC 6455 client handshake.
 *
 * The server reply must be `101` with `Upgrade: websocket`, a `Connection`
 * header containing "upgrade" and the exact `Sec-WebSocket-Accept` hash.
 * `host` must not contain whitespace or control characters (header-injection
 * defence); it is rejected before any socket is opened.
 *
 * On success `ws->is_open` is true and the TCP socket carries WebSocket frames.
 * On failure the underlying socket is closed and `ws->is_open` stays false.
 *
 * @param ws Caller-allocated context; must not be NULL. Ownership of the socket
 *           moves into `ws` and is released by ws_close().
 * @param host Target host (IPv4/IPv6 literal or hostname).
 * @param port Target TCP port in [1, 65535].
 * @param timeout_ms Socket connect/send/recv timeout in milliseconds.
 * @return 0 on successful handshake, -1 on failure.
 */
int ws_connect(spotic_ws_t *ws, const char *host, uint16_t port, uint32_t timeout_ms);

/**
 * @brief Sends a single masked UTF-8 text frame (opcode 0x1, FIN set).
 * @param ws Connected WebSocket context.
 * @param text Payload bytes (need not be null-terminated).
 * @param len Payload length in bytes; must be <= SPOTIC_MAX_WS_FRAME_BYTES.
 * @return 0 on success, -1 on failure.
 */
int ws_send_text(spotic_ws_t *ws, const char *text, size_t len);

/**
 * @brief Receives the next complete text message.
 *
 * Control frames are handled transparently: Ping triggers an immediate Pong
 * echoing the payload, Pong is ignored, Close terminates the session. Fragmented
 * text messages are reassembled up to SPOTIC_MAX_WS_FRAME_BYTES.
 *
 * The session is failed (-1) on RFC 6455 violations: masked server frames, RSV
 * bits, oversized or fragmented control frames, binary frames, and any frame or
 * reassembled message above SPOTIC_MAX_WS_FRAME_BYTES.
 *
 * On success a null-terminated buffer is allocated and returned in `*out_text`;
 * the caller MUST release it with free(). On every other outcome `*out_text` is
 * set to NULL and `*out_len` to 0 (when provided), so it is always safe to
 * free() unconditionally.
 *
 * @param ws Connected WebSocket context.
 * @param out_text Output receiving the heap-allocated null-terminated payload.
 * @param out_len Optional output receiving the payload length (without NUL).
 * @return 0 on a text message, 1 on a clean server Close, -1 on error/timeout.
 */
int ws_recv_text(spotic_ws_t *ws, char **out_text, size_t *out_len);

/**
 * @brief Like ws_recv_text(), but first waits at most `timeout_ms` for a frame to start.
 *
 * Meant for a persistent session that must also react to other work (outgoing commands, a quit
 * request). Once data is readable the frame is read with the normal socket receive timeout, so a
 * truncated frame cannot block forever; if that timeout expires the stream is out of sync and the
 * -1 is fatal: the caller must close the session and reconnect.
 * A Ping (answered with a Pong) or a Pong that arrives while no message is in progress ends the call
 * with 2, so keep-alives never turn into a long wait.
 *
 * On every outcome other than 0 `*out_text` is NULL and `*out_len` is 0 (free() is always safe).
 *
 * @param ws Connected WebSocket context.
 * @param timeout_ms Maximum wait for the first byte (0 only polls).
 * @param out_text Output receiving the heap-allocated null-terminated payload (free() it).
 * @param out_len Optional output receiving the payload length (without NUL).
 * @return 0 text message received, 1 clean server Close, 2 nothing to report yet (timeout or
 *         keep-alive), -1 network or protocol error.
 */
int ws_recv_text_timeout(spotic_ws_t *ws, uint32_t timeout_ms, char **out_text, size_t *out_len);

/**
 * @brief Sends a masked Close frame (best effort) and closes the TCP socket.
 * @param ws Context to close; safe to call on an already closed context.
 */
void ws_close(spotic_ws_t *ws);

/**
 * @brief Computes the RFC 6455 `Sec-WebSocket-Accept` value for a client key.
 *
 * Exposed for unit testing (base64 + SHA-1 self-check against the RFC vector).
 * Output is `Base64(SHA1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))`.
 *
 * @param key Null-terminated client key (`Sec-WebSocket-Key` value).
 * @param out Destination buffer; ownership stays with the caller.
 * @param out_cap Capacity of `out`; must be at least 29 bytes.
 * @return 0 on success, -1 on failure (invalid arguments or short buffer).
 */
int ws_compute_accept_key(const char *key, char *out, size_t out_cap);

/**
 * @brief Encodes a masked client text frame into a heap buffer.
 *
 * The same encoder ws_send_text() uses; exposed only so the unit tests can check framing and masking.
 *
 * @param text Payload bytes.
 * @param len Payload length; must be <= SPOTIC_MAX_WS_FRAME_BYTES.
 * @param out_frame Output receiving the malloc'ed frame; caller frees it.
 * @param out_frame_len Output receiving the encoded frame length.
 * @return 0 on success, -1 on failure.
 */
int ws_encode_text_frame(const char *text, size_t len, uint8_t **out_frame,
                         size_t *out_frame_len);

#endif /* SPOTIC_WS_CLIENT_H */
