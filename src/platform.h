#ifndef SPOTIC_PLATFORM_H
#define SPOTIC_PLATFORM_H

/**
 * @file platform.h
 * @brief Thin OS abstraction layer for sockets, randomness, time and small file reads.
 *
 * All OS-specific includes and types live here so the rest of the application can
 * be written against a single portable API. POSIX (Linux/macOS) and Windows
 * (Winsock2) are the only supported backends.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET spotic_socket_t;
#define SPOTIC_INVALID_SOCKET INVALID_SOCKET
#else
typedef int spotic_socket_t;
#define SPOTIC_INVALID_SOCKET (-1)
#endif

/**
 * @brief Initializes the platform networking subsystem.
 *
 * Must be called once before any other platform_tcp_* function. On Windows this
 * performs WSAStartup(2.2); on POSIX it is a no-op.
 *
 * @return 0 on success, -1 on failure.
 */
int platform_net_init(void);

/**
 * @brief Releases resources acquired by platform_net_init().
 *
 * Safe to call even if platform_net_init() failed. Does not close sockets that
 * were not closed explicitly: callers own every socket they open.
 */
void platform_net_cleanup(void);

/**
 * @brief Opens a TCP connection to `host`:`port` with an overall connect timeout.
 *
 * The socket is left in blocking mode with SO_RCVTIMEO / SO_SNDTIMEO configured
 * to `timeout_ms`, so subsequent send/recv calls fail instead of hanging forever.
 * `timeout_ms` is a single deadline shared by all addresses a hostname resolves
 * to (e.g. "localhost" -> ::1 then 127.0.0.1). Name resolution itself is a
 * blocking OS call and is not covered by the deadline; IP literals skip it.
 *
 * @param host Null-terminated IPv4/IPv6 literal or hostname (untrusted input).
 * @param port TCP port in range [1, 65535].
 * @param timeout_ms Timeout in milliseconds applied to connect, send and recv.
 * @param out_sock Output parameter receiving the connected socket on success.
 *                 Set to SPOTIC_INVALID_SOCKET when the function fails.
 * @return 0 on success, -1 on failure (resolution, connect or timeout error).
 */
int platform_tcp_connect(const char *host, uint16_t port, uint32_t timeout_ms,
                         spotic_socket_t *out_sock);

/**
 * @brief Sends exactly `len` bytes, retrying on partial writes.
 * @param sock Connected socket owned by the caller.
 * @param buf Buffer to send; must contain at least `len` readable bytes.
 * @param len Number of bytes to send.
 * @return 0 on success, -1 on error or send timeout.
 */
int platform_tcp_send_all(spotic_socket_t sock, const uint8_t *buf, size_t len);

/**
 * @brief Reads exactly `len` bytes, retrying on partial reads.
 * @param sock Connected socket owned by the caller.
 * @param buf Destination buffer of at least `len` writable bytes.
 * @param len Number of bytes to read.
 * @return 0 on success, -1 on EOF, error or receive timeout.
 */
int platform_tcp_recv_exact(spotic_socket_t sock, uint8_t *buf, size_t len);

/**
 * @brief Closes `*sock` if valid and resets it to SPOTIC_INVALID_SOCKET.
 * @param sock Pointer to the socket handle; may be NULL.
 */
void platform_tcp_close(spotic_socket_t *sock);

/**
 * @brief Fills `buf` with `len` cryptographically secure random bytes.
 *
 * Uses BCryptGenRandom on Windows, arc4random_buf on BSD/macOS and
 * /dev/urandom on Linux.
 *
 * @param buf Destination buffer of at least `len` writable bytes.
 * @param len Number of random bytes required.
 * @return 0 on success, -1 on failure (buffer untouched is not guaranteed).
 */
int platform_random_bytes(uint8_t *buf, size_t len);

/**
 * @brief Returns a monotonic timestamp in milliseconds.
 *
 * Intended for coarse deadlines (timeouts), not for wall-clock time.
 *
 * @return Milliseconds since an unspecified monotonic epoch.
 */
uint64_t platform_now_ms(void);

/**
 * @brief Reads a whole file into a caller-provided buffer (binary safe).
 *
 * @param path Null-terminated file path.
 * @param buf Destination buffer of at least `cap` bytes.
 * @param cap Capacity of `buf`.
 * @param out_len Optional output receiving the number of bytes read; the buffer
 *                is NOT null-terminated, callers must add the terminator.
 * @return 0 on success, 1 if the file does not exist, -1 on I/O error or when the
 *         file does not fit in `cap`.
 */
int platform_read_file(const char *path, char *buf, size_t cap, size_t *out_len);

/**
 * @brief Creates `path` and every missing parent directory (`mkdir -p`).
 *
 * Used to provision Soloist's working directories (`~/.spotic/data` and
 * `~/.spotic/cache`) before the first run. An already existing directory is not
 * an error; the final path is verified to be a directory. Parent components are
 * created best-effort (roots like "C:" cannot be created), so only the final
 * component decides the result. POSIX directories are created with mode 0700
 * (owner-only), which is appropriate for player state.
 *
 * @param path Null-terminated absolute or relative directory path (may use '/'
 *             separators; '\\' is also accepted on Windows).
 * @return 0 when the directory exists on return, -1 on failure.
 */
int platform_ensure_dir(const char *path);

#endif /* SPOTIC_PLATFORM_H */
