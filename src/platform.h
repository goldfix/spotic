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
typedef DWORD spotic_pid_t;
#define SPOTIC_INVALID_PID ((spotic_pid_t)0)
#define SPOTIC_PATH_SEP '\\'
#else
#include <sys/types.h>
typedef int spotic_socket_t;
#define SPOTIC_INVALID_SOCKET (-1)
typedef pid_t spotic_pid_t;
#define SPOTIC_INVALID_PID ((spotic_pid_t)-1)
#define SPOTIC_PATH_SEP '/'
#endif

/** Capacity of every path buffer used by the application (including the terminator). */
#define SPOTIC_PATH_CAP 512U

/** Handle of a child process started with platform_spawn_child(). */
typedef struct {
    spotic_pid_t pid; /**< SPOTIC_INVALID_PID once the child was reaped or released. */
#ifdef _WIN32
    HANDLE process_handle; /**< NULL when not open. */
    HANDLE job_handle;     /**< Kill-on-close Job Object (supervised children only). */
#endif
} spotic_child_t;

/** Kind of a directory entry reported by platform_list_dir(). */
typedef enum {
    PLATFORM_ENTRY_FILE = 0,
    PLATFORM_ENTRY_DIR,
    PLATFORM_ENTRY_LINK /**< Symlink / reparse point: never followed. */
} platform_entry_kind_t;

/**
 * @brief Callback invoked by platform_list_dir() for every entry except "." and "..".
 * @param name Entry name (not a path), valid only during the call.
 * @param kind Entry kind (links are not resolved).
 * @param ctx Opaque pointer given to platform_list_dir().
 * @return 0 to continue, non-zero to stop the iteration.
 */
typedef int (*platform_dir_visit_fn)(const char *name, platform_entry_kind_t kind, void *ctx);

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

/**
 * @brief Joins `base` and `name` with the native path separator.
 *
 * No separator is added when `base` already ends with '/' or '\\'.
 *
 * @param out Destination buffer of `cap` bytes.
 * @param base Non-empty base path.
 * @param name Entry name or relative path appended to `base`.
 * @return 0 on success, -1 on invalid arguments or when the result does not fit.
 */
int platform_path_join(char *out, size_t cap, const char *base, const char *name);

/** @brief Sleeps for `ms` milliseconds (no early wake-up guarantees on signals). */
void platform_sleep_ms(uint32_t ms);

/**
 * @brief Overwrites `len` bytes at `buf` with zeros in a way the optimizer cannot remove.
 * @param buf Buffer to wipe (may be NULL when `len` is 0).
 * @param len Number of bytes.
 */
void platform_secure_zero(void *buf, size_t len);

/**
 * @brief Tells whether `path` exists and is a regular file (directories are not).
 * @param path Null-terminated path.
 * @return true for an existing regular file.
 */
bool platform_file_exists(const char *path);

/**
 * @brief Removes a single file; an already absent file is not an error.
 * @param path Null-terminated path.
 * @return 0 when the file does not exist on return, -1 on failure.
 */
int platform_remove_file(const char *path);

/**
 * @brief Enumerates the entries of directory `dir`.
 * @param dir Null-terminated directory path.
 * @param fn Visitor called for each entry; may remove the entry it was given.
 * @param ctx Opaque pointer forwarded to `fn`.
 * @return 0 when the whole directory was visited or `fn` stopped the iteration,
 *         1 when `dir` does not exist, -1 on error.
 */
int platform_list_dir(const char *dir, platform_dir_visit_fn fn, void *ctx);

/**
 * @brief Recursively deletes `dir_path` and its contents. Symbolic links are
 *        removed, never followed. A missing directory is not an error.
 * @param dir_path Directory to delete (recursion is bounded to a sane depth).
 * @return 0 when the directory is gone, -1 on failure.
 */
int platform_remove_dir_recursive(const char *dir_path);

/**
 * @brief Moves `src_path` onto `dst_path`, replacing it, and makes it executable (0755 on POSIX).
 *
 * Both paths must be on the same volume (rename semantics). On Windows the
 * replace fails while the destination executable is running. `src_path` must be a
 * regular file: a symlink or reparse point (e.g. planted by an archive) is refused,
 * so neither chmod nor the installed binary can be redirected elsewhere.
 *
 * @return 0 on success, -1 on failure (the destination is left untouched).
 */
int platform_install_executable(const char *src_path, const char *dst_path);

/**
 * @brief Resolves the absolute path of an OS-provided helper tool (`curl`, `tar`).
 *
 * On Windows this is `<System32>\\<tool>.exe`, so neither the current directory
 * nor an unrelated `tar` earlier in PATH (e.g. GNU tar, which cannot unzip) is used.
 * On POSIX the bare name is returned and resolved through PATH by execvp().
 *
 * @param tool Tool name without extension.
 * @param out Destination buffer of `cap` bytes.
 * @return 0 on success, -1 when the path does not fit or cannot be determined.
 */
int platform_system_tool_path(const char *tool, char *out, size_t cap);

/**
 * @brief Reads one secret line from standard input without ever echoing it.
 *
 * On an interactive terminal (and `force_stdin` false) the terminal echo is
 * disabled while reading and restored afterwards, including when the process
 * is interrupted by SIGINT/Ctrl+C. Otherwise the line is read as-is.
 * Bytes are read unbuffered so no copy of the secret is left in a stdio buffer.
 *
 * @param out_buf Caller buffer receiving the line without CR/LF, null-terminated.
 * @param out_cap Capacity of `out_buf` (must be at least 2).
 * @param force_stdin When true never touch terminal modes.
 * @return 0 on success, -1 on EOF with no data, I/O error or a line longer than the buffer.
 *         The caller must platform_secure_zero() the buffer in every case.
 */
int platform_read_secret_line(char *out_buf, size_t out_cap, bool force_stdin);

/**
 * @brief Runs a program synchronously without a shell and optionally captures its output.
 *
 * @param argv Null-terminated vector; argv[0] is the executable path.
 * @param stdin_data Optional data (at most 4096 bytes) written to the child's stdin, which is
 *                   then closed. When NULL the child's stdin is empty.
 * @param timeout_ms Wall-clock limit; the child is killed when it is exceeded.
 * @param out_exit_code Receives the exit code (128+signal when killed by a signal on POSIX).
 * @param out_capture Optional buffer for combined stdout+stderr (null-terminated, truncated).
 * @param capture_cap Capacity of `out_capture` (ignored when it is NULL).
 * @return 0 when the child ran to completion, -1 on spawn failure or timeout.
 */
int platform_exec_sync(const char *const argv[], const char *stdin_data, uint32_t timeout_ms,
                       int *out_exit_code, char *out_capture, size_t capture_cap);

/**
 * @brief Starts a long-running child without a shell, output redirected to `log_path`.
 *
 * The child's stdin is the null device and stdout/stderr go to `log_path`
 * (truncated, mode 0600). When `supervised` is false the child is detached from
 * the caller's terminal/session (setsid / DETACHED_PROCESS) and outlives it.
 * When true its lifetime is bound to the caller: a kill-on-close Job Object on
 * Windows, PR_SET_PDEATHSIG on Linux.
 *
 * @param argv Null-terminated vector; argv[0] is the executable path.
 * @param log_path Log file path.
 * @param supervised Bind the child's lifetime to the caller.
 * @param out_child Initialized on success; undefined on failure.
 * @return 0 on success, -1 on failure.
 */
int platform_spawn_child(const char *const argv[], const char *log_path, bool supervised,
                         spotic_child_t *out_child);

/**
 * @brief Non-blocking check whether a spawned child has exited (reaping it if so).
 * @param child Child handle; once the exit is reported the pid is invalidated.
 * @param out_exit_code Receives the exit code when the return value is 1.
 * @return 0 still running, 1 exited, -1 on error or when `child` holds no process.
 */
int platform_child_poll(spotic_child_t *child, int *out_exit_code);

/**
 * @brief Releases the handles of a child that must keep running (detached daemon).
 * @param child Child handle, reset to the empty state. Never terminates the process.
 */
void platform_child_detach(spotic_child_t *child);

/**
 * @brief Stops a spawned child (graceful request, forced kill after `grace_ms`) and releases it.
 * @param child Child handle, reset to the empty state; no-op when it holds no process.
 * @param grace_ms Time allowed to exit after the graceful request.
 */
void platform_child_terminate_and_close(spotic_child_t *child, uint32_t grace_ms);

/**
 * @brief Tells whether `pid` is alive and its executable name contains `expected_name`.
 *
 * Used to avoid signalling an unrelated process that reused a stale PID.
 * The comparison is case-insensitive. Unsupported platforms return false.
 *
 * @param pid Process id read from an untrusted file.
 * @param expected_name Non-empty substring of the executable base name (e.g. "soloist").
 * @return true only when the process is alive and matches.
 */
bool platform_pid_is_soloist(spotic_pid_t pid, const char *expected_name);

/**
 * @brief Terminates an external (non-child) process: graceful first on POSIX, then forced.
 * @param pid Process id (already verified with platform_pid_is_soloist()).
 * @param grace_ms Time allowed to exit after the graceful request before the forced kill.
 * @return 0 when the process is gone on return, -1 otherwise.
 */
int platform_pid_stop(spotic_pid_t pid, uint32_t grace_ms);

/**
 * @brief Callback invoked by platform_list_processes() for every matching process.
 * @param pid Process id.
 * @param image_path Full executable path, or an empty string when the OS does not disclose it.
 * @param ctx Opaque pointer given to platform_list_processes().
 * @return 0 to continue, non-zero to stop the enumeration. The callback may stop the process.
 */
typedef int (*platform_process_visit_fn)(spotic_pid_t pid, const char *image_path, void *ctx);

/**
 * @brief Enumerates live processes whose executable base name contains `name_part`.
 *
 * The calling process is skipped, and so are zombies. The comparison is case-insensitive.
 *
 * @param name_part Non-empty substring of the executable base name (e.g. "soloist").
 * @param fn Visitor.
 * @param ctx Opaque pointer forwarded to `fn`.
 * @return 0 on success, -1 when processes cannot be enumerated (error or unsupported OS).
 */
int platform_list_processes(const char *name_part, platform_process_visit_fn fn, void *ctx);

/**
 * @brief Tells whether two paths designate the same file (absolute, normalized comparison).
 *
 * Relative paths are resolved against the current directory; symlinks are resolved on
 * POSIX, 8.3 short names and letter case are normalized on Windows. A path that cannot
 * be resolved never matches.
 *
 * @return true when both resolve to the same path.
 */
bool platform_same_file_path(const char *path_a, const char *path_b);

/**
 * @brief Installs handlers so that termination requests set a flag instead of killing the process.
 *
 * POSIX: SIGINT, SIGTERM, SIGHUP and SIGQUIT via sigaction without SA_RESTART.
 * Windows: SetConsoleCtrlHandler (Ctrl+C, Ctrl+Break, console close, logoff, shutdown).
 *
 * @return 0 on success, -1 on failure.
 */
int platform_stop_signals_install(void);

/** @brief True once a termination request was received (async-signal-safe flag). */
bool platform_stop_requested(void);

/**
 * @brief Tells the Windows console-close handler that cleanup finished (no-op on POSIX).
 *
 * Windows terminates the process as soon as the handler returns for close events,
 * so the handler waits (bounded) for this call.
 */
void platform_stop_signals_done(void);

#endif /* SPOTIC_PLATFORM_H */
