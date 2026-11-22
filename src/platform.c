/** @file platform.c
 *  @brief POSIX / Winsock2 implementation of the spotic platform layer.
 */

#if !defined(_WIN32)
/* Required so that -std=c11 (no GNU extensions) still exposes getaddrinfo,
 * poll(), clock_gettime() and the POSIX socket flags. Must precede all headers. */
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

#else /* POSIX */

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
#include <stdlib.h>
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

static int spotic_sock_would_block(void)
{
    const int err = WSAGetLastError();
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS || err == WSAETIMEDOUT;
}

static void spotic_sock_set_blocking(spotic_socket_t sock, int blocking)
{
    u_long mode = (blocking != 0) ? 0UL : 1UL;

    /* Return value intentionally ignored: failure is surfaced by the next
     * connect/select call, and there is nothing sensible to do here. */
    (void)ioctlsocket(sock, FIONBIO, &mode);
}

static int spotic_sock_set_timeouts(spotic_socket_t sock, uint32_t timeout_ms)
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

static int spotic_sock_would_block(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ETIMEDOUT;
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

static int spotic_sock_set_timeouts(spotic_socket_t sock, uint32_t timeout_ms)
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

    for (candidate = results; candidate != NULL; candidate = candidate->ai_next) {
        spotic_socket_t sock = socket(candidate->ai_family, candidate->ai_socktype,
                                      candidate->ai_protocol);
        int connect_rc;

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
            const int pending = (int)spotic_sock_would_block();

            if (pending == 0 || spotic_sock_wait_connected(sock, timeout_ms) != 0) {
                platform_tcp_close(&sock);
                continue;
            }
        }
        spotic_sock_set_blocking(sock, 1);
        if (spotic_sock_set_timeouts(sock, timeout_ms) != 0) {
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
        return 1; /* Absent file: callers fall back to the next discovery source. */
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

#if defined(_WIN32)
static int spotic_is_drive_prefix(const char *path)
{
    return strlen(path) == 2U && path[1] == ':' &&
           ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'));
}
#endif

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
    int rc = -1;

    if (path == NULL || path[0] == '\0') {
        return -1;
    }
    len = strlen(path);
    work = (char *)malloc(len + 1U);
    if (work == NULL) {
        return -1;
    }
    memcpy(work, path, len + 1U);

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
#if defined(_WIN32)
        if (!spotic_is_drive_prefix(work))
#else
        if (work[0] != '\0')
#endif
        {
            if (spotic_mkdir_one(work) != 0) {
                work[i] = current;
                goto cleanup;
            }
        }
        work[i] = current;
    }

    rc = spotic_mkdir_one(work);

cleanup:
    free(work);
    return rc;
}
