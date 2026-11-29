/** @file platform.c
 *  @brief POSIX / Winsock2 implementation of the spotic platform layer.
 */

/* Feature-test macros must precede every include. With -std=c11 (no GNU
 * extensions) glibc needs _POSIX_C_SOURCE to expose getaddrinfo, poll() and
 * clock_gettime(). On macOS, defining _POSIX_C_SOURCE would instead *hide*
 * non-POSIX symbols (SO_NOSIGPIPE, arc4random_buf), so _DARWIN_C_SOURCE is
 * used there. */
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "platform.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602 /* Win8+: GetTickCount64, inet_pton, getaddrinfo. */
#endif
#include <windows.h>
#include <bcrypt.h>
#include <direct.h>
#include <shellapi.h>

#else /* POSIX */

#include <dirent.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
#define SPOTIC_HAVE_ARC4RANDOM 1
#endif

#endif /* _WIN32 */

/* ------------------------------------------------------------------ helpers */

static int spotic_sock_is_valid(spotic_socket_t sock)
{
#ifdef _WIN32
    return sock != INVALID_SOCKET;
#else
    return sock >= 0;
#endif
}

#if defined(_WIN32)

/* True when a non-blocking connect() is still in flight (not a hard failure). */
static int spotic_sock_connect_pending(void)
{
    const int err = WSAGetLastError();
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
}

static void spotic_sock_set_blocking(spotic_socket_t sock, int blocking)
{
    u_long mode = (blocking != 0) ? 0UL : 1UL;

    /* Return value intentionally ignored: failure is surfaced by the next
     * connect/select call, and there is nothing sensible to do here. */
    (void)ioctlsocket(sock, FIONBIO, &mode);
}

/* Applies send/receive timeouts (and, where needed, SIGPIPE suppression). */
static int spotic_sock_configure(spotic_socket_t sock, uint32_t timeout_ms)
{
    const DWORD tv = (DWORD)timeout_ms;

    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv)) != 0) {
        return -1;
    }
    if (setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv)) != 0) {
        return -1;
    }
    return 0;
}

#else /* POSIX */

/* True when a non-blocking connect() is still in flight (not a hard failure).
 * POSIX reports this as EINPROGRESS (or EINTR when interrupted), unlike Winsock. */
static int spotic_sock_connect_pending(void)
{
    return errno == EINPROGRESS || errno == EINTR;
}

static void spotic_sock_set_blocking(spotic_socket_t sock, int blocking)
{
    const int flags = fcntl(sock, F_GETFL, 0);

    if (flags < 0) {
        return;
    }
    if (blocking != 0) {
        (void)fcntl(sock, F_SETFL, flags & ~O_NONBLOCK);
    } else {
        (void)fcntl(sock, F_SETFL, flags | O_NONBLOCK);
    }
}

/* Applies send/receive timeouts (and, where needed, SIGPIPE suppression). */
static int spotic_sock_configure(spotic_socket_t sock, uint32_t timeout_ms)
{
    struct timeval tv;
    const socklen_t opt_len = (socklen_t)sizeof(tv);

#if defined(__APPLE__)
    /* macOS has no MSG_NOSIGNAL: suppress SIGPIPE at socket level instead. */
    {
        const int enable = 1;

        if (setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &enable, (socklen_t)sizeof(enable)) != 0) {
            return -1;
        }
    }
#endif

    tv.tv_sec = (time_t)(timeout_ms / 1000U);
    tv.tv_usec = (suseconds_t)((timeout_ms % 1000U) * 1000U);
    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, opt_len) != 0) {
        return -1;
    }
    if (setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, opt_len) != 0) {
        return -1;
    }
    return 0;
}

#endif /* _WIN32 */

/* Waits until the non-blocking connect completes or the timeout expires. */
static int spotic_sock_wait_connected(spotic_socket_t sock, uint32_t timeout_ms)
{
#if defined(_WIN32)
    fd_set write_set;
    fd_set error_set;
    struct timeval tv;
    int selected;
    int so_error = 0;
    int so_error_len = (int)sizeof(so_error);

    FD_ZERO(&write_set);
    FD_ZERO(&error_set);
    FD_SET(sock, &write_set);
    FD_SET(sock, &error_set);
    tv.tv_sec = (long)(timeout_ms / 1000U);
    tv.tv_usec = (long)((timeout_ms % 1000U) * 1000U);

    selected = select(0, NULL, &write_set, &error_set, &tv);
    if (selected <= 0) {
        return -1;
    }
    if (getsockopt(sock, SOL_SOCKET, SO_ERROR, (char *)&so_error, &so_error_len) != 0) {
        return -1;
    }
    return (so_error == 0) ? 0 : -1;
#else
    struct pollfd pfd;
    int selected;
    int so_error = 0;
    socklen_t so_error_len = (socklen_t)sizeof(so_error);

    memset(&pfd, 0, sizeof(pfd));
    pfd.fd = sock;
    pfd.events = POLLOUT;

    do {
        selected = poll(&pfd, 1, (int)timeout_ms);
    } while (selected < 0 && errno == EINTR);

    if (selected <= 0) {
        return -1;
    }
    if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_error, &so_error_len) != 0) {
        return -1;
    }
    return (so_error == 0) ? 0 : -1;
#endif
}

/* --------------------------------------------------------------------- API */

int platform_net_init(void)
{
#if defined(_WIN32)
    WSADATA wsa_data;
    return (WSAStartup(MAKEWORD(2, 2), &wsa_data) == 0) ? 0 : -1;
#else
    return 0;
#endif
}

void platform_net_cleanup(void)
{
#if defined(_WIN32)
    (void)WSACleanup();
#endif
}

int platform_tcp_connect(const char *host, uint16_t port, uint32_t timeout_ms,
                         spotic_socket_t *out_sock)
{
    struct addrinfo hints;
    struct addrinfo *results = NULL;
    struct addrinfo *candidate = NULL;
    char port_text[6];
    uint64_t deadline;
    int rc = -1;

    if (out_sock == NULL) {
        return -1;
    }
    *out_sock = SPOTIC_INVALID_SOCKET;
    if (host == NULL || host[0] == '\0' || port == 0U || timeout_ms == 0U) {
        return -1;
    }
    if (snprintf(port_text, sizeof(port_text), "%u", (unsigned)port) <= 0) {
        return -1;
    }

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_NUMERICSERV;

    if (getaddrinfo(host, port_text, &hints, &results) != 0) {
        return -1;
    }

    /* One deadline for the whole call: a hostname can resolve to several
     * addresses and each attempt must not restart the full timeout. */
    deadline = platform_now_ms() + (uint64_t)timeout_ms;

    for (candidate = results; candidate != NULL; candidate = candidate->ai_next) {
        const uint64_t now = platform_now_ms();
        spotic_socket_t sock;
        int connect_rc;

        if (now >= deadline) {
            break;
        }
        sock = socket(candidate->ai_family, candidate->ai_socktype, candidate->ai_protocol);
        if (!spotic_sock_is_valid(sock)) {
            continue;
        }
        spotic_sock_set_blocking(sock, 0);
#if defined(_WIN32)
        connect_rc = connect(sock, candidate->ai_addr, (int)candidate->ai_addrlen);
#else
        connect_rc = connect(sock, candidate->ai_addr, candidate->ai_addrlen);
#endif
        if (connect_rc != 0) {
            if (spotic_sock_connect_pending() == 0 ||
                spotic_sock_wait_connected(sock, (uint32_t)(deadline - now)) != 0) {
                platform_tcp_close(&sock);
                continue;
            }
        }
        spotic_sock_set_blocking(sock, 1);
        if (spotic_sock_configure(sock, timeout_ms) != 0) {
            platform_tcp_close(&sock);
            continue;
        }
        *out_sock = sock;
        rc = 0;
        break;
    }

    freeaddrinfo(results);
    return rc;
}

int platform_tcp_send_all(spotic_socket_t sock, const uint8_t *buf, size_t len)
{
    size_t sent = 0;

    if (!spotic_sock_is_valid(sock) || (buf == NULL && len != 0U)) {
        return -1;
    }

    while (sent < len) {
        const size_t remaining = len - sent;
        const int chunk = (remaining > (size_t)INT_MAX) ? INT_MAX : (int)remaining;
        int written;

#if defined(_WIN32)
        written = send(sock, (const char *)(buf + sent), chunk, 0);
#elif defined(MSG_NOSIGNAL)
        /* Writing after the peer closed must not raise SIGPIPE. */
        written = (int)send(sock, buf + sent, (size_t)chunk, MSG_NOSIGNAL);
#else
        written = (int)send(sock, buf + sent, (size_t)chunk, 0);
#endif
        if (written <= 0) {
            /* A negative result after SO_SNDTIMEO expiry (EAGAIN/WSAETIMEDOUT)
             * must fail the transfer instead of looping forever. */
            return -1;
        }
        sent += (size_t)written;
    }
    return 0;
}

int platform_tcp_recv_exact(spotic_socket_t sock, uint8_t *buf, size_t len)
{
    size_t received = 0;

    if (!spotic_sock_is_valid(sock) || (buf == NULL && len != 0U)) {
        return -1;
    }

    while (received < len) {
        const size_t remaining = len - received;
        const int chunk = (remaining > (size_t)INT_MAX) ? INT_MAX : (int)remaining;
        int got;

#if defined(_WIN32)
        got = recv(sock, (char *)(buf + received), chunk, 0);
#else
        got = (int)recv(sock, buf + received, (size_t)chunk, 0);
#endif
        if (got <= 0) {
            /* 0 = peer closed, <0 = hard error or SO_RCVTIMEO expiry. */
            return -1;
        }
        received += (size_t)got;
    }
    return 0;
}

void platform_tcp_close(spotic_socket_t *sock)
{
    if (sock == NULL) {
        return;
    }
    if (!spotic_sock_is_valid(*sock)) {
        *sock = SPOTIC_INVALID_SOCKET;
        return;
    }
#ifdef _WIN32
    (void)closesocket(*sock);
#else
    (void)close(*sock);
#endif
    *sock = SPOTIC_INVALID_SOCKET;
}

int platform_random_bytes(uint8_t *buf, size_t len)
{
    if (buf == NULL && len != 0U) {
        return -1;
    }
    if (len == 0U) {
        return 0;
    }

#if defined(_WIN32)
    {
        NTSTATUS status;
        ULONG todo;

        if (len > (size_t)ULONG_MAX) {
            return -1;
        }
        todo = (ULONG)len;
        status = BCryptGenRandom(NULL, buf, todo, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        return (status == 0) ? 0 : -1;
    }
#elif defined(SPOTIC_HAVE_ARC4RANDOM)
    arc4random_buf(buf, len);
    return 0;
#else
    {
        const int fd = open("/dev/urandom", O_RDONLY
#ifdef O_CLOEXEC
                                                 | O_CLOEXEC
#endif
        );
        size_t done = 0;

        if (fd < 0) {
            return -1;
        }
        while (done < len) {
            const ssize_t got = read(fd, buf + done, len - done);

            if (got <= 0) {
                if (got < 0 && errno == EINTR) {
                    continue;
                }
                (void)close(fd);
                return -1;
            }
            done += (size_t)got;
        }
        (void)close(fd);
        return 0;
    }
#endif
}

uint64_t platform_now_ms(void)
{
#if defined(_WIN32)
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0U;
    }
    return ((uint64_t)ts.tv_sec * 1000U) + ((uint64_t)ts.tv_nsec / 1000000U);
#endif
}

int platform_arg_utf8(int argc, char **argv, int index, char *out, size_t out_cap)
{
    size_t len;

    if (argv == NULL || out == NULL || out_cap == 0U || index < 0 || index >= argc || argv[index] == NULL) {
        return -1;
    }
#if defined(_WIN32)
    {
        /* main()'s argv is in the ANSI code page: characters it cannot represent are already lost.
         * The wide command line still has them, and CommandLineToArgvW splits it like the CRT does. */
        int wide_argc = 0;
        LPWSTR *wide_argv = CommandLineToArgvW(GetCommandLineW(), &wide_argc);

        if (wide_argv != NULL && wide_argc == argc) {
            /* The wide line matches argv, so it is authoritative: a text too long for `out` is an error,
             * never a silent fall back to the lossy ANSI copy. */
            const int written = (out_cap <= (size_t)INT_MAX)
                                    ? WideCharToMultiByte(CP_UTF8, 0, wide_argv[index], -1, out, (int)out_cap,
                                                          NULL, NULL)
                                    : 0;

            (void)LocalFree(wide_argv);
            if (written <= 0) {
                out[0] = '\0';
                return -1;
            }
            return 0;
        }
        if (wide_argv != NULL) {
            (void)LocalFree(wide_argv);
        }
    }
#endif
    /* POSIX passes the raw bytes (UTF-8 on every sane system); also the fallback when the wide line
     * cannot be matched with argv. */
    len = strlen(argv[index]);
    if (len >= out_cap) {
        return -1;
    }
    memcpy(out, argv[index], len + 1U);
    return 0;
}

unsigned platform_console_set_utf8(void)
{
#if defined(_WIN32)
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    const UINT previous = GetConsoleOutputCP();

    if (out == INVALID_HANDLE_VALUE || GetFileType(out) != FILE_TYPE_CHAR || previous == 0U ||
        previous == CP_UTF8) {
        return 0U;
    }
    return (SetConsoleOutputCP(CP_UTF8) != 0) ? (unsigned)previous : 0U;
#else
    return 0U;
#endif
}

void platform_console_restore(unsigned previous_codepage)
{
#if defined(_WIN32)
    if (previous_codepage != 0U) {
        (void)SetConsoleOutputCP((UINT)previous_codepage);
    }
#else
    (void)previous_codepage;
#endif
}

int64_t platform_unix_time_s(void)
{
#if defined(_WIN32)
    FILETIME ft;
    ULARGE_INTEGER ticks;

    GetSystemTimeAsFileTime(&ft);
    ticks.LowPart = ft.dwLowDateTime;
    ticks.HighPart = ft.dwHighDateTime;
    /* FILETIME counts 100 ns intervals since 1601-01-01; the Unix epoch is 11644473600 s later. */
    if (ticks.QuadPart < 116444736000000000ULL) {
        return 0;
    }
    return (int64_t)((ticks.QuadPart - 116444736000000000ULL) / 10000000ULL);
#else
    struct timespec ts;

    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec;
#endif
}

uint64_t platform_unix_time_ms(void)
{
#if defined(_WIN32)
    FILETIME ft;
    ULARGE_INTEGER ticks;

    GetSystemTimeAsFileTime(&ft);
    ticks.LowPart = ft.dwLowDateTime;
    ticks.HighPart = ft.dwHighDateTime;
    if (ticks.QuadPart < 116444736000000000ULL) {
        return 0U;
    }
    return (ticks.QuadPart - 116444736000000000ULL) / 10000ULL;
#else
    struct timespec ts;

    if (clock_gettime(CLOCK_REALTIME, &ts) != 0 || ts.tv_sec < 0) {
        return 0U;
    }
    return (uint64_t)ts.tv_sec * 1000U + (uint64_t)ts.tv_nsec / 1000000U;
#endif
}

int platform_tcp_listen_loopback(uint16_t port, spotic_socket_t *out_sock)
{
    struct sockaddr_in addr;
    spotic_socket_t sock;

    if (out_sock == NULL) {
        return -1;
    }
    *out_sock = SPOTIC_INVALID_SOCKET;
    if (port == 0U) {
        return -1;
    }
    sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (!spotic_sock_is_valid(sock)) {
        return -1;
    }
#if defined(_WIN32)
    {
        const BOOL exclusive = TRUE;

        if (setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&exclusive,
                       (int)sizeof(exclusive)) != 0) {
            platform_tcp_close(&sock);
            return -1;
        }
    }
#else
    {
        const int reuse = 1;

        if (setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, (socklen_t)sizeof(reuse)) != 0) {
            platform_tcp_close(&sock);
            return -1;
        }
    }
#endif
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(sock, (const struct sockaddr *)&addr, (int)sizeof(addr)) != 0 || listen(sock, 4) != 0) {
        platform_tcp_close(&sock);
        return -1;
    }
    *out_sock = sock;
    return 0;
}

int platform_tcp_accept(spotic_socket_t listen_sock, uint32_t timeout_ms, uint32_t io_timeout_ms,
                        spotic_socket_t *out_client)
{
    const uint64_t deadline = platform_now_ms() + (uint64_t)timeout_ms;
    spotic_socket_t client;

    if (out_client == NULL) {
        return -1;
    }
    *out_client = SPOTIC_INVALID_SOCKET;
    if (!spotic_sock_is_valid(listen_sock) || io_timeout_ms == 0U) {
        return -1;
    }

    for (;;) {
        const uint64_t now = platform_now_ms();
        const uint32_t remaining = (now >= deadline) ? 0U : (uint32_t)(deadline - now);
        int ready;

#if defined(_WIN32)
        fd_set read_set;
        struct timeval tv;

        FD_ZERO(&read_set);
        FD_SET(listen_sock, &read_set);
        tv.tv_sec = (long)(remaining / 1000U);
        tv.tv_usec = (long)((remaining % 1000U) * 1000U);
        ready = select(0, &read_set, NULL, NULL, &tv);
#else
        struct pollfd pfd;

        memset(&pfd, 0, sizeof(pfd));
        pfd.fd = listen_sock;
        pfd.events = POLLIN;
        ready = poll(&pfd, 1, (remaining > (uint32_t)INT_MAX) ? INT_MAX : (int)remaining);
        if (ready < 0 && errno == EINTR) {
            continue; /* the deadline is absolute, so retrying cannot extend it */
        }
#endif
        if (ready < 0) {
            return -1;
        }
        if (ready == 0) {
            return 1;
        }
        break;
    }

    client = accept(listen_sock, NULL, NULL);
    if (!spotic_sock_is_valid(client)) {
        return -1;
    }
    if (spotic_sock_configure(client, io_timeout_ms) != 0) {
        platform_tcp_close(&client);
        return -1;
    }
    *out_client = client;
    return 0;
}

int platform_tcp_recv_some(spotic_socket_t sock, uint8_t *buf, size_t cap)
{
    const int chunk = (cap > (size_t)INT_MAX) ? INT_MAX : (int)cap;
    int got;

    if (!spotic_sock_is_valid(sock) || buf == NULL || cap == 0U) {
        return -1;
    }
#if defined(_WIN32)
    got = recv(sock, (char *)buf, chunk, 0);
#else
    got = (int)recv(sock, buf, (size_t)chunk, 0);
#endif
    return (got < 0) ? -1 : got;
}

int platform_tcp_wait_readable(spotic_socket_t sock, uint32_t timeout_ms)
{
    const int wait_ms = (timeout_ms > (uint32_t)INT_MAX) ? INT_MAX : (int)timeout_ms;
    int ready;

    if (!spotic_sock_is_valid(sock)) {
        return -1;
    }
#if defined(_WIN32)
    {
        WSAPOLLFD fd;

        fd.fd = sock;
        fd.events = POLLRDNORM;
        fd.revents = 0;
        ready = WSAPoll(&fd, 1U, wait_ms);
        if (ready < 0) {
            return -1;
        }
        if (ready == 0) {
            return 0;
        }
        /* POLLHUP/POLLERR also mean "recv() will not block": let it report the details. */
        return ((fd.revents & POLLNVAL) != 0) ? -1 : 1;
    }
#else
    {
        struct pollfd fd;

        fd.fd = sock;
        fd.events = POLLIN;
        fd.revents = 0;
        ready = poll(&fd, 1U, wait_ms);
        if (ready < 0) {
            return (errno == EINTR) ? 0 : -1;
        }
        if (ready == 0) {
            return 0;
        }
        return ((fd.revents & POLLNVAL) != 0) ? -1 : 1;
    }
#endif
}

int platform_write_file_atomic(const char *path, const void *data, size_t len, bool owner_only)
{
    char tmp_path[SPOTIC_PATH_CAP];
    const uint8_t *bytes = (const uint8_t *)data;
    size_t written = 0U;
    int tmp_len;
    bool failed = false;

    if (path == NULL || path[0] == '\0' || (data == NULL && len != 0U)) {
        return -1;
    }
    tmp_len = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (tmp_len < 0 || (size_t)tmp_len >= sizeof(tmp_path)) {
        return -1;
    }
    /* A stale temp file (crash) may carry other permissions: always start from a fresh one. */
    if (platform_remove_file(tmp_path) != 0) {
        return -1;
    }

#if defined(_WIN32)
    {
        HANDLE file;

        (void)owner_only; /* no mode bits on Windows: the directory ACL applies */
        file = CreateFileA(tmp_path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE) {
            return -1;
        }
        while (written < len && !failed) {
            const size_t remaining = len - written;
            const DWORD chunk = (remaining > 0x40000000U) ? 0x40000000U : (DWORD)remaining;
            DWORD done = 0U;

            if (WriteFile(file, bytes + written, chunk, &done, NULL) == 0 || done == 0U) {
                failed = true;
            } else {
                written += (size_t)done;
            }
        }
        if (!failed && FlushFileBuffers(file) == 0) {
            failed = true;
        }
        if (CloseHandle(file) == 0) {
            failed = true;
        }
        if (!failed &&
            MoveFileExA(tmp_path, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
            failed = true;
        }
    }
#else
    {
        const mode_t mode = owner_only ? (mode_t)0600 : (mode_t)0644;
        const int fd = open(tmp_path, O_WRONLY | O_CREAT | O_EXCL, mode);

        if (fd < 0) {
            return -1;
        }
        while (written < len && !failed) {
            const ssize_t done = write(fd, bytes + written, len - written);

            if (done < 0 && errno == EINTR) {
                continue;
            }
            if (done <= 0) {
                failed = true;
            } else {
                written += (size_t)done;
            }
        }
        if (!failed && fsync(fd) != 0) {
            failed = true;
        }
        if (close(fd) != 0) {
            failed = true;
        }
        if (!failed && rename(tmp_path, path) != 0) {
            failed = true;
        }
    }
#endif
    if (failed) {
        (void)platform_remove_file(tmp_path);
        return -1;
    }
    return 0;
}

int platform_read_file(const char *path, char *buf, size_t cap, size_t *out_len)
{
    FILE *file = NULL;
    size_t total = 0;
    int rc = -1;

    if (path == NULL || buf == NULL || cap == 0U) {
        return -1;
    }

    file = fopen(path, "rb");
    if (file == NULL) {
        /* A missing file lets callers fall back to the next discovery source;
         * any other failure (e.g. permission denied) must stay visible. */
        return (errno == ENOENT || errno == ENOTDIR) ? 1 : -1;
    }

    while (total < cap) {
        const size_t got = fread(buf + total, 1, cap - total, file);

        total += got;
        if (got == 0U) {
            if (ferror(file) != 0) {
                goto cleanup;
            }
            break;
        }
    }

    /* A file that exactly fills the buffer may be truncated: probe one more byte. */
    if (total == cap) {
        const int extra = fgetc(file);

        if (extra != EOF) {
            goto cleanup;
        }
    }

    if (out_len != NULL) {
        *out_len = total;
    }
    rc = 0;

cleanup:
    (void)fclose(file);
    return rc;
}

/* ------------------------------------------------------- directory creation */

static int spotic_mkdir_one(const char *path)
{
#if defined(_WIN32)
    if (_mkdir(path) == 0) {
        return 0;
    }
    if (errno == EEXIST) {
        const DWORD attributes = GetFileAttributesA(path);

        if (attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0U) {
            return 0;
        }
    }
    return -1;
#else
    if (mkdir(path, 0700) == 0) {
        return 0;
    }
    if (errno == EEXIST) {
        struct stat info;

        if (stat(path, &info) == 0 && S_ISDIR(info.st_mode)) {
            return 0;
        }
    }
    return -1;
#endif
}

int platform_ensure_dir(const char *path)
{
    size_t len;
    size_t i;
    char *work = NULL;
    int rc;

    if (path == NULL || path[0] == '\0') {
        return -1;
    }
    len = strlen(path);
    work = (char *)malloc(len + 1U);
    if (work == NULL) {
        return -1;
    }
    memcpy(work, path, len + 1U);

    /* Intermediate components are created best-effort: roots such as "C:" or a
     * UNC "\\server" cannot be created and need not be. Only the final
     * mkdir decides success, so a truly unreachable path still fails. */
    for (i = 1U; i < len; ++i) {
        const char current = work[i];
#if defined(_WIN32)
        const int is_separator = (current == '/' || current == '\\');
#else
        const int is_separator = (current == '/');
#endif

        if (is_separator == 0) {
            continue;
        }
        work[i] = '\0';
        (void)spotic_mkdir_one(work);
        work[i] = current;
    }

    rc = spotic_mkdir_one(work);
    free(work);
    return rc;
}

/* ------------------------------------------------------------ path / files */

int platform_path_join(char *out, size_t cap, const char *base, const char *name)
{
    size_t base_len;
    int written;

    if (out == NULL || cap == 0U || base == NULL || name == NULL) {
        return -1;
    }
    base_len = strlen(base);
    if (base_len == 0U) {
        return -1;
    }
    if (base[base_len - 1U] == '/' || base[base_len - 1U] == '\\') {
        written = snprintf(out, cap, "%s%s", base, name);
    } else {
        written = snprintf(out, cap, "%s%c%s", base, SPOTIC_PATH_SEP, name);
    }
    return (written > 0 && (size_t)written < cap) ? 0 : -1;
}

void platform_sleep_ms(uint32_t ms)
{
#if defined(_WIN32)
    Sleep((DWORD)ms);
#else
    struct timespec request;

    request.tv_sec = (time_t)(ms / 1000U);
    request.tv_nsec = (long)(ms % 1000U) * 1000000L;
    /* An early return on EINTR is fine: every caller polls in a loop. */
    (void)nanosleep(&request, NULL);
#endif
}

void platform_secure_zero(void *buf, size_t len)
{
    /* Writing through a volatile pointer stops the compiler from treating the
     * stores as dead (the buffer is usually never read again). */
    volatile unsigned char *p = (volatile unsigned char *)buf;

    if (p == NULL) {
        return;
    }
    while (len-- > 0U) {
        *p++ = 0U;
    }
}

bool platform_file_exists(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        return false;
    }
#if defined(_WIN32)
    {
        const DWORD attributes = GetFileAttributesA(path);

        return attributes != INVALID_FILE_ATTRIBUTES &&
               (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0U;
    }
#else
    {
        struct stat info;

        return stat(path, &info) == 0 && S_ISREG(info.st_mode);
    }
#endif
}

int platform_remove_file(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        return -1;
    }
#if defined(_WIN32)
    if (DeleteFileA(path) != 0) {
        return 0;
    }
    {
        DWORD error = GetLastError();

        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            return 0;
        }
        if (error == ERROR_ACCESS_DENIED) {
            /* A read-only attribute (e.g. from an extracted archive) blocks DeleteFile. */
            (void)SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
            if (DeleteFileA(path) != 0) {
                return 0;
            }
        }
    }
    return -1;
#else
    if (unlink(path) == 0 || errno == ENOENT) {
        return 0;
    }
    return -1;
#endif
}

int platform_list_dir(const char *dir, platform_dir_visit_fn fn, void *ctx)
{
    if (dir == NULL || dir[0] == '\0' || fn == NULL) {
        return -1;
    }
#if defined(_WIN32)
    {
        char pattern[1024];
        WIN32_FIND_DATAA entry;
        HANDLE find;

        if (platform_path_join(pattern, sizeof(pattern), dir, "*") != 0) {
            return -1;
        }
        find = FindFirstFileA(pattern, &entry);
        if (find == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();

            return (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) ? 1 : -1;
        }
        do {
            platform_entry_kind_t kind = PLATFORM_ENTRY_FILE;

            if (strcmp(entry.cFileName, ".") == 0 || strcmp(entry.cFileName, "..") == 0) {
                continue;
            }
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U) {
                kind = PLATFORM_ENTRY_LINK;
            } else if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0U) {
                kind = PLATFORM_ENTRY_DIR;
            }
            if (fn(entry.cFileName, kind, ctx) != 0) {
                break;
            }
        } while (FindNextFileA(find, &entry) != 0);
        (void)FindClose(find);
        return 0;
    }
#else
    {
        DIR *handle = opendir(dir);
        struct dirent *entry = NULL;

        if (handle == NULL) {
            return (errno == ENOENT) ? 1 : -1;
        }
        while ((entry = readdir(handle)) != NULL) {
            platform_entry_kind_t kind = PLATFORM_ENTRY_FILE;
            char child[1024];
            struct stat info;

            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
                continue;
            }
            /* d_type is not available everywhere; lstat never follows links. */
            if (platform_path_join(child, sizeof(child), dir, entry->d_name) != 0 ||
                lstat(child, &info) != 0) {
                continue;
            }
            if (S_ISLNK(info.st_mode)) {
                kind = PLATFORM_ENTRY_LINK;
            } else if (S_ISDIR(info.st_mode)) {
                kind = PLATFORM_ENTRY_DIR;
            }
            if (fn(entry->d_name, kind, ctx) != 0) {
                break;
            }
        }
        (void)closedir(handle);
        return 0;
    }
#endif
}

/* Deep enough for any archive Soloist ships, shallow enough to bound the stack. */
#define SPOTIC_RMTREE_MAX_DEPTH 16U

typedef struct {
    const char *dir;
    unsigned depth;
    bool failed;
} spotic_rmtree_ctx_t;

static int spotic_rmtree(const char *dir, unsigned depth);

static int spotic_rmtree_visit(const char *name, platform_entry_kind_t kind, void *ctx)
{
    spotic_rmtree_ctx_t *state = (spotic_rmtree_ctx_t *)ctx;
    char child[1024];

    if (platform_path_join(child, sizeof(child), state->dir, name) != 0) {
        state->failed = true;
        return 0;
    }
    if (kind == PLATFORM_ENTRY_DIR) {
        if (spotic_rmtree(child, state->depth + 1U) != 0) {
            state->failed = true;
        }
    } else if (platform_remove_file(child) != 0) {
#if defined(_WIN32)
        /* A directory symlink / junction is removed with RemoveDirectory. */
        if (kind != PLATFORM_ENTRY_LINK || RemoveDirectoryA(child) == 0) {
            state->failed = true;
        }
#else
        state->failed = true;
#endif
    }
    return 0;
}

static int spotic_rmtree(const char *dir, unsigned depth)
{
    spotic_rmtree_ctx_t state;
    int rc;

    if (depth > SPOTIC_RMTREE_MAX_DEPTH) {
        return -1;
    }
    state.dir = dir;
    state.depth = depth;
    state.failed = false;
    rc = platform_list_dir(dir, spotic_rmtree_visit, &state);
    if (rc == 1) {
        return 0;
    }
    if (rc != 0 || state.failed) {
        return -1;
    }
#if defined(_WIN32)
    if (RemoveDirectoryA(dir) == 0 && GetLastError() != ERROR_FILE_NOT_FOUND) {
        return -1;
    }
    return 0;
#else
    return (rmdir(dir) == 0 || errno == ENOENT) ? 0 : -1;
#endif
}

int platform_remove_dir_recursive(const char *dir_path)
{
    if (dir_path == NULL || dir_path[0] == '\0') {
        return -1;
    }
    return spotic_rmtree(dir_path, 0U);
}

int platform_install_executable(const char *src_path, const char *dst_path)
{
    if (src_path == NULL || dst_path == NULL) {
        return -1;
    }
#if defined(_WIN32)
    {
        const DWORD attributes = GetFileAttributesA(src_path);

        if (attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0U) {
            return -1;
        }
    }
    return (MoveFileExA(src_path, dst_path, MOVEFILE_REPLACE_EXISTING) != 0) ? 0 : -1;
#else
    {
        struct stat info;

        /* lstat: chmod() would follow a symlink and change the mode of its target. */
        if (lstat(src_path, &info) != 0 || !S_ISREG(info.st_mode)) {
            return -1;
        }
    }
    /* chmod first: the destination must never be visible without the x bit. */
    if (chmod(src_path, 0755) != 0) {
        return -1;
    }
    return (rename(src_path, dst_path) == 0) ? 0 : -1;
#endif
}

int platform_system_tool_path(const char *tool, char *out, size_t cap)
{
    if (tool == NULL || tool[0] == '\0' || out == NULL || cap == 0U) {
        return -1;
    }
#if defined(_WIN32)
    {
        char system_dir[MAX_PATH];
        const UINT length = GetSystemDirectoryA(system_dir, (UINT)sizeof(system_dir));
        int written;

        if (length == 0U || length >= (UINT)sizeof(system_dir)) {
            return -1;
        }
        written = snprintf(out, cap, "%s\\%s.exe", system_dir, tool);
        return (written > 0 && (size_t)written < cap) ? 0 : -1;
    }
#else
    if (strlen(tool) >= cap) {
        return -1;
    }
    memcpy(out, tool, strlen(tool) + 1U);
    return 0;
#endif
}
